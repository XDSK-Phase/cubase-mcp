// P222. This transition engine is pure: the caller must supply all side effects.
// No fallback entry and no implicit host operation in the destructor.
namespace switch222 {
enum class Family { Manager, Primary, Unit };
struct Pin { uintptr_t object=0; Family family=Family::Manager; };
struct Trace {
    Registry initial,current,scratch;
    Inventory first,observed;
    Address target;
    Pin refs[4];
    unsigned acquired=0,released=0,kept=0,retainedServices=0,brokers=0,unknownAcquisition=0;
    uint64_t epoch=0,afterEpoch=0;
    bool sawAfter=false,afterChanged=false;
    bool initialized=false,uniqueOwner=false,ownersPreserved=false,brokerAvailable=false;
    bool hasMessage=false,destroyed=false,issued=false,back=false,uncertain=false;
    bool registryChecked=false;
    int32_t answer=0;
    const char* detail=nullptr;
    void why(const char* error) {if (!detail && error) detail=error;}
};
template<class Driver> class Runtime {
    Driver& host;
    Trace& s;
    const Request& request;
    bool read(Registry& g) {
        if (s.uncertain) return false;
        if (!host.registry(g)) {s.why(g.error?g.error:"fresh_registry_unavailable");return false;}
        return true;
    }
    bool sameScope() {
        // sameRegistry covers identity, not these two independent manager flags.
        // Both context release and construction may run host callbacks.
        return read(s.scratch) && probe::observedIdle(s.scratch)==1 &&
               host.epoch()==s.epoch && lc::sameRegistry(s.initial,s.scratch);
    }
    bool witness() {
        return s.first.sameCapture(s.observed) && host.owner(s.observed,s.current,request.targetRoot);
    }
    bool hold(uintptr_t p,Family family) {
        if (!p || s.acquired>=4 || s.uncertain) return false;
        const Pin pin{p,family};
        if (!host.retain(pin)) return false;
        s.refs[s.acquired++]=pin;
        return true;
    }
public:
    Runtime(Driver& driver,Trace& t,const Request& q):host(driver),s(t),request(q){}
    uint32_t pid() const {return host.pid();}
    bool profile() {
        if (const auto why=host.permission()) {s.why(why);return false;}
        if (!read(s.initial)) return false;
        s.epoch=host.epoch();
        s.current=s.initial;
        s.initialized=true;
        host.collect(s.first,s.initial);
        if (s.first.raw.any()) s.uniqueOwner=host.owner(s.first,s.initial,request.targetRoot);
        return true;
    }
    Pending pending() {
        Pending blocked;
        if (s.uncertain) {blocked.add(true,"activation_callback_outcome_unknown");return blocked;}
        host.collect(s.observed,s.current);
        if (s.uniqueOwner) {
            if (witness()) return {};
            blocked.add(true,"pending_receipt_owner_capture_changed_or_target_not_unique_owner");
            return blocked;
        }
        return s.observed.raw;
    }
    Snapshot snapshot() {
        if (!read(s.current)) return {};
        if (s.issued) {
            // The first observed transition is the expected switch. A later
            // A->B->A seen inside a broker or cleanup callback is not.
            if (!s.sawAfter) {s.afterEpoch=host.epoch();s.sawAfter=true;}
            else if (host.epoch()!=s.afterEpoch) s.afterChanged=true;
        }
        return projectView(s.current);
    }
    uintptr_t brokerRoot() {
        s.brokerAvailable=false;
        if (s.uncertain || !s.current.ok) return 0;
        uintptr_t root=0;
        if (host.broker(s.current,root) && !s.uncertain) s.brokerAvailable=true;
        return root;
    }
    bool brokerAvailable() const {return s.brokerAvailable;}
    bool pin(uintptr_t manager,uintptr_t wanted,uintptr_t old) {
        // Check the first broker lookup's release before retaining an address
        // obtained earlier, including when no project is currently active.
        if (!sameScope() || manager!=s.initial.manager || wanted!=request.targetRoot ||
            old!=s.initial.activeRoot || hits(s.initial,wanted)!=1 || (old && hits(s.initial,old)!=1)) {
            s.why("registry_changed_during_first_context_lookup"); return false;
        }
        if (old!=wanted && !host.controller(s.initial,wanted,s.target)) return false;
        if (!hold(manager,Family::Manager) || !hold(wanted-cg::kRootInPrimary,Family::Primary)) return false;
        if (old && old!=wanted && !hold(old-cg::kRootInPrimary,Family::Primary)) return false;
        return old==wanted || hold(s.target.controller,Family::Unit);
    }
    const char* ready(const Snapshot& before,uintptr_t primary) {
        if (primary!=s.target.primary || request.targetRoot!=s.target.root ||
            before.activeRoot!=request.expectedActiveRoot) return "activation_target_identity_changed";
        if (const auto why=host.permission()) return why;
        if (!sameScope()) return "activation_registry_changed_during_context_release";
        if (!host.construct()) return s.detail?s.detail:"activation_private_message_rejected";
        // The constructor is a callback too. Repeat identity before the one
        // possible submit, never using a previous A/W packet to authorize it.
        if (const auto why=host.permission()) return why;
        if (!sameScope()) return "activation_registry_changed_during_message_construction";
        Address finalTarget;
        if (!host.controller(s.scratch,request.targetRoot,finalTarget) || !same(s.target,finalTarget))
            return "activation_controller_changed_before_submit";
        if (pending().any()) return "pending_tool_receipts_appeared_before_activation";
        if (request.expectedActiveRoot && !host.idleHistory(request.expectedActiveRoot))
            return "activation_history_not_idle";
        if (!host.prepared(s.target,s.refs,s.acquired)) return "activation_binding_not_current";
        return nullptr;
    }
    bool invoke(uintptr_t,uintptr_t) {
        // No preparation or optional work is allowed inside submit().
        host.submit(s.target);
        return s.issued && s.back && s.answer==1;
    }
    bool returned() const {return s.issued && s.back && !s.uncertain;}
    void finish(Result& result) {
        result.invoked=s.issued;
        if (s.hasMessage && !s.uncertain) s.destroyed=host.destroy();
        const auto wanted=s.acquired;
        for (unsigned left=wanted;left && left<=4;--left) {
            const Pin ref=s.refs[left-1];
            if (s.uncertain || !host.release(ref)) ++s.kept;
            else ++s.released;
        }
        auto fail=[&](const char* why) {if (!result.error) result.error=why;result.ok=false;};
        if (s.uncertain || s.retainedServices || s.unknownAcquisition || (s.hasMessage && !s.destroyed) || s.released!=wanted)
            fail("activation_callback_or_cleanup_incomplete_inspect_only");
        if (s.initialized && !s.uncertain) {
            // Release can re-enter. Check just the registry and the original
            // pending set, without issuing another lookup, switch or undo.
            const bool ok=read(s.scratch);
            if (ok && result.after.available) {
                s.registryChecked=!s.afterChanged && host.epoch()==(s.sawAfter?s.afterEpoch:s.epoch) &&
                    lc::sameRegistry(s.current,s.scratch) &&
                    api::nativeActivationSameRegistry(projectView(s.scratch),result.after);
                if (!s.registryChecked) {
                    result.identityEffectVerified=false;
                    fail("activation_registry_changed_during_cleanup");
                }
            } else if (result.after.available) {
                result.identityEffectVerified=false;
                fail("activation_registry_unavailable_after_cleanup");
            }
            if (ok) {
                host.collect(s.observed,s.scratch);
                if (s.uniqueOwner) {
                    s.ownersPreserved=s.first.sameCapture(s.observed) &&
                                      host.owner(s.observed,s.scratch,request.targetRoot);
                    if (!s.ownersPreserved) fail("receipt_metadata_or_owner_changed_during_activation");
                } else if (s.observed.raw.any() && result.ok) {
                    fail("pending_tool_receipts_appeared_during_activation_inspect_only");
                }
                result.pending=s.observed.raw;
            }
        }
    }
};
template<class Driver> static void execute(Driver& driver,Trace& s,const Request& req,Result& result) {
    // A static frame must not carry issued/refs/message flags to another
    // request, including a malformed pid rejected before profile() runs.
    // Unresolved actual storage belongs to the driver, never to this trace.
    rc::resetInPlace(s);
    Runtime<Driver> op(driver,s,req);
    api::executeNativeProjectActivation(req,op,result);
    op.finish(result);
}
} // switch222
