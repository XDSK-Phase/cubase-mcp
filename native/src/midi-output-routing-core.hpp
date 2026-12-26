#pragma once
#include "midi-track-routing-read-core.hpp"
#include <algorithm>
namespace midi_output_routing {
using namespace midi_track_routing_read;
struct Catalog {uintptr_t owner=0;bool complete=false;std::string error;Snapshot route;std::vector<Port>destinations;
 // Fifth round: current outputs that are not MME sockets (e.g. a VST instrument input) are kept as
 // explicit "non-MME" peers instead of failing the whole catalog; ownerSource says how the MME device was found.
 unsigned nonMmeCurrent=0;const char*ownerSource="none";};
// Fifth round: when the track's current output is not an MME socket, locate the single stock
// "Windows MIDI" PMmeMidiDevice (vt 5ecd108) through the device tree. Live 3f6e6e host (PID 63340):
// [image+7780270] = VST Mixer (vt 628ec10, also the loudness owner root); VST Mixer+0x30 = parent
// "Device Root" (base PDevice vt 5ec9928, its own +0x30 parent = 0); Device Root+0x38 = children
// collection (vt 6595b28, count +0x1c, items +0x20) listing VST Mixer and "Windows MIDI"; the MME
// device's own +0x30 points back to Device Root. Every link is checked both ways; read only.
template<class Read>uintptr_t mmeDeviceFromRoot(Read&read,uintptr_t image,std::string&why){
 uintptr_t mixer=0,vt=0,root=0,parent=1,kids=0,items=0;int32_t n=0;
 if(!pointer(read,image,0x7780270,mixer)||!mixer||!pointer(read,mixer,0,vt)||vt!=image+0x628ec10){why="device_root_lookup:vst_mixer_device_unqualified";return 0;}
 if(!pointer(read,mixer,0x30,root)||!root||!pointer(read,root,0,vt)||vt!=image+0x5ec9928||!pointer(read,root,0x30,parent)||parent){why="device_root_lookup:device_root_unqualified";return 0;}
 if(!pointer(read,root,0x38,kids)||!kids||!pointer(read,kids,0,vt)||vt!=image+0x6595b28||!field(read,kids,0x1c,&n,4)||n<1||n>256||!pointer(read,kids,0x20,items)||!items){why="device_root_lookup:children_collection_unqualified";return 0;}
 uintptr_t found=0;bool mixerSeen=false;
 for(int32_t i=0;i<n;++i){uintptr_t child=0,back=0;if(!pointer(read,items,size_t(i)*8,child)||!child||!pointer(read,child,0,vt)){why="device_root_lookup:child_unreadable";return 0;}
  if(child==mixer)mixerSeen=true;if(vt!=image+0x5ecd108)continue;if(found){why="device_root_lookup:multiple_MME_devices";return 0;}
  if(!pointer(read,child,0x30,back)||back!=root){why="device_root_lookup:MME_device_parent_link_mismatch";return 0;}found=child;}
 if(!mixerSeen){why="device_root_lookup:device_root_does_not_list_vst_mixer";return 0;}
 if(!found){why="device_root_lookup:no_MME_device_registered";return 0;}
 return found;}
template<class Read>Catalog capture(Read&read,uintptr_t image,uintptr_t primary,uintptr_t ownerHint=0){Catalog c;c.owner=ownerHint;if(ownerHint)c.ownerSource="snapshot";c.route=midi_track_routing_read::capture(read,image,primary);if(!c.route.complete){c.error=std::string("current_route_graph_incomplete:")+(c.route.error.empty()?"unknown":c.route.error);return c;}
 for(auto&p:c.route.output.connections){uintptr_t vt=0;if(p.vt!=image+0x5ecd988){++c.nonMmeCurrent;continue;}if(!pointer(read,p.owner,0,vt)||vt!=image+0x5ecd108||(c.owner&&c.owner!=p.owner)){c.error="current_MME_outputs_must_belong_to_one_source_proven_MME_device";return c;}if(!c.owner)c.ownerSource="current_MME_connection";c.owner=p.owner;}
 if(!c.owner){std::string why;c.owner=mmeDeviceFromRoot(read,image,why);if(!c.owner){c.error=c.nonMmeCurrent?"current_output_is_not_MME_and_"+why:"current_MME_output_owner_required_and_"+why;return c;}c.ownerSource="device_root_lookup";}
 uintptr_t ownerVT=0;if(!pointer(read,c.owner,0,ownerVT)||ownerVT!=image+0x5ecd108){c.error="MME_owner_identity_unavailable";return c;} uintptr_t storage=0;int32_t n=0,cap=0;if(!inputDirectoryHeader(read,c.owner,image,storage,n,cap)||n<1||!storage){c.error="MME_destination_array_not_complete_bounded64";return c;}
 for(int i=0;i<n;++i){uintptr_t id=0;if(!pointer(read,storage,size_t(i)*8,id)){c.error="destination_pointer_unreadable";return c;}auto p=port(read,image,id);if(!p.complete||p.self.vt!=image+0x5ecd988||p.self.owner!=c.owner){c.error="destination_socket_or_graph_role_unknown";return c;}for(auto&q:c.destinations)if(q.self.id==id){c.error="duplicate_destination_identity";return c;}c.destinations.push_back(p);}for(auto&p:c.route.output.connections){if(p.vt!=image+0x5ecd988)continue;bool found=false;for(auto&q:c.destinations)found|=q.self.id==p.id;if(!found){c.error="current_destination_not_in_owner_catalog";return c;}}c.complete=true;return c;}
inline std::vector<uintptr_t>ids(const Port&p){std::vector<uintptr_t>v;for(auto&q:p.connections)v.push_back(q.id);std::sort(v.begin(),v.end());return v;}
inline bool sameHeader(const Peer&a,const Peer&b){return a==b;}
inline bool samePort(const Port&a,const Port&b){if(!a.complete||!b.complete||!sameHeader(a.self,b.self)||ids(a)!=ids(b))return false;for(auto&p:a.connections){auto q=std::find_if(b.connections.begin(),b.connections.end(),[&](const Peer&x){return x.id==p.id;});if(q==b.connections.end()||!(p==*q))return false;}return true;}
inline bool same(const Catalog&a,const Catalog&b){if(!a.complete||!b.complete||a.owner!=b.owner||a.route.primary!=b.route.primary||a.route.data!=b.route.data||a.route.playback!=b.route.playback||a.route.binding!=b.route.binding||!samePort(a.route.input,b.route.input)||!samePort(a.route.output,b.route.output)||a.destinations.size()!=b.destinations.size())return false;for(auto&p:a.destinations){auto q=std::find_if(b.destinations.begin(),b.destinations.end(),[&](const Port&x){return x.self.id==p.self.id;});if(q==b.destinations.end()||!samePort(p,*q))return false;}return true;}
// Exact graph change only: all other source/destination peers and typed headers must survive.
inline bool effect(const Catalog&a,const Catalog&b,const std::vector<uintptr_t>&targets,std::string&why){
 if(!a.complete||!b.complete||a.owner!=b.owner||a.route.primary!=b.route.primary||a.route.data!=b.route.data||a.route.playback!=b.route.playback||a.route.binding!=b.route.binding||!samePort(a.route.input,b.route.input)||!sameHeader(a.route.output.self,b.route.output.self)||a.destinations.size()!=b.destinations.size()){why="source_identity_input_or_catalog_changed";return false;}
 auto wanted=targets;std::sort(wanted.begin(),wanted.end());if(ids(b.route.output)!=wanted){why="requested_destination_set_not_observed";return false;}
 for(auto&p:a.destinations){auto q=std::find_if(b.destinations.begin(),b.destinations.end(),[&](const Port&x){return x.self.id==p.self.id;});if(q==b.destinations.end()||!sameHeader(p.self,q->self)){why="destination_header_or_identity_changed";return false;}auto v=ids(p);v.erase(std::remove(v.begin(),v.end(),a.route.output.self.id),v.end());if(std::find(wanted.begin(),wanted.end(),p.self.id)!=wanted.end())v.push_back(a.route.output.self.id);std::sort(v.begin(),v.end());if(v!=ids(*q)){why="unrelated_destination_connections_changed";return false;}for(auto&peer:p.connections)if(peer.id!=a.route.output.self.id){auto z=std::find_if(q->connections.begin(),q->connections.end(),[&](const Peer&x){return x.id==peer.id;});if(z==q->connections.end()||!(peer==*z)){why="unrelated_connected_peer_payload_changed";return false;}}}
 return true;
}
struct Execution {
    bool attempted=false,clearCalled=false,clearOK=false,knownAfter=false,verified=false;
    bool restoreCalled=false,restored=false;
    unsigned connectCalls=0;
    std::vector<bool>connectResults;
    Catalog after;std::string error;
};
// Both MME and VST destinations use the same connect/clear workers. The worker
// only has clear-ALL, so preserve the graph on additions. On a failed replacement
// restore only if this is still our exact partial graph and every original peer
// is still present in the same session. Never replay a failed connect.
template<class Ops>Execution replace(Ops&ops,const Catalog&before,const std::vector<uintptr_t>&targets){
    Execution r;
    if(!before.complete){r.error="complete_snapshot_required";return r;}
    auto wanted=targets;
    std::sort(wanted.begin(),wanted.end());
    auto member=[](const Catalog&c,uintptr_t id)->const Peer* {
        for(const auto&d:c.destinations)if(d.self.id==id)return &d.self;
        return nullptr;
    };
    if(std::adjacent_find(wanted.begin(),wanted.end())!=wanted.end() ||
       std::any_of(wanted.begin(),wanted.end(),[&](uintptr_t id){return !member(before,id);})){
        r.error="fresh_unique_catalog_destinations_required";return r;
    }
    if(!ops.preflight()){r.error="expected_current_snapshot_or_protected_frame_changed";return r;}
    auto original=ids(before.route.output);
    if(original==wanted){r.knownAfter=r.verified=true;r.after=before;return r;}
    const uintptr_t source=before.route.output.self.id;
    const bool additive=std::includes(wanted.begin(),wanted.end(),original.begin(),original.end());
    std::vector<uintptr_t> partial=additive?original:std::vector<uintptr_t>{};
    r.attempted=true;
    if(!additive){r.clearCalled=true;r.clearOK=ops.clear(source);}
    if(additive||r.clearOK)for(auto id:targets){
        if(additive&&std::binary_search(original.begin(),original.end(),id))continue;
        ++r.connectCalls;
        const bool ok=ops.connect(source,id);r.connectResults.push_back(ok);
        if(!ok)break;
        partial.push_back(id);
    }
    r.after=ops.capture();r.knownAfter=r.after.complete;
    if(!r.knownAfter||!ops.protectedAfter()){
        r.error="routing_context_changed_after_attempt_no_restore";return r;
    }
    if(effect(before,r.after,targets,r.error)){r.verified=true;return r;}
    if(same(before,r.after)){r.restored=true;return r;}
    // An unrelated edit, an unknown side effect or a different owner is not ours to roll back.
    std::string ignored;
    if(!effect(before,r.after,partial,ignored))return r;
    for(const auto&peer:before.route.output.connections){
        const auto* now=member(r.after,peer.id);
        if(now? !(*now==peer) : !ops.formerPeerCurrent(peer))return r;
    }
    r.restoreCalled=true;
    if(partial.empty()||ops.clear(source)){
        for(const auto&peer:before.route.output.connections)if(!ops.connect(source,peer.id))break;
    }
    r.after=ops.capture();r.knownAfter=r.after.complete;
    r.restored=r.knownAfter&&ops.protectedAfter()&&same(before,r.after);
    if(!r.restored)r.error="requested_route_failed_original_route_not_fully_restored";
    return r;
}
}
