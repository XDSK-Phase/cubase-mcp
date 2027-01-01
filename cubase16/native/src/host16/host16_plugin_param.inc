#pragma once
// R18-C pass 2 (2026-12-22): PLUG-IN PARAMETER read / write on the 16 bridge -- a SEPARATE trust class and rung (default
// OFF), included by host16/host16_mixer_write.inc after namespace mw (it uses the mixer walk, the insert slot lookup and
// the W1 ladder). Built and offline-tested; NOT host-verified.
//
//   inspect_plugin_parameter_ladder                                 rung state, counters, the trust statement (no call)
//   inspect_plugin_parameter_targets                                report-only pass of the host rows; approves ONLY the next rung
//   set_plugin_parameter_level:<0|1|2>[:pid=<pid>:nonce=<16 hex>]  1 = parameter reads (plug-in code runs), 2 = writes
//   inspect_plugin_parameters:<serial>:<slot>:<offset>[:<limit>]   15 wire: ids / titles / units / steps / flags / values
//   set_plugin_parameter:<epochHex>-<serial>:<slot>:<id>:<bits>[:expected_pid=..:expected_root=..:node=..:controller=..]
//
// What runs (15 plugin_surface.inc setPluginParameter, function by function):
//   * The plug-in node is the insert slot's single child, and must equal [APluginSlot+0x260] and be a
//     VstCtrlInternalEffect (exact vtable + RTTI). Its IComponentHandler (+0x480) and Cubase access interface (+0x4e0)
//     are what its QI 0x2074a20 answers (decoded); the bridge takes both FROM MEMORY (no QI, so no reference), checks
//     their vtables (@1152 0x437dad8, @1248 0x437dd18) and reproduces the access getter 0x2068d20 ([[a+0xd0]+0x28],
//     borrowed) from memory. Re-resolved on EVERY request; nothing is cached.
//   * The controller is third-party code (public VST3 ABI, never pinned): QI IEditController (owned, released at the end;
//     a failed QI that wrote a pointer is NOT released), getParameterCount / getParameterInfo / getParamNormalized /
//     setParamNormalized. Every call runs on this (the UI) thread inside a containment window (SEH + C++ catch), is
//     timed, and is checked (count bounds, info result, finite and in-range values, bounded strings). A fault latches
//     the rung for the process (no further plug-in call), never the read chain; nothing is retried.
//   * The host notification path is the host's own handler, gated as every 16 call (class + vtable + slot + pin +
//     body digest): beginEdit (0x205ff30) -> controller setParamNormalized -> getParamNormalized -> performEdit
//     (0x2074180) -> endEdit (0x20669f0) -- what a GUI knob does, so automation, remote and the GUI stay in sync.
//   * One request at a time: a plug-in may pump messages inside a call; a re-entered plug-in operation is refused
//     (plugin_call_in_flight). A slow call cannot be pre-empted (UI thread); its time is reported.
// F3 memory-only binding. Its definitions follow pp in host16_plugin_load.inc.
namespace pl {
static const char* pinsForChannel(uintptr_t channel,uintptr_t rva);
static const char* instanceBinding(uintptr_t channel,host16_plugin_load_core::Binding& b);
}
namespace pp {
namespace mp = host16::mixer_write_profile;
namespace mf = host16::mixer_write_profile::facts;
namespace pc = host16_plugin_param_core;
constexpr unsigned kMaxPluginLevel = 2;
static const char* const kPluginLevelNames[] = {"plugin_parameters_off", "plugin_parameter_reads", "plugin_parameter_writes"};

struct PluginState {
    unsigned level = 0; bool approval = false; unsigned long long approvalMs = 0, approvalDrops = 0;
    unsigned long long grantEpoch = 0, approvalEpoch = 0, approvalW1Drops = 0;
    uintptr_t approvalRoot = 0;
    unsigned long long raisedAtMs = 0, lastUseMs = 0, readDropsAtRaise = 0, writeDropsAtRaise = 0;
    const char* lastDrop = nullptr; unsigned long long drops = 0, refusals = 0, reports = 0;
    unsigned long long hostCalls = 0, pluginCalls = 0, reads = 0, writes = 0, verified = 0, faults = 0, slowCalls = 0, maxCallMs = 0;
    bool faulted = false; const char* faultCall = nullptr; bool inFlight = false;
};
static PluginState ps;
static void pdrop(const char* why) { if (passingOnly() && strcmp(why, "active_project_changed")) return; if (ps.level) { ++ps.drops; ps.lastDrop = why; } ps.level = 0; ps.raisedAtMs = 0; ps.approval = false; }
static void pcheck() {
    const unsigned long long now = nowMs();
    if (ps.level && (state.latched || state.processLatched || state.hostFault || ps.faulted)) pdrop("read_chain_or_plugin_rung_latched");
    if (ps.level && state.probeLevel != rc::kMaxProbeLevel) pdrop("read_probe_level_below_3");
    if (ps.level && ps.grantEpoch != state.scopeEpoch) pdrop("active_project_changed");
    if (ps.level >= 2 && !wr::granted(1)) pdrop("write_ladder_below_1");
    // Only W1 is a prerequisite: spending a one-use W13..16 grant cannot invalidate PP2.
    if (ps.level >= 2 && wr::ws.w1Drops != ps.writeDropsAtRaise) pdrop("write_ladder_dropped_since_raise");
    if (ps.level && state.drops != ps.readDropsAtRaise) pdrop("read_ladder_dropped_since_raise");
    if (ps.level && now - ps.lastUseMs > kIdleMs) pdrop("plugin_rung_idle_timeout");
    if (ps.level && ps.raisedAtMs && now - ps.raisedAtMs > kRaiseLifetimeMs) pdrop("plugin_rung_lifetime_cap");
    if (ps.approval && (now - ps.approvalMs > kApprovalMs || ps.approvalDrops != state.drops || ps.approvalEpoch != state.scopeEpoch || (ps.level == 1 && ps.approvalW1Drops != wr::ws.w1Drops))) { ps.approval = false; expire("plugin_rung_report_only_approval_expired"); }
}
static void puse() { ps.lastUseMs = nowMs(); noteActivity(); }
static void emitPLevel(FILE* f) { fprintf(f, "\"plugin_parameter_level\":%u,\"plugin_parameter_level_name\":", ps.level); js(f, kPluginLevelNames[ps.level]); }
static void prefuse(FILE* f, const char* why, const char* resolver = nullptr, const char* extra = nullptr) {
    ++ps.refusals;
    fputs("\"ok\":false,\"write_attempted\":false,\"setter_called\":false,\"error\":", f); js(f, why);
    if (resolver) { fputs(",\"live_observation_that_resolves_it\":", f); js(f, resolver); }
    if (extra) fputs(extra, f);
    fputs(",\"host_calls_this_request\":0,", f); emitPLevel(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}
static bool needPLevel(FILE* f, unsigned want) {
    if (ps.level >= want) return true;
    ++ps.refusals;
    fprintf(f, "\"ok\":false,\"error\":\"plugin_parameter_level_%u_required\",\"plugin_parameter_level\":%u,\"how\":\"read level 3%s; then inspect_plugin_parameter_targets and set_plugin_parameter_level:%u:pid=<pid>:nonce=<nonce> (one rung at a time)\","
               "\"trust_class\":\"plug-in code runs in this request (third-party controller)\",\"host_calls_this_request\":0,\"project_touched\":false}",
            want, ps.level, want >= 2 ? ", write level >= 1 with inspect_undo_history passed" : "", ps.level + 1);
    return false;
}

// ── host rows (the plug-in node's QI, handler, access getter) ──
static const calls::CallTarget* pentry(const char* id) { for (const auto& t : mp::kPluginTargets) if (!strcmp(t.id, id)) return &t; return host16::strip::row(id); }
static bool pgate(uintptr_t object, const char* id, bool forCall) {
    const auto* e = pentry(id);
    if (!e || !object || !objectAddressOk(object)) { if (!gateLog.id) { gateLog.id = id; gateLog.why = !e ? "call_target_not_in_plugin_table" : "callee_object_not_in_committed_memory"; gateLog.object = object; } return false; }
    ++gateLog.checked;
    const auto g = cg::check(state.report.image, state.base, object, e, forCall, Reader{});
    if (!g.ok && !gateLog.id) { gateLog.id = id; gateLog.why = g.why; gateLog.object = object; }
    return g.ok;
}
static uintptr_t ptarget(uintptr_t object, const char* id) { return pgate(object, id, true) ? state.base + pentry(id)->targetRva : 0; }

// ── the plug-in node of an insert slot (memory, re-resolved per request) ──
struct Node {
    uintptr_t channel = 0, slot = 0, node = 0, handler = 0, access = 0, wrapper = 0, controller = 0; unsigned liveSlots = 0;
    const char* why = nullptr; const char* resolver = nullptr; bool mismatch = false, thirdParty = false, eq = false;   // eq: the strip EQ
};
static bool currentRoot(uintptr_t expected) {
    static Registry live;
    return expected && mx::handlesRoot == expected && guardedRegistry(live) && live.activeRoot == expected;
}
static bool sameNode(const Node& a,const Node& b) {
    return a.channel==b.channel && a.slot==b.slot && a.node==b.node && a.handler==b.handler &&
           a.access==b.access && a.wrapper==b.wrapper && a.controller==b.controller;
}
// Parameters whose value cell holds a pointer to data (Shaper "Curve" 200, Envelope Follower "Live View Data" 30): the plug-in's number
// setter writes over it without a test. Static map modulation-r3, S9. Slots of the folder Modulators only: every other plug-in is judged by
// its value alone (pc::dataNumber). A modulator whose class cannot be read is not written there, with a reason of its own; reads stay.
constexpr uint32_t kShaperCurve = 200, kFollowerView = 30;
struct DataParameter { bool possible = false, unread = false; uint32_t id = 0;
    host16_plugin_load_core::ClassID cid{};
    bool is(uint32_t wanted) const { return possible && (unread ? wanted == kShaperCurve || wanted == kFollowerView : id && wanted == id); } };
static DataParameter dataParameter(int slot, uintptr_t node) {
    DataParameter d;
    if (!::host16_slot_kind::isModulator(slot)) return d;
    d.possible = true;
    static constexpr struct { const char* cid; uint32_t id; } rows[] = {{"FA926116218E9D4EB7A6521FD796780B", kShaperCurve}, {"99E97C464B60431E8CD41256A4BE9956", kFollowerView}};
    host16_plugin_load_core::ClassID again, known;
    auto readClass = [&](host16_plugin_load_core::ClassID& id) {
        uintptr_t vt = 0;
        return node && rdv(node + 0x460, vt) && vt == state.base + 0x418c4d8 &&
               rd(node + 0x468, id.data, sizeof(id.data)) && id.present();
    };
    d.unread = !readClass(d.cid) || !readClass(again) || !(d.cid == again);
    if (!d.unread) for (const auto& row : rows) if (known.parse(row.cid) && known == d.cid) d.id = row.id;
    return d;
}
#include "host16_plugin_binding_observation.inc"
static bool ownController = false;   // the module last resolved is one of the channel strip, whose code is Cubase's own
static bool resolveNodeWithEvidence(unsigned serial,int index,Node& n,const synth_observation::Frame* observation) {
    rc::resetInPlace(n);
    mx::resetRequest();
    if (!mx::pinsOk()) { n.why = mx::pinFailure; n.mismatch = true; return false; }
    static mx::MixRoot root; mx::findRoot(root);
    if (root.error) { n.why = root.error; n.mismatch = mx::mismatch; return false; }
    uintptr_t want = 0, wantVt = 0, vt = 0;
    for (unsigned i = 0; i < mx::handleCount; ++i) if (mx::handles[i].serial == serial) { want = mx::handles[i].primary; wantVt = mx::handles[i].vt0; break; }
    bool listed = false;
    for (unsigned i = 0; want && i < root.ch.count && !listed; ++i) listed = mx::childAt(root.ch, i) == want;
    if (!listed || !rdv(want, vt) || vt != wantVt || mx::classOf(want) < 0) { n.why = "no_plugin_in_that_slot(channel_unavailable)"; n.resolver = "inspect_mixer_channel_state gives the serial of each channel"; return false; }
    uint8_t dying = 0;
    if (!rdv(want + mf::kChannelDying, dying) || (dying & mf::kChannelDyingBit)) { n.why = "no_plugin_in_that_slot(channel_unavailable)"; return false; }
    static mw::Target t; rc::resetInPlace(t); t.channel = want;
    n.channel = want;
    if (observation && index!=pc::kInstrument) { n.why="instrument_id_read_scope"; return false; }
    if (index == pc::kInstrument) {
        mx::inst::Link link;
        if (const char* err = mx::inst::inspect(want,link)) { n.why = err; return false; }
        if (observation) {
            if (!observation->accepts(serial,link)) {
                n.why="instrument_read_class_or_instance_not_matched"; return false;
            }
        } else if (!mx::inst::verified(link.kind)) {
            n.why = "instrument_slot_observation_pending_for_channel_class";
            n.resolver = "inspect_mixer_channel_state:audit=1 reports the instrument slot without calling plug-in code";
            return false;
        }
        if (!link.bound) { n.why = "no_instrument_loaded"; return false; }
        n.slot = link.slot; n.liveSlots = 1;
    } else {
        n.slot = mw::insertSlotOf(t, index); n.liveSlots = t.liveSlots;
    }
    if (!n.slot) { n.why = t.why ? t.why : "no_plugin_in_that_slot"; n.mismatch = t.mismatch; return false; }
    uintptr_t effect = 0;
    if (!rdv(n.slot + mf::kSlotEffect, effect) || !effect) { n.why = "no_plugin_in_that_slot"; return false; }
    const mx::MixKids k = mx::kids(n.slot);
    if (!k.ok || k.count != 1 || mx::childAt(k, 0) != effect) { n.why = "insert_slot_child_is_not_the_bound_effect"; n.resolver = "one live read: [slot+0x260] equals the slot node's single child"; return false; }
    uintptr_t evt = 0; rdv(effect, evt);
    if (evt == state.base + mf::kExternalEffectVt0) {   // pass 3: hardware External FX (outboard gear), not a third-party plug-in
        n.why = "external_fx_hardware_has_no_vst3_controller(VstCtrlExternalEffect is an Audio Connections external effect; third-party VST3 plug-ins are VstCtrlInternalEffect nodes)";
        n.resolver = "none: it has send / return / delay values, no parameters"; return false;
    }
    n.eq = ::host16_slot_kind::isStrip(index) && evt == state.base + host16::strip::kEqVt0;
    const char* eqWhy = nullptr;
    if (n.eq ? !rc::rttiIs(state.report.image, evt, host16::strip::kEqClass, 0, Reader{}, &eqWhy) : evt != state.base + mf::kInternalEffectVt0 || mx::classOf(effect) < 0) { n.why = "plugin_node_class_not_profiled"; return false; }
    n.node = effect; n.handler = effect + mf::kNodeHandler; n.access = effect + mf::kNodeAccess;
    uintptr_t hv = 0, av = 0;
    if (!rdv(n.handler, hv) || hv != state.base + (n.eq ? host16::strip::kEqHandlerVt : mf::kHandlerVt) || !rdv(n.access, av) || av != state.base + (n.eq ? host16::strip::kEqAccessVt : mf::kAccessVt)) { n.why = "plugin_node_interface_vtables_differ_from_profile"; n.mismatch = true; return false; }
    if (!rdv(n.access + mf::kAccessWrapper, n.wrapper) || !n.wrapper || !objectAddressOk(n.wrapper) || !rdv(n.wrapper + mf::kWrapperController, n.controller) || !n.controller ||
        !objectAddressOk(n.controller)) { n.why = "controller_unavailable"; n.resolver = "the plug-in has no edit controller bound now (open its editor once, or wait until it is ready)"; return false; }
    // pass 3: the wrapper is the host's VstEditController (third-party and stock alike, in process); a controller whose vtable lies
    // inside the Cubase image is the host's stand-in for a missing plug-in (VstPlugCtrlerMissing), not plug-in code
    uintptr_t wv = 0, cv = 0;
    if (!rdv(n.wrapper, wv) || wv != state.base + mf::kWrapperVt) { n.why = "plugin_controller_wrapper_class_differs_from_profile"; n.resolver = "one live read: [[node+0x5b0]] == image + 0x4383048"; return false; }
    if (!rdv(n.controller, cv)) { n.why = "controller_unavailable"; return false; }
    const bool own = cv >= state.base && cv < state.base + state.report.image.size;   // the strip modules are Cubase's own
    if (own && ((!::host16_slot_kind::isStrip(index) && !::host16_slot_kind::isModulator(index)) || cv == state.base + mf::kMissingControllerVt)) {
        n.why = cv == state.base + mf::kMissingControllerVt ? "plugin_missing_host_stand_in_controller" : "plugin_controller_is_host_code_not_a_plug_in";
        n.resolver = "the plug-in is missing or not loaded (the slot shows it as missing); load it, then read again"; return false;
    }
    n.thirdParty = !own; ownController = own;
    return true;
}

// Every normal user of the resolver, including PP2, remains on the production profile.
static bool resolveNode(unsigned serial, int index, Node& n) {
    return resolveNodeWithEvidence(serial,index,n,nullptr);
}
static bool gateNode(const Node& n, bool forWrite) {
    if (n.eq) return pgate(n.node, "pp.EQ@0.slot59", false) && pgate(n.access, "pp.EQ@1248.slot3", false) &&
        (!forWrite || (pgate(n.handler, "pp.EQ@1152.slot3", true) && pgate(n.handler, "pp.EQ@1152.slot4", true) && pgate(n.handler, "pp.EQ@1152.slot5", true)));
    bool ok = pgate(n.node, "pp.InternalEffect@0.slot0", false) && pgate(n.access, "pp.InternalEffect@1248.slot3", false);
    if (forWrite) ok = ok && pgate(n.handler, "pp.InternalEffect@1152.slot3", true) && pgate(n.handler, "pp.InternalEffect@1152.slot4", true) && pgate(n.handler, "pp.InternalEffect@1152.slot5", true);
    return ok;
}

// ── contained calls into the plug-in (third-party) ──
struct Calls { unsigned count = 0, slow = 0; unsigned long long maxMs = 0, totalMs = 0; const char* fault = nullptr; bool threw = false; };
static Calls pcalls;
template <class F> static bool contained(const char* call, F&& fn) {
    if (pcalls.fault) return false;   // after a fault no further call goes to that instance in this request
    bool threw = false;
    const unsigned long long t0 = nowMs();
    auto body = [&] { try { fn(); } catch (...) { threw = true; } };
    const bool guarded = H16_GUARD(body, "host16_plugin_param_call");
    const unsigned long long ms = nowMs() - t0;
    ++pcalls.count; ++ps.pluginCalls; pcalls.totalMs += ms; if (ms > pcalls.maxMs) pcalls.maxMs = ms; if (ms > ps.maxCallMs) ps.maxCallMs = ms;
    if (ms > pc::kSlowCallMs) { ++pcalls.slow; ++ps.slowCalls; }
    if (!guarded || threw) {
        pcalls.fault = call; pcalls.threw = threw; ++ps.faults; ps.faulted = true; ps.faultCall = call; pdrop("plugin_call_fault");
        return false;
    }
    return true;
}
template <class Fn> static Fn vslot(uintptr_t object, unsigned slot) { uintptr_t vt = 0; memcpy(&vt, reinterpret_cast<void*>(object), sizeof(vt)); uintptr_t fn = 0; memcpy(&fn, reinterpret_cast<void*>(vt + 8ull * slot), sizeof(fn)); return reinterpret_cast<Fn>(fn); }
struct Controller { uintptr_t ec = 0; bool owned = false, released = false; int32_t qiResult = -1; bool pointerWrittenOnFailure = false; };
static bool acquire(const Node& n, Controller& c) {
    rc::resetInPlace(c);
    void* out = nullptr;
    using Qi = int32_t (*)(void*, const unsigned char*, void**);
    if (!contained("queryInterface(IEditController)", [&] { c.qiResult = vslot<Qi>(n.controller, pc::kQi)(reinterpret_cast<void*>(n.controller), pc::kEditControllerIid, &out); })) return false;
    if (c.qiResult != 0) { c.pointerWrittenOnFailure = out != nullptr; return false; }   // a failed QI is not an owned result: never released
    if (!out) return false;
    c.ec = reinterpret_cast<uintptr_t>(out); c.owned = true; return true;
}
static void releaseController(Controller& c) {
    if (!c.owned) return;
    using Rel = uint32_t (*)(void*);
    // after a fault no further call goes to that instance (its reference is then left with it; the rung is latched)
    if (!pcalls.fault) c.released = contained("release", [&] { vslot<Rel>(c.ec, pc::kRelease)(reinterpret_cast<void*>(c.ec)); });
    c.owned = false;
}
static bool count(const Controller& c, int32_t& n) {
    using Fn = int32_t (*)(void*);
    return contained("getParameterCount", [&] { n = vslot<Fn>(c.ec, pc::kCount)(reinterpret_cast<void*>(c.ec)); });
}
static pc::ParameterInfo pinfo;
static bool info(const Controller& c, int32_t i, int32_t& result) {
    using Fn = int32_t (*)(void*, int32_t, pc::ParameterInfo*);
    memset(&pinfo, 0, sizeof(pinfo));
    return contained("getParameterInfo", [&] { result = vslot<Fn>(c.ec, pc::kInfo)(reinterpret_cast<void*>(c.ec), i, &pinfo); });
}
static bool getNorm(const Controller& c, uint32_t id, double& v) {
    using Fn = double (*)(void*, uint32_t);
    return contained("getParamNormalized", [&] { v = vslot<Fn>(c.ec, pc::kGet)(reinterpret_cast<void*>(c.ec), id); });
}
static bool setNorm(const Controller& c, uint32_t id, double v, int32_t& result) {
    using Fn = int32_t (*)(void*, uint32_t, double);
    return contained("setParamNormalized", [&] { result = vslot<Fn>(c.ec, pc::kSet)(reinterpret_cast<void*>(c.ec), id, v); });
}
static void emitCalls(FILE* f) {
    fprintf(f, ",\"plugin_calls\":%u,\"slow_calls\":%u,\"slow_call_ms_threshold\":%u,\"max_call_ms\":%llu,\"total_call_ms\":%llu,\"plugin_fault\":", pcalls.count, pcalls.slow, pc::kSlowCallMs, pcalls.maxMs, pcalls.totalMs);
    if (pcalls.fault) { fputs("{\"call\":", f); js(f, pcalls.fault); fprintf(f, ",\"kind\":\"%s\",\"contained\":true,\"plugin_rung_latched_for_process\":true}", pcalls.threw ? "cpp_exception" : "structured_exception"); }
    else fputs("null", f);
}
static void emitString16(FILE* f, const char16_t* s) { char b[400]; pc::boundedUtf16(s, 128, b, sizeof(b)); js(f, b); }

// ── inspect_plugin_parameters ──
static void emitVerification(FILE* f, uintptr_t root, bool good) {
    fprintf(f,",\"active_root\":\"%llx\",\"same_instance_verified\":%s",static_cast<unsigned long long>(root),jb(good));
}
static void changedTarget(FILE* f, const char* why) {
    ++ps.refusals;
    fputs("\"ok\":false,\"write_attempted\":false,\"setter_called\":false,\"same_instance_verified\":false,\"error\":", f); js(f,why);
    emitCalls(f); fputs(",\"host_calls_this_request\":0,\"project_touched\":false,",f); emitPLevel(f); fputs("}",f);
}
static void emitNodeMembers(FILE* f, const Node& n, bool readLabel=true) {
    static mx::MixName nm; const bool named = readLabel && mx::readName(n.node, nm);
    fputs(",\"plugin_identifier\":", f); if (named) js(f, nm.text); else fputs("null", f);
    fprintf(f, ",\"node_identity_token\":\"%llx\",\"controller_identity_token\":\"%llx\",\"controller_source\":\"memory_access_getter_0x2068d20_reproduced\",\"controller_wrapper\":\"VstEditController\",\"hosting\":\"in_process\",\"controller_is_plugin_code\":%s",
            static_cast<unsigned long long>(n.node), static_cast<unsigned long long>(n.controller), jb(n.thirdParty));
}
static void emitSlot(FILE* f,unsigned serial, int slot) {
    fprintf(f, ",\"channel_serial\":%u",serial);
    if (slot == pc::kInstrument) fputs(",\"slot_index\":null,\"plugin_kind\":\"instrument\"",f);
    else fprintf(f,",\"slot_index\":%d,\"plugin_kind\":\"%s\"",::host16_slot_kind::shown(slot),::host16_slot_kind::isStrip(slot)? "strip" : ::host16_slot_kind::isModulator(slot) ? "modulator" : "insert");
}
static void opInspect(FILE* f, const char* op) {
    if (!needPLevel(f, 1)) return;
    static pc::InspectRequest q; rc::resetInPlace(q);
    if (const char* why = pc::parseInspect(op, q)) return prefuse(f, why);
    if (const char* refusal = hostCallRefusal()) return prefuse(f, refusal);
    gateLogReset(); rc::resetInPlace(pcalls);
    const uintptr_t rootNow = mx::handlesRoot; const auto mixEpoch = mx::epoch;
    if (!currentRoot(rootNow)) return prefuse(f,"plugin_target_project_changed");
    static Node n; bool resolved = false, gated = false;
    auto find = [&] { NativeRegionCacheScope regions; resolved = resolveNode(q.serial, q.slot, n); gated = resolved && gateNode(n, false); };
    if (!H16_GUARD(find, "host16_plugin_param_resolve")) return prefuse(f, "read_chain_guarded_read_fault");
    if (!resolved) { if (n.mismatch) { latch("plugin_param", n.why); pdrop("identity_mismatch"); } return prefuse(f, n.why, n.resolver); }
    if (!gated) { latch("plugin_param", gateLog.why ? gateLog.why : "plugin_gate_refused"); pdrop("gate_refused"); fputs("\"ok\":false,\"error\":\"plugin_call_gate_refused\",\"gate\":", f); emitGateLog(f, true); fputs(",\"host_calls_this_request\":0,\"latched\":false}", f); return; }
    static Controller c;
    if (!acquire(n, c)) {
        char extra[200]; snprintf(extra, sizeof(extra), ",\"qi_result\":%d,\"failed_qi_pointer_written_not_released\":%s", c.qiResult, jb(c.pointerWrittenOnFailure));
        if (pcalls.fault) { fputs("\"ok\":false,\"error\":\"controller_fault\"", f); emitCalls(f); fputc(',', f); emitPLevel(f); fputs("}", f); return; }
        return prefuse(f, "controller_unavailable", nullptr, extra);
    }
    int32_t total = -1;
    const bool counted = count(c, total);
    if (counted && (total < 0 || total > pc::kMaxParameterCount)) { releaseController(c); return prefuse(f, "parameter_count_out_of_bounds"); }
    ++ps.reads; puse();
    // phase 1: every plug-in call of the page (into static rows), then the reference released; phase 2: the reply
    struct Row { int32_t index, res; bool got; double v; pc::ParameterInfo info; };
    static Row rows[256]; int rowCount = 0;
    for (int32_t i = q.offset; counted && i < total && i < q.offset + q.limit && !pcalls.fault && rowCount < 256; ++i) {
        Row& r = rows[rowCount]; r.index = i; r.res = -1; r.got = false; r.v = NAN;
        if (!info(c, i, r.res)) break;
        r.info = pinfo;
        if (r.res == 0) r.got = getNorm(c, pinfo.id, r.v);
        ++rowCount;
        if (pcalls.fault) break;
    }
    releaseController(c);
    const DataParameter data = dataParameter(q.slot, n.node);
    static au::ParamPage page;
    static au::LaneRow unit;
    static Node current;
    rc::resetInPlace(page); rc::resetInPlace(unit);
    bool sameTarget = false;
    const bool keyConfirmed = au::confirm().pluginParamRoute;
    auto resolveKeys = [&] {
        NativeRegionCacheScope regions;
        if (!resolveNode(q.serial,q.slot,current) || !sameNode(current,n)) return;
        sameTarget = true;
        if (!rowCount || !keyConfirmed) return;
        for (int k = 0; k < rowCount; ++k)
            if (rows[k].res == 0) page.request(k,rows[k].info.id,rows[k].info.flags);
        unit.device = current.node; unit.deviceRead = true; unit.key = au::aoff::kPluginKeyBias;
        au::findParam(unit,&page);
    };
    if (!pcalls.fault && counted) {
        pcheck();
        if (!ps.level || !currentRoot(rootNow) || mixEpoch != mx::epoch) return changedTarget(f,"plugin_target_project_changed");
        if (!H16_GUARD(resolveKeys,"host16_plugin_page_binding") || !sameTarget)
            return changedTarget(f,"plugin_target_instance_changed");
    }
    const bool ok = counted && !pcalls.fault;
    fputs("\"ok\":", f); fputs(jb(ok), f); fputs(",\"read_only\":true,\"operation\":\"inspect_plugin_parameters\",\"error\":", f); js(f, ok ? nullptr : "controller_fault");
    emitSlot(f,q.serial,q.slot); emitNodeMembers(f, n, ok); emitVerification(f,rootNow,ok && sameTarget);
    fprintf(f, ",\"controller\":{\"parameter_count\":%d,\"offset\":%d,\"limit\":%d,\"parameters\":[", counted ? total : -1, q.offset, q.limit);
    for (int k = 0; k < rowCount; ++k) {
        const Row& r = rows[k]; const pc::ParameterInfo& in = r.info;
        if (k) fputc(',', f);
        if (r.res != 0) { fprintf(f, "{\"index\":%d,\"skipped\":\"info_result_nonzero\",\"result\":%d}", r.index, r.res); continue; }
        fprintf(f, "{\"index\":%d,\"id\":%u,\"title\":", r.index, in.id); emitString16(f, in.title);
        fputs(",\"short_title\":", f); emitString16(f, in.shortTitle); fputs(",\"units\":", f); emitString16(f, in.units);
        fprintf(f, ",\"step_count\":%d,\"default_normalized\":", in.stepCount); if (pc::normalizedOk(in.defaultNormalizedValue)) fprintf(f, "%.17g", in.defaultNormalizedValue); else fputs("null", f);
        fprintf(f, ",\"unit_id\":%d,\"flags\":%d,\"can_automate\":%s,\"read_only\":%s,\"hidden\":%s,\"normalized\":", in.unitId, in.flags,
                jb(in.flags & pc::kFlagCanAutomate), jb(in.flags & pc::kFlagReadOnly), jb(in.flags & pc::kFlagHidden));
        const bool block = r.got && (pc::dataNumber(r.v) || (!data.unread && data.is(r.info.id)));
        if (r.got && !block && pc::normalizedOk(r.v)) fprintf(f, "%.17g", r.v); else fputs("null", f);
        if (block) { fputs(",\"value_why\":", f); js(f, pc::kDataParameter); }
        if (r.got && !pc::normalizedOk(r.v)) fputs(",\"value_why\":\"controller_returned_a_non_finite_or_out_of_range_value\"", f);
        const auto& field = page.entries[k];
        const char* kwhy = !ok ? "controller_read_incomplete" : !keyConfirmed ? "plugin_parameter_route_unconfirmed_on_build" :
            unit.paramWhy ? unit.paramWhy : field.why ? field.why : (!field.eligible || field.count != 1) ? "no_matching_native_parameter" : nullptr;
        if (!kwhy) fprintf(f,",\"automation_native_key\":%u",field.key);
        else { fputs(",\"automation_native_key\":null,\"automation_native_key_why\":",f); js(f,kwhy); }
        fputc('}', f);
    }
    fputs("]}", f); emitCalls(f);
    fputs(",\"references\":{\"controller_owned_by_this_request\":true,\"released\":", f); fputs(jb(c.released), f);
    fputs("},\"writes_performed\":false,\"project_saved\":false,\"host_calls_this_request\":0,", f); emitPLevel(f); fputs(",\"host_verified_on_build\":false}", f);
}

#include "host16_plugin_values.inc"
#include "host16_strip_eq.inc"

// ── set_plugin_parameter ──
static const wchar_t* pjournal() { return mw::journalPath(); }
static uint64_t ownerPriorityHistory(uintptr_t root) {
    if (!root || !synth_observation::staticServed() || !wr::granted(1)) return 0;
    static wr::History stamp;
    return wr::guardedHistory(stamp, root) ? stamp.token : 0;
}
// A clean transition to Read, or a different existing history witness while Read
// is active, invites one fresh targeted ownership check. Neither is an edit veto.
// h0 and h1 are the two existing observations. They never authorize a write.
struct StaticPriority {
    bool requested=false, checkedOn=false, sawHistory=false, refresh=false, fault=false;
    bool insert=false;
    const char* refreshReason() const {
        return insert ? "insert_priority_refresh_required" : "instrument_priority_refresh_required";
    }
    int live=-1;
    unsigned long long prior=0;
    bool parse(const char* text,const char* end) {
        if (!text) return true;    // old PP2 form
        constexpr char head[]=":expected_read=", history[]=":read_history=";
        if (text>=end || static_cast<size_t>(end-text)<sizeof(head)) return false;
        const char* bit=text+sizeof(head)-1;
        if (*bit!='0' && *bit!='1') return false;
        requested=true;
        checkedOn=(*bit=='1');
        if (++bit==end) return true;
        if (!checkedOn || static_cast<size_t>(end-bit)<sizeof(history) ||
            strncmp(bit,history,sizeof(history)-1) || !pc::hex(bit+sizeof(history)-1,end,16,prior) || !prior)
            return false;
        sawHistory=true;
        return true;
    }
    bool revisit(uintptr_t channel, unsigned long long before) {
        if (!requested) return false;
        live=-1; refresh=false;
        // The same pinned channel switch as mw::observe. No new resolver, owner walk or SDK call.
        auto read=[&] { NativeRegionCacheScope regions;
            const float value=mw::memberBool(channel+mp::kFields[6].offset);
            if (value==0.f || value==1.f) live=value==1.f ? 1 : 0;
        };
        if (!H16_GUARD(read,"host16_static_priority") || live<0) { live=-1; fault=true; return true; }
        // parse accepts a strictly positive prior. A missing current
        // observation (0) cannot confirm it. With no prior, keep the v1 path.
        refresh=live==1 && (!checkedOn || (sawHistory && prior!=before));
        return refresh;
    }
    static void token(FILE* f,unsigned long long t) {
        if (t) fprintf(f,"\"%llx\"",t); else fputs("null",f);
    }
    void emit(FILE* f, unsigned long long before, unsigned long long after) const {
        if (!requested) return;
        fputs(insert ? ",\"insert_priority\":" : ",\"instrument_priority\":", f);
        fprintf(f,"{\"checked_on\":%s,\"read_at_gate\":%s,\"owner_refresh_required\":%s,"
                  "\"prior_history\":", jb(checkedOn),live<0?"null":jb(live!=0),jb(refresh));
        token(f,prior); fputs(",\"history_before\":",f); token(f,before);
        fputs(",\"history_after\":",f); token(f,after); fputc('}',f);
    }
};
static void opSet(FILE* f, const char* op, unsigned long long requestId) {
    if (!needPLevel(f, 2)) return;
    static pc::SetRequest q; rc::resetInPlace(q);
    constexpr char suffix[] = ":instrument_static=";
    const char* scopeTail = op ? strstr(op, suffix) : nullptr;
    // Sampler Track uses the same controller gesture and ownership check.
    // The new spelling is opt-in. An ordinary instrument request cannot
    // acquire a sampler (or conversely) even with the same controller class.
    constexpr char samplerSuffix329[] = ":sampler_static=";
    const char* samplerTail329 = op ? strstr(op, samplerSuffix329) : nullptr;
    if (samplerTail329 && scopeTail) return prefuse(f,"instrument_static_scope_invalid");
    if (samplerTail329) scopeTail=samplerTail329;
    const char* intentClass = scopeTail ? scopeTail + (samplerTail329 ? sizeof(samplerSuffix329) : sizeof(suffix)) - 1 : nullptr;
    if (samplerTail329 && strcmp(intentClass,"D1B42E80F1124DFEAFEDE2480EFB4298"))
        return prefuse(f,"sampler_static_class_mismatch");
    StaticPriority priority;
    std::string scopedWire;
    if (intentClass) {
        if (!synth_observation::staticServed() || strlen(op)>=bridge_ceiling::kWireBytes ||
            strlen(intentClass)!=32 || strspn(intentClass,"0123456789ABCDEF")!=32)
            return prefuse(f,"instrument_static_scope_unavailable");
        const char* atRead=strstr(op,":expected_read=");
        if ((samplerTail329 && !atRead) || !priority.parse(atRead,scopeTail)) return prefuse(f,"instrument_static_read_scope_invalid");
        scopedWire.assign(op,static_cast<size_t>((atRead ? atRead : scopeTail)-op));
    }
    // The exact same guarded Insert, never the instrument resolver or a Strip.
    // A plain numeric edit remains a single PP2 request; the existing value CAS
    // remains mandatory on an explicitly supplied prior and any continuation.
    constexpr char insertSuffix[] = ":insert_priority=1";
    const char* insertTail = op ? strstr(op,insertSuffix) : nullptr;
    if (insertTail) {
        if (intentClass || !au::ownerLaneServed() || strlen(op)>=bridge_ceiling::kWireBytes ||
            strcmp(insertTail,insertSuffix)) return prefuse(f,"insert_static_scope_unavailable");
        const char* atRead=strstr(op,":expected_read=");
        if (!atRead || !priority.parse(atRead,insertTail))
            return prefuse(f,"insert_static_read_scope_invalid");
        priority.insert=true;
        scopedWire.assign(op,static_cast<size_t>(atRead-op));
    }
    if (const char* why = pc::parseSet((intentClass || priority.insert) ? scopedWire.c_str() : op, q)) return prefuse(f, why);
    if (priority.insert && (q.slot<0 || q.slot>15 || !q.guard))
        return prefuse(f,"insert_static_scope_missing");
    if (intentClass && (q.slot!=pc::kInstrument || !q.guard || !q.hasExpectedBefore))
        return prefuse(f,"instrument_static_scope_missing");
    if (q.epoch != mx::epoch) return prefuse(f, "stale_session_track_id");
    if (::host16_slot_kind::isStrip(q.slot) && !mw::channelStripOpen()) return prefuse(f, host16::strip::kNotObserved, host16::strip::kResolver);
    if (!q.guard) return prefuse(f, "plugin_target_instance_required", "use the active root and the two tokens from inspect_plugin_parameters");
    if (const char* refusal = hostCallRefusal()) return prefuse(f, refusal);
    static Registry g; static wr::History h0, h1;
    if (!guardedRegistry(g) || !g.activeRoot) return prefuse(f, "no_current_project_identity");
    if (q.pid != GetCurrentProcessId() || mx::handlesRoot != g.activeRoot || q.root != g.activeRoot)
        return prefuse(f, "plugin_target_project_changed");
    // A parameter gesture is not a history edit: 15 checks project, slot, controller, table and guard, and reads neither the transport
    // nor the history (plugin_surface.inc:280-374). A take, playback, an open group or a moved history is no reason, before or after.
    bool h0Read = false;
    auto sampleBefore = [&] { h0Read = wr::guardedHistory(h0, g.activeRoot); };
    if (!priority.requested) sampleBefore();  // unchanged timing for old forms, insert and strip
    if (const char* busy = wr::userBusy(nullptr, nullptr, wr::Take::Free)) { ++ps.refusals; fputs("\"ok\":false,\"error\":\"host_busy\",\"busy_reason\":", f); js(f, busy); fputs(",\"yielded_to_user\":true,\"write_attempted\":false,\"host_calls_this_request\":0,", f); emitPLevel(f); fputs("}", f); return; }
    gateLogReset(); rc::resetInPlace(pcalls);
    static Node n; bool resolved = false, gated = false;
    synth_observation::Frame witness;
    if (intentClass) {
        if (samplerTail329)
            witness.primary325=synth_observation::Frame::PrimaryRead325::SamplerPayload;
        witness.serial=q.serial;
        witness.guard.present=true;
        witness.guard.pid=q.pid; witness.guard.root=q.root;
        witness.guard.node=q.node; witness.guard.controller=q.controller;
    }
    auto resolveSet = [&](Node& dest, bool again) {
        if (!intentClass) return resolveNode(q.serial,q.slot,dest);
        if (!resolveNodeWithEvidence(q.serial,q.slot,dest,&witness)) return false;
        if (const char* why=witness.bind(dest,again)) { dest.why=why; return false; }
        char actualClass[33]{};
        witness.binding.cid.print(actualClass);
        if (strcmp(intentClass,actualClass)) { dest.why=plugin_target_guard::instanceChanged; return false; }
        return true;
    };
    auto find = [&] { NativeRegionCacheScope regions; resolved = resolveSet(n,false); gated = resolved && gateNode(n, true); };
    if (!H16_GUARD(find, "host16_plugin_param_resolve")) return prefuse(f, "read_chain_guarded_read_fault");
    if (!resolved) { if (n.mismatch) { latch("plugin_param", n.why); pdrop("identity_mismatch"); } return prefuse(f, n.why, n.resolver); }
    if (q.guard && (q.pid != GetCurrentProcessId() || q.root != g.activeRoot)) return prefuse(f, "plugin_target_project_changed");
    if (q.guard && (q.node != n.node || q.controller != n.controller)) return prefuse(f, "plugin_target_instance_changed");
    if (!gated) { latch("plugin_param", gateLog.why ? gateLog.why : "plugin_gate_refused"); pdrop("gate_refused"); fputs("\"ok\":false,\"error\":\"plugin_call_gate_refused\",\"write_attempted\":false,\"gate\":", f); emitGateLog(f, true); fputs(",\"host_calls_this_request\":0,\"latched\":false}", f); return; }
    const bool sensitive = ::host16_slot_kind::isModulator(q.slot) && (q.id == kShaperCurve || q.id == kFollowerView);
    const DataParameter original = sensitive ? dataParameter(q.slot, n.node) : DataParameter{};
    if (original.is(q.id)) return original.unread
        ? prefuse(f, "modulator_class_unreadable_parameter_may_be_data", "read inspect_track_modulators and try again")
        : prefuse(f, pc::kDataParameter, "set it in Cubase, or use the Step Modulator for an exact shape");
    static Controller c;
    auto faultReply = [&](const char* phase) {
        releaseController(c);
        fprintf(f, "\"ok\":false,\"error\":\"controller_fault\",\"phase\":\"%s\",\"write_attempted\":%s", phase, jb(!strcmp(phase, "edit")));
        emitCalls(f); fputc(',', f); emitPLevel(f); fputs(",\"host_verified_on_build\":false}", f);
    };
    if (!acquire(n, c)) { if (pcalls.fault) return faultReply("acquire"); return prefuse(f, "controller_unavailable"); }
    double before = NAN;
    auto precondition = [&](bool checked) {
        if (!q.hasExpectedBefore) return;
        fprintf(f,",\"expected_before_checked\":%s,\"expected_before_normalized\":%.17g",jb(checked),q.expectedBefore);
        if (checked) fprintf(f,",\"expected_before_matched\":%s",jb(before==q.expectedBefore));
    };
    auto rejectRead = [&](const char* why) {
        releaseController(c);
        if (pcalls.fault || !c.released) return faultReply("release");
        ++ps.refusals;
        fputs("\"ok\":false,\"operation\":\"set_plugin_parameter\",\"error\":",f); js(f,why);
        fprintf(f,",\"param_id\":%u,\"outcome\":\"not_submitted\",\"write_attempted\":false,"
                "\"setter_called\":false,\"host_notification_attempted\":false,\"result_unknown\":false,"
                "\"automatic_retry_allowed\":false,\"host_calls_this_request\":0,\"project_touched\":false,"
                "\"references\":{\"controller_released\":true}",q.id);
        if (pc::normalizedOk(before)) fprintf(f,",\"before_normalized\":%.17g",before);
        precondition(pc::normalizedOk(before));
        emitSlot(f,q.serial,q.slot);
        emitNodeMembers(f,n,false); // captured identity only, no fresh reads after release
        if (priority.refresh) {
            emitVerification(f,g.activeRoot,true);
            priority.emit(f,h0Read ? h0.token : 0,0);
            fputs(",\"priority_continuation_after_lookup\":true,\"journal_committed\":true",f);
            if (priority.insert) {
                fprintf(f,",\"channel_epoch\":\"%llx\",\"requested_bits\":\"%08x\"",q.epoch,q.bits);
            } else {
                fputs(",\"instrument_class_id\":",f); js(f,intentClass);
            }
        }
        emitCalls(f); fputc(',',f); emitPLevel(f); fputs(",\"host_verified_on_build\":false}",f);
    };
    // (2) the id must be in the controller's own table; (4) a second full pass must agree (15). As 15: the first pass ends at the id
    // (plugin_surface.inc:302-306), a row that does not answer is skipped in both (:304, :348), and the second pass counts the id (:343-351).
    int skipped = 0;
    auto table = [&](int32_t& total, int32_t& step, int32_t& flags, int& seen, bool whole) {
        total = -1; step = -1; flags = 0; seen = 0; skipped = 0;
        if (!count(c, total)) return false;
        if (total < 0 || total > pc::kMaxParameterCount) return true;
        for (int32_t i = 0; i < total; ++i) {
            int32_t res = -1;
            if (!info(c,i,res)) return false;
            if (res != 0) { ++skipped; continue; }
            if (pinfo.id == q.id) { ++seen; step = pinfo.stepCount; flags = pinfo.flags; if (!whole) break; }
        }
        return true;
    };
    int32_t total = -1, step = -1, flags = 0; int seen = 0;
    if (!table(total, step, flags, seen, false)) return faultReply("table");
    auto refuseRel = [&](const char* why) { releaseController(c); if(pcalls.fault) faultReply("release"); else changedTarget(f,why); };
    auto stable = [&]() -> const char* {
        pcheck();
        if (ps.level < 2 || state.hostFault || state.latched || state.processLatched || hostCallRefusal())
            return "plugin_parameter_permission_changed";
        if (mx::epoch != q.epoch || !currentRoot(g.activeRoot)) return "plugin_target_project_changed";
        static Node current; bool same=false;
        auto look=[&]{ NativeRegionCacheScope regions; same = resolveSet(current,true) && sameNode(current,n); };
        if (!H16_GUARD(look,"host16_plugin_param_recheck") || !same) return "plugin_target_instance_changed";
        // Node and controller addresses can survive a class change. The current
        // class must still identify the same numeric cell, even when it reads 0.
        if (sensitive) {
            const DataParameter now = dataParameter(q.slot, current.node);
            if (now.unread) return "modulator_class_unreadable_parameter_may_be_data";
            if (!(now.cid == original.cid)) return "plugin_target_instance_changed";
        }
        return nullptr;
    };
    if (total < 0 || total > pc::kMaxParameterCount) return refuseRel("parameter_count_out_of_bounds");
    if (!seen) {
        releaseController(c); if (pcalls.fault) return faultReply("release");
        char extra[64] = {}; if (skipped) snprintf(extra, sizeof(extra), ",\"unreadable_parameter_rows\":%d", skipped);   // the id may be in one of them
        return prefuse(f, "unknown_parameter_id", nullptr, extra);
    }
    if (flags & pc::kFlagReadOnly) return refuseRel("parameter_read_only");
    if (flags & pc::kFlagHidden) return refuseRel("parameter_hidden");
    if (!getNorm(c, q.id, before)) return faultReply("read");
    if (pc::dataNumber(before)) { before = NAN; return rejectRead(pc::kDataParameter); }
    if (!pc::normalizedOk(before)) return refuseRel("nonfinite_controller_value");
    // Compare the source of the producer's intent before even accepting a same-value no-op.
    // The existing second getNorm immediately before beginEdit still closes the journal window.
    if (q.hasExpectedBefore && before!=q.expectedBefore) return rejectRead("plugin_parameter_changed_since_read");
    const double target = pc::fromWire(q.value, step);
    if (std::fabs(before - target) < 1e-7) {
        releaseController(c);
        if (pcalls.fault) return faultReply("release");
        if (const char* lost=stable()) return changedTarget(f,lost);
        puse();
        fputs("\"ok\":true,\"operation\":\"set_plugin_parameter\",\"route\":\"component_handler\",\"changed\":false,\"write_attempted\":false,\"error\":null",f);
        emitSlot(f,q.serial,q.slot); emitNodeMembers(f,n); emitVerification(f,g.activeRoot,true);
        if (priority.requested) sampleBefore();  // no gesture or h1
        priority.emit(f,h0Read ? h0.token : 0,0);
        fprintf(f,",\"param_id\":%u,\"step_count\":%d,\"flags\":%d,\"before_normalized\":%.17g,\"target_normalized\":%.17g,\"after_controller\":%.17g,\"accepted_controller_normalized\":%.17g",
                q.id,step,flags,before,target,before,before);
        precondition(true);
        fputs(",\"controller_sync_verified\":true,\"host_notification_attempted\":false,\"verification_scope\":\"controller_readback_only\",\"processor_state_verified\":false",f);
        emitCalls(f); fputs(",\"host_calls_this_request\":0,\"project_touched\":false,",f); emitPLevel(f); fputs("}",f); return;
    }
    int32_t total2 = -1, step2 = -1, flags2 = 0; int seen2 = 0;
    if (!table(total2, step2, flags2, seen2, true)) return faultReply("table");
    if (total2 != total || seen2 != 1 || step2 != step || flags2 != flags) return refuseRel("parameter_table_changed");
    // (5) durable journal before any edit call
    const wchar_t* jp = pjournal(); FILE* j = nullptr;
    if (!jp || _wfopen_s(&j, jp, L"ab") || !j) return refuseRel("plugin_journal_unavailable");
    fprintf(j, "{\"request\":%llu,\"kind\":\"plugin_parameter\",\"host\":\"cubase16\",\"phase\":\"param_before\",\"channel_serial\":%u,\"slot\":%d,\"param\":%u,\"before\":%.17g,\"target\":%.17g,\"route\":\"component_handler\"}\n",
            requestId, q.serial, q.slot, q.id, before, target);
    if (!mw::journalCommit(j)) { fclose(j); return refuseRel("plugin_journal_commit_failed"); }
    // Flushes and third-party reads can dispatch work. Revalidate the full lease after the last read.
    double current = NAN;
    const char* drift = !getNorm(c,q.id,current) ? "controller_fault" :
                        pc::dataNumber(current) ? pc::kDataParameter :
                        (!pc::normalizedOk(current) || current!=before) ? "plugin_parameter_changed_before_edit" :
                        stable();
    if (drift) {
        fprintf(j, "{\"request\":%llu,\"phase\":\"param_finished\",\"ok\":false,\"error\":\"%s\"}\n", requestId,drift);
        mw::journalCommit(j); fclose(j); return refuseRel(drift);
    }
    if (priority.requested) sampleBefore();  // after journal, final CAS and instance check
    if (priority.revisit(n.channel,h0Read ? h0.token : 0)) {
        // Close the prepared record before exposing an explicit zero-submission continuation.
        const int done=fprintf(j,"{\"request\":%llu,\"phase\":\"param_finished\",\"ok\":false,"
                               "\"error\":\"%s\",\"submitted\":false}\n", requestId,
                               priority.fault ? "read_chain_guarded_read_fault" : priority.refreshReason());
        const bool flushed=done>0 && mw::journalCommit(j);
        const int closed=fclose(j);
        if (!flushed || closed!=0) return refuseRel("plugin_finished_journal_commit_failed");
        if (priority.fault) return refuseRel("read_chain_guarded_read_fault");
        return rejectRead(priority.refreshReason());
    }
    // (6) the host handler (gated host code) around the controller write
    using Begin = int32_t (*)(void*, uint32_t); using Perform = int32_t (*)(void*, uint32_t, double);
    const uintptr_t tb = ptarget(n.handler, n.eq ? "pp.EQ@1152.slot3" : "pp.InternalEffect@1152.slot3"), tp = ptarget(n.handler, n.eq ? "pp.EQ@1152.slot4" : "pp.InternalEffect@1152.slot4"),
        te = ptarget(n.handler, n.eq ? "pp.EQ@1152.slot5" : "pp.InternalEffect@1152.slot5");
    if (!tb || !tp || !te) { fprintf(j, "{\"request\":%llu,\"phase\":\"param_finished\",\"ok\":false,\"error\":\"gate\"}\n", requestId); mw::journalCommit(j); fclose(j); latch("plugin_param", "handler_gate_refused"); pdrop("gate_refused"); return refuseRel("plugin_call_gate_refused"); }
    int32_t beginR = -1, setR = -1, performR = -1, endR = -1; double accepted = NAN, after = NAN; bool begun = false, notified = false, hostFault = false;
    const unsigned long long callsBefore = state.hostCalls;
    auto host = [&](const char* where, auto&& fn) {
        auto body = [&] { fn(); };
        ++state.hostCalls; ++ps.hostCalls;
        if (!H16_GUARD(body, where)) { hostFault = true; state.hostFault = true; latch("plugin_param", "read_chain_guarded_fault_during_host_call"); pdrop("host_fault"); return false; }
        return true;
    };
    const char* error = nullptr;
    bool setterSkipped = false;
    static eqsync::Run eq; eq = eqsync::Run{}; if (n.eq) eqsync::begin(n, c, eq);
    if (!pcalls.fault && host("host16_plugin_param_begin", [&] { beginR = reinterpret_cast<Begin>(callAddress(tb))(reinterpret_cast<void*>(n.handler), q.id); })) begun = beginR == 0;
    if (!begun) error = hostFault ? "read_chain_guarded_fault_during_host_call" : "plugin_begin_edit_failed";
    else {
        if (sensitive) {
            error = stable();
            setterSkipped = error != nullptr;
        }
        if (!setterSkipped) {
            ++ps.writes;
            if (!setNorm(c, q.id, target, setR)) error = "controller_fault";
            else if (!getNorm(c, q.id, accepted)) error = "controller_fault";
            else if (pc::dataNumber(accepted)) { accepted = NAN; error = "plugin_accepted_non_numeric_parameter"; }
            else if (setR != 0) error = "plugin_controller_set_failed";
            else if (!pc::normalizedOk(accepted)) error = "plugin_controller_accepted_value_invalid";
            else if (host("host16_plugin_param_perform", [&] { performR = reinterpret_cast<Perform>(callAddress(tp))(reinterpret_cast<void*>(n.handler), q.id, accepted); })) { notified = true; if (performR != 0) error = "plugin_perform_edit_failed"; }
            else error = "read_chain_guarded_fault_during_host_call";
        }
        // every successful begin is closed (15), unless the host itself faulted
        if (!hostFault && !host("host16_plugin_param_end", [&] { endR = reinterpret_cast<Begin>(callAddress(te))(reinterpret_cast<void*>(n.handler), q.id); }))
            error = "read_chain_guarded_fault_during_host_call";
        if (!hostFault && endR != 0) error = "plugin_end_edit_failed";
        if (!setterSkipped && !hostFault && !pcalls.fault && !getNorm(c, q.id, after)) error = "controller_fault";
        if (pc::dataNumber(after)) { after = NAN; error = "plugin_final_parameter_non_numeric"; }
    }
    if (n.eq && !hostFault) eqsync::finish(n, eq, !error && notified && !pcalls.fault);
    if (!hostFault) releaseController(c);
    if (pcalls.fault && !error) error = "controller_fault";
    const bool safe = !hostFault && !pcalls.fault && c.released;
    const char* stale = safe ? stable() : nullptr;
    if (stale && !error) error = stale;
    const bool bound = safe && !stale;
    // A settled display alone cannot verify the value sent to performEdit.
    // Compare each observation to the same native step, allowing normal float error.
    auto matchesTarget = [&](double v) {
        return pc::normalizedOk(v) && (step > 0 ?
            std::floor(v*step+.5) == std::floor(target*step+.5) : std::fabs(v-target) <= 1e-6);
    };
    const bool inconsistent = bound && !error && notified && matchesTarget(after) && !matchesTarget(accepted);
    if (inconsistent) error = "plugin_notification_and_controller_disagree";
    const bool readbackOk = bound && !error && begun && notified && beginR == 0 && setR == 0 && performR == 0 &&
                            endR == 0 && matchesTarget(after) && std::fabs(after-target) <= 1e-6;
    if (readbackOk) ++ps.verified; else if (!error) error = "plugin_parameter_readback_not_verified";
    const bool changed = pc::normalizedOk(after) && after != before;
    const bool unknown = hostFault || inconsistent || (begun && (!bound || endR != 0 || !pc::normalizedOk(after)));
    const bool hOk = bound && h0Read && wr::guardedHistory(h1, g.activeRoot);   // a fact in the reply, never a verdict
    const int printed = fprintf(j, "{\"request\":%llu,\"phase\":\"param_finished\",\"param\":%u,\"ok\":%s,\"changed\":%s,\"result_unknown\":%s,\"restored\":false,\"error\":\"%s\"}\n",
        requestId,q.id,jb(readbackOk),jb(changed),jb(unknown),error ? error : "none");
    const bool committed = printed > 0 && mw::journalCommit(j);
    const bool journalOk = fclose(j)==0 && committed;
    puse();
    fprintf(f, "\"ok\":%s,\"operation\":\"set_plugin_parameter\",\"route\":\"component_handler\",\"changed\":%s,\"restored\":false,\"write_attempted\":%s",
            jb(readbackOk && journalOk), jb(changed), jb(begun));
    emitSlot(f,q.serial,q.slot);
    emitVerification(f,g.activeRoot,bound);
    if (setterSkipped) fputs(",\"setter_called\":false", f);
    priority.emit(f,h0Read ? h0.token : 0,hOk ? h1.token : 0);
    fprintf(f,",\"result_unknown\":%s,\"automatic_retry_allowed\":false,\"edit_closed\":%s,\"journal_committed\":%s",
            jb(unknown),jb(begun && endR==0 && !hostFault),jb(journalOk));
    fprintf(f, ",\"param_id\":%u,\"step_count\":%d,\"flags\":%d,\"before_normalized\":%.17g,\"target_normalized\":%.17g,\"after_controller\":",
            q.id, step, flags, before, target);
    if (pc::normalizedOk(after)) fprintf(f, "%.17g", after); else fputs("null", f);
    precondition(true);
    fputs(",\"accepted_controller_normalized\":", f); if (pc::normalizedOk(accepted)) fprintf(f, "%.17g", accepted); else fputs("null", f);
    if (skipped) fprintf(f, ",\"unreadable_parameter_rows\":%d", skipped);
    fprintf(f, ",\"controller_set_result\":%d,\"controller_sync_verified\":%s,\"host_notification_attempted\":%s,\"handler_results\":{\"begin\":%d,\"perform\":%d,\"end\":%d}",
            setR, jb(readbackOk), jb(notified), beginR, performR, endR);
    fputs(",\"error\":", f); js(f, error ? error : journalOk ? nullptr : "plugin_finished_journal_commit_failed");
    fputs(",\"verification_scope\":\"controller_readback_and_api_sequence\",\"processor_state_verified\":false,\"addressing_verified\":\"controller_table_identity_only\"", f);
    if (n.eq) eqsync::emit(f, eq);
    emitNodeMembers(f, n,bound); emitCalls(f);
    fprintf(f, ",\"host_calls_this_request\":%llu,\"normal_call_sequence\":[\"handler@1152 slot3 beginEdit\",\"controller slot15 setParamNormalized (plug-in)\",\"controller slot14 getParamNormalized (plug-in)\",\"handler@1152 slot4 performEdit\",\"handler@1152 slot5 endEdit\"]",
            state.hostCalls - callsBefore);
    fputs(",\"references\":{\"node_handler_access\":\"from memory, none taken\",\"controller_released\":", f); fputs(jb(c.released), f);
    fprintf(f,"},\"project_history_checked\":%s,\"project_history_unchanged\":%s,"
            "\"mixconsole_history_checked\":false,\"scoped_undo_verified\":false,"
            "\"undo\":\"Cubase manages history. No undo entry for this gesture was verified.\",",
            jb(hOk),hOk ? jb(h1.token==h0.token) : "null");
    emitPLevel(f); fprintf(f,",\"project_touched\":%s,\"host_verified_on_build\":false}",unknown?"null":jb(begun));
}

// ── the rung: report-only pass, raise / lower, ladder ──
static void opTargets(FILE* f, const char* op) {
    if (*wr::argsOf(op)) return prefuse(f, "plugin_target_report_takes_no_arguments");
    ps.approval = false; gateLogReset();
    bool allOk = state.report.passed;
    fputs("\"ok\":true,\"read_only\":true,\"report_only\":true,\"targets\":[", f);
    for (size_t i = 0; i < mp::kPluginTargetCount; ++i) {
        const auto& e = mp::kPluginTargets[i];
        cg::GateResult gr;
        auto body = [&] { NativeRegionCacheScope regions; gr = cg::check(state.report.image, state.base, 0, &e, e.role == calls::Role::Call, Reader{}, state.base + e.vtableRva); };
        if (!state.report.passed) gr.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_plugin_param_report")) { rc::resetInPlace(gr); gr.why = "read_chain_guarded_read_fault"; }
        if (!gr.ok) allOk = false;
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, e.id); fputs(",\"role\":", f); js(f, cg::roleName(e.role)); fprintf(f, ",\"gate_ok\":%s,\"why\":", jb(gr.ok)); js(f, gr.why); fputc('}', f);
    }
    ++ps.reports;
    const bool readTop = state.probeLevel == rc::kMaxProbeLevel && !state.latched;
    const bool ladder2 = ps.level == 1 && wr::granted(1) && wr::ws.stepHistory;
    ps.approvalEpoch = state.scopeEpoch; ps.approvalRoot = scopeRoot(); ps.approvalW1Drops = wr::ws.w1Drops;
    ps.approval = !ps.faulted && ps.level < kMaxPluginLevel && allOk && readTop && (ps.level == 0 || ladder2) && wr::freshProject(ps.approvalRoot, ps.approvalEpoch);
    ps.approvalMs = nowMs(); ps.approvalDrops = state.drops; noteActivity();
    fprintf(f, "],\"trust_class\":\"third_party_plugin_code\",\"plugin_controller_pinned\":false,\"all_targets_match\":%s,\"read_level_3\":%s,\"approves_only_plugin_parameter_level\":%s,\"next_plugin_parameter_level_approved\":%s,\"approval_expires_in_ms\":%llu,\"host_calls_this_request\":0,",
            jb(allOk), jb(readTop), ps.level == 0 ? "1" : ps.level == 1 ? "2" : "null", jb(ps.approval), kApprovalMs);
    emitPLevel(f); fputc(',', f); issueNonce(f); fputc('}', f);
}
static void opSetLevel(FILE* f, const char* op) {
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
    } else malformed = true;
    const unsigned before = ps.level;
    auto answer = [&](bool ok, const char* why) {
        fprintf(f, "\"ok\":%s,\"plugin_parameter_level\":%u,\"previous_plugin_parameter_level\":%u,\"plugin_parameter_level_name\":", jb(ok), ps.level, before); js(f, kPluginLevelNames[ps.level]);
        fputs(",\"error\":", f); js(f, why); fputs(",\"host_state_changed\":false,\"bridge_local_state_only\":true}", f);
    };
    if (malformed) return answer(false, "plugin_parameter_level_request_malformed");
    if (wanted > kMaxPluginLevel) return answer(false, "plugin_parameter_level_must_be_0_1_or_2");
    if (wanted <= ps.level) { if (wanted < ps.level) { ++ps.drops; ps.lastDrop = "lowered_by_request"; ps.level = wanted; ps.approval = false; ps.raisedAtMs = 0; } return answer(true, nullptr); }
    if (wanted > ps.level + 1) return answer(false, "plugin_parameter_level_raises_one_rung_at_a_time");
    if (ps.faulted) return answer(false, "plugin_rung_latched_for_process_after_a_plugin_fault");
    if (state.processLatched) return answer(false, "probe_latched_for_process_after_cpp_exception");
    if (!hasPid || !hasNonce) return answer(false, "plugin_parameter_raise_requires_pid_and_nonce_from_status_or_report");
    if (!state.nonceOutstanding || nonce != state.nonce) return answer(false, "plugin_parameter_raise_nonce_stale_or_replayed");
    state.nonceOutstanding = false;
    if (pid != GetCurrentProcessId()) return answer(false, "plugin_parameter_raise_pid_is_not_this_process");
    if (nowMs() - state.nonceIssuedMs > kNonceLifetimeMs) return answer(false, "plugin_parameter_raise_nonce_expired");
    if (state.probeLevel != rc::kMaxProbeLevel || state.latched) return answer(false, "read_probe_level_3_required");
    if (wanted == 2 && (!wr::granted(1) || !wr::ws.stepHistory)) return answer(false, "write_level_1_and_a_passed_inspect_undo_history_required");
    if (!ps.approval) return answer(false, "run_inspect_plugin_parameter_targets_until_every_row_matches");
    if (nowMs() - ps.approvalMs > kApprovalMs || ps.approvalDrops != state.drops) { ps.approval = false; return answer(false, "plugin_rung_report_only_approval_expired"); }
    if (!wr::freshProject(ps.approvalRoot, ps.approvalEpoch) || (wanted == 2 && ps.approvalW1Drops != wr::ws.w1Drops)) {
        ps.approval = false; return answer(false, "plugin_approval_scope_changed");
    }
    ps.grantEpoch = ps.approvalEpoch;
    ps.approval = false; ps.raisedAtMs = nowMs(); ps.level = wanted; ps.readDropsAtRaise = state.drops; ps.writeDropsAtRaise = wr::ws.w1Drops; puse();
    answer(true, nullptr);
}
static void opLadder(FILE* f, const char* op) {
    if (*wr::argsOf(op)) return prefuse(f, "inspect_plugin_parameter_ladder_takes_no_arguments");
    fputs("\"ok\":true,\"read_only\":true,", f); emitPLevel(f);
    fprintf(f, ",\"approval\":%s,\"faulted\":%s,\"fault_call\":", jb(ps.approval), jb(ps.faulted)); js(f, ps.faultCall);
    fprintf(f, ",\"counters\":{\"host_calls\":%llu,\"plugin_calls\":%llu,\"reads\":%llu,\"writes\":%llu,\"verified\":%llu,\"faults\":%llu,\"slow_calls\":%llu,\"max_call_ms\":%llu,\"refusals\":%llu,\"drops\":%llu},\"last_drop\":",
            ps.hostCalls, ps.pluginCalls, ps.reads, ps.writes, ps.verified, ps.faults, ps.slowCalls, ps.maxCallMs, ps.refusals, ps.drops);
    js(f, ps.lastDrop);
    fputs(",\"trust_class\":\"third_party_plugin_code: the VST3 controller is called through the public ABI on this (UI) thread; every call contained (SEH + C++), timed and checked; a fault latches this rung for the process\"", f);
    fputs(",\"controller_thread\":\"the bridge's initialize (UI) thread, as 15\",\"lifetime\":\"node, handler and access re-read from memory per request (no reference); the controller QI'd per request and released before the reply\"", f);
    fputs(",\"served\":["
          "\"inspect_master_loudness_h3\","
          "\"prepare_master_loudness\","
          "\"inspect_plugin_parameters\",\"inspect_plugin_parameter_values\",\"inspect_plugin_program_lists\",\"inspect_plugin_state_snapshot\",\"set_plugin_parameter\"],\"insert_effect_classes\":[\"VstCtrlInternalEffect\"],\"refused\":{\"VstCtrlExternalEffect\":\"external hardware effect: it has no VST3 controller\",\"set_plugin_parameters\":\"batch form not wired\",\"set_instrument_parameter\":\"use set_plugin_parameter with slot instrument on a verified channel class\"},\"host_calls_this_request\":0}", f);
}

static void opNoteCatalog(FILE*,const char*);
static void opPreset(FILE*,const char*,bool);
static void opInsertPreset(FILE*,const char*,bool,uint64_t);
#include "host16_h3_observe217.inc"
// PP1, 16.0.5.174. Only materialize BigMeter on an actual request and an
// independently observed empty VU. No panel, transport, reset, enable or setter.
// H3 obtains its own controller and remains an observation-only operation.
namespace meter_start483 {
namespace p4m = mw::p4;
static constexpr const char* kOperation = "prepare_master_loudness";
struct Attempt {
    unsigned calls = 0;
    bool entered = false;
    unsigned long long epoch = 0;
    uintptr_t result = 0;
};
static constexpr uintptr_t kVuController = 0x4576c20;
static constexpr uintptr_t kChildMethod = 0x2ca6a50;
static constexpr uintptr_t kBigController = 0x4577350;
static constexpr const char* kVuName = ".?AVVSTVUChannel@Steinberg@@";
static constexpr const char* kMeterName = ".?AVVstCtrlBigMeter@Steinberg@@";

// Only a failed in-flight lookup of this same owner is unresolved. Never retain
// a VU, a controller, its getter return value, or any interface across requests.
static uint64_t unresolvedOwner=0;
static uint64_t ownerMark(const p4m::Request& q,const p4m::LoudnessProbe& src) {
    p4m::Hash tag;
    tag.add(q.root); tag.add(state.scopeEpoch); tag.add(src.mixer); tag.add(src.vu);
    return tag.h ? tag.h : 1;
}
static bool mixerStillOwns(const p4m::LoudnessProbe& initial) {
    uintptr_t current = 0;
    return rdv(state.base+::host16::mixer::kMixerGlobalRva,current) &&
           current && current==initial.mixer &&
           p4m::vtIs(current,::host16::mixer::kMixerVt0);
}

static const char* provide(const p4m::Request& q, const p4m::LoudnessProbe& initial, Attempt& attempt) {
    const uintptr_t vu = initial.vu;
    const uintptr_t controller = vu + 64;
    uintptr_t target = 0;
    auto check = [&] {
        NativeRegionCacheScope regions;
        uintptr_t owner=0, cached=0, vt=0, method=0;
        if (!mixerStillOwns(initial) || !rdv(initial.mixer+0xe60,owner) || owner!=vu ||
            !p4m::versions395::role(vu,0,0x4576728,kVuName) ||
            !p4m::versions395::role(vu,64,kVuController,kVuName) ||
            !rdv(vu+0x1808,cached) || cached ||
            !rdv(controller,vt) || vt!=state.base+kVuController ||
            !rdv(vt+6*sizeof(uintptr_t),method) || method!=state.base+kChildMethod ||
            rc::imageClass(state.report.image,method)!=rc::AddressClass::ImageCode) return;
        target=method;
    };
    if (!H16_GUARD(check,"host16_meter_controller_role")) return "meter_provider_role_unreadable";
    if (!target) return "provider_absent";
    if (q.pid!=GetCurrentProcessId() || q.root!=mx::handlesRoot ||
        state.scopeEpoch!=attempt.epoch || hostCallRefusal()) return "meter_owner_changed_before_prepare";
    const auto owner=ownerMark(q,initial);
    if (unresolvedOwner==owner) return "previous_meter_prepare_unconfirmed";
    rc::resetInPlace(pcalls);
    using Lookup=void*(__fastcall *)(void*,const char*);
    suspendNativeRegionCache();
    if (!contained("VU.namedMeter",[&] {
        unresolvedOwner=owner;
        attempt.entered=true;
        ++attempt.calls;
        mw::mcall();
        // Same synchronous IController lookup used for R44. Only compare
        // its result with the VU-owned cache. There is no acquired SDK ref here.
        attempt.result=reinterpret_cast<uintptr_t>(
            reinterpret_cast<Lookup>(target)(reinterpret_cast<void*>(controller),"bigMeter"));
    })) return "meter_provider_call_failed";
    return nullptr;
}

static bool sameChild(uintptr_t vu, uintptr_t big, const Attempt& attempt) {
    return big && attempt.result==big+16 &&
           p4m::versions395::role(vu,64,kVuController,kVuName) &&
           p4m::versions395::role(big,0,0x4577280,kMeterName) &&
           p4m::versions395::role(big,16,kBigController,kMeterName);
}

static void unconfirmed(FILE* f, const char* why, const Attempt& attempt) {
    fputs("\"ok\":false,\"operation\":\"prepare_master_loudness\",\"error\":", f);
    js(f,why);
    fprintf(f,",\"host_calls_this_request\":%u,\"result_unknown\":true,"
        "\"automatic_retry_allowed\":false,\"project_touched\":false,\"writes_performed\":0}", attempt.calls);
}
static void run(FILE* f, p4m::Text wire) {
    p4m::Request q{};
    if (!p4m::scope(wire,q) || !wire.empty()) return p4m::refusal(f,"expected_pid_and_root_required");
    if (!needPLevel(f,1)) return;
    if (const char* e=hostCallRefusal()) return p4m::refusal(f,e);
    const auto epoch=state.scopeEpoch;
    p4m::LoudnessProbe initial{};
    auto observe = [&]() -> const char* {
        if (const char* e=p4m::peekLoudness(initial)) return e;
        if (!initial.vu) return "VU_channel_absent";
        return nullptr;
    };
    if (!p4m::observe(f,q,observe)) return;
    if (state.scopeEpoch!=epoch) return p4m::refusal(f,"meter_owner_changed_before_prepare");
    Attempt attempt{};
    attempt.epoch=epoch;
    bool created=false;
    // Another reader or Cubase's own UI might have created it between the audit and here.
    if (!initial.big) {
        if (!currentRoot(q.root) || ps.faulted || !ps.level || hostCallRefusal())
            return p4m::refusal(f,"meter_owner_changed_before_prepare");
        const char* why = provide(q,initial,attempt);
        if (why) {
            if (!attempt.entered && !attempt.calls) return p4m::refusal(f,why);
            return unconfirmed(f,why,attempt);
        }
        if (!attempt.entered && !attempt.calls) return p4m::refusal(f,"meter_provider_not_invoked");
        if (!attempt.entered || attempt.calls!=1) return unconfirmed(f,"meter_provider_result_unknown",attempt);
        if (!currentRoot(q.root) || state.scopeEpoch!=epoch || hostCallRefusal()) return unconfirmed(f,"project_changed_during_meter_prepare",attempt);
        // No full second mixer census. The normal H3 call resolves the controller on its own.
        uintptr_t vu=0, big=0;
        bool same=false;
        auto peek=[&] {
            NativeRegionCacheScope regions;
            same=mixerStillOwns(initial) && rdv(initial.mixer+0xe60,vu) && vu==initial.vu && p4m::vtIs(vu,0x4576728)
                 && rdv(vu+0x1808,big) && sameChild(vu,big,attempt);
        };
        if (!H16_GUARD(peek,"host16_meter_start_observe"))
            return unconfirmed(f,"meter_owner_unreadable_after_prepare",attempt);
        if (!same) return unconfirmed(f,
            vu!=initial.vu ? "meter_owner_changed_after_prepare" :
            (!big && !attempt.result) ? "meter_named_controller_not_found" :
            !big ? "meter_not_cached_after_prepare" :
            !attempt.result ? "meter_created_without_returned_controller" :
            "meter_named_controller_identity_unconfirmed",attempt);
        // A verified preparation is complete. A later genuine empty meter
        // can be initialized again, in this project or another one.
        unresolvedOwner=0;
        ++ps.reads;
        created=true;
    } else if (unresolvedOwner==ownerMark(q,initial)) {
        // The independently re-resolved current owner now has a valid cached table.
        unresolvedOwner=0;
    }
    puse();
    fprintf(f,"\"ok\":true,\"operation\":\"%s\",\"expected_pid\":%u,\"active_root\":\"%llx\","
        "\"same_project_verified\":true,\"host_calls_this_request\":%u,\"project_touched\":false,"
        "\"writes_performed\":0,\"meter_created\":%s,\"meter_present\":true,"
        "\"controller_matched\":%s,"
        "\"runtime_only\":true,\"reset_called\":false,\"setter_called\":false}",
        kOperation,q.pid,static_cast<unsigned long long>(q.root),attempt.calls,jb(created),created?"true":"null");
}
} // namespace meter_start483
static constexpr const char* kPluginOps[] = {
    "prepare_master_loudness",
    "inspect_master_loudness_h3",
    "plan_strip_parameter_group", "inspect_plugin_parameter_ladder", "inspect_plugin_parameter_targets", "set_plugin_parameter_level", "inspect_plugin_parameters", "inspect_plugin_parameter_values", "inspect_plugin_program_lists", "inspect_instrument_note_expression_types", "inspect_plugin_state_snapshot", "inspect_insert_preset_targets", "apply_insert_preset", "set_plugin_parameter"};
static unsigned long long requestSerial = 0;
}  // namespace pp

static bool pluginParamOwns(const char* op, size_t n) {
    for (const char* name : pp::kPluginOps) if (strlen(name) == n && !memcmp(name, op, n)) return true;
    return false;
}
static void pluginParamDispatch(FILE* f, const char* op, size_t n) {
    using namespace pp;
    pcheck();
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    if (is("inspect_plugin_parameter_ladder")) return opLadder(f, op);
    if (is("inspect_plugin_parameter_targets")) return opTargets(f, op);
    if (is("set_plugin_parameter_level")) return opSetLevel(f, op);
    if (ps.inFlight) { ++ps.refusals; fputs("\"ok\":false,\"error\":\"plugin_call_in_flight\",\"why\":\"a plug-in call of an earlier request has not returned (it pumped messages)\",\"write_attempted\":false,\"host_calls_this_request\":0}", f); return; }
    struct Flight { Flight() { ps.inFlight = true; } ~Flight() { ps.inFlight = false; } } flight;
    if (is("inspect_master_loudness_h3")) return h3217::run(f,op+n);
    if (is("prepare_master_loudness")) return meter_start483::run(f,op+n);
    if (is("inspect_plugin_parameters")) return opInspect(f, op);
    if (is("inspect_plugin_parameter_values")) return opValues(f, op);
    if (is("plan_strip_parameter_group")) return stripplan::run(f, op);
    if (is("inspect_instrument_note_expression_types")) return opNoteCatalog(f,op);
    if (is("inspect_plugin_program_lists")) return opPreset(f,op,true);
    if (is("inspect_plugin_state_snapshot")) return opPreset(f,op,false);
    if (is("inspect_insert_preset_targets")) return opInsertPreset(f,op,false,0);
    if (is("apply_insert_preset")) return opInsertPreset(f,op,true,++requestSerial);
    if (is("set_plugin_parameter")) return opSet(f, op, ++requestSerial);
    fputs("\"ok\":false,\"error\":\"plugin_parameter_operation_not_routed\"}", f);
}
static void pluginParamStatus(FILE* f) {
    pp::pcheck();
    fprintf(f, ",\"plugin_parameters\":{\"compiled\":true,\"plugin_parameter_level\":%u,\"plugin_parameter_level_name\":", pp::ps.level); js(f, pp::kPluginLevelNames[pp::ps.level]);
    fprintf(f, ",\"writes\":%llu,\"verified\":%llu,\"faulted\":%s,\"details\":\"inspect_plugin_parameter_ladder\"}", pp::ps.writes, pp::ps.verified, jb(pp::ps.faulted));
}
static bool pluginParamWritesPerformed() { return pp::ps.writes != 0; }
