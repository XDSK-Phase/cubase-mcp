// R18-D (2026-12-22): the PROJECT rungs of the 16 write ladder (W5, W13..W16): transport position, save copy into the
// caller's sandbox, save in place, export (R18-E), render in place (R18-G); the import, open, activate, close, new and quit
// operations of 15 are refused by name with what would resolve them. Built and offline-tested; NOT host-verified. Included by host16/host16_write.inc inside namespace
// host16_read_chain::wr, after the history read, the command channel and the yields it uses.
//
// Operations (15 ids, 15 grammars, 15 reply members; owned through writeOwns / writeDispatch):
//   W5  set_transport_position:expected_pid=<dec>:expected_root=<hex>:seconds=<number>    api slot 9 (direct call)
//       transport_stop | transport_return_to_zero | transport_play                        the W2 command channel (R18-F: Start)
//       set_transport_playback:<play|stop|stop_for_move|stop_after_sample=<tick,at,cycle,L,R>|play_after_move=<s>|position_if_stopped=<s>>:<scope>   (R18-F, 15
//           setTransportPlayback: Start / Stop through the command channel, the position through api slot 9)
//       transport_phrase_begin:<scope>:ticket=<32 hex>   (R18-F, 15 phrase_transport: the phrase page Local\CubasePhrase-*,
//           Start through the command channel; the Stop is sent on a later serving tick (phraseTick) when the page asks)
//       (set_transport_locators is NOT answered here: the R18-B tracks lane wires it, api slot 12 0x2b4dc20, on its own
//        rung; set_transport_playback:locators_if_stopped refers to that op by name.)
//   W0  inspect_transport_playback:<play|stop>:<scope>   (R18-F, read only: the transport memory read + the 16 time grid)
//   W15  save_project_copy:expected_pid=<dec>:expected_root=<hex>:target_path_hex=<utf8 hex>[:overwrite=refuse]
//       = the 15 File > Back up worker sequence: addRef(old file); setFile(target FFile); saveDocument(app, doc, null);
//       setFile(old); release; setDirty if the temporary save cleared it. Single use: the call consumes the W15 grant.
//   W14  start_headless_audio_export / poll / cancel / inspect_headless_audio_export_signal_path: host16/host16_project_export.inc
//       (R18-E; single use: a start that made a host call consumes the W14 grant).
//   W13  start_render_in_place; W5 undo_render_in_place; any level retain_ / reconcile_render_in_place: host16/host16_project_rip.inc
//       (R18-G; single use: a start that made a host call consumes the W13 grant).
//   refused: every other id of this piece (host16_project_profile.hpp kProjectRefused) with its reason and resolver.
// Rules (in addition to every rule of host16_write.inc):
//   * File operations only inside the sandbox root given at the W5, W13, W14 or W15 raise (sandbox_hex=<utf8 hex>), compared by
//     FINAL path (GetFinalPathNameByHandleW), no reparse point between root and file, no alias (the request must be the
//     canonical path), never under the Windows / Program Files / ProgramData trees, never a volume root.
//   * Never overwrite: the 15 save_project_copy refuses an existing target (overwrite=refuse is its only policy).
//   * The source project must itself be a file inside the sandbox (a sandbox copy); its bytes are hashed before and
//     after and must be unchanged; its binding and dirty byte are restored; the history modified state is reported.
//   * save_native_project (in place, W16; R18-F, owner decision 2026-12-22: saving in 16 is allowed on sandbox projects or
//     copies): the bound file must lie strictly inside the session sandbox by final path, plus the 15 save checks; the W16
//     raise needs a verified save_project_copy and is single use.
//   * Red line (R18-F): the bridge never calls, reads or modifies the product-feature query itself and never enters
//     red-line code of the host; the scan covers OUR direct call targets and literals. An ordinary host function that
//     consults the query internally may be called (the host does its own check); that internal reach is RECORDED as
//     information (red_line member, kProjectRedReach with 15 twin parity), never a gate.
//   * Every host call: gated by call_gate::check on the live object (High only), counted, H16_GUARD, initialize thread
//     with a visible host window; yields to the user (host_busy) before any call.
namespace pr {
namespace pc = host16_project_core;
namespace pp = host16::project_profile;
namespace pf = host16::project_profile::facts;
namespace lw = p0_project_lifecycle_wire;
namespace tc = p0_transport;
namespace fs = host16_project_fs;

// Constant-initialized (no dynamic initializer / atexit destructor on the DLL load / unload path: inert-path gate).
struct ProjectState {
    unsigned long long activationNotifications222;
    wchar_t sandboxRoot[pc::kMaxPath + 1];   // final path of the sandbox root (length 0 = none); fixed until the level falls below W5
    size_t sandboxLength;
    bool stepPosition, stepSaveCopy;
    bool smfFileScope;   // any explicitly bound directory, including W5. A verified document parent is for Close.
    unsigned long long hostCalls, positionsSet, transportCommands, savesCopied, copyAttempts, refusals, consumed;
    // R18-F
    unsigned long long plays, playbackCommands, phrasesBegun, phraseStops, saveAttempts, savesInPlace;
    // R18-G
    unsigned long long ripAttempts, ripSubmits, ripRendered, ripUndone, ripRetained, ripRefusals;
    unsigned long long closesPosted, promptsAnswered;   // fable-16only: host16_project_close.inc
};
static ProjectState ps{};
// A W16 grant spends a verified copy, not merely the fact that some copy
// succeeded in this process. Keep the unspent proof separate from a grant
// already issued, so later requests cannot silently retarget that grant.
struct CopyProof {
    bool valid; DWORD pid; uintptr_t root, primary, arrangement, file, app; unsigned long long epoch;
    const char* appRow; wchar_t source[pc::kMaxPath + 1], copy[pc::kMaxPath + 1];
    fs::Facts sourceFacts, copyFacts;
};
static CopyProof pendingCopy{}, grantedCopy{};
static bool currentSave = false;
static std::wstring sandbox() { return std::wstring(ps.sandboxRoot, ps.sandboxLength); }
// A verified parent belongs to Close, even if Close is cancelled before publication.
// All other file operations use the same explicit binding as SMF, or their own
// existing single-use ordinary destination. Never infer a file sandbox from a path.
static bool hasFileRoot() { return ps.sandboxLength != 0 && ps.smfFileScope; }
static std::wstring fileSandbox() { return hasFileRoot() ? sandbox() : std::wstring{}; }
static bool setSandbox(const std::wstring& root, unsigned rung, bool documentParent199 = false) {
    if (documentParent199 && (rung != pc::kTransportRung || ps.sandboxLength)) return false;
    if (root.size() > pc::kMaxPath) return false;
    wmemcpy(ps.sandboxRoot, root.data(), root.size()); ps.sandboxRoot[root.size()] = 0; ps.sandboxLength = root.size();
    ps.smfFileScope = !documentParent199;
    return true;
}
static bool ordinaryCopy=false;
static void forgetProofs() { currentSave=ordinaryCopy=false; ps.stepPosition = false; ps.stepSaveCopy = false; pendingCopy.valid = grantedCopy.valid = false; }
// R19-I: follows every change of the grants (setGrants / wdrop). The sandbox and the two proofs live while W5, the base of every
// project rung, stays granted (the lane: "until the level falls below W5").
static void onGrants() {
    if (!granted(pc::kSaveCopyRung)) ordinaryCopy=false;
    if (!granted(pc::kSaveRung)) currentSave = grantedCopy.valid = false;
    if (!granted(pc::kTransportRung)) { ps.sandboxLength = 0; ps.sandboxRoot[0] = 0; ps.smfFileScope = false; forgetProofs(); }
}
static bool writesPerformed() {
    if (ps.activationNotifications222) return true;
    return ps.positionsSet != 0 || ps.transportCommands != 0 || ps.copyAttempts != 0 || ps.playbackCommands != 0 || ps.phrasesBegun != 0 || ps.saveAttempts != 0 || ps.ripAttempts != 0 || ps.closesPosted != 0 || ps.promptsAnswered != 0;
}

// ── gates over the project profile (the same call_gate::check as every other 16 call) ──
static const calls::CallTarget* pentry(const char* id) { for (const auto& t : pp::kProjectTargets) if (!strcmp(t.id, id)) return &t; return nullptr; }
static bool pgate(uintptr_t object, const char* id, bool forCall) {
    const auto* e = pentry(id);
    if (!e || !object || !objectAddressOk(object)) {
        if (!gateLog.id) { gateLog.id = id; gateLog.why = !e ? "call_target_not_in_project_table" : "callee_object_not_in_committed_memory"; gateLog.object = object; }
        return false;
    }
    ++gateLog.checked;
    const auto g = cg::check(state.report.image, state.base, object, e, forCall, Reader{});
    if (!g.ok && !gateLog.id) { gateLog.id = id; gateLog.why = g.why; gateLog.object = object; if (g.seen.rttiOk) memcpy(gateLog.rtti, g.seen.rtti, sizeof(gateLog.rtti)); }
    return g.ok;
}
static uintptr_t ptarget(uintptr_t object, const char* id) { if (!pgate(object, id, true)) return 0; return state.base + pentry(id)->targetRva; }
static const calls::BodyPin* pbodyPin(const char* id) { for (const auto& b : pp::kProjectBodies) if (!strcmp(b.id, id)) return &b; return nullptr; }
static cg::BodyResult bodyCheck(const calls::BodyPin* b, const char* missing) {   // R18-E: shared by the project and export profiles
    cg::BodyResult r;
    if (!b) { r.why = missing; return r; }
    if (rc::imageClass(state.report.image, state.base + b->rva) != rc::AddressClass::ImageCode || !b->length || b->length > cg::kMaxBody) { r.why = "body_pin_not_in_image_code"; return r; }
    unsigned char want[32] = {}, got[32] = {}; size_t n = 0;
    if (!::compat16::length(b->pinHex, sizeof(want), n) || !n || n > 16) { r.why = "body_pin_malformed"; return r; }
    r.pinOk = rd(state.base + b->rva, got, n) && ::compat16::matches(b->pinHex, got, n);
    if (!r.pinOk) { r.why = "body_pin_mismatch"; return r; }
    static unsigned char body[cg::kMaxBody];
    r.bodyOk = rd(state.base + b->rva, body, b->length) && cg::fnv1a64(body, b->length) == b->bodyFnv;
    if (!r.bodyOk) { r.why = "body_digest_mismatch"; return r; }
    r.ok = true; r.why = nullptr; return r;
}
static cg::BodyResult pbody(const char* id) { return bodyCheck(pbodyPin(id), "body_pin_not_in_project_table"); }
// R18-F: gate kind "fixed-address function" (generated rows: prologue pin + body digest + the 15 counterpart with a HIGH body
// match recorded by the generator). Until call_gate carries the kind, the pbody-style check reads these rows; a row whose
// recorded match is not High is never callable. Shared by the project and export profiles (template over the row type).
static cg::BodyResult fixedCheck(const host16::fixed::FixedTarget* x, const char* missing) {
    cg::BodyResult r;
    if (!x) { r.why = missing; return r; }
    const auto g = host16::fixed::check(state.base, x, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{});
    r.pinOk = g.prologueOk; r.bodyOk = g.bodyOk; r.ok = g.ok; r.why = g.why;
    return r;
}
static const host16::fixed::FixedTarget* pfixedRow(const char* id) { return host16::fixed::find(host16::fixed::kRows, id); }
static bool hasProjectDependencies(unsigned rung, const char*& missing) {
    for (const auto& d : projectDependencies) {
        if (!projectUses(rung, pc::kSaveCopyRung, d.id)) continue;
        if (d.gate == ProjectGate::Slot ? !pentry(d.id) : d.gate == ProjectGate::Body ? !pbodyPin(d.id) : !pfixedRow(d.id)) {
            missing = d.id; return false;
        }
    }
    missing = nullptr; return true;
}
static void failConsumers(bool* stageOk, unsigned owner, const char* id) {
    for (const unsigned n : pc::kProjectRungs) if (projectUses(n, owner, id)) stageOk[n] = false;
}
static bool pbodiesOf(unsigned rung) {
    const char* missing = nullptr;
    if (!hasProjectDependencies(rung, missing)) {
        if (!gateLog.id) { gateLog.id = missing; gateLog.why = "project_target_dependency_missing"; }
        return false;
    }
    for (size_t i = 0; i < sizeof(pp::kProjectBodies) / sizeof(pp::kProjectBodies[0]); ++i) {
        if (!projectUses(rung, pp::kProjectBodyRung[i], pp::kProjectBodies[i].id)) continue;
        const auto r = pbody(pp::kProjectBodies[i].id);
        if (!r.ok) { if (!gateLog.id) { gateLog.id = pp::kProjectBodies[i].id; gateLog.why = r.why; } return false; }
    }
    for (const auto& x : host16::fixed::kRows) {   // R18-F: the fixed-address functions of this rung (R19-I: the shared table)
        if (!projectUses(rung, x.rung, x.id)) continue;
        const auto r = fixedCheck(&x, "fixed_function_not_in_the_shared_table");
        if (!r.ok) { if (!gateLog.id) { gateLog.id = x.id; gateLog.why = r.why; } return false; }
    }
    return true;
}
static void pcall(unsigned& n) { wcall(); ++ps.hostCalls; ++n; }

// ── replies ──
static void projectError(FILE* f, const char* why, const char* resolver = nullptr) {
    if (movedAway(why)) return wbusy(f, why);
    ++ps.refusals; ++ws.refusals;
    fputs("\"ok\":false,\"error\":", f); js(f, why); emitLatchCause(f);
    if (resolver) { fputs(",\"resolved_by\":", f); js(f, resolver); }
    fputs(",\"executed\":false,\"submitted\":false,\"native_called\":null,\"host_calls_this_request\":0,", f); emitLevelMembers(f);
    fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}
static const pp::Refused* refusedRow(const char* op, size_t n) {
    for (const auto& r : pp::kProjectRefused) if (strlen(r.op) == n && !memcmp(r.op, op, n)) return &r;
    return nullptr;
}
static void opRefused(FILE* f, const pp::Refused& r) {
    ++ps.refusals; ++ws.refusals;
    fputs("\"ok\":false,\"error\":\"not_wired_on_16\",\"operation\":", f); js(f, r.op); fputs(",\"reason\":", f); js(f, r.reason);
    fputs(",\"missing_link_confidence\":", f); js(f, r.confidence); fputs(",\"resolved_by\":", f); js(f, r.liveResolver);
    fputs(",\"executed\":false,\"submitted\":false,\"host_calls_this_request\":0,", f); emitLevelMembers(f);
    fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}

// ── transport (memory snapshot in the 15 Snapshot shape; eligibility = the 15 eligible()) ──
static bool snapOf(const TransportMemory& t, tc::Snapshot& s) {
    s = tc::Snapshot{};
    for (const auto& m : t.models) if (!m.ok) return false;
    if (!t.playing.read || !t.recording.read || !t.cycleParameter.read || !t.punchLinked.read) return false;
    s.position = t.models[0].stored; s.left = t.models[1].stored; s.right = t.models[2].stored; s.punchIn = t.models[3].stored; s.punchOut = t.models[4].stored;
    s.playing = t.playing.value; s.recording = t.recording.value; s.cycle = t.cycleParameter.value; s.punchLinked = t.punchLinked.value;
    return std::isfinite(s.position) && std::isfinite(s.left) && std::isfinite(s.right) && std::isfinite(s.punchIn) && std::isfinite(s.punchOut);
}
struct Eligibility { bool ok = false; const char* why = "not_read"; unsigned char blocked = 0xff; uintptr_t component = 0, engine = 0, bound = 0, alternate = 1; };
static void readEligibility(const TransportMemory& t, Eligibility& e) {
    e = Eligibility{};
    if (!pbodiesOf(pc::kTransportRung)) { e.why = "transport_rung_body_pin_mismatch"; return; }
    ObjectCheck oc;
    if (!rdv(t.main + pf::kLocatorBlock, e.blocked) || !rdv(state.base + pf::kComponentSlotRva, e.component) ||
        !rdv(t.main + pf::kBoundEngine, e.bound) || !rdv(t.main + pf::kAlternateEngine, e.alternate)) { e.why = "transport_eligibility_fields_unreadable"; return; }
    if (e.blocked) { e.why = "transport_locator_block_set"; return; }
    if (e.alternate) { e.why = "transport_alternate_sync_engine_bound"; return; }
    if (!checkObject(oc, "app_component_context", e.component, pf::kComponentVtRva, pf::kComponentClass, 0)) { e.why = "app_component_context_identity_mismatch"; return; }
    if (!rdv(e.component + pf::kEngineInComponent, e.engine) || !e.engine) { e.why = "app_transport_engine_not_published"; return; }
    if (e.bound != e.engine) { e.why = "transport_engine_not_the_normal_app_engine"; return; }
    e.ok = true; e.why = nullptr;
}
static bool guardedEligibility(const TransportMemory& t, Eligibility& e) {
    auto body = [&] { NativeRegionCacheScope regions; readEligibility(t, e); };
    if (!H16_GUARD(body, "host16_project_eligibility")) { e = Eligibility{}; e.why = "read_chain_guarded_read_fault"; return false; }
    return e.ok;
}
static void emitSnap(FILE* f, const tc::Snapshot* s) {
    if (!s) { fputs("null", f); return; }
    fprintf(f, "{\"position_seconds\":%.17g,\"left_seconds\":%.17g,\"right_seconds\":%.17g,\"punch_in_seconds\":%.17g,\"punch_out_seconds\":%.17g,"
               "\"punch_linked_to_cycle\":%s,\"playing\":%s,\"recording\":%s,\"cycle_enabled\":%s,\"punch_reader\":\"native_punch_in_out\"}",
            s->position, s->left, s->right, s->punchIn, s->punchOut, jb(s->punchLinked), jb(s->playing), jb(s->recording), jb(s->cycle));
}
// R18-F: the recorded red-line reach of a called host target (policy: recorded, not a gate; the bridge never calls or reads it)
static void emitRedLine(FILE* f, const char* id) {
    const pp::RedReach* r = nullptr;
    for (const auto& x : pp::kProjectRedReach) if (!strcmp(x.id, id)) r = &x;
    fprintf(f, ",\"red_line\":{\"bridge_calls_or_reads_it\":false,\"host_target_reach_recorded\":%s,\"fifteen_twin_reaches_too\":%s,\"gated\":false,\"path\":",
            jb(r && r->reaches16), jb(r && r->reaches15));
    js(f, r ? r->path16 : nullptr); fputc('}', f);
}
// The 15 p0_transport::result() members, then the ladder's.
static void transportResult(FILE* f, bool ok, bool submitted, const char* error, const tc::Snapshot* before, const tc::Snapshot* after, unsigned calls,
                            const char* nativeWhy = nullptr, const char* row = "p.transport.setPosition", bool verifyOnly = false, unsigned long long tick = 0) {
    if (!submitted && movedAway(error)) return wbusy(f, error);
    const bool changed = before && after && !tc::sameSnapshot(*before, *after);
    fprintf(f, "\"ok\":%s,\"read_only\":%s,\"submitted\":%s,\"verified\":%s,\"readback_observed\":%s,\"effect_verified\":%s,\"changed\":", jb(ok), jb(verifyOnly), jb(submitted), jb(ok), jb(after != nullptr), jb(ok));
    fputs(before && after ? jb(changed) : "null", f);
    fputs(",\"before\":", f); emitSnap(f, before); fputs(",\"after\":", f); emitSnap(f, after);
    if (ok && !verifyOnly && tick && after && after->playing && !after->recording)
        fprintf(f, ",\"transport_tick_ms\":%llu", tick);
    fputs(",\"error\":", f); js(f, error);
    fputs(",\"native_called\":", f); if (submitted) jhex(f, pentry(row)->targetRva); else fputs("null", f);
    if (nativeWhy) { fputs(",\"eligibility\":", f); js(f, nativeWhy); }
    fprintf(f, ",\"host_calls_this_request\":%u,", calls); emitLevelMembers(f);
    fputs(",\"gate\":", f); emitGateLog(f, true);
    fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(submitted));
}
static bool within(double v, const ModelValue& m) { return m.ok && v >= m.first && v <= m.last; }
// set_transport_position (api slot 9): the 15 p0_transport::run() for 16, with the 15 optional stoppedAt guard of the
// Stop -> Move -> Resume fallback (R18-F). (The locator writer, api slot 12, belongs to the R18-B tracks lane.)
static void opTransportWrite(FILE* f, const char* wire, const double* stoppedAt = nullptr) {
    constexpr tc::Action action = tc::Action::Position;
    const char* row = "p.transport.setPosition";
    if (!needLevel(f, pc::kTransportRung)) return;
    tc::Request req;
    live_ui::Hold hold(wire);
    if (!hold.valid || (hold.bound && !stoppedAt))
        return transportResult(f,false,false,"invalid_guarded_position_or_observation",nullptr,nullptr,0,nullptr,row);
    std::string_view request(hold.args());
    constexpr std::string_view proofSuffix = ":verify_only=1";
    const bool verifyOnly = !stoppedAt && request.size() >= proofSuffix.size() && request.substr(request.size() - proofSuffix.size()) == proofSuffix;
    if (verifyOnly) request.remove_suffix(proofSuffix.size());
    if (!wire || !tc::parse(request, action, req)) { ++ps.refusals; return transportResult(f, false, false, "invalid_scoped_transport_request", nullptr, nullptr, 0, nullptr, row, verifyOnly); }
    if (req.pid != GetCurrentProcessId()) { ++ps.refusals; return transportResult(f, false, false, "transport_profile_or_active_project_changed", nullptr, nullptr, 0, nullptr, row, verifyOnly); }
    if (const char* refusal = hostCallRefusal()) { ++ps.refusals; return transportResult(f, false, false, refusal, nullptr, nullptr, 0, nullptr, row, verifyOnly); }
    gateLogReset();
    static Registry g; static TransportMemory t0, t1, t2; static History h0;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return transportResult(f, false, false, g.error ? g.error : "registry_unavailable", nullptr, nullptr, 0, nullptr, row, verifyOnly); }
    if (!g.activeRoot || g.activeRoot != req.root) return transportResult(f, false, false, "transport_profile_or_active_project_changed", nullptr, nullptr, 0, nullptr, row, verifyOnly);
    tc::Snapshot before, gate, after, check;
    if (!guardedTransportMemory(t0, g.activeRoot) || !snapOf(t0, before)) return transportResult(f, false, false, "native_transport_seconds_state_unavailable", nullptr, nullptr, 0, nullptr, row, verifyOnly);
    const auto beforeTick = before.playing && !before.recording && !verifyOnly ? nowMs() : 0ULL;
    // 15 reads no history here and lets a take run on; only a request that carries an observation compares the history it names.
    if (hold.bound && !guardedHistory(h0, g.activeRoot)) { if (h0.mismatch) latch("w1_history", h0.error); return h0.error && !strcmp(h0.error, "history_changed_during_read") ? wbusy(f, h0.error) : transportResult(f, false, false, h0.error, &before, nullptr, 0, nullptr, row, verifyOnly); }
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);
    if (!hold.before(h0)) return transportResult(f,false,false,"position_user_or_history_changed",&before,nullptr,0,nullptr,row);
    Eligibility e0, e1;
    if (!guardedEligibility(t0, e0)) return transportResult(f, false, false, "transport_local_owner_or_state_changed", &before, nullptr, 0, e0.why, row, verifyOnly);
#ifdef HOST16_READ_CHAIN_TEST_STEP
    HOST16_READ_CHAIN_TEST_STEP("project_transport_between_reads");   // offline harness: the host moves the transport between the two reads
#endif
    if (!guardedTransportMemory(t1, g.activeRoot) || !snapOf(t1, gate) || t1.main != t0.main || !tc::sameSnapshot(before, gate) || !guardedEligibility(t1, e1) || e1.engine != e0.engine)
        return transportResult(f, false, false, "transport_local_owner_or_state_changed", &before, nullptr, 0, e1.why, row, verifyOnly);
    const auto gateTick = beforeTick ? nowMs() : 0ULL;
    if (stoppedAt && (gate.playing || gate.recording || gate.position != *stoppedAt))   // 15: only for the Stop -> Move -> Resume fallback
        return transportResult(f, false, false, "transport_changed_after_stop", &before, nullptr, 0, nullptr, row, verifyOnly);
    const bool inBounds = within(req.first, t1.models[0]);
    if (!freshProject(req.root, ws.scopeEpoch) || !granted(pc::kTransportRung))
        return transportResult(f, false, false, "transport_profile_or_active_project_changed", &before, nullptr, 0, nullptr, row, verifyOnly);
    if (verifyOnly) {
        // Proof requests cannot fall through to the setter, even if the user
        // relocated between the client's read and this mailbox turn.
        const bool matches = inBounds && !gate.playing && !gate.recording && tc::requested(gate, req, action);
        if (matches) { wuse(); prove(ps.stepPosition, req.root); }
        return transportResult(f, matches, false, matches ? nullptr : "transport_position_changed_or_playing_no_seek", &before, &gate, 0, nullptr, row, true);
    }
    if (!inBounds) return transportResult(f, false, false, "transport_seconds_outside_native_bounds", &before, nullptr, 0, nullptr, row);
    if (tc::requested(gate, req, action)) { wuse(); prove(ps.stepPosition, req.root); return transportResult(f, true, false, nullptr, &before, &gate, 0, nullptr, row, false, gateTick); }
    const uintptr_t api = t1.main + t16::transportApi.value16;
    unsigned calls = 0; bool gated = false, handedOff = false;
    auto body = [&] {
        NativeRegionCacheScope regions;
        const uintptr_t target = ptarget(api, row);
        if (!target) return;
        if (!freshProject(req.root, ws.scopeEpoch) || !granted(pc::kTransportRung)) return;
        if (hold.bound) {
            static History current;
            if (!guardedHistory(current,g.activeRoot) || !live_ui::sameHistory(h0,current) || !hold.before(current)) {
                handedOff=true; return;
            }
        }
        gated = true; pcall(calls);
        reinterpret_cast<void (*)(void*, double)>(callAddress(target))(reinterpret_cast<void*>(api), req.first);
    };
    if (!H16_GUARD(body, "host16_project_set_position")) {
        state.hostFault = true; latch("w5_transport", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        return transportResult(f, false, calls != 0, "read_chain_guarded_fault_during_host_call", &before, nullptr, calls, nullptr, row);
    }
    if (handedOff) return transportResult(f,false,false,"position_user_or_history_changed",&before,nullptr,0,nullptr,row);
    if (!gated) { if (gateLog.why && strstr(gateLog.why, "mismatch")) latch("w5_transport", gateLog.why); return transportResult(f, false, false, "transport_call_gate_refused", &before, nullptr, 0, nullptr, row); }
    ++ps.positionsSet;
    wuse();
    Eligibility e2;
    const bool sampled = freshProject(req.root, ws.scopeEpoch) && guardedTransportMemory(t1, g.activeRoot) && snapOf(t1, after);
    const auto sampleTick = sampled && after.playing && !after.recording ? nowMs() : 0ULL;
    const bool observed = sampled &&
                          guardedTransportMemory(t2, g.activeRoot) && snapOf(t2, check) && t2.main == t0.main && tc::sameSnapshot(after, check);
    const auto checkTick = observed && sampleTick ? nowMs() : 0ULL;
    const bool exact = observed && guardedEligibility(t2, e2) && e2.engine == e0.engine && tc::verified(before, after, req, action) && hold.position(h0,t2);
    if (exact) prove(ps.stepPosition, req.root);   // R19-I: a proof belongs to its project
    if (exact && beforeTick && sampleTick)
        fprintf(f, "\"transport_move_samples\":{\"before_ms\":%llu,\"gate_ms\":%llu,\"gate_seconds\":%.17g,"
                   "\"check_ms\":%llu,\"check_seconds\":%.17g},",
                beforeTick, gateTick, gate.position, checkTick, check.position);
    transportResult(f, exact, true, exact ? nullptr : "transport_effect_unverified_inspect_current_state", &before, observed ? &after : nullptr, calls, nullptr, row, false, sampleTick);
}
// The 15 emitNativeTransportState members from the 16 transport memory read (no leading comma).
static bool stateReadable(const TransportMemory& t) { return t.models[0].ok && t.playing.read; }
static void emitState(FILE* f, const TransportMemory& t) {
    fprintf(f, "\"playing\":%s,\"recording\":%s,\"position_seconds\":%.17g,\"position_raw\":%.17g,\"position_unit\":\"seconds\",\"position_descriptor_rva\":null,"
               "\"recording_semantics\":\"native_record_toggle\",\"return_to_zero_supported\":null,\"return_to_zero_supported_why\":\"rtz_offset_0x2790_low_on_16_verified_by_readback_instead\"",
            jb(t.playing.value), t.recording.read ? jb(t.recording.value) : "null", t.models[0].stored, t.models[0].stored);
}
// transport_stop / transport_return_to_zero / transport_play (R18-F): the 15 controlNativeTransport reply over the W2 command
// channel (runCommand: isEnabled, then execute; Start is not on the execute_16_command whitelist and is sent only here).
enum class Tc { Stop, ReturnToZero, Play };
// The target of Start / Stop and the conditions of the Stop -> Move -> Resume fallback, as 15 has them (transport_quick.inc:97-104).
// A take is stopped only when neither the playing nor the record flag is set.
static bool stopSample(const TransportMemory& t, tc::Snapshot& v) {
    if (!t.playing.read || !t.recording.read || !t.cycleParameter.read ||
        !t.models[0].ok || !t.models[1].ok || !t.models[2].ok) return false;
    v.playing = t.playing.value; v.recording = t.recording.value;
    v.position = t.models[0].stored; v.left = t.models[1].stored; v.right = t.models[2].stored;
    // Same stored bit as the scoped 16 Cycle frame, with its known slot-16 early-off case.
    v.cycle = t.cycleParameter.value && !(t.cycleGuardsRead && t.cycleGuardQword && (t.cycleGuardByte & 1));
    return std::isfinite(v.position) && std::isfinite(v.left) && std::isfinite(v.right);
}
static void emitRunningTransport(FILE* f, const TransportMemory& t, unsigned long long tick) {
    tc::Snapshot v;
    if (!tick || !stopSample(t, v) || !v.playing || v.recording) return;
    fprintf(f, "\"transport_tick_ms\":%llu,\"playback_anchor\":{\"position_seconds\":%.17g,"
               "\"left_seconds\":%.17g,\"right_seconds\":%.17g,\"playing\":true,\"recording\":false,\"cycle_enabled\":%s},",
            tick, v.position, v.left, v.right, jb(v.cycle));
}
struct TransportGoal {
    bool play = false, pause = false, resume = false; double stoppedAt = 0;
    const tc::MeterAnchor* sample = nullptr;
    bool reached(const TransportMemory& s) const { return play ? s.playing.value : (!s.playing.value && !s.recording.value); }
    bool permitted(const TransportMemory& s) const {
        if (sample) {
            tc::Snapshot now;
            return stopSample(s, now) && sample->agrees(now, nowMs());
        }
        if (resume) return !s.playing.value && !s.recording.value && s.models[0].stored == stoppedAt;
        if (pause) return s.playing.value && !s.recording.value;
        return true;
    }
};
// Asked again right before the command runs, because isEnabled can serve the host's own messages: nothing is sent that is reached already.
static bool goalOpen(uintptr_t root, const void* context) {
    static TransportMemory now;
    const auto& goal = *static_cast<const TransportGoal*>(context);
    return guardedTransportMemory(now, root) && stateReadable(now) && now.recording.read && goal.permitted(now) && !goal.reached(now);
}
static const char* tcName(Tc k) { return k == Tc::Stop ? "Stop" : k == Tc::Play ? "Start" : "Return to Zero"; }
static void opTransportCommand(FILE* f, Tc kind, const char* wire) {
    if (!needLevel(f, pc::kTransportRung)) return;
    tc::Request req;
    if (!wire || !tc::parse(std::string_view(wire), tc::Action::Inspect, req) || req.pid != GetCurrentProcessId())
        return projectError(f, "transport_command_requires_expected_pid_and_expected_root");
    if (const char* refusal = hostCallRefusal()) return projectError(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t0, t1; static Cmd c; static CmdRun r;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return projectError(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != req.root || !granted(pc::kTransportRung)) return projectError(f, "transport_active_project_unavailable_or_changed");
    const uintptr_t root = g.activeRoot;
    if (!guardedTransportMemory(t0, root) || !stateReadable(t0) || !t0.recording.read) return projectError(f, t0.error ? t0.error : "transport_state_unavailable");
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);   // 15 reads no history and refuses no take here
    TransportGoal goal; goal.play = kind == Tc::Play;
    const CommandSubject open{goalOpen, &goal, "transport_precondition_changed"};
    const bool already = kind == Tc::ReturnToZero ? t0.models[0].stored == 0.0 : goal.reached(t0);
    if (already) {
        // A second native Stop can jump to the previous start position.
        wuse();
        fputs("\"ok\":true,\"accepted\":false,\"completed\":true,\"already_at_target\":true,\"executed\":false,\"submitted\":false,"
              "\"state_available\":true,\"same_project\":true,\"requires_status_poll\":false,", f);
        emitState(f, t0);
        fputs(",\"command\":null,\"host_calls_this_request\":0,", f); emitLevelMembers(f);
        fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f); return;
    }
    rc::resetInPlace(r);
    const unsigned long long callsBefore = state.hostCalls;
    bool gated = false;
    auto body = [&] { NativeRegionCacheScope regions; gated = commandService(c); if (gated) runCommand(c, "Transport", tcName(kind), r, root, nullptr, nullptr, nullptr, kind == Tc::ReturnToZero ? nullptr : &open); };
    if (!H16_GUARD(body, "host16_project_transport_command")) {
        state.hostFault = true; latch("w5_transport", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        return commandFault(f, r);
    }
    if (!gated) { if (c.why && strstr(c.why, "mismatch")) latch("w5_transport", c.why); return projectError(f, c.why ? c.why : "command_service_unavailable"); }
    ps.hostCalls += r.calls;
    if (r.executed) { ++ps.transportCommands; if (kind == Tc::Play) ++ps.plays; }
    wuse();
    const bool same = freshProject(root, r.epoch);
    const bool readable = same && guardedTransportMemory(t1, root) && stateReadable(t1) && t1.recording.read && t1.main == t0.main;
    const bool accepted = r.executed;
    const bool completed = accepted && same && readable &&
        (kind != Tc::ReturnToZero ? goal.reached(t1)
                          : (t0.playing.value ? (t1.playing.value && t1.models[0].stored < t0.models[0].stored) : (!t1.playing.value && t1.models[0].stored == 0.0)));
    const bool ok = accepted;   // 15: accepted; `completed` says whether the readback shows it already, the client reads on
    fprintf(f, "\"ok\":%s,\"accepted\":%s,\"completed\":%s,\"dispatch_result\":%d,\"state_available\":%s,\"same_project\":%s,\"requires_status_poll\":%s",
            jb(ok), jb(accepted), jb(completed), r.result, jb(readable), jb(same), jb(accepted && !completed));
    if (readable) { fputc(',', f); emitState(f, t1); }
    if (!accepted) { fputs(",\"error\":", f); js(f, r.why ? r.why : "transport_command_not_accepted"); }
    fprintf(f, ",\"submitted\":%s,\"executed\":%s", jb(r.attempted), jb(r.executed));
    fprintf(f, ",\"command\":\"Transport|%s\",\"enabled\":%s,\"host_result_trusted\":false,\"why\":", tcName(kind), jb(r.enabled)); js(f, r.executed ? nullptr : r.why);
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f);
    fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(r.executed));
}
// ── R18-F: set_transport_playback / inspect_transport_playback (15 transport_quick.inc) ──
static void playbackError(FILE* f, const char* why, unsigned calls = 0, bool submitted = false) {
    if (!submitted && movedAway(why)) return wbusy(f, why);
    ++ps.refusals;
    fprintf(f, "\"ok\":false,\"submitted\":%s,\"accepted\":false,\"error\":", jb(submitted)); js(f, why);
    fprintf(f, ",\"host_calls_this_request\":%u,", calls); emitLevelMembers(f);
    fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(submitted));
}
// The 15 "time_grid" member of a settled playback reply: the 16 time grid (host16_timebase_ops.inc opTimeGrid, memory only;
// it writes its own members and closes the object).
static void emitTimeGrid(FILE* f) { fputs("\"time_grid\":{", f); opTimeGrid(f, "inspect_time_grid"); fputc(',', f); }
static bool sameRoot(uintptr_t root) { static Registry g; return guardedRegistry(g) && g.activeRoot == root; }
// inspect_transport_playback:play|stop:<scope> -- read only, level 0 (memory reads, no host call).
static void opInspectPlayback(FILE* f, const char* wire) {
    const bool play = wire && !strncmp(wire, "play:", 5);
    tc::Request req;
    if (!wire || (!play && strncmp(wire, "stop:", 5)) || !tc::parse(std::string_view(wire + 5), tc::Action::Inspect, req) || req.pid != GetCurrentProcessId())
        return projectError(f, "invalid_scoped_playback_request");
    // Served after a host fault too (15: every write is refused then, reads stay). It reads memory and calls nothing.
    static Registry g; static TransportMemory t;
    if (!guardedRegistry(g) || !g.activeRoot || g.activeRoot != req.root) { if (g.identityMismatch) latch("4_registry", g.error); return projectError(f, "transport_active_project_unavailable_or_changed"); }
    if (!guardedTransportMemory(t, g.activeRoot) || !stateReadable(t) || !t.recording.read) return projectError(f, t.error ? t.error : "transport_state_unavailable");
    const auto sampleTick = play && t.playing.value && !t.recording.value ? nowMs() : 0ULL;
    if (!sameRoot(req.root)) return projectError(f, "transport_active_project_changed_during_inspect");
    const bool settled = play ? t.playing.value : (!t.playing.value && !t.recording.value);
    if (settled && play) emitRunningTransport(f, t, sampleTick);
    if (settled) {
        emitTimeGrid(f);
        if (!sameRoot(req.root)) return projectError(f, "transport_active_project_changed_during_grid");
    }
    fprintf(f, "\"ok\":true,\"read_only\":true,\"submitted\":false,\"verified\":true,\"readback_observed\":true,\"active_root\":\"%llx\",\"target\":\"%s\",\"after\":{",
            static_cast<unsigned long long>(req.root), play ? "play" : "stop");
    emitState(f, t);
    fprintf(f, "},\"settled\":%s,\"memory_only\":true,\"host_calls_this_request\":0,\"host_verified_on_build\":false}", jb(settled));
}
// set_transport_playback:<op>:<scope>. Internal fallback of 15: a manual restart, armed recording or a cursor change between
// Stop, Move and Resume takes precedence. position_if_stopped and locators_if_stopped are set_transport_position and
// set_transport_locators with the stoppedAt guard.
static void opPlayback(FILE* f, const char* wire) {
    if (!needLevel(f, pc::kTransportRung)) return;
    std::string_view tail(wire ? wire : ""), op;
    if (!tc::take(tail, "", op) || tail.empty()) return playbackError(f, "invalid_scoped_playback_request");
    const auto split = op.find('=');
    const auto name = op.substr(0, split);
    const bool position = name == "position_if_stopped", locators = name == "locators_if_stopped", resume = name == "play_after_move", pause = op == "stop_for_move";
    const bool metered = name == "stop_after_sample";
    tc::MeterAnchor anchor;
    double stoppedAt = 0;
    if (position || locators || resume) {
        if (split == std::string_view::npos || !tc::seconds(op.substr(split + 1), stoppedAt)) return playbackError(f, "invalid_transport_position_guard");
        if (locators) return opSetLocators(f, tail.data(), &stoppedAt);
        if (!resume) return opTransportWrite(f, tail.data(), &stoppedAt);
    } else if (metered) {
        if (split == std::string_view::npos || !anchor.parse(op.substr(split + 1)))
            return playbackError(f, "invalid_transport_position_guard");
    } else if (!pause && op != "play" && op != "stop") {
        return playbackError(f, "invalid_scoped_playback_request");
    }
    const bool play = resume || op == "play";
    tc::Request req;
    if (!tc::parse(tail, tc::Action::Inspect, req) || req.pid != GetCurrentProcessId()) return playbackError(f, "invalid_scoped_playback_request");
    if (const char* refusal = hostCallRefusal()) return playbackError(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t0, t1; static Cmd c; static CmdRun r;
    if (!guardedRegistry(g) || !g.activeRoot || g.activeRoot != req.root) { if (g.identityMismatch) latch("4_registry", g.error); return playbackError(f, "transport_active_project_unavailable_or_changed"); }
    const TransportGoal goal{play, pause, resume, stoppedAt, metered ? &anchor : nullptr};
    const CommandSubject open{goalOpen, &goal, "transport_precondition_changed"};
    auto reached = [&goal](const TransportMemory& s) { return goal.reached(s); };
    auto permitted = [&goal](const TransportMemory& s) { return goal.permitted(s); };
    if (!guardedTransportMemory(t0, req.root) || !stateReadable(t0) || !t0.recording.read) return playbackError(f, t0.error ? t0.error : "transport_state_unavailable");
    const auto entryTick = play && t0.playing.value && !t0.recording.value ? nowMs() : 0ULL;
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);   // 15 reads no history and refuses no take here
    if (!permitted(t0)) return playbackError(f, "transport_precondition_changed");
    const bool lookupNeeded = !reached(t0);
    bool sent = false, gated = !lookupNeeded, refusedLate = false;
    rc::resetInPlace(r);
    const unsigned long long callsBefore = state.hostCalls;
    if (lookupNeeded) {
        // The same command channel, category and actions as transport_play / transport_stop; the service is acquired before
        // the final guard (15 order), and the state is read again after it.
        auto body = [&] {
            NativeRegionCacheScope regions;
            gated = commandService(c);
            if (!gated) return;
            if (!sameRoot(req.root) || !guardedTransportMemory(t1, req.root) || !stateReadable(t1) || !t1.recording.read || !permitted(t1)) { refusedLate = true; return; }
            if (!reached(t1)) { runCommand(c, "Transport", play ? "Start" : "Stop", r, req.root, nullptr, nullptr, nullptr, &open); sent = r.attempted; }
            if (!sent && r.why == open.mismatch) {
                // The user may have stopped during isEnabled. A satisfied Stop
                // alone no longer proves that we can move or resume afterwards.
                if (metered) refusedLate = true;
                else r.why = nullptr;
            }
        };
        if (!H16_GUARD(body, "host16_project_playback_command")) {
            state.hostFault = true; latch("w5_transport", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
            return playbackError(f, "read_chain_guarded_fault_during_host_call", r.calls, r.attempted);
        }
        if (!gated) { if (c.why && strstr(c.why, "mismatch")) latch("w5_transport", c.why); return playbackError(f, c.why ? c.why : "command_service_unavailable"); }
        ps.hostCalls += r.calls;
        if (refusedLate) return playbackError(f, "transport_precondition_changed", r.calls);
        if (r.executed) { ++ps.playbackCommands; wuse(); }
    }
    // Any failure beyond this point preserves submission evidence; a lost project never falls back to an unscoped Stop.
    const unsigned calls = static_cast<unsigned>(state.hostCalls - callsBefore);
    fprintf(f, "\"submitted\":%s,\"accepted\":%s,\"dispatch_result\":", jb(sent), jb(sent && r.executed));
    if (sent) fprintf(f, "%d", r.result); else fputs("null", f);
    fputc(',', f);
    auto tailMembers = [&](bool touched) {
        fputs(",\"command\":", f); if (sent) fprintf(f, "\"Transport|%s\"", play ? "Start" : "Stop"); else fputs("null", f);
        fprintf(f, ",\"host_result_trusted\":false,\"host_calls_this_request\":%u,", calls);
        emitLevelMembers(f); fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(touched));
    };
    if (r.why && !r.executed) { fputs("\"ok\":false,\"error\":\"transport_command_not_accepted\",\"why\":", f); js(f, r.why); return tailMembers(false); }
    const bool observed = !lookupNeeded || (freshProject(req.root, ws.scopeEpoch) && guardedTransportMemory(t1, req.root) && stateReadable(t1) && t1.recording.read);
    const TransportMemory& now = lookupNeeded ? t1 : t0;
    const auto sampleTick = !lookupNeeded ? entryTick : observed && play && now.playing.value && !now.recording.value ? nowMs() : 0ULL;
    if (lookupNeeded && !freshProject(req.root, ws.scopeEpoch)) { fputs("\"same_project\":false,\"ok\":false,\"error\":\"transport_active_project_changed_after_command\"", f); return tailMembers(sent); }
    const bool completed = observed && reached(now);
    if (!sent && !completed) { fputs("\"ok\":false,\"error\":\"transport_precondition_changed\"", f); return tailMembers(false); }
    if (completed && play) emitRunningTransport(f, now, sampleTick);
    if (completed) {
        emitTimeGrid(f);
        if (!sameRoot(req.root)) { fputs("\"same_project\":false,\"ok\":false,\"error\":\"transport_active_project_changed_during_grid\"", f); return tailMembers(sent); }
    }
    fprintf(f, "\"ok\":true,\"read_only\":%s,\"same_project\":true,\"active_root\":\"%llx\",\"target\":\"%s\",\"completed\":%s,\"requires_status_poll\":%s,"
               "\"verified\":%s,\"readback_observed\":%s,\"after\":", jb(!sent), static_cast<unsigned long long>(req.root), play ? "play" : "stop", jb(completed), jb(!completed), jb(observed), jb(observed));
    if (observed) { fputc('{', f); emitState(f, now); fputc('}', f); } else fputs("null", f);
    tailMembers(sent);
}
// ── R18-F: transport_phrase_begin (15 phrase_transport.inc on 16) ──
// The 15 phrase job (phrase_job::Job: the client's page Local\CubasePhrase-<ticket>, the D72 tap reader) in raw static
// storage, constructed on first use and never destroyed (no dynamic initializer / atexit destructor in this namespace:
// inert-path gate). Start and Stop go through the command channel; the start gate's snapshot is the 16 transport memory
// read. The Stop is sent only from phraseTick (the serving tick, host16_read_chain.inc tick()) when the page asks for it
// and the job's own gate holds; no timer-based Stop. The page id is the main lane request id (as on 15).
alignas(phrase_job::Job) static unsigned char phraseStorage[sizeof(phrase_job::Job)];
static bool phraseConstructed;
static phrase_job::Job& phraseJob() {
    if (!phraseConstructed) { new (static_cast<void*>(phraseStorage)) phrase_job::Job(); phraseConstructed = true; }
    return *reinterpret_cast<phrase_job::Job*>(phraseStorage);
}
static bool phrasePending() { return phraseConstructed && phraseJob().pending(); }
// The page belongs to this 16 instance. Never poll it or send Stop on shutdown.
// A host call can reenter shutdown inside Begin or poll. In that case leave
// the mapping in place until the current frame has finished using the page.
static volatile LONG phraseUse229 = 0;  // 0 idle, 1 in frame, 2 detaching
static void finishDetach229() {
    if (phrasePending()) phraseJob().close(phrase_job::detached);
    InterlockedExchange(&phraseUse229, 0);
}
static void detachPhrase229() {
    if (InterlockedExchange(&phraseUse229, 2) == 0) finishDetach229();
}
struct PhraseFrame229 {
    const bool held = InterlockedCompareExchange(&phraseUse229, 1, 0) == 0;
    static bool closing() { return InterlockedCompareExchange(&phraseUse229, 2, 2) == 2; }
    ~PhraseFrame229() {
        if (held && InterlockedCompareExchange(&phraseUse229, 0, 1) == 2) finishDetach229();
    }
};

static tc::Request phraseScope;
static unsigned long long phraseEpoch = 0;
struct PhraseReceipt { bool dispatched = false, accepted = false, same = false, readable = false, gated = false, fault = false; unsigned calls = 0; int32_t result = 0; const char* why = nullptr; };
static TransportMemory phraseAfter;
// Start/Stop gates can consume a ticket. Claim exactly once, on the
// transport runCommand sampled after the possibly reentrant isEnabled.
// A changed generation, withdrawn page or lost audio witness also wins.
template<class Gate>
struct PhraseCommit {
    Gate* gate;
    bool play;
    tc::MeterAnchor sample;
    static bool accept(const TransportMemory& t, const void* opaque) {
        if (PhraseFrame229::closing()) return false;
        const auto& self = *static_cast<const PhraseCommit*>(opaque);
        tc::Snapshot s;
        if (!snapOf(t, s) || s.recording || s.playing == self.play) return false;
        if (!self.play && !self.sample.agrees(s, nowMs())) return false;
        return (*self.gate)(phrase_job::Transport{s.position, s.left, s.right, s.playing, s.recording, s.cycle});
    }
};
// The 15 phrase dispatch: scope, state (not recording, not already in the target state), the job's gate, then the command.
template <class Gate>
static bool phraseDispatch(bool play, Gate gate, PhraseReceipt& out) {
    out = PhraseReceipt{};
    static Cmd c; static CmdRun r; static TransportMemory t;
    rc::resetInPlace(r);
    auto body = [&] {
        NativeRegionCacheScope regions;
        if (!freshProject(phraseScope.root, phraseEpoch)) { out.why = "phrase_project_changed"; return; }
        if (!commandService(c)) { out.why = c.why ? c.why : "command_service_unavailable"; return; }
        out.gated = true;
        tc::Snapshot s;
        if (!guardedTransportMemory(t, phraseScope.root) || !snapOf(t, s) || s.recording || s.playing == play || !sameRoot(phraseScope.root)) { out.why = "phrase_transport_state_changed"; return; }
        PhraseCommit<Gate> finalFrame{&gate, play, {}};
        if (!play) {
            auto& sample = finalFrame.sample;
            sample.tick = nowMs(); sample.at = s.position;
            sample.left = s.left; sample.right = s.right; sample.cycle = s.cycle;
        }
        const CommandCommit checkTicket{PhraseCommit<Gate>::accept, &finalFrame, "phrase_gate_refused"};
        runCommand(c, "Transport", play ? "Start" : "Stop", r, phraseScope.root, nullptr, &t, nullptr, nullptr, &checkTicket);
        out.dispatched = r.attempted; out.why = r.why;
        out.calls = r.calls; out.result = r.result; out.accepted = r.executed;
        out.same = freshProject(phraseScope.root, phraseEpoch);
        out.readable = out.same && guardedTransportMemory(phraseAfter, phraseScope.root) && stateReadable(phraseAfter) && phraseAfter.recording.read;
    };
    if (!H16_GUARD(body, "host16_project_phrase_command")) {
        out.fault = true; out.calls = r.calls; out.dispatched = r.attempted;
        state.hostFault = true; latch("w5_phrase", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
    }
    ps.hostCalls += out.calls;
    if (out.accepted) { ++ps.transportCommands; if (play) ++ps.plays; else ++ps.phraseStops; }
    return !out.fault && out.accepted && out.same && out.readable && !phraseAfter.recording.value;
}
// A C++ exception can escape an in-flight command. Keep that uncertainty,
// even if shutdown was also requested. The original exception still propagates.
template <class Start229>
static bool beginWithPage229(phrase_job::Job& job, Start229 start) {
    try { return start() && !PhraseFrame229::closing(); }
    catch (...) { job.close(phrase_job::uncertain); throw; }
}
static void opPhraseBegin(FILE* f, const char* wire) {
    if (!needLevel(f, pc::kTransportRung)) return;
    std::string_view w(wire ? wire : "");
    constexpr std::string_view sep = ":ticket=";
    const size_t at = w.find(sep);
    tc::Request req{};
    if (at == std::string_view::npos || !tc::parse(w.substr(0, at), tc::Action::Inspect, req) || req.pid != GetCurrentProcessId()) return projectError(f, "invalid_phrase_scope");
    PhraseFrame229 frame229;
    if (!frame229.held || phrasePending()) return projectError(f, "previous_phrase_active");
    if (const char* refusal = hostCallRefusal()) return projectError(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t0;
    if (!guardedRegistry(g) || !g.activeRoot || g.activeRoot != req.root) { if (g.identityMismatch) latch("4_registry", g.error); return projectError(f, "transport_active_project_unavailable_or_changed"); }
    if (!guardedTransportMemory(t0, req.root) || !stateReadable(t0)) return projectError(f, t0.error ? t0.error : "transport_state_unavailable");
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);   // 15 reads no history; a take is refused by the dispatch below (phrase_transport_state_changed)
    if (!serveRequestId) return projectError(f, "phrase_request_id_unavailable");
    phrase_job::Job& job = phraseJob();
    if (!job.open(w.substr(at + sep.size()), serveRequestId)) return projectError(f, "phrase_ticket_or_source_changed");
    phraseScope = req; phraseEpoch = ws.scopeEpoch;
    ++ps.phrasesBegun;
    PhraseReceipt out;
    const bool ok = beginWithPage229(job, [&] {
        return phraseDispatch(true, [&job](const phrase_job::Transport& t) { return job.startGate(t); }, out);
    });
    if (ok) job.accepted(); else job.close(out.dispatched ? phrase_job::uncertain :
        PhraseFrame229::closing() ? phrase_job::detached : phrase_job::rejected);
    wuse();
    fprintf(f, "\"ok\":%s,\"accepted\":%s,\"same_project\":%s,\"submitted\":%s,\"completed\":%s,\"state_available\":%s,\"dispatch_result\":%d,\"phrase_armed\":%s",
            jb(ok), jb(out.accepted), jb(out.same), jb(out.dispatched), jb(ok && phraseAfter.playing.value), jb(out.readable), out.result, jb(ok));
    if (out.readable) { fputc(',', f); emitState(f, phraseAfter); }
    if (!ok) { fputs(",\"error\":\"phrase_play_not_confirmed_no_replay\",\"why\":", f); js(f, out.fault ? "read_chain_guarded_fault_during_host_call" : out.why); }
    fprintf(f, ",\"phrase_page_id\":%llu,\"stop_by\":\"serving_tick_when_the_page_signals\",\"host_result_trusted\":false,\"host_calls_this_request\":%u,", serveRequestId, out.calls);
    emitLevelMembers(f);
    fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(out.dispatched));
}
// The serving tick (host16_read_chain.inc tick(), every ~50 ms on the initialize thread): the 15 phrase_transport::tick.
// The tap reader never calls the host. The Stop is gated by the job (witness, page signal, claim) and by the bridge
// (no request in flight, no latch / host fault, initialize thread with a visible window); a refusal closes the page as
// "unavailable" (15: taint). The write level is not required: the Stop completes the phrase the W5 begin started.
namespace cls { static void tick(); }   // host16_project_close.inc
namespace opn { static void tick(unsigned long long unpublished=0); static void report(FILE*); static bool busy(); static void watchSave(); static void endSave(); static bool messageSeen(); static void reportMessage(FILE*); static const char* askedDuringOpen(uintptr_t root); }   // host16_project_open.inc
static void phraseTick(unsigned long long unpublished) {
    cls::tick();   // fable-16only: no-op unless a close posted by the bridge is unresolved
    opn::tick(unpublished);   // the same for an open
    if (state.busy) return;
    PhraseFrame229 frame229;
    if (!frame229.held || !phrasePending()) return;
    phrase_job::Job& job = phraseJob();
    struct Busy { Busy() { state.busy = true; } ~Busy() { state.busy = false; } };
    try {
        job.poll([](auto& gate, phrase_job::Status& refusal) {
            Busy busy;
            if (hostCallRefusal()) { refusal = phrase_job::unavailable; return false; }
            PhraseReceipt out;
            const bool sent = phraseDispatch(false, gate, out);
            if (!sent && !out.dispatched && PhraseFrame229::closing()) refusal = phrase_job::detached;
            else if (!sent && !out.dispatched && out.why && !strcmp(out.why, "command_not_enabled_now"))
                refusal = phrase_job::denied;
            return sent;
        }, [](double& position, bool& playing) {
            Busy busy;
            static TransportMemory t;
            if (state.processLatched || state.hostFault || !freshProject(phraseScope.root, phraseEpoch) || !guardedTransportMemory(t, phraseScope.root) || !stateReadable(t) ||
                !t.recording.read || t.recording.value) return false;
            position = t.models[0].stored; playing = t.playing.value;
            return true;
        });
    } catch (...) { job.close(phrase_job::uncertain); }
}

// ── the bound document (memory): project primary -> PArrangement -> FFile -> path (the composer replica) ──
static bool readPathString(uintptr_t s, std::wstring& out, const char*& why) {
    out.clear();
    uintptr_t vt = 0, buffer = 0, buffer2 = 0; uint32_t flags = 0, flags2 = 0;
    if (!rdv(s, vt) || vt != state.base + pf::kFStringVtRva) { why = "path_string_not_an_FString"; return false; }
    if (!rdv(s + pf::kStrFlags, flags) || !rdv(s + pf::kStrBuffer, buffer)) { why = "path_string_unreadable"; return false; }
    const uint32_t length = flags & pf::kStrLenMask;
    if (!length) return true;
    if (!(flags >> pf::kStrWideBit & 1u)) { why = "path_string_not_wide"; return false; }
    if (length > pc::kMaxPath || !buffer) { why = "path_string_too_long_or_null"; return false; }
    out.resize(length);
    if (!rd(buffer, &out[0], sizeof(wchar_t) * length)) { out.clear(); why = "path_buffer_unreadable"; return false; }
#ifdef HOST16_READ_CHAIN_TEST_STEP
    HOST16_READ_CHAIN_TEST_STEP("project_path_string_between_reads");   // offline harness: the string changes while it is read
#endif
    if (!rdv(s + pf::kStrFlags, flags2) || !rdv(s + pf::kStrBuffer, buffer2) || flags2 != flags || buffer2 != buffer) { out.clear(); why = "path_changed_while_read"; return false; }
    if (out.find(L'\0') != std::wstring::npos) { out.clear(); why = "path_has_nul"; return false; }
    return true;
}
static const char* fileClassRow(uintptr_t file, bool fullPath, bool& fnpath) {
    uintptr_t vt = 0;
    if (!rdv(file, vt)) return nullptr;
    fnpath = vt == state.base + pf::kFNPathVtRva;
    if (fullPath) return fnpath ? "p.file.fullPath(memory)[FNPath]" : "p.file.fullPath(memory)[FPath]";
    return nullptr;
}
// The full path of an FFile, by the composer 0x3b16730 replica: dir + ("\" unless dir empty / ends with "\" / leaf empty) + leaf.
static bool readFilePath(uintptr_t file, std::wstring& path, const char*& why) {
    path.clear();
    bool fnpath = false;
    const char* row = fileClassRow(file, true, fnpath);
    if (!row || !pgate(file, row, false)) { why = "document_file_class_not_FNPath_or_FPath"; return false; }
    if (!pbody("p.file.composer").ok || !pbody("p.file.baseCtor").ok) { why = "file_path_composer_body_mismatch"; return false; }
    std::wstring dir, leaf;
    if (!readPathString(file + pf::kFileDir, dir, why) || !readPathString(file + pf::kFileLeaf, leaf, why)) return false;
    path = dir;
    if (!dir.empty() && dir.back() != L'\\' && !leaf.empty()) path += L'\\';
    path += leaf;
    if (path.size() > pc::kMaxPath) { path.clear(); why = "path_longer_than_1024"; return false; }
    return true;
}
constexpr uint32_t kDocFlagWord = 0x144;   // bit 0 on the arrangement is a term of the close test (closequery/MAP.md); the root's word is only shown
struct Doc { bool ok = false; const char* why = "not_read"; uintptr_t primary = 0, arrangement = 0, file = 0; unsigned char dirty = 0xff; std::wstring path; bool fnpath = false; bool flagRead[2]{}; uint32_t flagWord[2]{}; };
static void readDoc(uintptr_t activeRoot, Doc& d) {
    d = Doc{};
    d.primary = activeRoot - cg::kRootInPrimary;
    ObjectCheck op, oa;
    if (!checkObject(op, "project_primary", d.primary, 0x4471c40, ".?AVMRoot@Steinberg@@", 0)) { d.why = "project_primary_identity_mismatch"; return; }
    if (!rdv(d.primary + pf::kArrangementInProject, d.arrangement) || !checkObject(oa, "arrangement", d.arrangement, pf::kArrangementVtRva, pf::kArrangementClass, 0)) { d.why = "arrangement_type_mismatch"; return; }
    uintptr_t back = 0;
    if (!rdv(d.arrangement + pf::kArrProject, back) || back != d.primary) { d.why = "arrangement_back_link_mismatch"; return; }
    if (!pgate(d.arrangement, "p.arr.getFile(memory)", false)) { d.why = "arrangement_getFile_gate_refused"; return; }
    if (!rdv(d.arrangement + pf::kArrFile, d.file) || !rdv(d.arrangement + pf::kArrDirty, d.dirty)) { d.why = "arrangement_fields_unreadable"; return; }
    d.flagRead[0] = rdv(d.arrangement + kDocFlagWord, d.flagWord[0]); d.flagRead[1] = rdv(d.primary + kDocFlagWord, d.flagWord[1]);
    if (!d.file) { d.why = "unnamed_project_refused_no_save_dialog"; return; }
    if (!objectAddressOk(d.file)) { d.why = "document_file_not_in_committed_memory"; return; }
    const char* why = nullptr;
    fileClassRow(d.file, true, d.fnpath);
    if (!readFilePath(d.file, d.path, why)) { d.why = why; return; }
    if (d.path.empty()) { d.why = "unnamed_project_refused_no_save_dialog"; return; }
    d.ok = true; d.why = nullptr;
}
static bool guardedDoc(uintptr_t activeRoot, Doc& d) {
    auto body = [&] { NativeRegionCacheScope regions; readDoc(activeRoot, d); };
    if (!H16_GUARD(body, "host16_project_document_read")) { d = Doc{}; d.why = "read_chain_guarded_read_fault"; return false; }
    return d.ok;
}
// The other terms of Cubase's own close test (0x1cfa080), read from memory, nothing called: fable-static/closequery/MAP.md. 15 reads the
// arrangement byte alone (p0_project_lifecycle_native.inc:158). 1 set, 0 clear, -1 not read.
static constexpr uintptr_t kDeviceRootVt = 0x41acfd8, kWindowManagerRva = 0x5974b00;
static constexpr uint32_t kManagerFlags = 0x50, kNodeFlags = 0x1f8, kNodeCounted = 0x1200, kNodeChanged = 0x230;
static constexpr unsigned kMaxDeviceNodes = 65536, kMaxDeviceDepth = 24, kNamedDevices = 8;
struct CloseTerms { int flag = -1, device = -1, windows = -1; const char* why = nullptr; unsigned nodes = 0, set = 0; long long walkUs = -1; char names[kNamedDevices][256] = {}; };
// 1 / 0: the class is / is not a PDeviceNode, by the profile's class table, else by the base classes its own RTTI lists. -1: not readable.
static int deviceNodeClass(uintptr_t vt) {
    for (const auto& c : host16::mixer::kNodeClasses) if (vt == state.base + c.vt0) return 1;
    uintptr_t col = 0; uint32_t f[6] = {}, h[4] = {};
    if (!rdv(vt - 8, col) || !rd(col, f, sizeof(f)) || f[0] != 1 || f[1] || !f[4]) return -1;
    const uintptr_t module = col - f[5];
    if (!rd(module + f[4], h, sizeof(h)) || !h[2] || h[2] > 64) return -1;
    static const char want[] = ".?AVPDeviceNode@Steinberg@@";
    for (uint32_t i = 0; i < h[2]; ++i) {
        uint32_t row = 0, type = 0; char name[sizeof(want)] = {};
        if (!rdv(module + h[3] + 4ull * i, row) || !rdv(module + row, type) || !rd(module + type + 16, name, sizeof(name))) return -1;
        if (!memcmp(name, want, sizeof(want))) return 1;
    }
    return 0;
}
struct DeviceLevel { uintptr_t node; mx::MixKids kids; unsigned next; };
static DeviceLevel deviceLevels[kMaxDeviceDepth + 1];
static void nameDevice(CloseTerms& t, int depth, uintptr_t node) {   // "VST Mixer/Channels/Vocals/Insert 1"
    if (t.set > kNamedDevices) return;
    std::string path; static mx::MixName n;
    for (int i = 1; i <= depth + 1; ++i) {
        if (i > 1) path += '/';
        path += mx::readName(i <= depth ? deviceLevels[i].node : node, n) && n.text[0] ? n.text : "?";
    }
    size_t cut = path.size() < 255 ? path.size() : 255;
    while (cut < path.size() && cut && (static_cast<unsigned char>(path[cut]) & 0xc0) == 0x80) --cut;
    memcpy(t.names[t.set - 1], path.data(), cut); t.names[t.set - 1][cut] = 0;
}
static void readDeviceTerm(CloseTerms& t) {
    uintptr_t mixer = 0, vt = 0, root = 0;
    if (!rdv(state.base + host16::mixer::kMixerGlobalRva, mixer) || !mx::heapObject(mixer) || !rdv(mixer, vt) || vt != state.base + host16::mixer::kMixerVt0 ||
        !rdv(mixer + 0x30, root) || !mx::heapObject(root) || !rdv(root, vt) || vt != state.base + kDeviceRootVt) { t.why = "device_root_not_found"; return; }
    if (!mx::nameIs(root, "Device Root")) { t.why = "device_root_name_differs"; return; }
    const char* miss = nullptr; int depth = 0; uintptr_t sameVt = 0; int sameCls = 0; static unsigned char part[kNodeChanged + 1 - kNodeFlags];
    deviceLevels[0] = {root, mx::kids(root), 0};   // the root's own byte is not tested by the host
    if (!deviceLevels[0].kids.ok) { t.why = deviceLevels[0].kids.why; return; }
    while (depth >= 0) {
        auto& l = deviceLevels[depth];
        if (l.next >= l.kids.count) { --depth; continue; }
        const uintptr_t node = mx::childAt(l.kids, l.next++);
        if (++t.nodes > kMaxDeviceNodes) { miss = "device_tree_above_bound"; break; }
        uint32_t flags = 0; unsigned char changed = 0;
        if (!mx::heapObject(node) || !rdv(node, vt)) { miss = "device_node_unreadable"; continue; }
        const int cls = vt == sameVt ? sameCls : deviceNodeClass(vt); sameVt = vt; sameCls = cls;
        if (!cls) continue;   // no device node: the host does not go down there either
        if (cls < 0) { miss = "device_node_class_unknown"; continue; }
        if (!rd(node + kNodeFlags, part, sizeof(part))) { miss = "device_node_unreadable"; continue; }
        memcpy(&flags, part, 4); changed = part[sizeof(part) - 1];
        if (!depth && !(flags & kNodeCounted)) continue;
        if (changed) { ++t.set; nameDevice(t, depth, node); }
        const mx::MixKids below = mx::kids(node);
        if (!below.ok) { miss = below.why; continue; }
        if (!below.count) continue;
        if (depth == static_cast<int>(kMaxDeviceDepth)) { miss = "device_tree_above_bound"; continue; }
        deviceLevels[++depth] = {node, below, 0};
    }
    t.device = t.set ? 1 : miss ? -1 : 0;
    if (t.device < 0) t.why = miss;
}
// The host asks for the devices and the window manager only for its active project. That is what d is: every caller passes the registry's
// active root, and the registry reads the same place the host compares with (activation.managerSlot + 0xf8).
static void readCloseTerms(const Doc& d, CloseTerms& t, bool devices) {
    if (!d.primary || !d.arrangement) { t.why = "document_not_read"; return; }
    if (d.flagRead[0]) t.flag = static_cast<int>(d.flagWord[0] & 1); else t.why = "arrangement_flag_unreadable";   // on the arrangement, not on the root
    uintptr_t manager = 0; uint16_t word = 0;
    if (rdv(state.base + kWindowManagerRva, manager) && (!manager || rdv(manager + kManagerFlags, word))) t.windows = (word & 2) != 0; else t.why = "window_manager_unreadable";
    if (!devices) { if (!t.why) t.why = "device_nodes_not_asked_for"; return; }
    LARGE_INTEGER from{}, to{}, per{}; QueryPerformanceFrequency(&per); QueryPerformanceCounter(&from);
    readDeviceTerm(t);
    QueryPerformanceCounter(&to); t.walkUs = per.QuadPart ? (to.QuadPart - from.QuadPart) * 1000000 / per.QuadPart : -1;
}
// devices: walk the device tree. Once for a close, once for a save copy, and for a state read that asks; a poll never does (the tree can be large).
static void guardedCloseTerms(const Doc& d, CloseTerms& t, bool devices) {
    auto body = [&] { NativeRegionCacheScope regions; rc::resetInPlace(t); readCloseTerms(d, t, devices); };
    if (!H16_GUARD(body, "host16_project_close_terms_read")) { rc::resetInPlace(t); t.why = "read_chain_guarded_read_fault"; }
}
// 1: a term says modified, that is certain. 0: every term was read and is clear. -1: the root's own check or the arrangement byte could not be
// read. kMoreUnread: those are clear, one of the others could not be read; it stops nothing, that was the way before they were read at all.
static constexpr int kMoreUnread = -2;
static bool moreSet(const CloseTerms& t) { return t.flag == 1 || t.device == 1 || t.windows == 1; }
static int modifiedState(const History& h, const Doc& d, const CloseTerms& t) {
    if (h.modified == 1 || d.dirty == 1 || moreSet(t)) return 1;
    if (h.modified != 0 || d.dirty != 0) return -1;
    return t.flag || t.device || t.windows ? kMoreUnread : 0;
}
static const char* unknownWhy(int st) { return st >= 0 ? nullptr : st == kMoreUnread ? "device_or_window_term_not_read" : "a_term_could_not_be_read"; }
static const char* modifiedSource(int st, const Doc& d, const CloseTerms& t) {   // the first one in the host's order
    return st != 1 ? nullptr : d.dirty == 1 ? "arrangement_byte" : t.flag == 1 ? "arrangement_flag" : t.device == 1 ? "device_nodes" : t.windows == 1 ? "window_manager" : "project_root";
}
static void emitModified(FILE* f, int st, const char* reason, const Doc& d, const CloseTerms& t) {
    fprintf(f, ",\"modified\":%s,\"modified_reason\":", st == 1 ? "true" : st ? "null" : "false"); js(f, reason);
    fputs(",\"modified_source\":", f); js(f, modifiedSource(st, d, t));
    const bool devices = st == 1 && t.device == 1;
    fputs(",\"modified_devices\":[", f);
    for (unsigned i = 0; devices && i < t.set && i < kNamedDevices; ++i) { if (i) fputc(',', f); js(f, t.names[i]); }
    fprintf(f, "],\"modified_devices_more\":%u,\"modified_note\":", devices && t.set > kNamedDevices ? t.set - kNamedDevices : 0);
    js(f, devices ? "A MixConsole or plug-in change marks the project changed even after it is undone. Cubase does this itself and asks on close." : nullptr);
    fputs(",\"device_walk_us\":", f); if (t.walkUs < 0) fputs("null", f); else fprintf(f, "%lld", t.walkUs);
}
static const char* triBool(int v) { return v < 0 ? "null" : jb(v == 1); }
static uintptr_t application(const char*& row) {
    uintptr_t app = 0, vt = 0;
    row = nullptr;
    if (!rdv(state.base + pf::kAppGlobalRva, app) || !app || !objectAddressOk(app) || !rdv(app, vt)) return 0;
    if (vt == state.base + pf::kCubaseAppVtRva) row = "p.app.saveDocument[PCubaseApplication]";
    else if (vt == state.base + pf::kSequencerAppVtRva) row = "p.app.saveDocument[PSequencerApplication]";
    return row ? app : 0;
}

static bool sameDocument(const Doc& a, const Doc& b) {
    return a.ok && b.ok && a.primary == b.primary && a.arrangement == b.arrangement && a.file == b.file && a.path == b.path && a.fnpath == b.fnpath;
}
static bool sameApplication(uintptr_t app, const char* row) {
    const char* now = nullptr;
    return app && row && application(now) == app && now && !strcmp(row, now);
}
// Before and inside a save: the same project and level. 15 saves while playing, recording, with a caret or a held button, and looks at no
// history (p0_project_lifecycle_native.inc:188-306).
static bool saveBoundary(unsigned level, uintptr_t root) { return freshProject(root, ws.scopeEpoch) && !hostBusyReason() && granted(level); }
static bool projectBoundary(unsigned level, const History& h, const TransportMemory& t) {
    static History current; static TransportMemory play;
    return granted(level) && freshProject(h.root, ws.scopeEpoch) && h.countsComplete &&
           guardedHistory(current, h.root) && current.countsComplete && h.history == current.history && h.token == current.token &&
           guardedTransportMemory(play, h.root) && !play.playing.value && sameCommandTransport(t, play) &&
           !userBusy(&play, &current) && granted(level) && freshProject(h.root, ws.scopeEpoch);
}
static void retainCopy(const Doc& src, uintptr_t root, uintptr_t app, const char* appRow, const std::wstring& copy,
                       const fs::Facts& original, const fs::Facts& backup) {
    prove(ps.stepSaveCopy, root);
    auto& p = pendingCopy; p.valid = false; p.pid = GetCurrentProcessId(); p.root = root; p.epoch = state.scopeEpoch;
    p.primary = src.primary; p.arrangement = src.arrangement; p.file = src.file; p.app = app; p.appRow = appRow;
    wcscpy_s(p.source, src.path.c_str()); wcscpy_s(p.copy, copy.c_str());
    p.sourceFacts = original; p.copyFacts = backup; p.valid = true;
}
// The copy secures the file on disk; an edit made after it is what the save is for.
static bool copyMatches(const CopyProof& p, uintptr_t root, const Doc& src, uintptr_t app, const char* row) {
    return p.valid && p.pid == GetCurrentProcessId() && p.epoch == state.scopeEpoch && p.root == root && src.ok && p.primary == src.primary && p.arrangement == src.arrangement && p.file == src.file && app && p.app == app &&
           row && p.appRow && !strcmp(p.appRow, row) && src.path == p.source;
}
static bool copyFilesStillNamed(const CopyProof& p) {
    std::wstring source, copy;
    return p.valid && !fs::existingFileInSandbox(sandbox(), p.source, source) && !fs::existingFileInSandbox(sandbox(), p.copy, copy) &&
        lw::samePathInsensitive(source, p.source) && lw::samePathInsensitive(copy, p.copy) &&
        fs::stillNamed(p.source, p.sourceFacts) && fs::stillNamed(p.copy, p.copyFacts);
}
static bool canGrantSave(const CopyProof& p) {
    static Doc d;
    const char* row = nullptr; const uintptr_t app = application(row);
    return p.valid && freshProject(p.root, p.epoch) && guardedDoc(p.root, d) &&
        copyMatches(p, p.root, d, app, row) && copyFilesStillNamed(p) && freshProject(p.root, p.epoch);
}
// A borrowed file binding may be restored only while the same open document
// still points to our temporary object. Never overwrite an intervening rebind.
static bool stillBound(const Doc& original, uintptr_t file, const std::wstring& path) {
    static Registry g; static Doc now;
    if (!guardedRegistry(g)) return false;
    for (int i = 0; i < g.count; ++i) {
        const auto& r = g.projects[i];
        if (r.object != original.primary || r.root != original.primary + cg::kRootInPrimary) continue;
        return guardedDoc(r.root, now) && now.primary == original.primary && now.arrangement == original.arrangement && now.file == file && now.path == path;
    }
    return false;
}
static bool newCopyPath(const std::wstring& folder, const std::wstring& target) {
    std::wstring finalPath;
    return !fs::newFileInSandbox(folder, target, finalPath) && lw::samePathInsensitive(target, finalPath);
}
// ── save_project_copy (W15) ──
static void emitFacts(FILE* f, const char* name, const fs::Facts& x) {
    fprintf(f, ",\"%s\":{\"exists\":%s,\"readable\":%s,\"bytes\":%llu,\"cpr_container_valid\":%s,\"sha256\":", name, jb(x.exists), jb(x.readable), static_cast<unsigned long long>(x.size), jb(x.cpr));
    js(f, x.readable ? x.sha256 : nullptr); fputc('}', f);
}
static void jpath(FILE* f, const std::wstring& p) { jw(f, p.c_str()); }   // UTF-16 code units as JSON \u escapes (non-ASCII paths stay exact)
struct CopyRun {
    bool constructed = false, constructionOk = false, rebound = false, native = false, restored = false, oldRetained = false, oldReleased = false, newReleased = false;
    bool dirtyReasserted = false, attempted = false, setAttempted = false; unsigned calls = 0; uintptr_t newFile = 0; const char* why = nullptr; std::wstring newPath;
};
static void saveCopySequence(const Doc& d, uintptr_t app, const char* appRow, const std::wstring& target, uintptr_t root, const fs::Facts& source, CopyRun& cr, const std::wstring& folder) {
    using Alloc = void* (*)(size_t);
    using Ctor = void* (*)(void*, const wchar_t*, int);
    using RefFn = uint32_t (*)(void*);
    using SetFile = void (*)(void*, void*);
    using SaveDocument = bool (*)(void*, void*, void*);
    const char* oldAdd = d.fnpath ? "p.file.addRef[FNPath]" : "p.file.addRef[FPath]";
    const char* oldRel = d.fnpath ? "p.file.release[FNPath]" : "p.file.release[FPath]";
    // every gate before the first call: nothing runs unless the whole sequence is callable
    if (!pbodiesOf(pc::kSaveCopyRung)) { cr.why = "save_copy_body_pin_mismatch"; return; }
    const uintptr_t tSave = ptarget(app, appRow), tSet = ptarget(d.arrangement, "p.arr.setFile"), tAdd = ptarget(d.file, oldAdd), tRel = ptarget(d.file, oldRel);
    if (!tSave || !tSet || !tAdd || !tRel || !pgate(d.arrangement, "p.arr.setDirty", true)) { cr.why = "save_copy_call_gate_refused"; return; }
    // 1. the target FFile: operator new + the FNPath ctor (the 15 prepareLiteralFile), its role and path read back
    void* storage = reinterpret_cast<Alloc>(callAddress(state.base + pfixedRow("p.alloc.operatorNew")->rva))(pf::kFileSize); pcall(cr.calls);
    cr.constructed = storage != nullptr;
    if (!storage) { cr.why = "target_FFile_allocation_failed"; return; }
    void* file = reinterpret_cast<Ctor>(callAddress(state.base + pfixedRow("p.file.ctor")->rva))(storage, target.c_str(), 0); pcall(cr.calls);
    cr.newFile = reinterpret_cast<uintptr_t>(storage);
    uintptr_t vt16 = 0; uint16_t kind = 1; int32_t refs = 0; const char* why = nullptr;
    const bool role = file == storage && rdv(cr.newFile + 0x10, vt16) && vt16 == state.base + pf::kFNPath16VtRva && rdv(cr.newFile + pf::kFileKind, kind) && kind == 0 &&
                      rdv(cr.newFile + pf::kFileRefCount, refs) && refs == 1;
    const uintptr_t tNewRel = role ? ptarget(cr.newFile, "p.file.release[FNPath]") : 0;
    cr.constructionOk = role && tNewRel && readFilePath(cr.newFile, cr.newPath, why) && cr.newPath == target;
    if (!cr.constructionOk) {
        cr.why = "native_FFile_literal_destination_readback_mismatch";
        if (tNewRel) { reinterpret_cast<RefFn>(callAddress(tNewRel))(storage); pcall(cr.calls); cr.newReleased = true; }   // else leaked: never call an unproven release
        return;
    }
    // 2. Re-check the owner after constructing the temporary file, and
    // again after setFile. Either host operation can have re-entered the UI.
    if (stillBound(d, d.file, d.path) && sameApplication(app, appRow) && newCopyPath(folder, target) && fs::stillNamed(d.path.c_str(), source) &&
        saveBoundary(pc::kSaveCopyRung, root)) {
        reinterpret_cast<RefFn>(callAddress(tAdd))(reinterpret_cast<void*>(d.file)); pcall(cr.calls); cr.oldRetained = true;
        if (stillBound(d, d.file, d.path) && freshProject(root, ws.scopeEpoch) && granted(pc::kSaveCopyRung) &&
            ptarget(d.arrangement, "p.arr.setFile") == tSet) {
            cr.setAttempted = true;
            reinterpret_cast<SetFile>(callAddress(tSet))(reinterpret_cast<void*>(d.arrangement), storage); pcall(cr.calls);
            cr.rebound = stillBound(d, cr.newFile, target);
            if (cr.rebound && sameApplication(app, appRow) && newCopyPath(folder, target) && fs::stillNamed(d.path.c_str(), source) &&
                ptarget(app, appRow) == tSave && saveBoundary(pc::kSaveCopyRung, root)) {
                cr.attempted = true; pcall(cr.calls);
                cr.native = reinterpret_cast<SaveDocument>(callAddress(tSave))(reinterpret_cast<void*>(app), reinterpret_cast<void*>(d.arrangement), nullptr);
            } else if (cr.rebound) cr.why = "save_copy_owner_or_destination_changed";
            if (stillBound(d, cr.newFile, target) && ptarget(d.arrangement, "p.arr.setFile") == tSet) {
                reinterpret_cast<SetFile>(callAddress(tSet))(reinterpret_cast<void*>(d.arrangement), reinterpret_cast<void*>(d.file)); pcall(cr.calls);
            }
        } else cr.why = "save_copy_owner_or_destination_changed";
        cr.restored = stillBound(d, d.file, d.path);
        reinterpret_cast<RefFn>(callAddress(tRel))(reinterpret_cast<void*>(d.file)); pcall(cr.calls); cr.oldReleased = true;
    } else cr.why = "save_copy_owner_or_destination_changed";
    reinterpret_cast<RefFn>(callAddress(tNewRel))(storage); pcall(cr.calls); cr.newReleased = true;
}
// The host counts the project as saved once the copy is written (live c-03, 2026-12-23: the history term was cleared, the byte was 0 before).
// Its unsaved changes are not in the source file, so a project that was modified by either sign is marked again.
static void reassertDirty(const Doc& d, bool modified, CopyRun& cr, unsigned char& after, unsigned char& final) {
    rdv(d.arrangement + pf::kArrDirty, after);
    if (cr.attempted && modified && after == 0 && stillBound(d, d.file, d.path)) {
        const uintptr_t t = ptarget(d.arrangement, "p.arr.setDirty");
        if (t) { reinterpret_cast<void (*)(void*)>(callAddress(t))(reinterpret_cast<void*>(d.arrangement)); pcall(cr.calls); cr.dirtyReasserted = true; }
    }
    rdv(d.arrangement + pf::kArrDirty, final);
}
// A single-use rung is spent by its own call: exactly that grant goes (R19-I: the other grants, W5 included, stay).
static void consumeRung(unsigned rung, const char* why) {
    if (!granted(rung)) return;
    setGrants(host16_rungs::without(ws.grants, rung)); ++ps.consumed; ++ws.drops; ws.lastDrop = why;
    for (auto& a : ws.approval) a = false;
}
static void saveFault(FILE* f, bool submitted, bool touched, unsigned calls) {
    ++ps.refusals; ++ws.refusals;
    fputs("\"ok\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"executed\":null,", f);
    fprintf(f, "\"submitted\":%s,\"outcome\":\"unknown_do_not_replay\",\"host_calls_this_request\":%u,", jb(submitted), calls);
    emitLevelMembers(f);
    fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", touched ? "null" : "false");
}
static void opSaveCopy(FILE* f, const char* op) {
    if (!needLevel(f, pc::kSaveCopyRung)) return;
    const char* wire = strchr(op, ':');
    lw::Request req;
    constexpr char kNewCopy[] = ":new_copy=1";
    const bool ordinary=wire && strncmp(wire,kNewCopy,sizeof(kNewCopy)-1)==0 && wire[sizeof(kNewCopy)-1]==':';
    if (ordinary != ordinaryCopy || (ordinary && hasFileRoot()))
        return projectError(f, "copy_request_and_grant_scope_differ");
    if (ordinary) wire+=sizeof(kNewCopy)-1;
    if (const char* bad = wire ? lw::parse(lw::Action::SaveCopy, wire + 1, req) : "invalid_project_lifecycle_wire") return projectError(f, bad);
    if (req.pid != GetCurrentProcessId()) return projectError(f, "project_lifecycle_pid_or_thread_mismatch");
    if (!ordinary && !hasFileRoot()) return projectError(f, "sandbox_root_required_at_the_w15_raise");
    std::wstring root(fileSandbox()), target, finalTarget;
    if (!fs::toWide(req.pathUtf8, target)) return projectError(f, "target_path_not_absolute_cpr");
    // A normal copy can be made in a different directory. Resolve its folder
    // independently of the active file and do not widen the session sandbox.
    if (ordinary) {
        if (!lw::absoluteCprPath(target)) return projectError(f,"target_path_not_absolute_cpr");
        if (const char* bad=fs::sandboxRoot(std::wstring(pc::parentOf(target)),root)) return projectError(f,bad);
    }
    if (const char* bad = fs::newFileInSandbox(root, target, finalTarget)) return projectError(f, bad);
    if (const char* refusal = hostCallRefusal()) return projectError(f, refusal);
    gateLogReset();
    static Registry g; static History h0, h1;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return projectError(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != req.root) return projectError(f, "active_project_identity_mismatch");
    if (!guardedHistory(h0, g.activeRoot)) h0.modified = -1;   // reported as unknown; 15 reads only the dirty byte
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);
    static Doc src;
    if (!guardedDoc(g.activeRoot, src)) return projectError(f, src.why);
    std::wstring sourceFinal;
    if (!lw::absoluteCprPath(src.path)) return projectError(f, "native_project_file_is_not_an_absolute_cpr");
    std::wstring sourceDir(root);
    if (ordinary)
        if (const char* bad=fs::sandboxRoot(std::wstring(pc::parentOf(src.path)),sourceDir)) return projectError(f,bad);
    if (const char* bad = fs::existingFileInSandbox(sourceDir, src.path, sourceFinal)) return projectError(f, bad);
    // (the target cannot be the source: the target must not exist, the source must)
    const std::wstring dir(pc::parentOf(finalTarget));
    const fs::Facts sourceBefore = fs::facts(src.path);
    if (!sourceBefore.exists || !sourceBefore.readable) return projectError(f, "bound_cpr_missing_or_unreadable_on_disk");
    if (!lw::samePathInsensitive(sourceFinal, src.path) || !fs::stillNamed(src.path.c_str(), sourceBefore))
        return projectError(f, "bound_cpr_must_have_one_stable_file_identity");
    std::vector<std::wstring> dirBefore, dirAfter;
    const bool listedBefore = fs::listDir(dir, dirBefore);
    const char* appRow = nullptr;
    const uintptr_t app = application(appRow);
    if (!app) return projectError(f, "native_application_singleton_type_mismatch");
    // the last read before the first call: the binding is what the checks above saw
#ifdef HOST16_READ_CHAIN_TEST_STEP
    HOST16_READ_CHAIN_TEST_STEP("project_save_copy_before_last_read");   // offline harness: the user rebinds / edits between the checks and the calls
#endif
    static Doc again;
    if (!guardedDoc(g.activeRoot, again) || again.arrangement != src.arrangement || again.file != src.file || again.path != src.path)
        return projectError(f, "source_binding_changed_before_save");
    src.dirty = again.dirty;
    static CloseTerms terms; guardedCloseTerms(again, terms, true); const int before = modifiedState(h0, src, terms);
    if (!sameApplication(app, appRow) || !newCopyPath(root, finalTarget) || !fs::stillNamed(src.path.c_str(), sourceBefore) ||
        !saveBoundary(pc::kSaveCopyRung, req.root)) return projectError(f, "save_copy_owner_or_destination_changed");
    pendingCopy.valid = ps.stepSaveCopy = false;
    static CopyRun cr; cr = CopyRun{};
    ++ps.copyAttempts;
    unsigned char dirtyAfterSave = 0xff, dirtyFinal = 0xff; const bool wasModified = src.dirty != 0 || before == 1;
    auto body = [&] { NativeRegionCacheScope regions; saveCopySequence(src, app, appRow, finalTarget, req.root, sourceBefore, cr, root); if (cr.restored) reassertDirty(src, wasModified, cr, dirtyAfterSave, dirtyFinal); };
    opn::watchSave();
    const bool guarded = H16_GUARD(body, "host16_project_save_copy");
    opn::endSave();
    if (cr.calls) consumeRung(pc::kSaveCopyRung, "save_copy_consumed_the_w15_rung");
    if (!guarded) {
        state.hostFault = true; latch("w15_save_copy", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        return saveFault(f, cr.attempted, cr.setAttempted, cr.calls);
    }
    if (!cr.calls) { if (gateLog.why && strstr(gateLog.why, "mismatch")) latch("w15_save_copy", gateLog.why); fputs("\"ok\":false,\"error\":", f); js(f, cr.why); fputs(",\"executed\":false,\"host_calls_this_request\":0,\"gate\":", f); emitGateLog(f, true); fputs(",\"project_touched\":false}", f); return; }
    wuse();
    static Doc now;
    const bool restored = cr.restored && guardedDoc(g.activeRoot, now) && sameDocument(src, now);
    const bool ownerStable = restored && sameApplication(app, appRow) && freshProject(req.root, ws.scopeEpoch);
    if (cr.oldRetained && !restored) { latch("w15_save_copy", "source_binding_not_restored"); wdrop("save_copy_binding_not_restored"); }
    const bool hOk = ownerStable && guardedHistory(h1, g.activeRoot);
    const bool dirtyPreserved = dirtyFinal != 0xff && (dirtyFinal != 0) == wasModified;
    const bool modifiedPreserved = !wasModified || dirtyFinal == 1 || (hOk && h1.modified == 1);
    const fs::Facts sourceAfter = fs::facts(src.path), copy = fs::facts(finalTarget);
    const bool sourceUnchanged = fs::sameVerifiedFile(sourceBefore, sourceAfter) && fs::stillNamed(src.path.c_str(), sourceAfter);
    std::wstring finalCopy;
    const bool separateCopy = copy.cpr && copy.readable && !fs::sameFile(sourceAfter, copy) && fs::stillNamed(finalTarget.c_str(), copy) &&
        !fs::existingFileInSandbox(root, finalTarget, finalCopy) && lw::samePathInsensitive(finalTarget, finalCopy);
    const bool listedAfter = fs::listDir(dir, dirAfter);
    const bool ok = cr.constructionOk && cr.rebound && cr.native && restored && dirtyPreserved && modifiedPreserved && sourceUnchanged && separateCopy && freshProject(req.root, ws.scopeEpoch);
    if (ok) ++ps.savesCopied;
    fputs(ordinary ? "\"copy_scope\":\"new_destination\"," : "\"copy_scope\":\"sandbox\",", f);
    if (ok && !ordinary) retainCopy(src, req.root, app, appRow, finalTarget, sourceAfter, copy);
    fputs("\"ok\":", f); fputs(jb(ok), f); fputs(",\"error\":", f);
    js(f, ok ? nullptr : cr.why ? cr.why : !cr.constructionOk ? (cr.why ? cr.why : "native_FFile_literal_destination_readback_mismatch") : !cr.rebound ? "temporary_rebind_not_observed"
             : !cr.native ? opn::messageSeen() ? "cubase_showed_a_message_and_did_not_save" : "native_save_returned_false" : !restored ? "source_binding_not_restored" : !dirtyPreserved ? "source_dirty_state_not_preserved"
             : !modifiedPreserved ? "source_modified_state_not_preserved_save_the_project_by_hand" : !sourceUnchanged ? "source_cpr_changed" : "copy_missing_or_not_cpr_container");
    fprintf(f, ",\"project_root\":\"%llx\",\"native_called\":", static_cast<unsigned long long>(req.root)); jhex(f, pentry(appRow)->targetRva);
    fprintf(f, ",\"native_returned\":%s,\"source_path\":", cr.attempted ? jb(cr.native) : "null"); jpath(f, src.path);
    fputs(",\"target_path\":", f); jpath(f, finalTarget);
    emitFacts(f, "source_before", sourceBefore); emitFacts(f, "source_after", sourceAfter); emitFacts(f, "copy", copy);
    fprintf(f, ",\"temporary_rebind_observed\":%s,\"source_binding_restored\":%s,\"source_cpr_unchanged\":%s,\"dirty_before\":%s,\"dirty_after_save\":",
            jb(cr.rebound), jb(restored), jb(sourceUnchanged), before < 0 ? "null" : jb(wasModified));
    fputs(dirtyAfterSave == 0xff ? "null" : jb(dirtyAfterSave != 0), f);
    fprintf(f, ",\"dirty_reasserted\":%s,\"dirty_preserved\":%s,\"partial_target_left\":%s,\"reopen_verified\":false,\"overwrite\":\"refuse\",\"dialog_path_used\":false",
            jb(cr.dirtyReasserted), jb(dirtyPreserved), jb(!ok && copy.exists));
    fprintf(f, ",\"history_modified_before\":%s,\"history_modified_after\":%s,\"modified_state_preserved\":%s",
            h0.modified < 0 ? "null" : jb(h0.modified == 1), !hOk || h1.modified < 0 ? "null" : jb(h1.modified == 1), wasModified || !before ? jb(modifiedPreserved) : "null");
    fputs(",\"modified_before_source\":", f); js(f, modifiedSource(before, src, terms));
    // The byte alone can be clear even when closing would prompt. Do not
    // walk plug-in state again just to turn an unknown into false.
    fprintf(f,",\"arrangement_flag_before\":%s,\"arrangement_flag_after\":%s,\"modified_after\":%s",
            jb(src.dirty != 0),dirtyFinal==0xff ? "null" : jb(dirtyFinal!=0),
            ownerStable && (dirtyFinal==1 || (hOk && h1.modified==1)) ? "true" : "null");
    opn::reportMessage(f);
    fputs(",\"new_files_in_target_directory\":[", f);
    int listed = 0;
    if (listedBefore && listedAfter)
        for (const auto& n : dirAfter) {
            bool old = false; for (const auto& o : dirBefore) if (lw::samePathInsensitive(o, n)) { old = true; break; }
            if (!old && listed < 16) { if (listed++) fputc(',', f); jpath(f, n); }
        }
    fprintf(f, "],\"directory_listing_complete\":%s,\"sandbox_root\":", jb(listedBefore && listedAfter)); jpath(f, root);
    emitRedLine(f, appRow);   // R18-F: saveDocument reaches the product-feature query inside the host (recorded, not gated)
    fprintf(f, ",\"target_file_object_path_readback\":%s,\"host_calls_this_request\":%u,\"write_level_consumed\":true,", jb(cr.constructionOk), cr.calls); emitLevelMembers(f);
    fputs(",\"gate\":", f); emitGateLog(f, true);
    fprintf(f, ",\"submitted\":%s,\"project_touched\":%s,\"host_verified_on_build\":false}", jb(cr.attempted), jb(cr.setAttempted));
}

// ── R18-F: save_native_project (W16; owner decision 2026-12-22: saving in 16 only on sandbox projects or copies) ──
// The 15 p0_project_lifecycle_native.inc saveProject: saveDocument(app, doc, null) in place on the bound file; the file
// facts before / after, the write observed, the binding stable. 16 rule: the bound file lies strictly inside the session
// sandbox by final path (no alias / link). saveDocument consults the product-feature query inside the host: an ordinary
// host function, called; that internal reach is recorded (red_line member), never a gate.
namespace opn { static bool captureOpenFile(const wchar_t* path, fs::Facts& file); }
// Only the literal file bound to the active project. Do not set a persistent
// directory from a Save, reuse the W5 directory when the caller supplied one.
struct CurrentSaveBinding {
    uintptr_t root = 0; uint64_t epoch = 0; Doc document;
    fs::Facts file{}; std::wstring directory;
};
// Keep the non-serving host load path inert, as for the other receipts.
static CurrentSaveBinding& currentDocument() {
    static CurrentSaveBinding binding;
    return binding;
}
static const char* prepareCurrentSave() {
    currentSave=false;
    auto& b = currentDocument();
    b.root=ws.approvalRoot; b.epoch=state.scopeEpoch;
    if (!b.root || !granted(pc::kTransportRung) || !freshProject(b.root,b.epoch))
        return "save_current_binding_unavailable";
    if (!guardedDoc(b.root,b.document) || !b.document.ok || !lw::absoluteCprPath(b.document.path))
        return "native_project_file_is_not_an_absolute_cpr";
    if (hasFileRoot()) b.directory=sandbox();
    else if (const char* err=fs::sandboxRoot(std::wstring(pc::parentOf(b.document.path)),b.directory)) return err;
    std::wstring canonical;
    if (const char* err=fs::existingFileInSandbox(b.directory,b.document.path,canonical)) return err;
    if (!lw::samePathInsensitive(canonical,b.document.path) ||
        !opn::captureOpenFile(b.document.path.c_str(),b.file) || !freshProject(b.root,b.epoch))
        return "save_current_binding_unavailable";
    grantedCopy.valid=false;
    currentSave=true;
    return nullptr;
}
static bool currentSaveMatches(uintptr_t root, const Doc& d, const fs::Facts& file) {
    const auto& b=currentDocument();
    return currentSave && root==b.root && b.epoch==state.scopeEpoch &&
           (!hasFileRoot() || lw::samePathInsensitive(sandbox(), b.directory)) &&
           sameDocument(b.document,d) && fs::sameFile(b.file,file) && fs::sameWrite(b.file,file) &&
           b.file.size == file.size && file.links == 1;
}
static void opSaveInPlace(FILE* f, const char* op) {
    if (!needLevel(f, pc::kSaveRung)) return;
    const char* wire = strchr(op, ':');
    lw::Request req;
    // A Save preceded by the current-document grant requires an explicit
    // current-document request as well. A previous client may have disappeared
    // after the raise. An old/scoped wire can only consume an actual copy proof.
    constexpr char kDirect[] = ":current_document=1";
    const bool marked=wire && strncmp(wire,kDirect,sizeof(kDirect)-1)==0 && wire[sizeof(kDirect)-1]==':';
    if (marked != currentSave) return projectError(f, "save_request_and_grant_scope_differ");
    if (marked) wire += sizeof(kDirect)-1;
    if (const char* bad = wire ? lw::parse(lw::Action::Save, wire + 1, req) : "invalid_project_lifecycle_wire") return projectError(f, bad);
    if (req.pid != GetCurrentProcessId()) return projectError(f, "project_lifecycle_pid_or_thread_mismatch");
    const bool direct = currentSave;
    if (!direct && !hasFileRoot()) return projectError(f, "sandbox_root_required_at_the_w5_w13_w14_or_w15_raise");
    const std::wstring root(direct ? currentDocument().directory : sandbox());
    if (const char* refusal = hostCallRefusal()) return projectError(f, refusal);
    gateLogReset();
    static Registry g; static History h0, h1;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return projectError(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != req.root) return projectError(f, "active_project_identity_mismatch");
    if (!guardedHistory(h0, g.activeRoot)) h0.modified = -1;   // reported as unknown; 15 reads only the dirty byte
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);
    auto stale = [&](const char* why) {
        consumeRung(pc::kSaveRung, "save_in_place_scope_lost");
        return projectError(f, why);
    };
    static Doc src;
    if (!guardedDoc(g.activeRoot, src)) return stale(src.why);
    if (direct && !sameDocument(currentDocument().document,src)) return stale("bound_document_changed_before_save");
    if (!lw::absoluteCprPath(src.path)) return stale("native_project_file_is_not_an_absolute_cpr");
    std::wstring boundFinal;
    if (const char* bad = fs::existingFileInSandbox(root, src.path, boundFinal)) return stale(bad);
    if (!lw::samePathInsensitive(boundFinal, src.path)) return stale("bound_path_not_canonical_link_or_alias_refused");
    const fs::Facts before = fs::facts(src.path);
    if (!before.exists || !before.readable) return stale("bound_cpr_missing_or_unreadable_on_disk");
    const char* appRow = nullptr;
    const uintptr_t app = application(appRow);
    if (!app) return stale("native_application_singleton_type_mismatch");
    if (direct) {
        if (!currentSaveMatches(req.root,src,before)) return stale("bound_document_changed_before_save");
    } else if (!copyMatches(grantedCopy, req.root, src, app, appRow) || !copyFilesStillNamed(grantedCopy) ||
        !fs::sameVerifiedFile(grantedCopy.sourceFacts, before) ||
        !fs::sameVerifiedFile(grantedCopy.copyFacts, fs::facts(grantedCopy.copy)))
        return stale("save_copy_no_longer_matches_document_or_verified_files");
#ifdef HOST16_READ_CHAIN_TEST_STEP
    HOST16_READ_CHAIN_TEST_STEP("project_save_in_place_before_last_read");
#endif
    static Doc again;
    if (!guardedDoc(g.activeRoot, again) || !sameDocument(src, again) ||
        !sameApplication(app, appRow) ||
        !(direct ? currentSaveMatches(req.root,again,before) && fs::stillNamed(again.path.c_str(),before) :
                    copyFilesStillNamed(grantedCopy)) || !saveBoundary(pc::kSaveRung, req.root))
        return stale("source_binding_or_scope_changed_before_save");
    src.dirty = again.dirty;
    ++ps.saveAttempts;
    unsigned calls = 0; bool gated = false, native = false;
    auto body = [&] {
        NativeRegionCacheScope regions;
        const uintptr_t tSave = ptarget(app, appRow);
        if (!tSave || !pbodiesOf(pc::kSaveRung) || !freshProject(req.root, ws.scopeEpoch) || !granted(pc::kSaveRung)) return;
        gated = true; pcall(calls);
        native = reinterpret_cast<bool (*)(void*, void*, void*)>(callAddress(tSave))(reinterpret_cast<void*>(app), reinterpret_cast<void*>(src.arrangement), nullptr);
    };
    opn::watchSave();
    const bool guarded = H16_GUARD(body, "host16_project_save_in_place");
    opn::endSave();
    if (calls) consumeRung(pc::kSaveRung, "save_in_place_consumed_the_w16_rung");
    if (!guarded) {
        state.hostFault = true; latch("w16_save", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        return saveFault(f, gated, gated, calls);
    }
    if (!gated) { if (gateLog.why && strstr(gateLog.why, "mismatch")) latch("w16_save", gateLog.why); fputs("\"ok\":false,\"error\":\"save_in_place_call_gate_refused\",\"executed\":false,\"host_calls_this_request\":0,\"gate\":", f); emitGateLog(f, true); fputs(",\"project_touched\":false}", f); return; }
    wuse();
    static Doc now;
    const bool bindingStable = freshProject(req.root, ws.scopeEpoch) && sameApplication(app, appRow) && guardedDoc(g.activeRoot, now) && sameDocument(src, now);
    unsigned char dirtyAfter = 0xff;
    auto readDirty = [&] { NativeRegionCacheScope regions; rdv(src.arrangement + pf::kArrDirty, dirtyAfter); };
    if (!H16_GUARD(readDirty, "host16_project_save_dirty_read")) dirtyAfter = 0xff;
    const bool hOk = bindingStable && guardedHistory(h1, g.activeRoot);
    const fs::Facts after = fs::facts(src.path);
    const bool shaChanged = before.readable && after.readable && strcmp(before.sha256, after.sha256) != 0;
    const bool writeObserved = after.exists && (!fs::sameWrite(before, after) || shaChanged);
    std::wstring verifiedFinal;
    const bool named = after.readable && fs::stillNamed(src.path.c_str(), after) && !fs::existingFileInSandbox(root, src.path, verifiedFinal) &&
                       lw::samePathInsensitive(verifiedFinal, src.path);
    const bool ok = native && bindingStable && writeObserved && after.cpr && named;
    if (ok) ++ps.savesInPlace;
    fputs("\"ok\":", f); fputs(jb(ok), f); fputs(",\"error\":", f);
    js(f, ok ? nullptr : !native ? opn::messageSeen() ? "cubase_showed_a_message_and_did_not_save" : "native_save_returned_false" : !bindingStable ? "source_binding_drifted" : !writeObserved ? "no_disk_write_observed" : !named ? "written_file_identity_not_verified" : "written_file_is_not_a_cpr_container");
    fprintf(f, ",\"project_root\":\"%llx\",\"native_called\":", static_cast<unsigned long long>(req.root)); jhex(f, pentry(appRow)->targetRva);
    fprintf(f, ",\"native_returned\":%s,\"path\":", jb(native)); jpath(f, src.path);
    emitFacts(f, "before", before); emitFacts(f, "after", after);
    fprintf(f, ",\"sha_changed\":%s,\"write_observed\":%s,\"binding_stable\":%s,\"dirty_before\":%s,\"dirty_after\":", jb(shaChanged), jb(writeObserved), jb(bindingStable), jb(src.dirty != 0));
    fputs(dirtyAfter == 0xff ? "null" : jb(dirtyAfter != 0), f);
    fputs(",\"dialog_path_used\":false,\"service_action_save_document_used\":false", f); opn::reportMessage(f);
    // the 16 members
    fputs(direct ? ",\"save_scope\":\"current_document\"" : ",\"save_scope\":\"verified_copy\"", f);
    fprintf(f, ",\"bound_file_inside_sandbox\":true,\"history_modified_before\":%s,\"history_modified_after\":%s,\"sandbox_root\":",
            h0.modified < 0 ? "null" : jb(h0.modified == 1), !hOk || h1.modified < 0 ? "null" : jb(h1.modified == 1)); jpath(f, root);
    emitRedLine(f, appRow);
    fprintf(f, ",\"host_calls_this_request\":%u,\"write_level_consumed\":true,", calls); emitLevelMembers(f);
    fputs(",\"gate\":", f); emitGateLog(f, true);
    fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f);
}

#include "host16_project_export.inc"   // R18-E: the W14 export rung (namespace pr::ex)
#include "host16_project_rip.inc"      // R18-G: the W13 render-in-place rung (namespace pr::rip)

// ── ladder integration (R19-I: the merged rung table owns numbers, bases and proofs; this file adds the sandbox and the single use) ──
static_assert(host16_rungs::kMaxRung == pc::kSaveRung, "the project rungs are the last rows of the merged table");
static_assert(host16_rungs::kRungs[pc::kRenderRung].base == pc::kTransportRung && host16_rungs::kRungs[pc::kExportRung].base == pc::kTransportRung &&
              host16_rungs::kRungs[pc::kSaveCopyRung].base == pc::kTransportRung && host16_rungs::kRungs[pc::kSaveRung].base == pc::kTransportRung,
              "render, export, save copy and save in place are independent of each other");
// R24: a fresh W1/W2 and W5 scope establishes the read side. A previous seek is
// diagnostic only. Never walk the registry for each row in inspect_write_ladder.
static bool positionProof() { return ws.stepTransport && ws.stepHistory && ws.proofRoot; }
static bool hasRoot() { return ps.sandboxLength != 0; }
static bool saveCopyProof() { return ps.stepSaveCopy; }
// The last check of a raise (after pid / nonce / base / read level / proof / approval): the sandbox, installed on success; the
// W13..15 read their own current position; W16 still consumes a verified save-copy proof. nullptr = ok.
static const char* raiseCheck(unsigned wanted, bool hasSandbox, const std::string& sandboxHex, bool newWav, bool saveCurrent, bool newCopy, bool documentParent199) {
    if (wanted != pc::kTransportRung && wanted < pc::kRenderRung) return nullptr;   // not a project rung (opSetWriteLevel refused a sandbox there)
    if (wanted == pc::kSaveRung && !pc::saveInPlaceEnabled()) return "save_in_place_disabled_by_decision_flag";
    std::wstring root;
    if (hasSandbox) {
        std::string utf8;
        if (!lw::hexDecode(sandboxHex, utf8)) return "invalid_sandbox_hex";
        std::wstring requested;
        if (!fs::toWide(utf8, requested)) return "sandbox_root_not_utf8";
        if (const char* e = fs::sandboxRoot(requested, root)) return e;
        if (root.size() > pc::kMaxPath) return "path_longer_than_1024";
        if (ps.sandboxLength && !lw::samePathInsensitive(sandbox(), root)) return "sandbox_root_already_fixed_for_this_session";
    }
    if (saveCurrent) {
        if (wanted!=pc::kSaveRung || newWav || hasSandbox) return "invalid_save_current_request";
        return prepareCurrentSave();
    }
    if (!hasFileRoot() && root.empty()) {
        // The two modes have separate wire tokens; opSetWriteLevel rejects cross-use.
        if (wanted == pc::kRenderRung && (!newWav || !ex::renderOpen()))
            return "sandbox_hex_required_at_the_w13_raise";
        // A bound directory takes priority, regardless of the other enabled features.
        if (wanted == pc::kExportRung && !newWav)
            return "sandbox_hex_required_at_the_w14_raise";
        if (wanted == pc::kSaveCopyRung && !newCopy) return "sandbox_hex_required_at_the_w15_raise";
        if (wanted == pc::kSaveRung) return "sandbox_root_required_at_the_w5_w13_w14_or_w15_raise";
    }
    if (wanted >= pc::kRenderRung && wanted <= pc::kSaveCopyRung) {
        // No locator setter and no focus operation. This is a read on the approved
        // project only. Each operation still owns its own final busy/playback checks.
        static TransportMemory view;
        tc::Snapshot current{};
        if (!guardedTransportMemory(view, ws.approvalRoot) || !snapOf(view, current))
            return "project_transport_snapshot_unavailable";
        // 15 saves during a take (p0_project_lifecycle_native.inc:188-306), so the save rung is granted then too. Renders keep their own rule.
        if (const char* b = wanted == pc::kSaveCopyRung ? hostBusyReason() : userBusy(&view, nullptr)) return b;
        if (!granted(pc::kTransportRung) || !freshProject(ws.approvalRoot, ws.approvalEpoch))
            return "write_approval_project_changed_run_inspect_write_call_targets_again";
    }
    if (wanted == pc::kSaveCopyRung) {
        if (newCopy && (hasSandbox || hasFileRoot())) return "invalid_new_copy_scope";
        ordinaryCopy=newCopy;
    }
    if (documentParent199) {
        // This is the same document the host must verify before posting Close.
        // The parent may be used even if the project file itself was removed.
        Doc active199;
        if (!guardedDoc(ws.approvalRoot, active199) || !active199.ok || !lw::absoluteCprPath(active199.path) ||
            !lw::samePathInsensitive(std::wstring(pc::parentOf(active199.path)), root) || !freshProject(ws.approvalRoot, ws.approvalEpoch))
            return "w5_document_parent_changed_or_unavailable";
    }
    if (!root.empty() && !setSandbox(root, wanted, documentParent199))
        return "sandbox_root_already_fixed_for_this_session";
    if (wanted == pc::kSaveRung) {
        if (!canGrantSave(pendingCopy)) {
            pendingCopy.valid = ps.stepSaveCopy = false;
            return "save_copy_no_longer_matches_document_or_verified_files";
        }
        currentSave = false;
        grantedCopy = pendingCopy;
        pendingCopy.valid = ps.stepSaveCopy = false;
    }
    else if (wanted != pc::kTransportRung) ps.stepPosition = false;
    return nullptr;
}
// The report-only pass of the project rungs: every target against the image vtable (classes are not instantiated
// before use except the transport api / app / arrangement, which are checked live when present), every body.
static void report(FILE* f, bool* stageOk) {
    static Registry g; static TransportMemory t;
    uintptr_t api = 0, app = 0, arr = 0; const char* appRow = nullptr;
    auto find = [&] {
        NativeRegionCacheScope regions;
        if (state.report.passed && guardedRegistry(g) && g.activeRoot) {
            if (guardedTransportMemory(t, g.activeRoot)) api = t.main + t16::transportApi.value16;
            uintptr_t a = 0, parent = 0; ObjectCheck oa;
            if (rdv(g.activeRoot - cg::kRootInPrimary + pf::kArrangementInProject, a) && checkObject(oa, "arrangement", a, pf::kArrangementVtRva, pf::kArrangementClass, 0) &&
                rdv(a + pf::kArrProject, parent) && parent == g.activeRoot - cg::kRootInPrimary) arr = a;
        }
        app = application(appRow);
    };
    if (!H16_GUARD(find, "host16_project_report_find")) api = app = arr = 0;
    if (!api) stageOk[pc::kTransportRung] = false;
    if (!arr) stageOk[pc::kRenderRung] = false;
    if (!arr || !app) stageOk[pc::kSaveCopyRung] = stageOk[pc::kSaveRung] = false;
    fprintf(f, ",\"project_instances\":{\"transport\":%s,\"arrangement\":%s,\"application\":%s},\"missing_project_dependencies\":{", jb(api != 0), jb(arr != 0), jb(app != 0));
    for (const unsigned n : pc::kProjectRungs) {
        const char* missing = nullptr;
        if (!hasProjectDependencies(n, missing)) stageOk[n] = false;
        fprintf(f, "%s\"%u\":", n == pc::kTransportRung ? "" : ",", n); js(f, missing);
    }
    fputc('}', f);
    fputs(",\"project_targets\":[", f);
    for (size_t i = 0; i < pp::kProjectTargetCount; ++i) {
        const auto& e = pp::kProjectTargets[i]; const unsigned rung = pp::kProjectTargetRung[i];
        uintptr_t object = 0, imageVt = state.base + e.vtableRva; const char* source = "image_vtable_not_instantiated_before_use";
        if (!strncmp(e.id, "p.transport.", 12) && api) { object = api; imageVt = 0; source = "transport_api"; }
        else if (!strncmp(e.id, "p.app.", 6) && app && appRow && !strcmp(appRow, e.id)) { object = app; imageVt = 0; source = "application_singleton"; }
        else if (!strncmp(e.id, "p.arr.", 6) && arr) { object = arr; imageVt = 0; source = "active_arrangement"; }
        cg::GateResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = cg::check(state.report.image, state.base, object, &e, e.role == calls::Role::Call, Reader{}, imageVt); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_project_report_gate")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        if (!r.ok) failConsumers(stageOk, rung, e.id);
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, e.id); fprintf(f, ",\"rung\":%u,\"object_source\":", rung); js(f, source);
        fputs(",\"object_class\":", f); js(f, r.seen.rttiOk ? r.seen.rtti : nullptr); fputs(",\"expected_class\":", f); js(f, e.rttiClass);
        fprintf(f, ",\"slot\":%u,\"expected_target_rva\":", e.slot); jhex(f, e.targetRva);
        fprintf(f, ",\"rung_gate_ok\":%s,\"rung_why\":", jb(r.ok)); js(f, r.why); fputc('}', f);
    }
    fputs("],\"project_red_line_reach\":[", f);   // R18-F: recorded, not a gate
    for (size_t i = 0; i < sizeof(pp::kProjectRedReach) / sizeof(pp::kProjectRedReach[0]); ++i) {
        const auto& r = pp::kProjectRedReach[i];
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, r.id); fprintf(f, ",\"reaches_inside_host\":%s,\"fifteen_twin_reaches\":%s,\"path\":", jb(r.reaches16), jb(r.reaches15)); js(f, r.path16);
        fputs(",\"bridge_calls_it\":false,\"gated\":false}", f);
    }
    fputs("],\"project_bodies\":[", f);
    for (size_t i = 0; i < sizeof(pp::kProjectBodies) / sizeof(pp::kProjectBodies[0]); ++i) {
        cg::BodyResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = pbody(pp::kProjectBodies[i].id); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_project_report_body")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        if (!r.ok) failConsumers(stageOk, pp::kProjectBodyRung[i], pp::kProjectBodies[i].id);
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, pp::kProjectBodies[i].id); fprintf(f, ",\"rung\":%u,\"digest_ok\":%s,\"rung_why\":", pp::kProjectBodyRung[i], jb(r.ok)); js(f, r.why); fputc('}', f);
    }
    for (const auto& x : host16::fixed::kRows) {   // R18-F: gate kind "fixed-address function" (R19-I: this lane's rows of the shared table)
        if (strncmp(x.id, "p.", 2)) continue;
        cg::BodyResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = fixedCheck(&x, "fixed_function_not_in_the_shared_table"); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_project_report_fixed")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        if (!r.ok) failConsumers(stageOk, x.rung, x.id);
        fputs(",{\"id\":", f); js(f, x.id); fprintf(f, ",\"rung\":%u,\"gate_kind\":\"fixed_address_function\",\"fifteen_rva\":", x.rung); jhex(f, x.rva15);
        fprintf(f, ",\"fifteen_match_permille\":%u,\"calls_aligned\":\"%u/%u/%u\"", x.similarityPermille, x.callsAligned, x.calls16, x.calls15);
        fprintf(f, ",\"digest_ok\":%s,\"rung_why\":", jb(r.ok)); js(f, r.why); fputc('}', f);
    }
    fputc(']', f);
    ex::report(f, stageOk);   // R18-E: export_targets / export_bodies / export pins / recorded red-line reach (rung 14)
    fputs(",\"project_rungs_targets_match\":{", f);
    for (const unsigned l : pc::kProjectRungs) fprintf(f, "%s\"%u\":%s", l == pc::kTransportRung ? "" : ",", l, jb(stageOk[l]));
    fputs("}", f);
}
static void ladder(FILE* f) {
    fputs(",\"project_rungs\":{\"verify_position_only\":true,\"scoped_transport_commands\":true,\"meter_playback_anchor_v1\":true,\"sandbox_root\":", f);
    if (!ps.sandboxLength) fputs("null", f); else jpath(f, sandbox());
    fprintf(f, ",\"w5_document_parent_v1\":true,\"smf_file_scope\":\"%s\"",
            !ps.sandboxLength ? "unbound" : ps.smfFileScope ? "sandbox" : "document_parent");
    if (!hasFileRoot())
        fprintf(f, ",\"new_copy_directory_v1\":true,\"new_copy_held\":%s",jb(ordinaryCopy && granted(pc::kSaveCopyRung)));
    if (pc::saveInPlaceEnabled())
        fprintf(f, ",\"current_document_save_v1\":true,\"current_document_save_held\":%s",jb(currentSave && granted(pc::kSaveRung)));
    fprintf(f, ",\"steps\":{\"transport_position_verified\":%s,\"save_copy_verified\":%s},\"save_in_place_enabled\":%s,\"phrase_pending\":%s",
            jb(ps.stepPosition), jb(ps.stepSaveCopy), jb(pc::saveInPlaceEnabled()), jb(phrasePending()));
    fprintf(f, ",\"counters\":{\"host_calls\":%llu,\"positions_set\":%llu,\"transport_commands\":%llu,\"save_copy_attempts\":%llu,\"saves_copied\":%llu,\"rungs_consumed\":%llu,\"refusals\":%llu}",
            ps.hostCalls, ps.positionsSet, ps.transportCommands, ps.copyAttempts, ps.savesCopied, ps.consumed, ps.refusals);
    fprintf(f, ",\"transport_counters\":{\"plays\":%llu,\"playback_commands\":%llu,\"phrases_begun\":%llu,\"phrase_stops\":%llu,\"save_in_place_attempts\":%llu,\"saves_in_place\":%llu}",
            ps.plays, ps.playbackCommands, ps.phrasesBegun, ps.phraseStops, ps.saveAttempts, ps.savesInPlace);   // R18-F
    ex::ladderMembers(f);   // R18-E
    rip::ladderMembers(f);  // R18-G
    fputs(",\"not_wired_operations\":[", f);
    for (size_t i = 0; i < pp::kProjectRefusedCount; ++i) {
        const auto& x = pp::kProjectRefused[i];
        if (!strcmp(x.op,"activate_native_project")) continue;
        if (host16_part_smf::servedImport(x.op)) continue;   // never the first row
        if (i) fputc(',', f);
        fputs("{\"operation\":", f); js(f, x.op); fputs(",\"missing_link_confidence\":", f); js(f, x.confidence); fputs(",\"reason\":", f); js(f, x.reason);
        fputs(",\"resolved_by\":", f); js(f, x.liveResolver); fputc('}', f);
    }
    fputs("]}", f);
}
// The wired targets of rung s in the ladder's stages list (names, operations, base, proof come from the merged rung table).
static void ladderWired(FILE* f, unsigned s, bool& comma) {
    auto emit = [&](const char* id) { if (comma) fputc(',', f); comma = true; js(f, id); };
    for (size_t k = 0; k < pp::kProjectTargetCount; ++k) if (pp::kProjectTargetRung[k] == s) emit(pp::kProjectTargets[k].id);
    for (const auto& d : projectDependencies) if (projectUses(s, pc::kSaveCopyRung, d.id) &&
        (s != pc::kSaveCopyRung || d.gate != ProjectGate::Slot)) emit(d.id);
    if (s == pc::kExportRung) ex::ladderTargets(f, comma);
}
#include "host16_doc_reads.inc"
#include "host16_lifecycle.inc"
#include "host16_project_close.hpp"
#include "host16_project_close.inc"
#include "host16_project_open.inc"
namespace harmony { static void handle(FILE*, const char*, bool); }
namespace lyrics426 { static void handle(FILE*,const char*); }
namespace ranges420 { static void handle(FILE*,const char*,bool); }
namespace chain424 { static void handle(FILE*,const char*); }
namespace strumBindings {
using Frame=mr::piano::Binding;
using M=mr::piano::Memory;
struct Class {
    const char* name; uintptr_t primary,controller,slot,entry;
};
constexpr Class key{".?AVMKeyEditController@Steinberg@@",0x4419b30,0x4419ed0,6,0x23ed2a0};
constexpr Class midi{".?AVPMidiEditInspectorController@Steinberg@@",0x43b2c50,0x43b2d20,6,0x21945b0};
constexpr Class strum{".?AVMidiStrumController@Steinberg@@",0x43a69d8,0x43a6aa8,4,0x17c6220};
constexpr Class level{".?AVFloatDefValue@Binding@Steinberg@@",0x4274c70,0x4274ed8,0,0};
struct Control {
    uintptr_t value=0;
    uint32_t tag=0;
    float plain=0;
    uint32_t depth=0;
};
struct Field {
    const char* key;
    const char* wire;
    const char* json;
    uint32_t tag;
};
constexpr Field contour[]={
    {"startSlope",":start_slope=","start_slope_pct",2},
    {"endSlope",":end_slope=","end_slope_pct",6},
    {"targetPosition",":target_position=","target_position_pct",3},
    {"keepEnd",":keep_end=","keep_end",8},
    {"startStrumActive",":start_enabled=","start_enabled",0},
    {"endStrumActive",":end_enabled=","end_enabled",4}
};
constexpr uint32_t kMaxSpreadTag=7u;
struct Session{
    int startEnabled=-1, endEnabled=-1;
    struct { uintptr_t field=0; int32_t current=0; uint32_t depth=0; } maximum;
    Control extra[6]{};
    Frame b{};
    uint64_t epoch=0;
    uintptr_t root=0,inspector=0,panel=0,start=0,end=0;
    float a=0,bv=0;
    uint32_t da=0,db=0;
    int calls=0;
};
static bool role(uintptr_t p, uintptr_t type,const char* name,unsigned adjustment) {
    M m; const char* why=nullptr;
    return p && m.object(p) && m.same(p+adjustment,state.base+type) &&
           rc::rttiIs(state.report.image,state.base+type,name,adjustment,Reader{},&why);
}
static bool pair(uintptr_t p, const Class& c) {
    return role(p,c.primary,c.name,0) && role(p,c.controller,c.name,16);
}
static bool matchSlot(uintptr_t v,uintptr_t slot,uintptr_t expected) {
    M m;
    return m.same(state.base+v+sizeof(uintptr_t)*slot,state.base+expected) &&
        rc::imageClass(state.report.image,state.base+expected)==rc::AddressClass::ImageCode;
}
static bool current(const Session& s) {
    if(!freshProject(s.root,s.epoch) || hostCallRefusal())return false;
    Frame check;
    return !mr::piano::capture(mr::dir,check) && check.same(s.b) && pair(s.b.unit,key);
}
static const char* child(Session& s, uintptr_t p, const Class& type, const char* name,uintptr_t& result) {
    result=0;
    if(!current(s) || !pair(p,type) || !matchSlot(type.controller,type.slot,type.entry))return "named_owner_changed";
    using Get=void*(__fastcall*)(void*,const char*);
    suspendNativeRegionCache();
    ++s.calls; wcall();
    result=reinterpret_cast<uintptr_t>(reinterpret_cast<Get>(state.base+type.entry)(reinterpret_cast<void*>(p+16),name));
    if(!current(s) || !pair(p,type))return "owner_changed_during_lookup";
    return nullptr;
}
static bool linkedPanel(const M& m,uintptr_t p,const Class& type,uintptr_t& result) {
    if(p<32 || (p&7) || !m.object(p))return false;
    uintptr_t vt=0;
    if(!m.word(p,vt))return false;
    const auto object=vt==state.base+type.primary ? p :
                      vt==state.base+type.controller ? p-16 : 0;
    if(!object || !pair(object,type) || !m.same(p,vt))return false;
    result=object;
    return true;
}

// Insert inside pr::strumBindings. No UI, dispatch, control or history calls.
static Control controlAt(const Session& s,unsigned index) {
    if(!index)return {s.start,1,s.a,s.da};
    if(index==1)return {s.end,5,s.bv,s.db};
    return s.extra[index-2];
}
struct Target { bool present=false,set=false; double wanted=0; };
struct Args {
    bool spreadRead=false,spreadWrite=false;
    int32_t spreadChoice=0;
    Target extra[6]{};
    bool extended=false;
    unsigned pid=0;
    uintptr_t root=0,part=0;
    bool write=false,anyEvents=false,setStart=false,setEnd=false;
    double start=0,end=0;
    std::vector<uintptr_t> ids;
};
struct Selection { uintptr_t part=0; std::vector<uintptr_t> ids;
    std::vector<std::pair<uintptr_t,std::vector<uintptr_t>>> extra;
};
static Target targetAt(const Args& a,unsigned index) {
    if(!index)return {true,a.setStart,a.start};
    if(index==1)return {true,a.setEnd,a.end};
    return a.extra[index-2];
}
static bool parse(const char* wire,bool write,Args& a) {
    a=Args{};
    tr::Run r{};
    if (!wire || !tr::parseScope(wire,r)) return false;
    a.pid=r.pid; a.root=r.root; a.write=write;
    using V=std::string_view;
    V s(wire),part,events,start,end;
    constexpr V spreadSuffix=":max_spread=";
    const auto suffixAt=s.find(spreadSuffix);
    if(suffixAt!=V::npos){
        a.spreadRead=true;
        const V word=s.substr(suffixAt+spreadSuffix.size());
        if(word!="read"){
            if(!write || word.empty())return false;
            const auto to=word.data()+word.size();
            const auto parsed=std::from_chars(word.data(),to,a.spreadChoice);
            if(parsed.ec!=std::errc{} || parsed.ptr!=to)return false;
            constexpr int32_t observed[]={0,1,2,3,4};
            for(const auto v:observed)if(a.spreadChoice==v)a.spreadWrite=true;
            if(!a.spreadWrite)return false;
        }
        s=s.substr(0,suffixAt);
    }
    auto field=[&](V key,V& v) {
        if (s.substr(0,key.size())!=key) return false;
        s.remove_prefix(key.size());
        v=s.substr(0,s.find(':')); s.remove_prefix(v.size());
        return !v.empty();
    };
    auto id=[](V v,uintptr_t& out) {
        uint64_t n=0;
        if (v.empty() || v.front()=='0' || !wc::parseHex64(v.data(),v.size(),n) || !n) return false;
        out=static_cast<uintptr_t>(n); return true;
    };
    auto value=[](V v,bool& set,double& number) {
        if (v=="keep") return true;
        set=true;
        const auto z=std::from_chars(v.data(),v.data()+v.size(),number);
        return z.ec==std::errc{} && z.ptr==v.data()+v.size() && number>=-100 && number<=100;
    };
    if (!field(":part=",part) || !field(":events=",events) || (part!="current" && !id(part,a.part))) return false;
    if (write && (!field(":start=",start) || !field(":end=",end) ||
        !value(start,a.setStart,a.start) || !value(end,a.setEnd,a.end))) return false;
    bool hasTarget=a.setStart||a.setEnd||a.spreadWrite;
    if(!s.empty()){
        for(unsigned i=0;i<6;++i){
            if((i==3 || i==4) && s.empty())break; // Accept both legacy contour formats.
            V word;
            if(!field(contour[i].wire,word))return false;
            if(word=="keep")continue;
            auto& target=a.extra[i];
            target.present=true;
            a.extended=true;
            if(word=="read")continue;
            if(!write)return false;
            if(i>=3){
                if(word!="on" && word!="off")return false;
                target.set=true;
                target.wanted=word=="on"?1.0:0.0;
            } else if(!value(word,target.set,target.wanted) || !target.set)return false;
            hasTarget=true;
        }
        if(!a.extended)return false;
    }
    if (!s.empty() || (write && !hasTarget)) return false;
    a.anyEvents=events=="current";
    if (a.anyEvents || events=="none") return true;
    try {
        for (;;) {
            const auto comma=events.find(',');
            uintptr_t n=0;
            if (!id(events.substr(0,comma),n)) return false;
            a.ids.push_back(n);
            if (comma==V::npos) break;
            events.remove_prefix(comma+1);
        }
        std::sort(a.ids.begin(),a.ids.end());
        return std::adjacent_find(a.ids.begin(),a.ids.end())==a.ids.end();
    } catch (...) { return false; }
}
static bool match(const Args& a,uintptr_t part,const mr::Rows& rows,unsigned count,Selection& x) {
    x.part=0; x.ids.clear();
    if (!part || (a.part && a.part!=part) || count>rows.size()) return false;
    try {
        for (unsigned i=0;i<count;++i) {
            const auto& row=rows[i];
            if (!row.selected || row.kind!=mr::mt::Note) continue;
            if (!row.id) return false;
            x.ids.push_back(row.id);
        }
        std::sort(x.ids.begin(),x.ids.end());
        if (std::adjacent_find(x.ids.begin(),x.ids.end())!=x.ids.end() || (!a.anyEvents && a.ids!=x.ids)) return false;
        x.part=part; return true;
    } catch (...) { return false; }
}
static bool sameSelection(const Selection& x,const Selection& y) {
    return x.part && x.part==y.part && x.ids==y.ids && x.extra==y.extra;
}
static void emitFailure(FILE* f,const char* why,bool submitted=false) {
    fprintf(f,"\"ok\":false,\"submitted\":%s,\"result_unknown\":%s,\"outcome\":\"%s\",\"error\":",
        jb(submitted),jb(submitted),submitted?"unknown":"not_submitted");
    js(f,why?why:"strum_unavailable"); fputc('}',f);
}
// Both legacy strengths and exactly the requested additional values.
static void emitSettings(FILE* f,const Args& a,const Selection& x,const Session& before,
                         const Session& after,bool submitted,bool targetVerified) {
    char nums[2][8][48]={};
    const auto count=a.extended?8u:2u;
    bool changed=false,hit=targetVerified;
    for(unsigned index=0;index<count;++index){
        const auto target=targetAt(a,index);
        if(!target.present)continue;
        const auto old=controlAt(before,index),now=controlAt(after,index);
        if(!old.value || old.value!=now.value || old.tag!=now.tag)
            return emitFailure(f,"strum_receipt_conflict",submitted);
        changed=changed || old.plain!=now.plain;
        if(!target.set && old.plain!=now.plain)hit=false;
        for(unsigned side=0;side<2;++side){
            const double number=side?now.plain:old.plain;
            if(!(number>=-100 && number<=100))return emitFailure(f,"strum_value_unavailable",submitted);
            auto dest=nums[side][index];
            if(index>=5){
                if(number!=0.0 && number!=1.0)return emitFailure(f,"strum_flag_unavailable",submitted);
                snprintf(dest,48,"%s",jb(number==1.0));
                continue;
            }
            auto result=std::to_chars(dest,dest+47,number);
            if(result.ec!=std::errc{})return emitFailure(f,"strum_value_unavailable",submitted);
            *result.ptr=0;
        }
    }
    if(a.spreadRead){
        if(!before.maximum.field || before.maximum.field!=after.maximum.field)
            return emitFailure(f,"strum_receipt_conflict",submitted);
        const bool moved=before.maximum.current!=after.maximum.current;
        changed=changed || moved;
        if(a.spreadWrite ? after.maximum.current!=a.spreadChoice : moved)hit=false;
    }
    if (!x.part || !a.root || (a.part && a.part!=x.part) || (!a.anyEvents && a.ids!=x.ids) ||
        (!a.write && submitted) || (changed && !submitted))
        return emitFailure(f,"strum_receipt_conflict",submitted || changed);
    fprintf(f,"\"ok\":%s,\"operation\":\"%s\",\"project_root\":\"%llx\",\"part_id\":\"%llx\","
        "\"selected_count\":%zu,\"selected_note_ids\":[",jb(hit),a.write?"edit_strum_strength":"inspect_strum_strength",
        static_cast<unsigned long long>(a.root),static_cast<unsigned long long>(x.part),x.ids.size());
    bool comma=false;
    for (auto v:x.ids) { fprintf(f,"%s\"%llx\"",comma?",":"",static_cast<unsigned long long>(v)); comma=true; }
    if(!x.extra.empty()){
        fputs("],\"other_selected_parts\":[",f);
        bool sep=false;
        for(const auto& p:x.extra){
            fprintf(f,"%s{\"part_id\":\"%llx\",\"selected_note_ids\":[",sep?",":"",static_cast<unsigned long long>(p.first));
            sep=true;
            bool next=false;
            for(const auto id:p.second){
                fprintf(f,"%s\"%llx\"",next?",":"",static_cast<unsigned long long>(id));next=true;
            }
            fputs("]}",f);
        }
    }
    fprintf(f,"],\"selection_verified\":true,\"settings_source\":\"native_strum_model\",\"submitted\":%s,"
        "\"changed\":%s",jb(submitted),jb(changed));
    for(unsigned side=0;side<2;++side){
        fprintf(f,",\"%s\":{\"start_strength_pct\":%s,\"end_strength_pct\":%s",side?"after":"before",
                nums[side][0],nums[side][1]);
        if(a.extended)for(unsigned i=0;i<6;++i)if(a.extra[i].present)
            fprintf(f,",\"%s\":%s",contour[i].json,nums[side][i+2]);
        if(a.spreadRead)fprintf(f,",\"max_spread\":%d",
            static_cast<int>((side?after:before).maximum.current));
        fputc('}',f);
    }
    if(after.startEnabled>=0)fprintf(f,",\"start_enabled\":%s",jb(after.startEnabled!=0));
    if(after.endEnabled>=0)fprintf(f,",\"end_enabled\":%s",jb(after.endEnabled!=0));
    if (a.write) fprintf(f,",\"target_verified\":%s",jb(hit));
    if (!hit) fputs(",\"result_unknown\":true,\"error\":\"strum_target_unconfirmed\"",f);
    fputc('}',f);
}
// Parameter interface for the witnessed FloatDefValue members of MidiStrumController.
// Same generic notification methods as the .174 binding family. Always match their own RTTI.
constexpr calls::CallTarget valueEntry(unsigned slot, const char* name) {
    for(auto row:host16::mixer_write_profile::kTargets) {
        if(row.thisOffset==16 && row.vtableRva==0x4550710 && row.slot==slot) {
            row.id=name;row.rttiClass=level.name;row.vtableRva=level.controller;
            row.body15Rva=0;row.match15="native_174_strum";
            return row;
        }
    }
    return {};
}
constexpr calls::CallTarget targets[]={
    valueEntry(15,"strum.strength.edit"),valueEntry(29,"strum.strength.set")
};
static_assert(targets[0].targetRva==0x3a91f80 && targets[1].targetRva==0x3a92100 &&
              targets[0].callable && targets[1].callable,"check shared setter");
constexpr GateTable family{targets,2,nullptr,0};
static bool validValue(uintptr_t owner,uintptr_t ptr,uint32_t tag,float& plain,uint32_t& depth) {
    M m;
    uint32_t actual=0;
    float low=0,high=0;
    return ptr && pair(ptr,level) && pair(owner,strum) &&
        rdv(ptr+0x24,actual) && actual==tag && m.same(ptr+0x28,owner) && rdv(ptr+0x38,depth) &&
        rdv(ptr+0x54,low) && low==-100.0f && rdv(ptr+0x58,high) && high==100.0f &&
        rdv(ptr+0x50,plain) && plain>=low && plain<=high && m.same(ptr+0x28,owner) &&
        matchSlot(level.controller,28,0x3aac590);
}
// The observed "keepEnd" on this controller is Binding::Value itself, with
// tag 8. Share the existing .174 Value profile. Do not use FloatDefValue's
// percent scale, resolve an anonymous switch, or call an internal operation.
namespace bv=host16::mixer_write_profile;
constexpr auto toggleClass=bv::kValueClasses[bv::kClassValue];
constexpr Class toggle{toggleClass.rtti,toggleClass.vt0,toggleClass.vt16,0,0};
constexpr GateTable toggleTable{bv::kTargets,bv::kTargetCount,nullptr,0};
// Tag zero is a valid, named Value. Only the pointer expresses absence.
static bool flagTag(uint32_t tag){return tag==8 || tag==0 || tag==4;}
static bool validControl(uintptr_t owner,uintptr_t ptr,uint32_t tag,float& plain,uint32_t& depth) {
    if(!flagTag(tag))return validValue(owner,ptr,tag,plain,depth);
    M m;
    uint32_t actual=0,flags=0;
    if(!ptr || !pair(owner,strum) || !pair(ptr,toggle) ||
       !m.same(ptr+bv::facts::kOwner,owner) || !rdv(ptr+bv::facts::kTag,actual) || actual!=tag ||
       !rdv(ptr+bv::facts::kEditDepth,depth) || !rdv(ptr+bv::facts::kFlags,flags) ||
       !fgate(toggleTable,ptr,"mw.Value@0.slot28",false) ||
       !matchSlot(toggle.controller,15,targets[0].targetRva) ||
       !matchSlot(toggle.controller,29,targets[1].targetRva) ||
       !m.same(ptr+bv::facts::kOwner,owner))return false;
    plain=(flags & (1u<<bv::facts::kBoolBit))?1.0f:0.0f;
    return true;
}
static bool toggleProtocol(uintptr_t ptr) {
    // Verify the same internal rows as the established Boolean gesture.
    for(const auto& row:bv::kTargets)
        if(row.vtableRva==toggle.primary && !fgate(toggleTable,ptr,row.id,false))return false;
    return fgate(toggleTable,ptr+bv::facts::kIface,"mw.Value@16.slot28",false);
}
static bool gestureProtocol() {
    return matchSlot(level.primary,34,0x1660830) && matchSlot(level.primary,44,0x29f4480) &&
           matchSlot(level.primary,45,0x3a90ca0) && matchSlot(level.primary,46,0x3a91180) &&
           matchSlot(level.primary,71,0x3aacdc0) && matchSlot(level.primary,72,0x3aac160);
}
static bool sameOwner(const Session& s) {
    M m;
    return current(s) && role(s.b.unit,0x4419ff8,key.name,392) &&
           m.same(s.b.unit+mr::piano::unitOwner,s.b.controller) &&
           m.same(s.b.controller+host16_lifecycle::currentAt,s.b.unit);
}
static bool attached(const Session& s) {
    uintptr_t inspector=0;M m;
    return sameOwner(s) && m.same(s.b.unit+632,s.inspector) && linkedPanel(m,s.inspector,midi,inspector) &&
        pair(s.panel,strum);
}
// Only the named .174 StringListValue returned by the same MidiStrumController.
namespace spreadList {
namespace sf=host16_stack_filters;
namespace facts=host16::mixer_write_profile::facts;
constexpr auto& setter=sf::kTargets[sf::Target];
static_assert(setter.vtableRva==sf::kListVt && setter.thisOffset==0 &&
              setter.slot==27 && setter.callable,".174 StringListValue");
constexpr GateTable familyList{&setter,1,nullptr,0};
static bool knownGetter() {
    for(const auto& row:sf::kGetters)
        if(row.vt==sf::kListVt && row.slot==28)return matchSlot(row.vt,row.slot,row.rva);
    return false;
}
static bool sample(const Session& s,uint32_t& depth,int32_t& value) {
    M m;
    uint32_t tag=0;
    const auto p=s.maximum.field;
    return p && pair(s.panel,strum) && role(p,sf::kListVt,setter.rttiClass,0) && knownGetter() &&
           m.same(p+facts::kOwner,s.panel) && rdv(p+facts::kTag,tag) && tag==kMaxSpreadTag &&
           rdv(p+facts::kEditDepth,depth) && rdv(p+sf::kNumber,value) &&
           m.same(p+facts::kOwner,s.panel) && role(p,sf::kListVt,setter.rttiClass,0);
}
static bool exact(const Session& s,uint32_t expectedDepth) {
    if(!s.maximum.field)return true;
    int32_t now=0;
    uint32_t depth=0;
    return sample(s,depth,now) && now==s.maximum.current && depth==expectedDepth;
}
// The established stack-filter editRows checks on this exact class, spelled
// out here because the layer-specific implementation is included later.
static uintptr_t editTarget(const Session& s,bool requireReporting=true) {
    M m;
    uintptr_t face=0;
    uint32_t flags=0;
    const auto p=s.maximum.field;
    if(!m.word(p+facts::kIface,face) || !m.table(face) || face<=state.base ||
       !role(p,face-state.base,setter.rttiClass,facts::kIface) ||
       (requireReporting && (!matchSlot(face-state.base,29,targets[1].targetRva) ||
                             !rdv(p+facts::kFlags,flags) || (flags & 0x200000u))))return 0;
    uintptr_t edit=0;
    unsigned seen=0;
    for(const auto& row:bv::kTargets) {
        const auto slot=row.slot;
        if(row.vtableRva==toggleClass.vt0) {
            if(slot!=1 && slot!=2 && slot!=10 && slot!=44 && slot!=45 &&
               slot!=46 && slot!=47 && slot!=57 && slot!=59 && slot!=60)continue;
            if(!matchSlot(sf::kListVt,slot,row.targetRva))return 0;
            ++seen;
        }else if(row.vtableRva==toggleClass.vt16 && slot==15 && row.callable) {
            if(!matchSlot(face-state.base,slot,row.targetRva))return 0;
            edit=state.base+row.targetRva;
        }else continue;
        if(!cg::check(state.report.image,state.base,0,&row,row.role==calls::Role::Call,
                      Reader{},state.base+row.vtableRva).ok)return 0;
    }
    return seen==10?edit:0;
}
static uintptr_t integerTarget(const Session& s) {
    return ftarget(familyList,s.maximum.field,setter.id);
}
}

// Observe only requested section switches. The strength flag is a separate
// read-only witness, never a setter or a substitute for a missing switch.
static bool sectionMatches(const Session& s,unsigned side) {
    const auto& x=s.extra[4+side];
    if(!x.value)return true;
    uint32_t bits=0;
    const auto strength=controlAt(s,side);
    const auto enabled=side?s.endEnabled:s.startEnabled;
    return x.tag==(side?4u:0u) && enabled>=0 && x.plain==static_cast<float>(enabled) &&
           rdv(strength.value+bv::facts::kFlags,bits) && static_cast<int>((bits>>9)&1u)==enabled;
}
static const char* resolve(const Args& a,Session& s) {
    M m;
    uintptr_t ref=0,ins=0,panel=0;
    if(!sameOwner(s) || !m.word(s.b.unit+632,ref) || !linkedPanel(m,ref,midi,ins))
        return "open_the_key_editor_inspector_for_this_part";
    if(auto why=child(s,ins,midi,"strumController",panel))return why;
    if(!m.same(s.b.unit+632,ref) || panel<=16 || !pair(panel-16,strum))return "native_strum_panel_unavailable";
    s.inspector=ref;
    s.panel=panel-16;
    if(auto why=child(s,s.panel,strum,"startStrength",s.start))return why;
    if(auto why=child(s,s.panel,strum,"endStrength",s.end))return why;
    if(a.spreadRead){
        if(auto why=child(s,s.panel,strum,"maxSpread",s.maximum.field))return why;
        if(!s.maximum.field)return "strum_spread_unavailable";
    }
    if(a.extended){
        for(unsigned i=0;i<6;++i)if(a.extra[i].present){
            auto& bound=s.extra[i];
            if(auto why=child(s,s.panel,strum,contour[i].key,bound.value))return why;
            bound.tag=contour[i].tag;
        }
        // Sample after every named lookup. Each key must have its own object on this controller.
        for(unsigned i=0;i<6;++i)if(a.extra[i].present){
            auto& bound=s.extra[i];
            if(!validControl(s.panel,bound.value,bound.tag,bound.plain,bound.depth))
                return "strum_contour_binding_changed";
            for(unsigned j=0;j<i+2;++j)if(controlAt(s,j).value==bound.value)
                return "strum_contour_identity_conflict";
        }
    }
    if(a.spreadRead && !spreadList::sample(s,s.maximum.depth,s.maximum.current))
        return "strum_spread_binding_changed";
    if(!m.same(s.b.unit+632,ref) || s.start==s.end ||
       !validValue(s.panel,s.start,1,s.a,s.da) || !validValue(s.panel,s.end,5,s.bv,s.db))
        return "strum_strength_binding_changed";
    // .174, editor Strum only. The two named strengths were bound above.
    // Reading availability must never affect the existing gesture or verdict.
    // This is neither the keepEnd value bit nor an instruction to enable a section.
    uint32_t flags=0;
    if(rdv(s.start+bv::facts::kFlags,flags))s.startEnabled=(flags & (1u<<9))?1:0;
    if(rdv(s.end+bv::facts::kFlags,flags))s.endEnabled=(flags & (1u<<9))?1:0;
    // A missing named Value has already failed validControl above.
    if(a.extra[4].present && !sectionMatches(s,0))return "strum_start_switch_state_changed";
    if(a.extra[5].present && !sectionMatches(s,1))return "strum_end_switch_state_changed";
    return nullptr;
}
struct NativeState {
    Session editor;
    Selection selected;
};
// The public "current" target follows the actual editor. The bound Part is
// the primary reference, but other loaded contexts can also contain selected
// notes. Do not reject the mere presence of unrelated, unselected Parts.
static const char* additionalSelection(const Args& a,const Session& s,uintptr_t primaryData,Selection& x){
    x.extra.clear();
    if(s.b.contexts==1)return nullptr;
    using namespace mr;
    static piano::Owned contexts;
    piano::Memory mem;
    if(s.b.contexts<1 || !contexts.read(mem,s.b.unit+piano::unitContexts) || contexts.count!=s.b.contexts ||
       s.b.index<0 || s.b.index>=contexts.count || contexts.items[s.b.index].object!=s.b.ctx)
        return "strum_editor_context_changed";
    try {
        std::vector<uintptr_t> parts;
        for(int i=0;i<contexts.count;++i){
            const auto c=contexts.items[i].object;
            uintptr_t pe=0;
            if(!mem.is(c,piano::context) || !mem.word(c+piano::held,pe) || !pe || pe>UINTPTR_MAX-32)
                return "strum_editor_context_unavailable";
            if(pe!=s.b.primary)parts.push_back(pe);
        }
        std::sort(parts.begin(),parts.end());
        parts.erase(std::unique(parts.begin(),parts.end()),parts.end());
        unsigned seen=0;
        std::vector<unsigned> sources;
        for(unsigned k=0;k<dir.partCount;++k){
            const auto& dp=dir.parts[k];
            if(!std::binary_search(parts.begin(),parts.end(),dp.pe))continue;
            ++seen;
            if(!dp.data)return "strum_other_part_unavailable";
            if(dp.data!=primaryData)sources.push_back(k);
        }
        if(seen!=parts.size())return "strum_editor_part_list_changed";
        std::sort(sources.begin(),sources.end(),[](unsigned i,unsigned j) {
            const auto& u=dir.parts[i]; const auto& v=dir.parts[j];
            return u.data==v.data ? u.pe<v.pe : u.data<v.data;
        });
        uintptr_t lastData=0;
        for(auto k:sources){
            const auto& dp=dir.parts[k];
            if(dp.data==lastData)continue;
            lastData=dp.data; // shared aliases represent one note set, use its lowest Part ID
            static PartRead r;
            rc::resetInPlace(r);r.id=dp.pe+32;
            const auto savedRows=rowCount;
            ReadScope scope{};scope.editor=true;
            readEvents(r,dp,k,scope);
            rowCount=savedRows;
            if(r.error || identityMismatch || r.firstRow!=savedRows ||
                r.firstRow>midiRows().size() || r.count>midiRows().size()-r.firstRow)
                return "strum_other_part_selection_unavailable";
            std::vector<uintptr_t> ids;
            for(unsigned i=0;i<r.count;++i){
                const auto& row=midiRows()[r.firstRow+i];
                if(row.kind==mt::Note && row.selected)ids.push_back(row.id);
            }
            if(ids.empty())continue;
            if(a.write && (a.part || !a.anyEvents))return "also_selected_in_another_part";
            std::sort(ids.begin(),ids.end());
            x.extra.emplace_back(dp.pe+32,std::move(ids));
        }
        std::sort(x.extra.begin(),x.extra.end());
    }catch(...){return "strum_selection_unavailable";}
    return attached(s)?nullptr:"strum_editor_changed";
}
static const char* observe(const Args& a,NativeState& st) {
    static Registry reg;
    static PartFrame frame;
    static mr::Rows rows;
    auto& s=st.editor;
    s=Session{};
    s.epoch=ws.scopeEpoch;s.root=a.root;
    if(!guardedRegistry(reg) || reg.activeRoot!=s.root)return "active_project_changed";

    uintptr_t part=a.part;
    {
        mr::readDirectory(mr::dir,reg);
        if(!mr::dir.ok)return "no_current_part_directory";
        if(auto why=mr::piano::capture(mr::dir,s.b))return why;
        if(!s.b.primary || s.b.primary>UINTPTR_MAX-32)return "current_part_unavailable";
        if(!part)part=s.b.primary+32;
    }
    if(!s.b.primary || s.b.primary+32!=part || !sameOwner(s))return "strum_target_is_not_current_editor_part";
    if(auto why=resolve(a,s))return why;
    // Named access can pump. Sample the actual note selection only after the last lookup.
    if(!guardedRegistry(reg) || reg.activeRoot!=s.root || !guardedPart(frame,rows,part,reg,false,false) ||
       frame.partId!=part || frame.partEvent!=s.b.primary || !attached(s))
        return "strum_part_unavailable";
    if(!match(a,part,rows,frame.count,st.selected))return "strum_note_selection_changed";
    return additionalSelection(a,s,frame.data,st.selected);
}
static bool same(const NativeState& x,const NativeState& y) {
    const auto& a=x.editor;const auto& b=y.editor;
    for(unsigned i=0;i<6;++i)
        if(a.extra[i].value!=b.extra[i].value || a.extra[i].tag!=b.extra[i].tag)return false;
    return a.maximum.field==b.maximum.field && a.b.same(b.b) && a.epoch==b.epoch && a.root==b.root && a.inspector==b.inspector &&
           a.panel==b.panel && a.start==b.start && a.end==b.end && sameSelection(x.selected,y.selected);
}
static float normalized(double pct){return static_cast<float>((pct+100.0)/200.0);}
static bool atTarget(double pct,float actual) {
    const auto n=normalized(pct);
    const float plain=n*200.0f-100.0f;
    return actual==plain || actual==static_cast<float>(pct) ||
        actual==static_cast<float>(static_cast<double>(n)*200.0-100.0);
}
static bool reached(double wanted,const Control& observed) {
    return flagTag(observed.tag) ? wanted==observed.plain : atTarget(wanted,observed.plain);
}
static bool busyControls(const Session& s) {
    return s.maximum.depth || s.da || s.db || s.extra[0].depth || s.extra[1].depth || s.extra[2].depth || s.extra[3].depth || s.extra[4].depth || s.extra[5].depth;
}
static const char* update(const Args& a,const NativeState& prev,NativeState& result,
                          unsigned index,double wanted,bool& submitted) {
    const auto& s=prev.editor;
    const auto focus=controlAt(s,index);
    const uintptr_t v=focus.value;
    if(!v || busyControls(s))return "the_strum_control_is_being_edited";
    const bool asToggle=flagTag(focus.tag);
    if(asToggle ? !toggleProtocol(v) : !gestureProtocol())
        return asToggle?(focus.tag==8?"native_keep_end_gesture_unavailable":"native_strum_section_gesture_unavailable")
                       :"native_strength_gesture_unavailable";
    const auto iface=v+16;
    const auto& gate=asToggle?toggleTable:family;
    const auto editId=asToggle?"mw.Value@16.slot15":targets[0].id;
    const auto setId=asToggle?"mw.Value@16.slot29":targets[1].id;
    const auto edit=ftarget(gate,iface,editId);
    const auto set=ftarget(gate,iface,setId);
    if(!edit || !set)return "strum_strength_protocol_changed";
    using Edit=void(*)(void*,bool);
    using Set=void(*)(void*,float,bool);
    auto gesture=[&](bool down){
        suspendNativeRegionCache();wcall();
        reinterpret_cast<Edit>(callAddress(edit))(reinterpret_cast<void*>(iface),down);
    };
    // Only the original panel, value, tag and edit at depth one can
    // close this gesture. A lost editor prevents Set, not a matching End.
    auto held=[&](){
        float value=0;uint32_t depth=0;
        return validControl(s.panel,v,focus.tag,value,depth) && depth==1 && ftarget(gate,iface,editId)==edit;
    };
    auto exact=[&](bool active) {
        if(!attached(s) || !spreadList::exact(s,0))return false;
        for(unsigned j=0;j<(a.extended?8u:2u);++j){
            const auto ref=controlAt(s,j);
            if(!ref.value)continue;
            float value=0;uint32_t depth=0;
            if(!validControl(s.panel,ref.value,ref.tag,value,depth) || value!=ref.plain ||
               depth!=unsigned(active&&index==j))return false;
        }
        return sectionMatches(s,0) && sectionMatches(s,1);
    };
    if(!exact(false))return "strum_editor_changed_before_edit";
    submitted=true;
    gesture(true);
    if(!held())return "strum_begin_unconfirmed";
    if(!attached(s)){
        if(held())gesture(false);
        return "strum_editor_changed_after_begin";
    }
    const auto why=observe(a,result);
    bool different=false;
    if(!why)for(unsigned j=0;j<(a.extended?8u:2u);++j)
        if(controlAt(s,j).plain!=controlAt(result.editor,j).plain)different=true;
    if(why || !same(prev,result) || different ||
        ftarget(gate,iface,setId)!=set || (asToggle && !toggleProtocol(v)) || !exact(true) || !held()){
        if(held())gesture(false);
        return why?why:"strum_target_changed_during_begin";
    }
    suspendNativeRegionCache();wcall();
    reinterpret_cast<Set>(callAddress(set))(reinterpret_cast<void*>(iface),asToggle?static_cast<float>(wanted):normalized(wanted),true);
    if(!held())return "strum_could_not_confirm_original_control";
    gesture(false);
    if(auto err=observe(a,result))return err;
    if(!same(prev,result) || busyControls(result.editor))return "strum_edit_context_changed";
    return nullptr;
}
namespace spreadList {
static bool sameOtherControls(const Session& a,const Session& b) {
    constexpr unsigned count=sizeof(contour)/sizeof(contour[0])+2;
    for(unsigned i=0;i<count;++i){
        const auto old=controlAt(a,i),now=controlAt(b,i);
        if(old.plain!=now.plain || old.depth!=now.depth)return false;
    }
    return true;
}
static const char* updateMaximum(const Args& a,const NativeState& before,NativeState& result,
                                 bool& submitted) {
    const auto& s=before.editor;
    const auto p=s.maximum.field;
    if(!p || busyControls(s) || !attached(s) || !exact(s,0))return "strum_spread_changed_before_edit";
    const auto edit=editTarget(s),set=integerTarget(s);
    if(!edit || !set)return "strum_spread_protocol_changed";
    const auto iface=p+facts::kIface;
    auto tell=[&](bool on) {
        suspendNativeRegionCache();wcall();
        reinterpret_cast<void(*)(void*,bool)>(callAddress(edit))(reinterpret_cast<void*>(iface),on);
    };
    // Only the still-identical object, panel owner, tag, depth and edit route
    // can close our begin. A focus change denies a setter but not this close.
    auto held=[&] {
        uint32_t depth=0;
        int32_t value=0;
        return sample(s,depth,value) && depth==1 && editTarget(s,false)==edit;
    };
    submitted=true;
    tell(true);
    if(!held())return "strum_spread_begin_unconfirmed";
    if(!attached(s)){
        if(held())tell(false);
        return "strum_spread_editor_changed";
    }
    const auto reason=observe(a,result);
    if(reason || !same(before,result) || !sameOtherControls(s,result.editor) ||
       result.editor.maximum.current!=s.maximum.current || result.editor.maximum.depth!=1 ||
       !attached(s) || !exact(s,1) || integerTarget(s)!=set || editTarget(s)!=edit || !held()){
        if(held())tell(false);
        return reason?reason:"strum_spread_changed_during_begin";
    }
    suspendNativeRegionCache();wcall();
    reinterpret_cast<sf::SetInt>(callAddress(set))(reinterpret_cast<void*>(p),a.spreadChoice);
    if(!held())return "strum_spread_could_not_confirm_original_control";
    tell(false);
    if(auto why=observe(a,result))return why;
    if(!same(before,result) || busyControls(result.editor))return "strum_spread_context_changed";
    return nullptr;
}
}

static void handle(FILE* f,const char* wire,bool write) {
    Args a;
    if(!parse(wire,write,a))return emitFailure(f,"invalid_strum_request");
    if(!needLevel(f,pc::kTransportRung))return;
    if(auto why=hostCallRefusal())return emitFailure(f,why);
    const char* error=nullptr;
    bool submitted=false;
    bool siblingChanged=false;
    NativeState states[sizeof(contour)/sizeof(contour[0])+4];
    auto& orig=states[0];
    unsigned last=0;
    auto body=[&] {
        if((error=observe(a,orig)))return;
        if(!a.write)return;
        if(a.spreadWrite && a.spreadChoice!=orig.editor.maximum.current &&
           (!spreadList::editTarget(orig.editor) || !spreadList::integerTarget(orig.editor))){
            error="strum_spread_protocol_changed";return;
        }
        // Picking a different maximum alone does not re-strum existing notes.
        // Never send a following gesture against an old or unconfirmed grid.
        if(a.spreadWrite && a.spreadChoice!=states[last].editor.maximum.current){
            error=spreadList::updateMaximum(a,states[last],states[last+1],submitted);
            if(error)return;
            ++last;
            if(!spreadList::sameOtherControls(states[last-1].editor,states[last].editor) ||
               a.spreadChoice!=states[last].editor.maximum.current){
                siblingChanged=true;
                return;
            }
        }
        const unsigned count=a.extended?8u:2u;
        // Use the current grid first, then explicit section toggles, then
        // the existing strengths and contours. Never issue an implicit Apply.
        constexpr unsigned order[]={6,7,0,1,2,3,4,5};
        static_assert(sizeof(order)/sizeof(order[0])==sizeof(contour)/sizeof(contour[0])+2);
        for(unsigned step=0;step<count;++step){
            const auto i=a.extended?order[step]:step;
            const auto target=targetAt(a,i);
            if(!target.set)continue;
            const auto& p=states[last].editor;
            if(reached(target.wanted,controlAt(p,i)))continue;
            error=update(a,states[last],states[last+1],i,target.wanted,submitted);
            if(error)return;
            ++last;
            const auto& b=states[last].editor;
            for(unsigned j=0;j<count;++j)if(j!=i && controlAt(p,j).plain!=controlAt(b,j).plain){
                siblingChanged=true;
                return;
            }
            if(a.spreadRead && p.maximum.current!=b.maximum.current){
                siblingChanged=true;return;
            }
            if(!reached(target.wanted,controlAt(b,i)))return;
        }
    };
    if(!H16_GUARD(body,"strum_percentages"))error="strum_access_fault";
    if(error)return emitFailure(f,error,submitted);
    const auto& after=states[last].editor;
    bool confirmed=!siblingChanged;
    for(unsigned i=0;i<(a.extended?8u:2u);++i){
        const auto target=targetAt(a,i);
        if(target.set && !reached(target.wanted,controlAt(after,i)))confirmed=false;
    }
    emitSettings(f,a,orig.selected,orig.editor,after,submitted,confirmed);
}

#include "host16_inspector_settings.inc"
}  // namespace strumBindings

static constexpr const char* kWiredOps[] = {"inspect_strum_strength", "inspect_transpose_settings", "edit_transpose_settings", "inspect_length_settings", "edit_length_settings", "inspect_scale_settings", "edit_scale_settings", "edit_strum_strength", "inspect_project_chords","edit_project_chords","edit_midi_lyrics","inspect_arranger_sections","edit_arranger_sections","edit_arranger_chain","inspect_project_prompts", "answer_project_prompt", "open_project", "inspect_project_windows", "inspect_native_project_path", "inspect_project_history_tops",
    "set_transport_position", "transport_stop", "transport_return_to_zero", "save_project_copy",
                                            "transport_play", "set_transport_playback", "inspect_transport_playback", "transport_phrase_begin",   // R18-F: + 4
                                            "save_native_project"};   // R18-F: W16 (set_transport_locators: NOT owned here, R18-B tracks lane)
static bool owns(const char* op, size_t n) {
    for (const char* name : kWiredOps) if (strlen(name) == n && !memcmp(name, op, n)) return true;
    if (ex::owns(op, n) || rip::owns(op, n)) return true;   // R18-E, R18-G
    return refusedRow(op, n) != nullptr;
}
static void dispatch(FILE* f, const char* op, size_t n) {
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    const char* wire = op[n] == ':' ? op + n + 1 : nullptr;
    if (is("inspect_project_windows")) return life16::read(f,wire);
    if (is("inspect_project_prompts")) return cls::inspect(f, wire);
    if (is("close_project") && cls::sw::closeEnabled()) return cls::close(f, op);   // off: the named refusal below, unchanged
    if (is("answer_project_prompt")) return cls::answer(f, op);
    if (is("inspect_project_chords")) return harmony::handle(f,wire,false);
    if (is("edit_project_chords")) return harmony::handle(f,wire,true);
    if (is("edit_midi_lyrics")) return lyrics426::handle(f,wire);
    if (is("inspect_arranger_sections")) return ranges420::handle(f,wire,false);
    if (is("edit_arranger_sections")) return ranges420::handle(f,wire,true);
    if (is("edit_arranger_chain")) return chain424::handle(f,wire);
    if (is("inspect_strum_strength")) return strumBindings::handle(f,wire,false);
    if (is("inspect_transpose_settings")) return strumBindings::transposeModel::handle(f,wire,false);
    if (is("edit_transpose_settings")) return strumBindings::transposeModel::handle(f,wire,true);
    if (is("inspect_length_settings")) return strumBindings::lengthModel::handle(f,wire,false);
    if (is("edit_length_settings")) return strumBindings::lengthModel::handle(f,wire,true);
    if (is("inspect_scale_settings")) return strumBindings::scaleModel::handle(f,wire,false);
    if (is("edit_scale_settings")) return strumBindings::scaleModel::handle(f,wire,true);
    if (is("edit_strum_strength")) return strumBindings::handle(f,wire,true);
    if (is("open_project")) return opn::open(f, op);
    if (is("inspect_native_project_path") || is("inspect_project_history_tops")) return doc16::read(f,wire,is("inspect_native_project_path"));
    if (is("set_transport_position")) return opTransportWrite(f, wire);
    if (is("transport_stop") || is("transport_return_to_zero") || is("transport_play")) {
        return opTransportCommand(f, is("transport_stop") ? Tc::Stop : is("transport_play") ? Tc::Play : Tc::ReturnToZero, wire);
    }
    if (is("set_transport_playback")) return opPlayback(f, wire);           // R18-F
    if (is("inspect_transport_playback")) return opInspectPlayback(f, wire);   // R18-F (read only)
    if (is("transport_phrase_begin")) return opPhraseBegin(f, wire);       // R18-F
    if (is("save_project_copy")) return opSaveCopy(f, op);
    if (is("save_native_project") && pc::saveInPlaceEnabled()) return opSaveInPlace(f, op);   // R18-F: W16 (flag true)
    if (ex::owns(op, n)) return ex::dispatch(f, op, n);   // R18-E
    if (rip::owns(op, n)) return rip::dispatch(f, op, n);   // R18-G
    if (const pp::Refused* r = refusedRow(op, n)) return opRefused(f, *r);
    fputs("\"ok\":false,\"error\":\"project_operation_not_routed\",\"executed\":false}", f);
}
}  // namespace pr
