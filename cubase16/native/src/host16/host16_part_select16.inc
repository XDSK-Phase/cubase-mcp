#pragma once
// inspect_project_selected_objects and set_project_midi_part_selection, inside namespace wr, after host16_project.inc (window tree) and
// host16_part_split16.inc. The selection of 15's store shows in the flag bit of every object; the read uses that bit and calls nothing.
// The write goes through the store, because only the store repaints the Project window. No history entry, as on 15.
namespace select16 {
namespace ps = host16_part_select;
namespace lc = host16_lifecycle;
static uintptr_t chosen[2 * tr::kMaxNodes];
static bool selected(const tr::TNode& n) { return (n.kind == tr::Kind::Element && (n.flags & ttp::kSelectedBit)) ||
         (n.kind == tr::Kind::Opaque && n.arrangerSection437 && n.selected); }
static bool isPart(const tr::TNode& n) { return n.kind == tr::Kind::Element && n.cls >= 0 && ttp::kElementClasses[n.cls].elem == ttp::Elem::MidiPart; }
static void pathOf(const tr::Snapshot& s, const tr::TNode& n, char* out, size_t cap) {   // cap 512 holds 64 levels
    uint32_t rev[tr::kMaxDepth + 2] = {}; unsigned k = 0; size_t o = 0; out[0] = 0;
    for (const tr::TNode* at = &n; at->parent >= 0 && k < tr::kMaxDepth + 2; at = &tr::nodeAt(s, tr::parentIndex(*at))) rev[k++] = at->index;
    while (k) { const int w = snprintf(out + o, cap - o, "%s%u", o ? "." : "", rev[--k]); if (w < 0 || static_cast<size_t>(w) >= cap - o) { out[0] = 0; return; } o += static_cast<size_t>(w); }
}
static const tr::TNode* partAt(const char* path, uint64_t id) {   // by path; id 0: any
    const tr::Snapshot& s = tr::snaps[1]; char p[1024];
    for (unsigned i = 1; i < s.count; ++i) {
        const tr::TNode& n = tr::nodeAt(s, i); if (!isPart(n) || (id && n.obj + ttp::kGeneric != id)) continue;
        pathOf(s, n, p, sizeof(p)); if (!strcmp(p, path)) return &n;
    }
    return nullptr;
}
static unsigned selection(uintptr_t* out) {   // every selected object that is not a track, in the order of the tree
    const tr::Snapshot& s = tr::snaps[1]; unsigned k = 0;
    for (unsigned i = 1; i < s.count; ++i) if (selected(tr::nodeAt(s, i))) out[k++] = tr::nodeAt(s, i).obj + ttp::kGeneric;
    return k;
}
static bool sameSet(const uintptr_t* a, unsigned n, const std::unordered_set<uintptr_t>& b) { if (n != b.size()) return false; for (unsigned i = 0; i < n; ++i) if (!b.count(a[i])) return false; return true; }


static bool censusComplete() {
    // A verified arranger section cannot hide a clip. Unverified
    // leaves and unwalked track positions keep their original behavior.
    const auto gaps=tr::censusGaps(true);
    return !gaps.opaqueTracks && !gaps.opaqueElements && !gaps.unwalkedTracks;
}
static char clipRole(const tr::TNode& n) {
    if (n.kind!=tr::Kind::Element || n.cls<0 || n.parent<=0) return 0;
    const auto& p=tr::nodeAt(tr::S(),tr::parentIndex(n));
    if (p.kind!=tr::Kind::Track || p.cls<0) return 0;
    if (isPart(n)) return 'm';
    if (strcmp(ttp::kTrackClasses[p.cls].shortName,"MAudioTrackEvent")) return 0;
    const auto kind=ttp::kElementClasses[n.cls].elem;
    return kind==ttp::Elem::AudioEvent ? 'e' : kind==ttp::Elem::AudioPart ? 'a' : 0;
}
// P449. Only an old, already selected leaf can be named here. No clip
// target is inferred from this list. walk() verified the owner list, both
// object views, links and role. These IDs remain local to one operation.
static char otherKind449(const tr::TNode& n) {
    if (n.parent<=0 || n.trackSlot) return 0;
    const auto& p=tr::nodeAt(tr::S(),tr::parentIndex(n));
    if (p.kind!=tr::Kind::Track || p.cls<0 || !p.iterator) return 0;
    const char* owner=ttp::kTrackClasses[p.cls].shortName;
    if (n.kind==tr::Kind::Opaque && n.arrangerSection437 && !strcmp(owner,"MPlayRangeTrackEvent")) return 's';
    if (n.kind!=tr::Kind::Element || n.cls<0 || strcmp(owner,"MMarkerTrackEvent")) return 0;
    const auto role=ttp::kElementClasses[n.cls].elem;
    return role==ttp::Elem::Marker?'m':role==ttp::Elem::RangeMarker?'r':0;
}
static std::string member449(const tr::TNode& n) {
    const char kind=otherKind449(n);
    if (!kind) return {};
    const auto& tree=tr::S();
    const auto& p=tr::nodeAt(tree,tr::parentIndex(n));
    wc::Fnv h;
    h.add(kind); h.add(p.obj); h.add(p.cls); h.add(p.gvt); h.add(n.obj);
    h.add(contentOf(tree,n));
    // Bind every owner and index (including the track and root), not just
    // the ordinal on the immediate list. Selection itself is compared below.
    for (auto* x=&n; x->parent>=0; ) {
        h.add(x->index);
        x=&tr::nodeAt(tree,tr::parentIndex(*x));
        h.add(x->obj);
    }
    char value[24]={};
    snprintf(value,sizeof(value),"%c%016llx",kind,static_cast<unsigned long long>(h.h));
    return value;
}
struct Other449 {
    bool keep=false;
    std::string expected;
    std::unordered_set<uintptr_t> members;
    bool parse(const char*& args,std::string& base) {
        constexpr char key[]=":other_selection=";
        const char* tail=strstr(args,key);
        if (!tail) return true;
        const char* word=tail+sizeof(key)-1;
        if (!strncmp(word,"keep,",5)) { keep=true; word+=5; }
        else if (!strncmp(word,"replace,",8)) word+=8;
        else return false;
        if (!*word || strchr(word,':')) return false;
        expected=word; base.assign(args,static_cast<size_t>(tail-args)); args=base.c_str();
        return true;
    }
    bool match(const std::vector<uintptr_t>& ids) {
        if (expected.empty()) return ids.empty();
        std::string actual;
        for (const uintptr_t id:ids) {
            const auto* n=nodeOfObj(id-ttp::kGeneric);
            const std::string key=n?member449(*n):std::string{};
            if (key.empty() || !members.insert(id).second) return false;
            if (!actual.empty()) actual+=';';
            actual+=key;
        }
        return actual==expected;
    }
    bool current(uintptr_t obj) const {
        if (!members.count(obj+ttp::kGeneric)) return false;
        const auto* n=nodeOfObj(obj);
        if (!n || !otherKind449(*n)) return false;
        const auto& p=tr::nodeAt(tr::S(),tr::parentIndex(*n));
        uintptr_t vt=0,owner=0,list=0;
        if (!rdv(obj,vt) || !rdv(obj+ttp::kOwner,owner) || !owner ||
            !rdv(p.obj+ttp::kContainer,list) || owner!=list) return false;
        return n->arrangerSection437 ? vt==n->opaqueVt299 : tr::elementClassOf(obj,vt)==n->cls;
    }
};
// P437 sections have a verified selected bit outside PNode.flags. Do not
// let a section appear between selection setup and Glue's actual command.
static bool sectionsClear449() {
    const auto& s=tr::S();
    if (s.arranger394) for (unsigned i=1;i<s.count;++i) {
        const auto& n=tr::nodeAt(s,i);
        if (n.arrangerSection437 && n.selected) return false;
    }
    return true;
}

struct ClipLists {
    std::vector<uintptr_t> midi, events, parts, other;
    void split(const uintptr_t* list,unsigned count) {
        for (unsigned i=0;i<count;++i) {
            const auto id=list[i]; const auto* n=nodeOfObj(id-ttp::kGeneric);
            const char role=n ? clipRole(*n) : 0;
            (role=='m'?midi:role=='e'?events:role=='a'?parts:other).push_back(id);
        }
    }
    void emit(FILE* f,const char* prefix) const {
        auto put=[&](const char* kind,const std::vector<uintptr_t>& v) {
            fprintf(f,",\"%s_selected_%s_ids\":[",prefix,kind);
            for (size_t i=0;i<v.size();++i) fprintf(f,"%s\"%llx\"",i?",":"",static_cast<unsigned long long>(v[i]));
            fputc(']',f);
        };
        put("part",midi); put("audio_event",events); put("audio_part",parts);
    }
};
struct Plan {
    Other449 other;
    ps::Request groups[6];
    bool parse(const char* args,ps::Request& all) {
        std::string base449;
        if (!other.parse(args,base449)) return false;
        const char* labels[]={":expected_selected=",":expected_audio=",":parts=",":audio_events=",":expected_audio_parts=",":audio_parts="};
        const char* start=strstr(args,labels[0]);
        if (!start || !strstr(args,":hwnd=0:expected_selected=")) return false;
        std::string head(args,static_cast<size_t>(start-args));
        head+=":expected_selected=none:parts=";
        std::unordered_set<uint64_t> ids[2];
        for (unsigned i=0;i<6;++i) {
            start+=strlen(labels[i]);
            const char* stop=i==5 ? start+strlen(start) : strstr(start,labels[i+1]);
            if (!stop || stop==start || memchr(start,':',static_cast<size_t>(stop-start))) return false;
            if (ps::parse((head+std::string(start,static_cast<size_t>(stop-start))).c_str(),groups[i])) return false;
            const bool old=i==0 || i==1 || i==4;
            for (const auto& v:groups[i].want) {
                if (!ids[old?0:1].insert(v.id).second) return false;
                if (old) all.before.push_back(v.id); else all.want.push_back(v);
            }
            start=stop;
        }
        all.pid=groups[0].pid; all.root=groups[0].root; return true;
    }
    bool bound() const {
        const char kinds[]="memeaa";
        for (unsigned i=0;i<6;++i) for (const auto& v:groups[i].want) {
            const auto* n=nodeOfObj(static_cast<uintptr_t>(v.id)-ttp::kGeneric);
            if (!n || clipRole(*n)!=kinds[i]) return false;
            char path[1024]; pathOf(tr::S(),*n,path,sizeof(path));
            if (!path[0] || v.path!=path) return false;
        }
        return true;
    }
};
static bool currentClip(uintptr_t object,bool mixed) {
    if (!mixed) return mr::isPartEvent(object);
    const auto* n=nodeOfObj(object);
    if (!n || !clipRole(*n)) return false;
    if (isPart(*n)) return mr::isPartEvent(object);
    uintptr_t vt=0;
    return rdv(object,vt) && tr::elementClassOf(object,vt)==n->cls;
}

static void opInspect(FILE* f, const char* args) {   // 15 inspectProjectSelectedObjects
    const bool projectOnly=args && !strncmp(args,"project_only:",13);
    if (!projectOnly && (!args || strncmp(args, "part_path=", 10) || !ps::path(args + 10, strlen(args + 10)))) return refuse15(f, "one_explicit_fresh_part_path_required");
    static Registry g;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return refuse15(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot) return refuse15(f, "no_current_project");
    if (!readTree(pNow, g.activeRoot)) return refuse15(f, pNow.error);
    const tr::TNode* part = projectOnly ? nullptr : partAt(args + 10, 0);
    if (projectOnly) {
        char expected[128];
        snprintf(expected,sizeof(expected),"project_only:expected_pid=%lu:expected_root=%llx",static_cast<unsigned long>(GetCurrentProcessId()),static_cast<unsigned long long>(g.activeRoot));
        if (strcmp(expected,args)) return refuse15(f,"expected_active_root_mismatch");
        fputs("\"project_only\":true,",f);
    }
    if (ps::clipOpen() && !censusComplete()) return refuse15(f,"project_object_selection_incomplete");
    if (!projectOnly && !part) return refuse15(f, "fresh_concrete_part_resolution_failed");
    char token[32]="null";
    if (part) snprintf(token,sizeof(token),"\"%llx\"",static_cast<unsigned long long>(part->obj));
    fprintf(f, "\"ok\":true,\"read_only\":true,\"ok_scope\":\"selected_flag_of_every_object_in_the_project_tree\",\"selection_cache_maintenance_possible\":false,\"selection_setters_called\":false,"
               "\"active_project_unchanged\":true,\"fresh_Part_unchanged\":%s,\"window_owner_tree_unchanged\":true,\"owned_units_current_and_view_binding_unchanged\":true,\"windows_read\":false,"
               "\"part_primary_token\":%s,\"matched_track_views\":1,\"roots\":[{\"track_views\":[{\"unit_is_current\":true,\"complete\":true,\"rows\":[", jb(part!=nullptr),token);
    const tr::Snapshot& s = tr::snaps[1]; unsigned k = 0;
    for (unsigned i = 1; i < s.count; ++i) {
        const tr::TNode& n = tr::nodeAt(s, i); if (!selected(n)) continue;
        fprintf(f, "%s{\"primary_token\":\"%llx\",\"selected_known\":true,\"selected\":true,\"concrete_MIDI_Part_role\":%s", k++ ? "," : "", static_cast<unsigned long long>(n.obj), jb(isPart(n)));
        if (const auto extra=member449(n); !extra.empty())
            fprintf(f,",\"other_selection_v1\":\"%s\"",extra.c_str());
        fputc('}',f);
    }
    fprintf(f, "],\"native_count\":%u,\"error\":null}]}],\"error\":null,\"undo_kind\":\"NA_no_edit_transaction\",\"host_calls_this_request\":0}", k);
}

// 15 project-part-selection-write.inc:14-16. A selection stays with
// the same window + current owned unit + exact view/model/store, never a
// different window that happens to share the same store.
struct Store : pr::life16::SelectionView {
    uintptr_t window=0, owner=0, editor=0, current=0, platform=0, front=0;
    bool matches(const Store& other) const {
        return window==other.window && owner==other.owner && editor==other.editor &&
            current==other.current && current==unit && unit==other.unit &&
            platform==other.platform && front==other.front &&
            view==other.view && model==other.model && store==other.store;
    }
};
// A sole Project needs no active-window proof. Only a qualified write
// may disambiguate distinct windows of this same root. Never switch focus.
template<class Front,class Handle>
static const char* chooseProjectWindow(const lc::Scan& scan,uintptr_t root,bool disambiguate,
                                        uintptr_t expected,Front active,Handle handle,
                                        const lc::Window*& hit,uintptr_t& front) {
    hit=nullptr; front=0;
    unsigned hits=0;
    for (int i=0;i<scan.count;++i) if (scan.windows[i].root==root) { hit=&scan.windows[i]; ++hits; }
    if (!hits) return "exactly_one_project_window_required";
    if (hits>1) {
        hit=nullptr;
        if (!disambiguate) return "project_has_multiple_windows";
        front=active();
        if (!front || (expected && front!=expected)) return "active_Project_window_not_resolved";
        for (int i=0;i<scan.count;++i) {
            const auto& w=scan.windows[i];
            if (w.root!=root) continue;
            uintptr_t hwnd=0;
            if (const char* why=handle(w,hwnd)) return why;
            if (!hwnd) return "Project_window_handle_unverified";
            if (hwnd!=front) continue;
            if (hit) return "active_Project_window_ambiguous";
            hit=&w;
        }
        if (!hit || active()!=front) return "active_Project_window_changed_or_unmatched";
    }
    if (!hit->unit || hit->unit!=hit->current || !hit->currentOwned)
        return "project_arrange_unit_not_current";
    return nullptr;
}
static uintptr_t activeProjectWindow() {
    // Thread-local active window, not the desktop foreground. Background
    // operation of a single Project never enters this function.
    const HWND active=GetActiveWindow(); DWORD pid=0;
    return active && IsWindow(active) && GetWindowThreadProcessId(active,&pid)==GetCurrentThreadId() &&
        pid==GetCurrentProcessId() ? reinterpret_cast<uintptr_t>(active) : 0;
}
static const char* projectHandle(const lc::Window& w,uintptr_t& hwnd) {
    // R20-D pw.vt plus the same UWindow getter used by 16 MediaBay.
    // No direct call to a platform virtual slot; require its captured chain.
    if (!ps::kMultipleWindowsObserved) return "project_has_multiple_windows";
    constexpr lc::Type docPlatform{0x47a2c08,".?AVDocWindowWithMenu@Platform@UI@Steinberg@@",0};
    pr::life16::Memory m;
    if (!w.root || !w.stateBack || !w.slotInCode || !m.same(w.window,w.vt) ||
        !m.same(w.window+lc::stateAt,w.state) || !m.same(w.state,w.window) ||
        !m.same(w.state+lc::platformAt,w.platform) || !m.is(w.platform,docPlatform) ||
        !m.same(w.platform,w.platformVt) || !m.same(w.platformVt+lc::windowSlot*sizeof(uintptr_t),w.platformMethod))
        return "Project_window_platform_unverified";
    const auto& t=host16_media::kFixed[host16_media::WindowHandle];
    ++gateLog.checked;
    const auto checked=host16::fixed::check(state.base,&t,[](uintptr_t a) {
        return rc::imageClass(state.report.image,a)==rc::AddressClass::ImageCode;
    }, Reader{});
    if (!checked.ok) {
        if (!gateLog.id) { gateLog.id=t.id; gateLog.why=checked.why; gateLog.object=0; }
        return "Project_window_getter_unverified";
    }
    const auto target=callAddress(state.base+t.rva);
    if (!target) return "Project_window_getter_unverified";
    wcall();
    hwnd=reinterpret_cast<uintptr_t (*)(void*)>(target)(reinterpret_cast<void*>(w.window));
    return nullptr;
}
static const char* findStore(uintptr_t root, Store& out, bool resolveWindow=false, uintptr_t expected=0) {
    static Registry g; static lc::Scan windows; out=Store{};
    if (!guardedRegistry(g) || !root || g.activeRoot!=root) return "active_project_changed";
    const bool allow=resolveWindow && ps::kMultipleWindowsObserved;
    if (!pr::life16::snapshot(g,windows,allow?root:0))
        return windows.error ? windows.error : "fresh_native_window_tree_failed";
    const char* why=nullptr;
    bool calling=false;
    auto body=[&] {
        NativeRegionCacheScope regions;
        const lc::Window* hit=nullptr;
        auto handle=[&](const lc::Window& w,uintptr_t& hwnd) {
            calling=true;
            const char* issue=projectHandle(w,hwnd);
            calling=false;
            return issue;
        };
        why=chooseProjectWindow(windows,root,allow,expected,activeProjectWindow,handle,hit,out.front);
        if (why) return;
        out.window=hit->window; out.owner=hit->owner; out.editor=hit->editor;
        out.current=hit->current; out.unit=hit->unit; out.platform=hit->platform;
        why=pr::life16::selectionView(out);
    };
    if (H16_GUARD(body,"host16_part_select_store")) return why;
    if (!calling) return "read_chain_guarded_read_fault";
    state.hostFault=true; latch("w11_part_select","read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
    return "read_chain_guarded_fault_during_host_call";
}
static bool recipientAttached(uintptr_t root,const Store& s) {
    // Only used when the active binding was lost *after* Begin.
    // The old store has a counted reference. Its view and editor do not.
    static Registry g; static lc::Scan scan;
    if (!root || !guardedRegistry(g) || !pr::life16::snapshot(g,scan,root)) return false;
    unsigned seen=0;
    for (int i=0;i<scan.count;++i) {
        const auto& w=scan.windows[i];
        if (w.window!=s.window) continue;
        if (w.root!=root || w.owner!=s.owner || w.editor!=s.editor || !s.unit ||
            w.unit!=s.unit || ++seen>1) return false;
    }
    if (!seen) return false;
    pr::life16::SelectionView held{}; held.unit=s.unit;
    auto body=[&] { NativeRegionCacheScope regions;
        seen=(!pr::life16::selectionView(held) && held.store==s.store && held.view==s.view) ? 1u : 0u; };
    return H16_GUARD(body, "host16_selection_recipient") && seen!=0;
}
static void refuseBeforeSelection(FILE* f,unsigned long long start,const char* why,const char* resolver=nullptr) {
    if (state.hostCalls==start) return refuse15(f,why,resolver);
    ++ws.refusals;
    fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":",f); js(f,why);
    if (resolver) { fputs(",\"live_observation_that_resolves_it\":",f); js(f,resolver); }
    fprintf(f,",\"executed\":false,\"selection_mutation_calls\":0,\"host_calls_this_request\":%llu,",
            static_cast<unsigned long long>(state.hostCalls-start));
    emitLevelMembers(f);
    fputs(",\"project_touched\":false,\"host_verified_on_build\":false}",f);
}
static uintptr_t target(const char* id, uint32_t slot) {
    const auto* row = ps::row(id); uintptr_t at = 0;
    const auto r = host16::fixed::check(state.base, row, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{});
    if (r.ok && (!slot || (rdv(state.base + ps::rows::kStoreVt + slot * 8, at) && at == state.base + row->rva))) return state.base + row->rva;
    if (!gateLog.id) { gateLog.id = id; gateLog.why = r.ok ? "store_slot_differs" : r.why; }
    return 0;
}
static void ids(FILE* f, const uintptr_t* v, unsigned n) { emitPartIds(f, v, n); }

namespace glue185 {
namespace pg = host16_part_geometry;
namespace sp = host16_part_split;
using Event=sp::Event;
struct Row { uintptr_t rva; unsigned len; uint64_t fnv; };
static uintptr_t checked(Row row) {
    const auto at=state.base+row.rva;
    unsigned char bytes[1718];
    if (row.len>sizeof(bytes) || rc::imageClass(state.report.image,at)!=rc::AddressClass::ImageCode ||
        rc::imageClass(state.report.image,at+row.len-1)!=rc::AddressClass::ImageCode ||
        !rd(at,bytes,row.len) || host16::fixed::fnv(bytes,row.len)!=row.fnv) return 0;
    return at;
}
// Static Frame storage; the amount is bounded by the same wire limit as the requested Parts.
struct SourceWindow {
    double start=0,end=0;
    size_t first=0,last=0;
    unsigned group=0; // one-based, zero until the actual command is read
};
struct Replacement {
    double lo=0,hi=0;
    size_t first=0,last=0;
    unsigned begin=0,count=0;
};
struct Frame {
    Store store{};
    uintptr_t root=0, track=0, ctor=0, commit=0, destroy=0, viewRoot=0, stage=0, clock=0, dropTime=0, empty=0;
    uintptr_t sources[kPartMax]={}, results[kPartMax/2]={}, staged[kPartMax]={};
    SourceWindow windows[kPartMax]={};
    Replacement groups[kPartMax/2]={};
    unsigned n=0, groupCount=0, seen=0;
    bool partition=false;
    bool fault=false, submitted=false, committed=false, owned=false, verified=false;
    bool prepLive=false,timeLive=false,unsafe=false,cursorChanged=false;
    double beforeSubmit312=0; bool stopped312=false,cursorBefore312=false;
    pg::Descriptor units{};
    wchar_t label[96]={};
};
static Frame j;
static pm::Music music, after;
// Caller-owned. Loading the bridge in an unsupported host must not construct
// an event store or register any glue-related destructors. This storage remains
// alive across prepare, submit and receipt emission, including guarded exits.
struct Events {
    bool enabled;
    std::vector<Event> expected, observed;
    explicit Events(bool on) : enabled(on) {}
    ~Events() { if(enabled) split16::again.drop(); }
    Events(const Events&)=delete;
    Events& operator=(const Events&)=delete;
};
static bool gates() {
    j.ctor=lifeFixed("f.prep.ctor"); j.commit=lifeFixed("f.prep.commit"); j.destroy=lifeFixed("f.prep.dtor");
    // AstraPart185/closure plus C-parts stage, full-body gate as stretch16.
    j.viewRoot=checked({0x2d9d1f0,68,0xb9013b2548fd1c5eull});
    j.clock=checked({0x2b22670,75,0xdd8bc70ede12ad33ull});
    j.dropTime=checked({0x2b229b0,79,0x3c85eb83c7874942ull});
    j.empty=checked({0x27237a0,27,0xcc1be7c160438b49ull});
    j.stage=checked({0x2ea41c0,1718,0xf2ca487d1856f6d5ull});
    return j.ctor && j.commit && j.destroy && j.viewRoot && j.clock && j.dropTime && j.empty && j.stage &&
           fbodies(kArrangeTable) && wbodiesOf(3);
}
template<class F> static bool phase(F body) {
    auto call=[&]{ NativeRegionCacheScope regions; body(); };
    if (H16_GUARD(call,"host16_part_glue")) return true;
    j.fault=true; state.hostFault=true; latch("w11_glue","read_chain_guarded_fault_during_host_call"); wdrop("host_fault"); return false;
}
static bool bound() {
    Store here;
    return freshProject(j.root,ws.scopeEpoch) && !findStore(j.root,here,true,j.store.front) && j.store.matches(here);
}
static bool viewMatches() {
    if(!bound()) return false;
    const auto root=reinterpret_cast<uintptr_t(*)(void*)>(callAddress(j.viewRoot))(reinterpret_cast<void*>(j.store.view+0x138)); wcall();
    return root && root==mBefore.rootObj;
}
static const char* frame(Events& events, bool result) {
    const auto& x=pj.t[0];
    uintptr_t ctx=acquireContext(j.root,j.track+ttp::kGeneric);
    if (!ctx) return "Glue_parent_context_unavailable";
    auto read=[&]() -> const char* {
        if(const char* why=trackContextCheck(ctx,j.track,x.container)) return why;
        const auto primary=ctx-taf::kCtxIfaceInPrimary;
        const auto td=geom16::fixedTarget("g.time.ctxDesc"), cd=geom16::fixedTarget("g.time.contentDesc");
        if (!td || !cd) return "Glue_time_role_missing";
        const auto trk=reinterpret_cast<uintptr_t(*)(void*)>(callAddress(td))(reinterpret_cast<void*>(primary)); wcall();
        pg::Descriptor track{};
        if (!trk || !rd(trk,&track,sizeof(track))) return "Glue_track_descriptor_missing";
        auto& out=result?events.observed:events.expected; out.clear();
        for(unsigned k=0;k<(result?j.groupCount:j.n);++k) {
            const auto part=result?j.results[k]-ttp::kGeneric:pj.t[k].obj;
            uintptr_t data=0; uint32_t flags=0;
            if(!split16::dataOf(part,data) || !split16::alone(data,part)) return "source_shared_content_aliases_not_authorized_for_Glue";
            if(!rdv(part+ttp::kFlags,flags) || (flags&split16::kLockBits)) return "Glue_part_locked_or_unreadable";
            pg::Raw raw{}; pg::Seconds sec{}; pg::Descriptor d{};
            if(!geom16::raw(part,raw) || !geom16::seconds(primary,part,sec)) return "Glue_part_time_unreadable";
            const auto desc=reinterpret_cast<uintptr_t(*)(void*,void*)>(callAddress(cd))(reinterpret_cast<void*>(primary),reinterpret_cast<void*>(part)); wcall();
            if(!desc || !rd(desc,&d,sizeof(d))) return "Glue_content_descriptor_missing";
            if(!result && !k) j.units=d;
            if(!pg::sameDomain(d,j.units)) return "Glue_content_domains_differ";
            if(result) {
                auto& group=j.groups[k];
                if(group.lo!=sec.start || group.hi!=sec.end) return "Glue_merged_range_mismatch";
                group.first=out.size();
            } else {
                auto& source=j.windows[k];
                source.start=sec.start; source.end=sec.end; source.first=out.size();
            }
            const bool same=pg::sameDomain(d,track);
            const double begin=same?raw.start:geom16::toContent(desc,sec.start);
            const double end=same?raw.start+raw.length:geom16::toContent(desc,sec.end);
            if(!(begin<end)) return "Glue_event_domain_invalid";
            unsigned count=0;
            if(const auto* why=split16::events(part,begin-raw.offset,split16::again,count)) return why;
            for(unsigned i=0;i<count;++i) {
                auto e=split16::again[i];
                if(e.start<begin || e.start>=end || e.end>end) return "stored_events_outside_source_Part_boundaries_require_additional_Glue_visibility_contract";
                // Preserve the stored duration. D156 permits different derived end bits.
                const auto& row=mr::midiRows()[i];
                e.end=row.hasLength ? row.length : 0;
                out.push_back(e);
            }
            if(result) j.groups[k].last=out.size();
            else j.windows[k].last=out.size();
        }
        return nullptr;
    };
    const auto* err=read(); releaseCtx(ctx); return err;
}
// The native stage takes its own zero time object. The live transport does
// not choose the sources; require the same owner and recording boundary. Report
// stopped seeks across each side of commit independently, never move it back.
static bool glueTransport312(const TransportMemory& t) {
    namespace tt=host16::transport;
    uintptr_t x=0; unsigned char playing=0; BitValue rec{};
    if(!t.main || !t.recording.read || !rdv(state.base+tt::transportSlot.rva16,x) || x!=t.main ||
       !rdv(t.main,x) || x!=state.base+tt::mainTable.rva16 || !rdv(t.api,x) || x!=state.base+tt::apiTable.rva16 ||
       !parameterBit(t.api+state.report.layout.recordParameterInApi,rec,"","") ||
       rec.value!=t.recording.value) return false;
    if(!t.playing.read || !rdv(t.playing.address,playing) || playing || t.playing.value) {
        if(!j.submitted) j.stopped312=false;
        return true;
    }
    const auto& m=t.models[0]; double value=0,scale=0; uint32_t kind=0;
    const bool seen=m.ok && rdv(m.address,x) && x==state.base+tt::timeTable.rva16 &&
        rdv(m.address+tt::timeValue.value16,x) && x==state.base+tt::storedTimeTable.rva16 &&
        rdv(m.address+tt::timeDescriptor.value16,kind) && kind==m.kind &&
        rdv(m.address+tt::timeDescriptor.value16+8,scale) && scale==m.scale &&
        rdv(m.address+tt::timeValue.value16+0x10,value) && std::isfinite(value);
    if(!j.submitted) {
        j.stopped312=seen;
        if(seen) {
            j.beforeSubmit312=value;
            j.cursorBefore312|=value!=m.stored;
        }
    } else if(seen && j.stopped312 && value!=j.beforeSubmit312) j.cursorChanged=true;
    return true;
}
template<class T> static T local(const unsigned char* p) {
    T v{}; memcpy(&v,p,sizeof(v)); return v;
}
// AstraGlue189 (supplement to AstraPart185/GLUE.md). The stage appends one native
// MReplaceCommand per real group. Slot 22 returns bool; never use it as a Part.
// The embedded lists store primary objects. Only external references add kGeneric.
namespace qq = host16_part_stretch;
static bool macroRole(uintptr_t macro) {
    uintptr_t a=0,b=0,list=0;
    return rdv(macro,a) && a==state.base+qq::kMacroVt &&
           rdv(macro+0x10,b) && b==state.base+qq::kMacroVt16 &&
           rdv(macro+qq::kMacroList,list) && list==state.base+qq::kMacroListVt;
}
static bool prepRole(const unsigned char* glueFrame191) {
    if(local<uintptr_t>(glueFrame191)!=state.base+lp::kPreparerVt ||
       local<uintptr_t>(glueFrame191+lp::kPreparerRoot)!=mBefore.rootObj) return false;
    const auto macro=local<uintptr_t>(glueFrame191+lp::kPreparerMacro);
    const auto pending=local<uintptr_t>(glueFrame191+lp::kPreparerPending);
    if(macro && !macroRole(macro)) return false;
    if(!pending) return true;
    if(!macro || macro==pending || !macroRole(pending)) return false;
    // Only trust an unexpected pending macro for preparer cleanup, never to submit it.
    const auto list=pending+qq::kMacroList;
    int32_t count=0; uintptr_t at=0,tail=0;
    if(!rdv(list+qq::kListCount,count) || count<0 || static_cast<unsigned>(count)>kPartMax ||
       !rdv(list+qq::kListHead,at) || !rdv(list+qq::kListTail,tail)) return false;
    if(!count) return !at && !tail;
    for(int32_t i=0;i<count;++i) {
        uintptr_t item=0,next=0;
        if(!at || !rdv(at+qq::kNodeNext,next) || !rdv(at+qq::kNodeItem,item) || !item ||
           (at==tail)!=(i+1==count) || (next==0)!=(i+1==count)) return false;
        at=next;
    }
    return true;
}
// A bad native chain is different from an intact command whose scope differs.
// The latter is dropped once by its owning preparer; never release a borrowed item.
static const char* lostQueue(const char* why) { j.unsafe=true; return why; }
template<class Visit> static const char* members(uintptr_t list,uintptr_t listVt,unsigned limit,Visit visit) {
    uintptr_t vt=0,at=0,tail=0;
    int32_t count=0;
    if(!rdv(list,vt) || vt!=state.base+listVt || !rdv(list+qq::kListCount,count) || count<0 ||
       !rdv(list+qq::kListHead,at) || !rdv(list+qq::kListTail,tail) ||
       (!count && (at || tail)) || (count && (!at || !tail)))
        return lostQueue("Glue_command_list_identity_or_links_changed");
    if(!count || static_cast<unsigned>(count)>limit) return "Glue_command_list_outside_requested_scope";
    for(int32_t i=0;i<count;++i) {
        uintptr_t next=0, item=0;
        const bool last=i+1==count;
        if(!at || !rdv(at+qq::kNodeNext,next) || !rdv(at+qq::kNodeItem,item) ||
           !item || (at==tail)!=last || (next==0)!=last || next==at)
            return lostQueue("Glue_command_list_count_or_tail_mismatch");
        if(const auto* why=visit(item)) return why;
        at=next;
    }
    return nullptr;
}
static const char* checkQueue(const unsigned char* glueFrame191) {
    const auto macro=local<uintptr_t>(glueFrame191+lp::kPreparerMacro);
    if(!macro) return "Glue_no_queued_macro";
    // The commit can append this pending macro. It is absent in the ordinary Glue path.
    if(local<uintptr_t>(glueFrame191+lp::kPreparerPending)) return "Glue_unaccounted_pending_commands";
    uintptr_t parent=0;
    if(!rdv(j.track+taf::kTrackContainer,parent) || !parent) return "Glue_parent_container_changed";
    std::unordered_set<uintptr_t> freshResults;
    const auto* why=members(macro+qq::kMacroList,qq::kMacroListVt,j.n/2,[&](uintptr_t cmd)->const char* {
        uintptr_t vt=0,vt16=0,list=0;
        if(!rdv(cmd,vt) || vt!=state.base+0x446b098 || !rdv(cmd+0x10,vt16) || vt16!=state.base+0x446b1b0)
            return lostQueue("Glue_command_is_not_a_bound_native_replacement");
        if(!rdv(cmd+0x28,list) || list!=parent) return "Glue_replacement_track_mismatch";
        auto& g=j.groups[j.groupCount];
        g.begin=j.seen;
        const unsigned group=j.groupCount+1;
        if(const auto* bad=members(cmd+0x58,qq::kListVt,j.n-j.seen,[&](uintptr_t part)->const char* {
            unsigned k=0;
            while(k<j.n && pj.t[k].obj!=part) ++k;
            if(k==j.n || j.sources[k]!=part+ttp::kGeneric || pj.t[k].track!=j.track)
                return "Glue_stage_included_an_unrequested_Part";
            auto& s=j.windows[k];
            if(s.group) return "Glue_stage_repeated_a_source_Part";
            if(!g.count || s.start<g.lo) g.lo=s.start;
            if(!g.count || s.end>g.hi) g.hi=s.end;
            s.group=group;
            j.staged[j.seen++]=j.sources[k];
            ++g.count;
            return nullptr;
        })) return bad;
        if(g.count<2) return "Glue_replacement_without_two_sources";
        if(const auto* bad=members(cmd+0x30,qq::kListVt,1,[&](uintptr_t part)->const char* {
            uintptr_t main=0,typed=0;
            if(!rdv(part,main) || main!=state.base+taf::kMidiPartVt0 ||
               !rdv(part+ttp::kGeneric,typed) || typed!=state.base+taf::kMidiPartVt32)
                return "Glue_queued_result_is_not_a_MIDI_Part";
            const auto id=part+ttp::kGeneric;
            for(unsigned i=0;i<j.groupCount;++i)
                if(j.results[i]==id) return "Glue_stage_repeated_a_result_Part";
            // D156 allows reuse of a source in this group, never an existing sibling.
            unsigned slot=0;
            while(slot<j.n && pj.t[slot].obj!=part) ++slot;
            if(slot==j.n) freshResults.insert(part);
            else if(j.windows[slot].group!=group) return "Glue_stage_result_belongs_to_another_group_or_Part";
            j.results[j.groupCount]=id;
            return nullptr;
        })) return bad;
        ++j.groupCount;
        return nullptr;
    });
    if(why) return why;
    if(j.seen!=j.n) return "Glue_stage_did_not_include_every_requested_Part";
    if(!freshResults.empty()) for(unsigned i=0;i<mBefore.count;++i)
        if(freshResults.count(mBefore.n[i].obj)) return "Glue_stage_result_belongs_to_another_group_or_Part";
    j.partition=true;
    return nullptr;
}
static const char* preflight(Events& events, const ps::Request& req,const Plan& plan,TransportMemory& t,History& h,History& hp) {
    rc::resetInPlace(j); rc::resetInPlace(pj); geom16::why=nullptr;
    if(!requestIdNow || req.want.size()<2 || req.want.size()>kPartMax || !plan.groups[3].want.empty() || !plan.groups[5].want.empty()) return "explicit_same_track_MIDI_Parts_required";
    j.root=req.root; j.n=pj.n=static_cast<unsigned>(req.want.size());
    for(unsigned i=0;i<j.n;++i) {
        const auto& w=req.want[i]; j.sources[i]=w.id;
        auto& x=pj.t[i]; const auto* node=partAt(w.path.c_str(),w.id);
        if(!node) return "fresh_explicit_Glue_Part_path_identity_mismatch";
        x.obj=node->obj; x.depth=nodePath(tr::snaps[1],*node,x.path);
    }
    if(const auto* err=resolveAll()) return err;
    if(pj.nk!=1) return "Glue_explicit_Parts_must_share_one_track";
    j.track=pj.t[0].track;
    // A sibling is not part of the request. The stage may supplement a singleton
    // group; bind its actual queue below instead of guessing membership from a lane.
    if(const auto* err=findStore(j.root,j.store,true,req.hwnd)) return err;
    if(const auto* err=guardedPartMusic(music,j.sources,j.n,true)) return err;
    const char* why="Glue_stage_or_view_root_unverified";
    if(!phase([&]{ if(!registryCheck(false,false) && gates() && viewMatches()) why=frame(events,false); })) return "Glue_preflight_fault";
    if(why) return why;
    if(!bound() || !readTree(pNow,j.root) || pNow.token!=mBefore.token || !musicMatches(music,j.sources,j.n) || !beforeEditSubmit(11,t,h,hp) || !glueTransport312(t)) return "Glue_project_changed_before_selection";
    return nullptr;
}
static const char* effect(Events& events) {
    if(!j.partition || !freshProject(j.root,ws.scopeEpoch) || !readTree(pNow,j.root) || !censusComplete() ||
        pNow.count+j.n!=mBefore.count+j.groupCount) return "Glue_result_tree_incomplete_or_count_mismatch";
    // D156 part-glue-frame.inc: remove only the sources from the left and
    // the published replacements from the right. A result can reuse a source.
    std::unordered_set<uintptr_t> sources(j.sources,j.sources+j.n);
    std::unordered_set<uintptr_t> remaining(j.results,j.results+j.groupCount);
    unsigned cursor=0;
    auto skip=[&] { while(cursor<mBefore.count && sources.count(mBefore.n[cursor].obj+ttp::kGeneric)) ++cursor; };
    for(unsigned i=0;i<pNow.count;++i) {
        const auto& y=pNow.n[i];
        if(remaining.erase(y.obj+ttp::kGeneric)) {
            const auto& n=tr::nodeAt(tr::snaps[1],i);
            if(n.obj!=y.obj || !isPart(n) || y.parentObj!=j.track) return "Glue_replacement_not_on_its_source_track";
            continue;
        }
        skip();
        if(cursor==mBefore.count || mBefore.n[cursor].obj!=y.obj) return "Glue_unexpected_replacement_or_sibling";
        const auto& x=mBefore.n[cursor++];
        if(x.parentObj!=y.parentObj || x.cls!=y.cls || x.kind!=y.kind || ((x.flags^y.flags)&~ttp::kSelectedBit) ||
           x.content!=y.content || (x.index!=y.index && y.parentObj!=j.track)) return "Glue_other_node_changed";
    }
    skip();
    if(cursor!=mBefore.count || !remaining.empty()) return "Glue_queued_result_missing";
    if(const auto* err=guardedPartMusic(after,j.results,j.groupCount,true)) return err;
    if(after.siblingCount!=music.siblingCount || after.siblings.h!=music.siblings.h) return "Glue_other_midi_changed";
    if(const auto* err=frame(events,true)) return err;
    if(events.expected.size()!=events.observed.size()) return "Glue_stored_event_count_mismatch";
    std::vector<unsigned char> used(events.observed.size(),0);
    for(unsigned src=0;src<j.n;++src) {
        const auto& item=j.windows[src];
        const auto& group=j.groups[item.group-1];
        const auto count=group.last-group.first;
        size_t from=0;
        for(size_t index=item.first;index<item.last;++index) {
            const auto& e=events.expected[index];
            bool found=false;
            for(size_t i=0;i<count;++i) {
                const auto k=group.first+(from+i)%count; const auto& o=events.observed[k];
                if(!used[k] && e.start==o.start && e.end==o.end && sp::alike(e,o)) {
                    used[k]=1; from=k+1-group.first; found=true; break;
                }
            }
            if(!found) return "Glue_stored_payload_mismatch";
        }
    }
    return nullptr;
}
static const char* execute(Events& events, TransportMemory& t, History& h, History& hp) {
    static History h1;
    auto stable=[&] {
        return bound() && readTree(pNow,j.root) && pNow.token==mBefore.token && censusComplete() && sectionsClear449() &&
            musicMatches(music,j.sources,j.n) && beforeEditSubmit(11,t,h,hp) && hp.top.entry==h.top.entry && granted(11) && glueTransport312(t);
    };
    if(!stable()) return "Glue_selection_or_context_changed";
    partLabel(j.label,L"Codex Part Glue ",requestIdNow);
    const char* why="Glue_view_root_changed";
    const bool clean=phase([&] {
        if(!viewMatches() || registryCheck(false,false)) return;
        alignas(16) unsigned char glueFrame191[lp::kPreparerSize]={}, pos[0x30]={};
        auto init=reinterpret_cast<void*(*)(void*,void*,void*,int)>(callAddress(j.ctor));
        j.prepLive=true;
        void* made=init(glueFrame191,reinterpret_cast<void*>(mBefore.rootObj),nullptr,0); wcall();
        auto word=[](const unsigned char* p){ uintptr_t v=0; memcpy(&v,p,sizeof(v)); return v; };
        if(made!=glueFrame191 || word(glueFrame191)!=state.base+lp::kPreparerVt || word(glueFrame191+lp::kPreparerRoot)!=mBefore.rootObj || word(glueFrame191+lp::kPreparerMacro) || word(glueFrame191+lp::kPreparerPending)) {
            j.unsafe=true; why="Glue_preparer_role_mismatch"; latch("w11_glue",why); return;
        }
        using Drop=void(*)(void*);
        auto prepare=[&]() -> const char* {
            j.timeLive=true;
            void* madeTime=reinterpret_cast<void*(*)(void*)>(callAddress(j.clock))(pos); wcall();
            if(madeTime!=pos || word(pos)!=state.base+host16::transport::storedTimeTable.rva16) {
                j.unsafe=true; latch("w11_glue","Glue_position_role_mismatch"); return "Glue_position_role_mismatch";
            }
            const bool ready=local<uint32_t>(pos+8)==1 && local<double>(pos+0x10)==0 &&
                local<uint32_t>(pos+0x18)==1 && local<double>(pos+0x20)==1.0 && viewMatches() && stable();
            if(ready) {
                using Stage=void(*)(void*,void*,void*,void*);
                reinterpret_cast<Stage>(callAddress(j.stage))(reinterpret_cast<void*>(j.store.view),glueFrame191,nullptr,pos); wcall();
            }
            if(word(pos)!=state.base+host16::transport::storedTimeTable.rva16) {
                j.unsafe=true; latch("w11_glue","Glue_position_changed"); return "Glue_position_changed";
            }
            reinterpret_cast<Drop>(callAddress(j.dropTime))(pos); wcall(); j.timeLive=false;
            if(!prepRole(glueFrame191)) { j.unsafe=true; return "Glue_preparer_changed_after_stage"; }
            if(!ready) return "Glue_position_or_selection_changed";
            const bool empty=reinterpret_cast<bool(*)(void*)>(callAddress(j.empty))(glueFrame191); wcall();
            if(empty) return "Glue_no_native_commands";
            if(!viewMatches() || !stable()) return "Glue_context_changed_before_submit";
            if(!prepRole(glueFrame191)) { j.unsafe=true; return "Glue_preparer_changed_before_submit"; }
            // No host call or selection mutation between this check and commit.
            if(const char* mismatch=checkQueue(glueFrame191)) return mismatch;
            // Record ownership before the one possible submission. No bare inverse.
            j.submitted=true; ++ws.editsSubmitted; ++acount.submitted; wcall();
            j.committed=reinterpret_cast<bool(*)(void*,const wchar_t*)>(callAddress(j.commit))(glueFrame191,j.label);
            return nullptr;
        };
        why=prepare();
        if(j.unsafe || !prepRole(glueFrame191)) {
            j.unsafe=true; latch("w11_glue","Glue_preparer_cleanup_unverified");
            if(!why) why="Glue_preparer_cleanup_unverified";
            return;
        }
        reinterpret_cast<Drop>(callAddress(j.destroy))(glueFrame191); wcall(); j.prepLive=false;
    });
    if(!clean) return "Glue_host_fault";
    if(why) return why;
    const bool owner312=glueTransport312(t);
    j.owned=readSubmittedHistory(11,t,h,h1) && oneNewStep(h,h1) && fullLabel(h1.top) && sameLabel(h1.top,j.label);
    if(!phase([&]{ why=effect(events); })) return "Glue_readback_fault";
    if(!j.owned || !j.committed) return "Glue_history_or_commit_unconfirmed";
    if(why) return why;
    if(!bound() || !guardedHistory(hp,j.root) || hp.top.entry!=h1.top.entry || hp.top.node!=h1.top.node || !sameLabel(hp.top,j.label))
        return "Glue_owner_changed_during_readback";
    if(!owner312 || !glueTransport312(t)) return "Glue_transport_owner_or_recording_changed_after_submit";
    j.verified=true; ++acount.verified; noteOwned(h1);
    fold16::confirmSubmit222(h, h1, j.label, j.verified && j.owned && j.committed);
    return nullptr;
}
static void complete(Events& events,FILE* f,const char* why,unsigned calls,bool fault,const char* selectionMatchesInitial) {
    const bool unknown=fault || j.fault || j.unsafe || (j.submitted && !j.verified) || (!j.submitted && calls && !selectionMatchesInitial);
    fprintf(f,"\"native_cleanup_complete\":%s,\"position_cleanup_pending\":%s,\"preparer_cleanup_pending\":%s,\"cursor_changed_after_submit\":%s,",
            jb(!j.timeLive && !j.prepLive),jb(j.timeLive),jb(j.prepLive),jb(j.cursorChanged));
    fprintf(f,"\"cursor_changed_before_submit\":%s,",jb(j.cursorBefore312));
    wuse();
    fprintf(f,"\"ok\":%s,\"expected_pid\":%u,\"expected_root\":\"%llx\",\"mutation_request_id\":%llu,\"selection_mutation_calls\":%u,\"source_Part_ids\":",
            jb(j.verified),static_cast<unsigned>(GetCurrentProcessId()),static_cast<unsigned long long>(j.root),requestIdNow,calls);
    ids(f,j.sources,j.n);
    if (!j.submitted && (unknown || calls)) {
        // No glue commit. Do not assert that the entire request had no effect, even if a setter
        // restored the initial set. An old client treats submitted:false + submit_count:0 as proof.
        fprintf(f,",\"submitted\":null,\"submit_count\":null,\"glue_submitted\":false,\"glue_submit_count\":0,"
                  "\"selection_after_setup_matches_initial\":%s", selectionMatchesInitial ? selectionMatchesInitial : "null");
    } else {
        fprintf(f,",\"submitted\":%s,\"submit_count\":%u", jb(j.submitted), j.submitted ? 1u : 0u);
    }
    fprintf(f,",\"host_commit_returned\":%s,\"effect_verified\":%s,\"native_history_owned\":%s,\"undo_available\":%s,"
              "\"receipt_preserved\":false,\"receipt_released\":true,\"result_unknown\":%s,\"do_not_replay\":%s,\"automatic_retry\":false,\"merged_Part_id\":",
            jb(j.committed),jb(j.verified),jb(j.owned),jb(j.verified),jb(unknown),jb(!j.verified && (unknown||calls)));
    if(j.verified && j.groupCount==1) fprintf(f,"\"%llx\"",static_cast<unsigned long long>(j.results[0]));
    else fputs("null",f);
    fprintf(f,",\"stage_sources_verified\":%s,\"merged_Part_ids\":",jb(j.partition));
    if(j.verified) ids(f,j.results,j.groupCount); else fputs("null",f);
    if(j.verified) {
        fprintf(f,",\"preserved_stored_event_count\":%zu,\"glue_groups\":[",events.observed.size());
        for(unsigned i=0;i<j.groupCount;++i) {
            const auto& g=j.groups[i];
            fprintf(f,"%s{\"source_Part_ids\":",i?",":"");
            ids(f,j.staged+g.begin,g.count);
            fprintf(f,",\"merged_Part_id\":\"%llx\",\"preserved_stored_event_count\":%zu}",
                    static_cast<unsigned long long>(j.results[i]),g.last-g.first);
        }
        fputc(']',f);
    }
    fputs(",\"label\":",f); jw(f,j.label); fputs(",\"error\":",f); js(f,why); fputs(",",f); emitLevelMembers(f); fputc('}',f);

}
} // glue185

static void opSelect(FILE* f, const char* args, bool glue=false) {
    glue185::Events glueStorage{glue};
    if(glue && (!ps::glueOpen() || !args || strncmp(args,"clips=1:",8))) return refuse15(f,"native_part_glue_not_served_on_16");
    if (!ps::selectOpen()) return refuse15(f, ps::kOff, ps::kResolver);
    constexpr const char kArgs[] = "explicit_PID_root_ProjectHWND_expected_set_and_target_set_required";
    ps::Request req; Plan plan;
    const bool mixed=args && !strncmp(args,"clips=1:",8);
    if (mixed) {
        if (!ps::clipOpen()) return refuse15(f,"clip_selection_not_available_on_this_build");
        if (!plan.parse(args+8,req)) return refuse15(f,"invalid_explicit_Project_clip_selection_sets");
    } else if (const char* why = ps::parse(args, req)) return refuse15(f, why);
    static Registry g; static TransportMemory t; static History h, hp;
    if (!partScope(f, req.pid, req.root, g, kArgs, "pending_receipts_require_resolution_before_selection_change")) return;
    const uintptr_t root = g.activeRoot; gateLogReset(); rc::resetInPlace(run);
    if (!guardedTransportMemory(t, root)) return refuse15(f, t.error ? t.error : "transport_memory_unavailable");
    if (!guardedHistory(h, root)) { if (h.mismatch) latch("w1_history", h.error); return refuse15(f, h.error ? h.error : "history_inhibited_or_unavailable"); }
    if (const char* busy = userBusy(&t, &h, Take::Refuse)) return busy15(f, busy);   // 15 project-part-selection-write.inc:90: an idle history
    if (!readTree(pNow, root)) return refuse15(f, pNow.error);
    if (ps::clipOpen() && !censusComplete()) return refuse15(f,"project_object_selection_incomplete");
    if (mixed && !plan.bound()) return refuse15(f,"fresh_explicit_clip_type_ID_and_path_join_failed");
    mBefore = pNow;
    std::unordered_set<uintptr_t> expected, wanted; static uintptr_t before[tr::kMaxNodes], now[tr::kMaxNodes];
    for (uint64_t id : req.before) expected.insert(static_cast<uintptr_t>(id));
    for (const auto& w : req.want) { if (!mixed && !partAt(w.path.c_str(), w.id)) return refuse15(f, "fresh_explicit_Part_ID_path_join_failed"); wanted.insert(static_cast<uintptr_t>(w.id)); }
    unsigned had = selection(before);
    ClipLists initial;
    if (ps::clipOpen()) {
        initial.split(before,had);
        if (mixed) {
            if ((glue && plan.other.keep) || !plan.other.match(initial.other))
                return refuse15(f,plan.other.expected.empty()?"current_selection_contains_objects_outside_requested_clip_scope":"expected_current_Project_selected_set_changed");
            for (const auto id:initial.other) {
                expected.insert(id);
                if (plan.other.keep) wanted.insert(id);
            }
        }
        if (!mixed) { // add MIDI or clear just MIDI. Never deselect unrelated audio.
            had=0; for (auto id:initial.midi) before[had++]=id;
        }
    }
    if (!sameSet(before, had, expected)) return refuse15(f, "expected_current_Project_selected_set_changed", "another selection than expected, or an object that is not a MIDI Part is selected");
    for (unsigned i = 0; i < had; ++i) { const tr::TNode* n = nodeOfObj(before[i] - ttp::kGeneric); if (!n || (mixed ? (!clipRole(*n) && !plan.other.members.count(before[i])) : !isPart(*n))) return refuse15(f, "current_selected_non_MIDI_object_restore_scope_unsupported"); }
    if (const char* gate = editGateRefusal()) return refuse15(f, gate, gateResolver(gate));
    const unsigned long long callsBefore = state.hostCalls; unsigned calls = 0, count = 0; bool began = false, ended = false, fault = false; const char* why = nullptr;
    for (unsigned i = 0; i < had; ++i) if (!wanted.count(before[i])) chosen[count++] = before[i];
    unsigned off = count;
    for (const auto& w : req.want) if (!expected.count(static_cast<uintptr_t>(w.id))) chosen[count++] = static_cast<uintptr_t>(w.id);
    if (glue) {
        if (const char* err=glue185::preflight(glueStorage,req,plan,t,h,hp)) return refuseBeforeSelection(f,callsBefore,err);
    }
    bool lostBindingAfterCall=false;
    std::vector<uintptr_t> changes449;
    if (mixed) changes449.reserve(count);
    std::unordered_set<uintptr_t> rolling449;
    Store original449;
    auto apply449 = [&](bool restoring) -> const char* {
        Store s, again;
        auto bind = [&](Store& dest) { return findStore(root, dest, ps::clipOpen(), req.hwnd); };
        if (const char* bad = bind(s)) return bad;
        if (restoring && !s.matches(original449)) return "selection_owner_changed";
        if (!restoring) original449=s;
        if (glue && !s.matches(glue185::j.store)) return "Glue_project_view_changed";
        const uintptr_t tBegin = target("g.sel.begin", 0), tEnd = target("g.sel.end", 0), tOn = target("g.sel.select", ps::rows::kSelectSlot), tOff = target("g.sel.deselect", ps::rows::kDeselectSlot);
        const uintptr_t tHold = target("g.sel.hold", ps::rows::kHoldSlot), tDrop = target("g.sel.drop", ps::rows::kDropSlot);
        if (!tHold || !tDrop || !tBegin || !tEnd || !tOn || !tOff) return "unsupported_project_part_selection_binary";
        if (!freshProject(root, ws.scopeEpoch) || !beforeEditSubmit(11, t, h, hp))
            return "context_history_tree_or_track_selection_changed";
        using Notify = void (*)(void*); using Count = unsigned (*)(void*); using Change = bool (*)(void*, void*); void* const store = reinterpret_cast<void*>(s.store);
        bool lostBinding=false;
        auto here = [&] { // 15 bindWindow. Never query again after a lost recipient or a getter fault.
            if (!lostBinding) lostBinding=bind(again)!=nullptr || !s.matches(again);
            return !lostBinding;
        };
        if (s.front && !here()) return "fresh_Project_window_unit_store_binding_changed";
        auto valid449 = [&](uintptr_t obj) {
            return currentClip(obj,mixed) || (mixed && plan.other.current(obj));
        };
        auto change = [&] {
            if (!here()) { why = "fresh_Project_window_unit_store_binding_changed"; return; }
            if(glue && !glue185::glueTransport312(t)) { why="Glue_transport_owner_or_recording_changed_before_select"; return; }
            began = true; reinterpret_cast<Notify>(callAddress(tBegin))(store); wcall();
            if (ps::clipOpen() && (!freshProject(root,ws.scopeEpoch) || !readTree(pNow,root) ||
                pNow.token!=mBefore.token || !beforeEditSubmit(11,t,h,hp)))
                why="context_history_or_selection_changed_after_begin";
            if (!why && mixed && tr::S().arranger394 &&
                !sameSet(now,selection(now),restoring?rolling449:expected))
                why="context_history_or_selection_changed_after_begin";
            for (unsigned i = 0; i < count && !why; ++i) {
                const uintptr_t part = chosen[i] - ttp::kGeneric; uint32_t flags = 0; const bool on = i >= off;
                if (!here()) { why = "fresh_Project_window_unit_store_binding_changed"; break; }
                if(glue && !glue185::glueTransport312(t)) { why="Glue_transport_owner_or_recording_changed_during_select"; break; }
                if (!valid449(part) || !rdv(part + ttp::kFlags, flags)) { why = "selected_object_unreadable"; break; }
                if (((flags & ttp::kSelectedBit) != 0) == on) continue;   // a group of the host has already taken it along
                ++calls; reinterpret_cast<Change>(callAddress(on ? tOn : tOff))(store, reinterpret_cast<void*>(part)); wcall();
                if (!valid449(part) || !rdv(part + ttp::kFlags, flags) || ((flags & ttp::kSelectedBit) != 0) != on) why = "native_group_or_observer_selection_differs_explicit_target_inspect_no_retry";
                else if (!restoring && mixed) changes449.push_back(chosen[i]);
            }
            // 15 brackets the original held store. Changing the model or foreground
            // stops further selection but does not cancel a Begin on a still-attached
            // store. Recheck only the original receiver, without reacquiring a window.
            const bool same=here();
            if (!same) why = "fresh_Project_window_unit_store_binding_changed";
            if (same || (!state.hostFault && recipientAttached(root,s))) {
                reinterpret_cast<Notify>(callAddress(tEnd))(store); wcall(); ended=true;
            }
        };
        auto body = [&] {   // the store is held during the calls and given back on every way out, as 15 (project-part-selection-write.inc:100, 114)
            reinterpret_cast<Count>(callAddress(tHold))(store); wcall(); change(); reinterpret_cast<Count>(callAddress(tDrop))(store); wcall();
        };
        if (!H16_GUARD(body, "host16_part_select")) { fault = true; state.hostFault = true; latch("w11_part_select", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault"); why = "read_chain_guarded_fault_during_host_call"; }
        lostBindingAfterCall=lostBinding;
        return nullptr;
    };
    if (count) if (const auto* failure=apply449(false))
        return refuseBeforeSelection(f,callsBefore,failure,!strcmp(failure,"unsupported_project_part_selection_binary") ? gateLog.why : nullptr);
    bool read = !fault && freshProject(root, ws.scopeEpoch) && readTree(pNow, root) && (!ps::clipOpen() || censusComplete());
    unsigned have = read ? selection(now) : 0;
    ClipLists actual; bool otherKept=true;
    if (read && ps::clipOpen()) {
        actual.split(now,have);
        otherKept=(!mixed || plan.other.keep) ? actual.other==initial.other : actual.other.empty();
        if (!mixed) {
            otherKept=otherKept && actual.events==initial.events && actual.parts==initial.parts;
            have=0; for (auto id:actual.midi) now[have++]=id;
        }
    }
    bool expanded=read && ps::clipOpen() && !req.want.empty() && have>wanted.size() && !why;
    if (expanded) {
        std::unordered_set<uintptr_t> seen(now,now+have);
        for (const auto id:wanted) if (!seen.count(id)) expanded=false;
    }
    bool effect=read && (sameSet(now,have,wanted) || expanded) && began==ended && !lostBindingAfterCall && !fault && otherKept;
    bool kept = read && sameIgnoringSelection(mBefore, pNow) && beforeEditSubmit(11, t, h, hp) && hp.top.entry == h.top.entry, tracks = read && mBefore.count == pNow.count;
    for (unsigned i = 0; tracks && i < pNow.count; ++i) if (static_cast<tr::Kind>(pNow.n[i].kind) == tr::Kind::Track && (pNow.n[i].flags ^ mBefore.n[i].flags) & ttp::kSelectedBit) tracks = false;
    if (ps::clipOpen()) effect=effect && !why && kept && tracks && (!mixed || plan.bound());
    if (effect) why = nullptr; else if (!why) why = read ? "native_group_or_observer_selection_differs_explicit_target_inspect_no_retry" : pNow.error ? pNow.error : "after_state_unreadable";

// The setup may have made a partial selection even though no Glue was sent.
// Use the same held-store operation for its inverse, never a project undo.
// Compare only with our last known set. An expanded set, handoff, lost
// receiver, uncertain execution or any commit attempt precludes restoration.
    if (glue && !why && expanded) why="Glue_selection_expanded_no_submit";
    if (glue && !why) {
        mBefore=pNow;
        why=glue185::execute(glueStorage,t,h,hp);
    }
    const unsigned setupCalls=calls;
    bool restorationKnown=read && kept && tracks;
    const bool setupMatched449=restorationKnown && sameSet(now,have,expected);
    bool restored=setupMatched449;
    const auto& job449=glue185::j;
    const bool unresolved449=glue && (job449.submitted || job449.fault || job449.unsafe ||
                                      job449.timeLive || job449.prepLive);
    if (mixed && why && calls && !unresolved449 && restorationKnown && !restored) {
        restorationKnown=false;
        auto unchanged449=[&]() {
            if (fault || state.hostFault || !began || !ended || lostBindingAfterCall ||
                !granted(11) || !freshProject(root,ws.scopeEpoch) || !readTree(pNow,root) ||
                !censusComplete() || !sameIgnoringSelection(mBefore,pNow) || !plan.bound() ||
                !beforeEditSubmit(11,t,h,hp) || hp.top.entry!=h.top.entry ||
                (glue && !glue185::glueTransport312(t))) return false;
            for (unsigned i=0;i<pNow.count;++i) {
                if (static_cast<tr::Kind>(pNow.n[i].kind)==tr::Kind::Track &&
                    ((pNow.n[i].flags^mBefore.n[i].flags)&ttp::kSelectedBit)) return false;
            }
            return true;
        };
        auto observe449=[&]() {
            have=selection(now); actual=ClipLists{}; actual.split(now,have);
            restored=sameSet(now,have,expected); restorationKnown=true;
        };
        rolling449=expected;
        for (const auto id:changes449) {
            if (!rolling449.erase(id)) rolling449.insert(id);
        }
        if (unchanged449()) {
            observe449();
            if (!restored && sameSet(now,have,rolling449)) {
                // The only candidates are IDs this call actually changed.
                count=0;
                for (unsigned i=0;i<have;++i) if (!expected.count(now[i])) chosen[count++]=now[i];
                off=count;
                for (unsigned i=0;i<had;++i) if (!rolling449.count(before[i])) chosen[count++]=before[i];
                const char* failed=why;
                mBefore=pNow;
                why=nullptr;
                if (count) {
                    began=ended=false;
                    const auto* setup=apply449(true);
                    restorationKnown=false;
                    if (!setup && unchanged449()) observe449();
                }
                why=failed;
            }
        }
        if (!restorationKnown) {
            read=false; kept=false; tracks=false;
            have=0; actual=ClipLists{};
        }
    }
    if (!initial.other.empty() && mixed) {
        unsigned markers=0,ranges=0,sections=0;
        for (const auto ch:plan.other.expected) {
            if (ch=='m') ++markers;
            if (ch=='r') ++ranges;
            if (ch=='s') ++sections;
        }
        fprintf(f,"\"other_selected_before\":%u,\"other_selection_types\":{\"marker\":%u,\"cycle\":%u,\"section\":%u},"
                  "\"other_selection_preserved\":%s,",static_cast<unsigned>(initial.other.size()),markers,ranges,sections,
                  glue && job449.submitted ? "null" : read ? jb(actual.other==initial.other) : "null");
    }
    if (mixed && why && setupCalls && !unresolved449)
        fprintf(f,"\"selection_restore_calls\":%u,\"selection_restored\":%s,",
                calls-setupCalls,restorationKnown?jb(restored):"null");
    if (glue) return glue185::complete(glueStorage,f,why,calls,fault || began!=ended,
                                       restorationKnown ? jb(setupMatched449) : nullptr);
    if (count) wuse();
    fprintf(f, "\"ok\":%s,\"read_only\":false,\"selection_mutation_calls\":%u,\"before_notified\":%s,\"after_notified\":%s,\"effect_verified\":%s,\"current_selected_set_complete\":%s,"
               "\"selection_proof_scope\":\"Project_object_set_typed_tree_track_selection_and_history\",\"selection_tree_and_history_preserved\":%s,\"track_selection_unchanged\":%s,\"history_unchanged\":%s,"
               "\"native_Submit_called\":false,\"native_Undo_called\":false,\"automatic_retry\":false,\"before_selected_part_ids\":", jb(effect), calls, jb(began), jb(ended), jb(effect), jb(read), jb(kept && tracks), jb(tracks), jb(kept));
    if (mixed) {
        ids(f,initial.midi.data(),static_cast<unsigned>(initial.midi.size()));
        fprintf(f,",\"other_selected_after\":%u",static_cast<unsigned>(actual.other.size()));
        if (read) actual.emit(f,"current");
    } else {
    ids(f, before, had); fputs(",\"requested_selected_part_ids\":[", f); for (size_t i = 0; i < req.want.size(); ++i) fprintf(f, "%s\"%llx\"", i ? "," : "", static_cast<unsigned long long>(req.want[i].id));
    fputs("],\"current_selected_part_ids\":", f); if (read) ids(f, now, have); else fputs("null", f);
    }
    if (ps::clipOpen()) fprintf(f,",\"selection_expanded_by_host\":%s",jb(expanded && effect));
    fputs(",\"error\":", f); js(f, why); fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f); fprintf(f, ",\"project_touched\":false%s}", (fault || began!=ended) ? ",\"state_unknown\":true" : "");
}
static void opCopies318(FILE*,const char*,bool);
static void transpose407(FILE*,const char*,bool,bool);
static bool dispatch(FILE* f, const char* op, size_t n) {
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    if (is("inspect_project_selected_objects")) { opInspect(f, argsOf(op)); return true; }
    if (is("glue_midi_parts")) { if (needLevel(f,11)) opSelect(f,argsOf(op),true); return true; }
    if (is("audio_event_transpose_up") || is("audio_event_transpose_down") || is("audio_event_close_gaps")) {
        if (needLevel(f,11)) transpose407(f,argsOf(op),is("audio_event_transpose_up"),is("audio_event_close_gaps"));
        return true;
    }
    if (is("duplicate_shared_midi_part")) { if (needLevel(f,11)) opCopies318(f,argsOf(op),true); return true; }
    if (is("make_midi_part_independent")) { if (needLevel(f,11)) opCopies318(f,argsOf(op),false); return true; }
    if (is("set_project_midi_part_selection")) { if (needLevel(f, 11)) opSelect(f, argsOf(op)); return true; }
    return false;
}
}  // namespace select16
