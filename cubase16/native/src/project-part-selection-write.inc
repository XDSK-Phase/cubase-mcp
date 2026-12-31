#include <unordered_set>
#include "bridge-collection-ceiling.hpp"
#include <string>
#include "bridge-edit-ambient.hpp"
// Selection-only original Project store methods. No EditAggregate/Submit or Undo.
#pragma once
#include "project-part-selection-execute.hpp"
#include "track-folder-binder-pins.hpp"
#include "project-selection-owner.hpp"
namespace project_part_selection_write {
struct Context:project_part_repeat::Context {
 explicit_selection_owner::IDs ownerPartIds,ownerProof;
 bool includeAudio=false,includeAudioParts=false;
 bool bindWindow(){native_window_context::Result windows;if(!native_window_context::acquire(b,nativeWindowContextRead,windows)){error="fresh_native_window_tree_failed";return false;}recipients=repeat_recipient::inspect(b,nativeWindowContextRead,windows.rows,windows.count);unsigned hits=0,trackCandidates=0;BridgeUnknown*held=nullptr;uintptr_t foundWindow=0,foundCurrent=0,foundView=0,foundStore=0;
 for(unsigned wi=0;wi<windows.count;++wi){const auto&w=windows.rows[wi];if(w.ownerVt!=b+0x62c5650&&w.ownerVt!=b+0x60f6150)continue;NativePlatformDescriptor d;if(!w.platform||!readNativePlatformDescriptor(b,w.platform,nativeWindowContextRead,d))continue;auto valid=[](uintptr_t h,uint32_t&pid,uint32_t&tid){DWORD p=0;if(!IsWindow((HWND)h))return false;tid=GetWindowThreadProcessId((HWND)h,&p);pid=p;return tid&&IsWindow((HWND)h);};if(!validateNativePlatformHwnd(d,GetCurrentProcessId(),valid)||d.hwnd!=hwnd)continue;uintptr_t qi=0;if(!nativeWindowContextRead(w.ownerVt,&qi,8)||qi!=b+(w.ownerVt==b+0x60f6150?0x290a4b4:0x3790bf8))continue;unsigned char iid[16];memcpy(iid,(void*)(b+0x7794438),16);BridgeUnknown*r=nullptr;if(((BridgeUnknown*)w.owner)->query(iid,(void**)&r)!=OK||!r){if(r)r->release();continue;}EditorOwnedViews units;if(w.ownerVt==b+0x60f6150){auto own=project_part_selection::readFocusOwnedUnits(b,(uintptr_t)r,nativeWindowContextRead);if(!own.complete){r->release();continue;}units.primary=(uintptr_t)r;units.current=own.current;units.count=own.units.count;units.complete=true;for(int j=0;j<units.count;++j){units.rows[j].object=own.units.rows[j].object;units.rows[j].vtable=own.units.rows[j].vtable;}}else if(!readEditorOwnedViews(b,(uintptr_t)r,nativeWindowContextRead,units)){r->release();continue;}for(int ui=0;ui<units.count;++ui){auto&u=units.rows[ui];if(u.object!=units.current)continue;UnitOwnedList v;const char*viewError=nullptr;if(!readProjectRoutingUnitViews(b,u.object,(uintptr_t)r,nativeWindowContextRead,v,viewError))continue;for(int vi=0;vi<v.count;++vi){auto&a=v.rows[vi];if(a.vtable!=b+0x62e7038)continue;++trackCandidates;auto m=project_part_selection::trackMetadata(b,a.object,nativeWindowContextRead);if(!m.ownerBinding)continue;++hits;if(hits==1){r->addRef();held=r;foundWindow=w.window;foundCurrent=units.current;foundView=a.object;foundStore=m.store;}}}r->release();}
 auto effectivePriority=explicit_project_route::match(recipients.ok,recipients.duplicate,recipients.windows[0],recipients.windows[1],foundWindow);explicit_selection_owner::IDs proof;const char*ownerReason=nullptr;if(hits!=1||trackCandidates!=1||!explicit_selection_owner::bind(b,project,(uintptr_t)held,foundCurrent,foundView,foundStore,{},ownerPartIds,effectivePriority,proof,&ownerReason,includeAudio)){if(held)held->release();error=hits!=1?"explicit_Project_HWND_track_store_owner_not_unique":trackCandidates!=1?"explicit_Project_HWND_current_trackview_not_unique":ownerReason?ownerReason:"explicit_Project_HWND_current_unique_trackview_or_effective_priority_mismatch";return false;}if(windowRoot&&(held!=windowRoot||window!=foundWindow||current!=foundCurrent||view!=foundView||store!=foundStore||proof!=ownerProof)){held->release();error="fresh_Project_window_unit_store_binding_changed";return false;}if(!windowRoot){windowRoot=held;ownerProof=std::move(proof);window=foundWindow;current=foundCurrent;view=foundView;store=foundStore;}else held->release();return true;}
};
struct Spec {uintptr_t id=0;std::string path;};
static bool idList(const char*s,std::vector<uintptr_t>&out){out.clear();if(!strcmp(s,"none"))return true;std::unordered_set<uintptr_t>seen;std::string value=s;size_t pos=0;while(pos<value.size()){auto end=value.find(',',pos);auto word=value.substr(pos,end==std::string::npos?end:end-pos);unsigned long long id=0;int n=0;if(word.empty()||sscanf(word.c_str(),"%llx%n",&id,&n)!=1||n!=(int)word.size()||!id||out.size()>=size_t(bridge_ceiling::kRequestItems)||!seen.insert((uintptr_t)id).second)return false;out.push_back((uintptr_t)id);if(end==std::string::npos)break;pos=end+1;if(pos==value.size())return false;}return !out.empty();}
static bool specs(const char*s,std::vector<Spec>&out){
 out.clear();if(!strcmp(s,"none"))return true;
 std::unordered_set<uintptr_t>seenIds;std::unordered_set<std::string>seenPaths;
 std::string value=s;size_t pos=0;
 while(pos<value.size()){
  auto end=value.find(';',pos);auto word=value.substr(pos,end==std::string::npos?end:end-pos);
  const auto sep=word.find(',');
  if(sep==std::string::npos||sep==0||sep+1==word.size()||word.size()-sep-1>16)return false;
  auto path=word.substr(0,sep),token=word.substr(sep+1);
  unsigned long long id=0;
  if(token.find_first_not_of("0123456789abcdefABCDEF")!=std::string::npos||
     sscanf(token.c_str(),"%llx",&id)!=1||!id||
     !pssExplicitPath(("part_path="+path).c_str())||out.size()>=size_t(bridge_ceiling::kRequestItems))return false;
  if(!seenIds.insert((uintptr_t)id).second||!seenPaths.insert(path).second)return false;
  out.push_back({(uintptr_t)id,std::move(path)});if(end==std::string::npos)break;
  pos=end+1;if(pos==value.size())return false;
 }
 return !out.empty();
}
static bool sameSet(std::vector<uintptr_t>a,std::vector<uintptr_t>b){std::sort(a.begin(),a.end());std::sort(b.begin(),b.end());return a==b;}
static bool captureSet(Context&c,std::vector<uintptr_t>&ids,const char*&error,std::vector<uintptr_t>&other){
 // E0/F0 clear the derived pointer array while maintaining their cached count.
 // Source-native3864c50 is the cache builder called by formal C8/138. Invoke
 // it only for that count/array mismatch, never write selection/cache flags.
 uintptr_t fn=0;if(!nativeWindowContextRead(c.b+0x62e7ab8+0xc8,&fn,8)||fn!=c.b+0x38b64d0){error="formal_count_role_changed";return false;}int count=((int(*)(void*))fn)((void*)c.store),used=-1;if(count<0||count>bridge_ceiling::kRequestItems||!nativeWindowContextRead(c.store+0x44,&used,4)){error="bounded_native_selection_count_unavailable";return false;}if(count!=used)((void(*)(void*))(c.b+0x38b6e90))((void*)c.store);
 auto set=project_selection_set::capture(c.b,c.store,c.view+0x68,nativeWindowContextRead,[](uintptr_t p,uintptr_t f,int&v){v=((int(*)(void*))f)((void*)p);return true;});ids.clear();if(!set.complete){error=set.error;return false;}for(int i=0;i<set.count;++i){auto&r=set.rows[i];if(r.vtable!=c.b+0x5f3f960&&
    (!c.includeAudio||r.vtable!=c.b+0x5f968e8)&&(!c.includeAudioParts||r.vtable!=c.b+0x5fa1b80)){
    other.push_back(r.primary);continue;
   }
   ids.push_back(r.primary+0x20);}return true;}
static bool profile(uintptr_t b){unsigned char bytes[32]{};
 const uintptr_t vt=0x62e7ab8;const uintptr_t offsets[]={8,0x10,0xe0,0xf0,0xc8,0x150};const uintptr_t methods[]={0x39c19a0,0x39c19c0,0x38b6550,0x38b6760,0x38b64d0,0x38be730};for(unsigned i=0;i<6;++i){uintptr_t fn=0;if(!nativeWindowContextRead(b+vt+offsets[i],&fn,8)||fn!=b+methods[i])return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1086;if(!nativeWindowContextRead(b+0x38b6550,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1087;if(!nativeWindowContextRead(b+0x38b6760,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1088;if(!nativeWindowContextRead(b+0x478d8b0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1089;if(!nativeWindowContextRead(b+0x478d8d0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1090;if(!nativeWindowContextRead(b+0x478d6d0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1091;if(!nativeWindowContextRead(b+0x478d6f0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1092;if(!nativeWindowContextRead(b+0x388e360,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1093;if(!nativeWindowContextRead(b+0x388e4b0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1094;if(!nativeWindowContextRead(b+0x38be730,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1095;if(!nativeWindowContextRead(b+0x31ba9d0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k205;if(!nativeWindowContextRead(b+0x31a5b90,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k204;if(!nativeWindowContextRead(b+0x31a5bb0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1096;if(!nativeWindowContextRead(b+0x38b64d0,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1097;if(!nativeWindowContextRead(b+0x38b6e90,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 {static constexpr const auto& p = ::compat_pins::tokens.k1098;if(!nativeWindowContextRead(b+0x38b6c30,bytes,sizeof(p))|| compat_pins::compare(bytes,p,sizeof(p)))return false;}
 return true;}
// Selection-only boundary: typed hierarchy/track flags and the complete Project
// object selected set. Musical payload and Piano child selection are not read.
static std::string path(const project_track_tree::Node&p){std::string s;for(auto n:p.path){if(!s.empty())s+='.';s+=std::to_string(n);}return s;}
static const project_track_tree::Node* part(const project_track_tree::Frame&tree,uintptr_t id){
 if(!tree.complete||id<0x20)return nullptr;
 auto found=std::find_if(tree.nodes.begin(),tree.nodes.end(),[&](const auto&n){return n.id==id;});
 if(found==tree.nodes.end()||found->track||!found->parent||!found->type.verified||!found->type.type||strcmp(found->type.type->kind,"midi_part")||found->type.primary!=id-0x20)return nullptr;
 return &*found;
}
// Cubase can propagate a Part selection to its group. Check the final observed
// set after the native notification pair; only ever write requested Part objects.
static void emitIDs(FILE*f,const std::vector<uintptr_t>&ids){fputc('[',f);for(size_t i=0;i<ids.size();++i)fprintf(f,"%s\"%llx\"",i?",":"",(unsigned long long)ids[i]);fputc(']',f);}
// The same Project track-view store accepts a primary, never a generic event.
// Both direct MAudioEvent and MAudioPartEvent use their own verified class
// map and the pinned GetSelected and SetSelected implementations. No new slots.
enum class ClipKind {Midi,Event,Container};
static bool selectedRole(uintptr_t b,uintptr_t id,ClipKind kind,uintptr_t&get){
 uintptr_t vt=0,set=0;
 const bool audio=kind!=ClipKind::Midi;
 const auto expected=kind==ClipKind::Container?0x5fa1b80:audio?0x5f968e8:0x5f3f960;
 return id>0x20&&nativeWindowContextRead(id-0x20,&vt,8)&&vt==b+expected&&
        nativeWindowContextRead(vt+0x140,&get,8)&&get==b+0x31a5bb0&&
        nativeWindowContextRead(vt+0x138,&set,8)&&(set==b+0x31ba9d0||(audio&&set==b+0x31a5b90));
}
struct ClipPlan {
 using IDs=std::vector<uintptr_t>;
 using Specs=std::vector<Spec>;
 Specs oldParts,oldAudio,parts,audio,oldContainers,containers;
 bool includeAudioParts=false;
 std::unordered_map<uintptr_t,const project_track_tree::Node*> index;
 std::unordered_set<uintptr_t> audioIds,containerIds;
 ClipKind kindOf(uintptr_t id)const{
  return containerIds.count(id)?ClipKind::Container:audioIds.count(id)?ClipKind::Event:ClipKind::Midi;
 }
 bool parse(const char*arg,IDs&expected,IDs&desired){
  auto take=[&](const char*next,Specs&values){
   const char*p=strchr(arg,':');
   if(!p||strncmp(p,next,strlen(next))||!specs(std::string(arg,p).c_str(),values))return false;
   arg=p+strlen(next);return true;
  };
  if(!take(":expected_audio=",oldParts)||!take(":parts=",oldAudio)||!take(":audio_events=",parts))return false;
  // Pulse4 clients do not supply a container scope. Never silently deselect
  // an Audio Part they could not see or reinterpret an event ID as a Part.
  includeAudioParts=strchr(arg,':')!=nullptr;
  if(includeAudioParts){
   if(!take(":expected_audio_parts=",audio)||!take(":audio_parts=",oldContainers)||!specs(arg,containers))return false;
  }else if(!specs(arg,audio))return false;
  for(auto*v:{&oldParts,&oldAudio,&oldContainers,&parts,&audio,&containers}){
   auto&ids=v==&oldParts||v==&oldAudio||v==&oldContainers?expected:desired;
   if(ids.size()+v->size()>size_t(bridge_ceiling::kRequestItems))return false;
   for(const auto&s:*v)ids.push_back(s.id);
  }
  return true;
 }
 bool bind(const project_track_tree::Frame&tree,uintptr_t b,const char*&error){
  using Node=project_track_tree::Node;
  std::unordered_map<uintptr_t,const Node*> tracks;
  for(const auto&n:tree.nodes)if(n.track&&!tracks.emplace(n.id,&n).second)return false;
  for(const auto&n:tree.nodes){
   if(n.track||!n.type.verified||!n.type.type||n.id<=0x20||n.type.primary!=n.id-0x20||n.path.size()<2)continue;
   auto parent=tracks.find(n.parent);
   if(parent==tracks.end()||parent->second->path.size()+1!=n.path.size()||
      !std::equal(parent->second->path.begin(),parent->second->path.end(),n.path.begin()))continue;
   const auto kind=n.type.type->kind;
   if(!strcmp(kind,"audio_event"))audioIds.insert(n.id);
   else if(includeAudioParts&&!strcmp(kind,"audio_part"))containerIds.insert(n.id);
   else if(strcmp(kind,"midi_part"))continue;
   if(!index.emplace(n.id,&n).second)return false;
  }
  // Verify both the objects being deselected and the new targets before
  // changing any of them. A path alone or an ID alone is insufficient.
  for(auto*v:{&oldParts,&oldAudio,&oldContainers,&parts,&audio,&containers})for(const auto&s:*v){
   const auto kind=v==&oldContainers||v==&containers?ClipKind::Container:
                   v==&oldAudio||v==&audio?ClipKind::Event:ClipKind::Midi;
   const auto it=index.find(s.id);
   if(it==index.end()||kindOf(s.id)!=kind||path(*it->second)!=s.path)return false;
   uintptr_t fn=0;
   if(!selectedRole(b,s.id,kind,fn)){
    error=kind==ClipKind::Container?"Audio_Part_selection_primary_role_unverified":
          kind==ClipKind::Event?"Audio_event_selection_primary_role_unverified":"MIDI_Part_selection_primary_role_unverified";
    return false;
   }
  }
  return true;
 }
 bool known(const IDs&ids)const{
  return std::all_of(ids.begin(),ids.end(),[&](uintptr_t id){return index.count(id)!=0;});
 }
 void emit(FILE*f,const char*prefix,const IDs&ids)const{
  IDs midiIds,eventIds,partIds;
  for(auto id:ids)if(index.count(id)){
   if(containerIds.count(id))partIds.push_back(id);
   else (audioIds.count(id)?eventIds:midiIds).push_back(id);
  }
  fprintf(f,",\"%s_selected_part_ids\":",prefix);emitIDs(f,midiIds);
  fprintf(f,",\"%s_selected_audio_event_ids\":",prefix);emitIDs(f,eventIds);
  if(includeAudioParts){fprintf(f,",\"%s_selected_audio_part_ids\":",prefix);emitIDs(f,partIds);}
 }
};
static void operation(FILE*f,const char*arg,bool includeAudio=false){unsigned pid=0;unsigned long long root=0,hwnd=0;int n=0;
 if(!arg||strlen(arg)>=bridge_ceiling::kWireBytes||sscanf(arg,"expected_pid=%u:expected_root=%llx:hwnd=%llx:expected_selected=%n",&pid,&root,&hwnd,&n)!=3||!n||!pid||!root||!hwnd||pid!=GetCurrentProcessId()){controlError(f,"explicit_PID_root_ProjectHWND_expected_set_and_target_set_required");return;}
 std::vector<uintptr_t>expected,desired;std::vector<Spec>requested;ClipPlan clips;
 if(includeAudio){
  if(!clips.parse(arg+n,expected,desired)){controlError(f,"invalid_explicit_Project_clip_selection_sets");return;}
 }else{
  const char*split=strchr(arg+n,':');
  if(!split||strncmp(split,":parts=",7)||strchr(split+7,':')){controlError(f,"explicit_PID_root_ProjectHWND_expected_set_and_target_set_required");return;}
  if(!idList(std::string(arg+n,split).c_str(),expected)||!specs(split+7,requested)){controlError(f,"invalid_explicit_Project_MIDI_selection_sets");return;}
  for(auto&s:requested)desired.push_back(s.id);
 }
 Context c;c.includeAudio=includeAudio;c.includeAudioParts=clips.includeAudioParts;c.ownerPartIds=expected;c.ownerPartIds.insert(c.ownerPartIds.end(),desired.begin(),desired.end());c.b=(uintptr_t)GetModuleHandleW(nullptr);c.hwnd=(uintptr_t)hwnd;auto done=[&]{c.clear();};if(!profile(c.b)||!nativeWindowContextBinary(c.b)||!project_part_selection::profile(c.b,nativeWindowContextRead)||!repeat_recipient::profile(c.b,nativeWindowContextRead)){controlError(f,"unsupported_Project_selection_writer_binary");return;}
 c.project=currentProjectOwned();if(!c.project||(uintptr_t)c.project!=(uintptr_t)root){done();controlError(f,"expected_active_root_mismatch");return;}if(collectNativeOrdinaryEditPending().any()){done();controlError(f,"pending_receipts_require_resolution_before_selection_change");return;}
 const char*error=nullptr;void*history=checkedProjectHistory(c.project,&error);using Entry=void*(*)(void*);using Flag=bool(*)(void*);if(!history||bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))){done();controlError(f,error?error:"history_inhibited_or_group_active");return;}bool grouped=bridge_edit::recordingWrite()&&bridge_edit::historyBusy(slot<Flag>(history,14)(history));
 auto undo=grouped?nullptr:bridge_edit::top<Entry>(history),redo=grouped?nullptr:bridge_edit::redo<Entry>(history);
 if(!c.bindWindow()){auto e=c.error;done();controlError(f,e);return;}
 auto tree=project_track_tree::capture(c.project,true);if(!tree.complete){done();controlError(f,"complete_formal_tree_required");return;}
 if(includeAudio&&!clips.bind(tree,c.b,error)){done();controlError(f,error?error:"fresh_explicit_clip_type_ID_and_path_join_failed");return;}
 for(auto&s:requested){auto p=part(tree,s.id);if(!p||path(*p)!=s.path){done();controlError(f,"fresh_explicit_Part_ID_path_join_failed");return;}}
 std::vector<uintptr_t>before,after,otherBefore,otherAfter;if(!captureSet(c,before,error,otherBefore)||!sameSet(before,expected)){done();controlError(f,error?error:"expected_current_Project_selected_set_changed");return;}
 if(includeAudio&&!otherBefore.empty()){done();controlError(f,"current_selection_contains_objects_outside_requested_clip_scope");return;}
 if(!includeAudio)for(auto id:before)if(!part(tree,id)){done();controlError(f,"selected_Part_not_in_complete_formal_tree");return;}
 auto validHistory=[&](){
  const char*e=nullptr;
  if(!c.active()||checkedProjectHistory(c.project,&e)!=history)return false;
  const bool busy=bridge_edit::historyBusy(slot<Flag>(history,14)(history));
  if(bridge_edit::groupedBlocks(busy))return false;
  return grouped ? (busy&&bridge_edit::recordingWrite()) :
          (bridge_edit::top<Entry>(history)==undo&&bridge_edit::redo<Entry>(history)==redo);
 };
 // Retain native store lifetime exactly as existing formalEditorSelection does.
 auto store=c.store;((unsigned(*)(void*))(c.b+0x39c19a0))((void*)store);unsigned calls=0;bool began=false,ended=false,transport=true;
 auto change=[&](uintptr_t object,bool selected){
   uintptr_t get=0;
   if(!selectedRole(c.b,object,clips.kindOf(object),get))return false;
   bool current=((bool(*)(void*))get)((void*)(object-0x20));
   if(current==selected)return true;
   ((bool(*)(void*,void*))(c.b+(selected?0x38b6550:0x38b6760)))((void*)store,(void*)(object-0x20));++calls;return true;
 };
 // Keep host selection notifications paired. No event pumping or yield between
 // writes. A fresh tree is checked after begin and after end, not for every Part.
 if(!sameSet(before,desired)){
  if(!validHistory()||!c.bindWindow()||c.store!=store)transport=false;
  else{
   ((void(*)(void*))(c.b+0x478d8b0))((void*)store);began=true;
   std::vector<uintptr_t>now,nonMidi;
   transport=validHistory()&&c.bindWindow()&&c.store==store&&
       project_track_tree::same(tree,project_track_tree::capture(c.project,true))&&
       captureSet(c,now,error,nonMidi)&&sameSet(now,before)&&sameSet(nonMidi,otherBefore);
   const std::unordered_set<uintptr_t>wanted(desired.begin(),desired.end());
   if(transport)for(auto id:before)if(!wanted.count(id)&&(!validHistory()||!change(id,false))){transport=false;break;}
   // A group deselection above may have cleared an initially selected target.
   if(transport)for(auto id:desired)if(!validHistory()||!change(id,true)){transport=false;break;}
   ((void(*)(void*))(c.b+0x478d8d0))((void*)store);ended=true;
  }
 }
 bool boundary=validHistory()&&c.bindWindow()&&c.store==store&&project_track_tree::same(tree,project_track_tree::capture(c.project,true));
 bool known=boundary&&captureSet(c,after,error,otherAfter);
 if(includeAudio&&known&&(!otherAfter.empty()||!clips.known(after))){
  known=false;error="native_selection_contains_unresolved_or_nonclip_objects_no_retry";
 }
 // Selection is owned by Cubase. A group can legitimately add its other
 // members synchronously. Accept a strict superset only after a verified
 // selection call and a complete, unchanged typed scene. Clearing a set,
 // missing a target, or observing an unknown member is never expansion.
 const bool qualified=transport&&boundary&&known&&(!began||ended);
 const bool exact=qualified&&sameSet(after,desired);
 bool expanded=qualified&&began&&ended&&calls>0&&!desired.empty()&&after.size()>desired.size()
               &&sameSet(otherBefore,otherAfter);
 if(expanded){
  std::unordered_set<uintptr_t> present(after.begin(),after.end());
  expanded=present.size()==after.size()&&std::all_of(desired.begin(),desired.end(),[&](auto id){return present.count(id)!=0;});
  if(expanded&&!includeAudio)for(auto id:after)if(!part(tree,id)){expanded=false;break;}
 }
 const bool effect=exact||expanded;
 fprintf(f,"\"selection_expanded_by_host\":%s,\"exact_selection\":%s,",expanded?"true":"false",exact?"true":"false");
 ((unsigned(*)(void*))(c.b+0x39c19c0))((void*)store);
 fprintf(f,"\"other_selected_before\":%zu,\"other_selected_after\":%zu,\"other_selection_preserved\":%s,\"history_grouped\":%s,",
  otherBefore.size(),otherAfter.size(),known&&sameSet(otherBefore,otherAfter)?"true":"false",grouped?"true":"false");
 fprintf(f,"\"ok\":%s,\"read_only\":false,\"selection_mutation_calls\":%u,\"before_notified\":%s,\"after_notified\":%s,\"effect_verified\":%s,\"current_selected_set_complete\":%s,\"selection_proof_scope\":\"Project_object_set_typed_tree_track_selection_and_history\",\"selection_tree_and_history_preserved\":%s,\"full_music_payload_compared\":false,\"child_event_selection_compared\":false,\"whole_known_MIDI_graph_and_track_selection_unchanged\":false,\"history_unchanged\":%s,\"native_Submit_called\":false,\"native_Undo_called\":false,\"automatic_retry\":false",effect?"true":"false",calls,began?"true":"false",ended?"true":"false",effect?"true":"false",known?"true":"false",boundary?"true":"false",grouped?"null":boundary?"true":"false");
 explicit_selection_owner::emit(f,c.ownerProof);
 if(includeAudio){
  clips.emit(f,"before",before);clips.emit(f,"requested",desired);clips.emit(f,"current",after);
 }else{
  fputs(",\"before_selected_part_ids\":",f);emitIDs(f,before);
  fputs(",\"requested_selected_part_ids\":",f);emitIDs(f,desired);
  fputs(",\"current_selected_part_ids\":",f);emitIDs(f,after);
 }
 fputs(",\"error\":",f);jsonString(f,effect?nullptr:!boundary?"context_history_tree_or_track_selection_changed":!known?error:"native_group_or_observer_selection_differs_explicit_target_inspect_no_retry");fputs(",\"restoration\":\"fresh_same_operation_with_expected_current_set_and_original_ID_path_set_not_history_Undo\",\"unassessed\":\"MIDI_and_Audio_payload_Piano_child_selection_scroll_current_primary_focus_and_linkedMixer\"}",f);done();
}
}
