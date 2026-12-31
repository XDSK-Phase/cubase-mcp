// P221-3. Trial only. A private FMessage has no recipient here.
// Reuse the PM2 caller-owned FMessage lifetime, including the complete destructor.
// The underlying string destructor must not be called separately.
namespace activationMsg221 {
namespace stamp=wr::pr::life16::proof221;
namespace profile=host16_insert_move;
constexpr host16_lifecycle::Type messageType{0x48254c8,".?AVFMessage@Steinberg@@",0};
static_assert(profile::kMoveObserved && profile::kMessageBytes==0x40 && profile::kMessageView==24 &&
              profile::kSet.vtableRva==0x4825630 && profile::kSet.thisOffset==24 &&
              profile::kFixed[profile::Ctor].rva==0x3a8b230 &&
              profile::kFixed[profile::Dtor].rva==0x3a8b490,"R20-I/F message profiles changed");
static bool requested(std::string_view args,uint32_t pid) {
    constexpr std::string_view tail=":message_check=1";
    return args.size()>tail.size() && args.substr(args.size()-tail.size())==tail &&
           host16_lifecycle::expectedPid(args.substr(0,args.size()-tail.size()),pid);
}
struct Proof {
    bool entered=false,built=false,views[3]={},blank=false,inspected=false,retired=false;
    unsigned started=0,returned=0;
    stamp::Pair refs;
    const char* why=nullptr;
    void start() { ++started; ++state.hostCalls; }
};
// Storage belongs to this module. If a call faults or the type cannot be verified,
// preserve its bytes, never re-use them and never try a second destructor.
struct Storage {
    alignas(16) unsigned char bytes[profile::kMessageBytes]={};
    bool held=false;
};
static bool fixed(profile::Fixed operation) {
    const auto& row=profile::kFixed[operation];
    ++gateLog.checked;
    const auto result=wr::pr::fixedCheck(&row,"missing_message_profile");
    if (!result.ok && !gateLog.id) { gateLog.id=row.id; gateLog.why=result.why; gateLog.object=0; }
    return result.ok;
}
static bool view(uintptr_t p,uint32_t offset,uintptr_t table) {
    uintptr_t actual=0;
    if (!rdv(p+offset,actual) || actual!=state.base+table ||
        rc::imageClass(state.report.image,actual)!=rc::AddressClass::ImageReadOnly) return false;
    const auto ident=rc::rttiOfVtable(state.report.image,actual,Reader{});
    return ident.ok && ident.thisOffset==offset && !strcmp(ident.name,messageType.name);
}
static Storage& privateSlot() {
    static Storage slot;
    return slot;
}
static void construct(Storage& slot,Proof& e) {
    if (slot.held) { e.why="prior_message_lifetime_unresolved"; return; }
    if (!fixed(profile::Ctor) || !fixed(profile::Dtor)) { e.why="message_profile_not_verified"; return; }
    memset(slot.bytes,0,sizeof(slot.bytes));
    e.entered=slot.held=true;
    e.start();
    reinterpret_cast<void*(*)(void*,const char*)>(callAddress(state.base+profile::kFixed[profile::Ctor].rva))(
        slot.bytes,"ActivateProject");
    ++e.returned; e.built=true;
}
static void inspectStorage(const Storage& slot,Proof& e) {
    if (!slot.held || !e.entered || !e.built || e.retired) { e.why="message_storage_not_owned";return; }
    const auto p=reinterpret_cast<uintptr_t>(slot.bytes);
    e.views[0]=view(p,0,messageType.rva);
    e.views[1]=view(p,16,0x4825598);
    e.views[2]=view(p,profile::kMessageView,profile::kSet.vtableRva);
    e.inspected=true;
    if (!(e.views[0] && e.views[1] && e.views[2])) { e.why="private_message_view_mismatch"; return; }
    e.refs=stamp::observePair(p,messageType,Reader{});
    uintptr_t attrs=0;
    e.blank=rdv(p+0x38,attrs) && attrs==0;
    if (!e.refs.matched() || !e.refs.counted || e.refs.count!=1) {
        e.why="private_message_single_reference_unverified"; return;
    }
    if (!e.blank) { e.why="private_message_unexpected_attributes"; return; }
}
static void retire(Storage& slot,Proof& e) {
    if (e.why || !slot.held || !e.built || e.retired || !e.inspected || !e.blank ||
        !(e.views[0] && e.views[1] && e.views[2]) || !e.refs.matched() ||
        !e.refs.counted || e.refs.count!=1) { if (!e.why) e.why="message_retire_unproven";return; }
    if (!fixed(profile::Dtor)) { e.why="private_message_destructor_identity_changed"; return; }
    e.start();
    reinterpret_cast<void(*)(void*)>(callAddress(state.base+profile::kFixed[profile::Dtor].rva))(slot.bytes);
    ++e.returned; e.retired=true; slot.held=false;
}
static void observe(Storage& slot,Proof& e) {
    construct(slot,e);
    if (!e.why) inspectStorage(slot,e);
    if (!e.why) retire(slot,e);
}
static void inspect(FILE* f) {
    auto refuse=[&](const char* why) {
        fputs("\"ok\":false,\"read_only\":true,\"message_check\":true,\"activation_called\":false,"
              "\"host_calls_this_request\":0,\"project_touched\":false,\"writes_performed\":0,"
              "\"authorizes_write\":false,\"error\":",f);
        js(f,why); fputc('}',f);
    };
    if (state.probeLevel<rc::kProbeBroker) return refuse("private_message_check_requires_broker_probe");
    if (const char* why=hostCallRefusal()) return refuse(why);
    if (const char* busy=hostBusyReason()) { state.lastBusy=busy; ++state.busyDeferrals; return emitBusy(f); }
    auto& slot=privateSlot();
    if (slot.held) return refuse("prior_message_lifetime_unresolved");
    static Registry before,after;
    if (!guardedRegistry(before)) return refuse(before.error?before.error:"registry_unavailable");
    const auto epoch=state.scopeEpoch;
    gateLogReset();
    Proof e;
    auto body=[&] { observe(slot,e); };
    const bool safe=H16_GUARD(body,"host16_private_activation_message");
    if (!safe) {
        e.why="private_message_guarded_fault";
        if (e.started!=e.returned) { state.hostFault=true; latch("5_broker",e.why); }
    }
    if (slot.held) keptObject("5_broker",e.why?e.why:"private_message_retained");
    const bool stable=safe && guardedRegistry(after) && state.scopeEpoch==epoch &&
                      host16_lifecycle::sameRegistry(before,after);
    if (!stable && !e.why) e.why="registry_changed_during_private_message";
    if (safe && e.retired) noteActivity();
    const bool ok=stable && !e.why && e.retired && e.started==2 && e.returned==2;
    fprintf(f,"\"ok\":%s,\"message_check\":true,\"read_only\":true,\"memory_only\":false,"
              "\"activation_called\":false,\"message_sent\":false,\"authorizes_write\":false,"
              "\"project_touched\":false,\"writes_performed\":0,\"references_acquired\":false,"
              "\"host_calls_this_request\":%u,\"host_calls_returned\":%u,\"registry_stable\":%s,"
              "\"message_constructed\":%s,\"message_destroyed\":%s,\"storage_retained\":%s,"
              "\"message_views\":[%s,%s,%s],\"attributes_empty\":%s,\"reference_pair_verified\":%s,"
              "\"observed_message_count\":",
              jb(ok),e.started,e.returned,jb(stable),jb(e.built),jb(e.retired),jb(slot.held),
              e.inspected?jb(e.views[0]):"null",e.inspected?jb(e.views[1]):"null",e.inspected?jb(e.views[2]):"null",
              e.refs.matched()?jb(e.blank):"null",e.inspected?jb(e.refs.matched()):"null");
    if (e.refs.counted) fprintf(f,"%d",int(e.refs.count)); else fputs("null",f);
    fputs(",\"add_error\":",f); stamp::emitWhy(f,e.refs.add);
    fputs(",\"release_error\":",f); stamp::emitWhy(f,e.refs.drop);
    fputs(",\"error\":",f); stamp::emitWhy(f,e.why); fputc('}',f);
}
} // activationMsg221
