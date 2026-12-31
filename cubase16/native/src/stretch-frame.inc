namespace part_stretch_content {
// The complete endpoint frames include all UnifiedPayload and CC shape
// fields. Reuse the Part contexts within one read, never across edits.
using ExpressionFrame=note_expression_census::NestedFrame;
static bool sameExpression(const ExpressionFrame&a,const ExpressionFrame&b){
 return note_expression_census::sameNested(a,b);
}

struct Frame {part_split::Frame core;std::vector<std::shared_ptr<ExpressionFrame>>expression;std::vector<stretch_command_plan::Target>raw;uintptr_t target=0;bool complete=false;const char*error=nullptr;};
static bool rawTarget(uintptr_t generic,uintptr_t owner,bool isPart,const unsigned char*h,stretch_command_plan::Target&t){
 if(generic<0x20)return false;uintptr_t primary=generic-0x20,vt=0;
 if(!nativeWindowContextRead(primary,&vt,8))return false;
 const auto base=(uintptr_t)h;
 if(isPart){if(vt!=base+0x5f3f960)return false;}
 else if(vt!=base+0x5f3b8f8&&vt!=base+0x5f3d078){
  // Reuse only the *same* four vetted controller getters; no unknown subclass dispatch.
  // Supported family classes were established by midiUnifiedExtra before this call.
  for(unsigned off:{0xd8u,0xe8u,0xf8u,0x1a0u}){
   uintptr_t fn=0,known=0;
   if(!nativeWindowContextRead(vt+off,&fn,8)||!nativeWindowContextRead(base+0x5f3d078+off,&known,8)||!fn||fn!=known)return false;
  }
 }
 using Get=double(*)(void*);t.object=primary;t.owner=owner;t.part=isPart;t.before.start=slot<Get>((void*)primary,0xd8/8)((void*)primary);t.before.length=slot<Get>((void*)primary,0xe8/8)((void*)primary);t.before.offset=slot<Get>((void*)primary,0xf8/8)((void*)primary);t.before.factor=slot<Get>((void*)primary,0x1a0/8)((void*)primary);
 return std::isfinite(t.before.start)&&std::isfinite(t.before.length)&&std::isfinite(t.before.offset)&&std::isfinite(t.before.factor);
}
// Build the raw proof once per explicit Part. Events and raw storage retain
// native row order, independently on each capture. Never infer the next event
// by sorting IDs, channel, projected ticks or the factory command sequence.
static bool captureRaw(const part_split::Part&part,const unsigned char*h,Frame&f){
 const auto&t=*part.target;const auto&find=t.find;
 auto pp=probeMidiTimeContext(find.parentContext,h),cp=probeMidiTimeContext(find.partContext,h);
 stretch_command_plan::Target partRaw;
 if(pp.error||cp.error||!rawTarget(part.id,pp.owner_id,true,h,partRaw))return false;
 const auto&events=t.first.events;const auto&all=t.first.frame->part.all;
 if(events.size()!=size_t(all.read.count))return false;
 f.raw.reserve(events.size()+1);f.raw.push_back(partRaw);
 const bool ccPinned=ccDerivedDurationProfile(h),familyPinned=familyPointDurationBinary(h);
 for(size_t i=0;i<events.size();++i){
  const auto&e=events[i];stretch_command_plan::Target raw;
  if(e.kind<MidiUnifiedNote||e.kind>MidiUnifiedSysex||!rawTarget(e.id,cp.owner_id,false,h,raw)){
   f.error=e.kind==MidiUnifiedSysex?"Stretch_SysEx_getter_profile_unverified":e.kind==MidiUnifiedProgram?"Stretch_program_getter_profile_unverified":e.kind==MidiUnifiedPitchBend?"Stretch_pitch_bend_getter_profile_unverified":"Stretch_event_getter_profile_unverified";return false;
  }
  const auto&row=all.read.rows[i];const auto*x=midiUnifiedExtra(all,e.id);
  if(row.eventId!=e.id||!x||x->kind!=e.kind)return false;
  if((ccPinned&&e.kind==MidiUnifiedCC&&row.isController&&!row.vtableMatchesNoteClass)||
     (familyPinned&&e.kind>=MidiUnifiedProgram)){
   const int key=e.kind==MidiUnifiedCC||e.kind==MidiUnifiedPolyPressure?x->typedWord:0;
   raw.point.lane=(e.kind<<16)|key;raw.point.channel=x->channel;
  }
  f.raw.push_back(raw);
 }
 stretch_command_plan::observePointLengths(f.raw);return true;
}
// Stretch protection uses the existing formal tree + resolver pair. The
// resolver proves ID uniqueness even outside the formal tree; its paths must
// agree with the peer walk. Observe every event twice through the resolved
// interfaces, including both endpoint witnesses and both nested reads.
static bool resolved(BridgeUnknown*,const unsigned char*h,part_endpoint_batch::DynamicTarget&t,DynamicNormalLeftFrame&out){
 const auto&q=t.find;
 return captureNormalLeftFrameResolved(q.event,q.parentContext,q.partContext,h,out);
}
static bool captureGraph(BridgeUnknown*p,uintptr_t target,const unsigned char*h,Frame&f,bool batch)try{
 if(!p||!target||!midiPartConcreteLayout(h)||!midiNoteRawLayout(h)||!midiControllerRawLayout(h)||
    !noteExpressionCensusBinary(h)||!noteExpressionAttributesBinary(h)){
  f.error="Stretch_complete_native_storage_binary_required";return false;
 }
 auto read=[&](BridgeUnknown*event,BridgeUnknown*parent,BridgeUnknown*own,const std::vector<unsigned>&path){
  part_split::Part row;row.id=(uintptr_t)event;
  if(!event||!parent||!own||path.empty()||path.size()>size_t(bridge_ceiling::kNestingDepth)||
     !dynamicProtectionDataIdentity(row.id,h,row.data)){
   f.error="Stretch_formal_Part_identity_or_path_unavailable";return false;
  }
  // The resolver checks exact IDs and tree paths for every concrete Part.
  // A single-target macro can touch only its listed data. Do not decode
  // the events of unrelated Parts. Aliases still join the same guard and
  // a new or disappearing alias invalidates a pending operation.
  if(!batch && row.id!=target){
   if(f.core.parts.empty() || f.core.parts.front().id!=target){f.error="Stretch_anchor_identity_required";return false;}
   if(row.data!=f.core.parts.front().data)return true;
  }
  row.path.assign(path.begin(),path.end());
  row.target=std::make_shared<part_endpoint_batch::DynamicTarget>();
  auto&t=*row.target;t.part=row.id;
  event->addRef();t.find.event=event;parent->addRef();t.find.parentContext=parent;own->addRef();t.find.partContext=own;
  t.pc=normalLeftPrimary(parent,h);t.cc=normalLeftPrimary(own,h);
  const auto pp=probeMidiTimeContext(parent,h),cp=probeMidiTimeContext(own,h);
  if(!t.pc||!t.cc||pp.error||cp.error||(uintptr_t)t.pc!=pp.primary_id||(uintptr_t)t.cc!=cp.primary_id){
   f.error="Stretch_formal_parent_child_context_roles_required";return false;
  }
  part_endpoint_batch::capture(p,h,t,t.first,false,false,resolved);
  if(!t.first.complete){f.error=t.first.error?t.first.error:"Stretch_first_endpoint_frame_incomplete";return false;}
  const auto&first=t.first.frame->part.all;
  auto a=std::make_shared<ExpressionFrame>(note_expression_census::captureNestedForRows(t.find,h,first.read));
  // One complete observation per synchronous boundary. Compare distinct
  // observations across stage, queue, submit or history, not back-to-back
  // duplicate snapshots made inside this one read-only window.
  if(!a->complete){
   f.error=a->error?a->error:"Stretch_complete_stable_expression_required";return false;
  }
  if(row.id==target&&!captureRaw(row,h,f)){
   if(!f.error)f.error="Stretch_complete_stable_raw_storage_required";return false;
  }
  uintptr_t after=0;
  if(!dynamicProtectionDataIdentity(row.id,h,after)||after!=row.data){f.error="Part_data_identity_changed_during_read";return false;}
  f.core.parts.push_back(std::move(row));f.expression.push_back(std::move(a));return true;
 };
 std::vector<MidiPartTargetCandidate> observed;
 MidiNoteReadArgument sel;sel.hasPartId=true;sel.partId=target;
 MidiCensusFind find;MidiDynamicFindLease lease{find};
 if(!midiNoteTimeResolve(p,sel,find,&observed)||(uintptr_t)find.event!=target||
    find.indexPathLength<=0||find.indexPathLength>midiPartResolveMaxDepth){
  f.error="Stretch_explicit_target_not_in_complete_project";return false;
 }
 const std::vector<unsigned> path(find.indexPath,find.indexPath+find.indexPathLength);
 if(!read(find.event,find.parentContext,find.partContext,path)||
    !captureConcreteMidiPartPeers(p,h,target,observed,read)){
  if(!f.error)f.error="Stretch_complete_MIDI_peer_resolution_failed";return false;
 }
 f.core.complete=true;f.complete=true;return true;
}catch(const std::bad_alloc&){f.error="Stretch_complete_frame_allocation_failed";return false;}
 catch(const std::length_error&){f.error="Stretch_complete_frame_size_unrepresentable";return false;}
static bool capture(BridgeUnknown*p,uintptr_t target,const unsigned char*h,Frame&f,bool batch=false){
 f={};f.target=target;bool complete=false;
 // Region permissions and code pins are scoped to this synchronous read,
 // never through a factory, queue, submit, history step or message pump.
 auto observe=[&]{NativeRegionCacheScope regions;complete=captureGraph(p,target,h,f,batch);};
 if(!nativeGuardedWindow(observe,"part_stretch_protection_frame")){
  f.complete=false;f.error="Stretch_protection_read_fault";return false;
 }
 return complete;
}
static bool same(const Frame&a,const Frame&b){if(!a.complete||!b.complete||a.target!=b.target||!part_split::same(a.core,b.core)||a.expression.size()!=b.expression.size()||a.raw.size()!=b.raw.size())return false;for(size_t i=0;i<a.expression.size();++i)if(!sameExpression(*a.expression[i],*b.expression[i]))return false;for(size_t i=0;i<a.raw.size();++i){auto&x=a.raw[i];auto&y=b.raw[i];if(x.object!=y.object||x.owner!=y.owner||x.part!=y.part||!stretch_command_plan::same(x.before,y.before))return false;}return true;}
static const char*guard(const Frame&f){
 auto p=part_split::find(f.core,f.target);if(!f.complete||!p)return "Stretch_complete_target_frame_required";
 for(auto&other:f.core.parts)if(other.id!=p->id&&other.data==p->data)return "Stretch_shared_source_aliases_require_explicit_future_policy";
 auto&frame=p->target->first;if(frame.events.size()>size_t(bridge_ceiling::kMidiEventsPerPart))return "Stretch_invalid_child_count";   // build 45: was 1..64
 double lo=frame.start.endpoint.scalar,hi=frame.end.endpoint.scalar;for(auto&e:frame.events)if(e.start.endpoint.scalar<lo||e.start.endpoint.scalar>=hi||(e.durationApplicable&&e.end.endpoint.scalar>hi))return "Stretch_outside_or_boundary_crossing_child_policy_unassessed";
 for(size_t i=0;i<f.core.parts.size();++i)if(f.core.parts[i].id==f.target&&!f.expression[i]->points.empty())return "Stretch_nonempty_expression_queued_commands_not_yet_assessed";
 return nullptr;
}
// Check non-time payloads independently of exact native command time targets.
static bool payload(const part_split::Part&a,const part_split::Part&b,stretch_command_plan::Check&err){
 auto&x=a.target->first;auto&y=b.target->first;if(a.id!=b.id||a.data!=b.data||!part_split::sameTrack(a,b)||x.events.size()!=y.events.size())return err.miss("part_data_track_or_count");
 std::unordered_map<uintptr_t,size_t> index;index.reserve(y.events.size());
 for(size_t k=0;k<y.events.size();++k)if(!index.emplace(y.events[k].id,k).second)return err.miss("event_duplicate",k);
 for(size_t i=0;i<x.events.size();++i){auto id=x.events[i].id;auto found=index.find(id);if(found==index.end())return err.miss("event_missing",i);auto j=found->second;auto&r=x.frame->part.all.read.rows[i];auto&s=y.frame->part.all.read.rows[j];auto u=midiUnifiedExtra(x.frame->part.all,id),v=midiUnifiedExtra(y.frame->part.all,id);
  if(!u||!v||u->sysex!=v->sysex||u->kind!=v->kind||u->channel!=v->channel||u->typedWord!=v->typedWord||!stretch_command_plan::bits(u->typedNorm,v->typedNorm)||!stretch_command_plan::bits(u->releaseNorm,v->releaseNorm)||u->releaseByte!=v->releaseByte||u->releaseVelocity!=v->releaseVelocity||r.vtableRaw!=s.vtableRaw||r.vtableMatchesNoteClass!=s.vtableMatchesNoteClass||r.isController!=s.isController||r.pitch!=s.pitch||r.velocityNormalized!=s.velocityNormalized||r.controller!=s.controller||r.controllerNormalized!=s.controllerNormalized)return err.miss("event_payload",i);
  if(u->kind>=MidiUnifiedCC&&u->kind<=MidiUnifiedPolyPressure){auto c=ccEnvelopeFind(x.frame->part.all,id),d=ccEnvelopeFind(y.frame->part.all,id);if(!c||!d)return err.miss("cc_curve_unavailable",i);if(!ccEnvelopeContentEqual(*c,*d))return err.miss("cc_curve_content",i);}
 }return true;
}
static bool effect(const Frame&a,const Frame&b,const Stage&s,stretch_command_plan::Check*diagnostic=nullptr){
 stretch_command_plan::Check local;auto& err=diagnostic?*diagnostic:local;
 if(!s.queued||!s.factoryReturned||s.error||!a.complete||!b.complete||a.target!=b.target||a.core.parts.size()!=b.core.parts.size()||
    a.expression.size()!=a.core.parts.size()||b.expression.size()!=b.core.parts.size())return err.miss("part_set");
 if(!stretch_command_plan::matches(s.plan,b.raw,&err))return false;
 std::unordered_map<uintptr_t,size_t> rows;rows.reserve(b.core.parts.size());
 for(size_t j=0;j<b.core.parts.size();++j)if(!rows.emplace(b.core.parts[j].id,j).second)return err.miss("part_duplicate",j);
 for(size_t i=0;i<a.core.parts.size();++i){
  auto&old=a.core.parts[i];auto found=rows.find(old.id);if(found==rows.end())return err.miss("part_missing",i);
  size_t j=found->second;auto next=&b.core.parts[j];
  if(old.id!=a.target){if(!part_split::samePart(old,*next))return err.miss("other_part_changed",i);}
  else if(!payload(old,*next,err))return false;
  auto&x=*a.expression[i];auto&y=*b.expression[j];
  if(old.id!=a.target){if(!sameExpression(x,y))return err.miss("other_expression_changed",i);}else{if(!x.complete||!y.complete||!x.points.empty()||!y.points.empty()||x.notes.size()!=y.notes.size())return err.miss("target_expression_set",i);std::unordered_map<uintptr_t,const note_expression_census::Note*> notes;notes.reserve(y.notes.size());
   for(auto&q:y.notes)if(!notes.emplace(q.id,&q).second)return err.miss("duplicate_note",i);
   for(auto&n:x.notes){auto it=notes.find(n.id);auto*z=it==notes.end()?nullptr:it->second;if(!z||n.contents!=z->contents||n.attributes!=z->attributes||n.flags!=z->flags||!note_native_attributes::same(n.attributeFrame,z->attributeFrame))return err.miss("note_attributes",i);}}
 }return true;
}
}
