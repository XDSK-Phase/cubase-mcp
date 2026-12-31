// P6. Included from host16_tracks_write.inc, inside wr.
// No generic dispatch. Both switches are intentionally false until independent review.
// Neither a higher write level nor a request argument can arm these two independent routes.
namespace mgmt {
namespace tm6 = host16_track_management;
namespace fix = host16::fixed;
using tm6::kFolderProfile;
using tm6::kColorProfile;
static bool enabled(tm6::Action a) {
    return a == tm6::Action::Folder ? kFolderProfile : kColorProfile;
}
static const fix::FixedTarget* reviewed(tm6::Action a) {
    const unsigned index = static_cast<unsigned>(a);
    if (index >= sizeof(tm6::kSignatures)/sizeof(tm6::kSignatures[0])) return nullptr;
    const tm6::Signature& s = tm6::kSignatures[index];
    const fix::FixedTarget* t = fix::find(fix::kRows,s.id);
    if (!t || !t->callable || t->blocker || !fix::meetsBar(*t) || !t->closureFunctions ||
        t->evidence != fix::Evidence::StaticMatch15 || t->redReach16 || t->redReach15 ||
        t->rva != s.target || t->rva15 != s.from15 || t->rung != s.rung || !t->prologueHex ||
        t->bodyLength != s.n || t->bodyFnv != s.digest || strcmp(t->prologueHex,s.pin)) return nullptr;
    return t;
}
static const char* check(tm6::Action a, uintptr_t& address) {
    address=0;
    const auto* t=reviewed(a);
    if (!t) return "reviewed_track_fixed_row_missing_or_changed";
    const auto r=fix::check(state.base,t,[](uintptr_t p) {
        return rc::imageClass(state.report.image,p) == rc::AddressClass::ImageCode;
    }, Reader{});
    if (!r.ok) return r.why ? r.why : "track_fixed_runtime_gate_failed";
    address=state.base+t->rva;
    return nullptr;
}
static void fault(const char* why) {
    state.hostFault=true; latch("track_management",why); wdrop(why);
}
static const char* onCall(tm6::Action a, uintptr_t& address) {
    if (!enabled(a)) return "track_action_not_independently_enabled";
    if (!granted(a == tm6::Action::Folder ? tm6::kViewRung : tm6::kColorRung)) return "track_action_grant_lost";
    if (const char* why=hostCallRefusal()) return why;
    if (const char* why=check(a,address)) { fault(why); return why; }
    return nullptr;
}
struct Bound {
    uintptr_t root;
    unsigned rung;
    unsigned long long epoch;
    uint64_t originalToken;
    TransportMemory transport;
    History h0,h1;
    unsigned calls;
    const char* begin(tm6::ScopeRoot id, unsigned required) {
        if (!requestIdNow || id.pid != GetCurrentProcessId()) return "explicit_current_pid_root_and_request_required";
        if (const char* why=hostCallRefusal()) return why;
        if (!granted(required)) return "track_action_grant_lost";
        root=id.root; rung=required; epoch=ws.scopeEpoch; calls=0;
        if (!freshProject(root,epoch)) return "active_project_changed_before_track_operation";
        if (!guardedTransportMemory(transport,root)) return "transport_memory_unavailable";
        if (!guardedHistory(h0,root)) {
            if (h0.mismatch) latch("w1_history",h0.error);
            return h0.error ? h0.error : "track_history_scope_unverified";
        }
        if (const char* why=userBusy(&transport,&h0)) return why;
        if (rung == tm6::kViewRung) {
            auto pins=[] { tr::stackPins=tr::stackPinsOk(); };
            if (!H16_GUARD(pins,"p6_folder_interface_pins")) return "folder_members_unavailable";
        }
        if (!readTree(pNow,root)) return pNow.error;
        originalToken=pNow.token;
        return scope();
    }
    const char* scope() {
        wcheck();
        if (epoch != ws.scopeEpoch || !freshProject(root,epoch)) return "active_project_changed_during_track_operation";
        if (const char* why=hostCallRefusal()) return why;
        if (!beforeEditSubmit(rung,transport,h0,h1)) return "track_operation_scope_history_or_transport_changed";
        if (h0.history != h1.history || h0.modified != h1.modified) return "track_operation_history_or_modified_changed";
        return nullptr;
    }
    // Check this object's primary, generic, parent chain, owner list and selection before touching
    // a method. A changed parent or detached row cannot be followed by another method call.
    bool attached(unsigned i) const {
        if (i == 0 || i >= tr::S().count || i >= tr::kMaxNodes) return false;
        unsigned depth=0;
        while (i) {
            if (++depth > tr::kMaxDepth+1) return false;
            const tr::TNode& n=tr::nodeAt(tr::S(),i);
            if (n.kind!=tr::Kind::Track || n.parent<0 || tr::parentIndex(n)>=i) return false;
            const tr::TNode& p=tr::nodeAt(tr::S(),tr::parentIndex(n));
            uintptr_t vt=0,list=0,owner=0; uint32_t flags=0;
            if (!rdv(n.obj,vt) || tr::trackClassOf(n.obj,vt)!=n.cls ||
                !rdv(n.obj+ttp::kFlags,flags) || flags!=n.flags ||
                !rdv(p.obj+ttp::kContainer,list) || !mr::heapObject(list) ||
                !tr::vtIs(list,0,ttp::kTrackListVt,ttp::kTrackListClass,0) ||
                !rdv(n.obj+ttp::kOwner,owner) || owner!=list) return false;
            i=tr::parentIndex(n);
        }
        return !tr::identityMismatch && tr::nodeAt(tr::S(),0).obj==root-cg::kRootInPrimary;
    }
    const char* finish() {
        if (const char* why=scope()) return why;
        if (!readTree(pNow,root)) return pNow.error;
        if (pNow.token!=originalToken) return "track_tree_or_selection_changed_during_track_operation";
        return scope();
    }
};
struct Color {
    int index;
    bool available, custom, overridePresent;
    uint32_t rgbKey,overrideKey;
    bool same(const Color& b) const {
        return available==b.available && index==b.index && custom==b.custom && overridePresent==b.overridePresent &&
            rgbKey==b.rgbKey && overrideKey==b.overrideKey;
    }
};
static Bound& colorWorkspace() { static Bound value; return value; }
static const char* readColor(unsigned i,Color& out) {
    // The 15 contract reads the formal track, not the inherited/rendered colour.
    using Getter=bool(*)(void*,int*);
    using Find=int(*)(void*,uint32_t);
    const uintptr_t obj=tr::nodeAt(tr::S(),i).obj;
    if (!rdv(state.base+tm6::kRGB,out.rgbKey) || !rdv(state.base+tm6::kOverride,out.overrideKey) ||
        !out.rgbKey || !out.overrideKey || out.rgbKey==out.overrideKey) return "track_color_property_keys_unavailable";
    auto method=[&](tm6::Action a,uintptr_t& fn)->const char* {
        if (const char* why=colorWorkspace().scope()) return why;
        if (!colorWorkspace().attached(i)) return "track_color_event_identity_changed";
        return onCall(a,fn);
    };
    uintptr_t fn=0;
    if (const char* why=method(tm6::Action::Index,fn)) return why;
    out.index=-1;
    ++colorWorkspace().calls; wcall();
    out.available=reinterpret_cast<Getter>(fn)(reinterpret_cast<void*>(obj),&out.index);
    if (!out.available) out.index=-1;
    if (const char* why=method(tm6::Action::Find,fn)) return why;
    ++colorWorkspace().calls; wcall();
    out.custom=reinterpret_cast<Find>(fn)(reinterpret_cast<void*>(obj+tm6::kAttrs),out.rgbKey)>=0;
    if (const char* why=method(tm6::Action::Find,fn)) return why;
    ++colorWorkspace().calls; wcall();
    out.overridePresent=reinterpret_cast<Find>(fn)(reinterpret_cast<void*>(obj+tm6::kAttrs),out.overrideKey)>=0;
    return nullptr;
}
static void color(FILE* f,const char* op) {
    if (!kColorProfile) return refuse15(f,tm6::kColorBlock,
        "compare explicit index, custom and override presence on a sandbox");
    tm6::ScopeRoot id{}; uintptr_t target=0;
    if (!tm6::single(argsOf(op),id,target) || id.pid!=GetCurrentProcessId() || target<=ttp::kGeneric)
        return refuse15(f,"explicit_pid_root_track_required");
    if (!needLevel(f,tm6::kColorRung)) return;
    colorWorkspace().calls=0;
    tr::identityMismatch=false; tr::identityWhy=nullptr;
    Color a{},b{}; const char* why=nullptr;
    auto work=[&] {
        if ((why=colorWorkspace().begin(id,tm6::kColorRung))!=nullptr) return;
        const int n=findNode(pNow,target-ttp::kGeneric);
        if (n<1 || tr::nodeAt(tr::S(),static_cast<unsigned>(n)).kind!=tr::Kind::Track) {
            why="track_color_track_ref_not_found_or_tree_incomplete"; return;
        }
        const unsigned i=static_cast<unsigned>(n);
        if ((why=readColor(i,a))!=nullptr || (why=readColor(i,b))!=nullptr || (why=colorWorkspace().finish())!=nullptr) return;
        if (!a.same(b)) why="track_color_changed_during_read";
    };
    if (!H16_GUARD(work,"p6_track_color_inspect")) { why="native_color_inspection_interrupted"; fault(why); }
    if (tr::identityMismatch) { fault("track_color_identity_mismatch"); if (!why) why="track_color_identity_mismatch"; }
    if (colorWorkspace().calls) wuse();
    fprintf(f,"\"ok\":%s,\"read_only\":true,\"track_ref\":\"%llx\",\"two_reads_stable\":%s,"
              "\"native_mutation_calls\":0,\"host_calls_this_request\":%u,\"index_available\":%s,\"palette_index\":",
        jb(!why),static_cast<unsigned long long>(target),jb(!why),colorWorkspace().calls,jb(!why && b.available));
    if (why) fputs("null",f); else fprintf(f,"%d",b.index);
    fprintf(f,",\"custom_color_property_present\":%s,\"color_override_property_present\":%s,"
              "\"scope\":\"formal_target_native_color_index_not_rendered_RGB_or_inherited_effective_color\",\"error\":",
        why?"null":jb(b.custom),why?"null":jb(b.overridePresent));
    js(f,why); fputc('}',f);
}
#include "host16_track_configuration_read.inc"
} // namespace mgmt
static bool managementOwns(const char* op,size_t n) {
    return (n==sizeof("inspect_track_creation_configurations")-1 && !memcmp(op,"inspect_track_creation_configurations",n)) ||
           (n==sizeof("inspect_project_track_color")-1 && !memcmp(op,"inspect_project_track_color",n));
}
static bool managementDispatch(FILE* f,const char* op,size_t n) {
    if (!managementOwns(op,n)) return false;
    if (n==sizeof("inspect_track_creation_configurations")-1) mgmt::config(f,op);
    else mgmt::color(f,op);
    return true;
}
static void managementFeatures(FILE* f) {
    fprintf(f,",\"track_features\":{\"selection_read\":true,\"creation_configurations\":true,\"folder_expansion_read\":true,"
              "\"folder_visibility\":%s,\"track_color_read\":%s,\"track_color_set\":%s,"
              "\"selection_write\":%s,\"preview_project_track_selection\":%s,"
              "\"folder_view_write_level\":%u,\"color_read_level\":%u,\"host_verified_on_build\":false}",
        jb(host16_track_lifecycle::viewOpen()),jb(mgmt::kColorProfile),jb(host16_track_lifecycle::colorWriteOpen()),jb(host16_track_lifecycle::selectOpen()),jb(host16_track_lifecycle::selectOpen()),
        host16_track_management::kViewRung,host16_track_management::kColorRung);
}
static void managementReport(FILE* f,bool* stageOk) {
    namespace t=host16_track_management;
    fputs(",\"track_management_targets\":[",f);
    for (unsigned i=0;i<sizeof(t::kSignatures)/sizeof(t::kSignatures[0]);++i) {
        const auto action=static_cast<t::Action>(i);
        const auto& row=t::kSignatures[i];
        const bool enabled=mgmt::enabled(action);
        const char* why=nullptr; uintptr_t address=0;
        auto check=[&] { why=mgmt::check(action,address); };
        if (!H16_GUARD(check,"p6_track_management_profile_report")) why="track_fixed_report_guard_failed";
        if (enabled && why) stageOk[row.rung]=false;
        fprintf(f,"%s{\"id\":\"%s\",\"rung\":%u,\"enabled\":%s,\"matches\":%s,\"why\":",i?",":"",row.id,row.rung,jb(enabled),jb(!why));
        js(f,why); fputc('}',f);
    }
    fputc(']',f);
}
