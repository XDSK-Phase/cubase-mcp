// P218. Included in host16_read_chain, trial only. Optional ProjectContext
// cross-check. No message, activation, retention of user edits or focus change.
namespace activation218 {
namespace lc218=host16_lifecycle;
static bool requested(std::string_view args,uint32_t pid) {
    constexpr std::string_view tail=":cross_check=1";
    return args.size()>tail.size() && args.substr(args.size()-tail.size())==tail &&
        lc218::expectedPid(args.substr(0,args.size()-tail.size()),pid);
}
// Same interface id used by the 15 ProjectContext lookup (expanded_operations.inc).
static constexpr unsigned char contextId[16]={
    0x13,0x28,0x7c,0x3d,0xbf,0x8a,0xae,0x4a,0xa2,0x3a,0x11,0xbf,0x37,0x21,0x4c,0x36
};
// R20-I rows a.context.creator and a.mgr.currentRoot. Creator identity only:
// it belongs to the host registry, and is never dispatched by this reader.
constexpr host16::fixed::FixedTarget creator{
    "a.context.creator",0x279d950,"10:d6f4c6fa5923fdacccb640020b16a700687be3f45478a97c4b87ea2ef9afa007",50,0x928e440a126945aeull,
    0x3229760,1000,1,1,1,1,true,host16::fixed::Evidence::StaticMatch15,nullptr,true,nullptr,0};
static_assert(host16::fixed::meetsBar(creator),"R20-I context creator profile");
constexpr calls::CallTarget current{
    "a.mgr.currentRoot",calls::Role::Call,".?AVMProject@Steinberg@@",16,0x447d448,5,0x279dc30,
    "10:9557263e950daebbddf4635cd86a832dcb1b5de1a6ecc84eb863f6e95724fdb1",0x279dc30,24,0xfd8b90ce3388cf1cull,
    host16::Confidence::High,true,nullptr,0x3228ff0,"r20_I_project_slot5"};
// The existing service.release profile is HIGH, marked not_called_by_this_build
// in the passive chain. This opt-in trial specifically owns one lookup reference.
// Keep the original table unchanged. Same typed release @16 as that row.
constexpr calls::CallTarget drop{
    "a.context.release",calls::Role::Call,".?AVMProject@Steinberg@@",16,0x447d448,2,0x15c31c8,
    "09:24b4a5c68846bfa4f0e283ad960f888cfea595812a5d63ee25ade548b282633c",0x3b89d20,65,0x7f46e2ffe1fec733ull,
    host16::Confidence::High,true,nullptr,0x39c19c0,"service.release"};
static_assert(a16::serviceVT.rva16==current.vtableRva && a16::serviceOffset.value16==current.thisOffset &&
              a16::currentRootGetter.rva16==current.targetRva && a16::objectRoot.value16==0x98 &&
              a16::activeObject.value16==0xf8 && a16::busyFlag.value16==0x70 && a16::blockedFlag.value16==0x71,
              "P218 activation profile differs");
struct Evidence {
    bool tried=false,obtained=false,matched=false,gotRoot=false,released=false;
    int32_t lookupResult=-1;
    unsigned started=0,returned=0;
    uintptr_t root=0;
    const char* why=nullptr;
    void start() { ++started; ++state.hostCalls; }
};
static bool validSlot(uintptr_t object,const calls::CallTarget& row) {
    if (!object || !objectAddressOk(object)) return false;
    ++gateLog.checked;
    const auto g=cg::check(state.report.image,state.base,object,&row,true,Reader{});
    if (!g.ok && !gateLog.id) {
        gateLog.id=row.id; gateLog.why=g.why; gateLog.object=object;
    }
    return g.ok;
}
static void projectContext(const Registry& g,Evidence& e) {
    const uintptr_t broker=state.base+calls::facts::kStaticContextRva+wr::wf::kBrokerInContext;
    const uintptr_t fn=wr::wtarget(broker,"w.broker.lookup");
    if (!fn || !wr::wbody("w.registry.lookup").ok) { e.why="project_broker_lookup_unverified"; return; }
    const auto known=host16::fixed::check(state.base,&creator,[](uintptr_t at){
        return rc::imageClass(state.report.image,at)==rc::AddressClass::ImageCode;
    },Reader{});
    if (!known.ok) { e.why="project_context_creator_unverified"; return; }
    // Prove the service and its release target even before taking the reference.
    if (!validSlot(g.service,drop) || !validSlot(g.service,current)) {
        e.why="project_context_service_slots_unverified"; return;
    }
    void* answer=nullptr;
    e.tried=true;
    e.start();
    e.lookupResult=reinterpret_cast<wr::LookupFn>(callAddress(fn))(
        reinterpret_cast<void*>(broker),contextId,&answer);
    ++e.returned;
    const uintptr_t service=reinterpret_cast<uintptr_t>(answer);
    if (!service) { e.why="project_context_lookup_failed"; return; }
    e.obtained=true;
    e.matched=service==g.service;
    // After any host callback, refresh the class and the slot on the actual
    // reference. Never use a foreign object as the manager. A valid reference
    // on another manager still belongs to this call and must be dropped.
    // 15 expanded_operations.inc:9. A non-null answer must be retired even
    // on failure. No unsuccessful lookup may reach the borrowed Current getter.
    if (e.lookupResult!=0) e.why="project_context_lookup_failed_with_reference";
    else if (!e.matched) e.why="project_context_service_changed";
    else if (!validSlot(service,drop) || !validSlot(service,current)) e.why="project_context_service_changed_during_lookup";
    else {
        using CurrentFn=void*(*)(void*);
        e.start();
        e.root=reinterpret_cast<uintptr_t>(
            reinterpret_cast<CurrentFn>(callAddress(state.base+current.targetRva))(answer));
        ++e.returned;
        e.gotRoot=true;  // A null root is meaningful if the registry agrees.
    }
    if (!validSlot(service,drop)) { e.why="project_context_release_identity_unverified"; return; }
    e.start();
    reinterpret_cast<wr::ReleaseFn>(callAddress(state.base+drop.targetRva))(answer);
    ++e.returned;
    e.released=true;
}
static void inspect(FILE* f) {
    auto refuse=[&](const char* why) {
        fputs("\"ok\":false,\"read_only\":true,\"activation_called\":false,\"executed\":false,"
              "\"host_calls_this_request\":0,\"writes_performed\":0,\"project_touched\":false,\"error\":",f);
        js(f,why); fputc('}',f);
    };
    if (state.probeLevel<rc::kProbeBroker) return refuse("project_context_cross_check_requires_broker_probe");
    if (const char* reason=hostCallRefusal()) return refuse(reason);
    if (const char* busy=hostBusyReason()) { state.lastBusy=busy; ++state.busyDeferrals; return emitBusy(f); }
    static Registry a,b;
    if (!guardedRegistry(a)) return refuse(a.error?a.error:"registry_unavailable");
    const auto epoch=state.scopeEpoch;
    Evidence e;
    gateLogReset();
    auto body=[&] {projectContext(a,e);};
    const bool safe=H16_GUARD(body,"host16_project_context_cross_check");
    if (!safe) {
        e.why="project_context_guarded_fault";
        if (e.started!=e.returned) { state.hostFault=true; latch("5_broker",e.why); }
    }
    if (e.obtained && !e.released) keptObject("5_broker",e.why?e.why:"project_context_reference_kept");
    const bool stable=safe && guardedRegistry(b) && state.scopeEpoch==epoch && lc218::sameRegistry(a,b);
    const bool have=stable && !e.why && e.gotRoot && e.matched && e.released && e.started==e.returned;
    const bool agree=have && a.activeRoot==e.root;
    if (!e.why && !stable) e.why="project_registry_changed_during_context_cross_check";
    if (!e.why && !agree) e.why="broker_current_root_disagrees_with_activation_registry";
    if (safe && e.released) state.lastUseMs=nowMs();
    const bool flags=stable && a.lowRead && b.lowRead && a.busy==b.busy && a.blocked==b.blocked;
    fprintf(f,"\"ok\":%s,\"read_only\":true,\"activation_called\":false,\"history_command_submitted\":false,"
              "\"writes_performed\":0,\"project_touched\":false,\"authorizes_write\":false,"
              "\"operation\":\"inspect_native_project_activation\",\"source\":\"project_registry_memory\","
              "\"manager_available\":true,\"manager_busy\":null,\"manager_blocked\":null,"
              "\"manager_flags_unconfirmed_on_build\":true,\"window_focus_is_not_activation\":true,"
              "\"project_context_cross_check\":true,\"probe_level\":%u,"
              "\"host_calls_this_request\":%u,\"host_calls_returned\":%u,"
              "\"registry_stable\":%s,\"broker_matches_active_root\":%s,\"manager_busy_observation\":%s,"
              "\"manager_blocked_observation\":%s,\"manager\":",
              jb(agree),state.probeLevel,e.started,e.returned,jb(stable),have?jb(agree):"null",
              flags && a.busy<=1?jb(a.busy!=0):"null",flags && a.blocked<=1?jb(a.blocked!=0):"null");
    jaddr(f,a.manager); fputs(",\"service\":",f); jaddr(f,a.service);
    fputs(",\"active_project_object\":",f); jaddr(f,a.activeObject);
    fputs(",\"active_project_root\":",f); jaddr(f,a.activeRoot);
    fputs(",\"broker_project_root\":",f);
    if (e.gotRoot) jaddr(f,e.root); else fputs("null",f);
    fputs(",\"error\":",f); js(f,e.why);
    fprintf(f,",\"broker_cross_check\":{\"lookup_called\":%s,\"lookup_result\":%d,"
              "\"lookup_failed_with_reference\":%s,\"reference_kept\":%s,"
              "\"reference_obtained\":%s,\"service_matches_registry\":%s,"
              "\"current_returned\":%s,\"released\":%s},\"open_projects\":[",
              jb(e.tried),e.lookupResult,jb(e.obtained && e.lookupResult!=0),jb(e.obtained && !e.released),
              jb(e.obtained),e.obtained?jb(e.matched):"null",jb(e.gotRoot),jb(e.released));
    for (int i=0;i<a.count;++i) {
        if (i) fputc(',',f);
        fputs("{\"project_object_token\":",f); jaddr(f,a.projects[i].object);
        fputs(",\"project_root_token\":",f); jaddr(f,a.projects[i].root);
        fprintf(f,",\"active\":%s}",jb(a.projects[i].active));
    }
    fputs("]}",f);
}
} // activation218
