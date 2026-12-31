#include "bridge-edit-ambient.hpp"
// Included after part-geometry-operation.inc. One private mode0 aggregate,
// original native command per target, one Submit and one whole-project receipt.
#include "sizing-batch-flow.hpp"
namespace part_geometry_batch {
struct Spec{MidiNoteTimeRequest request;std::string path;bool right=false,move=false,slip=false,normalLeft=false;double expectedStart=0,expectedEnd=0,delta=0;NormalLeftPlan planned,staged;double commandValue=0;void* setter=nullptr;};
struct Held{MidiCensusFind find;~Held(){releaseMidiCensusFind(find);}};
static bool parse(const char*arg,unsigned&pid,uintptr_t&root,std::vector<Spec>&out){
 if(!arg||strlen(arg)>=bridge_ceiling::kWireBytes||strpbrk(arg," \t\r\n"))return false;
 unsigned long long token=0;int used=0;
 if(sscanf(arg,"expected_pid=%u:expected_root=%llx:parts=%n",&pid,&token,&used)!=2||!pid||!token||!used)return false;
 char prefix[128];snprintf(prefix,sizeof(prefix),"expected_pid=%u:expected_root=%llx:parts=",pid,token);
 if(strncmp(arg,prefix,strlen(prefix)))return false;root=(uintptr_t)token;
 std::string items=arg+used;if(items.empty())return false;size_t at=0;
 while(at<items.size()){
  size_t end=items.find(';',at);if(end==std::string::npos)end=items.size();auto item=items.substr(at,end-at);
  std::vector<std::string>fields;size_t from=0;
  while(from<=item.size()){auto comma=item.find(',',from);if(comma==std::string::npos)comma=item.size();fields.push_back(item.substr(from,comma-from));if(comma==item.size())break;from=comma+1;}
  if(fields.size()<4||out.size()==65536)return false;bool normal=fields[2]=="normal_left";if(normal?fields.size()!=6:fields.size()!=4||(fields[2]!="left"&&fields[2]!="right"))return false;
  std::string wire="part_path="+fields[0]+":part_id="+fields[1]+":start="+fields[3];Spec s;
  if(!part_geometry::pgParseRequest(wire.c_str(),s.request)||!s.request.part.hasPartId||!s.request.part.hasPartPath||!s.request.part.partId||!std::isfinite(s.request.start)||s.request.start<0||s.request.start>1000000)return false;
  s.path=fields[0];s.right=fields[2]=="right";s.normalLeft=normal;
  if(normal){auto scalar=[](const std::string&t,double&v){char*tail=nullptr;v=strtod(t.c_str(),&tail);char canonical[64];snprintf(canonical,sizeof(canonical),"%.17g",v);return tail&&tail!=t.c_str()&&!*tail&&std::isfinite(v)&&v>=0&&v<=1000000&&t==canonical;};if(!scalar(fields[4],s.expectedStart)||!scalar(fields[5],s.expectedEnd)||s.expectedStart>=s.expectedEnd||s.request.start>=s.expectedEnd||s.request.start==s.expectedStart)return false;}
  if(!out.empty()&&out[0].normalLeft!=normal)return false;
  for(auto&old:out)if(old.path==s.path||old.request.part.partId==s.request.part.partId)return false;
  out.push_back(s);if(end==items.size())break;at=end+1;if(at==items.size())return false;
 }
 return !out.empty();
}
// Movement and slip share the grammar, but not the coordinate domain.
static bool parseDelta(const char* arg, unsigned& pid, uintptr_t& root, std::vector<Spec>& out, bool slip){
 if(!arg||strlen(arg)>=bridge_ceiling::kWireBytes||strpbrk(arg," \t\r\n"))return false;
 unsigned long long token=0;double delta=0;int used=0;
 if(sscanf(arg,"expected_pid=%u:expected_root=%llx:delta_seconds=%lf:parts=%n",&pid,&token,&delta,&used)!=3||
    !used||!pid||!token||!std::isfinite(delta)||delta==0||std::abs(delta)>1000000)return false;
 char prefix[192];
 snprintf(prefix,sizeof(prefix),"expected_pid=%u:expected_root=%llx:delta_seconds=%.17g:parts=",pid,token,delta);
 if(strncmp(arg,prefix,strlen(prefix)))return false;
 root=(uintptr_t)token;
 std::string body=arg+used;
 std::unordered_set<uintptr_t>seenIds;std::unordered_set<std::string>seenPaths;
 for(size_t at=0;at<body.size();){
  auto end=body.find(';',at);if(end==std::string::npos)end=body.size();
  auto item=body.substr(at,end-at);
  auto a=item.find(','),b=a==std::string::npos?a:item.find(',',a+1);
  if(a==std::string::npos||b==std::string::npos||item.find(',',b+1)!=std::string::npos||out.size()==65536)return false;
  auto path=item.substr(0,a),id=item.substr(a+1,b-a-1),number=item.substr(b+1);
  char*tail=nullptr;double before=strtod(number.c_str(),&tail);char scalar[64];
  snprintf(scalar,sizeof(scalar),"%.17g",before);
  double target=before+delta;
  if(tail==number.c_str()||*tail||number!=scalar||
     !part_geometry::admissiblePosition(before,slip)||!part_geometry::admissiblePosition(target,slip))return false;
  if(path.empty()||id.empty()||path.find(':')!=path.npos||id.find(':')!=id.npos)return false;
  Spec spec;
  auto selector="part_path="+path+":part_id="+id;
  if(!midiNoteReadArgument(selector.c_str(),&spec.request.part)||
     !spec.request.part.hasPartId||!spec.request.part.hasPartPath||!spec.request.part.partId)return false;
  if(!seenPaths.insert(path).second || !seenIds.insert(spec.request.part.partId).second)return false;
  spec.path=std::move(path);
  spec.request.hasStart=true;
  spec.request.start=target;
  spec.expectedStart=before;
  spec.delta=delta;
  spec.move=!slip;
  spec.slip=slip;
  out.push_back(std::move(spec));
  if(end==body.size())break;
  at=end+1;if(at==body.size())return false;
 }
 return !out.empty();
}
struct GraphIndex{
 struct Value{
  uintptr_t container=0;double start=0,end=0,origin=0,nativeStart=0,nativeLength=0,offset=0;
  const NormalLeftFrame*anchor=nullptr;
  const part_geometry::Peer*peer=nullptr;
  const NormalLeftFrame* materialize(NormalLeftFrame&out)const{
   if(anchor)return anchor;
   return peer&&part_geometry::boundedPeer(peer->frame,out)?&out:nullptr;
  }
 };
 std::unordered_map<uintptr_t,Value> ids;
 std::unordered_map<uintptr_t,std::vector<uintptr_t>> sharing;
 bool complete=true;
 GraphIndex(const part_geometry::Frame&g){
  auto add=[&](uintptr_t id,uintptr_t data,const auto&row,const part_geometry::Peer*peer){
    if(!ids.emplace(id,Value{data,row.part.all.partStart,row.end,row.contentOrigin,row.part.nativeStart,
                    row.part.nativeLength,row.offset,peer?nullptr:&g,peer}).second)complete=false;
    sharing[data].push_back(id);
  };
  ids.reserve(g.peers.size()+1);sharing.reserve(g.peers.size()+1);
  add(g.part.all.partId,g.container,g,nullptr);
  for(const auto&p:g.peers)add(p.id,p.container,p.frame,&p);
 }
 const Value*of(uintptr_t id)const{auto i=ids.find(id);return i==ids.end()?nullptr:&i->second;}
};
static NormalLeftPlan plan(const Spec&s,BridgeUnknown*g,BridgeUnknown*parent,const unsigned char*h,double at){
 if(s.move||s.slip){auto old=part_geometry::action;part_geometry::action=s.slip?part_geometry::Action::Slip:part_geometry::Action::Move;auto p=part_geometry::plan(g,parent,h,at);part_geometry::action=old;return p;}
 if(s.normalLeft)return planNativeNormalLeft(g,parent,h,at);
 if(s.right)return planSizingMovesRight(g,parent,h,at);
 auto p=planNativeNormalLeft(g,parent,h,at);if(p.available)p.nativeOffset=p.beforeNativeOffset;return p;
}
// Only Submit changes the project. Keep construction and all allocation /
 // queue calls outside the guarded read windows. Every row retains both
 // interfaces until cleanup. No window messages are pumped between phases.
static bool prepareSetter(Spec&s,const MidiCensusFind&find,const unsigned char*h){
 auto*g=find.event;
 if(!s.move&&!s.slip)return true;
 void*vt=nullptr,*setter=nullptr;
 if(!nativePointerAt(g,0,&vt)||vt!=h+0x5f3fd10)return false;
 if(s.move){
  void*durationSetter=nullptr;
  if(!midiNoteTimeBinary(h)||!nativePointerAt(vt,21*8,&setter)||setter!=h+0x31a8e30||
     !nativePointerAt(vt,23*8,&durationSetter)||durationSetter!=h+0x31a90d0)return false;
  s.commandValue=s.staged.canonicalStart;
 }else{
  if(!nativePointerAt(vt,27*8,&setter)||setter!=h+0x31a9670)return false;
  using Get=double(*)(void*,void*);
  s.commandValue=slot<Get>(g,20)(g,find.parentContext)-s.staged.canonicalStart;
 }
 s.setter=setter;
 return std::isfinite(s.commandValue);
}
// privateAggregate established mode-zero primary and edit identity for this
// held aggregate. Read the live mode and row again at every enqueue. This
// copy is guarded and uncached, including after a failed call.
static bool stillPrivateMode(BridgeUnknown*edit,const unsigned char*h){
 void*vt=nullptr;int mode=-1;
 return nativeGuardedCopy(&vt,edit,sizeof(vt))&&vt==h+0x61d3c30&&
        nativeGuardedCopy(&mode,(unsigned char*)edit+0x10,sizeof(mode))&&mode==0;
}
static bool enqueuePrepared(Spec&s,const MidiCensusFind&find,BridgeUnknown*edit,const unsigned char*h){
 auto*g=find.event; auto*parent=find.parentContext;
 if(!s.move&&!s.slip){
  const auto at=s.planned.canonicalStart;
  if(s.normalLeft)s.staged=stageNativeNormalLeft(g,parent,edit,h,at,&s.staged);
  else if(s.right)s.staged=stageSizingMovesRight(g,parent,edit,h,at,&s.staged);
  else s.staged=stageSizingMovesLeft(g,parent,edit,h,at,&s.staged);
  return s.staged.available&&s.staged.queued&&part_geometry::pgPlansSameNative(s.planned,s.staged);
 }
 auto&r=s.staged;
 void*vt=nullptr,*fn=nullptr;double raw[3]{};
 if(!s.setter||!stillPrivateMode(edit,h)||!nativeGuardedCopy(&vt,g,sizeof(vt))||vt!=h+0x5f3fd10||
    !nativeGuardedCopy(&fn,(unsigned char*)vt+(s.move?21:27)*8,sizeof(fn))||fn!=s.setter||
    !nativeGuardedCopy(raw,(unsigned char*)g+0x20,sizeof(raw))||
    raw[0]!=r.beforeNativeOffset||raw[1]!=r.beforeNativeStart||raw[2]!=r.beforeNativeLength){
  r.error="part_or_private_queue_changed_before_setter";return false;
 }
 using Setter=Result(*)(void*,void*,double,void*);
 r.queued=((Setter)s.setter)(g,parent,s.commandValue,edit)==OK;
 r.available=r.queued&&stillPrivateMode(edit,h);
 r.error=r.available?nullptr:"native_Part_geometry_setter_rejected_or_mode_changed";
 return r.available;
}
// Exact aggregate primary layout from3139380 mode0 queue,313b730 destructor,
// and3968e70 Release: only edit plus this QI may retain this private aggregate.
// A foreign preexisting macro is never consumed by this batch.
static bool privateAggregate(BridgeUnknown*edit,const unsigned char*h,bool empty){
 auto primary=normalLeftPrimary(edit,h);if(!primary)return false;
 uintptr_t vt=0,macro=0;int refs=0,mode=-1;
 bool ok=(uintptr_t)primary+0x10==(uintptr_t)edit&&nativeWindowContextRead((uintptr_t)primary,&vt,8)&&vt==(uintptr_t)h+0x61d3b68&&nativeWindowContextRead((uintptr_t)primary+8,&refs,4)&&refs==2&&nativeWindowContextRead((uintptr_t)primary+0x20,&mode,4)&&mode==0&&nativeWindowContextRead((uintptr_t)primary+0x28,&macro,8)&&(empty?!macro:macro!=0);
 primary->release();return ok;
}
static bool noChange(const Spec&s){auto&p=s.planned;return s.slip?p.nativeOffset==p.beforeNativeOffset:s.right?p.nativeLength==p.beforeNativeLength&&p.nativeOffset==p.beforeNativeOffset:p.nativeStart==p.beforeNativeStart;}
static bool planMatchesBefore(const Spec&s,const GraphIndex&graph){
 auto n=graph.of(s.request.part.partId);auto&p=s.planned;
 return n&&(!s.normalLeft||(n->start==s.expectedStart&&n->end==s.expectedEnd))&&(!s.move||n->start==s.expectedStart)&&
        (!s.slip||n->origin==s.expectedStart)&&p.available&&p.target==s.request.part.partId-0x20&&
        p.beforeNativeStart==n->nativeStart&&p.beforeNativeLength==n->nativeLength&&p.beforeNativeOffset==n->offset&&
        p.beforeCanonicalEnd==n->end&&p.beforeContentOrigin==n->origin;
}
// Use each existing real single-target music predicate with an empty peer view;
// the outer graph then verifies every other Part, including shared peers.
static bool targetEffect(const NormalLeftFrame&before,uintptr_t bc,const NormalLeftFrame&after,uintptr_t ac,const Spec&s){
 if(s.normalLeft)return bc==ac&&normalLeftEffect(before,after,s.staged);
 static part_geometry::Frame b,a;static_cast<NormalLeftFrame&>(b)=before;static_cast<NormalLeftFrame&>(a)=after;b.container=bc;a.container=ac;b.peers.clear();a.peers.clear();
 auto saved=part_geometry::action;part_geometry::action=s.slip?part_geometry::Action::Slip:s.move?part_geometry::Action::Move:s.right?part_geometry::Action::SizeRight:part_geometry::Action::SizeLeft;
 bool ok=part_geometry::effect(b,a,s.staged);part_geometry::action=saved;return ok;
}
static bool effect(const part_geometry::Frame&before,const part_geometry::Frame&after,const std::vector<Spec>&specs,const char**why=nullptr){
 auto fail=[&](const char*s){if(why)*why=s;return false;};
 if(before.part.all.partId!=after.part.all.partId||before.peers.size()!=after.peers.size())return fail("complete_MIDI_Part_graph_membership_changed");
 GraphIndex left(before),right(after);
 if(!left.complete||!right.complete)return fail("nonunique_Part_identity");
 std::unordered_map<uintptr_t,const Spec*> targets;
 for(const auto&s:specs)if(!left.of(s.request.part.partId)||!targets.emplace(s.request.part.partId,&s).second)
   return fail("selected_Part_missing_from_complete_before_graph");
 auto boundedBefore=std::make_unique<NormalLeftFrame>(),boundedAfter=std::make_unique<NormalLeftFrame>();
 for(const auto&item:left.ids){
  const auto id=item.first;const auto&b=item.second;auto a=right.of(id);
  if(!a||b.container!=a->container)return fail("Part_identity_or_container_changed");
  auto target=targets.find(id);
  if(target!=targets.end()){
   auto old=b.materialize(*boundedBefore);auto now=a->materialize(*boundedAfter);
   if(!old||!now||!targetEffect(*old,b.container,*now,a->container,*target->second))
    return fail("selected_Part_geometry_native_content_or_typed_CCshape_changed");
  }else if(!b.peer||!a->peer){
   if(!b.anchor||!a->anchor||!normalLeftFramesEqual(*b.anchor,*a->anchor))return fail("unselected_Part_complete_frame_changed");
   if(before.priorityKnown!=after.priorityKnown||before.priority!=after.priority)return fail("unselected_Part_layer_changed");
  }else{
   if(!normalLeftFramesEqual(b.peer->frame,a->peer->frame))return fail("unselected_Part_complete_frame_changed");
   if(b.peer->priorityKnown!=a->peer->priorityKnown||b.peer->priority!=a->peer->priority)return fail("unselected_Part_layer_changed");
  }
 }
 if(why)*why=nullptr;return true;
}
}

static void editMidiPartsGeometryBatch(FILE*f,unsigned long long requestId,const char*arg,bool moveByDelta,bool slipByDelta=false){
 using namespace part_geometry_batch;using namespace part_geometry;
 unsigned pid=0;uintptr_t root=0;std::vector<Spec>specs;
 if(!((slipByDelta||moveByDelta)?parseDelta(arg,pid,root,specs,slipByDelta):parse(arg,pid,root,specs))||pid!=GetCurrentProcessId()){controlError(f,"explicit_unique_fresh_Part_geometry_targets_required");return;}
 NATIVE_ACTIVATION_RUNTIME runtime;auto registryBefore=runtime.snapshot();auto broker=runtime.brokerRoot();auto registryAfter=runtime.snapshot();
 if(!nativeActivationSameRegistry(registryBefore,registryAfter)||!runtime.brokerAvailable()||broker!=registryBefore.activeRoot||broker!=root||collectNativeOrdinaryEditPending().any()){controlError(f,"stable_expected_active_root_and_pending0_required");return;}
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);using Lookup=Result(*)(void*,const unsigned char*,void**);using Mode=Result(*)(void*,int);using Submit=void(*)(void*,void*,const wchar_t*);
 auto h=(const unsigned char*)GetModuleHandleW(nullptr);auto p=currentProjectOwned();BridgeUnknown*edit=nullptr,*previousRef=nullptr,*projectRef=nullptr,*partRef=nullptr,*historyRef=nullptr;
 std::vector<std::unique_ptr<Held>>held;void*history=nullptr,*previous=nullptr;const char*error=nullptr;bool submitted=false;unsigned queued=0;
 auto cleanup=[&](){if(projectRef)projectRef->release();if(partRef)partRef->release();if(historyRef)historyRef->release();if(previousRef)previousRef->release();if(edit)edit->release();held.clear();if(p)p->release();};
 auto fail=[&](const char*why){fputs("\"ok\":false,\"error\":",f);jsonString(f,why);fprintf(f,",\"submitted\":%s,\"requested_target_count\":%zu,\"queued_commands\":%u,\"native_submit_count\":%u,\"automatic_retry\":false,\"compensating_Undo_called\":false,\"unsubmitted_aggregate_released_on_exit\":%s}",submitted?"true":"false",specs.size(),queued,submitted?1:0,submitted?"false":"true");cleanup();};
 if(!p||(uintptr_t)p!=root){fail("fresh_active_root_identity_required");return;}
 history=checkedProjectHistory(p,&error);if(!history||!partLengthHistoryTransitionBinary(history)||bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))){fail(error?error:"supported_ungrouped_history_required");return;}
 const bool takeRec=part_geometry::geometryInTake(history);   /* build 45: take -> content read-back */
 previous=bridge_edit::top<Entry>(history);if(previous){previousRef=partLengthRetainHistoryEntry(previous);if(!previousRef){fail("previous_history_pin_required");return;}}
 auto stable=[&](){auto current=currentProjectOwned();const char*why=nullptr;bool ok=current&&current==p&&checkedProjectHistory(current,&why)==history&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)));if(current)current->release();return ok;};
 // Resolve and retain every target before planning or queuing any command.
 LARGE_INTEGER freq{},stamp{}; QueryPerformanceFrequency(&freq);QueryPerformanceCounter(&stamp);
 auto phaseUs=[&](){LARGE_INTEGER now{};QueryPerformanceCounter(&now);
  auto value=freq.QuadPart?(now.QuadPart-stamp.QuadPart)*1000000LL/freq.QuadPart:0LL;stamp=now;return value;};
 std::vector<midi_batch_bind::Row> batch;batch.reserve(specs.size());
 for(const auto&s:specs){
  const auto&part=s.request.part;
  if(!part.hasPartPath||part.partPathLength<=0||part.partPathLength>midiPartResolveMaxDepth){
   fail("fresh_Part_path_identity_membership_mismatch");return;
  }
  held.push_back(std::make_unique<Held>());
  batch.push_back({part.partId,std::vector<unsigned>(part.partPath,part.partPath+part.partPathLength),&held.back()->find});
 }
 if(!midi_batch_bind::bind(p,h,batch)){fail("fresh_Part_path_identity_membership_mismatch");return;}
 auto bindUs=phaseUs();
 uintptr_t anchor=specs[0].request.part.partId;
 if(!capture(p,anchor,h,part_geometry::nlBefore)){fail("complete_bounded_MIDI_project_graph_required");return;}
 projectRef=nlPinProject(p);partRef=nlPinPart(held[0]->find.event,h);historyRef=nlPinHistory(history,h);
 if(!projectRef||!partRef||!historyRef){fail("project_anchor_and_history_pins_required");return;}
 GraphIndex original(part_geometry::nlBefore);
 if(!original.complete){fail("nonunique_Part_identity");return;}
 auto beforeUs=phaseUs();long long planUs=0,openUs=0,queueUs=0,checkUs=0;
 // The tested phase engine cannot acquire the aggregate or queue anything
 // until all original plans are available; no internal retry or Submit.
 const char*phaseError=nullptr;
 auto validateAll=[&](bool canonical){
  bool valid=false;
  auto window=[&](){
   NativeRegionCacheScope regions;
   for(size_t row=0;row<specs.size();++row){
    auto&s=specs[row];auto&find=held[row]->find;
    auto&out=canonical?s.staged:s.planned;
    out=part_geometry_batch::plan(s,find.event,find.parentContext,h,canonical?s.planned.canonicalStart:s.request.start);
    if(!canonical){
     if(!planMatchesBefore(s,original)||noChange(s)){
      phaseError=out.error?out.error:noChange(s)?"whole_batch_refuses_no_change_target":"target_plan_disagrees_with_before_graph";return;
     }
    }else if(!pgPlansSameNative(s.planned,out)||!prepareSetter(s,find,h)){
     phaseError=out.error?out.error:"requested_and_canonical_native_plan_disagree";return;
    }
   }
   valid=true;
  };
  const auto savedAction=part_geometry::action;
  bool success=nativeGuardedWindow(window,"geometry_batch_all_retained_targets")&&valid;
  part_geometry::action=savedAction;
  return success;
 };
 bool prepared=sizingBatchPrepare((unsigned)specs.size(),
  [&](unsigned i){return i!=0||validateAll(false);},
  [&](){planUs=phaseUs();if(!stable()||bridge_edit::top<Entry>(history)!=previous){phaseError="active_project_or_history_changed_after_planning";return false;}if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&edit)!=OK||!edit||slot<Mode>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,h)||!privateAggregate(edit,h,true)){phaseError="one_exclusive_empty_mode0_aggregate_required";return false;}openUs=phaseUs();return true;},
  [&](unsigned i){
   if(i==0&&!validateAll(true))return false;
   auto&s=specs[i];bool ok=enqueuePrepared(s,held[i]->find,edit,h);
   if(s.staged.queued)++queued;
   if(!ok)phaseError=s.staged.error?s.staged.error:"requested_and_staged_native_plan_disagree";
   return ok;
  },
  [&](){queueUs=phaseUs();bool ok=capture(p,anchor,h,part_geometry::nlQueued)&&same(part_geometry::nlBefore,part_geometry::nlQueued)&&stable()&&bridge_edit::top<Entry>(history)==previous&&queued==specs.size()&&privateAggregate(edit,h,false);if(!ok)phaseError="whole_graph_precommit_or_native_queue_count_failed";checkUs=phaseUs();return ok;});
 if(!prepared||part_geometry::nlSerial==~0ULL){fail(phaseError?phaseError:"batch_phase_or_serial_failed");return;}
 wchar_t label[256]={};swprintf_s(label,L"Codex Part geometry batch %lu %llu %llu",GetCurrentProcessId(),requestId,++part_geometry::nlSerial);
 action=slipByDelta?Action::SlipBatch:moveByDelta?Action::MoveBatch:Action::SizeBatch;bridge_edit::submit(edit,p,label);submitted=true; // exactly one native Submit
 void*top=bridge_edit::top<Entry>(history);bool owned=stable()&&top&&top!=previous&&supportedHistoryEntry(top)&&partLengthHistoryEntryState(top,1)&&ownedHistoryLabel(top,label);
 auto submitUs=phaseUs();bool read=capture(p,anchor,h,part_geometry::nlAfter);auto afterUs=phaseUs();const char*effectError=nullptr;bool verified=read&&part_geometry_batch::effect(part_geometry::nlBefore,part_geometry::nlAfter,specs,&effectError);
 owned=owned&&stable()&&bridge_edit::top<Entry>(history)==top&&partLengthHistoryEntryState(top,1)&&ownedHistoryLabel(top,label);
 auto entryRef=owned?partLengthRetainHistoryEntry(top):nullptr;bool ownedPinned=owned&&entryRef;auto&r=receipt;
 clearReceipt();r.batch=true;r.slipRequest=slipByDelta?requestId:0;r.requireAfterCompleteForUndo=moveByDelta||slipByDelta||specs[0].normalLeft;for(auto&s:specs)r.batchTargets.push_back(s.request.part.partId);
 r.project=(uintptr_t)p;r.history=(uintptr_t)history;r.part=anchor;r.entry=(uintptr_t)top;r.previous=(uintptr_t)previous;r.projectRef=projectRef;projectRef=nullptr;r.partRef=partRef;partRef=nullptr;r.historyRef=historyRef;historyRef=nullptr;
 if(owned){r.entryRef=entryRef;r.previousRef=previousRef;previousRef=nullptr;r.before=part_geometry::nlBefore;r.afterComplete=read;if(read)r.after=part_geometry::nlAfter;r.applied=ownedPinned;r.unowned=!ownedPinned;r.verified=verified&&ownedPinned&&(!previous||r.previousRef);wcscpy_s(r.label,label);}else r.unowned=true;
 fprintf(f,"\"ok\":%s,\"submitted\":true,\"native_submit_count\":1,\"single_native_transaction\":true,\"queued_commands\":%u,\"upfront_planned_target_count\":%zu,\"precommit_complete_graph_unchanged\":true,\"history_ownership\":%s,\"entry_pin_succeeded\":%s,\"complete_after_graph\":%s,\"effect_verified\":%s,\"undo_available\":%s,\"recovery_only_receipt\":%s,\"unowned_submission\":%s,\"complete_MIDI_Part_count\":%zu,\"UI_selection_used\":false,\"automatic_retry\":false,\"effect_failure_domain\":",(ownedPinned||takeRec)&&verified?"true":"false",queued,specs.size(),ownedPinned?"true":"false",ownedPinned?"true":"false",read?"true":"false",verified?"true":"false",(!takeRec&&r.applied&&(!(moveByDelta||slipByDelta||specs[0].normalLeft)||r.afterComplete))?"true":"false",r.applied&&!r.verified?"true":"false",r.unowned?"true":"false",part_geometry::nlBefore.peers.size()+1);jsonString(f,effectError);
 if(specs[0].normalLeft)fputs(",\"semantic_action\":\"multi_Part_normal_left_boundary\",\"stored_outside_and_crossing_events\":\"preserved\",\"absolute_content_positions\":\"unchanged\",\"right_edges\":\"unchanged\",\"UI_selected_set_used\":false",f);
 if(moveByDelta)fprintf(f,",\"semantic_action\":\"multi_Part_move_by_project_start_delta\",\"requested_common_delta_seconds\":%.17g,\"stored_local_event_coordinates_and_lengths\":\"unchanged\",\"constant_child_seconds_shift_promised\":false",specs[0].delta);
 if(slipByDelta)fprintf(f,",\"mutation_request_id\":\"%llu\",\"independent_fresh_readback\":%s",requestId,read?"true":"false");
 if(slipByDelta)fprintf(f,",\"semantic_action\":\"multi_Part_slip_by_project_content_origin_delta\",\"requested_common_delta_seconds\":%.17g,\"Part_boundaries\":\"unchanged\",\"stored_local_event_coordinates_and_lengths\":\"unchanged\",\"constant_child_seconds_shift_promised\":false",specs[0].delta);
 fputs(",\"targets\":[",f);
 GraphIndex finalIndex(read?part_geometry::nlAfter:part_geometry::nlBefore);
 const auto layersBefore=part_geometry::layers(part_geometry::nlBefore);const auto layersAfter=read?part_geometry::layers(part_geometry::nlAfter):part_geometry::LayerView{};
 for(size_t i=0;i<specs.size();++i){auto&s=specs[i];if(i)fputc(',',f);auto b=original.of(s.request.part.partId);auto a=read?finalIndex.of(s.request.part.partId):nullptr;
  if(s.slip){fprintf(f,"{\"part_id\":\"%llx\",\"part_path\":\"%s\",\"position_role\":\"Part_content_origin\",\"expected_before_content_origin_seconds\":%.17g,\"requested_content_origin_seconds\":%.17g,\"canonical_factory_input_seconds\":%.17g,\"planned_native_offset\":%.17g,\"accepted_content_origin_seconds\":",(unsigned long long)s.request.part.partId,s.path.c_str(),s.expectedStart,s.request.start,s.planned.canonicalStart,s.planned.nativeOffset);if(a)fprintf(f,"%.17g,\"accepted_delta_seconds\":%.17g,\"accepted_minus_requested_seconds\":%.17g",a->origin,a->origin-s.expectedStart,a->origin-s.request.start);else fputs("null,\"accepted_delta_seconds\":null,\"accepted_minus_requested_seconds\":null",f);}
  else if(s.move){fprintf(f,"{\"part_id\":\"%llx\",\"part_path\":\"%s\",\"position_role\":\"Part_start\",\"expected_before_start_seconds\":%.17g,\"requested_start_seconds\":%.17g,\"canonical_factory_input_seconds\":%.17g,\"planned_native_start\":%.17g,\"preserved_native_length\":%.17g,\"preserved_native_offset\":%.17g,\"accepted_start_seconds\":",(unsigned long long)s.request.part.partId,s.path.c_str(),s.expectedStart,s.request.start,s.planned.canonicalStart,s.planned.nativeStart,s.planned.nativeLength,s.planned.nativeOffset);if(a)fprintf(f,"%.17g,\"accepted_delta_seconds\":%.17g,\"accepted_minus_requested_seconds\":%.17g",a->start,a->start-s.expectedStart,a->start-s.request.start);else fputs("null,\"accepted_delta_seconds\":null,\"accepted_minus_requested_seconds\":null",f);}
  else{
  fprintf(f,"{\"part_id\":\"%llx\",\"part_path\":\"%s\",\"side\":\"%s\",\"requested_boundary_project_seconds\":%.17g,\"canonical_factory_input_seconds\":%.17g,\"command_flags\":%u,\"planned_native_start\":%.17g,\"planned_native_length\":%.17g,\"planned_native_content_offset\":%.17g,\"before_boundary_project_seconds\":%.17g,\"accepted_boundary_project_seconds\":",(unsigned long long)s.request.part.partId,s.path.c_str(),s.normalLeft?"normal_left":s.right?"right":"left",s.request.start,s.planned.canonicalStart,s.staged.commandFlags,s.staged.nativeStart,s.staged.nativeLength,s.staged.nativeOffset,s.right?b->end:b->start);
  if(a)fprintf(f,"%.17g,\"accepted_minus_requested_seconds\":%.17g",s.right?a->end:a->start,(s.right?a->end:a->start)-s.request.start);else fputs("null,\"accepted_minus_requested_seconds\":null",f);
  }
  {const auto*lb=layersBefore.of(s.request.part.partId);const auto*la=read?layersAfter.of(s.request.part.partId):nullptr;   // build 50: the Part's layer (event priority +0x70)
   fputs(",\"layer_before\":",f);if(lb)part_layer::emit(f,*lb);else fputs("null",f);fputs(",\"layer_after\":",f);if(la)part_layer::emit(f,*la);else fputs("null",f);
   const bool landing=la&&la->known&&la->sameStart>0;const bool changed=lb&&la&&lb->known&&la->known&&lb->priority!=la->priority;
   fprintf(f,",\"equal_start_landing\":%s,\"layer_set_by_host\":%s,\"equal_start_order_verified_by_layer\":%s",la?(landing?"true":"false"):"null",(lb&&la)?(changed?"true":"false"):"null",landing?(la->front||la->equalPriority==0?"true":"false"):"null");}
  fputs(",\"same_container_other_Part_ids\":[",f);bool comma=false;
  const auto group=original.sharing.find(b->container);
  if(group!=original.sharing.end())for(auto id:group->second)if(id!=s.request.part.partId){
   if(comma)fputc(',',f);fprintf(f,"\"%llx\"",(unsigned long long)id);comma=true;
  }
  fputs("]}",f);
 }
 fputc(']',f);
 fprintf(f,",\"geometry_us\":{\"bind\":%lld,\"before\":%lld,\"plan\":%lld,\"acquire\":%lld,\"queue\":%lld,\"precommit\":%lld,\"submit\":%lld,\"after\":%lld,\"result\":%lld}",
         bindUs,beforeUs,planUs,openUs,queueUs,checkUs,submitUs,afterUs,phaseUs());
 if(takeRec){
  part_geometry::settleRecordedGeometry(f,read,verified);
  fputs(",\"history_controls\":\"Cubase_recording_history\"}",f);cleanup();return;
 }
 fputs(",\"history_controls\":\"existing_owned_geometry_Undo_Redo_retain_whole_graph\",\"nested_NoteExpression_playback_persistence\":\"unassessed\"}",f);cleanup();
}

static void sizeMidiPartsMovesContents(FILE*f,unsigned long long id,const char*arg){editMidiPartsGeometryBatch(f,id,arg,false);}
static void moveMidiPartsByDelta(FILE*f,unsigned long long id,const char*arg){editMidiPartsGeometryBatch(f,id,arg,true);}

static void slipMidiPartsByDelta(FILE*f,unsigned long long id,const char*arg){editMidiPartsGeometryBatch(f,id,arg,false,true);}


// ---- Build 50: MIDI Part layers (Edit > Move to Front / Move to Back on Parts) -----------------------------------
// set_midi_parts_layer:expected_pid=<pid>:expected_root=<hex>:layer=to_front|to_back:parts=<path>,<id>[;<path>,<id>...]
// The host's own MPriorityCommand per Part (ctor 0x3173460: event = Part primary, container = the Part's context owner
// -- what the Part Move command receives --, priority = container MaxPrio+1 / MinPrio-1), queued in one private mode0
// aggregate, one Submit, one History entry; joins a transaction like the other Part batch ops. Before any host call:
// whole-function pins, Part primary/priority accessor pins, the container vtable must be MPartNode or MAudioPart with
// the MDataNode-family slots (R73), and the bridge must not be tainted. The allocator runs under the shared fault
// filter. Verified by an independent after-capture of every Part: every frame bit-identical, every other Part's
// priority unchanged, each target's priority = the queued one and above (to_front) / below (to_back) every other Part
// of its track. Overlapping MIDI Parts all play (audible:"all"); the layer orders them on screen and for Move/Size.
namespace part_layer_op {
struct Target{std::string path;uintptr_t id=0;MidiNoteReadArgument sel;uintptr_t owner=0,ownerVt=0,primary=0;char ownerClass[48]{};int before=0,queued=0;bool queuedOk=false;};
static bool parse(const char*arg,unsigned&pid,uintptr_t&root,bool&front,std::vector<Target>&out){
 /*R78 (build 51): was 3,500 bytes (~150 Parts); now the dynamic-wire ceiling*/if(!arg||strlen(arg)>=bridge_ceiling::kWireBytes||strpbrk(arg," \t\r\n"))return false;unsigned long long token=0;char kind[16]{};int used=0;
 if(sscanf_s(arg,"expected_pid=%u:expected_root=%llx:layer=%15[a-z_]:parts=%n",&pid,&token,kind,(unsigned)sizeof(kind),&used)!=3||!used||!pid||!token)return false;
 if(!strcmp(kind,"to_front"))front=true;else if(!strcmp(kind,"to_back"))front=false;else return false;
 char prefix[160];snprintf(prefix,sizeof(prefix),"expected_pid=%u:expected_root=%llx:layer=%s:parts=",pid,token,kind);if(strncmp(arg,prefix,strlen(prefix))||strlen(prefix)!=(size_t)used)return false;root=(uintptr_t)token;
 std::string body=arg+used;if(body.empty())return false;std::unordered_set<std::string>paths;std::unordered_set<uintptr_t>ids;   // R78: O(1) duplicate check
 for(size_t at=0;at<body.size();){auto end=body.find(';',at);if(end==std::string::npos)end=body.size();auto item=body.substr(at,end-at);auto c=item.find(',');
  if(c==std::string::npos||item.find(',',c+1)!=std::string::npos)return false;auto path=item.substr(0,c),id=item.substr(c+1);
  if(path.empty()||id.empty()||path.find(':')!=path.npos||id.find(':')!=id.npos||out.size()>=(size_t)bridge_ceiling::kProjectNodes)return false;Target x;auto selector="part_path="+path+":part_id="+id;
  if(!midiNoteReadArgument(selector.c_str(),&x.sel)||!x.sel.hasPartId||!x.sel.hasPartPath||!x.sel.partId)return false;
  if(!paths.insert(path).second||!ids.insert(x.sel.partId).second)return false;x.path=path;x.id=x.sel.partId;out.push_back(std::move(x));
  if(end==body.size())break;at=end+1;if(at==body.size())return false;}
 return !out.empty();
}
static bool readNative(uintptr_t a,void*o,size_t n){return nativeWindowContextRead(a,o,n);}
static int allocateRaw(const unsigned char*h,bool front,uintptr_t owner){using Prio=int(*)(void*);return ((Prio)(h+(front?0x318d700:0x318d850)))((void*)owner);}
static bool allocate(const unsigned char*h,bool front,uintptr_t owner,int*out){__try{*out=allocateRaw(h,front,owner);return true;}__except(bridge_edit::sehFilter(GetExceptionInformation(),"part_priority_allocator")){return false;}}
// Each target above (to_front) / below (to_back) every NON-target Part of its own track, at its queued priority.
static bool ordered(const part_geometry::Frame&g,const std::vector<Target>&targets,bool front,const char**why){
 struct R{uintptr_t id;std::string track;int prio;bool known;};std::vector<R>rows;auto add=[&](uintptr_t id,const std::vector<unsigned>&path,int prio,bool known){rows.push_back({id,part_layer::trackOfVec(path),prio,known&&!path.empty()});};
 add(g.part.all.partId,g.path,g.priority,g.priorityKnown);for(auto&p:g.peers)add(p.id,p.path,p.priority,p.priorityKnown);
 std::unordered_set<uintptr_t>targetIds;for(auto&t:targets)targetIds.insert(t.id);auto isTarget=[&](uintptr_t id){return targetIds.count(id)!=0;};   // R78
 std::unordered_map<uintptr_t,const R*>byId;for(auto&r:rows)byId[r.id]=&r;std::unordered_map<std::string,std::vector<const R*>>byTrack;for(auto&r:rows)byTrack[r.track].push_back(&r);
 for(auto&t:targets){auto found=byId.find(t.id);const R*me=found==byId.end()?nullptr:found->second;if(!me||!me->known){*why="target_Part_priority_unreadable_after";return false;}if(me->prio!=t.queued){*why="target_Part_priority_not_the_queued_one";return false;}
  for(const R*rp:byTrack[me->track]){const R&r=*rp;if(r.id!=t.id&&!isTarget(r.id)&&(!r.known||(front?r.prio>=me->prio:r.prio<=me->prio))){*why=front?"target_Part_not_above_its_track":"target_Part_not_below_its_track";return false;}}}
 return true;
}
static bool effect(const part_geometry::Frame&b,const part_geometry::Frame&a,const std::vector<Target>&targets,bool front,const char**why){
 if(b.part.all.partId!=a.part.all.partId||b.peers.size()!=a.peers.size()){*why="complete_MIDI_Part_graph_membership_changed";return false;}
 std::unordered_set<uintptr_t>targetIds;for(auto&t:targets)targetIds.insert(t.id);auto isTarget=[&](uintptr_t id){return targetIds.count(id)!=0;};
 std::unordered_map<uintptr_t,const part_geometry::Peer*>afterPeers;afterPeers.reserve(a.peers.size());for(auto&q:a.peers)afterPeers.emplace(q.id,&q);
 if(b.container!=a.container||!normalLeftFramesEqual(b,a)){*why="Part_frame_changed";return false;}
 if(!isTarget(b.part.all.partId)&&(b.priorityKnown!=a.priorityKnown||b.priority!=a.priority)){*why="unselected_Part_layer_changed";return false;}
 for(auto&x:b.peers){auto yi=afterPeers.find(x.id);const part_geometry::Peer*y=yi==afterPeers.end()?nullptr:yi->second;if(!y||y->container!=x.container||!normalLeftFramesEqual(x.frame,y->frame)){*why="Part_frame_changed";return false;}
  if(!isTarget(x.id)&&(x.priorityKnown!=y->priorityKnown||x.priority!=y->priority)){*why="unselected_Part_layer_changed";return false;}}
 return ordered(a,targets,front,why);
}
}
static void setMidiPartsLayer(FILE*f,unsigned long long requestId,const char*arg){
 using namespace part_layer_op;using namespace part_geometry;unsigned pid=0;uintptr_t root=0;bool front=true;std::vector<Target>targets;
 if(!part_layer_op::parse(arg,pid,root,front,targets)||pid!=GetCurrentProcessId()){controlError(f,"explicit_unique_fresh_Part_targets_and_layer_to_front_or_to_back_required");return;}
 NATIVE_ACTIVATION_RUNTIME runtime;auto registryBefore=runtime.snapshot();auto broker=runtime.brokerRoot();auto registryAfter=runtime.snapshot();
 if(!nativeActivationSameRegistry(registryBefore,registryAfter)||!runtime.brokerAvailable()||broker!=registryBefore.activeRoot||broker!=root||collectNativeOrdinaryEditPending().any()){controlError(f,"stable_expected_active_root_and_pending0_required");return;}
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);using Lookup=Result(*)(void*,const unsigned char*,void**);using Mode=Result(*)(void*,int);using Allocate=void*(*)(size_t);using PCtor=void*(*)(void*,void*,void*,int);using Queue=void(*)(void*,void*);
 auto h=(const unsigned char*)GetModuleHandleW(nullptr);auto p=currentProjectOwned();BridgeUnknown*edit=nullptr,*previousRef=nullptr,*projectRef=nullptr,*partRef=nullptr,*historyRef=nullptr;
 std::vector<std::unique_ptr<part_geometry_batch::Held>>held;void*history=nullptr,*previous=nullptr;const char*error=nullptr;bool submitted=false,hostCall=false;unsigned queued=0;
 auto cleanup=[&](){if(projectRef)projectRef->release();if(partRef)partRef->release();if(historyRef)historyRef->release();if(previousRef)previousRef->release();if(edit)edit->release();held.clear();if(p)p->release();};
 const Target*refusedContainer=nullptr;
 auto fail=[&](const char*why){fputs("\"ok\":false,\"error\":",f);jsonString(f,why);fprintf(f,",\"submitted\":%s,\"requested_target_count\":%zu,\"queued_commands\":%u,\"native_submit_count\":%u,\"host_priority_call_made\":%s,\"automatic_retry\":false,\"unsubmitted_aggregate_released_on_exit\":%s",submitted?"true":"false",targets.size(),queued,submitted?1:0,hostCall?"true":"false",submitted?"false":"true");
  if(refusedContainer){fprintf(f,",\"layer_container_vtable_rva\":\"%llx\",\"layer_container_class\":",(unsigned long long)(refusedContainer->ownerVt-(uintptr_t)h));if(refusedContainer->ownerClass[0])jsonString(f,refusedContainer->ownerClass);else fputs("null",f);fputs(",\"layer_containers_known\":[\"MPartNode\",\"MAudioPart\"]",f);}
  fputc('}',f);cleanup();};
 if(!p||(uintptr_t)p!=root){fail("fresh_active_root_identity_required");return;}
 if(bridge_edit::fault().any){fail("event_priority_refused_bridge_tainted");return;}
 if(!part_layer::commandProfile(readNative,(uintptr_t)h)||!partGeometryBinary(h)||!midiPartConcreteLayout(h)){fail("unsupported_Cubase_binary_for_Part_priority_command");return;}
 history=checkedProjectHistory(p,&error);if(!history||!partLengthHistoryTransitionBinary(history)||bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))){fail(error?error:"supported_ungrouped_history_required");return;}
 const bool takeRec=part_geometry::geometryInTake(history);
 previous=bridge_edit::top<Entry>(history);if(previous){previousRef=partLengthRetainHistoryEntry(previous);if(!previousRef){fail("previous_history_pin_required");return;}}
 auto stable=[&](){auto current=currentProjectOwned();const char*why=nullptr;bool ok=current&&current==p&&checkedProjectHistory(current,&why)==history&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)));if(current)current->release();return ok;};
 std::vector<midi_batch_bind::Row> group;group.reserve(targets.size());
 for(const auto&t:targets){
  if(!t.sel.hasPartPath||t.sel.partPathLength<=0||t.sel.partPathLength>midiPartResolveMaxDepth){
    fail("fresh_Part_path_identity_membership_mismatch");return;}
  held.push_back(std::make_unique<part_geometry_batch::Held>());
  group.push_back({t.id,std::vector<unsigned>(t.sel.partPath,t.sel.partPath+t.sel.partPathLength),&held.back()->find});
 }
 if(!midi_batch_bind::bind(p,h,group)){fail("fresh_Part_path_identity_membership_mismatch");return;}
 const uintptr_t anchor=targets[0].id;
 if(!capture(p,anchor,h,part_geometry::nlBefore)){fail("complete_bounded_MIDI_project_graph_required");return;}
 const auto layersBefore=layers(part_geometry::nlBefore);
 // R77 (build 51): a target that is already at the track top (to_front) / bottom (to_back) is skipped and reported, as
 // Cubase's Move to Front/Back does with a selection; only an all-no-op request is refused.
 std::vector<Target>noChange;{std::vector<Target>keep;std::vector<std::unique_ptr<part_geometry_batch::Held>>keepHeld;
  for(size_t i=0;i<targets.size();++i){const auto*L=layersBefore.of(targets[i].id);if(L&&L->known&&(front?L->trackTop:L->trackBottom))noChange.push_back(targets[i]);else{keep.push_back(targets[i]);keepHeld.push_back(std::move(held[i]));}}
  if(keep.empty()){fail(front?"already_front_layer_no_change":"already_back_layer_no_change");return;}
  targets.swap(keep);held.swap(keepHeld);}
 projectRef=nlPinProject(p);partRef=nlPinPart(held[0]->find.event,h);historyRef=nlPinHistory(history,h);if(!projectRef||!partRef||!historyRef){fail("project_anchor_and_history_pins_required");return;}
 const char*phaseError=nullptr;
 bool prepared=sizingBatchPrepare((unsigned)targets.size(),
  [&](unsigned i){auto&t=targets[i];const auto*L=layersBefore.of(t.id);if(!L||!L->known||!priorityIn(part_geometry::nlBefore,t.id,t.before)){phaseError="target_Part_priority_unreadable";return false;}
   if(front?L->trackTop:L->trackBottom){phaseError=front?"already_front_layer_no_change":"already_back_layer_no_change";return false;}
   auto context=probeMidiTimeContext(held[i]->find.parentContext,h);if(context.error||!context.owner_id){phaseError="formal_Part_parent_context_owner_required";return false;}
   t.owner=context.owner_id;t.primary=t.id-0x20;if(!nativeWindowContextRead(t.owner,&t.ownerVt,8)){phaseError="event_priority_container_unreadable";return false;}
   part_layer::containerClass(readNative,(uintptr_t)h,t.ownerVt,t.ownerClass,sizeof(t.ownerClass));
   if(!part_layer::knownContainer(readNative,(uintptr_t)h,t.ownerVt)){refusedContainer=&t;phaseError="event_priority_container_unrecognized";return false;}
   return true;},
  [&](){if(!capture(p,anchor,h,part_geometry::nlQueued)||!same(part_geometry::nlBefore,part_geometry::nlQueued)||!stable()||bridge_edit::top<Entry>(history)!=previous){phaseError="complete_before_graph_or_history_changed_after_planning";return false;}if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&edit)!=OK||!edit||slot<Mode>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,h)||!part_geometry_batch::privateAggregate(edit,h,true)){phaseError="one_exclusive_empty_mode0_aggregate_required";return false;}return true;},
  [&](unsigned i){auto&t=targets[i];uintptr_t vt=0;if(!nativeWindowContextRead(t.owner,&vt,8)||vt!=t.ownerVt||!part_layer::knownContainer(readNative,(uintptr_t)h,vt)){phaseError="event_priority_container_unrecognized";return false;}
   if(bridge_edit::fault().any){phaseError="event_priority_refused_bridge_tainted";return false;}
   int prio=0;hostCall=true;if(!allocate(h,front,t.owner,&prio)){phaseError="host_fault_in_event_priority_allocator_no_write_bridge_tainted";return false;}
   if(front?prio<=t.before:prio>=t.before){phaseError="event_priority_allocator_returned_no_new_layer";return false;}
   auto memory=((Allocate)(h+0x4ccb324))(0x40);if(!memory){phaseError="host_allocation_failed";return false;}auto cmd=((PCtor)(h+0x3173460))(memory,(void*)t.primary,(void*)t.owner,prio);
   uintptr_t cvt=0,target=0,owner=0;uint16_t flags=0;int stored=0;memcpy(&cvt,cmd,8);memcpy(&flags,(char*)cmd+0x20,2);memcpy(&target,(char*)cmd+0x28,8);memcpy(&owner,(char*)cmd+0x30,8);memcpy(&stored,(char*)cmd+0x38,4);
   if(cmd!=memory||cvt!=(uintptr_t)h+0x61d2a40||flags!=1||target!=t.primary||owner!=t.owner||stored!=prio){((BridgeUnknown*)memory)->release();phaseError="Part_priority_command_readback_mismatch";return false;}
   auto aggregate=normalLeftPrimary(edit,h);if(!aggregate||(uintptr_t)aggregate+0x10!=(uintptr_t)edit){if(aggregate)aggregate->release();((BridgeUnknown*)memory)->release();phaseError="edit_aggregate_primary_required";return false;}
   ((Queue)(h+0x3183740))(aggregate,cmd);aggregate->release();t.queued=prio;t.queuedOk=true;++queued;return true;},
  [&](){bool ok=capture(p,anchor,h,part_geometry::nlQueued)&&same(part_geometry::nlBefore,part_geometry::nlQueued)&&stable()&&bridge_edit::top<Entry>(history)==previous&&queued==targets.size()&&part_geometry_batch::privateAggregate(edit,h,false);if(!ok)phaseError="whole_graph_precommit_or_native_queue_count_failed";return ok;});
 if(!prepared||part_geometry::nlSerial==~0ULL){fail(phaseError?phaseError:"batch_phase_or_serial_failed");return;}
 wchar_t label[256]={};swprintf_s(label,L"Codex Part layer %lu %llu %llu",GetCurrentProcessId(),requestId,++part_geometry::nlSerial);
 action=Action::MoveBatch;bridge_edit::submit(edit,p,label);submitted=true;   // exactly one native Submit
 void*top=bridge_edit::top<Entry>(history);bool owned=stable()&&top&&top!=previous&&supportedHistoryEntry(top)&&partLengthHistoryEntryState(top,1)&&ownedHistoryLabel(top,label);
 bool read=capture(p,anchor,h,part_geometry::nlAfter);const char*effectError=nullptr;bool verified=read&&part_layer_op::effect(part_geometry::nlBefore,part_geometry::nlAfter,targets,front,&effectError);
 owned=owned&&stable()&&bridge_edit::top<Entry>(history)==top&&partLengthHistoryEntryState(top,1)&&ownedHistoryLabel(top,label);
 auto entryRef=owned?partLengthRetainHistoryEntry(top):nullptr;bool ownedPinned=owned&&entryRef;auto&r=receipt;
 clearReceipt();r.batch=true;r.requireAfterCompleteForUndo=true;for(auto&t:targets)r.batchTargets.push_back(t.id);
 r.project=(uintptr_t)p;r.history=(uintptr_t)history;r.part=anchor;r.entry=(uintptr_t)top;r.previous=(uintptr_t)previous;r.projectRef=projectRef;projectRef=nullptr;r.partRef=partRef;partRef=nullptr;r.historyRef=historyRef;historyRef=nullptr;
 if(owned){r.entryRef=entryRef;r.previousRef=previousRef;previousRef=nullptr;r.before=part_geometry::nlBefore;r.afterComplete=read;if(read)r.after=part_geometry::nlAfter;r.applied=ownedPinned;r.unowned=!ownedPinned;r.verified=verified&&ownedPinned&&(!previous||r.previousRef);wcscpy_s(r.label,label);}else r.unowned=true;
 fprintf(f,"\"ok\":%s,\"submitted\":true,\"native_submit_count\":1,\"single_native_transaction\":true,\"layer_action\":\"%s\",\"host_command\":\"MPriorityCommand (Edit > Move to %s)\",\"queued_commands\":%u,\"history_ownership\":%s,\"entry_pin_succeeded\":%s,\"complete_after_graph\":%s,\"effect_verified\":%s,\"undo_available\":%s,\"recovery_only_receipt\":%s,\"unowned_submission\":%s,\"complete_MIDI_Part_count\":%zu,\"every_Part_frame_bit_identical_required\":true,\"other_Part_priorities_unchanged_required\":true,\"audible\":\"all\",\"audible_source\":\"Cubase manual: overlapping MIDI Parts on one track all play\",\"host_allocator_seh_guarded\":true,\"UI_selection_used\":false,\"automatic_retry\":false,\"effect_failure_domain\":",
  (ownedPinned||takeRec)&&verified?"true":"false",front?"to_front":"to_back",front?"Front":"Back",queued,ownedPinned?"true":"false",ownedPinned?"true":"false",read?"true":"false",verified?"true":"false",!takeRec&&r.applied&&r.afterComplete?"true":"false",r.applied&&!r.verified?"true":"false",r.unowned?"true":"false",part_geometry::nlBefore.peers.size()+1);jsonString(f,effectError);
 const auto layersAfter=read?layers(part_geometry::nlAfter):LayerView{};
 fputs(",\"no_change_targets\":[",f);for(size_t i=0;i<noChange.size();++i)fprintf(f,"%s{\"part_id\":\"%llx\",\"part_path\":\"%s\",\"no_change\":\"%s\"}",i?",":"",(unsigned long long)noChange[i].id,noChange[i].path.c_str(),front?"already_front":"already_back");fputs("],\"targets\":[",f);
 for(size_t i=0;i<targets.size();++i){auto&t=targets[i];if(i)fputc(',',f);int after=0;const bool afterKnown=read&&priorityIn(part_geometry::nlAfter,t.id,after);
  fprintf(f,"{\"part_id\":\"%llx\",\"part_path\":\"%s\",\"layer_priority_before\":%d,\"layer_priority_queued\":%d,\"layer_priority_after\":",(unsigned long long)t.id,t.path.c_str(),t.before,t.queued);if(afterKnown)fprintf(f,"%d",after);else fputs("null",f);
  fprintf(f,",\"layer_container_ref\":\"%llx\",\"layer_container_vtable_rva\":\"%llx\",\"layer_container_verified\":true,\"layer_container_class\":",(unsigned long long)t.owner,(unsigned long long)(t.ownerVt-(uintptr_t)h));if(t.ownerClass[0])jsonString(f,t.ownerClass);else fputs("null",f);
  const auto*lb=layersBefore.of(t.id);const auto*la=read?layersAfter.of(t.id):nullptr;fputs(",\"layer_before\":",f);if(lb)part_layer::emit(f,*lb);else fputs("null",f);fputs(",\"layer_after\":",f);if(la)part_layer::emit(f,*la);else fputs("null",f);fputc('}',f);}
 fputc(']',f);
 if(takeRec){
  part_geometry::settleRecordedGeometry(f,read,verified);
  fputs(",\"history_controls\":\"Cubase_recording_history\"}",f);cleanup();return;
 }
 fputs(",\"history_controls\":\"existing_owned_geometry_Undo_Redo_retain_whole_graph\",\"undo_command\":\"undo_midi_part_geometry\",\"retain_command\":\"retain_midi_part_geometry\"}",f);cleanup();
}
