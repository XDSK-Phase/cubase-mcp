// R14-A (2026-12-21): the Cubase 16 TIME BASE read -- tempo track and signature track, memory only, zero host calls.
// Included by host16_read_chain.inc INSIDE namespace host16_read_chain (it uses rd / rdv / state / regionClass /
// objectAddressOk / rc::rttiIs from there); the pure arithmetic is host16/host16_timebase_core.hpp and the RVAs /
// offsets / pins are host16/host16_timebase_profile.hpp (both included at file scope by host16_read_chain.inc).
//
// Users: read_midi_parts (bbt / seconds / length_seconds, b: and s: range filters), the transport's pre/post-roll in
// tempo-track mode (readRollKind0), and the two 15 operations inspect_tempo_map / inspect_time_grid (plain forms).
//
// Rules (constraints of the R14-A task):
//   * memory only: nothing of the host is called. The arithmetic is the replica; log / exp / floor are the HOST'S OWN
//     ucrtbase imports, taken from its IAT only after each slot equals GetProcAddress(ucrtbase, name) (pure functions
//     of the C runtime, not host code; no host object is touched by them).
//   * every pointer validated before use: alignment, committed private RW memory (spans checked region by region),
//     the exact vtable(s) at each interface offset AND the RTTI of each vtable, container bounds (count 1..4096, data
//     array span), list links (next / previous / owner, head / tail), walks bounded, cycles named.
//   * torn reads: the whole tempo (signature) structure is snapshotted twice; a difference is retried once, then
//     refused (tempo_map_changing / signature_list_changing). Nothing is latched for a refusal of this file.
//   * the replica's seconds are used ONLY when (a) fixed tempo: the host's fast branch is pure arithmetic of two fields;
//     or (b) tempo-track mode: the host's cumulative-seconds cache is VALID (bit 0x200 of [C+0x50]) and the replica
//     reproduces every cached double bit for bit (tempo_map_replica_host_cache_confirmed); or (c) the cache is not
//     valid (the host would recompute it with this same arithmetic before converting: tempo_map_replica_bridge_recomputed).
//     A valid cache the replica does not reproduce -> tempo_map_cache_mismatch: no seconds at all.
//   * code pins: every host function whose arithmetic is restated and every accessor whose field is read is checked in
//     the LIVE image (slot targets, short byte pins, whole-body FNV-1a 64 digests, the double constants) per request.
namespace tbr {
namespace tb = host16_timebase;
namespace tp = host16_timebase_profile;

constexpr uint32_t kTempoWindow = 0x68;   // MTempoEvent: the whole object (sized delete 104)
constexpr uint32_t kSigWindow = 0x60;     // MTimeSignatureEvent: the whole object (sized delete 96)
constexpr uint32_t kTrackWindow = 0x1c0;  // the owner up to and including the fixed flag (+0x1bc)

// ── pins (per request) ──
static const char* pinFailed = nullptr;   // the id of the first pin that did not hold (static string from the profile)
static unsigned pinsChecked = 0;
static unsigned long long fnv(const unsigned char* b, size_t n) { unsigned long long h = 0xcbf29ce484222325ull; for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 0x100000001b3ull; } return h; }

static bool inCode(uintptr_t rva, size_t n) {
    return rc::imageClass(state.report.image, state.base + rva) == rc::AddressClass::ImageCode && rc::imageClass(state.report.image, state.base + rva + n - 1) == rc::AddressClass::ImageCode;
}
static unsigned char bodyBuffer[1024];   // static: the largest pinned body is 1007 bytes
static bool pinsOk() {
    pinFailed = nullptr; pinsChecked = 0;
    for (const auto& p : tp::kSlotPins) {
        uintptr_t t = 0; ++pinsChecked;
        if (rc::imageClass(state.report.image, state.base + p.vtable + 8ull * p.slot) != rc::AddressClass::ImageReadOnly ||
            !rdv(state.base + p.vtable + 8ull * p.slot, t) || t != state.base + p.target) { pinFailed = p.id; return false; }
    }
    for (const auto& p : tp::kBytePins) {
        unsigned char want[32] = {}, have[32] = {}; size_t n = 0; ++pinsChecked;
        if (!::compat16::length(p.hex, sizeof(want), n) || !inCode(p.rva, n) || !rd(state.base + p.rva, have, n) || !::compat16::matches(p.hex, have, n)) { pinFailed = p.id; return false; }
    }
    for (const auto& p : tp::kBodyPins) {
        ++pinsChecked;
        if (p.length > sizeof(bodyBuffer) || !inCode(p.rva, p.length) || !rd(state.base + p.rva, bodyBuffer, p.length) || fnv(bodyBuffer, p.length) != p.fnv) { pinFailed = p.id; return false; }
    }
    for (const auto& p : tp::kConstPins) {
        double v = 0; ++pinsChecked;
        if (rc::imageClass(state.report.image, state.base + p.rva) != rc::AddressClass::ImageReadOnly || !rdv(state.base + p.rva, v) || !tb::sameBits(v, p.value)) { pinFailed = p.id; return false; }
    }
    return true;
}
// The host's log / exp / floor: its IAT slots (pinned thunks jmp [slot]) must hold exactly ucrtbase's exports.
static bool hostMath(tb::MathFns& m, const char** why) {
    m = tb::MathFns{};
    const HMODULE u = GetModuleHandleW(L"ucrtbase.dll");
    if (!u) { *why = "tempo_math_import_unverified_ucrtbase_not_loaded"; return false; }
    const uintptr_t iat[3] = {tp::kIatLog, tp::kIatExp, tp::kIatFloor};
    const char* const names[3] = {"log", "exp", "floor"};
    uintptr_t v[3] = {};
    for (int i = 0; i < 3; ++i) {
        const FARPROC want = GetProcAddress(u, names[i]);
        if (rc::imageClass(state.report.image, state.base + iat[i]) == rc::AddressClass::OutsideImage || !rdv(state.base + iat[i], v[i]) || !want ||
            v[i] != reinterpret_cast<uintptr_t>(want)) { *why = "tempo_math_import_unverified"; return false; }
    }
    m.log = reinterpret_cast<double (*)(double)>(v[0]); m.exp = reinterpret_cast<double (*)(double)>(v[1]); m.floor = reinterpret_cast<double (*)(double)>(v[2]);
    return true;
}

// ── object checks ──
struct Verdict { uintptr_t vt = 0; const char* cls = nullptr; uint32_t off = 0; bool ok = false; };
static Verdict verdicts[40]; static unsigned verdictCount = 0;
static void resetVerdicts() { verdictCount = 0; }
// [object + at] is exactly base + rva AND that vtable's RTTI is (cls, off) -- one RTTI read per vtable per request.
static bool vtExact(uintptr_t object, uint32_t at, uintptr_t rva, const char* cls, uint32_t off) {
    uintptr_t vt = 0;
    if (!rdv(object + at, vt) || vt != state.base + rva) return false;
    for (unsigned i = 0; i < verdictCount && i < 40; ++i) if (verdicts[i].vt == vt && verdicts[i].cls == cls && verdicts[i].off == off) return verdicts[i].ok;
    const char* why = nullptr;
    const bool ok = vtableAddressOk(vt) && rc::rttiIs(state.report.image, vt, cls, off, Reader{}, &why);
    if (verdictCount < 40) { verdicts[verdictCount].vt = vt; verdicts[verdictCount].cls = cls; verdicts[verdictCount].off = off; verdicts[verdictCount].ok = ok; ++verdictCount; }
    return ok;
}
// [a, a + bytes) aligned, outside the image, committed, readable and writable private memory, region by region (bounded).
static bool heapSpan(uintptr_t a, size_t bytes) {
    if (!a || (a & 7) || !bytes || a + bytes < a || rc::imageClass(state.report.image, a) != rc::AddressClass::OutsideImage) return false;
    uintptr_t p = a; const uintptr_t end = a + bytes;
    for (unsigned guard = 0; p < end && guard < 16; ++guard) {
        MEMORY_BASIC_INFORMATION m{};
        if (!countedVirtualQuery(reinterpret_cast<const void*>(p), &m) || m.State != MEM_COMMIT || (m.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        const DWORD prot = m.Protect & 0xff;
        if (m.Type != MEM_PRIVATE || !(prot == PAGE_READWRITE || prot == PAGE_WRITECOPY)) return false;
        const uintptr_t next = reinterpret_cast<uintptr_t>(m.BaseAddress) + m.RegionSize;
        if (next <= p) return false;
        p = next;
    }
    return p >= end;
}
static bool rootOk(uintptr_t root) {
    return root && objectAddressOk(root) && vtExact(root, 0, tp::kRootVt, tp::kRoot, tp::kRootThisOffset);
}

// ── the tempo track: snapshot (raw words only; validated) ──
struct TempoSnap {
    const char* ownerWhy = "not_read";   // nothing of the owner usable
    const char* nodesWhy = "not_read";   // the owner is usable (fixed flag / bpm) but the node collection is not
    uintptr_t root = 0, track = 0, node = 0, data = 0;
    unsigned char trackWords[kTrackWindow] = {};   // the owner from 0 to +0x1bf (vtables, [T+0x58], bpm, flag)
    uint32_t nodeFlags = 0; uintptr_t nodeVt = 0, arrayVt = 0; int32_t count = 0;
    unsigned n = 0;
    uintptr_t ev[tp::kMaxTempoEvents] = {};   // stack-bound: static object; every index < n, and n <= tp::kMaxTempoEvents is refused above it in takeTempo (count 1..4096)
    unsigned char win[tp::kMaxTempoEvents][kTempoWindow] = {};   // stack-bound: as ev (index < n <= tp::kMaxTempoEvents)
};
static TempoSnap tsA, tsB;   // static: ~0.9 MB together, never on the host thread's stack
// No time limit, as 15: both lists have a count bound.
template <class T> static T word(const unsigned char* w, size_t off) { T v{}; memcpy(&v, w + off, sizeof(v)); return v; }
static bool sameTempo(const TempoSnap& a, const TempoSnap& b) {
    if (a.ownerWhy != b.ownerWhy || a.nodesWhy != b.nodesWhy || a.root != b.root || a.track != b.track || a.node != b.node || a.data != b.data ||
        memcmp(a.trackWords, b.trackWords, sizeof(a.trackWords)) || a.nodeFlags != b.nodeFlags || a.nodeVt != b.nodeVt || a.arrayVt != b.arrayVt ||
        a.count != b.count || a.n != b.n) return false;
    const unsigned n = a.n < tp::kMaxTempoEvents ? a.n : tp::kMaxTempoEvents;
    return !memcmp(a.ev, b.ev, n * sizeof(a.ev[0])) && !memcmp(a.win, b.win, n * sizeof(a.win[0]));
}
static void takeTempo(uintptr_t root, TempoSnap& s) {
    s.ownerWhy = "not_read"; s.nodesWhy = "not_read"; s.root = root; s.track = s.node = s.data = 0; s.n = 0; s.count = 0; s.nodeFlags = 0; s.nodeVt = s.arrayVt = 0;
    memset(s.trackWords, 0, sizeof(s.trackWords));
    if (!rootOk(root)) { s.ownerWhy = "active_root_not_a_validated_MRoot"; return; }
    if (!rdv(root + tp::kTempoInRoot, s.track)) { s.ownerWhy = "tempo_track_unreadable"; return; }
    if (!heapSpan(s.track, 0x1c0)) { s.ownerWhy = s.track ? "tempo_track_not_a_validated_object" : "tempo_track_absent"; return; }
    if (!vtExact(s.track, 0, tp::kTempoTrackVt0, tp::kTempoTrack, 0) || !vtExact(s.track, 0x20, tp::kTempoTrackVt20, tp::kTempoTrack, 0x20) ||
        !vtExact(s.track, 0x40, tp::kTempoTrackVt40, tp::kTempoTrack, 0x40) || !vtExact(s.track, tp::kMapInTrack, tp::kTempoTrackVtMap, tp::kTempoTrack, tp::kMapInTrack) ||
        !vtExact(s.track, tp::kMap2InTrack, tp::kTempoTrackVtMap2, tp::kTempoTrack, tp::kMap2InTrack)) { s.ownerWhy = "tempo_track_identity_mismatch_vtable_or_rtti"; return; }
    if (!rd(s.track, s.trackWords, sizeof(s.trackWords))) { s.ownerWhy = "tempo_track_unreadable"; return; }
    s.ownerWhy = nullptr;
    // the collection C = [T + 0x58] (MTempoTrackNode), its embedded MEventArray at +0x98: count [+0xb4], data [+0xb8]
    s.node = word<uintptr_t>(s.trackWords, tp::kNodeInTrack);
    if (!heapSpan(s.node, tp::kDataInNode + 8)) { s.nodesWhy = s.node ? "tempo_map_collection_not_a_validated_object" : "tempo_map_collection_absent"; return; }
    if (!vtExact(s.node, 0, tp::kTempoNodeVt, tp::kTempoNode, 0) || !vtExact(s.node, tp::kArrayInNode, tp::kEventArrayVt, tp::kEventArray, 0)) { s.nodesWhy = "tempo_map_collection_identity_mismatch_vtable_or_rtti"; return; }
    if (!rdv(s.node, s.nodeVt) || !rdv(s.node + tp::kArrayInNode, s.arrayVt) || !rdv(s.node + tp::kCacheFlagsInNode, s.nodeFlags) || !rdv(s.node + tp::kCountInNode, s.count) ||
        !rdv(s.node + tp::kDataInNode, s.data)) { s.nodesWhy = "tempo_map_collection_unreadable"; return; }
    if (s.count < 1 || static_cast<unsigned>(s.count) > tp::kMaxTempoEvents) { s.nodesWhy = "tempo_map_count_out_of_range"; return; }
    s.n = static_cast<unsigned>(s.count);
    if (!heapSpan(s.data, 8ull * s.n) || !rd(s.data, s.ev, 8ull * s.n)) { s.n = 0; s.nodesWhy = "tempo_map_array_not_a_validated_span"; return; }
    for (unsigned i = 0; i < s.n; ++i) {
        const uintptr_t e = s.ev[i];
        if (!heapSpan(e, kTempoWindow)) { s.nodesWhy = "tempo_event_not_a_validated_object"; return; }
        if (!vtExact(e, 0, tp::kTempoEventVt0, tp::kTempoEvent, 0) || !vtExact(e, 0x20, tp::kTempoEventVt20, tp::kTempoEvent, 0x20) || !vtExact(e, 0x40, tp::kTempoEventVt40, tp::kTempoEvent, 0x40)) {
            s.nodesWhy = "tempo_event_identity_mismatch_vtable_or_rtti"; return;
        }
        if (!rd(e, s.win[i], kTempoWindow)) { s.nodesWhy = "tempo_event_unreadable"; return; }
    }
    s.nodesWhy = nullptr;
}
// The read result shared by every user (one per request; static).
struct TempoRead {
    bool attempted = false;
    const char* why = "not_read";            // first refusal (owner, collection, pins, snapshot) -- nothing below usable
    bool ownerOk = false, fixedRead = false, fixed = false; float bpm = 0; uint32_t bpmBits = 0;
    bool nodesOk = false; const char* nodesWhy = "not_read"; unsigned n = 0; bool cacheValid = false;
    bool secondsOk = false; const char* secondsSource = nullptr; const char* secondsWhy = "not_read";
    unsigned cacheMismatchIndex = 0; unsigned snapshots = 0; bool retried = false;
    tb::MathFns math;
    tb::Ev ev[tp::kMaxTempoEvents];        // stack-bound: static object; index < snapshot n <= tp::kMaxTempoEvents (takeTempo). The replica (sec = its cumulative seconds)
    uint64_t cachedBits[tp::kMaxTempoEvents];   // stack-bound: as ev
    const TempoSnap* snap = nullptr;
};
static TempoRead tempo;
static void readTempo(uintptr_t root) {
    TempoRead& t = tempo;
    t.attempted = true; t.why = "not_read"; t.ownerOk = t.fixedRead = t.fixed = false; t.bpm = 0; t.bpmBits = 0; t.nodesOk = false; t.nodesWhy = "not_read"; t.n = 0;
    t.cacheValid = false; t.secondsOk = false; t.secondsSource = nullptr; t.secondsWhy = "not_read"; t.cacheMismatchIndex = 0; t.snapshots = 0; t.retried = false; t.snap = nullptr; t.math = tb::MathFns{};
    resetVerdicts();
    if (!pinsOk()) { t.why = "timebase_code_differs_from_file"; t.secondsWhy = t.why; return; }
    bool same = false;
    for (int attempt = 0; attempt < 2 && !same; ++attempt) {
        takeTempo(root, tsA); ++t.snapshots;
#ifdef HOST16_READ_CHAIN_TEST_STEP
        HOST16_READ_CHAIN_TEST_STEP("timebase_tempo_between_snapshots");   // offline harness: the map is edited during the read
#endif
        takeTempo(root, tsB); ++t.snapshots;
        same = sameTempo(tsA, tsB);
        if (!same) t.retried = true;
    }
    if (!same) { t.why = "tempo_map_changing"; t.secondsWhy = t.why; return; }
    const TempoSnap& s = tsA; t.snap = &s;
    if (s.ownerWhy) { t.why = s.ownerWhy; t.secondsWhy = t.why; return; }
    t.ownerOk = true; t.why = nullptr;
    const uint8_t flag = word<uint8_t>(s.trackWords, tp::kFixedFlagInTrack);
    t.bpmBits = word<uint32_t>(s.trackWords, tp::kFixedBpmInTrack); memcpy(&t.bpm, &t.bpmBits, 4);
    t.fixedRead = true; t.fixed = flag != 0;
    // nodes: links, order, payload (each check named); used by inspect_tempo_map / inspect_time_grid and tempo mode
    t.nodesWhy = s.nodesWhy;
    if (!s.nodesWhy) {
        const char* w = nullptr;
        for (unsigned i = 0; i < s.n && !w; ++i) {
            const unsigned char* x = s.win[i];
            const uintptr_t next = word<uintptr_t>(x, tp::kEvNext);
            // a duplicated element always breaks a link (an object has one next), so the O(n^2) search for the name runs
            // only on a mismatch: cycle / duplicate is reported as such, any other broken link as a link mismatch
            if (next != (i + 1 < s.n ? s.ev[i + 1] : 0)) {
                bool duplicate = false;
                for (unsigned a = 0; a < s.n && !duplicate; ++a) for (unsigned b = a + 1; b < s.n && !duplicate; ++b) duplicate = s.ev[a] == s.ev[b];
                w = duplicate ? "tempo_map_event_cycle_or_duplicate" : "tempo_map_event_link_mismatch";
            }
            tb::Ev& e = t.ev[i];
            memcpy(&e.spq, x + tp::kEvSpq, 4); memcpy(&e.tick, x + tp::kEvTick, 8); memcpy(&e.type, x + tp::kEvType, 4); memcpy(&t.cachedBits[i], x + tp::kEvSec, 8);
            e.sec = 0;
            if (!w && (!std::isfinite(e.spq) || !(e.spq > 0))) w = "tempo_map_spq_not_finite_positive";
            if (!w && !std::isfinite(e.tick)) w = "tempo_map_tick_not_finite";
            if (!w && i == 0 && e.tick != 0.0) w = "tempo_map_first_event_not_zero";
            if (!w && i > 0 && !(e.tick >= t.ev[i - 1].tick)) w = "tempo_map_ticks_not_ordered";
            if (!w && i > 0 && e.type != 0 && e.type != 1) w = "tempo_map_event_type_unsupported";
        }
        if (w) t.nodesWhy = w; else { t.nodesOk = true; t.n = s.n; t.cacheValid = (s.nodeFlags & tp::kCacheValidBit) != 0; }
    }
    // seconds
    if (t.fixed) {
        if (!std::isfinite(t.bpm) || !(t.bpm > 0)) { t.secondsWhy = "fixed_tempo_not_finite_positive"; return; }
        t.secondsOk = true; t.secondsSource = "tempo_map_replica_fixed_tempo"; t.secondsWhy = nullptr; return;
    }
    if (!t.nodesOk) { t.secondsWhy = t.nodesWhy; return; }
    const char* mw = nullptr;
    if (!hostMath(t.math, &mw)) { t.secondsWhy = mw; return; }
    tb::recompute(t.ev, t.n, t.math);
    if (t.cacheValid) {
        for (unsigned i = 0; i < t.n; ++i) {
            double c = 0; memcpy(&c, &t.cachedBits[i], 8);
            if (!tb::sameBits(c, t.ev[i].sec)) { t.cacheMismatchIndex = i; t.secondsWhy = "tempo_map_cache_mismatch"; return; }
        }
        t.secondsSource = "tempo_map_replica_host_cache_confirmed";
    } else t.secondsSource = "tempo_map_replica_bridge_recomputed";
    for (unsigned i = 0; i < t.n; ++i) if (!std::isfinite(t.ev[i].sec)) { t.secondsWhy = "tempo_map_seconds_not_finite"; t.secondsSource = nullptr; return; }
    t.secondsOk = true; t.secondsWhy = nullptr;
}
static double toSeconds(double tick) { return tempo.fixed ? tb::t2sFixed(tempo.bpm, tick) : tb::t2sMap(tempo.ev, tempo.n, tick, tempo.math); }
static double toTick(double seconds) { return tempo.fixed ? tb::s2tFixed(tempo.bpm, seconds) : tb::s2tMap(tempo.ev, tempo.n, seconds, tempo.math); }

// ── the signature track ──
struct SigSnap {
    const char* why = "not_read";
    uintptr_t root = 0, track = 0, node = 0, head = 0, tail = 0;
    uintptr_t trackVts[5] = {}; uintptr_t nodeVt = 0;
    unsigned n = 0;
    uintptr_t ev[tp::kMaxSignatureEvents] = {};   // stack-bound: static object; takeSig refuses an n reaching tp::kMaxSignatureEvents before it writes ev[n]
    unsigned char win[tp::kMaxSignatureEvents][kSigWindow] = {};   // stack-bound: as ev
};
static SigSnap ssA, ssB;   // static: ~0.2 MB together
static bool sameSig(const SigSnap& a, const SigSnap& b) {
    if (a.why != b.why || a.root != b.root || a.track != b.track || a.node != b.node || a.head != b.head || a.tail != b.tail ||
        memcmp(a.trackVts, b.trackVts, sizeof(a.trackVts)) || a.nodeVt != b.nodeVt || a.n != b.n) return false;
    const unsigned n = a.n < tp::kMaxSignatureEvents ? a.n : tp::kMaxSignatureEvents;
    return !memcmp(a.ev, b.ev, n * sizeof(a.ev[0])) && !memcmp(a.win, b.win, n * sizeof(a.win[0]));
}
static void takeSig(uintptr_t root, SigSnap& s) {
    s.why = "not_read"; s.root = root; s.track = s.node = s.head = s.tail = 0; s.n = 0; s.nodeVt = 0; memset(s.trackVts, 0, sizeof(s.trackVts));
    if (!rootOk(root)) { s.why = "active_root_not_a_validated_MRoot"; return; }
    if (!rdv(root + tp::kSigInRoot, s.track)) { s.why = "signature_track_unreadable"; return; }
    if (!heapSpan(s.track, 0x1b8)) { s.why = s.track ? "signature_track_not_a_validated_object" : "signature_track_absent"; return; }
    if (!vtExact(s.track, 0, tp::kSigTrackVt0, tp::kSigTrack, 0) || !vtExact(s.track, 0x20, tp::kSigTrackVt20, tp::kSigTrack, 0x20) ||
        !vtExact(s.track, 0x40, tp::kSigTrackVt40, tp::kSigTrack, 0x40) || !vtExact(s.track, 0x1a8, tp::kSigTrackVtMap, tp::kSigTrack, 0x1a8) ||
        !vtExact(s.track, 0x1b0, tp::kSigTrackVtMap2, tp::kSigTrack, 0x1b0)) { s.why = "signature_track_identity_mismatch_vtable_or_rtti"; return; }
    const uint32_t vtOffs[5] = {0, 0x20, 0x40, 0x1a8, 0x1b0};
    for (int i = 0; i < 5; ++i) if (!rdv(s.track + vtOffs[i], s.trackVts[i])) { s.why = "signature_track_unreadable"; return; }
    if (!rdv(s.track + tp::kNodeInTrack, s.node)) { s.why = "signature_track_unreadable"; return; }
    if (!heapSpan(s.node, tp::kSigTail + 8)) { s.why = s.node ? "signature_list_not_a_validated_object" : "signature_list_absent"; return; }
    if (!vtExact(s.node, 0, tp::kSigNodeVt, tp::kSigNode, 0)) { s.why = "signature_list_identity_mismatch_vtable_or_rtti"; return; }
    if (!rdv(s.node, s.nodeVt) || !rdv(s.node + tp::kSigHead, s.head) || !rdv(s.node + tp::kSigTail, s.tail)) { s.why = "signature_list_unreadable"; return; }
    if (!s.head) { s.why = "signature_event_list_empty"; return; }
    uintptr_t at = s.head, prev = 0;
    while (at) {
        if (s.n >= tp::kMaxSignatureEvents) { s.why = "signature_event_list_too_long_or_cyclic"; return; }
        for (unsigned j = 0; j < s.n; ++j) if (s.ev[j] == at) { s.why = "signature_event_list_cyclic"; return; }
        if (!heapSpan(at, kSigWindow)) { s.why = "signature_event_not_a_validated_object"; return; }
        if (!vtExact(at, 0, tp::kSigEventVt0, tp::kSigEvent, 0) || !vtExact(at, 0x20, tp::kSigEventVt20, tp::kSigEvent, 0x20) || !vtExact(at, 0x40, tp::kSigEventVt40, tp::kSigEvent, 0x40)) {
            s.why = "signature_event_identity_mismatch_vtable_or_rtti"; return;
        }
        unsigned char* w = s.win[s.n];
        if (!rd(at, w, kSigWindow)) { s.why = "signature_event_unreadable"; return; }
        if (word<uintptr_t>(w, tp::kLinkPrev) != prev) { s.why = "signature_event_previous_link_mismatch"; return; }
        if (word<uintptr_t>(w, tp::kLinkOwner) != s.node) { s.why = "signature_event_owner_is_not_this_list"; return; }
        s.ev[s.n++] = at; prev = at;
        at = word<uintptr_t>(w, tp::kLinkNext);
    }
    if (prev != s.tail) { s.why = "signature_event_list_tail_mismatch"; return; }
    s.why = nullptr;
}
struct SigRead {
    bool attempted = false; const char* why = "not_read"; unsigned n = 0, unsane = 0, distinct = 0; bool anchored = false, additive = false; unsigned snapshots = 0;
    tb::SigEv ev[tp::kMaxSignatureEvents];   // stack-bound: static object; index < snapshot n <= tp::kMaxSignatureEvents (takeSig)
    long long starts[tp::kMaxSignatureEvents];   // stack-bound: as ev
    const SigSnap* snap = nullptr;
};
static SigRead sig;
// the 15 Meter (std::vector), filled only from an anchored list. Function-local: constructed on first use, so no
// dynamic initializer / atexit destructor is on the DLL's inert load path (check_inert_paths.py).
static position_wire::Meter& meterStore() { static position_wire::Meter m; return m; }
static bool meterOk = false;
static void readSignatures(uintptr_t root) {
    SigRead& r = sig;
    r.attempted = true; r.why = "not_read"; r.n = r.unsane = r.distinct = 0; r.anchored = r.additive = false; r.snapshots = 0; r.snap = nullptr;
    meterOk = false; meterStore().sigs.clear();
    if (!pinFailed && !pinsChecked && !pinsOk()) { r.why = "timebase_code_differs_from_file"; return; }   // pins are normally checked by readTempo first
    if (pinFailed) { r.why = "timebase_code_differs_from_file"; return; }
    bool same = false;
    for (int attempt = 0; attempt < 2 && !same; ++attempt) {
        takeSig(root, ssA); ++r.snapshots;
#ifdef HOST16_READ_CHAIN_TEST_STEP
        HOST16_READ_CHAIN_TEST_STEP("timebase_signature_between_snapshots");
#endif
        takeSig(root, ssB); ++r.snapshots;
        same = sameSig(ssA, ssB);
    }
    if (!same) { r.why = "signature_list_changing"; return; }
    const SigSnap& s = ssA; r.snap = &s;
    if (s.why) { r.why = s.why; return; }
    r.n = s.n;
    for (unsigned i = 0; i < s.n; ++i) {
        const unsigned char* w = s.win[i];
        r.ev[i].bar = word<long long>(w, tp::kSigBar);
        r.ev[i].num = word<int16_t>(w, tp::kSigNum); r.ev[i].den = word<int16_t>(w, tp::kSigDen); r.ev[i].sub1 = word<int16_t>(w, tp::kSigSub1);   // movsx, as the host
        if (!tb::signatureSane(r.ev[i].num, r.ev[i].den)) ++r.unsane;
        if (r.ev[i].sub1) r.additive = true;
        bool seen = false; for (unsigned j = 0; j < i; ++j) if (r.ev[j].num == r.ev[i].num && r.ev[j].den == r.ev[i].den) seen = true;
        if (!seen) ++r.distinct;
    }
    if (r.unsane == r.n) { r.why = "signature_payload_unassessed"; return; }
    r.why = nullptr;
    r.anchored = !r.unsane && tb::signatureStarts(r.ev, r.n, r.starts);
    if (r.anchored) {
        try { for (unsigned i = 0; i < r.n; ++i) meterStore().sigs.push_back({r.ev[i].bar, r.ev[i].num, r.ev[i].den, r.starts[i]}); meterOk = meterStore().ok(); }
        catch (...) { meterStore().sigs.clear(); meterOk = false; }
    }
}
static const char* meterWhy() { return meterOk ? nullptr : sig.why ? sig.why : "signature_list_not_anchored"; }

// Both reads, once per request (inside the caller's guarded window).
static void readTimeBase(uintptr_t root) { pinFailed = nullptr; pinsChecked = 0; readTempo(root); readSignatures(root); }
static void markFault() {   // the guarded window faulted: nothing of this request's time base is used
    tempo.ownerOk = tempo.nodesOk = tempo.secondsOk = false; tempo.why = tempo.secondsWhy = tempo.nodesWhy = "timebase_guarded_read_fault"; tempo.snap = nullptr;
    sig.why = "timebase_guarded_read_fault"; sig.snap = nullptr; meterOk = false; meterStore().sigs.clear();
}
static void resetTimeBase() { tempo.attempted = false; tempo.secondsOk = false; tempo.why = tempo.secondsWhy = "not_read"; sig.attempted = false; sig.why = "not_read"; meterOk = false; }

// ── reply helpers ──
static void emitReplicaSummary(FILE* f) {   // trailing 16 member of read_midi_parts / transport
    fputs("{\"tempo\":{\"read\":", f); fputs(jb(tempo.attempted && tempo.ownerOk), f);
    fputs(",\"mode\":", f); if (tempo.fixedRead) js(f, tempo.fixed ? "fixed_tempo" : "tempo_track"); else fputs("null", f);
    fputs(",\"seconds_source\":", f); js(f, tempo.secondsOk ? tempo.secondsSource : nullptr);
    fputs(",\"seconds_unavailable_why\":", f); js(f, tempo.secondsOk ? nullptr : tempo.secondsWhy);
    fprintf(f, ",\"node_count\":%u,\"host_cache_valid\":%s}", tempo.nodesOk ? tempo.n : 0u, jb(tempo.nodesOk && tempo.cacheValid));
    fprintf(f, ",\"signatures\":{\"read\":%s,\"event_count\":%u,\"anchored\":%s,\"bars_beats_unavailable_why\":", jb(sig.attempted && !sig.why), sig.why ? 0u : sig.n, jb(meterOk));
    js(f, meterWhy());
    fprintf(f, "},\"pins_checked\":%u,\"pin_failed\":", pinsChecked); js(f, pinFailed);
    fputs(",\"host_calls\":0}", f);
}
static void emitDouble(FILE* f, double v) { if (std::isfinite(v)) fprintf(f, "%.17g", v); else fputs("null", f); }
static void emitTickNum(FILE* f, double v) { if (position_wire::integralTick(v)) fprintf(f, "%lld", static_cast<long long>(v)); else emitDouble(f, v); }
// = 15 emitTempoNativeFrame (schema tempo_native_snapshot_v2), from the validated snapshot
static void emitNodes(FILE* f) {
    const TempoSnap* s = tempo.snap;
    const unsigned n = tempo.nodesOk && s ? tempo.n : 0;
    fprintf(f, "{\"schema\":\"tempo_native_snapshot_v2\",\"complete\":%s,\"count\":%u,\"nodes\":[", jb(tempo.nodesOk), n);
    for (unsigned i = 0; i < n; ++i) {
        const unsigned char* x = s->win[i];
        const uint32_t spqBits = word<uint32_t>(x, tp::kEvSpq), u4c = word<uint32_t>(x, tp::kEvSpq + 4);
        double cached = 0; memcpy(&cached, &tempo.cachedBits[i], 8);
        fprintf(f, "%s{\"index\":%u,\"primary\":\"%llx\",\"generic\":\"%llx\",\"payload_valid\":true,\"seconds_per_beat_raw\":", i ? "," : "", i,
                static_cast<unsigned long long>(s->ev[i]), static_cast<unsigned long long>(s->ev[i] + 0x20));
        emitDouble(f, static_cast<double>(tempo.ev[i].spq));
        fprintf(f, ",\"spb_storage\":\"ieee754_float32_primary48\",\"spb_bits_hex\":\"%08x\",\"bpm_native_getter_semantics\":%.9g,\"unknown4c_raw_hex\":\"%08x\",\"cached_seconds_raw\":",
                spqBits, static_cast<double>(tb::bpmOf(tempo.ev[i].spq)), u4c);
        emitDouble(f, cached);
        fputs(",\"position_native_coordinate\":", f); emitTickNum(f, tempo.ev[i].tick);
        fprintf(f, ",\"curve_type_raw\":%d,\"raw_payload48_to63_hex\":\"", tempo.ev[i].type);
        for (uint32_t k = 0x48; k < 0x64; ++k) fprintf(f, "%02x", x[k]);
        fputs("\"}", f);
    }
    fputs("],\"native_coordinate_unit\":\"ticks_ppq_480 (16: the host's own t2s divides it by 480.0)\",\"cache50\":\"cumulative seconds at the node, the host's cache (valid when bit 0x200 of [collection+0x50] is set); the replica reproduces it bit for bit\","
          "\"unknown4c\":\"raw_observation_only; not_part_of_float_SPB; semantics_unassessed\"}", f);
}
static void emitPins(FILE* f) {
    fprintf(f, "{\"gate\":\"host16_timebase_profile\",\"sites_evaluated_in_order\":true,\"site_count\":%u,\"checked\":%u,\"all_matched\":%s,\"failed_pin\":",
            tp::kSlotPinCount + tp::kBytePinCount + tp::kBodyPinCount + tp::kConstPinCount, pinsChecked, jb(!pinFailed && pinsChecked));
    js(f, pinFailed);
    fprintf(f, ",\"slot_pins\":%u,\"byte_pins\":%u,\"body_digests\":%u,\"constants\":%u}", tp::kSlotPinCount, tp::kBytePinCount, tp::kBodyPinCount, tp::kConstPinCount);
}
}  // namespace tbr
