#pragma once
// R18-C (2026-12-22): MIXER VALUE WRITES on the 16 bridge, open with the R16-W1 write ladder. Seen live: README, "Seen live". Included by host16_read_chain.inc inside namespace host16_read_chain, after
// host16/host16_write.inc (it uses the chain's guarded reads and gates, the R14-D mixer walk (namespace mx) and the
// W1 ladder, history read and yields (namespace wr)). Routed through W1's writeOwns / writeDispatch.
//
// Operations:
//   inspect_mixer_write_ladder              rung state, wired fields, refused fields / ops with their live resolvers (no call)
//   inspect_mixer_write_targets             report-only pass of every mixer write row (each write gates its own rows again)
//   set_mixer_write_level:<0|1|2>[:pid=<pid>:nonce=<16 hex>]   the level follows the write level; this only limits it, or lifts the limit
//   set_mixer_field_raw:<the 15 wire>       MW1: the 15 compare-and-set of one channel / send value (15 ids and shapes)
//   the other 15 mixer / plug-in write ids  refused by name, with the observation that would resolve each (profile)
//
// What a write is (mirrors 15 mixer-field-cas.inc setMixerFieldRaw; 15: parameterInScope + slot 15/29/15 + release):
//   * The value is the Binding::Value member EMBEDDED in the channel (or ASendSlot) at its profiled offset (R16-S6 V):
//     the 15 lookup resolves the same keys to the same member, plus an AddRef the caller releases. The bridge takes
//     the member from memory instead (no lookup call, so no reference is taken and none is left to release), and
//     requires what the lookup would have established: exact class (@0 and @16 vtables + RTTI), owner == the channel /
//     send primary and tag == the descriptor tag (bound by the host), a live channel (not dying), the key served for
//     the channel class (absent mask), the send slot below the LIVE Sends folder count.
//   * Host calls, exactly 15's: @16 slot 15 edit(true), slot 29 setValue(normalized, notify=true), slot 15 edit(false).
//     NOT read-only: they write the value, send BeginEdit / EndEdit to the owner, notify the global listener and the
//     owner's parameter-changed handler (what the fader drag reaches). Every row and every slot the bodies reach through
//     a vtable is gated (class + this offset + exact vtable + slot + pin + body digest) before the first call.
//   * Undo: no step in the PROJECT history. Whether Cubase adds a step to its MixConsole History is not known, on 15 or 16; both
//     histories are read before / after (memory) and reported. No native undo is claimed. The
//     receipt is a conditional compensating restore (the same op with expected / value swapped), never automatic.
//   * Yield: host busy, mouse button down, caret, transport recording, history busy, and a user gesture on THIS control
//     (edit depth > 0) -> host_busy, no call. Stale CAS (raw differs from expected_raw) -> refused, current raw reported.
namespace md {
static void modulatorLabel482(uintptr_t node, std::string& out);
// frame_raw is an observation, never a caller-supplied precondition. Only the
// channel dB command can carry it. Resolve a route lazily on actual movement.
struct FaderMotion279 {
    bool sampled=false, active=false;
    float cell=0, atSet=NAN, immediate=NAN;
    long long device=0, source=0;
    unsigned long long origin=0;
    int32_t key=0, parameter=0, polarity=0;
    double depth=0;
    bool current(const mx::MixRoot& live, uintptr_t channel, uint32_t tag);
};
}
// Every large structure is static (frame gate).
namespace mw {
namespace mp = host16::mixer_write_profile;
namespace mf = host16::mixer_write_profile::facts;
namespace mc = host16_mixer_write_core;
namespace wf = host16::write_profile::facts;
namespace wc = host16_write_core;
namespace is = host16::input_strip;
constexpr unsigned kMaxMixerWriteLevel = 2;
static const char* const kLevelNames[] = {"mixer_write_off", "mixer_value_writes", "mixer_value_writes_and_mixconsole_history"};
static constexpr const char* kMixerWriteOps[] = {"inspect_mixer_write_ladder", "inspect_mixer_write_targets", "set_mixer_write_level", "set_mixer_field_raw",
    "set_channel_parameter", "set_mixer_solo_transition", "set_insert_slot_bypass", "set_insert_slot_power", "inspect_insert_slot_controls",
    "set_mixer_volume_db", "undo_mixconsole_step", "redo_mixconsole_step", "inspect_mixconsole_history", "inspect_mixer_routing_destinations",
    "inspect_mixer_channel_meter",
    "inspect_mixer_channel_meters",
    "inspect_master_loudness",
    "inspect_midi_track_io",
    "inspect_midi_track_routing",
    "inspect_track_versions",
    "inspect_track_chord_follower",
    "edit_track_versions",
    "set_track_chord_follower",
    "duplicate_selected_tracks",
    "midi_output_routing",
    "vst_instrument_output_routing",
    "inspect_plugin_sidechain_activation",
    "inspect_plugin_sidechain_endpoints", "release_plugin_sidechain_snapshot", "set_plugin_sidechain_activation", "prepare_plugin_sidechain_sender",
    "assign_plugin_sidechain_send", "restore_plugin_sidechain_send_destination", "set_midi_track_io",
    "inspect_stack_layer_filters", "set_stack_layer_filters"};

// The level is not a ladder of its own any more: 15 has none, and every write proves its own rows and values. It follows the write
// level (1: values and routes, 2: also the MixConsole History commands). A caller may limit it with set_mixer_write_level.
struct MixerWriteState {
    unsigned level = 0, limit = kMaxMixerWriteLevel;
    unsigned long long grantEpoch = 0, m1Drops = 0;
    unsigned long long lastUseMs = 0, raisedAtMs = 0, readDropsAtRaise = 0, writeDropsAtRaise = 0;   // read by nothing; test_plugin_select16.inc (lane load) still sets them
    const char* lastDrop = nullptr; unsigned long long drops = 0, reports = 0, raiseRefusals = 0;
    unsigned long long hostCalls = 0, setterCalls = 0, writes = 0, verified = 0, refusals = 0, busy = 0, journalFailures = 0;
};
static MixerWriteState ms;
static void mdrop(const char* why) {
    if (ms.level) { ++ms.drops; ++ms.m1Drops; ms.lastDrop = why; }
    ms.level = 0;
}
// Asked again right before a host call: it only takes the level away.
static void mstill() {
    if (ms.level && (state.latched || state.processLatched || state.hostFault)) mdrop("read_chain_latched_or_faulted");
    if (ms.level && ms.grantEpoch != state.scopeEpoch) mdrop("active_project_changed");
    if (ms.level && !wr::granted(1)) mdrop("write_ladder_below_1");
    if (ms.level >= 2 && !wr::granted(2)) ms.level = 1;
}
// Called first by every mixer write operation, the status member and the table of levels.
static void mcheck() {
    mstill();
    const unsigned open = wr::granted(2) ? 2u : wr::granted(1) ? 1u : 0u, now = open < ms.limit ? open : ms.limit;
    if (now > ms.level) { ms.level = now; ms.grantEpoch = state.scopeEpoch; }
}
static void muse() { wr::wuse(); }
static void mcall() { ++state.hostCalls; ++ms.hostCalls; }

// ── gates over the mixer write profile (call_gate::check, as every other 16 call) ──
static const calls::CallTarget* mentry(const char* id) { for (const auto& t : mp::kTargets) if (!strcmp(t.id, id)) return &t; for (const auto& t : host16::input_strip::kSlots) if (!strcmp(t.id, id)) return &t; return nullptr; }
static bool mgate(uintptr_t object, const char* id, bool forCall) {
    const auto* e = mentry(id);
    if (!e || !object || !objectAddressOk(object)) {
        if (!gateLog.id) { gateLog.id = id; gateLog.why = !e ? "call_target_not_in_mixer_write_table" : "callee_object_not_in_committed_memory"; gateLog.object = object; }
        return false;
    }
    ++gateLog.checked;
    const auto g = cg::check(state.report.image, state.base, object, e, forCall, Reader{});
    if (!g.ok && !gateLog.id) { gateLog.id = id; gateLog.why = g.why; gateLog.object = object; if (g.seen.rttiOk) memcpy(gateLog.rtti, g.seen.rtti, sizeof(gateLog.rtti)); }
    return g.ok;
}
static uintptr_t mtarget(uintptr_t object, const char* id) { return mgate(object, id, true) ? state.base + mentry(id)->targetRva : 0; }
// Every row of one prefix ("mw.Value@0." ...) on one object: the slots the called bodies reach (never called).
static bool mgateAll(uintptr_t object, const char* prefix) {
    const size_t n = strlen(prefix); unsigned matched = 0;
    for (const auto& t : mp::kTargets) {
        if (strncmp(t.id, prefix, n)) continue;
        ++matched;
        if (!mgate(object, t.id, t.role == calls::Role::Call)) return false;
    }
    if (!matched && !gateLog.id) { gateLog.id = prefix; gateLog.why = "no_mixer_write_rows_for_this_class"; }
    return matched != 0;
}
static const char* shortClass(const char* rtti, char (&out)[64]) {   // ".?AVVSTAudioChannel@Steinberg@@" -> "VSTAudioChannel"
    out[0] = 0; if (!rtti || strncmp(rtti, ".?AV", 4)) return out;
    size_t i = 0; for (const char* p = rtti + 4; *p && *p != '@' && i + 1 < sizeof(out); ++p) out[i++] = *p;
    out[i] = 0; return out;
}

// ── replies (15 refusal shape + the rung members) ──
static void emitLevel(FILE* f) { fprintf(f, "\"mixer_write_level\":%u,\"mixer_write_level_name\":", ms.level); js(f, kLevelNames[ms.level]); fprintf(f, ",\"write_level\":%u", wr::ws.level); }
static void mrefuse(FILE* f, const char* why, const char* resolver = nullptr, const char* extra = nullptr) {
    ++ms.refusals;
    fputs("\"ok\":false,\"mutation_submitted\":false,\"setter_calls\":0,\"effect_verified\":false,\"result_unknown\":false,\"error\":", f); js(f, why);
    if (resolver) { fputs(",\"live_observation_that_resolves_it\":", f); js(f, resolver); }
    if (extra) fputs(extra, f);
    fputs(",\"executed\":false,\"host_calls_this_request\":0,", f); emitLevel(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}
static void mbusy(FILE* f, const char* why) {
    ++ms.busy; state.lastBusy = why; ++state.busyDeferrals;
    fputs("\"ok\":false,\"error\":\"host_busy\",\"busy_reason\":", f); js(f, why);
    fputs(",\"counted_as_failure\":false,\"retry\":\"later\",\"yielded_to_user\":true,\"mutation_submitted\":false,\"setter_calls\":0,\"executed\":false,\"host_calls_this_request\":0,", f);
    emitLevel(f); fputs(",\"project_touched\":false}", f);
}
static bool needMixerLevel(FILE* f) {
    if (ms.level >= 1) return true;
    ++ms.refusals;
    fprintf(f, "\"ok\":false,\"mutation_submitted\":false,\"setter_calls\":0,\"error\":\"mixer_write_level_1_required\",\"mixer_write_level\":%u,\"write_level\":%u,"
               "\"how\":\"raise the write level to 1; the mixer level follows it (set_mixer_write_level:1 if a caller lowered it)\","
               "\"executed\":false,\"host_calls_this_request\":0,\"project_touched\":false}", ms.level, wr::ws.level);
    return false;
}
static void num(FILE* f, float v) { if (std::isfinite(v)) fprintf(f, "%.9g", static_cast<double>(v)); else fputs("null", f); }

// ── the target: channel (and send / panner / insert slot) from memory, by the R14-D handle ──
// Direct: the value is the Binding::Value member itself (pass 1). Proxy (pass 2): the member is a ValueProxy (one class for
// pan, send pan, insert on, insert bypass: ctor 0x3aa9d00); the calls go to the proxy (as 15's lookup result is that
// same member), which forwards begin / set / end to its target [+0x48] (decoded: 0x3aa9ee0 / 0x3aaa830 -> 0x3aaa810 /
// 0x3aaa0f0); the readback reads the target. The target is re-read on every walk (setTarget can rebind it any time).
// Insert rows (not 15 mixer fields; the 15 insert ops address them by slot):
static constexpr mp::Field kInsertOnField = {"insert_power", "inserts:slot%d:on", mp::Owner::Channel, 0x348, mp::kClassValue, 0, 0u, 0, mp::Kind::Switch,
                                             mp::Path::Proxy, 0, 0, mp::kClassProxy, 0x1002, false};
// Dedicated descriptor and section. Use the same checked On proxy, never a bypass value.
static constexpr mp::Field kModulatorOnField=[] {
    auto v=kInsertOnField;
    v.name="modulator_power";
    v.key="modulators:slot%d:on";
    return v;
}();
static constexpr mp::Field kInsertBypassField = {"insert_bypass", "inserts:slot%d:bypass", mp::Owner::Channel, 0x398, mp::kClassValue, 0, 0u, 0, mp::Kind::Switch,
                                                 mp::Path::Proxy, 0, 0, mp::kClassProxy, 0x1006, false};
static_assert(kInsertOnField.offset == mf::kSlotOn && kInsertOnField.memberTag == mf::kSlotOnTag && kInsertBypassField.offset == mf::kSlotBypass &&
              kInsertBypassField.memberTag == mf::kSlotBypassTag, "insert member rows");
static constexpr mp::Field kInstrumentOnField = {"instrument_power", "Slot:on", mp::Owner::Channel, 0x348, mp::kClassValue, 0, 0u, 0, mp::Kind::Switch,
                                              mp::Path::Proxy, 0, 0, mp::kClassProxy, 0x1002, false};
static bool channelStripOpen() {   // host16_strip_profile.hpp
#ifdef HOST16_STRIP_TEST_OPEN
    return HOST16_STRIP_TEST_OPEN();   // offline harness only
#else
    return host16::strip::kObserved;
#endif
}
static bool stripPresetOpen() {
#ifdef HOST16_STRIP_TEST_PRESET
    return HOST16_STRIP_TEST_PRESET();   // offline harness only
#else
    return host16::strip::kPresetObserved;
#endif
}
static bool isInsert(const mp::Field* d) { return d == &kModulatorOnField || d == &kInsertOnField || d == &kInsertBypassField || d == &kInstrumentOnField; }

struct Target {
    uintptr_t channel = 0, send = 0, holder = 0, member = 0, value = 0, slotNode = 0, effect = 0;
    uintptr_t proxies[2] = {}; unsigned proxyCount = 0;
    uintptr_t valueOwner = 0; int valueOwnerClass = -1;   // proxy path: the final value's owner (null allowed) and its kParamOwners index
    int channelClass = -1; unsigned liveSends = 0, liveSlots = 0;
    uint32_t tag = 0;   // the tag a directly held value carries (the pre section: from the filter's own record or dictionary)
    const mp::ValueClass* mc = nullptr;   // the member's class (the calls)
    const mp::ValueClass* vc = nullptr;   // the final value's class (the readback)
    const char* why = nullptr; const char* resolver = nullptr; bool mismatch = false, unavailable = false;
    bool modulator = false;
    bool strip = false;   // found in the folder "Strips"
    bool boundByTarget = false;   // a slot switch whose owner or tag is not the expected one: only its target proves it
    uintptr_t memberOwner = 0;
    char bound[224] = {};   // what a member read that is not bound as expected (LIVE-FINDINGS F6)
};
#include "host16_plugin_slot_guard.inc"
struct Obs {
    bool ok = false; float raw = NAN, read = NAN, write = NAN, record = NAN, monitor = NAN;
    uint32_t flags = 0, tag = 0; int32_t refs = 0, depth = 0, memberRefs = 0; uintptr_t owner = 0, vt0 = 0, vt16 = 0, chain = 0;
};
static int channelClassOf(uintptr_t ch) {   // index into mp::kChannelClasses (exact @0 vtable + RTTI), -1 otherwise
    uintptr_t vt = 0;
    if (!rdv(ch, vt)) return -1;
    for (size_t i = 0; i < sizeof(mp::kChannelClasses) / sizeof(mp::kChannelClasses[0]); ++i) {
        if (vt != state.base + mp::kChannelClasses[i].vt0) continue;
        const char* why = nullptr;
        return rc::rttiIs(state.report.image, vt, mp::kChannelClasses[i].rtti, 0, Reader{}, &why) ? static_cast<int>(i) : -1;
    }
    return -1;
}
// A bool member of a channel (the related switches 15 reports): bit 8, or NaN when the member is not a pinned Value.
static float memberBool(uintptr_t at) {
    uintptr_t vt = 0; uint32_t flags = 0;
    if (!rdv(at, vt) || vt != state.base + mp::kValueClasses[mp::kClassValue].vt0 || !rdv(at + mf::kFlags, flags)) return NAN;
    return mc::boolNormalized(flags);
}
static bool exactClass(uintptr_t object, const mp::ValueClass& c) {
    uintptr_t v0 = 0, v16 = 0; const char* why = nullptr;
    return rdv(object, v0) && rdv(object + mf::kIface, v16) && v0 == state.base + c.vt0 && v16 == state.base + c.vt16 &&
           rc::rttiIs(state.report.image, v0, c.rtti, 0, Reader{}, &why) && rc::rttiIs(state.report.image, v16, c.rtti, 16, Reader{}, &why);
}
static const mp::ValueClass* classAmong(uintptr_t object, unsigned mask) {
    for (unsigned i = 0; i < sizeof(mp::kValueClasses) / sizeof(mp::kValueClasses[0]); ++i)
        if ((mask & (1u << i)) && exactClass(object, mp::kValueClasses[i])) return &mp::kValueClasses[i];
    return nullptr;
}
static uintptr_t chainSignature(const Target& t) {   // the proxy links as read now (any rebind changes it)
    uintptr_t s = 0, at = t.member;   // the member itself is the first link when it is a ValueProxy; proxies[] holds the inner ones
    const unsigned hops = (t.mc == &mp::kValueClasses[mp::kClassProxy] ? 1u : 0u) + t.proxyCount;
    for (unsigned i = 0; i < hops; ++i) { uintptr_t next = 0; if (!rdv(at + mf::kProxyTarget, next)) return 1; s = s * 31 + next; at = next; }
    return s;
}
static bool observeParameter313(const Target& t, const mp::Field* def, Obs& o) {
    rc::resetInPlace(o); o.raw = o.read = o.write = o.record = o.monitor = NAN;
    if (!t.value || !t.vc || !def) return false;
    if (!rdv(t.value, o.vt0) || !rdv(t.value + mf::kIface, o.vt16) || !rdv(t.value + mf::kFlags, o.flags) || !rdv(t.value + mf::kTag, o.tag) ||
        !rdv(t.value + mf::kOwner, o.owner) || !rdv(t.value + mf::kRefCount, o.refs) || !rdv(t.value + mf::kEditDepth, o.depth) ||
        !rdv(t.member + mf::kRefCount, o.memberRefs)) return false;
    if (o.vt0 != state.base + t.vc->vt0 || o.vt16 != state.base + t.vc->vt16) return false;
    o.chain = chainSignature(t);
    if (t.vc->floatValue) {
        float v = 0, lo = 0, hi = 0;
        if (!rdv(t.value + mf::kVolPlain, v) || !rdv(t.value + mf::kVolMin, lo) || !rdv(t.value + mf::kVolMax, hi)) return false;
        o.raw = mc::volumeNormalized(v, lo, hi);
    } else o.raw = mc::boolNormalized(o.flags);
    o.ok = std::isfinite(o.raw);
    return o.ok;
}
// A gesture additionally observes automation Write and any linked controls.
// A pure memory query never needs a different control to read its own value.
static bool observe(const Target& t, const mp::Field* def, Obs& o) {
    if (!observeParameter313(t,def,o)) return false;
    const uintptr_t ch = t.channel;
    o.write = memberBool(ch + mp::kFields[7].offset);   // writeEnable (15 reads it for every field: the automation guard)
    if (def->kind == mp::Kind::AutomationWrite) o.read = memberBool(ch + mp::kFields[6].offset);
    if (!strcmp(def->name, "recordEnable") || !strcmp(def->name, "monitor")) { o.record = memberBool(ch + mp::kFields[4].offset); o.monitor = memberBool(ch + mp::kFields[5].offset); }
    o.ok = std::isfinite(o.raw) && (isInsert(def) || mc::inputSwitch313(def) || std::isfinite(o.write));
    return o.ok;
}
// The member at holder+offset: exact member class, bound by the host to this holder (owner [+0x28] and tag [+0x24]);
// a proxy member is followed (at most two proxies: the internal-effect bypass is proxy -> proxy -> value) to a value of
// a class in finalMask; the final value's owner must be null or a profiled owner class (its slots are gated).
static bool bindMember(Target& t, uintptr_t holder, const mp::Field* def, unsigned finalMask) {
    t.holder = holder; t.member = holder + def->offset; t.mc = &mp::kValueClasses[def->memberClass];
    if (!exactClass(t.member, *t.mc)) { t.why = "mixer_value_member_class_differs_from_profile"; t.mismatch = true; return false; }
    uintptr_t owner = 0; uint32_t tag = 0;
    if (!rdv(t.member + mf::kOwner, owner) || !rdv(t.member + mf::kTag, tag)) { t.why = "mixer_value_member_unreadable"; return false; }
    const bool bound = owner == holder && tag == def->memberTag;
    if (!bound) {
        t.why = "mixer_value_not_bound_to_this_channel_by_the_host(owner_or_tag)";
        snprintf(t.bound, sizeof(t.bound), "read: owner %s(%llx), tag 0x%x; expected: this slot or channel, tag 0x%x%s",
                 owner == holder ? "as expected" : owner ? "another object" : "none", static_cast<unsigned long long>(owner), tag, def->memberTag,
                 isInsert(def) ? "" : ". Open the channel once in the MixConsole (the host binds the value), then read again");
        t.resolver = t.bound;
        // 15 finds a slot's switch by name ("Slot:on", "Inserts[n]:on") and tests neither owner nor tag. Here the target decides instead:
        // resolveInsert accepts the member only if it leads to this effect's own value.
        if (!isInsert(def)) { t.unavailable = true; return false; }
        t.boundByTarget = true; t.memberOwner = owner;
    }
    if (def->path == mp::Path::Direct) { t.value = t.member; t.vc = t.mc; t.valueOwner = owner; t.tag = def->tag; return true; }
    uintptr_t at = t.member;
    while (true) {
        uintptr_t next = 0;
        if (!rdv(at + mf::kProxyTarget, next)) { t.why = "proxy_target_unreadable"; return false; }
        if (!next) {
            t.why = "proxy_target_unbound(the host has bound no parameter to this control: a write would be a silent no-op)";
            t.resolver = t.boundByTarget ? t.bound : "insert / enable the object that serves this control (pan: the channel panner), then read again"; t.unavailable = true; return false;
        }
        if (!objectAddressOk(next)) { t.why = "proxy_target_not_in_committed_memory"; return false; }
        if (t.proxyCount < 2 && exactClass(next, mp::kValueClasses[mp::kClassProxy])) { t.proxies[t.proxyCount++] = next; at = next; continue; }
        t.vc = classAmong(next, finalMask);
        if (!t.vc) {
            t.why = "proxy_target_class_not_in_the_write_profile"; t.unavailable = true;
            t.resolver = "one live read of the vt0 RTTI of the proxy target ([member+0x48], and [[member+0x48]+0x48] for a nested proxy) on this control";
            return false;
        }
        t.value = next; break;
    }
    if (!rdv(t.value + mf::kOwner, t.valueOwner)) { t.why = "proxy_target_unreadable"; return false; }
    if (t.valueOwner) {
        uintptr_t ovt = 0; rdv(t.valueOwner, ovt);
        for (size_t i = 0; i < sizeof(mp::kParamOwners) / sizeof(mp::kParamOwners[0]); ++i) {
            const char* why = nullptr;
            if (ovt == state.base + mp::kParamOwners[i].vt0 && rc::rttiIs(state.report.image, ovt, mp::kParamOwners[i].rtti, 0, Reader{}, &why)) { t.valueOwnerClass = static_cast<int>(i); break; }
        }
        if (t.valueOwnerClass < 0) {
            t.why = "parameter_value_owner_class_not_profiled"; t.unavailable = true;
            t.resolver = "one live read of the RTTI of [[proxy target]+0x28] on this control (its slots 7 / 17 / 22 would then be profiled)";
            return false;
        }
    }
    return true;
}
// The Inserts folder of a channel (the child named "Inserts"; 15: the same structure walk) and the APluginSlot at index i.
static uintptr_t insertSlotOf(Target& t, int index) {
    const bool strips = ::host16_slot_kind::isStrip(index), modulators = ::host16_slot_kind::isModulator(index); index = ::host16_slot_kind::shown(index); t.strip = strips;
    const mx::MixKids k = mx::kids(t.channel);
    if (!k.ok) { t.why = k.why; return 0; }
    uintptr_t folder = 0; unsigned matches = 0;
    for (unsigned i = 0; i < k.count; ++i) { const uintptr_t x = mx::childAt(k, i); if (x && mx::classOf(x) >= 0 && mx::nameIs(x, strips ? "Strips" : modulators ? "Modulators" : "Inserts")) { if (!folder) folder = x; ++matches; } }
    if (matches != 1) { t.why = strips ? "strip_group_missing_or_ambiguous" : modulators ? (matches ? "ambiguous_modulators_folder" : "no_modulators_folder_on_channel_role") : matches ? "ambiguous_inserts_container" : "no_inserts_container_on_channel_role"; t.unavailable = true; return 0; }
    const mx::MixKids s = mx::kids(folder);
    if (!s.ok) { t.why = s.why; return 0; }
    t.liveSlots = s.count;
    if (static_cast<unsigned>(index) >= s.count) { t.why = strips ? "strip_slot_out_of_bounds" : modulators ? "modulator_slot_beyond_live_slot_count" : "insert_slot_beyond_live_slot_count"; t.unavailable = true; return 0; }
    const uintptr_t slot = mx::childAt(s, static_cast<unsigned>(index));
    uintptr_t vt = 0;
    if (!slot || !rdv(slot, vt) || vt != state.base + mf::kPluginSlotVt0 || mx::classOf(slot) < 0) { t.why = "insert_slot_not_an_APluginSlot"; t.mismatch = vt != 0 && slot != 0; return 0; }
    uint32_t type = 0, category = 0;
    const bool kindRead = rdv(slot + mf::kSlotMode, type) && rdv(slot + ::host16_slot_kind::kCategoryInSlot, category);
    if (strips && (!kindRead || !::host16_slot_kind::strip(type, category))) {
        t.why = "strip_menu_requires_current_stock_strip_binding"; t.unavailable = true; return 0; }
    // Same class and local index, different service. This check is common to empty
    // slots, controller reads, set/clear and parameter writes, before any call.
    const bool modObject = kindRead && ::host16_slot_kind::modulator(type, category);
    if (modulators != modObject) {
        t.why = modulators ? "modulator_slot_role_changed" : "insert_points_to_modulator_slot";
        t.unavailable = true; return 0;
    }
    return slot;
}
static bool resolveInsert(const mp::Field* def, int index, Target& t) {
    t.modulator=def==&kModulatorOnField;
    if (t.modulator!=::host16_slot_kind::isModulator(index)) {
        t.why="modulator_slot_descriptor_mismatch"; t.unavailable=true; return false;
    }
    uintptr_t slot=0;
    if (def==&kInstrumentOnField) {
        if (index!=0 || (t.why=getInstrumentSlot(t.channel,slot))!=nullptr) {t.unavailable=true;return false;}
        t.liveSlots=1;
    } else slot=insertSlotOf(t,index);
    if (!slot) return false;
    t.slotNode = slot;
    uintptr_t effect = 0; int32_t mode = 0;
    if (!rdv(slot + mf::kSlotEffect, effect) || !rdv(slot + mf::kSlotMode, mode)) { t.why = "insert_slot_unreadable"; return false; }
    if (!effect) { t.why = "insert_slot_empty"; t.unavailable = true; return false; }
    uint32_t category = 0;
    if (!rdv(slot + ::host16_slot_kind::kCategoryInSlot, category)) { t.why = "insert_slot_unreadable"; return false; }
    if (!::host16_slot_kind::isStrip(index) && ::host16_slot_kind::strip(static_cast<uint32_t>(mode), category)) { t.why = "insert_slot_in_strip_mode_not_served_on_16(bind 0x1636830 binds both proxies to slot+0x620)"; t.unavailable = true; return false; }
    // 15 reads the plug-in node as the slot node's only child; the bind routine uses [slot+0x260]: both must agree
    const mx::MixKids kk = mx::kids(slot);
    if (!kk.ok || kk.count != 1 || mx::childAt(kk, 0) != effect) {
        t.why = "insert_slot_child_is_not_the_bound_effect"; t.unavailable = true;
        t.resolver = "one live read: [slot+0x260] equals the slot node's single child on an occupied insert"; return false;
    }
    uintptr_t evt = 0; rdv(effect, evt);
    const bool external = evt == state.base + mf::kExternalEffectVt0, eq = ::host16_slot_kind::isStrip(index) && evt == state.base + host16::strip::kEqVt0, internal = eq || evt == state.base + mf::kInternalEffectVt0;
    if ((!external && !internal) || (!eq && mx::classOf(effect) < 0)) { t.why = "insert_effect_class_not_profiled_for_writes"; t.unavailable = true; return false; }
    t.effect = effect;
    const unsigned valueOnly = 1u << mp::kClassValue, valueOrParam = valueOnly | (1u << mp::kClassParam);
    if (def == &kModulatorOnField || def == &kInsertOnField || def == &kInstrumentOnField) {
        if (!bindMember(t, slot, def, valueOnly)) return false;
        if (t.modulator) {
            uint32_t tag461=0;
            if (!internal || external || t.proxyCount || t.value!=effect+mf::kEffectOnValue ||
                t.valueOwner!=effect || t.valueOwnerClass<0 || !rdv(t.value+mf::kTag,tag461) ||
                tag461!=mf::kSlotOnTag) {
                t.why="modulator_on_value_binding_unverified"; t.unavailable=true; return false;
            }
        }
        // the host binds +0x348 to effect@0[59](0x1002) = VstCtrlEffect +0x2e0 (descriptor 0x5516420[0]): pointer equality
        if (t.proxyCount || t.value != effect + mf::kEffectOnValue) { t.why = "insert_power_target_is_not_the_effect_on_value"; t.unavailable = true; return false; }
        t.why = t.resolver = nullptr; return true;
    }
    if (!bindMember(t, slot, def, internal ? valueOrParam : valueOnly)) return false;
    if (external && t.boundByTarget && t.valueOwner != effect) { t.unavailable = true; return false; }   // why and resolver: what was read
    if (external && t.proxyCount) { t.why = "insert_bypass_target_unexpected_proxy_on_external_effect"; t.unavailable = true; return false; }
    if (internal) {
        uintptr_t inner = 0;
        if (!rdv(effect + mf::kInternalBypassProxy, inner) || t.proxyCount != 1 || t.proxies[0] != inner) {
            t.why = "insert_bypass_target_is_not_the_internal_effect_bypass_proxy"; t.unavailable = true;
            t.resolver = "one live read of [[effect+0x850]+0x48] vt0 on a bypassed stock insert (expected Value@Binding 0x4825c90 or VstParamValue 0x4385d80)"; return false;
        }
    }
    t.why = t.resolver = nullptr; return true;
}
#include "host16_input_strip.inc"
static bool resolve(const mp::Field* def, int slot, unsigned serial, Target& t, mx::MixRoot& root) {
    rc::resetInPlace(t);
    mx::resetRequest();
    if (!mx::pinsOk()) { t.why = mx::pinFailure; t.mismatch = true; return false; }
    mx::findRoot(root);
    if (root.error) { t.why = root.error; t.mismatch = mx::mismatch; return false; }
    uintptr_t want = 0, wantVt = 0;
    for (unsigned i = 0; i < mx::handleCount; ++i) if (mx::handles[i].serial == serial) { want = mx::handles[i].primary; wantVt = mx::handles[i].vt0; break; }
    if (!want) { t.why = "mixer_field_project_or_channel_unavailable"; t.resolver = "inspect_mixer_channel_state gives the track_id of each channel"; return false; }
    bool listed = false;
    for (unsigned i = 0; i < root.ch.count && !listed; ++i) listed = mx::childAt(root.ch, i) == want;
    uintptr_t vt = 0;
    if (!listed || !rdv(want, vt) || vt != wantVt || mx::classOf(want) < 0) { t.why = "mixer_field_project_or_channel_unavailable"; return false; }
    t.channel = want;
    t.channelClass = channelClassOf(want);
    if (t.channelClass < 0 && def->owner == mp::Owner::Channel && def->path == mp::Path::Direct && !def->hop && !isInsert(def) && !is::of(def)) {
        // VCA and VU: the value is taken where the other classes hold it, and only if exactly that value, bound to this channel, is there.
        // 15 writes a VCA fader through the same lookup as every channel (mixer-field-cas.inc). The owner slots of the VCA class have no
        // row of their own; the bridge does not call them, the host does.
        if (exactClass(want + def->offset, mp::kValueClasses[def->memberClass])) return bindMember(t, want, def, 1u << def->valueClass);
        t.why = "value_is_not_where_the_profiled_channel_classes_hold_it"; t.unavailable = true; return false;
    }
    if (t.channelClass < 0) { t.why = "mixer_field_channel_class_not_profiled_for_writes"; t.unavailable = true;
        t.resolver = "VCA and VU channels: a sealed map with the value member offsets of the class and its owner slots 7 / 17 / 22"; return false; }
    uint8_t dying = 0;
    if (!rdv(want + mf::kChannelDying, dying) || (dying & mf::kChannelDyingBit)) { t.why = "mixer_field_project_or_channel_unavailable"; return false; }
    if (isInsert(def)) return resolveInsert(def, slot, t);
    if (const auto* strip = is::of(def)) return resolveStrip(*strip, t);
    if (def->absentBit & mp::kChannelClasses[t.channelClass].absent) { t.why = "mixer_field_parameter_unavailable"; t.unavailable = true; return false; }
    uintptr_t holder = want;
    if (def->owner == mp::Owner::Send) {
        unsigned matches = 0;
        const uintptr_t folder = mx::sendsFolder(want, matches);
        if (matches != 1) { t.why = matches ? "ambiguous_send_container" : "no_send_container_on_channel_role"; t.unavailable = true; return false; }
        const mx::MixKids k = mx::kids(folder);
        if (!k.ok) { t.why = k.why; return false; }
        t.liveSends = k.count;
        if (static_cast<unsigned>(slot) >= k.count) { t.why = "send_slot_beyond_live_send_count"; t.unavailable = true; return false; }
        t.send = mx::childAt(k, static_cast<unsigned>(slot));
        uintptr_t svt = 0;
        if (!t.send || !rdv(t.send, svt) || svt != state.base + mp::kSendSlotVt0 || mx::classOf(t.send) < 0) { t.why = "send_slot_not_an_ASendSlot"; return false; }
        if (def->sendFlag) {
            uint32_t sf = 0;
            if (!rdv(t.send + mf::kSendFlags, sf) || !(sf & def->sendFlag)) { t.why = "mixer_field_parameter_unavailable"; t.unavailable = true; return false; }
        }
        holder = t.send;
    }
    if (def->hop) {   // the panner: channel +0x1650 / send +0x260 (VstCtrlPanner; the send one is a run-time class gate)
        uintptr_t p = 0, pvt = 0;
        if (!rdv(holder + def->hop, p)) { t.why = "panner_pointer_unreadable"; return false; }
        if (!p) { t.why = "no_panner_on_this_channel_or_send"; t.unavailable = true; return false; }
        if (!rdv(p, pvt) || pvt != state.base + def->hopVt0 || mx::classOf(p) < 0) {
            t.why = def->owner == mp::Owner::Send ? "send_panner_class_differs(the [send+0x260] class gate refused)" : "channel_panner_class_differs_from_profile";
            t.resolver = "one live read of [[send+0x260]] == VstCtrlPanner vt 0x45442a0 on a stereo send with a panner"; t.unavailable = true; return false;
        }
        holder = p;
    }
    return bindMember(t, holder, def, 1u << def->valueClass);
}
// The 15 solo context of the whole Channels census (memory): serials, solo and soloDefeat bits in census order; the 16
// frame adds the mute cell; "others" leaves the target channel out (the mute-only policy).
struct Frames { unsigned long long solo = 0, frame = 0, others = 0; };
struct SoloCell { unsigned serial = 0; float solo = NAN, defeat = NAN, mute = NAN, write = NAN; uintptr_t channel = 0; std::string kind; uintptr_t vt228 = 0; };   // NAN: the channel has no such switch
using SoloCells = std::vector<SoloCell>;
// A comparison uses only this action's initial census. Keep the public frame
// and mute-context tokens unchanged. Never consult peer Write for a mute.
static bool soloFrames(const mx::MixRoot& root, uintptr_t target, Frames& out, SoloCells* cells = nullptr,
                       const SoloCells* initial228 = nullptr, bool contextOnly228 = false, bool refreshSerial228 = false) {
    if (initial228 && initial228->size()!=root.ch.count) return false;
    mc::SoloContext c, all, others;
    if (cells) cells->clear();
    for (unsigned i = 0; i < root.ch.count; ++i) {
        const uintptr_t ch = mx::childAt(root.ch, i);
        if (!ch) return false;
        // A class without a row (VCA, VU) stays in the frame. Its switches are read where the profiled classes hold theirs, and count
        // only if the object there is exactly that switch, bound to this channel; else the frame says the channel has none to read.
        const int cls = mx::classOf(ch) >= 0 ? channelClassOf(ch) : -1;
        auto ours = [&](uint32_t offset, uint32_t tag) { uintptr_t o = 0; uint32_t g = 0; return cls >= 0 || (rdv(ch + offset + mf::kOwner, o) && o == ch && rdv(ch + offset + mf::kTag, g) && g == tag); };
        auto cell = [&](uint32_t offset, uint32_t tag) { return ours(offset, tag) ? memberBool(ch + offset) : NAN; };
        // A previously pruned handle may have a new serial even at the same address.
        // Avoid another linear search of the handle table for every channel.
        const auto* first228 = initial228 ? &(*initial228)[i] : nullptr;
        uintptr_t vt228=0;
        if (cells || first228) rdv(ch,vt228);
        if (first228 && (first228->channel!=ch || first228->vt228!=vt228)) return false;
        const unsigned serial = first228 && !refreshSerial228 ? first228->serial : mx::serialFor(ch);
        if (!serial || (first228 && first228->serial!=serial)) return false;
        c.addChannel(serial); all.addChannel(serial); if (ch != target) others.addChannel(serial);
        const bool soloServed = cls < 0 ? ours(mp::kFields[1].offset, mp::kFields[1].tag) : !(mp::kChannelClasses[cls].absent & mp::kAbsentSolo);
        uintptr_t vt = 0; uint32_t flags = 0;
        const bool soloOk = soloServed && rdv(ch + mp::kFields[1].offset, vt) && vt == state.base + mp::kValueClasses[mp::kClassSolo].vt0 && rdv(ch + mp::kFields[1].offset + mf::kFlags, flags);
        const float solo = soloOk ? mc::boolNormalized(flags) : 0.0f;
        c.addSwitch(soloOk, solo); all.addSwitch(soloOk, solo); if (ch != target) others.addSwitch(soloOk, solo);
        const float defeat = cell(0x900, 0x409);   // soloDefeat (R16-D2 member 0x409 / 0x900)
        c.addSwitch(std::isfinite(defeat), std::isfinite(defeat) ? defeat : 0.0f); all.addSwitch(std::isfinite(defeat), std::isfinite(defeat) ? defeat : 0.0f);
        const float mute = cell(mp::kFields[0].offset, mp::kFields[0].tag);
        all.addSwitch(std::isfinite(mute), std::isfinite(mute) ? mute : 0.0f);
        if (cells || first228) {
            const float w228 = contextOnly228 ? NAN : cell(mp::kFields[7].offset, mp::kFields[7].tag);
            // A known change in W matters for Solo. A fixed W=1 is a normal host gesture.
            if (first228 && std::isfinite(first228->write) && std::isfinite(w228) && first228->write!=w228)
                return false;
            if (cells) {
                static mx::MixName kind;
                const bool named = !contextOnly228 && mx::readName(ch, kind);
                cells->push_back({serial, soloOk ? solo : NAN, defeat, mute, w228, ch, named ? kind.text : "", vt228});
            }
        }
    }
    out.solo = c.value(); out.frame = all.value(); out.others = others.value(); return true;
}
static bool sameCell(float a, float b) { return a == b || (!std::isfinite(a) && !std::isfinite(b)); }

// ── the journal (15 control-journal.jsonl, in this host's profile directory) ──
static const wchar_t* journalPath() {
#if defined(HOST16_MIXER_WRITE_TEST_JOURNAL)
    return HOST16_MIXER_WRITE_TEST_JOURNAL();
#elif defined(HOST16_READ_CHAIN_TEST_BASE)
    return nullptr;   // an offline consumer of the chain without a journal hook: no journal, so every write is refused (fail closed)
#else
    static wchar_t path[1200];
    if (!bridgeProfileLogPath[0] || wcslen(bridgeProfileLogPath) >= 1100) return nullptr;
    wcscpy_s(path, bridgeProfileLogPath);
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash) return nullptr;
    slash[1] = 0;
    wcscat_s(path, L"control-journal.jsonl");
    return path;
#endif
}
static bool journalCommit(FILE* j) { return j && !ferror(j) && fflush(j) == 0 && _commit(_fileno(j)) == 0; }
static void emitObs(FILE* f, const mc::Request& r, const Obs& o) {
    fputs("{\"raw\":", f); num(f, o.raw); fputs(",\"display\":null", f);
    if (r.definition->kind == mp::Kind::SendPosition) { fputs(",\"position\":", f); js(f, mc::sendPosition(o.raw)); }
    if (mc::isAutomationWrite(r)) { fputs(",\"automation_read_raw\":", f); num(f, o.read); fputs(",\"automation_write_raw\":", f); num(f, o.write); }
    if (!strcmp(r.field, "recordEnable") || !strcmp(r.field, "monitor")) { fputs(",\"record_enable_raw\":", f); num(f, o.record); fputs(",\"monitor_raw\":", f); num(f, o.monitor); }
    fputc('}', f);
}
static void emitCompensationStep(FILE* f, const mc::Request& r, const char* field, int slot, float expected, float value, int expectedRead = -1) {
    fprintf(f, "\"set_mixer_field_raw:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:field=%s:send_slot=%d:expected_raw=%.9g:value=%.9g",
            r.pid, r.root, r.epoch, r.serial, field, slot, static_cast<double>(expected), static_cast<double>(value));
    if (expectedRead >= 0) fprintf(f, ":expected_read=%d", expectedRead);
    fputc('"', f);
}
static void emitCompensation(FILE* f, const mc::Request& r, const Obs& before, const Obs& after) {
    fputs("{\"kind\":\"conditional_parameter_restore\",\"atomic\":false,\"scope\":", f);
    js(f, mc::isAutomationWrite(r) ? "target_channel_read_and_write_modes" : "requested_field_only");
    fputs(",\"operations\":[", f);
    if (before.raw != after.raw) {
        if (!r.definition->fieldCas) {   // a key reached only by set_channel_parameter: the compensation is that op
            fprintf(f, "\"set_channel_parameter:%llx-%u|r|%.9g:", r.epoch, r.serial, static_cast<double>(before.raw));
            char key[64]; snprintf(key, sizeof(key), r.definition->key, r.slot); fputs(key, f); fputc('"', f);
        } else {
            emitCompensationStep(f, r, r.field, r.slot, after.raw, before.raw, mc::isAutomationWrite(r) ? static_cast<int>(after.read) : -1);
            if (mc::isAutomationWrite(r) && before.read != after.read) { fputc(',', f); emitCompensationStep(f, r, "readEnable", 0, after.read, before.read); }
        }
    }
    fputs("]}", f);
}

// ── the one write routine every value op uses (15: parameterInScope + slot 15 / 29 / 15 + release) ──
#include "host16_track_mix_scope.inc"
// A sidechain connect can span routing, gain and enable. Compare the destination
// of this *same* slot, including after beginEdit. No menu preparation or
// enumeration (both may pump the UI) is allowed between the compare and setter.
struct SendScope {
    bool required=false, hasLevel=false;
    int32_t destination=0;
    float level=0;
    bool split(const char*& op,char (&plain)[513]) {
        const char* at=strstr(op,":send_destination=");
        if (!at) return true;
        const size_t n=static_cast<size_t>(at-op);
        if (!n || n>=sizeof(plain)) return false;
        const char* s=at+sizeof(":send_destination=")-1;
        const char* end=s+(*s=='-'?1:0);
        const size_t digits=strspn(end,"0123456789");
        if (!digits || digits>10) return false;
        end+=digits;
        const long long signedValue=strtoll(s,nullptr,10);
        if (signedValue<INT32_MIN || signedValue>INT32_MAX) return false;
        destination=static_cast<int32_t>(signedValue);
        char expected[24]; snprintf(expected,sizeof(expected),"%d",destination);
        if (strlen(expected)!=static_cast<size_t>(end-s) || strncmp(expected,s,end-s)) return false;
        if (*end) {
            int used=0;
            if (sscanf_s(end,":send_level=%f%n",&level,&used)!=1 || !used || end[used] ||
                !std::isfinite(level) || level<0 || level>1) return false;
            hasLevel=true;
        }
        memcpy(plain,op,n);plain[n]=0;op=plain;required=true;
        return true;
    }
    bool matches(const Target& t,const mp::Field* def) const {
        if (!required) return true;
        if (!def || def->owner!=mp::Owner::Send || !t.send || t.send!=t.holder ||
            (strcmp(def->name,"send_on") && strcmp(def->name,"send_volume"))) return false;
        const uintptr_t b=t.send+mf::kBusSend;
        int32_t current=0, role=0;
        uintptr_t owner=0,vt0=0,vt16=0;
        if (!rdv(b,vt0) || vt0!=state.base+mf::kBusVt0 || !rdv(b+mf::kIface,vt16) || vt16!=state.base+mf::kBusVt16 ||
            !rdv(b+mf::kBusOwner,owner) || !owner || (owner!=t.send && owner!=t.channel) ||
            !rdv(b+mf::kBusRole,role) || role!=0x2713 ||
            !rdv(b+mf::kBusCurrent,current) || current!=destination) return false;
        if (!hasLevel) return true;
        if (strcmp(def->name,"send_on")) return false;
        const auto* gain=mc::fieldNamed("send_volume");
        Target g; g.channel=t.channel; g.send=t.send; g.channelClass=t.channelClass;
        Obs o;
        return gain && gain->owner==mp::Owner::Send && bindMember(g,t.send,gain,1u<<gain->valueClass) &&
               observe(g,gain,o) && o.depth==0 && o.raw==level;
    }
    void emit(FILE* f,bool stable) const {
        if (!required) return;
        fprintf(f,",\"send_destination\":%d,\"send_destination_verified\":%s",destination,jb(stable));
        if (hasLevel) fprintf(f,",\"send_expected_level\":%.9g",static_cast<double>(level));
    }
};

struct Spec {
    md::FaderMotion279 motion279{};
    SendScope sendGuard{};
    TrackMixScope source{};
    mc::Request r;                       // definition, slot, expected / value, scope (pid / root / epoch / serial)
    const char* kind = "mixer_field_raw";
    bool cas = true;                     // false: 15's set_channel_parameter (no expected value on the wire; the bridge's own read is the expected)
    bool automationGuard = true;         // false: the insert ops (15 does not read the channel's W for them)
    unsigned long long expectedInstance = 0;   // insert ops: the effect pointer the client read
    const char* expectedCid=nullptr;
    bool instrument=false, checkController=false;
    unsigned long long expectedController=0,expectedSlotToken=0;
    bool soloFrame = false; unsigned long long frame = 0; mc::SoloPolicy policy = mc::SoloPolicy::None;
    const char* pendingWhy = nullptr;    // 15 collectNativeEditPending(MixerParameter): the reason, or null where the 15 operation does not ask
};
static SoloCells& soloCells(int after) { static SoloCells* const both = new SoloCells[2]; return both[after]; }   // built on first use: no work when the DLL loads
struct Run { bool setterAttempted=false, ended=false, interrupted=false; bool gated = false, called = false, stale = false, soloMoved = false, fault = false; unsigned calls = 0; const char* why = nullptr; };
struct Outcome {
    SlotIdentity identity; bool slotConfirmed=false, inputMiss446=false;
    Target t; Obs before, after; Run run; Frames frames0, frames1; bool frames0Ok = false, frames1Ok = false;
    bool accepted = false, stable = false, refsBalanced = false, historyUnchanged = false, journalComplete = false, good = false;
    unsigned long long hostCalls = 0; char key[64] = {};
};
static Outcome out;
static wr::History wh0, wh1;
static void mixBefore();              // the MixConsole History around a write (memory reads, defined with its reader below)
static void emitMixEffect(FILE* f);
static bool closeEnough(const Target& t, float a, float b) { return t.vc && t.vc->floatValue ? std::fabs(a - b) <= 1e-6f : a == b; }
// Writes the refusal / busy / fault reply itself and returns false; returns true when the calls ran (the caller formats).
// 15 names the refusals of a solo request itself (mixer-solo-operation.inc); the reason 16 found stays in "why".
static const char* soloRefusal(const char* why) {
    static constexpr const char* names[][2] = {
        {"mixer_field_active_project_changed", "mixer_Solo_owner_or_pending_changed_no_setter"},
        {"mixer_field_transport_unreadable", "mixer_Solo_transport_unreadable_no_setter"},
        {"mixer_field_project_or_channel_unavailable", "mixer_Solo_target_unavailable_no_setter"},
        {"mixer_field_channel_class_not_profiled_for_writes", "mixer_Solo_parameter_unavailable_no_setter"},
        {"mixer_field_parameter_unavailable", "mixer_Solo_parameter_unavailable_no_setter"},
        {"mixer_field_expected_value_identity_or_context_changed_no_setter", "mixer_Solo_full_frame_expected_or_context_changed_no_setter"},
        {"mixer_solo_frame_changed_no_setter", "mixer_Solo_full_frame_expected_or_context_changed_no_setter"},
        {"mixer_field_journal_unavailable_no_setter", "mixer_Solo_journal_unavailable_no_setter"},
        {"mixer_field_solo_context_changed_no_setter", "mixer_Solo_durable_precommit_changed_no_setter"},
        {"mixer_field_write_ahead_or_pre_submit_guard_failed_no_setter", "mixer_Solo_durable_precommit_changed_no_setter"},
    };
    for (const auto& n : names) if (!strcmp(n[0], why)) return n[1];
    return why;
}
// P312. Setting a field neither consumes nor returns the playhead. Play,
// pause and manual seeks cannot invalidate a bound target. The caller
// checks the actual field and owner again at the point of submission.
static bool sameMixerSession312(const TransportMemory& a, const TransportMemory& b) {
    return a.main == b.main && a.playing.read && b.playing.read;
}
// 15 writes mixer values, solo, insert switches and routes while a take is recorded (bridge-edit-ambient.hpp:285-295,
// prepare_multi_bridge.py:731-756). These writes claim no step of the project history and are proven by reading the value back, so
// the take, and the group it may hold open in that history, say nothing about them. The yields to the person at the computer stay.
// The rule is Take::Serve of the central lane, written here so that this file does not depend on it.
// A running take and the state of the project history are no reason to refuse a mixer write: 15 tests neither (mixer-field-cas.inc:126-194,
// p0_insert_slots_native.inc:157-172). Nor are the mouse button and the caret: a drag is waited for at pickup, in the shared file.
// As 15 (prepare_multi_bridge.py:696) every reply of a write says when a take runs. No history step is claimed here in any case.
static void emitRecording(FILE* f) {
    static TransportMemory t; uintptr_t root = 0; { static Registry g; if (guardedRegistry(g)) root = g.activeRoot; }
    if (root && guardedTransportMemory(t, root) && t.recording.read && t.recording.value) fputs(",\"recording\":true", f);
}
static bool performWrite(FILE* f, Spec& sp, unsigned long long requestId) {
    mc::Request& r = sp.r;
    rc::resetInPlace(out);
    // 15 asks for open receipts first (p0_insert_slots_native.inc:247, p0_insert_power_native.inc:168). Instrument power goes through
    // set_channel_parameter there, which does not ask.
    if (r.definition == &kInsertBypassField) sp.pendingWhy = "finish_pending_edits_before_insert_bypass";
    else if (r.definition == &kInsertOnField) sp.pendingWhy = "finish_pending_edits_before_Insert_power";
    else if (r.definition==&kModulatorOnField) sp.pendingWhy="finish_pending_edits_before_modulator_power";
    if (isInsert(r.definition) && sp.pendingWhy && wr::moves11::peerPending()) { mrefuse(f, sp.pendingWhy, nullptr, ",\"why\":\"finish_pending_receipts_first\""); return false; }
    auto refuse = [&](FILE* to, const char* why, const char* resolver = nullptr, const char* extra = nullptr) {
        const char* name = sp.soloFrame ? soloRefusal(why) : why;
        char both[320];
        if (name != why && !(extra && strstr(extra, "\"why\":"))) { snprintf(both, sizeof(both), "%s,\"why\":\"%s\"", extra ? extra : "", why); extra = both; }
        mrefuse(to, name, resolver, extra);
    };
    if (const char* refusal = hostCallRefusal()) { refuse(f, refusal); return false; }
    gateLogReset();
    static Registry g; static TransportMemory t0;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); refuse(f, g.error ? g.error : "registry_unavailable"); return false; }
    if (!g.activeRoot || g.activeRoot != r.root) { refuse(f, "mixer_field_active_project_changed"); return false; }
    if (!guardedTransportMemory(t0, g.activeRoot)) { refuse(f, "mixer_field_transport_unreadable"); return false; }
    wr::guardedHistory(wh0, g.activeRoot);   // reported only
    if (const char* busy = hostBusyReason()) { mbusy(f, busy); return false; }
    Target& t = out.t; Obs& before = out.before; Obs& after = out.after;
    static mx::MixRoot root;
    auto volumeHeld279=[&](const Target& bound,const Obs& value,const mx::MixRoot& live,bool began) {
        auto& motion=sp.motion279;
        if (!motion.sampled) return value.raw==r.expected;
        if (!motion.active && motion.cell==r.expected && value.raw==r.expected) return true;
        if (r.definition!=mc::fieldNamed("volume_raw") || bound.channel!=bound.holder ||
            bound.value!=bound.member || value.owner!=bound.channel || value.tag!=bound.tag ||
            value.raw<0 || value.raw>1 || value.depth<0 || value.depth>(began ? 1 : 0) ||
            wr::pr::cls::capturedByUser() || (began && hostUiBusyReason())) return false;
        if (!motion.current(live,bound.channel,bound.tag)) return false;
        if (began) motion.atSet=value.raw;
        return true;
    };
    bool frameHeld279=true;
    bool resolved = false, observed = false, fromTrack=true, fromSend=true;
    auto find = [&] {
        NativeRegionCacheScope regions;
        resolved = resolve(r.definition, r.slot, r.serial, t, root);
        if (resolved && sp.source.depth)
            fromTrack=sp.source.agrees(r.root,root,t.channel);
        if (resolved && fromTrack) fromSend=sp.sendGuard.matches(t,r.definition);
        if (resolved && fromTrack && fromSend) {
            observed = observe(t, r.definition, before);
            // Only an explicit Solo transition or Mute with expected_solo
            // consumes a pre-write census. All setters still emit the post frame.
            if (sp.soloFrame || r.expectedSolo)
                out.frames0Ok = soloFrames(root, t.channel, out.frames0, &soloCells(0), nullptr, !sp.soloFrame);
        }
        if (observed && sp.motion279.sampled) frameHeld279=volumeHeld279(t,before,root,false);
    };
    if (!H16_GUARD(find, "host16_mixer_write_resolve")) { refuse(f, "read_chain_guarded_read_fault"); return false; }
    unsigned pruned228=mx::handlesPruned, next228=mx::nextSerial;
    if (mx::mismatch) { latch("mixer_write", mx::mismatchWhy ? mx::mismatchWhy : "mixer_read_identity_mismatch"); mdrop("mixer_identity_mismatch"); refuse(f, mx::mismatchWhy ? mx::mismatchWhy : "mixer_read_identity_mismatch"); return false; }
    if (!resolved) {
        if (t.mismatch) { latch("mixer_write", t.why); mdrop("mixer_identity_mismatch"); }
        char extra[96] = {};
        if (t.liveSends) snprintf(extra, sizeof(extra), ",\"live_send_slot_count\":%u", t.liveSends);
        else if (t.modulator && t.liveSlots) snprintf(extra,sizeof(extra),",\"live_modulator_slot_count\":%u",t.liveSlots);
        else if (t.liveSlots) snprintf(extra, sizeof(extra), ",\"live_insert_slot_count\":%u", t.liveSlots);
        refuse(f, t.why ? t.why : "mixer_field_project_or_channel_unavailable", t.resolver, extra[0] ? extra : nullptr); return false;
    }
    if (!fromTrack) {refuse(f,"mixer_source_track_changed_no_setter");return false;}
    if (!fromSend) {refuse(f,"mixer_send_destination_or_gain_changed_no_setter");return false;}
    if (!observed) { refuse(f, "fresh_scoped_mixer_field_observation_unavailable"); return false; }
    const bool insert = isInsert(r.definition);
    if (before.depth != 0) { mbusy(f, "user_editing_this_control(edit_depth_above_0)"); return false; }
    if (r.definition==&kModulatorOnField && (!t.modulator || !sp.cas || !sp.expectedInstance ||
        !sp.checkController || !sp.expectedController || !sp.expectedSlotToken || !sp.expectedCid ||
        before.owner!=t.effect || before.tag!=mf::kSlotOnTag)) {
        refuse(f,"modulator_power_identity_unverified_no_setter"); return false;
    }
    if (sp.expectedInstance && sp.expectedInstance != t.effect) { refuse(f, "insert_slot_instance_changed_no_setter"); return false; }
    // Keep slot identity in the durable scope. Controller addresses are
    // independently checked; identical FUIDs do not establish instance equality.
    if (sp.expectedInstance) {
        const char* why=nullptr;
        auto verify=[&]{NativeRegionCacheScope regions;why=readSlotIdentity(t,sp.instrument,out.identity);};
        if (!H16_GUARD(verify,"host16_slot_identity")) {refuse(f,"slot_identity_read_fault");return false;}
        if (!why && sp.expectedSlotToken && sp.expectedSlotToken!=out.identity.slot) why="slot_rebound_no_setter";
        if (!why) why=out.identity.expected(sp.expectedCid,sp.expectedInstance,sp.expectedController,sp.checkController);
        if (why) {refuse(f,why);return false;}
    }
    if (!sp.cas) { r.expected = before.raw; if (mc::isAutomationWrite(r)) r.expectedRead = before.read == 1.0f ? 1 : 0; }
    const bool autoOk = !sp.automationGuard || mc::automationGuard(r, before.write, before.read, false);
    if ((sp.motion279.sampled ? !frameHeld279 : before.raw != r.expected) || !autoOk) {
        char extra[200];
        if (sp.expectedInstance || !std::isfinite(before.write))
            snprintf(extra,sizeof(extra),",\"current_raw\":%.9g,\"current_automation_write_raw\":null",static_cast<double>(before.raw));
        else snprintf(extra, sizeof(extra), ",\"current_raw\":%.9g,\"current_automation_write_raw\":%.9g", static_cast<double>(before.raw), static_cast<double>(before.write));
        refuse(f, "mixer_field_expected_value_identity_or_context_changed_no_setter", nullptr, extra); return false;
    }
    if (sp.expectedInstance && r.expected==r.value) {
        if (!wr::freshProject(r.root,ms.grantEpoch)) {refuse(f,"mixer_field_active_project_changed");return false;}
        fprintf(f,"\"ok\":true,\"operation\":\"%s\",\"submitted\":false,\"mutation_submitted\":false,\"setter_calls\":0,"
                "\"effect_verified\":true,\"same_instance_verified\":true,\"after\":%s,\"plugin_instance\":\"%llx\","
                "\"class_id_compared\":%s,\"expected_controller_compared\":%s,\"slot\":%d,\"host_calls_this_request\":0",
                r.definition==&kInsertBypassField?"set_insert_slot_bypass":"set_insert_slot_power",
                jb(before.raw==1.0f),sp.expectedInstance,jb(!out.identity.hardware),jb(sp.checkController),t.modulator?::host16_slot_kind::shown(r.slot):r.slot);
        emitSwitchIdentity(f,out.identity);
        fprintf(f,",\"active_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"expected_slot_compared\":%s",
                r.root,r.epoch,r.serial,jb(sp.expectedSlotToken!=0));
        fputs(",\"project_touched\":false}",f);return false;
    }
    if (sp.pendingWhy && wr::moves11::peerPending()) { refuse(f, sp.pendingWhy, nullptr, ",\"why\":\"finish_pending_receipts_first\""); return false; }
    if (r.expectedSolo && (!out.frames0Ok || out.frames0.solo != r.expectedSolo)) { refuse(f, "mixer_field_solo_context_changed_no_setter"); return false; }
    if (sp.soloFrame && (!out.frames0Ok || out.frames0.frame != sp.frame)) {
        char extra[80]; snprintf(extra, sizeof(extra), ",\"current_frame\":\"%016llx\"", out.frames0Ok ? out.frames0.frame : 0ull);
        refuse(f, "mixer_solo_frame_changed_no_setter", "send the request again with expected_frame = current_frame", extra); return false;
    }
    // core15v200 mixer-solo-operation.inc: a channel with W on does not stop a Solo.
    if (sp.soloFrame && sp.policy == mc::SoloPolicy::LinkedMuteOnly) {   // expected == value here: 15 answers without a setter
        fputs("\"ok\":true,\"status\":\"no_change\",\"mutation_submitted\":false,\"setter_calls\":0,\"requested_state_already_observed\":true,\"host_calls_this_request\":0,", f);
        emitLevel(f); fputs(",\"project_touched\":false}", f); return false;
    }
    // every row of the member's class, each proxy, the final value's class and its owner's slots, before any call
    char prefix[64], owner[64], cls[64];
    bool gated = false;
    auto gate = [&] {
        NativeRegionCacheScope regions;
        snprintf(prefix, sizeof(prefix), "mw.%s@16.", t.mc->shortName); gated = mgateAll(t.member + mf::kIface, prefix);
        snprintf(prefix, sizeof(prefix), "mw.%s@0.", t.mc->shortName); gated = gated && mgateAll(t.member, prefix);
        for (unsigned i = 0; i < t.proxyCount; ++i) { gated = gated && mgateAll(t.proxies[i] + mf::kIface, "mw.Proxy@16.") && mgateAll(t.proxies[i], "mw.Proxy@0."); }
        if (t.value != t.member) {
            snprintf(prefix, sizeof(prefix), "mw.%s@16.", t.vc->shortName); gated = gated && mgateAll(t.value + mf::kIface, prefix);
            snprintf(prefix, sizeof(prefix), "mw.%s@0.", t.vc->shortName); gated = gated && mgateAll(t.value, prefix);
        }
        const char* ownerRtti = nullptr; uintptr_t ownerObj = 0;
        if (t.value == t.member) { ownerObj = t.holder; ownerRtti = is::of(r.definition) ? is::kFilterClass : r.definition->owner == mp::Owner::Send ? mp::kSendSlotClass : t.channelClass < 0 ? nullptr : mp::kChannelClasses[t.channelClass].rtti; }
        if (t.value == t.member && t.channelClass < 0) ownerObj = 0;   // VCA: no owner rows
        if (t.value != t.member && t.valueOwner) { ownerObj = t.valueOwner; ownerRtti = mp::kParamOwners[t.valueOwnerClass].rtti; }
        if (ownerObj) { snprintf(owner, sizeof(owner), "mw.owner.%s@0.", shortClass(ownerRtti, cls)); gated = gated && mgateAll(ownerObj, owner); }
    };
    if (!H16_GUARD(gate, "host16_mixer_write_gate")) { refuse(f, "read_chain_guarded_read_fault"); return false; }
    if (!gated) {
        latch("mixer_write", gateLog.why ? gateLog.why : "mixer_write_call_gate_refused"); mdrop("mixer_write_gate_refused");
        fputs("\"ok\":false,\"mutation_submitted\":false,\"setter_calls\":0,\"error\":\"mixer_write_call_gate_refused\",\"gate\":", f); emitGateLog(f, true);
        fputs(",\"executed\":false,\"host_calls_this_request\":0,", f); emitLevel(f); fputs(",\"latched\":false,\"project_touched\":false}", f); return false;
    }
    if (r.definition==&kInstrumentOnField) snprintf(out.key,sizeof(out.key),"%s",kInstrumentOnField.key);
    else if (t.modulator) snprintf(out.key,sizeof(out.key),kModulatorOnField.key,::host16_slot_kind::shown(r.slot)+1);
    else if (isInsert(r.definition)) snprintf(out.key, sizeof(out.key), r.definition->key, r.slot + 1); else mc::key(r, out.key);
    // write-ahead journal (15: durable before the setter, or no setter)
    const wchar_t* jp = journalPath();
    FILE* journal = nullptr;
    if (!jp || _wfopen_s(&journal, jp, L"ab") || !journal) { ++ms.journalFailures; refuse(f, "mixer_field_journal_unavailable_no_setter"); return false; }
    fprintf(journal, "{\"request\":%llu,\"kind\":\"%s\",\"host\":\"cubase16\",\"phase\":\"before\",\"pid\":%u,\"root\":\"%llx\",\"track_id\":\"%llx-%u\",\"field\":\"%s\",\"key\":\"%s\",\"%s\":%d,\"before_raw\":%.9g,\"requested_raw\":%.9g,\"before\":",
            requestId, sp.kind, r.pid, r.root, r.epoch, r.serial, r.field, out.key, t.modulator?"modulator_slot":"send_slot",
            t.modulator?::host16_slot_kind::shown(r.slot):r.slot, static_cast<double>(before.raw), static_cast<double>(r.value));
    emitObs(journal,r,before);
    sp.source.emit(journal,true); sp.sendGuard.emit(journal,true);
    if (sp.expectedInstance) {
        fprintf(journal,",\"plugin_instance\":\"%llx\"",sp.expectedInstance);
        emitSwitchIdentity(journal,out.identity);
    }
    fputs("}\n",journal);
    if (!journalCommit(journal)) { fclose(journal); ++ms.journalFailures; refuse(f, "mixer_field_write_ahead_or_pre_submit_guard_failed_no_setter"); return false; }
    // Slot controls only. A fresh location is required even if the old proxy,
    // controller and effect memory still happen to be readable.
    auto slotCurrent=[&]() {
        if (!sp.expectedInstance) return true;
        if (r.root!=mx::handlesRoot || r.epoch!=mx::epoch || !wr::freshProject(r.root,ms.grantEpoch))
            return false;
        static Target now;
        static mx::MixRoot live;
        SlotIdentity id;
        if (!resolve(r.definition,r.slot,r.serial,now,live) || !sameSwitchTarget(t,now) ||
            readSlotIdentity(now,sp.instrument,id) || !out.identity.same(id) || mx::mismatch) return false;
        if (sp.source.depth && !sp.source.agrees(r.root,live,now.channel)) {fromTrack=false;return false;}
        // The host may pump between Begin, Set and End. Check the full chain
        // and owner rows, not just the outer proxy's two dynamic targets.
        gate();
        return gated;
    };
    Run& run = out.run;
    bool writeModeMoved226 = false, proxyEndLost228 = false;
    bool slotValueChanged229 = false;
    // 15 submitScope: after the journal and before the first call the project, the channel, the exact member, the receipts, the
    // transport and the solo context are read again. A slot switch wants a readable transport only, as on 15 (eligibleWrite,
    // p0_insert_slots_native.inc:157-172): play, cycle and positions may change, and no history is compared.
    auto sameSolo228=[&](const mx::MixRoot& live, uintptr_t channel) {
        if (!r.expectedSolo && !sp.soloFrame) return true;
        Frames frames;
        // Changes to the table ask for a fresh serial comparison, never a refusal on their own.
        const bool refresh228 = pruned228!=mx::handlesPruned || next228!=mx::nextSerial;
        run.soloMoved=!soloFrames(live,channel,frames,nullptr,&soloCells(0),!sp.soloFrame,refresh228) ||
            (r.expectedSolo && frames.solo!=r.expectedSolo) || (sp.soloFrame && frames.frame!=sp.frame);
        if (!run.soloMoved && refresh228) { pruned228=mx::handlesPruned; next228=mx::nextSerial; }
        return !run.soloMoved;
    };
    static mx::MixRoot submitRoot279;
    auto fieldSubmit=[&]() {
        static TransportMemory now; static Target again; auto& live=submitRoot279;
        mstill();
        if (ms.level<1 || ms.grantEpoch!=state.scopeEpoch || hostCallRefusal() || r.root!=mx::handlesRoot || r.epoch!=mx::epoch ||
            !wr::freshProject(r.root,ms.grantEpoch) || (sp.pendingWhy && wr::moves11::peerPending()) ||
            !guardedTransportMemory(now,r.root) || (!sp.expectedInstance && !sameMixerSession312(t0,now)) || hostBusyReason()) return false;
        if (sp.expectedInstance) return slotCurrent();
        if (!resolve(r.definition,r.slot,r.serial,again,live) || mx::mismatch || again.channel!=t.channel || again.holder!=t.holder ||
            again.member!=t.member || again.value!=t.value) return false;
        if (!(fromSend=sp.sendGuard.matches(again,r.definition))) return false;
        if (sp.source.depth && !sp.source.agrees(r.root,live,again.channel)) {fromTrack=false;return false;}
        return sameSolo228(live,again.channel);
    };
    mixBefore();
    // the calls: identity, CAS, chain and edit depth re-read in the same guarded window, then 15's three calls
    const unsigned long long callsBefore = state.hostCalls;
    auto body = [&] {
        NativeRegionCacheScope regions;
#ifdef HOST16_READ_CHAIN_TEST_STEP
        HOST16_READ_CHAIN_TEST_STEP("mixer_write_before_calls");   // offline harness: the user / host changes the value now
#endif
        Obs fresh;
        if (!fieldSubmit() || !observe(t, r.definition, fresh) || fresh.depth != 0 || fresh.chain != before.chain ||
            !volumeHeld279(t,fresh,submitRoot279,false) ||
            (t.value == t.member && (fresh.owner != t.holder || fresh.tag != t.tag)) ||
            (sp.automationGuard && (!mc::automationGuard(r, fresh.write, fresh.read, false) || !mc::sameWrite(r, before.write, fresh.write)))) { run.stale = true; return; }
        using Edit = void (*)(void*, bool);
        using Set = void (*)(void*, float, bool);
        const uintptr_t iface = t.member + mf::kIface;
        const char* family = is::of(r.definition) ? "is" : "mw";
        snprintf(prefix, sizeof(prefix), "%s.%s@16.slot15", family, t.mc->shortName); const uintptr_t te = mtarget(iface, prefix);
        snprintf(prefix, sizeof(prefix), "%s.%s@16.slot29", family, t.mc->shortName); const uintptr_t ts = mtarget(iface, prefix);
        if (!te || !ts) { run.why = "mixer_write_call_gate_refused"; return; }
        run.gated = run.called = true;
        // Balance Begin only on the original member. End on a proxy forwards
        // to its current value, which may have changed while the host handled Set.
        auto close=[&]() {
            if (t.modulator && !slotCurrent()) { proxyEndLost228=true; return; }
            snprintf(prefix, sizeof(prefix), "%s.%s@16.slot15", family, t.mc->shortName);
            if (mtarget(iface,prefix)!=te) return;
            if (t.member!=t.value) {
                uintptr_t at=t.member;
                for (unsigned i=0;i<=t.proxyCount;++i) {
                    uintptr_t link=0;
                    if (!rdv(at+mf::kProxyTarget,link) || link!=(i<t.proxyCount?t.proxies[i]:t.value)) {
                        proxyEndLost228=true;
                        return;
                    }
                    at=link;
                }
            }
            reinterpret_cast<Edit>(callAddress(te))(reinterpret_cast<void*>(iface), false); mcall(); ++run.calls; run.ended=true;
        };
        reinterpret_cast<Edit>(callAddress(te))(reinterpret_cast<void*>(iface), true); mcall(); ++run.calls;
#ifdef HOST16_READ_CHAIN_TEST_STEP
        if (sp.source.depth || sp.sendGuard.required) { HOST16_READ_CHAIN_TEST_STEP("mixer_track_after_begin"); }
        if (sp.automationGuard && !sp.expectedInstance) { HOST16_READ_CHAIN_TEST_STEP("mixer_before_set226"); }
#endif
        if (sp.expectedInstance) {
            // beginEdit may pump messages. End only the same, still bound control.
            // Never drive a replacement just because its class ID is unchanged.
            Obs atSet;
            const bool sameControl229 = slotCurrent() && observe(t,r.definition,atSet) &&
                atSet.owner==before.owner && atSet.tag==before.tag && atSet.chain==before.chain;
            slotValueChanged229 = sameControl229 && atSet.raw!=r.expected;
            if (!sameControl229 || slotValueChanged229 ||
                mtarget(iface,"mw.Proxy@16.slot15")!=te || mtarget(iface,"mw.Proxy@16.slot29")!=ts) {
                run.interrupted=true; close(); return;
            }
        }
        else {
            // P227: direct mixer IDs and track aliases can address the same control.
            // Rebind only this member. No arrangement, plug-in or history scan.
            // Begin may pump. A detached source must not drive even a still-live
            // old channel. Balance our Begin only on the same bound member.
            static Target atSet; static mx::MixRoot live;
            Obs atValue;
            const bool sameMember=mx::handlesRoot==r.root && mx::epoch==r.epoch &&
                wr::freshProject(r.root,ms.grantEpoch) && resolve(r.definition,r.slot,r.serial,atSet,live) &&
                !mx::mismatch && atSet.channel==t.channel && atSet.holder==t.holder &&
                atSet.member==t.member && atSet.value==t.value && observe(atSet,r.definition,atValue) &&
                atValue.owner==before.owner && atValue.tag==before.tag && atValue.chain==before.chain;
            if (!sameMember) {run.interrupted=true;return;}
            snprintf(prefix,sizeof(prefix),"%s.%s@16.slot29",family,t.mc->shortName);
            writeModeMoved226 = sp.automationGuard && (!mc::sameWrite(r,before.write,atValue.write) ||
                !mc::automationGuard(r,atValue.write,atValue.read,false));
            if (writeModeMoved226 || !volumeHeld279(atSet,atValue,live,true) ||
                mtarget(iface,prefix)!=ts || !sp.source.agrees(r.root,live,atSet.channel) ||
                !(fromSend=sp.sendGuard.matches(atSet,r.definition)) || !sameSolo228(live,atSet.channel)) {
                run.interrupted=true;close();return;
            }
        }
        run.setterAttempted=true;
        reinterpret_cast<Set>(callAddress(ts))(reinterpret_cast<void*>(iface), r.value, true); mcall(); ++run.calls; ++ms.setterCalls;
        if (sp.motion279.active) {
            auto readNow279=[&] {
                Obs now279;
                if (mx::handlesRoot==r.root && mx::epoch==r.epoch && state.scopeEpoch==ms.grantEpoch &&
                    observe(t,r.definition,now279) && now279.owner==before.owner && now279.tag==before.tag &&
                    now279.chain==before.chain && now279.raw>=0 && now279.raw<=1)
                    sp.motion279.immediate=now279.raw;
            };
            if (!H16_GUARD(readNow279,"host16_fader_sample_after_set")) sp.motion279.immediate=NAN;
        }
        close();   // whatever changed meanwhile is judged by the read-back below
        run.interrupted=!run.ended;
    };
    if (!H16_GUARD(body, "host16_mixer_write_call")) {
        fprintf(journal, "{\"request\":%llu,\"kind\":\"%s\",\"phase\":\"fault\",\"calls\":%u}\n", requestId, sp.kind, run.calls); journalCommit(journal); fclose(journal);
        state.hostFault = true; latch("mixer_write", "read_chain_guarded_fault_during_host_call"); mdrop("host_fault"); wr::wdrop("host_fault");
        if (run.calls) ++ms.writes;
        fprintf(f, "\"ok\":false,\"mutation_submitted\":%s,\"setter_calls\":%u,\"effect_verified\":false,\"result_unknown\":true,\"error\":\"read_chain_guarded_fault_during_host_call\",\"host_calls_this_request\":%u,",
                jb(run.setterAttempted), run.setterAttempted ? 1u : 0u, run.calls);
        emitLevel(f); fputs(",\"latched\":true}", f); return false;
    }
    if (run.interrupted) {
        if (run.setterAttempted) ++ms.writes;
        if (!run.ended) mdrop((!sp.expectedInstance || !fromTrack || !fromSend)?"mixer_source_member_changed_during_edit":"slot_changed_during_edit");
        fprintf(journal,"{\"request\":%llu,\"kind\":\"%s\",\"phase\":\"interrupted\",\"setter_attempted\":%s,\"edit_closed\":%s}\n",
                requestId,sp.kind,jb(run.setterAttempted),jb(run.ended));
        const bool durable=journalCommit(journal);fclose(journal);
        fprintf(f,"\"ok\":false,\"mutation_submitted\":%s,\"setter_calls\":%u,\"effect_verified\":false,"
                  "\"result_unknown\":%s,\"edit_closed\":%s,\"host_calls_this_request\":%u,\"journal_complete\":%s,"
                  "\"error\":\"%s\",\"retry_allowed\":false,",
                  jb(run.setterAttempted),run.setterAttempted?1u:0u,jb(run.setterAttempted || !run.ended),
                  jb(run.ended),run.calls,jb(durable),
                  proxyEndLost228?"mixer_proxy_binding_lost_before_end_no_retry":
                  (slotValueChanged229 && run.ended)?"slot_switch_value_changed_during_edit_no_retry":
                  run.soloMoved?"mixer_solo_context_changed_during_edit_no_retry":
                  writeModeMoved226?"mixer_automation_mode_changed_during_edit_no_retry":!fromSend?"mixer_send_destination_or_gain_changed_during_edit_no_retry":(!sp.expectedInstance || !fromTrack || !fromSend)?"mixer_source_or_control_changed_during_edit_no_retry":"slot_changed_during_edit_no_retry");
        emitLevel(f); fputs("}",f); return false;
    }
    if (!run.called) {
        fprintf(journal, "{\"request\":%llu,\"kind\":\"%s\",\"phase\":\"not_submitted\",\"why\":\"%s\"}\n", requestId, sp.kind, run.stale ? "changed_before_call" : "gate");
        journalCommit(journal); fclose(journal);
        if (!fromTrack) {refuse(f,"mixer_source_track_changed_no_setter");return false;}
        if (!fromSend) {refuse(f,"mixer_send_destination_or_gain_changed_no_setter");return false;}
        if (run.stale && insert && sp.pendingWhy) {   // 15's names of the same check
            refuse(f, r.definition == &kInsertBypassField ? "insert_bypass_transport_or_pending_state_changed_before_setter" : "Insert_power_transport_or_foreground_changed_before_setter"); return false;
        }
        if (run.stale) { refuse(f, run.soloMoved ? "mixer_field_solo_context_changed_no_setter" : "mixer_field_write_ahead_or_pre_submit_guard_failed_no_setter"); return false; }
        latch("mixer_write", "mixer_write_call_gate_refused"); mdrop("mixer_write_gate_refused");
        refuse(f, run.why ? run.why : "mixer_write_call_gate_refused"); return false;
    }
    ++ms.writes;
    // independent readback (memory): the value, the related switches, the reference counts and edit depth, the census
    bool again = false, observedAfter = false;
    static Target t2;
    auto readback = [&] {
        NativeRegionCacheScope regions;
        again = resolve(r.definition, r.slot, r.serial, t2, root) && t2.value == t.value && t2.member == t.member && t2.holder == t.holder;
        if (sp.expectedInstance && again) {
            SlotIdentity id;
            again=sameSwitchTarget(t,t2) && !readSlotIdentity(t2,sp.instrument,id) && out.identity.same(id);
        }
        if (again && sp.source.depth)
            fromTrack=t2.channel==t.channel && mx::epoch==r.epoch && ms.grantEpoch==state.scopeEpoch &&
                      sp.source.agrees(r.root,root,t2.channel);
        if (again && !sp.sendGuard.matches(t2,r.definition)) again=false;
        observedAfter = again && observe(t2, r.definition, after);
        out.frames1Ok = again && soloFrames(root, t.channel, out.frames1, sp.soloFrame ? &soloCells(1) : nullptr);
    };
    if (!H16_GUARD(readback, "host16_mixer_write_readback")) { again = observedAfter = false; }
    const bool hOk = wr::guardedHistory(wh1, g.activeRoot);
    out.historyUnchanged = hOk && wh1.token == wh0.token;
    out.refsBalanced = observedAfter && after.refs == before.refs && after.memberRefs == before.memberRefs && after.depth == 0;
    out.stable = again && observedAfter && guardedRegistry(g) && g.activeRoot == r.root && fromTrack;
    if (sp.expectedInstance) {
        out.slotConfirmed=out.stable && mx::handlesRoot==r.root && mx::epoch==r.epoch && ms.grantEpoch==state.scopeEpoch;
        if (t.modulator && (after.owner!=t.effect || after.tag!=mf::kSlotOnTag ||
            before.chain!=after.chain || after.depth!=0 || mx::mismatch)) out.slotConfirmed=false;
        out.stable=out.slotConfirmed;   // 15: binding and value (p0_insert_slots_native.inc:311-312)
    }
    // Accepted = the same value object, read back at the requested value (writeEnable: with the R switch 15 expects). References, edit
    // depth, the project history, linked solo / mute changes and W of the channel are reported, never judged: the host keeps them.
    out.accepted = out.stable && closeEnough(t, after.raw, r.value) && (!mc::isAutomationWrite(r) || mc::automationGuard(r, after.write, after.read, true));
    if (sp.motion279.active && out.stable) {
        const bool same279=t2.channel==t.channel && after.owner==before.owner && after.tag==before.tag &&
            after.chain==before.chain && after.depth==0 && mx::handlesRoot==r.root && mx::epoch==r.epoch &&
            state.scopeEpoch==ms.grantEpoch;
        if (!same279) out.stable=out.accepted=false;
        else if (!out.accepted && closeEnough(t,sp.motion279.immediate,r.value)) {
            bool held279=false;
            auto observed279=[&] { NativeRegionCacheScope regions; held279=sp.motion279.current(root,t.channel,t.tag); };
            out.accepted=H16_GUARD(observed279,"host16_fader_route_after_set") && held279;
        }
    }
    if (out.accepted) { ++ms.verified; }
    fprintf(journal, "{\"request\":%llu,\"kind\":\"%s\",\"phase\":\"complete\",\"accepted\":%s,\"context_stable\":%s,\"project_history_unchanged\":%s,\"after\":",
            requestId, sp.kind, jb(out.accepted), jb(out.stable), jb(out.historyUnchanged));
    emitObs(journal, r, after); fputs("}\n", journal);
    out.journalComplete = journalCommit(journal);
    fclose(journal);
    muse();
    out.good = out.accepted && out.journalComplete;
    // A completed input-switch gesture can come back on the original value.
    // This establishes the switch reading only. The MixConsole can list a
    // history entry later. Never claim a rollback or issue compensation.
    out.inputMiss446 = mc::inputSwitch313(r.definition) && out.stable && !out.accepted &&
        out.journalComplete && run.setterAttempted && run.ended && after.depth==0 &&
        t2.channel==t.channel && mx::epoch==r.epoch && ms.grantEpoch==state.scopeEpoch &&
        before.owner==after.owner && before.tag==after.tag && before.chain==after.chain &&
        before.raw==after.raw && before.raw!=r.value;
    out.hostCalls = state.hostCalls - callsBefore;
    return true;
}
// The 16 members every successful write reply carries (additive to the 15 shape)
static void emitWriteMembers(FILE* f, const Spec& sp) {
    const mc::Request& r = sp.r; const Target& t = out.t;
    sp.source.emit(f,out.stable); sp.sendGuard.emit(f,out.stable);
    if (sp.automationGuard && !mc::isAutomationWrite(r) && (out.before.write==1.0f ||
        (mc::inputSwitch313(r.definition) && out.after.write==1.0f) ||
        (sp.soloFrame && std::any_of(soloCells(0).begin(),soloCells(0).end(),[](const auto& c){return c.write==1.0f;}))))
        fputs(",\"automation_write_on\":true,\"automation_may_be_written\":true",f);
    if (t.modulator) fprintf(f,",\"field\":\"%s\",\"key\":\"%s\",\"modulator_slot\":%d,\"activation_verified\":false",
                           r.field,out.key,::host16_slot_kind::shown(r.slot));
    else fprintf(f, ",\"field\":\"%s\",\"key\":\"%s\",\"send_slot\":%d", r.field, out.key, r.slot);
    if (r.definition->owner == mp::Owner::Send && !isInsert(r.definition)) fprintf(f, ",\"live_send_slot_count\":%u,\"send_slot_bound_source\":\"live_Sends_folder_child_count\"", t.liveSends);
    if (r.definition==&kInstrumentOnField) fputs(",\"live_instrument_slot_count\":1",f);
    else if (t.modulator) fprintf(f,",\"live_modulator_slot_count\":%u",t.liveSlots);
    else if (isInsert(r.definition)) fprintf(f, ",\"live_insert_slot_count\":%u", t.liveSlots);
    fputs(",\"channel_class\":", f); js(f, t.channelClass < 0 ? nullptr : mp::kChannelClasses[t.channelClass].rtti);
    fputs(",\"member_class\":", f); js(f, t.mc->rtti); fputs(",\"value_class\":", f); js(f, t.vc->rtti);
    fprintf(f, ",\"proxy_hops\":%u", (t.mc == &mp::kValueClasses[mp::kClassProxy] ? 1u : 0u) + t.proxyCount);
    fprintf(f, ",\"host_calls_this_request\":%llu,\"host_call_sequence\":[\"@16 slot15 edit(true)\",\"@16 slot29 setValue(normalized, notify=true)\",\"@16 slot15 edit(false)\"]", out.hostCalls);
    fprintf(f, ",\"value_reference_count_before\":%d,\"value_reference_count_after\":%d,\"references_taken\":0,\"references_balanced\":%s,\"edit_depth_after\":%d",
            out.before.refs, out.after.refs, jb(out.refsBalanced), out.after.depth);
    fputs(sp.motion279.active ? ",\"undo_kind\":\"no_static_compensation\",\"project_history\":{\"before\":" :
          ",\"undo_kind\":\"tool_compensating_restore\",\"project_history\":{\"before\":", f); wr::emitHistory(f, wh0); fputs(",\"after\":", f); wr::emitHistory(f, wh1);
    fprintf(f, ",\"unchanged\":%s},\"mixconsole_history_verified\":false", wh0.ok && wh1.ok ? jb(out.historyUnchanged) : "null");
    emitRecording(f); emitMixEffect(f); fputs(",\"solo_context\":", f);
    if (out.frames1Ok) fprintf(f, "\"%016llx\",\"solo_frame\":\"%016llx\"", out.frames1.solo, out.frames1.frame); else fputs("null,\"solo_frame\":null", f);
}

// ── set_mixer_field_raw ──
static void opSetField(FILE* f, const char* op, unsigned long long requestId) {
    if (!needMixerLevel(f)) return;
    static Spec sp; rc::resetInPlace(sp);
    mc::Request& r = sp.r;
    char baseOp[513];
    if (!sp.source.split(op,baseOp)) return mrefuse(f,"invalid_mixer_source_track_scope");
    char preScope[513];
    if (!sp.sendGuard.split(op,preScope)) return mrefuse(f,"invalid_send_destination_scope");
    if (const char* why = mc::parse(op, r)) {
        if (r.refusedField) return mrefuse(f, r.refusedField->reason, r.refusedField->liveResolver);
        return mrefuse(f, why);
    }
    if (r.pid != GetCurrentProcessId() || r.epoch != mx::epoch) return mrefuse(f, "mixer_field_session_changed");
    sp.pendingWhy = "mixer_field_expected_value_identity_or_context_changed_no_setter";
    if (!performWrite(f, sp, requestId)) return;
    const Obs& before = out.before; const Obs& after = out.after;
    fprintf(f, "\"ok\":%s,\"mutation_submitted\":true,\"setter_calls\":1,\"before_raw\":%.9g,\"requested_raw\":%.9g,\"after_raw\":", jb(out.good),
            static_cast<double>(before.raw), static_cast<double>(r.value));
    num(f, after.raw);
    if (r.expectedSolo) fprintf(f, ",\"verified_solo_context\":\"%016llx\"", r.expectedSolo);
    fputs(",\"observed_display\":null,\"display_unavailable_reason\":\"slot17_formatter_allocates(display_text_is_the_D2_replica_after_integration)\"", f);
    fprintf(f, ",\"same_parameter_and_project_verified\":%s,\"journal_complete\":%s,\"native_compare_and_set\":true,\"effect_verified\":%s,\"result_unknown\":%s,"
               "\"whole_scene_atomic\":false,\"automatic_retry\":false,\"automatic_rollback\":false,\"native_undo_verified\":false,\"before\":",
            jb(out.stable), jb(out.journalComplete), jb(out.accepted), jb(!out.good && !out.inputMiss446));
    emitObs(f, r, before); fputs(",\"after\":", f); emitObs(f, r, after);
    fputs(",\"compensation\":", f); if (out.good) emitCompensation(f, r, before, after); else fputs("null", f);
    if (out.inputMiss446) {
        fprintf(f, ",\"track_id\":\"%llx-%u\",\"active_root\":\"%llx\",\"input_switch_observed_unchanged\":true,"
                   "\"outcome\":\"not_applied\",\"edit_closed\":true,\"receipt_pending\":false,"
                   "\"automatic_retry_allowed\":false,\"error\":\"input_switch_unchanged_after_setter\"",
                r.epoch, r.serial, r.root);
    } else {
        fputs(",\"error\":", f); js(f, out.good ? nullptr : "mixer_field_raw_not_verified_preserve_receipt");
    }
    emitWriteMembers(f, sp);
    fputc(',', f); emitLevel(f); fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f);
}

// ── pass 3: input-strip reads (memory) and the routing read (memory) ──
static const mp::Field* fieldNamed(const char* name) {
    return mc::fieldNamed(name);
}
// set_channel_parameter mode g for a key of the pre section: the reply of the earlier read, all six keys (memory read, any level).
static void opInputStripRead(FILE* f, const mc::ChannelParam& c, TrackMixScope& source) {
    static Target t; static mx::MixRoot root; static Obs o; float plain = NAN, lo = NAN, hi = NAN; bool ok = false;
    bool bound=true;
    auto body = [&] {
        NativeRegionCacheScope regions;
        ok = resolve(c.def, 0, c.serial, t, root) && observeParameter313(t, c.def, o) && rdv(t.value + mf::kVolPlain, plain) && rdv(t.value + mf::kVolMin, lo) && rdv(t.value + mf::kVolMax, hi);
        if (ok && source.depth) bound=source.readScope(root,t.channel);
    };
    if (!H16_GUARD(body, "host16_mixer_write_input_strip")) return mrefuse(f, "read_chain_guarded_read_fault");
    if (!ok) {
        if (t.mismatch) { latch("mixer_write", t.why); mdrop("mixer_identity_mismatch"); }
        return mrefuse(f, t.why ? t.why : "input_strip_value_unreadable", t.resolver);
    }
    if (!bound) return mrefuse(f,"mixer_source_track_changed_no_setter");
    fputs("\"ok\":true,\"read_only\":true,\"operation\":\"set_channel_parameter\",\"key\":", f); js(f, c.def->key);
    fputs(",\"field\":", f); js(f, c.def->name);
    fputs(",\"mode\":\"g\",\"raw\":", f); num(f, o.raw); fputs(",\"plain\":", f); num(f, plain); fputs(",\"plain_min\":", f); num(f, lo); fputs(",\"plain_max\":", f); num(f, hi);
    fprintf(f, ",\"tag\":\"0x%x\",\"user_editing\":%s,\"value_class\":\".?AVVstParamValue@Steinberg@@\",\"source\":\"%s\"", o.tag, jb(o.depth > 0),
            c.def->offset ? "memory_input_filter_fixed_member" : "memory_input_filter_unit_node_walk");
    fputs(",\"display\":null,\"display_unavailable_reason\":\"slot17_formatter_not_decoded_on_16\",\"write\":null,\"host_calls_this_request\":0,", f);
    emitLevel(f); source.emit(f,true); fputs("}", f);
}

#include "host16_p4_common.inc"
#include "host16_routing.inc"
#include "host16_routing_write.inc"
#include "host16_midi_routing.inc"
#include "host16_sidechain.inc"
#include "host16_signal_sidechain.inc"
#include "host16_signal_midi.inc"
#include "host16_stack_filters.inc"   // lane filters: the layer filters of an Instrument Stack
#include "host16_meters.inc"
#include "host16_p4_dispatch.inc"

// ── set_channel_parameter (15 channel_parameter_write.inc): r = write raw, g = read; profiled keys only ──
static void emitChannelParameterValue(FILE* f, const Target& t, const Obs& o, const char* key, char mode) {
    fprintf(f, ",\"key\":"); js(f, key); fprintf(f, ",\"mode\":\"%c\",\"raw\":", mode); num(f, o.raw);
    fputs(",\"display\":null,\"display_unavailable_reason\":\"slot17_formatter_not_decoded_on_16\",\"value_class\":", f); js(f, t.vc ? t.vc->rtti : nullptr);
}
// R19-I: the dB value of a fader or send level: the merged fader-curve replica (R16-D2), served once its text was compared with
// Cubase's own display (kConfirm volumeDisplay / sendLevelDisplay). Until then null with that reason, never an uncompared number.
static void emitVolumeDb(FILE* f, const Target& t, const mx::MixRoot& root, const mp::Field& def) {
    const bool channel = !strcmp(def.name, "volume_raw"), send = !strcmp(def.name, "send_volume");
    if (!channel && !send) return;
    static mx::VRead v; rc::resetInPlace(v);
    const auto k = mx::valuesConfirm(); const bool shown = channel ? k.volumeDisplay : k.sendLevelDisplay;
    bool profile = false;
    auto body = [&] {
        NativeRegionCacheScope regions; mx::valuesBeginRequest(); profile = mx::valuesProfileOk(); mx::vMixer = root.mixer;
        if (profile) mx::readMember(channel ? t.channel : t.send, channel ? mx::hv::kChannelMembers[mx::hv::cmVolume] : mx::hv::kSendMembers[mx::hv::smLevel], channel && k.unboundOwnerAccepted, shown, v);
    };
    const char* why = !H16_GUARD(body, "host16_mixer_write_volume_db") ? "read_chain_guarded_read_fault" : !profile ? "fader_replica_profile_check_failed" : v.reason ? v.reason : v.textKnown ? nullptr : v.textReason;
    if (!shown && !v.reason) why = channel ? "awaiting_live_confirmation(volume_display)" : "awaiting_live_confirmation(send_level_display)";
    fputs(",\"volume_db\":", f);
    const bool minus = !why && !strcmp(v.text, "-oo");
    if (!why && !minus) fputs(v.text, f); else fputs("null", f);
    fputs(",\"volume_db_text\":", f); js(f, why ? nullptr : v.text);
    fputs(",\"volume_db_why\":", f); js(f, why ? why : minus ? "minus_infinity" : nullptr);
    fputs(",\"volume_db_settled_by\":", f); js(f, shown ? nullptr : "one comparison of the replica's text with the dB value Cubase shows for the same fader (inspect_mixer_channel_state:audit=1)");
}
static void opChannelParameter(FILE* f, const char* op, unsigned long long requestId) {
    static mc::ChannelParam c; rc::resetInPlace(c);
    char baseOp[513]; static TrackMixScope source; rc::resetInPlace(source);
    if (!source.split(op,baseOp)) return mrefuse(f,"invalid_mixer_source_track_scope");
    if (const char* why = mc::parseChannelParameter(op, c)) {
        return mrefuse(f, why, !strcmp(why, "parameter_key_not_found_on_16_profile") ?
            "16 serves the profiled keys only (volume, mute, solo, recordEnable, monitor, readEnable, writeEnable, pan, Sends[n]:on|prePost|volume|panner:panX); other keys need the channel lookup 0x2c34ab0, an ordinary host function without a qualified call target in this build (that it reaches the feature check at 0x29a211e is no obstacle since 2026-12-22)" : nullptr);
    }
    if (c.epoch != mx::epoch) return mrefuse(f, "stale_session_track_id");
    if (source.depth && c.mode!='g') return mrefuse(f,"invalid_mixer_source_track_scope");
    if (is::of(c.def) && c.mode == 'g') return opInputStripRead(f, c, source);
    if (c.mode == 'g') {   // memory read, no call, any mixer level
        static Target t; static mx::MixRoot root; static Obs o; bool ok = false;
        bool bound=true;
        auto body = [&] {
            NativeRegionCacheScope regions;
            ok = resolve(c.def, c.slot, c.serial, t, root) && observeParameter313(t, c.def, o);
            if (ok && source.depth) bound=source.readScope(root,t.channel);
        };
        if (!H16_GUARD(body, "host16_mixer_write_param_read")) return mrefuse(f, "read_chain_guarded_read_fault");
        if (!bound) return mrefuse(f,"mixer_source_track_changed_no_setter");
        if (!ok) return mrefuse(f, t.why ? t.why : "channel_parameter_unavailable", t.resolver);
        fputs("\"ok\":true,\"read_only\":true", f); emitChannelParameterValue(f, t, o, c.key, 'g');
        source.emit(f,true);
        if (t.channelClass >= 0) emitVolumeDb(f, t, root, *c.def);
        fputs(",\"host_calls_this_request\":0,\"source\":\"memory\",", f); emitLevel(f); fputs("}", f); return;
    }
    if (!needMixerLevel(f)) return;
    static Spec sp; rc::resetInPlace(sp);
    mc::Request& r = sp.r;
    r.pid = GetCurrentProcessId(); r.epoch = c.epoch; r.serial = c.serial; r.definition = c.def; r.slot = c.slot; r.value = c.raw;
    snprintf(r.field, sizeof(r.field), "%s", c.def->name);
    { static Registry g; if (!guardedRegistry(g) || !g.activeRoot) return mrefuse(f, "registry_unavailable"); r.root = g.activeRoot; }
    sp.kind = "channel_parameter"; sp.cas = false;   // 15: no expected value on this wire; the bridge's own fresh read is the CAS
    if (!performWrite(f, sp, requestId)) return;
    fprintf(f, "\"ok\":%s,\"operation\":\"set_channel_parameter\",\"mutation_submitted\":true,\"setter_calls\":1,\"before_raw\":%.9g,\"requested_raw\":%.9g,\"after_raw\":",
            jb(out.good), static_cast<double>(out.before.raw), static_cast<double>(r.value));
    num(f, out.after.raw);
    fprintf(f, ",\"effect_verified\":%s,\"result_unknown\":%s,\"journal_complete\":%s,\"compensation\":", jb(out.accepted), jb(!out.good), jb(out.journalComplete));
    if (out.good) emitCompensation(f, r, out.before, out.after); else fputs("null", f);
    fputs(",\"error\":", f); js(f, out.good ? nullptr : "channel_parameter_not_verified_preserve_receipt");
    emitWriteMembers(f, sp);
    fputc(',', f); emitLevel(f); fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f);
}

// ── set_mixer_solo_transition (15 grammar; the 16 frame = census serial / solo / soloDefeat / mute cells) ──
// 15 emitCell and emit(Frame), with the switches that decide what is heard. 16 formats no text and resolves no scope name here.
static void emitSoloCell(FILE* f, const char* field, const char* key, uintptr_t at, float v) {
    const bool known = std::isfinite(v);
    fprintf(f, "{\"field\":\"%s\",\"key\":\"%s\",\"scope_resolved\":null,\"available\":%s,\"raw\":", field, key, jb(known)); num(f, v);
    fprintf(f, ",\"display\":null,\"parameter_identity\":\"%llx\"}", known ? static_cast<unsigned long long>(at) : 0ull);
}
static void emitSoloFrame(FILE* f, const mc::Request& r, bool complete, unsigned long long token, const SoloCells& cells) {
    fprintf(f, "{\"complete\":%s,\"frame_token\":\"%016llx\",\"channels\":[", jb(complete), token);
    bool comma = false;
    for (const auto& c : cells) {
        fprintf(f, "%s{\"track_id\":\"%llx-%u\",\"kind\":", comma ? "," : "", r.epoch, c.serial); comma = true; js(f, c.kind.empty() ? nullptr : c.kind.c_str());
        fputs(",\"name\":null,\"controls\":[", f);
        emitSoloCell(f, "mute", "mute", c.channel + mp::kFields[0].offset, c.mute); fputc(',', f); emitSoloCell(f, "solo", "solo", c.channel + mp::kFields[1].offset, c.solo); fputc(',', f);
        emitSoloCell(f, "automation_write", "writeEnable", c.channel + mp::kFields[7].offset, c.write); fputc(',', f); emitSoloCell(f, "solo_defeat", "soloDefeat", c.channel + 0x900, c.defeat);
        fputs("]}", f);
    }
    fputs("]}", f);
}
// 15 emitEffects: every channel whose solo or mute the host changed with the target.
static bool emitLinked(FILE* f, const mc::Request& r, bool muteOnly) {   // true: something was linked
    bool comma = false;
    auto one = [&](unsigned serial, const char* field, uintptr_t at, float a, float b) {
        fprintf(f, "%s{\"track_id\":\"%llx-%u\",\"field\":\"%s\",\"classification\":\"observed_Solo_callback_linked_control_change_not_routing_ownership_or_explicit_implicit_proof\",\"before\":",
                comma ? "," : "", r.epoch, serial, field); comma = true;
        emitSoloCell(f, field, field, at, a); fputs(",\"after\":", f); emitSoloCell(f, field, field, at, b); fputc('}', f);
    };
    fputc('[', f);
    for (size_t i = 0; i < soloCells(0).size() && i < soloCells(1).size() && soloCells(0)[i].serial == soloCells(1)[i].serial; ++i) {
        const SoloCell &a = soloCells(0)[i], &b = soloCells(1)[i];
        if (!muteOnly && a.serial != r.serial && !sameCell(a.solo, b.solo)) one(a.serial, "solo", a.channel + mp::kFields[1].offset, a.solo, b.solo);
        if (!sameCell(a.mute, b.mute)) one(a.serial, "mute", a.channel + mp::kFields[0].offset, a.mute, b.mute);
    }
    fputc(']', f); return comma;
}
static void opSoloTransition(FILE* f, const char* op, unsigned long long requestId) {
    if (!needMixerLevel(f)) return;
    static mc::SoloTransition st; rc::resetInPlace(st);
    static Spec sp; rc::resetInPlace(sp);
    char baseOp[513];
    if (!sp.source.split(op,baseOp)) return mrefuse(f,"invalid_mixer_source_track_scope");
    if (const char* why = mc::parseSoloTransition(op, st)) return mrefuse(f, why);
    // 15: the host shows no preview of what it will link, so "only mutes may follow" cannot be promised before the write.
    if (st.policy == mc::SoloPolicy::LinkedMuteOnly && st.expected != st.value)
        return mrefuse(f, "mixer_Solo_muting_only_preflight_unavailable_no_setter", nullptr, ",\"native_Solo_transition_verified\":false");
    if (st.s.pid != GetCurrentProcessId() || st.s.epoch != mx::epoch) return mrefuse(f, "mixer_Solo_session_changed_no_setter");
    mc::Request& r = sp.r;
    r.pid = st.s.pid; r.root = st.s.root; r.epoch = st.s.epoch; r.serial = st.s.serial; r.definition = &mp::kFields[1]; r.slot = 0;
    r.expected = st.expected; r.value = st.value; snprintf(r.field, sizeof(r.field), "solo");
    sp.kind = "solo_transition"; sp.soloFrame = true; sp.frame = st.frame; sp.policy = st.policy;
    sp.pendingWhy = "mixer_Solo_owner_or_pending_changed_no_setter"; soloCells(0).clear(); soloCells(1).clear();
    if (!performWrite(f, sp, requestId)) return;
    fprintf(f, "\"ok\":%s,\"operation\":\"set_mixer_solo_transition\",\"mutation_submitted\":true,\"setter_calls\":1,\"before_raw\":%.9g,\"requested_raw\":%.9g,\"after_raw\":",
            jb(out.good), static_cast<double>(out.before.raw), static_cast<double>(r.value));
    num(f, out.after.raw);
    fputs(",\"effect_policy\":", f); js(f, st.policyText);
    fprintf(f, ",\"frame_before\":\"%016llx\",\"frame_after\":", out.frames0.frame);
    if (out.frames1Ok) fprintf(f, "\"%016llx\"", out.frames1.frame); else fputs("null", f);
    fprintf(f, ",\"other_channels_solo_unchanged\":%s,\"linked_channel_changes\":", jb(out.frames1Ok && out.frames1.others == out.frames0.others));
    const bool linked = emitLinked(f, r, false); fputs(",\"linked_mute_changes\":", f); emitLinked(f, r, true);
    fprintf(f, ",\"linked_changes_observed\":%s", jb(linked));
    fprintf(f, ",\"native_compare_and_set\":true,\"native_callback_complete_frame_guard\":%s,\"before_frame\":", jb(out.frames1Ok));
    emitSoloFrame(f, r, true, out.frames0.frame, soloCells(0)); fputs(",\"after_frame\":", f); emitSoloFrame(f, r, out.frames1Ok, out.frames1.frame, soloCells(1));
    fputs(",\"human_concurrency_proven\":false,\"whole_scene_atomic\":false", f);
    fprintf(f, ",\"native_Solo_transition_verified\":%s,\"explicit_vs_implicit_mute_distinguished\":false,\"automatic_retry_or_compensation\":false,\"native_Undo_claimed\":false", jb(out.accepted));
    fprintf(f, ",\"effect_verified\":%s,\"result_unknown\":%s,\"journal_complete\":%s,\"compensation\":", jb(out.accepted), jb(!out.good), jb(out.journalComplete));
    if (out.good) emitCompensation(f, r, out.before, out.after); else fputs("null", f);
    fputs(",\"error\":", f); js(f, out.good ? nullptr : "mixer_Solo_transition_unverified_preserve_observed_frames_no_retry");
    emitWriteMembers(f, sp);
    fputc(',', f); emitLevel(f); fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f);
}

// ── insert power / bypass (15 p0_insert_slots / p0_insert_power wires) ──
// The member inspect_insert_slot_controls adds: what was read of a switch that carries another owner or tag than expected (F6).
static void emitInsertBinding(FILE* f, const Target& t, const Target* power) {
    // Seen live (window c-02): the host binds the bypass of a loaded insert to the effect itself, with the plug-in's own tag. That is the
    // normal case and needs no remark.
    auto remark = [](const Target* x) { return x && x->boundByTarget && x->memberOwner != x->effect; };
    const Target* odd = remark(&t) ? &t : remark(power) ? power : nullptr;
    if (odd) { fputs("\"binding_read\":", f); js(f, odd->bound); fputc(',', f); }
}
#include "host16_plugin_switch.inc"

// ── set_mixer_volume_db: the inverse of the R16-D2 fader-curve replica, then the volume_raw / send volume write ──
// Merge order (results/r16-mixervals): (1) host16/host16_mixer_values_profile.hpp, (2) host16/host16_mixer_values.inc
// inside namespace mx (faderGain, valuesProfileOk, vprof.log10fn), (3) this file: compiled in when (1) is present.
struct Fader { double (*gain)(double) = nullptr; double (*log10fn)(double) = nullptr; const char* why = nullptr; };
static Fader faderReplica() {
    Fader r;
#if defined(HOST16_MIXER_WRITE_TEST_FADER)
    r = HOST16_MIXER_WRITE_TEST_FADER();
#elif __has_include("host16_mixer_values_profile.hpp")
    bool ok = false;
    auto body = [&] { NativeRegionCacheScope regions; ok = mx::valuesProfileOk(); };
    if (!H16_GUARD(body, "host16_mixer_write_fader_profile") || !ok) r.why = "fader_replica_profile_check_failed";
    else if (!mx::vprof.log10fn) r.why = mx::vprof.mathWhy ? mx::vprof.mathWhy : "volume_display_math_import_unverified";
    else { r.gain = &mx::faderGain; r.log10fn = mx::vprof.log10fn; }
#else
    r.why = "fader_replica_not_merged(results/r16-mixervals host16_mixer_values_profile.hpp + host16_mixer_values.inc; merge order: profile, values.inc in mx, then this file)";
#endif
    return r;
}
// 15's members of this reply (mixer-channel-state.inc:188-193): the text the fader shows now, as a number, and the step of that text.
static void emitVolumeReadback(FILE* f, const mc::Request& r, double requested) {
    static Target t; static mx::MixRoot root; static mx::VRead v; rc::resetInPlace(v);
    const bool channel = r.definition == fieldNamed("volume_raw"); const auto k = mx::valuesConfirm(); const bool shown = channel ? k.volumeDisplay : k.sendLevelDisplay;
    bool read = false;
    auto body = [&] {
        NativeRegionCacheScope regions; mx::valuesBeginRequest();
        if (!resolve(r.definition, r.slot, r.serial, t, root) || !mx::valuesProfileOk()) return;
        mx::vMixer = root.mixer; read = true;
        mx::readMember(channel ? t.channel : t.send, channel ? mx::hv::kChannelMembers[mx::hv::cmVolume] : mx::hv::kSendMembers[mx::hv::smLevel], channel && k.unboundOwnerAccepted, shown, v);
    };
    const bool known = H16_GUARD(body, "host16_mixer_write_volume_readback") && read && shown && !v.reason && v.textKnown, number = known && strcmp(v.text, "-oo");
    const char* point = number ? strchr(v.text, '.') : nullptr; const size_t decimals = point ? strlen(point + 1) : 0;
    fprintf(f, ",\"track_id\":\"%llx-%u\",\"requested_db\":%.17g,\"accepted_db\":%s,\"display_step_db\":", r.epoch, r.serial, requested, number ? v.text : "null");
    if (number) fprintf(f, "%.17g", decimals == 0 ? 1.0 : decimals == 1 ? 0.1 : decimals == 2 ? 0.01 : 0.001); else fputs("null", f);
    fputs(",\"observed_display\":", f); js(f, known ? v.text : nullptr);
    fprintf(f, ",\"same_parameter_and_project_verified\":%s,\"rolled_back\":false", jb(out.stable));
}
static void opVolumeDb(FILE* f, const char* op, unsigned long long requestId) {
    if (!needMixerLevel(f)) return;
    static mc::VolumeDb v; rc::resetInPlace(v);
    static Spec sp; rc::resetInPlace(sp);
    char baseOp[513];
    if (!sp.source.split(op,baseOp)) return mrefuse(f,"invalid_mixer_source_track_scope");
    char preScope[513];
    if (!sp.sendGuard.split(op,preScope)) return mrefuse(f,"invalid_send_destination_scope");
    if (const char* why = mc::parseVolumeDb(op, v)) return mrefuse(f, why);
    if (v.s.pid != GetCurrentProcessId() || v.s.epoch != mx::epoch) return mrefuse(f, "mixer_field_session_changed");
    const Fader fd = faderReplica();
    if (!fd.gain) return mrefuse(f, fd.why, "none: the fader curve of this host differs from the analysed build");
    float n = 0; double achieved = 0;
    if (!mc::invertDb(v.db, fd.gain, fd.log10fn, n, achieved)) return mrefuse(f, "volume_db_not_reachable_on_the_fader_curve");
    mc::Request& r = sp.r;
    r.pid = v.s.pid; r.root = v.s.root; r.epoch = v.s.epoch; r.serial = v.s.serial;
    r.definition = mc::fieldNamed(v.slot >= 0 ? "send_volume" : "volume_raw"); r.slot = v.slot >= 0 ? v.slot : 0;
    r.expected = v.expected; r.value = n; snprintf(r.field, sizeof(r.field), "%s", r.definition->name);
    sp.kind = "mixer_volume_db";
    sp.motion279.sampled=v.sampled; sp.motion279.cell=v.cell;
    if (!performWrite(f, sp, requestId)) return;
    double after = NAN; if (std::isfinite(out.after.raw)) { const double g = fd.gain(out.after.raw); after = g > 0 ? 20.0 * fd.log10fn(g) : -HUGE_VAL; }
    fprintf(f, "\"ok\":%s,\"operation\":\"set_mixer_volume_db\",\"mutation_submitted\":true,\"setter_calls\":1,\"db_requested\":%.6g,\"db_target_on_curve\":%.6g,\"db_after\":",
            jb(out.good), v.db, achieved);
    if (std::isfinite(after)) fprintf(f, "%.6g", after); else fputs("null", f);
    fprintf(f, ",\"before_raw\":%.9g,\"requested_raw\":%.9g,\"after_raw\":", static_cast<double>(out.before.raw), static_cast<double>(n)); num(f, out.after.raw);
    fprintf(f, ",\"effect_verified\":%s,\"result_unknown\":%s,\"journal_complete\":%s,\"compensation\":", jb(out.accepted), jb(!out.good), jb(out.journalComplete));
    if (out.good && !sp.motion279.active) emitCompensation(f, r, out.before, out.after); else fputs("null", f);
    if (sp.motion279.active) {
        const auto& m279=sp.motion279;
        fprintf(f,",\"volume_modulation\":{\"observed\":\"at_submit\",\"base_value_observed\":false,"
                "\"cause_confirmed\":false,\"target_device_id\":\"%lld\",\"target_parameter_tag\":%d,"
                "\"source_device_id\":\"%lld\",\"source_parameter_tag\":%d,\"depth\":%.17g,"
                "\"frame_raw\":%.9g,\"cell_raw\":%.9g,\"before_set_raw\":%.9g,\"immediate_raw\":",
                m279.device,m279.parameter,m279.source,m279.key,m279.depth,
                static_cast<double>(r.expected),static_cast<double>(m279.cell),static_cast<double>(m279.atSet));
        num(f,m279.immediate);
        fputs(",\"verified_at\":",f);
        js(f,!out.accepted?nullptr:closeEnough(out.t,out.after.raw,r.value)?"after_end":"before_end");
        fputs("}",f);
    }
    fputs(",\"error\":", f); js(f, out.good ? nullptr : "mixer_volume_db_not_verified_preserve_receipt");
    emitVolumeReadback(f, r, v.db); emitWriteMembers(f, sp);
    fputc(',', f); emitLevel(f); fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f);
}

// ── MixConsole history (rung 2): memory read of the active project's history, undo / redo through the W1 command service ──
#include "host16_mixer_history.inc"
// One step of the MixConsole history, made by the two functions behind the panel's own Undo and Redo buttons: bool f(void), true = a step was made.
// 15 sends the command (mixconsole-history-operation.inc:27, 224-238) and asks "is it enabled" around it. On 16 the command's handler does the
// step for the question too and answers 1 always: six calls, six steps (sealed map fable-static/mixhistory-r2, MAP.md section 8). So nothing is asked.
// Each row: what is called, then the two bodies it runs in; lengths and digests from map.json.
constexpr bool kMixPanelStepObserved = true;   // rule 17: open in a trial build; the integrator sets it after the non-author review and the live steps
static bool mixPanelStepOpen() {
#ifdef HOST16_MIX_STEP_TEST_OPEN
    return HOST16_MIX_STEP_TEST_OPEN();   // offline harness only
#else
    return kMixPanelStepObserved;
#endif
}
static constexpr calls::BodyPin kPanelUndo[] = {{"mx.panel.undo", 0x2cf9910, 57, "10:0a1103cf52b6177c6d8879e5a644341edf900f64fb76d6173f0df1ab3749c50d", 0x17cb506f7795eab8ull},
    {"mx.filtered.undo", 0x38b8700, 75, "10:064f9a55839bc727d0039ad772f42578d177eaaf7a0935d864d846bd501704e1", 0xb0104ea24102b75dull}, {"mx.entry.undo", 0x38b7fb0, 282, "10:9e3c503094ccc4c07b9caf73e780d01e862a893ac5432bee355574fbae235892", 0x28b7a56361a47708ull}};
static constexpr calls::BodyPin kPanelRedo[] = {{"mx.panel.redo", 0x2cf8ea0, 57, "10:6ebbe94d6d3b487eb78dfdfc22679928152b78e276929b1bfde6365c0167f1f3", 0xc9e3599f4d76988full},
    {"mx.filtered.redo", 0x38b8630, 75, "10:064f9a55839bc727d0039ad772f42578d177eaaf7a0935d864d846bd501704e1", 0xa8b211e1e1148d11ull}, {"mx.entry.redo", 0x38b6b50, 279, "10:9e3c503094ccc4c07b9caf73e780d01e862a893ac5432bee355574fbae235892", 0x620db610cc850277ull}};
static void panelStep(wr::CmdRun& r, uintptr_t root, bool undo) {   // r.result: 1 a step was made, 0 none and nothing changed
    r.root = root; r.epoch = wr::ws.scopeEpoch; const auto& rows = undo ? kPanelUndo : kPanelRedo;
    for (const auto& b : rows) if (const auto g = wr::pr::bodyCheck(&b, "body_pin_missing"); !g.ok) { gateLog.id = b.id; gateLog.why = g.why; r.why = "mixconsole_step_call_gate_refused"; return; }
    if (!wr::freshProject(root, r.epoch)) { r.why = "command_active_project_changed"; return; }
    if (!wr::live_ui::handoff(root)) { r.why = "ui_changed_before_command"; return; }
    if (const char* busy = hostBusyReason()) { r.why = busy; return; }
    r.ran = r.attempted = true; wr::wcall(); ++r.calls; ++wr::ws.commandsExecuted;
    r.result = reinterpret_cast<bool (*)()>(callAddress(state.base + rows[0].rva))() ? 1 : 0;
    r.executed = r.result == 1;
}
#include "host16_mixer_step.inc"
static void opMixHistory(FILE* f, const char* op) {
    static mc::MixHistoryRequest q; rc::resetInPlace(q);
    if (const char* why = mc::parseMixHistory(op, q)) return mrefuse(f, why);
    if (q.pid != GetCurrentProcessId()) return mrefuse(f, "mixer_field_session_changed");
    if (q.slotClause && q.epoch != mx::epoch) return mrefuse(f, "stale_session_track_id");
    static Registry g;
    if (!guardedRegistry(g)) return mrefuse(f, g.error ? g.error : "registry_unavailable");
    if (!g.activeRoot || g.activeRoot != q.root) return mrefuse(f, "expected_root_is_not_the_active_project");
    static MixHists m0, m1;
    const auto historyEpoch=state.scopeEpoch;
    static std::vector<MixStep> steps;
    const bool okBefore = guardedMixHists(m0, mixHistA, q.inspect ? &steps : nullptr);
    if (q.inspect) {
        if (!wr::freshProject(q.root,historyEpoch)) return mrefuse(f,"mixconsole_project_changed_during_read");
        // Memory only, as 15: asking Cubase whether the commands are enabled creates the history (W2d c-02, 018 and 020).
        fprintf(f,"\"active_root\":\"%llx\",",q.root);
        fputs("\"ok\":", f); fputs(jb(okBefore), f); fputs(",\"read_only\":true,\"operation\":\"inspect_mixconsole_history\",\"mixconsole_history\":", f); emitMixHists(f, m0, mixHistA, &steps);
        fputs(",\"error\":", f); js(f, okBefore ? nullptr : m0.why);
        fprintf(f, ",\"creates_history\":false,\"creates_history_host\":false,\"host_calls_this_request\":0,"); emitLevel(f); fputs("}", f); return;
    }
    // 15 (mixconsole-history-operation.inc:195-197): this history is separate from the one a transaction brackets; its top step may be somebody else's.
    if (bridge_edit::txr().on) return mrefuse(f, "MixConsole_history_step_refused_inside_transaction_separate_history_send_it_alone");
    if (!wr::granted(2)) return mrefuse(f, "write_level_2_required");
    if (const char* refusal = hostCallRefusal()) return mrefuse(f, refusal);
    if (!mixPanelStepOpen()) return mrefuse(f, "write_not_yet_observed_on_a_live_cubase_16");
    // What the bridge reads of the history names the step; it never decides whether there is one. Cubase's function answers that.
    static wr::History h0, h1; wr::guardedHistory(h0, g.activeRoot);   // reported only
    if (const char* b = hostBusyReason()) return mbusy(f, b);
    // 15's slot clause: the step is the undo of a replaced plug-in, so the slot must hold another plug-in now, and the old one after.
    host16_plugin_load_core::ClassID expected; SlotIdentity slotA, slotB; const char *slotWhyA = nullptr, *slotWhyB = nullptr;
    auto readSlot = [&](SlotIdentity& id, const char*& why) {
        static Target t; static mx::MixRoot root;
        auto body = [&] { NativeRegionCacheScope regions; why = resolve(&kInsertOnField, q.slot, q.serial, t, root) ? readSlotIdentity(t, false, id) : t.why ? t.why : "insert_slot_unavailable"; };
        if (!H16_GUARD(body, "host16_mixer_write_mixhist_slot")) why = "read_chain_guarded_read_fault";
        return !why;
    };
    auto holds = [&](const SlotIdentity& id) { return id.cid.present() && id.cid == expected; };
    if (q.slotClause) {
        if (!expected.parse(q.cid)) return mrefuse(f, "invalid_mixconsole_history_request");
        const bool read = readSlot(slotA, slotWhyA), empty = !read && slotWhyA && !strcmp(slotWhyA, "insert_slot_empty");
        if (!read && !empty) return mrefuse(f, slotWhyA);
        if (q.undo && empty) return mrefuse(f, "slot_empty_top_MixConsole_step_is_not_this_replace_no_dispatch");
        if (q.undo && holds(slotA)) return mrefuse(f, "slot_already_holds_expected_class_top_MixConsole_step_is_not_this_replace_no_dispatch");
    }
    const char* name = q.undo ? mf::kMixHistUndo : mf::kMixHistRedo;
    gateLogReset();
    static wr::CmdRun run; rc::resetInPlace(run);
    const unsigned long long callsBefore = state.hostCalls;
    static TransportMemory rolling;
    auto transportStopped = [&] { return guardedTransportMemory(rolling, g.activeRoot) && rolling.playing.read && !rolling.playing.value; };
    const bool rollingBefore = !transportStopped(), cellsBefore = guardedStepCells(stepA());
    auto body = [&] { NativeRegionCacheScope regions; panelStep(run, g.activeRoot, q.undo); };
    if (!H16_GUARD(body, "host16_mixer_write_mixhist_command")) {
        state.hostFault = true; latch("mixer_write", "read_chain_guarded_fault_during_host_call"); mdrop("host_fault"); wr::wdrop("host_fault");
        return wr::commandFault(f, run);
    }
    if (!run.attempted) return mrefuse(f, run.why);
    // 15 (mixconsole-history-operation.inc:239-264): a plug-in may come back after the command returned; posted messages run meanwhile, no input.
    // Only then, as 15: without a clause Cubase's own answer is the proof.
    const ULONGLONG waitFrom = GetTickCount64(); unsigned long long waited = 0;
    bool same = false, okAfter = false, cells = false, byHistory = false, byControls = false, bySlot = false, observed = false;
    for (;;) {
        same = wr::freshProject(g.activeRoot, run.epoch);
        rc::resetInPlace(m1); m1.why = "command_active_project_changed_after_execute";
        okAfter = same && guardedMixHists(m1, mixHistB);
        byHistory = mixMovement(m0, mixHistA[0], m1, mixHistB[0], q.undo);
        if (q.slotClause && run.executed && same) bySlot = readSlot(slotB, slotWhyB) && holds(slotB);
        const bool open = run.executed && same && q.slotClause && !bySlot;
        waited = GetTickCount64() - waitFrom; const bool last = !open || waited >= 2000 || state.hostFault;
        if (run.executed && same && last) {   // the controls are read once, for the reply
            cells = cellsBefore && guardedStepCells(stepB());
            byControls = cells && movedCells(rollingBefore || !transportStopped()) && !byHistory;
        }
        // With a slot clause only the plug-in in that slot counts (15: verified = verify.on ? slotVerified : changed).
        observed = run.executed && same && (!q.slotClause || bySlot);
        if (observed || last) break;
        stepPump(50);
    }
    const bool hOk = same && wr::guardedHistory(h1, g.activeRoot);   // the project history is reported, never judged
    if (observed) ++ms.verified;
    if (run.executed) ++ms.writes;
    muse();
    // Cubase made no step: there is none, or (steps are still listed) its history was busy. Nothing changed; the request may be sent again.
    const bool listed = okAfter && m1.count && (q.undo ? mixHistB[0].undoCount : mixHistB[0].redoCount);
    const char* why = observed ? nullptr : !run.executed ? (listed ? "MixConsole_history_took_no_step_now_nothing_changed" : q.undo ? "host_reports_no_MixConsole_step_to_undo" : "host_reports_no_MixConsole_step_to_redo") :
        !same ? "command_active_project_changed_after_execute" : "slot_did_not_hold_expected_plugin_class_within_2s";
    // 15's names and meanings (:268-282). dispatch_result there is the command's result, 0 = done; here 0 = Cubase made the step, 1 = it made none (then, as 15 with this error, write_attempted is false).
    fprintf(f, "\"ok\":%s,\"operation\":\"%s\",\"executed\":%s,\"write_attempted\":%s,\"command\":", jb(observed), q.undo ? "undo_mixconsole_step" : "redo_mixconsole_step", jb(run.executed), jb(run.executed));
    js(f, name); fputs(",\"category\":", f); js(f, mf::kMixHistCategory);
    fprintf(f, ",\"dispatch_result\":%d,\"accepted\":%s,\"same_project\":%s,\"effect_observed\":%s", run.executed ? 0 : 1, jb(run.executed), jb(same), jb(observed));
    fputs(",\"verified_by\":", f); js(f, !observed ? nullptr : q.slotClause ? "slot_plugin_class" : byHistory ? "mixconsole_history" : byControls ? "changed_controls" : "host_answer");
    fprintf(f, ",\"effect_unverified\":%s", jb(run.executed && same && !observed)); emitMovedCells(f, cells);
    fputs(",\"undo_enabled_before\":null,\"redo_enabled_before\":null,\"undo_enabled_after\":null,\"redo_enabled_after\":null", f);   // never asked
    if (q.slotClause) {
        fprintf(f, ",\"slot_verify\":{\"requested\":true,\"slot\":%d,\"verified\":%s,\"read\":%s,\"why\":", q.slot, jb(run.executed && bySlot), jb(run.executed && !slotWhyB)); js(f, slotWhyB);
        // 15 gives its whole slot state here; the class and the instance are what tells a restored plug-in from the replacement
        auto held = [&](const char* k, const SlotIdentity& id, const char* w) { const bool on = !w && id.cid.present(); fprintf(f, ",\"%s\":{\"read\":%s,\"empty\":%s,\"instance\":", k, jb(!w), jb(w && !strcmp(w, "insert_slot_empty")));
            if (on) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(id.node)); else fputs("null", f); fprintf(f, ",\"is_expected_class\":%s}", jb(on && holds(id))); };
        held("before", slotA, slotWhyA); held("after", slotB, run.executed ? slotWhyB : "not_read");
        fprintf(f, ",\"instance_changed\":%s,\"parameter_state_restored\":null,\"parameter_state_note\":\"not read: whether the restored plug-in carries its previous parameter values is a live check\"", run.executed && !slotWhyB ? jb(slotA.node != slotB.node) : "null");
        fprintf(f, ",\"waited_ms\":%llu,\"budget_ms\":2000,\"read_with\":\"inspect_insert_slot_controls\"}", waited);
    }
    else fprintf(f, ",\"waited_ms\":%llu", waited);
    emitRecording(f); fputs(",\"error\":", f); js(f, why);
    fputs(",\"undoes_top_MixConsole_step_whoever_made_it\":true,\"mixconsole_history_before\":", f); emitMixHists(f, m0, mixHistA); fputs(",\"mixconsole_history_after\":", f); emitMixHists(f, m1, mixHistB);
    // 15 (:284-302): which entry this command stepped, by the entry itself
    const bool topChecked = okBefore && okAfter && m0.count && m1.count;
    const wr::Entry& took = q.undo ? mixHistA[0].top : mixHistA[0].redo; const bool identified = topChecked && took.entry && took.entry == (q.undo ? mixHistB[0].redo : mixHistB[0].top).entry;
    fprintf(f, ",\"top_entry_checked\":%s,\"stepped_entry_identified\":%s,\"stepped_entry_label\":", jb(topChecked), jb(identified)); if (identified && took.label.ok) jw(f, took.label.text); else fputs("null", f);
    // 15's other members (:268-311), same names and texts
    fprintf(f, ",\"observed_command_state_change\":null,\"verified_live\":false,\"history\":\"MixConsole (separate from the project History)\",\"verify_restored_state_with\":\"inspect_plugins / inspect_plugin_parameter_values\","
               "\"warning\":\"this %s whatever step is on top of the MixConsole history, including a step the user made by hand\"", q.undo ? "undoes" : "redoes");
    if (!topChecked) fputs(",\"top_entry_check_note\":\"the MixConsole History could not be read in the known class (see mixconsole_history_before.note); the slot pre-check is the only identity check\"", f);
    // The way back when the command ran and this is not the step that was wanted. 15 gives it with a slot clause only.
    if (run.executed && same && !observed)
        fprintf(f, ",\"other_step_undone\":%s,\"redo_route\":\"%s_mixconsole_step:expected_pid=%lu:expected_root=%llx\",\"redo_route_note\":\"Cubase MixConsole History > %s (the same command) puts back whatever step this %s; check the MixConsole History window first\"",
                identified ? "\"see_stepped_entry_label\"" : "\"unknown\"", q.undo ? "redo" : "undo", GetCurrentProcessId(), static_cast<unsigned long long>(q.root), q.undo ? "Redo" : "Undo", q.undo ? "undid" : "redid");
    fprintf(f, ",\"project_history_unchanged\":%s,\"native_undo\":true,\"host_calls_this_request\":%llu,", hOk && h0.ok ? jb(h1.token == h0.token) : "null", state.hostCalls - callsBefore);
    emitLevel(f); fprintf(f, ",\"project_touched\":%s,\"host_verified_on_build\":false}", jb(run.executed));
}

// ── the report-only pass: every row against the image vtables (and the live notify listener) ──
static void opTargets(FILE* f, const char* op) {
    if (*wr::argsOf(op)) return mrefuse(f, "mixer_write_target_report_takes_no_arguments");
    gateLogReset();
    bool allOk = state.report.passed;
    fputs("\"ok\":true,\"read_only\":true,\"report_only\":true,\"host_verified_on_build\":false,\"targets\":[", f);
    for (size_t i = 0; i < mp::kTargetCount; ++i) {
        const auto& e = mp::kTargets[i];
        cg::GateResult g;
        auto body = [&] { NativeRegionCacheScope regions; g = cg::check(state.report.image, state.base, 0, &e, e.role == calls::Role::Call, Reader{}, state.base + e.vtableRva); };
        if (!state.report.passed) g.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_mixer_write_report_gate")) { rc::resetInPlace(g); g.why = "read_chain_guarded_read_fault"; }
        if (!g.ok) allOk = false;
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, e.id); fputs(",\"role\":", f); js(f, cg::roleName(e.role)); fputs(",\"expected_class\":", f); js(f, e.rttiClass);
        fprintf(f, ",\"this_offset\":%u,\"slot\":%u,\"expected_target_rva\":", e.thisOffset, e.slot); jhex(f, e.targetRva);
        fprintf(f, ",\"class_ok\":%s,\"vtable_ok\":%s,\"slot_ok\":%s,\"pin_ok\":%s,\"body_digest_ok\":%s,\"callable\":%s,\"gate_ok\":%s,\"why\":",
                jb(g.classOk), jb(g.vtableOk), jb(g.slotOk), jb(g.pinOk), jb(g.bodyOk), jb(e.callable), jb(g.ok));
        js(f, g.why); fputc('}', f);
    }
    // the notify listener (0x29f4480 calls its slot 5 on every value change): its class, memory only, never called by us
    uintptr_t listener = 0, lvt = 0; char lcls[128] = {};
    auto lbody = [&] {
        NativeRegionCacheScope regions;
        if (rdv(state.base + mf::kNotifyListenerRva, listener) && listener && objectAddressOk(listener) && rdv(listener, lvt) && vtableAddressOk(lvt)) {
            const auto v = rc::rttiOfVtable(state.report.image, lvt, Reader{});
            if (v.ok) copyName(lcls, sizeof(lcls), v.name);
        }
    };
    if (state.report.passed && !H16_GUARD(lbody, "host16_mixer_write_report_listener")) { listener = 0; lcls[0] = 0; }
    fputs("],\"notify_listener\":{\"present\":", f); fputs(jb(listener != 0), f); fputs(",\"class\":", f); js(f, lcls[0] ? lcls : nullptr);
    fputs(",\"called_by_bridge\":false,\"reached_by\":\"Value@0 slot 44 0x29f4480 (the host's notify, as for every UI change)\"}", f);
    fputs(",\"wired_fields\":[", f);
    for (size_t i = 0; i < sizeof(mp::kFields) / sizeof(mp::kFields[0]); ++i) { if (i) fputc(',', f); js(f, mp::kFields[i].name); }
    for (const auto& x : is::kStrip) { fputc(',', f); js(f, x.field.name); }
    fputs("]", f);
    p4::reportRouting(f);   // separate from "targets": it approves nothing and blocks nothing
    ++ms.reports;
    const bool readTop = state.probeLevel == rc::kMaxProbeLevel && !state.latched, ladder = wr::granted(1);
    noteActivity();
    const char* next = ms.level == 0 ? "1" : ms.level == 1 ? "2" : "null";
    fprintf(f, ",\"all_targets_match\":%s,\"read_level_3\":%s,\"write_level_1\":%s,\"next_mixer_write_level\":%s,\"next_mixer_write_level_approved\":%s,"
               "\"host_calls_this_request\":0,", jb(allOk), jb(readTop), jb(ladder), next, jb(allOk && ladder));
    emitLevel(f); fputc(',', f); issueNonce(f); fputc('}', f);
}

// set_mixer_write_level:<0|1|2>[:pid=<pid>:nonce=<16 hex>]: a limit under the write level. The wire of the former ladder stays valid;
// a pid of another process is refused, a nonce is accepted and not needed.
static void opSetLevel(FILE* f, const char* op) {
    const char* arg = strchr(op, ':');
    unsigned wanted = 99; unsigned long pid = GetCurrentProcessId(); bool malformed = false;
    if (arg && arg[1] >= '0' && arg[1] <= '9' && (!arg[2] || arg[2] == ':')) {
        wanted = static_cast<unsigned>(arg[1] - '0');
        const char* p = arg + 2;
        while (*p == ':') {
            char* end = nullptr;
            if (!strncmp(++p, "pid=", 4)) { pid = strtoul(p + 4, &end, 10); if (end == p + 4) malformed = true; }
            else if (!strncmp(p, "nonce=", 6)) { (void)_strtoui64(p + 6, &end, 16); if (end == p + 6) malformed = true; }
            else { malformed = true; break; }
            p = end;
        }
        if (*p) malformed = true;
    } else malformed = true;
    const unsigned before = ms.level;
    auto answer = [&](bool ok, const char* why) {
        if (!ok && wanted > before && wanted <= kMaxMixerWriteLevel) ++ms.raiseRefusals;
        fprintf(f, "\"ok\":%s,\"mixer_write_level\":%u,\"previous_mixer_write_level\":%u,\"requested_mixer_write_level\":", jb(ok), ms.level, before);
        if (wanted <= kMaxMixerWriteLevel) fprintf(f, "%u", wanted); else fputs("null", f);
        fputs(",\"mixer_write_level_name\":", f); js(f, kLevelNames[ms.level]); fputs(",\"error\":", f); js(f, why);
        fprintf(f, ",\"write_level\":%u,\"read_probe_level\":%u,\"host_state_changed\":false,\"bridge_local_state_only\":true}", wr::ws.level, state.probeLevel);
    };
    if (malformed) return answer(false, "mixer_write_level_request_malformed");
    if (wanted > kMaxMixerWriteLevel) return answer(false, "mixer_write_level_must_be_0_1_or_2");
    if (pid != GetCurrentProcessId()) return answer(false, "mixer_write_raise_pid_is_not_this_process");
    ms.limit = wanted;
    if (ms.level > wanted) { ++ms.drops; if (!wanted) ++ms.m1Drops; ms.lastDrop = "lowered_by_request"; ms.level = wanted; }
    mcheck();
    if (ms.level >= wanted) return answer(true, nullptr);
    if (const char* refusal = hostCallRefusal()) return answer(false, refusal);
    answer(false, wanted == 2 && wr::granted(1) ? "write_level_2_commands_required_for_mixconsole_history" : "write_level_1_required");
}

static void opLadder(FILE* f, const char* op) {
    if (*wr::argsOf(op)) return mrefuse(f, "inspect_mixer_write_ladder_takes_no_arguments");
    fputs("\"ok\":true,\"read_only\":true,", f); emitLevel(f);
    fprintf(f, ",\"counters\":{\"host_calls\":%llu,\"setter_calls\":%llu,\"writes\":%llu,\"verified\":%llu,\"refusals\":%llu,\"busy_yields\":%llu,\"drops\":%llu,\"raise_refusals\":%llu,\"journal_failures\":%llu},\"last_drop\":",
            ms.hostCalls, ms.setterCalls, ms.writes, ms.verified, ms.refusals, ms.busy, ms.drops, ms.raiseRefusals, ms.journalFailures);
    js(f, ms.lastDrop);
    fputs(",\"requires\":\"write level 1; level 2 for the MixConsole History commands. The level follows the write level and asks for nothing else\"", f);
    fputs(",\"wired_fields\":[", f);
    for (size_t i = 0; i < sizeof(mp::kFields) / sizeof(mp::kFields[0]); ++i) {
        const auto& x = mp::kFields[i];
        if (i) fputc(',', f);
        fputs("{\"field\":", f); js(f, x.name); fputs(",\"key\":", f); js(f, x.key); fputs(",\"owner\":", f); js(f, x.owner == mp::Owner::Send ? "send_slot" : "channel");
        fputs(",\"value_class\":", f); js(f, mp::kValueClasses[x.valueClass].rtti); fprintf(f, ",\"member_offset\":\"0x%x\",\"tag\":\"0x%x\"}", x.offset, x.tag);
    }
    for (const auto& x : is::kStrip) {
        fputs(",{\"field\":", f); js(f, x.field.name); fputs(",\"key\":", f); js(f, x.field.key); fputs(",\"owner\":\"channel_input_filter\",\"value_class\":", f); js(f, mp::kValueClasses[mp::kClassParam].rtti);
        if (x.field.offset) fprintf(f, ",\"member_offset\":\"0x%x\",\"tag\":null}", x.field.offset); else fputs(",\"member_offset\":null,\"tag\":null}", f);
    }
    fputs("],\"send_slot_bound\":\"live Sends folder child count of the channel (16 has up to 16 slots; never the product-feature service, never a constant)\"", f);
    fputs(",\"refused_fields\":[", f);
    bool some = false;
    for (const auto& x : mp::kFieldsRefused) {
        if (is::named(x.id)) continue;
        if (some) fputc(',', f);
        some = true;
        fputs("{\"field\":", f); js(f, x.id); fputs(",\"reason\":", f); js(f, x.reason); fputs(",\"live_observation_that_resolves_it\":", f); js(f, x.liveResolver); fputc('}', f);
    }
    fputs("],\"refused_operations\":[", f);
    bool laneComma = false;
    for (size_t i = 0; i < sizeof(mp::kOpsRefused) / sizeof(mp::kOpsRefused[0]); ++i) {
        const auto& x = mp::kOpsRefused[i];
        if (wr::laneOpen(x.id)) continue;   // served now
        if (laneComma) fputc(',', f);
        laneComma = true;
        const char* blocked = host16_plugin_load_core::refusedReason(x.id);
        fputs("{\"operation\":", f); js(f, x.id); fputs(",\"reason\":", f); js(f, blocked ? blocked : x.reason); fputs(",\"live_observation_that_resolves_it\":", f); js(f, blocked ? host16_plugin_load_core::kStaticEvidence : x.liveResolver); fputc('}', f);
    }
    fputs("],\"wired_operations\":[", f);
    for (size_t i = 0; i < sizeof(kMixerWriteOps) / sizeof(kMixerWriteOps[0]); ++i) { if (i) fputc(',', f); js(f, kMixerWriteOps[i]); }
    for (const auto& x : mp::kOpsRefused) if (p4::routingServed(x.id)) { fputc(',', f); js(f, x.id); }
    fputs("],\"rungs\":{\"1\":\"mixer values: set_mixer_field_raw, set_channel_parameter (r/g, profiled keys), set_mixer_solo_transition, set_insert_slot_power / bypass, set_mixer_volume_db; routing operations when the bridge reports them open\","
          "\"2\":\"MixConsole history: undo_mixconsole_step / redo_mixconsole_step (the functions of the MixConsole panel's own buttons); needs write level 2\"}", f);
    fputs(",\"undo\":\"value writes and routing add no step to the project history; whether Cubase adds one to its MixConsole History is not verified on 15 or 16 (each reply shows that history before and after; read inspect_mixconsole_history next); each reply carries a conditional compensating restore; undo_mixconsole_step runs the host's own MixConsole undo\",\"host_calls_this_request\":0,\"host_verified_on_build\":false}", f);
}

static void opRefusedOp(FILE* f, const mp::Refused& x) {
    ++ms.refusals;
    fputs("\"ok\":false,\"mutation_submitted\":false,\"setter_calls\":0,\"error\":\"operation_not_wired_on_16\",\"operation\":", f); js(f, x.id);
    fputs(",\"reason\":", f); js(f, x.reason); fputs(",\"live_observation_that_resolves_it\":", f); js(f, x.liveResolver);
    fputs(",\"executed\":false,\"host_calls_this_request\":0,", f); emitLevel(f); fputs(",\"project_touched\":false}", f);
}

static unsigned long long requestSerial = 0;
}  // namespace mw

// R18-C pass 2: the plug-in parameter rung (a separate trust class; routed from here, so no further shared hunk)
#include "host16_plugin_param.inc"
#include "host16_plugin_load.inc"  // P3, requires P2 instrument-slot memory binding
#include "host16_temp_commit.inc"   // memory-only slot proof for temporary Instrument cleanup
#include "host16_signal_receipt.inc"  // lane signal: reads the load records of lane load
#include "host16_plugin_preset.inc"
// Run the same verified PP1 read in memory, without raw payload or a second response.
// The client already captured a stable pair. Compare exactly once more before SetFx,
// as 15 does after archiving. Keep the Cubase owner and SDK release checks.
namespace pl { namespace select {
static bool stripFingerprint(const lc::Scope& place,const lc::Binding& b,char (&value)[164]) {
    if(!b.strip || !b.occupied() || !::host16_slot_kind::isStrip(place.slot)) return false;
    char op[400]{};
    const int n=snprintf(op,sizeof(op),
        "inspect_plugin_state_snapshot:%llx-%u:section=Strips:slot=%d:child=0:expected_pid=%u:expected_root=%llx:node=%llx:controller=%llx",
        static_cast<unsigned long long>(place.epoch),place.serial,::host16_slot_kind::shown(place.slot),place.pid,
        static_cast<unsigned long long>(place.root),static_cast<unsigned long long>(b.node),static_cast<unsigned long long>(b.controller));
    if(n<=0 || size_t(n)>=sizeof(op)) return false;
    pp::preset::Reader reader{};
    bool collected=false;
    pp::sdkval::read(nullptr,op,reader,static_cast<pp::synth_observation::Frame*>(nullptr),&collected);
    if(!collected) return false;
    const auto& view=reader.snapshot;
    const auto& pair=view.a;
    char id[33]{}; b.cid.print(id);
    if(strcmp(view.classId,id) || !pair.comp.available || pair.comp.bytes.empty() ||
       !(pair.cont.available || pair.cont.unsupported)) return false;
    const int len=snprintf(value,sizeof(value),"%s.%s.%s",id,pair.comp.sha,pair.cont.available?pair.cont.sha:"-");
    return len>0 && size_t(len)<sizeof(value);
}
} }
#include "host16_instrument_state.inc"   // lane presets
#include "host16_plugin_drop.inc"   // lane presets
#include "host16_media_browser.inc"   // lane presets

#include "host16_plugin_slot_identity.inc"

bool wr::mixHistoryToken(uint64_t& token) { return mw::mixHistToken(token); }   // R19-I (F6)
// Same holder, owner, bus types and role as H1 readMenu. No mixer search,
// Prepare, parameter acquisition, history access or setter. The caller has
// already identified the sole Sends folder and rejected duplicate children.
bool mx::sendBinding284(SendPass284& pass, bool emit, uintptr_t ch, uintptr_t holder, unsigned index,
                        int32_t& current, std::string& title) {
    namespace h1 = mw::p4;
    namespace fact = mw::mf;
    const auto offset = pass.seen++;
    if (offset >= _countof(pass.first) || (emit && offset >= pass.count)) return false;
    auto& prior = pass.first[offset];
    if (!emit) { prior = {}; pass.count = pass.seen; }
    if (!holder || !h1::vtIs(holder, mw::mp::kSendSlotVt0)) return false;
    h1::Request q{};
    q.route = "send"; q.slot = index;
    h1::Menu m{};
    m.ch = ch; m.holder = holder; m.binding = holder + fact::kBusSend;
    if (!rdv(ch, m.chVt) || !h1::vtIs(m.binding, fact::kBusVt0) ||
        !h1::vtIs(m.binding + fact::kIface, fact::kBusVt16) ||
        !rdv(m.binding + fact::kBusOwner, m.owner) || (m.owner != ch && m.owner != holder) ||
        !rdv(m.binding + fact::kBusRole, m.role) || m.role != h1::expectedRole(q, m.chVt) ||
        !rdv(m.binding + fact::kBusFlags, m.flags) || !(m.flags & 1u) ||
        !rdv(m.binding + fact::kBusCurrent, m.current)) return false;
    if (emit && (prior.channel != ch || prior.holder != holder || prior.owner != m.owner ||
                 prior.index != index || prior.current != m.current)) return false;

    // Labels are optional. Skip empty slots (m.current == 0) so unrouted send
    // slots never exhaust the per-walk menu budget. Resolve a unique menu ID
    // match even if the host checkmark flag lags immediately after routing_set.
    uint64_t token = 0;
    if (m.current != 0 && pass.menuRows < h1::kRows && pass.menuBytes < 65536u &&
        rdv(m.binding + fact::kBusMenu, m.menu) && m.menu && h1::vtIs(m.menu, fact::kMenuVt0)) {
        uintptr_t parents[h1::kMenuDepth] = {m.menu};
        m.expectedRole = h1::expectedRole(q, m.chVt);
        const auto failed = h1::walk(m, parents, 0, "", true);
        pass.menuRows += 1 + m.rows.size();
        pass.menuBytes += m.bytes;
        const bool exactMatch = m.idMatched();
        const bool uniqueIdMatch = !exactMatch && !m.truncated && m.hits == 1 && (m.flags & 1u);
        if (!failed && (exactMatch || uniqueIdMatch)) {
            h1::Hash cached;
            cached.add(m.menu); cached.add(m.token(q));
            token = cached.h;
            if (emit && token && token == prior.label) {
                for (const auto& row : m.rows) {
                    if (!row.kind && row.id == m.current && (!exactMatch || (row.flags & 2u)) && row.label.ok) {
                        title = row.label.text;
                        break;
                    }
                }
            }
        }
    }
    if (!emit) { prior = {ch, holder, m.owner, m.current, index, token}; return false; }
    current = m.current;
    return true;
}

// Same ASendSlot -> VstCtrlPanner -> bound panX proxy -> VstParamValue
// as resolve()/observe() for send_pan. The caller already walked this channel,
// found exactly one Sends folder and matched the holder at a single index.
// No key lookup, controller activation, menu preparation or unrelated W read.
void mx::readSendPan286(uintptr_t ch, uintptr_t holder, unsigned index, VRead& v) {
    rc::resetInPlace(v);
    static_assert(hv::off::kFloatV == mw::mf::kVolPlain && hv::off::kFloatMin == mw::mf::kVolMin &&
                  hv::off::kFloatMax == mw::mf::kVolMax, "same normalized mixer readback");
    if (!valuesProfileOk()) { v.reason = vprof.failure; return; }
    if (!holder) { v.reason = "send_slot_missing_or_ambiguous"; return; }
    if (!vtIs(holder, 0, mw::mp::kSendSlotVt0)) { v.reason = "send_slot_not_an_ASendSlot"; return; }
    static const auto* const def286 = mw::mc::fieldNamed("send_pan");
    if (!def286 || def286->owner != mw::mp::Owner::Send || def286->path != mw::mp::Path::Proxy ||
        !def286->hop || def286->valueClass != mw::mp::kClassParam) { v.reason = kSendPanReason; return; }
    uintptr_t p = 0;
    if (!rdv(holder + def286->hop, p)) { v.reason = "panner_pointer_unreadable"; return; }
    if (!p) { v.reason = "no_panner_on_this_channel_or_send"; return; }
    if (!vtIs(p, 0, def286->hopVt0) || classOf(p) < 0) { v.reason = "send_panner_class_differs"; return; }
    mw::Target t;
    t.channel = ch; t.send = holder;
    if (!mw::bindMember(t, p, def286, 1u << def286->valueClass)) {
        v.reason = t.why ? t.why : "send_pan_proxy_not_bound"; return;
    }
    float x = 0, lo = 0, hi = 0;
    if (const char* why = floatTriple(t.value, x, lo, hi)) { v.reason = why; return; }
    const float normalized = mw::mc::volumeNormalized(x, lo, hi);
    if (!(normalized >= 0.0f && normalized <= 1.0f)) { v.reason = "pan_normalized_out_of_range"; return; }
    v.textHash = 0xcbf29ce484222325ull;
    fnvAdd(v.textHash, ch); fnvAdd(v.textHash, index); fnvAdd(v.textHash, holder);
    fnvAdd(v.textHash, p); fnvAdd(v.textHash, t.proxyCount);
    for (unsigned i = 0; i < t.proxyCount; ++i) fnvAdd(v.textHash, t.proxies[i]);
    fnvAdd(v.textHash, t.value); fnvAdd(v.textHash, t.valueOwner);
    v.raw = normalized; v.rawKnown = true; v.source = "memory_ASendSlot_panX_normalized";
}

bool mx::soloTokens(const MixRoot& r, unsigned long long& frame, unsigned long long& solo) {   // for the census (host16_mixer_read.inc)
    mw::Frames x; if (!mw::soloFrames(r, 0, x)) return false;
    frame = x.frame; solo = x.solo; return true;
}
uint64_t wr::aw::readMix() { static mw::MixHists m; static wr::History hs[mw::kMaxMixHistories]; uint64_t token = 0; return mw::guardedMixHists(m, hs) && m.count && mw::mixHistToken(token) ? token : 0; }   // no history found: not known
namespace wr { static bool mixHistoryKnown() { uint64_t token = 0; bool known = false; mw::mixHistToken(token, &known); return known; } }   // else "moved" is null, not false
static bool mixerWriteOwns(const char* op, size_t n) {
    for (const char* name : mw::kMixerWriteOps) if (strlen(name) == n && !memcmp(name, op, n)) return true;
    for (const auto& x : mw::mp::kOpsRefused) if (strlen(x.id) == n && !memcmp(x.id, op, n)) return true;
    return pluginLifecycleOwns(op, n) || pluginParamOwns(op, n) || pp::inststate::owns(pl::lc::Text(op, n)) || pp::filedrop::owns(pl::lc::Text(op, n)) || mb::owns(pl::lc::Text(op, n));
}
// Reached from writeDispatch (after W1's wcheck) for mixerWriteOwns ops.
static void mixerWriteDispatch(FILE* f, const char* op, size_t n) {
    using namespace mw;
    mcheck();
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    if (is("inspect_mixer_write_ladder")) return opLadder(f, op);
    if (is("inspect_mixer_write_targets")) return opTargets(f, op);
    if (is("set_mixer_write_level")) return opSetLevel(f, op);
    if (is("set_mixer_field_raw")) return opSetField(f, op, ++requestSerial);
    if (is("set_channel_parameter")) return opChannelParameter(f, op, ++requestSerial);
    if (is("set_mixer_solo_transition")) return opSoloTransition(f, op, ++requestSerial);
    if (is("set_insert_slot_bypass") || is("set_insert_slot_power") || is("inspect_insert_slot_controls")) return opInsert(f, op, ++requestSerial);
    if (p4::sf::dispatch(f, op, n, requestSerial)) return;
    if (p4::signalDispatch(f, op, n, requestSerial) || p4::dispatch(f, op, n) || p4::routingDispatch(f, op, n, requestSerial)) return;
    if (is("inspect_mixer_routing_destinations")) return opRouting(f, op);   // pass 3: memory read of the cached routing menu
    if (is("set_mixer_volume_db")) return opVolumeDb(f, op, ++requestSerial);
    if (is("undo_mixconsole_step") || is("redo_mixconsole_step") || is("inspect_mixconsole_history")) return opMixHistory(f, op);
    if (pp::inststate::owns(pl::lc::Text(op, n))) return pp::inststate::dispatch(f, op, n);
    if (pp::filedrop::owns(pl::lc::Text(op, n))) return pp::filedrop::dispatch(f, op, n);
    if (mb::owns(pl::lc::Text(op, n))) return mb::dispatch(f, op, n);
    if (pluginLifecycleOwns(op, n)) return pl::dispatch(f, op, n);
    for (const auto& x : mp::kOpsRefused) if (is(x.id)) return opRefusedOp(f, x);
    if (pluginParamOwns(op, n)) return pluginParamDispatch(f, op, n);
    fputs("\"ok\":false,\"error\":\"mixer_write_operation_not_routed\",\"executed\":false}", f);
}
static void mixerWriteStatus(FILE* f) {
    mw::mcheck();
    fprintf(f, ",\"mixer_write\":{\"compiled\":true,\"slot_identity_v1\":true,\"modulator_power_switch_v1\":true,\"mixer_write_level\":%u,\"mixer_write_level_name\":", mw::ms.level); js(f, mw::kLevelNames[mw::ms.level]);
    fprintf(f, ",\"writes\":%llu,\"verified\":%llu,\"host_calls\":%llu,\"details\":\"inspect_mixer_write_ladder\",\"mix_frames_v1\":true,\"write_on_gesture_v1\":true,\"routing_assign_open\":%s,\"routing_prepare_open\":%s,\"pre_section_open\":true,\"track_mix_scope_v1\":true,\"slot_track_scope_v1\":true,\"routing_track_scope_v1\":true,\"guarded_send_menu_v1\":true,\"sidechain_sender_scope_v1\":true,\"send_destination_scope_v1\":true,\"send_bindings_v1\":true,\"absolute_modulated_fader_v1\":true}",
            mw::ms.writes, mw::ms.verified, mw::ms.hostCalls, jb(mw::p4::routingOpen(true)), jb(mw::p4::routingOpen(false)));
    pluginParamStatus(f);
    pl::lifecycleStatus(f);
}
static bool mixerWritesPerformed() { return mw::ms.writes != 0 || pluginParamWritesPerformed(); }
