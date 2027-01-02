#pragma once
// R16-W1 (2026-12-21): the FIRST write capability of the 16 bridge -- a write ladder above the read levels, default OFF,
// staged so a live window can enable it one rung at a time. Built and offline-tested; NOT host-verified. Included by
// host16_read_chain.inc inside namespace host16_read_chain, after the mixer group (it uses the chain's guarded reads,
// gates, registry, transport memory, the level-0 MIDI read and the time base replica).
//
// Operations (owned by the read chain through writeOwns / writeDispatch):
//   inspect_write_ladder                          ladder state, stages, wired / refused targets with live resolvers (no call)
//   inspect_write_call_targets                    report-only pass of every write target; approves ONLY the next rung (60 s)
//   set_write_level:<0-4>[:pid=<pid>:nonce=<16 hex>]   lower freely; raise one rung with pid + single-use nonce + approval + proof
//   inspect_undo_history                          W1: count, top / redo-top entry names, busy, modified; memory only
//   execute_16_command:category=<%>:name=<%>:expected_root=<hex>[:expected_history=<16 hex>]   W2: whitelisted commands
//   plan_16_midi_edit:part=<hex>:expected_root=<hex>:rows=<rows>        W1+: tokens + the plan; no call
//   apply_16_midi_edit:part=<hex>:expected_root=<hex>:expected_part=<16 hex>:expected_history=<16 hex>:rows=<rows>
//                                                 W3 (one Note row) / W4 (CC rows, batches): ONE host undo step
//   undo_16_midi_edit:receipt=<serial>:expected_root=<hex>   W3+: Edit>Undo of our own entry, readback == the prior state
//   inspect_midi_edit_observations                W1+ (R17-W2): the six memory-only observations of R16-S8 4.1; no call
//
// R17-W2 (2026-12-22): the edit objects come from the route R16-S8 resolved (broker slot 3 -> registry creators: a FRESH
// PProjectEdit and fresh detached events per call; MRoot@152 slot 16 -> the part's MEditContext), behind a DATA FLAG
// (kAcquisitionConfirmed, from tools/live_observations16.json) that refuses edit_object_acquisition_unconfirmed until the
// six observations were seen live. Every object obtained is released on every path (ledger in each reply). Undo steps:
// exactly as the Cubase 15 bridge (midi-part-mixed-edit.inc, edit_midi_part_events): one mode-0 aggregate, ONE Submit with
// a unique label, no group, no wait, no merge safeguard; ownership = a new top entry carrying our label; a receipt only
// for a verified owned entry; its undo only while that entry (same node, same label) is the top and the part is unchanged.
//
// Rules:
//   * HOST-NATIVE UNDO ONLY. A MIDI edit is the host's own edit operation (PProjectEdit, mode 0: the setters / Add /
//     Remove queue commands, Submit pushes ONE history entry with our label); its undo is the host's Edit>Undo command.
//     The bridge never writes host memory and never builds an undo of its own. The project's modified state is left to
//     the host (never set, never cleared) and reported before / after.
//   * Every host call: gated (call_gate::check on the live object: RTTI class + this offset + vtable + slot + pin +
//     body digest; High only), counted (state.hostCalls and the ladder's own counter), on the initialize thread with a
//     visible host window (hostCallRefusal), inside H16_GUARD (a fault latches the chain), at the call-site type 15 uses
//     (a plain call through the slot target, as host16_mixer_read.inc / the transport calls).
//   * Stale-write refusal: the part's content token and the history token of the caller's read must equal the current
//     ones (expected_part / expected_history); a receipt's undo requires our entry on top and the part unchanged since.
//   * Yield to the user: no write while the host is busy (menus, drag capture, move/size, modal), the project list is
//     unstable, a mouse button is down, a text caret is active, the history is busy or a group is open, or the transport
//     records -> host_busy (not a failure; retry later).
//   * Receipts are never faked: the host's own return values are reported raw and never trusted; the verdict is an
//     independent memory readback (level-0 MIDI read, transport memory, history memory).
//   * Targets below High are never called; the steps that need them refuse with the named reason and the live
//     observation that would resolve them (host16_write_profile.hpp kWriteRefused).
// Every large structure is static (frame gate: no frame > 16 KB).
namespace wr {
namespace wc = host16_write_core;
namespace wp = host16::write_profile;
namespace wf = host16::write_profile::facts;
#define HOST16_MAX_RUNG_TEXT "16"
static_assert(host16_rungs::kMaxRung == 16, "HOST16_MAX_RUNG_TEXT names the top rung");

// R17-I: S3 / S4 (W3 / W4: MIDI edits, their undo) are UNREACHABLE on the real host in this build. The flag is the
// build-time constant host16_write_confirm::kEditObjectAcquisitionConfirmed (false; host16/host16_write_confirm.hpp,
// included by host16_read_chain.inc); no request, approval or level can raise it. Every S3 / S4 entry checks it first.
// Only the offline harness (tests/test_call_gate.cpp) overrides it, to keep exercising the S3 / S4 code on fabricated objects.
static bool editsConfirmed() {
#ifdef HOST16_WRITE_TEST_EDIT_CONFIRM
    return HOST16_WRITE_TEST_EDIT_CONFIRM();
#else
    return host16_write_confirm::kEditObjectAcquisitionConfirmed;
#endif
}
constexpr unsigned kMaxHistoryNodes = 1000000;     // walk bound (cycle-checked); counts beyond it are reported as "at least"
constexpr unsigned kCommandBudget = 4;              // isEnabled + execute (+ undo's isEnabled + execute)
constexpr unsigned kEditBudgetPerRow = 8, kEditBudgetFixed = 8;   // R17-W2: + lookups, context, releases

// ── ladder state ──
struct EditOutcome { bool watched = false, busy = false, submitted = false, ok = false, own = false, readback = false, restored = false, unknown = false, take = false, untouched = false; unsigned created = 0; unsigned long long serial = 0; const char* why = nullptr; };
static EditOutcome editOutcome;   // of the MIDI edit that import_midi_file_headless runs (host16_part_import16.inc)
struct WriteState {
    unsigned level = 0;
    unsigned long long scopeEpoch = 0, approvalEpoch = 0, w1Drops = 0;
    uintptr_t approvalRoot = 0;
    uint32_t historyChainMask = 0; bool approval[wc::kMaxWriteLevel + 1] = {}; unsigned long long approvalMs = 0, approvalDrops = 0;
    bool stepHistory = false, stepCommand = false, stepEdit = false;
    bool stepBatch = false, stepRename = false;   // R18-B: a W4 edit undone exactly; a W9 rename undone exactly
    bool stepRung[wc::kMaxWriteLevel + 1] = {};    // R18-B: stepRung[k] = a write at Wk undone / restored exactly (W5, W10: recorded only; W11: the W12 proof)
    bool stepTransport = false; uintptr_t proofRoot = 0; unsigned long long proofRootChanges = 0;   // R19-I: the proofs' project
    uint32_t grants = 0;                           // R19-I: bit n = rung n granted; level = the highest granted rung
    unsigned long long raisedAtMs = 0, lastUseMs = 0, readDropsAtRaise = 0;
    const char* lastDrop = nullptr; unsigned long long drops = 0, raiseRefusals = 0, reports = 0;
    unsigned long long hostCalls = 0, commandsExecuted = 0, editsSubmitted = 0, undosExecuted = 0, refusals = 0, busy = 0;
    unsigned long long receiptSerial = 0;
};
static WriteState ws;
// R18-A>> automation writes (host16_automation_write.inc, included below): the ladder hooks
static void autoForget(); static bool autoProof(unsigned wanted);
static void autoWriteReport(FILE* f, bool* stageOk); static void autoLadderMembers(FILE* f);
// R18-A<<
namespace pr { static bool hasRoot(); static bool hasFileRoot(); static void onGrants(); static void forgetProofs(); static bool positionProof(); static bool saveCopyProof();
               static const char* raiseCheck(unsigned wanted, bool hasSandbox, const std::string& sandboxHex, bool newWav, bool saveCurrent, bool newCopy, bool documentParent199); static void report(FILE* f, bool* stageOk);
               static void ladderWired(FILE* f, unsigned s, bool& comma); static void ladder(FILE* f); }   // R18-D: host16/host16_project.inc
// R19-I (R18-E item 1): the proofs belong to this process and this project root. An idle drop, the lifetime cap or a
// requested lowering lowers the LEVEL (grants, approvals); the proofs stay until another project is active, or a latch / fault.
static void forget() { for (auto& a : ws.approval) a = false; }
static void forgetProofs() {
    ws.stepTransport = ws.stepHistory = ws.stepCommand = ws.stepEdit = ws.stepBatch = ws.stepRename = false;
    for (auto& r : ws.stepRung) r = false;
    autoForget(); pr::forgetProofs(); ws.proofRoot = 0;   // R18-D
}
static void proofsFor(uintptr_t root) { if (ws.proofRoot != root) { if (ws.proofRoot) { ++ws.proofRootChanges; forgetProofs(); } ws.proofRoot = root; } }
static void prove(bool& step, uintptr_t root) { proofsFor(root); step = true; }
// a rung is usable only when it was itself granted (never "a higher number is enough")
static bool granted(unsigned n) {
    return !n || (ws.level && ws.scopeEpoch == state.scopeEpoch && scopeRoot() && state.probeLevel == rc::kMaxProbeLevel &&
                  !state.processLatched && !state.hostFault && !state.latched && (ws.grants & host16_rungs::bit(n)) != 0);
}
static bool freshProject(uintptr_t root, unsigned long long epoch) {
    static Registry now;
    return root && guardedRegistry(now) && now.activeRoot == root && epoch == state.scopeEpoch;
}
static void setGrants(uint32_t g) {
    if ((ws.grants & host16_rungs::bit(1)) && !(g & host16_rungs::bit(1))) ++ws.w1Drops;
    ws.grants = g; ws.level = host16_rungs::highest(g); pr::onGrants(); }   // R18-D: the project rungs' sandbox follows W5
static void wdrop(const char* why) {
    if (passingOnly() && strcmp(why, "active_project_changed")) return;   // only that request is refused
    if (ws.level) { ++ws.drops; ws.lastDrop = why; }
    setGrants(0); ws.raisedAtMs = 0; forget();   // R18-D
    if (state.latchedForGood() || state.processLatched || state.hostFault) forgetProofs();
}
// Called first by every write operation (and the status member): the ladder stands only on a live read ladder.
static void wcheck() {
    // The command may arrive before the next tick, after A -> B or after a
    // switch back. Never infer project identity from a stable UI alone.
    if (state.probeLevel == rc::kMaxProbeLevel && state.report.passed && !state.latched && !state.hostFault && !state.processLatched) {
        static Registry now;
        if (!guardedRegistry(now) && now.identityMismatch) latch("4_registry", now.error);
    }
    if (ws.scopeEpoch != state.scopeEpoch) {
        if (ws.proofRoot) ++ws.proofRootChanges;
        wdrop("active_project_changed"); forgetProofs(); ws.scopeEpoch = state.scopeEpoch;
    }
    const unsigned long long now = nowMs();
    if (ws.level && (state.latched || state.processLatched || state.hostFault)) wdrop("read_chain_latched_or_faulted");
    if (ws.level && state.probeLevel < rc::kMaxProbeLevel) wdrop("read_level_below_3");
    if (ws.level && state.drops != ws.readDropsAtRaise) wdrop("read_ladder_dropped_since_raise");
    if (ws.level && now - ws.lastUseMs > kIdleMs) wdrop("write_idle_timeout");
    if (ws.level && ws.raisedAtMs && now - ws.raisedAtMs > kRaiseLifetimeMs) wdrop("write_level_lifetime_cap");
    bool any = false; for (bool a : ws.approval) any = any || a;
    if (any && (now - ws.approvalMs > kApprovalMs || ws.approvalDrops != state.drops)) { for (auto& a : ws.approval) a = false; expire("write_report_only_approval_expired"); }
}
static void wuse() { ws.lastUseMs = nowMs(); noteActivity(); }

// ── gates over the write profile (the same call_gate::check as every other 16 call) ──
#include "host16_midi_targets.inc"
static const calls::CallTarget* wentry(const char* id) {
    if (!id) return nullptr;
    if (!strcmp(id,"d.ne201.child3")) {
        static constexpr calls::CallTarget child3 = {"d.ne201.child3", calls::Role::Call, ".?AVMEditContext@Steinberg@@", 224, 0x446e450, 3, 0x2732380, "10:298773d767d0e49ec2b6ef30b068268ff970d89d13a249dcf5b921dfadaf618d", 0x2732380, 372, 0x6f800bd56d5adfc9ull, host16::Confidence::High, true, nullptr, 0x31952f0, "R20-D"};
        return &child3;
    }
    for (const auto& t : wp::kWriteTargets) if (!strcmp(t.id, id)) return &t;
    static constexpr calls::CallTarget neValueTargets[]={
        {"d.ne.setParam", calls::Role::Call, ".?AVMNoteChangeEvent@Steinberg@@", 152, 0x43db670, 3, 0x1fd8130, "06:c9ae38b4a8e66736fd38e3f6456a0377d368d9a919eafc3956ffff574e194c54", 0x1fd8130, 6, 0xc2c6b8a3b395c93bull, host16::Confidence::High, true, nullptr, 0x1bb9200, "R20-D"},
        {"d.ne.getParam", calls::Role::Call, ".?AVMNoteChangeEvent@Steinberg@@", 152, 0x43db670, 4, 0x164dd40, "04:2e339cdc5de837ec151dbde90057caeabba18ac3ea32e7c2cffc8f95df41a6ff", 0x164dd40, 4, 0x1d7d46f6ff9b8e0cull, host16::Confidence::High, true, nullptr, 0x1973b20, "R20-D"},
        {"d.ne.setStart", calls::Role::Call, ".?AVMNoteChangeEvent@Steinberg@@", 32, 0x43db4b8, 21, 0x2743060, "10:482595c60aaa0dd96b036a33b36b433d6ef64a7cc5a78f8adfb70b7755ac8005", 0x2743060, 471, 0x42f171812c6e228eull, host16::Confidence::High, true, nullptr, 0x31a8e30, "R20-D"},
        {"d.ne.typedRelease", calls::Role::Call, ".?AVMNoteChangeEvent@Steinberg@@", 64, 0x43db5c8, 2, 0x15ff774, "09:4458fbba88ff60609e8cccc4faed39564475217f255326839fb89c7c4a5b0aad", 0x3b89d20, 65, 0x7f46e2ffe1fec733ull, host16::Confidence::High, true, nullptr, 0x39c19c0, "shared_release_thunk"},
        {"d.ne.getValue", calls::Role::Call, ".?AVMNoteChangeEvent@Steinberg@@", 152, 0x43db670, 5, 0x2248820, "06:9cee761ec9d0917c87ba6468307a22448780d956c7725be7b31b775d03c53f43", 0x2248820, 6, 0xad56b0beb2e1eac0ull, host16::Confidence::High, true, nullptr, 0x1bbd660, "R20-D"},
        {"d.ne.setValue", calls::Role::Call, ".?AVMNoteChangeEvent@Steinberg@@", 152, 0x43db670, 6, 0x224d210, "10:9798a6adb229d4909999d54eabe0c2957639b195ea67301422682e26fa552e7f", 0x224d210, 406, 0xb6dc583ed51d61d9ull, host16::Confidence::High, true, nullptr, 0x1bb9210, "R20-D"},
    };
    for (const auto& t : neValueTargets) if (!strcmp(t.id,id)) return &t;
    for (const auto& t : kMidiTargets) if (!strcmp(t.id, id)) return &t;
    if (!strncmp(id, "w.curve.", 8)) for (const auto& t : host16::automation_write_profile::kAutoWriteTargets) if (!strcmp(t.id, id)) return &t;
    return nullptr;
}
static bool wgate(uintptr_t object, const char* id, bool forCall) {
    const auto* e = wentry(id);
    if (!e || !object || (!objectAddressOk(object))) {
        if (!gateLog.id) { gateLog.id = id; gateLog.why = !e ? "call_target_not_in_write_table" : "callee_object_not_in_committed_memory"; gateLog.object = object; }
        return false;
    }
    ++gateLog.checked;
    const auto g = cg::check(state.report.image, state.base, object, e, forCall, Reader{});
    if (!g.ok && !gateLog.id) { gateLog.id = id; gateLog.why = g.why; gateLog.object = object; if (g.seen.rttiOk) memcpy(gateLog.rtti, g.seen.rtti, sizeof(gateLog.rtti)); }
    return g.ok;
}
static uintptr_t wtarget(uintptr_t object, const char* id) {   // the gated target of a callable row (0 = refused)
    if (!wgate(object, id, true)) return 0;
    return state.base + wentry(id)->targetRva;
}
static const calls::BodyPin* wbodyPin(const char* id) { for (const auto& b : wp::kWriteBodies) if (!strcmp(b.id, id)) return &b; return nullptr; }
static cg::BodyResult wbody(const char* id) {
    cg::BodyResult r; const auto* b = wbodyPin(id);
    if (!b) { r.why = "body_pin_not_in_write_table"; return r; }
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
static bool wbodiesOf(unsigned stage) {
    for (size_t i = 0; i < sizeof(wp::kWriteBodies) / sizeof(wp::kWriteBodies[0]); ++i) {
        if (wp::kWriteBodyStage[i] != stage) continue;
        const auto r = wbody(wp::kWriteBodies[i].id);
        if (!r.ok) { if (!gateLog.id) { gateLog.id = wp::kWriteBodies[i].id; gateLog.why = r.why; } return false; }
    }
    return true;
}
static void wcall() { ++state.hostCalls; ++ws.hostCalls; }

// ── FString (memory; the same layout readTrackName validates) ──
struct Text { bool ok = false; const char* why = "not_read"; bool wide = false, truncated = false; wchar_t text[256] = {}; };
static bool readFString(uintptr_t s, Text& t) {
    rc::resetInPlace(t);
    namespace fx = calls::facts;
    uintptr_t svt = 0; uint32_t flags = 0, flags2 = 0; uintptr_t buffer = 0, buffer2 = 0;
    if (!rdv(s, svt) || svt != state.base + fx::kFStringVtRva) { t.why = "label_string_not_an_fstring"; return false; }
    if (!gateOk(s, "nameString.FString.text16(memory)", false)) { t.why = "label_string_gate_refused"; return false; }
    if (!rdv(s + fx::kFStringFlags, flags) || !rdv(s + fx::kFStringBuffer, buffer)) { t.why = "label_string_unreadable"; return false; }
    const unsigned length = flags & fx::kFStringLenMask; t.wide = (flags >> fx::kFStringWideBit & 1u) != 0;
    if (length && !buffer) { t.why = "label_buffer_null"; return false; }
    if (buffer && length) {
        const unsigned take = length > 255 ? 255 : length; t.truncated = length > 255;
        if (t.wide) { if (!rd(buffer, t.text, sizeof(wchar_t) * take)) { t.why = "label_buffer_unreadable"; return false; } t.text[take] = 0; }
        else {
            char tmp[256] = {};
            if (!rd(buffer, tmp, take)) { t.why = "label_buffer_unreadable"; return false; }
            const int w = MultiByteToWideChar(CP_ACP, 0, tmp, static_cast<int>(take), t.text, 255);
            if (w <= 0) { t.why = "narrow_label_not_convertible"; return false; }
            t.text[w < 256 ? w : 255] = 0;
        }
    }
    if (!rdv(s + fx::kFStringFlags, flags2) || !rdv(s + fx::kFStringBuffer, buffer2) || flags2 != flags || buffer2 != buffer) { t.why = "label_changed_while_read"; return false; }
    if (t.wide && !t.truncated && wcslen(t.text) != length) { t.why = "label_has_embedded_nul"; return false; }
    t.ok = true; t.why = nullptr; return true;
}

// ── S1: the undo history, memory only ──
struct Entry { uintptr_t node = 0, entry = 0; bool classOk = false; char cls[96] = {}; uint32_t stateValue = 0; Text label; };
struct History {
    bool ok = false, mismatch = false; const char* error = "not_read";
    uintptr_t root = 0, primary = 0, impl = 0, history = 0, savedTop = 0;
    int32_t busyCount = 0; uintptr_t group = 0; uint32_t flags = 0, lastTime = 0, projectFlags = 0;
    Entry top, redo; uintptr_t olderNode = 0;
    unsigned undoCount = 0, redoCount = 0; bool countsComplete = false;
    bool busy = false; int modified = -1; const char* modifiedSource = nullptr;
    int poolBit = -1; const char* poolWhy = nullptr;
    uint64_t token = 0;
};
// R23. The stack can be unchanged across a Save. Compare its save point only
// within the pending operation; keep a fresh explicit native Undo/Redo available.
// Ignore unrelated project flags. No extra calls and no public token change.
static bool saveBoundaryEqual(const History& a,const History& b) {
    return a.savedTop == b.savedTop && a.modified == b.modified && a.poolBit == b.poolBit &&
           !((a.projectFlags ^ b.projectFlags) & (1u << wf::kRootModifiedBit));
}
// R19-I (F1): the history entries this bridge put on the undo stack (verified ownership only), so Undo / Redo know whose
// step they move. Bounded; the oldest is forgotten (its undo then needs the label, as a user's step does).
struct Owned {
    uintptr_t root = 0, history = 0, node = 0, entry = 0;
    unsigned long long epoch = 0; uint64_t undoWitness = 0;
    wchar_t label[256] = {};
};
constexpr unsigned kMaxOwned = 64;
static Owned owned16[kMaxOwned]; static unsigned ownedNext = 0;
static bool fullLabel(const Entry& e) { return e.entry && e.node && e.classOk && e.label.ok && !e.label.truncated; }
static bool sameEntry(const Entry& a, const Entry& b) {
    return fullLabel(a) && fullLabel(b) && a.node == b.node && a.entry == b.entry && !wcscmp(a.label.text, b.label.text);
}
// The step an Undo or Redo moved. Its label can be unreadable or too long: 15 has no label condition (transport_ops.py:1038-1091).
static bool movedEntry(const Entry& a, const Entry& b) {
    return a.entry && a.node && a.node == b.node && a.entry == b.entry && a.label.ok == b.label.ok && a.label.truncated == b.label.truncated &&
           (!a.label.ok || !wcscmp(a.label.text, b.label.text));
}
static Owned* ownedEntry(const History& h, const Entry& e) {
    if (fullLabel(e)) for (auto& o : owned16)
        if (o.root == h.root && o.history == h.history && o.node == e.node &&
            o.entry == e.entry && !wcscmp(o.label, e.label.text)) return &o;
    return nullptr;
}
static void noteOwned(const History& h) {
    if (!h.ok || !h.root || !h.history || h.busy || !h.countsComplete || !fullLabel(h.top) ||
        h.root != scopeRoot() || ws.scopeEpoch != state.scopeEpoch) return;
    Owned* old = ownedEntry(h, h.top);
    Owned& o = old ? *old : owned16[ownedNext++ % kMaxOwned];
    o.root = h.root; o.history = h.history; o.node = h.top.node; o.entry = h.top.entry;
    o.epoch = state.scopeEpoch; o.undoWitness = 0; wcscpy_s(o.label, h.top.label.text);
}
// A Redo of an unnamed step needs a witnessed Undo of this exact step. An
// intervening observation invalidates that provenance, even if the user then
// puts the same entry back on the redo stack. No change to host history.
static void observeHistory(const History& h) {
    for (auto& o : owned16) if (o.undoWitness && (!h.ok || h.busy || !h.countsComplete || o.epoch != state.scopeEpoch ||
        o.root != h.root || o.history != h.history || o.undoWitness != h.token || o.node != h.redo.node || o.entry != h.redo.entry)) o.undoWitness = 0;
}
static bool exactMovement(const History& a, const History& b, bool undo) {
    if (!a.ok || !b.ok || !a.countsComplete || !b.countsComplete || a.busy || b.busy ||
        !a.history || a.history != b.history || a.impl != b.impl || a.root != b.root) return false;
    return undo ? b.top.node == a.olderNode && movedEntry(a.top, b.redo) && a.undoCount == b.undoCount + 1 && b.redoCount == a.redoCount + 1
                : a.top.node == b.olderNode && movedEntry(a.redo, b.top) && b.undoCount == a.undoCount + 1 && a.redoCount == b.redoCount + 1;
}
// The new top sits directly on the old one: that is one step. The count proves nothing more, and it stays the same when Cubase is at its
// limit of undo steps and drops the oldest (15 looks at the top entry only, midi-part-create-operation.inc:140; insert_history_policy.hpp:4).
static bool oneNewStep(const History& before, const History& after) {
    uintptr_t previous = 0;
    return before.ok && after.ok && !before.busy && !after.busy && before.countsComplete && after.countsComplete &&
           before.root && before.root == after.root && before.impl == after.impl && before.history && before.history == after.history &&
           !after.redoCount && !after.redo.entry && after.top.node &&
           after.top.node != before.top.node && after.top.entry && after.top.entry != before.top.entry && after.olderNode == before.top.node &&
           (!before.top.node || (rdv(before.top.node + wf::kNodeEntry, previous) && previous == before.top.entry));
}
// No time limit, as 15: a walk ends at kMaxHistoryNodes or its cycle check. These three names do nothing any more; they stay
// only until host16_mixer_write.inc (mixer lane) stops using them.
static bool walkBudgetHit = false;
static bool walkOver() { return false; }
static void walkBegin() {}
static uintptr_t nodeVt = 0; static bool nodeVtOk = false;   // per-request: one full gate of the node class, then exact vtable compares
static bool isNode(uintptr_t n) {
    uintptr_t vt = 0;
    if (!n || (n & 7) || !objectAddressOk(n) || !rdv(n, vt) || vt != state.base + wf::kNodeVtRva) return false;
    if (!nodeVtOk) { nodeVtOk = wgate(n, "w.node.entry(memory)", false); }
    return nodeVtOk;
}
static void readEntry(uintptr_t node, Entry& e) {
    rc::resetInPlace(e); e.node = node;
    if (!node || !rdv(node + wf::kNodeEntry, e.entry) || !e.entry) return;
    uintptr_t vt = 0;
    if (!objectAddressOk(e.entry) || !rdv(e.entry, vt)) { copyName(e.cls, sizeof(e.cls), "entry_unreadable"); return; }
    if (vtableAddressOk(vt)) { const auto v = rc::rttiOfVtable(state.report.image, vt, Reader{}); copyName(e.cls, sizeof(e.cls), v.ok ? v.name : "unreadable_class"); }
    else copyName(e.cls, sizeof(e.cls), "vtable_not_in_image_readonly_data");
    const char* why = nullptr;
    e.classOk = vt == state.base + wf::kEntryVtRva && rc::rttiIs(state.report.image, vt, wf::kEntryClass, 0, Reader{}, &why);
    if (!e.classOk) { e.label.why = "entry_class_not_GAction_label_layout_unproven"; return; }
    rdv(e.entry + wf::kEntryState, e.stateValue);
    readFString(e.entry + wf::kEntryLabel, e.label);
}
static unsigned walk(uintptr_t from, uint32_t link, bool& complete) {   // entries along older / newer links (Brent cycle check)
    complete = false; unsigned count = 0; uintptr_t at = from, mark = from; unsigned power = 1, lam = 0;
    while (at) {
        if (!isNode(at)) return count;
        uintptr_t entry = 0; if (!rdv(at + wf::kNodeEntry, entry)) return count;
        if (entry) ++count;
        if (count >= kMaxHistoryNodes) return count;
        uintptr_t next = 0; if (!rdv(at + link, next)) return count;
        at = next;
        if (at && at == mark) return count;   // cycle: incomplete
        if (++lam == power) { mark = at; power <<= 1; lam = 0; }
    }
    complete = true; return count;
}
static void readHistoryOnce(History& h, uintptr_t activeRoot, bool headsOnly = false) {
    rc::resetInPlace(h); nodeVtOk = false;
    h.root = activeRoot; h.primary = activeRoot - cg::kRootInPrimary;
    if (!activeRoot) { h.error = "no_current_project"; return; }
    if (!wgate(h.primary, "w.root.isModified(memory)", false)) { h.error = "root_primary_gate_refused"; h.mismatch = true; return; }
    if (!wbodiesOf(1)) { h.error = "history_body_pin_mismatch"; h.mismatch = true; return; }
    ObjectCheck oc;
    if (!rdv(h.primary + wf::kImplInRootPrimary, h.impl) || !checkObject(oc, "mroot_impl", h.impl, wf::kImplVtRva, wf::kImplClass, 0)) { h.error = "mroot_impl_identity_mismatch"; h.mismatch = true; return; }
    if (!rdv(h.impl + wf::kHistoryInImpl, h.history) || !h.history) { h.error = "history_pointer_unreadable"; return; }
    if (!wgate(h.history, "w.history.top(memory)", false) || !wgate(h.history, "w.history.redoTop(memory)", false) || !wgate(h.history, "w.history.busy(memory)", false)) {
        h.error = "history_gate_refused"; h.mismatch = true; return;
    }
    uintptr_t current = 0;
    if (!rdv(h.history + wf::kHistoryBusyCount, h.busyCount) || !rdv(h.history + wf::kHistoryGroup, h.group) || !rdv(h.history + wf::kHistoryFlags, h.flags) ||
        !rdv(h.history + wf::kHistoryLastTime, h.lastTime) || !rdv(h.history + wf::kHistoryCurrent, current) ||
        !rdv(h.impl + wf::kSavedTopInImpl, h.savedTop) || !rdv(h.primary + wf::kRootFlags, h.projectFlags)) { h.error = "history_fields_unreadable"; return; }
    h.busy = h.busyCount > 0 || h.group != 0;
    if (current && !isNode(current)) { h.error = "history_current_node_not_a_validated_GActionNode"; h.mismatch = !nodeVtOk && gateLog.id; return; }
    readEntry(current, h.top);
    uintptr_t newer = 0;
    if (current && (!rdv(current + wf::kNodeOlder, h.olderNode) || !rdv(current + wf::kNodeNewer, newer))) { h.error = "history_links_unreadable"; return; }
    if (newer && isNode(newer)) readEntry(newer, h.redo);
    if (headsOnly) {
        // Do not map an unreadable link to an empty stack. A sentinel is
        // legitimate on the undo side; there is no newer sentinel.
        uintptr_t u = 0, r = 0;
        if ((current && (!rdv(current + wf::kNodeEntry,u) || u != h.top.entry)) ||
            (newer && (!h.redo.entry || !rdv(newer + wf::kNodeEntry,r) || r != h.redo.entry))) {
            h.error = "history_head_unreadable"; return;
        }
        h.ok = true; h.error = nullptr;
        return;  // never a complete history or a write proof
    }
    bool c1 = false, c2 = false;
    h.undoCount = current ? walk(current, wf::kNodeOlder, c1) : 0; if (!current) c1 = true;
    h.redoCount = newer ? walk(newer, wf::kNodeNewer, c2) : 0; if (!newer) c2 = true;
    h.countsComplete = c1 && c2;
    // isModified (MRoot@0 slot 112, gated above) in memory, all three terms: bit 1 of [root primary + 0x138], or the history
    // top differs from the saved top, or the pool's modified bit (R17-W2: [Impl+0x110] = PPool, slot 25 =
    // ([[pool+0xc8]+0x10] >> 8) & 1, gated as a memory row). Unreadable third term -> null with the reason named.
    h.poolBit = -1;
    {
        uintptr_t pool = 0, st = 0; uint32_t word = 0;
        if (!rdv(h.impl + wf::kPoolInImpl, pool) || !pool) h.poolWhy = "pool_pointer_unreadable";
        else if (!wgate(pool, "w.pool.modified(memory)", false)) h.poolWhy = "pool_gate_refused";
        else if (!rdv(pool + wf::kPoolStateInPool, st) || !st || !rdv(st + wf::kPoolStateWord, word)) h.poolWhy = "pool_state_unreadable";
        else h.poolBit = static_cast<int>(word >> wf::kPoolModifiedBit & 1u);
    }
    if (h.projectFlags & (1u << wf::kRootModifiedBit)) { h.modified = 1; h.modifiedSource = "project_flag_bit1"; }
    else if (h.top.entry != h.savedTop) { h.modified = 1; h.modifiedSource = "history_top_differs_from_saved_top"; }
    else if (h.poolBit == 1) { h.modified = 1; h.modifiedSource = "pool_modified_bit"; }
    else if (h.poolBit == 0) { h.modified = 0; h.modifiedSource = "all_three_terms_false"; }
    else { h.modified = -1; h.modifiedSource = h.poolWhy; }
    wc::Fnv t; t.add(h.history); t.add(h.top.node); t.add(h.top.entry); t.add(h.undoCount); t.add(h.redoCount); t.add(h.redo.entry);
    t.add(h.root); t.add(h.impl); t.add(h.olderNode); t.add(h.redo.node); t.add(h.lastTime); t.add(h.countsComplete);
    t.add(h.top.label.ok); t.add(h.top.label.truncated); t.bytes(h.top.label.text, sizeof(h.top.label.text));
    t.add(h.redo.label.ok); t.add(h.redo.label.truncated); t.bytes(h.redo.label.text, sizeof(h.redo.label.text));
    h.token = t.h; h.ok = true; h.error = nullptr;
}
static History histA, histB;   // static: two reads compared (torn-read guard)
static bool readHistory(History& out, uintptr_t activeRoot) {
    readHistoryOnce(histA, activeRoot);
    if (!histA.ok) { out = histA; return false; }
    readHistoryOnce(histB, activeRoot);
    if (!histB.ok || histB.token != histA.token || histB.busy != histA.busy || !saveBoundaryEqual(histA,histB)) {
        out = histB; if (out.ok) { out.ok = false; out.error = "history_changed_during_read"; } return false;
    }
    out = histB; return true;
}
static bool guardedHistory(History& h, uintptr_t root) {
    bool ok = false;
    auto body = [&] { NativeRegionCacheScope regions; ok = readHistory(h, root); };
    if (!H16_GUARD(body, "host16_write_history_read")) { rc::resetInPlace(h); h.error = "read_chain_guarded_read_fault"; ok = false; }
    observeHistory(h);
    return ok;
}
static void emitEntry(FILE* f, const Entry& e) {
    if (!e.entry) { fputs("null", f); return; }
    fputs("{\"entry_class\":", f); js(f, e.cls[0] ? e.cls : nullptr);
    fprintf(f, ",\"class_is_GAction\":%s,\"state\":", jb(e.classOk)); if (e.classOk) fprintf(f, "%u", e.stateValue); else fputs("null", f);
    fputs(",\"label\":", f); if (e.label.ok) jw(f, e.label.text); else fputs("null", f);
    fprintf(f, ",\"label_read\":%s,\"label_truncated\":%s,\"label_why\":", jb(e.label.ok), jb(e.label.truncated)); js(f, e.label.ok ? nullptr : e.label.why);
    fputs("}", f);
}
static void emitHistory(FILE* f, const History& h) {
    if (!h.ok) { fputs("{\"ok\":false,\"error\":", f); js(f, h.error); fputs("}", f); return; }
    fprintf(f, "{\"ok\":true,\"undo_count\":%u,\"redo_count\":%u,\"counts_complete\":%s,\"top\":", h.undoCount, h.redoCount, jb(h.countsComplete));
    emitEntry(f, h.top); fputs(",\"redo_top\":", f); emitEntry(f, h.redo);
    fprintf(f, ",\"busy\":%s,\"busy_count\":%d,\"group_open\":%s,\"modified\":%s,\"modified_source\":", jb(h.busy), h.busyCount, jb(h.group != 0),
            h.modified < 0 ? "null" : h.modified ? "true" : "false");
    js(f, h.modifiedSource);
    fputs(",\"pool_modified_bit\":", f); if (h.poolBit < 0) fputs("null", f); else fprintf(f, "%d", h.poolBit);
    fprintf(f, ",\"last_add_time_host_clock\":%u", h.lastTime);
    fprintf(f, ",\"saved_top_is_top\":%s,\"history_token\":\"%016llx\"}", jb(h.top.entry == h.savedTop), static_cast<unsigned long long>(h.token));
}

// ── yields (user first) ──
// R17-W2: the physical button state is read through mouseButtonDown() so the offline harness can make it deterministic
// (HOST16_WRITE_TEST_BUTTONS: the test machine's real mouse made the harness flaky, and the yield had no test). The
// production build reads GetAsyncKeyState exactly as before.
static bool mouseButtonDown() {
#ifdef HOST16_WRITE_TEST_BUTTONS
    return HOST16_WRITE_TEST_BUTTONS();
#else
    return ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000) != 0;
#endif
}
// The three answers of 15 while a take is recorded. Refuse (historyBusy): only an open history group refuses, recording alone does
// not. Serve (groupedBlocks): the group the take holds is no reason either; the caller proves its result by content and claims
// no history entry. Free: not a history edit (transport, locators, plug-in parameters): 15 asks neither the history nor the recording
// (transport_native.inc:141-177, p0_transport_operations.inc:216-290, plugin_surface.inc:280-374); t and h may be missing or unreadable.
// Never: recording refuses; without a basis in 15, it goes with its last caller. Every caller names its class. A person who drags is waited for at pickup (host16_gesture.hpp), as 15; a pressed button or a text caret refuses nothing.
enum class Take { Refuse, Serve, Never, Free };
static const char* userBusy(const TransportMemory* t, const History* h, Take take = Take::Refuse) {
    if (const char* b = hostBusyReason()) return b;
    if (take == Take::Free) return nullptr;
    if (t) { if (!t->recording.read) return "recording_state_unreadable"; if (t->recording.value && take == Take::Never) return "transport_recording"; }
    if (h && h->busy && !(take == Take::Serve && t && t->recording.value)) return h->group ? "history_group_open" : "history_busy";
    return nullptr;
}

// The reply of 15 for a write made during a take (bridge-edit-ambient.hpp:304), for a family that keeps no unknown receipt.
static void takeReply(FILE* f, bool verified, bool unchanged) {
    const bool unknown = !verified && !unchanged;
    fprintf(f, ",\"recording_take\":true,\"undo_bracket\":\"unavailable_while_recording\",\"verified_by\":\"content_read_back\",\"receipt_kept\":false,\"cubase_did_not_apply_while_recording\":%s,"
               "\"take_effect_unknown\":%s,\"effect_unknown_no_receipt\":%s", jb(!verified && unchanged), jb(unknown), jb(unknown));
}
// A receipt's holder is the same native manager, node, entry and predecessor in the project it was made in. That the user looked at another
// project meanwhile is no reason: 15 asks only whether the project of the receipt is the active one.
template <class R> static bool receiptHistoryTop(const R& r, const History& h) {
    return h.ok && h.countsComplete && !h.busy && r.root == h.root && r.history && r.history == h.history &&
           r.entry && h.top.entry == r.entry && h.top.node == r.node && h.olderNode == r.previousNode &&
           fullLabel(h.top) && !wcscmp(r.label, h.top.label.text);
}
// ── replies ──
static void emitLevelMembers(FILE* f) {
    fprintf(f, "\"write_level\":%u,\"write_level_name\":", ws.level); js(f, wc::levelName(ws.level));
}
static void wbusy(FILE* f, const char* why);
static bool movedAway(const char* why) { return state.projectMoving && state.movedWhy && why && !strcmp(why, state.movedWhy); }
static void emitLatchCause(FILE* f) {
    if (!state.latched) return;
    fputs(",\"stopped_at\":", f); js(f, state.stoppedAt); fputs(",\"stop_reason\":", f); js(f, state.stopReason);
}
static void refuseWrite(FILE* f, const char* why, const char* resolver = nullptr) {
    if (movedAway(why)) return wbusy(f, why);
    ++ws.refusals;
    fputs("\"ok\":false,\"error\":", f); js(f, why); emitLatchCause(f);
    if (editOutcome.watched) editOutcome.why = why;
    if (resolver) { fputs(",\"live_observation_that_resolves_it\":", f); js(f, resolver); }
    fputs(",\"executed\":false,\"submitted\":false,\"host_calls_this_request\":0,", f); emitLevelMembers(f);
    fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}
static void wbusy(FILE* f, const char* why) {
    ++ws.busy; state.lastBusy = why; ++state.busyDeferrals; if (editOutcome.watched) { editOutcome.why = why; editOutcome.busy = true; }
    fputs("\"ok\":false,\"error\":\"host_busy\",\"busy_reason\":", f); js(f, why);
    fputs(",\"counted_as_failure\":false,\"retry\":\"later\",\"yielded_to_user\":true,\"executed\":false,\"submitted\":false,\"host_calls_this_request\":0", f);
    emitModalWindows(f); fputc(',', f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f);
}
// A row's originating rung and its consumers are separate. W13 creates a
// folder FFile, W16 saves the bound document. Neither inherits all of W15.
enum class ProjectGate { Slot, Body, Fixed };
struct ProjectDependency { const char* id; ProjectGate gate; bool render, save; };
static constexpr ProjectDependency projectDependencies[] = {
    {"p.arr.getFile(memory)", ProjectGate::Slot, true, true},
    {"p.file.fullPath(memory)[FNPath]", ProjectGate::Slot, true, true},
    {"p.file.fullPath(memory)[FPath]", ProjectGate::Slot, true, true},
    {"p.file.composer", ProjectGate::Body, true, true},
    {"p.file.baseCtor", ProjectGate::Body, true, true},
    {"p.file.release[FNPath]", ProjectGate::Slot, true, false},
    {"p.alloc.operatorNew", ProjectGate::Fixed, true, false},
    {"p.file.ctor", ProjectGate::Fixed, true, false},
    {"p.app.saveDocument[PCubaseApplication]", ProjectGate::Slot, false, true},
    {"p.app.saveDocument[PSequencerApplication]", ProjectGate::Slot, false, true},
};
static bool projectUses(unsigned n, unsigned owner, const char* id) {
    namespace pc = host16_project_core;
    if (n == owner) return true;
    if (owner != pc::kSaveCopyRung || (n != pc::kRenderRung && n != pc::kSaveRung)) return false;
    for (const auto& dep : projectDependencies) if (!strcmp(id, dep.id)) return n == pc::kRenderRung ? dep.render : dep.save;
    return false;
}
// R19-I: why no request can raise this rung on this build (nullptr = it can be raised): the aggregate switch, or a fixed-address
// function of the rung that misses the shared bar (its own blocker is the reason).
static bool undoOnly(const char* fixedRow) { return !strcmp(fixedRow, "fx.lane.remove"); }   // closes its own operation, not the level
static const char* rungRefusal(unsigned n) {
    if (host16_rungs::kRungs[n].needsAggregate && !editsConfirmed()) return host16_write_confirm::kEditUnconfirmedReason;
    for (const auto& e : host16::fixed::kRows) if (projectUses(n, e.rung, e.id) && !undoOnly(e.id) && !host16::fixed::usable(e)) return e.blocker ? e.blocker : "fixed_target_below_bar";
    return nullptr;
}
static const char* rungResolver(unsigned n, const char* never) {   // R19-I: what would lift that refusal
    if (never == host16_write_confirm::kEditUnconfirmedReason) return host16_write_confirm::kEditUnconfirmedResolver;
    for (const auto& e : host16::fixed::kRows) if (projectUses(n, e.rung, e.id) && !host16::fixed::usable(e) && e.evidence == host16::fixed::Evidence::Only16) return "a recorded live observation of this function (tools/live_records16.json), then a new build";
    return "none live: a static bar; the function must be re-qualified from the binaries (tools/fixed_rows16.json), then a new build";
}
static bool needLevel(FILE* f, unsigned w) {
    if (granted(w)) return true;
    char why[64]; snprintf(why, sizeof(why), "write_level_%u_required", w);
    ++ws.refusals;
    if (const char* never = rungRefusal(w)) {   // no ceremony can raise it on this build: say so, not "raise it"
        fputs("\"ok\":false,\"error\":", f); js(f, never); fputs(",\"also\":", f); js(f, why);
        fputs(",\"live_observation_that_resolves_it\":", f);
        js(f, rungResolver(w, never));
        fprintf(f, ",\"write_level\":%u,\"submitted\":false,\"executed\":false,\"host_calls_this_request\":0,\"project_touched\":false}", ws.level);
        return false;
    }
    fputs("\"ok\":false,\"error\":", f); js(f, why); fprintf(f, ",\"write_level\":%u,\"how\":\"inspect_write_call_targets:rung=%u then set_write_level:%u:pid=<pid>:nonce=<nonce>\",\"submitted\":false,\"executed\":false,\"host_calls_this_request\":0,\"project_touched\":false}", ws.level, w, w);
    return false;
}

// ── S2: the command service (memory acquisition + gated calls) ──
struct Cmd { uintptr_t primary = 0, iface = 0; const char* why = "not_read"; };
static bool commandService(Cmd& c) {
    rc::resetInPlace(c);
    if (!rdv(state.base + wf::kCommandSingletonRva, c.primary) || !c.primary) { c.why = "command_manager_not_created"; return false; }
    ObjectCheck oc;
    if (!checkObject(oc, "command_manager", c.primary, wf::kCommandPrimaryVtRva, wf::kCommandClass, 0)) { c.why = "command_manager_identity_mismatch"; return false; }
    c.iface = c.primary + wf::kCommandIfaceInPrimary;
    if (!wbodiesOf(2)) { c.why = "command_creator_body_mismatch"; return false; }
    if (!wgate(c.iface, "w.cmd.isEnabled", true) || !wgate(c.iface, "w.cmd.execute", true)) { c.why = "command_call_gate_refused"; return false; }
    c.why = nullptr; return true;
}
// Value-only, request-local recheck after isEnabled (can pump the UI).
struct CommandSubject {
    bool (*matches)(uintptr_t root, const void* context);
    const void* context;
    const char* mismatch;
};
static bool mixHistoryToken(uint64_t& token);   // host16/host16_mixer_write.inc
static bool mixHistoryKnown();                  // the same file; false: "moved" is null in the reply
struct CmdRun {
    bool ran = false, enabled = false, attempted = false, executed = false, fault = false;
    bool mixRead = false, mixCompared = false, mixMoved = false;
    int32_t enabledRaw = -1, result = 0; unsigned calls = 0;
    uintptr_t root = 0; unsigned long long epoch = 0; uint64_t mixBefore = 0;
    const char* why = nullptr;
};
namespace live_ui {
static bool stopped(const TransportMemory&);
// A controlled idle trial can bind its locate, submit and own Undo to one
// successful UI observation. Absent the key, interactive playback is unchanged.
// Requests are serialized by dispatch. Nested calls cannot replace a claim.
static unsigned long long claim=0;
static uint64_t observationEpoch=0;
struct InitialHistory {
    bool available=false, used=false, submitted=false, active=false;
    uintptr_t manager=0, impl=0, frame=0;
    uint64_t historyToken=0, serial=0;
    int32_t mergeWindow=-1;
    unsigned char mergeEnable=255;
    bool observed=false;
};
static InitialHistory first{};
static bool blankHistory(const History& h) {
    return h.ok && h.countsComplete && !h.busy && !h.busyCount && !h.group &&
        !h.undoCount && !h.redoCount && !h.top.entry && !h.redo.entry && !h.redo.node && !h.olderNode && !h.savedTop &&
        !h.modified && !h.poolBit && h.history && h.impl;
}
static bool unchangedInitial(const History& h) {
    return !first.active || (blankHistory(h) && h.history==first.manager &&
            h.impl==first.impl && first.historyToken==h.token);
}
static bool mergeRead(bool added) {
    int32_t interval=-1;
    unsigned char enable=255;
    auto fields=[&] { NativeRegionCacheScope regions;
        if (!rdv(state.base + wf::kMergeWindowRva,interval) || !rdv(state.base + wf::kMergeEnableRva,enable))
            interval=-1;
    };
    first.observed=false;
    if (!H16_GUARD(fields,"host16_initial_history_check") || interval<0 || enable>1) return false;
    first.mergeWindow=interval;
    first.mergeEnable=enable;
    first.observed=true;
    return added ? (interval==static_cast<int32_t>(wf::kMergeWindowDefault) && enable==1)
                 : (interval==0 && enable==0);
}
static bool startInitial(const History&,uintptr_t,unsigned,const wc::Row*,size_t);
static bool ownInitialUndo(uint64_t,uintptr_t);
struct Expected {
    bool ok=false, owns=false;
    explicit Expected(const char* args) {
        if (claim) return;
        const char* p=nullptr; size_t n=0; int count=0;
        const bool found=wc::sectionValue(args,"expected_observation",p,n,count);
        if (!found && !count) { ok=true; return; }
        // time.time_ns() is already 19 digits. Parse separately from bounded MIDI integers.
        if (!found || count!=1 || !p || !n || n>19 || *p=='0') return;
        unsigned long long v=0;
        for (size_t i=0;i<n;++i) {
            if (p[i]<'0' || p[i]>'9') return;
            const unsigned d=static_cast<unsigned>(p[i]-'0');
            if (v>(0x7fffffffffffffffull-d)/10) return;
            v=v*10+d;
        }
        claim=v; ok=owns=true;
    }
    Expected(const Expected&)=delete;
    Expected& operator=(const Expected&)=delete;
    ~Expected(){ if (owns) { first.active=false; claim=0; } }
};
static bool handoff(uintptr_t root, const TransportMemory* known=nullptr, bool acceptLeft=false);
static bool sameHistory(const History&, const History&);
}
// Cursor movement under playback is a normal transport action. It is never
// evidence for a higher qualification. The two uses have different contracts.
static bool locateEdges(const TransportMemory& a, const TransportMemory& b) {
    if (!a.ok || !b.ok || a.main!=b.main || a.api!=b.api || !a.playing.read || !b.playing.read ||
        a.playing.value!=b.playing.value || !a.recording.read || !b.recording.read || a.recording.value || b.recording.value ||
        !a.cycleParameter.read || !b.cycleParameter.read || a.cycleParameter.value!=b.cycleParameter.value ||
        !a.cycleGuardsRead || !b.cycleGuardsRead || a.cycleGuardQword!=b.cycleGuardQword || a.cycleGuardByte!=b.cycleGuardByte) return false;
    for (int i=0;i<3;++i) {
        const auto& x=a.models[i]; const auto& y=b.models[i];
        if (!x.ok || !y.ok || x.address!=y.address || x.scale!=y.scale || x.kind!=y.kind || (i && x.stored!=y.stored)) return false;
    }
    return true;
}
static bool sameCommandTransport(const TransportMemory& a, const TransportMemory& b, Take take = Take::Refuse) {
    if (take == Take::Free) return a.ok && b.ok && a.main == b.main;
    if (a.main != b.main || !a.recording.read || !b.recording.read || a.recording.value != b.recording.value || (a.recording.value && take == Take::Never) ||
        !a.playing.read || !b.playing.read || a.playing.value != b.playing.value) return false;
    for (unsigned i = 0; i < 3; ++i) {
        if (!a.models[i].ok || !b.models[i].ok || ((i || !a.playing.value) && a.models[i].stored != b.models[i].stored)) return false;
    }
    return a.cycleParameter.read == b.cycleParameter.read && a.cycleParameter.value == b.cycleParameter.value;
}
// Guards our side only: the granted level, a complete history and the same project. What a person does with the mouse, the caret or
// the transport changes none of these, before Submit or after it (15 compares none of it). Take::Serve: a history held open by a
// running take is no reason either; the caller then proves its result by content and claims no history entry.
static bool editScope(unsigned level, const TransportMemory&, const History& now, Take take = Take::Refuse) {
    static TransportMemory t;
    return granted(level) && now.ok && now.countsComplete && freshProject(now.root, ws.scopeEpoch) &&
        (!now.busy || (take == Take::Serve && guardedTransportMemory(t, now.root) && t.recording.read && t.recording.value));
}
static bool beforeEditSubmit(unsigned level, const TransportMemory& before, const History& old, History& now, Take take = Take::Refuse) {
    return old.ok && old.countsComplete && freshProject(old.root, ws.scopeEpoch) && guardedHistory(now, old.root) &&
        now.token == old.token && saveBoundaryEqual(old,now) && !hostBusyReason() && editScope(level, before, now, take);
}
static bool readSubmittedHistory(unsigned level, const TransportMemory& before, const History& old, History& now, Take take = Take::Refuse) {
    rc::resetInPlace(now);
    return freshProject(old.root, ws.scopeEpoch) && guardedHistory(now, old.root) && editScope(level, before, now, take);
}
struct CommandCommit {
    bool (*accept)(const TransportMemory&, const void*);
    const void* context;
    const char* mismatch;
};
// isEnabled can run UI code. Revalidate the owning project, state, focus and
// command target immediately before execute. No retry for any uncertain result.
static void runCommand(const Cmd& c, const char* category, const char* name, CmdRun& r, uintptr_t root,
                       const History* before, const TransportMemory* transport = nullptr, const uint64_t* mixExpected = nullptr, const CommandSubject* subject = nullptr,
                       const CommandCommit* commit = nullptr) {
    rc::resetInPlace(r);
    r.root = root; r.epoch = ws.scopeEpoch;
    const bool history = !strcmp(category, "Edit") && (!strcmp(name, "Undo") || !strcmp(name, "Redo"));
    if (history && bridge_edit::guardedHistory()) { bridge_edit::ctx().blockedStep = true; r.why = "history_undo_or_redo_refused_inside_bracketed_transaction"; return; }   // 15 bridge_edit::step
    if (!freshProject(root, r.epoch)) { r.why = "command_active_project_changed"; return; }
    if (history && (!before || !before->ok || !before->countsComplete || before->busy || before->root != root)) {
        r.why = "project_history_incomplete_no_command"; return;
    }
    if (history) r.mixRead = mixHistoryKnown() && mixHistoryToken(r.mixBefore);   // an observation: 15's Undo never reads it (audio-event-geometry-operation.inc:310, transport_ops.py:1046-1073)
    using Fn = int32_t (*)(void*, const char*, const char*);
    const uintptr_t te = wtarget(c.iface, "w.cmd.isEnabled"), tx = wtarget(c.iface, "w.cmd.execute");
    if (!te || !tx) { r.why = "command_call_gate_refused"; return; }
    if (!live_ui::handoff(root)) { r.why="ui_changed_before_command"; return; }
    r.ran = true; wcall(); ++r.calls;
    r.enabledRaw = reinterpret_cast<Fn>(callAddress(te))(reinterpret_cast<void*>(c.iface), category, name);
    r.enabled = r.enabledRaw == 0;
    if (!r.enabled) { r.why = "command_not_enabled_now"; return; }
    static History h; static TransportMemory t;
    if (!freshProject(root, r.epoch)) { r.why = "command_active_project_changed"; return; }
    if (subject && !subject->matches(root, subject->context)) { r.why = subject->mismatch; return; }
    if (before && (!guardedHistory(h, root) || h.token != before->token || !saveBoundaryEqual(*before,h) || h.busy)) { r.why = "command_history_changed_before_execute"; return; }
    (void)mixExpected;   // 15 undoes without a look at the MixConsole history; whether it moved is reported afterwards
    // Only a Transport command depends on the transport it was planned for (Cycle toggles). Undo and Redo do not.
    if (!guardedTransportMemory(t, root) || (!history && transport && !sameCommandTransport(*transport, t, Take::Serve))) { r.why = "command_transport_changed_before_execute"; return; }
    if (const char* busy = hostBusyReason()) { r.why = busy; return; }
    uintptr_t current = 0;
    if (!rdv(state.base + wf::kCommandSingletonRva, current) || current != c.primary || wtarget(c.iface, "w.cmd.execute") != tx ||
        !freshProject(root, r.epoch) || state.hostFault || state.latched || state.processLatched) { r.why = "command_scope_or_target_changed"; return; }
    if (!live_ui::handoff(root,&t)) { r.why="ui_changed_before_execute"; return; }
    if (commit && !commit->accept(t, commit->context)) { r.why = commit->mismatch; return; }
    // Once a Redo has reached the host the old witness is spent, including
    // on exception or delayed execution. A caller must never resend it blindly.
    if (history && !strcmp(name, "Redo")) {
        if (Owned* o = ownedEntry(*before, before->redo)) o->undoWitness = 0;
    }
    r.attempted = true; wcall(); ++r.calls; ++ws.commandsExecuted;
    r.result = reinterpret_cast<Fn>(callAddress(tx))(reinterpret_cast<void*>(c.iface), category, name);
    r.executed = true;
}
// Only the post-call observation moves ownership. An ignored/queued command,
// incomplete readback, foreign history or focus diversion grants no witness.
static bool confirmMove(CmdRun& r, const History& before, const History& after, bool undo, bool publish = true) {
    if (!r.executed || before.root != r.root || !freshProject(r.root, r.epoch)) return false;
    uint64_t mixAfter = 0;
    r.mixCompared = r.mixRead && mixHistoryKnown() && mixHistoryToken(mixAfter);
    r.mixMoved = r.mixCompared && mixAfter != r.mixBefore;
    if (!exactMovement(before, after, undo)) return false;   // mixMoved is reported, not judged (15)
    if (publish) if (Owned* o = ownedEntry(before, undo ? before.top : before.redo)) o->undoWitness = undo ? after.token : 0;
    return true;
}
static void commandFault(FILE* f, const CmdRun& run) {
    fprintf(f, "\"ok\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"executed\":%s,\"submitted\":%s,"
               "\"result_unknown\":%s,\"host_calls_this_request\":%u,", run.attempted ? "null" : "false", jb(run.attempted), jb(run.attempted), run.calls);
    emitLevelMembers(f); fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", run.attempted ? "null" : "false");
}

// ── request parsing helpers ──
static bool argHex(const char* args, const char* key, uint64_t& v) {
    const char* s = nullptr; size_t n = 0; int count = 0;
    return wc::sectionValue(args, key, s, n, count) && wc::parseHex64(s, n, v);
}
static const char* argsOf(const char* op) { const size_t n = host_profile::operationNameLength(op); return op[n] == ':' ? op + n + 1 : op + n; }

// ── R19-N2: the Instrument Stack command (the host's own menu route), W2, behind its own build-time flag ──
// Project | Folding: Move Tracks To New Instrument Stack acts on the track selection. This request does not set it: the client
// selects the tracks first (select_project_tracks_current) and names them here (event_refs of the tree). The memory read before
// the call must show exactly them selected, plus those named in :also_selected=; the named ones are instrument / sampler / drum
// tracks, layers of another stack included, at most 8 (the host's layer bound). The verdict is the memory readback: exactly ONE new stack whose
// layers are exactly those tracks, and the undo history grown by exactly ONE entry (one request = one gesture = one
// predictable undo step); its undo is Edit | Undo with the history token returned. Nothing is rolled back automatically.
static bool stackCommandConfirmed() {
#ifdef HOST16_STACK_TEST_CONFIRM_COMMAND
    return HOST16_STACK_TEST_CONFIRM_COMMAND();
#else
    return host16_stack_confirm::kCommandConfirmed;
#endif
}
static bool isStackCommand(const char* category, const char* name) { return !strcmp(category, host16_stack::kStackCommandCategory) && !strcmp(name, host16_stack::kStackCommandName); }
// Preserve source order for output and for Cubase. Sort only bounded index
// prefixes. The selection compare and the post-command merge are sequential.
namespace stack204 {
static unsigned lhs[tr::kMaxNodes], rhs[tr::kMaxNodes];
template<class Key>
static bool order(unsigned* indices, unsigned count, Key key) {
    if (count > tr::kMaxNodes) return false;
    for (unsigned i = 0; i < count; ++i) indices[i] = i;
    auto less = [key](unsigned a, unsigned b) { return key(a) < key(b); };
    if (!std::is_sorted(indices, indices + count, less)) std::sort(indices, indices + count, less);
    for (unsigned i = 1; i < count; ++i) if (key(indices[i-1]) == key(indices[i])) return false;
    return true;
}
static bool refOrder(unsigned* indices, const unsigned long long* refs, unsigned count) {
    return order(indices, count, [refs](unsigned i) { return refs[i]; });
}
static bool delta(const tr::StackScene& before, const tr::StackScene& after,
                  const tr::StackScene::One*& made, unsigned& newStacks, bool& left, bool& renumbered) {
    made = nullptr; newStacks = 0; left = renumbered = false;
    if (!order(lhs, before.stackRows, [&before](unsigned i) { return before.stack[i].folder; }) ||
        !order(rhs, after.stackRows, [&after](unsigned i) { return after.stack[i].folder; })) return false;
    // The stack order in the tree may change. Join only identical folder refs.
    unsigned prior = 0;
    for (unsigned i = 0; i < after.stackRows; ++i) {
        const auto& a = after.stack[rhs[i]];
        while (prior < before.stackRows && before.stack[lhs[prior]].folder < a.folder) ++prior;
        if (prior == before.stackRows || before.stack[lhs[prior]].folder != a.folder) {
            ++newStacks; made = &a;
            continue;
        }
        const auto& b = before.stack[lhs[prior++]];
        if (a.layers == b.layers) continue;   // retain the original diagnostic
        left = true;
        for (unsigned j = 0; j < a.layers; ++j)
            if (j >= b.layers || a.layer[j] != b.layer[j]) { renumbered = true; break; }
    }
    return true;
}
} // namespace stack204
static bool parseTracks(const char* args, unsigned long long* out, unsigned& n, const char* key = "expected_tracks", unsigned most = host16_stack::kMaxLayers) {   // <key>=<hex>,<hex>,...  (1..most, distinct, non-zero)
    const char* s = nullptr; size_t len = 0; int count = 0; n = 0;
    if (!wc::sectionValue(args, key, s, len, count)) return false;
    size_t i = 0;
    while (i <= len) {
        size_t j = i; while (j < len && s[j] != ',') ++j;
        uint64_t v = 0;
        if (j == i || n >= most || !wc::parseHex64(s + i, j - i, v) || !v) return false;
        out[n++] = v;
        if (j == len) break;
        i = j + 1;
    }
    return n > 0 && stack204::refOrder(stack204::lhs, out, n);
}
static bool sameRefSet(const unsigned long long* a, unsigned na, const unsigned long long* b, unsigned nb,
                       const bool* aLayer = nullptr, const bool* bLayer = nullptr) {
    if (na != nb || !stack204::refOrder(stack204::lhs, a, na) || !stack204::refOrder(stack204::rhs, b, nb)) return false;
    for (unsigned i = 0; i < na; ++i) {
        const unsigned ai = stack204::lhs[i], bi = stack204::rhs[i];
        if (a[ai] != b[bi] || (aLayer && bLayer && aLayer[ai] != bLayer[bi])) return false;
    }
    return true;
}
static bool unchangedScene204(const tr::StackScene& live, const tr::StackScene& bound) {
    if (live.stacks != bound.stacks || live.stackRows != bound.stackRows ||
        !sameRefSet(live.selected, live.selectedCount, bound.selected, bound.selectedCount,
                    live.selectedLayer, bound.selectedLayer)) return false;
    for (unsigned i = 0; i < bound.stackRows; ++i) {
        const auto& a = bound.stack[i]; const auto& b = live.stack[i];
        if (a.folder != b.folder || a.layers != b.layers ||
            a.midiRef != b.midiRef || a.groupRef != b.groupRef) return false;
        for (unsigned j = 0; j < a.layers; ++j) if (a.layer[j] != b.layer[j]) return false;
    }
    return true;
}
static bool sameStackSelection(uintptr_t root, const void* context) {
    const auto& bound = *static_cast<const tr::StackScene*>(context);
    static tr::StackScene live;
    return granted(2) && tr::sceneRead(live, root) && unchangedScene204(live,bound);
}
static void emitStackLocations203(FILE* f,const tr::StackScene& before,const tr::StackScene& after,const tr::StackScene::One& made) {
    constexpr unsigned limit = host16_stack::kMaxLayers;
    unsigned long long oldFolder[limit] = {}, oldMidi[limit] = {};
    unsigned olds = 0;
    for (unsigned r = 0; r < before.stackRows && r < sizeof(before.stack)/sizeof(before.stack[0]) && olds < limit; ++r) {
        const auto& prev = before.stack[r];
        bool affected = false;
        for (unsigned i = 0; i < prev.layers && !affected; ++i)
            for (unsigned j = 0; j < made.layers && j < limit; ++j)
                if (prev.layer[i] == made.layer[j]) affected = true;
        if (affected) oldFolder[olds++] = prev.folder;
    }
    for (unsigned r = 0; r < after.stackRows && r < sizeof(after.stack)/sizeof(after.stack[0]); ++r) {
        const auto& current = after.stack[r];
        for (unsigned j = 0; j < olds && j < limit; ++j)
            if (current.folder == oldFolder[j]) oldMidi[j] = current.midiRef;
    }
    fputs(",\"observed_parts\":[", f);
    bool comma = false;
    const auto& snap=tr::S();
    for (unsigned i = 1; i < snap.count && i < tr::kMaxNodes; ++i) {
        const auto& x = tr::nodeAt(snap, i);
        if (x.kind != tr::Kind::Element || x.cls < 0 ||
            static_cast<unsigned>(x.cls) >= sizeof(tr::tp::kElementClasses)/sizeof(tr::tp::kElementClasses[0]) ||
            tr::tp::kElementClasses[x.cls].elem != tr::tp::Elem::MidiPart) continue;
        const auto owner = tr::parentRef(x);
        if (!owner) continue;
        const char* role = owner == made.midiRef ? "shared" : nullptr;
        unsigned long long folder = made.folder;
        unsigned number = 0;
        for (unsigned j = 0; !role && j < made.layers && j < limit; ++j)
            if (owner == made.layer[j]) { role = "layer"; number = j+1; }
        for (unsigned j = 0; !role && j < olds && j < limit; ++j)
            if (owner == oldMidi[j]) { role = "previous_shared"; folder = oldFolder[j]; }
        if (!role) continue;
        fprintf(f,"%s{\"part\":\"%llx\",\"track\":\"%llx\",\"folder\":\"%llx\",\"role\":\"%s\"",
                comma ? "," : "", tr::ref(x), owner, folder, role);
        if (number) fprintf(f,",\"layer\":%u", number);
        fputc('}', f); comma = true;
    }
    fputc(']',f);
}
static void opStackCommand(FILE* f, const char* args, const char* category, const char* name) {
    if (!stackCommandConfirmed()) return refuseWrite(f, host16_stack_confirm::kCommandUnconfirmedReason, host16_stack_confirm::kCommandResolver);
    if (!tr::stackMembersConfirmed()) return refuseWrite(f, host16_stack_confirm::kMembersUnconfirmedReason, host16_stack_confirm::kMembersResolver);   // the readback needs them
    uint64_t root = 0, token = 0;
    if (!argHex(args, "expected_root", root)) return refuseWrite(f, "expected_root_required");
    if (!argHex(args, "expected_history", token)) return refuseWrite(f, "expected_history_token_required_for_the_instrument_stack_command");
    static unsigned long long want[host16_stack::kMaxLayers]; unsigned nWant = 0;
    if (!parseTracks(args, want, nWant)) return refuseWrite(f, "expected_tracks_1_to_8_distinct_event_refs_required");
    // Tracks that stay selected beside them because the bridge cannot deselect them. Cubase's command takes from the selection only what it accepts
    // (static/stack-r1/MAP.md 3, 8.3); the readback still asks for exactly expected_tracks.
    static unsigned long long all[tr::StackScene::kSelectedMax]; unsigned nAll = 0;
    if (strstr(args, "also_selected=") && !parseTracks(args, all, nAll, "also_selected", tr::StackScene::kSelectedMax - nWant)) return refuseWrite(f, "also_selected_distinct_event_refs_required");
    for (unsigned i = 0; i < nWant; ++i) all[nAll++] = want[i];
    if (const char* refusal = hostCallRefusal()) return refuseWrite(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t0; static History h0, h1; static tr::StackScene before, after;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return refuseWrite(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != root) return refuseWrite(f, "expected_root_is_not_the_active_project");
    if (!guardedTransportMemory(t0, g.activeRoot)) return refuseWrite(f, t0.error ? t0.error : "transport_memory_unavailable");
    if (!guardedHistory(h0, g.activeRoot)) { if (h0.mismatch) latch("w1_history", h0.error); return h0.error && !strcmp(h0.error, "history_changed_during_read") ? wbusy(f, h0.error) : refuseWrite(f, h0.error); }
    if (token != h0.token) return refuseWrite(f, "history_changed_since_read_stale_token");
    if (const char* busy = userBusy(&t0, &h0)) return wbusy(f, busy);
    bool sceneOk = false;
    auto readBefore = [&] { NativeRegionCacheScope regions; sceneOk = tr::sceneRead(before, g.activeRoot); };
    if (!H16_GUARD(readBefore, "host16_write_stack_scene")) return refuseWrite(f, "tracks_read_window_fault");
    if (tr::identityMismatch) { latch("tracks_read", tr::identityWhy ? tr::identityWhy : "tracks_read_identity_mismatch"); return refuseWrite(f, tr::identityWhy ? tr::identityWhy : "tracks_read_identity_mismatch"); }
    if (!sceneOk) return refuseWrite(f, before.why ? before.why : "track_tree_not_read");
    if (!sameRefSet(before.selected, before.selectedCount, all, nAll))
        return refuseWrite(f, "track_selection_differs_from_expected_tracks", "select exactly the expected tracks first (select_project_tracks_current), then repeat the call; this request does not set the selection");
    for (unsigned i = 0; i < before.selectedCount; ++i) {
        bool asked = false; for (unsigned k = 0; k < nWant; ++k) asked = asked || want[k] == before.selected[i];
        if (asked && !before.selectedLayer[i]) return refuseWrite(f, "stack_layers_must_be_instrument_sampler_or_drum_tracks");
        if (!asked && before.selectedLayer[i]) return refuseWrite(f, "another_selected_track_would_become_a_layer", "click any other track in Cubase, then repeat the call");
    }
    static Cmd c; static CmdRun r;
    rc::resetInPlace(r);
    const unsigned long long callsBefore = state.hostCalls;
    bool gated = false;
    const CommandSubject stackCheck{sameStackSelection, &before, "stack_selection_changed_before_execute"};
    auto body = [&] { NativeRegionCacheScope regions; gated = commandService(c); if (gated) runCommand(c, category, name, r, g.activeRoot, &h0, &t0, nullptr, &stackCheck); };
    if (!H16_GUARD(body, "host16_write_stack_command")) {
        state.hostFault = true; latch("w2_command", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        return commandFault(f, r);
    }
    if (!gated) { if (c.why && strstr(c.why, "mismatch")) latch("w2_command", c.why); fputs("\"ok\":false,\"error\":", f); js(f, c.why); fputs(",\"executed\":false,\"host_calls_this_request\":0,\"gate\":", f); emitGateLog(f, true); fputs(",\"project_touched\":false}", f); return; }
    const bool hOk = readSubmittedHistory(2, t0, h0, h1);
    after.ok = false; after.why = nullptr;  // sceneFrom writes exactly its active prefixes
    bool afterOk = false;
    auto readAfter = [&] { NativeRegionCacheScope regions; afterOk = tr::sceneRead(after, g.activeRoot); };
    if (!hOk || !H16_GUARD(readAfter, "host16_write_stack_scene_after")) afterOk = false;
    // the readback: exactly one new stack, its layers exactly the expected tracks; exactly one new history entry
    const tr::StackScene::One* made = nullptr; unsigned newStacks = 0;
    bool left = false, renumbered = false;
    if (afterOk && !stack204::delta(before, after, made, newStacks, left, renumbered)) {
        afterOk = false;
        after.why = "stack_readback_folder_identity_ambiguous";
    }
    const bool layersOk = made && newStacks == 1 && made->layers <= host16_stack::kMaxLayers && sameRefSet(made->layer, made->layers, want, nWant);
    const bool oneStep = hOk && oneNewStep(h0, h1);
    const bool observed = r.executed && afterOk && after.stacks == before.stacks + 1 && layersOk && oneStep;
    if (observed) noteOwned(h1);   // R19-I (F1)
    const char* why = !r.executed ? r.why : !afterOk ? (after.why ? after.why : "readback_unavailable") : !hOk ? "history_readback_unavailable" :
                      newStacks == 0 ? "no_new_instrument_stack_observed(queued_or_refused_by_host)" : !layersOk ? "new_stack_layers_differ_from_expected_tracks" :
                      !oneStep ? "undo_history_did_not_grow_by_exactly_one_entry" : nullptr;
    wuse();
    fprintf(f, "\"ok\":%s,\"executed\":%s,\"command\":{\"category\":", jb(observed), jb(r.executed)); js(f, category); fputs(",\"name\":", f); js(f, name);
    fputs("},\"readback\":\"memory tree walk (two snapshots): exactly one new Instrument Stack whose layers are exactly expected_tracks; undo history +1 entry\"", f);
    fprintf(f, ",\"is_enabled_raw\":%d,\"enabled\":%s,\"host_result\":%d,\"host_result_trusted\":false,\"effect_observed\":%s,\"effect_why\":", r.enabledRaw, jb(r.enabled), r.result, jb(observed));
    js(f, why);
    fputs(",\"new_stack\":", f);
    if (made && newStacks == 1) { fprintf(f, "{\"folder_event_ref\":\"%llx\",\"layer_count\":%u,\"layer_event_refs\":[", made->folder, made->layers); for (unsigned i = 0; i < made->layers && i < host16_stack::kMaxLayers + 1; ++i) fprintf(f, "%s\"%llx\"", i ? "," : "", made->layer[i]);
        fputc(']', f);
        if (observed && made->midiRef) fprintf(f, ",\"midi_event_ref\":\"%llx\"", made->midiRef);
        if (observed && made->groupRef) fprintf(f, ",\"group_event_ref\":\"%llx\"", made->groupRef);
        if (observed) emitStackLocations203(f,before,after,*made);
        fputc('}', f); }
    else fputs("null", f);
    if (left) fprintf(f, ",\"stack_layer_numbers_changed\":%s", jb(renumbered));
    fprintf(f, ",\"stacks_before\":%u,\"stacks_after\":", before.stacks); if (afterOk) fprintf(f, "%u", after.stacks); else fputs("null", f);
    fprintf(f, ",\"undo_steps_added\":"); if (hOk) fprintf(f, "%d", static_cast<int>(h1.undoCount) - static_cast<int>(h0.undoCount)); else fputs("null", f);
    fprintf(f, ",\"history_ownership\":%s,\"selected_track_refs_after\":", jb(observed));   // the caller gives the selection back against exactly this set
    if (afterOk && after.selectedCount <= tr::StackScene::kSelectedMax) { fputc('[', f); for (unsigned i = 0; i < after.selectedCount; ++i) fprintf(f, "%s\"%llx\"", i ? "," : "", after.selected[i]); fputc(']', f); }
    else fputs("null", f);
    fputs(",\"undo\":", f);
    if (observed) fprintf(f, "\"execute_16_command:category=Edit:name=Undo:expected_root=%llx:expected_history=%016llx\"", static_cast<unsigned long long>(g.activeRoot), static_cast<unsigned long long>(h1.token));
    else fputs("null", f);
    fputs(",\"rollback\":\"never_automatic(the bridge does not judge a host command's effect; the undo above is one Edit|Undo)\",\"before\":{\"history\":", f); emitHistory(f, h0);
    fputs("},\"after\":{\"history\":", f); emitHistory(f, h1);
    fprintf(f, "},\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f);
    fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(r.executed));
}

// ── S2 op ──
static void opTrackCommand(FILE* f, const char* args, const wc::Command* cmd, const char* category, const char* name);   // R18-B: host16_tracks_write.inc
namespace a9 { static void report(FILE* f, bool* stageOk); }
static void trackReport(FILE* f, bool* stageOk, bool onlyW2); static void trackLadderWired(FILE* f, unsigned stage, bool& comma);   // R18-B: host16_tracks_write.inc
// R19-I (F1): percent-decoded UTF-8 label == the entry's label
static bool labelEquals(const char* s, size_t n, const Entry& e) {
    char text[768] = {}; wchar_t wide[256] = {};
    return e.label.ok && !e.label.truncated && wc::percentDecode(s, n, text, sizeof(text)) && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, wide, 256) > 0 && !wcscmp(wide, e.label.text);
}
// R19-I: refused at any level with a reason (a caller is never told to raise a level for a command that is refused there anyway)
static void notWhitelisted(FILE* f, const char* category, const char* name) {
    ++ws.refusals;
    const char* reason = wc::notWiredReason(category, name);
    fputs("\"ok\":false,\"error\":\"command_not_in_write_whitelist\",\"reason\":", f); js(f, reason ? reason : "command_has_no_memory_readback_on_16(only_the_whitelisted_commands_are_run)");
    fputs(",\"whitelist\":[", f);
    for (size_t i = 0; i < wc::kWhitelistCount; ++i) { if (i) fputc(',', f); fputs("{\"category\":", f); js(f, wc::kWhitelist[i].category); fputs(",\"name\":", f); js(f, wc::kWhitelist[i].name); fputc('}', f); }
    fputs("],\"executed\":false,\"host_calls_this_request\":0,\"project_touched\":false}", f);
}
// 15 core/transport.py:50-51: at the position when stopped; while it plays Cubase goes on from there, so up to 0.5 s later counts.
static bool atPosition(const TransportMemory& t, const ModelValue& target) {
    if (!t.models[0].ok || !target.ok) return false;
    const double past = t.models[0].stored - target.stored;
    return past == 0.0 || (t.playing.read && t.playing.value && past > 0.0 && past < 0.5);
}
// A Stop that reaches a transport which has stopped meanwhile would move the cursor.
static bool stopStillNeeded(uintptr_t root, const void*) {
    static TransportMemory t;
    return guardedTransportMemory(t, root) && t.playing.read && t.recording.read && (t.playing.value || t.recording.value);
}
namespace fold16 {
static bool registeredStep(const History&, uint64_t, uint64_t);
struct HeadOwners {
    uint64_t undo = 0, redo = 0;
    const char* undoUse = nullptr; const char* redoUse = nullptr;
};
static HeadOwners headOwners(const History&);
struct Registered { const History* frame; uint64_t entry, owner; };
static bool spendStep(const TransportMemory&,const void*);
static void witnessedStep(const History&, const History&, bool);
}
static void opExecuteCommand(FILE* f, const char* op) {
    const char* args = argsOf(op);
    {   // R19-I (duty 5): the three locate commands seen working on the live host (R17-L15) need no write level; every gate, yield and check below stays
        const char* cs = nullptr; const char* ns = nullptr; size_t cn = 0, nn = 0; int k1 = 0, k2 = 0; char category[64] = {}, name[96] = {};
        const bool named = wc::sectionValue(args, "category", cs, cn, k1) && wc::sectionValue(args, "name", ns, nn, k2) && wc::percentDecode(cs, cn, category, sizeof(category)) &&
                           wc::percentDecode(ns, nn, name, sizeof(name));
        const wc::Command* cmd = named ? wc::whitelisted(category, name) : nullptr;
        if (named && !cmd && !isStackCommand(category, name)) return notWhitelisted(f, category, name);
        if (!(cmd && cmd->liveVerified) && !needLevel(f, 2)) return;
    }
    if (!state.report.passed || state.latched || state.processLatched || state.hostFault) return refuseWrite(f, "read_chain_latched_or_faulted");   // R19-I: also at write level 0
    if (state.probeLevel != rc::kMaxProbeLevel) return refuseWrite(f, "read_probe_level_3_required_for_transport_commands");
    static const char* const keys[] = {"category", "name", "expected_root", "expected_history", "expected_tracks", "also_selected", "expected_top_label", "expected_pid", "expected_observation", "registered_entry", "registered_owner"};   // R19-N2: + expected_tracks; R19-I (F1): + expected_top_label
    if (!wc::onlyKeys(args, keys, _countof(keys))) return refuseWrite(f, "unknown_section_in_command_request");
    const char* pidText = nullptr; size_t pidLen = 0; int pidCount = 0; long long pid = 0;
    if (wc::sectionValue(args, "expected_pid", pidText, pidLen, pidCount) || pidCount) {
        if (pidCount != 1 || !wc::parseInt(pidText, pidLen, 1, 0xffffffffLL, pid) || pid != GetCurrentProcessId())
            return refuseWrite(f, "expected_pid_is_not_this_process");
    }
    const char* cs = nullptr; const char* ns = nullptr; size_t cn = 0, nn = 0; int k1 = 0, k2 = 0;
    char category[64] = {}, name[96] = {};
    if (!wc::sectionValue(args, "category", cs, cn, k1) || !wc::sectionValue(args, "name", ns, nn, k2) || !wc::percentDecode(cs, cn, category, sizeof(category)) ||
        !wc::percentDecode(ns, nn, name, sizeof(name))) return refuseWrite(f, "category_and_name_percent_encoded_required");
    uint64_t regEntry = 0, regOwner = 0;
    const bool boundUndo = strstr(args, "registered_entry=") || strstr(args, "registered_owner=");
    if (boundUndo && (strcmp(category,"Edit") || strcmp(name,"Undo") ||
        !argHex(args,"registered_entry",regEntry) || !regEntry || !argHex(args,"registered_owner",regOwner) || !regOwner))
        return refuseWrite(f,"registered_undo_requires_one_entry_and_owner");
    live_ui::Expected expected(args);
    if (!expected.ok || (expected.owns && (strcmp(category,"Transport") || strcmp(name,"To Left Locator"))))
        return refuseWrite(f,"expected_observation_only_for_one_stopped_left_locate");
    if (isStackCommand(category, name)) return opStackCommand(f, args, category, name);   // R19-N2
    for (const char* key : {"expected_tracks", "also_selected"}) { const char* ts = nullptr; size_t tn = 0; int tk = 0; if (wc::sectionValue(args, key, ts, tn, tk) || tk) return refuseWrite(f, "expected_tracks_only_for_the_instrument_stack_command"); }   // R19-N2
    const wc::Command* cmd = wc::whitelisted(category, name);
    if (!cmd) return notWhitelisted(f, category, name);   // R19-I
    if (cmd->minLevel > 2 && !needLevel(f, cmd->minLevel)) return;   // R18-B: a whitelist row above W2 (AddTrack: W10)
    if (cmd->effect == wc::Effect::TrackAdded) return opTrackCommand(f, args, cmd, category, name);   // R18-B: read back in the track tree
    uint64_t root = 0, token = 0;
    if (!argHex(args, "expected_root", root)) return refuseWrite(f, "expected_root_required");
    const bool hasToken = argHex(args, "expected_history", token);
    if (!hasToken && strstr(args, "expected_history=")) return refuseWrite(f, "invalid_expected_history_token");
    if (cmd->needsHistoryToken && !hasToken) return refuseWrite(f, "expected_history_token_required_for_history_commands");
    if (const char* refusal = hostCallRefusal()) return refuseWrite(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t0, t1; static History h0, h1;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return refuseWrite(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != root) return refuseWrite(f, "expected_root_is_not_the_active_project");
    if (!guardedTransportMemory(t0, g.activeRoot)) return refuseWrite(f, t0.error ? t0.error : "transport_memory_unavailable");
    const bool historyCommand = cmd->effect == wc::Effect::HistoryUndone || cmd->effect == wc::Effect::HistoryRedone;
    // A transport command is no history edit: an unreadable history is then only reported, unless the caller bound the request to it.
    if (!guardedHistory(h0, g.activeRoot) && (historyCommand || hasToken)) { if (h0.mismatch) latch("w1_history", h0.error); return h0.error && !strcmp(h0.error, "history_changed_during_read") ? wbusy(f, h0.error) : refuseWrite(f, h0.error); }
    if (hasToken && token != h0.token) return refuseWrite(f, "history_changed_since_read_stale_token");
    if (const char* busy = userBusy(&t0, &h0, historyCommand ? Take::Refuse : Take::Free)) return wbusy(f, busy);
    if (cmd->effect == wc::Effect::TransportStopped && (!t0.playing.read || !t0.recording.read)) return refuseWrite(f, "transport_state_unavailable");   // 15 core/transport.py:28-31
    if (!live_ui::handoff(g.activeRoot,&t0)) return refuseWrite(f,"ui_changed_since_observation");
    if (cmd->effect == wc::Effect::HistoryUndone && (!h0.top.entry || !h0.undoCount)) return refuseWrite(f, "nothing_to_undo");
    if (cmd->effect == wc::Effect::HistoryRedone && !h0.redo.entry) return refuseWrite(f, "nothing_to_redo");
    if (historyCommand && !h0.countsComplete) return refuseWrite(f, "project_history_incomplete_no_command");
    // A request ID is never permission to undo the new top. Same UI turn as the native step.
    if (boundUndo && (!hasToken || cmd->effect != wc::Effect::HistoryUndone ||
        !fold16::registeredStep(h0,regEntry,regOwner))) return refuseWrite(f,"registered_owner_is_not_the_current_project_step");
    bool ourStep = false, byToken = false;
    {   // R19-I (F1): whose step is it. Ours (and, for Redo, undone by us): allowed. Another step: only when the caller names its exact label;
        // a label that cannot be read in full names nothing, so the history token of the request stands for it, and the reply says so.
        const char* ls = nullptr; size_t ln = 0; int lk = 0; const bool named = wc::sectionValue(args, "expected_top_label", ls, ln, lk);
        if ((named || lk) && !historyCommand) return refuseWrite(f, "expected_top_label_only_for_undo_and_redo");
        if (historyCommand) {
            const bool undo = cmd->effect == wc::Effect::HistoryUndone; const Entry& e = undo ? h0.top : h0.redo;
            const Owned* o = ownedEntry(h0, e); ourStep = o && (undo || (o->undoWitness && o->undoWitness == h0.token));
            byToken = !ourStep && !(e.label.ok && !e.label.truncated && e.label.text[0]);
            if (!byToken && (named || lk) && !(named && labelEquals(ls, ln, e))) return refuseWrite(f, undo ? "undo_step_label_differs_from_expected_top_label" : "redo_step_label_differs_from_expected_top_label");
            if (!ourStep && !named && !byToken) return refuseWrite(f, undo ? "undo_step_was_not_made_by_this_bridge" : o ? "redo_step_was_undone_by_the_user" : "redo_step_was_not_made_by_this_bridge",
                                                       "not an observation: name the step with expected_top_label=<percent-encoded label from inspect_undo_history> to move it on purpose");
        }
    }
    ModelValue zero; zero.ok = true; zero.stored = 0.0;
    // R19-I (F2): the state is already what the command produces: nothing is sent (a second Stop would move the cursor) and nothing is proved
    const bool already = cmd->effect == wc::Effect::TransportStopped ? !t0.playing.value && !t0.recording.value :   // 15 core/transport.py:48-49: Stop also ends an armed Record
                         cmd->effect == wc::Effect::PositionAtLeft ? t0.models[0].ok && t0.models[1].ok && t0.models[0].stored == t0.models[1].stored :
                         cmd->effect == wc::Effect::PositionAtRight ? t0.models[0].ok && t0.models[2].ok && t0.models[0].stored == t0.models[2].stored :
                         cmd->effect == wc::Effect::PositionAtZero ? atPosition(t0, zero) : false;
    if (already) {
        wuse();
        fputs("\"ok\":true,\"executed\":false,\"already_at_target\":true,\"command\":{\"category\":", f); js(f, category); fputs(",\"name\":", f); js(f, name);
        fputs("},\"readback\":", f); js(f, cmd->readback); fputs(",\"effect_observed\":false,\"counts_as_proof\":false,\"position\":", f);
        if (t0.models[0].ok) fprintf(f, "%.17g", t0.models[0].stored); else fputs("null", f);
        fprintf(f, ",\"playing\":%s,\"history\":", t0.playing.read ? jb(t0.playing.value) : "null"); emitHistory(f, h0);
        if (!historyCommand) fprintf(f, ",\"recording\":%s", t0.recording.read ? jb(t0.recording.value) : "null");
        fputs(",\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
    }
    static Cmd c; static CmdRun r;
    rc::resetInPlace(r);
    fold16::HeadOwners beforeOwners202{};
    const fold16::Registered identity{&h0, regEntry, regOwner};
    const CommandCommit spend{fold16::spendStep,&identity,"registered_owner_is_not_the_current_project_step"};
    const CommandSubject stopping{stopStillNeeded, nullptr, "transport_stopped_before_execute_nothing_sent"};
    const unsigned long long callsBefore = state.hostCalls;
    bool gated = false;
    auto body = [&] { NativeRegionCacheScope regions;
        // Passive registration at the exact pre-dispatch history. No change to
        // eligibility, spending, the native command or the ownership witness.
        if (historyCommand) beforeOwners202=fold16::headOwners(h0);
        gated = commandService(c); if (gated) runCommand(c, category, name, r, g.activeRoot, historyCommand ? &h0 : nullptr, nullptr, nullptr, cmd->effect == wc::Effect::TransportStopped ? &stopping : nullptr,boundUndo ? &spend : nullptr); };
    if (!H16_GUARD(body, "host16_write_command")) {
        state.hostFault = true; latch("w2_command", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        return commandFault(f, r);
    }
    if (!gated) { if (c.why && strstr(c.why, "mismatch")) latch("w2_command", c.why); fputs("\"ok\":false,\"error\":", f); js(f, c.why); fputs(",\"executed\":false,\"host_calls_this_request\":0,\"gate\":", f); emitGateLog(f, true); fputs(",\"project_touched\":false}", f); return; }
    const bool projectSame = freshProject(g.activeRoot, ws.scopeEpoch);
    rc::resetInPlace(h1);
    const bool tOk = projectSame && guardedTransportMemory(t1, g.activeRoot);
    const bool hOk = projectSame && guardedHistory(h1, g.activeRoot);
    bool observed = false; const char* effectWhy = nullptr;
    if (r.executed) {
        switch (cmd->effect) {
            case wc::Effect::TransportStopped: observed = tOk && t1.playing.read && !t1.playing.value && t1.recording.read && !t1.recording.value; break;
            case wc::Effect::PositionAtLeft:
            case wc::Effect::PositionAtRight: {
                const unsigned at = cmd->effect == wc::Effect::PositionAtLeft ? 1 : 2;
                observed = tOk && atPosition(t1, t1.models[at]);
                break;
            }
            case wc::Effect::PositionAtZero: observed = tOk && atPosition(t1, zero); break;
            case wc::Effect::HistoryUndone: observed = hOk && confirmMove(r, h0, h1, true);
                if (observed) fold16::witnessedStep(h0,h1,true); break;
            case wc::Effect::HistoryRedone: observed = hOk && confirmMove(r, h0, h1, false);
                if (observed) fold16::witnessedStep(h0,h1,false); break;
        }
        if (!observed) effectWhy = (!tOk && cmd->effect <= wc::Effect::PositionAtZero) || (!hOk && cmd->effect >= wc::Effect::HistoryUndone) ? "readback_unavailable" : "effect_not_observed_in_this_request(queued_or_refused_by_host)";
    }
    const bool locate=cmd->effect==wc::Effect::PositionAtLeft || cmd->effect==wc::Effect::PositionAtRight ||
                      cmd->effect==wc::Effect::PositionAtZero;
    // The position by itself can be supplied by a simultaneous user action.
    // Do not grant a new edit proof on an incomplete, moving, or interrupted transport.
    // The request itself is judged by the position only (15); a request bound to an observation keeps its own condition.
    const bool undisturbed=observed && locate && hOk && h0.token==h1.token && locateEdges(t0,t1) && live_ui::sameHistory(h0,h1) &&
                           !userBusy(&t1,&h1,Take::Refuse) && freshProject(g.activeRoot,r.epoch) && live_ui::handoff(g.activeRoot,&t1,true);
    if (observed && expected.owns && !undisturbed) { observed=false; effectWhy="transport_or_user_changed_during_location"; }
    const bool qualified=undisturbed && !already && live_ui::stopped(t0) && live_ui::stopped(t1) &&
                         t0.models[0].stored!=t1.models[0].stored;
    if (qualified) prove(ws.stepCommand,g.activeRoot);
    if (!projectSame) effectWhy = "command_active_project_changed_after_execute";
    else if (r.mixMoved && !observed) effectWhy = hOk && h1.token != h0.token ? "both_project_and_mixconsole_histories_changed"
                                                              : "the_mixconsole_history_moved_instead_of_the_project_history(inspect_both_histories_no_automatic_retry)";
    wuse();
    fprintf(f, "\"ok\":%s,\"executed\":%s,\"command\":{\"category\":", jb(observed), jb(r.executed)); js(f, category); fputs(",\"name\":", f); js(f, name);
    fputs("},\"readback\":", f); js(f, cmd->readback);
    if (historyCommand && observed && r.executed) {
        const bool undo202=cmd->effect==wc::Effect::HistoryUndone;
        const auto& moved202=undo202?h0.top:h0.redo;
        const auto owner202=undo202?beforeOwners202.undo:beforeOwners202.redo;
        const char* use202=undo202?beforeOwners202.undoUse:beforeOwners202.redoUse;
        if (moved202.entry) fprintf(f,",\"step_entry\":\"%llx\"",static_cast<unsigned long long>(moved202.entry));
        if (moved202.entry && owner202) {
            fprintf(f,",\"step_owner_request_id\":\"%llu\"",static_cast<unsigned long long>(owner202));
            if (use202) { fputs(",\"step_registration\":",f); js(f,use202); }
        }
    }
    if (historyCommand) { fprintf(f, ",\"step_was_ours\":%s,\"mixconsole_history_moved\":", jb(ourStep)); fputs(r.mixCompared ? jb(r.mixMoved) : "null", f);   // R19-I (F1, F6)
        if (byToken) fputs(",\"step_identified_by\":\"history_token\",\"step_label_note\":\"the label of this step could not be read in full; the history token of the request names the step\"", f); }
    else fprintf(f, ",\"recording\":%s", tOk && t1.recording.read ? jb(t1.recording.value) : "null");
    fprintf(f, ",\"is_enabled_raw\":%d,\"enabled\":%s,\"host_result\":%d,\"host_result_trusted\":false,\"effect_observed\":%s,\"effect_why\":", r.enabledRaw, jb(r.enabled), r.result, jb(observed));
    js(f, r.executed ? effectWhy : r.why);
    fprintf(f,",\"counts_as_proof\":%s",jb(qualified));
    fputs(",\"before\":{\"position\":", f); if (t0.models[0].ok) fprintf(f, "%.17g", t0.models[0].stored); else fputs("null", f);
    fprintf(f, ",\"playing\":%s,\"history\":", t0.playing.read ? jb(t0.playing.value) : "null"); emitHistory(f, h0);
    fputs("},\"after\":{\"position\":", f); if (tOk && t1.models[0].ok) fprintf(f, "%.17g", t1.models[0].stored); else fputs("null", f);
    fprintf(f, ",\"playing\":%s,\"history\":", tOk && t1.playing.read ? jb(t1.playing.value) : "null"); emitHistory(f, h1);
    fprintf(f, "},\"synchronous_vs_queued\":\"%s\",\"host_calls_this_request\":%llu,", observed ? "synchronous(effect_seen_in_this_request)" : "unknown(effect_not_seen_in_this_request)", state.hostCalls - callsBefore); emitLevelMembers(f);
    fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(r.executed));
}

// ── S3 / S4: the part (level-0 MIDI read), the plan, the edit ──
struct PartFrame { mr::ScoreSiblings303 siblings303; mr::Clock16 clock; bool partialExpression = false; mr::PartBinding binding; mr::Cohort cohort; unsigned expressionNotes = 0; bool ok = false; const char* error = "not_read"; uintptr_t partId = 0, partEvent = 0, data = 0; double origin = 0, start = 0, offset = 0, length = 0; unsigned count = 0; uint64_t token = 0, stored = 0, storedContent = 0, content = 0, target = 0; bool timing321=false; };
// What the 15 receipt compares (midi-tick-core.hpp:22-25, 248-263; midi-part-mixed-edit.inc:316-319): the stored event fields and the
// Part origin, in any order. `token` covers more (attribute lists, curve owners, geometry, siblings); a save of the project changes it.
static void storedAs15(PartFrame& pf, const mr::MRow* rows) {
    uint64_t ids = 0, content = 0;
    for (unsigned i = 0; i < pf.count; ++i) {
        const mr::MRow& r = rows[i]; wc::Fnv h;
        h.add(r.kind); h.add(r.channel); h.add(r.word); h.add(r.norm); h.add(r.releaseNorm); h.add(r.releaseByte);
        h.add(r.local); h.add(r.length); h.add(r.hasLength); h.add(r.expression); h.add(r.muted);
        content += h.h; h.add(r.id); ids += h.h;
    }
    wc::Fnv a; a.add(pf.count); a.add(content);
    if (pf.siblings303.count) { a.add(pf.siblings303.count); a.add(pf.siblings303.objects.h); }
    pf.storedContent = a.h; a.add(ids); a.add(pf.origin); pf.stored = a.h;
}
static mr::Rows frameRows[2];   // [0] before, [1] after / now
static PartFrame frames[2];
static mr::ScoreFrame305 scoreCapture305[2];
static void readPart(PartFrame& pf, mr::Rows& out, uintptr_t partId, const Registry& g, bool forUndo, bool score303=false, mr::ScoreFrame305* capture305=nullptr) {
    using namespace mr;
    rc::resetInPlace(pf); pf.partId = partId;
    QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&t0);
    verdictCount = 0; identityMismatch = false; identityWhy = nullptr; rowCount = 0;
    if (!pinsOk()) { pf.error = pinFailure; return; }
    readDirectory(dir, const_cast<Registry&>(g));
    if (!dir.ok) { pf.error = dir.error; return; }
    int at = -1;
    for (unsigned k = 0; k < dir.partCount && k < kMaxDirParts; ++k) if (dir.parts[k].pe + 0x20 == partId) { at = static_cast<int>(k); break; }
    if (at < 0) { pf.error = "part_not_found_in_listed_root_tracks"; return; }
    const DirPart& dp = dir.parts[at];
    if (dp.track>=dir.trackCount) { pf.error = "part_track_owner_not_listed"; return; }
    const auto* layerOwner204 = mr::boundLayer204(dir.tracks[dp.track].classPin);
    if (layerOwner204 && !layerOwner204->createOpen()) { pf.error = "layer_midi_part_writes_unconfirmed_on_build"; return; }
    if (!dp.geometry) { pf.error = "part_geometry_unreadable"; return; }
    static PartRead pr; rc::resetInPlace(pr); pr.id = partId;
    if (dp.data == 0) { pf.error = "part_data_unavailable"; return; }
    // A preceding lyrics=audit / strum=audit request never changes this scope.
    lyricRowCount = 0; lyricOn = false; wantStrum = false; strumOn = false;
    if (&out == &frameRows[0] || &out == &frameRows[1]) beginDetails(&out == &frameRows[1]);
    else { attrChecked = false; attrPinsWhy = nullptr; wantDetails = false; }   // preserve the after payload pool when checking an automatic rollback
    if (score303) {
        ScoreView301 adjacent303{};
        adjacent303.siblings303=true;
        if (capture305) { capture305->begin(); adjacent303.observed305=capture305; }
        readEvents(pr,dp,0,{},nullptr,&adjacent303);
        pf.siblings303=pr.siblings303;
    } else readEvents(pr, dp, 0);
    if (!pr.error && !identityMismatch) validateCohortData(dir);
    if (identityMismatch) { pf.error = identityWhy ? identityWhy : "midi_read_identity_mismatch"; return; }
    if (pr.error) { pf.error = pr.error; return; }
    pf.partEvent = dp.pe; pf.data = dp.data; pf.count = pr.count;
    clockOf(dp, pf.clock);
    if (!pf.clock.stored()) { tbr::resetTimeBase(); tbr::readTimeBase(g.activeRoot); clockOf(dp, pf.clock); }   // ticks through the tempo map as it is now
    if (pf.clock.why) { pf.error = pf.clock.why; return; }
    pf.origin = pf.clock.origin;
    getCohort(pf.cohort, pf.data, dir); pf.expressionNotes = pr.expressionNotes;
    pf.start = dp.start; pf.offset = dp.offset; pf.length = dp.length;
    pf.partialExpression = false;
    if (!out.copy(midiRows() + pr.firstRow, pr.count)) { pf.error = host16_rows::kNoMemory; return; }
    lengthDomains(&out[0], pf.count, pf.clock);
    for (unsigned i = 0; i < pr.count; ++i) {
        if (out[i].expression && expr::timingCheck(out[i])) pf.partialExpression = true;
    }
    pf.error = contentToken(partId, pf.data, pf.start, pf.offset, pf.length, out, pf.count, pf.token);
    if (!pf.error && pf.siblings303.count) pf.siblings303.bind(pf.token);
    pf.content=pf.token;
    if (!pf.error) pf.error=bindPart(dir,pf.partId,pf.data,pf.binding,pf.token,forUndo);
    if (!pf.error && pf.cohort.complete && !pf.partialExpression)
        pf.target=targetToken(pf.binding,pf.clock,pf.content);
    storedAs15(pf, out);
    pf.ok = !pf.error;
}
// Only for an existing-note timing request. Do not change the public Part
// token, shared-copy contract or the generic witness used by NE leaf edits.
static bool promoteTiming321(PartFrame& pf, mr::Rows& rows) {
    if (!pf.partialExpression) return true;
    namespace ex = mr::expr;
    static ex::Census tree;
    static host16_rows::Table<mr::ExpressionSnapshot> snapshots;
    snapshots.restart();
    if (!snapshots.room(pf.count)) { pf.error=host16_rows::kNoMemory; return false; }
    tree.restart();
    const ex::Native mem;
    for (unsigned i=0; i<pf.count; ++i) {
        const auto& r=rows[i];
        snapshots[i]=mr::ExpressionSnapshot{};
        if (r.kind!=midi_tick::Note || !r.expression || !r.expressionOwner ||
            r.nested.complete || r.nested.nodes || !r.nested.why ||
            strcmp(r.nested.why,"note_expression_list_class_unverified") ||
            !mem.object(r.expressionOwner) ||
            !mem.is(r.expressionOwner,0,ex::providerVt252,ex::provider252)) continue;
        const unsigned first=tree.count;
        const auto observed=ex::readProvider252(mem,r.expressionOwner,&tree,r.id);
        // A repeated child/list ID invalidates the original owner's evidence too.
        // Never publish a partially indexed census. Ordinary rows stay usable.
        if (tree.why) return true;
        if (!observed.complete || observed.why || !observed.provider252Seen ||
            !observed.nxp252Seen || !observed.nodes || observed.nodes!=tree.count-first) continue;
        bool owned=true;
        for (unsigned j=first; j<tree.count && owned; ++j) {
            const auto& p=tree.points[j];
            owned=p.note==r.id && (p.kind==ex::Kind::Stream ?
                p.parent==-1 && p.streamDirect273!=~0u :
                p.kind==ex::Kind::Change && p.parent>=0 &&
                static_cast<unsigned>(p.parent)>=first && static_cast<unsigned>(p.parent)<j &&
                tree.points[p.parent].kind==ex::Kind::Stream);
        }
        if (owned) snapshots[i]=observed;
    }
    bool partial=false;
    for (unsigned i=0; i<pf.count; ++i) {
        auto& r=rows[i];
        if (snapshots[i].complete && snapshots[i].provider252Seen) {
            // Re-read the owning note, its event links and all typed children.
            // The same check is used before each setter and before Submit.
            r.nested=snapshots[i];
            if (!mr::unchanged(r,pf.data,r.previous,r.next)) {
                pf.error="event_changed_during_read"; return false;
            }
        }
        if (r.expression && ex::timingCheck(r)) partial=true;
    }
    pf.partialExpression=partial;
    return true;
}

static bool guardedPart(PartFrame& pf, mr::Rows& out, uintptr_t partId, const Registry& g, bool forUndo=false, bool score303=false, mr::ScoreFrame305* capture305=nullptr, bool timing321=false) {
    auto body = [&] { NativeRegionCacheScope regions; readPart(pf, out, partId, g, forUndo, score303, capture305);
        pf.timing321=timing321;
        if (pf.ok && timing321 && !promoteTiming321(pf,out)) pf.ok=false;
    };
    if (!H16_GUARD(body, "host16_write_part_read")) { rc::resetInPlace(pf); pf.error = "read_chain_guarded_read_fault"; return false; }
    if (mr::identityMismatch) latch("midi_read", pf.error);
    return pf.ok;
}

struct EditReq { uintptr_t part = 0, root = 0, expectedWindow = 0; uint64_t expectedPart = 0, expectedHistory = 0, context29 = 0, rowSignature = 0; bool hasPart = false, hasHistory = false; size_t count = 0; const char* error = nullptr;
    uint64_t expectedTarget = 0;   // opt-in for plan/apply only, never SMF or Undo
    const char* (*smfTimeCheck)(bool beforeSubmit) = nullptr;  // SMF import only, never set from wire data
};
static host16_rows::Table<wc::Row> reqRows;
static bool timingRequest321(const EditReq& e) {
    if (e.smfTimeCheck) return false;
    for (size_t i=0;i<e.count;++i) {
        const auto& row=reqRows[i];
        if (row.op==wc::RowOp::ModifyNote && (row.hasTick || row.hasLength)) return true;
    }
    return false;
}
// HWND is a narrowing pin only, never a UI target or proof of controller ownership.
// During qualification independently establish the unique Project window and no
// other editor/undo surface. A background edit itself needs no foreground window.
struct MidiFocus {
    uintptr_t window=0, focus=0;
    bool operator==(const MidiFocus& b) const { return window && window==b.window && focus && focus==b.focus; }
};
static MidiFocus midiFocus() {
    GUITHREADINFO ui{}; ui.cbSize=sizeof(ui);
    DWORD pid=0;
    const auto e=threadEvidence();
    if (!e.isInitThread || e.visible!=1 || e.disabledVisible ||
        !GetGUIThreadInfo(e.thread,&ui) || !ui.hwndActive || !ui.hwndFocus || ui.hwndCapture || ui.hwndCaret ||
        ui.hwndActive!=GetForegroundWindow() || GetAncestor(ui.hwndFocus,GA_ROOT)!=ui.hwndActive ||
        GetWindowThreadProcessId(ui.hwndActive,&pid)!=e.thread || pid!=GetCurrentProcessId()) return {};
    return {reinterpret_cast<uintptr_t>(ui.hwndActive),reinterpret_cast<uintptr_t>(ui.hwndFocus)};
}
static void emitMidiFocus(FILE* f, const MidiFocus& ui) {
    fputs(",\"midi_undo_focus\":{\"hwnd\":",f);
    if (ui.window) fprintf(f,"\"%llx\",\"focus\":\"%llx\"",static_cast<unsigned long long>(ui.window),static_cast<unsigned long long>(ui.focus));
    else fputs("null,\"focus\":null",f);
    fputs(",\"project_mapping_verified\":false}",f);
}
static bool midiWindowPin(const char* args, uintptr_t& window) {
    const char* p=nullptr; size_t n=0; int count=0;
    wc::sectionValue(args,"expected_project_hwnd",p,n,count);
    uint64_t token=0; window=0;
    if (!count) return true;
    if (count!=1 || !argHex(args,"expected_project_hwnd",token) || !token) return false;
    window=static_cast<uintptr_t>(token); return true;
}
static bool parseEdit(const char* args, EditReq& e, bool apply) {
    rc::resetInPlace(e); for (auto& x : frameRows) x.restart(); mr::midiRows().restart(); mr::restartCohorts();
    static const char* const keys[] = {"part", "expected_root", "expected_part", "expected_history", "rows", "expected_project_hwnd", "expected_target", "expected_observation", "expected_edit_context"};
    if (!midiWindowPin(args,e.expectedWindow)) { e.error="expected_project_hwnd_must_be_one_nonzero_hex_token"; return false; }
    if (!wc::onlyKeys(args, keys, apply ? 9 : 7)) { e.error = "unknown_section_in_edit_request"; return false; }
    uint64_t v = 0;
    if (!argHex(args, "part", v) || !v) { e.error = "part_id_hex_required"; return false; } e.part = static_cast<uintptr_t>(v);
    if (!argHex(args, "expected_root", v) || !v) { e.error = "expected_root_required"; return false; } e.root = static_cast<uintptr_t>(v);
    e.hasPart = argHex(args, "expected_part", e.expectedPart); e.hasHistory = argHex(args, "expected_history", e.expectedHistory);
    const char* pv = nullptr; size_t pn = 0; int pc = 0;
    if (apply) {
        wc::sectionValue(args,"expected_edit_context",pv,pn,pc);
        if (pc && (pc!=1 || pn!=16 || !argHex(args,"expected_edit_context",e.context29) || !e.context29)) {
            e.error="one_nonzero_edit_context_required_when_supplied"; return false;
        }
    }
    wc::sectionValue(args, "expected_part", pv, pn, pc);
    if (pc && !e.hasPart) { e.error = "expected_part_must_be_one_hex_token"; return false; }
    wc::sectionValue(args, "expected_history", pv, pn, pc);
    if (pc && !e.hasHistory) { e.error = "expected_history_must_be_one_hex_token"; return false; }
    if (apply && (!e.hasPart || !e.hasHistory)) { e.error = "expected_part_and_expected_history_tokens_required(plan_16_midi_edit_gives_them)"; return false; }
    wc::sectionValue(args,"expected_target",pv,pn,pc);
    if (pc) {
        if (pc!=1 || pn!=16 || !argHex(args,"expected_target",e.expectedTarget) || !e.expectedTarget) {
            e.error="one_nonzero_expected_target_required_when_supplied"; return false;
        }
        if (!e.hasPart || !e.expectedPart || !wc::sectionValue(args,"expected_part",pv,pn,pc) || pn!=16 ||
            (apply && (!e.expectedHistory || !e.context29 || !wc::sectionValue(args,"expected_history",pv,pn,pc) || pn!=16))) {
            e.error="shared_follow_requires_original_part_and_apply_history_and_edit_context"; return false;
        }
    }
    const char* s = nullptr; size_t n = 0; int count = 0;
    if (!wc::sectionValue(args, "rows", s, n, count)) { e.error = "rows_required_once"; return false; }
    if (const char* why = wc::parseRows(s, n, reqRows, e.count)) { e.error = why; return false; }
    wc::Fnv rows; rows.bytes(s,n); e.rowSignature=rows.h;
    return true;
}
// Resolution of the rows against the before frame: target exists with the right kind; the stage the request needs.
static wc::IdIndex beforeById;
struct Resolved { const mr::MRow* target = nullptr; mr::MRow inserted; bool cc = false; double startSeconds = 0, lengthSeconds = 0; bool timed = false; };
static host16_rows::Table<Resolved> resolved;
#include "host16_midi_delete.inc"
static const char* resolveRows(const EditReq& e, const PartFrame& pf, const mr::MRow* rows, unsigned& stage, unsigned& deletes, unsigned& inserts) {
    namespace mt = midi_tick;
    bool anyCC = false; deletes = inserts = 0; deleteTies = DeleteTies{};
    if (pf.count > mr::kMaxPartEvents || e.count > wc::kMaxRows) return "verification_read_bound";
    resolved.restart(); if (!resolved.room(e.count)) return host16_rows::kNoMemory;
    beforeById.clear();
    for (unsigned i = 0; i < pf.count; ++i) if (!beforeById.add(rows[i].id, i)) return "duplicate_event_identity";
    for (size_t i = 0; i < e.count; ++i) {
        wc::Row& r = reqRows[i]; Resolved& x = resolved[i]; rc::resetInPlace(x);
        if (r.inserting()) {
            if (r.hex && !wc::framedSysex(r)) return "bounded_complete_SysEx_message_required";
            ++inserts; x.cc = r.op == wc::RowOp::InsertCC; anyCC = anyCC || r.op != wc::RowOp::InsertNote;
        } else {
            const int pos = beforeById.at(r.id);
            if (pos < 0) return "row_event_not_in_the_part_read";
            x.target = rows + pos;
            const uint8_t kind = x.target->kind;
            x.cc = kind == mt::CC;
            if (kind < mt::Note || kind > mt::SysEx) return "row_event_has_no_qualified_layout";
            if (kind == mt::Note && (r.hasTick || r.hasLength) && x.target->expression) {
                // No-op timing fields do not authorize a setter or impede an
                // independent pitch/velocity edit on an opaque expression.
                if (r.hasTick && pf.clock.asks(r.tick, x.target->local)) r.hasTick = false;
                if (r.hasLength && (!pf.clock.stored() ? std::fabs(pf.clock.span(*x.target) - r.length) <= 1e-6 : x.target->length == r.length)) r.hasLength = false;
                if (r.hasTick || r.hasLength) if (const char* why = mr::lengthDomainWhy(*x.target)) return why;
                if (r.hasTick || r.hasLength) if (const char* why = mr::expr::timingCheck(*x.target)) return why;
            }
            if (r.op == wc::RowOp::ModifyNote && kind != mt::Note) return "n=_row_targets_a_non_note_event";
            if (r.op == wc::RowOp::ModifyCC && kind != mt::CC) return "c=_row_targets_a_non_cc_event";
            if (r.op == wc::RowOp::ModifyFamily) {
                if (kind == mt::PitchBend) r.family = wc::Family::Bend;
                else if (kind == mt::Program) r.family = wc::Family::Program;
                else if (kind == mt::PolyPressure) r.family = wc::Family::Poly;
                else if (kind == mt::Pressure) r.family = wc::Family::Pressure;
                else return "f=_row_requires_program_pressure_pitch_bend_or_poly_pressure";
                if (r.hasNumber && kind != mt::PolyPressure) return "key_is_only_for_poly_pressure";
                if (r.hasValue && kind != mt::PitchBend && r.value > 127) return "family_value_0_to_127_except_14_bit_pitch_bend";
            }
            if (r.op == wc::RowOp::ModifySysex) {
                if (kind != mt::SysEx) return "s=_row_requires_sysex";
                if (r.hex && !wc::framedSysex(r)) return "bounded_complete_SysEx_message_required";
            }
            if (r.hasCurve) {
                if (!mr::canCurve(kind)) return "event_kind_has_no_curve";
                if (!x.target->curveOwner || x.target->curve.shape == wc::Shape::Implicit) return "curve_target_requires_explicit_native_owner_for_undo";
                if (x.target->curveWhy || x.target->curve.shape == wc::Shape::Unknown) return "curve_owner_unverified";
            }
            if (r.op == wc::RowOp::Delete) ++deletes;
            anyCC = anyCC || kind != mt::Note;
        }
        if (!wc::hostRangeOk(r)) return "value_outside_the_host_range_refused_before_any_setter";

        x.timed = r.hasTick || r.hasLength;   // converted by the host once the Part context is there (host16_midi_time16.inc)
    }
    stage = wc::stageOf(reqRows, e.count, anyCC);
    if (deletes) deleteTies = removalTies(e, pf, rows);
    // Plan and apply share the exact post-state bound. A full list can still
    // replace N rows with N inserts, even if an insert precedes a delete.
    if (deletes > pf.count || inserts > mr::kMaxPartEvents - (pf.count + pf.siblings303.count - deletes))
        return "the_readback_could_not_see_every_event(part_read_bound)";
    return nullptr;
}

// ── the receipt of the last verified edit (identity tokens and value copies; no host object retained) ──
struct Receipt {
    bool valid = false; unsigned long long serial = 0; uintptr_t root = 0, part = 0, entry = 0, node = 0, previousEntry = 0, previousNode = 0;
    wchar_t label[96] = {}; uint64_t beforeToken = 0, afterStored = 0; unsigned beforeCount = 0; int modifiedBefore = -1;
    uintptr_t history = 0, impl = 0; unsigned stage = 0, undoCount = 0; unsigned long long epoch = 0;
    PartFrame beforeGeometry;
    uint64_t initialClaim=0, initialEpoch=0;
    MidiFocus editFocus;
    bool follow=false;
};
static bool receiptAtTop(const Receipt& r, const History& h) {
    return receiptHistoryTop(r, h) && r.impl == h.impl && h.undoCount == r.undoCount;
}
static bool midiReceiptGranted(const Receipt& r) {
    return (r.stage==3 || r.stage==4) && granted(3) && granted(r.stage) &&
           r.root==scopeRoot();
}
static bool tickBits(double a, double b);
static bool sameReceiptOwners(const Receipt& r, const PartFrame& pf) {
    if (!r.follow) return true;
    const auto& b=r.beforeGeometry;
    if (!pf.ok || !b.ok || b.partId!=pf.partId || b.data!=pf.data ||
        !b.binding.complete || !pf.cohort.complete) return false;
    // Never relax an automatic rollback. Only a successful, retained receipt
    // may outlive a save/rewrite of Part geometry. The entry, stored events
    // (including IDs) and origin still have to match before Edit > Undo.
    if (!r.valid) return b.binding==pf.binding && b.binding.ownerPath && b.binding.ownerPath==pf.binding.ownerPath;
    const auto& a=b.binding; const auto& z=pf.binding;
    return b.cohort.complete && pf.binding.complete && b.cohort.count==pf.cohort.count &&
           a.track==z.track && a.trackClass==z.trackClass && a.list==z.list && a.ownerList==z.ownerList &&
           a.undoOwnersKnown && z.undoOwnersKnown && a.undoMembers==z.undoMembers && a.undoCheck==z.undoCheck &&
           tickBits(b.origin,pf.origin);
}
static bool undoPartStillCurrent(uintptr_t root, const void* context) {
    const auto& r=*static_cast<const Receipt*>(context);
    if (root != r.root) return false;
    static Registry g; static PartFrame frame; static mr::Rows rows;
    return midiReceiptGranted(r) && guardedRegistry(g) && g.activeRoot == r.root && guardedPart(frame, rows, r.part, g, r.follow && r.valid, r.beforeGeometry.siblings303.count!=0, nullptr, r.beforeGeometry.timing321) &&
           frame.stored == r.afterStored && sameReceiptOwners(r,frame) &&
           freshProject(r.root,ws.scopeEpoch) && midiReceiptGranted(r);
}
static Receipt receipt;
static mr::Rows receiptBefore, nextBefore;   // nextBefore: filled before the submit, so a verified edit never loses its receipt for want of memory

// ── R17-W2: the edit objects through the confirmed route of R16-S8 (broker slot 3 + registry creators, MRoot@152 slot 16) ──
// Production: behind the ONE switch host16_write_confirm::kEditObjectAcquisitionConfirmed (recorded live observations; R19-I:
// editsConfirmed() and acquisitionConfirmed() are the same constant in a release build). Until then:
// edit_object_acquisition_unconfirmed, zero host calls. Every object obtained is counted in a ledger and released on every
// path (the aggregate and the context always; a detached event only when the host did not take it with Add -- after a
// successful Add the host's insert command owns that reference, as on 15).
#ifdef HOST16_WRITE_TEST_CONFIRM
static bool acquisitionConfirmed() { return HOST16_WRITE_TEST_CONFIRM(); }   // offline harness: both sides of the flag
#else
static bool acquisitionConfirmed() { return editsConfirmed(); }
#endif
struct Ledger {
    unsigned aggObtained = 0, aggReleased = 0, ctxObtained = 0, ctxReleased = 0, eventsObtained = 0, eventsAdded = 0, eventsReleased = 0;
    unsigned unreleasable = 0; const char* unreleasableWhy = nullptr;
    bool balanced() const { return aggObtained == aggReleased && ctxObtained == ctxReleased && eventsObtained == eventsAdded + eventsReleased && !unreleasable; }
};
// memory pre-check of the registry entries this request needs (IID and creator), before any lookup call
static const char* registryCheck(bool note, bool cc) {
    for (unsigned i = 0; i < sizeof(wp::kRegs) / sizeof(wp::kRegs[0]); ++i) {
        if ((i == wp::kRegNote && !note) || (i == wp::kRegCC && !cc)) continue;
        const auto& r = wp::kRegs[i];
        unsigned char iid[16] = {}; uintptr_t creator = 0;
        if (!rd(state.base + r.entryRva + wf::kRegIid, iid, sizeof(iid)) || memcmp(iid, r.iid, sizeof(iid))) return "registry_entry_iid_mismatch";
        if (!rdv(state.base + r.entryRva + wf::kRegCreator, creator) || creator != state.base + r.creatorRva) return "registry_entry_creator_mismatch";
    }
    return nullptr;
}

// ── the edit (one request = one mode-0 aggregate = one Submit = one host undo step) ──
struct EditRun {
    bool staged = false, submitted = false, released = false, fault = false; const char* why = nullptr;
    unsigned calls = 0, rowsStaged = 0, conversionCalls = 0, sharedEdges = 0; int32_t modeResult = 0, lastResult = 0, lookupResult = 0; unsigned failedRow = 0;
    Ledger ledger; uintptr_t lastAgg = 0; bool insideRow = false;
    bool coverageObserved = false; mr::Cohort coverage;
    bool rebound=false; mr::PartBinding actual;
};
static EditRun run;
using SetInt = int32_t (*)(void*, void*, int32_t, void*);
using SetTime = int32_t (*)(void*, void*, double, void*);
using ModeFn = int32_t (*)(void*, int32_t);
using AddRemoveFn = int32_t (*)(void*, void*, void*);
using SubmitFn = void (*)(void*, void*, const wchar_t*);
using ReleaseFn = uint32_t (*)(void*);
using LookupFn = int32_t (*)(void*, const void*, void**);
using ContextFn = void* (*)(void*, void*);
static bool modeIsZero(uintptr_t agg) { int32_t m = -1; return rdv(agg + wf::kAggMode, m) && m == 0; }
#include "host16_setter_guard.inc"
static bool callInt(uintptr_t obj, const char* id, void* ctx, int32_t v, void* edit, setter_guard::Fresh fresh = {}) {
    const uintptr_t t = wtarget(obj, id); if (!t) { run.why = "setter_call_gate_refused"; return false; }
    if (obj <= 0x40 || !setter_guard::allowed(obj - 0x40, reinterpret_cast<uintptr_t>(ctx), reinterpret_cast<uintptr_t>(edit), fresh)) {
        run.why = "midi_setter_needs_mode_zero_edit_or_fresh_detached_event"; return false;
    }
    run.lastResult = reinterpret_cast<SetInt>(callAddress(t))(reinterpret_cast<void*>(obj), ctx, v, edit); wcall(); ++run.calls;
    if (run.lastResult != 0) { run.why = "host_setter_rejected"; return false; }
    return true;
}
static bool callTime(uintptr_t obj, const char* id, void* ctx, double s, void* edit, setter_guard::Fresh fresh = {}) {
    const uintptr_t t = wtarget(obj, id); if (!t) { run.why = "time_setter_call_gate_refused"; return false; }
    if (obj <= 0x20 || !setter_guard::allowed(obj - 0x20, reinterpret_cast<uintptr_t>(ctx), reinterpret_cast<uintptr_t>(edit), fresh)) {
        run.why = "midi_setter_needs_mode_zero_edit_or_fresh_detached_event"; return false;
    }
    run.lastResult = reinterpret_cast<SetTime>(callAddress(t))(reinterpret_cast<void*>(obj), ctx, s, edit); wcall(); ++run.calls;
    if (run.lastResult != 0) { run.why = "host_time_setter_rejected"; return false; }
    return true;
}
// broker slot 3 lookup(IID of registry entry `reg`): the object the entry's creator made (counted in the ledger by the caller)
static uintptr_t lookup(unsigned reg) {
    const uintptr_t broker = state.base + calls::facts::kStaticContextRva + wf::kBrokerInContext;
    const uintptr_t t = wtarget(broker, "w.broker.lookup");
    if (!t) { run.why = "broker_lookup_call_gate_refused"; return 0; }
    void* out = nullptr;
    wcall(); ++run.calls; run.lookupResult = reinterpret_cast<LookupFn>(callAddress(t))(reinterpret_cast<void*>(broker), wp::kRegs[reg].iid, &out);
    return reinterpret_cast<uintptr_t>(out);
}
static void releaseAgg(uintptr_t agg) {
    const uintptr_t t = wtarget(agg, "w.agg.release");
    if (!t) { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "aggregate_release_gate_refused"; return; }
    reinterpret_cast<ReleaseFn>(callAddress(t))(reinterpret_cast<void*>(agg)); wcall(); ++run.calls; ++run.ledger.aggReleased; run.released = true;
}
// Only E1T supplies this counter. Count a guarded call before entering
// the host, separately from its normal return and the reference ledger.
struct ParentCallCount {
    unsigned takes=0,takeReturns=0,drops=0,dropReturns=0;
    unsigned attempted() const {return takes+drops;}
    unsigned returned() const {return takeReturns+dropReturns;}
};
static void releaseCtx(uintptr_t ctx, ParentCallCount* parent=nullptr) {
    const uintptr_t t = wtarget(ctx, "w.ctx.release");
    if (!t) { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "context_release_gate_refused"; return; }
    if(parent){++parent->drops;wcall();++run.calls;}
    reinterpret_cast<ReleaseFn>(callAddress(t))(reinterpret_cast<void*>(ctx));
    if(parent)++parent->dropReturns;else {wcall();++run.calls;}
    ++run.ledger.ctxReleased;
}
static void releaseEvent(uintptr_t typed, bool cc) {
    const uintptr_t t = wtarget(typed, cc ? "w.cc.typedRelease" : "w.note.typedRelease");
    if (!t) { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "detached_event_release_gate_refused"; return; }
    reinterpret_cast<ReleaseFn>(callAddress(t))(reinterpret_cast<void*>(typed)); wcall(); ++run.calls; ++run.ledger.eventsReleased;
}
// A plausible class does not transfer a reference when a factory reports failure.
static void unownedObject(const char* error, const char* reason) {
    ++run.ledger.unreleasable; run.ledger.unreleasableWhy=reason;
    run.why=error; run.lastResult=run.lookupResult;
    keptObject("acquisition",reason);
}
// The aggregate: a FRESH PProjectEdit per call (creator 0x27239a0): class PProjectEdit@16, mode 0, no macro, refcount 1.
static uintptr_t acquireAggregate() {
    const uintptr_t agg = lookup(wp::kRegAggregate);
    if (!agg) { if (!run.why) run.why = "edit_aggregate_lookup_returned_null"; return 0; }
    ++run.ledger.aggObtained;
    if (!wgate(agg, "w.agg.setMode", true)) {   // not the class we expect: never called, not even its release (named, counted)
        ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "lookup_returned_a_foreign_class_not_released"; run.why = "edit_aggregate_call_gate_refused"; return 0;
    }
    if (run.lookupResult != 0) { unownedObject("edit_aggregate_lookup_failed","failed_lookup_no_aggregate_transfer"); return 0; }
    uintptr_t macro = 1; uint32_t refs = 0;
    if (!modeIsZero(agg) || !rdv(agg + wf::kAggMacro, macro) || macro || !rdv(agg - wf::kAggPrimaryInIface + wf::kRefCountInPrimary, refs) || refs != 1) {
        unownedObject("edit_aggregate_not_fresh(mode_macro_or_refcount)","aggregate_not_proven_fresh"); return 0;
    }
    return agg;
}
// The part context: MRoot@152 slot 16 (the part's generic interface) -> an addRef'd MEditContext@224.
static uintptr_t acquireContext(uintptr_t root, uintptr_t partId, ParentCallCount* parent=nullptr) {
    const uintptr_t t = wtarget(root, "w.root.context");
    if (!t) { run.why = "part_context_call_gate_refused"; return 0; }
    if(parent){++parent->takes;wcall();++run.calls;}
    const uintptr_t ctx = reinterpret_cast<uintptr_t>(reinterpret_cast<ContextFn>(callAddress(t))(reinterpret_cast<void*>(root), reinterpret_cast<void*>(partId)));
    if(parent)++parent->takeReturns;else {wcall();++run.calls;}
    if (!ctx) { run.why = "part_context_null(the_part_is_not_an_event_of_this_root)"; return 0; }
    ++run.ledger.ctxObtained;
    uintptr_t vt = 0;
    if (!rdv(ctx, vt) || vt != state.base + wf::kEditCtxVtRva || !wgate(ctx, "w.ctx.release", true)) {
        ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "context_of_a_foreign_class_not_released"; run.why = "part_context_class_mismatch"; return 0;
    }
    return ctx;
}
// Only for event edits WITHIN a MIDI part, never a track or marker context.
// The released identity is w.ctx.release @224. The source and its actual data have
// separate identities. Both must match even when several part events share data.
// Same MContext base layout as the r18a marker/part paths, owner slot 26 is memory-only.
static bool midiContextBelongs(uintptr_t ctx, uintptr_t partId, uintptr_t data) {
    if (ctx < 0xe0 || partId < 0x20 || !data) return false;
    const uintptr_t primary = ctx - 0xe0, pe = partId - 0x20;
    uintptr_t evt = 0, owner = 0, attached = 0;
    return wgate(primary, "d.ctx.owner26", false) && rdv(primary + 0x28, evt) && evt == pe &&
           rdv(primary + 0x30, owner) && owner == data && mr::heapObject(pe) && mr::isPartEvent(pe) &&
           rdv(pe + mr::kPeData, attached) && attached == data && mr::heapObject(data) &&
           mr::vtIs(data, 0, mr::kMidiPartVt, mr::kMidiPartClassName, 0);
}
// The project for Submit must be the active MRoot@152 interface (a non-MRoot project sends the entry to the GLOBAL history).
static bool projectIsActiveRoot(uintptr_t project) {
    uintptr_t vt = 0, pvt = 0;
    return freshProject(project, ws.scopeEpoch) && granted(1) && rdv(project, vt) && vt == state.base + wf::kRootIfaceVtRva && rdv(project - wf::kRootIfaceInPrimary, pvt) && pvt == state.base + wf::kRootPrimaryVtRva &&
           wgate(project, "w.root.context", false);
}
#include "host16_midi_boundary.inc"
#include "host16_midi_time16.inc"
#include "host16_midi_stage.inc"
// P433. Included inside wr, after host16_midi_stage.inc. No targets or wire
// operations are registered here. Use stageAndSubmit(..., &history, stage).
namespace artq433 {
namespace layout=host16_part_stretch;
struct Method { uintptr_t ctor; size_t bytes; };
struct Class433 { uintptr_t top,action; const char* name; };
// R12 144450 and 144498; use the precise concrete command, including the
// distinct IActionTarget view on the derived Remove class.
static constexpr Class433 add433={70513264,70513536,".?AVMAddData@Scores@Steinberg@@"};
static constexpr Class433 remove433={70513632,70513904,".?AVMRemoveData@Scores@Steinberg@@"};
struct Stats {
    uintptr_t aggregate,part,alloc,enqueue;
    release381::End tail;
    unsigned made,returned,added,removed,fullPayload;
};
static Stats stats;
static wc::IdIndex owned433;
static bool fail433(const char* why) { run.why=why; return false; }
static bool unowned433(const char* why) {
    ++run.ledger.unreleasable; run.ledger.unreleasableWhy=why;
    return fail433(why);
}
static bool commandClass433(uintptr_t obj,const Class433& t) {
    return obj && obj<=UINTPTR_MAX-64 && mr::heapObject(obj) &&
           mr::vtIs(obj,0,t.top,t.name,0) && mr::vtIs(obj,16,t.action,t.name,16);
}
static const mr::score402::Role* symbol433(uintptr_t obj) {
    using namespace mr::score402;
    if (!obj || obj>UINTPTR_MAX-32 || !mr::heapObject(obj)) return nullptr;
    for (size_t i=firstSymbol424;i<sizeof(roles)/sizeof(roles[0]);++i) {
        const auto& t=roles[i];
        uintptr_t vt=0;
        if (rdv(obj,vt) && vt==state.base+t.key && mr::vtIs(obj,0,t.key,t.name,0)) return &t;
    }
    return nullptr;
}
// An owned primary may use the exact common FObject::release body or its
// separately pinned primary-view jump. Do not take a release from the data
// passed at the wire, nor call one of the secondary-view adjustors.
static uintptr_t releaseTarget433(uintptr_t obj,uintptr_t table,const char* name) {
    const auto* direct=wentry("w.curve.simpleRelease");
    uintptr_t vt=0,target=0;
    if (!direct || direct->thisOffset || direct->slot!=2 || !rdv(obj,vt) || vt!=state.base+table ||
        !vtableAddressOk(vt) || !rdv(vt+2*sizeof(uintptr_t),target)) return 0;
    const calls::CallTarget* use=direct;
    if (target!=state.base+use->targetRva) {
        use=nullptr;
        for (const auto& t:host16::project_profile::kProjectTargets) {
            if (!strcmp(t.id,"p.file.release[FNPath]") && t.bodyRva==direct->bodyRva &&
                t.bodyFnv==direct->bodyFnv && t.thisOffset==0 && t.slot==2 &&
                target==state.base+t.targetRva) { use=&t; break; }
        }
    }
    if (!use) return 0;
    auto row=*use;
    row.rttiClass=name; row.vtableRva=table; row.id="score.attribute.release433";
    return cg::check(state.report.image,state.base,obj,&row,true,Reader{}).ok ? target : 0;
}
static bool references433(uintptr_t obj,uint32_t& count) {
    return rdv(obj+wf::kRefCountInPrimary,count) && count>0;
}
static void drop433(uintptr_t obj,uintptr_t fn) {
    suspendNativeRegionCache();
    wcall(); ++run.calls;
    reinterpret_cast<ReleaseFn>(callAddress(fn))(reinterpret_cast<void*>(obj));
}
// No creation, insertion or mutation. Inspect only this note's validated
// ScAr collection. An identity hit is not a claim about the musical label.
static bool pending441(uintptr_t event) {
    uint8_t ty=0;
    uintptr_t owner=1,previous=1,next=1;
    return mr::scoreKind302(event,ty) && ty==3 &&
           rdv(event+mr::kOwner,owner) && !owner && rdv(event+mr::kPrev,previous) && !previous &&
           rdv(event+mr::kNext,next) && !next;
}
static bool attached433(uintptr_t primary441,uintptr_t attr,bool& found) {
    namespace f=host16::midifeat;
    const mr::FeatMem m{state.base};
    f::Attr a{};
    found=false;
    if (f::findAttr(m,primary441,f::kIdScAr,a)) return false;
    if (!a.found) return true;
    if (!(a.flags&f::kAttrIsObject)) return false;
    const uintptr_t container=static_cast<uintptr_t>(a.value);
    uintptr_t vt=0,items=0;
    if (!m.obj(container) || !rdv(container,vt) || !m.vtable301(vt)) return false;
    if (!((vt==m.base+f::kArrayVt && m.rtti302(vt,f::kArrayName302)) ||
          (vt==m.base+f::kScoreCollection302 && f::scoreCollection302(m,vt,0)))) return false;
    int32_t n=0;
    if (!rdv(container+f::kArrCount,n) || n<0 || static_cast<uint32_t>(n)>f::kMaxScoreAttribs ||
        (n && (!rdv(container+f::kArrItems,items) || !items || (items&7) ||
               items>UINTPTR_MAX-size_t(n)*sizeof(uintptr_t)))) return false;
    for (int32_t i=0;i<n;++i) {
        uintptr_t p=0;
        if (!rdv(items+sizeof(p)*size_t(i),p)) return false;
        if (p==attr) {
            if (found) return false;
            found=true;
        }
    }
    return true;
}
static bool begin(const MidiBoundary& b) {
    stats=Stats{};
    owned433.clear();
    if (!b.current()) return false;
    if (!b.context || !midiContextBelongs(b.context,b.part.partId,b.part.data) ||
        !midiAggregate(b.aggregate) || !release381::readEnd(b.aggregate,stats.tail) || stats.tail.macro)
        return b.refuse("score_attribute_initial_aggregate_or_owner_invalid");
    stats.aggregate=b.aggregate;
    stats.part=b.part.data;
    stats.alloc=midiFixed("fx.curve.alloc");
    stats.enqueue=midiFixed("fx.curve.enqueue");
    return (stats.alloc && stats.enqueue) || b.refuse("score_attribute_allocator_or_queue_unavailable");
}
static bool queued433(const MidiBoundary& b,uintptr_t command,const Class433& type) {
    const auto& old=stats.tail;
    release381::End now{};
    uintptr_t prev=0,link=0,item=0;
    if (!release381::readEnd(b.aggregate,now) || now.count<=0 || now.count-1!=old.count ||
        (old.macro && now.macro!=old.macro) ||
        (old.count && (now.head!=old.head || !rdv(old.tail+layout::kNodeNext,link) || link!=now.tail)) ||
        !rdv(now.tail+0x10,prev) || prev!=old.tail || !rdv(now.tail+layout::kNodeItem,item) ||
        (item!=command && item!=command+16) || !commandClass433(command,type)) return false;
    stats.tail=now;
    return true;
}
// Only freshly made and non-aliased attributes pass fresh=true. The caller
// borrows all others. The command must take its own reference before we drop
// the temporary. No release after ownership is handed to the aggregate.
static bool push441(const MidiBoundary& b,const mr::MRow* note,uintptr_t primary441,
                    uintptr_t attr,bool adding,const Method& method,bool fresh) {
    const auto& type=adding?add433:remove433;
    const auto* symbol=symbol433(attr);
    if (!symbol) return fresh?unowned433("score_attribute_new_symbol_unidentified"):
                             fail433("score_attribute_borrowed_symbol_unidentified");
    bool attached=false;
    if (!primary441 || (note ? note->kind!=midi_tick::Note || note->at!=primary441 :
         !adding || !fresh || !pending441(primary441)) || !attached433(primary441,attr,attached)) {
        if (fresh) return unowned433("score_attribute_origin_ambiguous");
        return fail433("score_attribute_note_membership_unverified");
    }
    if (fresh && (!adding || attached || owned433.at(attr)>=0))
        return unowned433("score_attribute_object_not_exclusively_new");
    if (adding==attached) return fail433("score_attribute_attachment_changed");
    uint32_t refs=0;
    uintptr_t drop=0;
    if (fresh) {
        if (!references433(attr,refs) || refs!=1 ||
            !(drop=releaseTarget433(attr,symbol->key,symbol->name)))
            return unowned433("score_attribute_local_reference_unverified");
        ++stats.made;
    }
    auto abandon=[&](const char* why) {
        if (fresh) {
            drop433(attr,drop); ++stats.returned;
        }
        return fail433(why);
    };
    if (!stats.aggregate || b.aggregate!=stats.aggregate || b.part.data!=stats.part ||
        !method.ctor || method.bytes!=64 ||
        rc::imageClass(state.report.image,method.ctor)!=rc::AddressClass::ImageCode ||
        !stats.alloc || !stats.enqueue)
        return abandon("score_attribute_constructor_or_edit_scope_unavailable");
    if (!b.current(note) || (note ? !commandOwner(*note,b.part.data,b.context,b.aggregate) :
         !pending441(primary441)))
        return abandon(run.why?run.why:"score_attribute_event_or_part_owner_changed");
    if (fresh && !owned433.add(attr,stats.made-1))
        return abandon("score_attribute_ownership_index_unavailable");
    using Allocate=void* (*)(size_t);
    using Construct=void* (*)(void*,void*,void*,void*);
    suspendNativeRegionCache();
    wcall(); ++run.calls;
    void* const mem=reinterpret_cast<Allocate>(callAddress(stats.alloc))(method.bytes);
    if (!mem) return abandon("score_attribute_command_allocation_failed");
    const auto cmd=reinterpret_cast<uintptr_t>(mem);
    if (cmd==attr || cmd==primary441 || cmd==b.part.data || cmd>UINTPTR_MAX-method.bytes || !mr::heapObject(cmd))
        return unowned433("score_attribute_command_storage_unverified");
    // Like the public consumer, use the allocated storage, not the return
    // register, as the command. Verify both command views before transfer.
    wcall(); ++run.calls;
    reinterpret_cast<Construct>(callAddress(method.ctor))(mem,reinterpret_cast<void*>(primary441),
        reinterpret_cast<void*>(b.part.data),reinterpret_cast<void*>(attr));
    if (!commandClass433(cmd,type)) return unowned433("score_attribute_command_identity_unverified");
    uint32_t count=0;
    if (fresh) {
        if (!references433(attr,count) || count!=refs+1 || releaseTarget433(attr,symbol->key,symbol->name)!=drop)
            return unowned433("score_attribute_reference_transfer_unverified");
        drop433(attr,drop); ++stats.returned;
    }
    // Observation only: three distinct owner identities in the final three
    // words. No guessed field roles, no pointer data in replies.
    uintptr_t words[3]={};
    if (rd(cmd+40,words,sizeof(words))) {
        unsigned hits=0;
        for (auto w:words) hits|=w==attr?1u:w==primary441?2u:w==b.part.data?4u:0u;
        if (hits==7) ++stats.fullPayload;
    }
    // queueCommand consumes the reference on entry. Even if a later check
    // fails we must not try to free a command whose ownership was transferred.
    if (!queueCommand(stats.enqueue,b.aggregate,cmd) || !queued433(b,cmd,type))
        return unowned433("score_attribute_queue_transfer_unverified");
    if (adding) ++stats.added; else ++stats.removed;
    ++run.rowsStaged;
    return true;
}
static bool push(const MidiBoundary& b,const mr::MRow& note,uintptr_t attr,bool adding,
                 const Method& method,bool fresh=false) {
    return push441(b,&note,note.at,attr,adding,method,fresh);
}
static bool ready(const MidiBoundary& b) {
    release381::End now{};
    const auto& end=stats.tail;
    return (b.aggregate==stats.aggregate && b.part.data==stats.part &&
            stats.returned==stats.made && end.count>0 &&
            static_cast<unsigned>(end.count)==stats.added+stats.removed &&
            release381::readEnd(b.aggregate,now) && now.macro==end.macro && now.count==end.count &&
            now.head==end.head && now.tail==end.tail) || b.refuse("score_attribute_staging_changed");
}
} // namespace artq433
// Acquire, stage every row on ONE mode-0 aggregate, validate, Submit once, release everything. Inside the caller's guard.
using StageTyped=bool(*)(const MidiBoundary&,size_t,bool);
static void stageAndSubmit(const EditReq& e, const PartFrame& pf, const wchar_t* label, uintptr_t projectInterface, bool needNote, bool needCC, const TransportMemory& original, const History* history=nullptr,StageTyped typedStage=nullptr) {
    rc::resetInPlace(run);
    if (!editsConfirmed()) { run.why = host16_write_confirm::kEditUnconfirmedReason; return; }   // R17-I: before any target is resolved or called
    if (!wbodiesOf(3)) { run.why = "acquisition_body_pin_mismatch"; return; }
    if (const char* why = registryCheck(needNote, needCC)) { run.why = why; return; }
    if (!history || !history->ok || !history->countsComplete || (history->busy && !original.recording.value) || history->root!=projectInterface ||
        history->token!=e.expectedHistory) { run.why="midi_staging_history_required"; return; }
    const auto epoch=ws.scopeEpoch;
    const unsigned stage=typedStage?4u:wc::stageOf(reqRows,e.count,e.count && resolved[0].target && resolved[0].target->kind!=midi_tick::Note);
    if (!live_ui::handoff(projectInterface)) { run.why="ui_changed_before_acquisition"; return; }
    const uintptr_t aggU = acquireAggregate();
    if (!aggU) return;
    run.lastAgg = aggU;
    MidiBoundary boundary{pf,original,*history,epoch,stage,projectInterface,aggU};
    boundary.follow=e.expectedTarget && !e.smfTimeCheck;
    if (!boundary.current()) { releaseAgg(aggU); return; }
    const uintptr_t ctxU = acquireContext(projectInterface, pf.partId);
    auto finish = [&] { releaseCtx(ctxU); releaseAgg(aggU); };   // every path after both were obtained
    if (!ctxU) { releaseAgg(aggU); return; }
    if (!midiContextBelongs(ctxU, pf.partId, pf.data)) { run.why = "context_not_bound_to_requested_midi_part"; finish(); return; }
    boundary.context=ctxU;
    if (!boundary.current()) { finish(); return; }
    void* ctx = reinterpret_cast<void*>(ctxU); void* agg = reinterpret_cast<void*>(aggU);
    const uintptr_t tMode = wtarget(aggU, "w.agg.setMode"), tSubmit = wtarget(aggU, "w.agg.submit"), tAdd = wtarget(aggU, "w.agg.add"), tRemove = wtarget(aggU, "w.agg.remove");
    if (!tMode || !tSubmit || !tAdd || !tRemove) { run.why = "edit_aggregate_call_gate_refused"; finish(); return; }
    run.modeResult = reinterpret_cast<ModeFn>(callAddress(tMode))(agg, 0); wcall(); ++run.calls;
    if (run.modeResult != 0 || !modeIsZero(aggU)) { run.why = "edit_mode_zero_rejected"; finish(); return; }
    if (typedStage) {
        if (!typedStage(boundary,e.count,false)) { finish(); return; }
    } else {
    if (const char* why = midi_time::rows(e, pf, ctxU)) { run.why = why; finish(); return; }
    static wc::IdIndex created; created.clear();
    for (size_t i = 0; i < e.count; ++i) {
        const wc::Row& r = reqRows[i]; Resolved& x = resolved[i]; run.failedRow = static_cast<unsigned>(i); run.insideRow = true;
        const bool cc = x.cc;
        if (!wc::hostRangeOk(r)) { run.why = "value_outside_the_host_range_refused_before_any_setter"; finish(); return; }   // the host does not clamp
        const char* idNumber = cc ? "w.cc.setNumber" : "w.note.setNumber"; const char* idValue = cc ? "w.cc.setValue" : "w.note.setValue";
        const char* idChannel = cc ? "w.cc.setChannel" : "w.note.setChannel"; const char* idStart = cc ? "w.cc.setStart" : "w.note.setStart";
        if (r.op == wc::RowOp::Delete) {
            const uintptr_t generic = x.target->id;   // the event's generic interface (main + 0x20), as 15 passes it
            const char* checkClass = x.target->kind == midi_tick::Note || cc ? idStart : eventTypePin(x.target->kind);
            if (!checkClass || !wgate(generic, checkClass, false)) { run.why = "delete_target_class_refused"; finish(); return; }   // class check of the event (memory)
            if (!setter_guard::mode0(aggU)) { run.why = "aggregate_mode_changed_before_remove"; finish(); return; }
            if (!boundary.current(x.target) || wtarget(aggU,"w.agg.remove")!=tRemove) {
                if (!run.why) boundary.refuse("aggregate_remove_target_changed");
                finish(); return;
            }
            run.lastResult = reinterpret_cast<AddRemoveFn>(callAddress(tRemove))(agg, ctx, reinterpret_cast<void*>(generic)); wcall(); ++run.calls;
            if (run.lastResult != 0) { run.why = "host_remove_rejected"; finish(); return; }
        } else if (!r.inserting()) {
            if (!x.target || !stageStored(r, x, pf.data, ctxU, aggU, boundary)) { finish(); return; }
        } else if (r.op == wc::RowOp::InsertFamily || r.op == wc::RowOp::InsertSysex) {
            if (!stageFamilyInsert(r, x, static_cast<unsigned>(i), pf, ctxU, aggU, tAdd, boundary, created)) { finish(); return; }
        } else {
            if (!boundary.current()) { finish(); return; }
            const uintptr_t typed = lookup(cc ? wp::kRegCC : wp::kRegNote);   // a NEW detached event (the creator returns the @64 view)
            if (!typed) { if (!run.why) run.why = "detached_event_lookup_returned_null"; finish(); return; }
            ++run.ledger.eventsObtained;
            if (run.lookupResult != 0) {
                unownedObject("detached_event_lookup_failed","failed_lookup_no_midi_event_transfer"); finish(); return;
            }
            uintptr_t tvt = 0;
            if (!rdv(typed, tvt) || tvt != state.base + (cc ? wf::kCCTypedVtRva : wf::kNoteTypedVtRva) || !wgate(typed, idNumber, true)) {
                ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "detached_event_of_a_foreign_class_not_released"; run.why = "detached_event_class_mismatch"; finish(); return;
            }
            const uintptr_t generic = typed - 0x40 + 0x20;
            // Pre-qualify before any detached setter: never initialize a live or already queued object.
            const uintptr_t main = typed - 0x40;
            const auto* cls = mr::eventClass(main);
            if (!cls || cls->kind != (cc ? midi_tick::CC : midi_tick::Note) ||
                !setter_guard::claimEvent(main, pf.partEvent, beforeById, created, static_cast<unsigned>(i))) {
                ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "factory_returned_live_or_aliased_event";
                run.why = "detached_event_is_not_fresh"; finish(); return;
            }
            const setter_guard::Fresh fresh{main, aggU};
            // a detached event: initialised before Add, no edit and no history of its own (15 stageInsert)
            bool ok = boundary.current() && callInt(typed, idChannel, nullptr, r.hasChannel ? r.channel : 0, nullptr, fresh) &&   // always: the read compares channel 0 when none is given
                      boundary.current() && callInt(typed, idNumber, nullptr, r.number, nullptr, fresh) &&
                      boundary.current() && callInt(typed, idValue, nullptr, r.value, nullptr, fresh) && boundary.current() && callTime(generic, idStart, ctx, x.startSeconds, nullptr, fresh) &&
                      (cc || (boundary.current() && callTime(generic, "w.note.setLength", ctx, x.lengthSeconds, nullptr, fresh)));
            if (ok && r.hasRelease) ok = boundary.current() && callInt(typed, "d.note.setRelease", nullptr, r.release, nullptr, fresh);
            if (ok && r.hasMute && r.mute) {
                if (!setter_guard::allowed(main, 0, 0, fresh)) { ok = false; run.why = "detached_event_changed_before_mute"; }
                else ok = boundary.current() && muteFreshInsert(r, main, pf);
            }
            if (ok && r.hasCurve) ok = initializeCurve458(r, main, fresh, boundary);
            if (ok) ok = boundary.current() && detachedSnapshot(r, main, pf, x);
            if (ok && wtarget(aggU,"w.agg.add")!=tAdd) ok = boundary.refuse("aggregate_add_target_changed");
            if (ok && !setter_guard::allowed(main, 0, 0, fresh)) { ok = false; run.why = "aggregate_or_detached_event_changed_before_add"; }
            if (ok) {
                run.lastResult = reinterpret_cast<AddRemoveFn>(callAddress(tAdd))(agg, ctx, reinterpret_cast<void*>(typed)); wcall(); ++run.calls;
                if (run.lastResult != 0) { ok = false; run.why = "host_add_rejected"; }
            }
            if (!ok) {
                if (setter_guard::detached(main)) releaseEvent(typed, cc);
                else { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "event_became_attached_or_shared_before_release"; }
                finish(); return;
            }
            ++run.ledger.eventsAdded;   // added: the host's insert command owns the reference now
        }
        if (!modeIsZero(aggU)) { run.why = "aggregate_mode_changed_during_staging"; finish(); return; }
        ++run.rowsStaged; run.insideRow = false;
    }
    }
    run.staged = true;
    // P1: compare every pre-existing event and the part's original owner; reject
    // stale content even if an unrelated sibling changed while staging an insert.
    if (!pristineBeforeSubmit(pf)) { run.why = "staging_changed_a_target_before_submit"; finish(); return; }
    if (!projectIsActiveRoot(projectInterface)) { run.why = "submit_project_is_not_the_active_mroot(would_reach_the_global_history)"; finish(); return; }
    static Registry preRegistry; static History preHistory; static TransportMemory preTransport;
    if (!guardedRegistry(preRegistry) || preRegistry.activeRoot != projectInterface || projectInterface != e.root ||
        !guardedHistory(preHistory, projectInterface) || preHistory.token != e.expectedHistory || !saveBoundaryEqual(*history,preHistory) ||
        !guardedTransportMemory(preTransport, projectInterface)) { run.why = "project_history_or_transport_changed_before_submit"; finish(); return; }
    if (const char* busy = hostBusyReason()) { run.why = busy; finish(); return; }
    // Re-read the bounded part headers, not every event of the project. Detect a hand move to another
    // track, a changed owner list, and peers added, detached or moved after this operation was planned.
    QueryPerformanceCounter(&mr::t0);
    static mr::Directory currentParts;
    mr::readDirectory(currentParts,preRegistry);
    mr::validateCohortData(currentParts);
    if (currentParts.ok) {
        run.coverageObserved=true;
        mr::getCohort(run.coverage,pf.data,currentParts);
    }
    mr::PartBinding currentBinding;
    if (mr::identityMismatch || !mr::snapshotBinding(currentParts,pf.partId,pf.data,currentBinding,e.expectedTarget!=0) ||
        pf.cohort.complete!=run.coverage.complete) {
        run.why = "midi_part_owner_or_visible_shared_binding_changed_before_submit"; finish(); return; }
    if (!(pf.binding == currentBinding)) {
        // Only the other members may differ. The whole event list, its data,
        // the current Part and its geometry passed pristineBeforeSubmit above.
        // No retargeting by index, new context, second aggregate or extra walk.
        if (!e.expectedTarget || e.smfTimeCheck || !run.coverage.complete ||
            !currentBinding.complete || !pf.binding.complete || !pf.binding.ownerPath ||
            pf.binding.ownerPath!=currentBinding.ownerPath ||
            pf.binding.track!=currentBinding.track || pf.binding.list!=currentBinding.list ||
            pf.binding.ownerList!=currentBinding.ownerList || pf.binding.trackClass!=currentBinding.trackClass ||
            mr::targetToken(currentBinding,pf.clock,pf.content)!=e.expectedTarget) {
            run.why = "midi_part_owner_or_visible_shared_binding_changed_before_submit"; finish(); return;
        }
        run.rebound=true; run.actual=currentBinding;
    }
    if (epoch!=state.scopeEpoch || !editScope(stage,original,preHistory,Take::Serve)) { run.why = "scope_or_transport_changed_during_midi_staging"; finish(); return; }
    if (!granted(stage) ||
        state.hostFault || state.latched || state.processLatched || !modeIsZero(aggU)) { run.why = "write_grant_or_edit_mode_changed_before_submit"; finish(); return; }
    if (!boundary.current() || wtarget(aggU, "w.agg.submit") != tSubmit ||
        wtarget(ctxU, "w.ctx.release") == 0 || wtarget(aggU, "w.agg.release") == 0) {
        if (!run.why) boundary.refuse("midi_context_or_submit_target_changed_during_staging");
        finish(); return;
    }
    if (e.smfTimeCheck) {
        if (const char* why=e.smfTimeCheck(true)) { run.why=why; finish(); return; }
    }
    if (typedStage && !typedStage(boundary,e.count,true)) { finish(); return; }
    if (!live_ui::unchangedInitial(preHistory) || !live_ui::handoff(projectInterface)) { run.why="ui_changed_before_submit"; finish(); return; }
    if (live_ui::first.active) { live_ui::first.submitted=true; live_ui::first.observed=false; }
    run.submitted = true; wcall(); ++run.calls;
    reinterpret_cast<SubmitFn>(callAddress(tSubmit))(agg, reinterpret_cast<void*>(projectInterface), label);
    finish();   // Submit does not release the aggregate (R16-S8): released here, as is the context
}
static void emitLedger(FILE* f) {
    const Ledger& l = run.ledger;
    fprintf(f, "\"objects\":{\"aggregate_obtained\":%u,\"aggregate_released\":%u,\"context_obtained\":%u,\"context_released\":%u,\"events_obtained\":%u,\"events_added_host_owned\":%u,\"events_released\":%u,\"unreleasable\":%u,\"unreleasable_why\":",
            l.aggObtained, l.aggReleased, l.ctxObtained, l.ctxReleased, l.eventsObtained, l.eventsAdded, l.eventsReleased, l.unreleasable);
    js(f, l.unreleasableWhy); fprintf(f, ",\"balanced\":%s}", jb(l.balanced()));
}
// Verification: the after frame equals the before frame with exactly the requested changes (stored ticks, values).
// R19-I (duty 6): ticksExact / newIds as the 15 verdict (midi-tick-core.hpp verify): exact = bit-equal stored ticks of every
// changed / inserted event; new ids = the after frame's events that did not exist before, in part order.
// Copy only the first differing existing event before a possible native Undo.
// No pointers to event objects, host reads, conversions or extra verification.
struct MidiDifference {
    const char* field = nullptr;
    int request = -1;
    uint64_t id = 0;
    double expected = NAN, actual = NAN, beforeStart = 0, expectedStart = 0, actualStart = 0;
    double beforeLength = 0, expectedLength = 0, actualLength = 0;
    bool releaseMismatch306 = false;
    int beforeOff306 = -1, expectedOff306 = -1, actualOff306 = -1;
    double beforeNorm306 = NAN, expectedNorm306 = NAN, actualNorm306 = NAN;
    bool periodic = false, note = false;
    double period = 1, origin = 0, setterSeconds = NAN;
    void record(const char* key, double wanted = NAN, double seen = NAN) {
        field = key; expected = wanted; actual = seen;
    }
    void capture(int index, const mr::MRow& was, const mr::MRow& want, const mr::MRow& got,
                 const mr::Clock16& clock, double seconds) {
        request = index; id = was.id;
        origin = clock.origin; periodic = clock.periodic; period = clock.period;
        beforeStart = was.local; expectedStart = want.local; actualStart = got.local;
        note = was.hasLength && got.hasLength;
        // A simultaneous pitch error may be reported first. Preserve both
        // representations before the bridge attempts its ordinary Undo.
        releaseMismatch306 = note && (want.releaseByte!=got.releaseByte ||
            memcmp(&want.releaseNorm,&got.releaseNorm,sizeof(want.releaseNorm))!=0);
        if (releaseMismatch306) {
            beforeOff306=was.releaseByte; expectedOff306=want.releaseByte; actualOff306=got.releaseByte;
            beforeNorm306=was.releaseNorm; expectedNorm306=want.releaseNorm; actualNorm306=got.releaseNorm;
        }
        beforeLength = was.length; expectedLength = want.length; actualLength = got.length;
        setterSeconds = seconds;
    }
    static void number(FILE* f, double x) {
        if (std::isfinite(x)) fprintf(f, "%.17g", x); else fputs("null", f);
    }
    void emit(FILE* f) const {
        fprintf(f, ",\"first_difference\":{\"phase\":\"after_submit_before_rollback\",\"event_id\":\"%llx\",\"request_index\":",
                static_cast<unsigned long long>(id));
        if (request < 0) fputs("null", f); else fprintf(f, "%d", request);
        // Non-numeric payloads and opaque owner identities deliberately have null scalar values.
        fprintf(f, ",\"field\":\"%s\",\"expected\":", field); number(f, expected);
        fputs(",\"actual\":", f); number(f, actual);
        fputs(",\"content_origin_tick\":", f); number(f, origin);
        fprintf(f, ",\"storage_unit\":\"%s\"", periodic ? "period" : "tick");
        if (periodic) { fputs(",\"period_seconds\":", f); number(f, period); }
        if (std::isfinite(setterSeconds)) { fputs(",\"setter_project_seconds\":", f); number(f, setterSeconds); }
        fputs(",\"before_local\":", f); number(f, beforeStart);
        fputs(",\"expected_local\":", f); number(f, expectedStart);
        fputs(",\"actual_local\":", f); number(f, actualStart);
        if (!periodic) {
            fputs(",\"expected_project_tick\":", f); number(f, origin + expectedStart);
            fputs(",\"actual_project_tick\":", f); number(f, origin + actualStart);
        }
        if (note) {
            fputs(",\"before_length\":", f); number(f, beforeLength);
            fputs(",\"expected_length\":", f); number(f, expectedLength);
            fputs(",\"actual_length\":", f); number(f, actualLength);
            if (releaseMismatch306) {
                fprintf(f,",\"before_release_byte\":%d,\"expected_release_byte\":%d,\"actual_release_byte\":%d",
                        beforeOff306,expectedOff306,actualOff306);
                fputs(",\"before_release_normalized\":", f); number(f,beforeNorm306);
                fputs(",\"expected_release_normalized\":", f); number(f,expectedNorm306);
                fputs(",\"actual_release_normalized\":", f); number(f,actualNorm306);
            }
        }
        fputc('}', f);
    }
};

constexpr unsigned kMidiPrefix458 = 256;
struct MidiTail458 {
    unsigned count = 0;
    unsigned indices[kMidiPrefix458]{};
    void note(unsigned index) {
        if (index < kMidiPrefix458) return;
        if (count < kMidiPrefix458) indices[count] = index;
        ++count;
    }
};
struct Verdict { MidiTail458 tail458; bool ok = false; const char* why = nullptr; unsigned inserted = 0, deleted = 0, changed = 0; bool ticksExact = true; unsigned newCount = 0; MidiDifference first; unsigned lyricsMoved305=0, lyricsDeleted305=0; bool details420=false; };
static host16_rows::Table<uintptr_t> newIds;
static bool tickBits(double a, double b) { return !memcmp(&a, &b, sizeof(a)); }
static bool ticksExactOf(const mr::MRow& want, const mr::MRow& got) { return tickBits(want.local, got.local) && (!want.hasLength || tickBits(want.length, got.length)); }
#include "host16_midi_verify.inc"
static bool sameLabel(const Entry& e, const wchar_t* label) { return e.label.ok && !e.label.truncated && !wcscmp(e.label.text, label); }

namespace fold16 { static void confirmSubmit222(const History&,const History&,const wchar_t*,bool,bool=false); }

// The Edit>Undo of our own top entry (S2 route), with readback. Used by apply (no partial write) and undo.
// R19-I (R18-E item 3): the last few replaced receipts. One of them is used only when its own entry is the history top again
// (the later steps were undone); every check of the current receipt then applies to it. The current receipt's rule is 15's.
constexpr unsigned kKeptReceipts = 4;
struct KeptReceipt { Receipt r; mr::Rows before; };
static auto& retainedList() { static KeptReceipt values[kKeptReceipts]; return values; } static unsigned keptNext = 0;
static void keepReceipt() {
    KeptReceipt& k = retainedList()[keptNext++ % kKeptReceipts]; k.r = receipt;
    k.before.swap(receiptBefore);   // the caller replaces receiptBefore next
}
static KeptReceipt* keptReceipt(unsigned long long serial) { for (auto& k : retainedList()) if (k.r.valid && k.r.serial == serial) return &k; return nullptr; }
struct UndoRun { const char* exactWhy = nullptr; bool tokenChanged = false; bool allRead = false; const char* after = nullptr; bool ran = false, executed = false, restoredExact = false, restoredContent = false, historyBack = false, takeover = false, restoredObserved = false; CmdRun cmd; const char* why = nullptr; };
static UndoRun undoRun;
// Neither storedAs15 hash covers nested expression values. Only check a weak
// match. Reuse the two private captures and match by actual note, not by row
// ordinal or projection252. The native Undo has already been issued.
static bool samePromoted321(const PartFrame& oldFrame, const mr::MRow* oldRows,
                            const PartFrame& liveFrame, const mr::MRow* liveRows) {
    static wc::IdIndex promoted;
    promoted.clear();
    unsigned currentCount = 0, oldCount = 0;
    for (unsigned i=0; i<liveFrame.count; ++i) {
        const auto& r=liveRows[i];
        if (!r.nested.provider252Seen) continue;
        if (!promoted.add(r.id,i)) return false;
        ++currentCount;
    }
    for (unsigned i=0; i<oldFrame.count; ++i) {
        const auto& b=oldRows[i];
        if (!b.nested.provider252Seen) continue;
        const int pos=promoted.at(b.id);
        if (pos<0) return false;
        const auto& a=liveRows[pos];
        if (a.expressionOwner!=b.expressionOwner || !a.nested.complete || !b.nested.complete ||
            !a.nested.nxp252Seen || !b.nested.nxp252Seen || !mr::expr::same(b.nested,a.nested)) return false;
        ++oldCount;
    }
    return oldCount==currentCount;
}
static void undoOwn(const Registry& g, const Receipt& rcpt, const PartFrame& before, const mr::MRow* beforeRows, History& after, PartFrame& now, mr::Rows& nowRows, const History* retained = nullptr, const TransportMemory* play = nullptr) {
    rc::resetInPlace(undoRun); rc::resetInPlace(after); rc::resetInPlace(now);
    if (!editsConfirmed()) { undoRun.why = host16_write_confirm::kEditUnconfirmedReason; return; }   // R17-I: S3 / S4 undo route
    static History snapshot;
    if (!retained && !guardedHistory(snapshot, g.activeRoot)) { undoRun.why = "history_unavailable"; return; }
    const auto& current = retained ? *retained : snapshot;
    if (!midiReceiptGranted(rcpt) || !freshProject(g.activeRoot,ws.scopeEpoch) || !receiptAtTop(rcpt, current)) {
        undoRun.why = "our_entry_is_not_the_history_top(another_edit_came_after)"; return;
    }
    static Cmd c;
    bool gated = false;
    if (!live_ui::handoff(g.activeRoot)) { undoRun.takeover=true; undoRun.why="ui_changed_before_undo"; return; }
    const CommandSubject partCheck{undoPartStillCurrent, &rcpt, "part_changed_before_undo_execute"};
    auto body = [&] { NativeRegionCacheScope regions; gated = commandService(c); if (gated) runCommand(c, "Edit", "Undo", undoRun.cmd, g.activeRoot, &current, play, nullptr, (rcpt.valid || rcpt.follow) ? &partCheck : nullptr); };   // checked shared scope also applies to a rollback of this opt-in edit
    if (!H16_GUARD(body, "host16_write_undo")) { undoRun.ran = undoRun.cmd.ran; state.hostFault = true; latch("w3_undo", "read_chain_guarded_fault_during_host_call"); undoRun.why = "read_chain_guarded_fault_during_host_call"; return; }
    undoRun.ran = gated; undoRun.executed = undoRun.cmd.executed;
    if (!gated) { undoRun.why = c.why; return; }
    if (!undoRun.cmd.executed) {
        undoRun.why=!midiReceiptGranted(rcpt) ? "midi_receipt_stage_or_project_changed_before_execute" : undoRun.cmd.why;
        return;
    }
    ++ws.undosExecuted;
    static Registry live;
    if (!guardedRegistry(live) || live.activeRoot != g.activeRoot || undoRun.cmd.epoch != state.scopeEpoch) {
        undoRun.takeover=true; undoRun.why = "command_active_project_changed_after_execute"; return;
    }
    const bool h = guardedHistory(after, live.activeRoot);
    undoRun.historyBack = h && confirmMove(undoRun.cmd, current, after, true, false) && after.top.entry == rcpt.previousEntry &&
        after.top.node == rcpt.previousNode && after.redo.entry == rcpt.entry && after.redo.node == rcpt.node;
    const bool p = guardedPart(now, nowRows, rcpt.part, live, rcpt.follow && rcpt.valid, rcpt.beforeGeometry.siblings303.count!=0, nullptr, rcpt.beforeGeometry.timing321) && freshProject(live.activeRoot, undoRun.cmd.epoch);
    // The command can invoke a UI callback even when the native history move succeeds. What changed around a finished undo is told
    // beside ok, as `after_undo`; it is no proof for a higher level, and it does not make the undo undone.
    undoRun.after = !h ? "history_not_read" : !live_ui::handoff(g.activeRoot) ? "user_or_transport_changed" : !midiReceiptGranted(rcpt) ? "write_level_not_held" :
        !play || !editScope(rcpt.stage,*play,after,Take::Refuse) ? "history_busy_or_session_changed" : nullptr;
    undoRun.allRead = p && !before.partialExpression && !now.partialExpression;
    undoRun.restoredExact = undoRun.allRead && framesEqualExact(before, beforeRows, now, nowRows);
    const bool strong321 = p && (undoRun.restoredExact || framesEqualContent(before, beforeRows, now, nowRows));
    const bool weak321 = p && !strong321 && (before.stored == now.stored || before.storedContent == now.storedContent);
    const bool uncertain321 = weak321 && before.timing321 && !samePromoted321(before, beforeRows, now, nowRows);
    if (uncertain321) undoRun.allRead = false; // both public receipts emit this as expression_children_verified
    undoRun.restoredObserved = strong321 || (weak321 && !uncertain321);
    undoRun.restoredContent = undoRun.restoredObserved && sameReceiptOwners(rcpt,now);
    if (undoRun.restoredContent && !undoRun.restoredExact) undoRun.exactWhy = notExactWhy(before, beforeRows, now, nowRows, undoRun.allRead);
    undoRun.tokenChanged = undoRun.restoredExact && before.token != now.token;
    if (undoRun.historyBack && undoRun.restoredContent) {
        if (Owned* o = ownedEntry(current, current.top)) o->undoWitness = after.token;
    }
    if (!undoRun.historyBack) undoRun.why = "history_not_back_at_the_previous_entry";
    else if (uncertain321) undoRun.why = "timing_expression_restore_unconfirmed_do_not_replay";
    else if (!undoRun.restoredContent) undoRun.why = "part_not_restored_to_the_prior_state";
}

static void emitRows(FILE* f, const PartFrame& pf, const mr::MRow* rows, unsigned limit) {
    namespace mt = midi_tick;
    fputc('[', f);
    for (unsigned i = 0; i < pf.count && i < limit; ++i) {
        const mr::MRow& r = rows[i];
        if (i) fputc(',', f);
        mr::emitDetail(f, r, pf.clock.stored() ? r.local : pf.clock.at(r.local) - pf.origin, pf.clock.span(r));
    }
    fputc(']', f);
    if (pf.count > limit) fprintf(f, ",\"rows_capped_at\":%u", limit);
}
// Only rows changed or added beyond the usual 256-row prefix. They are
// details already observed by verify(), never an echo of requested values.
// Keep the original prefix and rows_capped_at for old clients.
static void emitMidiTail458(FILE* f, const PartFrame& pf, const mr::MRow* rows, const Verdict& v) {
    const auto& tail = v.tail458;
    if (!tail.count || tail.count > kMidiPrefix458) return;
    for (unsigned i = 0; i < tail.count; ++i)
        if (tail.indices[i] >= pf.count || rows[tail.indices[i]].sysex) return;
    fputs(",\"edited_rows_after_cap\":[", f);
    for (unsigned i = 0; i < tail.count; ++i) {
        const auto& r = rows[tail.indices[i]];
        if (i) fputc(',', f);
        mr::emitDetail(f, r, pf.clock.stored() ? r.local : pf.clock.at(r.local) - pf.origin, pf.clock.span(r));
    }
    fputc(']',f);
}
static void emitStagePlan(FILE* f, unsigned stage) {
    fputs("\"would_call\":[\"w.agg.setMode(0)\"", f);
    for (size_t i = 0; i < wp::kWriteTargetCount; ++i) {
        const auto& t = wp::kWriteTargets[i];
        if (t.role != calls::Role::Call || wp::kWriteTargetStage[i] < 3 || wp::kWriteTargetStage[i] > stage) continue;
        fputc(',', f); js(f, t.id);
    }
    for (size_t i = 0; i < sizeof(kMidiStages) / sizeof(*kMidiStages); ++i)
        if (kMidiStages[i] <= stage && kMidiTargets[i].callable) { fputc(',', f); js(f, kMidiTargets[i].id); }
    if (stage >= 4) for (const char* name : midiCurveFns) { fputc(',', f); js(f, name); }
    fputs(",\"w.agg.submit(one history entry)\",\"w.agg.release\"],\"undo_route\":\"execute_16_command Edit|Undo (host native), via undo_16_midi_edit:receipt=<serial>\"", f);
}

// R17-W2: the production gate of an edit (the acquisition data flag), decided before any host call (and named in the plan).
static const char* editGateRefusal() { return acquisitionConfirmed() ? nullptr : "edit_object_acquisition_unconfirmed"; }
static const char* gateResolver(const char* gate) {
    (void)gate;
    return host16_write_confirm::kEditUnconfirmedResolver;
}
// A request may sit in the mailbox while the user works. Compare what decides its
// result: project, part, history, tempo, meter and the intended rows. No approval or grant is
// derived from this token. Recompute from this request, not a session cache.
static uint64_t midiContext29(const EditReq& e, const History& h, uint64_t partToken, uint64_t originalHistory=0) {
    if (!h.ok || h.root!=e.root || !h.countsComplete) return 0;
    wc::Fnv id;
    id.add(state.scopeEpoch); id.add(e.root); id.add(e.part); id.add(partToken);
    if (e.expectedTarget) id.add(e.expectedTarget);   // bind the original plan AND the intended target
    id.add(e.rowSignature); id.add(originalHistory ? originalHistory : h.token);
    // Use the map already obtained by the plan / commit. Never include cached
    // derived seconds, mutable cache flags or a raw clock in this signature.
    const auto& tempo=tbr::tempo;
    const bool have=tempo.attempted && tempo.ownerOk && tempo.fixedRead;
    id.add(have);
    if (have) {
        id.add(tempo.fixed);
        if (tempo.fixed) id.add(tempo.bpmBits);
        else {
            id.add(tempo.nodesOk);
            if (tempo.nodesOk) {
                id.add(tempo.n);
                for (unsigned i=0;i<tempo.n;++i) {
                    id.add(tempo.ev[i].tick); id.add(tempo.ev[i].spq); id.add(tempo.ev[i].type);
                }
            }
        }
    }
    id.add(tbr::meterOk);
    if (tbr::meterOk) {
        const auto& sig=tbr::sig;
        id.add(sig.n);
        for (unsigned i=0;i<sig.n;++i) {
            id.add(sig.ev[i].bar); id.add(sig.ev[i].num); id.add(sig.ev[i].den);
        }
    }
    return id.h;
}
// Same plan and wire. A separate optional proof is used only by callers
// editing an explicit Part. It binds the original planned history token
// plus the manager and save point. A different head is never claimed as ours.
static uint64_t targetContext314(const EditReq& e,const History& h,uint64_t key) {
    if (!key || !e.expectedTarget || e.expectedWindow || e.smfTimeCheck) return 0;
    wc::Fnv owner; owner.add(key); owner.add(h.primary); owner.add(h.impl);
    owner.add(h.history); owner.add(h.savedTop);
    return owner.h;
}
static void emitMidiContext29(FILE* f,const EditReq& e,const History& h,unsigned stage,bool valid) {
    const auto key = valid ? midiContext29(e,h,frames[0].token) : 0;
    fputs(",\"edit_context\":",f);
    if (key) fprintf(f,"\"%016llx\"",static_cast<unsigned long long>(key));
    else fputs("null",f);
    fprintf(f,",\"edit_grant_current\":%s",jb(key && stage && granted(3) && granted(stage)));
    if (!e.hasHistory && !h.busy) {
        const auto direct=targetContext314(e,h,key);
        if (direct) fprintf(f,",\"target_edit_context_v1\":\"%016llx\"",static_cast<unsigned long long>(direct));
    }
}
// Only preflight failures can certify that no host call staged a row. A
// setter error, Submit or a late readback must never enter this helper.
static void staleMidiPreflight(FILE* f, const EditReq& e, const char* why) {
    if (!e.smfTimeCheck) fputs("\"outcome\":\"not_submitted\",",f);
    refuseWrite(f,why);
}
static bool matchesEditTarget(const EditReq& e, const PartFrame& pf) {
    if (!e.expectedTarget) return !e.hasPart || e.expectedPart==pf.token;
    return !e.smfTimeCheck && e.hasPart && pf.cohort.complete && e.expectedTarget==pf.target;
}
static void opPlanEdit(FILE* f, const char* op) {
    if (!needLevel(f, 1)) return;
    static EditReq e;
    if (!parseEdit(argsOf(op), e, false)) return refuseWrite(f, e.error);
    gateLogReset();
    static Registry g; static History h;
    if (!guardedRegistry(g)) return refuseWrite(f, g.error ? g.error : "registry_unavailable");
    if (!g.activeRoot || g.activeRoot != e.root) return refuseWrite(f, "expected_root_is_not_the_active_project");
    tbr::resetTimeBase();
    auto tb = [&] { NativeRegionCacheScope regions; tbr::readTimeBase(g.activeRoot); };
    if (!H16_GUARD(tb, "host16_write_timebase")) tbr::markFault();
    if (!guardedPart(frames[0], frameRows[0], e.part, g, false, true, nullptr, timingRequest321(e))) return refuseWrite(f, frames[0].error);
    const bool hOk = guardedHistory(h, g.activeRoot);
    unsigned stage = 0, deletes = 0, inserts = 0;
    if (!matchesEditTarget(e,frames[0])) return staleMidiPreflight(f,e,"part_changed_since_read_stale_token");
    if (e.hasHistory && hOk && e.expectedHistory != h.token) return staleMidiPreflight(f,e, "history_changed_since_read_stale_token");
    const char* why = resolveRows(e, frames[0], frameRows[0], stage, deletes, inserts);
    const char* gate = editGateRefusal();
    wuse();
    fprintf(f, "\"ok\":%s,\"plan_only\":true,\"executed\":false,\"error\":", jb(!why && hOk)); js(f, why ? why : hOk ? nullptr : h.error);
    fprintf(f, ",\"rows\":%zu,\"deletes\":%u,\"inserts\":%u,\"stage_required\":%u,\"write_level_required\":%u,\"one_host_undo_step\":true,", e.count, deletes, inserts, stage, stage);
    fprintf(f, "\"expected_part\":\"%016llx\",\"expected_history\":", static_cast<unsigned long long>(frames[0].token));
    if (hOk) fprintf(f, "\"%016llx\"", static_cast<unsigned long long>(h.token)); else fputs("null", f);
    fprintf(f, ",\"part\":{\"part_id\":\"%llx\",\"events\":%u,\"origin_tick\":%.17g},\"history\":", static_cast<unsigned long long>(e.part), frames[0].count, frames[0].origin); emitHistory(f, h);
    mr::emitCohort(f, frames[0].cohort, frames[0].data);
    mr::emitSharedToken(f,"expected_target",frames[0].target);
    if (e.expectedTarget) fprintf(f,",\"shared_binding_changed\":%s",jb(e.expectedPart!=frames[0].token));
    emitDeleteTies(f, deleteTies);
    emitMidiContext29(f,e,h,stage,!why && hOk);
    emitMidiFocus(f,midiFocus());
    fputs(",", f); emitStagePlan(f, stage);
    fputs(",\"acquisition\":{\"route\":\"broker slot 3 (registry creators, fresh objects) + MRoot@152 slot 16 (part context)\",\"confirmed_by_data\":", f);
    fputs(jb(acquisitionConfirmed()), f); fputs(",\"apply_would_be_refused_with\":", f); js(f, gate);
    fputs(",\"how_to_resolve\":", f); js(f, gate ? gateResolver(gate) : nullptr); fputs("}", f);
    fprintf(f, ",\"host_calls_this_request\":0,"); emitLevelMembers(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}

static void applyParsed(FILE* f, EditReq& e);
static void opApplyEdit(FILE* f, const char* op, unsigned long long requestId) {
    (void)requestId;
    if (!editsConfirmed()) return refuseWrite(f, host16_write_confirm::kEditUnconfirmedReason, host16_write_confirm::kEditUnconfirmedResolver);   // R17-I
    if (!needLevel(f, 3)) return;
    static EditReq e;
    if (!parseEdit(argsOf(op), e, true)) return refuseWrite(f, e.error);
    live_ui::Expected expected(argsOf(op));
    if (!expected.ok) return refuseWrite(f,"one_observation_id_required_when_supplied");
    applyParsed(f, e);
}
// The rows stand in reqRows.
static void applyParsed(FILE* f, EditReq& e) {
    if (const char* refusal = hostCallRefusal()) return refuseWrite(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t; static History h0, h1;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return refuseWrite(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != e.root) return refuseWrite(f, "expected_root_is_not_the_active_project");
    if (!guardedTransportMemory(t, g.activeRoot)) return refuseWrite(f, t.error ? t.error : "transport_memory_unavailable");
    tbr::resetTimeBase();
    auto tb = [&] { NativeRegionCacheScope regions; tbr::readTimeBase(g.activeRoot); };
    if (!H16_GUARD(tb, "host16_write_timebase")) tbr::markFault();
    if (!guardedPart(frames[0], frameRows[0], e.part, g, e.expectedTarget!=0, !e.smfTimeCheck, &scoreCapture305[0], timingRequest321(e))) return refuseWrite(f, frames[0].error);
    if (!guardedHistory(h0, g.activeRoot)) { if (h0.mismatch) latch("w1_history", h0.error); return h0.error && !strcmp(h0.error, "history_changed_during_read") ? wbusy(f, h0.error) : refuseWrite(f, h0.error); }
    if (!matchesEditTarget(e,frames[0])) return staleMidiPreflight(f,e,"part_changed_since_read_stale_token");
    // Compare the supplied rows, target, epoch and current time base against
    // the original plan. Keep the old history check for every other caller.
    const auto planned314=e.context29 ? midiContext29(e,h0,e.expectedTarget ? e.expectedPart : frames[0].token,e.expectedHistory) : 0;
    const bool direct314=e.context29 && e.context29==targetContext314(e,h0,planned314);
    const bool advanced314=h0.token!=e.expectedHistory;
    if (advanced314 && (!direct314 || h0.busy)) return staleMidiPreflight(f,e, "history_changed_since_read_stale_token");
    if (!h0.countsComplete) return refuseWrite(f, "project_history_incomplete_no_submit");
    unsigned stage = 0, deletes = 0, inserts = 0;
    if (e.smfTimeCheck) {
        if (const char* why=e.smfTimeCheck(false)) return refuseWrite(f, why);
    }
    if (e.context29 && !direct314 && e.context29!=planned314)
        return staleMidiPreflight(f,e,"midi_edit_context_changed_after_plan");
    // From this point on every existing staging, ownership, readback and Undo
    // check starts at the current head. There is no second plan or submission.
    if (advanced314) e.expectedHistory=h0.token;
    if (const char* why = resolveRows(e, frames[0], frameRows[0], stage, deletes, inserts)) return refuseWrite(f, why);
    if (!granted(stage)) { char why[64]; snprintf(why, sizeof(why), "write_level_%u_required_for_these_rows", stage); return refuseWrite(f, why); }
    if (const char* busy = userBusy(&t, &h0, Take::Serve)) return wbusy(f, busy);
    if (const char* gate = editGateRefusal()) return refuseWrite(f, gate, gateResolver(gate));   // R17-W2: the data flag, 0 calls
    rc::resetInPlace(undoRun);
    const MidiFocus editFocus=midiFocus();
    if (e.expectedWindow && e.expectedWindow!=editFocus.window) return refuseWrite(f,"expected_project_hwnd_is_not_the_unique_active_window");
    if (!live_ui::startInitial(h0,e.expectedWindow,stage,reqRows,e.count))
        return refuseWrite(f,"initial_observation_requires_one_bound_note_and_cc_value_pair");
    if (!live_ui::handoff(g.activeRoot,&t)) return refuseWrite(f,"ui_changed_since_observation");
    if (ws.receiptSerial == ~0ull) return refuseWrite(f, "receipt_serial_exhausted");
    if (!nextBefore.copy(frameRows[0], frames[0].count) || !frameRows[1].room(frames[0].count + size_t(inserts)) || !mr::midiRows().room(frames[0].count + size_t(inserts))) return refuseWrite(f, host16_rows::kNoMemory);
    const unsigned long long serial = ++ws.receiptSerial;
    if (live_ui::first.active) live_ui::first.serial=serial;
    wchar_t label[96] = {}; wc::label(label, 96, GetCurrentProcessId(), serial, e.count);
    const unsigned long long callsBefore = state.hostCalls;
    unsigned budget = kEditBudgetFixed + kEditBudgetPerRow * static_cast<unsigned>(e.count);
    for (size_t i = 0; i < e.count; ++i) {
        // Additional native setter(s) and at most six detached curve calls in
        // this row. Do not expand the legacy request budget for ordinary writes.
        budget += reqRows[i].hasRelease ? 1u : 0u;
        budget += reqRows[i].hasMute ? 1u : 0u;
        budget += reqRows[i].hasCurve ? 6u : 0u;
    }
    bool needNote = false, needCC = false;
    for (size_t i = 0; i < e.count; ++i) { needNote = needNote || reqRows[i].op == wc::RowOp::InsertNote; needCC = needCC || reqRows[i].op == wc::RowOp::InsertCC; }
    auto body = [&] { NativeRegionCacheScope regions; stageAndSubmit(e, frames[0], label, g.activeRoot, needNote, needCC, t, &h0); };
    if (!H16_GUARD(body, "host16_write_midi_edit")) {
        state.hostFault = true; latch("w3_midi_edit", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        editOutcome.unknown = true; editOutcome.submitted = run.submitted; editOutcome.why = "read_chain_guarded_fault_during_host_call";
        fprintf(f, "\"ok\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"submitted\":%s,\"state_unknown\":true,\"host_calls_this_request\":%llu,", jb(run.submitted), state.hostCalls - callsBefore);
        fputs("\"result_unknown\":true,\"automatic_retry_allowed\":false,", f);
        emitLedger(f); fputc(',', f);
        emitLevelMembers(f); fputs(",\"project_touched\":null,\"what_to_do\":\"look at Cubase: Edit menu shows the top undo entry; the bridge is latched\"}", f); return;
    }

    if (!run.ledger.balanced()) keptObject("w3_midi_edit", run.ledger.unreleasable ? run.ledger.unreleasableWhy : "edit_object_ledger_unbalanced");
    if (!run.submitted) {
        // The creator, setter, Add or Remove may have changed something before
        // an error. A canceled aggregate alone is not evidence that the part is intact.
        // Check only a refused native attempt, after releasing the aggregate. No replay.
        static Registry failedActive;
        bool unchanged = !state.latchedForGood() && !state.hostFault && !state.processLatched;   // the content decides, not the ledger or a grant (15 midi-part-mixed-edit.inc:191)
        if (unchanged && run.calls) {
            // Nothing was submitted, so 15 says project_touched:false (midi-part-mixed-edit.inc:191). Only a Part that differs says otherwise.
            unchanged = guardedRegistry(failedActive) && failedActive.activeRoot == e.root && guardedPart(frames[1], frameRows[1], e.part, failedActive, false, frames[0].siblings303.count!=0, nullptr, frames[0].timing321) &&
                framesEqualExact(frames[0], frameRows[0], frames[1], frameRows[1]) && !state.hostFault && !state.latchedForGood();
        }
        editOutcome.why = run.why; editOutcome.unknown = !unchanged;
        if (!unchanged) {
            fputs("\"ok\":false,\"error\":", f); js(f, run.why);
            fputs(",\"failed_row\":", f);
            if (run.insideRow) fprintf(f, "%u", run.failedRow); else fputs("null", f);
            fprintf(f, ",\"rows_staged\":%u,\"host_result\":%d,\"submitted\":false,\"aggregate_released\":%s,\"state_unknown\":true,\"result_unknown\":true,\"automatic_retry_allowed\":false,\"host_calls_this_request\":%llu,", run.rowsStaged, run.lastResult, jb(run.released), state.hostCalls - callsBefore);
            emitLedger(f);
            mr::emitCohort(f,frames[0].cohort,frames[0].data);
            if (run.coverageObserved) mr::emitCohort(f,run.coverage,frames[0].data,"shared_copy_before_submit");
            fputc(',', f); emitLevelMembers(f); fputs(",\"project_touched\":null}", f); return;
        }
        fprintf(f, "\"ok\":false,\"error\":"); js(f, run.why); fprintf(f, ",\"failed_row\":%u,\"host_result\":%d,\"submitted\":false,\"aggregate_released\":%s,\"nothing_reached_the_history\":true,\"host_calls_this_request\":%llu,\"gate\":",
                                                 run.failedRow, run.lastResult, jb(run.released), state.hostCalls - callsBefore);
        emitGateLog(f, true); fputc(',', f); emitLedger(f); fputc(',', f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
    }
    const auto entryCohort=frames[0].cohort;
    const bool bindingChanged=e.expectedTarget && (run.rebound || e.expectedPart!=frames[0].token);
    if (run.rebound) {
        // Verify and form the undo receipt against the exact submitting cohort.
        // Do not broaden samePartGeometry or any other caller's equality.
        frames[0].binding=run.actual;
        frames[0].cohort=run.coverage;
        frames[0].token=mr::boundToken(frames[0].content,run.actual);
    }
    ++ws.editsSubmitted;
    // readback: history (our entry on top) and the part (level-0 read, independent of the host's answers). Ownership is the
    // 15 rule (midi-part-mixed-edit.inc): a NEW top entry carrying our label, history not busy. When the host merged this
    // request into the previous top (same entry, renamed), ownership is false: ok false, no receipt, not undone -- as on 15.
    static Registry active; static TransportMemory play;
    rc::resetInPlace(h1); rc::resetInPlace(frames[1]);
    const bool registryAvailable225 = guardedRegistry(active);
    const bool sameRoot225 = registryAvailable225 && active.activeRoot == e.root;
    const bool sameProject = sameRoot225 && granted(stage);
    const char* readFailure225 = !registryAvailable225 ? "project_registry_unavailable_after_submit" :
        !sameRoot225 ? "active_project_changed_after_submit" : "post_submit_read_unavailable";
    const bool hOk = sameProject && guardedHistory(h1, active.activeRoot);
    const bool oneStep = hOk && oneNewStep(h0, h1);
    const bool inTake = hOk && h1.busy && t.recording.value;   // the edit is inside the take's history group: nothing of our own to undo
    const bool pOk = sameProject && guardedPart(frames[1], frameRows[1], e.part, active, false, frames[0].siblings303.count!=0, &scoreCapture305[1], frames[0].timing321);
    const bool retained = sameProject && hOk && h1.countsComplete && guardedTransportMemory(play, active.activeRoot) &&
        live_ui::handoff(active.activeRoot,&play) && (!h1.busy || inTake) && freshProject(e.root, ws.scopeEpoch) && granted(stage);
    const bool ownTop = retained && oneStep && fullLabel(h1.top) && sameLabel(h1.top, label);
    Verdict v;
    if (pOk) v = verify(e, frames[0], frameRows[0], frames[1], frameRows[1]);
    else v.why = sameProject ? frames[1].error : readFailure225;
    // A merged step may still belong to this bridge, but it can never
    // establish ownership of the new request or justify its auto-Undo.
    if (retained && v.ok && (ownTop || (h1.history == h0.history && h1.top.node == h0.top.node &&
        h1.top.entry == h0.top.entry && ownedEntry(h0, h0.top) && sameLabel(h1.top, label)))) noteOwned(h1);
    static Receipt next; rc::resetInPlace(next);
    next.serial = serial; next.root = g.activeRoot; next.part = e.part; next.entry = hOk ? h1.top.entry : 0; next.node = hOk ? h1.top.node : 0;
    next.previousEntry = h0.top.entry; next.previousNode = h0.top.node; wcscpy_s(next.label, label);
    next.history = h1.history; next.impl = h1.impl; next.epoch = ws.scopeEpoch; next.stage = stage; next.undoCount = h1.undoCount;
    next.editFocus=editFocus; next.follow=e.expectedTarget!=0;
    if (live_ui::first.active) {
        next.initialClaim=live_ui::claim;
        next.initialEpoch=live_ui::observationEpoch;
    }
    next.beforeGeometry = frames[0]; next.beforeToken = frames[0].token; next.afterStored = pOk ? frames[1].stored : 0; next.beforeCount = frames[0].count; next.modifiedBefore = h0.modified;
    bool rolledBack = false; static History h2; static PartFrame back; static mr::Rows backRows;
    // No partial write, as on 15: our own entry on top is undone when the part does not read back as asked.
    // A further switch after Submit is not evidence that this result is ours
    // to reverse on a different set of Parts. Report an unknown effect.
    if (!v.ok && ownTop && (!next.follow || (pOk && sameReceiptOwners(next,frames[1])))) {
        undoOwn(active, next, frames[0], frameRows[0], h2, back, backRows, &h1, &play);
        rolledBack = undoRun.executed && !undoRun.takeover && undoRun.historyBack && undoRun.restoredContent;
    }
    const bool ok = v.ok && (ownTop || (inTake && retained));
    const bool untouched = inTake && !v.ok && pOk && framesEqualExact(frames[0], frameRows[0], frames[1], frameRows[1]);   // Cubase did not apply it
    const bool replaced = ok && ownTop && receipt.valid; const unsigned long long replacedSerial = replaced ? receipt.serial : 0;   // 15 R85: reported, never silent
    editOutcome.submitted = true; editOutcome.ok = ok; editOutcome.own = ownTop; editOutcome.readback = pOk; editOutcome.restored = rolledBack; editOutcome.unknown = !ok && !rolledBack && !untouched; editOutcome.created = v.newCount; editOutcome.serial = serial; editOutcome.take = inTake && !ownTop; editOutcome.untouched = untouched;
    editOutcome.why = ok ? nullptr : v.why ? v.why : "submitted_midi_edit_history_or_effect_unverified";
    if (replaced) keepReceipt();   // R19-I: usable again when its entry is the top again
    // A soft read refusal can arrive after Submit but before both post-edit reads.
    // No new calls here. registerNew can still see the final History independently.
    const bool late224 = !sameProject && sameRoot225 && !hOk && !pOk &&
        state.latched && state.passing && !state.hostFault && !state.processLatched &&
        !t.recording.value && !rolledBack && editOutcome.unknown;
    fold16::confirmSubmit222(h0,h1,label,ok && ownTop && !inTake,late224);
    if (ok && ownTop) {   // the receipt keeps value copies of the before frame (for the undo comparison), never a host object
        receipt = next; receipt.valid = true;
        receiptBefore.swap(nextBefore);
    }
    wuse();
    // the keys of the 15 reply (edit_midi_part_events) with the same meanings, then the 16 diagnostics
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"history_entries\":%d,\"history_ownership\":%s,\"effect_verified\":%s,\"stored_ticks_exact\":%s,\"undo_available\":%s,\"events_before\":%u,\"events_after\":",
            jb(ok), ownTop ? 1 : inTake ? 0 : -1, jb(ownTop), jb(v.ok), jb(v.ok && v.ticksExact), jb(ok && ownTop), frames[0].count);
    if (pOk) fprintf(f, "%u", frames[1].count); else fputs("null", f);
    if (advanced314) fputs(",\"history_head_changed_before_staging\":true",f);
    if (t.recording.value) fputs(",\"recording\":true", f);
    if (inTake) takeReply(f, v.ok, untouched);
    if (ok && (v.lyricsMoved305 || v.lyricsDeleted305)) {
        fprintf(f,",\"native_score_changes\":{\"moved\":%u,\"deleted\":%u}",v.lyricsMoved305,v.lyricsDeleted305);
        emitLyrics420(f,v);
    }
    fputs(",\"new_event_ids\":[", f);   // R19-I (duty 6): the 15 key
    for (unsigned i = 0; i < v.newCount; ++i) fprintf(f, "%s\"%llx\"", i ? "," : "", static_cast<unsigned long long>(newIds[i]));
    fputc(']', f);
    mr::emitCohort(f,entryCohort,frames[0].data);
    if (e.expectedTarget) {
        fprintf(f,",\"shared_binding_changed\":%s",jb(bindingChanged));
        mr::emitCohort(f,run.coverage,frames[0].data,"shared_copy_before_submit");
    }
    emitMidiFocus(f,editFocus);
    if (live_ui::first.active) {
        const auto& initHistory=live_ui::first;
        fputs(",\"initial_merge_after\":",f);
        if (initHistory.submitted && initHistory.observed)
            fprintf(f,"{\"window_ms\":%d,\"enabled\":%u}",initHistory.mergeWindow,static_cast<unsigned>(initHistory.mergeEnable));
        else fputs("null",f);
    }
    if (pOk) mr::emitCohort(f,frames[1].cohort,frames[1].data,"shared_copy_after");
    else fputs(",\"shared_copy_after\":null",f);
    emitDeleteTies(f, deleteTies);
    fprintf(f, ",\"part_verification\":{\"all_primary_events\":%s,\"expression_notes_before\":%u,\"rows_tick_unit\":\"part_local_tick\"", jb(v.ok), frames[0].expressionNotes);
    mr::expr::describe(f,mr::expr::coverage(frameRows[0],frames[0].count));
    if (v.first.field) v.first.emit(f);
    fprintf(f,",\"same_part_binding\":%s,\"all_expression_children_compared\":%s}",
            pOk ? jb(frames[0].binding==frames[1].binding) : "null",
            jb(pOk && v.ok && !frames[0].partialExpression && !frames[1].partialExpression));
    if (replaced) fprintf(f, ",\"previous_receipt_replaced\":true,\"previous_receipt_serial\":%llu", replacedSerial);
    if (!v.ok) fprintf(f, ",\"restored_before_state\":%s", jb(rolledBack));
    fprintf(f, ",\"state_unknown\":%s,\"rollback_submitted\":%s", jb(!ok && !rolledBack && !untouched && (!retained || !pOk || !v.ok || undoRun.cmd.attempted)), jb(undoRun.cmd.attempted));
    if (!ok) fputs(",\"automatic_retry_allowed\":false",f);
    fprintf(f, ",\"one_host_undo_step\":%s,\"history_entry_is_ours\":%s,\"verification_domain\":\"level0_memory_read_stored_ticks\",\"verification_error\":", jb(oneStep), jb(ownTop));
    js(f, !sameProject ? readFailure225 : !retained ? "history_or_transport_changed_after_submit" :
          v.ok ? (ownTop || inTake ? nullptr : "our_label_is_not_a_new_history_top") : untouched ? "cubase_did_not_apply_the_edit_while_recording" : v.why);
    fprintf(f, ",\"rows\":%zu,\"stage\":%u,\"inserted\":%u,\"deleted\":%u,\"changed\":%u,\"label\":", e.count, stage, v.inserted, v.deleted, v.changed); jw(f, label);
    fprintf(f, ",\"receipt\":%s", ok && ownTop ? "" : "null");
    if (ok && ownTop) fprintf(f, "{\"serial\":%llu,\"undo\":\"undo_16_midi_edit:receipt=%llu:expected_root=%llx\"}", serial, serial, static_cast<unsigned long long>(g.activeRoot));
    fprintf(f, ",\"host_results\":{\"set_mode\":%d,\"last\":%d,\"trusted\":false},\"history_before\":", run.modeResult, run.lastResult); emitHistory(f, h0);
    fputs(",\"history_after\":", f); emitHistory(f, h1);
    fprintf(f, ",\"modified_before\":%s,\"modified_after\":%s,\"part_before\":{\"events\":%u,\"token\":\"%016llx\"},\"part_after\":",
            h0.modified < 0 ? "null" : h0.modified ? "true" : "false", !hOk || h1.modified < 0 ? "null" : h1.modified ? "true" : "false", frames[0].count, static_cast<unsigned long long>(frames[0].token));
    if (pOk) { fprintf(f, "{\"events\":%u,\"token\":\"%016llx\",\"rows\":", frames[1].count, static_cast<unsigned long long>(frames[1].token)); emitRows(f, frames[1], frameRows[1], kMidiPrefix458); if (ok) emitMidiTail458(f, frames[1], frameRows[1], v); mr::emitSharedToken(f,"expected_target",frames[1].target); fputc('}', f); }
    else fputs("null", f);
    fprintf(f, ",\"rolled_back\":%s,\"rollback\":", jb(rolledBack));
    if (undoRun.ran || rolledBack || undoRun.why) fprintf(f, "{\"edit_undo_executed\":%s,\"history_back\":%s,\"restored_exact\":%s,\"restored_content\":%s,\"why\":", jb(undoRun.executed), jb(undoRun.historyBack), jb(undoRun.restoredExact), jb(undoRun.restoredContent)), js(f, undoRun.why), fprintf(f, ",\"expression_children_verified\":%s,\"after_undo\":", jb(undoRun.allRead)), js(f, undoRun.after), fputc('}', f);
    else fputs("null", f);
    fputc(',', f); emitLedger(f);
    fprintf(f, ",\"host_calls_this_request\":%llu,\"budget\":%u,\"time_conversion_calls\":%u,\"reused_boundaries\":%u,\"budget_scope\":\"excluding_time_conversion\",", state.hostCalls - callsBefore, budget, run.conversionCalls, run.sharedEdges); emitLevelMembers(f);
    fputs(",\"project_touched\":true,\"saved\":false,\"host_verified_on_build\":false}", f);
}

static void opUndoEdit(FILE* f, const char* op) {
    if (!editsConfirmed()) return refuseWrite(f, host16_write_confirm::kEditUnconfirmedReason, host16_write_confirm::kEditUnconfirmedResolver);   // R17-I
    if (!needLevel(f, 3)) return;
    const char* args = argsOf(op);
    static const char* const keys[] = {"receipt", "expected_root", "expected_project_hwnd", "expected_observation"};
    uintptr_t expectedWindow=0;
    if (!midiWindowPin(args,expectedWindow)) return refuseWrite(f,"expected_project_hwnd_must_be_one_nonzero_hex_token");
    if (!wc::onlyKeys(args, keys, 4)) return refuseWrite(f, "unknown_section_in_undo_request");
    live_ui::Expected expected(args);
    if (!expected.ok) return refuseWrite(f,"one_observation_id_required_when_supplied");
    const char* s = nullptr; size_t n = 0; int count = 0; long long serial = 0; uint64_t root = 0;
    if (!wc::sectionValue(args, "receipt", s, n, count) || !wc::parseInt(s, n, 1, 0x7fffffffffffffffLL, serial)) return refuseWrite(f, "receipt_serial_required");
    if (!argHex(args, "expected_root", root)) return refuseWrite(f, "expected_root_required");
    if (!live_ui::ownInitialUndo(static_cast<unsigned long long>(serial),expectedWindow))
        return refuseWrite(f,"initial_observation_does_not_own_this_undo");
    const bool current = receipt.valid && receipt.serial == static_cast<unsigned long long>(serial);
    KeptReceipt* kept = current ? nullptr : keptReceipt(static_cast<unsigned long long>(serial));   // R19-I
    if (!current && !kept) return refuseWrite(f, "no_such_receipt(the_last_verified_edit_and_the_four_before_it_are_kept)");
    auto& requested=kept ? kept->r : receipt;
    if (requested.initialClaim && (!live_ui::first.active || live_ui::claim!=requested.initialClaim ||
        requested.initialEpoch!=live_ui::observationEpoch || !expectedWindow || expectedWindow!=requested.editFocus.window))
        return refuseWrite(f,"initial_history_undo_requires_the_original_foreground_observation");
    if (!midiReceiptGranted(requested)) {
        requested.valid=false;
        return refuseWrite(f,"original_midi_edit_stage_or_project_no_longer_authorized");
    }
    if (const char* refusal = hostCallRefusal()) return refuseWrite(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t; static History h0, h1;
    if (!guardedRegistry(g)) return refuseWrite(f, g.error ? g.error : "registry_unavailable");
    if (!g.activeRoot || g.activeRoot != root || root != (kept ? kept->r.root : receipt.root)) return refuseWrite(f, "expected_root_is_not_the_receipts_project");
    if (!guardedTransportMemory(t, g.activeRoot)) return refuseWrite(f, t.error ? t.error : "transport_memory_unavailable");
    if (!guardedHistory(h0, g.activeRoot)) return refuseWrite(f, h0.error);
    if (const char* busy = userBusy(&t, &h0, Take::Refuse)) return wbusy(f, busy);   // 15 midi-part-mixed-edit.inc:205: a group is open (a take): try later, the receipt stays
    if (!live_ui::handoff(g.activeRoot,&t)) return refuseWrite(f,"ui_changed_since_observation");
    if (kept) {   // R19-I: a replaced receipt becomes the current one only while its entry is the top again
        if (!receiptAtTop(kept->r, h0)) return refuseWrite(f, "our_entry_is_not_the_history_top(another_edit_came_after)");
        receipt = kept->r; receiptBefore.swap(kept->before);
        kept->r.valid = false;
    }
    // the 15 undo-of-receipt rule: our entry (same node, same label, not busy) is the top and the part equals the receipt's
    // after state; otherwise refused and the receipt dropped (15: clear()), nothing executed
    if (!receiptAtTop(receipt, h0)) { receipt.valid = false; return refuseWrite(f, "our_entry_is_not_the_history_top(another_edit_came_after)"); }
    if (!guardedPart(frames[1], frameRows[1], receipt.part, g, receipt.follow, receipt.beforeGeometry.siblings303.count!=0, nullptr, receipt.beforeGeometry.timing321)) { receipt.valid=false; return refuseWrite(f, frames[1].error); }
    if (frames[1].stored != receipt.afterStored || !sameReceiptOwners(receipt,frames[1])) { receipt.valid = false; return refuseWrite(f, "part_changed_since_the_edit_stale_receipt"); }
    if (const char* busy = userBusy(&t, &h0, Take::Refuse)) return wbusy(f, busy);
    const unsigned long long callsBefore = state.hostCalls;
    if (expectedWindow && expectedWindow!=midiFocus().window) return refuseWrite(f,"expected_project_hwnd_is_not_the_unique_active_window");
    static PartFrame beforeFrame; beforeFrame = receipt.beforeGeometry;
    static History h2; static PartFrame now;
    undoOwn(g, receipt, beforeFrame, receiptBefore, h2, now, frameRows[1], &h0, &t);
    const bool ok = undoRun.executed && !undoRun.takeover && undoRun.historyBack && undoRun.restoredContent;
    if (ok && !undoRun.after && undoRun.restoredExact && receipt.stage == 3) prove(ws.stepEdit, g.activeRoot);   // the W4 proof: a W3 write whose Edit>Undo restored the exact prior state
    if (ok && !undoRun.after && undoRun.restoredExact && receipt.stage == 4 && granted(4)) prove(ws.stepBatch, g.activeRoot);   // R18-B: the W9 proof: an edit at W4 undone to the exact prior state
    if (undoRun.cmd.ran || undoRun.cmd.attempted || !midiReceiptGranted(receipt))
        receipt.valid=false;   // isEnabled itself may have observed a foreign state
    wuse();
    fprintf(f, "\"ok\":%s,\"undo_route\":\"Edit|Undo command (host native)\",\"edit_undo_executed\":%s,\"is_enabled_raw\":%d,\"host_result\":%d,\"host_result_trusted\":false,\"history_back_at_previous_entry\":%s,\"restored_exact\":%s,\"restored_content\":%s,\"why\":",
            jb(ok), jb(undoRun.executed), undoRun.cmd.enabledRaw, undoRun.cmd.result, jb(undoRun.historyBack), jb(undoRun.restoredExact), jb(undoRun.restoredContent));
    js(f, undoRun.why);
    fprintf(f, ",\"observed_rows_restored\":%s,\"session_changed\":%s",jb(undoRun.restoredObserved),jb(undoRun.takeover));
    if (undoRun.exactWhy) { fputs(",\"restored_exact_why\":", f); js(f, undoRun.exactWhy); }
    if (undoRun.tokenChanged) fputs(",\"part_token_changed\":\"event_attributes_changed_ids_and_contents_equal\"", f);   // read the Part again for a new expected_part
    if (undoRun.executed) { fprintf(f, ",\"expression_children_verified\":%s,\"after_undo\":", jb(undoRun.allRead)); js(f, undoRun.after); }
    emitMidiFocus(f,midiFocus());
    if (now.ok) mr::emitCohort(f,now.cohort,now.data,"shared_copy_after_undo");
    else fputs(",\"shared_copy_after_undo\":null",f);
    if (!ok && !receipt.valid) fputs(",\"automatic_retry_allowed\":false",f);
    fprintf(f, ",\"modified_before_edit\":%s,\"modified_now\":%s,\"history_before\":", receipt.modifiedBefore < 0 ? "null" : receipt.modifiedBefore ? "true" : "false",
            h2.ok ? (h2.modified < 0 ? "null" : h2.modified ? "true" : "false") : "null");
    emitHistory(f, h0); fputs(",\"history_after\":", f); emitHistory(f, h2);
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f);
    fprintf(f, ",\"submitted\":%s,\"state_unknown\":%s,\"project_touched\":%s,\"saved\":false,\"host_verified_on_build\":false}",
            jb(undoRun.cmd.attempted), jb(undoRun.cmd.attempted && !ok), undoRun.cmd.attempted && !ok ? "null" : jb(ok));
}

// Private W1 read only. Compare the current node, its predecessor and the
// redo node across independent observations. A zero-entry sentinel is a node.
// One-shot snapshots only: no prior pointers retained and no write token.
static void emitHistoryLinks255(FILE* f,const History& a,const History& b) {
    const auto agrees=[](const Entry& x,const Entry& y) {
        return x.node==y.node && x.entry==y.entry && x.classOk==y.classOk &&
               x.stateValue==y.stateValue && (!y.entry || (y.node && y.classOk));
    };
    if (!a.ok || !b.ok || a.busy || b.busy ||
        !a.countsComplete || !b.countsComplete || !b.history || !b.impl || !b.root ||
        a.root!=b.root || a.history!=b.history || a.impl!=b.impl || a.token!=b.token ||
        a.undoCount!=b.undoCount || a.redoCount!=b.redoCount ||
        a.olderNode!=b.olderNode || !agrees(a.top,b.top) || !agrees(a.redo,b.redo) ||
        bool(b.top.entry)!=bool(b.undoCount) || bool(b.redo.entry)!=bool(b.redoCount) ||
        (b.top.entry && b.top.stateValue!=1) || (b.redo.entry && b.redo.stateValue!=2)) return;
    wc::Fnv scope;
    scope.add(state.scopeEpoch); scope.add(b.root); scope.add(b.impl); scope.add(b.history);
    const auto link=[&](uintptr_t node) {
        if (!node) { fputs("null",f); return; }
        auto tag=scope; tag.add(node);
        fprintf(f,"\"%016llx\"",static_cast<unsigned long long>(tag.h));
    };
    fprintf(f,",\"history_links\":{\"schema\":255,\"authorizes_write\":false,"
              "\"manager_tag\":\"%016llx\",\"top_entry_ref\":\"%llx\",\"redo_entry_ref\":\"%llx\",\"top_node\":",
            static_cast<unsigned long long>(scope.h),static_cast<unsigned long long>(b.top.entry),
            static_cast<unsigned long long>(b.redo.entry));
    link(b.top.node); fputs(",\"older_node\":",f); link(b.olderNode);
    fputs(",\"redo_node\":",f); link(b.redo.node); fputc('}',f);
}
static void opHistory(FILE* f, const char* op) {
    if (!needLevel(f, 1)) return;
    if (*argsOf(op)) return refuseWrite(f, "inspect_undo_history_takes_no_arguments");
    gateLogReset();
    static Registry g; static History h;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return refuseWrite(f, g.error ? g.error : "registry_unavailable"); }
    const bool ok = guardedHistory(h, g.activeRoot);
    if (!ok && h.mismatch) { latch("w1_history", h.error); wdrop("history_identity_mismatch"); if (movedAway(h.error)) return wbusy(f, h.error); }
    if (!ok && h.error && !strcmp(h.error, "history_changed_during_read")) return wbusy(f, h.error);
    if (ok && h.countsComplete) prove(ws.stepHistory, g.activeRoot);   // a take may hold it open
    wuse();
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"memory_only\":true,\"error\":", jb(ok)); js(f, ok ? nullptr : h.error);
    fputs(",\"history\":", f); emitHistory(f, h);
    fputs(",\"active_root\":", f); jaddr(f, g.activeRoot);
    if (ok) emitHistoryLinks255(f,histA,h);
    fputs(",\"gate\":", f); emitGateLog(f, true);
    fputs(",\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}

// ── R17-W2: the six memory-only observations of R16-S8 4.1 (no host call, W1+). One live window settles them; the
// data flag (tools/live_observations16.json -> kAcquisitionConfirmed) is flipped from their recorded result. ──
struct Obs { const char* status = "not_read"; const char* why = nullptr; char detail[192] = {}; };
static Obs obs[6];
// R20 O6. The platform factory is not the event handler. Do not chase an
// unverified pointer or dispatch a method to find that handler. Use the Win32
// owner of the active Steinberg project frame, on the actual bridge timer tick.
// This is for qualification only. Production DAW commands do not need focus.
namespace live_ui {
struct Sample {
    DWORD pid = 0, winPid = 0, winThread = 0, init = 0, tick = 0, dispatch = 0, current = 0;
    uintptr_t root = 0, object = 0, window = 0;
    unsigned long long generation = 0, request = 0;
    DWORD input = 0; bool inputRead = false, tickOK = false, frame = false, controller = false;
    bool single = false, responsive = false;
};
static const char* problem(const Sample& s) {
    if (!s.controller) return "ucontroller_vtable_differs";
    if (!s.single || !s.root || !s.object) return "one_active_observation_project_required";
    if (!s.window || !s.frame) return "foreground_steinberg_frame_required";
    if (!s.responsive || !s.inputRead) return "window_busy_or_input_unavailable";
    if (!s.tickOK || !s.generation || !s.request) return "not_an_active_timer_dispatch";
    if (!s.pid || !s.winPid || !s.winThread || !s.init || !s.tick || !s.dispatch || !s.current)
        return "ui_thread_identity_unavailable";
    if (s.winPid!=s.pid || s.winThread!=s.init || s.tick!=s.init || s.dispatch!=s.init || s.current!=s.init)
        return "ui_thread_identity_mismatch";
    return nullptr;
}
static bool same(const Sample& a, const Sample& b, bool sameRequest=true) {
    return !problem(a) && !problem(b) && a.pid==b.pid && a.init==b.init && a.window==b.window &&
        a.root==b.root && a.object==b.object && a.generation==b.generation && a.input==b.input &&
        (!sameRequest || a.request==b.request);
}
static Sample prior{};
static MidiFocus priorFocus{};
static unsigned long long priorEpoch=0;
static TransportMemory& stoppedAt() { static TransportMemory t; return t; }
static bool eligible = false;
// An optional first-gesture witness for an otherwise unmodified, newly opened project.
// It grants no levels. The original 6/6 observation and all its consumers are unchanged.
// Commands, cold snapshots with a redo branch, unrelated edits and ordinary clients never take this path.
static bool startInitial(const History& h,uintptr_t frame,unsigned stage,const wc::Row* rows,size_t n) {
    if (!claim || eligible || !first.available) return true;
    if (first.used || claim!=prior.request || !frame || frame!=first.frame || stage!=4 || n!=2) return false;
    auto valueOnly=[](const wc::Row& r) {
        return r.hasValue && !r.hasNumber && !r.hasTick && !r.hasLength && !r.hasChannel && !r.hasMute &&
            !r.hasRelease && !r.hasCurve;
    };
    if (rows[0].op!=wc::RowOp::ModifyNote || rows[1].op!=wc::RowOp::ModifyCC ||
        !valueOnly(rows[0]) || !valueOnly(rows[1])) return false;
    first.used=first.active=true;
    return unchangedInitial(h);
}
static bool ownInitialUndo(uint64_t serial,uintptr_t frame) {
    if (!claim || eligible || !first.available) return true;
    if (!first.used || !first.submitted || !serial || serial!=first.serial || claim!=prior.request ||
        !frame || frame!=first.frame) return false;
    first.active=true;
    return true;
}
#ifdef HOST16_READ_CHAIN_TEST_CALL
static int fixtureFault = 0;
static unsigned long long fixtureRequest = 9;
#endif
static Sample readUI(const Registry& g) {
    Sample s;
    s.pid=GetCurrentProcessId(); s.current=GetCurrentThreadId(); s.init=state.initThread;
    s.root=g.activeRoot; s.object=g.activeObject;
    s.single=g.ok && g.count==1 && g.projects[0].active && g.projects[0].object==s.object && g.projects[0].root==s.root;
    uintptr_t uc=0, vt=0;
    s.controller=rdv(state.base + wf::kUControllerRva, uc) && uc && objectAddressOk(uc) &&
                  rdv(uc + 0x10, vt) && vt==state.base + wf::kUControllerVt16Rva;
#ifdef HOST16_READ_CHAIN_TEST_CALL
    // Emulate only the OS inputs in the test executable. No live window is touched.
    s.winPid=s.pid; s.winThread=s.tick=s.dispatch=s.current; s.window=reinterpret_cast<uintptr_t>(GetForegroundWindow());
    s.generation=7; s.request=fixtureRequest; s.input=111; s.tickOK=s.frame=s.responsive=s.inputRead=true;
    if (fixtureFault==1) ++s.winPid;
    if (fixtureFault==2) ++s.winThread;
    if (fixtureFault==3) s.frame=false;
    if (fixtureFault==4) ++s.window;
    if (fixtureFault==5) ++s.input;
    if (fixtureFault==6) s.tickOK=false;
    if (fixtureFault==7) s.responsive=false;
    if (fixtureFault==8) s.winThread=0;
    if (fixtureFault==9) ++s.generation;
#else
    s.dispatch=windowDispatch.dispatch; s.tick=windowDispatch.tick; s.request=windowDispatch.request;
    s.generation=windowDispatch.generation;
    s.tickOK=windowDispatch.fromTimer && windowDispatch.live && s.request==serveRequestId &&
        s.generation==windowGeneration && state.started && !state.shuttingDown;
    GUITHREADINFO gui{}; gui.cbSize=sizeof(gui);
    LASTINPUTINFO in{}; in.cbSize=sizeof(in); s.inputRead=GetLastInputInfo(&in)!=FALSE; s.input=in.dwTime;
    const auto h=GetForegroundWindow();
    if (h) {
        s.window=reinterpret_cast<uintptr_t>(h);
        s.winThread=GetWindowThreadProcessId(h,&s.winPid);
        wchar_t cls[128]{};
        // GetClassName and OS handles only. Never send WM_GETTEXT inside the host.
        s.frame=s.winPid==s.pid && GetAncestor(h,GA_ROOT)==h && IsWindowVisible(h) &&
                 GetClassNameW(h,cls,128)>0 && wcsncmp(cls,L"SteinbergWindowClass",20)==0;
        s.responsive=s.frame && IsWindowEnabled(h) && !IsIconic(h) && GetGUIThreadInfo(s.current,&gui) &&
            gui.hwndActive==h && !gui.hwndMenuOwner && !gui.hwndMoveSize && !gui.hwndCapture && !gui.hwndCaret &&
            !(gui.flags & (GUI_INMENUMODE|GUI_POPUPMENUMODE|GUI_SYSTEMMENUMODE|GUI_INMOVESIZE)) &&
            GetForegroundWindow()==h;
    }
#endif
    return s;
}
static bool stopped(const TransportMemory& t) {
    return t.ok && t.playing.read && !t.playing.value && t.recording.read && !t.recording.value &&
        t.cycleParameter.read && t.cycleGuardsRead && t.models[0].ok && t.models[1].ok && t.models[2].ok;
}
static bool preserved(const TransportMemory& a, const TransportMemory& b) {
    if (!stopped(a) || !stopped(b) || a.main!=b.main || a.api!=b.api ||
        a.cycleParameter.value!=b.cycleParameter.value || a.cycleGuardQword!=b.cycleGuardQword ||
        a.cycleGuardByte!=b.cycleGuardByte) return false;
    for (int k=0;k<5;++k) {
        const auto& x=a.models[k]; const auto& y=b.models[k];
        if (x.ok!=y.ok || (x.ok && (x.address!=y.address || x.kind!=y.kind || x.scale!=y.scale || x.stored!=y.stored))) return false;
    }
    return true;
}
static bool handoff(uintptr_t root,const TransportMemory* known,bool acceptLeft) {
    if (!claim) return true;
    static Registry fresh;
    static TransportMemory transport;
    if (!eligible && (!first.available || !first.active || acceptLeft || !mergeRead(first.submitted))) return false;
    if (claim!=prior.request || !root || root!=prior.root ||
        state.scopeEpoch!=priorEpoch || !guardedRegistry(fresh) || fresh.activeRoot!=root) return false;
    if (!known) {
        if (!guardedTransportMemory(transport,root)) return false;
        known=&transport;
    }
    auto& priorTransport=stoppedAt();
    if (acceptLeft) {
        static TransportMemory located;
        located=priorTransport; located.models[0].stored=priorTransport.models[1].stored;
        if (!preserved(located,*known)) return false;
    } else if (!preserved(priorTransport,*known)) return false;
    if (priorFocus.window!=prior.window || !(priorFocus==midiFocus()) ||
        !same(prior,readUI(fresh),false) || state.scopeEpoch!=priorEpoch) return false;
    if (acceptLeft) priorTransport.models[0].stored=priorTransport.models[1].stored;
    return true;
}
static bool idle(const History& h) {
    return h.ok && h.countsComplete && !h.busy && !h.busyCount && !h.group && h.modified>=0;
}
static bool sameHistory(const History& a, const History& b) {
    return idle(a) && idle(b) && a.root==b.root && a.history==b.history && saveBoundaryEqual(a,b) &&
           a.token==b.token && a.top.entry==b.top.entry && a.redo.entry==b.redo.entry &&
           a.undoCount==b.undoCount && a.redoCount==b.redoCount;
}
static void emit(FILE* f, const Sample& s, bool stable) {
    fputs(",\"ui_witness\":{\"criterion_version\":2,\"source\":\"win32_window_owner\",\"handler_link\":\"unproven\"",f);
    auto id=[&](const char* name,DWORD v){fprintf(f,",\"%s\":",name); if(v)fprintf(f,"%lu",v);else fputs("null",f);};
    id("pid",s.pid); id("window_pid",s.winPid); id("window_thread",s.winThread); id("initialize_thread",s.init);
    id("tick_thread",s.tick); id("dispatch_thread",s.dispatch); id("current_thread",s.current);
    fprintf(f,",\"generation\":%llu,\"request_id\":%llu,\"hwnd\":%llu,\"root\":",s.generation,s.request,static_cast<unsigned long long>(s.window));
    jhex(f,s.root);
    fprintf(f,",\"timer_matched\":%s,\"active_frame\":%s,\"controller\":%s,\"one_project\":%s,\"stable\":%s}",
        jb(s.tickOK),jb(s.frame && s.responsive),jb(s.controller),jb(s.single),jb(stable));
}
} // namespace live_ui

static live_ui::Sample observedUI;
static void observe(const Registry& g) {
    for (auto& o : obs) rc::resetInPlace(o);
    static char names[3][96];
    auto rtti = [&](uintptr_t vt, unsigned k) -> const char* { char* name = names[k]; name[0] = 0; if (!vtableAddressOk(vt)) return "vtable_not_in_image"; const auto v = rc::rttiOfVtable(state.report.image, vt, Reader{}); copyName(name, 96, v.ok ? v.name : "unreadable_class"); return name; };
    {   // O1 registry entries
        Obs& o = obs[0]; unsigned ok = 0; size_t at = 0;
        for (unsigned i = 0; i < 3; ++i) {
            const auto& r = wp::kRegs[i]; unsigned char iid[16] = {}; uintptr_t cr = 0;
            const bool iidOk = rd(state.base + r.entryRva + wf::kRegIid, iid, 16) && !memcmp(iid, r.iid, 16);
            const bool crOk = rdv(state.base + r.entryRva + wf::kRegCreator, cr) && cr == state.base + r.creatorRva;
            ok += iidOk && crOk;
            at += static_cast<size_t>(snprintf(o.detail + at, sizeof(o.detail) - at, "%s%s iid %s creator %s", i ? "; " : "", r.name, iidOk ? "ok" : "differs", crOk ? "ok" : "differs"));
            if (at >= sizeof(o.detail)) at = sizeof(o.detail) - 1;
        }
        o.status = ok == 3 ? "matches_expectation" : "differs"; if (ok != 3) o.why = "registry_entry_iid_or_creator_differs(no_go)";
    }
    {   // O2 registry singleton
        Obs& o = obs[1]; uintptr_t s = 0;
        if (!rdv(state.base + wf::kRegistrySingletonRva, s)) { o.status = "unreadable"; o.why = "singleton_slot_unreadable"; }
        else if (!s) { o.status = "matches_expectation"; snprintf(o.detail, sizeof(o.detail), "null (built on the first lookup)"); }
        else { uint64_t probe[3] = {}; const bool r = objectAddressOk(s) && rd(s, probe, sizeof(probe)); o.status = r ? "matches_expectation" : "differs"; if (!r) o.why = "singleton_not_readable_0x18_bytes";
               snprintf(o.detail, sizeof(o.detail), "0x%llx readable %s", static_cast<unsigned long long>(s), r ? "true" : "false"); }
    }
    uintptr_t impl = 0;
    {   // O3 root
        Obs& o = obs[2]; uintptr_t pvt = 0, ivt = 0, implVt = 0; const uintptr_t primary = g.activeRoot ? g.activeRoot - wf::kRootIfaceInPrimary : 0;
        if (!g.activeRoot) { o.status = "unreadable"; o.why = "no_current_project"; }
        else {
            rdv(primary, pvt); rdv(g.activeRoot, ivt); if (rdv(primary + wf::kImplInRootPrimary, impl) && impl && objectAddressOk(impl)) rdv(impl, implVt);
            const bool m = pvt == state.base + wf::kRootPrimaryVtRva && ivt == state.base + wf::kRootIfaceVtRva && implVt == state.base + wf::kImplVtRva;
            o.status = m ? "matches_expectation" : "differs"; if (!m) o.why = "root_or_impl_vtable_differs";
            snprintf(o.detail, sizeof(o.detail), "primary %s; +0x98 %s; impl %s", rtti(pvt, 0), rtti(ivt, 1), rtti(implVt, 2));
            if (!m) impl = 0;
        }
    }
    {   // O4 pool
        Obs& o = obs[3]; uintptr_t pool = 0, pvt = 0, st = 0; uint32_t word = 0;
        if (!impl || !rdv(impl + wf::kPoolInImpl, pool) || !pool || !objectAddressOk(pool) || !rdv(pool, pvt)) { o.status = "unreadable"; o.why = "pool_unreadable"; }
        else {
            const bool cls = pvt == state.base + wf::kPoolVtRva;
            const bool bit = cls && rdv(pool + wf::kPoolStateInPool, st) && st && objectAddressOk(st) && rdv(st + wf::kPoolStateWord, word);
            o.status = cls && bit ? "matches_expectation" : "differs"; if (!(cls && bit)) o.why = cls ? "pool_state_word_unreadable" : "pool_class_differs";
            snprintf(o.detail, sizeof(o.detail), "class %s; modified bit %d (compare: 0 freshly saved, 1 after a pool change)", rtti(pvt, 0), bit ? static_cast<int>(word >> wf::kPoolModifiedBit & 1u) : -1);
        }
    }
    {   // O5 merge setting (read only)
        Obs& o = obs[4]; int32_t window = 0; unsigned char enable = 0;
        if (!rdv(state.base + wf::kMergeWindowRva, window) || !rdv(state.base + wf::kMergeEnableRva, enable)) { o.status = "unreadable"; o.why = "merge_setting_unreadable"; }
        else {
            const bool m = window == static_cast<int32_t>(wf::kMergeWindowDefault) && enable == 1;
            o.status = m ? "matches_expectation" : "differs"; if (!m) o.why = window == 0 && enable == 0 ? "settings_not_initialized_yet(no_history_add_so_far)" : "merge_setting_differs_from_the_static_default";
            snprintf(o.detail, sizeof(o.detail), "window %d, enable %u (expected 800, 1; never written by the bridge)", window, enable);
        }
    }
    {   // O6 UI thread. No GetWindowText, message pump or handler lookup.
        Obs& o=obs[5];
        const auto& s=observedUI;
        o.why=live_ui::problem(s);
        o.status=!o.why ? "matches_expectation" : !s.winThread ? "unreadable":"differs";
        snprintf(o.detail,sizeof(o.detail),"Win32 owner v2; UController %s; init %lu; tick %lu; dispatch %lu; ui thread %lu; this thread %lu",
                 s.controller?"verified":"unverified",s.init,s.tick,s.dispatch,s.winThread,s.current);
    }
}
#include "host16_edit_observe.inc"
#include "host16_expression_values.inc"
#include "host16_expression_collection.inc"
#include "host16_expression_fields.inc"
#include "host16_expression_initialize.inc"
static void opObservations(FILE* f, const char* op) {
    if (!needLevel(f,1)) return;
    if (*argsOf(op)) return opAcquisitionCall(f,argsOf(op));
    live_ui::eligible=false;
    live_ui::first={};
    ++live_ui::observationEpoch;
    if (const auto* why=hostCallRefusal()) return refuseWrite(f,why);
    gateLogReset();
    static Registry g,after;
    static TransportMemory t0,t1; static History h0,h1;
    if (!guardedRegistry(g) || !g.activeRoot) return refuseWrite(f,g.error?g.error:"active_registry_missing");
    if (!guardedTransportMemory(t0,g.activeRoot) || !guardedHistory(h0,g.activeRoot)) return refuseWrite(f,"observation_history_or_transport_unavailable");
    if (const auto* why=userBusy(&t0,&h0)) return wbusy(f,why);
    if (!live_ui::stopped(t0) || !live_ui::idle(h0)) return refuseWrite(f,"requires_complete_idle_history_and_stopped_transport");
    live_ui::Sample last;
    const auto initialFocus=midiFocus();
    auto body=[&] { NativeRegionCacheScope regions; observedUI=live_ui::readUI(g); observe(g); };
    if (!H16_GUARD(body,"host16_write_observations")) return refuseWrite(f,"read_chain_guarded_read_fault");
    auto end=[&] { NativeRegionCacheScope regions; last=live_ui::readUI(after); };
    const bool stable=guardedRegistry(after) && g.manager==after.manager && g.activeRoot==after.activeRoot &&
         g.activeObject==after.activeObject && guardedTransportMemory(t1,after.activeRoot) &&
         live_ui::preserved(t0,t1) && guardedHistory(h1,after.activeRoot) && live_ui::sameHistory(h0,h1) &&
         !hostCallRefusal() && !userBusy(&t1,&h1) && H16_GUARD(end,"host16_o6_end") && live_ui::same(observedUI,last);
    if (!stable && !obs[5].why) {
        obs[5].why="observation_scope_changed"; obs[5].status="differs";
    }
    wuse();

    unsigned matching = 0;
    fputs("\"ok\":true,\"read_only\":true,\"memory_only\":true,\"observations\":[", f);
    for (unsigned i = 0; i < 6; ++i) {
        const auto& d = wp::kLiveObservations[i]; matching += !strcmp(obs[i].status, "matches_expectation");
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, d.id); fputs(",\"what\":", f); js(f, d.what); fputs(",\"expect\":", f); js(f, d.expect);
        fputs(",\"status\":", f); js(f, obs[i].status); fputs(",\"why\":", f); js(f, obs[i].why); fputs(",\"observed\":", f); js(f, obs[i].detail);
        fprintf(f, ",\"recorded_seen_in_build\":%s}", jb(d.seen));
    }
    fprintf(f, "],\"matching\":%u,\"acquisition_confirmed_in_this_build\":%s,\"how_to_flip\":\"set seen=true per matching observation in tools/live_observations16.json (with the evidence) and record call=e1, e1b, e8 in tools/live_records16.json, regenerate, rebuild\"",
            matching, jb(wp::kAcquisitionConfirmed));
    live_ui::emit(f,observedUI,stable);
    live_ui::prior=observedUI;
    live_ui::eligible=stable && matching==6;
    live_ui::priorFocus=initialFocus==midiFocus() ? initialFocus : MidiFocus{};
    live_ui::priorEpoch=state.scopeEpoch;
    // Report O5 exactly as observed. Distinguish a virgin history from a non-default setting.
    if (stable && matching==5 && editsConfirmed() &&
        obs[4].why && !strcmp(obs[4].why,"settings_not_initialized_yet(no_history_add_so_far)") &&
        live_ui::blankHistory(h0) && live_ui::blankHistory(h1) && h0.impl==h1.impl &&
        live_ui::priorFocus.window && live_ui::priorFocus.window==observedUI.window && live_ui::mergeRead(false)) {
        auto& first=live_ui::first;
        first.manager=h1.history; first.impl=h1.impl; first.historyToken=h1.token;
        first.frame=observedUI.window; first.available=true;
    }
    if (live_ui::eligible || live_ui::first.available) live_ui::stoppedAt()=t1;
    fprintf(f,",\"initial_history_observed\":%s",jb(live_ui::first.available));
    fputs(",\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}

// ── the report-only pass of the write targets (no host call): approves ONLY the next rung ──
#include "host16_midi_report.inc"
// W1 has been prepared by the client. All of these ordinary grants need the same
// project-scoped history read. A target report already computes every row once.
// Return only the exact missing ancestry, never unrelated lower-numbered levels.
// Keep the transport, automation-preview and project-specific paths separate.
static uint32_t historyPath(unsigned n, const bool* matched) {
    if (!granted(1) || !ws.stepHistory || ws.proofRoot != scopeRoot()) return 0;
    uint32_t result = 0;
    while (n && !granted(n)) {
        switch (n) {
            case 2: case 3: case 4: case 8: case 9: case 10: case 11: case 12: break;
            default: return 0;
        }
        const auto& row = host16_rungs::kRungs[n];
        if (row.proof != host16_rungs::kHistoryRead || rungRefusal(n) || (matched && !matched[n])) return 0;
        result |= host16_rungs::bit(n);
        n = row.base;
    }
    return n && granted(n) ? result : 0;
}
static void opWriteTargets(FILE* f, const char* op) {
    // R19-I: inspect_write_call_targets[:rung=<n>]: approves one rung, the next one (default) or the ungranted rung named
    long long askedRung = 0; bool wantChain = false, scoped = false, clipTime317 = false;
    if (*argsOf(op)) {
        static const char* const keys[] = {"rung","history_chain","focus","clip_time"}; const char* rs = nullptr; size_t rn = 0; int rc1 = 0;
        if (!wc::onlyKeys(argsOf(op), keys, 4) || !wc::sectionValue(argsOf(op), "rung", rs, rn, rc1) || !wc::parseInt(rs, rn, 1, wc::kMaxWriteLevel, askedRung))
            return refuseWrite(f, "write_call_target_report_takes_only_rung=<1_to_" HOST16_MAX_RUNG_TEXT ">");
        if (wc::sectionValue(argsOf(op), "history_chain", rs, rn, rc1)) {
            if (rn != 1 || *rs != '1') return refuseWrite(f, "invalid_history_chain_option");
            wantChain = true;
        } else if (rc1) return refuseWrite(f, "duplicate_history_chain_option");
        if (wc::sectionValue(argsOf(op), "focus", rs, rn, rc1)) {
            if (rn != 1 || *rs != '1') return refuseWrite(f, "invalid_focus_report_option");
            scoped = true;
        } else if (rc1) return refuseWrite(f, "duplicate_focus_report_option");
        if (wc::sectionValue(argsOf(op), "clip_time", rs, rn, rc1)) {
            if (!scoped || wantChain || (askedRung != 1 && askedRung != 2) || rn != 1 || *rs != '1')
                return refuseWrite(f, "invalid_clip_time_report_option");
            clipTime317 = true;
        } else if (rc1) return refuseWrite(f, "duplicate_clip_time_report_option");
        const bool bindW5 = !wantChain && askedRung == host16_project_core::kTransportRung && !pr::hasRoot();
        if (granted(static_cast<unsigned>(askedRung)) && !bindW5) return refuseWrite(f, "this_rung_is_already_granted");
    }
    for (auto& a : ws.approval) a = false;
    gateLogReset();
    const unsigned next = askedRung ? static_cast<unsigned>(askedRung) : ws.level + 1;
    // The requested rung and each ancestor it would actually grant must retain all
    // existing checks. W2 includes track management and audio. Automation depends
    // on W2 + W3. Rung 5 belongs to both tracks and project. The original call
    // checks remain mandatory on use, independently of this report.
    static_assert(wc::kMaxWriteLevel==16,"review the focused target report when the ladder changes");
    const uint32_t requestMask = scoped ? (wantChain ? historyPath(next,nullptr) : host16_rungs::bit(next)) : 0;
    if (scoped && !requestMask) return refuseWrite(f,"unavailable_history_path_for_focused_report");
    auto needs = [&](unsigned k){ return !scoped || (requestMask & host16_rungs::bit(k))!=0; };
    const bool automationWanted = needs(6)||needs(7)||needs(8);
    const bool trackWanted = needs(2)||needs(5)||automationWanted||needs(9)||needs(10)||needs(11)||needs(12);
    const bool midiWanted = trackWanted||needs(3)||needs(4);
    const bool audioWanted = trackWanted; // W2 also covers the audio state checks.
    const bool projectWanted = needs(5)||needs(13)||needs(14)||needs(15)||needs(16);
    bool stageOk[wc::kMaxWriteLevel + 1]; for (unsigned k = 0; k <= wc::kMaxWriteLevel; ++k) stageOk[k] = k > 0;   // W5..W12: set by trackReport / autoWriteReport
    static Registry g; static History h;
    const bool reg = state.report.passed && guardedRegistry(g);
    const unsigned long long reportEpoch = state.scopeEpoch;
    uintptr_t primary = 0, history = 0, node = 0, pool = 0; static Cmd c;
    auto find = [&] {
        NativeRegionCacheScope regions;
        if (!reg || !g.activeRoot) return;
        primary = g.activeRoot - cg::kRootInPrimary;
        uintptr_t impl = 0; ObjectCheck oc;
        if (rdv(primary + wf::kImplInRootPrimary, impl) && checkObject(oc, "mroot_impl", impl, wf::kImplVtRva, wf::kImplClass, 0)) {
            rdv(impl + wf::kHistoryInImpl, history);
            if (history) rdv(history + wf::kHistoryCurrent, node);
            rdv(impl + wf::kPoolInImpl, pool);
        } else stageOk[1] = false;
        rdv(state.base + wf::kCommandSingletonRva, c.primary);
        ObjectCheck cc;
        if (c.primary && checkObject(cc, "command_manager", c.primary, wf::kCommandPrimaryVtRva, wf::kCommandClass, 0)) c.iface = c.primary + wf::kCommandIfaceInPrimary;
        else stageOk[2] = false;
    };
    if (!H16_GUARD(find, "host16_write_report_find")) { stageOk[1] = stageOk[2] = false; }
    if (!reg || !g.activeRoot) stageOk[1] = false;
    fputs("\"ok\":true,\"read_only\":true,\"report_only\":true,\"host_verified_on_build\":false,\"targets\":[", f);
    bool emittedTarget317 = false;
    for (size_t i = 0; i < wp::kWriteTargetCount; ++i) {
        const auto& e = wp::kWriteTargets[i]; const unsigned st = wp::kWriteTargetStage[i];
        if (clipTime317 && st != next) continue;
        uintptr_t object = 0, imageVt = 0; const char* role = "image_vtable_not_instantiated_before_use";
        if (!strncmp(e.id, "w.history.", 10)) { object = history; role = "active_project_history"; }
        else if (!strcmp(e.id, "w.root.isModified(memory)")) { object = primary; role = "active_root_primary"; }
        else if (!strcmp(e.id, "w.node.entry(memory)")) { object = node; role = "history_current_node"; if (!node) { imageVt = state.base + e.vtableRva; role = "image_vtable_history_empty"; } }
        else if (!strncmp(e.id, "w.cmd.", 6)) { object = c.iface; role = "command_manager_interface"; }
        else if (!strcmp(e.id, "w.broker.lookup")) { object = state.base + calls::facts::kStaticContextRva + wf::kBrokerInContext; role = "static_plugin_context_broker"; }
        else if (!strcmp(e.id, "w.root.context")) { object = reg ? g.activeRoot : 0; role = "active_root_interface"; }
        else if (!strcmp(e.id, "w.pool.modified(memory)")) { object = pool; role = "active_project_pool"; }
        else imageVt = state.base + e.vtableRva;
        cg::GateResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = cg::check(state.report.image, state.base, object, &e, e.role == calls::Role::Call, Reader{}, imageVt); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!object && !imageVt) r.why = "object_not_present";
        else if (!H16_GUARD(body, "host16_write_report_gate")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        if (!r.ok) stageOk[st] = false;
        if (emittedTarget317) fputc(',', f);
        emittedTarget317 = true;
        fputs("{\"id\":", f); js(f, e.id); fprintf(f, ",\"stage\":%u,\"role\":", st); js(f, cg::roleName(e.role));
        fputs(",\"object_source\":", f); js(f, role); fputs(",\"object_class\":", f); js(f, r.seen.rttiOk ? r.seen.rtti : nullptr);
        fputs(",\"expected_class\":", f); js(f, e.rttiClass); fprintf(f, ",\"expected_this_offset\":%u,\"slot\":%u,\"expected_target_rva\":", e.thisOffset, e.slot); jhex(f, e.targetRva);
        fprintf(f, ",\"class_ok\":%s,\"vtable_ok\":%s,\"slot_ok\":%s,\"pin_ok\":%s,\"body_digest_ok\":%s,\"confidence\":\"high\",\"callable\":%s,\"gate_ok\":%s,\"why\":",
                jb(r.classOk), jb(r.vtableOk), jb(r.slotOk), jb(r.pinOk), jb(r.bodyOk), jb(e.callable), jb(r.ok));
        js(f, r.why); fputs("}", f);
    }
    fputs("],\"bodies\":[", f);
    bool emittedBody317 = false;
    for (size_t i = 0; i < sizeof(wp::kWriteBodies) / sizeof(wp::kWriteBodies[0]); ++i) {
        if (clipTime317 && wp::kWriteBodyStage[i] != next) continue;
        cg::BodyResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = wbody(wp::kWriteBodies[i].id); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_write_report_body")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        if (!r.ok) stageOk[wp::kWriteBodyStage[i]] = false;
        if (emittedBody317) fputc(',', f);
        emittedBody317 = true;
        fputs("{\"id\":", f); js(f, wp::kWriteBodies[i].id); fprintf(f, ",\"stage\":%u,\"pin_ok\":%s,\"body_digest_ok\":%s,\"ok\":%s,\"why\":", wp::kWriteBodyStage[i], jb(r.pinOk), jb(r.bodyOk), jb(r.ok));
        js(f, r.why); fputs("}", f);
    }
    fputs("],\"refused\":[", f);
    for (size_t i = 0; i < sizeof(wp::kWriteRefused) / sizeof(wp::kWriteRefused[0]); ++i) {
        const auto& x = wp::kWriteRefused[i];
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, x.id); fputs(",\"confidence\":", f); js(f, x.confidence); fputs(",\"reason\":", f); js(f, x.reason);
        fputs(",\"never_called\":true,\"live_observation_that_resolves_it\":", f); js(f, x.liveResolver); fputs("}", f);
    }
    fputc(']',f);
    if (midiWanted && !clipTime317) midiTargetReport(f,stageOk);
    if (trackWanted) trackReport(f,stageOk,clipTime317);
    if (audioWanted) a9::report(f,stageOk);
    if (projectWanted) pr::report(f,stageOk);
    if (automationWanted) {
        fputs(",\"automation_rows\":[", f);
        autoWriteReport(f,stageOk);
        fputc(']',f);
    }
    if (clipTime317) fputs(",\"clip_time_targets_v1\":true", f);
    ++ws.reports;
    const bool readTop = state.probeLevel == rc::kMaxProbeLevel && !state.latched;
    ws.approvalEpoch = reportEpoch; ws.approvalRoot = reg ? g.activeRoot : 0;
    if (next <= wc::kMaxWriteLevel) ws.approval[next] = state.report.passed && readTop && stageOk[next] && !rungRefusal(next) &&
        reportEpoch == ws.scopeEpoch && freshProject(ws.approvalRoot, reportEpoch);   // R17-I: never approves an aggregate rung on an unconfirmed build
    ws.historyChainMask = 0;
    if (wantChain) {
        if (ws.approval[next]) ws.historyChainMask = historyPath(next, stageOk);
        if (!ws.historyChainMask) ws.approval[next] = false;
        fprintf(f, ",\"history_chain_mask\":%u,\"active_root\":", static_cast<unsigned>(ws.historyChainMask));
        jhex(f, ws.approvalRoot);
    }
    ws.approvalMs = nowMs(); ws.approvalDrops = state.drops;
    noteActivity();
    if (scoped) {
        fprintf(f,",\"focused_targets_v1\":true,\"requested_mask\":%u,\"stage_targets_match\":{",static_cast<unsigned>(requestMask));
        bool sep=false;
        for (unsigned k=1;k<=wc::kMaxWriteLevel;++k) if(needs(k)){
            fprintf(f,"%s\"%u\":%s",sep?",":"",k,jb(stageOk[k]));sep=true;
        }
        if(!wantChain){fputs("},\"active_root\":",f);jhex(f,ws.approvalRoot);}
        else fputc('}',f);
        fprintf(f,",\"read_level_3\":%s,\"approves_only_write_level\":",jb(readTop));
    } else fprintf(f, ",\"stage_targets_match\":{\"1\":%s,\"2\":%s,\"3\":%s,\"4\":%s},\"read_level_3\":%s,\"approves_only_write_level\":",
            jb(stageOk[1]), jb(stageOk[2]), jb(stageOk[3]), jb(stageOk[4]), jb(readTop));
    if (next <= wc::kMaxWriteLevel) fprintf(f, "%u", next); else fputs("null", f);
    fprintf(f, ",\"next_write_level_approved\":%s,\"approval_expires_in_ms\":%llu,\"host_calls_this_request\":0,", jb(next <= wc::kMaxWriteLevel && ws.approval[next]), kApprovalMs);
    emitLevelMembers(f); fputc(',', f);
    issueNonce(f); fputs("}", f);
}

static bool proofHeld(host16_rungs::Proof p) {
    using namespace host16_rungs;
    switch (p) {
        case kTransportRead: return state.stepTransport || ws.stepTransport;
        case kHistoryRead: return ws.stepHistory;
        case kCommandVerified: return ws.stepCommand;
        case kNoteEditUndone: return ws.stepEdit;
        case kBatchUndone: return ws.stepBatch;
        case kAutomationPreview: return autoProof(6);
        case kAutomationEditUndone: return autoProof(7);
        case kRenameUndone: return ws.stepRename;
        case kArrangementUndone: return ws.stepRung[11];
        case kTransportPosition: return pr::positionProof();   // R18-D
        case kSaveCopyVerified: return pr::saveCopyProof();    // R18-D
        default: return false;
    }
}
// set_write_level:<n>[:pid=<pid>:nonce=<16 hex>] (the grammar of set_read_chain_probe_level). R19-I: with pid + nonce an
// ungranted rung is raised (also one below the highest granted rung); without them the request lowers to n.
static void opSetWriteLevel(FILE* f, const char* op) {
    const char* arg = strchr(op, ':');
    unsigned wanted = 99; unsigned long pid = 0; unsigned long long nonce = 0; bool hasPid = false, hasNonce = false, malformed = false;
    bool wantChain = false; bool newWav = false, newRender = false; bool saveCurrent = false; bool newCopy = false, documentParent199 = false; bool hasSandbox = false; std::string sandboxHex;   // R18-D: sandbox_hex=<utf8 hex> (W5 / W13 / W14 / W15 raise only)
    const size_t digits = !arg || arg[1] < '0' || arg[1] > '9' ? 0 : arg[2] >= '0' && arg[2] <= '9' && arg[1] != '0' ? 2 : 1;   // R19-I: two-digit rungs
    if (digits && (!arg[1 + digits] || arg[1 + digits] == ':')) {
        wanted = digits == 1 ? static_cast<unsigned>(arg[1] - '0') : static_cast<unsigned>((arg[1] - '0') * 10 + (arg[2] - '0'));
        const char* p = arg + 1 + digits;
        while (*p == ':') {
            ++p;
            if (!strncmp(p, "pid=", 4) && !hasPid) {
                const char* v = p + 4;
                size_t size = strcspn(v, ":");
                long long owner = 0;
                if (size>10 || !wc::parseInt(v, size, 1, 0xffffffffLL, owner)) { malformed = true; break; }
                hasPid = true; pid = static_cast<unsigned long>(owner); p = v + size;
            }
            else if (!strncmp(p, "nonce=", 6) && !hasNonce) {
                const char* v = p + 6;
                if (strcspn(v, ":") != 16) { malformed = true; break; }
                char canonical[16];
                for (size_t j = 0; j < 16; ++j)
                    canonical[j] = v[j] >= 'A' && v[j] <= 'F' ? static_cast<char>(v[j] + ('a'-'A')) : v[j];
                if (!wc::parseHex64(canonical, 16, nonce)) { malformed = true; break; }
                hasNonce = true; p = v + 16;
            }
            else if (!strncmp(p,"history_chain=1",15) && !wantChain && (!p[15] || p[15]==':')) { wantChain = true; p += 15; }
            else if (!strncmp(p,"save_current=1",14) && !saveCurrent && (!p[14] || p[14]==':')) { saveCurrent = true; p += 14; }
            else if (!strncmp(p,"new_copy=1",10) && !newCopy && (!p[10] || p[10]==':')) { newCopy = true; p += 10; }
            else if (!strncmp(p,"new_render=1",12) && !newRender && (!p[12] || p[12]==':')) { newRender = true; p += 12; }
            else if (!strncmp(p,"new_wav=1",9) && !newWav && (!p[9] || p[9]==':')) { newWav = true; p += 9; }
            else if (!strncmp(p, "document_parent=1", 17) && !documentParent199 && (!p[17] || p[17] == ':')) {
                documentParent199 = true; p += 17;
            }
            else if (!strncmp(p, "sandbox_hex=", 12) && !hasSandbox) {   // R18-D
                const char* v = p + 12; size_t k = 0;
                while (v[k] && v[k] != ':' && k <= 8 * host16_project_core::kMaxPath) ++k;
                if (!k || k > 8 * host16_project_core::kMaxPath) { malformed = true; break; }
                sandboxHex.assign(v, k); hasSandbox = true; p = v + k;
            }
            else { malformed = true; break; }
        }
        if (*p) malformed = true;
    } else malformed = true;
    const unsigned before = ws.level;
    auto answer = [&](bool ok, const char* why) {
        if (!ok && wanted > before && wanted <= wc::kMaxWriteLevel) ++ws.raiseRefusals;
        fprintf(f, "\"ok\":%s,\"write_level\":%u,\"previous_write_level\":%u,\"requested_write_level\":", jb(ok), ws.level, before);
        if (wanted <= wc::kMaxWriteLevel) fprintf(f, "%u", wanted); else fputs("null", f);
        fputs(",\"write_level_name\":", f); js(f, wc::levelName(ws.level)); fputs(",\"error\":", f); js(f, why);
        if (const char* never = !ok && wanted && wanted <= wc::kMaxWriteLevel ? rungRefusal(wanted) : nullptr) if (never == why) { fputs(",\"live_observation_that_resolves_it\":", f); js(f, rungResolver(wanted, never)); }
        if (ok && wantChain) {
            fprintf(f, ",\"history_chain_mask\":%u,\"active_root\":",static_cast<unsigned>(ws.historyChainMask));
            jhex(f, ws.approvalRoot);
        }
        fprintf(f, ",\"read_probe_level\":%u,\"host_state_changed\":false,\"bridge_local_state_only\":true}", state.probeLevel);
    };
    if (malformed) return answer(false, "write_level_request_malformed");
    if (wanted > wc::kMaxWriteLevel) return answer(false, "write_level_must_be_0_to_" HOST16_MAX_RUNG_TEXT);
    if (documentParent199 && (wanted != host16_project_core::kTransportRung || !hasPid || !hasNonce ||
                              !hasSandbox || pr::hasRoot() || wantChain || saveCurrent || newCopy || newWav || newRender))
        return answer(false, "document_parent_only_for_first_w5_binding");
    if (newCopy && (wantChain || newWav || saveCurrent || hasSandbox || !hasPid || !hasNonce ||
                    wanted != host16_project_core::kSaveCopyRung || granted(wanted) || pr::hasFileRoot()))
        return answer(false, "new_copy_only_for_an_ordinary_w15_request");
    if (saveCurrent && (wantChain || newWav || hasSandbox || !hasPid || !hasNonce ||
                        wanted != host16_project_core::kSaveRung || granted(wanted)))
        return answer(false, "save_current_only_for_an_ordinary_w16_request");
    if (newRender && (wantChain || hasSandbox || newWav || saveCurrent || newCopy || !hasPid || !hasNonce ||
                      wanted != host16_project_core::kRenderRung || granted(wanted) || pr::hasFileRoot()))
        return answer(false, "new_render_only_for_an_ordinary_unbound_w13_request");
    if (newWav && (wantChain || hasSandbox || !hasPid || !hasNonce || wanted != host16_project_core::kExportRung ||
                   granted(wanted) || pr::hasFileRoot()))
        return answer(false, "new_wav_only_for_an_ordinary_w14_request");
    if (wantChain && (!wanted || !hasPid || !hasNonce || hasSandbox || granted(wanted)))
        return answer(false, "history_chain_needs_fresh_target_and_report");
    // A transport command may already own W5. Bind the sandbox once, through the same
    // nonce, approval and project checks as an initial raise, without dropping any grants.
    const bool binding = hasSandbox && wanted == host16_project_core::kTransportRung && granted(wanted) && !pr::hasRoot();
    if (hasSandbox && ((granted(wanted) && !binding) || !host16_project_core::sandboxRung(wanted))) return answer(false, "sandbox_given_only_at_the_w5_w13_w14_or_w15_raise");   // R18-D
    if (!wanted || (granted(wanted) && !binding) || (wanted < ws.level && !hasPid && !hasNonce && !hasSandbox)) {   // R19-I: lowering (or staying)
        const uint32_t kept = host16_rungs::keepUpTo(ws.grants, wanted);
        if (kept != ws.grants) {
            ++ws.drops; ws.lastDrop = "lowered_by_request"; setGrants(kept);
            for (auto& a : ws.approval) a = false;
            if (!ws.level) ws.raisedAtMs = 0;
        }
        if (ws.level) wuse();
        return answer(true, nullptr);
    }
    if (const char* never = rungRefusal(wanted)) return answer(false, never);   // R17-I; R19-I: only the rungs that edit through the aggregate
    if (state.processLatched) return answer(false, "probe_latched_for_process_after_cpp_exception");
    if (!hasPid || !hasNonce) return answer(false, "write_raise_requires_pid_and_nonce_from_status_or_report");
    if (pid != GetCurrentProcessId()) return answer(false, "write_raise_pid_is_not_this_process");
    if (!state.nonceOutstanding || nonce != state.nonce) return answer(false, "write_raise_nonce_stale_or_replayed");
    state.nonceOutstanding = false;   // single use, consumed by this attempt whatever follows
    if (nowMs() - state.nonceIssuedMs > kNonceLifetimeMs) return answer(false, "write_raise_nonce_expired");
    if (!wantChain && !granted(host16_rungs::kRungs[wanted].base)) return answer(false, "write_level_raise_one_step_at_a_time");   // R19-I: its base rung first (W1..W4: the rung below)
    if (state.probeLevel != rc::kMaxProbeLevel || state.latched) return answer(false, "read_probe_level_3_required_below_the_write_ladder");
    if (const char* refusal = hostCallRefusal()) return answer(false, refusal);
    const auto& rung = host16_rungs::kRungs[wanted];
    {   // R19-I: the proofs are this project's: another active project starts from none
        static Registry now;
        if (!guardedRegistry(now) || !now.activeRoot) return answer(false, now.error ? now.error : "no_current_project");
        proofsFor(now.activeRoot);
    }
    if (wanted == 1 && state.stepTransport) ws.stepTransport = true;
    // Independent preconditions. A bound-document save is authorized here and
    // binds its own file in raiseCheck below; it never claims a W15 copy was made.
    const bool proof = proofHeld(rung.proof) || (saveCurrent && rung.proof==host16_rungs::kSaveCopyVerified);
    if (!proof) return answer(false, rung.proofMissing);
    if (!ws.approval[wanted]) return answer(false, "run_inspect_write_call_targets_until_this_rungs_targets_match");
    if (ws.approvalEpoch != ws.scopeEpoch || ws.proofRoot != ws.approvalRoot || !freshProject(ws.approvalRoot, ws.approvalEpoch)) {
        forget(); return answer(false, "write_approval_project_changed_run_inspect_write_call_targets_again");
    }
    if (nowMs() - ws.approvalMs > kApprovalMs || ws.approvalDrops != state.drops) { ws.approval[wanted] = false; expire("write_report_only_approval_expired"); return answer(false, "write_report_only_approval_expired_rerun_inspect_write_call_targets"); }
    if (wantChain) {
        if (!ws.historyChainMask || historyPath(wanted, nullptr) != ws.historyChainMask)
            return answer(false, "write_history_chain_changed_before_raise");
    } else if (ws.historyChainMask) return answer(false, "write_history_chain_requires_matching_opt_in");
    if (const char* why = pr::raiseCheck(wanted, hasSandbox, sandboxHex, newWav || newRender, saveCurrent, newCopy, documentParent199)) return answer(false, why);   // R18-D: the project rungs' sandbox (installed on success) and one-shot proofs
    ws.approval[wanted] = false;   // consumed
    if (!ws.level) ws.raisedAtMs = nowMs();
    setGrants(ws.grants | (wantChain ? ws.historyChainMask : host16_rungs::bit(wanted))); ws.readDropsAtRaise = state.drops; wuse();
    answer(true, nullptr);
}

// R19-I: true only when the open-project list was read completely and this root is not in it (15: bridge-receipt-ledger.hpp releases the
// receipts of closed projects; without it a receipt whose outcome was never settled blocks its family until a restart)
static bool projectClosed(uintptr_t root) {
    static Registry g;
    if (!root || !guardedRegistry(g)) return false;
    for (int i = 0; i < g.count && i < kMaxOpenProjects; ++i) if (g.projects[i].root == root) return false;
    return true;
}
static void emitOperationLevels(FILE* f);   // host16_op_levels.inc
static void opLadder(FILE* f, const char* op) {
    if (*argsOf(op)) return refuseWrite(f, "inspect_write_ladder_takes_no_arguments");
    fputs("\"ok\":true,\"read_only\":true,", f); emitLevelMembers(f);
    fprintf(f, ",\"read_probe_level\":%u,\"steps\":{\"transport_read\":%s,\"history_read\":%s,\"command_verified\":%s,\"edit_undone_exactly\":%s}",
            state.probeLevel, jb(state.stepTransport), jb(ws.stepHistory), jb(ws.stepCommand), jb(ws.stepEdit));
    fprintf(f, ",\"track_steps\":{\"w4_edit_undone_exactly\":%s,\"rename_undone_exactly\":%s,\"track_command_undone_exactly\":%s,\"locators_restored_exactly\":%s,\"arrangement_edit_undone_exactly\":%s},"
               "\"track_approvals\":{\"9\":%s,\"10\":%s,\"5\":%s,\"11\":%s,\"12\":%s}",
            jb(ws.stepBatch), jb(ws.stepRename), jb(ws.stepRung[10]), jb(ws.stepRung[5]), jb(ws.stepRung[11]),
            jb(ws.approval[9]), jb(ws.approval[10]), jb(ws.approval[5]), jb(ws.approval[11]), jb(ws.approval[12]));   // R18-B
    fprintf(f, ",\"approvals\":{\"1\":%s,\"2\":%s,\"3\":%s,\"4\":%s},\"counters\":{\"host_calls\":%llu,\"commands_executed\":%llu,\"edits_submitted\":%llu,\"undos_executed\":%llu,\"refusals\":%llu,\"busy_yields\":%llu,\"drops\":%llu,\"raise_refusals\":%llu},\"last_drop\":",
            jb(ws.approval[1]), jb(ws.approval[2]), jb(ws.approval[3]), jb(ws.approval[4]), ws.hostCalls, ws.commandsExecuted, ws.editsSubmitted, ws.undosExecuted, ws.refusals, ws.busy, ws.drops, ws.raiseRefusals);
    js(f, ws.lastDrop);
    fputs(",\"clip_time_targets_v1\":true,\"history_chain_v1\":true,\"focused_targets_v1\":true,\"next_only_v1\":true,\"stages\":[", f);
    for (unsigned s = 1; s <= wc::kMaxWriteLevel; ++s) {
        if (s > 1) fputc(',', f);
        fprintf(f, "{\"write_level\":%u,\"name\":", s); js(f, wc::levelName(s)); fputs(",\"operations\":", f); js(f, host16_rungs::kRungs[s].operations);
        const auto& rg = host16_rungs::kRungs[s]; const char* refused = rungRefusal(s);   // R19-I
        fprintf(f, ",\"granted\":%s,\"base_level\":%u,\"proof\":", jb(granted(s)), rg.base); js(f, host16_rungs::kProofNames[rg.proof]); fprintf(f, ",\"proof_held\":%s,\"approved\":%s,\"refused\":", jb(proofHeld(rg.proof)), jb(ws.approval[s])); js(f, refused);
        fputs(",\"wired\":[", f);
        bool comma = false;
        for (size_t i = 0; i < wp::kWriteTargetCount; ++i) if (wp::kWriteTargetStage[i] == s) { if (comma) fputc(',', f); comma = true; js(f, wp::kWriteTargets[i].id); }
        trackLadderWired(f, s, comma);   // R18-B
        pr::ladderWired(f, s, comma);    // R18-D
        fputs("]}", f);
    }
    fputs("],\"refused\":[", f);
    for (size_t i = 0; i < sizeof(wp::kWriteRefused) / sizeof(wp::kWriteRefused[0]); ++i) {
        const auto& x = wp::kWriteRefused[i];
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, x.id); fputs(",\"confidence\":", f); js(f, x.confidence); fputs(",\"reason\":", f); js(f, x.reason); fputs(",\"live_observation_that_resolves_it\":", f); js(f, x.liveResolver); fputs("}", f);
    }
    fputs("]", f); emitOperationLevels(f);
    fputs(",\"command_whitelist\":[", f);
    for (size_t i = 0; i < wc::kWhitelistCount; ++i) { if (i) fputc(',', f); fputs("{\"category\":", f); js(f, wc::kWhitelist[i].category); fputs(",\"name\":", f); js(f, wc::kWhitelist[i].name); fputs(",\"readback\":", f); js(f, wc::kWhitelist[i].readback); fprintf(f, ",\"write_level\":%u,\"live_verified\":%s}", wc::kWhitelist[i].minLevel, jb(wc::kWhitelist[i].liveVerified)); }
    fputs("],\"p7\":{\"absolute_cycle\":true,\"ordinary_command_catalog\":true,\"query_only_known_names\":true,"
          "\"unrestricted_dispatch\":false,\"verified_on_host\":false,\"phrase_idle_v1\":true},\"instrument_stack_command\":{\"category\":", f); js(f, host16_stack::kStackCommandCategory); fputs(",\"name\":", f); js(f, host16_stack::kStackCommandName);   // R19-N2
    fprintf(f, ",\"write_level\":2,\"needs\":\"expected_root, expected_history, expected_tracks (the user's selection)\",\"reachable\":%s,\"refusal\":", jb(stackCommandConfirmed() && tr::stackMembersConfirmed()));
    js(f, !stackCommandConfirmed() ? host16_stack_confirm::kCommandUnconfirmedReason : !tr::stackMembersConfirmed() ? host16_stack_confirm::kMembersUnconfirmedReason : nullptr);
    fprintf(f, "},\"receipt\":");
    if (receipt.valid) fprintf(f, "{\"serial\":%llu,\"part\":\"%llx\",\"interaction_bound\":%s}", receipt.serial, static_cast<unsigned long long>(receipt.part), jb(receipt.initialClaim!=0)); else fputs("null", f);
    fprintf(f, ",\"edit_rungs_reachable\":%s,\"edit_rungs_refusal\":", jb(editsConfirmed()));   // R17-I: S3 / S4 (W3 / W4) on this build
    js(f, editsConfirmed() ? nullptr : host16_write_confirm::kEditUnconfirmedReason);
    fprintf(f, ",\"acquisition_confirmed_by_data\":%s,\"undo_steps\":\"as_cubase15(one_submit_unique_label_no_group_no_wait)\"", jb(acquisitionConfirmed()));
#if defined(HOST16_WRITE_TEST_CONFIRM) || defined(HOST16_WRITE_TEST_BUTTONS)
    fputs(",\"offline_test_hooks_compiled\":true", f);
#else
    fputs(",\"offline_test_hooks_compiled\":false", f);
#endif
// R18-A>>
    autoLadderMembers(f);
    pr::ladder(f);   // R18-D: project_rungs
// R18-A<<
    fputs(",\"host_calls_this_request\":0,\"host_verified_on_build\":false}", f);
}

// Additional optional full-scope suffix for an explicitly co-operative action.
// Untagged requests retain their existing wire format, including background operation.
// Bind the stop point, visible project, interaction epoch and current history together.
namespace live_ui {
struct Hold {
    Expected claimScope;
    bool valid=false, bound=false;
    uint64_t history=0;
    uintptr_t window=0;
    std::string body;
    const char* original=nullptr;
    const char* nameBytes=nullptr;
    size_t nameSize=0;
    explicit Hold(const char* args,bool rename=false) : claimScope(args?args:""), original(args) {
        if (!claimScope.ok || !args) return;
        const auto field=strstr(args,":expected_history=");
        if (!field) { valid=!claimScope.owns; return; }
        if (!claimScope.owns || !eligible || claim!=prior.request || first.active) return;
        if (!field[1] || field==args) return;
        const auto opt=field+1;
        static const char* const keys[]={"expected_history","expected_project_hwnd","expected_observation","expected_name_utf8_hex"};
        if (!wc::onlyKeys(opt,keys,rename?4:3) || !argHex(opt,keys[0],history) || !history ||
            !midiWindowPin(opt,window) || !window || window!=prior.window) return;
        const char* ignored=nullptr;size_t n=0;int count=0;
        if (!wc::sectionValue(opt,keys[0],ignored,n,count) || count!=1 ||
            !wc::sectionValue(opt,keys[2],ignored,n,count) || count!=1) return;
        if (rename && (!wc::sectionValue(opt,keys[3],nameBytes,nameSize,count) || count!=1 || !nameSize)) return;
        body.assign(args,static_cast<size_t>(field-args));
        valid=bound=true;
    }
    const char* args() const {return bound?body.c_str():original;}
    bool before(const History& h) const {
        return valid && (!bound || (h.token==history && idle(h) && handoff(h.root)));
    }
    bool after(uintptr_t root) const {
        return valid && (!bound || handoff(root));
    }
    bool position(const History& h,const TransportMemory& afterMove) const {
        if (!bound) return valid;
        static History current;
        if (!valid || !guardedHistory(current,h.root) || !sameHistory(h,current) ||
            !afterMove.models[0].ok) return false;
        auto& priorPosition=stoppedAt().models[0].stored;
        const auto old=priorPosition;
        priorPosition=afterMove.models[0].stored;
        // Check the entire frozen frame and the current host again. Only the verified
        // position is allowed to advance. Do not acquire a new UI sample as the owner.
        if (handoff(h.root,&afterMove) && handoff(h.root)) return true;
        priorPosition=old;
        return false;
    }
};
}

// R18-A>>
#include "host16_automation_write.inc"
// R18-A<<
#include "host16_tracks_write.inc"   // R18-B: tracks / arrangement writes (W5, W9..W12), inside namespace wr
#include "host16_parts_observe.inc"
// E-A2/E-A4 are memory observations routed through writeOwns, not rc::OpRow.
// Do not inherit a grant or require one. Check health again after wcheck().
static const char* audioObservationHealth() {
    if (!state.started || !state.exactIdentity || !state.report.passed) return "read_chain_self_check_failed";
    if (state.processLatched) return "probe_latched_for_process_after_cpp_exception";
    if (state.latched) return "probe_latched_after_mismatch";
    if (state.hostFault) return "probe_disabled_after_host_fault";
    return nullptr;
}
#include "host16_audio_scope.inc"     // P9: explicit audio reads only
#include "host16_audio_edit.inc"      // P9 batch 1: audio event edits (W11)
#include "host16_project.inc"        // R18-D: transport (W5), render in place, export, save copy, save (W13..W16), namespace wr::pr
#define HOST16_IMPORT_HAVE_AUDIO_EVENT_TOKEN 1   // P9 b2: lane b1 is in this build: wr::audioEventToken answers the detail form
#include "host16_audio_import.inc"   // P9 b2: source files, pool read, headless WAV import + receipts, namespace wr::ai (after pr)
#undef HOST16_IMPORT_HAVE_AUDIO_EVENT_TOKEN
#include "host16_part_smf16.inc"
#include "host16_parts_exchange.inc"
#include "host16_part_create33.inc"

#include "host16_timecmd.inc"
// A verified last MIDI / track-command receipt is optional Undo history, not an unsettled edit.
// The arrangement family's own receipts (including P9 when present) are checked by partScope.
#include "host16_part_split16.inc"
#include "host16_part_select16.inc"
#include "host16_note_selection.inc"
#include "host16_audio_unfade.inc"
// In wr, after host16_audio_unfade.inc. See the P318 review for registration evidence.
// No new host target or slot. A Part selection is an input to these two Edit commands.
// No focus change, automatic Undo, replay, fallback or re-creation of events.
namespace select16 {
namespace copies318 {
namespace geometry = host16_part_geometry;
struct Entry {
    uintptr_t id, track, data;
};
struct Frame {
    std::vector<Entry> rows;
    std::vector<uintptr_t> cohort;
    bool complete=false;
    bool measured=false;
    const Entry* get(uintptr_t id) const {
        for (const auto& row: rows) if (row.id==id) return &row;
        return nullptr;
    }
    void group(const Entry& source) {
        if (!source.data) return;
        for (const auto& row: rows) if (row.data==source.data) cohort.push_back(row.id);
        measured=true;
    }
    bool certain() const { return measured && complete; }
};
struct Context {
    const ps::Request* input=nullptr;
    uintptr_t root=0, source=0, result=0;
    unsigned long long epoch=0, request=0;
    bool duplicate=false, noChange=false, haveGeometry=false;
    unsigned unexpectedExtraParts=0;
    mutable const char* refused=nullptr;
    bool firstKnown=false, lastKnown=false;
    uintptr_t firstHead=0, lastHead=0;
    Store store{};
    HWND recipient=nullptr, activeWindow=nullptr, focusedChild=nullptr;
    Cmd service{};
    geometry::Raw raw{};
    Frame before, after;
    std::unordered_set<uintptr_t> existing;
};
static const char* title(bool duplicate) {
    return duplicate ? "Duplicate as Shared Copy" : "To Real Copy";
}
static bool bound(const Context& x) {
    return x.request==requestIdNow && granted(11) && freshProject(x.root,x.epoch) &&
           !state.hostFault && !state.latched && !state.processLatched;
}
// A stable relation is the same formal MIDI Part data, not equal content, names or positions.
// Use the already selected Project census. Do not run a second MIDI directory walk.
static const char* collect(Context& x, Frame& frame, bool prior) {
    if (!bound(x) || !readTree(pNow,x.root) || !bound(x)) return "part_copy_tree_unavailable";
    const auto& tree=tr::snaps[1];
    if (pNow.count!=tree.count) return "part_copy_incomplete_tree";
    frame.complete=censusComplete();
    if (prior) {
        if (!frame.complete) return "project_clip_selection_unavailable";
        if (!partAt(x.input->want[0].path.c_str(),x.source)) return "part_copy_target_changed";
    }
    unsigned selectedCount=0;
    for (unsigned i=1;i<tree.count;++i) {
        const auto& node=tr::nodeAt(tree,i);
        const uintptr_t id=node.obj+ttp::kGeneric;
        if (prior && selected(node)) {
            if (id!=x.source || !isPart(node)) return "part_copy_selection_changed";
            ++selectedCount;
        }
        if (!isPart(node)) continue;
        uintptr_t data=0, again=0;
        if (!mr::isPartEvent(node.obj) || !split16::dataOf(node.obj,data) || !mr::heapObject(data) ||
                !mr::vtIs(data,0,mr::kMidiPartVt,mr::kMidiPartClassName,0) ||
                !split16::dataOf(node.obj,again) || again!=data) {
            data=0;
            frame.complete=false;
        }
        frame.rows.push_back(Entry{id,pNow.n[i].parentObj,data});
        if (prior) x.existing.insert(id);
    }
    if (prior) {
        if (selectedCount!=1) return "part_copy_selection_changed";
        const Entry* src=frame.get(x.source);
        if (!src || !src->data || !src->track) return "part_copy_source_unreadable";
        frame.group(*src);
        if (!x.duplicate) x.haveGeometry=geom16::raw(x.source-ttp::kGeneric,x.raw);
    }
    return nullptr;
}
static const char* recipient(Context& x, bool first) {
    Store now{};
    if (const char* reason=findStore(x.root,now,true,x.input->hwnd)) return reason;
    HWND doc=nullptr;
    const HWND active=GetActiveWindow(), focus=GetFocus();
    if (ae::sample296::receiver(x.root,active,focus,doc))
        return "part_copy_project_recipient_unavailable";
    // These are the command thread's receiver and child, not desktop foreground.
    if (first) { x.store=now; x.recipient=doc; x.activeWindow=active; x.focusedChild=focus; }
    else if (!x.store.matches(now) || x.recipient!=doc || active!=x.activeWindow || focus!=x.focusedChild)
        return "part_copy_project_receiver_changed";
    return nullptr;
}
static void history(uintptr_t root, bool& known, uintptr_t& value) {
    static History h;
    known=guardedHistory(h,root) && !h.busy && h.countsComplete;
    if (known) value=h.top.entry;
}
static const char* beforeExecute(Context& x) {
    if (!bound(x)) return "part_copy_project_changed";
    if (const auto* reason=recipient(x,false)) return reason;
    history(x.root,x.firstKnown,x.firstHead);
    // isEnabled can pump UI messages. Resolve the live selected Part and its current
    // peers here, not at request construction. A change of peers is not a refusal.
    if (const auto* reason=collect(x,x.before,true)) return reason;
    Cmd current;
    if (!commandService(current) || current.primary!=x.service.primary || current.iface!=x.service.iface ||
            !bound(x) || hostBusyReason()) return "part_copy_service_changed";
    if (x.activeWindow!=GetActiveWindow() || x.focusedChild!=GetFocus())
        return "part_copy_command_recipient_changed";
    if (!x.duplicate && x.before.certain() && x.before.cohort.size()==1) {
        x.noChange=true;
        x.result=x.source;
        return "part_already_independent";
    }
    return nullptr;
}
static bool accept(const TransportMemory&,const void* state318) {
    // The common CommandCommit callback takes a const opaque pointer; the object passed
    // by this operation is mutable and lives until synchronous runCommand returns.
    auto& x=*static_cast<Context*>(const_cast<void*>(state318));
    x.refused=beforeExecute(x);
    return !x.refused;
}

// Compare the requested membership, not the whole project. An existing peer
// is not a new copy. A selected neighbour is not a replacement.
static const Entry* resultOf(Context& x) {
    const auto* src=x.before.get(x.source);
    if (!src) return nullptr;
    const Entry* same=x.after.get(x.source);
    if (same && (!same->data || same->track!=src->track)) return nullptr;
    if (!x.duplicate && same) return same;
    if (x.duplicate && !same) return nullptr;
    const Entry* found=nullptr;
    for (const auto& row:x.after.rows) {
        if (!row.data || row.track!=src->track || x.existing.count(row.id)) continue;
        if (x.duplicate) {
            if (row.data!=same->data) continue;
        } else {
            geometry::Raw raw{};
            if (!x.haveGeometry || !geom16::raw(row.id-ttp::kGeneric,raw) ||
                    !geometry::same(x.raw,raw)) continue;
        }
        if (found) return nullptr;
        found=&row;
    }
    return found;
}
// Evidence only, after the Edit. Every *known* former peer must still exist and
// share one event list with the others. Ignore changes to every unrelated Part.
static bool peersPreserved(const Context& x,const Entry& result) {
    std::unordered_set<uintptr_t> remaining(x.before.cohort.begin(),x.before.cohort.end());
    if (!remaining.erase(x.source) || !result.data) return false;
    if (remaining.empty()) return x.duplicate;
    uintptr_t peerData=0;
    for (const auto& row:x.after.rows) {
        if (!remaining.erase(row.id)) continue;
        if (!row.data || (peerData && row.data!=peerData)) return false;
        if ((row.data==result.data)!=x.duplicate) return false;
        peerData=row.data;
    }
    return remaining.empty();
}
static const char* observe(Context& x,const CmdRun& sent) {
    if (!bound(x)) return "part_copy_project_changed_after_submit";
    history(x.root,x.lastKnown,x.lastHead);
    if (const auto* reason=collect(x,x.after,false)) return reason;
    const auto* item=resultOf(x);
    x.unexpectedExtraParts=0;
    const uintptr_t expectedNew=item ? item->id : 0;
    for (const auto& row:x.after.rows) {
        if (row.id!=expectedNew && !x.existing.count(row.id)) ++x.unexpectedExtraParts;
    }
    if (!item) return "part_copy_result_not_identified";
    x.after.group(*item);
    // The generic command's integer is not a change receipt (as for sampler296).
    // A verified relationship after the one actual call is the effect.
    if (!bound(x) || !sent.attempted || !sent.executed) return "part_copy_command_not_confirmed";
    if (x.duplicate) {
        if (x.unexpectedExtraParts) return "part_copy_duplicated_additional_parts";
        // Positive evidence for two members is enough even if another group is opaque.
        if (!x.after.measured || x.after.cohort.size()<2 || item->id==x.source)
            return "part_copy_shared_relationship_unconfirmed";
    } else {
        if (x.unexpectedExtraParts) return "part_copy_duplicated_additional_parts";
        if (x.before.cohort.size()<2 || !x.after.certain() || x.after.cohort.size()!=1)
            return "part_copy_separation_unconfirmed";
    }
    if (!peersPreserved(x,*item)) return "part_copy_previous_peer_group_not_preserved";
    x.result=item->id;
    return nullptr;
}
static void ref(FILE* f,uintptr_t id) {
    if (id) fprintf(f,"\"%llx\"",static_cast<unsigned long long>(id));
    else fputs("null",f);
}
static void group(FILE* f,const Frame& frame) {
    if (!frame.measured) fputs("null",f);
    else emitPartIds(f,frame.cohort.data(),static_cast<unsigned>(frame.cohort.size()));
}
static void emit(FILE* f, const Context& x, const CmdRun& sent, const char* error) {
    const bool noChange=x.noChange && !sent.attempted && !sent.fault && x.result==x.source;
    const bool applied=sent.executed && !error && x.result && !sent.fault;
    const bool unknown=sent.attempted && !applied;
    const Frame& current=noChange ? x.before : x.after;
    const char* status=applied?"applied":noChange?"no_change":unknown?"result_unknown":"not_submitted";
    fprintf(f,"\"ok\":%s,\"outcome\":\"%s\",\"effect_verified\":%s,\"submitted\":%s,"
              "\"write_attempted\":%s,\"dispatch_attempted\":%s,\"result_unknown\":%s,"
              "\"automatic_retry\":false,\"submit_count\":%u,\"formal_command_receiver_verified\":false,"
              "\"command\":\"Edit|%s\",\"source_part_ref\":",
            jb(applied||noChange),status,jb(applied||noChange),jb(sent.attempted),jb(sent.attempted),
            jb(sent.attempted),jb(unknown),sent.attempted?1u:0u,title(x.duplicate));
    ref(f,x.source);
    fputs(",\"result_part_ref\":",f); ref(f,(applied||noChange)?x.result:0);
    fputs(",\"before_cohort_refs\":",f); group(f,x.before);
    fputs(",\"after_cohort_refs\":",f); group(f,current);
    fprintf(f,",\"before_cohort_complete\":%s,\"after_cohort_complete\":%s,\"history_before\":",
            jb(x.before.certain()),jb(current.certain()));
    ref(f,x.firstKnown?x.firstHead:0);
    fputs(",\"history_after\":",f); ref(f,x.lastKnown?x.lastHead:0);
    fputs(",\"native_result\":",f);
    if (sent.executed) fprintf(f,"%d",sent.result); else fputs("null",f);
    fprintf(f,",\"unexpected_extra_parts_created\":%u,\"error\":",x.unexpectedExtraParts);
    js(f,(applied||noChange)?nullptr:error?error:"part_copy_outcome_unavailable"); fputc('}',f);
}
} // copies318

static void opCopies318(FILE* f,const char* args,bool duplicate) {
    ps::Request request;
    copies318::Context x;
    CmdRun sent;
    x.duplicate=duplicate;
    if (!requestIdNow || !ps::clipOpen() || ps::parse(args,request) ||
            request.before.size()!=1 || request.want.size()!=1 ||
            request.before[0]!=request.want[0].id || request.before[0]<=ttp::kGeneric)
        return copies318::emit(f,x,sent,"one_bound_selected_midi_part_required");
    static Registry registry;
    if (!partScope(f,request.pid,request.root,registry,"expected_active_root_mismatch",
                   "pending_arrangement_receipt")) return;
    x.root=registry.activeRoot; x.input=&request; x.request=requestIdNow;
    x.source=static_cast<uintptr_t>(request.before[0]); x.epoch=ws.scopeEpoch;
    if (const char* gate=editGateRefusal()) return copies318::emit(f,x,sent,gate);
    gateLogReset();
    const char* why=nullptr;
    auto perform=[&] {
        NativeRegionCacheScope regions;
        if ((why=copies318::recipient(x,true))!=nullptr) return;
        if (!commandService(x.service)) { why="part_copy_command_service_unavailable"; return; }
        const CommandCommit commit{copies318::accept,&x,"part_copy_subject_changed"};
        runCommand(x.service,"Edit",copies318::title(duplicate),sent,x.root,
                   nullptr,nullptr,nullptr,nullptr,&commit);
        if (sent.executed) { why=copies318::observe(x,sent); return; }
        // Disabled To Real Copy may simply mean this Part is already independent.
        if (!duplicate && sent.ran && !sent.enabled && !sent.attempted && sent.enabledRaw==1)
            x.refused=copies318::beforeExecute(x);
        why=x.refused?x.refused:sent.why;
    };
    if (!H16_GUARD(perform,"host16_part_copy_edit")) {
        sent.fault=true; state.hostFault=true; latch("w11_copy","read_chain_guarded_fault_during_host_call");
        wdrop("host_fault"); why="part_copy_guarded_fault";
    }
    wuse();
    copies318::emit(f,x,sent,why);
}
} // select16

// Project Edit > Transpose Up / Down. Inside wr, immediately after select16::copies318.
// One command for exactly the requested set. No audio resampling or synthetic Undo.
namespace select16 {
namespace pitch407 {
struct Row407 {
    a9::core::Raw raw{};
    ae::Pitch407 pitch{};
    bool seen=false;
};
struct Request407 {
    copies318::Context guard;
    std::unordered_map<uintptr_t,size_t> keys;
    std::vector<Row407> baseline,actual;
};
static const char* observe407(Request407& x,bool before) {
    if (!copies318::bound(x.guard) || !readTree(pNow,x.guard.root) || !copies318::bound(x.guard))
        return "audio_transpose_project_changed";
    const auto& snapshot407=tr::snaps[1];
    if (pNow.count!=snapshot407.count || (before && !censusComplete()))
        return "audio_transpose_selection_unavailable";
    auto& values=before?x.baseline:x.actual;
    values.clear();
    values.resize(x.keys.size());
    // Local read binding. A previous geometry read need not have occurred or belong to this Project.
    static a9::Capture capture407;
    rc::resetInPlace(capture407);
    capture407.root=x.guard.root;
    unsigned count407=0;
    for (unsigned i=1;i<snapshot407.count;++i) {
        const auto& n=tr::nodeAt(snapshot407,i);
        if (n.kind!=tr::Kind::Element) continue;
        const auto k=x.keys.find(n.obj+ttp::kGeneric);
        if (before && selected(n)!=(k!=x.keys.end())) return "audio_transpose_selection_changed";
        if (k==x.keys.end()) continue;
        if (clipRole(n)!='e') return "audio_transpose_requires_track_audio_events";
        if (before) {
            char path407[1024]={};
            pathOf(snapshot407,n,path407,sizeof(path407));
            if (!*path407 || x.guard.input->want[k->second].path!=path407)
                return "audio_transpose_target_moved";
        }
        auto& row407=values[k->second];
        if (row407.seen) return "audio_transpose_identity_ambiguous";
        if (const char* issue407=capture407.read(i,row407.raw,nullptr)) return issue407;
        row407.pitch=ae::pitch407(row407.raw.attributes);
        row407.seen=true; ++count407;
    }
    return count407==x.keys.size()?nullptr:"audio_transpose_event_changed";
}
static History before407,after407;
static const char* pre407(Request407& x) {
    auto& g=x.guard;
    if (!copies318::bound(g)) return "audio_transpose_project_changed";
    if (const char* issue407=copies318::recipient(g,false)) return issue407;
    if (const char* issue407=observe407(x,true)) return issue407;
    Cmd current407;
    if (!commandService(current407) || current407.primary!=g.service.primary || current407.iface!=g.service.iface ||
        !copies318::bound(g) || hostBusyReason() || g.activeWindow!=GetActiveWindow() || g.focusedChild!=GetFocus())
        return "audio_transpose_receiver_changed";
    // History is an additional observation, not a prerequisite for unrelated work.
    g.firstKnown=guardedHistory(before407,g.root) && !before407.busy && before407.countsComplete;
    if (!copies318::bound(g)) return "audio_transpose_project_changed";
    return nullptr;
}
static bool accept407(const TransportMemory&,const void* ptr407) {
    auto& x=*static_cast<Request407*>(const_cast<void*>(ptr407));
    x.guard.refused=pre407(x);
    return !x.guard.refused;
}
static bool matched407(const Row407& a,const Row407& b,bool positive) {
    if (!a.seen || !b.seen || !a.pitch.known || !b.pitch.known || a.raw.event!=b.raw.event ||
        a.raw.track!=b.raw.track || a.raw.owner!=b.raw.owner || a.raw.clip!=b.raw.clip ||
        a.raw.length!=b.raw.length || a.raw.start!=b.raw.start || a.raw.offset!=b.raw.offset) return false;
    const double delta407=b.pitch.ratio/a.pitch.ratio;
    return std::isfinite(delta407) && std::abs(delta407-(positive?1.0594630943592953:0.9438743126816934))<1.0e-9;
}
static bool bound420(const Row407& a,const Row407& b) {
    return a.seen && b.seen && a.raw.event==b.raw.event && a.raw.track==b.raw.track &&
           a.raw.owner==b.raw.owner && a.raw.start==b.raw.start && a.raw.length>0 && b.raw.length>0;
}
static void command407(FILE* f,const char* args,bool positive,bool gaps) {
    ps::Request request;
    Request407 x;
    if (!requestIdNow || !ps::clipOpen() || ps::parse(args,request) || request.want.empty() ||
        request.before.size()!=request.want.size()) return refuse15(f,"specific_audio_event_selection_required");
    for (size_t i=0;i<request.want.size();++i) {
        if (request.before[i]!=request.want[i].id || request.want[i].id<=ttp::kGeneric ||
            !x.keys.emplace(static_cast<uintptr_t>(request.want[i].id),i).second)
            return refuse15(f,"unique_audio_event_selection_required");
    }
    static Registry reg407;
    if (!partScope(f,request.pid,request.root,reg407,"expected_active_root_mismatch","pending_arrangement_receipt")) return;
    auto& g=x.guard;
    g.root=reg407.activeRoot; g.epoch=ws.scopeEpoch; g.request=requestIdNow; g.input=&request;
    if (const char* gate=editGateRefusal()) return refuse15(f,gate);
    gateLogReset();
    CmdRun sent;
    const char* issue407=nullptr;
    const char* title407=gaps?"Close Gaps":positive?"Transpose Up":"Transpose Down";
    auto body407=[&] {
        if ((issue407=copies318::recipient(g,true))) return;
        if (!commandService(g.service)) { issue407="audio_transpose_command_service_unavailable"; return; }
        const CommandCommit ck{accept407,&x,"audio_transpose_selection_changed"};
        runCommand(g.service,gaps?"Audio":"Edit",title407,sent,g.root,nullptr,nullptr,nullptr,nullptr,&ck);
        if (!sent.executed) { issue407=g.refused?g.refused:sent.why; return; }
        issue407=observe407(x,false);
        g.lastKnown=guardedHistory(after407,g.root) && !after407.busy && after407.countsComplete && copies318::bound(g);
    };
    if (!H16_GUARD(body407,"audio_transpose407")) {
        sent.fault=true; state.hostFault=true; latch("w11_transpose","read_chain_guarded_fault_during_host_call");
        wdrop("host_fault"); issue407="audio_transpose_guarded_fault";
    }
    const bool observed=sent.executed && !sent.fault && !issue407 && x.actual.size()==x.keys.size() && x.baseline.size()==x.keys.size();
    size_t matched=0;
    size_t extended420=0;
    if (observed) for (size_t i=0;i<x.keys.size();++i) {
        const auto& a=x.baseline[i]; const auto& b=x.actual[i];
        if (gaps ? bound420(a,b) : matched407(a,b,positive)) ++matched;
        if (gaps && b.raw.length>a.raw.length) ++extended420;
    }
    const bool applied=observed && matched==x.keys.size() && (!gaps || extended420);
    const bool step=sent.executed && !sent.fault && g.firstKnown && g.lastKnown && oneNewStep(before407,after407);
    if (step && applied) noteOwned(after407);
    if (gaps && !issue407 && !applied) issue407=observed?"no_gap_extension_confirmed":"gap_edit_not_observed";
    if (!issue407 && !applied) issue407=sent.attempted?"audio_transpose_delta_unconfirmed":"audio_transpose_not_sent";
    wuse();
    fprintf(f,"\"ok\":%s,\"submitted\":%s,\"executed\":%s,\"effect_verified\":%s,\"expected_pid\":%u,"
              "\"active_root\":\"%llx\",\"one_host_undo_step\":%s,\"history_ownership\":%s,"
              "\"result_unknown\":%s,\"automatic_retry_allowed\":false,\"command\":",
              jb(applied),jb(sent.attempted),jb(sent.executed),jb(applied),request.pid,
              static_cast<unsigned long long>(g.root),jb(step),jb(applied && step),jb(sent.attempted && !observed));
    js(f,title407); fputs(",\"error\":",f); js(f,issue407);
    fputs(",\"events\":[",f);
    if (observed) for (size_t i=0;i<x.actual.size();++i) {
        const auto& a=x.baseline[i]; const auto& b=x.actual[i];
        fprintf(f,"%s{\"event_ref\":\"%llx\",\"effect_verified\":%s,\"before_factor\":",i?",":"",
                static_cast<unsigned long long>(a.raw.event),jb(gaps?bound420(a,b):matched407(a,b,positive)));
        if (a.pitch.known) fprintf(f,"%.17g",a.pitch.ratio); else fputs("null",f);
        if (gaps) fprintf(f,",\"before_length_native\":%.17g,\"after_length_native\":%.17g,\"extended\":%s",
            a.raw.length,b.raw.length,jb(b.raw.length>a.raw.length));
        ae::emitPitch407(f,b.pitch);
        fputc('}',f);
    }
    fputs("]}",f);
}
} // pitch407
static void transpose407(FILE* f,const char* args,bool positive,bool gaps) {
    pitch407::command407(f,args,positive,gaps);
}
} // select16

#include "host16_part_import16.inc"
namespace moves11 {
static bool peerPending() {
    return rr.pending || smr.request || aw::pendingPoints() || aw::pendingLane() ||
           pr::rip::pending || pr::phrasePending()
#include "lane_pending.inc"
           ;
}
}
namespace note433 { static void apply(FILE* f,const char* op); }
namespace neon450 {
static void opAssignTrackExpressionMap(FILE* f, const char* op);
static void opImportExpressionMapFile(FILE* f, const char* op);
static void opLoadTrackPresetFile(FILE* f, const char* op);
static void opSaveTrackPresetFile(FILE* f, const char* op);
}
namespace copy453 {
static void opNativeCopyPasteEvents(FILE* f, const char* op);
static void opNativeToRealCopy(FILE* f, const char* op);
static void opNativeClipboardCopy(FILE* f, const char* op);
static void opNativeClipboardInspect(FILE* f, const char* op);
static void opNativeClipboardClear(FILE* f, const char* op);
static void opNativeClipboardPaste(FILE* f, const char* op);
}
#include "host16_audio_replace.inc"
static constexpr const char* kWriteOps[] = {
"apply_16_note_articulations",
"assign_track_expression_map",
"import_expression_map_file",
"load_track_preset_file",
"save_track_preset_file",
"replace_audio_clip",
"native_copy_paste_events",
"native_to_real_copy",
"native_clipboard_copy",
"native_clipboard_inspect",
"native_clipboard_clear",
"native_clipboard_paste",
"apply_16_note_expression_values",
"apply_16_note_expression_initialize",
"apply_16_note_expression_fields",
"apply_16_note_expression_collection",
"export_midi_file_headless", "inspect_write_ladder", "inspect_write_call_targets", "set_write_level", "inspect_undo_history",
                                             "execute_16_command", "plan_16_midi_edit", "apply_16_midi_edit", "undo_16_midi_edit",
                                             "inspect_midi_edit_observations"};
}  // namespace wr

static bool mixerWriteOwns(const char* op, size_t n);   // R18-C: host16/host16_mixer_write.inc
static void mixerWriteDispatch(FILE* f, const char* op, size_t n);
static void mixerWriteStatus(FILE* f);
static bool mixerWritesPerformed();
static bool modOwns(const char* op, size_t n);                // R19-N1: host16/host16_modulators.inc
static void modDispatch(FILE* f, const char* op, size_t n);   // R19-N1
static bool writeOwns(const char* op, size_t n) {
    if (modOwns(op, n) || host16_transaction::owns(op, n)) return true;   // R19-N1; host16_transaction.inc serves the second
    for (const char* name : wr::kWriteOps) if (strlen(name) == n && !memcmp(name, op, n)) return true;
    if (wr::a9::owns(op,n)) return true;
    if (wr::p5::create33::owns(op,n)) return true;
    if (wr::ai::owns(op, n)) return true;   // P9 b2
    if (wr::tcmd::owns(op, n)) return true;
    if (n == sizeof("set_midi_note_selection") - 1 && !memcmp(op, "set_midi_note_selection", n)) return true;
    if (wr::autoWriteOwns(op, n) || wr::trackWriteOwns(op, n)) return true;   // R18-A, R18-B
    if (wr::pr::owns(op, n)) return true;   // R18-D: the project operations (wired + named refusals)
    return mixerWriteOwns(op, n);   // R18-C
}
// Reached from dispatch (after its availability decision, identity, overflow and re-entrancy checks) for writeOwns ops.
static void writeDispatch(FILE* f, const char* op, size_t n) {
    using namespace wr;
    wcheck();
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    const bool audioPoolRead = is("inspect_audio_pool_state");
    if (audioPoolRead || (is("inspect_audio_event_geometry") && ae::readsModel(op, false))) {
        if (const char* why = audioObservationHealth()) {
            fprintf(f, "\"ok\":false,\"read_only\":true,\"executed\":false,\"observation\":\"%s\",\"error\":", audioPoolRead ? "E-A2" : "E-A4");
            js(f, why);
            fputs(",\"host_calls_this_request\":0,\"native_mutation_calls\":0,\"host_verified_on_build\":false}", f);
            return;
        }
    }
    if (is("inspect_write_ladder")) return opLadder(f, op);
    if (is("inspect_write_call_targets")) return opWriteTargets(f, op);
    if (is("set_write_level")) return opSetWriteLevel(f, op);
    if (is("inspect_undo_history")) return opHistory(f, op);
    if (is("execute_16_command")) return opExecuteCommand(f, op);
    if (is("plan_16_midi_edit")) return opPlanEdit(f, op);
    if (is("apply_16_note_expression_values")) return ne269::apply(f,op);
    if (is("apply_16_note_articulations")) return note433::apply(f,op);
    if (is("assign_track_expression_map")) return neon450::opAssignTrackExpressionMap(f, op);
    if (is("import_expression_map_file")) return neon450::opImportExpressionMapFile(f, op);
    if (is("load_track_preset_file")) return neon450::opLoadTrackPresetFile(f, op);
    if (is("save_track_preset_file")) return neon450::opSaveTrackPresetFile(f, op);
    if (is("replace_audio_clip")) return clipSwap459::apply(f,op);
    if (is("set_midi_note_selection")) return pr::notePick::handle(f, argsOf(op));
    if (is("native_copy_paste_events")) return copy453::opNativeCopyPasteEvents(f, op);
    if (is("native_to_real_copy")) return copy453::opNativeToRealCopy(f, op);
    if (is("native_clipboard_copy")) return copy453::opNativeClipboardCopy(f, op);
    if (is("native_clipboard_inspect")) return copy453::opNativeClipboardInspect(f, op);
    if (is("native_clipboard_clear")) return copy453::opNativeClipboardClear(f, op);
    if (is("native_clipboard_paste")) return copy453::opNativeClipboardPaste(f, op);
    if (is("apply_16_note_expression_initialize")) return ne275::apply(f,op);
    if (is("apply_16_note_expression_fields")) return ne274::apply(f,op);
    if (is("apply_16_note_expression_collection")) return ne270::apply(f,op);
    if (is("apply_16_midi_edit")) return opApplyEdit(f, op, 0);
    if (is("undo_16_midi_edit")) return opUndoEdit(f, op);
    if (is("export_midi_file_headless")) return p5::exchange(f, argsOf(op), false);
    if (host16_part_smf::importOpen() && import16::dispatch(f, op, n)) return;
    if (is("inspect_midi_edit_observations")) return opObservations(f, op);
// R18-A>>
    if (autoWriteDispatch(f, op, n)) return;
// R18-A<<
    if (a9::owns(op, n) && ae::readsToken(op, is("inspect_audio_event_properties"))) return ae::inspect(f, op, is("inspect_audio_event_properties"));   // one event with its state token
    if (a9::owns(op,n)) return a9::inspect(f,op,n==sizeof("inspect_audio_event_properties")-1);
    if (ai::owns(op, n)) return ai::dispatch(f, op, n);   // P9 b2: before the project lane (its two import refusals are removed)
    if (p5::create33::owns(op, n)) return p5::create33::dispatch(f, op, n);
    if (tcmd::owns(op, n)) return tcmd::dispatch(f, op, n);
    if (trackWriteDispatch(f, op, n)) return;   // R18-B
    if (pr::owns(op, n)) return pr::dispatch(f, op, n);   // R18-D
    if (mixerWriteOwns(op, n)) return mixerWriteDispatch(f, op, n);   // R18-C
    if (modOwns(op, n)) return modDispatch(f, op, n);   // R19-N1
    fputs("\"ok\":false,\"error\":\"write_operation_not_routed\",\"executed\":false}", f);
}
static void writeStatusMember(FILE* f) {
    wr::wcheck();
    fprintf(f, ",\"write_ladder\":{\"compiled\":true,\"write_level\":%u,\"write_level_name\":", wr::ws.level); js(f, host16_write_core::levelName(wr::ws.level));
    fprintf(f, ",\"edits_submitted\":%llu,\"commands_executed\":%llu,\"undos_executed\":%llu,\"host_calls\":%llu,\"details\":\"inspect_write_ladder\"}",
            wr::ws.editsSubmitted, wr::ws.commandsExecuted, wr::ws.undosExecuted, wr::ws.hostCalls);
    fprintf(f, ",\"project_rungs\":{\"verify_position_only\":true,\"scoped_transport_commands\":true,\"meter_playback_anchor_v1\":true,\"positions_set\":%llu,\"save_copy_attempts\":%llu,\"saves_copied\":%llu}", wr::pr::ps.positionsSet, wr::pr::ps.copyAttempts, wr::pr::ps.savesCopied);   // R18-D
    mixerWriteStatus(f);   // R18-C
}
static bool writesPerformed() { return wr::ws.editsSubmitted != 0 || wr::ws.commandsExecuted != 0 || mixerWritesPerformed() || wr::pr::writesPerformed(); }   // R18-C
