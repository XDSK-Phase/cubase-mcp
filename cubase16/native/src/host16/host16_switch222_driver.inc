// Trial. R20-I, twin221a two-pair + private-message221.
// The high-confidence route is a private ActivateProject message to the
// exact project controller. This lane has no callable manager activation entry.
namespace switch222 {
namespace context=activation218;
namespace message=activationMsg221;

// P221's passive verifier remains passive. This separate, local operation
// is the only consumer of the full 8189-byte digest for a host call.
constexpr calls::CallTarget activateMessage {
    "a.ctrl.notify[ActivateProject]",calls::Role::Call,probe::notifyEntry.rttiClass,0,
    0x42ddfd8,22,0x1d1e0c0,probe::notifyEntry.pinHex,0x1d1e0c0,8189,0x8eec09b66d3c327bull,
    host16::Confidence::High,true,nullptr,0x28e9cd0,"R20-I/twin221a"
};
static_assert(activateMessage.vtableRva==probe::notifyEntry.vtableRva &&
              activateMessage.slot==probe::notifyEntry.slot &&
              activateMessage.targetRva==probe::notifyEntry.targetRva &&
              activateMessage.bodyRva==probe::notifyEntry.bodyRva &&
              activateMessage.bodyLength==probe::notifyEntry.bodyLength &&
              activateMessage.bodyFnv==probe::notifyEntry.bodyFnv &&
              activateMessage.thisOffset==probe::notifyEntry.thisOffset &&
              activateMessage.confidence==probe::notifyEntry.confidence &&
              activateMessage.role==calls::Role::Call && activateMessage.callable &&
              !probe::notifyEntry.callable && cg::kMaxBody==2048,"P222 only the reviewed message profile");

constexpr calls::CallTarget referenceEntry(calls::CallTarget t,lc::Type type,const char* id) {
    // The same FObject @0 pair already called by the 16 document lane. All
    // three receiver classes and both thunks were observed in both windows.
    t.id=id; t.rttiClass=type.name; t.thisOffset=type.adjustment; t.vtableRva=type.rva;
    return t;
}
struct RefPair { calls::CallTarget add,drop; };
constexpr RefPair managerPair {
    referenceEntry(probe::addSource,probe::managerType,"a.manager.add"),
    referenceEntry(probe::dropSource,probe::managerType,"a.manager.drop")
};
constexpr RefPair rootPair {
    referenceEntry(probe::addSource,lc::rootType,"a.root_primary.add"),
    referenceEntry(probe::dropSource,lc::rootType,"a.root_primary.drop")
};
constexpr RefPair unitPair {
    referenceEntry(probe::addSource,lc::controllerType,"a.unit.add"),
    referenceEntry(probe::dropSource,lc::controllerType,"a.unit.drop")
};
static_assert(probe::addSource.callable && probe::dropSource.callable &&
              probe::addSource.role==calls::Role::Call && probe::dropSource.role==calls::Role::Call &&
              probe::addSource.confidence==host16::Confidence::High &&
              probe::dropSource.confidence==host16::Confidence::High &&
              !probe::managerType.adjustment && !lc::rootType.adjustment && !lc::controllerType.adjustment,
              "P222 uses typed FObject primaries only");

static const RefPair* spec(Family family) {
    switch (family) {
        case Family::Manager: return &managerPair;
        case Family::Primary: return &rootPair;
        case Family::Unit: return &unitPair;
    }
    return nullptr;
}
static bool gateOK(const cg::GateResult& proof,const calls::CallTarget& entry,uintptr_t object) {
    ++gateLog.checked;
    if (!proof.ok && !gateLog.id) { gateLog.id=entry.id; gateLog.why=proof.why; gateLog.object=object; }
    return proof.ok && proof.classOk && proof.vtableOk && proof.slotOk && proof.pinOk && proof.bodyOk &&
        proof.barOk && proof.seen.object==object && proof.seen.vtable==state.base+entry.vtableRva &&
        proof.seen.target==state.base+entry.targetRva && entry.confidence==host16::Confidence::High &&
        entry.callable && entry.role==calls::Role::Call;
}
struct Reference {
    uintptr_t add=0,drop=0;
    int32_t count=0;
};
static bool reference(const Pin& p,Reference& out) {
    const auto* pair=spec(p.family);
    uintptr_t vt=0;
    if (!pair || !p.object || !objectAddressOk(p.object) || !rdv(p.object,vt) ||
        vt!=state.base+pair->add.vtableRva) return false;
    const auto add=cg::check(state.report.image,state.base,p.object,&pair->add,true,Reader{});
    if (!gateOK(add,pair->add,p.object)) return false;
    const auto drop=cg::check(state.report.image,state.base,p.object,&pair->drop,true,Reader{});
    if (!gateOK(drop,pair->drop,p.object)) return false;
    if (!rdv(p.object+probe::countOffset,out.count) || out.count<=0) return false;
    out.add=add.seen.target;out.drop=drop.seen.target;
    return true;
}

struct Native {
    Trace& s;
    message::Storage& storage;
    message::Proof msg{};
    uintptr_t recipient=0,notification=0;
    uint32_t pid() const { return GetCurrentProcessId(); }
    uint64_t epoch() const { return state.scopeEpoch; }
    const char* permission() const {
        if (const auto why=hostCallRefusal()) return why;
        // No stale tick signature taken before the switch. All project
        // witnesses belong to this request, including before and after release.
        if (const auto why=hostUiBusyReason()) return why;
        if (storage.held && !msg.entered) return "prior_message_lifetime_unresolved";
        return nullptr;
    }
    bool registry(Registry& g) {return guardedRegistry(g);}
    void collect(Inventory& out,const Registry& g) {inventory(out,g);}
    bool owner(Inventory& receipts,const Registry& g,uintptr_t target) {
        return historyWitness(receipts,g,target,s.hasMessage && !s.issued);
    }
    void failedCallback(const char* why) {
        s.why(why); s.uncertain=true;
        state.hostFault=true; latch("5_broker",why);
    }
    bool broker(const Registry& g,uintptr_t& root) {
        context::Evidence e;
        auto body=[&] {context::projectContext(g,e);};
        const bool safe=H16_GUARD(body,"activation222_project_context");
        if (e.tried) state.brokerQueried=true;
        if (!safe && e.started!=e.returned) failedCallback("project_context_callback_unknown");
        if (e.obtained && !e.released) {
            ++s.retainedServices;
            keptObject("5_broker",e.why?e.why:"project_context_reference_kept");
        }
        if (!safe || e.why || !e.gotRoot || !e.matched || !e.released || e.started!=e.returned) {
            s.why(e.why?e.why:"project_context_incomplete");return false;
        }
        ++s.brokers;root=e.root;
        return true;
    }
    bool controller(const Registry& g,uintptr_t target,Address& x) {
        static lc::Scan scan;
        if (!life::snapshot(g,scan,target)) {s.why(scan.error?scan.error:"window_chain_unavailable");return false;}
        if (const auto why=choose(scan,target,x)) {s.why(why);return false;}
        return true;
    }
    bool ref(const Pin& pin,bool take) {
        bool started=false,back=false;
        auto body=[&] {
            Reference pair;
            if (!reference(pin,pair) || (take && pair.count==INT32_MAX)) return;
            const auto fn=callAddress(take?pair.add:pair.drop);
            if (!fn) return;
            started=true;++state.hostCalls;
            reinterpret_cast<uint32_t(*)(void*)>(fn)(reinterpret_cast<void*>(pin.object));
            back=true;
        };
        const bool safe=H16_GUARD(body,"activation222_reference");
        if (started && !back) {
            if (take) ++s.unknownAcquisition;
            failedCallback(take?"activation_reference_acquire_unknown":"activation_reference_release_unknown");
        }
        if (!safe || !back) s.why(take?"activation_reference_pair_invalid":"activation_reference_kept");
        return safe && back;
    }
    bool retain(const Pin& pin) {return ref(pin,true);}
    bool release(const Pin& pin) {return ref(pin,false);}
    bool construct() {
        auto body=[&] {
            message::construct(storage,msg);
            if (!msg.why) message::inspectStorage(storage,msg);
        };
        const bool safe=H16_GUARD(body,"activation222_private_message");
        s.hasMessage=msg.entered && storage.held;
        if (msg.started!=msg.returned) failedCallback("activation_message_constructor_unknown");
        if (!safe || !s.hasMessage || !msg.built || !msg.inspected || msg.why) {
            s.why(msg.why?msg.why:"private_message_rejected");return false;
        }
        return true;
    }
    bool idleHistory(uintptr_t root) {
        static wr::History h;
        auto body=[&] { NativeRegionCacheScope regions; wr::readHistoryOnce(h,root,true); };
        return H16_GUARD(body,"activation222_current_history") && h.ok && !h.busy && h.root==root;
    }
    bool prepared(const Address& a,const Pin* refs,unsigned count) {
        if (!a.controller || !s.hasMessage || !storage.held || msg.why || !count || count>4) return false;
        // This is the last memory check. All host callbacks that can change
        // our binding, including construction, have already returned.
        bool ready=false;
        auto body=[&] {
            NativeRegionCacheScope regions;
            message::inspectStorage(storage,msg);
            if (msg.why) return;
            if (refs[count-1].object!=a.controller || refs[count-1].family!=Family::Unit) return;
            for (unsigned i=0;i<count && i<4;++i) {
                Reference pair;
                if (!reference(refs[i],pair)) return;
            }
            const auto proof=probe::notifyProof(a.controller,Reader{});
            if (!gateOK(proof,activateMessage,a.controller)) return;
            recipient=a.controller;
            notification=proof.seen.target;
            ready=true;
        };
        return H16_GUARD(body,"activation222_prepared") && ready;
    }
    void submit(const Address& a) {
        if (!notification || !recipient || a.controller!=recipient || s.issued || msg.why || !storage.held) return;
        auto body=[&] {
            using Notify=int32_t(*)(void*,void*);
            const auto fn=callAddress(notification);
            if (!fn) return;
            s.issued=true; ++pr::ps.activationNotifications222; ++state.hostCalls;
            s.answer=reinterpret_cast<Notify>(fn)(reinterpret_cast<void*>(recipient),storage.bytes);
            s.back=true;
        };
        const bool safe=H16_GUARD(body,"activation222_controller_notification");
        if (!safe && s.issued && !s.back) failedCallback("activation_notification_return_unknown");
    }
    bool destroy() {
        if (msg.why || !msg.built || !storage.held || msg.retired) return false;
        auto body=[&] {
            message::inspectStorage(storage,msg);
            if (!msg.why) message::retire(storage,msg);
        };
        const bool safe=H16_GUARD(body,"activation222_private_message_retire");
        if (msg.started!=msg.returned) failedCallback("activation_message_destructor_unknown");
        if (!safe || msg.why) s.why(msg.why?msg.why:"activation_message_retire_failed");
        return safe && msg.retired && !storage.held;
    }
};
static void dispatch(FILE* f,const char* wire) {
    Request req{};
    if (!api::parseNativeActivationRequest(wire,req)) {
        fputs("\"ok\":false,\"activation_called\":false,\"effect_verified\":false,\"changed\":false,"
              "\"native_call_count\":0,\"executed\":false,\"error\":\"invalid_native_project_activation_wire\"}",f);
        return;
    }
    static Trace trace;
    const auto callsBefore=state.hostCalls;
    gateLogReset();
    Native driver{trace,message::privateSlot()};
    Result result{};
    execute(driver,trace,req,result);
    if (trace.kept || trace.unknownAcquisition || (trace.hasMessage && !trace.destroyed))
        keptObject("5_broker",trace.detail?trace.detail:"activation_references_unconfirmed");
    const auto callsMade=state.hostCalls-callsBefore;
    if (callsMade) {pr::ps.hostCalls+=callsMade;noteActivity();}
    fprintf(f,"\"host_calls_this_request\":%llu,\"project_context_lookups_confirmed\":%u,"
              "\"project_context_references_unreleased\":%u,\"unconfirmed_acquisitions\":%u,",
            (unsigned long long)callsMade,trace.brokers,trace.retainedServices,trace.unknownAcquisition);
    emit(f,trace,req,result);
}
} // switch222
