// P8. Included inside wr::pr. Reports registry + primary document + controller evidence.
// Neither File/Open nor File/Close uses an unqualified host entry. An unverified HWND stays null.
namespace life16 {
namespace lc = host16_lifecycle;
static_assert(kMaxOpenProjects==lc::maxProjects && cg::kRootInPrimary==0x98 && pf::kArrangementInProject==0x180 &&
              pf::kArrProject==lc::primaryAt && pf::kArrangementVtRva==lc::arrangementType.rva,
              "P8 evidence and existing document access must agree");
struct Memory {
    uintptr_t base=state.base;
    bool word(uintptr_t addr, uintptr_t& value) { return rdv(addr,value); }
    bool integer(uintptr_t addr,int& value) { return rdv(addr,value); }
    bool same(uintptr_t addr,uintptr_t value) { uintptr_t v=0; return rdv(addr,v) && v==value; }
    bool object(uintptr_t addr) { return objectAddressOk(addr); }
    bool table(uintptr_t addr) { return addr>base && vtableAddressOk(addr); }
    bool code(uintptr_t addr) { return addr>base && !strcmp(regionClass(addr),"image_code"); }
    bool is(uintptr_t addr,lc::Type type) {
        ObjectCheck oc;
        return checkObject(oc,"project_window",addr,type.rva,type.name,type.adjustment);
    }
};
static bool snapshot(const Registry& g,lc::Scan& s,uintptr_t disambiguateRoot=0) {
    static lc::Scratch work;
    Memory m;
    bool ok=false;
    auto body=[&] { NativeRegionCacheScope scope; ok=lc::scan(m,g,s,work,disambiguateRoot); };
    if(!H16_GUARD(body,"host16_project_windows_memory")) {
        s.error="read_chain_guarded_read_fault"; s.count=s.mapped=s.derived=s.observed=0;
        return false;
    }
    return ok;
}
static const char* uiIdle() {
    if (const char* why=hostUiBusyReason()) return why;
    if (mouseButtonDown()) return GetCapture() ? "host_mouse_capture" : "user_mouse_button_down";
    GUITHREADINFO gui{}; gui.cbSize=sizeof(gui);
    if (!GetGUIThreadInfo(GetCurrentThreadId(),&gui)) return "gui_thread_unavailable";
    if (gui.hwndCaret) return "host_text_edit_caret_active";
    if (phrasePending() || rip::pending) return "phrase_or_render_pending";
    return nullptr;
}
// A project can change its backing document and its lightweight dirty flags
// without advancing the undo head. Reuse the scoped observation, not a second
// device-tree walk. The epoch, root and undo token are compared separately.
static uint64_t openOrigin(const Registry& g, const Doc& doc, const History& history, const CloseTerms& terms) {
    wc::Fnv v;
    v.add(g.activeObject);
    for (int i = 0; i < g.count; ++i) if (g.projects[i].active) v.add(g.projects[i].node);
    // Bind the already observed registry, including inactive documents. The old
    // singleton wire stays identical and does not need an extra project walk.
    if (g.count > 1) {
        v.add(g.count);
        for (int i = 0; i < g.count; ++i) {
            v.add(g.projects[i].root); v.add(g.projects[i].node); v.add(g.projects[i].object);
        }
    }
    v.add(doc.primary); v.add(doc.arrangement); v.add(doc.file);
    v.bytes(doc.path.data(), doc.path.size() * sizeof(wchar_t));
    v.add(doc.dirty); v.add(history.modified); v.add(history.busy);
    v.add(terms.flag); v.add(terms.windows);
    return v.h ? v.h : 1ull;
}
static void hexOrNull(FILE* f,uintptr_t n) {
    if (n) fprintf(f,"\"%llx\"",static_cast<unsigned long long>(n)); else fputs("null",f);
}
// P181: one store walk for both the passive diagnostic and selection.
// R20-C section 6 moved kViewModel to 0x70. Never ask the host to create a model.
struct SelectionView {
    uintptr_t unit=0, view=0, model=0, store=0;
    int trackViews=-1, viewRows252=-1, keyViewRows252=-1;
    int hasModel=-1, hasStore=-1, storeClass=-1, observer=-1;
};
static const char* selectionView(SelectionView& out) {
    namespace rows=host16_part_select::rows;
    static lc::Item views[lc::maxWindows];
    Memory m; int count=0;
    if (!lc::list(m,out.unit+rows::kUnitViews,count,views)) return "project_views_unreadable";
    out.trackViews=0;
    out.viewRows252=count; out.keyViewRows252=0;
    for (int i=0;i<count;++i) {
        if (views[i].vt==state.base+rows::kViewVt) { out.view=views[i].object; ++out.trackViews; }
        if (views[i].vt==state.base+mr::piano::keyView.rva) ++out.keyViewRows252;
    }
    if (out.trackViews!=1) return "no_formal_Project_track_selection_view";
    if (m.word(out.view+rows::kViewModel,out.model)) out.hasModel=m.object(out.model) ? 1 : 0;
    if (out.hasModel==1 && m.word(out.model+rows::kModelStore,out.store))
        out.hasStore=m.object(out.store) ? 1 : 0;
    uintptr_t vt=0, observer=0;
    if (out.hasStore==1 && m.word(out.store,vt)) out.storeClass=vt==state.base+rows::kStoreVt ? 1 : 0;
    if (out.storeClass==1 && m.word(out.store+rows::kStoreObserver,observer))
        out.observer=observer==out.view+rows::kObserverInView ? 1 : 0;
    return out.observer==1 ? nullptr : "store_role_or_observer_mismatch";
}
static void reportType(FILE* f,const char* key,uintptr_t vt,const rc::RttiView& type) {
    fprintf(f,",\"%s_vt_rva\":",key); hexOrNull(f,rvaOf(vt));
    fprintf(f,",\"%s_type\":",key); if (type.ok) js(f,type.name); else fputs("null",f);
    fprintf(f,",\"%s_this_adjustment\":",key);
    if (type.ok) fprintf(f,"%u",static_cast<unsigned>(type.thisOffset)); else fputs("null",f);
}
static void reportSelectionRows(FILE* f,const lc::Scan& s) {
    // The observed count only covers initialized list rows. Even on a partial
    // scan, never publish a row left by an earlier request or infer a HWND.
    fputs(",\"window_observations\":[",f);
    for (int i=0;i<s.observed && i<lc::maxWindows;++i) {
        const auto& w=s.windows[i];
        const bool known=w.vt==state.base+lc::windowType.rva || w.vt==state.base+lc::docType.rva;
        SelectionView view; view.unit=w.unit;
        rc::RttiView wt{},ot{},pt{};
        const char* why=w.problem;
        if (!why && !known) why="window_primary_not_profiled";
        if (!why && !w.owner) why="no_window_owner";
        if (!why && !w.editor) why="not_a_time_editor";
        if (!why && !w.arrangeUnits) why="standalone_editor";
        if (!why && !w.root) why="project_window_not_bound";
        auto body=[&] {
            NativeRegionCacheScope regions;
            wt=rc::rttiOfVtable(state.report.image,w.vt,Reader{});
            if (w.ownerVt) ot=rc::rttiOfVtable(state.report.image,w.ownerVt,Reader{});
            if (w.platformVt) pt=rc::rttiOfVtable(state.report.image,w.platformVt,Reader{});
            if (!why) why=selectionView(view);
        };
        if (!H16_GUARD(body,"host16_window_observation")) why="read_chain_guarded_read_fault";
        const bool current=w.currentOwned && w.current && w.current==w.unit;
        if (i) fputc(',',f);
        fprintf(f,"{\"index\":%d,\"root\":",i); hexOrNull(f,w.root);
        reportType(f,"window",w.vt,wt); reportType(f,"owner",w.ownerVt,ot);
        reportType(f,"platform",w.platformVt,pt);
        auto number=[&](const char* name,int n) {
            fprintf(f,",\"%s\":",name); if (n<0) fputs("null",f); else fprintf(f,"%d",n);
        };
        number("arrange_units",w.arrangeUnits); number("registry_matches",w.rootMatches);
        number("track_views",view.trackViews);
        // Classification of the existing Project view snapshot only. No editor ownership inferred.
        number("time_editor_unit_rows",w.arrangeUnits<0 ? -1 : w.units);
        number("arrange_child_view_rows",view.viewRows252);
        number("arrange_key_view_vt_matches",view.keyViewRows252);
        auto observed=[](int value) { return value<0?"null":jb(value==1); };
        fprintf(f,",\"current_owned\":%s,\"current_is_arrange\":%s,\"model_present\":%s,"
            "\"store_present\":%s,\"store_type_matches\":%s,\"store_observer_matches\":%s,\"issue\":",
            w.arrangeUnits<0?"null":jb(w.currentOwned), w.arrangeUnits!=1?"null":jb(current),
            observed(view.hasModel),observed(view.hasStore),observed(view.storeClass),observed(view.observer));
        if (why) js(f,why); else if (!current) js(f,"project_arrange_unit_not_current"); else fputs("null",f);
        fputc('}',f);
    }
    fputc(']',f);
}
static void reportWindows(FILE* f,const lc::Scan& s,bool ok) {
    fputs(",\"window_snapshot_verified\":",f); fputs(jb(ok),f);
    fputs(",\"window_issue\":",f);
    if (!ok) js(f,s.error?s.error:"window_topology_changed"); else fputs("null",f);
    fprintf(f,",\"windows_seen\":%d,\"untyped_windows\":%d,\"project_windows\":[",s.count,s.derived);
    bool comma=false;
    if (ok) for(int i=0;i<s.count;++i) {
        const auto& w=s.windows[i];
        if (!w.root) continue;
        if (comma) fputc(',',f);
        comma=true;
        fputs("{\"root\":",f); hexOrNull(f,w.root);
        fputs(",\"window\":",f); hexOrNull(f,w.window);
        fputs(",\"controller\":",f); hexOrNull(f,w.unit);
        fputs(",\"arrangement\":",f); hexOrNull(f,w.arrangement);
        fputs(",\"platform_vt_rva\":",f); hexOrNull(f,w.platformVt-state.base);
        fputs(",\"platform_slot13_target_rva\":",f); hexOrNull(f,w.platformMethod-state.base);
        fprintf(f,",\"state_back_link\":%s,\"slot_in_code\":%s,\"current_controller\":%s,"
            "\"hwnd\":null,\"hwnd_verified\":false,\"close_eligible\":false,"
            "\"reason\":\"window_getter_platform_dispatch_not_qualified\"}",jb(w.stateBack),jb(w.slotInCode),jb(w.current==w.unit));
    }
    fputc(']',f);
    reportSelectionRows(f,s);
}

#include "host16_activation_gate221.inc"
namespace activation_observe {
static bool requested(std::string_view wire,uint32_t pid) {
    constexpr std::string_view suffix=":switch_chain=1";
    return wire.size()>suffix.size() && wire.substr(wire.size()-suffix.size())==suffix &&
           lc::expectedPid(wire.substr(0,wire.size()-suffix.size()),pid);
}
struct Slots {
    int notify=-1,controllerRefs=-1,rootRefs=-1,managerRefs=-1,serviceRoot=-1;
};
template<class M> static Slots shape(M& m,bool controller,bool root) {
    Slots out;
    auto slot=[&](uintptr_t vt,unsigned i,uintptr_t target) {
        uintptr_t got=0;
        return !m.word(m.base+vt+sizeof(uintptr_t)*i,got) ? -1 : int(got==m.base+target);
    };
    // Same two sealed primary thunks as i.clip.addRef / i.clip.release. No call,
    // no new hint from raw code, no assumption that a different target is callable.
    auto samePair=[&](uintptr_t vt) {
        const int add=slot(vt,1,a16::managerAdd.rva16);
        const int drop=slot(vt,2,a16::managerRelease.rva16);
        return add==0 || drop==0 ? 0 : add<0 || drop<0 ? -1 : 1;
    };
    static_assert(lc::controllerType.rva==0x42ddfd8 && lc::rootType.rva==0x4471c40 &&
                  a16::managerVT.rva16==0x447d378 && a16::serviceVT.rva16==0x447d448 &&
                  a16::currentRootGetter.rva16==0x279dc30 && a16::managerAdd.rva16==0x15c2c00 &&
                  a16::managerRelease.rva16==0x15c31c0, "R20-I observation profile changed");
    if(controller) {
        out.notify=slot(lc::controllerType.rva,22,0x1d1e0c0);
        out.controllerRefs=samePair(lc::controllerType.rva);
    }
    if(root) out.rootRefs=samePair(lc::rootType.rva);
    out.managerRefs=samePair(a16::managerVT.rva16);
    out.serviceRoot=slot(a16::serviceVT.rva16,5,a16::currentRootGetter.rva16);
    return out;
}
static Slots observe(const lc::Scan& s,bool ok) {
    Memory m;
    // All mapped controllers with the same verified class share a vtable.
    // One constant-size comparison even with many projects or editor windows.
    const bool linked=ok && s.mapped>0;
    return shape(m,linked,linked);
}
static const char* both(int x,int y) { return x==y && x>=0 ? jb(x==1) : "null"; }
static void emit(FILE* f,const Slots& x,const Slots& y,const Registry& a,const Registry& b,
                 const lc::Scan& s,bool verified) {
    // In lc::scan without disambiguateRoot, each mapped root is unique and belongs
    // to the independently verified registry. This certifies only the typed rows.
    bool primaryOnly=true;
    if(verified) for(int j=0;j<s.count;++j) {
        const auto& w=s.windows[j];
        if(w.root && w.ownerVt!=state.base+lc::ownerType.rva) primaryOnly=false;
    }
    const bool any=verified && s.mapped>0;
    fprintf(f,",\"switch_chain\":{\"schema\":1,\"typed_roots_cover_registry\":%s,"
              "\"typed_owners_match_r20\":%s,\"all_windows_typed\":%s,"
              "\"controller_notify_slot_matches\":%s,\"controller_reference_pair_matches\":%s,"
              "\"primary_root_reference_pair_matches\":%s,\"manager_reference_pair_matches\":%s,"
              "\"service_root_slot_matches\":%s,",
              verified && a.count>0 ? jb(s.mapped==a.count) : "null",
              any?jb(primaryOnly):"null",verified?jb(s.derived==0):"null",
              any?both(x.notify,y.notify):"null",any?both(x.controllerRefs,y.controllerRefs):"null",
              any?both(x.rootRefs,y.rootRefs):"null",both(x.managerRefs,y.managerRefs),both(x.serviceRoot,y.serviceRoot));
    const bool known=a.lowRead && b.lowRead && a.busy==b.busy && a.blocked==b.blocked;
    fprintf(f,"\"manager_flags_stable\":%s,\"manager_busy_observation\":%s,"
              "\"manager_blocked_observation\":%s,\"manager_flags_confirmed\":false,"
              "\"broker_matches_active_root\":null,\"references_acquired\":false,"
              "\"activation_called\":false,\"authorizes_write\":false}",
              a.lowRead && b.lowRead?jb(known):"null",known && a.busy<=1?jb(a.busy!=0):"null",
              known && a.blocked<=1?jb(a.blocked!=0):"null");
}
} // activation_observe
#include "host16_activation_observe221.inc"


// Only used for the optional 15 project_switch(target_root=<file>) spelling.
// Same in-memory filename view used by opn::alreadyOpen. No file I/O and no
// paths of inactive projects in the reply. The two registry reads surround it.
namespace switch_path {
struct Match {
    bool complete=true;
    int count=0;
    uintptr_t root=0;
    void add(const std::wstring& wanted,uintptr_t candidate,const Doc& x,const Doc& y) {
        // doc16::samePath permits a verified unnamed project, never a failed filename read.
        if (!doc16::samePath(x,y)) { complete=false; return; }
        if (x.ok && lw::samePathInsensitive(x.path,wanted)) { ++count; root=candidate; }
    }
    uintptr_t unique() const { return complete && count==1 ? root : 0; }
};
static constexpr std::string_view key=":switch_path_hex=";
static bool parse(std::string_view args,size_t at,uint32_t pid,std::wstring& path) {
    if (at==std::string_view::npos || !lc::expectedPid(args.substr(0,at),pid)) return false;
    std::string decoded;
    return lw::hexDecode(args.substr(at+key.size()),decoded) &&
           fs::toWide(decoded,path) && lw::absoluteCprPath(path);
}
static Match find(const Registry& reg,const std::wstring& wanted,const Doc& active1,const Doc& active2) {
    Match m;
    for (int i=0;i<reg.count;++i) {
        const auto root=reg.projects[i].root;
        if (root==reg.activeRoot) { m.add(wanted,root,active1,active2); continue; }
        Doc x,y;
        guardedDoc(root,x);
        guardedDoc(root,y);
        m.add(wanted,root,x,y);
    }
    return m;
}
static void emit(FILE* f,const Match& m) {
    fprintf(f,",\"switch_path_lookup_verified\":%s,\"switch_path_match_count\":%d,\"switch_path_root\":",
            jb(m.complete),m.count);
    hexOrNull(f,m.unique());
}
} // switch_path

static void read(FILE* f,const char* wire) {
    const auto pid=GetCurrentProcessId();
    tc::Request req{};
    std::wstring wanted;
    if (wire) {
        const std::string_view args(wire);
        const auto at=args.find(switch_path::key);
        if (at!=std::string_view::npos && !switch_path::parse(args,at,pid,wanted))
            return projectError(f,"switch_path_malformed");
    }
#if defined(HOST16_READ_CHAIN_TEST_CALL)
    const bool deepInfo=wire && proof221::requested(wire,pid);
    const bool switchInfo=deepInfo || (wire && activation_observe::requested(wire,pid));
    static proof221::Frame proofA,proofB;
#else
    const bool switchInfo=wire && activation_observe::requested(wire,pid);
#endif
    const bool scoped=wire && wanted.empty() && !switchInfo && !lc::expectedPid(wire,pid);
    // Explicit active-root inspection only. No switch, lifecycle command or
    // PID-only discovery is entitled to ask for the device tree.
    std::string_view query313=wire ? wire : "";
    constexpr std::string_view suffix313=":terms=1";
    const bool terms313=query313.size()>suffix313.size() &&
        query313.substr(query313.size()-suffix313.size())==suffix313;
    if (terms313) query313.remove_suffix(suffix313.size());
    if (!wire || (terms313 && !scoped) || (scoped && (!tc::parse(query313,tc::Action::Inspect,req) ||
                   req.pid!=pid || !req.root))) return projectError(f,"window_read_expected_pid_or_scoped_root_required");
    if (const char* why=hostCallRefusal()) return projectError(f,why);
    gateLogReset();
    static Registry a,b;
    if (!guardedRegistry(a)) {
        if(a.identityMismatch) latch("4_registry",a.error);
        return projectError(f,a.error?a.error:"registry_unavailable");
    }
    if (scoped && req.root!=a.activeRoot) return projectError(f,"window_active_project_changed");
    const auto epoch=state.scopeEpoch;
    const auto thread=threadEvidence();
    const char* busy=uiIdle();
    // Never turn a low-confidence manager busy byte into permission to touch a project.
    // A visible dialog never receives any input.
    static lc::Scan s,t;
    const bool first=snapshot(a,s);
    activation_observe::Slots switchA,switchB;
    if (switchInfo) switchA=activation_observe::observe(s,first);
#if defined(HOST16_READ_CHAIN_TEST_CALL)
    if (deepInfo) proof221::capture(proofA,a,s,first);
#endif
    const auto root=a.activeRoot;
    Doc d1,d2;
    static History h1,h2;
    static TransportMemory t1,t2;
    static CloseTerms terms; rc::resetInPlace(terms);
    bool dirtyKnown=false,transportKnown=false,docVerified=false;
    static CloseTerms details313;
    const CloseTerms* reported313=&terms;
    if (root) {
        guardedDoc(root,d1);
        // Preserve the memory-only Hub read. History/transport are only necessary on
        // an explicit close-target observation. No W-stage or probe level is raised.
        if (scoped && !busy) {
            const bool history=guardedHistory(h1,root) && !h1.busy;
            const bool transport=guardedTransportMemory(t1,root) && t1.playing.read && t1.recording.read;
            transportKnown=transport && guardedTransportMemory(t2,root) && t2.playing.read && t2.recording.read &&
                t1.main==t2.main && t1.playing.value==t2.playing.value && t1.recording.value==t2.recording.value;
            dirtyKnown=history && guardedHistory(h2,root) && !h2.busy && doc16::sameHistoryHeads(h1,h2) &&
                h1.modified>=0 && h1.modified==h2.modified && h1.token==h2.token &&
                h1.projectFlags==h2.projectFlags && h1.savedTop==h2.savedTop && h1.poolBit==h2.poolBit;
        }
        guardedDoc(root,d2);
        docVerified=doc16::samePath(d1,d2) && d1.dirty==d2.dirty;
        if(!docVerified || !d1.ok || d1.dirty>1) dirtyKnown=false;
        if(docVerified && scoped && !busy) guardedCloseTerms(d2,terms,false);
        // Same read-only active-project device predicate as the existing
        // explicit terms inspection. No watch(), no close or open permission.
        // Cheap terms, polling and positive evidence avoid the device walk.
        if (terms313 && dirtyKnown && !state.projectMoving && !opn::busy() &&
            h2.modified==0 && d2.dirty==0 && terms.flag==0 && terms.windows==0) {
            guardedCloseTerms(d2,details313,true);
            reported313=&details313;
        }
    }
    switch_path::Match match;
    if (!wanted.empty()) match=switch_path::find(a,wanted,d1,d2);
    const bool second=first && snapshot(a,t);
    const bool windows=second && lc::same(s,t);
    if (switchInfo) switchB=activation_observe::observe(t,windows);
#if defined(HOST16_READ_CHAIN_TEST_CALL)
    if (deepInfo) proof221::capture(proofB,a,t,windows);
#endif
    if (!guardedRegistry(b)) {
        if(b.identityMismatch) latch("4_registry",b.error);
        return projectError(f,b.error?b.error:"registry_unavailable");
    }
    if (!lc::sameRegistry(a,b) || epoch!=state.scopeEpoch) return projectError(f,"registry_changed_during_window_read");
    if (const char* refusal=hostCallRefusal()) return projectError(f,refusal);
    if (!busy) busy=uiIdle();
    fprintf(f,"\"ok\":true,\"expected_pid\":%lu,\"thread_id\":%lu,\"scope_epoch\":%llu,\"registry_verified\":true,"
              "\"visible_windows\":%u,\"disabled_windows\":%u,\"ui_idle\":%s,\"busy_reason\":",
              pid,thread.thread,static_cast<unsigned long long>(epoch),thread.visible,thread.disabledVisible,jb(!busy));
    if (busy) js(f,busy); else fputs("null",f);
    fprintf(f,",\"project_count\":%d,\"active_root\":",a.count); hexOrNull(f,root);
    fputs(",\"open_roots\":[",f);
    for(int i=0;i<a.count;++i) { if(i) fputc(',',f); hexOrNull(f,a.projects[i].root); }
    fputs("],\"active_node\":",f);
    uintptr_t node=0; for(int i=0;i<a.count;++i) if(a.projects[i].active) node=a.projects[i].node;
    hexOrNull(f,node);
    fprintf(f,",\"native_path_verified\":%s,\"path\":",jb(docVerified));
    if(docVerified && d2.ok) jw(f,d2.path.c_str()); else fputs("null",f);
    fputs(",\"path_state\":",f);
    js(f,!root?"no_active_project":!docVerified?"unverified":d2.ok?"saved":"unsaved");
    const int changed=dirtyKnown?modifiedState(h2,d2,*reported313):moreSet(terms)?1:-1;
    emitModified(f,changed,!root||changed==1?nullptr:dirtyKnown?unknownWhy(changed):"not_read_at_this_moment",d2,*reported313);
    fputs(",\"history_token\":",f);
    if(dirtyKnown) hexOrNull(f,h2.token); else fputs("null",f);
    fputs(",\"playing\":",f);
    if (transportKnown) fputs(jb(t2.playing.value),f); else fputs("null",f);
    fputs(",\"recording\":",f);
    if (transportKnown) fputs(jb(t2.recording.value),f); else fputs("null",f);
    if (scoped && dirtyKnown && docVerified && a.count > 0) {
        fputs(",\"open_origin\":", f);
        hexOrNull(f, openOrigin(a,d2,h2,terms));
    }
    reportWindows(f,first?t:s,windows);
    if (!wanted.empty()) switch_path::emit(f,match);
    if (switchInfo) activation_observe::emit(f,switchA,switchB,a,b,t,windows);
#if defined(HOST16_READ_CHAIN_TEST_CALL)
    if (deepInfo) proof221::emit(f,proofA,proofB,windows,a,b);
#endif
    fputs(",\"hwnd_binding_verified\":false,\"memory_only\":true,\"host_calls_this_request\":0,"
          "\"read_only\":true,\"host_writes\":0,\"project_touched\":false}",f);
}
} // life16
