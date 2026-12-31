#pragma once
// R16-D2 (2026-12-21): mixer VALUE reads of the Cubase 16.0.5.174 path, from MEMORY only (level 0, zero host calls, zero
// writes). Built and offline-tested only; NOT host-verified. Included by host16/host16_mixer_read.inc INSIDE namespace mx
// (after preFader, before walkChannels): it uses the R14-D walk (classOf / kids / childAt / readName / bput ...) and the
// chain's guarded reads (rd / rdv inside H16_GUARD with a NativeRegionCacheScope).
//
// What is read (handoff/notes/R16-S6-mixer-values-study.md sections 1, 6; every offset / vtable / constant re-derived
// from the 16 exe by results/r16-mixervals/tools/gen_mixervals_profile16.py into host16/host16_mixer_values_profile.hpp):
//   the values stored INSIDE the channel / send objects (Binding::Value members built in place by the constructors):
//   volume (VSTVolumeValue, fader units 0..32767 -> normalized raw, dB text by the replicated fader curve), mute / solo /
//   solo defeat / record / monitor / read / write (Value flags bit 8), user channel name (StringValue FString), input /
//   output bus id tokens (VSTBusValue +0x40), pan ([ch+0x1650] VstCtrlPanner +0xab8 ValueProxy -> target normalized),
//   send on / level / output bus (ASendSlot members). NO host lookup call (the 15 route: node @72 slot 8 + slots 17/28).
// Validation per value: exact channel class (vt0 + vt64 + vt72, RTTI checked per request), exact member class (vt0 AND vt16
// -- a half-constructed member still carries a base vtable), alignment + committed private memory, owner [+0x28] = the
// channel / send and tag [+0x24] = the descriptor tag, the type's legal range, the channel's dying bit, and the SAME value
// in two walks (the per-cell walk log below) plus the unchanged project signature (R14-D finish()).
// DATA-DRIVEN: a column is served only when its kConfirm flag is true (unconfirmed columns -> "awaiting_live_confirmation");
// inspect_mixer_channel_state:audit=1 dumps the raw candidates of the S6 section 7 live check so the flags flip by data.
// Stays unavailable with a named reason: uncached destination / bus NAMES, switch and pan display TEXT (localized host
// strings), VCA / MIDI / other channel classes, plugin identity, insert slot values, lazily allocated keys.

namespace hv = host16::mixer_values;
namespace hf = host16::mixer_forward;   // R17-F1
#ifndef HOST16_MIXER_VALUES_TEST_STEP
#define HOST16_MIXER_VALUES_TEST_STEP(walk) ((void)(walk))
#endif
static hv::Confirm valuesConfirm() {
#ifdef HOST16_MIXER_VALUES_TEST_CONFIRM
    return HOST16_MIXER_VALUES_TEST_CONFIRM();   // offline harness: exercise both sides of every flag
#else
    return hv::kConfirm;
#endif
}
static const char kAwaiting[] = "awaiting_live_confirmation";

// ── the per-request profile check: vtables (RTTI), slot facts, code pins, constants, the log10 import ──
struct ValuesProfile { bool checked = false, ok = false; const char* failure = nullptr; const char* failedId = nullptr; double (*log10fn)(double) = nullptr; const char* mathWhy = nullptr; };
static ValuesProfile vprof;
static unsigned char vbody[2048];   // the longest pinned body (role lookup bodies) is 1106 bytes
static bool valuesProfileFail(const char* why, const char* id) { vprof.ok = false; vprof.failure = why; vprof.failedId = id; return false; }
static bool valuesProfileOk() {
    if (vprof.checked) return vprof.ok;
    rc::resetInPlace(vprof); vprof.checked = true;
    const char* why = nullptr;
    for (const auto& v : hv::kVtables)
        if (!rc::rttiIs(state.report.image, state.base + v.rva, v.rtti, v.offset, Reader{}, &why)) return valuesProfileFail("values_vtable_rtti_differs_from_file", v.rtti);
    for (const auto& s : hv::kSlotFacts)
        if (!slotIs(state.base + s.vt, s.slot, s.target)) return valuesProfileFail("values_slot_target_differs_from_file", s.what);
    for (const auto& c : hv::kChannelClasses) {
        if (!rc::rttiIs(state.report.image, state.base + c.vt0, c.rtti, 0, Reader{}, &why) || !rc::rttiIs(state.report.image, state.base + c.vt64, c.rtti, 64, Reader{}, &why) ||
            !rc::rttiIs(state.report.image, state.base + c.vt72, c.rtti, 72, Reader{}, &why) || !slotIs(state.base + c.vt0, 114, 0x2c30000) || !slotIs(state.base + c.vt64, 4, c.slot4))
            return valuesProfileFail("values_channel_class_differs_from_file", c.rtti);
    }
    for (const auto& p : hv::kPins) {
        unsigned char want[32] = {}, got[32] = {}; size_t n = 0;
        if (rc::imageClass(state.report.image, state.base + p.rva) != rc::AddressClass::ImageCode || p.length > sizeof(vbody) ||
            !::compat16::length(p.hex, sizeof(want), n) || !n || n > sizeof(got) || !rd(state.base + p.rva, got, n) || !::compat16::matches(p.hex, got, n))
            return valuesProfileFail("values_code_pin_differs", p.id);
        if (!rd(state.base + p.rva, vbody, p.length) || cg::fnv1a64(vbody, p.length) != p.fnv) return valuesProfileFail("values_code_body_digest_differs", p.id);
    }
    for (const auto& k : hv::kConsts) {
        double v = 0;
        if (rc::imageClass(state.report.image, state.base + k.rva) != rc::AddressClass::ImageReadOnly || !rdv(state.base + k.rva, v) || memcmp(&v, &k.value, sizeof(v)))
            return valuesProfileFail("values_fader_constant_differs", k.id);
    }
    // log10: the host's own import (thunk 0x3b9c442 -> IAT) must hold exactly ucrtbase's export; else no dB text
    const HMODULE u = GetModuleHandleW(L"ucrtbase.dll");
    const FARPROC want = u ? GetProcAddress(u, "log10") : nullptr;
    uintptr_t iat = 0;
    if (!want) vprof.mathWhy = "volume_display_math_import_unverified(ucrtbase_not_loaded)";
    else if (rc::imageClass(state.report.image, state.base + hv::kIatLog10) == rc::AddressClass::OutsideImage || !rdv(state.base + hv::kIatLog10, iat) ||
             iat != reinterpret_cast<uintptr_t>(want)) vprof.mathWhy = "volume_display_math_import_unverified";
    else vprof.log10fn = reinterpret_cast<double (*)(double)>(iat);
    vprof.ok = true;
    return true;
}

// ── the fader text: 0x39e62d0 (mode 0) = curve 0x39e60a0 + gainToDb 0x39e5ad0 + "%.2f" / "%.1f" / "-oo" ──
// Same operations in the same order as the host (double arithmetic; x*(x*k1); |x-unity| < eps; the gainToDb clamps at
// powf(10,30) / powf(10,-12.75) are unreachable after the "-oo" test because the gain lies in [1e-6, 2]).
static double faderGain(double n) {
    const auto& K = hv::kConsts;
    const double x = n * K[hv::cScale].value;
    if (K[hv::cSeg1End].value > x) return x * (x * K[hv::cSeg1K].value);
    if (fabs(x - K[hv::cUnity].value) < K[hv::cEps].value) return K[hv::cOne].value;
    if (K[hv::cUnity].value > x) return x * K[hv::cSeg2K].value - K[hv::cSeg2C].value;
    if (x == K[hv::cScale].value) return K[hv::cTopGain].value;
    return x * K[hv::cSeg3K].value - K[hv::cSeg3C].value;
}
static bool faderText(double n, int32_t precision, double (*log10fn)(double), char* out, size_t cap) {
    if (!out || cap < 16 || !log10fn) return false;
    const auto& K = hv::kConsts;
    const double gain = faderGain(n);
    if (K[hv::cMinusOoBelow].value > gain) { strcpy_s(out, cap, "-oo"); return true; }
    const double db = log10fn(gain) * K[hv::cTwenty].value;
    const bool one = precision == 1 || K[hv::cTwoDecimalsFrom].value > db;
    const int r = _snprintf_s(out, cap, _TRUNCATE, one ? "%.1f" : "%.2f", db);
    if (r <= 0) return false;
    for (const char* p = out; *p; ++p) if (!((*p >= '0' && *p <= '9') || *p == '-' || *p == '.')) return false;   // C locale text only
    return true;
}

// ── one value read ──
struct VRead {
    bool roleAbsent = false, unprofiled = false, rawKnown = false, textKnown = false, changed = false;
    const char* reason = nullptr;       // validation failure (named)
    const char* textReason = nullptr;   // volume: why there is no dB text
    double raw = 0; char text[24] = {}; uint64_t textHash = 0;   // Binds the name text or the owner / object identity of forwarded cells.
    const char* source = nullptr;
};
// Walk log: the fingerprints of the first (recording) walk, compared cell by cell in the second (emitting) walk.
// Every supported channel and slot can have its member cells plus pan.
constexpr unsigned kVLogMax = kMaxChildren * (hv::cmCount + 1 + kMaxSendSlots * (hv::smCount + 1));
static uint64_t vlog[kVLogMax];
static unsigned vlogLen = 0, vlogPos = 0, vCells = 0, vChanged = 0;
static bool vRecording = false, vlogOverflow = false;
// P313. Report observed changes in the controls used by the linked Solo frame
// and its narrower Mute context. This is not a claim about hidden controls.
static bool soloFrameCells313=false, muteContextCells313=false;
static uintptr_t vMixer = 0;
static void valuesBeginRequest() { vprof.checked = false; vlogLen = vlogPos = vCells = vChanged = 0; vRecording = false; vlogOverflow = false; vMixer = 0; }
static void valuesWalkStart(const MixRoot& r, bool emit) {
    vRecording = !emit; vlogPos = 0; vMixer = r.mixer;
    if (vRecording) { vlogLen = 0; vlogOverflow = false; }
    else { vCells = 0; vChanged = 0; soloFrameCells313=muteContextCells313=false; HOST16_MIXER_VALUES_TEST_STEP(1); }
}
static void vlogCell(VRead& v, int directPre313 = -2) {
    uint64_t h = 0xcbf29ce484222325ull;
    fnvAdd(h, v.roleAbsent); fnvAdd(h, v.unprofiled); fnvAdd(h, reinterpret_cast<uintptr_t>(v.reason)); fnvAdd(h, v.rawKnown);
    uint64_t bits = 0; memcpy(&bits, &v.raw, sizeof(bits)); fnvAdd(h, bits); fnvAdd(h, v.textKnown); fnvText(h, v.text); fnvAdd(h, v.textHash);
    // The R14 direct pre-fader observation is available even if a member
    // is absent or gated. Include its unreadable -1, post 0 or pre 1 in the
    // existing Pre/Post cell. -2 is a call that made no direct observation.
    if (directPre313 >= -1) fnvAdd(h,static_cast<uint64_t>(directPre313+1));
    if (vRecording) {
        if (vlogLen < kVLogMax) vlog[vlogLen++] = h; else vlogOverflow = true;
        return;
    }
    ++vCells;
    if (vlogOverflow || vlogPos >= kVLogMax || vlogPos >= vlogLen || vlog[vlogPos] != h) { v.changed = true; ++vChanged; }
    ++vlogPos;
}

static bool vtIs(uintptr_t object, uint32_t at, uint32_t rva) { uintptr_t v = 0; return rdv(object + at, v) && v == state.base + rva; }
// R17-F1: the classes whose role lookup FORWARDS recordEnable / monitor to the VstInstrumentMidiChannel at primary+0x1710
// (host16_mixer_forward_profile.hpp; the lookup bodies are digest-pinned as values.role_lookup.*). Their D2 absent bits for
// these two keys are "the channel's own members do not answer", NOT "the key does not exist": 15 answers them (R17-L14:
// I1 monitor 1). Served as unavailable with the forwarding reason, never as parameter_not_available_on_channel_role.
static bool forwardsRecordMonitor(const hv::ChannelClass* cc) {
    if (!cc) return false;
    for (uint32_t s : hf::kForwardSlot4) if (cc->slot4 == s) return true;
    return false;
}
static const hv::ChannelClass* valuesClassOf(uintptr_t ch) {
    uintptr_t vt0 = 0; if (!rdv(ch, vt0)) return nullptr;
    for (const auto& c : hv::kChannelClasses)
        if (vt0 == state.base + c.vt0) return vtIs(ch, 0x40, c.vt64) && vtIs(ch, 0x48, c.vt72) ? &c : nullptr;
    return nullptr;
}
// The member's identity: committed + aligned, exact vt0 / vt16, owner + tag (owner 0 = never looked up: only when allowed).
static const char* memberHead(uintptr_t m, const hv::Member& d, uintptr_t owner, bool unboundOk, uint32_t& flags) {
    if (!objectAddressOk(m)) return "member_not_aligned_committed_memory";
    if (!vtIs(m, 0, d.vt0) || (d.vt16 && !vtIs(m, 0x10, d.vt16))) return "member_class_differs(half_constructed_or_other_class)";
    uintptr_t o = 0; uint32_t tag = 0;
    if (!rdv(m + hv::off::kOwner, o) || !rdv(m + hv::off::kTag, tag) || !rdv(m + hv::off::kFlags, flags)) return "member_unreadable";
    if (!o) return unboundOk ? nullptr : "member_owner_unbound(lifetime_unproven)";
    if (o != owner) return "member_owner_differs";
    if (tag != d.tag) return "member_tag_differs";
    return nullptr;
}
static const char* floatTriple(uintptr_t m, float& v, float& mn, float& mx) {
    if (!rdv(m + hv::off::kFloatV, v) || !rdv(m + hv::off::kFloatMin, mn) || !rdv(m + hv::off::kFloatMax, mx)) return "float_value_unreadable";
    if (!_finite(v) || !_finite(mn) || !_finite(mx)) return "float_value_not_finite";
    if (!(mx > mn)) return "float_range_empty";
    if (v < mn || v > mx) return "float_value_out_of_range";
    return nullptr;
}
static MixName valuesName;
// FString at s (own buffer conversion as R14-D readName; never FString code).
static bool readFStringAt(uintptr_t s, MixName& n) {
    n.text[0] = 0; n.ok = n.wide = n.truncated = false;
    uintptr_t svt = 0, b = 0; uint32_t flags = 0;
    if (!rdv(s, svt) || svt != state.base + hm::kFStringVt || !rdv(s + hm::kStrBuffer, b) || !rdv(s + hm::kStrFlags, flags)) return false;
    n.wide = (flags & hm::kStrWide) != 0;
    unsigned len = flags & hm::kStrLength;
    if (!b || !len) { n.ok = true; return true; }
    if (len > kMaxNameBytes) { len = kMaxNameBytes; n.truncated = true; }
    if (!n.wide) {
        if (len >= sizeof(n.text) || !rd(b, n.text, len)) return false;
        n.text[len] = 0;
    } else {
        if (len >= sizeof(wideName) / sizeof(wideName[0]) || !rd(b, wideName, len * sizeof(wchar_t))) return false;
        wideName[len] = 0;
        if (WideCharToMultiByte(CP_UTF8, 0, wideName, -1, n.text, static_cast<int>(sizeof(n.text)), nullptr, nullptr) <= 0) return false;
    }
    n.ok = true; return true;
}

// A member value (channel or send) -> VRead. `displayConfirmed` only for volume members.
static void readMember(uintptr_t object, const hv::Member& d, bool unboundOk, bool displayConfirmed, VRead& v) {
    const uintptr_t m = object + d.offset;
    uint32_t flags = 0;
    if (const char* why = memberHead(m, d, object, unboundOk, flags)) { v.reason = why; return; }
    v.source = d.evidence;
    switch (d.kind) {
    case hv::Kind::Bool:
        v.raw = static_cast<double>((flags >> hv::off::kBoolBit) & 1u); v.rawKnown = true; return;
    case hv::Kind::Bus: {
        int32_t id = 0;
        if (!rdv(m + hv::off::kBusId, id)) { v.reason = "bus_id_unreadable"; return; }
        if (id < -1 || id > 0x00ffffff) { v.reason = "bus_id_out_of_range"; return; }
        v.raw = static_cast<double>(static_cast<float>(id)); v.rawKnown = true; return;   // 15: (float)id (0x2c22bf0 cvtdq2ps)
    }
    case hv::Kind::String:
        if (!readFStringAt(m + hv::off::kStringFString, valuesName) || valuesName.truncated) { v.reason = "name_string_unreadable"; return; }
        v.textKnown = true; v.textHash = 0xcbf29ce484222325ull; fnvText(v.textHash, valuesName.text);   // the text stays in valuesName
        return;
    case hv::Kind::Volume: {
        float x = 0, mn = 0, mx = 0; int32_t precision = 0;
        if (const char* why = floatTriple(m, x, mn, mx)) { v.reason = why; return; }
        if (mn != 0.0f || static_cast<double>(mx) != hv::kVolumeMax) { v.reason = "volume_range_differs(min0_max32767)"; return; }
        const float n = (x - mn) / (mx - mn);   // 0x3aac590: (v-min)/(max-min) in single precision
        v.raw = static_cast<double>(n); v.rawKnown = true;
        if (!rdv(m + hv::off::kFloatPrecision, precision)) { v.reason = "volume_precision_unreadable"; return; }
        if (!displayConfirmed) { v.textReason = "awaiting_live_confirmation(volume_display)"; return; }
        if (flags & hv::off::kRelativeFlag) { v.textReason = "volume_relative_display_mode_not_replicated"; return; }
        if (precision < 0 || precision > 15) { v.textReason = "volume_precision_out_of_range"; return; }
        double mode = 0;
        if (!vMixer || !rdv(vMixer + hv::off::kMixerFaderMode, mode)) { v.textReason = "fader_mode_unreadable"; return; }
        if (mode == hv::kConsts[hv::cMode1Value].value) { v.textReason = "fader_mode_1_curve_not_replicated"; return; }
        if (!vprof.log10fn) { v.textReason = vprof.mathWhy ? vprof.mathWhy : "volume_display_math_import_unverified"; return; }
        if (!faderText(v.raw, precision, vprof.log10fn, v.text, sizeof(v.text))) { v.textReason = "volume_text_not_formatted"; return; }
        v.textKnown = true; return;
    }
    }
}
// Pan: [ch+0x1650] VstCtrlPanner -> +0xab8 ValueProxy (unpublished -1 or published panX 0x1069, owner the panner) -> [+0x48] target (FloatValue layout).
static void readPan(uintptr_t ch, bool unboundOk, VRead& v) {
    uintptr_t p = 0, t = 0, o = 0; uint32_t tag = 0;
    if (!rdv(ch + hv::off::kChannelPanner, p)) { v.reason = "panner_pointer_unreadable"; return; }
    if (!p) { v.reason = "channel_has_no_panner"; return; }
    if (!heapObject(p) || !vtIs(p, 0, hv::kVtPanner0) || !vtIs(p, 0x40, hv::kVtPanner64)) { v.reason = "panner_class_not_VstCtrlPanner"; return; }
    const uintptr_t proxy = p + hv::off::kPannerPanX;
    if (!vtIs(proxy, 0, hv::kVtValueProxy0) || !vtIs(proxy, 0x10, hv::kVtValueProxy16)) { v.reason = "pan_proxy_class_differs"; return; }
    if (!rdv(proxy + hv::off::kOwner, o) || !rdv(proxy + hv::off::kTag, tag) || !rdv(proxy + hv::off::kProxyTarget, t)) { v.reason = "pan_proxy_unreadable"; return; }
    const bool bound = tag == hv::kBoundPanTag;
    if (tag != 0xffffffffu && !bound) { v.reason = "pan_proxy_tag_differs"; return; }
    if (bound && !o) { v.reason = "pan_proxy_owner_unbound(lifetime_unproven)"; return; }
    if (!o && !unboundOk) { v.reason = "pan_proxy_owner_unbound(lifetime_unproven)"; return; }
    if (o && o != p) { v.reason = "pan_proxy_owner_differs"; return; }
    if (!t) { v.reason = "pan_proxy_target_null"; return; }
    if (!heapObject(t)) { v.reason = "pan_target_not_heap_object"; return; }
    const bool param = vtIs(t, 0, hv::kVtVstParamValue0) && vtIs(t, 0x10, hv::kVtVstParamValue16);
    const bool flt = vtIs(t, 0, hv::kVtFloatValue0) && vtIs(t, 0x10, hv::kVtFloatValue16);
    if (!param && !flt) { v.reason = "pan_target_class_not_allowed"; return; }
    uint32_t targetTag = 0;
    if (!rdv(t + hv::off::kTag, targetTag) || targetTag != hv::kBoundPanTag) { v.reason = "pan_target_tag_differs"; return; }
    if (bound && !param) { v.reason = "published_pan_target_not_vst_param"; return; }
    uintptr_t targetOwner = 0;
    if (bound && (!rdv(t + hv::off::kOwner, targetOwner) || !targetOwner)) {
        v.reason = "published_pan_target_unbound"; return;
    }
    // Incorporate source identity, not only the number. A newly bound target at the same pan is a new sample.
    v.textHash = 0xcbf29ce484222325ull; fnvAdd(v.textHash, ch); fnvAdd(v.textHash, p);
    fnvAdd(v.textHash, tag); fnvAdd(v.textHash, t); fnvAdd(v.textHash, targetOwner);
    float x = 0, mn = 0, mx = 0;
    if (const char* why = floatTriple(t, x, mn, mx)) { v.reason = why; return; }
    if (bound && (mn != 0.0f || mx != 32767.0f)) { v.reason = "published_pan_range_differs"; return; }
    const float n = (x - mn) / (mx - mn);
    if (!(n >= 0.0f && n <= 1.0f)) { v.reason = "pan_normalized_out_of_range"; return; }
    v.raw = static_cast<double>(n); v.rawKnown = true;
    v.source = param ? "memory_ch+0x1650_VstCtrlPanner+0xab8_ValueProxy->VstParamValue_normalized" : "memory_ch+0x1650_VstCtrlPanner+0xab8_ValueProxy->FloatValue_normalized";
}
static bool dying(uintptr_t ch, bool& unreadable) { uint8_t b = 0; unreadable = !rdv(ch + hv::off::kChannelDying, b); return unreadable || (b & hv::off::kChannelDyingBit); }

// R28: VstInstrumentChannel uses its owned MIDI channel for record and input monitor.
// The primary audio switches can contain different bits. Do not fall back to them.
static void readInstrumentSwitch(uintptr_t ch, const hv::ChannelClass& cc, unsigned i, VRead& v) {
    v.reason = hf::kForwardReason;
    if (cc.slot4 != hf::kForwardSlot4[0] || strcmp(cc.rtti, ".?AVVstInstrumentChannel@Steinberg@@")) return;
    uintptr_t sub = 0;
    if (!rdv(ch + hf::kForwardSubObject, sub) || !sub || !heapObject(sub) ||
        !vtIs(sub, 0, hf::kVtMidiChannel0) || !vtIs(sub, 0x40, hf::kVtMidiChannel64) ||
        !vtIs(sub, 0x48, hf::kVtMidiChannel72)) return;
    const bool record = i == hv::cmRecord;
    hv::Member descriptor = hv::kChannelMembers[i];
    descriptor.offset = record ? hv::kMidiRecordOffset : hv::kMidiMonitorOffset;
    descriptor.evidence = record ? "memory_VstInstrumentMidiChannel.recordEnable" : "memory_VstInstrumentMidiChannel.monitor";
    if (descriptor.tag != (record ? hf::kTagRecord : hf::kTagMonitor)) return;
    VRead subValue{};
    readMember(sub, descriptor, false, false, subValue);
    if (!subValue.rawKnown || subValue.reason) return;
    // Bind the sample to the actual MIDI subchannel so replacement between two walks is visible.
    subValue.textHash = 0xcbf29ce484222325ull;
    fnvAdd(subValue.textHash, ch); fnvAdd(subValue.textHash, sub);
    v = subValue;
}

// ── emission ──
static void vcellUnavailable(const char* field, const char* key, const char* reason, const char* rawUnit) {
    bput("{\"field\":"); bjs(field); bput(",\"key\":"); bjs(key);
    bput(",\"available\":false,\"error\":\"unavailable_on_build\",\"reason\":"); bjs(reason);
    bput(",\"scope_resolved\":null,\"display\":null,\"display_whole\":false,\"raw\":null");
    if (rawUnit) { bput(",\"raw_unit\":"); bjs(rawUnit); }
    bput("}");
}
static void vcell(const char* field, const char* key, const VRead& v, bool confirmed, const char* rawUnit, const char* displayReason) {
    if (v.roleAbsent) { bput("{\"field\":"); bjs(field); bput(",\"key\":"); bjs(key); bput(",\"available\":false,\"error\":\"parameter_not_available_on_channel_role\"}"); return; }   // 15 shape
    const char* why = v.changed ? "value_changed_between_walks" :
                      v.unprofiled ? "channel_class_values_not_profiled(VCA_MIDI_or_other_class)" : !confirmed ? kAwaiting : v.reason ? v.reason :
                      !v.rawKnown ? "value_unavailable" : nullptr;
    if (why) { vcellUnavailable(field, key, why, rawUnit); return; }
    bput("{\"field\":"); bjs(field); bput(",\"key\":"); bjs(key);
    const bool textMissing = displayReason == nullptr && !v.textKnown;   // volume: the text is the value the client reads
    if (textMissing) { bput(",\"available\":false,\"error\":\"display_unavailable_on_build\",\"reason\":"); bjs(v.textReason ? v.textReason : "volume_text_unavailable"); }
    else bput(",\"available\":true");
    bput(",\"scope_resolved\":null,\"display\":");
    if (!displayReason && v.textKnown) bjs(v.text); else bput("null");
    bprintf(",\"display_whole\":%s,\"raw\":%.9g", textMissing ? "false" : "true", v.raw);
    if (rawUnit) { bput(",\"raw_unit\":"); bjs(rawUnit); }
    if (displayReason) { bput(",\"display_reason\":"); bjs(displayReason); }
    bput(",\"raw_source\":"); bjs(v.source ? v.source : "memory"); bput("}");
}
static const char kSwitchText[] = "switch_display_text_is_localized_host_text(not_replicated;raw_0_or_1_is_the_value)";
static const char kPanText[] = "pan_display_text_not_replicated(raw_is_normalized)";
static const char kBusText[] = "bus_names_unavailable_on_build(bus_registry_lookup_is_virtual)";
static bool memberConfirmed(const hv::Confirm& k, unsigned i) {
    switch (i) {
    case hv::cmVolume: return k.volume; case hv::cmMute: return k.mute; case hv::cmSolo: return k.solo; case hv::cmRead: return k.automationRead;
    case hv::cmWrite: return k.automationWrite; case hv::cmRecord: return k.recordEnable; case hv::cmMonitor: return k.monitor;
    case hv::cmSoloDefeat: return k.soloDefeat; case hv::cmName: return k.name; case hv::cmInputBus: return k.inputBus; case hv::cmOutputBus: return k.outputBus;
    default: return false;
    }
}
static VRead vch[hv::cmCount], vpan, vsend[hv::smCount];
// One channel: reads every value (both walks), emits `,"name":..,"controls":[..]` (+ `,"routing_controls":[..]`) when emitting.
static void valuesChannel(uintptr_t ch, bool emit, bool overview, bool vcaName) {
    const hv::Confirm k = valuesConfirm();
    const bool profile = valuesProfileOk();
    const hv::ChannelClass* cc = profile ? valuesClassOf(ch) : nullptr;
    bool unreadable = false;
    const bool gone = cc && dying(ch, unreadable);
    static_assert(_countof(hv::kChannelMembers) == hv::cmCount && _countof(hv::kSendMembers) == hv::smCount, "profile member tables");
    for (unsigned i = 0; i < hv::cmCount && i < _countof(hv::kChannelMembers); ++i) {
        VRead& v = vch[i]; rc::resetInPlace(v);
        const hv::Member& d = hv::kChannelMembers[i];
        if (!profile) v.reason = vprof.failure;
        else if (!cc && vcaName && i == hv::cmName && k.name)
            readMember(ch, d, k.unboundOwnerAccepted, false, v);
        else if (!cc) v.unprofiled = true;
        else if ((d.absentBit & cc->absent) && forwardsRecordMonitor(cc) && (i == hv::cmRecord || i == hv::cmMonitor)) {
            if (gone) v.reason = unreadable ? "channel_dying_flag_unreadable" : "channel_being_destroyed";
            else readInstrumentSwitch(ch, *cc, i, v);
        }
        else if (d.absentBit & cc->absent) v.roleAbsent = true;
        else if (gone) v.reason = unreadable ? "channel_dying_flag_unreadable" : "channel_being_destroyed";
        else readMember(ch, d, k.unboundOwnerAccepted, i == hv::cmVolume && k.volumeDisplay, v);
        vlogCell(v);
    }
    rc::resetInPlace(vpan);
    if (!profile) vpan.reason = vprof.failure;
    else if (!cc) vpan.unprofiled = true;
    else if (gone) vpan.reason = unreadable ? "channel_dying_flag_unreadable" : "channel_being_destroyed";
    else readPan(ch, k.unboundOwnerAccepted, vpan);
    vlogCell(vpan);
    if (!emit) return;
    const bool context313=vch[hv::cmSolo].changed || vch[hv::cmSoloDefeat].changed;
    if (context313) muteContextCells313=true;
    if (context313 || vch[hv::cmMute].changed || vch[hv::cmWrite].changed) soloFrameCells313=true;
    const VRead& nm = vch[hv::cmName];
    const bool nameOk = k.name && !nm.unprofiled && !nm.reason && !nm.changed && nm.textKnown;
    bput(",\"name\":"); if (nameOk) bjs(valuesName.text); else bput("null");
    if (!nameOk) { bput(",\"name_unavailable_reason\":"); bjs(nm.unprofiled ? "channel_class_values_not_profiled(VCA_MIDI_or_other_class)" : !k.name ? kAwaiting : nm.reason ? nm.reason : nm.changed ? "value_changed_between_walks" : "name_unavailable"); }
    bput(",\"controls\":[");
    static const unsigned order[9] = {hv::cmVolume, 99, hv::cmMute, hv::cmSolo, hv::cmRead, hv::cmWrite, hv::cmRecord, hv::cmMonitor, hv::cmSoloDefeat};
    static const char* const fields[9] = {"volume_db", "pan_normalized", "mute", "solo", "automation_read", "automation_write", "record_enable", "monitor", "solo_defeat"};
    static const char* const keys[9] = {"volume", "panner:panX", "mute", "solo", "readEnable", "writeEnable", "recordEnable", "monitor", "soloDefeat"};
    const unsigned count = overview ? 4u : 9u;
    for (unsigned f = 0; f < count && f < 9; ++f) {
        if (f) bput(",");
        const char* unit = "native_parameter_value_not_display_units";
        if (order[f] == 99) { vcell(fields[f], keys[f], vpan, k.pan, unit, kPanText); continue; }
        const unsigned i = order[f];
        if (i >= hv::cmCount) continue;
        vcell(fields[f], keys[f], vch[i], memberConfirmed(k, i), unit, i == hv::cmVolume ? nullptr : kSwitchText);
    }
    bput("]");
    if (overview) return;
    bput(",\"routing_controls\":[");
    vcell("input_bus_id", "inputBus", vch[hv::cmInputBus], k.inputBus, "native_bus_id_token", kBusText); bput(",");
    vcell("output_bus_id", "outputBus", vch[hv::cmOutputBus], k.outputBus, "native_bus_id_token", kBusText);
    bput("]");
}
// One send slot: read in both walks (before R14-D's `if (!emit) continue;`), emitted by valuesSendCell.
static void valuesSendRead(uintptr_t send, int directPre313 = -2) {
    const hv::Confirm k = valuesConfirm();
    const bool profile = valuesProfileOk();
    uint32_t flags = 0;
    const bool cls = profile && send && vtIs(send, 0, hv::kVtSendSlot0) && vtIs(send, 0x40, hv::kVtSendSlot64);
    const bool fl = cls && rdv(send + hv::off::kSendFlags, flags);
    for (unsigned i = 0; i < hv::smCount && i < _countof(hv::kSendMembers); ++i) {
        VRead& v = vsend[i]; rc::resetInPlace(v);
        if (!profile) v.reason = vprof.failure;
        else if (!cls) v.reason = "send_slot_class_not_ASendSlot";
        else if (!fl) v.reason = "send_flags_unreadable";
        else if (i == hv::smLevel && !(flags & hv::off::kSendHasVolume)) v.roleAbsent = true;    // the host lookup returns null
        else if (i == hv::smPrePost && !(flags & hv::off::kSendHasPrePost)) v.roleAbsent = true;
        else readMember(send, hv::kSendMembers[i], false, i == hv::smLevel && k.sendLevelDisplay, v);   // owners bound by the ctor
        vlogCell(v, i==hv::smPrePost ? directPre313 : -2);
    }
}
static void valuesSendCell(const char* field, const char* key, unsigned i) {
    const hv::Confirm k = valuesConfirm();
    if (i >= hv::smCount) return;
    const VRead& v = vsend[i];
    if (v.roleAbsent) { bput("{\"field\":"); bjs(field); bput(",\"key\":"); bjs(key); bput(",\"available\":false,\"error\":\"parameter_not_available\"}"); return; }   // 15 mixerSendCell shape
    const bool confirmed = i == hv::smOn ? k.sendOn : i == hv::smLevel ? k.sendLevel : i == hv::smOutputBus ? k.sendOutputBus : false;
    vcell(field, key, v, confirmed, nullptr, i == hv::smLevel ? nullptr : i == hv::smOutputBus ? kBusText : kSwitchText);
}
static const char* valuesSendIdentityReason(int k) {
    return k == 0 ? "destination_name_unavailable_on_build(bus_registry_lookup_is_virtual)" : "key_not_in_ASendSlot_descriptor_table_on_16";
}
static const char kSendPanReason[] = "send_pan_unavailable_on_build(send_panner_member_map_not_verified)";

// ── the reply tail: what stays unavailable on this build (dynamic: an unconfirmed column is named) ──
static void valuesUnavailableList(FILE* f, bool bindSends = false) {
    const hv::Confirm k = valuesConfirm();
    const struct { bool on; const char* name; } cols[] = {
        {k.volume, "volume"}, {k.volumeDisplay, "volume_display_text"}, {k.pan, "pan"}, {k.mute, "mute"}, {k.solo, "solo"}, {k.soloDefeat, "solo_defeat"},
        {k.automationRead, "read_enable"}, {k.automationWrite, "write_enable"}, {k.recordEnable, "record_enable"}, {k.monitor, "monitor"},
        {k.name, "channel_user_name"}, {k.inputBus, "input_bus_id"}, {k.outputBus, "output_bus_id"}, {k.sendOn, "send_on"}, {k.sendLevel, "send_level"},
        {k.sendLevelDisplay, "send_level_display_text"}, {k.sendOutputBus, bindSends ? "legacy_send_output_bus_cell" : "send_destination_id"}};
    bool comma = false;
    for (const auto& c : cols) if (!c.on) { if (comma) fputc(',', f); comma = true; fprintf(f, "\"%s(awaiting_live_confirmation)\"", c.name); }
    const char* const always[] = {bindSends ? nullptr : "send_pan", bindSends ? "uncached_send_and_bus_destination_names" : "send_and_bus_destination_names", "switch_and_pan_display_text", "vca_midi_and_other_channel_class_values",
                                         "plugin_identity", "insert_slot_values", "lazily_allocated_keys(disableAutomation,channel_arrangement)"};
    for (const char* a : always) { if (!a) continue; if (comma) fputc(',', f); comma = true; fprintf(f, "\"%s\"", a); }
}
static const char* valuesUnavailableReason() {
    const hv::Confirm k = valuesConfirm();
    const bool anyConfirmed = k.volume || k.volumeDisplay || k.pan || k.mute || k.solo || k.soloDefeat || k.automationRead ||
        k.automationWrite || k.recordEnable || k.monitor || k.name || k.inputBus || k.outputBus || k.sendOn ||
        k.sendLevel || k.sendLevelDisplay || k.sendOutputBus;
    return anyConfirmed ? "named_per_entry" : kAwaiting;
}
static void valuesReplyMembers(FILE* f) {
    fprintf(f, ",\"values_source\":\"memory_members_16(no_host_lookup)\",\"values_profile_ok\":%s,\"values_profile_failure\":", jb(vprof.checked && vprof.ok));
    js(f, vprof.failure); fputs(",\"values_profile_failed_id\":", f); js(f, vprof.failedId);
    fprintf(f, ",\"values_cells_compared\":%u,\"values_changed_between_walks\":%u,\"values_two_walks_identical\":%s,\"values_walk_log_overflow\":%s",
            vCells, vChanged, jb(!vChanged && !vlogOverflow && vlogPos == vlogLen), jb(vlogOverflow));
}

// ── AUDIT (memory only): the raw candidates of the S6 section 7 live check, so ONE observation can flip the flags ──
static void abool(bool b) { bput(b ? "true" : "false"); }
static void avt(uintptr_t vt) {
    if (const uintptr_t rva = rvaOf(vt)) bprintf("\"0x%llx\"", static_cast<unsigned long long>(rva)); else bput("null");
}
static void artti(uintptr_t vt) {
    const auto v = rc::rttiOfVtable(state.report.image, vt, Reader{});
    if (v.ok) bjs(v.name); else bput("null");
}
static void af(float x) { if (_finite(x)) bprintf("%.9g", static_cast<double>(x)); else bput("null"); }
static void aowner(uintptr_t o, uintptr_t want) { bput(!o ? "\"zero\"" : o == want ? "\"expected_owner\"" : "\"other\""); }
// One Binding::Value-like object at m: classes, owner/tag/flags, and the float or int triple.
static void auditValue(const char* key, uintptr_t object, uint32_t offset, uintptr_t owner, int triple /*0 none, 1 float, 2 int*/) {
    const uintptr_t m = object + offset;
    uintptr_t vt0 = 0, vt16 = 0, o = 0; uint32_t tag = 0, flags = 0;
    const bool r0 = rdv(m, vt0), r16 = rdv(m + 0x10, vt16), ro = rdv(m + hv::off::kOwner, o), rt = rdv(m + hv::off::kTag, tag), rf = rdv(m + hv::off::kFlags, flags);
    bput("{\"key\":"); bjs(key); bprintf(",\"offset\":\"0x%x\",\"aligned_committed\":", offset); abool(objectAddressOk(m));
    bput(",\"vt0_rva\":"); if (r0) avt(vt0); else bput("null"); bput(",\"class\":"); if (r0) artti(vt0); else bput("null");
    bput(",\"vt16_rva\":"); if (r16) avt(vt16); else bput("null");
    bput(",\"owner\":"); if (ro) aowner(o, owner); else bput("null");
    if (rt) bprintf(",\"tag\":\"0x%x\"", tag); else bput(",\"tag\":null");
    if (rf) bprintf(",\"flags\":\"0x%x\",\"bit8\":%u", flags, (flags >> 8) & 1u); else bput(",\"flags\":null,\"bit8\":null");
    if (triple == 1) {
        float v = 0, mn = 0, mx = 0; int32_t p = 0;
        if (rdv(m + hv::off::kFloatV, v) && rdv(m + hv::off::kFloatMin, mn) && rdv(m + hv::off::kFloatMax, mx)) {
            bput(",\"f32\":["); af(v); bput(","); af(mn); bput(","); af(mx); bput("],\"normalized\":");
            if (_finite(v) && _finite(mn) && _finite(mx) && mx > mn) af((v - mn) / (mx - mn)); else bput("null");
        } else bput(",\"f32\":null,\"normalized\":null");
        if (rdv(m + hv::off::kFloatPrecision, p)) bprintf(",\"precision\":%d", p); else bput(",\"precision\":null");
    } else if (triple == 2) {
        int32_t v = 0, mn = 0, mx = 0;
        if (rdv(m + 0x40, v) && rdv(m + 0x44, mn) && rdv(m + 0x48, mx)) bprintf(",\"i32\":[%d,%d,%d]", v, mn, mx); else bput(",\"i32\":null");
    }
    bput("}");
}
// R19-I: the replica's dB text of one fader, to compare with what Cubase shows (settles volume_display / send_level_display)
static void auditDisplay(uintptr_t object, const hv::Member& d) {
    static VRead v; rc::resetInPlace(v);
    readMember(object, d, true, true, v);
    bput(",\"volume_display\":{\"replica_text\":"); if (v.textKnown) bjs(v.text); else bput("null");
    bput(",\"why\":"); if (v.textKnown) bput("null"); else bjs(v.reason ? v.reason : v.textReason ? v.textReason : "text_unavailable");
    const auto k = valuesConfirm();
    const bool published = &d == &hv::kChannelMembers[hv::cmVolume] ? k.volumeDisplay :
                           &d == &hv::kSendMembers[hv::smLevel] && k.sendLevelDisplay;
    bput(",\"evidence\":");
    bjs(published && v.textKnown ? "derived_fader_curve_audit" : "audit_unconfirmed_on_live_host");
    bput("}");
}
// A ValueProxy at object+offset: its classes, owner, tag, flags and its target's class, flags and triple.
constexpr unsigned kProxyChainMax = 4;   // R17-F1: proxy -> proxy hops followed by the audit (R17-L14 saw 1)
static void auditProxy(const char* key, uintptr_t object, uint32_t offset) {
    const uintptr_t m = object + offset;
    uintptr_t vt0 = 0, o = 0, t = 0; uint32_t tag = 0, flags = 0;
    bput("{\"key\":"); bjs(key); bprintf(",\"offset\":\"0x%x\",\"vt0_rva\":", offset);
    if (rdv(m, vt0)) { avt(vt0); bput(",\"class\":"); artti(vt0); } else bput("null,\"class\":null");
    bput(",\"owner\":"); if (rdv(m + hv::off::kOwner, o)) aowner(o, object); else bput("null");
    if (rdv(m + hv::off::kTag, tag)) bprintf(",\"tag\":\"0x%x\"", tag); else bput(",\"tag\":null");
    if (rdv(m + hv::off::kFlags, flags)) bprintf(",\"flags\":\"0x%x\",\"bit8\":%u", flags, (flags >> 8) & 1u); else bput(",\"flags\":null,\"bit8\":null");
    bput(",\"target\":");
    if (!rdv(m + hv::off::kProxyTarget, t) || !t) { bput("null}"); return; }
    if (!heapObject(t)) { bput("\"not_heap_object\"}"); return; }
    auditValue("target", t, 0, 0, 1);
    // R17-F1: an insert slot's bypass proxy targets ANOTHER ValueProxy (R17-L14 dump: AX slots 0..2, vt 0x4827a58, tags
    // 0x1092 / 0x1078 / 0x107b = plugin parameter keys); its own bit8 is not the state. Follow [+0x48] through proxies
    // (bounded, no cycle) to the first non-proxy Value and dump it: class (VstParamValue: normalized; Binding::Value: bit8).
    uintptr_t cur = t; unsigned hops = 0; const char* why = nullptr;
    while (vtIs(cur, 0, hv::kVtValueProxy0)) {
        uintptr_t nx = 0;
        if (hops >= kProxyChainMax) { why = "proxy_chain_longer_than_bound"; break; }
        if (!rdv(cur + hv::off::kProxyTarget, nx)) { why = "proxy_target_unreadable"; break; }
        if (!nx) { why = "proxy_target_null"; break; }
        if (nx == cur || nx == m) { why = "proxy_chain_cycle"; break; }
        if (!heapObject(nx)) { why = "proxy_target_not_heap_object"; break; }
        cur = nx; ++hops;
    }
    bprintf(",\"final_target_hops\":%u,\"final_target\":", hops);
    if (!why && hops) auditValue("final_target", cur, 0, 0, 1); else bput("null");
    bput(",\"final_target_why\":"); if (why) bjs(why); else if (!hops) bjs("target_is_not_a_proxy(first_target_is_final)"); else bput("null");
    bput("}");
}
static uintptr_t childNamed(uintptr_t node, const char* name, unsigned& matches) {
    matches = 0; uintptr_t found = 0;
    const MixKids k = kids(node);
    if (!k.ok) return 0;
    for (unsigned i = 0; i < k.count; ++i) {
        const uintptr_t x = childAt(k, i);
        if (!x || classOf(x) < 0 || !nameIs(x, name)) continue;
        if (!found) found = x;
        ++matches;
    }
    return found;
}
// R17-F1: the forwarded record / monitor of an instrument / sampler / drum channel. [ch + 0x1710] must be a
// VstInstrumentMidiChannel (vt0 + vt64 + vt72); its Binding::Value-like members are found by owner = the sub-object and the
// descriptor tags 0xfa2 / 0xfa1 (8-aligned scan of the constructed range, both walks identical or the audit says so).
// Audit only: the served cells stay unavailable (forward reason) until a live window proves the member offsets.
constexpr unsigned kForwardHitsMax = 4;
static void auditForward(uintptr_t ch) {
    uintptr_t sub = 0;
    bprintf(",\"forward\":{\"sub_object_offset\":\"0x%x\",\"class_ok\":", hf::kForwardSubObject);
    const bool ok = rdv(ch + hf::kForwardSubObject, sub) && sub && heapObject(sub) && vtIs(sub, 0, hf::kVtMidiChannel0) &&
                    vtIs(sub, 0x40, hf::kVtMidiChannel64) && vtIs(sub, 0x48, hf::kVtMidiChannel72);
    abool(ok);
    bput(",\"members\":[");
    unsigned hits = 0;
    for (uint32_t off = 0x58; ok && off + 0x30 <= hf::kScanEnd && hits < kForwardHitsMax; off += 8) {
        uintptr_t o = 0; uint32_t tag = 0;
        if (!rdv(sub + off + hv::off::kOwner, o) || o != sub || !rdv(sub + off + hv::off::kTag, tag)) continue;
        if (tag != hf::kTagRecord && tag != hf::kTagMonitor) continue;
        if (hits++) bput(",");
        auditValue(tag == hf::kTagRecord ? "recordEnable" : "monitor", sub, off, sub, 0);
    }
    bput("]}");
}
static MixName auditKind, auditSlot;
#include "host16_instrument_slot.inc"
// R22. Audit tokens within this live project, no SDK or edit qualification.
static void auditChannelIdentity(uintptr_t ch, unsigned serial) {
    if (ch && serial && epoch)
        bprintf(",\"channel_identity_token\":\"%llx\",\"track_id\":\"%llx-%u\"",
                static_cast<unsigned long long>(ch),epoch,serial);
}
static void auditInsertIdentity(uintptr_t slot) {
    // A hint for selecting one existing F3 read only. No attachment or controller claim here.
    namespace fi = host16::mixer_write_profile::facts;
    if (!slot || slot > UINTPTR_MAX - fi::kSlotEffect) return;
    bprintf(",\"slot_identity_token\":\"%llx\"",static_cast<unsigned long long>(slot));
    uintptr_t effect=0, vt=0;
    if (rdv(slot+fi::kSlotEffect,effect) && effect && heapObject(effect) &&
            rdv(effect,vt) && vt==state.base+fi::kInternalEffectVt0)
        bprintf(",\"observed_effect_token\":\"%llx\"",static_cast<unsigned long long>(effect));
}
static void auditPannerIdentity(uintptr_t p, uintptr_t pvt) {
    // Same class checks as the pan reader. No getter or value conversion.
    if (p && pvt == state.base + hv::kVtPanner0 && p <= UINTPTR_MAX - 0x40 &&
            vtIs(p,0x40,hv::kVtPanner64))
        bprintf(",\"device_identity_token\":\"%llx\"",static_cast<unsigned long long>(p));
}
static void auditDump(const MixRoot& r) {
    vMixer = r.mixer;   // R19-I: auditDisplay reads the fader mode
    bput("{\"globals\":{\"fader_mode_f64\":");
    double mode = 0;
    if (rdv(r.mixer + hv::off::kMixerFaderMode, mode) && _finite(mode)) bprintf("%.17g", mode); else bput("null");
    bput(",\"fader_mode_1\":"); abool(mode == hv::kConsts[hv::cMode1Value].value);
    uintptr_t inj = 0, del = 0;
    bput(",\"injector_global\":");
    if (rdv(state.base + hv::kInjectorGlobal, inj) && inj) {
        uintptr_t ivt = 0; bput("{\"vt16_rva\":"); if (rdv(inj, ivt)) { avt(ivt); bput(",\"class\":"); artti(ivt); } else bput("null,\"class\":null");
        bput(",\"delegate_nonzero\":"); if (rdv(inj + 8, del)) abool(del != 0); else bput("null"); bput("}");
    } else bput("null");
    bput(",\"log10_import_verified\":"); abool(vprof.log10fn != nullptr);
    bput("},\"channels\":[");
    unsigned emitted = 0;
    for (unsigned i = 0; i < r.ch.count; ++i) {
        const uintptr_t ch = childAt(r.ch, i);
        const int cls = ch ? classOf(ch) : -1;
        if (cls < 0) continue;
        if (emitted++) bput(",");
        uintptr_t vt0 = 0; rdv(ch, vt0);
        const unsigned auditSerial = serialFor(ch);
        bprintf("{\"index\":%u,\"serial\":%u", i, auditSerial);
        auditChannelIdentity(ch,auditSerial);
        bput(",\"kind\":"); if (readName(ch, auditKind)) bjs(auditKind.text); else bput("null");
        bput(",\"class\":"); artti(vt0);
        const hv::ChannelClass* cc = valuesClassOf(ch);
        bput(",\"values_class_profiled\":"); abool(cc != nullptr);
        if (cc) bprintf(",\"absent_mask\":%u", cc->absent);
        uint32_t dy = 0; if (rdv(ch + hv::off::kChannelDying, dy)) bprintf(",\"dying_dword\":\"0x%x\"", dy); else bput(",\"dying_dword\":null");
        bput(",\"members\":[");
        for (unsigned m = 0; m < hv::cmCount && m < _countof(hv::kChannelMembers); ++m) {
            const hv::Member& d = hv::kChannelMembers[m];
            if (m) bput(",");
            auditValue(d.key, ch, d.offset, ch, d.kind == hv::Kind::Volume ? 1 : d.kind == hv::Kind::Bus ? 2 : 0);
        }
        bput("]"); auditDisplay(ch, hv::kChannelMembers[hv::cmVolume]);   // R19-I
        inst::audit(ch,vt0);
        if (forwardsRecordMonitor(cc)) auditForward(ch);   // R17-F1
        bput(",\"name\":");
        if (readFStringAt(ch + hv::off::kChannelNameFString, valuesName)) { bput("{\"text\":"); bjs(valuesName.text); bput(",\"wide\":"); abool(valuesName.wide); bput(",\"truncated\":"); abool(valuesName.truncated); bput("}"); }
        else bput("null");
        uintptr_t p = 0;
        bput(",\"panner\":");
        if (rdv(ch + hv::off::kChannelPanner, p) && p && heapObject(p)) {
            uintptr_t pvt = 0; rdv(p, pvt);
            bput("{\"vt0_rva\":"); avt(pvt); bput(",\"class\":"); artti(pvt); auditPannerIdentity(p,pvt); bput(",\"panX\":"); auditProxy("panX", p, hv::off::kPannerPanX); bput("}");
        } else bput("null");
        unsigned sm = 0;
        const uintptr_t folder = sendsFolder(ch, sm);
        bprintf(",\"sends_folders\":%u,\"sends\":[", sm);
        if (sm == 1) {
            const MixKids sk = kids(folder);
            for (unsigned s = 0; sk.ok && s < sk.count && s < kMaxSendSlots; ++s) {
                const uintptr_t n = childAt(sk, s);
                if (s) bput(",");
                bprintf("{\"slot\":%u,\"kind\":", s);
                if (n && classOf(n) >= 0 && readName(n, auditSlot)) bjs(auditSlot.text); else bput("null");
                uintptr_t svt = 0; uint32_t fl = 0;
                bput(",\"class\":"); if (n && rdv(n, svt)) artti(svt); else bput("null");
                if (n && rdv(n + hv::off::kSendFlags, fl)) bprintf(",\"flags_258\":\"0x%x\"", fl); else bput(",\"flags_258\":null");
                uintptr_t sp = 0, spvt = 0;
                bput(",\"panner_class\":"); if (n && rdv(n + hv::off::kSendPanner, sp) && sp && heapObject(sp) && rdv(sp, spvt)) artti(spvt); else bput("null");
                bput(",\"members\":[");
                for (unsigned m = 0; n && m < hv::smCount && m < _countof(hv::kSendMembers); ++m) {
                    const hv::Member& d = hv::kSendMembers[m];
                    if (m) bput(",");
                    auditValue(d.key, n, d.offset, n, d.kind == hv::Kind::Volume ? 1 : d.kind == hv::Kind::Bus ? 2 : 0);
                }
                bput("]"); if (n) auditDisplay(n, hv::kSendMembers[hv::smLevel]);   // R19-I
                bput("}");
            }
        }
        unsigned im = 0;
        const uintptr_t inserts = childNamed(ch, "Inserts", im);
        bprintf("],\"inserts_folders\":%u,\"inserts\":[", im);
        if (im == 1) {
            const MixKids ik = kids(inserts);
            for (unsigned s = 0; ik.ok && s < ik.count && s < kMaxSendSlots; ++s) {
                const uintptr_t n = childAt(ik, s);
                uintptr_t svt = 0;
                if (s) bput(",");
                bprintf("{\"slot\":%u,\"class\":", s); if (n && rdv(n, svt)) artti(svt); else bput("null");
                const bool plugin = n && svt == state.base + hv::kVtPluginSlot0;
                if (plugin) auditInsertIdentity(n);
                bput(",\"on\":"); if (plugin) auditProxy("on", n, hv::off::kPluginSlotOn); else bput("null");
                bput(",\"bypass\":"); if (plugin) auditProxy("bypass", n, hv::off::kPluginSlotBypass); else bput("null");
                bput("}");
            }
        }
        bput("]}");
    }
    bput("]}");
}
// Forward declarations (defined after walkChannels in host16_mixer_read.inc).
static bool begin(FILE* f, Registry& g, RegistrySignature& sig);
static bool finish(FILE* f, bool guarded, const char* error, const RegistrySignature& before, const char* busyName);
static void opMixerValuesAudit(FILE* f) {
    static Registry g; RegistrySignature sig;
    if (!begin(f, g, sig)) return;
    const char* error = nullptr; static MixRoot r; size_t first = 0; bool same = false;
    auto body = [&] {
        NativeRegionCacheScope regions;
        resetRequest(); bReset(); valuesBeginRequest();
        if (!pinsOk()) { error = pinFailure; setMismatch(pinFailure); return; }
        valuesProfileOk();   // reported, never required: the audit dumps whatever is there
        findRoot(r); if (r.error) { error = r.error; return; }
        auditDump(r); first = bufLen;
        if (budgetHit) { error = kBudgetWhy; return; }   // R17-I: the R16-N12 (N7) 40 ms walk budget also bounds the audit walks
        HOST16_MIXER_VALUES_TEST_STEP(2);
        walkStart();   // R17-I: the second dump has its own budget (as the second channel-state walk)
        findRoot(r); if (r.error) { error = r.error; return; }
        auditDump(r);
        if (budgetHit) { error = kBudgetWhy; return; }   // R17-I
        same = !bufOverflow && bufLen == 2 * first && !memcmp(bufData, bufData + first, first);
        bufLen = first;
    };
    const bool guarded = H16_GUARD(body, "host16_read_chain_mixer_values_audit");
    if (!finish(f, guarded, error, sig, "project_list_changed_during_mixer_values_audit")) return;
    const hv::Confirm k = valuesConfirm();
    fprintf(f, "\"ok\":true,\"read_only\":true,\"audit\":\"mixer_values_raw_candidates(R16-S6_section_7)\",\"build_id\":\"%s\",\"active_root\":\"%llx\",\"memory_only\":true,"
               "\"host_calls_this_request\":0,\"writes_performed\":0,\"audit_two_walks_identical\":%s,\"values_profile_ok\":%s,\"values_profile_failure\":",
            HOST16_MIXER_BUILD_ID, static_cast<unsigned long long>(g.activeRoot), jb(same), jb(vprof.ok));
    js(f, vprof.failure); fputs(",\"values_profile_failed_id\":", f); js(f, vprof.failedId);
    fprintf(f, ",\"confirm\":{\"volume\":%s,\"volume_display\":%s,\"pan\":%s,\"mute\":%s,\"solo\":%s,\"solo_defeat\":%s,\"automation_read\":%s,\"automation_write\":%s,"
               "\"record_enable\":%s,\"monitor\":%s,\"name\":%s,\"input_bus\":%s,\"output_bus\":%s,\"send_on\":%s,\"send_level\":%s,\"send_level_display\":%s,"
               "\"send_output_bus\":%s,\"unbound_owner_accepted\":%s,\"source\":\"host16_mixer_values_profile.hpp kConfirm (static)\"}",
            jb(k.volume), jb(k.volumeDisplay), jb(k.pan), jb(k.mute), jb(k.solo), jb(k.soloDefeat), jb(k.automationRead), jb(k.automationWrite), jb(k.recordEnable),
            jb(k.monitor), jb(k.name), jb(k.inputBus), jb(k.outputBus), jb(k.sendOn), jb(k.sendLevel), jb(k.sendLevelDisplay), jb(k.sendOutputBus), jb(k.unboundOwnerAccepted));
    fputs(",\"dump\":", f);
    fwrite(bufData, 1, bufLen, f);
    fputc('}', f);
}
