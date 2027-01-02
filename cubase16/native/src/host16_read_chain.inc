#pragma once
// R2pre-N3 (2026-12-18), hardened by R3-N4 (2026-12-18). Cubase 16.0.5.174 MINIMAL READ-ONLY CHAIN -- the Win32
// half, served by the identity service (host_minimal_service.inc) on the exact 16 identity only. Built and
// offline-tested; NOT host-verified.
//
// Included by crud_bridge.cpp right before host_minimal_service.inc, i.e. after the full bridge's guarded-read
// machinery (project_history.inc: countedVirtualQuery, NativeRegionCacheScope, nativeGuardedWindow,
// nativeWindowLastFault; window_context_operation.inc: nativeWindowContextRead). Every dereference of host memory
// below goes through H16_READ (= nativeWindowContextRead: VirtualQuery span check + SEH copy) and every operation
// body runs inside H16_GUARD (= nativeGuardedWindow: SEH around the whole body). The 15 path never calls into
// this file: only identity_service::start/dispatch/status/tick reach it, and those run only on non-Full profiles;
// the first statement of every entry point here also requires the exact 16 identity.
//
// R3-N4 (review R2pre-V2 F1-F4 and notes):
//  F1  every host call goes through gatedCall(): object class (RTTI) + exact vtable + exact slot target + byte pin +
//      body digest + High/callable in host16/host16_call_targets.hpp (host16_call_gate_core.hpp). Every object a call
//      returns is class-checked before any use. inspect_read_chain_call_targets is the report-only pass (no call).
//      The broker lookup (slot 3) is below the bar and is never called: level 1 is the context QueryInterface alone.
//  F3  raising the probe level needs pid + a single-use nonce issued in this process's status/diagnostic reply,
//      one step at a time, after the previous step AND the report-only pass for that level passed. The level drops
//      to 0 after kIdleMs without use and after any anomaly; a C++ exception in a handler latches it to 0 for the
//      process lifetime.
//  F4  a host call additionally needs "safe to call now": no menu / move-size / popup / system-menu loop and no mouse
//      capture on the serving thread (GetGUIThreadInfo), not inside a sent message, no disabled visible window
//      (modal), the project registry unchanged across the last two ticks and now, not shutting down. Otherwise the
//      request is deferred with error "host_busy" and NOT counted as a failure (no drop, no latch).
//
// R4-N5 (review R3-V3, 2026-12-18):
//  C1  the real 16 host passes an InterfaceContainer (StandardPluginContext) to initialize, whose QueryInterface
//      fans out to unpinnable members. It is NEVER called. The chain uses the host's static plugin context object
//      (.data, class UPluginContext@0, written by a pinned dynamic-initializer store) -- when the initialize argument
//      is that object itself, or is the container singleton (address + vtable + RTTI + pinned store) holding it as a
//      member (memory walk). Any other argument: no plugin context, level 1 refused, zero calls.
//  D1  track names are read from memory: X = [track+0x58] (class in the MDataNode allowlist, slot 26 pinned), the
//      FString at X+0x18 (vtable, slots 4/3 pinned; wide bit 30, buffer +8). The name getter is called only by the
//      opt-in iterator cross-check and only for strings already stored wide (its in-place widening never runs).
//  D2  the child primary AddRef (slot 1) is gated before every child QueryInterface.
//  D3  every drop clears the step proofs; a report-only pass approves only the next level; a raise consumes it.
//  E1  the five time getters are called only when each one's stored-time object carries the request descriptor
//      (the helper's fast path: stored value, no further call); otherwise refused with that prerequisite named.
//  lock the census is memory reads; the iterator (track-list read lock) runs only in the opt-in cross-check, after a
//      non-acquiring query of the lock's mutex (NtQueryMutant): owned by this thread or another -> refused.
//  nonce proves process binding and freshness, NOT operator presence; it is repeated (not replaced) until consumed
//      or expired, so a status poll no longer invalidates the nonce a probe session holds.
//
// R5-N6 (review R4-V4, 2026-12-18):
//  N2  a name object (name node X, or the FString at X+0x18) whose class is outside the allowlist is NOT a host change:
//      the class actually found (RTTI + vtable RVA, memory reads only) is named in the refusal, the census refuses and
//      the level drops to 0 -- no latch. The report-only pass checks X's class and the FString vtable for every child
//      (memory only), names every class found and withholds level 2 when one is outside the allowlist. Latching stays
//      for: identity mismatches of pinned objects (registry/root/track list/transport/static context, an allowlisted
//      vtable whose RTTI differs, a live slot/pin/body that differs from the file), faults during host calls, and C++
//      exceptions (see R5-N6-observation.md §1 for the case-by-case list).
//  N6  approvals expire: a report-only approval, and the steps 1-4 proof held at level 0, are forgotten kApprovalMs
//      after they were given (a Hub pass no longer approves level 1 after a project opens). Lowering to n > 0 keeps
//      exactly the proofs of levels 1..n and forgets the rest (invariant: at level n the proofs of 1..n are held).
//  R2  every served read-chain request counts as activity for the idle drop (diagnostic, call-target report,
//      observation, set at/below the current level, host operations); `status` (identity service) does not.
//  obs inspect_object_graph (host16_observe.inc): level 0, memory reads only, zero host calls; whitelisted shapes from
//      validated anchors; no address is accepted from the mailbox.
//
// THREAD (constraint 3). The identity service serves requests from a SetTimer(nullptr) callback created on the
// thread that called Service::initialize; a WM_TIMER callback runs only when that thread dispatches messages, so
// every read here runs on that thread, interleaved with -- never concurrent with -- the host code that runs on it.
// Nothing here creates a thread, a timer, a hook or a window.
#include <set>
#include <unordered_map>
#include "host16_read_chain_core.hpp"
#include "host16_call_gate_core.hpp"
#include "p0_transport_core.hpp"
#include "host16/host16_observation_classes.hpp"
#include "host16/host16_tracks_profile.hpp"   // R14-B: the tracks / arrangement read profile (generated, verified against the 16 exe file)
#include "host16/host16_mixer_ops.hpp"       // R14-D: mixer operations refused on 16 with a named reason
#include "host16/host16_mixer_profile.hpp"   // R14-D: mixer classes, code pins, cross-check call targets (generated)
#include "host16/host16_mixer_values_profile.hpp"   // R16-D2: mixer value members, fader curve, pins, confirm flags (generated)
#include "host16/host16_mixer_forward_profile.hpp"   // R17-F1: record / monitor forwarded to the instrument MIDI channel (generated)
#include "host16/host16_write_core.hpp"      // R16-W1: write ladder pure logic (whitelist, grammar, tokens)
#include "host16/host16_write_profile.hpp"   // R16-W1: write call targets, body pins, refused rows (generated)
#include "host16/host16_switch222_contract.hpp"
namespace host16_ui { static bool projectDispatch222(uint64_t&); }
#include "host16/host16_lifecycle_core.hpp"  // P8 memory-only window identity
#include "host16/host16_project_profile.hpp" // R18-D: project rung call targets, body pins, refused operations (generated)
#include "host16/host16_project_fs.hpp"      // R18-D: sandbox path rules (pure core) + filesystem checks, file facts
#include "host16/host16_write_confirm.hpp"   // R17-I: build-time flag: S3 / S4 (MIDI edits) unreachable on this build (data)
#include "host16/host16_parts_profile.hpp"
#include "host16/host16_parts_smf_disk.hpp"
#include "host16/host16_parts_core.hpp"
#include "host16/host16_tracks_write_core.hpp"      // R18-B: tracks / arrangement writes, pure logic (15 grammar, coverage)
#include "host16/host16_tracks_write_profile.hpp"   // R18-B: rename call targets, body pins, AddTrack rows (generated)
#include "host16/host16_audio_scope_core.hpp"
#include "host16/host16_audio_scope_profile.hpp"
#include "host16/host16_audio_edit_core.hpp"      // P9 batch 1: audio event edits, pure logic (15 grammar, frame, token)
#include "host16/host16_audio_edit_profile.hpp"   // P9 batch 1: audio edit call targets (generated)
#include "host16/host16_audio_join_core.hpp"      // P9 batch 2: split, fades, crossfade, pure logic
#include "host16/host16_audio_join_profile.hpp"   // P9 batch 2: split, fade and crossfade call targets (generated)
#include "host16/host16_audio_import_core.hpp"      // P9 b2: source files, pool read (E-A2), headless WAV import (pure, 15 grammar reused)
#include "host16/host16_audio_import_profile.hpp"   // P9 b2: their call targets, fixed functions, memory facts, the E-A2 record switch
#include "host16/host16_tracks_arrange_profile.hpp"   // R18-B second pass: W11 arrange family call targets, body pins, registry entries (generated)
#include "host16/host16_tracks_transport_profile.hpp"   // R18-B second pass: W5 transport family locator setter, eligibility facts (generated)
#include "host16/host16_tracks_structure_profile.hpp"   // R18-B second pass: W12 structure family track move target, list facts (generated)
#include "host16/host16_plugin_scope.hpp"
#include "host16/host16_plugin_values_core.hpp"
#include "note-expression-sdk-catalog-core.hpp"
#include "host16/host16_plugin_preset_core.hpp"
#include "host16/host16_plugin_state_core.hpp"  // P3: 15 grammar and memory evidence only
#include "host16/host16_mixer_write_core.hpp"   // R18-C: mixer value writes: 15 grammar, CAS domains (+ generated profile)
#include "host16/host16_modulation_calls.hpp"     // the four calls of a modulation write (data only)
#include "host16/host16_stack_filters_profile.hpp"   // lane filters: offsets, the code that embeds them, setters
#include "host16/host16_modulators_core.hpp"      // R19-N1: track modulators: store walk, write grammar, rung (pure)
#include "host16/host16_modulators_profile.hpp"   // R19-N1: modulator facts, pins, write rows (generated)
#include "host16/host16_stack_profile.hpp"   // R19-N2: Instrument Stack facts of the 16 build (generated, verified against the exe file)
#include "host16/host16_stack_confirm.hpp"   // R19-N2: build-time flags: stack members / stack command unconfirmed (data)
#include "host16/host16_op_levels.hpp"   // R19-I: operation -> switch and level (data)
#include "identity_service_timer.hpp"   // R7-N8: the service timer's counters, reported by the diagnostic
#include <stdarg.h>
#include <cmath>
#include <algorithm>
#include "midi-tick-core.hpp"   // R9-N10: the 15 read_midi_parts pure helpers (grammar, Filter, kind names, position wire), shared, not copied
#include "host16/host16_timebase_core.hpp"      // R14-A: the time base replica (pure arithmetic)
#include "host16/host16_timebase_profile.hpp"   // R14-A: its RVAs / offsets / pins
#include "host16/host16_automation_profile.hpp"   // R14-C: automation-read profile (data) + the 15 parameter-key table (shared)
#include "host16/host16_seconds_domain.hpp"       // R16-N12: raw time domain per seconds column of the tracks reads (data)
#include "host16/lane_core_includes.inc"   // generated by int/apply_lane.py, like every lane_* file
#include "host16/host16_track_management_core.hpp"
#include "host16/host16_track_config_core.hpp"
#include "host16/host16_track_management_profile.hpp"
#include "host16/host16_midi_features.hpp"        // R19-N3: lyric / strum reads (flags default false) + the feature write rows (data)
#include "host16/note_selection_ops.hpp"
#pragma warning(push)
#pragma warning(disable : 4996)   // its parseScope (15 wire) uses sscanf; only selectParameter is used here
#include "p0_channel_automation_core.hpp"
#pragma warning(pop)
#define IDENTITY_SERVICE_READ_CHAIN 1
#ifndef H16_READ
#define H16_READ nativeWindowContextRead
#endif
#ifndef H16_GUARD
#define H16_GUARD nativeGuardedWindow
#endif
// R6-N7: see host_minimal_service.inc (the same forwarding definition for test builds without crud_bridge.cpp).
#ifndef CODEX_BRIDGE_HAS_LOG16
#define CODEX_BRIDGE_HAS_LOG16 1
static void bridgeLog16(const char* event, Result value = 0) { logEvent(event, value); }
#endif

namespace host16_read_chain {
namespace rc = read_chain;
namespace cg = call_gate;
namespace calls = host16::calls;
namespace a16 = host16::activation;
namespace t16 = host16::transport;

// Interface ids, the same bytes as crud_bridge.cpp brokerID, expanded_operations.inc projectContextID and
// project_objects.inc genericEventID / trackCompatibleID (copied so this file compiles without them in the tests).
static const unsigned char kBrokerIid[16] = {0x83,0x96,0xc8,0xee,0xdb,0x80,0x36,0x43,0x91,0x77,0x27,0x3e,0x13,0x8a,0x76,0x3b};
static const unsigned char kGenericEventIid[16] = {0x9f,0x99,0x6f,0x7a,0xbc,0xbd,0xcc,0x4b,0xac,0x40,0x3d,0xab,0xac,0xe8,0xa1,0x71};

static bool rd(uintptr_t address, void* out, size_t size) { return address && H16_READ(address, out, size); }
template <class T> static bool rdv(uintptr_t address, T& value) { return rd(address, &value, sizeof(value)); }
struct Reader { bool operator()(uintptr_t a, void* o, size_t n) const { return rd(a, o, n); } };

constexpr unsigned long long kIdleMs = 12ull * 3600 * 1000;          // F3: a raised level unused this long drops to 0
constexpr unsigned long long kNonceLifetimeMs = 12ull * 3600 * 1000; // F3: an issued nonce is refused after this
constexpr unsigned long long kApprovalMs = 12ull * 3600 * 1000;       // R5-N6 (N6): a report-only approval / level-0 step proof expires
// R6-N7 (review R5-V5 §4 R2): activity keeps a raised level alive, but never longer than this since it left level 0.
constexpr unsigned long long kRaiseLifetimeMs = 7ull * 24 * 3600 * 1000;
struct RegistrySignature { bool ok = false; uintptr_t manager = 0, active = 0, head = 0, tail = 0; int count = -1; };
static bool sameSignature(const RegistrySignature& a, const RegistrySignature& b) {
    return a.ok && b.ok && a.manager == b.manager && a.active == b.active && a.head == b.head && a.tail == b.tail && a.count == b.count;
}
struct State {
    bool started = false, exactIdentity = false;
    uintptr_t base = 0;
    DWORD initThread = 0;
    rc::SelfCheckReport report;
    unsigned long long selfCheckMicros = 0;
    unsigned probeLevel = rc::kProbeMemoryOnly;
    bool latched = false; const char* stoppedAt = nullptr; const char* stopReason = nullptr;
    // 15 has no latch: a mismatch refuses the request that met it, and the next one starts clean. Only a
    // fault stays (coordinator, 2026-12-24, F3/F8 and the W2e review 3a).
    bool passing = false; unsigned long long refusals = 0; const char* refusedAt = nullptr; const char* refusedWhy = nullptr;
    bool latchedForGood() const { return latched && (!passing || hostFault || processLatched); }
    bool projectMoving = false; const char* movedAt = nullptr; const char* movedWhy = nullptr;   // our own close or open is under way; the mismatch a read met meanwhile
    bool stepRolesAndRegistry = false, stepBroker = false, stepCensus = false, stepTransport = false;
    // R4-N5 (C1): the initialize argument is only RECORDED (pointer, class, kind); the object the broker step calls is
    // the static plugin context `pluginContext`, never the container.
    void* hostContext = nullptr; uintptr_t hostContextVtable = 0; char hostContextClass[128] = {}; bool hostContextIsStatic = false;
    const char* contextKind = "not_captured"; const char* contextRefusal = "initialize_context_not_examined";
    uintptr_t pluginContext = 0; int containerMembers = -1, staticMemberIndex = -1; char containerFirstMemberClass[128] = {};
    unsigned long long hostCalls = 0, hostObjectReads = 0;
    bool brokerQueried = false, hostFault = false, busy = false;
    // F3
    uint64_t nonce = 0; bool nonceOutstanding = false; unsigned long long nonceIssuedMs = 0, noncesIssued = 0, raiseRefusals = 0;
    unsigned long long lastUseMs = 0; const char* lastDrop = nullptr; unsigned long long drops = 0;
    bool processLatched = false, cppException = false; unsigned long long cppExceptions = 0;
    // F1 report-only pass
    bool reportRan = false; bool reportOk[rc::kMaxProbeLevel + 1] = {}; unsigned long long reportCount = 0;
    // R5-N6 (N6): when the approval / the steps 1-4 proof was given; expiries counted and named
    unsigned long long reportOkMs = 0, stepRolesMs = 0, approvalExpiries = 0; const char* lastExpiry = nullptr;
    unsigned long long observations = 0;   // R5-N6: inspect_object_graph requests served
    unsigned long long raisedAtMs = 0;     // R6-N7: when the level last left 0 (the lifetime cap counts from here)
    // F4
    bool shuttingDown = false; RegistrySignature sigPrevious, sigLast; unsigned long long sigTicks = 0;
    unsigned long long busyDeferrals = 0; const char* lastBusy = nullptr;
    // A write grant cannot follow an observed A -> B -> A switch. Reuse registry
    // observations and the raised read ladder's existing tick, never poll at L0.
    uintptr_t scopeManager = 0, scopeObject = 0, scopeNode = 0;
    unsigned long long scopeEpoch = 0;
};
static State state;
static void observeScope(uintptr_t manager, uintptr_t active, uintptr_t node = 0) {
    if (state.scopeManager != manager || state.scopeObject != active || (node && state.scopeNode && node != state.scopeNode)) {
        ++state.scopeEpoch;
        state.scopeManager = manager; state.scopeObject = active; state.scopeNode = 0;
        state.stepTransport = false;
    }
    if (node) state.scopeNode = node;
}
static uintptr_t scopeRoot() { return state.scopeObject ? state.scopeObject + a16::objectRoot.value16 : 0; }

static uintptr_t processImageBase() {
#ifdef HOST16_READ_CHAIN_TEST_BASE
    return HOST16_READ_CHAIN_TEST_BASE();   // offline tests: the 16 exe file laid out at its preferred base
#else
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
#endif
}
static unsigned long long nowMs() {
#ifdef HOST16_READ_CHAIN_TEST_NOW
    return HOST16_READ_CHAIN_TEST_NOW();
#else
    return GetTickCount64();
#endif
}
// R4-N5 (D3): a drop forgets the report-only approval AND every step proof; each raise must be re-earned at the
// level it starts from (a fresh diagnostic for 1, a fresh broker step for 2, a fresh census for 3).
static void forgetEvidence() {
    for (auto& r : state.reportOk) r = false;
    state.nonceOutstanding = false;
    state.stepRolesAndRegistry = state.stepBroker = state.stepCensus = state.stepTransport = false;
}
static bool readStep(const char* step) {   // the steps that only read; the others come after a host call
    static const char* const steps[] = {"3_rtti_roles", "4_registry", "6_track_census", "7_transport", "w1_history", "midi_read", "tracks_read", "tracks_write",
        "mixer_read", "automation_read", "observation_anchors", "p9_audio_page", "p9_audio_scope", "p9_volume_model"};
    for (const char* s : steps) if (!strcmp(s, step)) return true;
    return false;
}
static void nextRequest() {   // what the request before refused is over
    if (!state.passing || state.hostFault || state.processLatched) return;
    state.passing = state.latched = false; state.stoppedAt = state.stopReason = nullptr;
}
static bool passingOnly() { return state.latched && !state.latchedForGood(); }
// A detached object we keep, or a release that was not proven: reported in the ledger and here. It refuses nothing, as on 15
// (only a host fault taints it: bridge-edit-ambient.hpp:46,66; bridge-transaction.inc:393,451).
static void keptObject(const char* step, const char* reason) { ++state.refusals; state.refusedAt = step; state.refusedWhy = reason; }
static void latch(const char* step, const char* reason) {
    if (state.projectMoving && !state.hostFault && readStep(step)) { state.movedAt = step; state.movedWhy = reason; return; }
    if (!state.latched || state.passing) { state.stoppedAt = step; state.stopReason = reason; }
    if (!state.hostFault && !state.processLatched) {
        ++state.refusals; state.refusedAt = step; state.refusedWhy = reason; state.latched = state.passing = true; return;
    }
    state.passing = false;
    state.latched = true; state.probeLevel = rc::kProbeMemoryOnly; state.raisedAtMs = 0; forgetEvidence();
}
// F3: back to level 0 without latching (idle, anomaly). Evidence of the report-only pass must be renewed.
static void dropToZero(const char* why) {
    if (state.probeLevel != rc::kProbeMemoryOnly) { ++state.drops; state.lastDrop = why; }
    state.probeLevel = rc::kProbeMemoryOnly; state.raisedAtMs = 0; forgetEvidence();
}
// R5-N6 (N6): lowering to n keeps exactly the step proofs of levels 1..n (the proof that allowed the raise to k is
// stepRolesAndRegistry for 1, stepBroker for 2, stepCensus for 3) and forgets everything above, every report-only
// approval and the outstanding nonce. Lowering to 0 is dropToZero.
static void lowerTo(unsigned n) {
    if (!n) { dropToZero("lowered_by_request"); return; }
    ++state.drops; state.lastDrop = "lowered_by_request";
    state.probeLevel = n;
    for (auto& r : state.reportOk) r = false;
    state.nonceOutstanding = false;
    if (n < rc::kProbeTrackCensus) state.stepBroker = false;
    if (n < rc::kProbeTransportCalls) state.stepCensus = false;
    state.stepTransport = false;
}
static void expire(const char* what) { ++state.approvalExpiries; state.lastExpiry = what; }
static void idleCheck() {
    const unsigned long long now = nowMs();
    if (state.probeLevel != rc::kProbeMemoryOnly && now - state.lastUseMs > kIdleMs) dropToZero("idle_timeout");
    // R6-N7: absolute cap, whatever the activity (a looping client cannot keep a raised level forever). opSet stamps
    // raisedAtMs when the level leaves 0; a level found raised without a stamp starts its cap now.
    if (state.probeLevel != rc::kProbeMemoryOnly && !state.raisedAtMs) state.raisedAtMs = now;
    if (state.probeLevel != rc::kProbeMemoryOnly && now - state.raisedAtMs > kRaiseLifetimeMs) dropToZero("raised_level_lifetime_cap");
    // R5-N6 (N6): approvals given at any level, and the steps 1-4 proof held at level 0, expire after kApprovalMs.
    bool anyApproval = false;
    for (bool r : state.reportOk) anyApproval = anyApproval || r;
    if (anyApproval && now - state.reportOkMs > kApprovalMs) { for (auto& r : state.reportOk) r = false; expire("report_only_approval_expired"); }
    if (state.probeLevel == rc::kProbeMemoryOnly && state.stepRolesAndRegistry && now - state.stepRolesMs > kApprovalMs) {
        state.stepRolesAndRegistry = false; expire("steps_1_4_proof_expired");
    }
}
// R5-N6 (R2): a served read-chain request at a raised level is activity (keeps the level from the idle drop).
static void noteActivity() { if (state.probeLevel != rc::kProbeMemoryOnly) state.lastUseMs = nowMs(); }

// ── address classes (constraint 2d): image section by the self-checked section table, else the VirtualQuery region ─
static const char* regionClass(uintptr_t a) {
    if (!a) return "null";
    const auto c = rc::imageClass(state.report.image, a);
    MEMORY_BASIC_INFORMATION m{};
    if (!countedVirtualQuery(reinterpret_cast<const void*>(a), &m)) return "unqueryable";
    if (m.State != MEM_COMMIT) return "not_committed";
    if (m.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return "guard_or_noaccess";
    if (c != rc::AddressClass::OutsideImage) {
#ifndef HOST16_READ_CHAIN_TEST_BASE
        if (m.Type != MEM_IMAGE) return "image_range_but_not_mem_image";
#endif
        return rc::addressClassName(c);
    }
    const DWORD p = m.Protect & 0xff;
    const bool write = p == PAGE_READWRITE || p == PAGE_WRITECOPY || p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
    const bool exec = p == PAGE_EXECUTE || p == PAGE_EXECUTE_READ || p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
    if (m.Type == MEM_IMAGE) return exec ? "other_module_code" : "other_module_data";
    if (m.Type == MEM_MAPPED) return write ? "mapped_rw" : "mapped_ro";
    if (exec) return "private_executable";
    return write ? "private_rw" : "private_ro";
}
// Host objects of this chain live in committed private RW memory (heap) or in the image's writable data.
static bool objectAddressOk(uintptr_t a) {
    if (!a || (a & 7)) return false;
    const char* c = regionClass(a);
    return !strcmp(c, "private_rw") || !strcmp(c, "image_writable_data");
}
static bool vtableAddressOk(uintptr_t a) { return !strcmp(regionClass(a), "image_readonly_data"); }
static uintptr_t rvaOf(uintptr_t a) { return a >= state.base && a - state.base < state.report.image.size ? a - state.base : 0; }

// ── object identity (vtable constant AND runtime RTTI where 16 provides it) ────────────────────────────────────
struct ObjectCheck {
    const char* role = nullptr; uintptr_t address = 0, vtable = 0, expectedVtable = 0;
    const char* addressClass = "not_read"; char rtti[128] = {}; uint32_t rttiOffset = 0; bool rttiRead = false;
    bool ok = false; const char* why = "not_read";
};
static bool checkObject(ObjectCheck& oc, const char* role, uintptr_t object, uintptr_t expectedVtRva, const char* expectedName, uint32_t expectedOffset) {
    rc::resetInPlace(oc); oc.role = role; oc.address = object; oc.expectedVtable = expectedVtRva ? state.base + expectedVtRva : 0;
    oc.addressClass = regionClass(object);
    if (!objectAddressOk(object)) { oc.why = object ? "object_not_in_committed_writable_memory" : "object_null"; return false; }
    ++state.hostObjectReads;
    if (!rdv(object, oc.vtable)) { oc.why = "object_unreadable"; return false; }
    const auto view = rc::rttiOfVtable(state.report.image, oc.vtable, Reader{});
    if (view.ok) { memcpy(oc.rtti, view.name, sizeof(oc.rtti)); oc.rttiOffset = view.thisOffset; oc.rttiRead = true; }
    if (oc.expectedVtable && oc.vtable != oc.expectedVtable) { oc.why = "object_identity_mismatch_vtable"; return false; }
    if (expectedName && (!view.ok || strcmp(view.name, expectedName) || view.thisOffset != expectedOffset)) {
        oc.why = !view.ok ? view.why : "object_identity_mismatch_rtti"; return false;
    }
    oc.ok = true; oc.why = nullptr;
    return true;
}

// ── F1: the call gate ──────────────────────────────────────────────────────────────────────────────────────────
// Every gate decision of a request is remembered (the first failing one is reported by id and reason).
struct GateLog { const char* id = nullptr; const char* why = nullptr; uintptr_t object = 0; char rtti[128] = {}; unsigned checked = 0; };
static GateLog gateLog;
static void gateLogReset() { rc::resetInPlace(gateLog); }
static bool gateOk(uintptr_t object, const char* id, bool forCall) {
    if (!object || (!objectAddressOk(object) && !vtableAddressOk(object))) {
        if (!gateLog.id) { gateLog.id = id; gateLog.why = "callee_object_not_in_committed_memory"; gateLog.object = object; }
        return false;
    }
    ++gateLog.checked;
    const auto g = cg::check(state.report.image, state.base, object, cg::entry(id), forCall, Reader{});
    if (!g.ok && !gateLog.id) {
        gateLog.id = id; gateLog.why = g.why; gateLog.object = object;
        if (g.seen.rttiOk) memcpy(gateLog.rtti, g.seen.rtti, sizeof(gateLog.rtti));
    }
    return g.ok;
}
// The address actually called: the gated target. The offline harness (F2) redirects it to its own stub, because the
// mapped 16 image is never executable there; production has no such macro and calls the target itself.
static uintptr_t callAddress(uintptr_t target) {
#ifdef HOST16_READ_CHAIN_TEST_CALL
    return HOST16_READ_CHAIN_TEST_CALL(target);
#else
    return target;
#endif
}
// The checked target of a callable entry (re-read after the gate passed; equal by construction).
static uintptr_t gatedTarget(uintptr_t object, const char* id) {
    if (!gateOk(object, id, true)) return 0;
    const auto* t = cg::entry(id);
    return t ? state.base + t->targetRva : 0;
}

// ── R4-N5 (C1): the static plugin context, and the container the host passes to initialize ───────────────────────
static_assert(calls::facts::kStaticContextRva == cg::kPluginContextObjectRva && calls::facts::kStaticContextVtRva == cg::kPluginContextVtRva,
              "derived static plugin context facts must equal the gate constants");
constexpr unsigned kMaxContainerMembers = 64;
// The static object's identity, from memory only: image .data address, vtable UPluginContext@0 (exact + RTTI), the
// broker sub-object vtable at +0x68, and the pinned initializer store that writes that vtable to that address.
static const char* staticContextProblem() {
    const uintptr_t o = state.base + calls::facts::kStaticContextRva;
    if (strcmp(regionClass(o), "image_writable_data")) return "static_plugin_context_not_in_image_data";
    uintptr_t vt = 0, bvt = 0; const char* why = nullptr;
    if (!rdv(o, vt) || vt != state.base + calls::facts::kStaticContextVtRva) return "static_plugin_context_identity_changed";
    if (!rc::rttiIs(state.report.image, vt, ".?AVUPluginContext@Steinberg@@", 0, Reader{}, &why)) return "static_plugin_context_class_mismatch";
    if (!rdv(o + cg::kBrokerInContext, bvt) || bvt != state.base + calls::facts::kStaticContextBrokerVtRva) return "static_plugin_context_broker_interface_differs";
    if (!cg::checkBody(state.report.image, state.base, "staticContext.initializerStore", Reader{}).ok) return "static_plugin_context_initializer_pin_mismatch";
    return nullptr;
}
// Classify the initialize argument (recorded, never called, never retained as a callee):
//   static_plugin_context  the argument IS the static object (as a 15-style host would pass it)
//   interface_container    the argument is the StandardPluginContext container singleton (the live 16 case): exact
//                          .data address + vtable + RTTI + the pinned singleton store + the container's QueryInterface
//                          bytes (which define the member layout, never called); the static object must be one of its
//                          members (bounded memory walk of [c+8], [c+0x10] bytes)
//   anything else          no plugin context: every level-1 step refuses with zero calls.
static void classifyContext(void* hostContext) {
    state.pluginContext = 0; state.containerMembers = -1; state.staticMemberIndex = -1; state.containerFirstMemberClass[0] = 0;
    state.hostContextIsStatic = false; state.hostContextVtable = 0; state.hostContextClass[0] = 0;
    const uintptr_t c = reinterpret_cast<uintptr_t>(hostContext), so = state.base + calls::facts::kStaticContextRva;
    auto refuse = [&](const char* kind, const char* why) { state.contextKind = kind; state.contextRefusal = why; };
    if (!c) return refuse("null", "initialize_context_null");
    uintptr_t vt = 0;
    if (!rdv(c, vt)) return refuse("unreadable", "initialize_context_unreadable");
    state.hostContextVtable = vt;
    if (vtableAddressOk(vt)) {
        const auto view = rc::rttiOfVtable(state.report.image, vt, Reader{});
        if (view.ok) memcpy(state.hostContextClass, view.name, sizeof(state.hostContextClass));
    }
    const char* why = nullptr;
    if (c == so) {
        state.hostContextIsStatic = true; state.contextKind = "static_plugin_context";
    } else if (c == state.base + calls::facts::kContainerRva && vt == state.base + calls::facts::kContainerVtRva &&
               !strcmp(regionClass(c), "image_writable_data") &&
               rc::rttiIs(state.report.image, vt, ".?AVInterfaceContainer@StandardPluginContext@Steinberg@@", 0, Reader{}, &why)) {
        state.contextKind = "interface_container";
        if (!cg::checkBody(state.report.image, state.base, "container.singletonStore", Reader{}).ok)
            return refuse("interface_container", "initialize_container_store_pin_mismatch");
        if (!cg::check(state.report.image, state.base, c, cg::entry("context.container.queryInterface(memory layout)"), false, Reader{}).ok)
            return refuse("interface_container", "initialize_container_layout_code_differs");
        uintptr_t data = 0; unsigned long long bytes = 0;
        if (!rdv(c + 8, data) || !rdv(c + 0x10, bytes) || (bytes & 7) || bytes / 8 > kMaxContainerMembers || (bytes && !objectAddressOk(data)))
            return refuse("interface_container", "initialize_container_members_unreadable");
        state.containerMembers = static_cast<int>(bytes / 8);
        for (int i = 0; i < state.containerMembers; ++i) {
            uintptr_t m = 0;
            if (!rdv(data + 8ull * i, m)) return refuse("interface_container", "initialize_container_members_unreadable");
            if (i == 0) {
                uintptr_t mvt = 0;
                if (rdv(m, mvt) && vtableAddressOk(mvt)) {
                    const auto mv = rc::rttiOfVtable(state.report.image, mvt, Reader{});
                    if (mv.ok) memcpy(state.containerFirstMemberClass, mv.name, sizeof(state.containerFirstMemberClass));
                }
            }
            if (m == so && state.staticMemberIndex < 0) state.staticMemberIndex = i;
        }
        if (state.staticMemberIndex < 0) return refuse("interface_container", "static_plugin_context_not_a_member_of_the_initialize_container");
    } else {
        return refuse("other", "initialize_context_is_neither_the_static_plugin_context_nor_its_container");
    }
    if (const char* p = staticContextProblem()) { state.contextRefusal = p; return; }
    state.pluginContext = so; state.contextRefusal = nullptr;
}

// ── thread evidence (constraint 3) and F4 "safe to call the host now" ──────────────────────────────────────────
struct ThreadEvidence { DWORD thread = 0; bool isInitThread = false; unsigned visible = 0, disabledVisible = 0; };
static BOOL CALLBACK countThreadWindow(HWND window, LPARAM p) {
    auto* e = reinterpret_cast<ThreadEvidence*>(p);
    if (IsWindowVisible(window)) { ++e->visible; if (!IsWindowEnabled(window)) ++e->disabledVisible; }
    return TRUE;
}
static ThreadEvidence threadEvidence() {
    ThreadEvidence e; e.thread = GetCurrentThreadId(); e.isInitThread = e.thread == state.initThread;
    EnumThreadWindows(e.thread, countThreadWindow, reinterpret_cast<LPARAM>(&e));
    return e;
}
// Hard refusals: a host call is not permitted at all (counted, reported by name).
static const char* hostCallRefusal() {
    if (!state.exactIdentity || !state.report.passed) return "read_chain_self_check_failed";
    if (state.processLatched) return "probe_latched_for_process_after_cpp_exception";
    if (state.latched) return "probe_latched_after_mismatch";
    if (state.hostFault) return "probe_disabled_after_host_fault";
    const auto e = threadEvidence();
    if (!e.isInitThread) return "probe_requires_the_initialize_thread";
    if (!e.visible) return "probe_requires_serving_thread_to_own_a_visible_host_window";
    return nullptr;
}
static RegistrySignature readSignature() {
    RegistrySignature s; uintptr_t list = 0;
    auto body = [&] {
        if (!rdv(state.base + a16::managerSlot.rva16, s.manager) || !s.manager) return;
        list = s.manager + a16::listOffset.value16;
        s.ok = rdv(s.manager + a16::activeObject.value16, s.active) && rdv(list + a16::listCount.value16, s.count) &&
               rdv(list + a16::listHead.value16, s.head) && rdv(list + a16::listTail.value16, s.tail);
    };
    if (!H16_GUARD(body, "host16_read_chain_signature")) s.ok = false;
    return s;
}
// F4: deferral reasons (not failures). Order: cheapest first.
// R6-N7 (F2): split in two so the level-0 observation can apply the same host-state checks as the census. The project
// list stability part needs the per-tick signature, which the service keeps only at a raised level (level 0 does no
// per-tick host read, unchanged); the observation then brackets its walk with two signature reads instead.
static const char* hostUiBusyReason() {
#ifdef HOST16_READ_CHAIN_TEST_BUSY
    if (const char* forced = HOST16_READ_CHAIN_TEST_BUSY()) return forced;
#endif
    if (state.shuttingDown) return "host_shutting_down";
    if (GetSystemMetrics(SM_SHUTTINGDOWN)) return "session_shutting_down";
    GUITHREADINFO gui{}; gui.cbSize = sizeof(gui);
    if (!GetGUIThreadInfo(GetCurrentThreadId(), &gui)) return "gui_thread_info_unavailable";
    if (gui.flags & GUI_INMENUMODE) return "host_in_menu_mode";
    if (gui.flags & GUI_POPUPMENUMODE) return "host_in_popup_menu";
    if (gui.flags & GUI_SYSTEMMENUMODE) return "host_in_system_menu";
    if (gui.flags & GUI_INMOVESIZE) return "host_in_move_size_loop";
    if (InSendMessageEx(nullptr) != ISMEX_NOSEND) return "serving_inside_a_sent_message";
    if (threadEvidence().disabledVisible) return "host_modal_state_disabled_window";
    return nullptr;
}
static const char* hostBusyReason() {
    if (const char* ui = hostUiBusyReason()) return ui;
    if (state.sigTicks < 2 || !sameSignature(state.sigPrevious, state.sigLast)) return "project_list_not_yet_stable_across_two_ticks";
    if (!sameSignature(state.sigLast, readSignature())) return "project_list_changed_since_last_tick";
    return nullptr;
}

// ── JSON ──────────────────────────────────────────────────────────────────────────────────────────────────────
// R19-I: one valid UTF-8 sequence at p -> its code point and length; 0 = not one (a stray byte is escaped as before).
static unsigned utf8At(const unsigned char* p, unsigned& cp) {
    const unsigned n = p[0] >= 0xc2 && p[0] < 0xe0 ? 2u : (p[0] & 0xf0) == 0xe0 ? 3u : p[0] >= 0xf0 && p[0] < 0xf5 ? 4u : 0u;
    if (!n) return 0;
    cp = p[0] & (0x7fu >> n);
    for (unsigned i = 1; i < n; ++i) { if ((p[i] & 0xc0) != 0x80) return 0; cp = cp << 6 | (p[i] & 0x3fu); }   // (stops at the terminating 0)
    return cp > 0x10ffff || (cp >= 0xd800 && cp < 0xe000) || (n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000) ? 0 : n;
}
static void js(FILE* f, const char* s) {
    if (!s) { fputs("null", f); return; }
    fputc('"', f);
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
        unsigned cp = 0;
        if (*p == '"' || *p == '\\') { fputc('\\', f); fputc(*p, f); }
        else if (const unsigned n = utf8At(p, cp)) {   // host text (lyrics, plug-in names, history titles, dB texts) is UTF-8
            if (cp >= 0x10000) fprintf(f, "\\u%04x\\u%04x", 0xd800 + ((cp - 0x10000) >> 10), 0xdc00 + ((cp - 0x10000) & 0x3ff)); else fprintf(f, "\\u%04x", cp);
            p += n - 1;
        } else if (*p < 0x20 || *p >= 0x7f) fprintf(f, "\\u%04x", *p);
        else fputc(*p, f);
    }
    fputc('"', f);
}
// Win32 class strings on 16 can end in opaque units, including an unpaired half.
// See cluster199a/sequence 5, suffix d830 5d13. Never strip or reinterpret a
// class prefix. This repairs JSON display only; matching keeps the native units.
template<size_t N> static size_t windowUnits16(wchar_t (&windowChars)[N], int count) {
    const size_t end = count <= 0 ? 0u : static_cast<size_t>(count) < N ? static_cast<size_t>(count) : N - 1;
    static_assert(N > 0, "even an empty title has its terminator");
    if (end < N) windowChars[end] = 0;
    return end;
}
static void wideJson16(FILE* f, const wchar_t* windowChars, size_t cap, const char* field = nullptr, bool shortEscape = true) {
    fputc('"', f);
    bool malformed = false;
    size_t n = 0;
    while (windowChars && n < cap && windowChars[n]) {
        unsigned c = static_cast<unsigned short>(windowChars[n++]);
        if (c >= 0xd800 && c <= 0xdfff) {
            if (c <= 0xdbff && n < cap) {
                const unsigned lo = static_cast<unsigned short>(windowChars[n]);
                if (lo >= 0xdc00 && lo <= 0xdfff) {
                    fprintf(f, "\\u%04x\\u%04x", c, lo);
                    ++n;
                    continue;
                }
            }
            malformed = true;
            c = 0xfffd;
        }
        if (shortEscape && (c == '"' || c == '\\')) { fputc('\\', f); fputc(static_cast<int>(c), f); }
        else if (c < 0x20 || c >= 0x7f || c == '"' || c == '\\') fprintf(f, "\\u%04x", c);
        else fputc(static_cast<int>(c), f);
    }
    fputc('"', f);
    // Only for named fields of an object. Never emit extra elements in an array.
    if (malformed && field) {
        fprintf(f, ",\"%s_utf16_invalid\":true,\"%s_utf16_hex\":\"", field, field);
        for (size_t i = 0; i < n && i < cap; ++i) fprintf(f, "%04x", static_cast<unsigned>(static_cast<unsigned short>(windowChars[i])));
        fputc('"', f);
    }
}
static void jw(FILE* f, const wchar_t* s) {
    wideJson16(f, s, static_cast<size_t>(-1), nullptr, false);
}
static void jhex(FILE* f, uintptr_t v) { fprintf(f, "\"0x%llx\"", static_cast<unsigned long long>(v)); }
// R6-N7 (review R5-V5 F3): a HOST ADDRESS field is printed as a number only when it lies in committed, accessible
// memory (a validated or at least existing object); a pointer into reserved-but-uncommitted, free, guard/no-access or
// unqueryable memory is printed as its category (e.g. "not_committed"), never as a number. 0 stays "0x0". RVAs and
// other non-address numbers keep jhex.
static void jaddr(FILE* f, uintptr_t v) {
    if (!v) { jhex(f, v); return; }
    const char* c = regionClass(v);
    if (!strcmp(c, "unqueryable") || !strcmp(c, "not_committed") || !strcmp(c, "guard_or_noaccess")) { js(f, c); return; }
    jhex(f, v);
}
static const char* jb(bool v) { return v ? "true" : "false"; }
static void emitObject(FILE* f, const ObjectCheck& o) {
    fputs("{\"role\":", f); js(f, o.role);
    fputs(",\"address\":", f); jaddr(f, o.address);
    fputs(",\"address_class\":", f); js(f, o.addressClass);
    fputs(",\"vtable_rva\":", f); jhex(f, rvaOf(o.vtable));
    fputs(",\"expected_vtable_rva\":", f); if (o.expectedVtable) jhex(f, o.expectedVtable - state.base); else fputs("null", f);
    fputs(",\"rtti_class\":", f); js(f, o.rttiRead ? o.rtti : nullptr);
    fprintf(f, ",\"rtti_this_offset\":%u,\"ok\":%s,\"why\":", o.rttiOffset, jb(o.ok)); js(f, o.why);
    fputs("}", f);
}
// R6-N7 (F3): `redactObject` = the observation's replies: the object is named by its address class, not its address.
static void emitGateLog(FILE* f, bool redactObject = false) {
    fputs("{\"first_failing_entry\":", f); js(f, gateLog.id); fputs(",\"why\":", f); js(f, gateLog.why);
    fputs(",\"object\":", f);
    if (redactObject) { fputs("null,\"object_address_class\":", f); js(f, gateLog.object ? regionClass(gateLog.object) : nullptr); }
    else jaddr(f, gateLog.object);
    fputs(",\"object_class\":", f); js(f, gateLog.rtti[0] ? gateLog.rtti : nullptr);
    fprintf(f, ",\"gates_checked\":%u}", gateLog.checked);
}
// F3: the nonce, single use. R4-N5 (review R3-V3 §4): while an issued nonce is outstanding (not consumed by a raise
// attempt, not expired, not forgotten by a drop) every reply REPEATS it instead of replacing it, so a concurrent
// `status` poll can no longer invalidate the nonce a probe session holds. Single use is unchanged (the first raise
// attempt consumes it, whatever its outcome); the lifetime counts from the first issue and is never extended.
// What it proves: the raise was written by someone who read THIS process's reply within the lifetime (process
// binding + freshness). It does NOT prove operator presence: any mailbox writer can read the reply.
static uint64_t mix64(uint64_t z) { z += 0x9e3779b97f4a7c15ull; z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull; z = (z ^ (z >> 27)) * 0x94d049bb133111ebull; return z ^ (z >> 31); }
static void issueNonce(FILE* f) {
    const bool reissue = state.nonceOutstanding && nowMs() - state.nonceIssuedMs <= kNonceLifetimeMs;
    if (!reissue) {
        LARGE_INTEGER q{}; QueryPerformanceCounter(&q);
        state.nonce = mix64(static_cast<uint64_t>(q.QuadPart) ^ (static_cast<uint64_t>(GetCurrentProcessId()) << 32) ^ mix64(state.noncesIssued + 1) ^
                            reinterpret_cast<uintptr_t>(&state));
        if (!state.nonce) state.nonce = 1;
        state.nonceOutstanding = true; state.nonceIssuedMs = nowMs(); ++state.noncesIssued;
    }
    const unsigned long long age = nowMs() - state.nonceIssuedMs;
    fprintf(f, "\"probe_raise_token\":{\"pid\":%lu,\"nonce\":\"%016llx\",\"single_use\":true,\"repeated_until_used_or_expired\":true,\"reissued\":%s,\"expires_in_ms\":%llu,"
               "\"proves\":\"process_binding_and_freshness_only\",\"does_not_prove\":\"operator_presence\",\"grammar\":\"set_read_chain_probe_level:<level>:pid=<pid>:nonce=<nonce>\"}",
            GetCurrentProcessId(), static_cast<unsigned long long>(state.nonce), jb(reissue), age < kNonceLifetimeMs ? kNonceLifetimeMs - age : 0ull);
}

// ── step 4: project registry (memory only) ─────────────────────────────────────────────────────────────────────
constexpr int kMaxOpenProjects = 64;
struct RegistryRow { uintptr_t node = 0, object = 0, root = 0; ObjectCheck rootCheck; bool active = false; };
struct Registry {
    bool ok = false, identityMismatch = false; const char* error = "not_read";
    uintptr_t manager = 0, service = 0, list = 0, activeObject = 0, activeRoot = 0; int count = 0;
    ObjectCheck managerCheck, serviceCheck, listCheck;
    RegistryRow projects[kMaxOpenProjects];
    bool idlePairRead221 = false;
    bool lowRead = false; unsigned char busy = 0, blocked = 0; uintptr_t otherController = 0;   // LOW confidence: reported only
};
static void readRegistry(Registry& g) {
    rc::resetInPlace(g);
    auto fail = [&](const char* why, bool mismatch = false) { g.error = why; g.identityMismatch = mismatch; };
    if (!rdv(state.base + a16::managerSlot.rva16, g.manager)) return fail("manager_slot_unreadable");
    if (!g.manager) return fail("project_manager_not_published");
    if (!checkObject(g.managerCheck, "project_manager", g.manager, a16::managerVT.rva16, ".?AVMProject@Steinberg@@", 0))
        return fail(g.managerCheck.why, true);
    g.service = g.manager + a16::serviceOffset.value16;
    if (!checkObject(g.serviceCheck, "project_context_service", g.service, a16::serviceVT.rva16, ".?AVMProject@Steinberg@@", 16))
        return fail(g.serviceCheck.why, true);
    g.list = g.manager + a16::listOffset.value16;
    if (!checkObject(g.listCheck, "open_project_list", g.list, a16::listVT.rva16, ".?AVCmLinkedList@Steinberg@@", 0))
        return fail(g.listCheck.why, true);
    uintptr_t head = 0, tail = 0;
    if (!rdv(g.manager + a16::activeObject.value16, g.activeObject) || !rdv(g.list + a16::listCount.value16, g.count) ||
        !rdv(g.list + a16::listHead.value16, head) || !rdv(g.list + a16::listTail.value16, tail))
        return fail("registry_fields_unreadable");
    if (g.count < 0 || g.count > kMaxOpenProjects) return fail("open_project_count_out_of_range");
    if ((g.count == 0) != (head == 0) || (g.count == 0) != (tail == 0)) return fail("open_project_list_empty_mismatch");
    uintptr_t node = head, last = 0; int matches = 0;
    for (int i = 0; i < g.count && i < kMaxOpenProjects; ++i) {
        for (int j = 0; j < i && j < kMaxOpenProjects; ++j) if (g.projects[j].node == node) return fail("open_project_list_cycle");
        RegistryRow& r = g.projects[i]; r.node = node;
        uintptr_t next = 0;
        if (!objectAddressOk(node) || !rdv(node, next) || !rdv(node + a16::nodeObject.value16, r.object) || !objectAddressOk(r.object))
            return fail("open_project_node_unreadable");
        r.root = r.object + a16::objectRoot.value16;
        if (!checkObject(r.rootCheck, "project_root", r.root, a16::rootVT.rva16, ".?AVMRoot@Steinberg@@", 152)) return fail(r.rootCheck.why);
        r.active = r.object == g.activeObject;
        if (r.active) { ++matches; g.activeRoot = r.root; }
        last = node; node = next;
    }
    if (node || last != tail || (g.activeObject && matches != 1)) return fail("active_project_membership_mismatch");
    // Second read of every observed edge and of the manager fields: a stale middle node or a concurrent change refuses.
    for (int i = 0; i < g.count && i < kMaxOpenProjects; ++i) {
        uintptr_t object = 0, next = 0;
        if (!rdv(g.projects[i].node + a16::nodeObject.value16, object) || object != g.projects[i].object ||
            !rdv(g.projects[i].node, next) || next != (i + 1 < g.count ? g.projects[i + 1].node : 0)) return fail("open_project_nodes_changed");
    }
    uintptr_t again = 0, active = 0; int count = -1;
    if (!rdv(state.base + a16::managerSlot.rva16, again) || again != g.manager || !rdv(g.manager + a16::activeObject.value16, active) ||
        active != g.activeObject || !rdv(g.list + a16::listCount.value16, count) || count != g.count ||
        !rdv(g.list + a16::listHead.value16, again) || again != head || !rdv(g.list + a16::listTail.value16, again) || again != tail)
        return fail("project_manager_changed");
    // LOW confidence fields (R1-N2: busy/blocked +0x70/+0x71, otherController +0x100): reported, never gated on.
    unsigned char flags[2] = {};
    g.idlePairRead221 = rd(g.manager + a16::busyFlag.value16, flags, 2);
    g.lowRead = g.idlePairRead221 && rdv(g.manager + a16::otherController.value16, g.otherController);
    g.busy = flags[0]; g.blocked = flags[1];
    g.ok = true; g.error = nullptr;
}
static bool guardedRegistry(Registry& g) {
    auto body = [&] { NativeRegionCacheScope regions; readRegistry(g); };
    if (!H16_GUARD(body, "host16_read_chain_registry")) { rc::resetInPlace(g); g.error = "read_chain_guarded_read_fault"; }
    uintptr_t node = 0;
    if (g.ok) for (int i = 0; i < g.count && i < kMaxOpenProjects; ++i) if (g.projects[i].active) node = g.projects[i].node;
    observeScope(g.ok ? g.manager : 0, g.ok ? g.activeObject : 0, node);
    return g.ok;
}

// ── step 7 (memory part): transport objects and values readable without a call ───────────────────────────────
struct BitValue { bool read = false, value = false; uint32_t raw = 0; uintptr_t address = 0; const char* confidence = "not_read"; const char* source = nullptr; };
struct ModelValue {
    const char* name = nullptr; uint32_t offset = 0; uintptr_t address = 0; bool ok = false; const char* why = "not_read";
    uint32_t kind = 0; double scale = 0, first = 0, last = 0, stored = 0; const char* confidence = "medium";
};
// R8-N9: the pre-roll / post-roll models (Transport::TPrerollValue, main + 0x2580 / + 0x2640 in 16). The api getters
// of slots 17 / 21 read them (api + 0x2340 / + 0x2400 = model + 0x80); R7 called those getters "punch in / out".
// The model offsets are derived from the pinned reader bytes (layout.preRollTimeInApi / postRollTimeInApi, i.e. the
// `add rcx, K` of slots 17 / 21), not from a new constant. The class is checked by vtable AND live RTTI.
// Static reading of the 16 exe file (results/r8-native/tools/preroll_refs16.py, timefmt_writers16.py, NOT
// host-verified): the TPrerollValue constructor builds a seconds descriptor (kind 1, scale 1.0) and an upper bound of
// 30 (seconds); loading a project / preferences (model slot 18, archive load) REPLACES the stored descriptor with the
// archived one, so a live pre-roll may carry another time format. That is why R7's level-3 precondition (descriptor
// == the seconds request) refused slot 17 live (results/r6-live/part3/c16-R12-transport3.json).
constexpr uintptr_t kPrerollValueVtRva = 0x452eb60;
static const char kPrerollValueClass[] = ".?AVTPrerollValue@Transport@Steinberg@@";
struct RollValue {
    const char* name = nullptr; uint32_t offset = 0; uintptr_t address = 0; bool ok = false; const char* why = "not_read";
    bool identity = false, descriptorRead = false, scaleIsNumber = false;
    uint32_t kind = 0; double scale = 0, first = 0, last = 0, stored = 0, seconds = 0;
    // R9-N10: kind 0 (the descriptor holds the project's time converters, not a scale): the converter as validated
    // (class only, never its address), the tempo converter's fixed-tempo flag and tempo, and the path that served it.
    bool converterRead = false, converterIsTempo = false, converterIsActiveProjects = false, modeRead = false, fixedTempo = false;
    float tempo = 0; const char* path = nullptr;
};
// R8-N9: the pinned time helper (body digest "time.helper"; results/r8-native/tools/time_helper16.py) returns, for a
// seconds request (kind 1 / scale 1.0), the stored value unchanged when the stored descriptor equals the request, and
// otherwise -- when the stored kind is neither 0 nor 0x11 -- `stored * storedScale / requestScale` with NO call. Kinds
// 0 and 0x11 hold a converter object instead of a scale and dispatch virtual calls: never called. Kinds above 16 are
// not produced by the descriptor constructor (0x2b22780 jump table 2..16): refused as unknown.
static const char* rollDescriptorWhy(uint32_t kind, double scale) {
    if (kind == 0 || kind == 0x11) return "descriptor_kind_needs_conversion_call";
    if (kind > 16) return "descriptor_kind_unknown";
    if (!std::isfinite(scale) || !(scale > 0)) return "descriptor_scale_not_finite_positive";
    return nullptr;
}
static double helperSeconds(double stored, uint32_t kind, double scale, uint32_t reqKind, double reqScale) {
    return (kind == reqKind && scale == reqScale) ? stored : (stored * scale) / reqScale;   // the helper's two call-free paths
}
// R14-A: the time base (tempo + signature track, memory only): used by the rolls below, read_midi_parts and the
// inspect_tempo_map / inspect_time_grid operations (host16_timebase_ops.inc).
#include "host16_timebase_read.inc"
// R9-N10 (user decision: pre/post-roll through Cubase's own conversion). Static reading of the 16 exe FILE
// (results/r9-native/tools/dis16.py, xref16.py, rtti_at_offset16.py, midi_read_pins16.json; NOT host-verified):
//   * descriptor kind 0 (and 0x11) is built only by 0x2b22710: {kind, interface A @+8, interface B @+0x10}, both
//     AddRef'd (slot 1); its callers pass the project root's slot 13 / slot 14 results (MRoot root interface vt
//     0x4472130: slot 13 = `mov rdx,[rcx+60h]; ...; lea rax,[rdx+1A8h]` = [root+0x60] + 0x1a8, a memory getter).
//     The 0x2b22780 constructor never produces kind 0 (it rewrites kind 0 to kind 1 / scale 1.0).
//   * the pinned helper (time.helper 0x2b22f70) for a kind-0 value and a seconds request (kind 1) returns
//     A->slot6(value) / requestScale: one virtual call into A.
//   * A is MTempoTrackEvent @0x1a8 (vtable 0x4476318); its slot 6 (0x27701b0) starts `cmp byte [rcx+14h],0; je slow`;
//     the fast branch is pure arithmetic: (double)(float)(60.0 / (double)float[rcx+10h]) * value / 480.0 (rip constants
//     60.0 @0x41b5938, 480.0 @0x41b5948) and returns. The slow branch (byte 0: tempo track active) builds a tempo-map
//     iterator under a lock mode (0x270fe40), makes indirect calls into tempo events (+0x38, +0xe8, +0x28) and WRITES
//     host memory (`and dword [rax+50h], 0FFFFFDFFh` at 0x27702d5): not side-effect free, never reproduced or called.
// So the fast branch is REPRODUCED from memory here (no call): converter A validated (exact vtables at @0 and @0x1a8,
// both RTTI MTempoTrackEvent; = the active project's [root+0x60] + 0x1a8 through the pinned slot-13 bytes), slot 6
// target and the fast-branch bytes (FNV-1a 64 of 0x4e bytes) and both constants checked in the live image, the helper
// bodies checked, the flag byte and tempo read twice. Byte 0 -> the named skip below; anything else differing -> skip.
constexpr uintptr_t kTempoTrackVtRva = 0x4475ca8, kTempoConverterVtRva = 0x4476318, kTempoConverterSlot6Rva = 0x27701b0;
constexpr uintptr_t kTempoK60Rva = 0x41b5938, kTempoK480Rva = 0x41b5948, kRootSlot13Rva = 0x2758c60;
constexpr uint32_t kTempoConverterInTrack = 0x1a8, kTempoInConverter = 0x10, kFixedTempoFlagInConverter = 0x14, kTempoTrackInRoot = 0x60;
constexpr unsigned kTempoFastPathBytes = 0x4e; constexpr unsigned long long kTempoFastPathFnv = 0xa3dd772d5c6990c8ull;
static constexpr const char* kRootSlot13Bytes = "15:45e2037e7a076490728f88bea3cc377b5d534a278e0af46af7863c6b3a8718e8";
static const char kTempoTrackClass[] = ".?AVMTempoTrackEvent@Steinberg@@";
static uintptr_t transportActiveRoot = 0;   // set by guardedTransportMemory's caller (the registry read just before)
static unsigned long long fnv64(const unsigned char* b, size_t n) { unsigned long long h = 0xcbf29ce484222325ull; for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 0x100000001b3ull; } return h; }
static double tempoFastBranch(float tempo, double value) {   // the host's instruction order: cvtps2pd, divsd, cvtpd2ps, cvtps2pd, mulsd, divsd
    const float q = static_cast<float>(60.0 / static_cast<double>(tempo));
    return (static_cast<double>(q) * value) / 480.0;
}
static void readRollKind0(RollValue& m) {
    m.path = "memory_replica_of_tempo_converter_fixed_tempo_branch";
    uintptr_t a = 0, track = 0, vt0 = 0, vt1 = 0, slot6 = 0;
    if (!rdv(m.address + t16::timeDescriptor.value16 + 8, a)) { m.why = "roll_converter_unreadable"; return; }
    m.converterRead = true;
    if (!a || (a & 7) || a < kTempoConverterInTrack || !objectAddressOk(a - kTempoConverterInTrack) || !objectAddressOk(a)) { m.why = "roll_converter_not_a_validated_object"; return; }
    track = a - kTempoConverterInTrack;
    const char* why = nullptr;
    if (!rdv(track, vt0) || !rdv(a, vt1) || vt0 != state.base + kTempoTrackVtRva || vt1 != state.base + kTempoConverterVtRva ||
        !rc::rttiIs(state.report.image, vt0, kTempoTrackClass, 0, Reader{}, &why) || !rc::rttiIs(state.report.image, vt1, kTempoTrackClass, kTempoConverterInTrack, Reader{}, &why)) {
        m.why = "roll_converter_not_the_tempo_track_converter"; return;
    }
    m.converterIsTempo = true;
    unsigned char code[kTempoFastPathBytes] = {}; double k60 = 0, k480 = 0; unsigned char s13[21] = {};
    if (!rdv(vt1 + 8ull * 6, slot6) || slot6 != state.base + kTempoConverterSlot6Rva || !rd(slot6, code, sizeof(code)) || fnv64(code, sizeof(code)) != kTempoFastPathFnv ||
        !rdv(state.base + kTempoK60Rva, k60) || !rdv(state.base + kTempoK480Rva, k480) || k60 != 60.0 || k480 != 480.0 ||
        !cg::checkBody(state.report.image, state.base, "time.helperEntry", Reader{}).ok || !cg::checkBody(state.report.image, state.base, "time.helper", Reader{}).ok) {
        m.why = "roll_conversion_code_differs"; return;
    }
    // the converter must be the ACTIVE project's tempo converter: [root interface + 0x60] + 0x1a8 (root slot 13 pinned)
    uintptr_t rvt = 0, s13t = 0, rootTrack = 0;
    if (!transportActiveRoot) { m.why = "active_project_root_unavailable"; return; }
    if (!rdv(transportActiveRoot, rvt) || rvt != state.base + a16::rootVT.rva16 || !rdv(rvt + 8ull * 13, s13t) || s13t != state.base + kRootSlot13Rva ||
        !rd(s13t, s13, sizeof(s13)) || !::compat16::matches(kRootSlot13Bytes, s13, sizeof(s13)) || !rdv(transportActiveRoot + kTempoTrackInRoot, rootTrack)) { m.why = "root_tempo_track_getter_differs"; return; }
    if (rootTrack != track) { m.why = "roll_converter_is_not_the_active_project_tempo_track"; return; }
    m.converterIsActiveProjects = true;
    unsigned char flag1 = 0, flag2 = 0; float t1 = 0, t2 = 0;
    if (!rdv(a + kFixedTempoFlagInConverter, flag1) || !rdv(a + kTempoInConverter, t1) || !rdv(a + kFixedTempoFlagInConverter, flag2) || !rdv(a + kTempoInConverter, t2) ||
        flag1 != flag2 || memcmp(&t1, &t2, sizeof(t1))) { m.why = "tempo_converter_changed_during_read"; return; }
    m.modeRead = true; m.fixedTempo = flag1 != 0; m.tempo = t1;
    if (!m.fixedTempo) {   // R14-A: tempo-track mode through the time base replica (memory; the host's slow branch is never called)
        tbr::pinFailed = nullptr; tbr::pinsChecked = 0; tbr::readTempo(transportActiveRoot);
        const tbr::TempoRead& tr = tbr::tempo;
        if (!tr.ownerOk || !tr.snap || tr.snap->track != track || tr.fixed) { m.why = tr.ownerOk ? "tempo_converter_changed_during_read" : tr.why; return; }
        if (!tr.secondsOk) { m.why = tr.secondsWhy; return; }
        if (!std::isfinite(m.stored) || m.stored < 0) { m.why = "roll_value_not_finite_or_negative"; return; }
        m.path = "memory_replica_of_tempo_converter_tempo_map_branch";
        m.seconds = host16_timebase::t2sMap(tr.ev, tr.n, m.stored, tr.math) / 1.0;   // / the seconds request's scale (1.0), as the fixed branch
        m.ok = true; m.why = nullptr; return;
    }
    if (!std::isfinite(t1) || !(t1 > 0)) { m.why = "fixed_tempo_not_finite_positive"; return; }
    if (!std::isfinite(m.stored) || m.stored < 0) { m.why = "roll_value_not_finite_or_negative"; return; }
    m.seconds = tempoFastBranch(t1, m.stored) / 1.0;   // / the seconds request's scale (helper `divsd xmm0,[rdi+8]`, 1.0)
    m.ok = true; m.why = nullptr;
}
struct TransportMemory {
    bool ok = false, identityMismatch = false; const char* error = "not_read";
    uintptr_t main = 0, api = 0;
    ObjectCheck mainCheck, apiCheck, recordCheck, cycleCheck, punchLinkCheck, metronomeCheck;
    BitValue playing, recording, cycleParameter, punchLinked, metronome;
    unsigned long long cycleGuardQword = 0; unsigned char cycleGuardByte = 0; bool cycleGuardsRead = false;
    ModelValue models[5];
    RollValue rolls[2];   // R8-N9: pre_roll, post_roll (report-only at level 0: never latches, never fails the read)
};
static void readRoll(TransportMemory& t, RollValue& m, const char* name, uint32_t timeInApi) {
    m.name = name; m.offset = static_cast<uint32_t>(timeInApi + t16::transportApi.value16 - t16::timeValue.value16); m.address = t.main + m.offset;
    uintptr_t vt = 0, stored = 0; double limits[2] = {};
    const char* why = nullptr;
    // R9-N10 (R8-V8 N2): a TPrerollValue / stored-time identity mismatch is an identity mismatch of the transport read
    // (as for the five time models): the transport read fails and latches, level 3 is refused (R8: only that roll was skipped).
    if (!rdv(m.address, vt) || vt != state.base + kPrerollValueVtRva || !rc::rttiIs(state.report.image, vt, kPrerollValueClass, 0, Reader{}, &why)) { m.why = "roll_model_identity_mismatch"; t.identityMismatch = true; return; }
    if (!rdv(m.address + t16::timeValue.value16, stored) || stored != state.base + t16::storedTimeTable.rva16) { m.why = "stored_time_identity_mismatch"; t.identityMismatch = true; return; }
    m.identity = true;
    if (!rdv(m.address + t16::timeDescriptor.value16, m.kind) || !rdv(m.address + t16::timeDescriptor.value16 + 8, m.scale) ||
        !rd(m.address + t16::timeBounds.value16, limits, sizeof(limits)) || !rdv(m.address + t16::timeValue.value16 + 0x10, m.stored)) { m.why = "roll_model_unreadable"; return; }
    m.descriptorRead = true;
    m.first = limits[0]; m.last = limits[1];
    if (m.kind == 0) { readRollKind0(m); return; }   // R9-N10: the host's own fixed-tempo conversion, reproduced from memory
    if (const char* w = rollDescriptorWhy(m.kind, m.scale)) { m.why = w; m.scaleIsNumber = !(m.kind == 0 || m.kind == 0x11) && std::isfinite(m.scale); return; }
    m.scaleIsNumber = true;
    if (!std::isfinite(m.stored) || !std::isfinite(m.first) || !std::isfinite(m.last) || m.first > m.last || m.stored < m.first || m.stored > m.last) {
        m.why = "roll_value_not_finite_or_outside_bounds"; return;
    }
    m.seconds = helperSeconds(m.stored, m.kind, m.scale, 1u, 1.0);
    m.ok = true; m.why = nullptr;
}
static bool parameterBit(uintptr_t parameter, BitValue& out, const char* confidence, const char* source) {
    const auto& L = state.report.layout;
    uint32_t first = 0, second = 0;
    out.address = parameter + L.parameterBitsOffset; out.confidence = confidence; out.source = source;
    if (!rdv(out.address, first) || !rdv(out.address, second) || ((first ^ second) >> L.parameterBitShift & 1u)) return false;
    out.raw = second; out.value = (second >> L.parameterBitShift & 1u) != 0; out.read = true;
    return true;
}
static void readTransportMemory(TransportMemory& t) {
    rc::resetInPlace(t);
    auto fail = [&](const char* why, bool mismatch = false) { t.error = why; t.identityMismatch = mismatch; };
    const auto& L = state.report.layout;
    if (!rdv(state.base + t16::transportSlot.rva16, t.main)) return fail("transport_slot_unreadable");
    if (!t.main) return fail("transport_not_published");
    if (!checkObject(t.mainCheck, "transport_device", t.main, t16::mainTable.rva16, ".?AVTransportDevice@Transport@Steinberg@@", 0))
        return fail(t.mainCheck.why, true);
    t.api = t.main + t16::transportApi.value16;
    if (!checkObject(t.apiCheck, "transport_api", t.api, t16::apiTable.rva16, ".?AVTransportDevice@Transport@Steinberg@@", 704))
        return fail(t.apiCheck.why, true);
    struct Param { ObjectCheck* check; const char* role; uintptr_t at; };
    const Param params[] = {{&t.recordCheck, "record_parameter", t.main + t16::recordParameter.value16},
                            {&t.cycleCheck, "cycle_parameter", t.main + t16::cycleParameter.value16},
                            {&t.punchLinkCheck, "punch_link_parameter", t.main + t16::punchLinkParameter.value16},
                            {&t.metronomeCheck, "metronome_parameter", t.main + t16::metronomeParameter.value16}};
    for (const auto& p : params)
        if (!checkObject(*p.check, p.role, p.at, t16::parameterTable.rva16, ".?AVValue@Binding@Steinberg@@", 0)) return fail(p.check->why, true);
    // playing: the self-checked api slot-5 getter is `movzx eax, byte [rcx+d]; ret` -> the byte itself.
    unsigned char playing = 0;
    t.playing.address = t.api + L.playingByteInApi; t.playing.confidence = "medium"; t.playing.source = "byte_at_api_offset_decoded_from_playing_reader_pin";
    if (rdv(t.playing.address, playing)) { t.playing.read = true; t.playing.raw = playing; t.playing.value = playing != 0; }
    // recording: api slot 7 = `add rcx,d; call [param vt + 0xe0]; setne` -> the parameter bit (LOW: reader/slot 7 low).
    parameterBit(t.api + L.recordParameterInApi, t.recording, "low", "parameter_bit_via_recording_reader_pin_low");
    parameterBit(t.main + t16::cycleParameter.value16, t.cycleParameter, "medium", "cycle_parameter_bit_only_slot16_reader_has_extra_guards");
    parameterBit(t.main + t16::punchLinkParameter.value16, t.punchLinked, "medium", "punch_link_parameter_bit_offset_inferred_bracketed");
    parameterBit(t.main + L.metronomeParameterInMain, t.metronome, "medium", "metronome_parameter_bit_as_15_readMetronomeEnabled");
    t.cycleGuardsRead = rdv(t.api + L.cycleGuardQwordInApi, t.cycleGuardQword) && rdv(t.api + L.cycleGuardByteInApi, t.cycleGuardByte);
    struct M { const char* name; uint32_t offset; };
    const M models[] = {{"position", static_cast<uint32_t>(t16::positionModel.value16)}, {"left_locator", static_cast<uint32_t>(t16::leftModel.value16)},
                        {"right_locator", static_cast<uint32_t>(t16::rightModel.value16)}, {"punch_in", static_cast<uint32_t>(t16::punchInModel.value16)},
                        {"punch_out", static_cast<uint32_t>(t16::punchOutModel.value16)}};
    for (size_t i = 0; i < 5 && i < sizeof(models) / sizeof(models[0]); ++i) {
        ModelValue& m = t.models[i]; m.name = models[i].name; m.offset = models[i].offset; m.address = t.main + m.offset;
        uintptr_t vt = 0, stored = 0; double limits[2] = {};
        const char* why = nullptr;
        if (!rdv(m.address, vt) || vt != state.base + t16::timeTable.rva16 ||
            !rc::rttiIs(state.report.image, vt, ".?AVTTimeValue@Transport@Steinberg@@", 0, Reader{}, &why)) { m.why = "time_model_identity_mismatch"; t.identityMismatch = true; continue; }
        if (!rdv(m.address + t16::timeValue.value16, stored) || stored != state.base + t16::storedTimeTable.rva16) { m.why = "stored_time_identity_mismatch"; t.identityMismatch = true; continue; }
        if (!rdv(m.address + t16::timeDescriptor.value16, m.kind) || !rdv(m.address + t16::timeDescriptor.value16 + 8, m.scale) ||
            !rd(m.address + t16::timeBounds.value16, limits, sizeof(limits)) || !rdv(m.address + t16::timeValue.value16 + 0x10, m.stored)) { m.why = "time_model_unreadable"; continue; }
        m.first = limits[0]; m.last = limits[1];
        // Same acceptance as 15 bounds(): seconds descriptor (kind 1, scale 1.0) and finite ordered limits.
        if (m.kind != 1 || m.scale != 1.0 || !std::isfinite(m.first) || !std::isfinite(m.last) || m.first > m.last) { m.why = "time_model_not_seconds_descriptor"; continue; }
        m.ok = true; m.why = nullptr;
    }
    // R8-N9: the pre-roll / post-roll models, reported (identity, descriptor, bounds); a failure here never latches.
    readRoll(t, t.rolls[0], "pre_roll", L.preRollTimeInApi);
    readRoll(t, t.rolls[1], "post_roll", L.postRollTimeInApi);
    if (t.identityMismatch) return fail("time_model_identity_mismatch", true);
    t.ok = true; t.error = nullptr;
}
static bool guardedTransportMemory(TransportMemory& t, uintptr_t activeRoot = 0) {
    transportActiveRoot = activeRoot;   // R9-N10: the kind-0 roll converter must be this project's tempo converter
    auto body = [&] { NativeRegionCacheScope regions; readTransportMemory(t); };
    if (!H16_GUARD(body, "host16_read_chain_transport_memory")) { rc::resetInPlace(t); t.error = "read_chain_guarded_read_fault"; return false; }
    return t.ok;
}

// ── step 5: broker (probe >= 1; the first host call) ───────────────────────────────────────────────────────────
using QueryFn = int32_t (*)(void*, const unsigned char*, void**);
using ReleaseFn = uint32_t (*)(void*);
struct BrokerCheck {
    bool ran = false, ok = false, mismatch = false, busy = false; const char* error = "not_run"; unsigned calls = 0;
    uintptr_t context = 0, broker = 0, brokerVtable = 0; char brokerClass[128] = {};
    int32_t queryResult = 0; bool brokerIsContextPlus68 = false, released = false;
    const char* lookupRefusal = nullptr;   // the gate's reason: broker slot 3 is below the bar and is never called
};
// A gated release: the object's release entry must pass the gate; otherwise the reference is NOT released (a leak
// is preferred to a call into an unproven target) and the caller reports a mismatch.
static bool gatedRelease(uintptr_t object, const char* id, unsigned& calls) {
    const uintptr_t target = gatedTarget(object, id);
    if (!target) return false;
    ++calls; ++state.hostCalls;
    reinterpret_cast<ReleaseFn>(callAddress(target))(reinterpret_cast<void*>(object));
    return true;
}
static void brokerBody(BrokerCheck& b) {
    b.ran = true;
    auto fail = [&](const char* why, bool mismatch) { b.error = why; b.mismatch = mismatch; };
    // R4-N5 (C1): the callee is the static plugin context (image .data, process lifetime; its AddRef is `mov eax,1;
    // ret`), never the initialize argument. No plugin context (argument neither the static object nor its container):
    // refused before any call, not a mismatch (nothing in the host changed; the argument is simply not usable).
    if (!state.pluginContext) return fail(state.contextRefusal ? state.contextRefusal : "no_static_plugin_context", false);
    b.context = state.pluginContext;
    if (const char* p = staticContextProblem()) return fail(p, true);   // re-validated before every use
    // The QueryInterface (723 bytes, pinned) compares the request against IID constants in .data; the broker branch's
    // constant must still be the broker IID in LIVE memory (otherwise an earlier branch or none would answer).
    unsigned char iid[16] = {};
    if (!rd(state.base + calls::facts::kContextQiBrokerIidRva, iid, sizeof(iid)) || memcmp(iid, kBrokerIid, sizeof(iid)))
        return fail("context_query_broker_iid_constant_differs", true);
    const uintptr_t qi = gatedTarget(b.context, "broker.context.queryInterface");
    if (!qi || !gateOk(b.context, "broker.context.addRef(internal)", false)) return fail("call_gate_refused", true);
    void* broker = nullptr;
    ++b.calls; ++state.hostCalls; state.brokerQueried = true;
    b.queryResult = reinterpret_cast<QueryFn>(callAddress(qi))(reinterpret_cast<void*>(b.context), kBrokerIid, &broker);
    b.broker = reinterpret_cast<uintptr_t>(broker);
    // Post-check BEFORE any use: the decoded QueryInterface answers context + 0x68 for this iid.
    b.brokerIsContextPlus68 = b.broker == b.context + cg::kBrokerInContext;
    if (b.broker) {
        rdv(b.broker, b.brokerVtable);
        const auto view = rc::rttiOfVtable(state.report.image, b.brokerVtable, Reader{});
        if (view.ok) memcpy(b.brokerClass, view.name, sizeof(b.brokerClass));
    }
    if (b.queryResult != 0 || !broker) return fail("broker_query_refused", true);
    if (!b.brokerIsContextPlus68) return fail("broker_is_not_context_plus_0x68_not_released", true);
    // The lookup is NOT called: the gate names why (below the bar). Checked for the report only.
    if (!gateOk(b.broker, "broker.lookup", true)) { b.lookupRefusal = gateLog.why; gateLogReset(); }
    b.released = gatedRelease(b.broker, "broker.release", b.calls);
    if (!b.released) return fail("broker_release_gate_refused_reference_kept", true);
    b.ok = true; b.error = nullptr;
}
static void brokerStep(BrokerCheck& b) {
    rc::resetInPlace(b);
    if (const char* refusal = hostCallRefusal()) { b.error = refusal; return; }
    if (const char* busy = hostBusyReason()) { b.error = "host_busy"; b.busy = true; state.lastBusy = busy; ++state.busyDeferrals; return; }
    auto body = [&] { NativeRegionCacheScope regions; brokerBody(b); };
    if (!H16_GUARD(body, "host16_read_chain_broker")) {
        b.ok = false; b.error = "read_chain_guarded_fault_during_host_call"; state.hostFault = true; latch("5_broker", b.error); return;
    }
    if (b.mismatch) latch("5_broker", b.error);
    else if (b.ok) state.stepBroker = true;
}

// ── step 6: root track census (probe >= 2) ─────────────────────────────────────────────────────────────────────
// R4-N5 (review R3-V3 D1 + lock): the census is read from MEMORY: list head [list+0xb0] (pinned accessor
// constructor), next [node+0x10] (pinned iterator.primary.next), child generic = node+0x20 (pinned iterator.next),
// the name through the name node X = [node+0x58] (class allowlist, slot 26 pinned) and its FString at X+0x18 (vtable,
// slots 4/3 pinned). No iterator, no list lock, no name call. The iterator walk, the child QueryInterface and the
// name getter remain as an OPT-IN cross-check (`inspect_root_track_names:cross_check`) that must reproduce the memory
// census exactly; it runs only after a non-acquiring query of the list's read-lock mutex says the acquire would
// neither block nor recurse into a lock this thread already holds.
constexpr unsigned kMaxCensus = cg::kMaxChildren;
struct NameRead {
    bool ok = false, identity = false, wide = false, truncated = false; const char* why = "not_read";
    uintptr_t node = 0, string = 0, buffer = 0; uint32_t flags = 0, length = 0; char nodeClass[64] = {};
    wchar_t text[256] = {};
    // R5-N6 (N2): on a refusal for a name object's class, the class actually found (memory reads only)
    const char* foundObject = nullptr; char foundClass[128] = {}; uint32_t foundThisOffset = 0; uintptr_t foundVtRva = 0;
};
struct CensusRow {
    wchar_t name[256] = {}; const char* kind = nullptr; char nativeClass[64] = {}; char nameNodeClass[64] = {};
    bool track = false, storedWide = false, truncated = false; uintptr_t node = 0, buffer = 0;
    bool ownRule = false; const char* nameWhy = nullptr;   // R19-I (F7)
};
struct SkippedClass { char rtti[64] = {}; unsigned count = 0; };
constexpr unsigned kMaxSkippedClasses = 16;
struct LockProbe {
    bool ran = false, ok = false; const char* why = "not_run"; uintptr_t owner = 0, lock = 0, tracking = 0, impl = 0;
    unsigned long long mutex = 0; long currentCount = 0; bool ownedByCaller = false, abandoned = false;
};
struct CrossCheck {
    bool requested = false, ran = false, ok = false, mismatch = false; const char* error = "not_requested";
    unsigned calls = 0, queries = 0, releases = 0, visited = 0, getterCalls = 0, getterSkippedNarrow = 0, getterSkippedOwnRule = 0, getterPointerMatches = 0;
    uintptr_t rootGeneric = 0, iterator = 0; char rootGenericClass[128] = {}, iteratorClass[128] = {}; LockProbe lock;
};
struct Census {
    bool ok = false, mismatch = false, complete = false, busy = false; const char* error = "not_run"; unsigned calls = 0, visited = 0, count = 0;
    uintptr_t root = 0, trackList = 0;
    unsigned skipped = 0; SkippedClass skippedClasses[kMaxSkippedClasses]; unsigned skippedClassCount = 0;
    uintptr_t seen[kMaxCensus] = {};
    CensusRow trackRows[kMaxCensus];
    CrossCheck cross;
    // R5-N6 (N2): the name object whose class stopped the census, as found
    const char* foundObject = nullptr; char foundClass[128] = {}; uint32_t foundThisOffset = 0; uintptr_t foundVtRva = 0;
    int foundTrackIndex = -1; char foundTrackClass[64] = {};
};
static Census census;   // 512 names: kept off the host thread's stack
using IteratorFn = uintptr_t (*)(void*);
using NameFn = const wchar_t* (*)(void*);
static const char* kindOfClass(const char* rtti) {
    if (!strcmp(rtti, ".?AVMMidiTrackEvent@Steinberg@@")) return "native_midi_track_event";
    if (!strcmp(rtti, ".?AVMInstrumentTrackEvent@Steinberg@@")) return "native_instrument_track_event";
    if (!strcmp(rtti, ".?AVMAudioTrackEvent@Steinberg@@")) return "native_audio_track_event_UI_subtype_unassessed";
    if (!strcmp(rtti, ".?AVMFolderTrack@Steinberg@@")) return "native_folder_track";
    if (!strcmp(rtti, ".?AVMTimeScaleTrack@Steinberg@@")) return "native_ruler_time_scale_track";
    // R19-I (F7)
    static constexpr const char* const more[][2] = {{".?AVMTempoTrackEvent@Steinberg@@", "native_tempo_track_event"}, {".?AVMSignatureTrackEvent@Steinberg@@", "native_signature_track_event"},
        {".?AVMDeviceTrackEvent@Steinberg@@", "native_device_channel_track_event"}, {".?AVMMarkerTrackEvent@Steinberg@@", "native_marker_track_event"}, {".?AVMChordTrackEvent@Steinberg@@", "native_chord_track_event"},
        {".?AVMPlayRangeTrackEvent@Steinberg@@", "native_arranger_track_event"}, {".?AVMTransposeTrackEvent@Steinberg@@", "native_transpose_track_event"}, {".?AVMVideoTrackEvent@Video@Steinberg@@", "native_video_track_event"},
        {".?AVMDrumTrackEvent@DrumTrack@Steinberg@@", "native_drum_track_event"}, {".?AVMSamplerTrackEvent@Steinberg@@", "native_sampler_track_event"}};
    for (const auto& m : more) if (!strcmp(rtti, m[0])) return m[1];
    return "unclassified";
}
static void noteSkipped(Census& c, uintptr_t vtable) {
    ++c.skipped;
    const auto v = rc::rttiOfVtable(state.report.image, vtable, Reader{});
    char name[64] = {};
    const char* text = v.ok ? v.name : "unreadable_class";
    size_t n = strlen(text); if (n > sizeof(name) - 1) n = sizeof(name) - 1;
    memcpy(name, text, n);
    for (unsigned i = 0; i < c.skippedClassCount && i < kMaxSkippedClasses; ++i) if (!strcmp(c.skippedClasses[i].rtti, name)) { ++c.skippedClasses[i].count; return; }
    if (c.skippedClassCount < kMaxSkippedClasses) { memcpy(c.skippedClasses[c.skippedClassCount].rtti, name, sizeof(name)); c.skippedClasses[c.skippedClassCount].count = 1; ++c.skippedClassCount; }
}
static void copyName(char* out, size_t cap, const char* text) { size_t n = strlen(text); if (n > cap - 1) n = cap - 1; memcpy(out, text, n); out[n] = 0; }
// A memory/internal entry whose object is not instantiated here: its IMAGE vtable is checked (class, slot, pin, body).
static bool gateImageVtable(const char* id) {
    const auto* e = cg::entry(id);
    ++gateLog.checked;
    if (!e) { if (!gateLog.id) { gateLog.id = id; gateLog.why = "call_target_not_in_table"; } return false; }
    const auto g = cg::check(state.report.image, state.base, 0, e, false, Reader{}, state.base + e->vtableRva);
    if (!g.ok && !gateLog.id) { gateLog.id = id; gateLog.why = g.why; }
    return g.ok;
}
static bool gateBody(const char* id) {
    const auto r = cg::checkBody(state.report.image, state.base, id, Reader{});
    ++gateLog.checked;
    if (!r.ok && !gateLog.id) { gateLog.id = id; gateLog.why = r.why; }
    return r.ok;
}
// D1: the track name from memory, exactly what the name getter would return (primary slot 55 -> slot 70 -> X slot 26
// -> FString slot 4 -> slot 3 text16), without calling it. `primary` = the track node (class@0).
static bool readTrackName(uintptr_t primary, const char* rttiClass, NameRead& n) {
    rc::resetInPlace(n);
    auto fail = [&](const char* why, bool identity) { n.why = why; n.identity = identity; return false; };
    namespace fx = calls::facts;
    const auto* s70 = cg::childEntry(rttiClass, ".primary.slot70(internal,memory getter)");
    if (!s70 || !gateOk(primary, s70->id, false)) return fail("name_chain_gate_refused", true);
    if (!rdv(primary + 0x58, n.node)) return fail("name_node_unreadable", false);
    if (!n.node) return fail("track_name_node_null", false);   // the getter would return null
    uintptr_t vt = 0;
    if (!objectAddressOk(n.node) || !rdv(n.node, vt)) return fail("name_node_unreadable", false);
    // R5-N6 (N2): record the class found (RTTI + vtable RVA) for the reply; outside the allowlist is a refusal + drop,
    // not a latch (the allowlist is an unverified assumption about the host, not a pinned identity).
    auto found = [&](const char* object, uintptr_t foundVt) {
        n.foundObject = object; n.foundVtRva = rvaOf(foundVt);
        if (vtableAddressOk(foundVt)) {
            const auto v = rc::rttiOfVtable(state.report.image, foundVt, Reader{});
            copyName(n.foundClass, sizeof(n.foundClass), v.ok ? v.name : "unreadable_class"); n.foundThisOffset = v.ok ? v.thisOffset : 0;
        } else copyName(n.foundClass, sizeof(n.foundClass), "vtable_not_in_image_readonly_data");
    };
    const auto* cls = cg::nameNodeClass(state.base, vt);
    if (!cls) { found("name_node", vt); return fail("name_node_class_not_in_allowlist", false); }
    const char* why = nullptr;
    // An allowlisted vtable whose RTTI differs from the file: the image changed -> identity mismatch (latch).
    if (!rc::rttiIs(state.report.image, vt, cls->rttiClass, 0, Reader{}, &why)) { found("name_node", vt); return fail("name_node_class_mismatch", true); }
    copyName(n.nodeClass, sizeof(n.nodeClass), cls->rttiClass);
    const auto* e26 = cg::entry("nameNode.MDataNode.slot26(memory)");
    uintptr_t live26 = 0;
    if (!e26 || !rdv(vt + 8ull * e26->slot, live26) || live26 != state.base + e26->targetRva) return fail("name_node_slot26_differs", true);
    if (!gateImageVtable("nameNode.MDataNode.slot26(memory)")) return fail("name_node_slot26_pin_mismatch", true);
    n.string = n.node + fx::kNameStringInNode;
    // R5-N6 (N2): a name string that is not an FString (other vtable) is a class outside the allowlist too: named,
    // refused, dropped. An FString whose live slots/pins differ from the file stays a mismatch (gate, latch).
    uintptr_t svt = 0;
    if (!rdv(n.string, svt)) return fail("name_string_unreadable", false);
    if (svt != state.base + fx::kFStringVtRva) { found("name_string", svt); return fail("name_string_class_not_fstring", false); }
    if (!gateOk(n.string, "nameString.FString.slot4(memory)", false) || !gateOk(n.string, "nameString.FString.text16(memory)", false))
        return fail("name_string_gate_refused", true);
    uint32_t flags2 = 0; uintptr_t buffer2 = 0;
    if (!rdv(n.string + fx::kFStringFlags, n.flags) || !rdv(n.string + fx::kFStringBuffer, n.buffer)) return fail("name_string_unreadable", false);
    n.length = n.flags & fx::kFStringLenMask; n.wide = (n.flags >> fx::kFStringWideBit & 1u) != 0;
    if (!n.buffer || !n.length) { n.text[0] = 0; }   // text16 returns the buffer (wide) or the static empty string: ""
    else {
        const unsigned take = n.length > 255 ? 255 : n.length;
        if (take >= 256) return fail("name_length_bound", false);   // bound of text[256] / tmp[257] (never taken)
        n.truncated = n.length > 255;
        if (n.wide) {
            wchar_t tmp[257] = {};
            if (!rd(n.buffer, tmp, sizeof(wchar_t) * (take + (n.truncated ? 0 : 1)))) return fail("name_buffer_unreadable", false);
            if (!n.truncated && tmp[take]) return fail("name_string_not_terminated", false);
            memcpy(n.text, tmp, sizeof(wchar_t) * take); n.text[take] = 0;
        } else {
            // Narrow: text16 would first widen it IN PLACE (MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS), host
            // heap). The bridge converts its own copy the same way and leaves the host string untouched.
            char tmp[257] = {};
            if (!rd(n.buffer, tmp, take + (n.truncated ? 0 : 1))) return fail("name_buffer_unreadable", false);
            if (!n.truncated && tmp[take]) return fail("name_string_not_terminated", false);
            const int w = MultiByteToWideChar(CP_ACP, n.truncated ? 0 : MB_ERR_INVALID_CHARS, tmp, n.truncated ? static_cast<int>(take) : -1, n.text, 255);
            if (w <= 0) return fail("narrow_name_not_convertible", false);
            n.text[w < 256 ? w : 255] = 0;
        }
    }
    // Torn-read guard: the string header must be unchanged after the copy.
    if (!rdv(n.string + fx::kFStringFlags, flags2) || !rdv(n.string + fx::kFStringBuffer, buffer2) || flags2 != n.flags || buffer2 != n.buffer)
        return fail("name_string_changed_while_read", false);
    n.ok = true; n.why = nullptr;
    return true;
}
static void censusMemoryBody(Census& c, const Registry& g) {
    auto fail = [&](const char* why, bool mismatch) { if (!c.mismatch) { c.error = why; c.mismatch = mismatch; } };
    if (!g.activeRoot) return fail("no_current_project", false);
    c.root = g.activeRoot;
    const uintptr_t primary = c.root - cg::kRootInPrimary;
    if (!gateOk(primary, "root.primary.slot70(internal,memory getter)", false)) return fail("call_gate_refused", true);
    if (!rdv(primary + cg::kTrackListInRootPrimary, c.trackList) || !objectAddressOk(c.trackList)) return fail("track_list_unreadable", true);
    if (!gateOk(c.trackList, "trackList.accessorFactory(internal)", false)) return fail("call_gate_refused", true);   // MTrackList@0, exact vtable
    // The layout is the pinned code's: head (accessor constructor), next (iterator.primary.next), child (iterator.next).
    if (!gateBody("trackList.accessorCtor") || !gateImageVtable("iterator.primary.next(internal)") || !gateImageVtable("iterator.next"))
        return fail("census_layout_code_differs", true);
    uintptr_t head = 0, node = 0;
    if (!rdv(c.trackList + cg::kListHead, head)) return fail("track_list_head_unreadable", true);
    node = head;
    bool complete = true;
    while (node) {
        if (c.visited >= kMaxCensus) { complete = false; fail("track_list_longer_than_bound", false); break; }
        for (unsigned i = 0; i < c.visited; ++i) if (c.seen[i] == node) { fail("track_list_cycle", true); complete = false; break; }
        if (c.mismatch) break;
        c.seen[c.visited++] = node;
        uintptr_t next = 0, childVt = 0;
        if (!objectAddressOk(node) || !rdv(node + cg::kNodeNext, next) || !rdv(node + cg::kChildGenericInNode, childVt)) { fail("track_list_node_unreadable", true); complete = false; break; }
        const auto* cls = cg::childClassByGenericVtable(state.base, childVt);
        if (!cls) { noteSkipped(c, childVt); node = next; continue; }   // class outside the table: nothing read beyond its vtable
        NameRead nr;
        const bool ownRule = cg::nameHasOwnRule(cls->rttiClass), named = readTrackName(node, cls->rttiClass, nr);
        if (!named && ownRule && !nr.identity) { nr.text[0] = 0; nr.buffer = 0; nr.wide = nr.truncated = false; }   // R19-I (F7): no stored text is a normal state of these classes
        else if (!named) {
            if (nr.foundObject) {   // R5-N6 (N2)
                c.foundObject = nr.foundObject; memcpy(c.foundClass, nr.foundClass, sizeof(c.foundClass)); c.foundThisOffset = nr.foundThisOffset;
                c.foundVtRva = nr.foundVtRva; c.foundTrackIndex = static_cast<int>(c.visited) - 1; copyName(c.foundTrackClass, sizeof(c.foundTrackClass), cls->rttiClass);
            }
            fail(nr.why, nr.identity); complete = false; break;
        }
        if (c.count < kMaxCensus) {
            CensusRow& row = c.trackRows[c.count];
            rc::resetInPlace(row);
            row.track = true; row.kind = kindOfClass(cls->rttiClass); row.storedWide = nr.wide; row.truncated = nr.truncated;
            row.node = node; row.buffer = nr.buffer; row.ownRule = ownRule; row.nameWhy = named ? nullptr : nr.why;
            copyName(row.nativeClass, sizeof(row.nativeClass), cls->rttiClass);
            copyName(row.nameNodeClass, sizeof(row.nameNodeClass), nr.nodeClass);
            memcpy(row.name, nr.text, sizeof(row.name));
            ++c.count;
        }
        node = next;
    }
    // Stability: the same node sequence on a second memory walk (a concurrent change is not a mismatch: retry later).
    if (complete && !c.mismatch) {
        uintptr_t again = 0; unsigned i = 0;
        if (!rdv(c.trackList + cg::kListHead, again)) again = 1;
        while (again && i < c.visited && again == c.seen[i]) { if (!rdv(again + cg::kNodeNext, again)) { again = 1; break; } ++i; }
        if (again || i != c.visited) { fail("track_list_changed_during_memory_census", false); complete = false; }
    }
    c.complete = complete && !c.mismatch && !c.skipped;
    if (c.complete) { c.ok = true; c.error = nullptr; }
    else if (!c.mismatch && c.skipped && complete) c.error = "children_of_classes_outside_the_call_table_skipped_uncalled";
}

// Lock pre-check (review R3-V3 §5): the accessor constructor takes the track list's READ lock (list slot 42 ->
// [[list+0x30]+0x178]+0xd0 -> acquireShared, all pinned). On the Win32 path acquireShared waits INFINITE on the
// lock's mutex [impl+8], so a read acquire blocks exactly while another thread owns that mutex, and a Win32 mutex is
// recursive, so on THIS thread it succeeds even inside a write in progress (a nested message loop during a
// mutation). NtQueryMutant reads the mutex state WITHOUT acquiring it: owned by this thread -> refused (a mutation
// may be in progress below us); owned by another thread -> refused (would block); [lock] != 0 (the tracking
// implementation, dynamic) -> refused (not proven).
struct MutantBasicInformation { LONG CurrentCount; BOOLEAN OwnedByCaller; BOOLEAN AbandonedState; };
using NtQueryMutantFn = LONG (NTAPI*)(HANDLE, int, void*, ULONG, ULONG*);
static void lockProbe(uintptr_t trackList, LockProbe& lp) {
    namespace fx = calls::facts;
    rc::resetInPlace(lp); lp.ran = true;
    auto refuse = [&](const char* why) { lp.why = why; };
    if (!gateBody("trackList.readLockThunk") || !gateBody("lock.acquireShared") || !gateOk(trackList, "trackList.lockSlot42(internal)", false))
        return refuse("track_list_lock_code_differs");
    if (!rdv(trackList + fx::kLockOwnerInList, lp.owner)) return refuse("track_list_lock_unreadable");
    if (!lp.owner) { lp.ok = true; lp.why = nullptr; return; }   // slot 42 returns false at once: no lock is taken
    uintptr_t holder = 0;
    if (!objectAddressOk(lp.owner) || !rdv(lp.owner + fx::kLockHolderInOwner, holder) || !objectAddressOk(holder)) return refuse("track_list_lock_unreadable");
    lp.lock = holder + fx::kLockInHolder;
    if (!rdv(lp.lock, lp.tracking)) return refuse("track_list_lock_unreadable");
    if (lp.tracking) return refuse("track_list_lock_tracking_implementation_not_proven");
    if (!rdv(lp.lock + fx::kLockImplInLock, lp.impl) || !objectAddressOk(lp.impl) || !rdv(lp.impl + fx::kMutexInImpl, lp.mutex) || !lp.mutex)
        return refuse("track_list_lock_unreadable");
    static const NtQueryMutantFn query = reinterpret_cast<NtQueryMutantFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryMutant"));
    if (!query) return refuse("nt_query_mutant_unavailable");
    MutantBasicInformation mb{}; ULONG got = 0;
    if (query(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(lp.mutex)), 0 /* MutantBasicInformation */, &mb, sizeof(mb), &got) < 0)
        return refuse("track_list_lock_handle_is_not_a_mutex");
    lp.currentCount = mb.CurrentCount; lp.ownedByCaller = mb.OwnedByCaller != 0; lp.abandoned = mb.AbandonedState != 0;
    if (lp.abandoned) return refuse("track_list_lock_mutex_abandoned");
    if (lp.ownedByCaller) return refuse("track_list_lock_held_by_this_thread_nested_message_loop");
    if (mb.CurrentCount <= 0) return refuse("track_list_lock_held_by_another_thread_would_block");
    lp.ok = true; lp.why = nullptr;
}

// The opt-in cross-check: the R3-N4 iterator census, compared node by node and name by name with the memory census.
static void censusCrossCheckBody(Census& c) {
    CrossCheck& x = c.cross;
    x.ran = true;
    auto fail = [&](const char* why, bool mismatch) { if (!x.mismatch) { x.error = why; x.mismatch = mismatch; } };
    const uintptr_t primary = c.root - cg::kRootInPrimary, generic = primary + cg::kRootGenericInPrimary;
    if (!gateOk(c.root, "root.queryInterface", true) || !gateOk(primary, "root.primary.addRef(internal)", false) ||
        !gateOk(generic, "rootGeneric.release", true) || !gateOk(generic, "rootGeneric.iterator", true) ||
        !gateOk(primary, "root.primary.slot72(internal)", false) || !gateOk(primary, "root.primary.slot70(internal,memory getter)", false))
        return fail("call_gate_refused", true);
    uintptr_t list = 0;
    if (!rdv(primary + cg::kTrackListInRootPrimary, list) || list != c.trackList) return fail("track_list_changed_since_memory_census", false);
    if (!gateOk(c.trackList, "trackList.accessorFactory(internal)", false) || !gateOk(c.trackList, "trackList.lockSlot42(internal)", false))
        return fail("call_gate_refused", true);
    lockProbe(c.trackList, x.lock);
    if (!x.lock.ok) return fail(x.lock.why, false);   // refused before ANY call: the read lock would block or recurse
    uintptr_t head = 0;
    if (!rdv(c.trackList + cg::kListHead, head)) return fail("track_list_head_unreadable", true);
    uintptr_t got = 0;
    {
        void* result = nullptr; const uintptr_t qi = state.base + cg::entry("root.queryInterface")->targetRva;
        ++x.calls; ++state.hostCalls;
        const int32_t r = reinterpret_cast<QueryFn>(callAddress(qi))(reinterpret_cast<void*>(c.root), kGenericEventIid, &result);
        got = reinterpret_cast<uintptr_t>(result);
        if (r == 0 && got) ++x.queries;
        if (r != 0 || !got) return fail("root_query_refused", true);
    }
    x.rootGeneric = got;
    if (got != generic) return fail("root_query_answer_is_not_primary_plus_0x20_not_released", true);   // unproven object: not touched
    {
        uintptr_t vt = 0; rdv(got, vt); const auto rv = rc::rttiOfVtable(state.report.image, vt, Reader{});
        if (rv.ok) memcpy(x.rootGenericClass, rv.name, sizeof(x.rootGenericClass));
    }
    struct RootRef { CrossCheck& x; ~RootRef() { if (gatedRelease(x.rootGeneric, "rootGeneric.release", x.calls)) ++x.releases; } } rootRef{x};
    const uintptr_t iterGetter = gatedTarget(generic, "rootGeneric.iterator");
    if (!iterGetter) return fail("call_gate_refused", true);
    ++x.calls; ++state.hostCalls;
    x.iterator = reinterpret_cast<IteratorFn>(callAddress(iterGetter))(reinterpret_cast<void*>(generic));
    if (!x.iterator) return fail("root_track_iterator_unavailable", true);
    ++x.queries;   // the iterator is a new reference of its own (released below)
    if (!objectAddressOk(x.iterator) || !gateOk(x.iterator, "iterator.release", true)) return fail("iterator_class_or_release_unproven_not_released", true);
    struct IterRef { CrossCheck& x; ~IterRef() { if (gatedRelease(x.iterator, "iterator.release", x.calls)) ++x.releases; } } iterRef{x};
    {
        uintptr_t vt = 0; rdv(x.iterator, vt); const auto iv = rc::rttiOfVtable(state.report.image, vt, Reader{});
        if (iv.ok) memcpy(x.iteratorClass, iv.name, sizeof(x.iteratorClass));
    }
    const uintptr_t accessor = x.iterator - cg::kIteratorInAccessor;
    uintptr_t filter = 1, alist = 0, cursor = 1;
    if (!gateOk(accessor, "iterator.primary.next(internal)", false) || !gateOk(accessor, "iterator.primary.destructor(internal)", false) ||
        !gateOk(x.iterator, "iterator.end", false) || !gateOk(x.iterator, "iterator.next", true))
        return fail("call_gate_refused", true);
    if (!rdv(accessor + cg::kAccessorFilter, filter) || !rdv(accessor + cg::kAccessorList, alist) || !rdv(accessor + cg::kAccessorCursor, cursor))
        return fail("iterator_state_unreadable", true);
    if (filter || alist != c.trackList || cursor != head) return fail("iterator_state_differs_from_decoded_constructor", true);
    const uintptr_t next = state.base + cg::entry("iterator.next")->targetRva;
    unsigned row = 0;
    for (;;) {
        if (!rdv(accessor + cg::kAccessorCursor, cursor)) { fail("iterator_cursor_unreadable", true); break; }
        if (!cursor) break;
        if (x.visited >= kMaxCensus || x.visited >= c.visited || cursor != c.seen[x.visited]) { fail("iterator_cross_check_disagrees_with_memory_census", true); break; }
        ++x.visited;
        uintptr_t nodeNext = 0;
        if (!objectAddressOk(cursor) || !rdv(cursor + cg::kNodeNext, nodeNext)) { fail("track_list_node_unreadable", true); break; }
        if (!rdv(accessor + cg::kAccessorFilter, filter) || filter) { fail("iterator_filter_became_non_null", true); break; }
        if (!gateOk(x.iterator, "iterator.next", true)) { fail("call_gate_refused", true); break; }
        ++x.calls; ++state.hostCalls;
        const uintptr_t child = reinterpret_cast<IteratorFn>(callAddress(next))(reinterpret_cast<void*>(x.iterator));   // borrowed (as 15)
        uintptr_t advanced = 0;
        if (child != cursor + cg::kChildGenericInNode || !rdv(accessor + cg::kAccessorCursor, advanced) || advanced != nodeNext) {
            fail("iterator_next_answer_differs_from_decoded_cursor", true); break;
        }
        uintptr_t childVt = 0;
        if (!rdv(child, childVt)) { fail("iterator_returned_unreadable_child", true); break; }
        const auto* cls = cg::childClassByGenericVtable(state.base, childVt);
        if (!cls || row >= kMaxCensus || row >= c.count || c.trackRows[row].node != cursor) { fail("iterator_cross_check_disagrees_with_memory_census", true); break; }
        const char* rtti = cls->rttiClass;
        const auto* qiEntry = cg::childEntry(rtti, ".generic.queryInterface");
        const auto* relEntry = cg::childEntry(rtti, ".generic.release");
        const auto* nameEntry = cg::childEntry(rtti, ".generic.name");
        const auto* name55 = cg::childEntry(rtti, ".primary.name55(internal)");
        const auto* addRef = cg::childEntry(rtti, ".primary.addRef(internal)");   // R4-N5 (D2): the AddRef the QI makes
        if (!qiEntry || !relEntry || !nameEntry || !name55 || !addRef || !gateOk(child, qiEntry->id, true) || !gateOk(child, relEntry->id, true) ||
            !gateOk(child, nameEntry->id, !cg::nameHasOwnRule(rtti)) || !gateOk(cursor, name55->id, false) || !gateOk(cursor, addRef->id, false)) {
            fail("call_gate_refused", true); break;
        }
        void* result = nullptr;
        ++x.calls; ++state.hostCalls;
        const int32_t r = reinterpret_cast<QueryFn>(callAddress(state.base + qiEntry->targetRva))(reinterpret_cast<void*>(child), kGenericEventIid, &result);
        const uintptr_t event = reinterpret_cast<uintptr_t>(result);
        if (r == 0 && event) ++x.queries;
        if (r != 0 || event != child) { fail(r != 0 || !event ? "track_without_generic_event" : "track_query_answer_is_not_the_child_not_released", true); break; }
        // D1: the getter only for a string already stored wide (its in-place widening cannot run); checked again now.
        bool agreed = true;
        NameRead now;
        if (cg::nameHasOwnRule(rtti)) ++x.getterSkippedOwnRule;   // R19-I (F7)
        else if (!readTrackName(cursor, rtti, now)) { fail(now.why, now.identity); agreed = false; }
        else if (now.buffer != c.trackRows[row].buffer || wcscmp(now.text, c.trackRows[row].name)) { fail("iterator_cross_check_disagrees_with_memory_census", true); agreed = false; }
        else if (!now.wide || !now.buffer || !now.length) ++x.getterSkippedNarrow;
        else {
            ++x.calls; ++x.getterCalls; ++state.hostCalls;
            const wchar_t* text = reinterpret_cast<NameFn>(callAddress(state.base + nameEntry->targetRva))(reinterpret_cast<void*>(event));
            const bool same = reinterpret_cast<uintptr_t>(text) == now.buffer;
            if (same) ++x.getterPointerMatches;
            if (!same) { fail("name_getter_disagrees_with_memory_read", true); agreed = false; }
        }
        if (gatedRelease(event, relEntry->id, x.calls)) ++x.releases;
        else { fail("track_release_gate_refused_reference_kept", true); break; }
        if (!agreed) break;
        ++row;
    }
    if (!x.mismatch && !strcmp(x.error, "not_requested")) {
        if (x.visited != c.visited) fail("iterator_cross_check_disagrees_with_memory_census", true);
        else { x.ok = true; x.error = nullptr; }
    }
}

// ── step 7 (calls): transport api getters (probe >= 3) ─────────────────────────────────────────────────────────
struct TransportCalls {
    bool ok = false, mismatch = false, busy = false; const char* error = "not_run"; unsigned calls = 0;
    unsigned long long positionTick = 0;
    p0_transport::Snapshot values; bool playingMemoryAgrees = false, recordingMemoryAgrees = false; bool withinBounds[5] = {};
    // R8-N9: pre-roll / post-roll (api slots 17 / 21). A roll whose descriptor needs a conversion call is NOT called
    // (named in rollWhy); the other getters still run. punchIn / punchOut in `values` now come from slots 36 / 38.
    double rolls[2] = {}; bool rollCalled[2] = {}, rollWithinBounds[2] = {}; const char* rollWhy[2] = {"not_run", "not_run"};
    bool rollServed[2] = {};   // R9-N10: kind 0 served by the memory replica of the tempo converter's fixed-tempo branch (no call)
    uint32_t rollKind[2] = {}; const char* rollPath[2] = {};
};
// R8-N9: the seven time getters, in kTimeGetters order (generated: results/r8-native/tools/derive_call_targets_r8.py)
static_assert(sizeof(calls::kTimeGetters) / sizeof(calls::kTimeGetters[0]) == 7, "time getters: 8, 13, 14, 17, 21, 36, 38");
static_assert(calls::kTimeGetters[3].slot == 17 && calls::kTimeGetters[4].slot == 21 && calls::kTimeGetters[5].slot == 36 && calls::kTimeGetters[6].slot == 38,
              "time getters: pre-roll 17, post-roll 21, punch in 36, punch out 38");
// R9-N10 (R8-V8 N1): the object each strict getter reads (api + K) IS its time model's stored time object (model + 0x80):
// position 8, left 13, right 14, punch in 36, punch out 38. So the strict object-level rule re-reads the model's own
// descriptor; it can differ from the model check only when the host writes between the two reads (tested by a hook).
static_assert(calls::kTimeGetters[0].apiOffset + t16::transportApi.value16 == t16::positionModel.value16 + t16::timeValue.value16, "slot 8 reads the position model");
static_assert(calls::kTimeGetters[1].apiOffset + t16::transportApi.value16 == t16::leftModel.value16 + t16::timeValue.value16, "slot 13 reads the left locator model");
static_assert(calls::kTimeGetters[2].apiOffset + t16::transportApi.value16 == t16::rightModel.value16 + t16::timeValue.value16, "slot 14 reads the right locator model");
static_assert(calls::kTimeGetters[5].apiOffset + t16::transportApi.value16 == t16::punchInModel.value16 + t16::timeValue.value16, "slot 36 reads the punch-in model");
static_assert(calls::kTimeGetters[6].apiOffset + t16::transportApi.value16 == t16::punchOutModel.value16 + t16::timeValue.value16, "slot 38 reads the punch-out model");
static size_t modelOfTimeGetter(size_t i) { return i < 3 ? i : i - 2; }   // 0,1,2 -> 0,1,2; 5,6 -> 3,4
constexpr size_t kTimeGetterCount = 7;
static bool isRollGetter(size_t i) { return i == 3 || i == 4; }
using FlagFn = bool (*)(void*);
using TimeFn = double (*)(void*);
static void transportCallsBody(TransportCalls& x, const TransportMemory& t) {
    auto fail = [&](const char* why, bool mismatch) { x.error = why; x.mismatch = mismatch; };
    const char* flags[] = {"transport.api.slot5", "transport.api.slot7", "transport.api.slot16"};
    // R8-N9: + slots 36 / 38 (the real punch getters, same gate: class + vtable + live slot + pin + body digest)
    const char* times[kTimeGetterCount] = {"transport.api.slot8", "transport.api.slot13", "transport.api.slot14", "transport.api.slot17", "transport.api.slot21",
                                           "transport.api.slot36", "transport.api.slot38"};
    for (const char* id : flags) if (!gateOk(t.api, id, true)) return fail("call_gate_refused", true);
    for (const char* id : times) if (!gateOk(t.api, id, true)) return fail("call_gate_refused", true);
    // R4-N5 (E1): each time getter is `add rcx,K; lea rdx,[request descriptor]; jmp helper` (bodies pinned above) and
    // the helper (pinned) returns the stored value [api+K+0x10] WITHOUT any further call exactly when the stored
    // descriptor at api+K+0x18 equals the request descriptor (kind dword, then scale double, ordered compare). That
    // precondition is checked for ALL five from memory before ANY of them is called; the request descriptor must
    // still be kind 1 (seconds) / scale 1.0. Otherwise refused, naming the prerequisite. Post-check: each returned
    // value equals the stored value read before the call.
    if (!gateBody("time.helperEntry") || !gateBody("time.helper")) return fail("time_getter_helper_code_differs", true);
    // The review's form of E1: all five time models' memory seconds check (models[i].ok: class, kind 1, scale 1.0).
    for (size_t i = 0; i < 5; ++i)
        if (!t.models[i].ok) {
            static char why[96];
            snprintf(why, sizeof(why), "time_model_seconds_check_failed_before_any_time_getter:model%u", static_cast<unsigned>(i));
            return fail(why, false);
        }
    // And the stricter form: the objects the getters really read (api + K). R8-N9: for position / locators / punch
    // (slots 8, 13, 14, 36, 38) the R4 rule is kept: stored descriptor == the seconds request, else refused before
    // any getter. For the pre/post-roll (slots 17, 21) the getter's call-free arithmetic path is modelled: a stored
    // kind that is neither 0 nor 0x11 (and <= 16) with a finite positive scale returns stored * scale / requestScale
    // without a call (rollDescriptorWhy, helperSeconds); otherwise that ONE getter is not called (named) and the
    // others still run. The pre/post-roll must also pass the level-0 identity (TPrerollValue + stored time object),
    // and the object the getter reads must be that model's stored time object.
    double expected[kTimeGetterCount] = {}; bool callIt[kTimeGetterCount] = {};
    for (size_t i = 0; i < kTimeGetterCount; ++i) {
        const auto& tg = calls::kTimeGetters[i];
        char want[32]; snprintf(want, sizeof(want), "transport.api.slot%u", tg.slot);
        if (strcmp(want, times[i])) return fail("time_getter_table_order_differs", true);
        uint32_t reqKind = 0, kind = 0; double reqScale = 0, scale = 0, stored = 0;
        const uintptr_t req = state.base + tg.requestDescriptorRva, obj = t.api + tg.apiOffset;
        if (!rdv(req, reqKind) || !rdv(req + 8, reqScale)) return fail("time_getter_request_descriptor_unreadable", true);
        if (reqKind != 1 || !(reqScale == 1.0)) return fail("time_getter_request_descriptor_is_not_seconds", true);
        if (!rdv(obj + calls::facts::kTimeDescriptorInObject, kind) || !rdv(obj + calls::facts::kTimeDescriptorInObject + 8, scale) ||
            !rdv(obj + calls::facts::kTimeValueInObject, stored))
            return fail("time_model_seconds_check_unreadable", true);
        if (isRollGetter(i)) {
            const size_t r = i - 3;
            if (r >= 2) return fail("time_getter_table_differs", true);   // isRollGetter: i is 3 or 4
            const RollValue& m = t.rolls[r];
            x.rollKind[r] = kind;
            if (m.address + t16::timeValue.value16 != obj) return fail("roll_getter_object_differs_from_roll_model", true);
            if (!m.ok) { x.rollWhy[r] = m.why ? m.why : "roll_model_not_ok"; continue; }
            if (m.kind == 0) {   // R9-N10: served from memory (the host's fixed-tempo branch reproduced), no call
                if (kind != 0) { x.rollWhy[r] = "roll_descriptor_changed_since_memory_read"; continue; }
                x.rolls[r] = m.seconds; x.rollServed[r] = true; x.rollPath[r] = m.path; x.rollWhy[r] = nullptr;
                continue;
            }
            if (const char* w = rollDescriptorWhy(kind, scale)) { x.rollWhy[r] = w; continue; }
            expected[i] = helperSeconds(stored, kind, scale, reqKind, reqScale);
            x.rollPath[r] = (kind == reqKind && scale == reqScale) ? "equal_descriptor_fast_path" : "arithmetic_no_call";
            x.rollWhy[r] = nullptr; callIt[i] = true;
            continue;
        }
        expected[i] = stored;
        // R9-N10 (R8-V8 N1): the runtime form of the static_asserts above (the object read IS the model's stored time object)
        const size_t mi = modelOfTimeGetter(i);
        if (mi >= 5 || obj != t.models[mi].address + t16::timeValue.value16) return fail("time_getter_object_differs_from_time_model", true);
        if (kind != reqKind || !(scale == reqScale)) {
            static char why[96];
            snprintf(why, sizeof(why), "time_model_seconds_check_failed_before_any_time_getter:slot%u", tg.slot);
            return fail(why, false);   // a different time format in the host is not an identity mismatch: refused, nothing called
        }
        callIt[i] = true;
    }
    bool flagValues[3] = {}; double timeValues[kTimeGetterCount] = {};
    for (size_t i = 0; i < 3; ++i) {
        const uintptr_t target = gatedTarget(t.api, flags[i]);
        if (!target) return fail("call_gate_refused", true);
        ++x.calls; ++state.hostCalls;
        flagValues[i] = reinterpret_cast<FlagFn>(callAddress(target))(reinterpret_cast<void*>(t.api));
    }
    for (size_t i = 0; i < kTimeGetterCount; ++i) {
        if (!callIt[i]) continue;   // R8-N9: only a pre/post-roll can be skipped here (named in rollWhy)
        const uintptr_t target = gatedTarget(t.api, times[i]);
        if (!target) return fail("call_gate_refused", true);
        ++x.calls; ++state.hostCalls;
        timeValues[i] = reinterpret_cast<TimeFn>(callAddress(target))(reinterpret_cast<void*>(t.api));
        if (i == 0 && flagValues[0] && !flagValues[1]) x.positionTick = nowMs();
        if (!(timeValues[i] == expected[i])) {
            const uintptr_t obj = t.api + calls::kTimeGetters[i].apiOffset;
            double now = 0, scale = 0; uint32_t kind = 0;
            if (!rdv(obj + calls::facts::kTimeValueInObject, now) || !rdv(obj + calls::facts::kTimeDescriptorInObject, kind) ||
                !rdv(obj + calls::facts::kTimeDescriptorInObject + 8, scale) ||
                // R9-N10 (Neon B7.3): the re-read descriptor must still be one the rule accepts (a roll: a call-free kind;
                // the strict getters: seconds) before the value is compared, so 0 * <pointer bits> can never "agree"
                (isRollGetter(i) ? rollDescriptorWhy(kind, scale) != nullptr : (kind != 1u || !(scale == 1.0))) ||
                !(timeValues[i] == (isRollGetter(i) ? helperSeconds(now, kind, scale, 1u, 1.0) : now)))
                return fail("time_getter_result_differs_from_stored_value", false);   // may move during playback: not a latch
        }
        if (isRollGetter(i)) { const size_t r = i - 3; if (r < 2) x.rollCalled[r] = true; }
    }
    auto& v = x.values;
    v.playing = flagValues[0]; v.recording = flagValues[1]; v.cycle = flagValues[2];
    // R8-N9: punch in / out from slots 36 / 38 (R7: slots 17 / 21, which are the pre/post-roll)
    v.position = timeValues[0]; v.left = timeValues[1]; v.right = timeValues[2]; v.punchIn = timeValues[5]; v.punchOut = timeValues[6];
    if (!x.rollServed[0]) x.rolls[0] = timeValues[3];
    if (!x.rollServed[1]) x.rolls[1] = timeValues[4];   // R9-N10: a served roll keeps its memory value
    v.punchLinked = t.punchLinked.read && t.punchLinked.value;   // parameter slot 28 getter is a pinned pure bit getter: memory
    if (t.metronome.read) v.metronomeEnabled = t.metronome.value;
    const double modelValues[5] = {v.position, v.left, v.right, v.punchIn, v.punchOut};   // models[]: position, left, right, punch in, punch out
    for (size_t i = 0; i < 5; ++i) x.withinBounds[i] = t.models[i].ok && modelValues[i] >= t.models[i].first && modelValues[i] <= t.models[i].last;
    for (size_t r = 0; r < 2; ++r)
        x.rollWithinBounds[r] = x.rollCalled[r] && x.rolls[r] >= helperSeconds(t.rolls[r].first, t.rolls[r].kind, t.rolls[r].scale, 1u, 1.0) &&
                                x.rolls[r] <= helperSeconds(t.rolls[r].last, t.rolls[r].kind, t.rolls[r].scale, 1u, 1.0);
    x.playingMemoryAgrees = t.playing.read && t.playing.value == v.playing;
    x.recordingMemoryAgrees = t.recording.read && t.recording.value == v.recording;
    if (!std::isfinite(v.position) || !std::isfinite(v.left) || !std::isfinite(v.right) || !std::isfinite(v.punchIn) || !std::isfinite(v.punchOut) ||
        ((x.rollCalled[0] || x.rollServed[0]) && !std::isfinite(x.rolls[0])) || ((x.rollCalled[1] || x.rollServed[1]) && !std::isfinite(x.rolls[1])))
        return fail("transport_getter_returned_non_finite", true);
    if (!x.playingMemoryAgrees) return fail("playing_call_disagrees_with_memory_byte", true);
    if (!x.recordingMemoryAgrees) return fail("recording_call_disagrees_with_memory_bit", true);
    x.ok = true; x.error = nullptr;
}

// ── self-check at start ────────────────────────────────────────────────────────────────────────────────────────
static void startup(void* hostContext, const host_profile::HostProfileResolution& host) {
    rc::resetInPlace(state);
    state.started = true;
    state.initThread = GetCurrentThreadId();
    state.exactIdentity = host.id() == host_profile::HostProfileId::Cubase16_0_5_174;   // layer (a)
    if (!state.exactIdentity) return;
    state.base = processImageBase();
    LARGE_INTEGER a{}, b{}, freq{}; QueryPerformanceCounter(&a);
    auto body = [&] { NativeRegionCacheScope regions; rc::runSelfCheck(state.base, Reader{}, state.report); };
    if (!H16_GUARD(body, "host16_read_chain_self_check")) { state.report.passed = false; state.report.firstFailure = "read_chain_guarded_read_fault"; }
    QueryPerformanceCounter(&b); QueryPerformanceFrequency(&freq);
    state.selfCheckMicros = freq.QuadPart ? static_cast<unsigned long long>((b.QuadPart - a.QuadPart) * 1000000 / freq.QuadPart) : 0;
    // R4-N5 (C1): the initialize argument is recorded and classified by memory reads only (no call, no reference).
    // The live 16 host passes the StandardPluginContext InterfaceContainer; the chain then uses the static plugin
    // context it holds -- never the container. Re-validated (staticContextProblem) before every use.
    state.hostContext = hostContext;
    if (state.report.passed) {
        auto ctx = [&] { NativeRegionCacheScope regions; classifyContext(hostContext); };
        if (!H16_GUARD(ctx, "host16_read_chain_context_identity")) { state.pluginContext = 0; state.contextKind = "unreadable"; state.contextRefusal = "read_chain_guarded_read_fault"; }
    } else {
        state.contextKind = "not_examined_self_check_failed"; state.contextRefusal = "read_chain_self_check_failed";
    }
    bridgeLog16(state.report.passed ? "read_chain.self_check_passed" : "read_chain.self_check_failed");
}
namespace wr { namespace tcmd { static void stopTimer(); } }   // timecmd
namespace wr { namespace pr { static void detachPhrase229(); } }
static void shutdown() { wr::tcmd::stopTimer(); state.shuttingDown = true; wr::pr::detachPhrase229(); state.started = false; state.hostContext = nullptr; state.pluginContext = 0; if (host16_media::stopJob) host16_media::stopJob(); dropToZero("shutdown"); }
// identity_service tick (every 50 ms, serving thread): idle drop, and -- only while a level is raised -- the
// registry signature that F4 compares across ticks (memory reads only).
// R18-F: the main lane's request id (set by identity_service::serveMain before its dispatch; the phrase page binds to it,
// as on 15) and the phrase Stop of the W5 rung (host16/host16_project.inc phraseTick), run on every serving tick.
static unsigned long long serveRequestId = 0;
// Live O6 dispatch witness. No read of private factory objects. Set only by the
// service with the active timer ID, reset as soon as that tick leaves the stack.
struct WindowDispatch {
    unsigned long long generation=0, request=0;
    DWORD tick=0, dispatch=0;
    bool fromTimer=false, live=false;
};
static unsigned long long windowGeneration=0;
static WindowDispatch windowDispatch;
static void windowLifetime() {
    windowDispatch={};
    ++windowGeneration;
    if (!windowGeneration) ++windowGeneration;
}
struct WindowTickScope {
    explicit WindowTickScope(bool timerOK) {
        windowDispatch={};
        windowDispatch.generation=windowGeneration;
        windowDispatch.tick=GetCurrentThreadId();
        windowDispatch.fromTimer=timerOK;
    }
    ~WindowTickScope() { windowDispatch={}; }
};
struct WindowRequestScope {
    explicit WindowRequestScope(unsigned long long id) {
        windowDispatch.live=windowDispatch.fromTimer && windowDispatch.tick==GetCurrentThreadId() &&
                             windowDispatch.generation==windowGeneration && id!=0 && !windowDispatch.live;
        windowDispatch.request=id;
        windowDispatch.dispatch=GetCurrentThreadId();
    }
    ~WindowRequestScope() { windowDispatch.live=false; windowDispatch.request=0; windowDispatch.dispatch=0; }
};

namespace wr { namespace pr { static void phraseTick(unsigned long long unpublished=0); } }
static void tick(unsigned long long unpublished=0,bool periodic=true) {
    if (!state.started || !state.exactIdentity || !state.report.passed) return;
    nextRequest(); idleCheck();
    if(periodic)wr::pr::phraseTick(unpublished);   // R18-F: no-op unless a phrase page is pending
    if (state.probeLevel == rc::kProbeMemoryOnly) { state.sigTicks = 0; return; }
    state.sigPrevious = state.sigLast; state.sigLast = readSignature(); ++state.sigTicks;
    observeScope(state.sigLast.ok ? state.sigLast.manager : 0, state.sigLast.ok ? state.sigLast.active : 0);
}
// F3: a C++ exception escaped a request handler (host_minimal_service.inc serveMain/serveUi catch(...)).
static void onHandlerException() {
    ++state.cppExceptions; state.cppException = true; state.processLatched = true; state.hostFault = true;
    latch("cpp_exception", "cpp_exception_in_request_handler");
}

// ── availability (layers a-c) ──────────────────────────────────────────────────────────────────────────────────
static bool writeOwns(const char* op, size_t n);   // R16-W1: host16/host16_write.inc
static bool owns(const char* op) {
    const size_t n = host_profile::operationNameLength(op);
    return rc::operationRow(op, n) || rc::isServiceOperation(op, n) || host16::mixer_ops::unavailable(op, n) || writeOwns(op, n);   // R14-D, R16-W1
}
static rc::OpDecision decision(const rc::OpRow& row) {
    return rc::decide(row, state.exactIdentity, state.report.passed, state.probeLevel, state.latched);
}
static void emitSelfCheck(FILE* f) {
    const auto& r = state.report;
    fprintf(f, "{\"ran\":%s,\"passed\":%s,\"pe_identity\":%s,\"header_self_check\":%s,\"header_failure\":", jb(r.ran), jb(r.passed), jb(r.peIdentity), jb(r.headerSelfCheck));
    js(f, r.headerFailure); fputs(",\"first_failure\":", f); js(f, r.firstFailure);
    fprintf(f, ",\"micros\":%llu,\"excluded_write_gate_entries\":%u,\"groups\":[", state.selfCheckMicros, r.excludedWriteGatePins);
    for (unsigned i = 0; i < r.groupCount && i < rc::kMaxGroups; ++i) {
        const auto& g = r.groups[i];
        if (i) fputc(',', f);
        fputs("{\"group\":", f); js(f, g.group); fputs(",\"kind\":", f); js(f, g.kind);
        fprintf(f, ",\"checked\":%u,\"passed\":%u,\"first_failure\":", g.checked, g.passed); js(f, g.firstFailure);
        fputs(",\"why\":", f); js(f, g.why); fputs("}", f);
    }
    fputs("]}", f);
}
static void emitDecision(FILE* f, const rc::OpRow& row, const rc::OpDecision& d) {
    fputs("{\"operation\":", f); js(f, row.operation);
    fprintf(f, ",\"enabled\":%s,\"mode\":", jb(d.enabled)); js(f, d.mode);
    fputs(",\"reason\":", f); js(f, d.reason);
    fprintf(f, ",\"probe_level_required\":%u,\"step\":", d.probeLevelRequired); js(f, row.step);
    fputs(",\"below_bar\":[", f);
    for (unsigned i = 0; i < d.missingCount && i < rc::kMaxMissing; ++i) {
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, d.missing[i]); fputs(",\"confidence\":", f); js(f, rc::confidenceName(d.missingConfidence[i])); fputs("}", f);
    }
    fputs("]}", f);
}
static void refuse(FILE* f, const char* op, const host_profile::HostProfileResolution& host, const rc::OpRow* row, const rc::OpDecision* d, const char* reason) {
    char name[257] = {}; const size_t n = host_profile::operationNameLength(op);
    if (n < sizeof(name)) memcpy(name, op, n);
    fputs("\"ok\":false,\"error\":\"not_available_on_build\",\"operation\":", f); js(f, name);
    fputs(",\"host_version\":", f); js(f, host.versionText);
    fputs(",\"host_profile\":", f); js(f, host.profileName);
    fputs(",\"host_known\":true,\"reason\":", f); js(f, reason);
    fprintf(f, ",\"probe_level\":%u,\"probe_latched\":%s", state.probeLevel, jb(state.latchedForGood()));
    if (row && d) { fputs(",\"decision\":", f); emitDecision(f, *row, *d); }
    fputs(",\"self_check_passed\":", f); fputs(jb(state.report.passed), f);
    fputs(",\"executed\":false,\"write_attempted\":false,\"mutation_submitted\":false,\"host_verified_on_build\":false,\"refusal_stage\":\"read_chain_availability_before_dispatch\"}", f);
}

// ── operations ─────────────────────────────────────────────────────────────────────────────────────────────────
static void emitRegistry(FILE* f, const Registry& g) {
    fprintf(f, "{\"ok\":%s,\"error\":", jb(g.ok)); js(f, g.error);
    fputs(",\"manager_slot\":{\"rva\":", f); jhex(f, a16::managerSlot.rva16); fputs(",\"address_class\":", f); js(f, regionClass(state.base + a16::managerSlot.rva16));
    fputs("},\"objects\":[", f); emitObject(f, g.managerCheck); fputc(',', f); emitObject(f, g.serviceCheck); fputc(',', f); emitObject(f, g.listCheck); fputc(']', f);
    fprintf(f, ",\"open_project_count\":%d,\"active_project_object\":", g.count); jaddr(f, g.activeObject);
    fputs(",\"active_project_root\":", f); jaddr(f, g.activeRoot);
    fputs(",\"open_projects\":[", f);
    for (int i = 0; g.ok && i < g.count && i < kMaxOpenProjects; ++i) {
        if (i) fputc(',', f);
        fputs("{\"project_object_token\":", f); jaddr(f, g.projects[i].object); fputs(",\"project_root_token\":", f); jaddr(f, g.projects[i].root);
        fprintf(f, ",\"active\":%s,\"root\":", jb(g.projects[i].active)); emitObject(f, g.projects[i].rootCheck); fputs("}", f);
    }
    fputs("],\"low_confidence_observations\":{\"read\":", f); fputs(jb(g.lowRead), f);
    fprintf(f, ",\"busy_byte_at_0x%llx\":%u,\"blocked_byte_at_0x%llx\":%u,\"other_controller_at_0x%llx\":", static_cast<unsigned long long>(a16::busyFlag.value16), g.busy,
            static_cast<unsigned long long>(a16::blockedFlag.value16), g.blocked, static_cast<unsigned long long>(a16::otherController.value16));
    jaddr(f, g.otherController); fputs(",\"gated_on\":false}}", f);
}
static void emitBit(FILE* f, const char* name, const BitValue& b) {
    fputc('"', f); fputs(name, f); fprintf(f, "\":{\"read\":%s,\"value\":%s,\"raw\":%u,\"address\":", jb(b.read), b.read ? jb(b.value) : "null", b.raw);
    jaddr(f, b.address); fputs(",\"address_class\":", f); js(f, regionClass(b.address)); fputs(",\"confidence\":", f); js(f, b.confidence);
    fputs(",\"source\":", f); js(f, b.source); fputs("}", f);
}
static void emitTransportMemory(FILE* f, const TransportMemory& t) {
    fprintf(f, "{\"ok\":%s,\"error\":", jb(t.ok)); js(f, t.error);
    fputs(",\"transport_slot\":{\"rva\":", f); jhex(f, t16::transportSlot.rva16); fputs(",\"address_class\":", f); js(f, regionClass(state.base + t16::transportSlot.rva16));
    fputs("},\"objects\":[", f);
    const ObjectCheck* objects[] = {&t.mainCheck, &t.apiCheck, &t.recordCheck, &t.cycleCheck, &t.punchLinkCheck, &t.metronomeCheck};
    bool comma = false;
    for (const auto* o : objects) { if (!o->role) continue; if (comma) fputc(',', f); comma = true; emitObject(f, *o); }
    fputs("],\"memory_values\":{", f);
    emitBit(f, "playing", t.playing); fputc(',', f); emitBit(f, "recording", t.recording); fputc(',', f);
    emitBit(f, "cycle_parameter", t.cycleParameter); fputc(',', f); emitBit(f, "punch_linked_to_cycle", t.punchLinked); fputc(',', f);
    emitBit(f, "metronome_enabled", t.metronome);
    fprintf(f, ",\"cycle_reader_guards\":{\"read\":%s,\"qword_at_api+0x%x\":\"0x%llx\",\"byte_at_api+0x%x\":%u,\"note\":\"slot 16 returns false early when the qword is non-zero and bit0 of the byte is set; the remainder of the reader is not pinned\"}",
            jb(t.cycleGuardsRead), state.report.layout.cycleGuardQwordInApi, t.cycleGuardQword, state.report.layout.cycleGuardByteInApi, t.cycleGuardByte);
    fputs("},\"time_models\":[", f);
    for (size_t i = 0; i < 5; ++i) {
        const auto& m = t.models[i];
        if (!m.name) continue;
        if (i) fputc(',', f);
        fputs("{\"name\":", f); js(f, m.name); fprintf(f, ",\"offset\":\"0x%x\",\"address\":", m.offset); jaddr(f, m.address);
        fprintf(f, ",\"ok\":%s,\"why\":", jb(m.ok)); js(f, m.why);
        // R9-N10 (R8-V8 N4): kinds 0 / 0x11 keep an object pointer where other kinds keep the scale: the roll rule (never
        // printed as a number; bounds and stored value are not in seconds then either)
        if (m.kind == 0 || m.kind == 0x11)
            fprintf(f, ",\"descriptor_kind\":%u,\"descriptor_scale\":null,\"bounds_seconds\":null,\"stored_value_at_model+0x90\":null", m.kind);
        else {   // R9-N10 (Neon B4): non-finite bit patterns print null, never nan / inf (the reply stays JSON)
            auto jn = [&](double v) { if (std::isfinite(v)) fprintf(f, "%.17g", v); else fputs("null", f); };
            fprintf(f, ",\"descriptor_kind\":%u,\"descriptor_scale\":", m.kind); jn(m.scale);
            fputs(",\"bounds_seconds\":", f);
            if (std::isfinite(m.first) && std::isfinite(m.last)) fprintf(f, "[%.17g,%.17g]", m.first, m.last); else fputs("null", f);
            fputs(",\"stored_value_at_model+0x90\":", f); jn(m.stored);
        }
        fputs(",\"stored_value_unit\":\"descriptor at +0x98 (kind 1 / scale 1.0 required); expected to equal the slot getter's seconds, UNCONFIRMED\",\"confidence\":", f);
        js(f, m.confidence); fputs("}", f);
    }
    // R8-N9: the pre-roll / post-roll models under their names (R7 emitted "punch_reader_offsets" and called the slot
    // 17 / 21 readers punch getters; they read these models). Report only: no latch, no failure of the transport read.
    fputs("],\"roll_models\":[", f);
    for (size_t i = 0; i < 2; ++i) {
        const auto& m = t.rolls[i];
        if (!m.name) continue;
        if (i) fputc(',', f);
        fputs("{\"name\":", f); js(f, m.name); fprintf(f, ",\"offset\":\"0x%x\",\"address\":", m.offset); jaddr(f, m.address);
        fprintf(f, ",\"class\":\"TPrerollValue\",\"identity\":%s,\"ok\":%s,\"why\":", jb(m.identity), jb(m.ok)); js(f, m.why);
        if (m.descriptorRead) fprintf(f, ",\"descriptor_kind\":%u", m.kind); else fputs(",\"descriptor_kind\":null", f);
        // kinds 0 / 0x11 keep an object pointer where other kinds keep the scale: never printed as a number
        auto jd = [&](const char* key, double v) { fprintf(f, ",\"%s\":", key); if (std::isfinite(v)) fprintf(f, "%.17g", v); else fputs("null", f); };
        if (m.descriptorRead && m.scaleIsNumber) {
            jd("descriptor_scale", m.scale);
            if (std::isfinite(m.first) && std::isfinite(m.last)) fprintf(f, ",\"bounds_model_units\":[%.17g,%.17g]", m.first, m.last); else fputs(",\"bounds_model_units\":null", f);
            jd("stored_value_at_model+0x90", m.stored);
        } else fputs(",\"descriptor_scale\":null,\"bounds_model_units\":null,\"stored_value_at_model+0x90\":null", f);
        if (m.ok && m.kind == 0) fprintf(f, ",\"seconds\":%.17g,\"upper_bound_seconds\":null,\"helper_path\":\"%s\"", m.seconds, m.path);   // R9-N10
        else if (m.ok) fprintf(f, ",\"seconds\":%.17g,\"upper_bound_seconds\":%.17g,\"helper_path\":\"%s\"", m.seconds, helperSeconds(m.last, m.kind, m.scale, 1u, 1.0),
                          (m.kind == 1 && m.scale == 1.0) ? "equal_descriptor_fast_path" : "arithmetic_no_call");
        else fputs(",\"seconds\":null", f);
        // R17-F1: kind 0 = the value is the converter's INPUT (MTempoTrackEvent slot 6: project ticks, 480 per quarter). The
        // tick count lets a reader compare with the Transport Panel's bars.beats.16ths.ticks fields (R17-L14: 120 = one 16th,
        // 2 = two ticks). The project file archives the roll in SECONDS (PreRollTime/Time + Domain Type 1, Period 1.0).
        if (m.descriptorRead && m.kind == 0) { jd("stored_ticks_480ppq", m.stored); fputs(",\"stored_unit\":\"project_ticks_480ppq(tempo_converter_slot6_input)\"", f); }   // R17-F1
        if (m.descriptorRead && m.kind == 0) {   // R9-N10: the converter by class and facts only (never its address)
            fprintf(f, ",\"converter\":{\"read\":%s,\"class\":%s,\"this_offset\":%s,\"active_project_tempo_track\":%s,\"fixed_tempo_flag_read\":%s,\"fixed_tempo\":%s,\"tempo_bpm\":",
                    jb(m.converterRead), m.converterIsTempo ? "\"MTempoTrackEvent\"" : "null", m.converterIsTempo ? "424" : "null", jb(m.converterIsActiveProjects), jb(m.modeRead),
                    m.modeRead ? jb(m.fixedTempo) : "null");
            if (m.modeRead && std::isfinite(m.tempo)) fprintf(f, "%.9g", static_cast<double>(m.tempo)); else fputs("null", f);
            fputs(",\"slow_branch\":\"tempo-map iterator under a lock mode, indirect calls, a host-memory write: never called or reproduced\"}", f);
        }
        // R9-N10 (Neon B7.2): R8-L7 saw kind 0 at the empty Hub too, so it is not only an archive load that replaces it
        fputs(",\"static_model\":\"constructed as seconds (kind 1, scale 1.0), bounds [0, 30]; live (R8-L7) the descriptor is kind 0 (time converters) at the Hub and in projects\",\"confidence\":\"medium\"}", f);
    }
    fprintf(f, "],\"time_getter_offsets\":{\"pre_roll_api+\":\"0x%x\",\"post_roll_api+\":\"0x%x\",\"punch_in_api+\":\"0x%x\",\"punch_out_api+\":\"0x%x\","
               "\"note\":\"api slots 17/21 read the pre/post-roll models (+0x80); the punch getters are api slots 36/38 and read punchIn/OutModel+0x80; not used at probe 0\"}}",
            state.report.layout.preRollTimeInApi, state.report.layout.postRollTimeInApi, calls::kTimeGetters[5].apiOffset, calls::kTimeGetters[6].apiOffset);
}
static void emitProbeState(FILE* f) {
    const auto now = nowMs();
    fprintf(f, "\"probe\":{\"level\":%u,\"level_name\":", state.probeLevel); js(f, rc::probeLevelName(state.probeLevel));
    fprintf(f, ",\"latched\":%s,\"latched_for_process\":%s,\"stopped_at\":", jb(state.latchedForGood()), jb(state.processLatched)); js(f, state.stoppedAt);
    fputs(",\"stop_reason\":", f); js(f, state.stopReason);
    fprintf(f, ",\"steps_passed\":{\"1_4_identity_selfcheck_roles_registry\":%s,\"5_broker\":%s,\"6_track_census\":%s,\"7_transport_calls\":%s},\"host_fault\":%s",
            jb(state.stepRolesAndRegistry), jb(state.stepBroker), jb(state.stepCensus), jb(state.stepTransport), jb(state.hostFault));
    fprintf(f, ",\"cpp_exception\":%s,\"cpp_exceptions\":%llu,\"report_only_pass\":{\"ran\":%s,\"count\":%llu,\"level_targets_match\":[%s,%s,%s]}",
            jb(state.cppException), state.cppExceptions, jb(state.reportRan), state.reportCount, jb(state.reportOk[1]), jb(state.reportOk[2]), jb(state.reportOk[3]));
    fprintf(f, ",\"idle_drop_after_ms\":%llu,\"idle_ms\":%llu,\"drops\":%llu,\"last_drop\":", kIdleMs, state.probeLevel ? now - state.lastUseMs : 0ull, state.drops); js(f, state.lastDrop);
    fprintf(f, ",\"busy_deferrals\":%llu,\"last_busy\":", state.busyDeferrals); js(f, state.lastBusy);
    // R5-N6 (N6/R2): approvals expire; what counts as activity
    bool anyApproval = false; for (bool r : state.reportOk) anyApproval = anyApproval || r;
    fprintf(f, ",\"approvals_expire_after_ms\":%llu,\"approval_age_ms\":", kApprovalMs);
    if (anyApproval) fprintf(f, "%llu", now - state.reportOkMs); else fputs("null", f);
    fputs(",\"steps_1_4_proof_age_ms\":", f);
    if (state.stepRolesAndRegistry) fprintf(f, "%llu", now - state.stepRolesMs); else fputs("null", f);
    fprintf(f, ",\"approval_expiries\":%llu,\"last_expiry\":", state.approvalExpiries); js(f, state.lastExpiry);
    fputs(",\"activity\":\"every served read-chain request (diagnostic, call_targets, inspect_object_graph, set at or below the level, host operations); not status\"", f);
    fprintf(f, ",\"raised_level_lifetime_cap_ms\":%llu,\"raised_level_age_ms\":", kRaiseLifetimeMs);   // R6-N7
    if (state.probeLevel) fprintf(f, "%llu", now - state.raisedAtMs); else fputs("null", f);
    fprintf(f, ",\"raise_refusals\":%llu}", state.raiseRefusals);
}

static void opDiagnostic(FILE* f) {
    static Registry g; static TransportMemory t;   // static: large, and the host thread's stack is not ours
    const bool registry = state.report.passed && guardedRegistry(g);
    const bool transport = state.report.passed && guardedTransportMemory(t, registry ? g.activeRoot : 0);   // R9-N10
    if (state.report.passed) {
        if (g.identityMismatch) latch("3_rtti_roles", g.error);
        else if (t.identityMismatch) latch("3_rtti_roles", t.error);
        // Steps 1-4 passed: identity, self-check, roles of every published object, registry walk. A transport
        // that is not published yet (Hub, no project) is not a mismatch but leaves step 3 incomplete.
        if (registry && transport) { state.stepRolesAndRegistry = true; state.stepRolesMs = nowMs(); }
    }
    noteActivity();   // R5-N6 (R2)
    const auto e = threadEvidence();
    fputs("\"ok\":true,\"read_only\":true,\"host_calls_this_request\":0,\"host_verified_on_build\":false,", f);
    fprintf(f, "\"identity\":{\"exact_c16_0_5_174\":%s},", jb(state.exactIdentity));
    fprintf(f, "\"thread_evidence\":{\"serving_thread\":%lu,\"initialize_thread\":%lu,\"is_initialize_thread\":%s,\"visible_windows_of_thread\":%u,\"disabled_visible_windows\":%u,\"host_call_refusal\":",
            e.thread, state.initThread, jb(e.isInitThread), e.visible, e.disabledVisible);
    js(f, hostCallRefusal()); fputs(",\"host_busy_now\":", f); js(f, state.report.passed ? hostBusyReason() : nullptr); fputs("},", f);
    emitProbeState(f); fputc(',', f);
    issueNonce(f); fputc(',', f);
    fprintf(f, "\"confidence_bar\":\"%s\",\"call_bar\":\"high_and_callable_with_class_vtable_slot_pin_body_digest\",\"self_check\":", rc::confidenceName(rc::kConfidenceBar)); emitSelfCheck(f);
    fputs(",\"image\":{\"base\":", f); jaddr(f, state.base); fprintf(f, ",\"size\":\"0x%x\",\"timestamp\":\"0x%x\",\"sections\":%u}", state.report.image.size, state.report.image.timestamp, state.report.image.count);
    fputs(",\"host_context\":{\"captured\":", f); fputs(jb(state.hostContext != nullptr), f); fputs(",\"is_static_plugin_context\":", f); fputs(jb(state.hostContextIsStatic), f);
    fputs(",\"rtti_class\":", f); js(f, state.hostContextClass[0] ? state.hostContextClass : nullptr);
    // R4-N5 (C1): what the initialize argument was, and which object the broker step will call (never the container).
    fputs(",\"kind\":", f); js(f, state.contextKind); fputs(",\"called\":false,\"plugin_context_used\":", f);
    if (state.pluginContext) jaddr(f, state.pluginContext); else fputs("null", f);
    fputs(",\"plugin_context_source\":", f); js(f, state.pluginContext ? "static_object_image_data" : nullptr);
    fputs(",\"refusal\":", f); js(f, state.contextRefusal);
    fprintf(f, ",\"container_members\":%d,\"static_member_index\":%d,\"container_first_member_class\":", state.containerMembers, state.staticMemberIndex);
    js(f, state.containerFirstMemberClass[0] ? state.containerFirstMemberClass : nullptr); fputs("}", f);
    const auto& L = state.report.layout;
    fprintf(f, ",\"decoded_layout\":{\"ok\":%s,\"assertions\":%u,\"passed\":%u,\"first_failed\":", jb(L.ok), L.assertions, L.assertionsPassed); js(f, L.firstFailedAssertion);
    fprintf(f, ",\"playing_byte_in_api\":\"0x%x\",\"record_parameter_in_api\":\"0x%x\",\"metronome_parameter_in_main\":\"0x%x\",\"parameter_bit\":{\"offset\":\"0x%x\",\"shift\":%u}}",
            L.playingByteInApi, L.recordParameterInApi, L.metronomeParameterInMain, L.parameterBitsOffset, L.parameterBitShift);
    fputs(",\"track_classes\":[", f);
    for (unsigned i = 0; i < state.report.trackClassCount && i < rc::kTrackClassPinCount; ++i) {
        const auto& c = state.report.trackClasses[i];
        if (i) fputc(',', f);
        fputs("{\"pin\":", f); js(f, c.pin ? c.pin->pinId : nullptr); fputs(",\"class\":", f); js(f, c.pin ? c.pin->rttiName : nullptr);
        fputs(",\"primary_vtable_rva\":", f); jhex(f, c.primaryVtRva); fputs(",\"generic_vtable_rva\":", f); jhex(f, c.genericVtRva);
        fprintf(f, ",\"usable\":%s,\"why\":", jb(c.usable)); js(f, c.why); fputs("}", f);
    }
    fputs("],\"steps\":[", f);
    fputs("{\"step\":\"1_identity\",\"ran\":true,\"ok\":", f); fputs(jb(state.exactIdentity), f); fputs("},", f);
    fputs("{\"step\":\"2_self_check\",\"ran\":true,\"ok\":", f); fputs(jb(state.report.passed), f); fputs("},", f);
    fputs("{\"step\":\"3_4_rtti_roles_and_registry\",\"ran\":", f); fputs(jb(state.report.passed), f); fputs(",\"registry\":", f);
    if (state.report.passed) emitRegistry(f, g); else fputs("null", f);
    fputs("},{\"step\":\"report_only_call_targets\",\"operation\":\"inspect_read_chain_call_targets\",\"host_calls\":0},", f);
    fputs("{\"step\":\"5_broker\",\"ran\":false,\"probe_level_required\":1,\"would_call\":[\"static plugin context (.data 0x55233f0; never the initialize container) slot 0 QueryInterface(iid.broker) -> 0x37520b0\",\"broker (context+0x68) slot 2 release -> 0x3751350\"],\"never_called\":[\"broker slot 3 lookup 0x3ab0b90 (low: below the bar)\"],\"would_compare\":\"answer == context + 0x68 with class UPluginContext@104\"},", f);
    fputs("{\"step\":\"6_track_census\",\"ran\":false,\"probe_level_required\":2,\"census\":\"memory reads only (list head [list+0xb0], next [node+0x10], name node [track+0x58] -> FString at +0x18); no call, no lock\",\"cross_check_would_call\":[\"(argument :cross_check only, after a non-acquiring lock query) root slot 0 QueryInterface(genericEvent) -> 0x275c3b0\",\"root generic slot 28 iterator -> 0x273f6f0\",\"iterator slot 3 next -> 0x270fba0 (end() from memory)\",\"child slot 0 QueryInterface(genericEvent) per class\",\"child slot 10 name -> 0x166e390 (wide-stored names only)\",\"releases\"],\"would_compare\":\"track list and names in the project window (root level only)\"},", f);
    fputs("{\"step\":\"7_transport\",\"memory_ran\":", f); fputs(jb(state.report.passed), f); fputs(",\"memory\":", f);
    if (state.report.passed) emitTransportMemory(f, t); else fputs("null", f);
    fputs(",\"calls_probe_level_required\":3,\"would_call\":[\"api slot 5 playing\",\"7 recording\",\"8 position\",\"13 left\",\"14 right\",\"16 cycle\",\"17 pre-roll\",\"21 post-roll\",\"36 punch in\",\"38 punch out\"],\"would_compare\":\"transport panel: position, locators, cycle, punch, pre/post-roll, play/record, click\"}]", f);   // R8-N9: 17/21 renamed, 36/38 added
    fputs(",\"operations\":[", f);
    for (size_t i = 0; i < rc::kOperationCount; ++i) { if (i) fputc(',', f); emitDecision(f, rc::kOperations[i], decision(rc::kOperations[i])); }
    fputc(',', f); emitDecision(f, rc::kBrokerStep, decision(rc::kBrokerStep));
    // R7-N8 (review R6-V6 G2 + note): the service timer's nested-tick refusals, and the PREVIOUS reply's handler, file
    // write and whole-request times (a reply cannot carry its own write time).
    fputs("],\"service_timer\":", f); identity_service_timer::emit(f);
    fputs("}", f);
}

// ── F1 (a): the report-only pass. Memory reads only; no host call. ─────────────────────────────────────────────
struct ReportObjects {
    uintptr_t context = 0, container = 0, broker = 0, service = 0, root = 0, rootPrimary = 0, rootGeneric = 0, trackList = 0, api = 0;
    unsigned children = 0; bool walkComplete = false; const char* walkError = "not_walked";
};
static uintptr_t reportObjectFor(const calls::CallTarget& t, const ReportObjects& o, uintptr_t& imageVtable, const char*& objectRole);
static void invalidateMixerCheck();
static bool mixerReportTargets(FILE* f, bool& comma);   // R14-D (host16/host16_mixer_read.inc)
static void opCallTargets(FILE* f, const char* op) {
    const char* tail = op + host_profile::operationNameLength(op);
    const bool focus = !strcmp(tail, ":next_only=1");
    const unsigned requested = state.probeLevel+1;
    const bool scoped = focus && requested<=rc::kMaxProbeLevel;
    if ((*tail && !focus) || (focus && !scoped)) { fputs("\"ok\":false,\"error\":\"call_target_report_takes_no_arguments\",\"executed\":false}", f); return; }
    static Registry g; static TransportMemory t;
    const unsigned long long callsBefore = state.hostCalls;
    ReportObjects o;
    const bool registry = guardedRegistry(g), transport = guardedTransportMemory(t, registry ? g.activeRoot : 0);   // R9-N10
    // R4-N5 (C1): the static plugin context (never the container), when the initialize argument yielded it.
    if (state.pluginContext) { o.context = state.pluginContext; o.broker = o.context + cg::kBrokerInContext; }
    if (!strcmp(state.contextKind, "interface_container")) o.container = reinterpret_cast<uintptr_t>(state.hostContext);
    if (registry) { o.service = g.service; o.root = g.activeRoot; }
    if (o.root) { o.rootPrimary = o.root - cg::kRootInPrimary; o.rootGeneric = o.rootPrimary + cg::kRootGenericInPrimary; }
    if (transport) o.api = t.api;
    // Child census by memory: head [list+0xb0], next [node+0x10]; child generic = node + 0x20. Bounded, cycle-checked.
    struct ChildClass { uintptr_t genericVt = 0; uintptr_t node = 0; unsigned count = 0; const calls::CallTarget* entry = nullptr; char rtti[64] = {}; };
    static ChildClass classes[32]; unsigned classCount = 0; bool classOverflow = false;
    for (auto& c : classes) rc::resetInPlace(c);
    static uintptr_t seen[cg::kMaxChildren]; unsigned seenCount = 0;
    // R5-N6 (N2): the name objects of every child of a class in the table, by memory reads only: X = [node+0x58], its
    // class (exact vtable in the allowlist + RTTI), and the vtable of the FString at X+0x18. Every class found is named.
    struct NameClass { uintptr_t vt = 0; unsigned count = 0; bool inAllowlist = false; char rtti[128] = {}; uint32_t thisOffset = 0; };
    static NameClass nameClasses[16]; unsigned nameClassCount = 0; bool nameClassOverflow = false;
    for (auto& c : nameClasses) rc::resetInPlace(c);
    unsigned nameNull = 0, nameUnreadable = 0, nameStringNotFString = 0, nameOutside = 0;
    auto noteNameObjects = [&](uintptr_t node) {
        uintptr_t x = 0, xvt = 0, svt = 0;
        if (!rdv(node + 0x58, x)) { ++nameUnreadable; return; }
        if (!x) { ++nameNull; return; }
        if (!objectAddressOk(x) || !rdv(x, xvt)) { ++nameUnreadable; return; }
        unsigned k = 0;
        for (; k < nameClassCount && k < 16; ++k) if (nameClasses[k].vt == xvt) break;
        if (k == nameClassCount) {
            if (nameClassCount >= 16) { nameClassOverflow = true; ++nameOutside; return; }
            NameClass& c = nameClasses[k]; c.vt = xvt;
            const auto* cls = cg::nameNodeClass(state.base, xvt);
            const char* why = nullptr;
            if (vtableAddressOk(xvt)) {
                const auto v = rc::rttiOfVtable(state.report.image, xvt, Reader{});
                copyName(c.rtti, sizeof(c.rtti), v.ok ? v.name : "unreadable_class"); c.thisOffset = v.ok ? v.thisOffset : 0;
            } else copyName(c.rtti, sizeof(c.rtti), "vtable_not_in_image_readonly_data");
            c.inAllowlist = cls && rc::rttiIs(state.report.image, xvt, cls->rttiClass, 0, Reader{}, &why);
            ++nameClassCount;
        }
        ++nameClasses[k].count;
        if (!nameClasses[k].inAllowlist) ++nameOutside;
        if (!rdv(x + calls::facts::kNameStringInNode, svt) || svt != state.base + calls::facts::kFStringVtRva) ++nameStringNotFString;
    };
    auto walk = [&] {
        NativeRegionCacheScope regions;
        if (!o.rootPrimary) { o.walkError = "no_current_project"; return; }
        if (!rdv(o.rootPrimary + cg::kTrackListInRootPrimary, o.trackList) || !objectAddressOk(o.trackList)) { o.walkError = "track_list_unreadable"; return; }
        uintptr_t node = 0;
        if (!rdv(o.trackList + cg::kListHead, node)) { o.walkError = "track_list_head_unreadable"; return; }
        while (node) {
            if (seenCount >= cg::kMaxChildren) { o.walkError = "track_list_longer_than_bound"; return; }
            for (unsigned i = 0; i < seenCount; ++i) if (seen[i] == node) { o.walkError = "track_list_cycle"; return; }
            seen[seenCount++] = node;
            uintptr_t next = 0, vt = 0;
            if (!objectAddressOk(node) || !rdv(node + cg::kNodeNext, next) || !rdv(node + cg::kChildGenericInNode, vt)) { o.walkError = "track_list_node_unreadable"; return; }
            ++o.children;
            unsigned i = 0;
            for (; i < classCount; ++i) if (classes[i].genericVt == vt) break;
            if (i == classCount) {
                if (classCount >= sizeof(classes) / sizeof(classes[0])) { classOverflow = true; }
                else {
                    classes[i].genericVt = vt; classes[i].node = node; classes[i].entry = cg::childClassByGenericVtable(state.base, vt);
                    const auto v = rc::rttiOfVtable(state.report.image, vt, Reader{});
                    const char* text = v.ok ? v.name : "unreadable_class"; size_t n = strlen(text);
                    if (n > sizeof(classes[i].rtti) - 1) n = sizeof(classes[i].rtti) - 1;
                    memcpy(classes[i].rtti, text, n);
                    ++classCount;
                }
            }
            if (i < classCount) ++classes[i].count;
            if (const auto* known = cg::childClassByGenericVtable(state.base, vt); known && !cg::nameHasOwnRule(known->rttiClass)) noteNameObjects(node);   // R5-N6 (N2)
            node = next;
        }
        o.walkComplete = !classOverflow; o.walkError = classOverflow ? "more_than_32_child_classes" : nullptr;
    };
    if ((!scoped || requested == 2) && state.report.passed && !H16_GUARD(walk, "host16_read_chain_report_walk")) { o.walkComplete = false; o.walkError = "read_chain_guarded_read_fault"; }
    bool levelOk[rc::kMaxProbeLevel + 1] = {false, true, true, true};
    if (scoped) for (unsigned i=1;i<=rc::kMaxProbeLevel;++i) levelOk[i]=i==requested;
    bool unknownChild = false;
    for (unsigned i = 0; i < classCount; ++i) if (!classes[i].entry) unknownChild = true;
    fputs("\"ok\":true,\"read_only\":true,\"report_only\":true,\"host_verified_on_build\":false,", f);
    fputs("\"targets\":[", f);
    bool comma = false;
    auto emitOne = [&](const calls::CallTarget& e, uintptr_t object, uintptr_t imageVt, const char* role) {
        if (comma) fputc(',', f); comma = true;
        cg::GateResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = cg::check(state.report.image, state.base, object, &e, e.role == calls::Role::Call && !(e.thisOffset == 32 && e.slot == 10 && cg::nameHasOwnRule(e.rttiClass)) /* R19-I (F7) */, Reader{}, imageVt); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!object && !imageVt) r.why = "object_not_present";
        else if (!H16_GUARD(body, "host16_read_chain_report_gate")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        fputs("{\"id\":", f); js(f, e.id); fputs(",\"role\":", f); js(f, cg::roleName(e.role));
        fputs(",\"object\":", f); if (object) jaddr(f, object); else fputs("null", f);
        fputs(",\"object_source\":", f); js(f, role);
        fputs(",\"object_class\":", f); js(f, r.seen.rttiOk ? r.seen.rtti : nullptr); fprintf(f, ",\"object_this_offset\":%u", r.seen.rttiOffset);
        fputs(",\"expected_class\":", f); js(f, e.rttiClass); fprintf(f, ",\"expected_this_offset\":%u,\"vtable_rva\":", e.thisOffset); jhex(f, rvaOf(r.seen.vtable));
        fputs(",\"expected_vtable_rva\":", f); jhex(f, e.vtableRva); fprintf(f, ",\"slot\":%u,\"target\":", e.slot); jaddr(f, r.seen.target);
        fputs(",\"target_rva\":", f); jhex(f, rvaOf(r.seen.target)); fputs(",\"expected_target_rva\":", f); jhex(f, e.targetRva);
        fputs(",\"first_bytes\":\"", f); for (unsigned k = 0; r.seen.firstRead && k < r.seen.firstLength; ++k) fprintf(f, "%02x", r.seen.first[k]); fputc('"', f);
        fputs(",\"expected_pin\":", f); js(f, e.pinHex);
        fprintf(f, ",\"class_ok\":%s,\"vtable_ok\":%s,\"slot_ok\":%s,\"pin_ok\":%s,\"body_digest_ok\":%s,\"confidence\":", jb(r.classOk), jb(r.vtableOk), jb(r.slotOk), jb(r.pinOk), jb(r.bodyOk));
        js(f, rc::confidenceName(e.confidence)); fprintf(f, ",\"callable\":%s,\"gate_ok\":%s,\"why\":", jb(e.callable), jb(r.ok)); js(f, r.why);
        fputs(",\"blocker\":", f); js(f, e.blocker); fputs(",\"match15\":", f); js(f, e.match15); fputs(",\"body15_rva\":", f); jhex(f, e.body15Rva);
        fputs("}", f);
        return r.ok;
    };
    auto inList = [](const char* id, const char* const* list, size_t n) { for (size_t i = 0; i < n; ++i) if (!strcmp(list[i], id)) return true; return false; };
    for (const auto& e : calls::kCallTargets) {
        if (!strncmp(e.id, "child[", 6)) continue;   // emitted per class present below
        if (scoped) {
            const bool needed = requested==1 ? inList(e.id,cg::kLevel1Entries,READ_CHAIN_N(cg::kLevel1Entries)) :
                                requested==2 ? inList(e.id,cg::kLevel2Entries,READ_CHAIN_N(cg::kLevel2Entries)) :
                                               inList(e.id,cg::kLevel3Entries,READ_CHAIN_N(cg::kLevel3Entries));
            if (!needed) continue;
        }
        uintptr_t imageVt = 0; const char* role = nullptr;
        const uintptr_t object = reportObjectFor(e, o, imageVt, role);
        const bool ok = emitOne(e, object, imageVt, role);
        if (inList(e.id, cg::kLevel1Entries, READ_CHAIN_N(cg::kLevel1Entries)) && !ok) levelOk[1] = false;
        if (inList(e.id, cg::kLevel2Entries, READ_CHAIN_N(cg::kLevel2Entries)) && !ok) levelOk[2] = false;
        if (inList(e.id, cg::kLevel3Entries, READ_CHAIN_N(cg::kLevel3Entries)) && !ok) levelOk[3] = false;
    }
    for (unsigned i = 0; i < classCount; ++i) {
        if (!classes[i].entry) continue;
        for (const char* suffix : cg::kChildSuffixes) {
            const auto* e = cg::childEntry(classes[i].entry->rttiClass, suffix);
            if (!e) { levelOk[2] = false; continue; }
            const bool primary = e->thisOffset == 0;
            const bool ok = emitOne(*e, primary ? classes[i].node : classes[i].node + cg::kChildGenericInNode, 0, primary ? "first_child_of_class_primary" : "first_child_of_class_generic");
            if (!ok) levelOk[2] = false;
        }
    }
    if (scoped) invalidateMixerCheck();
    else mixerReportTargets(f, comma);   // R14-D: the mixer cross-check targets (approve only the mixer cross-check, never a level)
    if (scoped && requested!=2) fputs("],\"children\":null",f);
    else {
    fputs("],\"children\":{\"walked_in_memory\":", f); fputs(jb(o.walkComplete), f); fputs(",\"error\":", f); js(f, o.walkError);
    fprintf(f, ",\"count\":%u,\"classes\":[", o.children);
    for (unsigned i = 0; i < classCount; ++i) {
        if (i) fputc(',', f);
        fputs("{\"class\":", f); js(f, classes[i].rtti); fputs(",\"generic_vtable_rva\":", f); jhex(f, rvaOf(classes[i].genericVt));
        fprintf(f, ",\"count\":%u,\"in_call_table\":%s}", classes[i].count, jb(classes[i].entry != nullptr));
    }
    fputs("]}", f);
    // R5-N6 (N2): every name-node class found, named; one outside the allowlist (or a non-FString name string, or an
    // unreadable name node) withholds level 2 here, before any raise.
    fputs(",\"name_objects\":{\"classes\":[", f);
    for (unsigned i = 0; i < nameClassCount && i < 16; ++i) {
        if (i) fputc(',', f);
        fputs("{\"class\":", f); js(f, nameClasses[i].rtti); fprintf(f, ",\"this_offset\":%u,\"vtable_rva\":", nameClasses[i].thisOffset);
        jhex(f, rvaOf(nameClasses[i].vt)); fprintf(f, ",\"count\":%u,\"in_allowlist\":%s}", nameClasses[i].count, jb(nameClasses[i].inAllowlist));
    }
    fprintf(f, "],\"outside_allowlist\":%u,\"name_string_not_fstring\":%u,\"null_name_nodes\":%u,\"unreadable\":%u,\"classes_overflow\":%s}",
            nameOutside, nameStringNotFString, nameNull, nameUnreadable, jb(nameClassOverflow));
    }
    if (nameOutside || nameStringNotFString || nameUnreadable || nameClassOverflow) levelOk[2] = false;
    if (!o.walkComplete || unknownChild) levelOk[2] = false;
    if (!o.context) levelOk[1] = false;
    if (!o.api) levelOk[3] = false;
    // R4-N5: the non-virtual code each level relies on (body pins), and the static context's identity (C1).
    fputs(",\"bodies\":[", f);
    const char* staticProblem = "read_chain_self_check_failed";
    {
        bool bcomma = false;
        auto bodies = [&](const char* const* list, size_t n, unsigned level) {
            if (level >= rc::kMaxProbeLevel + 1 || (scoped && level!=requested)) return;
            for (size_t i = 0; i < n; ++i) {
                cg::BodyResult r;
                auto body = [&] { NativeRegionCacheScope regions; r = cg::checkBody(state.report.image, state.base, list[i], Reader{}); };
                if (!state.report.passed) r.why = "read_chain_self_check_failed";
                else if (!H16_GUARD(body, "host16_read_chain_report_body")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
                if (!r.ok) levelOk[level] = false;
                if (bcomma) fputc(',', f); bcomma = true;
                fputs("{\"id\":", f); js(f, list[i]); fprintf(f, ",\"level\":%u,\"pin_ok\":%s,\"body_digest_ok\":%s,\"ok\":%s,\"why\":", level, jb(r.pinOk), jb(r.bodyOk), jb(r.ok));
                js(f, r.why); fputs("}", f);
            }
        };
        bodies(cg::kLevel1Bodies, READ_CHAIN_N(cg::kLevel1Bodies), 1);
        bodies(cg::kLevel2Bodies, READ_CHAIN_N(cg::kLevel2Bodies), 2);
        bodies(cg::kLevel3Bodies, READ_CHAIN_N(cg::kLevel3Bodies), 3);
    }
    fputs("]", f);
    if (state.report.passed && (!scoped || requested==1)) {
        auto sc = [&] { NativeRegionCacheScope regions; staticProblem = state.pluginContext ? staticContextProblem() : state.contextRefusal; };
        if (!H16_GUARD(sc, "host16_read_chain_report_static_context")) staticProblem = "read_chain_guarded_read_fault";
    }
    if (staticProblem) levelOk[1] = false;
    if (scoped && requested!=1) fputs(",\"static_plugin_context\":null",f);
    else {
    fputs(",\"static_plugin_context\":{\"ok\":", f); fputs(jb(!staticProblem), f); fputs(",\"why\":", f); js(f, staticProblem);
    fputs(",\"initialize_argument_kind\":", f); js(f, state.contextKind); fputs("}", f);
    }
    // R4-N5 (D3): a report-only pass approves ONLY the next level (probe level + 1); the approval is consumed by
    // that raise and forgotten by any drop. The other levels' matches are reported, not stored.
    state.reportRan = true; ++state.reportCount;
    const unsigned nextLevel = state.probeLevel + 1;
    for (unsigned i = 1; i < rc::kMaxProbeLevel + 1; ++i) state.reportOk[i] = i == nextLevel && state.report.passed && levelOk[i];
    state.reportOkMs = nowMs();   // R5-N6 (N6): the approval expires kApprovalMs from now
    noteActivity();               // R5-N6 (R2)
    if (scoped) {
        fputs(",\"next_only_v1\":true,\"active_root\":",f);
        jhex(f,registry?g.activeRoot:0);
        fprintf(f,",\"level_targets_match\":{\"%u\":%s},\"approves_only_level\":",requested,jb(state.report.passed && requested < rc::kMaxProbeLevel + 1 && levelOk[requested]));
    } else fprintf(f, ",\"level_targets_match\":{\"1\":%s,\"2\":%s,\"3\":%s},\"approves_only_level\":", jb(state.report.passed && levelOk[1]),
            jb(state.report.passed && levelOk[2]), jb(state.report.passed && levelOk[3]));
    if (nextLevel <= rc::kMaxProbeLevel) fprintf(f, "%u", nextLevel); else fputs("null", f);
    fprintf(f, ",\"next_level_approved\":%s,\"approval_expires_in_ms\":%llu,\"unknown_child_classes\":%s,\"host_calls_this_request\":%llu,",
            jb(nextLevel < rc::kMaxProbeLevel + 1 && state.reportOk[nextLevel]), kApprovalMs, (scoped && requested!=2) ? "null" : jb(unknownChild), state.hostCalls - callsBefore);
    issueNonce(f); fputs("}", f);
}
static uintptr_t reportObjectFor(const calls::CallTarget& t, const ReportObjects& o, uintptr_t& imageVtable, const char*& role) {
    imageVtable = 0; role = "live_object";
    auto prefix = [&](const char* p) { return !strncmp(t.id, p, strlen(p)); };
    if (prefix("broker.context.")) return o.context;
    // R4-N5: memory entries. The container (layout code, never called) when it was the initialize argument; the name
    // chain's node/string classes are checked on their image vtables (instances are per track).
    if (prefix("context.container.")) {
        if (o.container) return o.container;
        imageVtable = state.base + t.vtableRva; role = "image_vtable_initialize_argument_was_not_the_container"; return 0;
    }
    if (prefix("nameNode.") || prefix("nameString.")) { imageVtable = state.base + t.vtableRva; role = "image_vtable_per_track_instance"; return 0; }
    if (prefix("broker.")) return o.broker;
    if (prefix("service.")) return o.service;
    if (prefix("root.queryInterface")) return o.root;
    if (prefix("root.primary.")) return o.rootPrimary;
    if (prefix("rootGeneric.")) return o.rootGeneric;
    if (prefix("trackList.")) return o.trackList;
    if (prefix("transport.")) return o.api;
    // The accessor exists only while a census runs: its image vtable is checked instead (class from the vtable's RTTI).
    if (prefix("iterator.")) { imageVtable = state.base + t.vtableRva; role = "image_vtable_not_instantiated_at_level_0"; return 0; }
    role = "unknown"; return 0;
}

// F3: set_read_chain_probe_level:<level>[:pid=<pid>:nonce=<16 hex>] -- lowering needs nothing; raising needs all.
static void opProbeLevel(FILE* f, const char* op) {
    const char* arg = strchr(op, ':');
    unsigned wanted = 99; unsigned long pid = 0; unsigned long long nonce = 0; bool hasPid = false, hasNonce = false, malformed = false;
    if (arg && arg[1] >= '0' && arg[1] <= '9' && (!arg[2] || arg[2] == ':')) {
        wanted = static_cast<unsigned>(arg[1] - '0');
        const char* p = arg + 2;
        while (*p == ':') {
            ++p;
            if (!strncmp(p, "pid=", 4)) { char* end = nullptr; pid = strtoul(p + 4, &end, 10); hasPid = end && end != p + 4; p = end ? end : p + 4; }
            else if (!strncmp(p, "nonce=", 6)) { char* end = nullptr; nonce = _strtoui64(p + 6, &end, 16); hasNonce = end && end - (p + 6) == 16; p = end ? end : p + 6; }
            else { malformed = true; break; }
        }
        if (*p) malformed = true;
    }
    const unsigned before = state.probeLevel;
    auto answer = [&](bool ok, const char* why) {
        if (!ok && wanted > before && wanted <= rc::kMaxProbeLevel) ++state.raiseRefusals;
        fprintf(f, "\"ok\":%s,\"probe_level\":%u,\"previous_level\":%u,\"requested_level\":", jb(ok), state.probeLevel, before);
        if (wanted <= rc::kMaxProbeLevel) fprintf(f, "%u", wanted); else fputs("null", f);
        fputs(",\"level_name\":", f); js(f, rc::probeLevelName(state.probeLevel));
        fputs(",\"error\":", f); js(f, why);
        fprintf(f, ",\"latched\":%s,\"latched_for_process\":%s,\"stopped_at\":", jb(state.latchedForGood()), jb(state.processLatched)); js(f, state.stoppedAt);
        fputs(",\"host_state_changed\":false,\"bridge_local_state_only\":true}", f);
    };
    if (malformed) return answer(false, "probe_level_request_malformed");
    if (wanted > rc::kMaxProbeLevel) return answer(false, "probe_level_must_be_0_to_3");
    // R5-N6 (N6): lowering keeps exactly the proofs of levels 1..wanted (lowerTo); at or below the level it is activity (R2).
    if (wanted <= state.probeLevel) { if (wanted < state.probeLevel) lowerTo(wanted); noteActivity(); return answer(true, nullptr); }
    // Raising: bound to this process and to a single-use nonce from this process's own reply.
    if (state.processLatched) return answer(false, "probe_latched_for_process_after_cpp_exception");
    if (!hasPid || !hasNonce) return answer(false, "probe_raise_requires_pid_and_nonce_from_status_or_diagnostic");
    if (pid != GetCurrentProcessId()) return answer(false, "probe_raise_pid_is_not_this_process");
    if (!state.nonceOutstanding || nonce != state.nonce) return answer(false, "probe_raise_nonce_stale_or_replayed");
    state.nonceOutstanding = false;   // single use, consumed by this attempt whatever follows
    if (nowMs() - state.nonceIssuedMs > kNonceLifetimeMs) return answer(false, "probe_raise_nonce_expired");
    if (wanted != state.probeLevel + 1) return answer(false, "probe_level_raise_one_step_at_a_time");
    if (const char* refusal = hostCallRefusal()) return answer(false, refusal);
    const bool previousStep = wanted == rc::kProbeBroker ? state.stepRolesAndRegistry : wanted == rc::kProbeTrackCensus ? state.stepBroker : state.stepCensus;
    if (!previousStep)
        return answer(false, wanted == rc::kProbeBroker ? "run_inspect_read_chain_diagnostic_until_steps_1_4_pass" :
                             wanted == rc::kProbeTrackCensus ? "broker_cross_check_must_pass_first" : "track_census_must_pass_first");
    if (wanted >= rc::kMaxProbeLevel + 1 || !state.reportOk[wanted]) return answer(false, "run_inspect_read_chain_call_targets_until_this_levels_targets_match");
    if (nowMs() - state.reportOkMs > kApprovalMs) { state.reportOk[wanted] = false; expire("report_only_approval_expired"); return answer(false, "report_only_approval_expired_rerun_inspect_read_chain_call_targets"); }
    state.reportOk[wanted] = false;   // R4-N5 (D3): the approval is consumed by this raise
    if (state.probeLevel == rc::kProbeMemoryOnly) {
        // The promotion itself runs in one host service turn. Sample once here.
        // The following turn samples independently before using the signature.
        // No background work at level 0 and no artificial duplicate observations.
        state.raisedAtMs = nowMs();
        state.sigPrevious = RegistrySignature{};
        state.sigLast = readSignature();
        state.sigTicks = state.sigLast.ok ? 1 : 0;
    }
    state.probeLevel = wanted; state.lastUseMs = nowMs();
    answer(true, nullptr);
}

static void emitBroker(FILE* f, const BrokerCheck& b) {
    fprintf(f, "{\"ran\":%s,\"ok\":%s,\"error\":", jb(b.ran), jb(b.ok)); js(f, b.error);
    fprintf(f, ",\"host_calls\":%u,\"query_result\":%d,\"context\":", b.calls, b.queryResult); jaddr(f, b.context);
    fputs(",\"broker\":", f); jaddr(f, b.broker); fprintf(f, ",\"broker_is_context_plus_0x68\":%s,\"broker_class\":", jb(b.brokerIsContextPlus68));
    js(f, b.brokerClass[0] ? b.brokerClass : nullptr); fprintf(f, ",\"released\":%s,\"lookup_called\":false,\"lookup_refusal\":", jb(b.released)); js(f, b.lookupRefusal);
    fputs(",\"gate\":", f); emitGateLog(f);
    fputs("}", f);
}
// The enabled visible windows of the host while another one is disabled: what a person has to answer. Nothing when no window is disabled.
static void emitModalWindows(FILE* f) {
    struct Seen { HWND open[8]; int n = 0; bool disabled = false; } seen;
    EnumThreadWindows(GetCurrentThreadId(), [](HWND h, LPARAM p) -> BOOL {
        auto& s = *reinterpret_cast<Seen*>(p);
        if (!IsWindowVisible(h)) return TRUE;
        if (!IsWindowEnabled(h)) s.disabled = true; else if (s.n < 8) s.open[s.n++] = h;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&seen));
    if (!seen.disabled) return;
    fputs(",\"modal_windows\":[", f);
    for (int i = 0; i < seen.n; ++i) {
        wchar_t title[256]{}, cls[96]{};
        InternalGetWindowText(seen.open[i], title, 256); GetClassNameW(seen.open[i], cls, 96);
        fprintf(f, "%s{\"window\":\"%llx\",\"title\":", i ? "," : "", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(seen.open[i])));
        jw(f, title); fputs(",\"class\":", f); jw(f, cls); fputc('}', f);
    }
    fputs("],\"next\":\"answer the window or ask the user to, then retry\"", f);
}
// After a host-calling operation: busy = deferral (nothing changes); failure = anomaly (drop to 0); success = in use.
static void afterHostOperation(bool busy, bool ok, const char* error) {
    if (busy) return;
    if (!ok) { dropToZero(error ? error : "anomaly"); return; }
    state.lastUseMs = nowMs();
}
static void emitBusy(FILE* f) {
    fputs("\"ok\":false,\"error\":\"host_busy\",\"busy_reason\":", f); js(f, state.lastBusy);
    emitModalWindows(f);
    fputs(",\"counted_as_failure\":false,\"retry\":\"later\",\"host_calls\":0,\"read_only\":true,\"host_verified_on_build\":false}", f);
}
// inspect_project / inspect_native_project_activation on 16: registry at probe 0; + broker step at probe >= 1.
static void activeReceiptKinds(FILE* f, uintptr_t root);
static void opProject(FILE* f, bool activationShape) {
    static Registry g; static BrokerCheck b;
    rc::resetInPlace(b); gateLogReset();
    if (!guardedRegistry(g)) {
        if (g.identityMismatch) latch("4_registry", g.error);
        fputs("\"ok\":false,\"error\":", f); js(f, g.error ? g.error : "registry_unavailable");
        fputs(",\"read_only\":true,\"host_verified_on_build\":false,\"registry\":", f); emitRegistry(f, g); fputs("}", f); return;
    }
    const bool brokerLevel = state.probeLevel >= rc::kProbeBroker && !state.latched;
    if (brokerLevel) {
        brokerStep(b);
        if (b.busy) return emitBusy(f);
        afterHostOperation(false, b.ok, b.error);
    }
    const bool ok = !brokerLevel || b.ok;
    if (!activationShape) {
        fprintf(f, "\"ok\":%s,\"project_present\":%s,\"read_only\":true,\"source\":\"project_registry_memory\",\"mode\":\"%s\",\"probe_level\":%u,\"host_verified_on_build\":false,\"broker_cross_check\":",
                jb(ok), jb(g.activeRoot != 0), "memory", state.probeLevel);
        if (brokerLevel) emitBroker(f, b); else fputs("\"not_run_probe_level_0\"", f);
        if (!ok) { fputs(",\"error\":", f); js(f, b.error); }
        fputs("}", f);
        return;
    }
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"activation_called\":false,\"history_command_submitted\":false,\"manager_available\":true,\"broker_matches_active_root\":null", jb(ok));
    fputs(",\"manager_busy\":null,\"manager_blocked\":null,\"manager_flags_unconfirmed_on_build\":true,\"manager\":", f); jaddr(f, g.manager);
    fputs(",\"service\":", f); jaddr(f, g.service); fputs(",\"active_project_object\":", f); jaddr(f, g.activeObject);
    fputs(",\"active_project_root\":", f); jaddr(f, g.activeRoot); fputs(",\"broker_project_root\":null", f);
    if (ok && g.activeRoot) activeReceiptKinds(f, g.activeRoot);
    fputs(",\"error\":", f); js(f, ok ? nullptr : b.error);
    fputs(",\"open_projects\":[", f);
    for (int i = 0; i < g.count && i < kMaxOpenProjects; ++i) {
        if (i) fputc(',', f);
        fprintf(f, "{\"index_observation_only\":%d,\"project_object_token\":", i); jaddr(f, g.projects[i].object);
        fputs(",\"project_root_token\":", f); jaddr(f, g.projects[i].root); fprintf(f, ",\"active\":%s}", jb(g.projects[i].active));
    }
    fprintf(f, "],\"window_focus_is_not_activation\":true,\"source\":\"project_registry_memory\",\"probe_level\":%u,\"host_verified_on_build\":false,\"broker_cross_check\":", state.probeLevel);
    if (brokerLevel) emitBroker(f, b); else fputs("\"not_run_probe_level_0\"", f);
    fputs("}", f);
}

// R4-N5 (D1 + lock): inspect_root_track_names (probe 2) = the MEMORY census (after the broker step). With the
// argument `:cross_check` (probe 2, user present: see the live rule) the iterator census also runs and must agree.
static void emitCrossCheck(FILE* f, const CrossCheck& x) {
    if (!x.requested) { fputs("{\"requested\":false}", f); return; }
    fprintf(f, "{\"requested\":true,\"ran\":%s,\"ok\":%s,\"error\":", jb(x.ran), jb(x.ok)); js(f, x.error);
    fprintf(f, ",\"host_calls\":%u,\"visited\":%u,\"queries\":%u,\"releases\":%u,\"references_balanced\":%s,\"name_getter_calls\":%u,"
               "\"name_getter_skipped_narrow_or_empty\":%u,\"name_getter_skipped_class_has_own_rule\":%u,\"name_getter_pointer_matches\":%u,\"root_generic_class\":",
            x.calls, x.visited, x.queries, x.releases, jb(x.queries == x.releases), x.getterCalls, x.getterSkippedNarrow, x.getterSkippedOwnRule, x.getterPointerMatches);
    js(f, x.rootGenericClass[0] ? x.rootGenericClass : nullptr); fputs(",\"iterator_class\":", f); js(f, x.iteratorClass[0] ? x.iteratorClass : nullptr);
    const LockProbe& l = x.lock;
    fprintf(f, ",\"lock_precheck\":{\"ran\":%s,\"ok\":%s,\"why\":", jb(l.ran), jb(l.ok)); js(f, l.why);
    fprintf(f, ",\"acquired\":false,\"list_lock_owner_null\":%s,\"tracking_implementation\":%s,\"mutex_current_count\":%ld,\"owned_by_caller\":%s,\"abandoned\":%s}}",
            jb(l.ran && !l.owner), jb(l.tracking != 0), l.currentCount, jb(l.ownedByCaller), jb(l.abandoned));
}
static void opTrackNames(FILE* f, const char* op) {
    const char* rest = op + host_profile::operationNameLength(op);
    const bool crossCheck = !strcmp(rest, ":cross_check");
    if (*rest && !crossCheck) { fputs("\"ok\":false,\"error\":\"root_track_names_takes_no_arguments_or_cross_check\",\"executed\":false}", f); return; }
#ifndef HOST16_ENABLE_CROSS_CHECK
    // R9-N10 (Neon B5, Codex section 4): the iterator cross-check can wait without bound on the track-list read lock
    // (TOCTOU between the non-acquiring precheck and the iterator's acquireShared). Not compiled into release builds;
    // the offline harness defines HOST16_ENABLE_CROSS_CHECK to keep its tests. Normal reads never took this branch.
    if (crossCheck) { fputs("\"ok\":false,\"error\":\"cross_check_not_compiled_into_this_build\",\"executed\":false,\"host_calls_this_request\":0}", f); return; }
#endif
    static Registry g; static BrokerCheck b;
    gateLogReset();
    auto fail = [&](const char* why) { fputs("\"ok\":false,\"read_only\":true,\"verification_only\":true,\"host_verified_on_build\":false,\"error\":", f); js(f, why);
                                       fputs(",\"gate\":", f); emitGateLog(f); fputs("}", f); };
    if (const char* refusal = hostCallRefusal()) return fail(refusal);
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); dropToZero("registry_unavailable"); return fail(g.error); }
    brokerStep(b);
    if (b.busy) return emitBusy(f);
    if (!b.ok) { afterHostOperation(false, false, b.error); return fail(b.error); }
    // F8: every row, class and counter of a previous run is cleared.
    // R6-N7 (review R5-V5 F1): reset IN PLACE. `census = Census{}` materialised a ~342 KB temporary on the stack of
    // the serving (GUI) thread before copying it into the static; placement-new value-initialises the static itself.
    rc::resetInPlace(census);
    census.cross.requested = crossCheck;
    if (const char* busy = hostBusyReason()) { state.lastBusy = busy; ++state.busyDeferrals; return emitBusy(f); }
    auto body = [&] { NativeRegionCacheScope regions; censusMemoryBody(census, g); };
    if (!H16_GUARD(body, "host16_read_chain_track_census_memory")) { dropToZero("read_chain_guarded_read_fault"); return fail("read_chain_guarded_read_fault"); }
    if (census.mismatch) latch("6_track_census", census.error);
    if (crossCheck && census.ok && !state.latched) {
        if (const char* busy = hostBusyReason()) { census.cross.error = busy; }   // deferred: reported, the memory census stands alone
        else {
            census.cross.error = "not_requested";
            auto cross = [&] { NativeRegionCacheScope regions; censusCrossCheckBody(census); };
            if (!H16_GUARD(cross, "host16_read_chain_track_census_cross_check")) {
                state.hostFault = true; latch("6_track_census_cross_check", "read_chain_guarded_fault_during_host_call");
                return fail("read_chain_guarded_fault_during_host_call");
            }
            census.calls += census.cross.calls;
            if (census.cross.mismatch) latch("6_track_census_cross_check", census.cross.error);
        }
    }
    static Registry after;
    const bool stable = guardedRegistry(after) && after.activeRoot == g.activeRoot && after.count == g.count;
    const bool crossOk = !crossCheck || census.cross.ok;
    const bool ok = census.ok && stable && crossOk && !state.latched;
    const char* error = !census.ok ? census.error : !stable ? "project_changed_during_census" : !crossOk ? census.cross.error : state.latched ? state.stopReason : nullptr;
    // A cross-check deferred for busy or refused by the lock pre-check is not an anomaly: nothing was called.
    const bool crossRefusedQuietly = crossCheck && census.ok && stable && !census.cross.ok && !census.cross.mismatch && census.cross.calls == 0;
    if (!crossRefusedQuietly) afterHostOperation(false, ok, error);
    if (census.ok && stable && !state.latched) state.stepCensus = true;   // the memory census is the level-2 proof
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"mode\":\"verification\",\"verification_only\":true,\"host_verified_on_build\":false,\"scope\":\"root_level_tracks_only\",\"nested_folder_tracks_included\":false,\"source\":\"memory_census\",\"error\":", jb(ok));
    js(f, error);
    fprintf(f, ",\"complete\":%s,\"registry_stable\":%s,\"host_calls\":%u,\"census_host_calls\":0,\"visited\":%u,\"skipped_uncalled\":%u,\"skipped_classes\":[",
            jb(census.complete), jb(stable), census.calls + b.calls, census.visited, census.skipped);
    for (unsigned i = 0; i < census.skippedClassCount && i < kMaxSkippedClasses; ++i) {
        if (i) fputc(',', f);
        fputs("{\"class\":", f); js(f, census.skippedClasses[i].rtti); fprintf(f, ",\"count\":%u}", census.skippedClasses[i].count);
    }
    fputs("],\"tracks\":[", f);
    for (unsigned i = 0; i < census.count && i < kMaxCensus; ++i) {
        if (i) fputc(',', f);
        const CensusRow& r = census.trackRows[i];
        fputs("{\"name\":", f); jw(f, r.name); fputs(",\"native_class\":", f); js(f, r.nativeClass);
        fputs(",\"kind\":", f); js(f, r.kind); fputs(",\"name_node_class\":", f); js(f, r.nameNodeClass);
        if (r.ownRule) { fputs(",\"name_rule\":\"stored_text_only(the_class_has_its_own_name_getter_not_called)\",\"stored_name_unavailable_why\":", f); js(f, r.nameWhy); }   // R19-I (F7)
        fprintf(f, ",\"stored_wide\":%s,\"truncated\":%s}", jb(r.storedWide), jb(r.truncated));
    }
    fputs("],\"cross_check\":", f); emitCrossCheck(f, census.cross);
    // R5-N6 (N2): the class actually found when a name object stopped the census (memory reads only)
    fputs(",\"name_object_found\":", f);
    if (census.foundObject) {
        fputs("{\"object\":", f); js(f, census.foundObject); fputs(",\"class\":", f); js(f, census.foundClass);
        fprintf(f, ",\"this_offset\":%u,\"vtable_rva\":", census.foundThisOffset); jhex(f, census.foundVtRva);
        fprintf(f, ",\"track_index\":%d,\"track_class\":", census.foundTrackIndex); js(f, census.foundTrackClass);
        fprintf(f, ",\"latched\":%s}", jb(census.mismatch));
    } else fputs("null", f);
    fputs(",\"gate\":", f); emitGateLog(f); fputs("}", f);
}

static void opTransport(FILE* f, const char* op) {
    static Registry g; static BrokerCheck b; static TransportMemory t; static TransportCalls x;
    rc::resetInPlace(x); gateLogReset();
    auto fail = [&](const char* why) {
        fputs("\"ok\":false,\"read_only\":true,\"submitted\":false,\"verified\":false,\"verification_only\":true,\"host_verified_on_build\":false,\"before\":null,\"after\":null,\"error\":", f);
        js(f, why); fputs(",\"gate\":", f); emitGateLog(f); fputs("}", f);
    };
    p0_transport::Request request;
    const size_t n = host_profile::operationNameLength(op);
    if (op[n] != ':' || !p0_transport::parse(op + n + 1, p0_transport::Action::Inspect, request)) return fail("invalid_scoped_transport_request");
    if (request.pid != GetCurrentProcessId()) return fail("transport_profile_or_active_project_changed");
    if (const char* refusal = hostCallRefusal()) return fail(refusal);
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); dropToZero("registry_unavailable"); return fail(g.error); }
    if (!g.activeRoot || g.activeRoot != request.root) return fail("transport_profile_or_active_project_changed");
    const auto transportEpoch412=state.scopeEpoch;
    brokerStep(b);
    if (b.busy) return emitBusy(f);
    if (!b.ok) { afterHostOperation(false, false, b.error); return fail(b.error); }
    if (!guardedTransportMemory(t, g.activeRoot)) { if (t.identityMismatch) latch("7_transport", t.error); dropToZero("transport_memory_unavailable"); return fail(t.error); }
#ifdef HOST16_READ_CHAIN_TEST_STEP
    HOST16_READ_CHAIN_TEST_STEP("transport_after_memory_read");   // offline harness: the host changes memory between the memory read and the calls (R8-V8 N1)
#endif
    if (const char* busy = hostBusyReason()) { state.lastBusy = busy; ++state.busyDeferrals; return emitBusy(f); }
    auto body = [&] { NativeRegionCacheScope regions; transportCallsBody(x, t); };
    if (!H16_GUARD(body, "host16_read_chain_transport_calls")) { state.hostFault = true; latch("7_transport", "read_chain_guarded_fault_during_host_call"); return fail("read_chain_guarded_fault_during_host_call"); }
    if (x.mismatch) latch("7_transport", x.error);
    static Registry after;
    const bool stable = guardedRegistry(after) && after.activeRoot == g.activeRoot;
    const bool ok = x.ok && stable;
    afterHostOperation(false, ok, x.error ? x.error : "project_changed_during_transport_read");
    if (ok) state.stepTransport = true;
    const auto& v = x.values;
    // Scope and getter checks verify this running sample, not a write or the whole build.
    if (ok && transportEpoch412==state.scopeEpoch)
        fprintf(f,"\"transport_scope_epoch\":%llu,",transportEpoch412);
    if (ok && x.positionTick && v.playing && !v.recording)
        fprintf(f, "\"transport_tick_ms\":%llu,\"transport_sample_verified\":true,\"active_root\":\"%llx\","
                   "\"cycle_sample_v1\":true,", x.positionTick, static_cast<unsigned long long>(request.root));
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"submitted\":false,\"verified\":false,\"verification_only\":true,\"host_verified_on_build\":false,\"readback_observed\":%s,\"changed\":null,\"before\":null,\"after\":", jb(ok), jb(x.ok));
    if (x.ok) {
        fprintf(f, "{\"position_seconds\":%.17g,\"left_seconds\":%.17g,\"right_seconds\":%.17g,\"punch_in_seconds\":%.17g,\"punch_out_seconds\":%.17g,\"punch_linked_to_cycle\":%s,\"playing\":%s,\"recording\":%s,\"cycle_enabled\":%s,\"punch_reader\":\"native_punch_in_out\",\"metronome_enabled\":%s",
                v.position, v.left, v.right, v.punchIn, v.punchOut, jb(v.punchLinked), jb(v.playing), jb(v.recording), jb(v.cycle), v.metronomeEnabled ? jb(*v.metronomeEnabled) : "null");
        // R8-N9: the pre/post-roll (api slots 17 / 21) inside the same object; punch_* above are now slots 36 / 38
        const char* names[2] = {"pre_roll", "post_roll"};
        for (size_t r = 0; r < 2; ++r) {
            fprintf(f, ",\"%s_seconds\":", names[r]);
            if (x.rollCalled[r] || x.rollServed[r]) fprintf(f, "%.17g", x.rolls[r]); else fputs("null", f);   // R9-N10: + served from memory
        }
        fputs(",\"rolls\":[", f);
        for (size_t r = 0; r < 2; ++r) {
            fprintf(f, "%s{\"name\":\"%s\",\"slot\":%u,\"called\":%s,\"descriptor_kind\":%u,\"helper_path\":", r ? "," : "", names[r], calls::kTimeGetters[3 + r].slot, jb(x.rollCalled[r]), x.rollKind[r]);
            js(f, x.rollPath[r]); fputs(",\"not_called_why\":", f); js(f, x.rollCalled[r] || x.rollServed[r] ? nullptr : x.rollWhy[r]);
            fprintf(f, ",\"served_from_memory\":%s,\"bounds_evaluated\":%s,\"stored_ticks_480ppq\":", jb(x.rollServed[r]), jb(x.rollCalled[r]));   // R9-N10
            const RollValue& m = t.rolls[r];   // R19-I: the stored value in project ticks (kind 0 only: other kinds store another unit), as in the diagnostic (R17-F1)
            if (m.ok && m.descriptorRead && m.kind == 0 && std::isfinite(m.stored)) fprintf(f, "%.17g}", m.stored); else fputs("null}", f);
        }
        fputs("]}", f);
    } else fputs("null", f);
    fputs(",\"error\":", f); js(f, ok ? nullptr : (x.error ? x.error : "project_changed_during_transport_read"));
    fprintf(f, ",\"host_calls\":%u,\"memory_cross_checks\":{\"playing_call_equals_memory_byte\":%s,\"recording_call_equals_memory_bit\":%s,\"within_native_bounds\":[%s,%s,%s,%s,%s],\"rolls_within_bounds\":[%s,%s]}",
            x.calls + b.calls, jb(x.playingMemoryAgrees), jb(x.recordingMemoryAgrees), jb(x.withinBounds[0]), jb(x.withinBounds[1]), jb(x.withinBounds[2]), jb(x.withinBounds[3]), jb(x.withinBounds[4]),
            jb(x.rollWithinBounds[0]), jb(x.rollWithinBounds[1]));   // R8-N9: bounds [3]/[4] now pair the punch models with slots 36/38
    fputs(",\"gate\":", f); emitGateLog(f); fputs("}", f);
}

// R5-N6: the level-0 observation facility (inspect_object_graph), memory reads only.
#include "host16_observe.inc"
// R9-N10: MIDI part listing and MIDI / CC event reads (level 0, memory only; the 15 operation ids and reply shapes).
#include "host16_midi_read.inc"
// R14-A: inspect_tempo_map / inspect_time_grid (level 0, memory only; the 15 operation ids and plain-form reply shapes).
#include "host16_timebase_ops.inc"
#include "host16/host16_display_resolution.inc"   // D13
#include "host16_tracks_read.inc"   // R14-B
// R14-C: automation lane / point reads (level 0, memory only; the 15 operation ids and reply shapes).
#include "host16/host16_automation_read.inc"
// R14-D: the mixer group (level 0 memory reads; opt-in gated child-count cross-check at probe >= 2).
#include "host16/host16_mixer_read.inc"
// R16-W1: the write ladder (default OFF; W1 history read, W2 whitelisted commands, W3/W4 MIDI edits as host undo steps).
#include "host16/host16_write.inc"
#include "host16/host16_project_context218.inc"
#include "host16/host16_activation_message221.inc"

// Active-project subset of batch16::kKinds, plus the project-bound time, split and preset slots.
// No registry calls, retire-on-read helpers, focus/window checks, or last verified MIDI Undo.
static void activeReceiptKinds(FILE* f, uintptr_t root) {
    bool comma = false;
    fputs(",\"active_receipt_kinds\":[", f);
    auto add = [&](bool present, uintptr_t owner, const char* kind) {
        if (present && owner == root) { if (comma) fputc(',',f); js(f,kind); comma = true; }
    };
    add(wr::rr.pending, wr::rr.root, "track_rename_by_ref_including_unknown");
    const auto* color = wr::tcol::receiptSlot;
    if (color) add(color->pending, color->root, "project_track_color_including_unknown");
    add(wr::mrc.request != 0, wr::mrc.root, "marker_edit");
    add(wr::drc.serial != 0, wr::drc.root, "midi_parts_delete_owned_or_unknown");
    add(wr::grc.serial != 0, wr::grc.root, "part_geometry_applied_redo_or_unowned");
    const auto& create = wr::p5::create33::receipt;
    add(create.serial != 0, create.root, "midi_part_create_owned_or_unknown");
    const auto& split = wr::split16::rec.r;
    add(split.serial != 0, split.root, "midi_part_split");
    add(wr::smr.request != 0, wr::smr.root, "project_track_move");
    const auto& e = wr::ae::held;
    add(e.request && !e.undone && !(e.owned && e.verified && !e.undoAttempted), e.root, "Audio_event_geometry_applied_redo_or_unowned");
    if (wr::ai::ownerEngine && !wr::ai::ownerEngine->busy) {
        auto& i = wr::ai::ownerEngine->receipt;
        add(i.id && !(i.owned() && i.verified && !i.undoAttempt), i.root, "headless_wav_import_owned_or_unknown");
    }
    const auto& points = wr::aw::receipt16;
    add(points.valid, points.root, "existing_automation_points_including_undone_or_unowned");
    const auto& lane = wr::aw::laneReceipt;
    add(lane.valid, lane.root, "channel_automation_lane_creation");
    const auto* tempo = wr::tcmd::tempoReceiptSlot;
    if (tempo) add(tempo->valid, tempo->o.root, "tempo_edit");
    const auto* sig = wr::tcmd::sigReceiptSlot;
    if (sig) add(sig->valid, sig->o.root, "time_signature_edit");
    if (wr::pr::rip::pending) add(true, wr::pr::rip::pending->root, "render_in_place_pending");
    add(wr::pr::phrasePending(), wr::pr::phraseScope.root, "phrase_render");
    add(host16_insert_move::receiptOpen, host16_insert_move::receiptRoot, "insert_slot_move");
    add(host16_plugin_select::receiptOpen, host16_plugin_select::receiptRoot, "scoped_suppress_editor_load");
    add(host16_instrument_state::receiptOpen, host16_instrument_state::receiptRoot, "instrument_preset_state");
    fputc(']',f);
}
// R18-C: mixer value writes (default OFF; one rung above write level 1; routed through writeOwns / writeDispatch).
namespace wr { static bool laneOpen(const char* op); }   // host16/lane_rows.inc
namespace md {   // host16/host16_modulators.inc: Cubase's modulation service, whether a modulator load is served, the open steps
static uintptr_t iservice(const char*& why); static bool slotRouteOpen(); static int openScopes(int64_t& channel);
static constexpr const char kStepsUnread[] = "open_modulation_steps_unreadable(this bridge could not read how many modulation steps Cubase has open; that is its own reading, not an answer of Cubase; nothing was sent)";
}
#include "host16/host16_mixer_write.inc"
// Included inside host16_read_chain after mr and mw. No target is supplied by this file.
namespace mw { namespace p4 { namespace map386 {

struct BindMatch433 {
    bool ready() const {
        return state.exactIdentity && state.report.passed && !state.hostFault &&
               rc::imageClass(state.report.image,state.base+0x1b26990)==rc::AddressClass::ImageCode;
    }
    bool matches(uintptr_t visual,uintptr_t member,bool onNote,bool any) const {
        using Fn=bool(__fastcall*)(void*,void*,bool,bool);
        return reinterpret_cast<Fn>(state.base+0x1b26990)(
            reinterpret_cast<void*>(visual),reinterpret_cast<void*>(member),onNote,any);
    }
};

} } }

namespace mr { namespace score402 {
namespace am433 = mw::p4::map386;

// Only the observed path to this Part, including folders. Selectors never
// supply memory to this path. The note event and the Part must still agree.
static bool part433(uintptr_t root,const DirPart& part,const PartRead& page) {
    uintptr_t owner=0, data=0;
    return root>cg::kRootInPrimary && dir.rootPrimary==root-cg::kRootInPrimary &&
        page.data && part.data==page.data && part.pe+mdp::kGeneric==page.id &&
        boundsPath200(dir,part,nullptr) && isPartEvent(part.pe) &&
        rdv(part.pe+kOwner,owner) && owner==part.list && rdv(part.pe+kPeData,data) && data==page.data;
}

static bool capture433(const Row& row,const MRow& note,uintptr_t data,Members433& members) {
    if (note.kind!=mt::Note || note.id!=row.id || note.at+mdp::kGeneric!=row.id ||
        !unchanged(note,data,note.previous,note.next,false)) return false;
    Row fresh{};
    bool present=false;
    return !scan(note.at,fresh,present,&members) && present && fresh.n==row.n &&
        fresh.carrier==row.carrier && fresh.witness==row.witness &&
        !memcmp(fresh.tags,row.tags,sizeof(row.tags));
}

static bool captureDirection438(const Row& row,const OtherScore302& event,
                                const PartRead& page,Members433& members) {
    if (row.isNote || row.id!=event.at+mdp::kGeneric || row.scoreType!=event.type ||
        row.tick!=page.clock.at(event.local) || row.muted!=((event.flags&2u)!=0) ||
        !sameOtherScore302(event,page.data)) return false;
    Row fresh{};
    bool present=false;
    return !scan(event.at,fresh,present,&members) && present && fresh.n==row.n &&
        fresh.carrier==row.carrier && fresh.witness==row.witness &&
        !memcmp(fresh.tags,row.tags,sizeof(row.tags));
}

static const char* associate433(uintptr_t root,const DirPart& part,const PartRead& page,Matches433& out) {
    const auto& frame=page.span402;
    if (frame.why || !frame.count || frame.first>used || frame.count>used-frame.first) return nullptr;
    for (size_t i=0;i<frame.count && !(out.note438 && out.direction438);++i) {
        const auto& row=rows[frame.first+i];
        if (row.why) continue;
        for (unsigned j=0;j<row.n;++j) if (row.tags[j]>=firstSymbol424) {
            if (row.isNote) out.note438=true;
            else out.direction438=true;
            break;
        }
    }
    if (!out.note438 && !out.direction438) return nullptr;
    out.requested=true;
    if (!part433(root,part,page)) return "score_part_changed";
    mw::TrackMixScope path{};
    path.root=root;
    unsigned t=part.track;
    for (;;) {
        if (t>=dir.trackCount || t>=kMaxTracks || path.depth>=tr::kMaxDepth)
            return "score_track_path_unavailable";
        const auto& owner=dir.tracks[t];
        path.refs[path.depth++]=owner.node+mdp::kGeneric;
        if (owner.parent==kMaxTracks) break;
        if (owner.parent>=t) return "score_track_path_changed";
        t=owner.parent;
    }
    std::reverse(path.refs,path.refs+path.depth);
    am433::Frame start,finish;
    am433::Detail391 first,last;
    if (const auto why=am433::snapshot(path,start)) return why;
    if (path.nodes[path.depth-1]!=dir.tracks[part.track].node) return "score_track_changed";
    if (start.link!="typed_track_map_name" || start.project!="same_object_once")
        return "track_map_not_observed";
    am433::read391(start,first);
    if (!first.ordinal || !first.artIssue.empty()) return "articulation_list_unavailable";
    if (const auto why=hostCallRefusal()) return why;
    am433::BindMatch433 adapter{};
    if (!adapter.ready()) return "articulation_match_unavailable";
    out.mapName=start.name.text;
    out.pool=static_cast<unsigned>(first.ordinal);
    // Input ScAr records and MIDI rows are already in event order. Match a
    // live note owner by exact ID, never by pitch or tick, even for unisons.
    unsigned cursor=0,scoreCursor438=0;
    for (size_t i=0;i<frame.count;++i) {
        const auto& row=rows[frame.first+i];
        if (row.why) continue;
        bool symbol=false;
        for (unsigned j=0;j<row.n;++j) if (row.tags[j]>=firstSymbol424) symbol=true;
        if (!symbol) continue;
        const MRow* note438=nullptr;
        const OtherScore302* independent438=nullptr;
        if (row.isNote) {
            while (cursor<page.count && midiRows()[page.firstRow+cursor].id!=row.id) ++cursor;
            if (cursor==page.count) return "score_note_changed";
            note438=&midiRows()[page.firstRow+cursor++];
        } else {
            while (scoreCursor438<page.nonLyric302 &&
                   otherScoreRows302[scoreCursor438].at+mdp::kGeneric!=row.id) ++scoreCursor438;
            if (scoreCursor438==page.nonLyric302) return "score_event_changed";
            independent438=&otherScoreRows302[scoreCursor438++];
        }
        auto capture438=[&](Members433& slots438) {
            return row.isNote?capture433(row,*note438,page.data,slots438):
                              captureDirection438(row,*independent438,page,slots438);
        };
        Members433 before{},after{};
        if (!capture438(before)) return "score_attributes_changed";
        for (unsigned j=0;j<row.n;++j) {
            if (row.tags[j]<firstSymbol424) continue;
            if (j>=mf::kMaxScoreAttribs) return "ScAr_member_out_of_range";
            const auto member=before.slots[j];
            if (!member) return "score_member_unavailable";
            Hit433 hit{};
            hit.note=row.id; hit.index=j; hit.tag=row.tags[j];
            for (size_t k=0;k<first.articulations.size();++k) {
                const auto& art=first.articulations[k];
                if (!art.typed430 || !art.kindRead430 || art.kind>1) {
                    hit.incomplete=true;
                    break;
                }
                if (art.kind!=(row.isNote?0:1)) continue;
                suspendNativeRegionCache();
                ++state.hostCalls;
                if (!adapter.matches(art.visual,member,row.isNote,true)) continue;
                hit.ordinal=static_cast<unsigned>(k+1);
                if (art.title.ok && !art.title.text.empty()) hit.name=art.title.text;
                else if (art.abbreviation.ok) hit.name=art.abbreviation.text;
                break; // first match in the actual map, including duplicate slot names
            }
            (row.isNote?out.hits:out.directions438).push_back(std::move(hit));
        }
        if (!capture438(after) || memcmp(before.slots,after.slots,sizeof(before.slots)))
            return "score_attributes_changed";
    }
    if (!part433(root,part,page)) return "score_part_changed";
    if (const auto why=am433::snapshot(path,finish)) return why;
    am433::read391(finish,last);
    return start==finish && first==last?nullptr:"score_track_map_changed";
}
} } // namespace mr::score402

// R19-N1: track modulators (level-0 reads; the modulation rung, default OFF; writes refused by name). Routed by writeOwns.
// P433. Only the current MIDI Part, selected explicitly. No directions, CC or keyboard emulation.
namespace wr { namespace note433 {
namespace am = ::host16_read_chain::mw::p4::map386;
namespace symbols = ::host16_read_chain::mr::score402;
struct Plan {
    uintptr_t id=0, existing=0;
    unsigned ordinal=0, row=0;
    bool enabled=false,before=false,observed=false,after=false;
    std::string text;
    uint64_t witness=0;
    mr::OtherScore302 header439{};
    double tick439=0,from439=0,actual439=0,local439=0;
    bool changed439=false,create441=false;
};
struct Work433 {
std::vector<Plan> jobs;
am::Frame bound;
am::Detail391 visuals;
size_t effective=0;
// Inside Work433. Only independent, non-lyric MScoreEvents from this Part's
// current typed capture. A client ID is compared to a captured key, never cast.
bool directions439=false;
mr::ScoreFrame305* scores439(unsigned which) const {
    return directions439?&scoreCapture305[which]:nullptr;
}
static bool locate439(const PartFrame& pf,const mr::ScorePoint305& point,
                      mr::OtherScore302& event) {
    event.at=point.at;
    event.local=point.local;
    event.type=point.type;
    return event.type!=mr::mf::kLyricType && mr::heapObject(event.at) &&
        rdv(event.at+mr::kPrev,event.previous) && rdv(event.at+mr::kNext,event.next) &&
        rdv(event.at+mr::mf::kEvFlagsWord,event.flags) && ((event.flags&2u)!=0)==point.muted &&
        mr::sameOtherScore302(event,pf.data);
}
static bool same439(const Plan& q,const PartFrame& pf) {
    symbols::Row row{};
    bool present=false;
    return mr::sameOtherScore302(q.header439,pf.data) &&
           !symbols::scan(q.header439.at,row,present) && present && row.witness==q.witness;
}
const char* identify439(Plan& q,const PartFrame& pf,const mr::ScorePoint305& point) {
    if (!locate439(pf,point,q.header439)) return "direction_event_changed";
    symbols::Row row{};
    symbols::Members433 members{};
    bool present=false;
    if (const auto reason=symbols::scan(point.at,row,present,&members)) return reason;
    // Moving or deleting the entire event would act on other marks as well.
    if (!present || row.n!=1 || row.tags[0]<symbols::firstSymbol424 || !members.slots[0])
        return "expected_one_independent_direction_symbol";
    am::BindMatch433 api;
    if (!api.ready()) return "articulation_match_unavailable";
    for (size_t j=0;j<visuals.articulations.size();++j) {
        const auto& art=visuals.articulations[j];
        if (!art.typed430 || !art.kindRead430 || art.kind>1) return "articulation_type_unavailable";
        if (art.kind!=1) continue;
        suspendNativeRegionCache(); wcall();
        if (!api.matches(art.visual,members.slots[0],false,true)) continue;
        q.ordinal=static_cast<unsigned>(j+1);
        break;
    }
    if (!q.ordinal) return "score_event_is_not_a_mapped_direction";
    q.witness=row.witness;
    q.before=true;
    q.from439=q.actual439=pf.clock.at(point.local);
    if (!std::isfinite(q.from439) || !same439(q,pf)) return "direction_event_changed";
    q.changed439=!q.enabled || !pf.clock.asks(q.tick439-pf.origin,point.local);
    if (q.changed439) ++effective;
    return nullptr;
}
const char* directionsPlan439(const PartFrame& pf,bool after,size_t& failed) {
    const auto& snap=*scores439(after?1:0);
    if (!snap.complete || snap.count!=pf.siblings303.count || snap.count>snap.rows.size())
        return "direction_event_list_not_read";
    std::unordered_map<uintptr_t,unsigned> index;
    for (unsigned j=0;j<snap.count;++j)
        if (!index.emplace(snap.rows[j].at+mr::mdp::kGeneric,j).second)
            return "ambiguous_score_event_id";
    for (size_t k=0;k<jobs.size();++k) {
        failed=k;
        auto& q=jobs[k];
        if (q.create441) {
            if (!after) {
                if (const auto why=slot(q)) return why;
                q.changed439=true;
                creating441=true;
                ++effective;
            } else {
                const auto at=index.find(q.id);
                if (at==index.end()) return "new_direction_not_in_part";
                if (const auto why=observeNew441(q,pf,snap.rows[at->second])) return why;
                index.erase(at);
            }
            continue;
        }
        const auto it=index.find(q.id);
        if (!after) {
            if (it==index.end()) return "direction_not_in_part_or_duplicate_id";
            if (const auto why=identify439(q,pf,snap.rows[it->second])) return why;
            index.erase(it);
        } else {
            q.after=it!=index.end();
            if (q.after!=q.enabled) return "direction_presence_not_observed";
            if (q.after) {
                const auto& point=snap.rows[it->second];
                mr::OtherScore302 header{};
                symbols::Row r{};
                bool present=false;
                if (point.type!=q.header439.type || !locate439(pf,point,header) ||
                    symbols::scan(point.at,r,present) || !present || r.witness!=q.witness)
                    return "direction_symbol_changed";
                q.actual439=pf.clock.at(point.local);
                if (!std::isfinite(q.actual439) ||
                    (q.changed439 && std::fabs(point.local-q.local439)>
                        (pf.clock.periodic?1e-9/pf.clock.period:wc::kTickNoise)) ||
                    (!q.changed439 && !pf.clock.asks(q.tick439-pf.origin,point.local)))
                    return "direction_time_not_observed";
                q.changed439=point.local!=q.header439.local;
            }
            q.observed=true;
        }
    }
    failed=jobs.size();
    return nullptr;
}
// Only the already reviewed shared generic event implementation, at the
// very same slot, code target and body as both Note and CC on this build.
static uintptr_t start439(uintptr_t id) {
    const auto* note=wentry("w.note.setStart");
    const auto* cc=wentry("w.cc.setStart");
    if (!note || !cc || note->thisOffset!=mr::mdp::kGeneric || note->slot!=21 ||
        cc->thisOffset!=note->thisOffset || cc->slot!=note->slot ||
        note->targetRva!=cc->targetRva || note->bodyRva!=cc->bodyRva ||
        note->bodyFnv!=cc->bodyFnv || !objectAddressOk(id)) return 0;
    auto row=*note;
    row.id="direction.sameStart439";
    row.vtableRva=mr::mf::kScoreEventVt32;
    row.rttiClass=mr::mf::kScoreEventClass;
    return cg::check(state.report.image,state.base,id,&row,true,Reader{}).ok?
           state.base+row.targetRva:0;
}
// Inside Work433. Create a direction from this track's active mapping. The
// freshly generated text symbol is not taken from the old score event.
pr::registry440::Source441 scoreSource441{};
std::set<uintptr_t> own441;
release381::End tail441{};
bool creating441=false;
static bool bare441(uintptr_t event,uint8_t expected) {
    uint8_t type=0;
    symbols::Row r{};
    bool present=false;
    uint32_t flags=0;
    return mr::scoreKind302(event,type) && type==expected &&
           rdv(event+mr::mf::kEvFlagsWord,flags) && !(flags&2u) &&
           !symbols::scan(event,r,present) && !present;
}
bool makeDirection441(Plan& q,const MidiBoundary& b,midi_time::Map& clock) {
    namespace reg=pr::registry440;
    if (!b.current()) return false;
    if (!clock.context) {
        clock.context=reinterpret_cast<void*>(b.context-0xe0);
        clock.toNative=midi_time::gate("g.time.toNative");
        clock.toSeconds=midi_time::gate("g.time.toSeconds");
        if (!clock.toNative || !clock.toSeconds) return b.refuse("part_time_converter_call_gate_refused");
    }
    q.local439=b.part.clock.periodic?clock.native(tbr::toSeconds(q.tick439)):q.tick439-b.part.origin;
    double seconds=0;
    if (!std::isfinite(q.local439) || !clock.nearest(q.local439,seconds) || !std::isfinite(seconds))
        return b.refuse("direction_time_not_representable");
    const auto& art=visuals.articulations[q.ordinal-1];
    const auto mk=state.base+0x1b522c0;
    const auto ctor=state.base+0x1ef3ec0;
    const auto add=wtarget(b.aggregate,"w.agg.add");
    am::BindMatch433 matcher{};
    if (!b.current() || !add || !matcher.ready() || !art.typed430 || !art.kindRead430 || art.kind!=1 ||
        !am::role(art.visual,0,0x428a8c0,".?AVUSlotVisuals@Steinberg@@") ||
        rc::imageClass(state.report.image,ctor)!=rc::AddressClass::ImageCode ||
        rc::imageClass(state.report.image,mk)!=rc::AddressClass::ImageCode)
        return b.refuse("direction_visual_or_add_unavailable");
    // New detached MScoreEvent, no aliases to a live row or a prior insertion.
    reg::Fresh441 fresh{};
    if (const auto why=reg::acquire441(b.root,b.epoch,scoreSource441,fresh)) return b.refuse(why);
    const auto event=fresh.object;
    if (event==b.part.partEvent || event==b.part.data || !own441.insert(event).second)
        return artq433::unowned433("direction_factory_aliased_object");
    auto cancel=[&](const char* why) {
        return reg::dropScore441(fresh)?b.refuse(why):b.refuse("direction_release_unverified");
    };
    q.id=event+mr::mdp::kGeneric;
    const auto fn=start439(q.id);
    const setter_guard::Fresh lease{event,b.aggregate};
    if (!fn || !b.current() || !reg::valid441(fresh,2,1) ||
        !bare441(event,0) || !setter_guard::allowed(event,b.context,0,lease))
        return cancel("direction_factory_defaults_unavailable");
    // P438 geometry and P439 live frame, only the validated score type.
    // The same detached-initialization rule as a time signature. Never write
    // a field on an attached, previously existing, shared or queued object.
    constexpr uint8_t type441=3;
    if (type441!=0)
        memcpy(reinterpret_cast<void*>(event+mr::mf::kScoreType),&type441,sizeof(type441));
    if (!bare441(event,type441) || !setter_guard::allowed(event,b.context,0,lease))
        return cancel("direction_type_unavailable");
    suspendNativeRegionCache();
    run.lastResult=reinterpret_cast<SetTime>(callAddress(fn))(
        reinterpret_cast<void*>(q.id),reinterpret_cast<void*>(b.context),seconds,nullptr);
    wcall(); ++run.calls;
    double actual=0;
    if (run.lastResult!=0 || !b.current() || !reg::valid441(fresh,2,1) ||
        !bare441(event,type441) || !rdv(event+mr::mf::kScoreStart,actual) || !std::isfinite(actual) ||
        std::fabs(actual-q.local439)>(b.part.clock.periodic?1e-9/b.part.clock.period:wc::kTickNoise))
        return cancel("direction_detached_time_unverified");
    release381::End prior{};
    if (!release381::readEnd(b.aggregate,prior) || !setter_guard::allowed(event,0,0,lease) ||
        wtarget(b.aggregate,"w.agg.add")!=add) return cancel("direction_add_target_changed");
    // Same IMidiEvent view (+64) as the established native Note/CC Add.
    suspendNativeRegionCache();
    run.lastResult=reinterpret_cast<AddRemoveFn>(callAddress(add))(
        reinterpret_cast<void*>(b.aggregate),reinterpret_cast<void*>(b.context),
        reinterpret_cast<void*>(event+64));
    wcall(); ++run.calls;
    if (run.lastResult!=0) return cancel("host_direction_add_rejected");
    ++run.ledger.eventsAdded;
    fresh={}; // The aggregate owns this reference from this point.
    auto& tail=artq433::stats.tail;
    if (!b.current() || !release381::readEnd(b.aggregate,tail) || !tail.macro ||
        (prior.macro && prior.macro!=tail.macro) || tail.count<=prior.count ||
        !artq433::pending441(event) || !bare441(event,type441) || !stillBound(b.root,b.part))
        return b.refuse("direction_insertion_not_staged");
    using Make=void*(__fastcall*)(void*);
    if (!b.current() || !am::role(art.visual,0,0x428a8c0,".?AVUSlotVisuals@Steinberg@@"))
        return b.refuse("direction_map_changed");
    suspendNativeRegionCache(); wcall(); ++run.calls;
    const auto attr=reinterpret_cast<uintptr_t>(reinterpret_cast<Make>(mk)(reinterpret_cast<void*>(art.visual)));
    if (!attr) return b.refuse("mapped_direction_has_no_symbol");
    const auto* symbol=artq433::symbol433(attr);
    uint32_t refs=0;
    if (!symbol || attr==event || attr==art.visual || !artq433::references433(attr,refs) || refs!=1 ||
        artq433::owned433.at(attr)>=0)
        return artq433::unowned433("direction_visual_reference_unverified");
    const auto release=artq433::releaseTarget433(attr,symbol->key,symbol->name);
    if (!release) return artq433::unowned433("direction_visual_release_unverified");
    const bool text=symbol==&symbols::roles[symbols::firstSymbol424+1];
    bool valid=false;
    if (text && b.current() && am::role(art.visual,0,0x428a8c0,".?AVUSlotVisuals@Steinberg@@")) {
        suspendNativeRegionCache(); wcall(); ++run.calls;
        valid=matcher.matches(art.visual,attr,false,true);
    }
    if (!valid || !artq433::pending441(event)) {
        if (artq433::symbol433(attr)!=symbol || !artq433::references433(attr,refs) || refs!=1 ||
            artq433::releaseTarget433(attr,symbol->key,symbol->name)!=release)
            return artq433::unowned433("direction_visual_reference_changed");
        artq433::drop433(attr,release);
        return b.refuse(text?"generated_direction_match_failed":"direction_needs_text_technique");
    }
    return artq433::push441(b,nullptr,event,attr,true,artq433::Method{ctor,64},true);
}
const char* observeNew441(Plan& q,const PartFrame& pf,const mr::ScorePoint305& point) {
    symbols::Members433 members{};
    mr::OtherScore302 header{};
    symbols::Row row{};
    bool present=false;
    if (point.type!=3 || point.muted || !locate439(pf,point,header) ||
        symbols::scan(point.at,row,present,&members) || !present || row.n!=1 || row.carrier!=2 ||
        row.tags[0]!=symbols::firstSymbol424+1 || !members.slots[0])
        return "new_direction_score_member_unavailable";
    q.actual439=pf.clock.at(point.local);
    if (!std::isfinite(q.actual439) || std::fabs(point.local-q.local439)>
        (pf.clock.periodic?1e-9/pf.clock.period:wc::kTickNoise)) return "direction_time_not_observed";
    const auto& art=visuals.articulations[q.ordinal-1];
    am::BindMatch433 matcher{};
    if (!matcher.ready() || !am::role(art.visual,0,0x428a8c0,".?AVUSlotVisuals@Steinberg@@"))
        return "new_direction_map_unavailable";
    suspendNativeRegionCache(); wcall();
    if (!matcher.matches(art.visual,members.slots[0],false,true))
        return "new_direction_technique_not_observed";
    q.header439=header; q.witness=row.witness;
    if (!same439(q,pf)) return "new_direction_changed";
    q.observed=q.after=q.changed439=true;
    return nullptr;
}

bool stageDirections439(const MidiBoundary& b,bool final) {
    midi_time::Map clock;
    if (!final && creating441) {
        if (const auto why=pr::registry440::resolve441(2,scoreSource441)) return b.refuse(why);
        if (!artq433::begin(b)) return false;
    }
    for (size_t k=0;k<jobs.size();++k) {
        auto& q=jobs[k];
        run.failedRow=static_cast<unsigned>(k); run.insideRow=true;
        if (q.create441) {
            if (!final && !makeDirection441(q,b,clock)) return false;
            if (final && (!q.id || !artq433::pending441(q.id-mr::mdp::kGeneric)))
                return b.refuse("new_direction_owner_changed");
            run.insideRow=false;
            continue;
        }
        if (!same439(q,b.part)) return b.refuse("direction_changed_before_submit");
        if (!final && q.changed439) {
            if (!b.current()) return false;
            auto* agg=reinterpret_cast<void*>(b.aggregate);
            auto* ctx=reinterpret_cast<void*>(b.context);
            auto* event=reinterpret_cast<void*>(q.id);
            if (!q.enabled) {
                const auto remove=wtarget(b.aggregate,"w.agg.remove");
                if (!remove) return b.refuse("direction_remove_unavailable");
                run.lastResult=reinterpret_cast<AddRemoveFn>(callAddress(remove))(agg,ctx,event);
                wcall(); ++run.calls;
                if (run.lastResult!=0) return b.refuse("host_remove_rejected");
            } else {
                if (!clock.context) {
                    clock.context=reinterpret_cast<void*>(b.context-0xe0);
                    clock.toNative=midi_time::gate("g.time.toNative");
                    clock.toSeconds=midi_time::gate("g.time.toSeconds");
                    if (!clock.toNative || !clock.toSeconds)
                        return b.refuse("part_time_converter_call_gate_refused");
                }
                q.local439=b.part.clock.periodic?clock.native(tbr::toSeconds(q.tick439)):q.tick439-b.part.origin;
                double seconds=0;
                if (!std::isfinite(q.local439) || !clock.nearest(q.local439,seconds) || !std::isfinite(seconds))
                    return b.refuse("direction_time_not_representable");
                if (!b.current() || !same439(q,b.part) ||
                    !setter_guard::allowed(q.header439.at,b.context,b.aggregate,{}))
                    return b.refuse("direction_changed_before_move");
                const auto start=start439(q.id);
                if (!start) return b.refuse("direction_does_not_share_midi_start_method");
                run.lastResult=reinterpret_cast<SetTime>(callAddress(start))(event,ctx,seconds,agg);
                wcall(); ++run.calls;
                if (run.lastResult!=0) return b.refuse("host_time_setter_rejected");
            }
        }
        run.insideRow=false;
    }
    if (creating441) {
        const auto& st=artq433::stats;
        release381::End seen{};
        if (!b.current() || !release381::readEnd(b.aggregate,seen) || !seen.macro ||
            seen.count<=0 || st.made!=st.returned || st.added!=own441.size())
            return b.refuse("direction_batch_unavailable");
        if (!final) tail441=seen;
        else if (tail441.macro!=seen.macro || tail441.head!=seen.head ||
                 tail441.tail!=seen.tail || tail441.count!=seen.count)
            return b.refuse("direction_batch_changed");
    }
    return true;
}

const char* parse(const char* args,EditReq& e) {
    static const char* const keys[]={"part","expected_root","symbols"};
    e={}; jobs.clear(); bound={}; visuals={}; effective=0;
    uint64_t part=0, root=0;
    if (!args || !wc::onlyKeys(args,keys,3) || !argHex(args,"part",part) ||
        !argHex(args,"expected_root",root) || !root || !part) return "part_and_expected_root_required";
    e.part=part; e.root=root;
    const char* cursor=nullptr; size_t length=0; int seen=0;
    if (!wc::sectionValue(args,"symbols",cursor,length,seen) || seen!=1 || !length ||
        cursor[length-1]==';') return "note_articulations_required";
    const auto* end=cursor+length;
    while (cursor<end) {
        Plan item;
        const auto* start=cursor;
        while (cursor<end && *cursor!=',') ++cursor;
        uint64_t note=0;
        if (end-cursor<5 || !wc::parseHex64(start,size_t(cursor-start),note) || (note && note<=32) ||
            (cursor[1]!='0' && cursor[1]!='1') || cursor[2]!=',') return "invalid_articulation_note_or_value";
        item.id=note; item.enabled=cursor[1]=='1'; cursor+=3;
        const auto* label=cursor;
        while (cursor<end && *cursor!=';') ++cursor;
        if (cursor-label<2) return "articulation_name_or_ordinal_required";
        if (*label=='a') {
            const auto* tick=++label;
            while (label<cursor && *label!='/') ++label;
            if (item.id || !item.enabled || cursor-label<3 ||
                !wc::parseTick(tick,size_t(label-tick),false,item.tick439))
                return "invalid_new_direction";
            ++label;
            if (*label!='n' && *label!='i') return "direction_slot_required";
            item.create441=true;
        } else if (!item.id) return "event_id_required";
        const bool dir439=item.create441 || *label=='d' || *label=='t';
        if (!jobs.empty() && directions439!=dir439) return "cannot_mix_directions_and_note_attributes";
        directions439=dir439;
        if (*label=='d') {
            if (item.enabled || cursor-label!=2 || label[1]!='0') return "invalid_direction_delete";
        } else if (*label=='t') {
            if (!item.enabled || !wc::parseTick(label+1,size_t(cursor-label-1),false,item.tick439))
                return "invalid_direction_project_tick";
        } else if (*label=='i') {
            long long k=0;
            if (!wc::parseInt(label+1,size_t(cursor-label-1),1,UINT32_MAX,k)) return "invalid_articulation_ordinal";
            item.ordinal=static_cast<unsigned>(k);
        } else if (*label=='n') {
            if ((cursor-label-1)%2) return "invalid_articulation_name";
            for (auto p=label+1;p<cursor;p+=2) {
                uint64_t value=0;
                if (!wc::parseHex64(p,2,value) || !value) return "invalid_articulation_name";
                item.text.push_back(static_cast<char>(value));
            }
        } else return "articulation_name_or_ordinal_required";
        jobs.push_back(std::move(item));
        if (cursor<end) ++cursor;
    }
    e.count=jobs.size();
    return e.count?nullptr:"note_articulations_required";
}
static const char* bindMap(uintptr_t root,const PartFrame& pf,am::Frame& f,am::Detail391& d) {
    if (!pf.ok || !pf.binding.track || root<=cg::kRootInPrimary) return "articulation_track_required";
    const auto* cls=mr::dirClass(pf.binding.track);
    if (!cls) return "articulation_track_changed";
    f.instrument=!strcmp(cls->rtti,".?AVMInstrumentTrackEvent@Steinberg@@");
    if ((!f.instrument && strcmp(cls->rtti,".?AVMMidiTrackEvent@Steinberg@@")) ||
        !rdv(pf.binding.track+mr::mdp::kData,f.data) ||
        !am::role(f.data,0,f.instrument?0x4272ae8:0x43dcb38,
                   f.instrument?".?AVMInstrumentTrack@Steinberg@@":".?AVMMidiTrack@Steinberg@@"))
        return "articulation_requires_midi_or_instrument_track";
    f.link=am::readLink(f);
    if (f.link!="typed_track_map_name") return "no_active_expression_map_observed";
    f.project=am::poolOf(root-cg::kRootInPrimary,f);
    if (f.project!="same_object_once") return "track_map_not_in_project";
    am::read391(f,d);
    if (d.artIssue.size() || !d.ordinal) return "track_articulations_unavailable";
    return nullptr;
}
bool stillBound(uintptr_t root,const PartFrame& pf) {
    am::Frame f;
    am::Detail391 d;
    return !bindMap(root,pf,f,d) && f==bound && d==visuals;
}
static bool equalLabel(const std::string& l,const std::string& r) {
    if (l.size()!=r.size()) return false;
    auto fold=[](unsigned char c){return c>='A'&&c<='Z'?int(c)+32:int(c);};
    for (size_t j=0;j<l.size();++j) if (fold(l[j])!=fold(r[j])) return false;
    return true;
}
const char* slot(Plan& q) {
    if (!q.ordinal) for(size_t k=0;k<visuals.articulations.size();++k) {
        const auto& art=visuals.articulations[k];
        if (!art.typed430 || !((art.title.ok && equalLabel(q.text,art.title.text)) ||
                                (art.abbreviation.ok && equalLabel(q.text,art.abbreviation.text)))) continue;
        if (q.ordinal) return "ambiguous_articulation_use_map_ordinal";
        q.ordinal=unsigned(k+1);
    }
    if (!q.ordinal || q.ordinal>visuals.articulations.size()) return "articulation_not_in_track_map";
    const auto& art=visuals.articulations[q.ordinal-1];
    if (!art.typed430 || !art.kindRead430 || art.kind>1) return "articulation_type_unavailable";
    if (q.create441 && art.kind!=1) return "requested_technique_is_not_a_direction";
    if (!q.create441 && art.kind) return "direction_is_not_a_note_attribute";
    return nullptr;
}
const char* get(const mr::MRow& note,Plan& q,bool after) {
    symbols::Row row{};
    symbols::Members433 m{};
    bool present=false;
    if (const char* why=symbols::scan(note.at,row,present,&m)) return why;
    const auto& art=visuals.articulations[q.ordinal-1];
    am::BindMatch433 api;
    if (!api.ready()) return "articulation_match_unavailable";
    uintptr_t matched=0;
    for (unsigned i=0;i<row.n;++i) if (row.tags[i]>=symbols::firstSymbol424) {
        if (i>=mr::mf::kMaxScoreAttribs || !m.slots[i]) return "score_member_unavailable";
        suspendNativeRegionCache(); wcall();
        if (!api.matches(art.visual,m.slots[i],true,true)) continue;
        if (matched && !q.enabled) return "multiple_identical_attributes_on_note";
        matched=m.slots[i];
    }
    if (after) { q.observed=true; q.after=matched!=0; }
    else { q.witness=row.witness; q.existing=matched; q.before=matched!=0; }
    return nullptr;
}
const char* readPlan(const EditReq& e,bool after,size_t& failed) {
    const auto& pf=frames[after?1:0];
    const auto& values=frameRows[after?1:0];
    if (!pf.ok || pf.count>values.size()) return "articulation_part_unavailable";
    if (!after) {
        if (const auto why=bindMap(e.root,pf,bound,visuals)) return why;
    } else if (!stillBound(e.root,pf)) return "track_map_changed";
    if (directions439) return directionsPlan439(pf,after,failed);
    std::unordered_map<uintptr_t,unsigned> rows;
    for (unsigned j=0;j<pf.count;++j) if (values[j].kind==mr::mt::Note) rows.emplace(values[j].id,j);
    std::set<std::pair<uintptr_t,unsigned>> unique;
    for (size_t k=0;k<jobs.size();++k) {
        failed=k;
        auto& q=jobs[k];
        const auto row=rows.find(q.id);
        if (row==rows.end()) return "articulation_note_not_in_part";
        const auto& note=values[row->second];
        if (!midiLocalEvent(note,pf) || !ne275::matches275(note,q.id)) return "articulation_note_changed";
        if (!after) {
            q.row=row->second;
            if (const auto why=slot(q)) return why;
            if (!unique.emplace(q.id,q.ordinal).second) return "same_note_and_articulation_twice";
        }
        if (const auto why=get(note,q,after)) return why;
        if (!after && q.enabled!=q.before) ++effective;
    }
    failed=jobs.size();
    return nullptr;
}
static bool stableNote(const MidiBoundary& b,const Plan& q) {
    const auto& note=frameRows[0][q.row];
    symbols::Row row{};
    bool present=false;
    return b.current(&note) && !symbols::scan(note.at,row,present) && row.witness==q.witness;
}
bool stage(const MidiBoundary& b,size_t count,bool final) {
    if (!count || count!=effective || !stillBound(b.root,b.part)) return b.refuse("track_map_changed_before_submit");
    if (directions439) return stageDirections439(b,final);
    if (final) {
        for (const auto& q:jobs) if (!stableNote(b,q)) return b.refuse("note_changed_before_submit");
        return artq433::ready(b);
    }
    if (!artq433::begin(b)) return false;
    for (size_t k=0;k<jobs.size();++k) {
        const auto& q=jobs[k];
        if (q.enabled==q.before) continue;
        run.failedRow=unsigned(k); run.insideRow=true;
        const auto& note=frameRows[0][q.row];
        const auto& art=visuals.articulations[q.ordinal-1];
        if (!stableNote(b,q)) return b.refuse("note_changed_before_articulation");
        const auto ctor=state.base+(q.enabled?0x1ef3ec0:0x1ef4080);
        if (rc::imageClass(state.report.image,ctor)!=rc::AddressClass::ImageCode)
            return b.refuse("articulation_command_unavailable");
        uintptr_t attr=q.existing;
        if (q.enabled) {
            const auto mk=state.base+0x1b522c0;
            if (rc::imageClass(state.report.image,mk)!=rc::AddressClass::ImageCode ||
                !am::role(art.visual,0,0x428a8c0,".?AVUSlotVisuals@Steinberg@@"))
                return b.refuse("articulation_visual_unavailable");
            using Make=void*(__fastcall*)(void*);
            suspendNativeRegionCache(); wcall(); ++run.calls;
            attr=reinterpret_cast<uintptr_t>(reinterpret_cast<Make>(mk)(reinterpret_cast<void*>(art.visual)));
            if (!attr) return b.refuse("articulation_symbol_not_created");
        }
        if (!artq433::push(b,note,attr,q.enabled,artq433::Method{ctor,64},q.enabled)) return false;
        run.insideRow=false;
    }
    return true;
}

void apply(FILE* f,const char* op) {
    if (!editsConfirmed()) return refuseWrite(f,host16_write_confirm::kEditUnconfirmedReason);
    if (!needLevel(f,4)) return;
    static EditReq e;
    if (const auto why=parse(argsOf(op),e)) return refuseWrite(f,why);
    if (const auto why=hostCallRefusal()) return refuseWrite(f,why);
    gateLogReset();
    static Registry g; static History h; static TransportMemory t;
    if (!guardedRegistry(g) || g.activeRoot!=e.root) return refuseWrite(f,"expected_root_is_not_the_active_project");
    if (!guardedTransportMemory(t,e.root)) return refuseWrite(f,"transport_memory_unavailable");
    tbr::resetTimeBase();
    for (auto& r:frameRows) r.restart();
    mr::midiRows().restart(); mr::restartCohorts();
    if (!guardedPart(frames[0],frameRows[0],e.part,g,true,true,scores439(0))) return refuseWrite(f,frames[0].error);
    if (!guardedHistory(h,e.root) || !h.countsComplete) return wbusy(f,"project_history_unavailable");
    if (const auto busy=userBusy(&t,&h,Take::Serve)) return wbusy(f,busy);
    if (const auto gate=editGateRefusal()) return refuseWrite(f,gate,gateResolver(gate));
    if (ws.receiptSerial==~0ull) return refuseWrite(f,"receipt_serial_exhausted");
    e.expectedHistory=h.token;
    e.expectedPart=frames[0].token;
    e.expectedTarget=mr::targetToken(frames[0].binding,frames[0].clock,frames[0].content);
    wchar_t label[96]={};
    const auto callsBefore=state.hostCalls;
    size_t failed=jobs.size();
    const char* why=nullptr;
    rc::resetInPlace(run); artq433::stats={};
    auto body=[&] {
        NativeRegionCacheScope regions;
        why=readPlan(e,false,failed);
        if (why || !effective) return;
        e.count=effective;
        wc::label(label,96,GetCurrentProcessId(),++ws.receiptSerial,e.count);
        // The shared MIDI engine calls this function synchronously during this operation.
        active=this;
        stageAndSubmit(e,frames[0],label,e.root,false,false,t,&h,forward);
        active=nullptr;
        why=run.why;
        if (why && run.insideRow) failed=run.failedRow;
    };
    if (!H16_GUARD(body,"host16_articulation_edit")) {
        state.hostFault=true; latch("w4_articulation","read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        fprintf(f,"\"ok\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"submitted\":%s,"
                  "\"result_unknown\":true,\"automatic_retry_allowed\":false,\"project_touched\":null,",jb(run.submitted));
        emitLedger(f); fputc('}',f); return;
    }
    if (!run.ledger.balanced()) keptObject("w4_articulation","edit_object_ledger_unbalanced");
    // P303 lyric and score siblings remain on the same list. Only on a failed
    // attempt, also establish that the targeted ScAr memberships did not change.
    bool intact=!state.hostFault && !state.latchedForGood() && run.ledger.balanced();
    if (!run.submitted && run.calls && intact) {
        static Registry restored;
        intact=guardedRegistry(restored) && restored.activeRoot==e.root &&
               guardedPart(frames[1],frameRows[1],e.part,restored,false,true,scores439(1)) &&
               framesEqualExact(frames[0],frameRows[0],frames[1],frameRows[1]);
        if (intact) {
            auto checkTargets=[&] {
                NativeRegionCacheScope regions;
                for (const auto& q:jobs) {
                    if (directions439) {
                        if (q.create441) continue;
                        const auto& now=*scores439(1);
                        if (!now.complete || now.count!=frames[1].siblings303.count) { intact=false; return; }
                        bool found=false;
                        for (unsigned j=0;j<now.count && !found;++j)
                            found=now.rows[j].at==q.header439.at;
                        if (!found || !same439(q,frames[1])) { intact=false; return; }
                        continue;
                    }
                    symbols::Row current{};
                    bool present=false;
                    if (q.row>=frames[1].count || frameRows[1][q.row].id!=q.id ||
                        symbols::scan(frameRows[1][q.row].at,current,present) ||
                        current.witness!=q.witness) { intact=false; return; }
                }
            };
            if (!H16_GUARD(checkTargets,"host16_score_members_after_refusal")) intact=false;
        }
    }
    intact=intact && !state.hostFault && !state.latchedForGood();
    const bool same=!why && !effective && !run.submitted;
    bool observed=same;
    bool owned=false, oneStep=false, inTake=false;
    if (same) for (auto& q:jobs) { q.observed=true; q.after=q.before; }
    if (run.submitted) {
        ++ws.editsSubmitted;
        static Registry live; static History after;
        const bool current=guardedRegistry(live) && live.activeRoot==e.root;
        const bool history=current && guardedHistory(after,e.root);
        oneStep=history && oneNewStep(h,after);
        owned=oneStep && fullLabel(after.top) && sameLabel(after.top,label);
        inTake=history && t.recording.value && after.busy;
        if (current && guardedPart(frames[1],frameRows[1],e.part,live,true,true,scores439(1)) &&
            frames[1].data==frames[0].data && frames[1].binding.track==frames[0].binding.track) {
            auto verify=[&](){
                NativeRegionCacheScope regions;
                const auto issue=readPlan(e,true,failed);
                if (issue) {why=issue; return;}
                for (size_t k=0;k<jobs.size();++k) if (!jobs[k].observed || jobs[k].after!=jobs[k].enabled) {
                    why="articulation_target_not_observed"; failed=k; return;
                }
                observed=true;
            };
            if (!H16_GUARD(verify,"host16_articulation_readback")) {
                state.hostFault=true; latch("w4_articulation","read_chain_guarded_fault_during_host_call");
                why="articulation_readback_fault";
            }
        }
        if (history) {
            fold16::confirmSubmit222(h,after,label,owned && observed && !inTake);
            if (owned && observed && !inTake) noteOwned(after);
        }
    }
    const bool ok=observed && !why && (same || run.submitted);
    wuse();
    fprintf(f,"\"ok\":%s,\"submitted\":%s,\"executed\":%s,\"project_touched\":%s,"
              "\"part_ref\":\"%llx\",\"project_root\":\"%llx\",\"effect_verified\":%s,"
              "\"history_ownership\":%s,\"history_entry_is_ours\":%s,\"one_host_undo_step\":%s,"
              "\"host_calls_this_request\":%llu,\"already_at_target\":%s,\"map\":",
              jb(ok),jb(run.submitted),jb(run.submitted),run.submitted?"true":intact?"false":"null",
              static_cast<unsigned long long>(e.part),static_cast<unsigned long long>(e.root),
              jb(observed),jb(owned),jb(owned),jb(oneStep),state.hostCalls-callsBefore,jb(same));
    js(f,bound.name.ok?bound.name.text.c_str():nullptr);
    const auto& st=artq433::stats;
    fprintf(f,",\"pool_ordinal\":%u,\"attribute_commands\":{\"made\":%u,\"returned\":%u,\"added\":%u,"
              "\"removed\":%u,\"bound_payloads\":%u},\"articulation_results\":[",
              unsigned(visuals.ordinal),st.made,st.returned,st.added,st.removed,st.fullPayload);
    if (observed || run.submitted) for (size_t k=0;k<jobs.size();++k) {
        const auto& q=jobs[k]; if (k) fputc(',',f);
        if (directions439) {
            fprintf(f,"{\"direction_id\":\"%llx\",\"map_ordinal\":%u,\"before\":%s,\"enabled\":%s,"
                      "\"changed\":%s,\"before_project_tick\":",
                    static_cast<unsigned long long>(q.id),q.ordinal,jb(!q.create441),q.observed?jb(q.after):"null",
                    q.observed?jb(q.changed439):"null");
            if (q.create441) fputs("null",f); else mr::emitTick(f,q.from439);
            fputs(",\"project_tick\":",f);
            if (q.observed && q.after) mr::emitTick(f,q.actual439); else fputs("null",f);
            fputs(",\"name\":",f);
        } else
        fprintf(f,"{\"note_id\":\"%llx\",\"map_ordinal\":%u,\"before\":%s,\"enabled\":%s,\"name\":",
                static_cast<unsigned long long>(q.id),q.ordinal,jb(q.before),q.observed?jb(q.after):"null");
        const auto& art=visuals.articulations[q.ordinal-1];
        js(f,(art.title.ok && !art.title.text.empty()?art.title.text:art.abbreviation.text).c_str());
        fputc('}',f);
    }
    fputc(']',f);
    if (inTake) takeReply(f,observed,false);
    if (!run.submitted && intact) fputs(",\"nothing_reached_the_history\":true",f);
    if (!ok) {
        if (failed<jobs.size()) fprintf(f,",\"failed_index\":%u",unsigned(failed));
        fputs(",\"error\":",f); js(f,why?why:run.submitted?"articulation_after_not_read":"articulation_not_staged");
        if (run.submitted || !intact) fputs(",\"result_unknown\":true,\"automatic_retry_allowed\":false",f);
    }
    fputc(',',f); emitLedger(f); fputc('}',f);
}

    static Work433* active;
    // SEH has its own cleanup path. C++ exceptions can unwind past apply().
    ~Work433() noexcept { if (active==this) active=nullptr; }
    static bool forward(const MidiBoundary& b,size_t count,bool final) {
        return active && active->stage(b,count,final);
    }
};
Work433* Work433::active=nullptr;
static void apply(FILE* f,const char* op) {
    if (Work433::active) return wbusy(f,"nested_articulation_edit");
    Work433 instance;
    instance.apply(f,op);
    Work433::active=nullptr;
}
} } // wr::note433

namespace wr {
#include "host16/host16_neon450.inc"
#include "host16/host16_copy_paste.inc"
} // namespace wr

#include "host16/host16_modulators.inc"
#include "host16/host16_op_levels.inc"   // R19-I: operation -> switch, level, state (inspect_write_ladder)
#include "host16/host16_transaction.inc"   // lane transaction: one call = one undo step

#include "host16/host16_switch222_scope.inc"
#include "host16/host16_switch222_inventory.inc"
#include "host16/host16_switch222_engine.inc"
#include "host16/host16_switch222_reply.inc"
#include "host16/host16_switch222_driver.inc"
// THE dispatch of the read chain, reached from identity_service::dispatch only for an operation this file owns.
// The availability decision is its first statement; nothing above it.
static void dispatch(FILE* f, const char* op, bool overflow, const host_profile::HostProfileResolution& host) {
    nextRequest();
    const size_t n = host_profile::operationNameLength(op);
    const rc::OpRow* row = rc::operationRow(op, n);
    rc::OpDecision d;
    idleCheck();   // F3: an idle raised level is dropped before the decision
    if (row) d = decision(*row);
    if (!state.started || !state.exactIdentity) { refuse(f, op, host, row, row ? &d : nullptr, "host_identity_not_c16_0_5_174"); return; }
    if (row && !d.enabled) { refuse(f, op, host, row, &d, d.reason); return; }
    if (!row) if (const char* why = host16::mixer_ops::unavailable(op, n)) { opMixerUnavailable(f, op, n, why); return; }   // R14-D
    if (overflow) { fputs("\"ok\":false,\"error\":\"operation_too_long_or_extra_token\",\"executed\":false}", f); return; }
    if (state.busy) { fputs("\"ok\":false,\"error\":\"read_chain_busy_reentrant_request\",\"executed\":false}", f); return; }
    state.busy = true;
    struct Busy { ~Busy() { state.busy = false; } } busyGuard;
#ifdef HOST16_READ_CHAIN_TEST_THROW
    if (HOST16_READ_CHAIN_TEST_THROW(op)) {
#ifdef HOST16_HARNESS_PARTIAL_EXCEPTION
        // The offline harness tests the same path even with a partial response.
        fputs("\"partial_never_publish\":true,\"ok\":true,\"discard\":[",f);
        for (int i=0;i<150000;++i) fputs("1234,",f);
#endif
        throw 1;
    }
#endif
    if (!strncmp(op, "inspect_read_chain_diagnostic", n) && n == strlen("inspect_read_chain_diagnostic")) {
        if (op[n]) { fputs("\"ok\":false,\"error\":\"diagnostic_takes_no_arguments\",\"executed\":false}", f); return; }
        opDiagnostic(f); return;
    }
    if (!strncmp(op, "inspect_read_chain_call_targets", n) && n == strlen("inspect_read_chain_call_targets")) { opCallTargets(f, op); return; }
    if (!strncmp(op, "set_read_chain_probe_level", n) && n == strlen("set_read_chain_probe_level")) { opProbeLevel(f, op); return; }
    if (!row && n==strlen("activate_native_project") && !memcmp(op,"activate_native_project",n))
        return switch222::dispatch(f,op[n]==':'?op+n+1:nullptr);
    if (!row && writeOwns(op, n)) { wr::fold16::dispatch(f, op, n); return; }   // R16-W1; names the history entry of a write
    if (!row) { fputs("\"ok\":false,\"error\":\"read_chain_operation_not_routed\",\"executed\":false}", f); return; }
    if (!strcmp(row->operation, "inspect_project") || !strcmp(row->operation, "inspect_native_project_activation")) {
#if defined(HOST16_READ_CHAIN_TEST_CALL)
        if (op[n]==':' && !strcmp(row->operation,"inspect_native_project_activation") &&
            activation218::requested(op+n+1,GetCurrentProcessId())) return activation218::inspect(f);
        if (op[n]==':' && !strcmp(row->operation,"inspect_native_project_activation") &&
            activationMsg221::requested(op+n+1,GetCurrentProcessId())) return activationMsg221::inspect(f);
#endif
        if (op[n]) { fputs("\"ok\":false,\"error\":\"operation_takes_no_arguments\",\"executed\":false}", f); return; }
        opProject(f, !strcmp(row->operation, "inspect_native_project_activation")); return;
    }
    if (!strcmp(row->operation, "inspect_root_track_names")) { opTrackNames(f, op); return; }
    if (!strcmp(row->operation, "inspect_native_transport_positions")) { opTransport(f, op); return; }
    if (!strcmp(row->operation, "inspect_object_graph")) { opObserve(f, op); return; }   // R5-N6
    if (!strcmp(row->operation, "read_midi_parts")) { opReadMidiParts(f, op); return; }            // R9-N10
    if (!strcmp(row->operation, "inspect_project_track_tree")) { opTrackTree(f, op); return; }     // R9-N10; R14-B: host16_tracks_read.inc
    if (!strcmp(row->operation, "inspect_tempo_map")) { opTempoMap(f, op); return; }                 // R14-A
    if (!strcmp(row->operation, "inspect_time_grid")) { opTimeGrid(f, op); return; }                 // R14-A
    if (!strcmp(row->operation, "inspect_midi_display_resolution")) {   // D13
        if (op[n]) { fputs("\"ok\":false,\"error\":\"operation_takes_no_arguments\",\"executed\":false}", f); return; }
        opDisplayResolution(f); return;
    }
    if (!strcmp(row->operation, "inspect_project_track_row_selection")) { opTrackRowSelection(f, op); return; }   // R14-B
    if (!strcmp(row->operation, "inspect_audio_events_all")) { opAudioEventsAll(f, op); return; }               // R14-B
    if (!strcmp(row->operation, "inspect_marker_tracks")) { opMarkerTracks(f, op); return; }                     // R14-B
    if (!strcmp(row->operation, "inspect_mixer_automation_lane_candidates")) { opAutomationLaneCandidates(f, op); return; }   // R14-C
    if (!strcmp(row->operation, "inspect_channel_automation_lane")) { opChannelAutomationLane(f, op); return; }             // R14-C
    if (!strcmp(row->operation, "inspect_mixer_channel_state")) { opMixerChannelState(f, op, false, false); return; }   // R14-D
    if (!strcmp(row->operation, "inspect_mixer_controls_state")) { opMixerChannelState(f, op, false, true); return; }   // R14-D
    if (!strcmp(row->operation, "inspect_overview_mixer_state")) { opMixerChannelState(f, op, true, false); return; }   // R14-D
    if (!strcmp(row->operation, "inspect_mixer_scopes")) { opMixerScopes(f, op); return; }                             // R14-D
    if (!strcmp(row->operation, "inspect_project_track_mixer_identity")) { opTrackMixerIdentity(f, op); return; }       // R14-D
    fputs("\"ok\":false,\"error\":\"read_chain_operation_not_routed\",\"executed\":false}", f);
}

#include "host16/lane_status.inc"
// For identity_service status / discovery: a summary, and the currently enabled operation names.
static void emitEnabledOperations(FILE* f, int& enabled) {
    if (!state.started || !state.exactIdentity) return;
    for (const char* name : rc::kServiceOperations) { if (enabled++) fputc(',', f); js(f, name); }
    if (state.report.passed && !state.processLatched && !state.latched && !state.hostFault) {
        if (enabled++) fputc(',', f);
        js(f,"inspect_project_windows"); // P8 memory read through wr::pr. No lifecycle write is advertised.
        wr::laneAdvertise(f, enabled);
        if (enabled++) fputc(',', f);
        js(f,"apply_16_note_expression_values");
        if (enabled++) fputc(',', f);
        js(f,"apply_16_note_articulations");
        if (enabled++) fputc(',', f);
        js(f,"assign_track_expression_map");
        if (enabled++) fputc(',', f);
        js(f,"import_expression_map_file");
        if (enabled++) fputc(',', f);
        js(f,"load_track_preset_file");
        if (enabled++) fputc(',', f);
        js(f,"save_track_preset_file");
        if (enabled++) fputc(',', f);
        js(f,"apply_16_note_expression_initialize");
        if (enabled++) fputc(',', f);
        js(f,"apply_16_note_expression_fields");
        if (enabled++) fputc(',', f);
        js(f,"apply_16_note_expression_collection");
    }
    for (const auto& row : rc::kOperations) if (decision(row).enabled) { if (enabled++) fputc(',', f); js(f, row.operation); }
}
static void statusMember(FILE* f) {
    fprintf(f, ",\"read_chain\":{\"compiled\":true,\"started\":%s,\"exact_identity\":%s,\"self_check_passed\":%s,\"self_check_first_failure\":",
            jb(state.started), jb(state.exactIdentity), jb(state.report.passed));
    js(f, state.report.firstFailure);
    fprintf(f, ",\"probe_level\":%u,\"probe_latched\":%s,\"probe_latched_for_process\":%s,\"cpp_exception\":%s,\"stopped_at\":", state.probeLevel, jb(state.latchedForGood()),
            jb(state.processLatched), jb(state.cppException)); js(f, state.stoppedAt);
    fprintf(f, ",\"host_calls_made\":%llu,\"host_object_reads\":%llu,\"broker_queried\":%s,\"host_verified_on_build\":false,",
            state.hostCalls, state.hostObjectReads, jb(state.brokerQueried));
    if (state.started && state.exactIdentity && state.report.passed && !state.processLatched) issueNonce(f); else fputs("\"probe_raise_token\":null", f);
    wr::managementFeatures(f);
    wr::a9::features(f);
    fprintf(f, ",\"plugin_features\":{\"lane_identity\":true,\"parameter_route_confirmed\":%s,\"instrument\":%s,\"sampler\":%s,\"drum\":%s,\"instrument_slot_audit\":true,\"sdk_values_v1\":true,\"expected_before_f64\":true,\"sdk_programs_v1\":true,\"sdk_snapshot_v1\":true,\"sdk_insert_apply_v1\":true",
            jb(au::confirm().pluginParamRoute),jb(mx::inst::kInstrumentVerified),jb(mx::inst::kSamplerVerified),jb(mx::inst::kDrumVerified));
    fprintf(f, ",\"sdk_modulator_apply_v1\":%s",jb(::host16_slot_kind::modulatorParametersOpen()));
    laneStatus(f, "plugin_features"); fputc('}', f);
    fputs(",\"project_features\":{\"project_windows\":true,\"hwnd_binding\":false,\"project_path\":true,\"history_tops\":true,\"open_native_project\":false,\"activate_native_project\":true,\"ui_lane\":false",f);
    fputs(",\"existing_loudness_observation_v1\":true",f);
    fputs(",\"native_meter_start_v1\":true",f);
    fputs(",\"automation_candidate_track_ref_v1\":true", f);
    fputs(",\"project_window_terms_v1\":true",f);
    fputs(",\"native_render_music_v1\":true",f);
    fputs(",\"part_shared_copy_v1\":true",f);
    laneStatus(f, "project_features"); fputc('}', f);
    fputs(",\"audio_features\":{\"details\":true,\"capture_binds_query\":true,\"source_time_inferred\":false", f);
    laneStatus(f, "audio_features"); fputc('}', f);
    // R19-I: what this build serves of the MIDI feature reads (lyrics=1 / strum=1); false = only the =audit form answers
    fprintf(f, ",\"midi_features\":{\"creation_binding_v1\":true,\"editor_selection\":true,\"editor_event_marks_v1\":true,\"part_selection_v1\":true,\"expression_points\":true,\"expression_snapshot_v1\":true,\"lyrics\":%s,\"lyric_inline_v1\":true,\"strum\":%s,\"strum_editor_v1\":%s,\"strum_binding_v1\":true,\"native_strum_settings_v1\":true,\"native_strum_contour_v1\":true,\"native_strum_keep_end_v1\":true,\"native_strum_spread_v1\":true,\"native_strum_enables_v1\":true,\"note_selection_v1\":true,\"native_transpose_settings_v1\":true,\"native_transpose_amount_write_v1\":true,\"native_transpose_range_v1\":true,\"native_transpose_scale_v1\":true,\"native_length_settings_v1\":true,\"native_scale_settings_v1\":true,\"score_siblings_v1\":true,\"row_page_v1\":true,\"lane_page_v1\":true,\"part_owner_v1\":true,\"details\":true,\"expected_part\":true,\"extended_rows\":[\"note_rel\",\"ch\",\"insert_mute\",\"cc_combined\",\"f\",\"f_delete\",\"f_program_value\",\"f_poly_value\",\"s_delete\",\"curve\",\"curve_pitch_bend\",\"mute\",\"f_insert\",\"s_insert\",\"f_move\",\"s_move\",\"s_hex\",\"f_pitch_bend_value\",\"f_pressure_value\",\"curve_pressure\",\"curve_poly_pressure\",\"insert_curve_v1\"],\"edit_context_v1\":true,\"shared_follow_v1\":true,\"edit_acquisition_confirmed\":%s}", jb(host16::midifeat::kLyricRead), jb(host16::midifeat::kStrumRead), jb(host16_live::strum_editor_commands), jb(wr::editsConfirmed()));
    wr::p5::status(f);
    fputs(",\"operations\":[", f);
    for (size_t i = 0; i < rc::kOperationCount; ++i) {
        const auto d = decision(rc::kOperations[i]);
        if (i) fputc(',', f);
        fputs("{\"operation\":", f); js(f, rc::kOperations[i].operation); fprintf(f, ",\"enabled\":%s,\"mode\":", jb(d.enabled)); js(f, d.mode);
        fputs(",\"reason\":", f); js(f, d.reason); fputs("}", f);
    }
    fputs("]", f);
    writeStatusMember(f);   // R16-W1
    fputs("}", f);
    // Shared Input::open uses read_pcm(..., true) for both the source and a copy.
    // This bit describes the import parser only, never raises a write level.
    if ((statusBuildRungs16() & host16_rungs::bit(11)) && !wr::editGateRefusal() &&
        wr::ai::BridgeHost::poolReadRecorded() && wr::ai::BridgeHost::attachVerified() &&
        wr::ai::BridgeHost::formatRecorded())
        fputs(",\"wav_import_wide_v1\":true,\"audio_import_track_ref\":true", f);
    if (wr::audioDuplicateBatchServed()) fputs(",\"audio_duplicate_batch_v2\":true,\"capabilities\":[\"audio_duplicate_batch_v2\"]", f);   // 15 capability name; another lane's tokens join this one list
}
static bool hostObjectsTouched() { return state.hostObjectReads != 0 || state.hostCalls != 0; }
static bool brokerQueried() { return state.brokerQueried; }

}  // namespace host16_read_chain
