#pragma once
// R14-D (2026-12-21): the MIXER group (S4) of the 16 read chain -- mixer channels, sends, insert/scope tree and the
// track -> channel join, read from MEMORY at level 0; plus one gated host call (node child count) as an opt-in
// cross-check at probe level >= 2. Built and offline-tested only; NOT host-verified. Included by host16_read_chain.inc
// inside namespace host16_read_chain after host16_midi_read.inc (it uses the chain's guarded reads, address classes,
// RTTI reader, registry, gate log, busy rules and the call seam).
//
// Operations (the 15 ids and reply shapes; 15 code: mixer-channel-state.inc inspectMixerChannelState, mixer_scope_tree.inc
// inspectMixerScopes, audio-track-mixer-identity.inc inspect):
//   inspect_mixer_channel_state | inspect_mixer_controls_state | inspect_overview_mixer_state      (no arguments)
//   inspect_mixer_scopes[:names=..][:skip=..][:depth=N][:serial=S][:channel=1][:cursor=<next_cursor>]   |   inspect_mixer_scopes:cross_check
//       R16-N12: `cursor` pages the scope census (reply `next_cursor`); every non-canonical child is an `opaque_nodes`
//       row (live RTTI class, parent path); `census_complete` / `census_incomplete_reasons` say whether the reply is a
//       complete census (opaque nodes, more pages, budget caps or a filter make it false). Live R15-L12: the 2 unknown
//       nodes were direct children of the two Synth channels (11 children, 10 scopes); static candidates are the
//       PDeviceNode classes whose child / name slots are not canonical (results/r14-mixer/tools/node_classes16.json:
//       VstInstrumentMidiChannel, PMidiChannel, ...): not proven, so they stay opaque-but-named (no class row added).
//   inspect_project_track_mixer_identity:expected_pid=<pid>:expected_root=<hex>:track_ref=<hex>
//
// Why memory and not the 15 calls: the 15 route is broker Lookup (UPluginContext@104 slot 3, Low on 16: never called)
// -> "VST Mixer" (Find, slot 6) -> node @72 slots 3/10/11 -> parameter slot 8 -> parameter slots 17/28. On 16:
//   * the mixer root is the .data global [image + 0x5943ad0] (written only by the VSTMixerDevice ctor 0x2c6eb30 and dtor
//     0x2c700a0), checked by exact vtable + RTTI + its name FString "VST Mixer";
//   * node children = CmArray [primary + 0x38] (count +0x1c, items +0x20), node name = FString primary + 0xb8: exactly
//     what @72 slots 10 / 11 / 3 return (their bodies and the per-class vtable slots are pinned at run time);
//   * send pre/post = ASendSlot +0x388 Value, flags +0x20 bit 8 (getter 0x3a916e0; the 15 binding p0_mixer_send_position);
//   * track -> channel: MTrackEvent +0x50 MAudioTrack, +0xc8 the channel interface (slot 28 getter 0x1c80010, = 15
//     0x31e5260), complete object by its RTTI locator offset, matched against the Channels children;
//   * every parameter VALUE (volume, pan, mute, solo, read/write, record, monitor, send level/on/pan, routing, user
//     channel name) is unavailable: the parameter lookup and formatter are not read-only on 16 (host16_mixer_ops.hpp).
// Rules (as host16_midi_read.inc): zero writes to host memory; every read through H16_READ inside H16_GUARD with a
// NativeRegionCacheScope; every object validated (heap address, exact vtables @0 and @72 of a canonical class, RTTI of
// the @0 and @72 vtables once per vtable per request, canonical node slots); bounded counts; the walk runs twice and
// must produce the same signature, and the project-list signature must be unchanged around it.
// host16/host16_mixer_profile.hpp is included at file scope by host16_read_chain.inc (with host16_mixer_ops.hpp).

#if defined(BRIDGE_IDENTITY_BUILD_ID)
#define HOST16_MIXER_BUILD_ID BRIDGE_IDENTITY_BUILD_ID
#elif defined(MIXER_SCENE_BUILD_ID)
#define HOST16_MIXER_BUILD_ID MIXER_SCENE_BUILD_ID
#else
#define HOST16_MIXER_BUILD_ID "unstamped"
#endif

namespace mx {
namespace hm = host16::mixer;
constexpr unsigned kMaxChildren = 1024;      // children of one node read per request (CmArray count above: refused)
constexpr unsigned kMaxSendSlots = 64;       // send slots of one channel (sanity bound; the reported count is the live one)
constexpr unsigned kMaxNameBytes = 255;      // node name characters read
constexpr unsigned kMaxCalls = 1024;         // R14-D host-call budget of one cross-check request
constexpr unsigned kMaxTracks = cg::kMaxChildren;
static const char kParamReason[] = "parameter_lookup_not_read_only_on_16";

// ── reply buffer: a reply is built inside the guarded window and written only when the window completed ──
// Bound sends previously fit at most one slot per 512 bytes (SendPass284).
// Pan adds at most 36 bytes per slot including the unbound-proxy reason.
constexpr size_t kBaseReply288 = 1u << 20;
static size_t bufLimit288 = kBaseReply288;
static char bufInline310[kBaseReply288 + (kBaseReply288 / 512u) * 40u];
static char* bufData = bufInline310;
static bool allowGrowth310 = false;
static size_t bufLen = 0; static bool bufOverflow = false;
static void bReset(bool bindSends = false) {
    bufLen = 0; bufOverflow = false;
    if (bufData == bufInline310) bufLimit288 = bindSends ? sizeof(bufInline310) : kBaseReply288;
}
// Only the Mixer channel census and its audit can grow. Keep all bytes private
// through the second walk, the project checks and output. Release scratch on
// every return, including refused and guarded-fault paths, outside H16_GUARD.
struct MixerPayload310 {
    MixerPayload310() { allowGrowth310 = true; }
    ~MixerPayload310() {
        allowGrowth310 = false;
        if (bufData != bufInline310) { free(bufData); bufData = bufInline310; }
        bReset();
    }
};
static bool bRoom310(size_t n) {
    if (bufOverflow) return false;
    if (n < bufLimit288 - bufLen) return true;  // also leave space for printf NUL
    if (!allowGrowth310 || n >= SIZE_MAX - bufLen) { bufOverflow = true; return false; }
    const size_t need = bufLen + n + 1;
    size_t cap = bufLimit288;
    while (cap < need) cap = cap > SIZE_MAX / 2 ? need : cap * 2;
    const bool first = bufData == bufInline310;
    void* next = realloc(first ? nullptr : bufData, cap);
    if (!next && cap != need) {
        cap = need;
        next = realloc(first ? nullptr : bufData, cap);
    }
    if (!next) { bufOverflow = true; return false; }
    if (first) memcpy(next, bufInline310, bufLen);
    bufData = static_cast<char*>(next);
    bufLimit288 = cap;
    return true;
}
static void bput(const char* s) {
    const size_t l = strlen(s);
    if (!bRoom310(l)) return;
    memcpy(bufData + bufLen, s, l); bufLen += l;
}
static void bprintf(const char* fmt, ...) {
    if (bufOverflow) return;
    va_list a; va_start(a, fmt);
    int r = _vsnprintf_s(bufData + bufLen, bufLimit288 - bufLen, _TRUNCATE, fmt, a);
    va_end(a);
    if (r < 0 && allowGrowth310) {
        // The partial formatted bytes were never committed. Recreate the
        // va_list for each pass. Rewind neither the walk nor a host call.
        va_start(a, fmt);
        const int n = _vscprintf(fmt, a);
        va_end(a);
        if (n < 0 || !bRoom310(static_cast<size_t>(n))) { bufOverflow = true; return; }
        va_start(a, fmt);
        r = _vsnprintf_s(bufData + bufLen, bufLimit288 - bufLen, _TRUNCATE, fmt, a);
        va_end(a);
        if (r != n) { bufOverflow = true; return; }
    }
    if (r < 0) { bufOverflow = true; return; }
    bufLen += static_cast<size_t>(r);
}
static void bjs(const char* s) {
    if (!s) { bput("null"); return; }
    char one[8]; bput("\"");
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
        if (*p == '"' || *p == '\\') { one[0] = '\\'; one[1] = static_cast<char>(*p); one[2] = 0; bput(one); }
        else if (*p < 0x20) { snprintf(one, sizeof(one), "\\u%04x", *p); bput(one); }
        else { one[0] = static_cast<char>(*p); one[1] = 0; bput(one); }
    }
    bput("\"");
}
// 15 emitScopeName: ASCII-safe, '?' for anything else, at most 48 characters.
static void bscope(const char* s) {
    char one[4]; bput("\"");
    for (int i = 0; s && s[i] && i < 48; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '"' || c == '\\') { one[0] = '\\'; one[1] = static_cast<char>(c); one[2] = 0; }
        else { one[0] = (c < 32 || c > 126) ? '?' : static_cast<char>(c); one[1] = 0; }
        bput(one);
    }
    bput("\"");
}

// ── identity of nodes ──
static bool mismatch = false; static const char* mismatchWhy = nullptr;
static unsigned unknownNodes = 0;   // children whose class is not a canonical node class (not walked, census incomplete)
struct MixVerdict { uintptr_t vt0 = 0; int cls = -1; bool ok = false; };
static MixVerdict verdicts[96]; static unsigned verdictCount = 0;
// 15 bounds a walk by counts, never by time (project-track-tree.inc:85; LIVE-FINDINGS.md F14). The names stay, without effect,
// until host16_mixer_values.inc, _routing, _modulators, _plugin_load, _plugin_select, _meters and _midi_routing no longer use them.
static constexpr char kBudgetWhy[] = "mixer_read_time_budget";
static constexpr bool budgetHit = false;
static void walkStart() {}
static constexpr bool overBudget() { return false; }
// R16-N12 (live R15-L12 D-S1): every child that is not a canonical node class is an OPAQUE row: its live RTTI class name,
// this-offset and its parent path (index path from the channel: "channel[c]/s/k..."); its children are never walked, so a
// reply holding one is not a complete census (named in census_incomplete_reasons). Bounded table; overflow counted.
constexpr unsigned kMaxOpaque = 32;
struct MixOpaque { char path[64]; int index; uintptr_t node; char cls[128]; uint32_t thisOffset; bool rtti; };
static MixOpaque opaqueRows[kMaxOpaque]; static unsigned opaqueCount = 0, opaqueDropped = 0;
static void resetRequest() { mismatch = false; mismatchWhy = nullptr; unknownNodes = 0; verdictCount = 0; opaqueCount = opaqueDropped = 0; }
static void setMismatch(const char* why) { if (!mismatch) { mismatch = true; mismatchWhy = why; } }
static bool heapObject(uintptr_t a) { return a && !(a & 7) && rc::imageClass(state.report.image, a) == rc::AddressClass::OutsideImage && objectAddressOk(a); }
static bool slotIs(uintptr_t vt, unsigned slot, uintptr_t targetRva) { uintptr_t t = 0; return rdv(vt + 8ull * slot, t) && t == state.base + targetRva; }
// Index into hm::kNodeClasses of a node primary whose @0 AND @72 vtables are exactly a canonical class's; -1 otherwise.
static int classOf(uintptr_t primary) {
    uintptr_t vt0 = 0, vt72 = 0;
    if (!heapObject(primary) || !rdv(primary, vt0) || !rdv(primary + hm::kNodeIface72, vt72)) return -1;
    const MixVerdict* v = nullptr;
    for (unsigned i = 0; i < verdictCount && i < 96; ++i) if (verdicts[i].vt0 == vt0) { v = &verdicts[i]; break; }
    MixVerdict fresh;
    if (!v) {
        fresh.vt0 = vt0;
        for (size_t k = 0; k < hm::kNodeClassCount; ++k) if (state.base + hm::kNodeClasses[k].vt0 == vt0) { fresh.cls = static_cast<int>(k); break; }
        if (fresh.cls >= 0) {
            const auto& c = hm::kNodeClasses[fresh.cls];
            const char* why = nullptr;
            bool ok = vtableAddressOk(vt0) && rc::rttiIs(state.report.image, vt0, c.rtti, 0, Reader{}, &why) &&
                      rc::rttiIs(state.report.image, state.base + c.vt72, c.rtti, 72, Reader{}, &why);
            for (const auto& s : hm::kCanon0) ok = ok && slotIs(vt0, s[0], s[1]);
            for (const auto& s : hm::kCanon72) ok = ok && slotIs(state.base + c.vt72, s[0], s[1]);
            if (!ok) setMismatch("mixer_node_class_vtable_differs_from_file");
            fresh.ok = ok;
        }
        if (verdictCount < 96) verdicts[verdictCount++] = fresh;
        v = &fresh;
    }
    if (v->cls < 0 || !v->ok) return -1;
    if (vt72 != state.base + hm::kNodeClasses[v->cls].vt72) return -1;
    return v->cls;
}
struct MixKids { uintptr_t array = 0, items = 0; unsigned count = 0; bool ok = false; const char* why = nullptr; };
static MixKids kids(uintptr_t primary) {
    MixKids k; uintptr_t vt = 0; int32_t cap = 0, cnt = 0;
    if (!rdv(primary + hm::kChildren, k.array)) { k.why = "children_unreadable"; return k; }
    if (!k.array) { k.ok = true; return k; }   // FNode creates the array on the first addChild: no array = no child
    if (!heapObject(k.array) || !rdv(k.array, vt) || vt != state.base + hm::kCmArrayVt) { k.why = "children_array_not_CmArray"; return k; }
    if (!rdv(k.array + hm::kArrCapacity, cap) || !rdv(k.array + hm::kArrCount, cnt) || cnt < 0 || cap < cnt) { k.why = "children_count_invalid"; return k; }
    if (static_cast<unsigned>(cnt) > kMaxChildren) { k.why = "children_count_above_bound"; return k; }
    if (cnt && (!rdv(k.array + hm::kArrItems, k.items) || !heapObject(k.items))) { k.why = "children_items_unreadable"; return k; }
    k.count = static_cast<unsigned>(cnt); k.ok = true; return k;
}
static uintptr_t childAt(const MixKids& k, unsigned i) { uintptr_t c = 0; return i < k.count && rdv(k.items + 8ull * i, c) ? c : 0; }
struct MixName { char text[kMaxNameBytes * 3 + 4]; bool ok, wide, truncated; };
static wchar_t wideName[kMaxNameBytes + 1];
// The FString at +0xb8 (what @72 slot 3 returns for a narrow string; a wide one is converted here, never in place).
static bool readName(uintptr_t primary, MixName& n) {
    n.text[0] = 0; n.ok = n.wide = n.truncated = false;
    const uintptr_t s = primary + hm::kName; uintptr_t svt = 0, b = 0; uint32_t flags = 0;
    if (!rdv(s, svt) || svt != state.base + hm::kFStringVt || !rdv(s + hm::kStrBuffer, b) || !rdv(s + hm::kStrFlags, flags)) return false;
    n.wide = (flags & hm::kStrWide) != 0;
    unsigned len = flags & hm::kStrLength;
    if (!b || !len) { n.ok = true; return true; }   // text8 returns "" for a null buffer
    if (len > kMaxNameBytes) { len = kMaxNameBytes; n.truncated = true; }
    if (!n.wide) {
        if (!rd(b, n.text, len)) return false;
        n.text[len] = 0;
    } else {
        if (!rd(b, wideName, len * sizeof(wchar_t))) return false;
        wideName[len] = 0;
        if (WideCharToMultiByte(CP_UTF8, 0, wideName, -1, n.text, static_cast<int>(sizeof(n.text)), nullptr, nullptr) <= 0) return false;
    }
    n.ok = true; return true;
}
static bool nameIs(uintptr_t primary, const char* want) { static MixName n; return readName(primary, n) && !strcmp(n.text, want); }

// ── code pins (the bodies whose semantics the memory reads reproduce) ──
static const char* pinFailure = nullptr;
static bool pinsOk() {
    pinFailure = nullptr;
    struct VtName { uintptr_t vt; const char* name; };
    static const VtName names[] = {{hm::kCmArrayVt, ".?AVCmArray@Steinberg@@"}, {hm::kFStringVt, ".?AVFString@Steinberg@@"},
                                   {hm::kValueVt, ".?AVValue@Binding@Steinberg@@"}, {hm::kAudioTrackVt, ".?AVMAudioTrack@Steinberg@@"}};
    for (const auto& v : names) {
        const char* why = nullptr;
        if (!rc::rttiIs(state.report.image, state.base + v.vt, v.name, 0, Reader{}, &why)) { pinFailure = "mixer_helper_vtable_rtti_differs"; return false; }
    }
    for (const auto& s : hm::kSlotFacts) if (!slotIs(state.base + s.vt, s.slot, s.target)) { pinFailure = "mixer_slot_target_differs_from_file"; return false; }
    static unsigned char body[256];
    for (const auto& p : hm::kCodePins) {
        unsigned char want[32] = {}, got[32] = {}; size_t n = 0;
        if (rc::imageClass(state.report.image, state.base + p.rva) != rc::AddressClass::ImageCode || p.length > sizeof(body) ||
            !::compat16::length(p.pinHex, sizeof(want), n) || !n || !rd(state.base + p.rva, got, n) || !::compat16::matches(p.pinHex, got, n)) {
            pinFailure = "mixer_code_pin_differs"; return false;
        }
        if (!rd(state.base + p.rva, body, p.length) || cg::fnv1a64(body, p.length) != p.fnv) { pinFailure = "mixer_code_body_digest_differs"; return false; }
    }
    return true;
}

// ── the mixer root and the Channels node ──
struct MixRoot { uintptr_t mixer = 0, channels = 0; unsigned channelsMatches = 0; MixKids ch; const char* error = nullptr; };
static void pruneHandles(const MixRoot& r);   // R16-N12 (N6), below
static void findRoot(MixRoot& r) {
    rc::resetInPlace(r);
    uintptr_t m = 0;
    if (!rdv(state.base + hm::kMixerGlobalRva, m)) { r.error = "mixer_global_unreadable"; return; }
    if (!m) { r.error = "mixer_root_unavailable"; return; }
    const int c = classOf(m);
    if (c < 0 || hm::kNodeClasses[c].vt0 != hm::kMixerVt0) { r.error = "mixer_global_is_not_a_VSTMixerDevice"; if (c >= 0) setMismatch(r.error); return; }
    if (!nameIs(m, hm::kMixerRootName)) { r.error = "mixer_root_name_is_not_VST_Mixer"; return; }
    r.mixer = m;
    const MixKids k = kids(m);
    if (!k.ok) { r.error = k.why; return; }
    for (unsigned i = 0; i < k.count; ++i) {   // 15: the first child named "Channels"
        const uintptr_t x = childAt(k, i);
        const int cx = x ? classOf(x) : -1;
        if (cx < 0 || !nameIs(x, "Channels")) continue;
        if (hm::kNodeClasses[cx].vt0 != hm::kChannelsNodeVt0) continue;
        if (!r.channels) r.channels = x;
        ++r.channelsMatches;
    }
    if (!r.channels) { r.error = "channels_node_unavailable"; return; }
    r.ch = kids(r.channels);
    if (!r.ch.ok) { r.error = r.ch.why; return; }
    pruneHandles(r);
}

// ── channel handles (bridge-local: serial per channel object; never derived from the address in the reply) ──
// R16-N12 (N6): the table holds only the CURRENT channels of the active project. Every walk's findRoot prunes the
// handles whose object is no longer a child of the Channels node, and a change of the active project empties it
// (serials keep counting: a serial is never given to two objects). Residual: an object freed and another of the same
// class allocated at the same address BETWEEN two requests keeps the serial (the address and @0 vtable are all the
// bridge can compare; documented in handoff/notes/R16-N12-fixes.md).
struct MixHandle { uintptr_t primary = 0, vt0 = 0; unsigned serial = 0; };
static MixHandle handles[4096]; static unsigned handleCount = 0, nextSerial = 1; static unsigned long long epoch = 0;
static uintptr_t handlesRoot = 0, requestRoot = 0;   // the active root the table belongs to / of this request (begin())
static uintptr_t liveChannels[kMaxChildren];
static unsigned handlesPruned = 0;
static void pruneHandles(const MixRoot& r) {
    if (requestRoot && requestRoot != handlesRoot) { handlesPruned += handleCount; handleCount = 0; handlesRoot = requestRoot; }
    unsigned n = 0;
    for (unsigned i = 0; i < r.ch.count && i < kMaxChildren; ++i) liveChannels[n++] = childAt(r.ch, i);
    std::sort(liveChannels, liveChannels + n);
    unsigned kept = 0;
    for (unsigned i = 0; i < handleCount && i < 4096; ++i)
        if (std::binary_search(liveChannels, liveChannels + n, handles[i].primary)) handles[kept++] = handles[i];
    handlesPruned += handleCount - kept; handleCount = kept;
}
static unsigned serialFor(uintptr_t primary) {
    uintptr_t vt0 = 0; rdv(primary, vt0);
    if (!epoch) epoch = (nowMs() << 16) ^ GetCurrentProcessId();
    for (unsigned i = 0; i < handleCount; ++i) if (handles[i].primary == primary) {
        if (handles[i].vt0 != vt0) { handles[i].vt0 = vt0; handles[i].serial = nextSerial++; }   // another object at that address
        return handles[i].serial;
    }
    if (handleCount >= 4096) return 0;
    handles[handleCount].primary = primary; handles[handleCount].vt0 = vt0; handles[handleCount].serial = nextSerial++;
    return handles[handleCount++].serial;
}
static void fnvAdd(uint64_t& h, uint64_t v) { for (int i = 0; i < 8; ++i) { h ^= (v >> (8 * i)) & 0xff; h *= 0x100000001b3ull; } }
static void fnvText(uint64_t& h, const char* s) { for (; s && *s; ++s) { h ^= static_cast<unsigned char>(*s); h *= 0x100000001b3ull; } fnvAdd(h, 0); }

// The "Sends" folder of a channel (15: the child named "Sends"; ambiguous when more than one).
static uintptr_t sendsFolder(uintptr_t channel, unsigned& matches) {
    matches = 0; uintptr_t found = 0;
    const MixKids k = kids(channel);
    if (!k.ok) return 0;
    for (unsigned i = 0; i < k.count; ++i) {
        const uintptr_t x = childAt(k, i);
        if (!x || classOf(x) < 0 || !nameIs(x, "Sends")) continue;
        if (!found) found = x;
        ++matches;
    }
    return found;
}
// Pre-fader flag of a send slot: 1 / 0, -1 when the slot is not an ASendSlot or the member is not the pinned Value.
static int preFader(uintptr_t slot) {
    uintptr_t vt0 = 0, vvt = 0; uint32_t flags = 0;
    if (!rdv(slot, vt0) || vt0 != state.base + hm::kSendSlotVt0) return -1;
    const uintptr_t v = slot + hm::kSendPrePost;
    if (!rdv(v, vvt) || vvt != state.base + hm::kValueVt || !rdv(v + hm::kValueFlags, flags)) return -1;
    return static_cast<int>((flags >> hm::kValuePreBit) & 1);
}
#include "host16_mixer_values.inc"   // R16-D2: mixer VALUE reads from memory (data-driven confirm flags, audit op)

// ── inspect_mixer_channel_state / _controls_state / inspect_overview_mixer_state ──
static const char* kSceneNames[] = {"volume_db", "pan_normalized", "mute", "solo", "automation_read", "automation_write", "record_enable", "monitor", "solo_defeat"};
static const char* kSceneKeys[] = {"volume", "panner:panX", "mute", "solo", "readEnable", "writeEnable", "recordEnable", "monitor", "soloDefeat"};
// R16-D2: cellUnavailable (every cell unavailable with kParamReason) is replaced by vcell / vcellUnavailable of host16_mixer_values.inc.
struct MixCensus { unsigned total = 0, reported = 0; bool complete = true; uint64_t sig = 0xcbf29ce484222325ull; };
static MixName kindName, slotName;
// Optional H1 projection. Keep this local to a census, separate from the
// solo/census signatures and value log used by write-side preconditions.
struct SendBinding284 {
    uintptr_t channel = 0, holder = 0, owner = 0;
    int32_t current = 0;
    unsigned index = 0;
    uint64_t label = 0;
};
struct SendPass284 {
    // Sender identity depends on live object bounds, not response bytes.
    SendBinding284 first[kMaxChildren * kMaxSendSlots];
    size_t count = 0, seen = 0, menuRows = 0, menuBytes = 0;
};
static bool sendBinding284(SendPass284& pass, bool emit, uintptr_t ch, uintptr_t holder, unsigned index,
                           int32_t& current, std::string& title);
static void readSendPan286(uintptr_t ch, uintptr_t holder, unsigned index, VRead& v);
static void walkChannels(const MixRoot& r, bool emit, bool overview, bool omitSends, MixCensus& c, SendPass284* routes) {
    if (routes) {
        if (!emit) routes->count = 0;
        routes->seen = routes->menuRows = routes->menuBytes = 0;
    }
    rc::resetInPlace(c);
    c.total = r.ch.count;
    valuesWalkStart(r, emit);   // R16-D2
    for (unsigned i = 0; i < r.ch.count; ++i) {
        const uintptr_t ch = childAt(r.ch, i);
        const int cls = ch ? classOf(ch) : -1;
        fnvAdd(c.sig, ch); fnvAdd(c.sig, static_cast<uint64_t>(cls));
        if (cls < 0) { c.complete = false; if (emit) ++unknownNodes; continue; }   // counted once (the emitting walk)
        const bool named = readName(ch, kindName);
        fnvText(c.sig, named ? kindName.text : "");
        const unsigned serial = serialFor(ch);
        if (!serial) { c.complete = false; continue; }
        if (emit) {
            if (c.reported) bput(",");
            bprintf("{\"track_id\":\"%llx-%u\",\"serial\":%u,\"kind\":", epoch, serial, serial);
            if (named) bjs(kindName.text); else bput("null");
        }
        const bool vcaName = named && !kindName.truncated && !strcmp(kindName.text,"VCAChannel") &&
            !strcmp(hm::kNodeClasses[cls].rtti,".?AVVSTVCAChannel@Steinberg@@");
        valuesChannel(ch, emit, overview, vcaName);   // R16-D2: ,"name":..,"controls":[..][,"routing_controls":[..]] (reads in both walks)
        ++c.reported;
        if (overview || omitSends) { if (emit) bput("}"); continue; }
        unsigned matches = 0;
        const uintptr_t folder = sendsFolder(ch, matches);
        fnvAdd(c.sig, folder); fnvAdd(c.sig, matches);
        if (matches != 1) {
            if (emit) bprintf(",\"sends\":{\"available\":false,\"complete\":%s,\"error\":\"%s\",\"slots\":[]}}", matches ? "false" : "true",
                              matches ? "ambiguous_send_container" : "no_send_container_on_channel_role");
            continue;
        }
        const MixKids sk = kids(folder);
        fnvAdd(c.sig, sk.count); fnvAdd(c.sig, sk.ok);
        if (!sk.ok || sk.count > kMaxSendSlots) {
            if (emit) {
                bput(",\"sends\":{\"available\":true,\"complete\":false,\"error\":"); bjs(sk.ok ? "send_count_out_of_supported_bound" : sk.why);
                if (sk.ok) bprintf(",\"reported_slot_count\":%u", sk.count); else bput(",\"reported_slot_count\":null");
                bput(",\"slot_count_source\":\"live_Sends_folder_child_count\",\"slots\":[]}}");
            }
            continue;
        }
        if (emit) bprintf(",\"sends\":{\"available\":true,\"reported_slot_count\":%u,\"slot_count_source\":\"live_Sends_folder_child_count\",\"slots\":[", sk.count);
        bool slotsComplete = true;
        uintptr_t holders[kMaxSendSlots] = {};
        if (routes) for (unsigned s = 0; s < sk.count; ++s) holders[s] = childAt(sk, s);
        for (unsigned s = 0; s < sk.count; ++s) {
            const uintptr_t n = routes ? holders[s] : childAt(sk, s);
            const bool known = n && classOf(n) >= 0;
            const bool slotNamed = known && readName(n, slotName);
            const int pre = known ? preFader(n) : -1;
            fnvAdd(c.sig, n); fnvText(c.sig, slotNamed ? slotName.text : "");   // Pre/Post is a value, not a change in slot identity.
            if (!known) slotsComplete = false;
            valuesSendRead(known ? n : 0, pre);   // R16-D2: send on / level / output bus (both walks)
            bool bound284 = false;
            int32_t destination284 = 0;
            std::string label284;
            static VRead pan286;
            if (routes) {
                bool unique284 = known;
                for (unsigned other = 0; unique284 && other < sk.count; ++other)
                    if (s != other && n == holders[other]) unique284 = false;
                bound284 = sendBinding284(*routes, emit, ch, unique284 ? n : 0, s, destination284, label284);
                readSendPan286(ch, unique284 ? n : 0, s, pan286);
                vlogCell(pan286);
            }
            if (!emit) continue;
            if (s) bput(",");
            bprintf("{\"slot\":%u,\"slot_kind\":", s);
            if (slotNamed) bjs(slotName.text); else bput("null");
            bput(",\"controls\":[");
            char field[64], key[64];
            sprintf_s(field, "send%u_level_db", s); sprintf_s(key, "Sends[%u]:volume", s); valuesSendCell(field, key, hv::smLevel); bput(",");   // R16-D2
            sprintf_s(field, "send%u_enabled", s); sprintf_s(key, "Sends[%u]:on", s); valuesSendCell(field, key, hv::smOn); bput(",");          // R16-D2
            sprintf_s(field, "send%u_pre_post_text", s); sprintf_s(key, "Sends[%u]:prePost", s);
            if (vsend[hv::smPrePost].changed) {
                bput("{\"field\":"); bjs(field); bput(",\"key\":"); bjs(key);
                bput(",\"available\":false,\"error\":\"unavailable_on_build\",\"reason\":\"value_changed_between_walks\","
                     "\"scope_resolved\":null,\"display\":null,\"display_whole\":false,\"raw\":null,\"pre_fader\":null},");
            } else {
                bput("{\"field\":"); bjs(field); bput(",\"key\":"); bjs(key);
                bput(",\"available\":false,\"error\":\"display_unavailable_on_build\",\"reason\":\"slot17_formatter_allocates\",\"scope_resolved\":null,\"display\":null,\"display_whole\":false,\"raw\":");
                if (pre >= 0) bprintf("%d", pre); else bput("null");
                bput(",\"pre_fader\":"); bput(pre < 0 ? "null" : pre ? "true" : "false");
                bput(",\"raw_source\":\"memory_ASendSlot+0x388_Value_flags_bit8(getter_0x3a916e0)\"},");
            }
            sprintf_s(field, "send%u_pan_normalized", s); sprintf_s(key, "Sends[%u]:panner:panX", s);
            if (routes) vcell(field, key, pan286, true, nullptr, kPanText);
            else vcellUnavailable(field, key, kSendPanReason, nullptr);
            bput("],\"identity_candidates\":[");
            static const char* identity[] = {"actualName", "outputBus", "sendDestination", "routingTarget"};
            for (int k = 0; k < 4; ++k) {
                // The typed route replaces the unconfirmed probes on this slot only.
                if (bound284 && k != 1) continue;
                if (!bound284 && k) bput(",");
                sprintf_s(field, "send%u_identity_%s", s, identity[k]); sprintf_s(key, "Sends[%u]:%s", s, identity[k]);
                if (k == 1 && bound284) {
                    bprintf("{\"field\":\"%s\",\"key\":\"%s\",\"available\":true,\"raw\":%d,\"raw_source\":\"H1_send_id\","
                            "\"raw_unit\":\"native_bus_id_token\",\"display_whole\":true,\"display\":", field, key, destination284);
                    bjs(label284.empty() ? nullptr : label284.c_str());
                    bput("}");
                } else if (k == 1) valuesSendCell(field, key, hv::smOutputBus);
                else vcellUnavailable(field, key, valuesSendIdentityReason(k), nullptr);
            }
            bprintf("],\"destination_id_binding_verified\":%s,\"route_assignment_available\":false}", jb(bound284));
        }
        if (emit) bprintf("],\"complete\":%s,\"destination_options_available\":false,\"writes_performed\":0}}", slotsComplete ? "true" : "false");
    }
}

// ── shared request frame ──
static void mixError(FILE* f, const char* why) {
    fputs("\"ok\":false,\"read_only\":true,\"error\":", f); js(f, why);
    fputs(",\"host_calls_this_request\":0,\"writes_performed\":0,\"project_touched\":false}", f);
}
static bool begin(FILE* f, Registry& g, RegistrySignature& sig) {
    if (state.processLatched || state.hostFault) {
        fputs("\"ok\":false,\"read_only\":true,\"executed\":false,\"host_calls_this_request\":0,\"error\":\"mixer_read_refused_after_host_fault_or_exception\",\"latched\":true}", f);
        return false;
    }
    if (const char* busy = state.sigTicks >= 2 ? hostBusyReason() : hostUiBusyReason()) { state.lastBusy = busy; ++state.busyDeferrals; emitBusy(f); return false; }
    noteActivity(); gateLogReset();
    sig = readSignature();
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); mixError(f, g.error ? g.error : "registry_unavailable"); return false; }
    if (!g.activeRoot) { mixError(f, "no_current_project"); return false; }
    requestRoot = g.activeRoot;   // R16-N12 (N6): the handle table belongs to this project
    return true;
}
// After the guarded window: fault / identity mismatch / project change. True = the reply may be written.
static bool finish(FILE* f, bool guarded, const char* error, const RegistrySignature& before, const char* busyName) {
    if (!sameSignature(before, readSignature())) { state.lastBusy = busyName; ++state.busyDeferrals; emitBusy(f); return false; }
    if (guarded && mismatch) latch("mixer_read", mismatchWhy ? mismatchWhy : "mixer_read_identity_mismatch");
    if (!guarded || mismatch || error) {
        fputs("\"ok\":false,\"read_only\":true,\"error\":", f);
        js(f, !guarded ? "read_chain_guarded_read_fault" : mismatch ? (mismatchWhy ? mismatchWhy : "mixer_read_identity_mismatch") : error);
        fprintf(f, ",\"latched\":%s,\"host_calls_this_request\":0,\"writes_performed\":0,\"project_touched\":false}", jb(state.latchedForGood()));
        return false;
    }
    if (bufOverflow) { mixError(f, "mixer_reply_larger_than_buffer"); return false; }
    return true;
}
static bool soloTokens(const MixRoot& r, unsigned long long& frame, unsigned long long& solo);   // host16_mixer_write.inc
static void tailMembers(FILE* f, const char* extraUnavailable, bool bindSends = false) {
    fputs(",\"memory_only\":true,\"host_calls_this_request\":0,\"host_writes\":0,\"host_verified_on_build\":false,\"unavailable_on_build\":[", f);
    valuesUnavailableList(f, bindSends);   // R16-D2: the unconfirmed value columns + what stays unavailable (was the R14-D fixed list)
    if (extraUnavailable) { fputc(',', f); fputs(extraUnavailable, f); }
    fputs("],\"unavailable_reason\":", f); js(f, valuesUnavailableReason());   // R16-D2
}
}  // namespace mx

static void opMixerChannelState(FILE* f, const char* op, bool overview, bool omitSends) {
    using namespace mx;
    const char* rest = op + host_profile::operationNameLength(op);
    MixerPayload310 payload310;
    const bool bindSends = !overview && !omitSends && !strcmp(rest, ":send_bindings=1");
    if (*rest && !bindSends) {
        if (!overview && !omitSends && !strcmp(rest, ":audit=1")) { opMixerValuesAudit(f); return; }   // R16-D2: memory-only raw dump (S6 section 7)
        fputs("\"ok\":false,\"error\":\"operation_takes_no_arguments\",\"executed\":false}", f); return;
    }
    static Registry g, g2; RegistrySignature sig;
    if (!begin(f, g, sig)) return;
    const char* error = nullptr; MixCensus first, second; static MixRoot r; unsigned long long soloFrame = 0, soloContext = 0; bool soloRead = false;
    auto body = [&] {
        NativeRegionCacheScope regions;
        resetRequest(); bReset(bindSends); valuesBeginRequest();   // R16-D2
        if (!pinsOk()) { error = pinFailure; setMismatch(pinFailure); return; }
        findRoot(r); if (r.error) { error = r.error; return; }
        static SendPass284 pass284;
        walkChannels(r, false, overview, omitSends, second, bindSends ? &pass284 : nullptr);   // R16-D2: the recording walk runs first (values walk log) ...
        findRoot(r); if (r.error) { error = r.error; return; }
        walkChannels(r, true, overview, omitSends, first, bindSends ? &pass284 : nullptr);     // R16-D2: ... and the emitting walk compares every value cell with it
        soloRead = soloTokens(r, soloFrame, soloContext);   // the same values set_mixer_solo_transition and :expected_solo= compare
    };
    const bool guarded = H16_GUARD(body, "host16_read_chain_mixer_channels");
    if (!finish(f, guarded, error, sig, "project_list_changed_during_mixer_read")) return;
    const bool stable = first.sig == second.sig && first.reported == second.reported && guardedRegistry(g2) && g2.activeRoot == g.activeRoot;
    const bool complete = first.complete && first.reported == first.total;
    fprintf(f, "\"ok\":true,\"read_only\":true,\"build_id\":\"%s\",\"active_root\":\"%llx\",\"source\":\"memory_node_tree_16\",\"channels\":[",
            HOST16_MIXER_BUILD_ID, static_cast<unsigned long long>(g.activeRoot));
    fwrite(bufData, 1, bufLen, f);
    fputc(']', f);
    if (omitSends) fputs(",\"sends_omitted\":true", f);
    if (!soloRead || !stable || !complete) { soloRead = false; soloFrame = soloContext = 0; }
    if (soloRead) fprintf(f, ",\"native_mute_solo_context\":\"%016llx\",\"native_fader_raw_cas\":true", soloContext);   // 15 mixer-channel-state.inc:102
    fprintf(f, ",\"native_solo_frame_token\":\"%016llx\",\"native_solo_frame_complete\":%s", soloFrame, jb(soloRead));
    fprintf(f, ",\"channels_reported\":%u,\"channels_total\":%u,"
               "\"complete_channel_census\":%s,\"same_project_verified\":%s,\"partial_observation\":%s,\"writes_performed\":0,\"audio_effect_verified\":false",
            first.reported, first.total, jb(complete), jb(stable), jb(!(stable && complete)));
    fprintf(f, ",\"channels_node_matches\":%u,\"unknown_class_nodes\":%u,\"two_walks_identical\":%s", r.channelsMatches, unknownNodes, jb(first.sig == second.sig));
    valuesReplyMembers(f);   // R16-D2
    // Empty or moved slot lists retain the original structural checks.
    // No opt-in on unprofiled frames, partial walks or a broken comparison log.
    if (stable && complete && vprof.checked && vprof.ok && !vlogOverflow && vlogPos==vlogLen)
        fprintf(f,",\"values_scoped_v1\":true,\"solo_frame_cells_changed\":%s,\"mute_context_cells_changed\":%s",
                jb(soloFrameCells313),jb(muteContextCells313));
    if (bindSends) fputs(",\"send_bindings_v1\":true", f);
    tailMembers(f, soloRead ? nullptr : "\"native_mute_solo_context\",\"native_solo_frame_token\"", bindSends);
    fputc('}', f);
}

// ── inspect_mixer_scopes (15 mixer_scope_tree.inc wire and budgets; candidates are parameter lookups: unavailable) ──
namespace mx {
#include "host16_mixer_synth_rows.inc"   // R18-C pass 2: fixed-field children row (behind synth::kSynthFixedFieldsConfirmed)
constexpr int kScopeMaxDepth = 5, kScopeChildCap = 32, kScopeChannelBudget = 1800, kScopeTotalBudget = 5200, kScopeCandidateCap = 24, kScopeNameCap = 48, kScopeNodeCost = 48;
static char scopeCandidates[kScopeCandidateCap][kScopeNameCap + 1], scopeSkips[kScopeCandidateCap][kScopeNameCap + 1];
static MixName depthNames[kScopeMaxDepth + 3];
static bool keyLooksSafe(const char* k) {
    for (; *k; ++k) if (!((*k >= 'a' && *k <= 'z') || (*k >= 'A' && *k <= 'Z') || (*k >= '0' && *k <= '9') || *k == ':' || *k == '[' || *k == ']' || *k == '.')) return false;
    return true;
}
static int scopeList(const char* op, const char* marker, char (*out)[kScopeNameCap + 1], bool candidates) {
    const char* m = strstr(op, marker); if (!m) return 0;
    m += strlen(marker); int count = 0;
    while (*m && count < kScopeCandidateCap) {
        const char* end = m; while (*end && *end != ',' && *end != ':') ++end;
        const size_t len = static_cast<size_t>(end - m);
        if (len > 0 && len <= static_cast<size_t>(kScopeNameCap)) {
            memcpy(out[count], m, len); out[count][len] = 0;
            if (candidates) { for (size_t i = 0; i < len; ++i) if (out[count][i] == '_') out[count][i] = ':'; if (keyLooksSafe(out[count])) ++count; }
            else ++count;
        }
        if (*end != ',') break;
        m = end + 1;
    }
    return count;
}
static void noteOpaque(const char* parentPath, int index, uintptr_t node) {   // R16-N12: an opaque row (class named, children not walked)
    ++unknownNodes;
    if (opaqueCount >= kMaxOpaque) { ++opaqueDropped; return; }
    MixOpaque& o = opaqueRows[opaqueCount++]; memset(&o, 0, sizeof(o));
    strncpy_s(o.path, parentPath ? parentPath : "", _TRUNCATE); o.index = index; o.node = node;
    uintptr_t vt = 0;
    if (heapObject(node) && rdv(node, vt) && vtableAddressOk(vt)) {
        const auto v = rc::rttiOfVtable(state.report.image, vt, Reader{});
        if (v.ok) { strncpy_s(o.cls, sizeof(o.cls), v.name, _TRUNCATE); o.thisOffset = v.thisOffset; o.rtti = true; }   // bridge-local table
    }
}
// R16-N12: children not shown because of the 15 reply budgets (child cap 32, node cost): the scope tree is then not complete.
static unsigned cappedChildren = 0, pageScopes = 0;
static void scopeNode(uintptr_t node, int depth, int* budget, int level, const char* path) {
    if (depth < 0 || *budget <= 0) return;
    const MixKids k = kids(node);
    const int children = k.ok ? static_cast<int>(k.count) : 0;
    MixName& nm = depthNames[level < kScopeMaxDepth + 3 ? level : kScopeMaxDepth + 2];
    bput("{\"kind\":"); if (readName(node, nm)) bscope(nm.text); else bput("null");
    bprintf(",\"child_count\":%d", children);
    if (depth > 0 && children > 0) {
        bput(",\"children\":["); int emitted = 0, opaque = 0;
        for (int i = 0; i < children && emitted < kScopeChildCap && *budget > kScopeNodeCost; ++i) {
            const uintptr_t c = childAt(k, static_cast<unsigned>(i));
            if (c && classOf(c) < 0 && synthrows::isSynthNode(node, c)) { if (emitted++) bput(","); *budget -= kScopeNodeCost; synthrows::emitRow(c); continue; }   // R18-C
            if (!c || classOf(c) < 0) { noteOpaque(path, i, c); ++opaque; continue; }
            if (emitted++) bput(",");
            *budget -= kScopeNodeCost;
            char sub[64]; _snprintf_s(sub, sizeof(sub), _TRUNCATE, "%s/%d", path, i);
            scopeNode(c, depth - 1, budget, level + 1, sub);
        }
        if (children - emitted - opaque > 0) cappedChildren += static_cast<unsigned>(children - emitted - opaque);
        bprintf("],\"children_capped\":%d", children - emitted);
    } else bput(",\"children_capped\":0");
    bput("}");
}
// Emits the scopes of one channel from scope index `from`; returns the first scope index NOT emitted because the budget
// ran out (the next page's cursor), or -1 when every scope from `from` on was emitted (or is an opaque row).
static int scopeChannel(uintptr_t ch, unsigned chIndex, int depth, int* budget, int skipCount, int from) {
    const MixKids k = kids(ch);
    const int children = k.ok ? static_cast<int>(k.count) : 0;
    bprintf("\"child_count\":%d,\"scopes\":[", children);
    char path[64]; _snprintf_s(path, sizeof(path), _TRUNCATE, "channel[%u]", chIndex);
    int emitted = 0, next = -1, i = from > 0 ? from : 0;
    for (; i < children; ++i) {
        if (*budget <= 0) { next = i; break; }
        const uintptr_t c = childAt(k, static_cast<unsigned>(i));
        if (c && classOf(c) < 0 && synthrows::isSynthNode(ch, c)) {   // R18-C
            if (emitted++) bput(",");
            bprintf("{\"index\":%d,\"name\":\"VstInstrumentMidiChannel\",\"candidates\":[],\"node\":", i); synthrows::emitRow(c); bput("}"); *budget -= 64 + kScopeNodeCost; ++pageScopes; continue;   // R19-I: counts as a scope of N12's page
        }
        if (!c || classOf(c) < 0) { noteOpaque(path, i, c); continue; }
        // a scope whose subtree the remaining budget cuts is taken back and starts the next page (unless it is the
        // page's first scope: then it stays, and the cut is named by node_children_capped_by_reply_budget)
        const size_t markLen = bufLen; const bool markOverflow = bufOverflow; const unsigned markOpaque = opaqueCount, markDropped = opaqueDropped, markUnknown = unknownNodes, markCapped = cappedChildren;
        const int markBudget = *budget;
        if (emitted++) bput(",");
        MixName& nm = depthNames[0];
        const bool named = readName(c, nm);
        bprintf("{\"index\":%d,\"name\":", i); if (named) bscope(nm.text); else bput("null");
        bput(",\"candidates\":[],\"node\":");
        bool skipped = false;
        for (int s = 0; named && s < skipCount; ++s) if (!strcmp(nm.text, scopeSkips[s])) { skipped = true; break; }
        if (skipped) {
            const MixKids ck = kids(c);
            bput("{\"kind\":"); bscope(nm.text); bprintf(",\"child_count\":%d,\"node_omitted\":\"skip\"}", ck.ok ? static_cast<int>(ck.count) : 0);
            *budget -= 48;
        } else { char sub[64]; _snprintf_s(sub, sizeof(sub), _TRUNCATE, "%s/%d", path, i); scopeNode(c, depth, budget, 1, sub); }
        bput("}"); *budget -= 64;
        if (cappedChildren != markCapped && pageScopes > 0) {
            bufLen = markLen; bufOverflow = markOverflow; opaqueCount = markOpaque; opaqueDropped = markDropped; unknownNodes = markUnknown; cappedChildren = markCapped;
            *budget = markBudget; --emitted; next = i; break;
        }
        ++pageScopes;
    }
    bput("]");
    if (emitted < children) bprintf(",\"scopes_capped\":%d", children - emitted);
    if (from > 0) bprintf(",\"scopes_from\":%d", from);   // R16-N12: a continuation page of this channel
    return next;
}

// ── R14-D cross-check: gated host calls of @72 slot 10 (child count), compared with the memory count ──
static bool approval = false; static unsigned long long approvalMs = 0, approvalDrops = 0;
static bool approvalValid() {
    return approval && !state.latched && state.drops == approvalDrops && nowMs() - approvalMs <= kApprovalMs && state.probeLevel >= rc::kProbeTrackCensus;
}
static bool gateEntry(uintptr_t object, const calls::CallTarget* e, bool forCall) {
    if (!object || !objectAddressOk(object)) {
        if (!gateLog.id) { gateLog.id = e ? e->id : "mixer.node[unknown]"; gateLog.why = "callee_object_not_in_committed_memory"; gateLog.object = object; }
        return false;
    }
    ++gateLog.checked;
    const auto r = cg::check(state.report.image, state.base, object, e, forCall, Reader{});
    if (!r.ok && !gateLog.id) {
        gateLog.id = e ? e->id : "mixer.node[class_not_in_mixer_table]"; gateLog.why = r.why; gateLog.object = object;
        if (r.seen.rttiOk) memcpy(gateLog.rtti, r.seen.rtti, sizeof(gateLog.rtti));
    }
    return r.ok;
}
// The gate of one node's count call: @72 entry (callable), its @0 body (internal) and the live CmArray's count body.
static bool gateNode(uintptr_t primary, const calls::CallTarget*& call) {
    const int c = classOf(primary);
    call = nullptr;
    if (c < 0) { if (!gateLog.id) { gateLog.id = "mixer.node[unknown]"; gateLog.why = "callee_class_not_canonical"; gateLog.object = primary; } return false; }
    const auto* e72 = hm::callTarget(hm::kNodeClasses[c].rtti, 72);
    const auto* e0 = hm::callTarget(hm::kNodeClasses[c].rtti, 0);
    if (!gateEntry(primary + hm::kNodeIface72, e72, true) || !gateEntry(primary, e0, false)) return false;
    uintptr_t arr = 0;
    if (!rdv(primary + hm::kChildren, arr)) return false;
    if (arr && !gateEntry(arr, hm::arrayCountTarget(), false)) return false;
    call = e72; return true;
}
struct MixCross { bool requested = false, ran = false, ok = false; const char* error = nullptr; unsigned calls = 0, compared = 0, mismatches = 0, gated = 0; };
static MixCross cross;
static bool crossOne(uintptr_t primary) {
    if (cross.calls >= kMaxCalls) { cross.error = "mixer_host_call_budget_exhausted"; return false; }
    const calls::CallTarget* e = nullptr;
    if (!gateNode(primary, e)) { cross.error = "mixer_call_gate_refused"; return false; }
    ++cross.gated;
    const MixKids k = kids(primary);
    if (!k.ok) { cross.error = k.why; return false; }
    using CountFn = int32_t (*)(void*);
    const int32_t v = reinterpret_cast<CountFn>(callAddress(state.base + e->targetRva))(reinterpret_cast<void*>(primary + hm::kNodeIface72));
    ++state.hostCalls; ++cross.calls; ++cross.compared;
    if (v < 0 || static_cast<unsigned>(v) != k.count) { ++cross.mismatches; cross.error = "mixer_child_count_call_differs_from_memory"; return false; }
    return true;
}
static void runCross(const MixRoot& r) {
    cross.ran = true;
    if (!crossOne(r.mixer) || !crossOne(r.channels)) return;
    for (unsigned i = 0; i < r.ch.count; ++i) {
        const uintptr_t ch = childAt(r.ch, i);
        if (!ch || classOf(ch) < 0) continue;
        if (!crossOne(ch)) return;
        unsigned matches = 0; const uintptr_t folder = sendsFolder(ch, matches);
        if (matches == 1 && !crossOne(folder)) return;
    }
    cross.ok = true;
}
}  // namespace mx

static void opMixerScopes(FILE* f, const char* op) {
    using namespace mx;
    const size_t n = host_profile::operationNameLength(op);
    const char* rest = op + n;
    const bool crossCheck = !strcmp(rest, ":cross_check");
    if (!strncmp(rest, ":serials=", 9)) { fputs("\"ok\":false,\"error\":\"unavailable_on_build\",\"reason\":\"serials_group_is_a_channel_candidate_lookup(parameter_lookup_not_read_only_on_16)\",\"executed\":false,\"host_calls_this_request\":0}", f); return; }
    if (*rest && *rest != ':') { fputs("\"ok\":false,\"error\":\"invalid_scope_request\",\"executed\":false}", f); return; }
    rc::resetInPlace(cross); cross.requested = crossCheck;
    if (crossCheck) {
        const char* refusal = hostCallRefusal();
        if (!refusal && state.probeLevel < rc::kProbeTrackCensus) refusal = "probe_level_2_required_for_mixer_cross_check";
        if (!refusal && !approvalValid()) refusal = "run_inspect_read_chain_call_targets_until_mixer_targets_match";
        if (refusal) { fputs("\"ok\":false,\"read_only\":true,\"verification_only\":true,\"error\":", f); js(f, refusal); fputs(",\"host_calls_this_request\":0}", f); return; }
        approval = false;   // single use
    }
    const int candidateCount = crossCheck ? 0 : scopeList(op, "names=", scopeCandidates, true);
    const int skipCount = crossCheck ? 0 : scopeList(op, "skip=", scopeSkips, false);
    int depth = 2; if (const char* m = strstr(op, "depth=")) { depth = atoi(m + 6); if (depth < 0) depth = 0; if (depth > kScopeMaxDepth) depth = kScopeMaxDepth; }
    int onlySerial = 0; if (const char* m = strstr(op, "serial=")) { onlySerial = atoi(m + 7); if (onlySerial < 0) onlySerial = 0; }
    const char* chm = strstr(op, "channel=");
    const bool channelOnly = chm && chm[8] == '1';
    // R16-N12 (live R15-L12 D-S1: depth 1/2 truncated after 3 of 12 channels): explicit paging. `cursor=<channel>.<scope>`
    // starts the walk at that channel index and scope index; the reply's `next_cursor` is the first channel / scope not in
    // it (null = nothing left), so the full census is the concatenation of the pages (each page under the 15 budgets).
    // R19-I (reviewer F5): a continuation cursor carries the capture token of the page that issued it (`<channel>.<scope>.<16 hex>`,
    // returned whole in next_cursor): the project, the channel list and every channel's scope list, object by object. A mixer
    // that changed between two pages is refused by name instead of skipping or repeating channels silently.
    unsigned cursorChannel = 0; int cursorScope = 0; unsigned long long cursorToken = 0; bool cursorBound = false;
    if (const char* m = strstr(op, "cursor=")) {
        unsigned a = 0; int b = 0, used = 0;
        bool bad = sscanf_s(m + 7, "%u.%d%n", &a, &b, &used) != 2 || used <= 0 || b < 0 || a > 4096 || b > 4096;
        if (!bad && m[7 + used] == '.') { int read = 0; cursorBound = sscanf_s(m + 8 + used, "%16llx%n", &cursorToken, &read) == 1 && read == 16; bad = !cursorBound; used += 17; }
        if (bad || (m[7 + used] && m[7 + used] != ':')) { fputs("\"ok\":false,\"error\":\"invalid_scope_cursor_channel_dot_scope\",\"executed\":false}", f); return; }
        if (!cursorBound && (a || b)) { fputs("\"ok\":false,\"error\":\"scope_cursor_without_its_capture_token(pass_next_cursor_unchanged)\",\"executed\":false}", f); return; }
        cursorChannel = a; cursorScope = b;
    }
    static Registry g; RegistrySignature sig;
    const unsigned long long callsBefore = state.hostCalls;
    if (!begin(f, g, sig)) return;
    const char* error = nullptr; static MixRoot r; int emitted = 0, truncated = 0, budget = kScopeTotalBudget;
    long nextChannel = -1; int nextScope = 0; unsigned channelOpaque = 0; unsigned long long capture = 0xcbf29ce484222325ull;
    auto body = [&] {
        NativeRegionCacheScope regions;
        resetRequest(); bReset(); cappedChildren = pageScopes = 0;
        if (!pinsOk()) { error = pinFailure; setMismatch(pinFailure); return; }
        findRoot(r); if (r.error) { error = r.error; return; }
        if (crossCheck) { runCross(r); return; }
        auto mix = [&](unsigned long long v) { for (int k = 0; k < 8; ++k) { capture ^= (v >> (8 * k)) & 0xff; capture *= 0x100000001b3ull; } };   // R19-I (F5)
        mix(g.activeRoot); mix(r.ch.count);
        for (unsigned i = 0; i < r.ch.count; ++i) {
            const uintptr_t ch = childAt(r.ch, i); mix(ch);
            const MixKids k = ch && classOf(ch) >= 0 ? kids(ch) : MixKids{}; mix(k.count);
            for (unsigned c = 0; k.ok && c < k.count; ++c) mix(childAt(k, c));
        }
        if (cursorBound && cursorToken != capture) { error = "mixer_changed_since_the_cursor_was_issued(restart_from_the_first_page)"; return; }
        for (unsigned i = 0; i < r.ch.count; ++i) {
            const uintptr_t ch = childAt(r.ch, i);
            if (!ch || classOf(ch) < 0) { if (i >= cursorChannel) { noteOpaque("channels", static_cast<int>(i), ch); ++channelOpaque; } continue; }
            if (i < cursorChannel) continue;   // an earlier page
            const int serial = static_cast<int>(serialFor(ch));
            if (onlySerial && serial != onlySerial) continue;
            if (budget <= 0 || nextChannel >= 0) { ++truncated; if (nextChannel < 0) { nextChannel = i; nextScope = 0; } continue; }
            if (emitted++) bput(",");
            bprintf("{\"channel_index\":%u,\"serial\":%d,\"name\":null,", i, serial);
            int channelBudget = kScopeChannelBudget; if (channelBudget > budget) channelBudget = budget;
            if (channelOnly) { bput("\"channel_candidates\":[],\"channel_only\":true}"); }
            else {
                const int rest = scopeChannel(ch, i, depth, &channelBudget, skipCount, i == cursorChannel ? cursorScope : 0); bput("}");
                if (rest >= 0) { nextChannel = i; nextScope = rest; }
            }
            budget -= kScopeChannelBudget - channelBudget;
        }
    };
    const bool guarded = H16_GUARD(body, crossCheck ? "host16_read_chain_mixer_cross_check" : "host16_read_chain_mixer_scopes");
    if (crossCheck) {
        if (!guarded) { state.hostFault = true; latch("mixer_cross_check", "read_chain_guarded_fault_during_host_call"); }
        else if (mismatch || cross.mismatches) latch("mixer_cross_check", mismatch ? mismatchWhy : cross.error);
        const bool ok = guarded && !error && cross.ok;
        afterHostOperation(false, ok, error ? error : cross.error);
        fprintf(f, "\"ok\":%s,\"read_only\":true,\"verification_only\":true,\"host_verified_on_build\":false,\"error\":", jb(ok));
        js(f, !guarded ? "read_chain_guarded_fault_during_host_call" : error ? error : cross.error);
        fprintf(f, ",\"cross_check\":{\"requested\":true,\"ran\":%s,\"ok\":%s,\"called\":\"node@72_slot10_child_count\",\"host_calls\":%u,\"gated_nodes\":%u,\"compared\":%u,\"mismatches\":%u,\"budget\":%u}",
                jb(cross.ran), jb(cross.ok), cross.calls, cross.gated, cross.compared, cross.mismatches, kMaxCalls);
        fprintf(f, ",\"host_calls_this_request\":%llu,\"latched\":%s,\"gate\":", state.hostCalls - callsBefore, jb(state.latchedForGood())); emitGateLog(f, true);
        fputc('}', f);
        return;
    }
    if (!finish(f, guarded, error, sig, "project_list_changed_during_mixer_scopes")) return;
    fputs("\"ok\":true,\"read_only\":true,\"scope\":\"channel_child_scopes\"", f);
    fprintf(f, ",\"depth\":%d,\"candidate_count\":%d,\"candidates_are_partial\":true,\"candidates\":[", depth, candidateCount);
    for (int i = 0; i < candidateCount; ++i) { if (i) fputc(',', f); js(f, scopeCandidates[i]); }
    fputs("],\"skipped\":[", f);
    for (int i = 0; i < skipCount; ++i) { if (i) fputc(',', f); js(f, scopeSkips[i]); }
    fputs("],\"channels\":[", f);
    fwrite(bufData, 1, bufLen, f);
    fprintf(f, "],\"truncated\":%s,\"source\":\"memory_node_tree_16\",\"unknown_class_nodes\":%u,\"candidates_unavailable_on_build\":%s",
            jb(truncated || budget <= 0 || nextChannel >= 0), unknownNodes, jb(candidateCount > 0 || channelOnly));
    // R16-N12 (16 trailing): the page cursor, every opaque node (class, this-offset, parent path, index), and whether this
    // reply is a complete census of the scope tree to the requested depth. An opaque node makes it incomplete: its children
    // were not walked (it is not a canonical node class: hm::kNodeClasses).
    fprintf(f, ",\"cursor\":\"%u.%d\",\"next_cursor\":", cursorChannel, cursorScope);
    if (nextChannel >= 0) fprintf(f, "\"%ld.%d.%016llx\"", nextChannel, nextScope, capture); else fputs("null", f);
    fputs(",\"opaque_nodes\":[", f);
    for (unsigned i = 0; i < opaqueCount && i < kMaxOpaque; ++i) {
        const MixOpaque& o = opaqueRows[i];
        fputs(i ? ",{\"parent_path\":" : "{\"parent_path\":", f); js(f, o.path);
        fprintf(f, ",\"index\":%d,\"class\":", o.index); js(f, o.rtti ? o.cls : nullptr);
        fputs(",\"this_offset\":", f); if (o.rtti) fprintf(f, "%u", o.thisOffset); else fputs("null", f);
        fputs(",\"children_walked\":false,\"why\":", f); js(f, o.node ? (o.rtti ? "class_not_a_canonical_mixer_node_class_on_build" : "class_rtti_unreadable") : "null_child_pointer");
        fputc('}', f);
    }
    fprintf(f, "],\"opaque_nodes_dropped\":%u", opaqueDropped);
    const char* why[4] = {}; unsigned whyCount = 0;
    if (unknownNodes) why[whyCount++] = "opaque_class_nodes_children_not_walked";
    if (nextChannel >= 0 || truncated || budget <= 0) why[whyCount++] = "more_pages_follow_use_next_cursor";
    if (cappedChildren) why[whyCount++] = "node_children_capped_by_reply_budget";
    if (onlySerial || channelOnly || skipCount || cursorChannel || cursorScope) why[whyCount++] = "filtered_or_continuation_page_by_request";
    fprintf(f, ",\"census_complete\":%s,\"census_incomplete_reasons\":[", jb(whyCount == 0));
    for (unsigned i = 0; i < whyCount; ++i) { if (i) fputc(',', f); js(f, why[i]); }
    fprintf(f, "],\"channel_level_opaque\":%u,\"children_capped_total\":%u", channelOpaque, cappedChildren);
    tailMembers(f, "\"scope_candidates\"");
    fputc('}', f);
}

// ── inspect_project_track_mixer_identity (root Audio tracks; 15 audio-track-mixer-identity.inc reply) ──
namespace wr { static int deviceRole(uintptr_t obj); } // defined with the track lifecycle reader
namespace mx {
struct MixJoin { bool provenField = false; int deviceRole = -1; uintptr_t node = 0, data = 0, iface = 0, primary = 0; unsigned matches = 0, hits = 0; char kind[128] = {}; const char* error = nullptr; };
// 16.0.5.174: W2e's 110 lane-owner observations, 30 independent PID/track
// pairs. All identify the same complete object through the existing track
// state member. These names are internal class/role, never displayed track names.
// Keep MTrack variants separate; other MTrack roles are not inferred.
static bool observedRole(const char* stateName, const char* role) {
    return (!strcmp(stateName,".?AVMInstrumentTrack@Steinberg@@") && !strcmp(role,"Synth")) ||
           (!strcmp(stateName,".?AVMAudioTrack@Steinberg@@") && !strcmp(role,"AudioChannel")) ||
           (!strcmp(stateName,".?AVMTrack@Steinberg@@") && (!strcmp(role,"FxChannel") || !strcmp(role,"OutputChannel")));
}
// test169a: field and independent lane observations agree for both
// MTrack -> VSTGroupChannel and MTrack -> VSTVCAChannel. The internal
// PDeviceNode role is distinct from the editable StringValue display name.
static bool deviceRegistration(int role,const char* cls,const char* kind) {
    if (role < 0) return false;
    if (role == 1) return !strcmp(cls,".?AVVSTGroupChannel@Steinberg@@") && !strcmp(kind,"GroupChannel");
    if (role == 7) return !strcmp(cls,".?AVVSTFxChannel@Steinberg@@") && !strcmp(kind,"FxChannel");
    if (role == 10) return !strcmp(cls,".?AVVSTVCAChannel@Steinberg@@") && !strcmp(kind,"VCAChannel");
    return (!strcmp(cls,".?AVVSTOutputChannel@Steinberg@@") && !strcmp(kind,"OutputChannel")) ||
           (!strcmp(cls,".?AVVSTInputChannel@Steinberg@@") && !strcmp(kind,"InputChannel"));
}
// A VCA can expose its fader, not an audio panner or a send. Bus
// registration uses the same channel classes as the normal mixer join.
static bool automationDevice279(const MixJoin& j, const char* cls, int sendIndex, bool pan) {
    return j.provenField && j.primary && deviceRegistration(j.deviceRole, cls, j.kind) &&
           (strcmp(j.kind, "VCAChannel") || (!pan && sendIndex < 0));
}
// Preserve the existing output join. Input has no pinned numerical role:
// require an independent, live channel owner on this very track as well.
static const char* registeredLaneIssue(const MixJoin& j,uintptr_t owner) {
    if (owner && j.primary && owner!=j.primary) return "lane_and_registered_track_channel_disagree";
    if (!owner && j.provenField && !strcmp(j.kind,"InputChannel")) return "input_track_lane_owner_unconfirmed";
    return nullptr;
}
static bool observedState(const char* name) {
    return !strcmp(name,".?AVMInstrumentTrack@Steinberg@@") || !strcmp(name,".?AVMAudioTrack@Steinberg@@") ||
           !strcmp(name,".?AVMTrack@Steinberg@@");
}
static bool observedTrackType(const char* eventName, const char* stateName) {
    return ((!strcmp(eventName,".?AVMInstrumentTrackEvent@Steinberg@@") || mr::layerEvent204(eventName)) && !strcmp(stateName,".?AVMInstrumentTrack@Steinberg@@")) ||
           (!strcmp(eventName,".?AVMAudioTrackEvent@Steinberg@@") && !strcmp(stateName,".?AVMAudioTrack@Steinberg@@")) ||
           (!strcmp(eventName,".?AVMDeviceTrackEvent@Steinberg@@") && !strcmp(stateName,".?AVMTrack@Steinberg@@"));
}
constexpr uint32_t kDeviceParent = 0x30; constexpr unsigned kMaxDeviceDepth = 16;   // r20-map/G-values off.parent
// One index per observation of an individual track or a batch. Rebuilt for the second observation as
// well. Avoid walking the entire mixer for each track, lane and device parent.
struct OwnerIndex {
    struct Link { uintptr_t key=0, channel=0; };
    Link channels[kMaxChildren], panners[kMaxChildren];
    unsigned n=0,p=0;

    static bool before(const Link& a,const Link& b) {return a.key<b.key;}
    static uintptr_t lookup(const Link* a, unsigned count, uintptr_t value, bool* many=nullptr) {
        if (!value) return 0;
        const Link* item=std::lower_bound(a,a+count,Link{value,0},before);
        if (item==a+count || item->key!=value) return 0;
        if (item+1<a+count && item[1].key==value) {
            if (many) *many=true;
            return 0;
        }
        return item->channel;
    }
    uintptr_t live(uintptr_t ch) const {return lookup(channels,n,ch);}
    void prepare(const MixRoot& r) {
        n=p=0; pannersRead=false;
        for (unsigned i=0;i<r.ch.count && i<kMaxChildren;++i) {
            const uintptr_t ch=childAt(r.ch,i);
            if (ch) channels[n++]={ch,ch};
        }
        std::sort(channels,channels+n,before);
    }
    // Panner lookups are lazy. A project without any automation need not
    // dereference unreferenced channel members just to display a track list.
    bool pannersRead=false;
    uintptr_t panner(uintptr_t device,bool* many) {
        if (!pannersRead) {
            for(unsigned i=0;i<n;++i) {
                const uintptr_t ch=channels[i].channel;
                uintptr_t a=0;
                if (classOf(ch)>=0 && rdv(ch+host16::mixer_values::off::kChannelPanner,a) && a)
                    panners[p++]={a,ch};
            }
            std::sort(panners,panners+p,before);
            pannersRead=true;
        }
        return lookup(panners,p,device,many);
    }
    // A transient duplicate is different from no evidence. Do not let a second
    // member, a parent lookup, or a registered track mask the ambiguity.
    uintptr_t owner(uintptr_t device, const char** why) {
        uintptr_t chosen=0;
        bool many=false;
        const auto accept=[&](uintptr_t ch) {
            if (!ch) return;
            if (chosen && ch!=chosen) many=true;
            chosen=ch;
        };
        for (const auto& member : host16::mixer_values::kChannelMembers) {
            if (member.offset>device) continue;
            const uintptr_t ch=lookup(channels,n,device-member.offset,&many);
            if (ch && classOf(ch)>=0) accept(ch);
        }
        const auto panChannel=panner(device,&many);
        accept(panChannel);
        // A panner is a device. Check a live channel named directly as its
        // parent too. Embedded scalar values have no general parent contract.
        if (panChannel && heapObject(device) &&
            vtIs(device,0,host16::mixer_values::kVtPanner0)) {
            uintptr_t parent=0;
            if (rdv(device+kDeviceParent,parent)) accept(lookup(channels,n,parent,&many));
        }
        accept(lookup(channels,n,device,&many));
        for (unsigned depth=0; !chosen && !many && device && depth<kMaxDeviceDepth; ++depth) {
            if (!heapObject(device) || !rdv(device+kDeviceParent,device)) return 0;
            accept(lookup(channels,n,device,&many));
        }
        if (many) { *why="ambiguous_mixer_device_channel"; return 0; }
        return chosen;
    }
};

static bool observedOwner(uintptr_t track,const MixRoot& r,MixJoin& out,const OwnerIndex* table=nullptr) {
    MixJoin j{}; j.node=track; j.hits=1;
    uintptr_t generic=0;
    if (!rdv(track+cg::kChildGenericInNode,generic)) return false;
    const auto* event=cg::childClassByGenericVtable(state.base,generic);
    if (!event || !event->rttiClass) return false;
    const auto* layer = mr::layerEvent204(event->rttiClass);
    if (layer) {
        const auto* row = cg::entry(layer->container);
        uintptr_t primary = 0;
        if (!row || !rdv(track,primary) || primary != state.base + row->vtableRva ||
            !rc::rttiIs(state.report.image,primary,layer->event,0,Reader{},nullptr)) {
            j.error="layer_track_event_type_mismatch"; out=j;
            return false;
        }
    }
    uintptr_t vt=0;
    if (!rdv(track+hm::kTrackData,j.data) || !heapObject(j.data) || !rdv(j.data,vt) || !vtableAddressOk(vt)) return false;
    const auto type=rc::rttiOfVtable(state.report.image,vt,Reader{});
    if (!type.ok || !observedState(type.name) || !observedTrackType(event->rttiClass,type.name)) return false;
    if (!rdv(j.data+hm::kAudioTrackChannel,j.iface) || !heapObject(j.iface) || !rdv(j.iface,vt) || !vtableAddressOk(vt)) return false;
    const auto v=rc::rttiOfVtable(state.report.image,vt,Reader{});
    if (!v.ok || v.thisOffset>j.iface) return false;
    j.primary=j.iface-v.thisOffset;
    if(table) {
        bool duplicate=false;
        if(!OwnerIndex::lookup(table->channels,table->n,j.primary,&duplicate)) {
            if (duplicate) { j.error="ambiguous_Mixer_channel_match"; out=j; }
            return false;
        }
        const int index=classOf(j.primary);
        if(index<0 || strcmp(hm::kNodeClasses[index].rtti,v.name)) return false;
        j.matches=1;
    } else for(unsigned i=0; i<r.ch.count; ++i) {
        const uintptr_t ch=childAt(r.ch,i);
        if (!ch || ch!=j.primary) continue;
        const int index=classOf(ch);
        if (index<0 || strcmp(hm::kNodeClasses[index].rtti,v.name)) return false;
        ++j.matches;
    }
    if(j.matches!=1) {
        if (j.matches>1) { j.error="ambiguous_Mixer_channel_match"; out=j; }
        return false;
    }
    static MixName name;
    if (!readName(j.primary,name)) return false;
    const bool device=!strcmp(type.name,".?AVMTrack@Steinberg@@");
    if (device) j.deviceRole=wr::deviceRole(track);  // MDeviceTrackEvent proved above
    if (name.truncated || !(device ? deviceRegistration(j.deviceRole,v.name,name.text)
                                    : layer ? (!strcmp(v.name,layer->channel) && !strcmp(name.text,layer->role))
                                    : observedRole(type.name,name.text))) {
        copyName(j.kind,sizeof(j.kind),name.text);
        j.error="registered_channel_role_disagrees_with_track_class"; out=j;
        return false;
    }
    copyName(j.kind,sizeof(j.kind),name.text);
    j.provenField=true;
    out=j;
    return true;
}

static uintptr_t seenTracks[kMaxTracks];
static void joinTrack(uintptr_t root, uintptr_t ref, const MixRoot& r, MixJoin& j) {
    rc::resetInPlace(j);
    const uintptr_t rootPrimary = root - cg::kRootInPrimary;
    uintptr_t list = 0, node = 0; unsigned seen = 0;
    if (!rdv(rootPrimary + cg::kTrackListInRootPrimary, list) || !heapObject(list) || !rdv(list + cg::kListHead, node)) { j.error = "track_list_unreadable"; return; }
    const calls::CallTarget* cls = nullptr;
    while (node) {
        if (seen >= kMaxTracks) { j.error = "track_list_longer_than_bound"; return; }
        for (unsigned i = 0; i < seen; ++i) if (seenTracks[i] == node) { j.error = "track_list_cycle"; return; }
        seenTracks[seen++] = node;
        uintptr_t next = 0, gvt = 0;
        if (!heapObject(node) || !rdv(node + cg::kNodeNext, next) || !rdv(node + cg::kChildGenericInNode, gvt)) { j.error = "track_list_node_unreadable"; return; }
        if (node + cg::kChildGenericInNode == ref) { ++j.hits; j.node = node; cls = cg::childClassByGenericVtable(state.base, gvt); }   // compared, never read
        node = next;
    }
    if (j.hits != 1) { j.error = j.hits ? "duplicate_project_track_identity" : "track_ref_not_in_root_tracks(folder_children_unavailable_on_build)"; return; }
    const char* why = nullptr; uintptr_t gvt = 0;
    if (!cls || !rdv(j.node + cg::kChildGenericInNode, gvt) || !rc::rttiIs(state.report.image, gvt, cls->rttiClass, 32, Reader{}, &why)) { j.error = "track_type_unverified"; return; }
    const auto* layer=mr::layerEvent204(cls->rttiClass);
    const bool instrument=layer || !strcmp(cls->rttiClass,".?AVMInstrumentTrackEvent@Steinberg@@");
    if (instrument || !strcmp(cls->rttiClass,".?AVMDeviceTrackEvent@Steinberg@@")) {
        MixJoin candidate{};
        if (observedOwner(j.node,r,candidate) &&
            (instrument ? !strcmp(candidate.kind,layer ? layer->role : "Synth") : candidate.deviceRole>=0)) {
            j=candidate; return;
        }
        if (candidate.error) {j=candidate; return;}
        if (instrument) { j.error="instrument_track_join_unavailable_on_build"; return; }
    }
    if (strcmp(cls->rttiClass, ".?AVMAudioTrackEvent@Steinberg@@")) { j.error = "track_is_not_an_Audio_track"; return; }
    uintptr_t dvt = 0;
    if (!rdv(j.node + hm::kTrackData, j.data) || !heapObject(j.data) || !rdv(j.data, dvt) || dvt != state.base + hm::kAudioTrackVt) { j.error = "named_MAudioTrack_state_required"; return; }
    if (!rdv(j.data + hm::kAudioTrackChannel, j.iface) || !j.iface) { j.error = "owned_channel_unavailable"; return; }
    uintptr_t ivt = 0;
    if (!heapObject(j.iface) || !rdv(j.iface, ivt) || !vtableAddressOk(ivt)) { j.error = "owned_channel_interface_unreadable"; return; }
    const auto v = rc::rttiOfVtable(state.report.image, ivt, Reader{});
    if (!v.ok || v.thisOffset > j.iface) { j.error = "owned_channel_class_unreadable"; return; }
    j.primary = j.iface - v.thisOffset;   // the complete object (RTTI locator offset)
    for (unsigned i = 0; i < r.ch.count; ++i) {
        const uintptr_t ch = childAt(r.ch, i);
        if (ch != j.primary) continue;
        const int c = classOf(ch);
        if (c < 0 || strcmp(hm::kNodeClasses[c].rtti, v.name)) continue;
        ++j.matches;
    }
    if (j.matches != 1) { j.error = j.matches ? "ambiguous_Mixer_channel_match" : "owned_channel_not_a_current_Mixer_channel"; return; }
    static MixName nm;
    if (!readName(j.primary, nm)) { j.error = "channel_kind_unreadable"; return; }
    copyName(j.kind, sizeof(j.kind), nm.text);
    if (!observedRole(".?AVMAudioTrack@Steinberg@@",nm.text))
        j.error="registered_channel_role_disagrees_with_track_class";
}
}  // namespace mx

namespace mx {
#include "host16_track_channel.inc"
#include "host16_project_channel_map.inc"
}  // namespace mx

// The one-lane read (host16_automation_read.inc, above this file) asks here for the slot of a send lane.
static uintptr_t automationSendSlot(uintptr_t root, uintptr_t ref, const au::Snapshot& s, const au::TrackRow& t, int index, const char** why) { return mx::laneDeviceOf(root, ref, s, t, index, why); }
static bool automationSendOwner(uintptr_t slot, const au::LaneRow& L) { return mx::ownsSendLane(slot, L); }

// No laneJoin or other recursive automation capture here. The same stable
// snapshot, one live mixer index, and the role registered on this track.
// The first lane has no independent lane owner yet.
static const char* resolveChannel201(const au::Snapshot& s, const au::TrackRow& t, int sendIndex,
                                     bool pan, host16_automation_write_core::FolderChannel& route, bool& mismatch201, bool mute298) {
    namespace hv201 = host16::mixer_values;
    const char* why = nullptr;
    auto resolve = [&] {
        NativeRegionCacheScope regions;
        mx::resetRequest();
        if (!mx::pinsOk()) { mx::setMismatch(mx::pinFailure); return; }
        static mx::MixRoot mixer201;
        mx::findRoot(mixer201);
        if (mixer201.error) { why = mixer201.error; return; }
        static mx::OwnerIndex table201;
        table201.prepare(mixer201);
        mx::MixJoin joined201{};
        if (!mx::observedOwner(t.track, mixer201, joined201, &table201) ||
                !joined201.provenField || !joined201.primary) {
            why = joined201.error ? joined201.error : "automation_folder_registered_channel_required";
            return;
        }
        const int cls201 = mx::classOf(joined201.primary);
        const char* type201 = cls201 >= 0 ? mx::hm::kNodeClasses[cls201].rtti : "";
        const auto* sampler291 = au::layerTrack298(t.cls, au::confirm())
            ? mr::layerEvent204(au::ap::kTrackNodeClasses[t.cls].rtti) : nullptr;
        const bool supported201 = sampler291
            ? (!strcmp(joined201.kind, sampler291->role) && !strcmp(type201, sampler291->channel))
            : au::deviceTrackRead(t.cls)
            ? mx::automationDevice279(joined201, type201, sendIndex, pan)
            : au::instrumentTrack(t.cls)
                ? (!strcmp(joined201.kind, "Synth") && !strcmp(type201, ".?AVVstInstrumentChannel@Steinberg@@"))
                : (!strcmp(joined201.kind, "AudioChannel") && !strcmp(type201, ".?AVVSTAudioChannel@Steinberg@@"));
        if (!supported201) { why = "automation_folder_channel_role_not_supported"; return; }
        const uintptr_t known201 = mx::laneChannel(s, t, mixer201, &why, &table201, pan);
        if (why) return;
        if (const char* issue279 = mx::registeredLaneIssue(joined201, known201)) {
            why = issue279; return;
        }
        const uintptr_t channel201 = joined201.primary;
        const uintptr_t device201 = sendIndex >= 0 ? mx::sendSlot(channel201, sendIndex, &why)
            : pan ? mx::pannerOf(channel201, &why)
                  : channel201 + hv201::kChannelMembers[mute298 ? hv201::cmMute : hv201::cmVolume].offset;
        if (why || !device201) return;
        if (!strcmp(joined201.kind, "VCAChannel")) {
            // As in the mixer, use this member only if it is the exact bound
            // volume or mute control of the live VCA. No VCA owner function is called.
            uint32_t flags279 = 0;
            why = mx::memberHead(device201, hv201::kChannelMembers[mute298 ? hv201::cmMute : hv201::cmVolume], channel201, false, flags279);
            if (why) return;
        }
        if (pan && table201.owner(device201, &why) != channel201) {
            if (!why) why = "automation_folder_panner_not_on_current_channel";
            return;
        }
        route = {t.track, channel201, device201};
        if ((t.nested || sampler291 || host16_automation_structure::scopedDevice202()) && (pan || sendIndex >= 0)) {
            route.slot202 = pan ? -1 : sendIndex;
            if (!pan) {
                const auto& def202 = hv201::kSendMembers[hv201::smOutputBus];
                const uintptr_t bus202 = device201 + def202.offset;
                uint32_t flags202 = 0;
                if (mx::memberHead(bus202, def202, device201, false, flags202) ||
                    !rdv(bus202 + hv201::off::kBusId, route.destination202)) {
                    why = "automation_send_destination_unconfirmed";
                    return;
                }
            }
        }
    };
    if (!H16_GUARD(resolve, "host16_channel_automation_folder_owner")) return "read_chain_guarded_read_fault";
    if (mx::mismatch) { mismatch201 = true; return mx::mismatchWhy ? mx::mismatchWhy : "automation_folder_mixer_pin_mismatch"; }
    return why ? why : route.track ? nullptr : "automation_folder_registered_channel_required";
}


static void opTrackLaneOwners(FILE* f, uintptr_t root, uintptr_t ref, uint64_t observed) {   // observation only, memory reads
    using namespace mx;
    static Registry g; RegistrySignature sig;
    if (!begin(f, g, sig)) return;
    if (g.activeRoot != root) { mixError(f, "fresh_active_project_required"); return; }
    static MixRoot r; static MixJoin j; static TrackField field; const char* why = nullptr; const char* error = nullptr; unsigned rows = 0, total = 0;
    bReset();
    const bool joined = laneJoin(g, ref, r, j, field, &why);
    const au::Snapshot& s = au::snaps[0];
    auto body = [&] {
        NativeRegionCacheScope regions; resetRequest();
        if (!pinsOk()) { error = pinFailure; return; }
        findRoot(r); if (r.error) { error = r.error; return; }
        if (!field.walked) { error = why ? why : "track_lanes_unavailable"; return; }
        total = s.tracks[0].laneCount; rows = laneOwners(s, s.tracks[0], r);
    };
    const bool guarded = H16_GUARD(body, "host16_read_chain_track_lane_owners");
    if (!finish(f, guarded, error, sig, "project_list_changed_during_mixer_join")) return;
    // What the ticket stands for: this track, its channel and the owner of every lane.
    host16_automation_write_core::Fnv h; h.add(root); h.add(ref); h.add(j.primary); h.add(total);
    for (unsigned i = 0; i < rows; ++i) { h.add(ownerRows[i].lane); h.add(ownerRows[i].device); h.add(ownerRows[i].channel); h.add(ownerRows[i].key); }
    auto& seen = host16_automation_structure::session(); const uint64_t ticket = joined && rows == total ? (h.h ? h.h : 1) : 0;
    if (observed) {
        if (!ticket || ticket != observed || !seen.knows(ticket)) { mixError(f, "observation_ticket_is_not_current(repeat_the_request_without_it)"); return; }
        seen.on.trackJoin = true;
        if (field.matches || field.itself) seen.admitField(field.vt, field.itself);
    } else seen.issue(ticket);
    fprintf(f, "\"ok\":true,\"read_only\":true,\"track_ref\":\"%llx\",\"channel_named\":%s,\"why\":", static_cast<unsigned long long>(ref), jb(joined)); js(f, joined ? nullptr : why);
    fprintf(f, ",\"channel_ref\":\"%llx\",\"channel_kind\":", static_cast<unsigned long long>(j.primary)); js(f, joined ? j.kind : nullptr);
    fputs(",\"track_state_field\":{\"class\":", f); js(f, field.cls[0] ? field.cls : nullptr);
    fprintf(f, ",\"object_read\":%s,\"names_the_same_channel\":%s,\"is_the_channel\":%s},\"lanes_total\":%u,\"lanes\":[", jb(field.read), jb(field.matches), jb(field.itself), total);
    for (unsigned i = 0; i < rows; ++i) {
        const OwnerRow& o = ownerRows[i];
        fprintf(f, "%s{\"lane\":\"%llx\",\"native_key\":%u,\"device\":\"%llx\",\"device_class\":", i ? "," : "", static_cast<unsigned long long>(o.lane), o.key, static_cast<unsigned long long>(o.device)); js(f, o.cls);
        fprintf(f, ",\"channel_ref\":\"%llx\",\"devices_below_channel\":%u,\"identifier\":", static_cast<unsigned long long>(o.channel), o.depth); js(f, o.named ? o.path : nullptr);
        fprintf(f, ",\"unique_under_each_parent\":%s}", jb(o.unique));
    }
    fprintf(f, "],\"admitted\":%s,\"ticket\":", jb(host16_automation_structure::now().trackJoin)); if (ticket) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(ticket)); else fputs("null", f);
    fputs(",\"native_edit_calls\":0}", f);
}

static void opTrackMixerIdentity(FILE* f, const char* op) {
    using namespace mx;
    const size_t n = host_profile::operationNameLength(op);
    const char* arg = op[n] == ':' ? op + n + 1 : nullptr;
    unsigned pid = 0; unsigned long long root = 0, ref = 0; int used = 0; char canonical[192] = {};
    if (arg && sscanf_s(arg,"expected_pid=%u:expected_root=%llx:all_tracks=1%n",&pid,&root,&used)==2 && used &&
            !arg[used] && root && pid==GetCurrentProcessId()) {
        snprintf(canonical,sizeof(canonical),"expected_pid=%u:expected_root=%llx:all_tracks=1",pid,root);
        if (strcmp(arg,canonical)) {mixError(f,"canonical_track_map_scope_required");return;}
        opTrackMap(f,static_cast<uintptr_t>(root));return;
    }
    used=0;
    const bool parsed = arg && sscanf_s(arg, "expected_pid=%u:expected_root=%llx:track_ref=%llx%n", &pid, &root, &ref, &used) == 3 && used;
    if (parsed && !strcmp(arg + used, ":lane_owner=1") && pid == GetCurrentProcessId() && root && ref) { opTrackLaneOwners(f, static_cast<uintptr_t>(root), static_cast<uintptr_t>(ref), 0); return; }
    unsigned long long observed = 0; int more = 0;
    if (parsed && sscanf_s(arg + used, ":lane_owner=1:observed=%llx%n", &observed, &more) == 1 && more && !arg[used + more] && observed && pid == GetCurrentProcessId() && root && ref) {
        opTrackLaneOwners(f, static_cast<uintptr_t>(root), static_cast<uintptr_t>(ref), observed); return;
    }
    if (!parsed || arg[used] || !pid || !root || !ref ||
        pid != GetCurrentProcessId()) { mixError(f, "fresh_audio_track_Mixer_identity_scope_required"); return; }
    snprintf(canonical, sizeof(canonical), "expected_pid=%u:expected_root=%llx:track_ref=%llx", pid, root, ref);
    if (strcmp(arg, canonical)) { mixError(f, "canonical_audio_track_Mixer_identity_scope_required"); return; }
    static Registry g, g2; RegistrySignature sig;
    if (!begin(f, g, sig)) return;
    if (g.activeRoot != static_cast<uintptr_t>(root)) { mixError(f, "fresh_active_project_required"); return; }
    const char* error = nullptr; static MixRoot r; static MixJoin a, b;
    auto body = [&] {
        NativeRegionCacheScope regions;
        resetRequest();
        if (!pinsOk()) { error = pinFailure; setMismatch(pinFailure); return; }
        findRoot(r); if (r.error) { error = r.error; return; }
        joinTrack(g.activeRoot, static_cast<uintptr_t>(ref), r, a); if (a.error) { error = a.error; return; }
        if ((error=ownerPins()) || (error=ownerResult(ownerCheck(a,r,g.activeRoot-cg::kRootInPrimary,false)))) return;
        findRoot(r); if (r.error) { error = r.error; return; }
        joinTrack(g.activeRoot, static_cast<uintptr_t>(ref), r, b); if (b.error) { error = b.error; return; }
        if ((error=ownerResult(ownerCheck(b,r,g.activeRoot-cg::kRootInPrimary,false)))) return;
    };
    bReset();
    const bool guarded = H16_GUARD(body, "host16_read_chain_mixer_track_join");
    // Any other track class (instrument, FX, group, ...) and tracks inside folders: the channel its own automation lanes name.
    static TrackField field; const char* laneWhy = nullptr; bool byLane = false;
    unsigned nestedIndex = 0;
    if (guarded && error && joinNeedsLane(error)) {
        const bool legacy = host16_automation_structure::now().trackJoin;
        // A folder child does not occur in the root list. Only use the compiled role proof
        // on this route if two independent scoped readings agree. Legacy observation can
        // still establish another role. Never silently contradict a real automation owner.
        const bool nested = !strncmp(error,"track_ref_not_in_root_tracks",28);
        if (nested || legacy) {
            bool found=laneJoin(g,static_cast<uintptr_t>(ref),r,b,field,&laneWhy,true);
            if (found && (b.provenField || legacy)) {
                static TrackField again;
                if (!laneJoin(g,static_cast<uintptr_t>(ref),r,a,again,&laneWhy,true) || !sameJoin(a,b))
                    error="mixer_track_owner_changed";
                else {byLane=!b.provenField; nestedIndex=again.nestedIndex; error=nullptr;}
            } else if (legacy || (laneWhy && (!strcmp(laneWhy,"registered_channel_role_disagrees_with_track_class") ||
                        !strcmp(laneWhy,"lane_and_registered_track_channel_disagree") ||
                        !strcmp(laneWhy,"input_track_lane_owner_unconfirmed") ||
                        !strcmp(laneWhy,"ambiguous_Mixer_channel_match") ||
                        !strcmp(laneWhy,"ambiguous_mixer_device_channel") ||
                        !strcmp(laneWhy,"track_lanes_name_two_mixer_channels"))))
                error=laneWhy ? laneWhy : "track_lanes_unavailable";
        }
    }
    if (!finish(f, guarded, error, sig, "project_list_changed_during_mixer_join")) return;
    const bool stable = a.provenField == b.provenField && a.deviceRole == b.deviceRole && a.node == b.node && a.data == b.data && a.iface == b.iface && a.primary == b.primary && a.matches == b.matches &&
                        !strcmp(a.kind, b.kind) && guardedRegistry(g2) && g2.activeRoot == g.activeRoot;
    if (!stable) { mixError(f, "audio_track_Mixer_join_changed_no_role_claim"); return; }
    const unsigned serial = serialFor(b.primary);
    if (!serial) { mixError(f, "audio_Mixer_handle_unavailable"); return; }
    fprintf(f, "\"channel_track_id\":\"%llx-%u\",\"channel_session_epoch\":\"%llx\",\"channel_serial\":%u,\"registered_channel_identity_ref\":\"%llx\",\"channel_handle_verified\":false,",
            epoch, serial, epoch, serial, static_cast<unsigned long long>(b.primary));
    fprintf(f, "\"ok\":true,\"read_only\":true,\"expected_pid\":%u,\"active_root\":\"%llx\",\"track_ref\":\"%llx\",\"track_primary_ref\":\"%llx\",\"track_state_ref\":\"%llx\","
               "\"owned_channel_ref\":\"%llx\",\"channel_canonical_ref\":\"%llx\",\"Mixer_channel_ref\":\"%llx\",\"canonical_Mixer_match_count\":%u,"
               "\"two_track_channel_snapshots_stable\":true,\"formal_track_tree_unchanged\":true,\"same_project_and_history_verified\":false,\"channel_kind\":",
            pid, root, ref, static_cast<unsigned long long>(b.node), static_cast<unsigned long long>(b.data), static_cast<unsigned long long>(b.iface),
            static_cast<unsigned long long>(b.primary), static_cast<unsigned long long>(b.primary + hm::kNodeIface72), b.matches);
    js(f, b.kind);
    emitMixTrackPath(f, nestedIndex ? &tr::snaps[0] : nullptr, nestedIndex, root, b.node);
    fprintf(f, ",\"is_exact_Audio_track\":%s,\"join_is_native_identity\":true,\"name_join_used\":false,\"native_edit_calls\":0", jb(!strcmp(b.kind, "AudioChannel")));
    if (b.provenField) fputs(",\"join_proof\":\"registered_channel_from_track_state\"", f);
    if (byLane) {
        fputs(",\"join_proof\":\"automation_lane_owner\",\"track_state_field\":{\"class\":", f); js(f, field.cls[0] ? field.cls : nullptr);
        fprintf(f, ",\"object_read\":%s,\"names_the_same_channel\":%s,\"is_the_channel\":%s}", jb(field.read), jb(field.matches), jb(field.itself));
    }
    fputs(",\"canonical_ref_kind\":\"complete_object_by_rtti_locator(15: QueryInterface FUnknown)\",\"channel_handle_retained\":false", f);
    tailMembers(f, b.provenField || byLane ? "\"project_history_idle_check\"" :
                      "\"project_history_idle_check\",\"instrument_track_join\",\"folder_child_tracks\"");
    fputc('}', f);
}

// ── refusals with the named reason (host16/host16_mixer_ops.hpp) ──
static void opMixerUnavailable(FILE* f, const char* op, size_t n, const char* reason) {
    fputs("\"ok\":false,\"error\":\"unavailable_on_build\",\"operation\":\"", f);
    fwrite(op, 1, n, f);
    fputs("\",\"reason\":", f); js(f, reason);
    fputs(",\"executed\":false,\"read_only\":true,\"host_calls_this_request\":0,\"host_verified_on_build\":false}", f);
}

// ── report-only pass: the mixer call targets on the live mixer root and Channels node (approves the cross-check) ──
static void invalidateMixerCheck() { mx::approval = false; }
static bool mixerReportTargets(FILE* f, bool& comma) {
    using namespace mx;
    approval = false;
    if (!state.report.passed) return false;
    static MixRoot r; bool found = false;
    struct Row { const calls::CallTarget* e; uintptr_t object; const char* role; };
    static Row rows[6]; unsigned count = 0;
    auto find = [&] {
        NativeRegionCacheScope regions;
        resetRequest();
        if (!pinsOk()) return;
        findRoot(r);
        if (r.error) return;
        found = true;
        const uintptr_t nodes[2] = {r.mixer, r.channels};
        for (uintptr_t p : nodes) {
            const int c = classOf(p); if (c < 0) { found = false; return; }
            rows[count++] = {hm::callTarget(hm::kNodeClasses[c].rtti, 72), p + hm::kNodeIface72, p == r.mixer ? "mixer_root_node72" : "channels_node72"};
            rows[count++] = {hm::callTarget(hm::kNodeClasses[c].rtti, 0), p, p == r.mixer ? "mixer_root_primary" : "channels_node_primary"};
            uintptr_t arr = 0; if (rdv(p + hm::kChildren, arr) && arr) rows[count++] = {hm::arrayCountTarget(), arr, "live_children_array"};
        }
    };
    if (!H16_GUARD(find, "host16_read_chain_mixer_report") || !found) return false;
    bool all = count > 0;
    for (unsigned i = 0; i < count; ++i) {
        const Row& w = rows[i];
        cg::GateResult g;
        auto body = [&] { NativeRegionCacheScope regions; g = cg::check(state.report.image, state.base, w.object, w.e, w.e && w.e->role == calls::Role::Call, Reader{}); };
        if (!H16_GUARD(body, "host16_read_chain_mixer_report_gate")) { rc::resetInPlace(g); g.why = "read_chain_guarded_read_fault"; }
        all = all && g.ok;
        if (comma) fputc(',', f); comma = true;
        fputs("{\"id\":", f); js(f, w.e ? w.e->id : "mixer.unknown"); fputs(",\"role\":", f); js(f, w.e ? cg::roleName(w.e->role) : nullptr);
        fputs(",\"object\":", f); jaddr(f, w.object); fputs(",\"object_source\":", f); js(f, w.role);
        fputs(",\"object_class\":", f); js(f, g.seen.rttiOk ? g.seen.rtti : nullptr); fprintf(f, ",\"object_this_offset\":%u", g.seen.rttiOffset);
        fputs(",\"expected_class\":", f); js(f, w.e ? w.e->rttiClass : nullptr);
        fprintf(f, ",\"slot\":%u,\"target_rva\":", w.e ? w.e->slot : 0); jhex(f, rvaOf(g.seen.target)); fputs(",\"expected_target_rva\":", f); jhex(f, w.e ? w.e->targetRva : 0);
        fprintf(f, ",\"class_ok\":%s,\"vtable_ok\":%s,\"slot_ok\":%s,\"pin_ok\":%s,\"body_digest_ok\":%s,\"gate_ok\":%s,\"why\":",
                jb(g.classOk), jb(g.vtableOk), jb(g.slotOk), jb(g.pinOk), jb(g.bodyOk), jb(g.ok));
        js(f, g.why); fputs(",\"group\":\"mixer_cross_check(level>=2)\"}", f);
    }
    if (all) { approval = true; approvalMs = nowMs(); approvalDrops = state.drops; }
    return all;
}
