// R18-B second pass (2026-12-22): the W5 family "transport" (w5_transport). Included by host16_tracks_write.inc
// inside namespace host16_read_chain::wr. Built and offline-tested; NOT host-verified. Default OFF: the op needs rung 5,
// reached only by the ladder (its proof: a verified W2 command, a fresh report of this family's rows, a single-use nonce).
//
//   set_transport_locators:expected_pid=<dec>:expected_root=<hex>:left_seconds=<num>:right_seconds=<num>    W5
//
// The 15 route exactly (p0_transport_operations.inc run(Action::Locators), p0_transport_core.hpp): the same grammar
// (p0_transport::parse), the same snapshot (api getters slots 5 / 7 / 16 / 8 / 13 / 14 / 36 / 38, the High read rows of
// the read chain; punch link = the parameter bit), the same eligibility (locator block byte, alternate engine null,
// component class + engine = bound engine, all re-read: memory only), the same bounds, the same no-op, the same single
// write (TransportDevice@704 slot 12 setLocators(api, left, right) = 0x2b4dc20, 15 0x3462fa0), the same readback (two
// reads equal, p0_transport::verified) and the same reply members. Cubase keeps no undo entry for the locators (15 the
// same), so no history is read and a take is no reason (15 the same).
//
// 15 -> 16 differences (named):
//  - punch points LINKED to the locators (an ordinary transport parameter): they move along, as by hand; the reply shows the new values.
// Ordinary host entry. Leave internal checks to Cubase. Do not inspect or call the checks directly.
//    that query is off limits on 16. Ruling of 2026-12-24, as a hand does it: the locators are written once and read back; punch points that
//    moved along are put back with their own setters (api slots 37 / 39, sealed map fable-static/punch), read again and reported. The two
//    setters are gated BEFORE the locators are written: what could not be put back is not moved.
//  - recorded in stepRung[5]: a verified set followed (same climb, same project, nothing else moved the locators) by a verified set
//    that restores the exact prior left / right sets stepRung[5] (the locators have no undo entry: the restore IS the
//    exact way back, as a human does it).
namespace tlp = host16::tracks_transport_profile;
namespace tlf = host16::tracks_transport_profile::facts;
static const GateTable kTransportTable = {tlp::kTransportTargets, tlp::kTransportTargetCount, tlp::kTransportBodies, tlp::kTransportBodyCount};
using SetLocatorsFn = void (*)(void*, double, double);
#include "host16_punch_profile.inc"

// Used only for an explicit project_select range edit on 16. Decimal seconds
// use the same round-trip conversion as the transport request and reply.
struct RangeFrame412 {
    unsigned long long epoch = 0;
    double left = 0, right = 0, pin = 0, pout = 0;
    bool linked = false;
    bool parse(std::string_view& tail, bool punch) {
        std::string_view field;
        using p0_transport::take;
        using p0_transport::number;
        using p0_transport::seconds;
        if (!take(tail,"expected_epoch=",field) || !number(field,epoch) ||
            !take(tail,"l=",field) || !seconds(field,left) ||
            !take(tail,"r=",field) || !seconds(field,right)) return false;
        if (!punch) return left < right;
        if (!take(tail,"link=",field) || (field!="0" && field!="1")) return false;
        linked = field=="1";
        if (linked && (!take(tail,"pin=",field) || !seconds(field,pin) ||
                       !take(tail,"pout=",field) || !seconds(field,pout))) return false;
        return tail.empty();
    }
    bool matches(const p0_transport::Snapshot& s) const {
        return epoch==state.scopeEpoch && s.left==left && s.right==right;
    }
    bool permitsMove(const p0_transport::Snapshot& s) const {
        return matches(s) && linked==s.punchLinked &&
            (!linked || (!s.recording && pin==s.punchIn && pout==s.punchOut));
    }
};

struct LocatorProof { bool armed = false; uintptr_t root = 0; unsigned long long epoch = 0, raisedAtMs = 0; double priorLeft = 0, priorRight = 0, setLeft = 0, setRight = 0; };
static LocatorProof lproof;
struct LocatorCounters { unsigned long long submitted = 0, verified = 0, noOps = 0, restores = 0; };
static LocatorCounters lcount;
// one read of the 15 snapshot: memory (identity, models, bits) + the api getters (calls, gated, counted by the read chain)
struct LocatorRead { TransportMemory t; TransportCalls x; bool ok = false, mismatch = false; const char* why = "not_read"; };
static LocatorRead lBefore, lGate, lAfter, lCheck;   // static: never on the host thread's stack
static bool readLocators(LocatorRead& r, uintptr_t root) {
    rc::resetInPlace(r.x); r.ok = false; r.mismatch = false;
    if (!guardedTransportMemory(r.t, root)) { r.mismatch = r.t.identityMismatch; r.why = r.t.error ? r.t.error : "transport_memory_unavailable"; return false; }
    auto body = [&] { NativeRegionCacheScope regions; transportCallsBody(r.x, r.t); };
    if (!H16_GUARD(body, "host16_tracks_transport_read")) { r.why = "read_chain_guarded_fault_during_host_call"; r.mismatch = true; state.hostFault = true; return false; }
    if (!r.x.ok) { r.mismatch = r.x.mismatch; r.why = r.x.error ? r.x.error : "transport_getters_unavailable"; return false; }
    // an unreadable link state reads as not linked: the punch points are then kept where they are
    r.ok = true; r.why = nullptr; return true;
}
// 15 eligible(): memory only (the locator block byte, no alternate engine, the component's engine is the bound one)
static bool locatorsEligible(const LocatorRead& r, uintptr_t& engine) {
    engine = 0;
    bool ok = false;
    auto body = [&] {
        NativeRegionCacheScope regions;
        unsigned char blocked = 1; uintptr_t alternate = 1, component = 0, bound = 0;
        if (!rdv(r.t.main + tlf::kLocatorBlockInMain, blocked) || blocked) return;
        if (!rdv(r.t.main + tlf::kAlternateEngineInMain, alternate) || alternate) return;
        if (!rdv(state.base + tlf::kComponentSlotRva, component) || !component || !fgate(kTransportTable, component, "l.component.engine(memory)", false)) return;
        if (!rdv(component + tlf::kEngineInComponent, engine) || !engine || !rdv(r.t.main + tlf::kBoundEngineInMain, bound) || bound != engine) return;
        ok = true;
    };
    if (!H16_GUARD(body, "host16_tracks_transport_eligible")) return false;
    return ok;
}
static bool inLimits(double v, const ModelValue& m) { return m.ok && v >= m.first && v <= m.last; }

static void emitLocatorSnapshot(FILE* f, const p0_transport::Snapshot* s) {
    if (!s) { fputs("null", f); return; }
    fprintf(f, "{\"position_seconds\":%.17g,\"left_seconds\":%.17g,\"right_seconds\":%.17g,\"punch_in_seconds\":%.17g,\"punch_out_seconds\":%.17g,\"punch_linked_to_cycle\":%s,\"playing\":%s,\"recording\":%s,\"cycle_enabled\":%s,\"punch_reader\":\"native_punch_in_out\"}",
            s->position, s->left, s->right, s->punchIn, s->punchOut, jb(s->punchLinked), jb(s->playing), jb(s->recording), jb(s->cycle));
}
// the 15 result() members in the 15 order; the 16 members follow before the closing brace
static void locatorResult(FILE* f, bool ok, bool submitted, const char* error, const p0_transport::Snapshot* before, const p0_transport::Snapshot* after, unsigned long long tick = 0) {
    const bool changed = before && after && !p0_transport::sameSnapshot(*before, *after);
    fprintf(f, "\"ok\":%s,\"read_only\":false,\"submitted\":%s,\"verified\":%s,\"readback_observed\":%s,\"effect_verified\":%s,\"changed\":",
            jb(ok), jb(submitted), jb(ok), jb(after != nullptr), jb(ok));
    fputs(before && after ? jb(changed) : "null", f);
    fputs(",\"before\":", f); emitLocatorSnapshot(f, before);
    fputs(",\"after\":", f); emitLocatorSnapshot(f, after);
    if (ok && tick && after && after->playing && !after->recording)
        fprintf(f, ",\"transport_tick_ms\":%llu", tick);
    fputs(",\"error\":", f); js(f, error);
}
static void locatorTail(FILE* f, unsigned long long calls, bool touched, const char* resolver = nullptr) {
    if (resolver) { fputs(",\"live_observation_that_resolves_it\":", f); js(f, resolver); }
    fprintf(f, ",\"host_calls_this_request\":%llu,\"undo_entry\":\"none(the host keeps no undo entry for the locators; 15 the same)\",", calls); emitLevelMembers(f);
    fprintf(f, ",\"project_touched\":%s,\"saved\":false,\"host_verified_on_build\":false}", jb(touched));
}
static void locatorRefusal(FILE* f, const char* why, const p0_transport::Snapshot* before, unsigned long long calls, const char* resolver = nullptr) {
    ++ws.refusals;
    locatorResult(f, false, false, why, before, nullptr);
    locatorTail(f, calls, false, resolver);
}
static bool punchSettersReady(uintptr_t api) {   // memory only
    bool ok = false;
    auto body = [&] { NativeRegionCacheScope regions; ok = ftarget(kPunchTable, api, "l.api.setPunchIn") && ftarget(kPunchTable, api, "l.api.setPunchOut"); };
    return H16_GUARD(body, "host16_tracks_transport_punch_gate") && ok;
}
// What became of the punch points in one locator write.
struct PunchResult {
    bool moved = false; unsigned calls = 0; double in = 0, out = 0;   // moved: not linked, yet they went along; in / out: where to
    bool back(const p0_transport::Snapshot& b, const p0_transport::Snapshot* a) const { return a && a->punchIn == b.punchIn && a->punchOut == b.punchOut; }
};
// Puts back what moved: each setter at most once, the locators are not written again. false: a fault inside the host.
static bool restorePunch(PunchResult& p, uintptr_t api, const p0_transport::Snapshot& b) {
    auto put = [&](const char* id, double seconds) {
        const uintptr_t t = ftarget(kPunchTable, api, id); if (!t) return;
        ++p.calls; wcall(); reinterpret_cast<void (*)(void*, double)>(callAddress(t))(reinterpret_cast<void*>(api), seconds);
    };
    auto body = [&] {
        NativeRegionCacheScope regions;
        auto in = [&] { if (p.in != b.punchIn) put("l.api.setPunchIn", b.punchIn); };
        auto out = [&] { if (p.out != b.punchOut) put("l.api.setPunchOut", b.punchOut); };
        if (b.punchIn > p.out) { out(); in(); } else { in(); out(); }   // in <= out holds after every step
    };
    return H16_GUARD(body, "host16_tracks_transport_punch_restore");
}
static void emitPunch(FILE* f, const PunchResult& p, const p0_transport::Snapshot& b, const p0_transport::Snapshot* a, bool linkRead) {
    const bool same = p.back(b, a);
    const char* what = p.moved ? (!a ? "unknown" : same ? "restored" : "not_restored") : !a ? "unknown" : same ? "unchanged" : b.punchLinked ? "followed_the_locators" : "not_restored";
    fputs(",\"punch_points\":", f); js(f, what); fprintf(f, ",\"punch_restore_calls\":%u", p.calls);
    if (p.moved) fprintf(f, ",\"punch_points_after_locator_write\":{\"punch_in_seconds\":%.17g,\"punch_out_seconds\":%.17g}", p.in, p.out);
    if (!strcmp(what, "unchanged") || !strcmp(what, "followed_the_locators") || (b.punchLinked && !a)) return;
    char text[512];
    if (!strcmp(what, "restored")) snprintf(text, sizeof(text), linkRead ? "Cubase moved the punch points with the locators although they are not linked. They were put back to %.6f / %.6f s."
        : "Cubase moved the punch points with the locators. Whether they are linked could not be read, so they were put back to %.6f / %.6f s. If they are linked in Cubase, look at them there.", b.punchIn, b.punchOut);
    else if (a) snprintf(text, sizeof(text), "The punch points are not where they were: before %.6f / %.6f s, now %.6f / %.6f s. Tell the user, or set them back in Cubase. Do not send the locators again.", b.punchIn, b.punchOut, a->punchIn, a->punchOut);
    else snprintf(text, sizeof(text), "The punch points could not be read after the locators were set. Before they were at %.6f / %.6f s. Look at them in Cubase and do not send the locators again.", b.punchIn, b.punchOut);
    fputs(",\"punch_points_note\":", f); js(f, text);
}
static void locatorFault(FILE* f, bool submitted, unsigned long long calls, const p0_transport::Snapshot* before = nullptr) {
    state.hostFault = true; latch("w5_locators", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
    fprintf(f, "\"ok\":false,\"read_only\":false,\"submitted\":%s,\"verified\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"state_unknown\":true,\"host_calls_this_request\":%llu,", jb(submitted), calls);
    if (before) { fputs("\"before\":", f); emitLocatorSnapshot(f, before); fputc(',', f); }   // where the punch points and the locators were
    emitLevelMembers(f); fputs(",\"project_touched\":null,\"what_to_do\":\"look at the Cubase transport panel: left / right locators and punch in / out; the bridge is latched\"}", f);
}

static void opSetLocators(FILE* f, const char* args, const double* stoppedAt = nullptr) {   // stoppedAt: the 15 guard of locators_if_stopped
    if (!needLevel(f, 5)) return;
    const unsigned long long callsBefore = state.hostCalls;
    p0_transport::Request q;
    std::string_view wire412(args ? args : "");
    const auto suffix412=wire412.find(":expected_epoch=");
    RangeFrame412 frame412;
    if (suffix412!=wire412.npos) {
        auto tail=wire412.substr(suffix412+1);
        wire412=wire412.substr(0,suffix412);
        if (stoppedAt || !frame412.parse(tail,true))
            return locatorRefusal(f,"invalid_scoped_transport_request",nullptr,0);
    }
    if (!p0_transport::parse(wire412, p0_transport::Action::Locators, q)) return locatorRefusal(f, "invalid_scoped_transport_request", nullptr, 0);
    if (q.pid != GetCurrentProcessId()) return locatorRefusal(f, "transport_profile_or_active_project_changed", nullptr, 0);
    if (const char* refusal = hostCallRefusal()) return locatorRefusal(f, refusal, nullptr, 0);
    gateLogReset();
    static Registry g, g2;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return locatorRefusal(f, "transport_profile_or_active_project_changed", nullptr, 0); }
    if (!g.activeRoot || g.activeRoot != q.root) return locatorRefusal(f, "transport_profile_or_active_project_changed", nullptr, 0);
    // the gates of the one write this request can make (+ the eligibility row), before any host call
    bool gated = false;
    auto gates = [&] { NativeRegionCacheScope regions; gated = fbodies(kTransportTable) && twImageGate(tlp::kTransportTargets[0]); };
    if (!H16_GUARD(gates, "host16_tracks_transport_gates") || !gated) {
        ++ws.refusals;
        fputs("\"ok\":false,\"read_only\":false,\"submitted\":false,\"verified\":false,\"error\":\"locator_call_targets_or_body_pins_unqualified\",\"gate\":", f); emitGateLog(f, true);
        fputs(",\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
    }
    if (const char* busy = hostBusyReason()) return busy15(f, busy);
    // before (15 readState)
    if (!readLocators(lBefore, g.activeRoot)) {
        if (state.hostFault) return locatorFault(f, false, state.hostCalls - callsBefore);
        if (lBefore.mismatch) latch("7_transport", lBefore.why);
        return locatorRefusal(f, "native_transport_seconds_state_unavailable", nullptr, state.hostCalls - callsBefore);
    }
    const p0_transport::Snapshot& b = lBefore.x.values;
    if (p0_transport::needsSeparatePunchPoints(b, q) && !punchSettersReady(lBefore.t.api))
        return locatorRefusal(f, "unlinked_punch_points_cannot_be_preserved", &b, state.hostCalls - callsBefore,
                              "the punch setters do not match this Cubase build, so moved punch points could not be put back: link the punch points to the locators in Cubase and call again, or set the locators by hand; nothing was moved");
    // 15 eligible + gate re-read: same snapshot, same engine, same project
    uintptr_t engine = 0, engineNow = 0;
    const bool eligibleBefore = locatorsEligible(lBefore, engine);
    const bool reread = readLocators(lGate, g.activeRoot);
    if (state.hostFault) return locatorFault(f, false, state.hostCalls - callsBefore);
    if (!eligibleBefore || !reread || lGate.t.main != lBefore.t.main || !p0_transport::sameSnapshot(b, lGate.x.values) ||
        !guardedRegistry(g2) || g2.activeRoot != g.activeRoot || !locatorsEligible(lGate, engineNow) || engine != engineNow ||
        !freshProject(q.root, ws.scopeEpoch) || !granted(5))
        return locatorRefusal(f, "transport_local_owner_or_state_changed", &b, state.hostCalls - callsBefore);
    const p0_transport::Snapshot& gv = lGate.x.values;
    if (suffix412!=wire412.npos && !frame412.permitsMove(gv))
        return locatorRefusal(f,"range_locator_owner_changed",&b,state.hostCalls - callsBefore);
    if (stoppedAt && (gv.playing || gv.recording || gv.position != *stoppedAt))   // 15: only for the Stop -> Move -> Resume fallback
        return locatorRefusal(f, "transport_changed_after_stop", &b, state.hostCalls - callsBefore);
    if (!inLimits(q.first, lGate.t.models[1]) || !inLimits(q.second, lGate.t.models[2]))
        return locatorRefusal(f, "transport_seconds_outside_native_bounds", &b, state.hostCalls - callsBefore);
    if (p0_transport::requested(gv, q, p0_transport::Action::Locators)) {   // the 15 no-op: nothing written
        ++lcount.noOps; wuse();
        locatorResult(f, true, false, nullptr, &b, &gv, lGate.x.positionTick);
        return locatorTail(f, state.hostCalls - callsBefore, false);
    }
    if (gv.punchLinked && (!inLimits(q.first, lGate.t.models[3]) || !inLimits(q.second, lGate.t.models[4])))
        return locatorRefusal(f, "linked_punch_seconds_outside_native_bounds", &b, state.hostCalls - callsBefore);
    if (const char* busy = hostBusyReason()) return busy15(f, busy);
    // the write: ONE gated call (15 write(): api slot 12 (api, left, right))
    bool called = false;
    auto write = [&] {
        NativeRegionCacheScope regions;
        const uintptr_t t = ftarget(kTransportTable, lGate.t.api, "l.api.setLocators");
        if (!t) return;
        called = true; wcall();
        reinterpret_cast<SetLocatorsFn>(callAddress(t))(reinterpret_cast<void*>(lGate.t.api), q.first, q.second);
    };
    if (!H16_GUARD(write, "host16_tracks_transport_write")) return locatorFault(f, called, state.hostCalls - callsBefore, &b);
    if (!called) {
        ++ws.refusals;
        fputs("\"ok\":false,\"read_only\":false,\"submitted\":false,\"verified\":false,\"error\":\"locator_call_targets_or_body_pins_unqualified\",\"gate\":", f); emitGateLog(f, true);
        fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
    }
    ++lcount.submitted;
    PunchResult punch;
    if (!b.punchLinked) {
        bool seen = false;
        for (int i = 0; i < 2 && !seen && !state.hostFault; ++i)   // one more look before the punch points are given up
            seen = freshProject(g.activeRoot, ws.scopeEpoch) && granted(5) && readLocators(lAfter, g.activeRoot) && lAfter.t.main == lGate.t.main;
        if (state.hostFault) return locatorFault(f, true, state.hostCalls - callsBefore, &b);
        if (seen) {
            punch.in = lAfter.x.values.punchIn; punch.out = lAfter.x.values.punchOut;
            punch.moved = punch.in != b.punchIn || punch.out != b.punchOut;
            if (punch.moved && !restorePunch(punch, lAfter.t.api, b)) return locatorFault(f, true, state.hostCalls - callsBefore, &b);
        }
    }
    // readback (15: two reads equal, eligible with the same engine, verified())
    const bool observed = freshProject(g.activeRoot, ws.scopeEpoch) && granted(5) && readLocators(lAfter, g.activeRoot) &&
                          lAfter.t.main == lGate.t.main && freshProject(g.activeRoot, ws.scopeEpoch) && readLocators(lCheck, g.activeRoot) && lCheck.t.main == lAfter.t.main &&
                          p0_transport::sameSnapshot(lAfter.x.values, lCheck.x.values) && guardedRegistry(g2) && g2.activeRoot == g.activeRoot;
    if (state.hostFault) return locatorFault(f, true, state.hostCalls - callsBefore, &b);
    const p0_transport::Snapshot& a = lAfter.x.values;
    const bool exact = observed && locatorsEligible(lAfter, engineNow) && engine == engineNow && p0_transport::verified(b, a, q, p0_transport::Action::Locators);
    // recorded: this set restores the exact locators before our previous verified set (nothing else moved them since)
    bool restoredPrior = false;
    if (exact) {
        ++lcount.verified;
        restoredPrior = lproof.armed && lproof.epoch == state.scopeEpoch && lproof.root == g.activeRoot && lproof.raisedAtMs == ws.raisedAtMs && b.left == lproof.setLeft && b.right == lproof.setRight &&
                        q.first == lproof.priorLeft && q.second == lproof.priorRight;
        if (restoredPrior) {
            ++lcount.restores; lproof = LocatorProof{};
            if (granted(5)) prove(ws.stepRung[5], g.activeRoot);   // recorded (no rung stands on it): a W5 locator set restored to the exact prior values
        } else {
            lproof.armed = true; lproof.epoch = state.scopeEpoch; lproof.root = g.activeRoot; lproof.raisedAtMs = ws.raisedAtMs;
            lproof.priorLeft = b.left; lproof.priorRight = b.right; lproof.setLeft = q.first; lproof.setRight = q.second;
        }
    } else lproof = LocatorProof{};
    wuse();
    if (exact && lBefore.x.positionTick && lAfter.x.positionTick)
        fprintf(f, "\"transport_move_samples\":{\"before_ms\":%llu,\"gate_ms\":%llu,\"gate_seconds\":%.17g,"
                   "\"check_ms\":%llu,\"check_seconds\":%.17g},",
                lBefore.x.positionTick, lGate.x.positionTick, gv.position, lCheck.x.positionTick, lCheck.x.values.position);
    locatorResult(f, exact, true, exact ? nullptr : !b.punchLinked && (punch.moved || observed) && !punch.back(b, observed ? &a : nullptr) ? "punch_points_moved_not_restored" : "transport_effect_unverified_inspect_current_state", &b, observed ? &a : nullptr, lAfter.x.positionTick);
    emitPunch(f, punch, b, observed ? &a : nullptr, lBefore.t.punchLinked.read);
    fprintf(f, ",\"punch_link_state_read\":%s,\"restored_prior_locators\":%s,\"w5_restore_recorded\":%s", jb(lBefore.t.punchLinked.read), jb(restoredPrior), jb(ws.stepRung[5]));
    fputs(",\"route\":\"TransportDevice@704 slot 12 setLocators (0x2b4dc20; 15 0x3462fa0)\"", f);
    locatorTail(f, state.hostCalls - callsBefore, true);
}

#include "host16_p7_profile.inc"
#include "host16_p7_common.inc"
#include "host16_cycle.inc"
#include "host16_commands.inc"
// ── the family: its op ids, report rows, ladder listing ──
static constexpr twc::OpRow kTransportRows[] = {
    {"set_transport_locators", "locators", twc::Wiring::Wired, 5, nullptr, nullptr},
    {"set_transport_cycle", "transport", twc::Wiring::Wired, 5, nullptr, nullptr},
    {"list_native_commands", "command_catalog", twc::Wiring::Wired, 2, nullptr, nullptr},
    {"query_command_state", "command_catalog", twc::Wiring::Wired, 2, nullptr, nullptr},
};
constexpr size_t kTransportRowCount = sizeof(kTransportRows) / sizeof(kTransportRows[0]);
static bool transportOwns(const char* op, size_t n) {
    for (const auto& row : kTransportRows) if (strlen(row.op) == n && !memcmp(row.op, op, n)) return true;
    return false;
}
static bool transportDispatch(FILE* f, const char* op, size_t n) {
    if (!transportOwns(op, n)) return false;
    const std::string_view name(op, n);
    if (name == "set_transport_locators") opSetLocators(f, argsOf(op));
    else if (name == "set_transport_cycle") p7::cycle(f, argsOf(op));
    else if (name == "list_native_commands" || name == "query_command_state") p7::catalog(f,argsOf(op),name == "query_command_state");
    else return false;
    return true;
}
static bool transportReport(FILE* f) {   // the report-only rows of rung 5 (no host call)
    const bool rows = freport(f, "transport", kTransportTable, tlp::kTransportTargetStage);
    fprintf(f, ",\"transport_locators\":{\"proof_armed\":%s,\"submitted\":%llu,\"verified\":%llu,\"no_ops\":%llu,\"restores\":%llu}",
            jb(lproof.armed), lcount.submitted, lcount.verified, lcount.noOps, lcount.restores);
    const bool punchReady = freport(f, "punch", kPunchTable, kPunchStage);   // needed only while the punch points are not linked
    fprintf(f, ",\"punch_setters_match\":%s", jb(punchReady));
    const bool cycleReady = freport(f, "p7_cycle", p7::cycleGate, p7::cycleStages);
    fprintf(f, ",\"p7_cycle_profile_matches\":%s",jb(cycleReady));
    return rows;
}
static void transportLadderWired(FILE* f, bool& comma) {
    for (size_t i = 0; i < kTransportTable.count; ++i) if (kTransportTable.rows[i].role == calls::Role::Call) { if (comma) fputc(',', f); comma = true; js(f, kTransportTable.rows[i].id); }
}
HOST16_FNTABLE static const TrackFamily kFamilyTransport = {"transport", 5, false, &transportOwns, &transportDispatch, &transportReport, &transportLadderWired, kTransportRows, kTransportRowCount};
