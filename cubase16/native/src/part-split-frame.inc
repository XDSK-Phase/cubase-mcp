#include "part-split-native-pins.hpp"
#include <set>
#include <unordered_map>
#include <optional>
#include "p0_split_policy_observe.inc"
namespace part_split {
// Complete read-only protection uses the existing dynamic endpoint frame.
// Original Split/Glue/Stretch dispatch, target guards and native ABI are unchanged.
struct Part {uintptr_t id=0,data=0;std::vector<int>path;std::shared_ptr<part_endpoint_batch::DynamicTarget>target;std::optional<p0_split::Notes> policyNotes;};
struct Frame {std::vector<Part>parts;bool complete=false;const char*error=nullptr;};
static const Part*find(const Frame&f,uintptr_t id){for(auto&p:f.parts)if(p.id==id)return &p;return nullptr;}
// Each boundary has its own formal tree and complete resolver. During a
// Split/Glue the original ID can legitimately disappear, so use the current
// directory, never the requested old ID, as the resolver's anchor.
static bool sameDirectory(const Frame&f,const std::vector<MidiPartTargetCandidate>&observed){
 std::unordered_map<uintptr_t,const MidiPartTargetCandidate*>byID;
 byID.reserve(observed.size());
 for(const auto&entry:observed){
  auto found=byID.emplace(entry.objectId,&entry);
  if(!found.second)found.first->second=nullptr; // non-unique, including outside the formal track tree
 }
 for(const auto&part:f.parts){
  auto k=byID.find(part.id);
  if(k==byID.end()||!k->second||part.path.empty()||part.path.size()>size_t(midiPartResolveMaxDepth)||
     size_t(k->second->pathLength)!=part.path.size()||
     !std::equal(part.path.begin(),part.path.end(),k->second->path))return false;
  k->second=nullptr;
 }
 return true;
}
static bool readResolved(BridgeUnknown*,const unsigned char*h,part_endpoint_batch::DynamicTarget&t,DynamicNormalLeftFrame&out){
 const auto&find=t.find;
 return captureNormalLeftFrameResolved(find.event,find.parentContext,find.partContext,h,out);
}
static bool captureDirectory(BridgeUnknown*p,const unsigned char*h,Frame&f,const std::array<uintptr_t,3>&guarded)try{
 if(!p||!midiPartConcreteLayout(h)){f.error="unsupported_concrete_midi_part_layout";return false;}
 ConcreteMidiPartVisitor collect=[&](BridgeUnknown*event,BridgeUnknown*parent,BridgeUnknown*own,const std::vector<unsigned>&path){
  Part row;row.id=(uintptr_t)event;
  if(!event||!parent||!own||path.empty()||path.size()>size_t(bridge_ceiling::kNestingDepth)||
     !dynamicProtectionDataIdentity(row.id,h,row.data)){
   f.error="fresh_explicit_structural_Part_target_unavailable";return false;
  }
  row.path.assign(path.begin(),path.end());
  row.target=std::make_shared<part_endpoint_batch::DynamicTarget>();
  auto&t=*row.target;t.part=row.id;
  for(auto i:path){if(!t.path.empty())t.path+='.';t.path+=std::to_string(i);}
  event->addRef();t.find.event=event;
  parent->addRef();t.find.parentContext=parent;
  own->addRef();t.find.partContext=own;
  f.parts.push_back(std::move(row));return true;
 };
 {
  auto tree=project_track_tree::capture(p,false,&collect);
  if(!tree.complete){if(!f.error)f.error=tree.error?tree.error:"complete_known_MIDI_Part_census_required";return false;}
 }
 if(!f.parts.empty()){
  std::vector<MidiPartTargetCandidate>observed;
  MidiNoteReadArgument sel;sel.hasPartId=true;sel.partId=f.parts.front().id;
  MidiCensusFind anchor;MidiDynamicFindLease lease{anchor};
  if(!midiNoteTimeResolve(p,sel,anchor,&observed)||(uintptr_t)anchor.event!=sel.partId||!sameDirectory(f,observed)){
   f.error="fresh_explicit_structural_Part_target_unavailable";return false;
  }
 }
 for(auto&row:f.parts){
  auto&t=*row.target;const auto&q=t.find;
  t.pc=normalLeftPrimary(q.parentContext,h);t.cc=normalLeftPrimary(q.partContext,h);
  const auto parent=probeMidiTimeContext(q.parentContext,h),child=probeMidiTimeContext(q.partContext,h);
  if(!t.pc||!t.cc||parent.error||child.error||(uintptr_t)t.pc!=parent.primary_id||(uintptr_t)t.cc!=child.primary_id){
   f.error="retained_formal_parent_child_context_roles_required";return false;
  }
  // Each complete frame includes UnifiedPayload, CC curves, all stored
  // coordinates and all independent endpoint and duration witnesses.
  part_endpoint_batch::capture(p,h,t,t.first,false,false,readResolved);
  if(!t.first.complete){f.error=t.first.error?t.first.error:"first_endpoint_frame_incomplete";return false;}
  part_endpoint_batch::capture(p,h,t,t.second,false,false,readResolved);
  if(!t.second.complete||!part_endpoint_batch::sameFrames(t.first,t.second)){
   f.error=t.second.error?t.second.error:"two_endpoint_frames_differ";return false;
  }
  uintptr_t after=0;
  if(!dynamicProtectionDataIdentity(row.id,h,after)||after!=row.data){f.error="Part_data_identity_changed_during_read";return false;}
  if(std::find(guarded.begin(),guarded.end(),row.id)!=guarded.end()){
   row.policyNotes.emplace();
   if(!p0_split::readOrdinaryNotes(t,h,*row.policyNotes)){
    f.error="split_requires_readable_MIDI_values_curves_typed_attributes_and_no_nested_expression";return false;
   }
  }
 }
 f.complete=true;return true;
}catch(const std::bad_alloc&){f.error="complete_Part_census_allocation_failed";return false;}
 catch(const std::length_error&){f.error="complete_Part_census_size_unrepresentable";return false;}
static bool capture(BridgeUnknown*p,uintptr_t,const unsigned char*h,Frame&f,const std::array<uintptr_t,3>& guarded={}){
 f={};bool complete=false;
 // Cache only region and code-profile checks within this synchronous
 // observation. Leave the read window before staging, Submit or history.
 auto observe=[&]{NativeRegionCacheScope regions;complete=captureDirectory(p,h,f,guarded);};
 if(!nativeGuardedWindow(observe,"part_split_glue_protection_frame")){
  f.complete=false;f.error="structural_Part_read_fault";return false;
 }
 return complete;
}
static bool sameTrack(const Part&a,const Part&b){return a.path.size()==b.path.size()&&a.path.size()>1&&std::equal(a.path.begin(),a.path.end()-1,b.path.begin());}
static bool samePart(const Part&a,const Part&b){return a.id==b.id&&a.data==b.data&&a.policyNotes==b.policyNotes&&sameTrack(a,b)&&normalLeftFramesEqual(*a.target->first.frame,*b.target->first.frame)&&part_endpoint_batch::sameFrames(a.target->first,b.target->first);}
static bool same(const Frame&a,const Frame&b){if(!a.complete||!b.complete||a.parts.size()!=b.parts.size())return false;for(auto&p:a.parts){auto q=find(b,p.id);if(!q||!samePart(p,*q))return false;}return true;}
static bool samePayload(const Part&a,int i,const Part&b,int j){
 auto&x=a.target->first;auto&y=b.target->first;auto&ar=x.frame->part.all;auto&br=y.frame->part.all;auto&r=ar.read.rows[i];auto&s=br.read.rows[j];auto u=midiUnifiedExtra(ar,r.eventId),v=midiUnifiedExtra(br,s.eventId);if(!u||!v||u->sysex!=v->sysex||u->kind!=v->kind||u->channel!=v->channel||u->typedWord!=v->typedWord||u->typedNorm!=v->typedNorm||u->releaseNorm!=v->releaseNorm||u->releaseByte!=v->releaseByte||u->releaseVelocity!=v->releaseVelocity||r.vtableRaw!=s.vtableRaw||r.vtableMatchesNoteClass!=s.vtableMatchesNoteClass||r.isController!=s.isController||r.pitch!=s.pitch||r.velocityNormalized!=s.velocityNormalized||r.controller!=s.controller||r.controllerNormalized!=s.controllerNormalized)return false;
 auto&e=x.events[i];auto&z=y.events[j];if(e.start.endpoint.scalar!=z.start.endpoint.scalar||e.durationApplicable!=z.durationApplicable||(e.durationApplicable&&e.end.endpoint.scalar!=z.end.endpoint.scalar))return false;
 if(u->kind==MidiUnifiedCC||(u->kind>=MidiUnifiedPressure&&u->kind<=MidiUnifiedPolyPressure)){auto c=ccEnvelopeFind(x.frame->part.all,r.eventId),d=ccEnvelopeFind(y.frame->part.all,s.eventId);if(!c||!d||c->kind!=d->kind||(c->kind==1&& compat_pins::compare(c->xyw,d->xyw,sizeof(c->xyw))))return false;}return true;
}
static bool cleanCut(const Part&p,double cut){for(auto&e:p.target->first.events)if(e.durationApplicable&&e.start.endpoint.scalar<cut&&e.end.endpoint.scalar>cut)return false;return true;}
static bool slice(const Part&source,const Part&result,double start,double end){
 auto&from=source.target->first;auto&to=result.target->first;std::vector<bool>used(from.events.size(),false);unsigned visible=0,expected=0;for(auto&e:from.events)expected+=e.start.endpoint.scalar>=start&&e.start.endpoint.scalar<end;
 for(unsigned j=0;j<to.events.size();++j){bool matched=false;for(unsigned i=0;i<from.events.size();++i)if(!used[i]&&samePayload(source,i,result,j)){used[i]=true;matched=true;break;}if(!matched)return false;double s=to.events[j].start.endpoint.scalar;visible+=s>=start&&s<end;}
 if(visible!=expected)return false;for(unsigned i=0;i<from.events.size();++i){double s=from.events[i].start.endpoint.scalar;if(s>=start&&s<end&&!used[i])return false;}return true;
}
struct Effect {bool okay=false;uintptr_t left=0,right=0;unsigned hiddenLeft=0,hiddenRight=0;bool outputShared=false;const char*error="native_Split_structure_or_payload_unverified";};
static Effect effect(const Frame&a,const Frame&b,uintptr_t target,double cut){
 Effect e;auto p=find(a,target);if(!p||!a.complete||!b.complete||b.parts.size()!=a.parts.size()+1||!cleanCut(*p,cut))return e;std::vector<const Part*>results;
 for(auto&old:a.parts)if(old.id!=target){auto next=find(b,old.id);if(!next||!samePart(old,*next)){e.error="unrelated_Part_changed_by_Split";return e;}}
 for(auto&next:b.parts)if(next.id==target||!find(a,next.id))results.push_back(&next);if(results.size()!=2)return e;auto left=results[0],right=results[1];if(left->target->first.start.endpoint.scalar>right->target->first.start.endpoint.scalar)std::swap(left,right);
 double start=p->target->first.start.endpoint.scalar,end=p->target->first.end.endpoint.scalar;
 if(!sameTrack(*p,*left)||!sameTrack(*p,*right)||left->target->first.start.endpoint.scalar!=start||left->target->first.end.endpoint.scalar!=cut||right->target->first.start.endpoint.scalar!=cut||right->target->first.end.endpoint.scalar!=end||!slice(*p,*left,start,cut)||!slice(*p,*right,cut,end))return e;
 // Every stored original payload must survive at least once, including outside
 // original boundaries. Native copies hidden in both results are reported, not
 // mistaken for duplicated audible notes or certified chase/playback behavior.
 auto&old=p->target->first;for(unsigned i=0;i<old.events.size();++i){std::set<uintptr_t>ids;unsigned multiplicity=0;for(unsigned k=0;k<old.events.size();++k)if(samePayload(*p,i,*p,k))++multiplicity;for(auto result:results)for(unsigned j=0;j<result->target->first.events.size();++j)if(samePayload(*p,i,*result,j))ids.insert(result->target->first.events[j].id);if(ids.size()<multiplicity)return e;}
 for(auto&x:left->target->first.events)e.hiddenLeft+=x.start.endpoint.scalar<start||x.start.endpoint.scalar>=cut;for(auto&x:right->target->first.events)e.hiddenRight+=x.start.endpoint.scalar<cut||x.start.endpoint.scalar>=end;
 e.left=left->id;e.right=right->id;e.outputShared=left->data==right->data;e.okay=true;e.error=nullptr;return e;
}
}
