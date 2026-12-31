// R19-I (2026-12-22), duty 4: the gated acquisition observations E1 / E1b / E8 / A2 of R16-S8, included by
// host16_write.inc inside namespace wr (after the acquisition route it exercises). NOT host-verified.
//
//   inspect_midi_edit_observations:call=<e1|e1b|e8|a2>:expected_root=<hex>:pid=<pid>:nonce=<16 hex>[:part=<hex>]
//
// One step per request; each needs write level 2 (the command channel), read level 3, a fresh single-use nonce of this
// process, the target gates, body pins and registry entries of the route, and an idle, unedited host (the same yields as a
// write). What each call does to the host, exactly:
//   e1   broker slot 3 lookup(editAggregateID), twice: each lookup makes the host allocate a NEW empty edit object (0x30
//        bytes, no commands, mode 0, belonging to no project); both are released before the reply, which frees them.
//   e1b  the same for one detached note and one detached controller event (allocated, in no part, released = freed).
//   e8   MRoot@152 slot 16 (the part's generic interface): the host returns the part's existing or cached edit context with
//        one reference added; that reference is released.
//   a2   the same as e1 for one detached automation point (in no lane).
//   The first broker lookup of the process may make the host build its class registry table (once, its own code, as any
//   host lookup does). No setter, mode change, Add, Submit or command is called: nothing reaches a project or the history;
//   the reply shows the history token and (e8) the part token unchanged. An object of an unexpected class is reported and
//   deliberately not released (its release slot is unproven): one small leak, then the ladder latches.
// Nothing here switches anything on: the reply is recorded in tools/live_records16.json and a later build reads it.
static constexpr wp::Reg kPointReg = {"automationPointFloatIID", 0x589a430, {0xdd, 0x33, 0x1b, 0x50, 0x17, 0xb7, 0x33, 0x45, 0xb7, 0x93, 0xe1, 0x40, 0x84, 0x25, 0x37, 0x5f}, 0x1884ad0};
static constexpr calls::BodyPin kPointCreator = {"w.apt.creator", 0x1884ad0, 134, "10:61b0488ccf246c3a6f292e4b29cc95221bf422773b8eca7bf90053041e3e6789", 0xa6beb8948a474c18ull};
constexpr uintptr_t kPointTypedVtRva = 0x4206360; constexpr uint32_t kPointTypedInMain = 0x50;   // MParamEvent@80
static const char* pointRegistryCheck() {   // memory only: the entry's IID and creator, and the creator's bytes
    unsigned char iid[16] = {}, got[16] = {}, want[16] = {}; uintptr_t creator = 0; size_t n = 0;
    if (!rd(state.base + kPointReg.entryRva + wf::kRegIid, iid, sizeof(iid)) || memcmp(iid, kPointReg.iid, sizeof(iid))) return "registry_entry_iid_mismatch";
    if (!rdv(state.base + kPointReg.entryRva + wf::kRegCreator, creator) || creator != state.base + kPointReg.creatorRva) return "registry_entry_creator_mismatch";
    static unsigned char body[256];
    if (!::compat16::length(kPointCreator.pinHex, sizeof(want), n) || !rd(creator, got, n) || !::compat16::matches(kPointCreator.pinHex, got, n) || !rd(creator, body, kPointCreator.length) ||
        cg::fnv1a64(body, kPointCreator.length) != kPointCreator.bodyFnv) return "point_creator_body_pin_mismatch";
    return nullptr;
}
static const calls::CallTarget* pointRelease() { for (const auto& t : host16::automation_write_profile::kAutoWriteTargets) if (!strcmp(t.id, "w.apt.typedRelease")) return &t; return nullptr; }
static uintptr_t pointReleaseTarget(uintptr_t typed) {
    const auto* e = pointRelease(); ++gateLog.checked;
    const auto r = cg::check(state.report.image, state.base, typed, e, true, Reader{});
    if (!r.ok && !gateLog.id) { gateLog.id = "w.apt.typedRelease"; gateLog.why = r.why; gateLog.object = typed; }
    return r.ok ? state.base + e->targetRva : 0;
}
// a NEW detached MParamEvent: returns its primary (0 = run.why); its reference belongs to the caller
static void releasePoint(uintptr_t main);
static uintptr_t acquireAutomationPoint() {
    if (const char* why = pointRegistryCheck()) { run.why = why; return 0; }
    const uintptr_t broker = state.base + calls::facts::kStaticContextRva + wf::kBrokerInContext, t = wtarget(broker, "w.broker.lookup");
    if (!t) { run.why = "broker_lookup_call_gate_refused"; return 0; }
    void* out = nullptr;
    run.lookupResult = reinterpret_cast<LookupFn>(callAddress(t))(reinterpret_cast<void*>(broker), kPointReg.iid, &out); wcall(); ++run.calls;
    const uintptr_t typed = reinterpret_cast<uintptr_t>(out); uintptr_t vt = 0;
    if (!typed) { run.why = "detached_event_lookup_returned_null"; return 0; }
    ++run.ledger.eventsObtained;
    if (!rdv(typed, vt) || vt != state.base + kPointTypedVtRva || !pointReleaseTarget(typed)) {
        ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "detached_event_of_a_foreign_class_not_released"; run.why = "detached_event_class_mismatch"; return 0;
    }
    if (run.lookupResult != 0) {
        unownedObject("automation_point_lookup_failed","failed_lookup_no_automation_point_transfer"); return 0;
    }
    if (typed<kPointTypedInMain || !setter_guard::detached(typed-kPointTypedInMain)) {
        unownedObject("automation_factory_did_not_return_a_detached_single_reference","automation_point_not_owned"); return 0;
    }
    return typed - kPointTypedInMain;
}
static void releasePoint(uintptr_t main) {
    const uintptr_t typed = main + kPointTypedInMain, t = pointReleaseTarget(typed);
    if (!t) { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "detached_event_release_gate_refused"; return; }
    reinterpret_cast<ReleaseFn>(callAddress(t))(reinterpret_cast<void*>(typed)); wcall(); ++run.calls; ++run.ledger.eventsReleased;
}
static bool refsOf(uintptr_t primary, uint32_t& refs) {
    return primary && rdv(primary + wf::kRefCountInPrimary, refs);
}
// Qualification only: an observation cannot call Submit, open a window, set
// an event value or move the transport. Acquisition and release are counted
// separately, including calls whose return could not be observed.
struct CallObs {
    bool fresh = false, refsOne = true, lostContext = false, bound = false;
    uint32_t refs[2] = {}, releaseValues[3] = {};
    int32_t results[2] = {};
    unsigned started=0, returned=0, nResult=0, nRelease=0;
    uint64_t cls = 0;
    live_ui::Sample before;
};
static void badReference(const char* why) {
    ++run.ledger.unreleasable;
    if (!run.ledger.unreleasableWhy) run.ledger.unreleasableWhy=why;
    if (!run.why) run.why=why;
}
static bool samePlace(CallObs& o, const TransportMemory& t, const History& h) {
    static Registry g2; static TransportMemory t2; static History h2;
    if (!guardedRegistry(g2) || !live_ui::same(o.before,live_ui::readUI(g2)) ||
        !guardedTransportMemory(t2,g2.activeRoot) || !live_ui::preserved(t,t2) ||
        !guardedHistory(h2,g2.activeRoot) || !live_ui::sameHistory(h,h2) || userBusy(&t2,&h2) || hostCallRefusal()) {
        o.lostContext=true;
        if (!run.why) run.why="observation_scope_interrupted";
        return false;
    }
    return true;
}
enum class ProbeKind { Aggregate, Note, CC, Point, Context };
struct ProofRef { ProbeKind kind; uintptr_t p=0; bool held=false; };
static bool isEvent(ProbeKind k) { return k!=ProbeKind::Aggregate && k!=ProbeKind::Context; }
static uintptr_t releaseAddress(const ProofRef& r) {
    switch(r.kind) {
    case ProbeKind::Aggregate: return wtarget(r.p,"w.agg.release");
    case ProbeKind::Context: return wtarget(r.p,"w.ctx.release");
    case ProbeKind::Point: return pointReleaseTarget(r.p);
    default:return wtarget(r.p,r.kind==ProbeKind::CC ? "w.cc.typedRelease":"w.note.typedRelease");
    }
}
static bool proofValid(const ProofRef& r, uint32_t& n) {
    uintptr_t v=0,owner=1;
    if (!r.p || !rdv(r.p,v)) return false;
    if (r.kind==ProbeKind::Context) return v==state.base+wf::kEditCtxVtRva;
    if (r.kind==ProbeKind::Aggregate) {
        uintptr_t macro=1;
        return r.p>wf::kAggPrimaryInIface && wgate(r.p,"w.agg.setMode",true) &&
               modeIsZero(r.p) && rdv(r.p+wf::kAggMacro,macro) && !macro &&
               rdv(r.p-wf::kAggPrimaryInIface+wf::kRefCountInPrimary,n) && n==1;
    }
    const auto offset=r.kind==ProbeKind::Point ? kPointTypedInMain : 0x40u;
    const auto type=r.kind==ProbeKind::Point ? kPointTypedVtRva : r.kind==ProbeKind::CC ? wf::kCCTypedVtRva : wf::kNoteTypedVtRva;
    return r.p>offset && v==state.base+type && rdv(r.p-offset+wf::kRefCountInPrimary,n) && n==1 &&
           rdv(r.p-offset+mr::kOwner,owner) && !owner;
}
static void dropProbe(ProofRef& r, CallObs& o) {
    if (!r.held) return;
    r.held=false;
    uint32_t n=0;
    if (!proofValid(r,n)) { badReference("observed_reference_no_longer_independent"); return; }
    const uintptr_t fn=releaseAddress(r);
    if (!fn) { badReference("observed_release_identity_lost"); return; }
    ++o.started; wcall();
    const auto refs=reinterpret_cast<ReleaseFn>(callAddress(fn))(reinterpret_cast<void*>(r.p));
    ++o.returned; o.releaseValues[o.nRelease++]=refs;
    if (isEvent(r.kind)) ++run.ledger.eventsReleased;
    else if (r.kind==ProbeKind::Aggregate) ++run.ledger.aggReleased;
    else ++run.ledger.ctxReleased;
    // An edit context may be cached by the DAW. Detached objects should not be.
    if (r.kind!=ProbeKind::Context && refs!=0 && !run.why) run.why="fresh_reference_not_final_on_release";
}
static void takeProbe(ProofRef& r, CallObs& o, unsigned i, uintptr_t root, uintptr_t partId) {
    const bool ctx=r.kind==ProbeKind::Context;
    const auto broker=state.base+calls::facts::kStaticContextRva+wf::kBrokerInContext;
    const auto fn=ctx?wtarget(root,"w.root.context"):wtarget(broker,"w.broker.lookup");
    if (!fn) { run.why="qualification_target_mismatch"; return; }
    int32_t result=0;
    if (ctx) {
        ++o.started; wcall();
        r.p=reinterpret_cast<uintptr_t>(reinterpret_cast<ContextFn>(callAddress(fn))(reinterpret_cast<void*>(root),reinterpret_cast<void*>(partId)));
        ++o.returned;
    } else {
        void* object=nullptr;
        const auto* iid=r.kind==ProbeKind::Point ? kPointReg.iid :
            wp::kRegs[r.kind==ProbeKind::Aggregate ? wp::kRegAggregate : r.kind==ProbeKind::CC ? wp::kRegCC : wp::kRegNote].iid;
        ++o.started; wcall();
        result=reinterpret_cast<LookupFn>(callAddress(fn))(reinterpret_cast<void*>(broker),iid,&object);
        ++o.returned;
        r.p=reinterpret_cast<uintptr_t>(object);
        o.results[o.nResult++]=result;
    }
    if (!r.p) { run.why="observation_returned_no_object"; return; }
    if (ctx) ++run.ledger.ctxObtained;
    else if (r.kind==ProbeKind::Aggregate) ++run.ledger.aggObtained;
    else ++run.ledger.eventsObtained;
    if (result!=0) { badReference("lookup_returned_error_with_unowned_pointer"); return; }
    if (!proofValid(r,o.refs[i]) || !releaseAddress(r)) {
        o.refsOne=false; badReference("ownership_or_class_unproven"); return;
    }
    r.held=true;
    if (ctx) {
        uintptr_t vt=0,primary=0,pe=0,data=0,currentData=0;
        if (rdv(r.p,vt)) o.cls=vt-state.base;
        // Observe both edges only on an actual MEditContext@224. Owner+26 is
        // never invoked. A type-proven context reference is ours even if stale.
        o.bound=r.p>=0xe0 && rdv(r.p-0xe0,primary) && primary==state.base+0x446e330 &&
                rdv(r.p-0xe0+0x28,pe) && pe==frames[0].partEvent && pe+0x20==partId &&
                rdv(r.p-0xe0+0x30,data) && data && data==frames[0].data &&
                rdv(pe+mr::kPeData,currentData) && currentData==data;
        if (!o.bound) run.why="observed_context_not_bound_to_part_and_data";
    }
}
namespace ne201 {
// P214 / R20-D: inspect the actual typed point as well as its three owners.
// These descriptors are private to the observation and cannot be called.
struct ValueEvidence214 {
    bool seen=false, parameter=false, value=false, setter=false;
    const char* why=nullptr;
    bool complete() const { return seen && parameter && value && setter; }
};
static ValueEvidence214 valueEvidence214(uintptr_t generic) {
    ValueEvidence214 seen;
    if (generic<0x20 || generic>UINTPTR_MAX-0x78) return seen;
    const uintptr_t typed = generic-0x20+0x98; // generic @32 -> MNoteChangeEvent @152
    static constexpr calls::CallTarget slots[] = {
        {"ne.getParam", calls::Role::Memory, ".?AVMNoteChangeEvent@Steinberg@@", 152, 0x43db670, 4, 0x164dd40, "04:2e339cdc5de837ec151dbde90057caeabba18ac3ea32e7c2cffc8f95df41a6ff", 0x164dd40, 4, 0x1d7d46f6ff9b8e0cull, host16::Confidence::High, false, "report_only", 0x1973b20, "R20-D"},
        {"ne.getValue", calls::Role::Memory, ".?AVMNoteChangeEvent@Steinberg@@", 152, 0x43db670, 5, 0x2248820, "06:9cee761ec9d0917c87ba6468307a22448780d956c7725be7b31b775d03c53f43", 0x2248820, 6, 0xad56b0beb2e1eac0ull, host16::Confidence::High, false, "report_only", 0x1bbd660, "R20-D"},
        {"ne.setValue", calls::Role::Memory, ".?AVMNoteChangeEvent@Steinberg@@", 152, 0x43db670, 6, 0x224d210, "10:9798a6adb229d4909999d54eabe0c2957639b195ea67301422682e26fa552e7f", 0x224d210, 406, 0xb6dc583ed51d61d9ull, host16::Confidence::High, false, "report_only", 0x1bb9210, "R20-D"}
    };
    seen.seen=true;
    auto test=[&](const calls::CallTarget& row) {
        const auto gate=cg::check(state.report.image,state.base,typed,&row,false,Reader{});
        if (!gate.ok && !seen.why) seen.why=gate.why;
        return gate.ok;
    };
    seen.parameter=test(slots[0]); seen.value=test(slots[1]); seen.setter=test(slots[2]);
    return seen;
}

static void emitEvidence214(FILE* f,const ValueEvidence214& v) {
    fprintf(f,"{\"checked\":%s,\"parameter_slot4\":%s,\"value_slot5\":%s,\"value_setter_slot6\":%s,\"why\":",
        jb(v.seen),jb(v.parameter),jb(v.value),jb(v.setter));
    js(f,v.why); fputc('}',f);
}
// P222. e8ne already established a direct stream and its MEditContext.
// Check the +72 view while that context is held. R8 fixes the identity of
// the NE view. R20-D fixes the two shared functions, not the inner value box.
// Only compare to those exact targets. Never follow a different slot.
namespace scope222 {
constexpr const char* changeClass=".?AVMNoteChangeEvent@Steinberg@@";
constexpr uintptr_t propertyVt=0x43db630;
constexpr uint32_t propertyOffset=72;
static_assert(mr::kOwner==0x38 && mr::kNoteExpression==0x90,"R20-D expression owner or child offset changed");
static constexpr calls::CallTarget fields[] = {
    {"ne222.property1",calls::Role::Memory,changeClass,propertyOffset,propertyVt,1,
     0x2248800,"10:ca9776c12f58b2422dde236a0bf2f655b5c575c87cf362b5b86847f0384654f9",0x2248800,29,0x7fa2512e80db4eacull,
     host16::Confidence::High,false,"comparison_only",0x1baf660,"R8+R20-D.propGet"},
    {"ne222.property2",calls::Role::Memory,changeClass,propertyOffset,propertyVt,2,
     0x1ff2fb0,"0c:9d5577148cca0f2ff5e4611e3dcc7b84e6db24048eef5ef2ade59815a8865e36",0x1ff2fb0,12,0x68724fc61cb56bd0ull,
     host16::Confidence::High,false,"comparison_only",0x1baf690,"R8+R20-D.propSet"}
};
static_assert(!fields[0].callable && !fields[1].callable,"read-only comparison");
struct Scope {
    bool seen=false;
    int owner=-1, leaf=-1, fieldView=-1;
    const char* get="not_checked";
    const char* set="not_checked";
    const char* command="not_checked";
};
template<class Read>
static const char* profile(uintptr_t object,const calls::CallTarget& row,Read read) {
    const uintptr_t vt=state.base+row.vtableRva;
    const uintptr_t at=vt+row.slot*sizeof(uintptr_t);
    uintptr_t found=0;
    if (row.callable || !state.base || rc::imageClass(state.report.image,vt)!=rc::AddressClass::ImageReadOnly ||
        !read(at,&found,sizeof(found))) return "comparison_slot_unreadable";
    if (found!=state.base+row.targetRva) return "comparison_slot_differs";
    if (object && (!read(object,&found,sizeof(found)) || found!=vt)) return "comparison_view_changed";
    auto locked=[&](uintptr_t address,void* target,size_t length) {
        if (!read(address,target,length)) return false;
        if (address!=at) return true;
        if (length!=sizeof(uintptr_t)) return false;
        uintptr_t slot=0; memcpy(&slot,target,sizeof(slot));
        return slot==state.base+row.targetRva;
    };
    // The command row is a class-only check. There is no command object or call.
    const auto g=cg::check(state.report.image,state.base,object,&row,false,locked,vt);
    return g.ok ? nullptr : g.why;
}
template<class Read>
static Scope inspect(uintptr_t generic,uintptr_t streamData,Read read) {
    Scope result;
    if (!state.base || generic<0x20 || !streamData ||
        generic-0x20>UINTPTR_MAX-0xa8) return result;
    const uintptr_t p=generic-0x20;
    uintptr_t v=0;
    if (!read(p,&v,sizeof(v)) || v!=state.base+0x43db0e0 ||
        !read(generic,&v,sizeof(v)) || v!=state.base+0x43db4b8) return result;
    result.seen=true;
    if (read(p+mr::kOwner,&v,sizeof(v))) result.owner=int(v==streamData);
    if (result.owner!=1) return result;
    if (read(p+mr::kNoteExpression,&v,sizeof(v))) result.leaf=int(v==0);
    const auto* cmd=wentry("d.cmd.value.do");
    if (cmd && cmd->role==calls::Role::Internal && !cmd->callable && cmd->slot==25 &&
        cmd->thisOffset==0 && cmd->vtableRva==0x4294828 && cmd->targetRva==0x2213c10)
        result.command=profile(0,*cmd,read);
    const uintptr_t obj=p+propertyOffset;
    if (!read(obj,&v,sizeof(v))) return result;
    result.fieldView=0;
    if (v!=state.base+propertyVt) return result;
    const auto identity=rc::rttiOfVtable(state.report.image,v,read);
    if (!identity.ok || identity.thisOffset!=propertyOffset || strcmp(identity.name,changeClass)) return result;
    result.fieldView=1;
    result.get=profile(obj,fields[0],read);
    result.set=profile(obj,fields[1],read);
    return result;
}
static const char* tri(int n) { return n<0 ? "null" : jb(n!=0); }
static void emit(FILE* f,const Scope& q) {
    fprintf(f,",\"value_scope\":{\"schema\":222,\"checked_while_bound\":%s,\"point_owned_by_stream_data\":%s,"
              "\"no_child_contents\":%s,\"property_view_72\":%s,\"get_slot1_error\":",
              jb(q.seen),tri(q.owner),tri(q.leaf),tri(q.fieldView));
    js(f,q.get); fputs(",\"set_slot2_error\":",f); js(f,q.set);
    fputs(",\"command_class_slot25_error\":",f); js(f,q.command);
    fputs(",\"value_box_verified\":null,\"command_object_observed\":false,\"command_queued\":false,"
          "\"property_calls\":0,\"authorizes_write\":false}",f);
}
} // scope222
// P259: compare two in-object words at D156 positions, not a verified 16
// value-box interface. Never dereference either word or publish its contents.
namespace layout259 {
constexpr uintptr_t bytes259=168u, table259=120u, self259=136u;
constexpr uintptr_t registered259(unsigned off259) {
    for (const auto& c259 : ::host16_observe::kClasses) {
        if (c259.thisOffset!=off259 || c259.role!=::host16_observe::Role::Event || c259.size!=bytes259) continue;
        const char* a259=c259.rttiClass;
        const char* b259=scope222::changeClass;
        while (*a259 && *a259==*b259) { ++a259; ++b259; }
        if (!*a259 && !*b259) return c259.vtableRva;
    }
    return 0;
}
constexpr uintptr_t outer259[] = { registered259(0), registered259(32), registered259(64),
                                   registered259(72), registered259(80), registered259(152) };
static_assert(sizeof(uintptr_t)==8 && outer259[0] && outer259[1] && outer259[2] &&
              outer259[3]==scope222::propertyVt && outer259[4] && outer259[5] &&
              table259+sizeof(uintptr_t)<=self259 && self259+sizeof(uintptr_t)<=mr::kNoteExpression &&
              mr::kNoteExpression+sizeof(uintptr_t)<=152u && 152u+sizeof(uintptr_t)<=bytes259,
              "Expected the sealed MNoteChangeEvent views and allocation size");
struct Sample {
    bool attempted=false;
    int anchor=-1, aligned=-1, readOnly=-1, aliases=-1, self=-1;
    uintptr_t tableWord=0, backWord=0;
};
template<class Read>
static Sample sample(uintptr_t generic259,uintptr_t data259,const ValueEvidence214& typed259,
                     const scope222::Scope& held259,Read read259) {
    Sample out259;
    if (!state.base || !data259 || generic259<=32u ||
        generic259-32u>UINTPTR_MAX-bytes259 || !typed259.complete() ||
        !held259.seen || held259.owner!=1 || held259.leaf!=1 || held259.fieldView!=1 ||
        held259.get || held259.set) return out259;
    out259.attempted=true;
    const uintptr_t event259=generic259-32u;
    // All source reads are relative to the validated leaf, including the
    // recheck after release. No read is relative to a field's contents.
    auto anchor259=[&](uintptr_t off259,uintptr_t wanted259) {
        uintptr_t word259=0;
        if (!read259(event259+off259,&word259,sizeof(word259))) return false;
        if (word259==wanted259) return true;
        out259.anchor=0;
        return false;
    };
    if (!anchor259(0,state.base+outer259[0]) || !anchor259(32,state.base+outer259[1]) ||
        !anchor259(mr::kOwner,data259) || !anchor259(mr::kNoteExpression,0) ||
        !anchor259(72,state.base+outer259[3]) || !anchor259(152,state.base+outer259[5])) return out259;
    out259.anchor=1;
    if (read259(event259+table259,&out259.tableWord,sizeof(uintptr_t))) {
        const auto w259=out259.tableWord;
        out259.aligned=int(w259!=0 && w259%sizeof(uintptr_t)==0);
        // imageClass compares a number with cached section ranges only.
        out259.readOnly=int(rc::imageClass(state.report.image,w259)==rc::AddressClass::ImageReadOnly);
        out259.aliases=0;
        for (const auto rva259 : outer259) if (w259==state.base+rva259) out259.aliases=1;
    }
    if (read259(event259+self259,&out259.backWord,sizeof(uintptr_t)))
        out259.self=int(out259.backWord==event259);
    return out259;
}
static int stable(int first259,int last259,uintptr_t a259,uintptr_t b259) {
    return first259<0 || last259<0 ? -1 : int(a259==b259);
}
static void describe(FILE* f,const Sample& x259) {
    if (!x259.attempted) { fputs("null",f); return; }
    fprintf(f,"{\"event_views_owner_and_leaf\":%s,\"candidate_aligned\":%s,"
              "\"candidate_in_read_only_image\":%s,\"aliases_known_event_view\":%s,"
              "\"back_reference_is_same_event\":%s}",scope222::tri(x259.anchor),scope222::tri(x259.aligned),
              scope222::tri(x259.readOnly),scope222::tri(x259.aliases),scope222::tri(x259.self));
}
static void emit(FILE* f,const Sample& held259,const Sample& end259) {
    if (!held259.attempted) return;
    fputs(",\"layout_observation\":{\"schema\":259,\"basis\":\"D156_in_object_hypothesis\","
          "\"while_bound\":",f);
    describe(f,held259);
    fputs(",\"after_release\":",f);
    describe(f,end259);
    fprintf(f,",\"same_candidate_word\":%s,\"same_back_reference_word\":%s,"
              "\"candidate_dereferenced\":false,\"inner_methods_verified\":null,"
              "\"value_box_verified\":null,\"authorizes_write\":false}",
            scope222::tri(stable(held259.readOnly,end259.readOnly,held259.tableWord,end259.tableWord)),
            scope222::tri(stable(held259.self,end259.self,held259.backWord,end259.backWord)));
}
// P269. D156 note-expression-values-operation.inc:71 shares the HRValue
// table used for MIDI pitch bend. R12 midi_write_map16.json rows 104,
// 132, 133 and R20 xmap/vt_map.json. Compare only these fixed entries.
namespace inner269 {
constexpr uintptr_t expectedTable = 0x43d79c8;
constexpr const char* expectedClass = ".?AU?$HRValueInterfaceImpl@VMMidiEvent@Steinberg@@@Midi@Steinberg@@";
static constexpr calls::CallTarget slots269[] = {
    {"ne269.hrValue.s1",calls::Role::Memory,expectedClass,0,expectedTable,1,
     0x2248630,"10:cc42c0bc351fedeea108f928801f827376f07b4839781d742e1666b043fdbed9",0x2248630,101,0x152975c07c9a1118ull,
     host16::Confidence::High,false,"comparison_only",0x1bbd460,"R12.fam.hrValue.s1"},
    {"ne269.hrValue.s2",calls::Role::Memory,expectedClass,0,expectedTable,2,
     0x224d0e0,"10:2d25d8302e9cb565cd9f42026bce97e74df1e2d3de64cbb317c2cffda59ad909",0x224d0e0,70,0x23d7495585752062ull,
     host16::Confidence::High,false,"comparison_only",0x1bbf650,"R12.fam.hrValue.s2"}
};
static_assert(!slots269[0].callable && !slots269[1].callable,"read-only comparison");
struct Evidence {
    bool attempted=false;
    int table=-1, owner=-1;
    const char* get="not_checked";
    const char* set="not_checked";
    bool complete() const { return attempted && table==1 && owner==1 && !get && !set; }
};
template<class Read>
static Evidence inspect(uintptr_t generic,const Sample& sample269,Read read269) {
    Evidence out269;
    if (!state.base || generic<=32u || generic-32u>UINTPTR_MAX-bytes259 ||
        !sample269.attempted || sample269.anchor!=1) return out269;
    out269.attempted=true;
    const uintptr_t event269=generic-32u;
    if (sample269.readOnly>=0)
        out269.table=int(sample269.readOnly==1 && sample269.tableWord==state.base+expectedTable);
    if (sample269.self>=0)
        out269.owner=int(sample269.self==1 && sample269.backWord==event269);
    if (out269.table!=1 || out269.owner!=1) return out269;
    // The object is inside this point. Never follow either candidate word.
    // profile checks the known table and rechecks the slot before code reads.
    const uintptr_t object269=event269+table259;
    out269.get=scope222::profile(object269,slots269[0],read269);
    out269.set=scope222::profile(object269,slots269[1],read269);
    return out269;
}
static void describe(FILE* f,const Evidence& ev) {
    if (!ev.attempted) { fputs("null",f); return; }
    fprintf(f,"{\"hr_value_table\":%s,\"back_reference_is_same_event\":%s,\"get_slot1_error\":",
            scope222::tri(ev.table),scope222::tri(ev.owner));
    js(f,ev.get); fputs(",\"set_slot2_error\":",f); js(f,ev.set);
    fprintf(f,",\"matched\":%s}",jb(ev.complete()));
}
static void emit(FILE* f,const Evidence& held,const Evidence& released) {
    if (!held.attempted && !released.attempted) return;
    fputs(",\"inner_observation\":{\"schema\":269,\"while_bound\":",f);
    describe(f,held); fputs(",\"after_release\":",f); describe(f,released);
    fprintf(f,",\"matched_both\":%s,\"method_calls\":0,\"authorizes_write\":false}",
            held.attempted && released.attempted ? jb(held.complete() && released.complete()) : "null");
}
} // inner269
} // layout259
// P254: local comparison with an independent public read, never a write token.
// No host reads. The selected Note occupies exactly the first 'nodes' rows.
// P253 already compares the full projected digest again at every acquisition
// and after release. This small digest is only the public stream subset.
struct Stream254 {
    uint64_t digest=0;
    unsigned count=0, index=0;
};
static Stream254 publicStream254(mr::expr::Census& rows, unsigned nodes,
                                 const mr::expr::Point& leaf) {
    if (nodes>rows.count || leaf.parent<0 || static_cast<unsigned>(leaf.parent)>=nodes) return {};
    const auto& parent=rows.points[static_cast<unsigned>(leaf.parent)];
    if (parent.kind!=mr::expr::Kind::Stream || parent.note!=leaf.note || parent.parent!=-1) return {};
    host16_write_core::Fnv h;
    h.add(parent.note); h.add(parent.event); h.add(parent.flags);
    Stream254 s;
    bool selected=false;
    for (unsigned i=static_cast<unsigned>(leaf.parent)+1; i<nodes; ++i) {
        const auto& p=rows.points[i];
        if (p.parent<0) break;
        if (p.parent!=leaf.parent || p.note!=parent.note || p.kind!=mr::expr::Kind::Change) return {};
        if (p.event==leaf.event) {
            if (selected) return {};
            selected=true; s.index=s.count;
        }
        h.add(p.event); h.add(p.flags); h.add(p.word); h.add(p.param); h.add(p.native); h.add(p.value);
        ++s.count;
    }
    if (!selected) return {};
    h.add(static_cast<uint32_t>(s.count));
    s.digest=h.h;
    return s;
}
struct Path {
    ValueEvidence214 entry214, exit214;
    scope222::Scope observed222;
    layout259::Sample held259, released259;
    layout259::inner269::Evidence held269, released269;
    Stream254 direct254;
    bool rechecked214=false;
    // P253: an independent observation, never a Part token for an edit.
    bool projected253=false, final253=false;
    mr::ExpressionSnapshot observed253{};
    uint64_t peers253=0;
    uint16_t word214=0;
    uint32_t flags214=0;
    uintptr_t note=0, stream=0, point=0, top=0, nested=0;
    uint32_t parameter=0;
    double position=0, value=0;
    bool selected=false, noteBound=false, streamBound=false;
};

// Only the depth-zero mismatch covered by the P252 public projection.
static bool candidate253(const mr::MRow& row) {
    const auto& x=row.nested;
    return row.kind==mr::mt::Note && row.expression && row.expressionOwner &&
           !x.complete && !x.nodes && !x.points && x.why &&
           !strcmp(x.why,"note_expression_list_class_unverified");
}

// The ordinary Part token does not hash the contents behind a rejected
// outer class. Include the other projected Notes in this observation only.
// This uses the existing bounded P252 traversal and no host operation.
static bool peers253(const PartFrame& pf,mr::Rows& rows,uintptr_t target,mr::expr::Census& all253,uint64_t& digest) {
    wc::Fnv h;
    for (unsigned i=0; i<pf.count; ++i) {
        const auto& other=rows[i];
        if (other.id==target || !other.expression || !mr::expr::timingCheck(other)) continue;
        uintptr_t owner=0,top=0;
        if (!candidate253(other) || other.at+0x20!=other.id ||
            !rdv(other.at+mr::kOwner,owner) || owner!=pf.data ||
            !rdv(other.at+mr::kNoteExpression,top) || top!=other.expressionOwner) return false;
        const auto first253=all253.count;
        const auto one=mr::expr::readProvider252(mr::expr::Native{},top,&all253,other.id);
        if (all253.why || !one.complete || one.why || !one.provider252Seen ||
            all253.count-first253!=one.nodes) return false;
        h.add(other.id); h.add(top); mr::expr::addToken(h,one);
    }
    digest=h.h;
    return true;
}

static bool resolve(const PartFrame& pf, mr::Rows& rows, Path& a) {
    if (!pf.ok || !pf.data || !a.note || !a.stream || !a.point ||
        a.note==a.stream || a.note==a.point || a.stream==a.point) return false;
    const mr::MRow* row=nullptr;
    for (unsigned i=0; i<pf.count; ++i) if (rows[i].id==a.note) {
        if (row) return false;
        row=&rows[i];
    }
    if (!row || row->kind!=mr::mt::Note || !row->expression || !row->expressionOwner ||
        row->at+0x20!=row->id) return false;
    const bool projected253=candidate253(*row);
    if ((!projected253 && mr::expr::timingCheck(*row)) ||
        (a.selected && projected253!=a.projected253)) return false;
    uintptr_t owner=0,top=0;
    if (!rdv(row->at + mr::kOwner,owner) || owner!=pf.data ||
        !rdv(row->at + mr::kNoteExpression,top) || top!=row->expressionOwner) return false;
    static mr::expr::Census points;
    points.restart();
    points.project252=projected253;
    const auto raw253=mr::expr::capture(mr::expr::Native{},top,&points,row->id);
    const auto snap=points.present(raw253);
    if (!snap.complete || snap.why || points.why || points.count!=snap.nodes ||
        !mr::expr::same(row->nested,raw253)) return false;
    uint64_t others253=0;
    if (projected253 && (raw253.projection252>=points.projectedCount ||
        !snap.provider252Seen || !snap.nxp252Seen ||
        !peers253(pf,rows,row->id,points,others253) ||
        (a.selected && (!mr::expr::same(a.observed253,snap) || a.peers253!=others253)))) return false;
    const mr::expr::Point* leaf=nullptr;
    // Target rows precede peer rows, regardless of Part order.
    for (unsigned j=0; j<snap.nodes; ++j) if (points.points[j].event==a.point) {
        if (leaf) return false;
        leaf=&points.points[j];
    }
    if (!leaf || leaf->kind!=mr::expr::Kind::Change || leaf->note!=row->id || leaf->parent<0 ||
        static_cast<unsigned>(leaf->parent)>=snap.nodes || !std::isfinite(leaf->value) ||
        !std::isfinite(leaf->native)) return false;
    const auto& stream=points.points[static_cast<unsigned>(leaf->parent)];
    if (stream.kind!=mr::expr::Kind::Stream || stream.note!=row->id || stream.parent!=-1 ||
        stream.event!=a.stream || stream.event<0x20 || leaf->event<0x20) return false;
    uintptr_t nested=0;
    if (!rdv(stream.event-0x20+mr::kOwner,owner) || owner!=top ||
        !rdv(stream.event-0x20+0x68,nested) || !nested || nested==top ||
        !rdv(leaf->event-0x20+mr::kOwner,owner) || owner!=nested) return false;
    if (a.selected && (a.top!=top || a.nested!=nested || a.parameter!=leaf->param ||
                       a.word214!=leaf->word || a.flags214!=leaf->flags ||
                       memcmp(&a.position,&leaf->native,sizeof(double)) || memcmp(&a.value,&leaf->value,sizeof(double)))) return false;
    if (projected253 && !mr::expr::Native{}.is(nested,0,mr::expr::nxpVt252,mr::expr::nxp252))
        return false;
    if (!a.selected && projected253) a.direct254=publicStream254(points,snap.nodes,*leaf);
    a.projected253=projected253;
    a.observed253=snap; a.peers253=others253;
    a.word214=leaf->word; a.flags214=leaf->flags;
    a.note=row->id; a.stream=stream.event; a.point=leaf->event;
    a.top=top; a.nested=nested; a.parameter=leaf->param;
    a.position=leaf->native; a.value=leaf->value; a.selected=true;
    return true;
}

static bool bound(uintptr_t iface, uintptr_t event, uintptr_t data) {
    if (iface<0xe0 || event<0x20 || !data) return false;
    const uintptr_t primary=iface-0xe0;
    uintptr_t held=0,owner=0;
    return wgate(primary,"d.ctx.owner26",false) &&
           rdv(primary+0x28,held) && held==event-0x20 &&
           rdv(primary+0x30,owner) && owner==data;
}

static bool child(ProofRef& next, const ProofRef& parent, uintptr_t generic, uintptr_t first, CallObs& o) {
    if (!parent.held || !generic) return false;
    // Consume only the qualified vtable slot of the actual MEditContext@224, never
    // the fixed twin. Use the same release and call accounting as observation e8.
    const auto fn=wtarget(parent.p,"d.ne201.child3");
    if (!fn) { run.why="note_expression_child_slot_unverified"; return false; }
    ++o.started; wcall();
    next.p=reinterpret_cast<uintptr_t>(reinterpret_cast<ContextFn>(callAddress(fn))(
        reinterpret_cast<void*>(parent.p),reinterpret_cast<void*>(generic)));
    ++o.returned;
    if (!next.p) { run.why="note_expression_child_returned_null"; return false; }
    ++run.ledger.ctxObtained;
    uint32_t refs=0;
    if (next.p==parent.p || next.p==first || !proofValid(next,refs) || !releaseAddress(next)) {
        badReference("note_expression_child_reference_not_qualified");
        return false;
    }
    next.held=true;
    return true;
}

static void observe(uintptr_t root, uintptr_t part, CallObs& o, Path& path,
                    const TransportMemory& t, const History& h) {
    if (!resolve(frames[0],frameRows[0],path)) {
        run.why="existing_note_stream_point_chain_required"; return;
    }
    path.entry214=valueEvidence214(path.point);
    ProofRef owner{ProbeKind::Context}, note{ProbeKind::Context}, stream{ProbeKind::Context};
    const auto verify=[&]() {
        if (!samePlace(o,t,h) || !resolve(frames[0],frameRows[0],path) ||
            !owner.held || !midiContextBelongs(owner.p,part,frames[0].data) ||
            (note.held && !bound(note.p,path.note,path.top)) ||
            (stream.held && !bound(stream.p,path.stream,path.nested))) {
            if (!run.why) run.why="note_expression_context_owner_or_content_changed";
            return false;
        }
        return true;
    };
    takeProbe(owner,o,0,root,part);
    if (o.bound && !run.why && verify() && child(note,owner,path.note,owner.p,o) && verify()) {
        path.noteBound=true;
        if (child(stream,note,path.stream,owner.p,o) && verify()) path.streamBound=true;
        if (path.streamBound) path.observed222=scope222::inspect(path.point,path.nested,Reader{});
        if (path.streamBound) path.held259=layout259::sample(path.point,path.nested,path.entry214,path.observed222,Reader{});
        if (path.streamBound) path.held269=layout259::inner269::inspect(path.point,path.held259,Reader{});
    }
    dropProbe(stream,o); dropProbe(note,o); dropProbe(owner,o);
    o.fresh=path.noteBound && path.streamBound && !run.why && o.nRelease==3;
}

static void emit(FILE* f, const Path& path,uintptr_t root,uintptr_t part) {
    fputs(",\"note_expression\":{\"live_scope\":\"existing_MNoteChangeEvent_only\",\"chain_captured\":",f);
    fputs(jb(path.selected),f);
    fprintf(f,",\"project_root\":\"%llx\",\"part_id\":\"%llx\"",
            static_cast<unsigned long long>(root),static_cast<unsigned long long>(part));
    if (path.selected) {
        fprintf(f,",\"note_id\":\"%llx\",\"stream_id\":\"%llx\",\"point_id\":\"%llx\","
                  "\"native_note_expression_parameter_u32\":%u,\"stored_native_position\":%.17g,\"normalized_value\":%.17g",
                static_cast<unsigned long long>(path.note),static_cast<unsigned long long>(path.stream),
                static_cast<unsigned long long>(path.point),path.parameter,path.position,path.value);
    }
    fprintf(f,",\"note_context_matches\":%s,\"stream_context_matches\":%s,\"semantic_join_verified\":false,"
              "\"time_unit_verified\":false,\"value_edit_verified\":false",jb(path.noteBound),jb(path.streamBound));
    if (path.projected253) fprintf(f,",\"provider_observation\":{\"read_only\":true,\"nodes\":%u,"
        "\"values\":%u,\"rechecked_after_release\":%s}",path.observed253.nodes,path.observed253.points,jb(path.final253));
    layout259::emit(f,path.held259,path.released259);
    layout259::inner269::emit(f,path.held269,path.released269);
    if (path.projected253 && path.rechecked214 && path.direct254.count)
        fprintf(f,",\"stream_observation\":{\"schema\":254,\"point_count\":%u,\"point_index\":%u,"
                  "\"public_fields_fnv64\":\"%016llx\",\"authorizes_write\":false}",
                path.direct254.count,path.direct254.index,static_cast<unsigned long long>(path.direct254.digest));
    fputs(",\"value_profile\":{\"entry\":",f); emitEvidence214(f,path.entry214);
    fputs(",\"after_release\":",f); emitEvidence214(f,path.exit214);
    fprintf(f,",\"point_rechecked\":%s,\"slots_match\":%s,\"setter_called\":false,\"storage_initialized\":false",
            jb(path.rechecked214),jb(path.entry214.complete() && path.exit214.complete() && path.rechecked214));
    if (path.selected) fprintf(f,",\"native_note_change_word_u16\":%u,\"flags\":%u",static_cast<unsigned>(path.word214),path.flags214);
    fputc('}',f); scope222::emit(f,path.observed222); fputc('}',f);
}
} // namespace ne201
static void observeCall(int step,uintptr_t root,uintptr_t partId,CallObs& o,const TransportMemory& t,const History& h,ne201::Path& nePath) {
    if (!wbodiesOf(3)) { run.why="acquisition_body_pin_mismatch"; return; }
    if (const char* why=step==3?pointRegistryCheck():registryCheck(step==1,step==1)) { run.why=why; return; }
    if (!samePlace(o,t,h)) return;
    if (step==4) return ne201::observe(root,partId,o,nePath,t,h);
    if (step==0) {
        ProofRef a{ProbeKind::Aggregate},b{ProbeKind::Aggregate};
        takeProbe(a,o,0,root,partId);
        if (a.held && samePlace(o,t,h)) takeProbe(b,o,1,root,partId);
        if (b.p && b.p==a.p) {
            // The first reference is known. A second alias does not prove a
            // second transfer. Never touch that pointer after releasing a.
            if (b.held) { b.held=false; badReference("aggregate_same_address_not_independent"); }
            run.why="the_lookup_returned_the_same_object_twice";
        }
        o.fresh=a.held && b.held && a.p!=b.p;
        dropProbe(b,o); dropProbe(a,o);
    } else {
        const unsigned n=step==1 ? 2u:1u;
        for (unsigned i=0;i<n;++i) {
            if (i && !samePlace(o,t,h)) return;
            ProofRef a{step==2 ? ProbeKind::Context : step==3 ? ProbeKind::Point : i ? ProbeKind::CC:ProbeKind::Note};
            takeProbe(a,o,i,root,partId);
            dropProbe(a,o);
            if (run.why) return;
        }
        o.fresh=true;
    }
}

static void opAcquisitionCall(FILE* f, const char* args) {
    if (!needLevel(f, 2)) return;
    static const char* const keys[] = {"call", "expected_root", "part", "pid", "nonce", "note", "stream", "point"};
    static const char* const steps[] = {"e1", "e1b", "e8", "a2", "e8ne"};
    static const char* const effects[] = {"two empty edit objects allocated by the host and released; no project, no history", "one detached note and one detached controller event allocated and released; no part, no history",
                                          "one reference to the part's edit context taken and released", "one detached automation point allocated and released; no lane, no history",
                                          "Part, note and stream edit contexts taken and released. No edit, no Submit."};
    const char* s = nullptr; size_t n = 0; int count = 0; int step = -1; uint64_t root = 0, part = 0, nonce = 0; long long pid = 0;
    if (wc::sectionValue(args, "call", s, n, count)) for (int k = 0; k < 5; ++k) if (strlen(steps[k]) == n && !strncmp(steps[k], s, n)) step = k;
    if (step < 0) return refuseWrite(f, "call_must_be_e1_e1b_e8_or_a2");
#ifdef HOST16_E8NE_TEST_OPEN
    const bool contextProbe=HOST16_E8NE_TEST_OPEN();
#else
    constexpr bool contextProbe=false;
#endif
    if (step==4 && !contextProbe) return refuseWrite(f,"note_expression_context_observation_requires_fixture");
    if (!wc::onlyKeys(args, keys, step==4 ? 8 : 5)) return refuseWrite(f, "unknown_section_in_observation_request");
    const bool needsPart=step==2 || step==4;
    ne201::Path nePath;
    if (step==4 && (!argHex(args,"note",nePath.note) || !nePath.note ||
                    !argHex(args,"stream",nePath.stream) || !nePath.stream ||
                    !argHex(args,"point",nePath.point) || !nePath.point))
        return refuseWrite(f,"expected_note_stream_point_ids_required");
    if (!argHex(args, "expected_root", root)) return refuseWrite(f, "expected_root_required");
    if (needsPart != argHex(args, "part", part)) return refuseWrite(f, "part_is_required_for_e8_only");
    if (!wc::sectionValue(args, "pid", s, n, count) || !wc::parseInt(s, n, 1, 0xffffffffLL, pid) || !wc::sectionValue(args, "nonce", s, n, count) || n != 16 || !wc::parseHex64(s, n, nonce))
        return refuseWrite(f, "pid_and_single_use_nonce_from_status_or_report_required");
    if (static_cast<unsigned long>(pid) != GetCurrentProcessId()) return refuseWrite(f, "observation_pid_is_not_this_process");
    if (!state.nonceOutstanding || nonce != state.nonce) return refuseWrite(f, "observation_nonce_stale_or_replayed");
    state.nonceOutstanding = false;
    if (nowMs() - state.nonceIssuedMs > kNonceLifetimeMs) return refuseWrite(f, "observation_nonce_expired");
    if (const char* refusal = hostCallRefusal()) return refuseWrite(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t; static History h0, h1;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return refuseWrite(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != root) return refuseWrite(f, "expected_root_is_not_the_active_project");
    if (!guardedTransportMemory(t, g.activeRoot)) return refuseWrite(f, t.error ? t.error : "transport_memory_unavailable");
    if (!guardedHistory(h0, g.activeRoot)) return refuseWrite(f, h0.error);
    if (needsPart && !guardedPart(frames[0], frameRows[0], part, g)) return refuseWrite(f, frames[0].error);
    if (const char* busy=userBusy(&t,&h0)) return wbusy(f,busy);
    if (!live_ui::idle(h0) || !live_ui::stopped(t)) return refuseWrite(f,"requires_complete_idle_history_and_stopped_transport");
    static CallObs o; rc::resetInPlace(o); rc::resetInPlace(run);
    const unsigned long long callsBefore=state.hostCalls;
    auto sample = [&] { NativeRegionCacheScope regions; o.before=live_ui::readUI(g); };
    if (!H16_GUARD(sample, "host16_observation_thread_identity")) return refuseWrite(f,"observation_scope_read_failed");
    if (const auto* why=live_ui::problem(o.before)) return refuseWrite(f,why);
    if (!live_ui::eligible || !live_ui::same(live_ui::prior,o.before,false))
        return refuseWrite(f,"fresh_w1_window_proof_required");
    auto body=[&] { NativeRegionCacheScope regions; observeCall(step,g.activeRoot,part,o,t,h0,nePath); };
    const bool returned=H16_GUARD(body,"host16_write_acquisition_observation");
    if (!returned) {
        state.hostFault=true;
        run.why="read_chain_guarded_fault_during_host_call";
        latch("w_acquisition_observation",run.why); wdrop("host_fault");
    }
    static Registry after; static TransportMemory now;
    live_ui::Sample last;
    bool projectOK=returned && guardedRegistry(after) && g.activeRoot==after.activeRoot &&
                   g.manager==after.manager && g.activeObject==after.activeObject && g.count==after.count;
    auto observeEnd=[&]{ NativeRegionCacheScope regions; last=live_ui::readUI(after); };
    bool stable=projectOK && H16_GUARD(observeEnd,"host16_observation_end_identity") && live_ui::same(o.before,last);
    bool same=projectOK && guardedHistory(h1,after.activeRoot) && live_ui::sameHistory(h0,h1);
    bool partSame=!needsPart || (projectOK && guardedPart(frames[1],frameRows[1],part,after) &&
         frames[1].token==frames[0].token && frames[1].data==frames[0].data &&
         frames[1].partEvent==frames[0].partEvent);
    // Reacquire the leaf from the second Part frame after all context
    // releases. An unchanged outer note is insufficient evidence for its child.
    // Even an unqualified child context must not imply the projected
    // contents were unchanged merely because the primary token matched.
    if (step==4 && nePath.selected && partSame && (nePath.projected253 || (nePath.streamBound && !run.why))) {
        auto recheck214=[&] {
            NativeRegionCacheScope regions;
            nePath.final253=ne201::resolve(frames[1],frameRows[1],nePath);
            nePath.rechecked214=nePath.final253 && nePath.streamBound && !run.why;
            if (nePath.rechecked214) nePath.exit214=ne201::valueEvidence214(nePath.point);
            if (nePath.rechecked214 && nePath.held259.anchor==1)
                nePath.released259=ne201::layout259::sample(nePath.point,nePath.nested,nePath.exit214,nePath.observed222,Reader{});
            if (nePath.rechecked214 && nePath.released259.anchor==1)
                nePath.released269=ne201::layout259::inner269::inspect(nePath.point,nePath.released259,Reader{});
        };
        partSame=H16_GUARD(recheck214,"host16_ne214_point_recheck") && nePath.final253;
        if (!partSame && !run.why) run.why="note_expression_point_or_owner_changed_after_release";
    }
    bool transportSame=projectOK && guardedTransportMemory(now,after.activeRoot) && live_ui::preserved(t,now);
    stable=stable && !o.lostContext && same && partSame && transportSame && !userBusy(&now,&h1) && !hostCallRefusal();
    const bool okCalls=returned && o.started==o.returned && o.started==state.hostCalls-callsBefore;
    const bool match=!run.why && !gateLog.id && run.ledger.balanced() && o.fresh && o.refsOne &&
          okCalls && o.started==(step==4 ? 6u : step<2 ? 4u : 2u) && stable;
    if (!match) {
        if (!run.why) run.why=!projectOK ? "project_changed_or_read_failed" : !same ? "history_changed_during_the_observation" :
             !partSame ? "part_changed_during_the_observation" : !transportSame ? "transport_changed_during_the_observation" :
             !stable ? "observation_scope_interrupted" : !okCalls ? "observation_call_count_unknown" : "unexpected_acquisition_result";
        live_ui::eligible=false;
        if (!run.ledger.balanced() || !okCalls || o.started) latch("w_acquisition_observation",run.why);
    }
    wuse();
    fputs("\"ok\":",f); fputs(jb(match),f);
    fputs(",\"report_only\":true,\"step\":",f); js(f,steps[step]);
    fputs(",\"verdict\":",f); js(f,match?"matches_expectation":"differs");
    fputs(",\"why\":",f); js(f,run.why);
    fputs(",\"what_the_calls_did\":",f); js(f,match?effects[step]:"See results, observed call counts and object ledger. No Submit was requested.");
    if(step==0) fprintf(f,",\"fresh_object_each_call\":%s,\"reference_counts\":[%u,%u]",jb(o.fresh),o.refs[0],o.refs[1]);
    if(step==1) fprintf(f,",\"reference_counts\":[%u,%u]",o.refs[0],o.refs[1]);
    if (step==4) {
        ne201::emit(f,nePath,root,part);
        fputs(",\"note_expression_track_ref\":",f);
        const auto& owner229=frames[0].binding;
        if (match && partSame && nePath.rechecked214 && owner229.track && owner229==frames[1].binding)
            fprintf(f,"\"%llx\"",static_cast<unsigned long long>(owner229.track+0x20));
        else fputs("null",f);
    }
    if(needsPart) {
        fputs(",\"context_vtable\":",f); jhex(f,static_cast<uintptr_t>(o.cls));
        fprintf(f,",\"context_part_bound\":%s",jb(o.bound));
    }
    if(step==3) fprintf(f,",\"reference_counts\":[%u]",o.refs[0]);
    fprintf(f,",\"history_unchanged\":%s,\"part_unchanged\":%s,\"ledger_balanced\":%s,",jb(same),needsPart?jb(partSame):"null",jb(run.ledger.balanced()));
    emitLedger(f);
    fputs(",\"gate\":",f); emitGateLog(f,true);
    fprintf(f,",\"submitted\":false,\"switches_anything_on\":false,\"host_calls_this_request\":%llu,",state.hostCalls-callsBefore);
    emitLevelMembers(f);
    live_ui::emit(f,o.before,stable);
    fprintf(f,",\"attempted_calls\":%u,\"returned_calls\":%u,\"observation_complete\":%s,\"transport_preserved\":%s,\"lookup_results\":[",
            o.started,o.returned,jb(okCalls),jb(transportSame));
    bool allOK=o.nResult==(needsPart ? 0u : step==3 ? 1u : 2u);
    for (unsigned i=0;i<o.nResult && i<2;++i) { if(i) fputc(',',f); fprintf(f,"%d",o.results[i]); if(o.results[i]!=0) allOK=false; }
    fprintf(f,"],\"all_lookups_succeeded\":%s,\"release_results\":[",jb(allOK));
    for (unsigned i=0;i<o.nRelease && i<3;++i) { if(i) fputc(',',f); fprintf(f,"%u",o.releaseValues[i]); }
    fprintf(f,"],\"project_touched\":%s,\"host_verified_on_build\":false}",match?"false":"null");
}

