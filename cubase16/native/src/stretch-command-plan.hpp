#pragma once
#ifndef CUBASE_STRETCH_COMMAND_PLAN_HPP
#define CUBASE_STRETCH_COMMAND_PLAN_HPP
// Pure bounded decoder of commands queued by the original MIDI Stretch factory.
// Does not construct musical events, call setters, submit or infer scalar times.
#include <cstdint>
#include <cstring>
#include <cmath>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include "bridge-collection-ceiling.hpp"
namespace stretch_command_plan {
using Read=bool(*)(void*,uintptr_t,void*,size_t);
struct Value {double start=0,length=0,offset=0,factor=0;};
// A nonnegative point lane is supplied only by the verified point getter profiles.
// In native row order, GetLength reads the next same-class point (CC number or
// poly-pressure key where applicable), or the pinned end sentinel. Channel is
// immutable payload, not a filter in these getters. Never change queue facts.
struct Point {int lane=-1,channel=-1;double expected=0;};
struct Target {uintptr_t object=0,owner=0;bool part=false;Value before{},accepted{};Point point{};};
struct Command {uintptr_t object=0,target=0,owner=0;uint16_t flags=0;Value value{};};
struct Plan {std::vector<Target>targets;std::vector<Command>commands;std::unordered_set<uintptr_t>visited;std::unordered_map<uintptr_t,size_t>index;size_t budget=0;bool complete=false,musicChanged=false,partChanged=false;const char*error=nullptr;};
static bool bits(double a,double b){return ! compat_pins::compare(&a,&b,8);}
static bool same(const Value&a,const Value&b){return bits(a.start,b.start)&&bits(a.length,b.length)&&bits(a.offset,b.offset)&&bits(a.factor,b.factor);}
static bool get(Read read,void*cookie,uintptr_t p,void*out,size_t n){return p&&p<=UINTPTR_MAX-n&&read(cookie,p,out,n);}
template<class T>static bool field(Read r,void*c,uintptr_t p,T&v){return get(r,c,p,&v,sizeof(v));}
static bool reject(Plan&p,const char*why){p.error=why;return false;}
static bool visit(Plan&p,Read r,void*c,uintptr_t object,uintptr_t image,int depth){
 if(depth>4||p.visited.size()>=p.budget)return reject(p,"Stretch_command_tree_cap");
 if(!p.visited.insert(object).second)return reject(p,"Stretch_command_tree_cycle_or_duplicate");
 uintptr_t vt=0;if(!field(r,c,object,vt))return reject(p,"Stretch_command_vtable_unreadable");
 if(vt==image+0x5ee1460){
  uintptr_t list=object+0x30,listvt=0,head=0,last=0;int count=0;
  if(!field(r,c,list,listvt)||listvt!=image+0x5f36738||!field(r,c,list+0x10,count)||count<0||size_t(count)>p.budget||!field(r,c,list+0x18,head)||!field(r,c,list+0x20,last))return reject(p,"Stretch_MMacroCommand_list_profile");
  std::unordered_set<uintptr_t>seen;uintptr_t previous=0;
  while(head){if(seen.size()>=(size_t)count)return reject(p,"Stretch_macro_count_mismatch");if(!seen.insert(head).second)return reject(p,"Stretch_macro_node_cycle");uintptr_t next=0,command=0;if(!field(r,c,head,next)||!field(r,c,head+8,command)||!visit(p,r,c,command,image,depth+1))return false;previous=head;head=next;}
  return seen.size()==(size_t)count&&(count?last==previous:last==0)?true:reject(p,"Stretch_macro_tail_mismatch");
 }
 if(vt!=image+0x61d2110)return reject(p,"Stretch_factory_queued_unsupported_native_command");
 // Pinned MSizeCommand primary; unknown classes never get payload dereferences.
 unsigned char bytes[0x60];if(!get(r,c,object,bytes,sizeof(bytes)))return reject(p,"Stretch_size_command_payload_unreadable");
 Command q;q.object=object;memcpy(&q.flags,bytes+0x20,2);memcpy(&q.value.start,bytes+0x28,8);memcpy(&q.value.length,bytes+0x30,8);memcpy(&q.value.offset,bytes+0x38,8);memcpy(&q.value.factor,bytes+0x40,8);memcpy(&q.target,bytes+0x50,8);memcpy(&q.owner,bytes+0x58,8);
 if(!(q.flags&1)||(q.flags&~0x1f)||!(q.flags&0x1e))return reject(p,"Stretch_size_command_flags_unassessed");
 auto index=p.index.find(q.target);Target*t=index==p.index.end()?nullptr:&p.targets[index->second];if(!t||t->owner!=q.owner)return reject(p,"Stretch_command_target_or_owner_not_in_explicit_frame");
 if(((q.flags&2)&&!std::isfinite(q.value.start))||((q.flags&4)&&(!std::isfinite(q.value.length)||q.value.length<0))||((q.flags&8)&&!std::isfinite(q.value.offset))||((q.flags&16)&&!std::isfinite(q.value.factor)))return reject(p,"Stretch_command_nonfinite_active_payload");
 if(q.flags&2)t->accepted.start=q.value.start;if(q.flags&4)t->accepted.length=q.value.length;if(q.flags&8)t->accepted.offset=q.value.offset;if(q.flags&16)t->accepted.factor=q.value.factor;
 p.commands.push_back(q);return true;
}
static Plan decode(Read r,void*c,uintptr_t macro,uintptr_t image,const std::vector<Target>&before){
 Plan p;
 if(before.empty()||before.size()>size_t(bridge_ceiling::kMidiEventsPerPart)+1){reject(p,"Stretch_invalid_target_frame_size");return p;}
 p.budget=8*before.size()+64;p.index.reserve(before.size());p.targets=before;unsigned parts=0;for(size_t i=0;i<p.targets.size();++i){auto&t=p.targets[i];t.accepted=t.before;parts+=t.part;if(!t.object||!t.owner){reject(p,"Stretch_explicit_target_identity_required");return p;}if(!p.index.emplace(t.object,i).second){reject(p,"Stretch_duplicate_before_target");return p;}}
 if(parts!=1){reject(p,"Stretch_one_Part_required");return p;}
 if(!visit(p,r,c,macro,image,0))return p;
 for(auto&t:p.targets){bool changed=!same(t.before,t.accepted);if(t.part)p.partChanged|=changed;else p.musicChanged|=!bits(t.before.start,t.accepted.start)||!bits(t.before.length,t.accepted.length);}
 // A native stretch may leave every child fixed (for example at the anchor).
 // Require an actual Part edit, plus a boundary change if all events stay fixed.
 bool boundary=false;
 for(const auto&t:p.targets)if(t.part)boundary=!bits(t.before.start,t.accepted.start)||!bits(t.before.length,t.accepted.length);
 if(!p.partChanged||(!p.musicChanged&&!boundary)){reject(p,"Stretch_requires_observable_Part_geometry_change");return p;}
 p.complete=true;return p;
}
static void observePointLengths(std::vector<Target>&raw){
 std::unordered_map<int,double>next;
 for(auto i=raw.rbegin();i!=raw.rend();++i){
  auto& m=i->point;if(m.lane<0)continue;
  auto at=next.find(m.lane);
  m.expected=at==next.end()?2147483647.0:at->second-i->before.start;
  next[m.lane]=i->before.start;
 }
}
static bool pointLength(const Target&t,const Target&a,unsigned flags){
 if(t.part||t.point.lane<0||(flags&4))return bits(t.accepted.length,a.before.length);
 return bits(t.accepted.length,t.before.length)&&
        std::isfinite(t.point.expected)&&bits(t.before.length,t.point.expected)&&
        std::isfinite(a.point.expected)&&bits(a.before.length,a.point.expected);
}
struct Check {
 const char* failed=nullptr;
 size_t index=SIZE_MAX;
 unsigned flags=0;
 const Target* target=nullptr;
 const Target* observed=nullptr;
 bool miss(const char* why,size_t at=SIZE_MAX){failed=why;index=at;return false;}
};
static bool matches(const Plan&p,const std::vector<Target>&after,Check*diagnostic=nullptr){
 Check local;auto& err=diagnostic?*diagnostic:local;
 if(!p.complete||p.targets.size()!=after.size())return err.miss("raw_target_count");
 std::vector<unsigned> flags(p.targets.size());
 for(const auto& cmd:p.commands){auto it=p.index.find(cmd.target);if(it==p.index.end())return err.miss("command_target_identity");flags[it->second]|=cmd.flags;}
 std::unordered_set<uintptr_t> seen;seen.reserve(after.size());
 for(const auto& a:after){
  auto it=p.index.find(a.object);
  if(it==p.index.end()||!seen.insert(a.object).second)return err.miss("raw_target_identity");
  const auto&t=p.targets[it->second];
  if(a.owner!=t.owner||a.part!=t.part)return err.miss("raw_target_owner",it->second);
  if(t.point.lane!=a.point.lane||t.point.channel!=a.point.channel)return err.miss("point_class_number_or_channel",it->second);
  const bool lengthOk=pointLength(t,a,flags[it->second]);
  if(!lengthOk||!bits(t.accepted.start,a.before.start)||!bits(t.accepted.offset,a.before.offset)||!bits(t.accepted.factor,a.before.factor)){
   err.target=&t;err.observed=&a;err.flags=flags[it->second];
   return err.miss(!bits(t.accepted.start,a.before.start)?"raw_start":
                   !lengthOk?"raw_length":
                   !bits(t.accepted.offset,a.before.offset)?"raw_offset":"raw_factor",it->second);
  }
 }
 return true;
}
}
#endif
