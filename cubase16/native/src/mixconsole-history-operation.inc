#pragma once
// MixConsole has its own history. In 15 even the command service's state
// method can move that history. A query must never go through that method.
// One explicit request -> one standard command dispatch -> observe the host.
// The lookup uses the owning history, not its lazily created UI filter.
#include <climits>
#include <chrono>
#include "bridge-collection-ceiling.hpp"
namespace mixconsole_history {
using Lookup = Result (*)(void*, const unsigned char*, void**);
using Command = Result (*)(void*, const char*, const char*);
static const char kCategory[] = "MixConsole History";
static const char kUndo[] = "Undo MixConsole Step";
static const char kRedo[] = "Redo MixConsole Step";
// R11 (build 42): SEH through bridge_edit::sehFilter -- a host fault is recorded (the writeSnapshot wrapper then taints
// the bridge) and no further host call is made. INT_MIN = fault.
static Result runRaw(void* service, const char* command) { return slot<Command>(service, 7)(service, kCategory, command); }
static int run(void* service, const char* command) { __try { return (int)runRaw(service, command); } __except (bridge_edit::sehFilter(GetExceptionInformation(), "mixconsole_command_run")) { return INT_MIN; } }
// Build 45 (d42 live, second half): the MixConsole Undo DID restore the replaced plug-in, but AFTER the reply (a later
// re-read held kHs Gain again, as a new instance). With the optional slot clause the step now waits for the slot
// itself -- polling (posted messages pumped, input not taken) for at most kVerifyBudgetMs -- and verifies by the slot's
// plug-in class identity read back (the same capture insert_plugin uses), not by command states.
//   ...:track_id=<epoch>-<serial>:slot=<0..15>:expect_cid=<32 hex>
static const DWORD kVerifyBudgetMs = 2000;
struct SlotVerify { bool on = false; p0_background_plugin_load::Request request; NativePluginUID expected{}; };
static bool parseVerify(unsigned pid, unsigned long long root, const char* rest, SlotVerify& v, bool guarded) {
    if (!rest || !*rest) return true;
    char track[64]{}, cid[40]{};
    int slotIndex = -1, used = 0;
    unsigned long long ref=0;
    char wire[256];
    if (sscanf_s(rest, ":track_id=%63[0-9a-fA-F-]:slot=%d:expect_cid=%32[0-9a-fA-F]%n", track, (unsigned)sizeof(track), &slotIndex, cid, (unsigned)sizeof(cid), &used)==3) {
        if(!used || rest[used] || slotIndex<0 || slotIndex>15 || strlen(cid)!=32)return false;
        snprintf(wire, sizeof wire, "retain_scoped_plugin_load:expected_pid=%u:expected_root=%llx:track_id=%s:section=Inserts:slot=%d:receipt=1", pid, root, track, slotIndex);
    } else {
        if(!guarded || sscanf_s(rest, ":track_id=%63[0-9a-fA-F-]:track_ref=%16llx:expect_cid=%32[0-9a-fA-F]%n", track,
            (unsigned)sizeof(track), &ref, cid, (unsigned)sizeof(cid), &used)!=3 || !ref || !used || rest[used] || strlen(cid)!=32)return false;
        snprintf(wire, sizeof wire, "retain_scoped_plugin_load:expected_pid=%u:expected_root=%llx:track_id=%s:section=Synth:track_ref=%llx:receipt=1", pid, root, track, ref);
    }
    if (!p0_background_plugin_load::parse(wire, v.request) || !parsePluginCID(cid, &v.expected) || pluginUIDZero(v.expected)) return false;
    v.on = true;
    return true;
}
// The MixConsole "Channels" node, found the same way the dispatcher finds it. The mixer service stays referenced while used.
struct ChannelsLease { BridgeUnknown* mixer = nullptr; void* channels = nullptr; ~ChannelsLease() { if (mixer) mixer->release(); } };
static bool channelsLease(ChannelsLease& l) {
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    if (slot<Lookup>(liveBroker, 3)(liveBroker, mixerID, reinterpret_cast<void**>(&l.mixer)) != OK || !l.mixer) return false;
    using Find = void* (*)(void*, const char*, int32_t); using Count = int32_t (*)(void*); using Child = void* (*)(void*, int32_t); using Name = const char* (*)(void*);
    void* root = slot<Find>(l.mixer, 6)(l.mixer, "VST Mixer", 0);
    if (!root) return false;
    const int32_t n = slot<Count>(root, 10)(root);
    for (int32_t i = 0; n >= 0 && (size_t)n <= bridge_ceiling::kMixerChannels && i < n; ++i) {   // L9 (build 46a): was 4096
        void* c = slot<Child>(root, 11)(root, i);
        const char* name = c ? slot<Name>(c, 3)(c) : nullptr;
        if (name && !strcmp(name, "Channels")) { l.channels = c; return true; }
    }
    return false;
}
// 15.0.30.287 only. See lanes/mh-static/MAP.md for the field and class proofs.
// All reads below are memory-only. Neither the map factory nor a command's
// state probe is safe here. h is the mapped interface, not its complete object.
// Separate project-history title helper, also used by bridge-runtime-d30.
static bool entryLabelOf(uintptr_t entry, std::wstring& out) {
    out.clear();
    void* e = (void*)entry; uint32_t flags = 0; void* text = nullptr;
    if (!entry || !supportedHistoryEntry(e) || !readableNative((unsigned char*)e + 0x88, 4)) return false;
    memcpy(&flags, (unsigned char*)e + 0x88, 4);
    const size_t n = flags & 0x3fffffff; const bool wide = (flags & 0x40000000) != 0;
    if (n > 255 || !nativePointerAt(e, 0x80, &text) || (n && (!text || !readableNative(text, n * (wide ? 2 : 1))))) return false;
    for (size_t i = 0; i < n; ++i) out.push_back(wide ? (wchar_t)((const uint16_t*)text)[i] : (wchar_t)((const unsigned char*)text)[i]);
    return true;
}
enum class Detail { Witness, Visible, Counts };
struct Top {
    bool global=false, mapConstructed=false, found=false, historyClassKnown=false, readOk=false;
    uintptr_t mixer=0, history=0, historyVtRva=0, top=0, redo=0, topVtRva=0, redoVtRva=0;
    uintptr_t rawTop=0, rawRedo=0, queued=0, tracked=0,timed=0,cursor=0;
    size_t mapSize=0;
    std::wstring topLabel, redoLabel;
    bool topLabelRead=false, redoLabelRead=false;
    int undoCount=-1, redoCount=-1;
    bool pendingKnown=false, busyKnown=false, busy=false;
    size_t pendingValues=0, pendingActions=0, trackedDepth=0;
    const char* why=nullptr;
    bool pending() const {return pendingKnown && (pendingValues || pendingActions || trackedDepth);}
    bool ready() const {
        return readOk && pendingKnown && !pending() && busyKnown && !busy && (!found || historyClassKnown);
    }
};
template<class T> static bool field(uintptr_t p,size_t offset,T& value) {
    return p && p<=UINTPTR_MAX-offset && nativeWindowContextRead(p+offset,&value,sizeof value);
}
// Both 15 maps use an MSVC ordered tree. The first value is a pointer, the
// listener's is inline. A failed read is never interpreted as a missing key.
static bool lookup(uintptr_t map,uintptr_t key,uintptr_t& value,uintptr_t& head,size_t& size) {
    value=0;
    if (!key || !field(map,0,head) || !field(map,8,size)) return false;
    if (!head) return !size;
    uintptr_t node=0;
    unsigned char nil=0;
    if (!field(head,0x19,nil) || nil!=1 || !field(head,8,node) || (node==head)!=(size==0)) return false;
    size_t steps=0;
    while (node!=head) {
        uintptr_t k=0;
        if (++steps>bridge_ceiling::kNestingDepth || steps>size || !field(node,0x19,nil) || nil ||
            !field(node,0x20,k)) return false;
        if (k==key) {
            if (node>UINTPTR_MAX-0x28) return false;
            value=node+0x28;return true;
        }
        if (!field(node,k>key?0:0x10,node)) return false;
    }
    return true;
}
// One short-lived numeric witness for SetFx. No project, plugin, history or action
// reference is retained. An address supplied by a client (or a previous call) is
// compared only, never used for a native read.
struct ActionView {
    uintptr_t head=0, link=0, source=0, active=0, item=0;
    int32_t count=-1;
    bool single=false, aligned=false;
};
static bool readAction(uintptr_t image,uintptr_t a,ActionView& v) {
    uintptr_t vt=0,first=0,next=0,items=0;
    if (!a || !field(a,0,vt) || vt!=image+0x62a7740 ||
        !field(a,0x18,vt) || vt!=image+0x62a67a8 ||
        !field(a,0x34,v.count) || v.count<0 || size_t(v.count)>bridge_ceiling::kChildrenPerNode ||
        !field(a,0xd0,v.head) || !v.head || !field(v.head,0,first) || !first) return false;
    if (v.count && (!field(a,0x38,items) || !field(items,0,v.item) || !v.item)) return false;
    if (first==v.head) return true;
    v.link=first;
    if (!field(first,0,next) || !next || next==first || !field(first,0x10,v.source) || !v.source ||
        !field(v.source,0xd8,v.active)) return false;
    v.single=next==v.head;
    v.aligned=v.single && v.count==1 && v.source<=UINTPTR_MAX-0x10 && v.item==v.source+0x10 &&
        field(v.source,0,vt) && vt==image+0x62a7600 && field(v.item,0,vt) && vt==image+0x62a76e8;
    return true;
}
static void emitAction(FILE* f,const ActionView& v) {
    fprintf(f,"{\"head\":\"%llx\",\"link\":\"%llx\",\"source\":\"%llx\",\"active\":\"%llx\","
        "\"item\":\"%llx\",\"count\":%d,\"single\":%s,\"aligned\":%s}",
        (unsigned long long)v.head,(unsigned long long)v.link,(unsigned long long)v.source,
        (unsigned long long)v.active,(unsigned long long)v.item,(int)v.count,
        v.single?"true":"false",v.aligned?"true":"false");
}
struct InsertGuard {
    unsigned long long request=0,token=0,root=0,epoch=0;
    unsigned pid=0,thread=0,serial=0;
    int index=-1;
    unsigned long long trackRef=0;
    unsigned sampled=0;
    unsigned long long started=0;
    std::wstring label;
    const char* sealedAt=nullptr;
    const char* lost=nullptr;
    uint32_t priorStamp=0;
    uintptr_t slotOwner=0,instance=0,mixer=0,history=0,prior=0,below=0,entry=0,cursor=0;
    uint32_t stamp=0;
    NativePluginUID original{},held{};
    ActionView start{},committed{};
};
static InsertGuard latestInsert;
static unsigned long long nextChallenge=0;
static void resetInsertGuard() { latestInsert=InsertGuard{}; }
static bool pendingState(uintptr_t image,Top& t) {
    const uintptr_t listener=image+0x7783900;
    uintptr_t vt=0,head=0,state=0;
    size_t size=0;
    if (!field(listener,0,vt) || vt!=image+0x62a6ab0 ||
        !field(listener,0xe8,t.trackedDepth) || t.trackedDepth>bridge_ceiling::kProjectNodes ||
        !lookup(listener+0x40,t.mixer,state,head,size) || !head) return false;
    if (!state) return true;
    // The first map holds values awaiting the timed Idle pass. The second
    // map (state+0x10) caches recent values and is NOT a pending marker.
    uintptr_t first=0,root=0,tracked=0,timed=0;
    if (!field(state,0,first) || !field(state,8,t.pendingValues) || !field(first,8,root) || !root ||
        t.pendingValues>bridge_ceiling::kProjectNodes || (first==root)!=(t.pendingValues==0) ||
        !field(state,0x28,tracked) || !field(state,0x30,timed)) return false;
    // A shell may stay allocated. A non-empty source list for a just-observed
    // SetFx can precede +34, but allocation alone never disables manual Undo.
    const auto pendingAction=[&](uintptr_t action) {
        if (!action) return true;
        int32_t n=0;
        if (!field(action,0,vt) || vt!=image+0x62a7740 ||
            !field(action,0x34,n) || n<0 || size_t(n)>bridge_ceiling::kChildrenPerNode) return false;
        bool source=false;
        if (!n && action==latestInsert.entry && t.mixer==latestInsert.mixer) {
            ActionView v;
            if (!readAction(image,action,v)) return false;
            source=v.link && v.active;
        }
        if (n || source) { ++t.pendingActions; t.queued=action; }
        return true;
    };
    t.tracked=tracked; t.timed=timed;
    return pendingAction(tracked) && pendingAction(timed);
}
struct NodeView { uintptr_t vt,entry,older,newer; };
static bool nodeView(uintptr_t image,uintptr_t at,NodeView& node) {
    return field(at,0,node) && node.vt==image+0x664b330;
}
using Clock=std::chrono::steady_clock;
// The UI filter is applied to each direction independently. Only the class
// qualified by the Cubase 15 map can be interpreted. No virtual calls.
static bool visibleAction(uintptr_t image,uintptr_t key,uintptr_t at,uintptr_t entry,bool redo,
                          Clock::time_point until,bool& visible) {
    uintptr_t vt=0,back=0,owner=0,head=0,p=0;
    int32_t state=0;
    visible=false;
    if (!field(entry,0,vt) || vt!=image+0x62a7740 || !field(entry,0xb8,back) || back!=at ||
        !field(entry,0x40,state) || state!=(redo?2:1) || !field(entry,0x110,owner)) return false;
    if (!owner || owner!=key) return true;
    if (!field(entry,0xd0,head) || !field(head,0,p)) return false;
    size_t seen=0;
    while (p!=head) {
        uintptr_t value=0,active=0,next=0;
        if (++seen>bridge_ceiling::kChildrenPerNode || (!(seen%16) && Clock::now()>=until) ||
            !field(p,0x10,value) || !field(value,0xd8,active) || !field(p,0,next) || next==p) return false;
        if (active) {visible=true;return true;}
        p=next;
    }
    return true;
}
// Derive only the title from the selected GDeviceAction's GDeviceChange
// strings. The UI can also use a separate action-level title override.
static bool itemLabel(uintptr_t image,uintptr_t entry,std::wstring& label) {
    int32_t n=0;
    uintptr_t vt=0,items=0;
    if (!field(entry,0x18,vt) || vt!=image+0x62a67a8 || !field(entry,0x34,n) ||
        n<=0 || size_t(n)>bridge_ceiling::kChildrenPerNode || !field(entry,0x38,items)) return false;
    const auto until=Clock::now()+std::chrono::milliseconds(2);
    std::wstring text;
    for (int32_t i=0;i<n;++i) {
        uintptr_t item=0,chars=0;
        uint32_t flags=0;
        if ((i && !(i%16) && Clock::now()>=until) || !field(items,sizeof(uintptr_t)*i,item) ||
            !field(item,0,vt) || vt!=image+0x62a76e8 || !field(item,0x30,vt) || vt!=image+0x5ec8c78 ||
            !field(item,0x38,chars) || !field(item,0x40,flags)) return false;
        const size_t length=flags&0x3fffffff;
        const bool wide=bool(flags&0x40000000);
        if (!length) continue;
        if (length>bridge_ceiling::kRequestItems || !chars) return false;
        // Bound work on corrupt strings; stop on a complete UTF-16 code point.
        const size_t take=length>1024?1024:length;
        std::wstring part(take,0);
        if (wide) {
            if (!nativeWindowContextRead(chars,part.data(),take*sizeof(wchar_t))) return false;
            if (take<length && part.back()>=0xd800 && part.back()<=0xdbff) part.pop_back();
        } else {
            std::string narrow(take,0);
            if (!nativeWindowContextRead(chars,narrow.data(),take)) return false;
            for (size_t j=0;j<take;++j) part[j]=(unsigned char)narrow[j];
        }
        if (!text.empty()) text+=L", ";
        text+=part;
        if (text.size()>=100) {text+=L" ...";break;}
    }
    if (text.empty()) return false;
    label=std::move(text);return true;
}
// A hot insert/clear witness checks only the physical edge. A polling read
// stops at the first visible entry. Only an explicit inspection or final
// step snapshot spends time counting, with no hard limit on the song size.
static bool direction(uintptr_t image,Top& t,uintptr_t sentinel,uintptr_t current,
                      const NodeView& cursor,bool redo,Detail detail) {
    uintptr_t at=redo?cursor.newer:current;
    uintptr_t previous=redo?current:cursor.newer;
    auto& entry=redo?t.redo:t.top;
    auto& count=redo?t.redoCount:t.undoCount;
    const auto until=Clock::now()+std::chrono::milliseconds(4);
    size_t seen=0;
    int total=0;
    while (redo?at!=0:at!=sentinel) {
        NodeView row{};
        bool visible=false;
        if (++seen>bridge_ceiling::kProjectNodes || (!(seen%16) && Clock::now()>=until) ||
            !nodeView(image,at,row) || !row.entry || (redo?row.older:row.newer)!=previous ||
            !visibleAction(image,t.mixer,at,row.entry,redo,until,visible)) return entry!=0;
        if (visible) {
            if (!entry) {
                entry=row.entry;
                (redo?t.redoVtRva:t.topVtRva)=0x62a7740;
            }
            ++total;
            if (detail!=Detail::Counts) return true;
        }
        if (detail==Detail::Witness) return false;
        previous=at;
        at=redo?row.newer:row.older;
    }
    if (!redo) {
        NodeView first{};
        if (!nodeView(image,sentinel,first) || first.entry || first.newer!=previous) return entry!=0;
    }
    count=total;return true;
}
static Top readTop(Detail detail=Detail::Counts) {
    Top t;
    NativeRegionCacheScope regions;
    const auto image=(uintptr_t)GetModuleHandleW(nullptr);
    uintptr_t holder=0,head=0,value=0,vt=0;
    if (!field(image,0x7765200,holder) || !field(holder,0xf8,t.mixer) || !t.mixer) {
        t.why="active_mixer_key_unavailable";return t;
    }
    t.global=true;
    t.pendingKnown=pendingState(image,t);
    if (!lookup(image+0x7783e70,t.mixer,value,head,t.mapSize)) {
        t.why="history_map_unreadable";return t;
    }
    t.mapConstructed=head!=0;
    if (!value) {
        t.readOk=true;t.busyKnown=true;t.undoCount=t.redoCount=0;
        t.why=head?"no_MixConsole_history_for_this_mixer_yet":"no_MixConsole_history_created_yet_in_this_session";
        return t;
    }
    if (!field(value,0,t.history) || !field(t.history,0,vt)) {t.why="history_object_unreadable";return t;}
    t.found=true;t.historyVtRva=vt-image;t.historyClassKnown=vt==image+0x6649e50;
    if (!t.historyClassKnown) {t.why="unrecognized_MixConsole_history_class";return t;}
    int32_t depth=0;
    uintptr_t open=0,current=0,first=0;
    if (!field(t.history,0x10,depth) || !field(t.history,0xa0,open)) {t.why="history_group_unreadable";return t;}
    t.busyKnown=true;t.busy=depth>0 || open!=0;
    NodeView cursor{},next{};
    if (!field(t.history,0x80,first) || !first || !field(t.history,0x88,current) ||
        !nodeView(image,current,cursor) || (first==current)!=(cursor.entry==0) ||
        (cursor.newer && !nodeView(image,cursor.newer,next))) {
        t.why="history_cursor_unreadable";return t;
    }
    t.cursor=current;t.rawTop=cursor.entry;t.rawRedo=next.entry;
    if (!direction(image,t,first,current,cursor,false,detail) ||
        !direction(image,t,first,current,cursor,true,detail) || (t.top && t.top==t.redo)) {
        t.why="MixConsole_filter_or_entry_unverified";return t;
    }
    if (detail==Detail::Counts) {
        if (t.top) t.topLabelRead=itemLabel(image,t.top,t.topLabel);
        if (t.redo) t.redoLabelRead=itemLabel(image,t.redo,t.redoLabel);
        if (t.undoCount<0 || t.redoCount<0) t.why="MixConsole_counts_incomplete";
    }
    t.readOk=true;
    return t;
}
static Head head() {
    if (bridge_edit::fault().any) return {};
    const auto t=readTop(Detail::Witness);
    Head h{t.mixer,t.history,t.top,t.ready() && (!t.found || t.rawTop==t.top) && !bridge_edit::fault().any,
           t.pendingKnown && t.pendingActions==1?t.queued:0, t.pending(), t.pendingValues,t.pendingActions,t.trackedDepth,t.tracked,t.timed,t.cursor,t.pendingKnown};
    h.stable=t.readOk && t.pendingKnown && t.busyKnown && !t.busy && t.historyClassKnown &&
             t.rawTop==t.top && !bridge_edit::fault().any;
    h.stampKnown=t.historyClassKnown && field(t.history,0x9c,h.stamp);
    return h;
}
// Only report identity facts that can be checked later. No second plugin load or replay.
static void transferWitness(FILE* f,const Head& before,unsigned long long id,uintptr_t owner,
                            bool replaced,unsigned pid,unsigned long long root,
                            unsigned long long epoch,unsigned serial,int index,uintptr_t instance,const NativePluginUID& original,const NativePluginUID* held,unsigned long long trackRef){
    if (bridge_edit::fault().any) return;
    const auto after=head();
    // Observation only. A queued action is not proof of a committed step.
    fprintf(f,"\"mixer_dispatch\":{\"ready_before\":%s,\"ready_after\":%s,\"prior\":\"%llx\",\"next\":\"%llx\","
              "\"queued\":\"%llx\",\"actions\":%zu,\"values\":%zu,\"depth\":%zu},",
              before.read?"true":"false", after.read?"true":"false",(unsigned long long)before.entry,
              (unsigned long long)after.entry,(unsigned long long)after.candidate,after.actions,after.values,after.depth);
    auto describeQueue=[&](const char* name, const Head& h) {
        fprintf(f,"\"%s\":{\"known\":%s,\"history\":\"%llx\",\"cursor\":\"%llx\",\"actions\":[",name,
                   h.known?"true":"false",(unsigned long long)h.history,(unsigned long long)h.cursor);
        for(int j=0;j!=2;++j) {
            auto p=j?h.timed:h.tracked;
            int32_t n=-1; uintptr_t vt=0,arr=0,id=0;
            if(p && field(p,0,vt) && vt==uintptr_t(GetModuleHandleW(nullptr))+0x62a7740 &&
               field(p,0x34,n) && n>0 && field(p,0x38,arr)) field(arr,0,id);
            fprintf(f,"%s{\"action\":\"%llx\",\"count\":%d,\"first\":\"%llx\"}",j?",":"",
                       (unsigned long long)p,(int)n,(unsigned long long)id);
        }
        fputs("]},",f);
    };
    // Before is an opaque identity only: no reads through pointers retained from the previous state.
    fprintf(f,"\"mixer_prior\":{\"known\":%s,\"history\":\"%llx\",\"cursor\":\"%llx\",\"pending\":%s,\"tracked\":\"%llx\",\"timed\":\"%llx\"},",
            before.known?"true":"false",(unsigned long long)before.history,(unsigned long long)before.cursor,before.pending?"true":"false",
            (unsigned long long)before.tracked,(unsigned long long)before.timed);
    describeQueue("mixer_after_dispatch",after);
    // A confirmed SetFx can return before the host's Idle commits +28. Only
    // claim the first new tracked action. Existing shells and folded steps
    // have no new, independently attributable boundary.
    const auto image=(uintptr_t)GetModuleHandleW(nullptr);
    ActionView v;
    const bool actionRead=after.known && after.tracked &&
        readAction(image,after.tracked,v);
    const char* issue =
        !before.read || !before.history || !before.cursor || before.pending || before.tracked || before.timed ?
            "prior_history_not_clear" :
        !after.stable || after.mixer!=before.mixer || after.history!=before.history ||
            after.cursor!=before.cursor || after.entry!=before.entry ? "initial_history_boundary_changed" :
        !after.tracked || after.timed || after.depth || after.values || after.actions>1 ||
            after.tracked==before.entry ? "no_unique_new_tracked_action" :
        !actionRead || v.count>1 || (v.link&&!v.single) ? "tracked_source_unverified" :
        !before.stampKnown || !after.stampKnown || before.stamp!=after.stamp ? "MixConsole_boundary_changed_during_SetFx" :
        !id || !pid || !root || !epoch || !serial || !owner ||
            (trackRef ? !replaced || index!=-1 : index<0 || index>15) ||
            (replaced && (!instance || !held || pluginUIDZero(*held) || pluginUIDEqual(*held,original))) ||
            pluginUIDZero(original) || bridge_edit::txr().on ? "unsupported_SetFx_target" : nullptr;
    fputs("\"mixer_candidate_source\":",f);emitAction(f,v);
    fputs(",\"mixer_candidate_issue\":",f);jsonString(f,issue);fputc(',',f);
    if (issue) return;
    auto& g=latestInsert;
    g.request=id;g.pid=pid;g.thread=GetCurrentThreadId();g.root=root;
    g.epoch=epoch;g.serial=serial;g.index=index;g.slotOwner=owner;g.instance=instance;
    g.priorStamp=before.stamp;g.trackRef=trackRef;g.started=GetTickCount64();
    g.mixer=before.mixer;g.history=before.history;
    g.prior=before.cursor;g.below=before.entry;g.entry=after.tracked;g.start=v;
    g.original=original;if(held)g.held=*held;
    char cid[34]{},current[34]{};instrumentLoadUidText(original,cid,sizeof(cid)); if(held) instrumentLoadUidText(*held,current,sizeof(current));
    fprintf(f,"\"mixer_candidate\":{\"version\":%d,\"request_id\":\"%llu\",\"kind\":\"%s\",\"pid\":%u,"
              "\"root\":\"%llx\",\"track_id\":\"%llx-%u\",\"prior_stamp\":%u,",
              trackRef?2:1,id,replaced?"replace":"clear",pid,root,epoch,serial,(unsigned)before.stamp);
    if (trackRef) fprintf(f,"\"section\":\"Synth\",\"track_ref\":\"%llx\",\"slot\":null,",trackRef);
    else fprintf(f,"\"section\":\"Inserts\",\"slot\":%d,",index);
    fprintf(f,"\"history\":\"%llx\",\"entry\":\"%llx\",\"instance\":\"%llx\",\"expect_cid\":\"%s\",\"held_cid\":\"%s\"},",
              (unsigned long long)before.history,(unsigned long long)after.tracked,(unsigned long long)instance,cid,current);
}
// This check is always against a fresh current node, never a remembered pointer.
// It is repeated immediately before command dispatch, without an intervening pump.
static const char* qualifyInsert(const InsertGuard& g,const Top& t,ActionView& v,uint32_t& stamp,
                                 std::wstring* firstLabel=nullptr) {
    const auto image=(uintptr_t)GetModuleHandleW(nullptr);
    if (g.lost) return g.lost;
    if (!g.request || bridge_edit::txr().on || g.pid!=GetCurrentProcessId() ||
        g.thread!=GetCurrentThreadId()) return "no_current_SetFx_witness";
    if (!t.ready() || !t.historyClassKnown || t.history!=g.history || t.mixer!=g.mixer)
        return "MixConsole_incomplete_or_busy";
    if (t.tracked || t.timed) return "MixConsole_action_not_settled";
    if (!t.top || t.top!=g.entry || t.rawTop!=t.top || t.rawRedo || t.redo || !t.cursor)
        return "MixConsole_top_not_this_SetFx";
    NodeView row{},prev{};
    if (!nodeView(image,t.cursor,row) || row.entry!=t.top || row.older!=g.prior || row.newer ||
        !nodeView(image,row.older,prev) || prev.newer!=t.cursor || prev.entry!=g.below ||
        !field(t.history,0x9c,stamp)) return "MixConsole_not_a_direct_successor";
    if (!readAction(image,t.top,v) || !v.active || !v.aligned ||
        v.head!=g.start.head || (g.start.item && g.start.item!=v.item) ||
        (g.start.link && (g.start.link!=v.link || g.start.source!=v.source)) ||
        (g.start.active && g.start.active!=v.active))
        return "MixConsole_source_not_unique_or_changed";
    if (g.cursor && (t.cursor!=g.cursor || g.stamp!=stamp || v.source!=g.committed.source ||
        v.link!=g.committed.link || v.item!=g.committed.item || v.active!=g.committed.active))
        return "MixConsole_commit_changed";
    // A title is never proof of origin. Veto an inconsistent snapshot or
    // a bare numeric change (e.g. a fader value) with no prior source witness.
    std::wstring label;
    if (t.topLabelRead) label=t.topLabel;
    else if (!itemLabel(image,t.top,label)) return "MixConsole_commit_title_unreadable";
    if (label.empty() || (g.cursor && label!=g.label)) return "MixConsole_commit_title_changed";
    if (!g.cursor && !g.start.source && label.find_first_of(L"0123456789")!=std::wstring::npos &&
        label.find_first_not_of(L"0123456789 +-,.\t\u2212") == std::wstring::npos)
        return "MixConsole_numeric_change_not_attributable_to_SetFx";
    if (firstLabel) *firstLabel=std::move(label);
    return nullptr;
}
// Bound acquisition only. This is a local observation budget, NOT the
// host's configurable merge setting. A sealed step has no time limit.
// h+9c records the previous edit and cannot date a newly tracked shell.
static constexpr unsigned long long acquireBudgetMs=200;
static const char* observeCommit(InsertGuard& g,const Top& t,ActionView& v,const char* at) {
    if (g.lost) return g.lost;
    if (!g.cursor && GetTickCount64()-g.started>acquireBudgetMs)
        return g.lost="MixConsole_SetFx_commit_not_witnessed";
    if (!g.cursor && t.readOk && t.pendingKnown && t.busyKnown && !t.busy && t.historyClassKnown &&
        t.history==g.history && t.mixer==g.mixer && t.cursor==g.prior && t.rawTop==g.below && t.top==g.below &&
        t.tracked==g.entry && !t.timed && !t.trackedDepth && !t.pendingValues && t.pendingActions<=1) {
        uint32_t stamp=0;
        if (field(t.history,0x9c,stamp) && stamp==g.priorStamp &&
            readAction((uintptr_t)GetModuleHandleW(nullptr),t.tracked,v) && v.head==g.start.head &&
            v.count<=1 && (!v.link || v.single) && (!g.start.item || g.start.item==v.item) &&
            (!g.start.link || (g.start.link==v.link && g.start.source==v.source)) &&
            (!g.start.active || g.start.active==v.active)) {
            g.start=v; // tighten the pending proof, never replace a populated source
            if (g.sampled>=2) return g.lost="MixConsole_SetFx_commit_not_witnessed";
            return "MixConsole_SetFx_still_pending";
        }
        return g.lost="MixConsole_pending_SetFx_changed";
    }
    uint32_t stamp=0;
    if (const auto why=qualifyInsert(g,t,v,stamp,g.cursor?nullptr:&g.label)) return g.lost=why;
    if (!g.cursor) {
        g.cursor=t.cursor;g.committed=v;g.stamp=stamp;g.sealedAt=at;
    }
    return nullptr;
}
static void captureInsertOnPoll() noexcept {
    auto& g=latestInsert;
    if (!g.request || g.sampled>=2 || g.cursor || g.lost || g.thread!=GetCurrentThreadId()) return;
    // Only an unchanged tracked shell can survive the first poll without
    // a cursor or a permanent rejection. Use one more *ordinary* poll then.
    ++g.sampled;
    if (bridge_edit::fault().any || bridge_edit::txr().on) {g.lost="MixConsole_capture_unavailable";return;}
    try {
        ActionView v;
        observeCommit(g,readTop(Detail::Witness),v,"next_poll");
    } catch (...) {g.lost="MixConsole_capture_unavailable";}
}
static void emitCommit(FILE* f,const InsertGuard& g) {
    fputs(",\"sealed_at\":",f);
    if (g.sealedAt) jsonString(f,g.sealedAt); else fputs("null",f);
    if (g.cursor)
        fprintf(f,",\"cursor\":\"%llx\",\"stamp\":%u,\"prior\":\"%llx\",\"prior_stamp\":%u",
                (unsigned long long)g.cursor,(unsigned)g.stamp,(unsigned long long)g.prior,(unsigned)g.priorStamp);
}
static void confirmInsert(FILE* f,unsigned long long receipt,const p0_background_plugin_load::Request& req,
                          uintptr_t slot,uintptr_t instance,const NativePluginUID& cid) {
    auto& g=latestInsert;
    if (!g.request || g.request!=receipt || g.thread!=GetCurrentThreadId()) return;
    const auto& s=req.scope;
    const char* issue=g.lost;
    if (!issue && (g.pid!=s.pid || g.root!=s.root || g.epoch!=s.epoch || g.serial!=s.serial ||
            g.index!=s.index || g.trackRef!=req.trackRef || slot!=g.slotOwner || !instance ||
            instance!=g.instance || !pluginUIDEqual(cid,g.held))) issue=g.lost="SetFx_target_changed_at_retain";
    if (!issue && (bridge_edit::fault().any || bridge_edit::txr().on))
        issue=g.lost="MixConsole_capture_unavailable";
    if (!issue) {
        try {
            ActionView v;
            issue=observeCommit(g,readTop(Detail::Witness),v,"retain");
        } catch (...) {issue=g.lost="MixConsole_capture_unavailable";}
    }
    if (g.lost) g.token=0;
    fprintf(f,"\"mixer_commit\":{\"request_id\":\"%llu\",\"observed\":%s,\"issue\":",
              receipt,g.cursor&&!issue?"true":"false");
    jsonString(f,issue);emitCommit(f,g);fputs("},",f);
}
// An outstanding replacement receipt still owns the loaded instance.
// Observe the edge now, but do not undo under its own lifetime pin.
static bool replacementPending(const InsertGuard& g) {
    return g.instance && g.request && p0_background_plugin_load::pendingSerial()==g.request;
}
static void challenge(FILE* f,const Top& t,unsigned long long root,unsigned long long request) {
    auto& g=latestInsert;
    ActionView v;
    const bool match=request==g.request && g.root==root;
    const char* issue=!match ? "not_the_last_qualified_SetFx" : g.lost;
    if (request==g.request) g.token=0;
    if (!issue) issue=observeCommit(g,t,v,"early_check");
    if (!issue && replacementPending(g)) issue="MixConsole_SetFx_receipt_pending";
    if (!issue && (t.undoCount<=0 || t.redoCount!=0 || !t.topLabelRead))
        issue="MixConsole_history_or_title_incomplete";
    if (!issue) {
        g.token=++nextChallenge;
        if (!g.token) g.token=++nextChallenge;
    }
    fprintf(f,",\"insert_guard\":{\"request_id\":\"%llu\",\"eligible\":%s,\"token\":\"%llu\",\"issue\":",
            request,issue?"false":"true",issue?0ull:g.token);
    jsonString(f,issue);
    if (match) emitCommit(f,g);
    fputs(",\"source\":",f);emitAction(f,v);fputc('}',f);
}
static void emitWide(FILE* f, const std::wstring& s, bool have) {
    if (!have) { fputs("null", f); return; }
    fputc('"', f);
    for (wchar_t c : s) { const unsigned ch = (unsigned)c; if (ch >= 32 && ch < 127 && ch != '"' && ch != '\\') fputc((int)ch, f); else fprintf(f, "\\u%04x", ch); }
    fputc('"', f);
}
static void emitPending(FILE* f,const Top& t) {
    if (t.pendingKnown)
        fprintf(f,",\"pending\":%s,\"pending_values\":%zu,\"pending_actions\":%zu,\"pending_tracked_depth\":%zu",
                t.pending()?"true":"false",t.pendingValues,t.pendingActions,t.trackedDepth);
    else fputs(",\"pending\":null,\"pending_values\":null,\"pending_actions\":null,\"pending_tracked_depth\":null",f);
    fprintf(f,",\"history_busy\":%s",!t.busyKnown?"null":t.busy?"true":"false");
}
static void emitTop(FILE* f, const Top& t) {
    fprintf(f, "{\"read\":%s,\"map_constructed\":%s,\"map_size\":%zu,\"history_found\":%s,\"history\":", t.readOk ? "true" : "false",
            t.mapConstructed ? "true" : "false", t.mapSize, t.found ? "true" : "false");
    if (t.history) fprintf(f, "\"%llx\",\"history_vtable_rva\":\"%llx\"", (unsigned long long)t.history, (unsigned long long)t.historyVtRva);
    else fputs("null", f);
    fprintf(f,",\"history_class_is_project_History_class\":%s",t.historyClassKnown?"true":"false");
    auto id=[&](const char* key,uintptr_t x) {
        fprintf(f,",\"%s\":",key);
        if (x) fprintf(f,"\"%llx\"",(unsigned long long)x);else fputs("null",f);
    };
    id("top_entry",t.readOk?t.top:0);id("redo_entry",t.readOk?t.redo:0);
    id("raw_top_entry",t.rawTop);id("raw_redo_entry",t.rawRedo);
    id("top_type",t.topVtRva);id("redo_type",t.redoVtRva);
    fputs(",\"top_entry_label\":", f); emitWide(f,t.topLabel,t.readOk&&t.topLabelRead);
    fputs(",\"redo_entry_label\":", f); emitWide(f,t.redoLabel,t.readOk&&t.redoLabelRead);
    if (t.topLabelRead || t.redoLabelRead) fputs(",\"label_source\":\"device_change_items\"",f);
    auto count=[&](const char* key,int n) {
        fprintf(f,",\"%s\":",key);
        if (t.readOk && n>=0) fprintf(f,"%d",n);else fputs("null",f);
    };
    count("undo_count",t.undoCount);count("redo_count",t.redoCount);
    fprintf(f,",\"counts_complete\":%s",t.readOk && t.undoCount>=0 && t.redoCount>=0?"true":"false");
    emitPending(f,t);
    fprintf(f,",\"undo_available\":%s,\"redo_available\":%s",!t.ready()?"null":t.top?"true":"false",!t.ready()?"null":t.redo?"true":"false");
    fputs(",\"note\":",f);jsonString(f,t.why?t.why:!t.pendingKnown?"MixConsole_pending_state_unverified":
                                    t.pending()?"MixConsole_history_pending":t.busy?"MixConsole_history_busy":nullptr);
    fputc('}', f);
}
static bool sameBoundary(const Top& a,const Top& b) {
    return a.readOk && b.readOk && a.history==b.history && a.mixer==b.mixer &&
           a.top==b.top && a.redo==b.redo && a.rawTop==b.rawTop && a.rawRedo==b.rawRedo;
}
static void blocked(FILE* f,const Top& t,const char* reason=nullptr) {
    const auto why=reason?reason:!t.pendingKnown?"MixConsole_pending_state_unverified_no_dispatch":
        t.pending()?"MixConsole_history_pending_no_dispatch":t.busy?"MixConsole_history_busy_no_dispatch":
        t.why?t.why:"MixConsole_history_unverified_no_dispatch";
    fprintf(f,"\"ok\":false,\"write_attempted\":false,\"executed\":false,\"dispatch_count\":0,"
              "\"status\":\"%s\",\"automatic_retry_allowed\":false,\"error\":",t.pending()?"pending":"refused");
    jsonString(f,why);emitPending(f,t);
    fputs(",\"mixconsole_history_before\":",f);emitTop(f,t);fputc('}',f);
}
// inspect_mixconsole_history:expected_pid=<pid>:expected_root=<hex> -- read only; never creates the history host.
static void inspect(FILE* f, const char* arg) {
    unsigned pid = 0; unsigned long long root = 0,request = 0; int used = 0,more=0;
    if (!arg || sscanf_s(arg, "expected_pid=%u:expected_root=%llx%n", &pid, &root, &used) != 2 ||
        (arg[used] && (sscanf_s(arg+used,":guard_request=%20llu%n",&request,&more)!=1 || !request || !more || arg[used+more])) ||
        pid != GetCurrentProcessId() || !root) {
        controlError(f, "explicit_current_PID_and_root_required"); return;
    }
    BridgeUnknown* p = liveBroker ? currentProjectOwned() : nullptr;
    const bool same = p && (uintptr_t)p == root;
    if (p) p->release();
    if (!same) { controlError(f, "expected_active_root_mismatch"); return; }
    const Top t = readTop();
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"creates_history_host\":false,\"mixconsole_history\":", t.readOk ? "true" : "false");
    emitTop(f, t);
    if (request) challenge(f,t,root,request);
    fputs(",\"error\":", f);
    if (t.readOk) fputs("null", f); else jsonString(f, t.why);
    fputc('}', f);
}
static void step(FILE* f, const char* arg, bool redo) {
    unsigned pid = 0; unsigned long long root = 0; int used = 0;
    SlotVerify verify;
    unsigned long long historyGuard=0, entryGuard=0, instanceGuard=0;
    int offset=0;
    const bool valid=arg && sscanf_s(arg,"expected_pid=%u:expected_root=%llx%n",&pid,&root,&used)==2 &&
                     pid==GetCurrentProcessId() && root;
    const auto extra = valid ? arg+used : "";
    const bool guarded=valid && !strncmp(extra,":match_mixer=",13);
    const bool pins=!guarded || (sscanf_s(extra,":match_mixer=%16llx-%16llx-%16llx%n",&historyGuard,&entryGuard,&instanceGuard,&offset)==3
                                 && offset>0 && historyGuard && entryGuard);
    unsigned long long originalRequest=0,token=0;
    if (guarded && pins) {
        int n=0;
        if (sscanf_s(extra+offset,":guard_request=%20llu-%20llu%n",&originalRequest,&token,&n)!=2 ||
                !originalRequest || !token || !n) {
            fputs("\"ok\":false,\"write_attempted\":false,\"executed\":false,\"error\":\"fresh_insert_witness_required\"}",f);
            return;
        }
        offset+=n;
    }
    NativePluginUID held{};
    if (guarded && pins && instanceGuard) {
        char cid[40]{}; int n=0;
        if (sscanf_s(extra+offset,":held_cid=%32[0-9a-fA-F]%n",cid,(unsigned)sizeof cid,&n)!=1 ||
            n<=0 || strlen(cid)!=32 || !parsePluginCID(cid,&held) || pluginUIDZero(held)) {
            fputs("\"ok\":false,\"write_attempted\":false,\"executed\":false,\"error\":\"held_class_required_no_dispatch\"}",f);return;
        }
        offset+=n;
    }
    if (!valid || !pins || !parseVerify(pid,root,extra+offset,verify,guarded) ||
        (guarded && (!verify.on || redo))) {
        fputs("\"write_attempted\":false,", f); controlError(f, "explicit_current_PID_and_root_required_optional_track_id_slot_expect_cid"); return;
    }
    auto refuse = [&](const char* why) { fputs("\"ok\":false,\"write_attempted\":false,\"verified_live\":false,\"error\":", f); jsonString(f, why); fputc('}', f); };
    // R12: the MixConsole history is separate from the project History a transaction brackets; inside a transaction
    // a top-of-stack MixConsole step could undo a change of the transaction itself or of the user.
    if (bridge_edit::txr().on) { refuse("MixConsole_history_step_refused_inside_transaction_separate_history_send_it_alone"); return; }
    InsertGuard saved{};
    if (guarded) {
        const auto& g=latestInsert;
        const auto& s=verify.request.scope;
        if (g.lost || !g.cursor || g.request!=originalRequest || !g.token || token!=g.token || g.root!=root ||
            g.pid!=pid || g.thread!=GetCurrentThreadId() || g.history!=historyGuard ||
            g.entry!=entryGuard || g.instance!=instanceGuard || g.index!=s.index || g.trackRef!=verify.request.trackRef ||
            g.serial!=s.serial || g.epoch!=s.epoch || !pluginUIDEqual(g.original,verify.expected) ||
            (instanceGuard && !pluginUIDEqual(g.held,held))) {
            refuse("MixConsole_request_or_slot_identity_mismatch");return;
        }
        if (replacementPending(g)) {
            latestInsert.token=0;
            refuse("MixConsole_SetFx_receipt_pending");return;
        }
        saved=g;
        // Consume the matched authority before further live reads. A slot or
        // history mismatch cannot regain authority if the old addresses recur.
        latestInsert.token=0;
        latestInsert.lost="MixConsole_SetFx_guard_already_consumed";
    }
    BridgeUnknown* p = liveBroker ? currentProjectOwned() : nullptr;
    const bool same = p && (uintptr_t)p == root;
    if (p) p->release();
    if (!same) { refuse("expected_active_root_mismatch"); return; }
    BridgeUnknown* service = nullptr;
    if (slot<Lookup>(liveBroker, 3)(liveBroker, commandServiceID, (void**)&service) != OK || !service) {
        if (service) service->release();
        refuse("command_service_unavailable"); return;
    }
    const char* command = redo ? kRedo : kUndo;
    ChannelsLease lease;
    project_track_tree::TrackRoute ownerRoute;
    p0_background_plugin_load::Snapshot slotBefore, slotAfter;
    const char* slotError = nullptr;
    if (verify.on && (!channelsLease(lease) || !p0_background_plugin_load::capture(lease.channels, verify.request, slotBefore, slotError, ownerRoute))) {
        service->release(); refuse(slotError ? slotError : "verify_slot_unreadable_no_dispatch"); return;
    }
    // R48 (build 46a): with a slot clause the step is the undo of a REPLACE in that slot, so the slot must hold the
    // replacement now -- a plug-in that is not the expected (original) class. If it already holds the expected class
    // (e.g. swapped back by hand) or is empty, the top MixConsole step is not our replace: nothing is dispatched.
    if (guarded && (slotBefore.slotOwner!=saved.slotOwner ||
        (instanceGuard ? slotBefore.empty || !pluginUIDEqual(slotBefore.cid,held) ||
                         uintptr_t(slotBefore.instance.get())!=instanceGuard :
                         !slotBefore.empty || slotBefore.device || slotBefore.instance))) {
        service->release(); refuse("MixConsole_slot_changed_after_request_no_dispatch");return;
    }
    if (verify.on && !guarded && !redo && (slotBefore.empty || pluginUIDEqual(slotBefore.cid, verify.expected))) {
        service->release();
        refuse(slotBefore.empty ? "slot_empty_top_MixConsole_step_is_not_this_replace_no_dispatch"
                                : "slot_already_holds_expected_class_top_MixConsole_step_is_not_this_replace_no_dispatch");
        return;
    }
    const Top topBefore = readTop();   // build 46: the MixConsole History read without creating it
    if (!topBefore.ready()) {
        if (!bridge_edit::fault().any) service->release();
        blocked(f,topBefore);return;
    }
    const auto expectedEntry=redo?topBefore.redo:topBefore.top;
    if ((topBefore.top && topBefore.top==topBefore.redo) ||
        (guarded && (entryGuard!=expectedEntry || historyGuard!=topBefore.history ||
                     topBefore.rawTop!=expectedEntry))) {
        service->release();
        fputs("\"ok\":false,\"write_attempted\":false,\"executed\":false,\"status\":\"refused\","
              "\"error\":\"MixConsole_top_changed_after_request_no_dispatch\",\"mixconsole_history_before\":",f);
        emitTop(f,topBefore);fputc('}',f);return;
    }
    if(!expectedEntry){
        service->release();
        fputs("\"ok\":true,\"write_attempted\":false,\"executed\":false,\"effect_unverified\":false,"
              "\"status\":\"unchanged\",\"mixconsole_history_before\":",f);emitTop(f,topBefore);fputc('}',f);return;
    }
    if (guarded) {
        ActionView v;
        uint32_t stamp=0;
        auto reason=qualifyInsert(saved,topBefore,v,stamp);
        if (reason || topBefore.undoCount<1 || topBefore.redoCount!=0 || !topBefore.topLabelRead) {
            service->release();
            blocked(f,topBefore,reason?reason:"MixConsole_history_or_title_incomplete");return;
        }
        p0_background_plugin_load::Snapshot slotCheck;
        if (!p0_background_plugin_load::capture(lease.channels,verify.request,slotCheck,slotError,ownerRoute) ||
            !slotCheck.sameState(slotBefore,false)) {
            if (!bridge_edit::fault().any) service->release();
            refuse("MixConsole_slot_changed_before_dispatch");return;
        }
    }
    // The detail pass may have scanned older entries. Resolve the live root,
    // cursor, filtered target and pending queues once more before dispatch.
    auto* nowProject=currentProjectOwned();
    const bool stillHere=nowProject && uintptr_t(nowProject)==root;
    if (nowProject) nowProject->release();
    if (!stillHere || bridge_edit::fault().any) {
        if (!bridge_edit::fault().any) service->release();
        refuse("active_project_changed_no_dispatch");return;
    }
    const auto fresh=readTop(Detail::Visible);
    if (!fresh.ready() || !sameBoundary(topBefore,fresh)) {
        service->release();
        blocked(f,fresh,fresh.ready()?"MixConsole_top_changed_before_dispatch":nullptr);return;
    }
    if (guarded) {
        ActionView v;
        uint32_t stamp=0;
        auto reason=qualifyInsert(saved,fresh,v,stamp);
        if (!reason && replacementPending(saved)) reason="MixConsole_SetFx_receipt_pending";
        if (reason || latestInsert.request!=saved.request || latestInsert.token) {
            service->release();
            blocked(f,fresh,reason?reason:"MixConsole_guard_changed_before_dispatch");return;
        }
        fprintf(f,"\"guarded_request_id\":\"%llu\",",saved.request);
    }
    resetInsertGuard(); // no ID can be used twice, including after manual Undo/Redo
    const int result=run(service,command);
    if(result==INT_MIN){
        fputs("\"ok\":false,\"write_attempted\":true,\"result_unknown\":true,\"automatic_retry_allowed\":false,"
              "\"error\":\"host_fault_in_MixConsole_command\"}",f);return;
    }
    service->release();
    bool sameAfter=false, moved=false, slotRead=false, slotVerified=false;
    const auto start=GetTickCount64();
    Top after;
    for(;;){
        moved=false;
        auto* q=currentProjectOwned();sameAfter=q&&(uintptr_t)q==root;
        if(q)q->release();
        if(!sameAfter||bridge_edit::fault().any)break;
        after=readTop(Detail::Visible);
        if(!after.readOk||bridge_edit::fault().any||after.history!=topBefore.history||after.mixer!=topBefore.mixer||!after.historyClassKnown)break;
        moved=(redo?after.top:after.redo)==expectedEntry && (redo?after.redo:after.top)!=expectedEntry;
        if(moved&&verify.on){
            p0_background_plugin_load::Snapshot now;
            const char* e=nullptr;
            if(p0_background_plugin_load::capture(lease.channels,verify.request,now,e,ownerRoute)){
                slotRead=true;slotVerified=!now.empty&&pluginUIDEqual(now.cid,verify.expected)&&
                    (!guarded || (now.sameSlot(slotBefore) && now.device && now.instance));
                slotAfter=std::move(now);
            }
        }
        if((moved&&(!verify.on||slotVerified))||result!=0||ownerRoute.faulted||bridge_edit::fault().any||
           GetTickCount64()-start >= (verify.on?kVerifyBudgetMs:120)) break;
        editPumpFor(10);
    }
    if (sameAfter && !bridge_edit::fault().any && after.readOk) {
        auto finalSnapshot=readTop();
        // Never replace a transfer with an unrelated later state after UI pumping.
        if (!sameBoundary(after,finalSnapshot)) moved=false;
        if (finalSnapshot.mixer==topBefore.mixer) after=std::move(finalSnapshot);
        else sameAfter=false;
    }
    if (guarded && moved && (after.cursor!=saved.prior || after.rawRedo!=expectedEntry ||
                            after.rawTop!=saved.below || after.redo!=expectedEntry)) moved=false;
    const bool verified=sameAfter&&moved&&(!verify.on||slotVerified);
    fprintf(f,"\"ok\":%s,\"write_attempted\":true,\"dispatch_count\":1,\"dispatch_result\":%d,\"same_project\":%s,"
              "\"executed\":%s,\"automatic_retry_allowed\":false,\"result_unknown\":%s,\"effect_unverified\":%s,"
              "\"category\":\"MixConsole History\",\"command\":",
            verified?"true":"false",result,sameAfter?"true":"false",moved?"true":"null",
            moved?"false":"true",verified?"false":"true");
    jsonString(f,command);fputs(",\"error\":",f);
    jsonString(f,verified?nullptr:!sameAfter?"active_project_changed":!moved?"top_transfer_not_observed":"target_plugin_not_restored");
    fputs(",\"mixconsole_history_before\":",f);emitTop(f,topBefore);
    fputs(",\"mixconsole_history_after\":",f);emitTop(f,after);
    fputs(",\"step_label\":",f);
    emitWide(f,redo?topBefore.redoLabel:topBefore.topLabel,
             moved&&(redo?topBefore.redoLabelRead:topBefore.topLabelRead));
    if(verify.on){
        fprintf(f,",\"slot_verify\":{\"read\":%s,\"verified\":%s,\"before\":",slotRead?"true":"false",slotVerified?"true":"false");
        p0_background_plugin_load::stateJson(f,&slotBefore);fputs(",\"after\":",f);
        p0_background_plugin_load::stateJson(f,slotRead?&slotAfter:nullptr);fputc('}',f);
    }
    fputc('}',f);
}
} // namespace mixconsole_history
static void dispatchMixerHistoryOnce(FILE* f,const char* command){
    const bool redo=!_stricmp(command,mixconsole_history::kRedo);
    if(!redo&&_stricmp(command,mixconsole_history::kUndo)){controlError(f,"unknown_MixConsole_history_command");return;}
    auto* p=liveBroker?currentProjectOwned():nullptr;
    if(!p){controlError(f,"active_project_required");return;}
    char request[99];snprintf(request,sizeof request,"expected_pid=%u:expected_root=%llx",(unsigned)GetCurrentProcessId(),(unsigned long long)(uintptr_t)p);
    p->release();
    mixconsole_history::step(f,request,redo);
}
