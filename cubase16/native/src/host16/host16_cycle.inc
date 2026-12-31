// R20-A §1. There is no blind toggle command here. W5 sets an absolute bool via
// TransportDevice@704 slot 15. The independent slot-16 getter must agree with the parameter.
namespace p7 {
struct CycleRequest {
    Scope scope;
    bool expected = false, wanted = false, playing = false;
    double position = 0., left = 0., right = 0.;
    p0_transport::MeterAnchor sample;
    bool follows = false, phraseIdle = false;
};
static bool flag(Text& s, Text key, bool& result) {
    Text v;
    if (!p0_transport::take(s, key, v) || (v != "0" && v != "1")) return false;
    result = v == "1"; return true;
}
static bool parseCycle(Text s, CycleRequest& q) {
    Text v;
    if (!(parseScope(s, q.scope) && flag(s, "expected_cycle=", q.expected) && flag(s, "enabled=", q.wanted) &&
        flag(s, "expected_playing=", q.playing) &&
        p0_transport::take(s, "expected_position_seconds=", v) && p0_transport::seconds(v, q.position) &&
        p0_transport::take(s, "expected_left_seconds=", v) && p0_transport::seconds(v, q.left) &&
        p0_transport::take(s, "expected_right_seconds=", v) && p0_transport::seconds(v, q.right))) return false;
    if (s.empty()) return true;
    if (s == "phrase_idle=1" && !q.playing) { q.phraseIdle = true; return true; }
    return p0_transport::take(s, "stop_sample=", v) && q.sample.parse(v) && s.empty();
}
struct CycleState {
    TransportMemory t;
    bool api = false, read = false;
    unsigned char hold = 0;
    unsigned long long sampleTick = 0;
};
// Ordinary Cycle still compares just the requested bit. Only an explicit
// phrase pause/resume asks for the stopped frame the client observed.
// Wire values round-trip the native seconds with 17 significant digits.
static bool phraseIdleMatches(const CycleRequest& q, const TransportMemory& t) {
    return !q.phraseIdle || (!t.playing.value && !t.recording.value &&
        t.models[0].stored == q.position && t.models[1].stored == q.left && t.models[2].stored == q.right);
}
static bool cycleReadable(const TransportMemory& t) {
    if (!t.cycleParameter.read || !t.cycleGuardsRead || !t.playing.read || !t.recording.read || t.api != t.main + kTransportApiOffset) return false;
    for (unsigned i = 0; i < 3; ++i) if (!t.models[i].ok || !std::isfinite(t.models[i].stored)) return false;
    return true;
}
static bool sameCycleOwner(const CycleState& a, const CycleState& b) { return a.t.main == b.t.main && a.t.api == b.t.api; }
static bool sameCycleGuards(const CycleState& a, const CycleState& b) {
    return a.t.cycleGuardByte == b.t.cycleGuardByte && a.t.cycleGuardQword == b.t.cycleGuardQword;
}
static const char* readCycle(CycleRequest& q, CycleState& out, const CycleState* before, bool prior) {
    out.read = false;
    if (const char* why = current(q.scope, out.t)) return why;
    out.sampleTick = q.sample.tick ? nowMs() : 0ULL;
    if (!cycleReadable(out.t) || (before && !sameCycleOwner(*before, out))) return "cycle_transport_or_project_changed";
    if (prior && before && !sameCycleGuards(*before, out)) return "cycle_guard_changed_between_reads";
    if (prior && out.t.cycleParameter.value != q.expected) return "cycle_changed_since_observation";
    if (prior && !phraseIdleMatches(q, out.t)) return "phrase_idle_transport_changed";
    if (prior && out.t.cycleGuardQword) return "cycle_is_guarded_by_alternate_engine";
    if (!before) if (const char* why = approve(q.scope, Access::Cycle, out.t.api)) return why;
    if (!permitted(q.scope, Access::Cycle, out.t.api)) return "p7_cycle_approval_changed";
    bool ok = false;
    auto body = [&] {
        NativeRegionCacheScope regions;
        const auto m = out.t.main;
        if (!rdv(m + kHold, out.hold)) return;
        const uintptr_t getter = gatedTarget(out.t.api, "transport.api.slot16");
        if (!getter || !permitted(q.scope, Access::Cycle, out.t.api)) return;
        wcall();
        out.api = reinterpret_cast<FlagFn>(callAddress(getter))(reinterpret_cast<void*>(out.t.api));
        ok = true;
    };
    if (!H16_GUARD(body, "p7_cycle_getter")) { fault("p7_cycle_getter"); return "cycle_getter_fault"; }
    if (!ok) return "cycle_getter_or_hold_unqualified";
    out.read = true;
    if (out.api != out.t.cycleParameter.value) return "cycle_parameter_and_getter_differ";
    if (prior && q.wanted && !q.expected && out.hold) return "host_selection_loop_holds_cycle";
    return scope(q.scope);
}
static bool followsSample(const CycleRequest& q, const TransportMemory& t, unsigned long long tick) {
    p0_transport::Snapshot row;
    row.position = t.models[0].stored; row.left = t.models[1].stored; row.right = t.models[2].stored;
    row.playing = t.playing.value; row.recording = t.recording.value;
    row.cycle = q.expected;  // compare the approach to the toggle, not the intended new flag
    return q.sample.agrees(row, tick);
}
static const char* setCycle(CycleRequest& q, const CycleState& before, bool& called) {
    static CycleState last;
    if (const char* why = current(q.scope, last.t)) return why;
    if (!cycleReadable(last.t) || !sameCycleOwner(before, last) || !sameCycleGuards(before, last) || last.t.cycleParameter.value != q.expected)
        return "cycle_changed_before_set";
    if (!phraseIdleMatches(q, last.t)) return "phrase_idle_transport_changed";
    bool gate = false;
    const char* why = nullptr;
    auto body = [&] {
        NativeRegionCacheScope regions;
        if (!rdv(last.t.main + kHold, last.hold) || last.hold != before.hold || (q.wanted && last.hold)) {
            why = "selection_cycle_hold_changed"; return;
        }
        const uintptr_t setter = ftarget(cycleGate, last.t.api, "p7.tr.setCycle");
        if (!setter) return;
        gate = true;
        if ((why = scope(q.scope))) return;
        // No getter, registration or other host call between this final read and the single setter.
#ifdef HOST16_READ_CHAIN_TEST_STEP
        HOST16_READ_CHAIN_TEST_STEP("cycle_before_last_transport");
#endif
        static TransportMemory fresh;
        if (!guardedTransportMemory(fresh, q.scope.root) || !cycleReadable(fresh) || fresh.main != last.t.main || fresh.api != last.t.api ||
            fresh.cycleParameter.value != q.expected || fresh.cycleGuardByte != last.t.cycleGuardByte ||
            fresh.cycleGuardQword != last.t.cycleGuardQword) { why = "cycle_transport_changed_at_set"; return; }
        if (!phraseIdleMatches(q, fresh)) { why = "phrase_idle_transport_changed"; return; }
        q.follows = q.sample.tick && followsSample(q, fresh, nowMs());
        unsigned char finalHold = 0;
        if (!rdv(fresh.main + kHold, finalHold) || finalHold != last.hold ||
            ftarget(cycleGate, fresh.api, "p7.tr.setCycle") != setter) { why = "cycle_member_or_slot_changed_at_set"; return; }
        if ((why = scope(q.scope))) return;
        if (!permitted(q.scope, Access::Cycle, fresh.api)) { why = "p7_cycle_approval_changed_at_set"; return; }
        using Setter = void (*)(void*, bool);
        called = true; wcall();
        reinterpret_cast<Setter>(callAddress(setter))(reinterpret_cast<void*>(fresh.api), q.wanted);
    };
    if (!H16_GUARD(body, "p7_cycle_setter")) { fault("p7_cycle_setter"); return "cycle_setter_fault"; }
    return why ? why : gate && called ? nullptr : "cycle_setter_gate_refused";
}
static const char* cycleAction(CycleRequest& q, CycleState& a, CycleState& b, bool& called, bool& verifiedAfter) {
    if (const char* why = bind(q.scope, 5)) return why;
    if (const char* why = readCycle(q, a, nullptr, true)) return why;
    if (const char* why = readCycle(q, b, &a, true)) return why;
    if (a.hold != b.hold || a.api != b.api) return "cycle_changed_between_reads";
    if (q.wanted != q.expected) {
        if (const char* why = setCycle(q, b, called)) return why;
        b.read = false;
        if (const char* why = readCycle(q, b, &a, false)) return why;   // the flag as it reads now is the proof (15 the same)
    }
    verifiedAfter = true;
    return b.api == q.wanted ? nullptr : "cycle_requested_value_not_observed";
}
static void emitCycleSnapshot(FILE* f, const CycleState& row, bool trusted) {
    if (!trusted) { fputs("null", f); return; }
    fprintf(f, "{\"position_seconds\":%.17g,\"left_seconds\":%.17g,\"right_seconds\":%.17g,"
               "\"playing\":%s,\"recording\":%s,\"cycle_enabled\":%s,\"cycle_parameter\":%s}",
            row.t.models[0].stored, row.t.models[1].stored, row.t.models[2].stored,
            jb(row.t.playing.value), jb(row.t.recording.value), jb(row.api), jb(row.t.cycleParameter.value));
}
static void cycle(FILE* f, const char* args) {
    CycleRequest q;
    if (!requireLevel(f, q.scope, 5)) return;
    if (const char* busy = hostBusyReason()) return busy15(f, busy);   // try later, as every other transport request
    static CycleState a, b; a.read = b.read = false;
    bool called = false, verifiedAfter = false;
    const bool parsed = parseCycle(args,q);
    const char* why = parsed ? cycleAction(q, a, b, called, verifiedAfter) : "invalid_scoped_cycle_request";
    head(f, q.scope, "set_transport_cycle", why, false, called);
    if (parsed && q.phraseIdle) fprintf(f, ",\"phrase_idle_matched_before_set\":%s", jb(called));
    if (!why && called && verifiedAfter && q.follows && b.sampleTick && followsSample(q, b.t, b.sampleTick))
        fprintf(f, ",\"transport_tick_ms\":%llu", b.sampleTick);
    fprintf(f, ",\"executed\":%s,\"effect_verified\":%s,\"no_op\":%s,\"result_unknown\":%s,"
               "\"cycle_before\":%s,\"cycle_requested\":%s,\"cycle_enabled\":%s,\"cycle_parameter\":%s,"
               "\"cycle_selection_hold\":%s,\"readback_observed\":%s,"
               "\"playing\":%s,\"recording\":%s,\"position_seconds\":",
        jb(called), jb(!why), jb(!why && !called), jb(why && called), a.read ? jb(a.api) : "null", parsed ? jb(q.wanted) : "null",
        verifiedAfter ? jb(b.api) : "null", verifiedAfter ? jb(b.t.cycleParameter.value) : "null",
        a.read ? jb(a.hold != 0) : "null", jb(verifiedAfter),
        verifiedAfter ? jb(b.t.playing.value) : "null", verifiedAfter ? jb(b.t.recording.value) : "null");
    if (verifiedAfter) fprintf(f, "%.17g", b.t.models[0].stored); else fputs("null", f);
    fputs(",\"cycle_readback\":\"TransportDevice.slot16_and_cycle_parameter\",\"restore_performed\":false",f);
    fputs(",\"before\":",f); emitCycleSnapshot(f, a, a.read);
    fputs(",\"after\":",f); emitCycleSnapshot(f, b, verifiedAfter);
    tail(f);
}
} // namespace p7

