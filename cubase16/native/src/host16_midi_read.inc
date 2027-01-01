#pragma once
// R9-N10 (2026-12-18): the first capability group of the 16 path -- MIDI part listing and MIDI / CC event READS, level 0,
// memory only. Built and offline-tested; NOT host-verified. Included by host16_read_chain.inc inside namespace
// host16_read_chain, after host16_observe.inc (it uses the chain's guarded reads, address classes, RTTI reader, registry,
// gates, the observation's anchors walk and the census's name read).
//
// Operations (the SAME ids, grammar and reply shapes as the Cubase 15 bridge; 15 code: midi-part-tick.inc
// inspectReadParts, project-track-tree.inc operation/emit):
//   read_midi_parts:parts=<hex>[,<hex>][:from=t:<tick>|b:<bar.beat.tick>|<seconds>][:to=...][:kinds=..][:cc=..][:pitch=lo-hi][:seconds=0|1][:cohort=0|1]
//   inspect_project_track_tree:expected_pid=<pid>:expected_root=<hex>   (R14-B: now in host16_tracks_read.inc)
// Identities are the 15 ones: a part id is its MMidiPartEvent + 0x20 (generic interface), an event id is its main object
// + 0x20, a track id is its track event + 0x20; the 16 `expected_root` is the registry's active root (15: the current
// project). Ticks: absolute tick = (part start @72 - part offset @64) + event local start @88, PPQ 480, rows in the part's
// own event order (MMidiPart +176 -> +16 ... -> +184), no paging (as 15).
//
// Rules (as the observation walk, host16_observe.inc):
//   * No writes. The explicit P433 native-score detail may invoke an independently
//     verified musical predicate on typed note symbols. Otherwise zero host calls; every read through H16_READ inside H16_GUARD with a
//     NativeRegionCacheScope. The request's ids are only COMPARED with addresses reached by the walk, never read.
//   * every object is validated before a field is used: 8-aligned, committed private RW memory (objectAddressOk), the
//     EXACT vtable(s) of its class (event: main @0, iterator @32 and typed @64; part event: @0, @32, @104) and the live
//     RTTI of the @0 vtable equal to the class (once per vtable per request); links: +24 previous == the object before,
//     +56 owner == the list's owner, +16 next; bounded counts (tracks, parts, events); no time limit, as 15.
//   * torn reads: every event's field block is read twice (a difference refuses that part, nothing latched); after the
//     walk the part's links and stored geometry are read again and must be unchanged; the project-list signature is
//     compared before / after (a change discards the reply as host_busy).
//   * code pins: every accessor whose memory field is read here is checked in the LIVE image (slot target + its bytes):
//     the read reproduces exactly what those getters return.
//   * R14-A: bbt / seconds / length_seconds and the b: / s: / plain-seconds positions come from the time base
//     (host16_timebase_read.inc: the signature list and the tempo map replica, memory only, read once per request in
//     its own guard); a part of it that does not validate nulls only the dependent column, named in
//     `time_base_replica`. Fields that need the part context's edit time base, the undo history, or the selection
//     are NOT read: they are emitted as 15 emits an absent value (null / false) and named in
//     `unavailable_on_build`.
// midi-tick-core.hpp (the 15 pure helpers: grammar, Filter, kind names, position wire) is included at file scope by host16_read_chain.inc
namespace tr { static bool stackPinsOk(); } // existing R19 identity checks, defined after mr
namespace mr {
namespace mt = midi_tick;
namespace pw = position_wire;

// ── classes (16 exe file: results/r8-native/tools/midi_event_classes16.json, rows of host16_observation_classes.hpp) ──
struct EvClass { const char* rtti; uintptr_t vt0, vt32, vt64; uint8_t kind; uint32_t size; uint8_t status; };
static constexpr EvClass kEvClasses[] = {
    {".?AVMMidiNote@Steinberg@@", 0x43d7fe8, 0x43d83c0, 0x43d84d0, mt::Note, 264, 0x90},
    {".?AVMMidiController@Steinberg@@", 0x43d9830, 0x43d9c08, 0x43d9d18, mt::CC, 168, 0xb0},
    {".?AVMMidiPolyPressure@Steinberg@@", 0x43d8660, 0x43d8a38, 0x43d8b48, mt::PolyPressure, 168, 0xa0},
    {".?AVMMidiProgramChange@Steinberg@@", 0x43d9240, 0x43d9618, 0x43d9728, mt::Program, 168, 0xc0},
    {".?AVMMidiAfterTouch@Steinberg@@", 0x43d8c50, 0x43d9028, 0x43d9138, mt::Pressure, 168, 0xd0},
    {".?AVMMidiPitchBend@Steinberg@@", 0x43d9e20, 0x43da1f8, 0x43da308, mt::PitchBend, 168, 0xe0},
};
constexpr size_t kEvClassCount = sizeof(kEvClasses) / sizeof(kEvClasses[0]);
// R16-N12: MMidiSysex (16 exe file: RTTI .?AVMMidiSysex@Steinberg@@ at these vtables, sized delete 0xa8) and its
// PSysexChunk (vtable 0x4290fd0, .?AVPSysexChunk@Steinberg@@, offset 0); evidence: handoff/notes/R16-N12-fixes.md §3
constexpr uintptr_t kSysexVt0 = 0x43da410, kSysexVt32 = 0x43da7e8, kSysexVt64 = 0x43da8f8, kSysexVt152 = 0x43da9a0, kSysexChunkVt = 0x4290fd0;
static const char kSysexClass[] = ".?AVMMidiSysex@Steinberg@@";
static const char kSysexChunkClass[] = ".?AVPSysexChunk@Steinberg@@";
constexpr uint32_t kSysexSize = 0xa8, kSysexChunk = 0xa0, kChunkData = 0x18, kChunkCount = 0x24, kSysexMaxBytes = 65536;   // = 15 sysex_payload_read.hpp bound
constexpr uint8_t kSysexStatus = 0xf0;
static_assert(kSysexChunk + 8 <= kSysexSize, "the chunk pointer is inside MMidiSysex");
constexpr uintptr_t kPartEv0 = 0x43dbea0, kPartEv32 = 0x43dc258, kPartEv104 = 0x43dc368, kMidiPartVt = 0x43dc3c8, kListNodeVt = 0x4470d00;
static const char kPartEvClass[] = ".?AVMMidiPartEvent@Steinberg@@";
static const char kMidiPartClassName[] = ".?AVMMidiPart@Steinberg@@";
static const char kListNodeClass[] = ".?AVMListNode@Steinberg@@";
constexpr uint32_t kPartEvSize = 1016, kMidiPartSize = 272, kListNodeSize = 272;
// ── layout (R8 live observation replies + the getters pinned below; = the 15 offsets main+0x30/0x58/0x60/0x62/0x68/0x70/0x90/0xb8)
constexpr uint32_t kTrackPartList = 88;                                   // track event +88 -> MListNode (its parts; also the census's name node)
constexpr uint32_t kListFirst = 176, kListLast = 184;                     // MListNode / MMidiPart: first / last element
constexpr uint32_t kNext = 16, kPrev = 24, kOwner = 56;                   // every element: next, previous, owning list
constexpr uint32_t kPeOffset = 64, kPeStart = 72, kPeLength = 80, kPeData = 88;   // MMidiPartEvent: offset / start / length (ticks), MMidiPart
constexpr uint32_t kEvFlags = 48, kEvStart = 88, kEvChannel = 96, kEvWord = 98, kEvNorm = 104;   // events
constexpr uint32_t kNoteRelease = 112, kNoteExpression = 144, kNoteLength = 184;                  // MMidiNote tail
constexpr uint32_t kEventHeadBytes = 0x70, kNoteBlockBytes = 0xf0;        // = the 15 decode windows (inside 168 / 264)
static_assert(kEvStart == 0x58 && kEvFlags == 0x30 && kEvChannel == 0x60 && kEvWord == 0x62 && kEvNorm == 0x68, "the 15 event layout");
static_assert(kNoteRelease == 0x70 && kNoteExpression == 0x90 && kNoteLength == 0xb8, "the 15 Note tail");
static_assert(kEventHeadBytes <= 168 && kNoteBlockBytes <= 264 && kNoteLength + 8 <= kNoteBlockBytes, "decode windows stay inside the objects");
static_assert(kPeData + 8 <= kPartEvSize && kListLast + 8 <= kMidiPartSize && kListLast + 8 <= kListNodeSize, "part reads stay inside the objects");
static_assert(kPeData == 0x58, "MMidiPartEvent +0x58: the data token the 15 getter (slot 70 -> mov rax,[rcx+58h]) returns");
// ── bounds ──
constexpr unsigned kMaxTracks = kMaxCensus;          // all tracks, including descendants
constexpr unsigned kMaxDirParts = 1u << 22;                  // MIDI parts in the project = kProjectNodes of 15 (midi_part_resolver.inc:8)
constexpr unsigned kMaxRequestParts = host16_rows::kCeiling; // part ids per request; 15 has no limit of its own
constexpr unsigned kMaxPartEvents = host16_rows::kCeiling;   // events per part, as 15 (bridge-collection-ceiling.hpp:19)
constexpr unsigned kMaxRows = 1u << 22;              // rows per request (all parts); 15 has no total, this one keeps the indices in range
// No time limit, as 15: every walk below ends at its count bound or its link check.

// ── code pins: slot target + accessor bytes in the LIVE image (results/r9-native/tools/midi_read_pins16.json) ──
struct SlotPin { uintptr_t vt; unsigned slot; uintptr_t target; const char* hex; uintptr_t jumpTo; };
static const SlotPin kPins[] = {
    // MMidiPartEvent: start @72 (slot 27), length @80 (slot 29), offset @64 (slot 31), data token @88 (slot 70 -> jmp leaf)
    {kPartEv0, 27, 0x16ed5b0, "06:24e61ebb1360f907f1e8585bdc7fca4dc6879ea3fedc1dba53a5c009e61ace65", 0}, {kPartEv0, 29, 0x168af60, "06:17916b197eaf4356da8aea3016305a7e51fe0494499fe1a078499bba4dbac9b2", 0}, {kPartEv0, 31, 0x168c2d0, "06:767b47fcb3e1365416a6227f883b9816ec8793ddde19f8a09d715115f4b6d6df", 0},
    {kPartEv0, 70, 0x1744d50, "05:091f5e45f0be74d7ee4478154027e057c5c9d8b9d8f3ce62e44700ee355c23de", 0x1d8fc50},
    // events: start @88 (main 27), mute bit1 @48 (main 43), expression @144 (main 70), Note length @184 (main 29),
    // channel @96 (typed 4), word @98 (typed 6), status (typed 3)
    {0x43d7fe8, 27, 0x168af70, "06:4890d41f8c81488eca026c224f6d8138c506f7afa1b07a3fdccf2b34a4a05a3e", 0}, {0x43d7fe8, 29, 0x22413a0, "09:1d972ce721691d0018afc03991e196ad01527b39cfde91e60c0f1d6eefd5d696", 0}, {0x43d7fe8, 43, 0x1b83830, "08:ea4cd1eb0f71bf1ac779231b8f500df84d614bf38d4a8c4669625f46c4c0bf91", 0x2740cb0},
    {0x43d7fe8, 70, 0x2240650, "08:6b185d33a0706874cb3e05bca6abc44f8ea444d6a7e1e6548f7f0b263040af5b", 0}, {0x43d84d0, 3, 0x2248370, "06:9d778f11f5ec834759adb740fe4dcf3f83d89bf7818d010f295b877cf8ad0301", 0},
    {0x43d9830, 27, 0x168af70, "06:4890d41f8c81488eca026c224f6d8138c506f7afa1b07a3fdccf2b34a4a05a3e", 0}, {0x43d9830, 43, 0x2740cb0, "08:ea4cd1eb0f71bf1ac779231b8f500df84d614bf38d4a8c4669625f46c4c0bf91", 0}, {0x43d9d18, 3, 0x2248360, "06:f18a54ae5c3f6c758fc552ceed6df169f9eb722a21b233a39f3707424c4c03b0", 0},
    {0x43d8660, 27, 0x168af70, "06:4890d41f8c81488eca026c224f6d8138c506f7afa1b07a3fdccf2b34a4a05a3e", 0}, {0x43d8660, 43, 0x2740cb0, "08:ea4cd1eb0f71bf1ac779231b8f500df84d614bf38d4a8c4669625f46c4c0bf91", 0}, {0x43d8b48, 3, 0x2248390, "06:2c9b5cb41e4f3f24e2cec2f1c83e0ddb0f1070206c30149198aa741b18c4dd21", 0},
    {0x43d9240, 27, 0x168af70, "06:4890d41f8c81488eca026c224f6d8138c506f7afa1b07a3fdccf2b34a4a05a3e", 0}, {0x43d9240, 43, 0x2740cb0, "08:ea4cd1eb0f71bf1ac779231b8f500df84d614bf38d4a8c4669625f46c4c0bf91", 0}, {0x43d9728, 3, 0x22483a0, "06:4ff39a83663bd452f00b9e382c37b853216b8b9c8f687ce4d440bead441b6cda", 0},
    {0x43d8c50, 27, 0x168af70, "06:4890d41f8c81488eca026c224f6d8138c506f7afa1b07a3fdccf2b34a4a05a3e", 0}, {0x43d8c50, 43, 0x2740cb0, "08:ea4cd1eb0f71bf1ac779231b8f500df84d614bf38d4a8c4669625f46c4c0bf91", 0}, {0x43d9138, 3, 0x2248350, "06:3560aa5983af3df77106d08465bc13d655fd4d58a8eb2e1fc78c7627946675ef", 0},
    {0x43d9e20, 27, 0x168af70, "06:4890d41f8c81488eca026c224f6d8138c506f7afa1b07a3fdccf2b34a4a05a3e", 0}, {0x43d9e20, 43, 0x2740cb0, "08:ea4cd1eb0f71bf1ac779231b8f500df84d614bf38d4a8c4669625f46c4c0bf91", 0}, {0x43da308, 3, 0x2248380, "06:e65e81b4ab32e2792fa669141a25eb404b163f4939a37f0c1b939f7da3c9721a", 0},
    {0x43d84d0, 4, 0x168b090, "05:618b5a0b3604848106c42ab87c309eacaa4e1114bd6668587ccd3c54057d186b", 0}, {0x43d84d0, 6, 0x1f40320, "05:6d03c72a642cde2c87d065a116372c9b6901772b0e6c9a7f097bd042c1cddec7", 0},
    {0x43d9d18, 4, 0x168b090, "05:618b5a0b3604848106c42ab87c309eacaa4e1114bd6668587ccd3c54057d186b", 0}, {0x43d9d18, 6, 0x1f40320, "05:6d03c72a642cde2c87d065a116372c9b6901772b0e6c9a7f097bd042c1cddec7", 0},
    {0x43d8b48, 4, 0x168b090, "05:618b5a0b3604848106c42ab87c309eacaa4e1114bd6668587ccd3c54057d186b", 0}, {0x43d8b48, 6, 0x1f40320, "05:6d03c72a642cde2c87d065a116372c9b6901772b0e6c9a7f097bd042c1cddec7", 0},
    {0x43d9728, 4, 0x168b090, "05:618b5a0b3604848106c42ab87c309eacaa4e1114bd6668587ccd3c54057d186b", 0}, {0x43d9728, 6, 0x1f40320, "05:6d03c72a642cde2c87d065a116372c9b6901772b0e6c9a7f097bd042c1cddec7", 0},
    {0x43d9138, 4, 0x168b090, "05:618b5a0b3604848106c42ab87c309eacaa4e1114bd6668587ccd3c54057d186b", 0}, {0x43d9138, 6, 0x1f40320, "05:6d03c72a642cde2c87d065a116372c9b6901772b0e6c9a7f097bd042c1cddec7", 0},
    {0x43da308, 4, 0x168b090, "05:618b5a0b3604848106c42ab87c309eacaa4e1114bd6668587ccd3c54057d186b", 0}, {0x43da308, 6, 0x1f40320, "05:6d03c72a642cde2c87d065a116372c9b6901772b0e6c9a7f097bd042c1cddec7", 0},
    // R16-N12 SysEx (MMidiSysex; = the 15 sysex_payload_read.hpp pins, read from the 16 exe file with xref.py): start @88
    // (main 27), mute bit1 @48 (main 43), status 0xF0 (typed @64 slot 3), byte count (@152 slot 3: chunk = [this+8] =
    // object +0xa0, then [chunk+0x24]), byte at (@152 slot 7: data [chunk+0x18], bound [chunk+0x24])
    {kSysexVt0, 27, 0x168af70, "06:4890d41f8c81488eca026c224f6d8138c506f7afa1b07a3fdccf2b34a4a05a3e", 0}, {kSysexVt0, 43, 0x2740cb0, "08:ea4cd1eb0f71bf1ac779231b8f500df84d614bf38d4a8c4669625f46c4c0bf91", 0}, {kSysexVt64, 3, 0x22483b0, "06:0f0402d40007324dc029672661e940419e5f560351ccb535fe2ae25397a28d08", 0},
    {kSysexVt152, 3, 0x22482e0, "10:e7f970966a91377239c3666b4a69efc45275fff204fb2331dc28665526e278ac", 0}, {kSysexVt152, 7, 0x22479c0, "10:84cf080b75d7e2cb7c6be09be76adf9296fd02f7d4d33aea95e2289497988e86", 0},
};
// the leaves the two @152 slots branch to (jne rel32, pinned by the bytes above): count = [chunk+0x24]; byte i = [[chunk+0x18]+i] if i < count
struct CodePin { uintptr_t rva; const char* hex; };
static const CodePin kSysexLeaves[] = {{0x1669ed0, "04:e27121b8816e0aef2ed29676899d26e79f66af7e5ee5aed902be7208122bb635"}, {0x2344e10, "14:0ca8a15796b6d64d2403835d354f644ea436b05d38b6633c51dc1c9806541052"}};
static bool bytesAt(uintptr_t rva, const char* hex) {
    unsigned char want[24] = {}, have[24] = {}; size_t n = 0;
    if (!::compat16::length(hex, sizeof(want), n)) return false;
    return n && rc::imageClass(state.report.image, state.base + rva) == rc::AddressClass::ImageCode && rd(state.base + rva, have, n) && ::compat16::matches(hex, have, n);
}
static const char* pinFailure = nullptr;
static bool pinsOk() {
    pinFailure = nullptr;
    for (const auto& p : kPins) {
        uintptr_t t = 0;
        if (!rdv(state.base + p.vt + 8ull * p.slot, t) || t != state.base + p.target) { pinFailure = "midi_read_slot_target_differs"; return false; }
        if (p.jumpTo) {
            unsigned char j[5] = {}; int32_t rel = 0;
            if (!rd(t, j, 5) || j[0] != 0xe9) { pinFailure = "midi_read_slot_jump_differs"; return false; }
            memcpy(&rel, j + 1, 4);
            if (p.target + 5 + static_cast<intptr_t>(rel) != p.jumpTo || !bytesAt(p.jumpTo, p.hex)) { pinFailure = "midi_read_accessor_bytes_differ"; return false; }
        } else if (!bytesAt(p.target, p.hex)) { pinFailure = "midi_read_accessor_bytes_differ"; return false; }
    }
    // R9 typed release #10: [typed + a8] = [MMidiNote + e8] normalized;
    // +70 is the separate legacy byte. Validate both nested accessor pins.
    uintptr_t rel = 0;
    if (!rdv(state.base + 0x43d84d0 + 8 * 10, rel) || rel != state.base + 0x2242190 ||
        !bytesAt(0x2242190, "10:3b004607808d0df1e5dabf5b8c2ddbd5b1e3df551a216aa13182089e11c97a0e") ||
        !bytesAt(0x396f290, "10:fbf8bc14665542e7790e53224830b8e40bdd7c752611eaf117bcdc7b3acad30b")) {
        pinFailure = "midi_release_accessor_differs"; return false;
    }
    for (const auto& l : kSysexLeaves) if (!bytesAt(l.rva, l.hex)) { pinFailure = "midi_read_accessor_bytes_differ"; return false; }   // R16-N12
    return true;
}

// ── per-request vtable verdicts (one RTTI read per vtable) ──
struct VtVerdict { uintptr_t vt = 0; bool ok = false; };
constexpr unsigned kDirVtLimit = 64;
static VtVerdict verdicts[kDirVtLimit]; static unsigned verdictCount = 0;
static bool identityMismatch = false; static const char* identityWhy = nullptr;
// An object whose vtable at `at` is exactly base + rva: its RTTI must be (cls, off). A matching vtable with another RTTI
// is an image change (identity mismatch: latched by the caller); any other vtable is simply "not this class".
static bool vtIs(uintptr_t object, uint32_t at, uintptr_t rva, const char* cls, uint32_t off) {
    uintptr_t vt = 0;
    if (!rdv(object + at, vt) || vt != state.base + rva) return false;
    for (unsigned i = 0; i < verdictCount && i < kDirVtLimit; ++i) if (verdicts[i].vt == vt) return verdicts[i].ok;
    const char* why = nullptr;
    const bool ok = vtableAddressOk(vt) && rc::rttiIs(state.report.image, vt, cls, off, Reader{}, &why);
    if (!ok && !identityMismatch) { identityMismatch = true; identityWhy = "midi_read_vtable_rtti_differs_from_file"; }
    if (verdictCount < kDirVtLimit) { verdicts[verdictCount].vt = vt; verdicts[verdictCount].ok = ok; ++verdictCount; }
    return ok;
}
static bool heapObject(uintptr_t a) { return a && !(a & 7) && rc::imageClass(state.report.image, a) == rc::AddressClass::OutsideImage && objectAddressOk(a); }
// R19-N3: the feature reads (host16/host16_midi_features.hpp) go through this chain's guarded reads; `image` reads pinned
// image bytes (code, read-only data, and the two attribute ids in .data)
namespace mf = host16::midifeat;
struct FeatMem {
    bool rtti302(uintptr_t vt, const char* name) const {
        const char* why = nullptr;
        return vtable301(vt) && rc::rttiIs(state.report.image,vt,name,0,Reader{},&why);
    }
    bool ro302(uintptr_t p,void* o,size_t size) const {
        return p && size && o && p+size > p &&
            rc::imageClass(state.report.image,p)==rc::AddressClass::ImageReadOnly &&
            rc::imageClass(state.report.image,p+size-1)==rc::AddressClass::ImageReadOnly &&
            host16_read_chain::rd(p,o,size);
    }
    bool vtable301(uintptr_t vt) const {
        return vt && !(vt & 7) && rc::imageClass(state.report.image,vt) == rc::AddressClass::ImageReadOnly;
    }
    uintptr_t base = 0;
    bool rd(uintptr_t a, void* o, size_t n) const { return host16_read_chain::rd(a, o, n); }
    bool obj(uintptr_t a) const { return heapObject(a); }
    bool image(uintptr_t a, void* o, size_t n) const {
        const auto k = rc::imageClass(state.report.image, a), e = rc::imageClass(state.report.image, a + n - 1);
        const bool in = k == rc::AddressClass::ImageCode || k == rc::AddressClass::ImageReadOnly || k == rc::AddressClass::ImageData;
        return n && in && e == k && host16_read_chain::rd(a, o, n);
    }
};
// P301. Only the ScAr value of an explicitly audited, twice-validated lyric.
// The vtable is already a guarded observation. The existing RTTI reader checks
// the image, locator and type descriptor. Never follow the unknown object.
struct LyricClass301 {
    uintptr_t vt = 0;
    char name[sizeof(rc::RttiView::name)] = {};
    const char* registeredRole = nullptr;
    const char* identity = "unavailable";
};
static LyricClass301 lyricClasses301[kDirVtLimit];
static unsigned lyricClassesUsed301 = 0;
static const LyricClass301* lyricClass301(const mf::Lyric& l) {
    for (unsigned i=0; i<lyricClassesUsed301 && i<kDirVtLimit; ++i)
        if (lyricClasses301[i].vt == l.source301.vt) return &lyricClasses301[i];
    return nullptr;
}
static void observeLyricCarrier301(const mf::Lyric& l) {
    const auto vt = l.source301.vt;
    if (!vt || lyricClassesUsed301>=kDirVtLimit || lyricClass301(l)) return;
    auto& c = lyricClasses301[lyricClassesUsed301++];
    c = LyricClass301{}; c.vt = vt;
    if (!vtableAddressOk(vt)) return;
    const auto v = rc::rttiOfVtable(state.report.image,vt,Reader{});
    if (!v.ok) return;
    copyName(c.name,sizeof(c.name),v.name);
    c.identity = "observed";
    for (const auto& row : host16_observe::kClasses) {
        if (state.base + row.vtableRva != vt) continue;
        if (row.thisOffset == v.thisOffset && !strcmp(row.rttiClass,v.name)) {
            c.identity = "registered";
            c.registeredRole = obs::roleName(row.role);
        } else c.identity = "registration_mismatch";
        break;
    }
}
// All host reads finished inside the guard. A missing RTTI observation is
// reported as unavailable, never inferred from another object or an old request.
static void emitLyricCarrier301(FILE* f, const mf::Lyric& l) {
    const auto* c = lyricClass301(l);
    fputs("{\"carrier\":",f); js(f,mf::lyricCarrier301(l));
    fputs(",\"class_name\":",f); if (c && *c->name) js(f,c->name); else fputs("null",f);
    fputs(",\"registered_role\":",f); if (c && c->registeredRole) js(f,c->registeredRole); else fputs("null",f);
    fputs(",\"identity\":",f); js(f,c ? c->identity : "unavailable");
    fputc('}',f);
}
// P302. One stable discriminant for both paths. A failed or torn read must
// never be interpreted as "not lyric". The header is common to MScoreEvent.
static bool scoreKind302(uintptr_t at, uint8_t& type) {
    const FeatMem mem{state.base};
    uint8_t again = 0;
    return heapObject(at) && vtIs(at,0,mf::kScoreEventVt0,mf::kScoreEventClass,0) &&
        mf::isScoreEvent(mem,at) && rdv(at+mf::kScoreType,type) &&
        rdv(at+mf::kScoreType,again) && type==again;
}
static bool isLyricAt(uintptr_t at) {
    uint8_t type=0;
    return scoreKind302(at,type) && type==mf::kLyricType;
}
struct OtherScore302 {
    uintptr_t at=0, previous=0, next=0;
    double local=0;
    uint32_t flags=0;
    uint8_t type=0;
};
static host16_rows::Table<OtherScore302> otherScoreRows302;
static bool sameOtherScore302(const OtherScore302& h,uintptr_t mp) {
    uint8_t type=0;
    uintptr_t owner=0, previous=0, next=0;
    double local=0;
    uint32_t flags=0;
    return scoreKind302(h.at,type) && type==h.type && type!=mf::kLyricType &&
        rdv(h.at+kOwner,owner) && owner==mp && rdv(h.at+kPrev,previous) &&
        previous==h.previous && rdv(h.at+kNext,next) && next==h.next &&
        rdv(h.at+mf::kScoreStart,local) && local==h.local &&
        rdv(h.at+mf::kEvFlagsWord,flags) && flags==h.flags;
}
constexpr unsigned kMaxLyricRows = kMaxRows;   // lyric events per request (all parts)
struct LyricRow { uintptr_t id = 0, at = 0, previous = 0, next = 0; mf::Lyric l; };
static host16_rows::Table<LyricRow> lyricRows; static unsigned lyricRowCount = 0;   // static, never on the host thread's stack
// Only the public read request supplies this view. A writer, including any
// reader run by a writer, still rejects an unsupported event as before.
// Ordinary MIDI edits may target MIDI rows on either side of a registered
// score event. This evidence is for the original Part, never a portable copy.
// No score text, attribute list, selection bit or new host call is needed.
struct ScoreSiblings303 {
    unsigned count = 0;
    host16_write_core::Fnv objects, links;
    void add(uintptr_t at, uint8_t type, double tick, bool muted, uintptr_t left, uintptr_t right) {
        ++count;
        objects.add(at); objects.add(type); objects.add(tick); objects.add(muted);
        links.add(left); links.add(right);
    }
    // Links may legitimately change across Submit as MIDI is added, moved
    // or removed. The score sequence itself must keep its original nodes.
    bool same(const ScoreSiblings303& b) const {
        return count==b.count && (!count || objects.h==b.objects.h);
    }
    void bind(uint64_t& token) const {
        if (!count) return;
        host16_write_core::Fnv h;
        h.add(token); h.add(count); h.add(objects.h); h.add(links.h);
        token=h.h;
    }
    // Reuse the normal pre-submit pass. Walk a run between adjacent ordinary
    // rows (or a leading/trailing run), bounded by the verified score count.
    bool gap(uintptr_t& here, uintptr_t& prev, uintptr_t until, uintptr_t owner, unsigned bound) {
        while (here!=until) {
            uintptr_t parent=0, left=0, right=0;
            uint8_t type=0;
            double tick=0;
            uint32_t flags=0;
            if (!here || count>=bound || !scoreKind302(here,type) ||
                !rdv(here+kOwner,parent) || parent!=owner ||
                !rdv(here+kPrev,left) || left!=prev || !rdv(here+kNext,right) ||
                !rdv(here+mf::kScoreStart,tick) || !rdv(here+mf::kEvFlagsWord,flags)) return false;
            add(here,type,tick,(flags&2u)!=0,left,right);
            prev=here; here=right;
        }
        return true;
    }
};
// Per-submit header observations only. No host object is dereferenced
// through the saved identity. A failed optional allocation leaves the
// original unchanged-score verification available, including Undo.
struct ScorePoint305 { uintptr_t at; double local; uint8_t type; bool muted; };
struct ScoreFrame305 {
    host16_rows::Table<ScorePoint305> rows;
    unsigned count=0;
    bool complete=false;
    void begin() { rows.restart(); count=0; complete=true; }
    void add(uintptr_t at, uint8_t type, double tick, bool muted) {
        if (!complete) return;
        if (!rows.room(count+1ull)) { complete=false; return; }
        rows[count++]={at,tick,type,muted};
    }
};
struct ScoreView301 {
    bool pinned = false;
    bool text = false;
    bool audit = false;
    const mt::Filter* range = nullptr;
    bool siblings303 = false;
    ScoreFrame305* observed305 = nullptr;
    bool attachments402 = false;
    bool inRange(double at) const {
        if (!range || (!range->hasFrom && !range->hasTo)) return true;
        const double snapped = std::nearbyint(at);
        if (std::fabs(at - snapped) <= 1e-6) at = snapped;
        return !(range->hasFrom && at < range->from) && !(range->hasTo && at >= range->to);
    }
};

// Audit the first rejected event in the requested Part only. Do not read a
// class name from the event, publish a pointer, or walk links past it.
static const char* scoreRole301(uintptr_t at, uintptr_t vt, uintptr_t owner, uintptr_t prev) {
    uintptr_t current = 0, parent = 0, previous = 0;
    if (!rdv(at, current) || current != vt || !rdv(at + kOwner, parent) || parent != owner ||
        !rdv(at + kPrev, previous) || previous != prev) return nullptr;
    for (const auto& row : host16_observe::kClasses) {
        if (row.role != host16_observe::Role::EventLeaf || row.thisOffset || vt != state.base + row.vtableRva) continue;
        const char* reason = nullptr;
        if (!vtableAddressOk(vt) || !rc::rttiIs(state.report.image, vt, row.rttiClass, 0, Reader{}, &reason)) return nullptr;
        if (!strcmp(row.rttiClass, ".?AVMLineEvent@Steinberg@@")) return "MLineEvent";
        if (!strcmp(row.rttiClass, ".?AVNoteHanger@Steinberg@@")) return "NoteHanger";
        if (!strcmp(row.rttiClass, ".?AVMChordEvent@Steinberg@@")) return "MChordEvent";
        if (!strcmp(row.rttiClass, ".?AVMScaleEvent@Steinberg@@")) return "MScaleEvent";
        return nullptr;
    }
    return nullptr;
}

// A confirmed lyric header is sufficient for a plain MIDI view. An explicit
// score read may keep a stable, opaque ScAr object with null text metadata.
// Missing, torn or malformed storage remains a read failure.
static const char* readScore301(const FeatMem& m, uintptr_t at, mf::Lyric& value, bool text) {
    if (!text) return mf::readLyricHeader(m, at, value);
    const char* error = mf::readLyric(m, at, value);
    return error && value.why && !strcmp(error, value.why) ? nullptr : error;
}
static bool wantStrum = false;
static bool lyricOn = false, strumOn = false;   // per request: feature payloads requested and in scope
static bool isPartEvent(uintptr_t a) {
    return heapObject(a) && vtIs(a, 0, kPartEv0, kPartEvClass, 0) && vtIs(a, 32, kPartEv32, kPartEvClass, 32) && vtIs(a, 104, kPartEv104, kPartEvClass, 104);
}
static const EvClass* eventClass(uintptr_t a) {
    if (!heapObject(a)) return nullptr;
    uintptr_t vt = 0; if (!rdv(a, vt)) return nullptr;
    for (const auto& c : kEvClasses)
        if (vt == state.base + c.vt0)
            return vtIs(a, 0, c.vt0, c.rtti, 0) && vtIs(a, 32, c.vt32, c.rtti, 32) && vtIs(a, 64, c.vt64, c.rtti, 64) ? &c : nullptr;
    return nullptr;
}

// ── timing ──
static LARGE_INTEGER t0{}, freq{};
static unsigned long long elapsed() { LARGE_INTEGER t{}; QueryPerformanceCounter(&t); return freq.QuadPart ? static_cast<unsigned long long>((t.QuadPart - t0.QuadPart) * 1000000 / freq.QuadPart) : 0; }

// ── the project directory: root tracks (anchors) -> nested folders -> MIDI parts of MIDI / Instrument tracks ──
struct DirTrack { uintptr_t node = 0; const calls::CallTarget* entry = nullptr; int classPin = -1; bool midi = false, folder = false, listed = false; const char* error = nullptr; unsigned firstPart = 0, partCount = 0;
    const host16_tracks::TrackClass* type = nullptr;
    uintptr_t ownerList = 0, container = 0, stackMidi = 0, group = 0;
    unsigned parent = kMaxTracks, depth = 1, firstChild = 0, childCount = 0;
};
struct DirPart { uintptr_t pe = 0, data = 0, list = 0; unsigned track = 0, index = 0; double start = 0, length = 0, offset = 0; bool geometry = false; };
struct Directory {
    bool ok = false; const char* error = "not_read"; bool latch = false;
    unsigned trackCount = 0, partCount = 0; bool trackListComplete = false, partsComplete = false, folderPresent = false, otherPresent = false;
    uintptr_t rootPrimary = 0, rootList = 0; unsigned rootCount = 0; bool torn = false;
    uintptr_t seen[4 * kMaxTracks + 1] = {};
    DirTrack tracks[kMaxTracks]; host16_rows::Table<DirPart> parts;
};
static Directory dir;   // static: large; never on the host thread's stack
// stack-r2/S11. A device role is a separate observation from the event class.
// The three classes share the instrument state, not interchangeable channels.
struct LayerRole204 {
    const char *event, *channel, *role, *family, *container, *unconfirmed;
    bool available;
    bool createOpen() const { return available; }
};
static constexpr bool kSamplerPartRecorded204 = true;  // chord211u 009-011: create, two notes read back and Undo
static constexpr bool kDrumPartRoute295 = true;  // W11. Same typed context and before-commit proof as Sampler.
static constexpr LayerRole204 layer204[] = {
    {".?AVMSamplerTrackEvent@Steinberg@@", ".?AVVstSamplerChannel@Steinberg@@", "SamplerChannel",
     "native_sampler_track_event", "child[MSamplerTrackEvent].primary.slot70(internal,memory getter)",
     "sampler_midi_part_creation_unconfirmed_on_build", kSamplerPartRecorded204},
    {".?AVMDrumTrackEvent@DrumTrack@Steinberg@@", ".?AVVstDrumChannel@DrumTrack@Steinberg@@", "DrumChannel",
     "native_drum_track_event", "child[MDrumTrackEvent].primary.slot70(internal,memory getter)",
     "drum_midi_part_creation_unconfirmed_on_build", kDrumPartRoute295}
};
static const LayerRole204* layerEvent204(const char* rtti) {
    for (const auto& row: layer204) if (!strcmp(rtti, row.event)) return &row;
    return nullptr;
}
// Equality token only. Preserve all existing report indices and -1 for unknown.
// Keep sampler/drum distinct when a track has been replaced at a reused address.
constexpr int kLayerTag204 = static_cast<int>(rc::kTrackClassPinCount);
static const LayerRole204* boundLayer204(int tag) {
    return tag>=kLayerTag204 && tag<kLayerTag204+2 ? layer204+(tag-kLayerTag204) : nullptr;
}
static int trackClassPin(uintptr_t node) {   // report index, qualified LayerRole204 tag, or -1
    uintptr_t v0 = 0, v20 = 0;
    if (!rdv(node, v0) || !rdv(node + cg::kChildGenericInNode, v20)) return -1;
    for (unsigned i = 0; i < state.report.trackClassCount && i < rc::kTrackClassPinCount; ++i) {
        const auto& t = state.report.trackClasses[i];
        if (t.usable && t.pin && t.pin->isTrack && v0 == state.base + t.primaryVtRva && v20 == state.base + t.genericVtRva) return static_cast<int>(i);
    }
    // dirClass requires the primary and generic vtables independently,
    // and the before-submit check must re-establish both of them here too.
    for (const auto& c: host16_tracks::kTrackClasses) {
        if (v0 != state.base+c.vt0 || v20 != state.base+c.vt32) continue;
        const auto* row=layerEvent204(c.rtti);
        if (!row || !vtIs(node,0,c.vt0,c.rtti,0) ||
            !vtIs(node,cg::kChildGenericInNode,c.vt32,c.rtti,cg::kChildGenericInNode)) return -1;
        return kLayerTag204+static_cast<int>(row-layer204);
    }
    return -1;
}
static bool isMidiTrackClass(const char* rtti) { return !strcmp(rtti, ".?AVMMidiTrackEvent@Steinberg@@") || !strcmp(rtti, ".?AVMInstrumentTrackEvent@Steinberg@@") || layerEvent204(rtti)!=nullptr; }
// One track's part list: MListNode = [track + 88]; +176 first, +184 last; each element a validated MMidiPartEvent whose
// +24 is the element before, +56 the list node; +16 next. Geometry and data token of every part are read here.
static void readTrackParts(Directory& d, unsigned ti) {
    if (ti >= kMaxTracks) return;
    DirTrack& t = d.tracks[ti]; t.firstPart = d.partCount; t.partCount = 0;
    uintptr_t list = 0, head = 0, tail = 0;
    if (!rdv(t.node + kTrackPartList, list) || !heapObject(list) || !vtIs(list, 0, kListNodeVt, kListNodeClass, 0)) { t.error = "track_part_list_not_a_validated_list_node"; return; }
    if (!rdv(list + kListFirst, head) || !rdv(list + kListLast, tail)) { t.error = "track_part_list_links_unreadable"; return; }
    if (!head) { if (tail) t.error = "track_part_list_first_null_last_set"; else t.listed = true; return; }
    uintptr_t prev = 0, at = head;
    for (unsigned n = 0;; ++n) {
        if (n >= kMaxDirParts || d.partCount >= kMaxDirParts) { t.error = "part_list_longer_than_bound"; return; }
        if (!isPartEvent(at)) { t.error = "part_list_element_not_a_validated_midi_part_event"; return; }
        uintptr_t p = 0, o = 0, nx = 0;
        if (!rdv(at + kPrev, p) || !rdv(at + kOwner, o) || !rdv(at + kNext, nx)) { t.error = "part_links_unreadable"; return; }
        if (p != prev) { t.error = "part_previous_link_mismatch"; return; }
        if (o != list) { t.error = "part_owner_is_not_this_track"; return; }
        // a cycle cannot pass the previous-link check above: every element has one element before it
        if (!d.parts.room(d.partCount + 1ull)) { t.error = host16_rows::kNoMemory; return; }
        DirPart& dp = d.parts[d.partCount];
        rc::resetInPlace(dp); dp.pe = at; dp.list = list; dp.track = ti; dp.index = t.partCount;
        double g[3] = {};
        dp.geometry = rd(at + kPeOffset, g, sizeof(g)) && std::isfinite(g[0]) && std::isfinite(g[1]) && std::isfinite(g[2]);
        dp.offset = g[0]; dp.start = g[1]; dp.length = g[2];
        if (!rdv(at + kPeData, dp.data)) dp.data = 0;
        ++d.partCount; ++t.partCount;
        if (at == tail) { if (nx) { t.error = "last_part_has_next"; return; } t.listed = true; return; }
        if (!nx) { t.error = "null_next_before_last_part"; return; }
        prev = at; at = nx;
    }
}
#include "host16/host16_midi_directory.inc"

// ── one part's events ──
struct ExpressionSnapshot {
    uint64_t digest = 0, sharedDigest = 0;
    unsigned nodes = 0, points = 0;
    bool complete = false;
    bool provider252Seen=false, nxp252Seen=false;
    unsigned projection252=~0u; // in the former alignment gap before why
    const char* why = nullptr;
};
struct MRow { uintptr_t id = 0, at = 0; uint64_t block[2] = {}; uint8_t kind = 0; int8_t channel = -1; uint16_t word = 0; double norm = 0, local = 0, length = 0; bool hasLength = false, expression = false, muted = false, selected = false; int releaseByte = -1; double releaseNorm = 0;
              uintptr_t attrOwner = 0; uint64_t attrHash = 0; const char* attrWhy = nullptr;
              ExpressionSnapshot nested;
              uintptr_t expressionOwner = 0, curveOwner = 0, previous = 0, next = 0;
              int32_t lengthKind = -1; double lengthPeriod = 0;   // the unit of the length when it is not the Part's (lengthDomains); -1 = the Part's
              host16_write_core::Curve curve; const char* curveWhy = nullptr;
              uint64_t payloadHash = 0; unsigned payloadOffset = ~0u;
              bool sysex = false; uintptr_t chunk = 0, sysexData = 0; int32_t sysexCount = -1; const char* payloadWhy = nullptr;   // R16-N12: SysEx rows
              bool strumAny = false; unsigned strumStored = 0; double strumStart = 0, strumLength = 0; const char* strumWhy = nullptr; };   // R19-N3: strum offsets (strum=1)
using Rows = host16_rows::Table<MRow>;
static Rows& midiRows() { static Rows values; return values; } static unsigned rowCount = 0;
#include "host16/host16_midi_clock16.inc"
// P402. Explicit score reads only. ScAr membership is observable, its musical
// meaning is separate from Expression Map selection, directions and NXP.
static void emitTick(FILE* f, double t);
namespace score402 {
struct Role { uintptr_t key; const char* name; const char* label; };
static constexpr Role roles[] = {
    {0,nullptr,"other"},
    {0x43426c8,".?AVScPlayingTechniqueAttrib@NG@Scores@Steinberg@@","ScPlayingTechniqueAttrib"},
    {0x4341b60,".?AVScJazzArticulationAttrib@NG@Scores@Steinberg@@","ScJazzArticulationAttrib"},
    {0x433fca0,".?AVScNoteAttrib@Scores@Steinberg@@","ScNoteAttrib"},
    {0x43401c8,".?AVScLyricAttrib@NG@Scores@Steinberg@@","ScLyricAttrib"},
    {0x4279828,".?AVScCoordAttrib@Scores@Steinberg@@","ScCoordAttrib"},
    {0x4279940,".?AVScTextAttrib@Scores@Steinberg@@","ScTextAttrib"}
};
static constexpr const char* carriers[]={"absent","CmArray","CmAttribCollection","direct"};
// Keep the original wire vocabulary for earlier 16 clients. Only the two
// additional, class-checked members of a real collection use the side list.
static constexpr size_t firstSymbol424=sizeof(roles)/sizeof(roles[0])-2;
struct Row {
    uintptr_t id=0;
    double tick=0;
    bool isNote=false, muted=false;
    uint8_t scoreType=0, carrier=0, n=0, tags[mf::kMaxScoreAttribs]={};
    uint64_t witness=0;
    const char* why=nullptr;
};
static host16_rows::Table<Row> rows;
static size_t used=0;
static void start() { rows.restart(); used=0; }
struct Span {
    size_t first=0, count=0;
    const char* why=nullptr;
};
// No member methods, secondary views or payloads. Unknown types stop at the tag.
static const char* role(const FeatMem& m,uintptr_t tag,uint8_t& out) {
    for (size_t k=1;k<sizeof(roles)/sizeof(roles[0]);++k) {
        if (tag!=m.base+roles[k].key) continue;
        if (!m.rtti302(tag,roles[k].name)) return "ScAr_member_identity_mismatch";
        out=static_cast<uint8_t>(k);
        break;
    }
    return nullptr;
}
struct Members433 { uintptr_t slots[mf::kMaxScoreAttribs]={}; };
static const char* scan(uintptr_t event, Row& r, bool& present,Members433* capture=nullptr) {
    const FeatMem m{state.base};
    mf::Attr a;
    if (const char* why=mf::findAttr(m,event,mf::kIdScAr,a)) return why;
    if (!a.found) return nullptr;
    present=true;
    if (!(a.flags & mf::kAttrIsObject))
        return "ScAr_not_direct_object";
    const uintptr_t cont=static_cast<uintptr_t>(a.value);
    uintptr_t vt=0, items=0;
    if (!m.obj(cont) || !m.rd(cont,&vt,sizeof(vt)) || !m.vtable301(vt))
        return "ScAr_container_unavailable";
    host16_write_core::Fnv h;
    h.add(cont); h.add(a.flags); h.add(vt);
    if (vt==m.base+mf::kArrayVt && m.rtti302(vt,mf::kArrayName302)) r.carrier=1;
    else if (vt==m.base+mf::kScoreCollection302 && mf::scoreCollection302(m,vt,0)) r.carrier=2;
    else {
        // As in P301 only a tag; never assume an array or inspect its data.
        if (const char* why=role(m,vt,r.tags[0])) return why;
        if (!r.tags[0] || r.tags[0]>=firstSymbol424) return "ScAr_container_unconfirmed";
        r.carrier=3; r.n=1; r.witness=h.h;
        return nullptr;
    }
    int32_t n=0;
    if (!m.rd(cont+mf::kArrCount,&n,sizeof(n)) || n<0 || static_cast<uint32_t>(n)>mf::kMaxScoreAttribs ||
        (n && (!m.rd(cont+mf::kArrItems,&items,sizeof(items)) || !items || (items&7) ||
               items>UINTPTR_MAX-static_cast<size_t>(n)*sizeof(uintptr_t))))
        return "ScAr_members_unavailable";
    h.add(n); h.add(items);
    for (int32_t j=0;j<n;++j) {
        uintptr_t item=0, tag=0;
        if (!m.rd(items+sizeof(item)*static_cast<size_t>(j),&item,sizeof(item)) ||
            !m.obj(item) || !m.rd(item,&tag,sizeof(tag)) || !m.vtable301(tag))
            return "ScAr_member_unavailable";
        h.add(item); h.add(tag);
        if (const char* why=role(m,tag,r.tags[j])) return why;
        if (capture && r.tags[j]>=firstSymbol424) {
            const unsigned index=static_cast<unsigned>(j);
            if (index>=mf::kMaxScoreAttribs) return "ScAr_member_out_of_range";
            capture->slots[index]=item;
        }
    }
    r.witness=h.h;
    r.n=static_cast<uint8_t>(n);
    return nullptr;
}
// The second existing walk visits notes and other score events separately.
// Each cursor advances in one direction. Store only actual note associations,
// explicit read failures and non-lyric score events. No additional Part walk.
static void observe(Span& span, uintptr_t owner, double tick, bool isNote,
                    uint8_t scoreType, bool muted, const char* failed, size_t* cursor=nullptr) {
    if (span.why) return;
    Row r{};
    bool present=false;
    r.why=failed ? failed : scan(owner,r,present);
    if (isNote && !r.why && !present) return;
    r.id=owner+0x20; r.tick=tick; r.isNote=isNote; r.scoreType=scoreType; r.muted=muted;
    if (!cursor) {
        if (!rows.room(used+1)) { span.why=host16_rows::kNoMemory; return; }
        rows[used++]=r; ++span.count;
        return;
    }
    while (*cursor<span.count && rows[span.first+*cursor].isNote!=isNote) ++*cursor;
    if (*cursor>=span.count) { span.why="ScAr_changed_during_read"; return; }
    const Row& a=rows[span.first+(*cursor)++];
    if (a.id!=r.id || a.tick!=r.tick || a.muted!=r.muted || a.scoreType!=r.scoreType ||
        a.witness!=r.witness || a.carrier!=r.carrier || a.n!=r.n || memcmp(a.tags,r.tags,sizeof(r.tags)) ||
        (a.why!=r.why && (!a.why || !r.why || strcmp(a.why,r.why))))
        span.why="ScAr_changed_during_read";
}
static void finish(Span& s, size_t cursor, bool isNote) {
    if (s.why) return;
    for (;cursor<s.count;++cursor) if (rows[s.first+cursor].isNote==isNote) {
        s.why="ScAr_changed_during_read"; return;
    }
}
static void emit(FILE* f,const Span& s) {
    fputs(",\"score_attachments\":{\"source\":\"ScAr_v1\"", f);
    if (s.why) {
        fputs(",\"unavailable_reason\":", f); js(f,s.why); fputc('}',f); return;
    }
    bool anySymbol424=false;
    fputs(",\"rows\":[", f);
    for (size_t i=0;i<s.count;++i) {
        const auto& r=rows[s.first+i];
        fprintf(f,"%s[\"%llx\",",i?",":"",static_cast<unsigned long long>(r.id));
        emitTick(f,r.tick);
        fputs(r.muted?",true,":",false,",f);
        if (r.isNote) fputs("null,",f);
        else fprintf(f,"%u,",static_cast<unsigned>(r.scoreType));
        if (r.why) { fputs("null,",f); js(f,r.why); }
        else {
            fputc('[',f);
            for (unsigned j=0;j<r.n;++j) {
                if (j) fputc(',',f);
                const auto tag424=r.tags[j];
                if (tag424>=firstSymbol424) anySymbol424=true;
                js(f,roles[tag424>=firstSymbol424?0:tag424].label);
            }
            fputs("],null",f);
        }
        fputc(',',f);
        if (r.why) fputs("null",f); else js(f,carriers[r.carrier]);
        fputc(']',f);
    }
    if (anySymbol424) {
        fputs("],\"symbol_members\":[",f);
        bool comma424=false;
        for (size_t i=0;i<s.count;++i) {
            const auto& r=rows[s.first+i];
            if (r.why) continue;
            for (unsigned j=0;j<r.n;++j) if (r.tags[j]>=firstSymbol424) {
                fprintf(f,"%s[\"%llx\",%u,",comma424?",":"",static_cast<unsigned long long>(r.id),j);
                js(f,roles[r.tags[j]].label);
                fputc(']',f);
                comma424=true;
            }
        }
    }
    fputs("]}",f);
}
} // namespace score402

struct PartRead {
    uintptr_t id = 0; int dirIndex = -1; const char* error = nullptr; unsigned firstRow = 0, count = 0; int expressionNotes = 0;
    const char* blockedRole301 = nullptr;
    bool incompleteLyric301 = false;
    unsigned nonLyric302 = 0;
    ScoreSiblings303 siblings303;
    // Compact carrier evidence for explicit score audits, never a row cap.
    unsigned carrierIndex301[4] = {}, carrierCount301 = 0;
    bool extraCarrier301 = false;
    unsigned firstLyric = 0, lyrics = 0;   // R19-N3: this part's lyric events (lyricRows[firstLyric .. +lyrics])
    double origin = 0, start = 0, length = 0, offset = 0; bool bounds = false; uintptr_t data = 0; Clock16 clock;   // start, length, offset: as stored
    score402::Span span402;
};
// Projection applies to optional detail only. Every parent, descendant and
// payload still participates in both full-frame reads and in the Part token.
struct ReadScope {
    bool editor = false;
    const mt::Filter* filter = nullptr;
    const Clock16* clock = nullptr;
    bool sharedContent = false;
    bool auditFlags296 = false;
    bool includes(const MRow& event) const {
        if (editor && !event.selected) return false;
        if (!filter) return true;
        if (!clock || clock->why) return false;
        mt::Row row; row.kind = event.kind; row.word = event.word; row.local = clock->at(event.local);
        return filter->accept(row, 0);
    }
};
#include "host16/host16_midi_content.inc"
#include "host16/host16_midi_binding.inc"
#include "host16/host16_midi_editor.inc"
static host16_rows::Table<PartRead> partReads; static unsigned partReadCount = 0;
static const char* decode(uintptr_t a, const EvClass& c, MRow& r, expr::Census* points=nullptr, const ReadScope& scope={}) {
    unsigned char b1[kNoteBlockBytes] = {}, b2[kNoteBlockBytes] = {};   // stack-bound: n <= kNoteBlockBytes (0xf0)
    const size_t n = c.kind == mt::Note ? kNoteBlockBytes : kEventHeadBytes;
    if (!rd(a, b1, n) || !rd(a, b2, n)) return c.kind == mt::Note ? "note_block_unreadable" : "event_block_unreadable";
    if (memcmp(b1, b2, n)) return "event_changed_during_read";   // torn: another host thread wrote it between the two reads
    r.id = a + 0x20; r.at = a; r.kind = c.kind;
    memcpy(&r.attrOwner, b1 + mf::kEvAttrList, sizeof(r.attrOwner));
    r.attrWhy = captureAttributes(r.attrOwner, r.attrHash);
    memcpy(r.block, b1 + kEvStart, sizeof(r.block));   // start @88 + channel / word / upper bytes @96: re-compared after the walk
    memcpy(&r.local, b1 + kEvStart, 8); if (!std::isfinite(r.local)) return "stored_tick_not_finite";
    { uint32_t fl = 0; memcpy(&fl, b1 + kEvFlags, 4); r.muted = ((fl >> 1) & 1) != 0; r.selected = (fl & 1u)!=0; }
    unsigned char ch = 0; uint16_t word = 0; double norm = 0;
    memcpy(&ch, b1 + kEvChannel, 1); memcpy(&word, b1 + kEvWord, 2); memcpy(&norm, b1 + kEvNorm, 8);
    if (!std::isfinite(norm) || norm < 0 || norm > 1) return c.kind == mt::Note ? "note_fields_unreadable" : c.kind == mt::CC ? "cc_fields_unreadable" : "family_raw_payload_out_of_range";
    r.word = word;   // the pitch filter applies to the parent before collecting its children
    const int value7 = norm <= 0.5 ? static_cast<int>(norm * 128.0) : static_cast<int>((norm - 0.5) * 126.0 + 0.5) + 64;   // the host convert7 (15 check)
    if (c.kind == mt::Note) {
        memcpy(&r.length, b1 + kNoteLength, 8); r.hasLength = true; if (!std::isfinite(r.length)) return "stored_length_not_finite";
        if (word > 127 || !std::isfinite(norm) || norm < 0 || norm > 1 || value7 < 0 || value7 > 127) return "note_fields_unreadable";
        uintptr_t ex = 0; memcpy(&ex, b1 + kNoteExpression, 8); r.expression = ex != 0; r.expressionOwner = ex;
        if (ex) {
            r.nested = expr::capture(expr::Native{},ex,points && scope.includes(r) ? points : nullptr,r.id,scope.sharedContent);
            if (r.nested.why && !strcmp(r.nested.why,"note_expression_list_changed_during_read")) return r.nested.why;
        }
        r.releaseByte = b1[kNoteRelease];
        static_assert(0xe8 + sizeof(r.releaseNorm) <= kNoteBlockBytes, "release in read window");
        memcpy(&r.releaseNorm, b1 + 0xe8, sizeof(r.releaseNorm));
        if (!std::isfinite(r.releaseNorm) || r.releaseNorm < 0 || r.releaseNorm > 1) return "note_release_normalized_unreadable";
    } else if (c.kind == mt::CC) {
        if (word > 127 || !std::isfinite(norm) || norm < 0 || norm > 1 || value7 < 0 || value7 > 127) return "cc_fields_unreadable";
    } else {
        if ((c.status == 0xa0 && word > 127) || ch > 15 || !std::isfinite(norm) || norm < 0 || norm > 1) return "family_raw_payload_out_of_range";
        if (value7 < 0 || value7 > 127) return "family_getter_value_out_of_range";
    }
    if (ch > 15) return "channel_fields_unreadable";
    r.channel = static_cast<int8_t>(ch); r.norm = norm;
    r.curveWhy = readCurveOwner(r, r.curveOwner, r.curve);
    if (r.curveWhy) { r.curve = mc::Curve{}; r.curve.shape = mc::Shape::Unknown; }
    return nullptr;
}
// R16-N12: a SysEx event (= 15 midi-part-tick.inc decode + sysex_payload_read.hpp capture, field for field): the
// event is identified like every other class (exact vtables @0 / @32 / @64 / @152 + RTTI, status byte +0x60 == 0xF0 as
// the ctor writes it), its head read twice; the row is ALWAYS returned (the part is never failed by a SysEx event).
// data1 = the byte count (capped 0xffff, as 15) only when the whole payload is captured as 15 captures it (PSysexChunk
// exact, count 0..65536, data non-null, every byte readable); otherwise data1 is null and the row names the reason.
static bool isSysex(uintptr_t a) {
    return heapObject(a) && vtIs(a, 0, kSysexVt0, kSysexClass, 0) && vtIs(a, 32, kSysexVt32, kSysexClass, 32) && vtIs(a, 64, kSysexVt64, kSysexClass, 64) &&
           vtIs(a, 152, kSysexVt152, kSysexClass, 152);
}
static unsigned char sysexBytes[kSysexMaxBytes];   // static: the 15 capture bound; never on the host thread's stack
static void sysexPayload(MRow& r, const ReadScope& scope) {
    r.payloadWhy = nullptr; r.chunk = r.sysexData = 0; r.sysexCount = -1;
    uintptr_t chunk = 0, data = 0; int32_t count = -1, count2 = -2;
    if (!rdv(r.at + kSysexChunk, chunk) || !heapObject(chunk) || !vtIs(chunk, 0, kSysexChunkVt, kSysexChunkClass, 0) ||
        !rdv(chunk + kChunkCount, count) || !rdv(chunk + kChunkCount, count2) || count != count2 || count < 0 || static_cast<uint32_t>(count) > kSysexMaxBytes) {
        r.payloadWhy = "bounded_original_PSysexChunk_required"; return;
    }
    if (!rdv(chunk + kChunkData, data) || (count && !data)) { r.payloadWhy = "sysex_chunk_byte_span_unavailable"; return; }
    if (count && !rd(data, sysexBytes, static_cast<size_t>(count))) { r.payloadWhy = "complete_sysex_bytes_unreadable"; return; }
    r.chunk = chunk; r.sysexData = data; r.sysexCount = count;
    r.word = static_cast<uint16_t>(count > 0xffff ? 0xffff : count);
    keepPayload(r, sysexBytes, static_cast<unsigned>(count), scope);
}
static const char* decodeSysex(uintptr_t a, MRow& r, const ReadScope& scope={}) {
    unsigned char b1[kEventHeadBytes] = {}, b2[kEventHeadBytes] = {};
    if (!rd(a, b1, sizeof(b1)) || !rd(a, b2, sizeof(b2))) return "event_block_unreadable";
    if (memcmp(b1, b2, sizeof(b1))) return "event_changed_during_read";
    if (b1[kEvChannel] != kSysexStatus) return "exact_Sysex_primary_generic_data_identity_required";   // +0x60 status (15 capture)
    r.id = a + 0x20; r.at = a; r.kind = mt::SysEx; r.sysex = true; r.channel = -1; r.norm = 0; r.word = 0;
    memcpy(&r.attrOwner, b1 + mf::kEvAttrList, sizeof(r.attrOwner));
    r.attrWhy = captureAttributes(r.attrOwner, r.attrHash);
    memcpy(r.block, b1 + kEvStart, sizeof(r.block));
    memcpy(&r.local, b1 + kEvStart, 8); if (!std::isfinite(r.local)) return "stored_tick_not_finite";
    { uint32_t fl = 0; memcpy(&fl, b1 + kEvFlags, 4); r.muted = ((fl >> 1) & 1) != 0; r.selected = (fl & 1u)!=0; }
    sysexPayload(r, scope);
    return nullptr;
}
#ifndef HOST16_MIDI_READ_TEST_STEP
#define HOST16_MIDI_READ_TEST_STEP(part, event) ((void)(part), (void)(event))
#endif
static void readEvents(PartRead& pr, const DirPart& dp, unsigned partNo,
                       const ReadScope& scope={}, expr::Census* points=nullptr, ScoreView301* view301=nullptr) {
    pr.firstRow = rowCount; pr.count = 0; pr.expressionNotes = 0;
    pr.firstLyric = lyricRowCount; pr.lyrics = 0;   // R19-N3
    pr.nonLyric302 = 0;
    const bool audit402=view301 && view301->attachments402 && !pr.clock.why;
    size_t noteCursor402=0, scoreCursor402=0;
    if (audit402) { pr.span402={}; pr.span402.first=score402::used; }
    auto inspectNote402=[&](const MRow& row, size_t* cursor) {
        if (row.kind==mt::Note && row.attrOwner && scope.includes(row))
            score402::observe(pr.span402,row.at,pr.clock.at(row.local),true,0,row.muted,row.attrWhy,cursor);
    };
    auto inspectScore402=[&](const OtherScore302& row, size_t* cursor) {
        const double tick=pr.clock.at(row.local);
        if (view301->inRange(tick))
            score402::observe(pr.span402,row.at,tick,false,row.type,(row.flags&2u)!=0,nullptr,cursor);
    };
    if (view301) otherScoreRows302.restart();
    uintptr_t mp = 0, head = 0, tail = 0;
    if (!rdv(dp.pe + kPeData, mp) || !heapObject(mp) || !vtIs(mp, 0, kMidiPartVt, kMidiPartClassName, 0)) { pr.error = "part_data_not_a_validated_midi_part"; return; }
    if (mp != dp.data) { pr.error = "part_changed_during_read"; return; }
    if (!rdv(mp + kListFirst, head) || !rdv(mp + kListLast, tail)) { pr.error = "part_event_links_unreadable"; return; }
    if (!head && tail) { pr.error = "first_event_null_last_set"; return; }
    uintptr_t prev = 0, at = head;
    for (unsigned n = 0; at; ++n) {
        HOST16_MIDI_READ_TEST_STEP(partNo, n);
        if (n >= kMaxPartEvents) { pr.error = "event_chain_longer_than_bound"; return; }
        if (rowCount >= kMaxRows) { pr.error = "request_row_bound_reached"; return; }
        uintptr_t vt = 0;
        if (!heapObject(at) || !rdv(at, vt) || rc::imageClass(state.report.image, vt) != rc::AddressClass::ImageReadOnly) { pr.error = "event_link_target_not_a_validated_object"; return; }   // freed / foreign memory: no read-only image vtable
        const EvClass* c = eventClass(at);
        const bool sysex = !c && isSysex(at);   // R16-N12: a SysEx event is a row, never the part's failure
        if (identityMismatch) return;
        bool lyric = false, otherScore302 = false;
        uint8_t scoreType302 = 0;
        if (!c && !sysex) {
            // Explicit read context only. No feature checks on MIDI-only
            // Parts, nor any new handling in a writer's default traversal.
            if (view301 && vt == state.base + mf::kScoreEventVt0) {
                if (!view301->pinned) {
                    if (const char* why = mf::pinsOk(FeatMem{state.base})) {
                        identityMismatch = true; identityWhy = why; return;
                    }
                    view301->pinned = true;
                }
                if (scoreKind302(at,scoreType302)) {
                    lyric = scoreType302 == mf::kLyricType;
                    otherScore302 = !lyric;
                }
                if (identityMismatch) return;
            }
            if (!lyric && !otherScore302) {
                if (view301 && view301->audit) pr.blockedRole301 = scoreRole301(at,vt,mp,prev);
                pr.error = "event_class_without_pinned_tick_layout"; return;
            }
        }
        uintptr_t p = 0, o = 0, nx = 0;
        if (!rdv(at + kPrev, p) || !rdv(at + kOwner, o) || !rdv(at + kNext, nx)) { pr.error = "event_links_unreadable"; return; }
        if (p != prev) { pr.error = "event_previous_link_mismatch"; return; }
        if (o != mp) { pr.error = "event_owner_is_not_this_part"; return; }
        if (lyric) {   // R19-N3: a lyric event is a lyric row (never a `rows` row); its links were validated above like every event's
            if (lyricRowCount >= kMaxLyricRows) { pr.error = "request_lyric_bound_reached"; return; }
            if (!lyricRows.room(lyricRowCount + 1ull)) { pr.error = host16_rows::kNoMemory; return; }
            LyricRow& lr = lyricRows[lyricRowCount]; lr.id = at + 0x20; lr.at = at; lr.previous = p; lr.next = nx;
            FeatMem m; m.base = state.base;
            if (const char* why = readScore301(m, at, lr.l, view301->text)) { pr.error = why; return; }
            if (view301->siblings303) pr.siblings303.add(at,scoreType302,lr.l.local,lr.l.muted,p,nx);
            if (view301->observed305) view301->observed305->add(at,scoreType302,lr.l.local,lr.l.muted);
            ++lyricRowCount; ++pr.lyrics;
        } else if (otherScore302) {
            // Reuse this short-lived buffer only until the second read of this
            // Part. No MIDI or lyric row is consumed by a non-lyric score event.
            if (!otherScoreRows302.room(pr.nonLyric302+1ull)) { pr.error=host16_rows::kNoMemory; return; }
            auto& h302=otherScoreRows302[pr.nonLyric302];
            h302.at=at; h302.previous=p; h302.next=nx; h302.type=scoreType302;
            if (!rdv(at+mf::kScoreStart,h302.local) || !rdv(at+mf::kEvFlagsWord,h302.flags)) {
                pr.error="score_header_unreadable"; return;
            }
            if (!(h302.local>=-1e15 && h302.local<=1e15)) { pr.error="stored_tick_not_finite"; return; }
            if (view301->siblings303) pr.siblings303.add(at,scoreType302,h302.local,(h302.flags&2u)!=0,p,nx);
            if (view301->observed305) view301->observed305->add(at,scoreType302,h302.local,(h302.flags&2u)!=0);
            if (audit402) inspectScore402(h302,nullptr);
            ++pr.nonLyric302;
        } else {
        if (!midiRows().room(rowCount + 1ull)) { pr.error = host16_rows::kNoMemory; return; }
        MRow& r = midiRows()[rowCount]; r = MRow{};
        if (const char* why = sysex ? decodeSysex(at, r, scope) : decode(at, *c, r, points, scope)) { pr.error = why; return; }
        r.previous = p; r.next = nx;
        if (r.expression) ++pr.expressionNotes;
        if (audit402) inspectNote402(r,nullptr);
        if (strumOn && wantStrum && r.kind == mt::Note) {   // R19-N3: strum offsets (memory only; a failure is named per note)
            FeatMem m; m.base = state.base;
            const mf::Strum s = mf::readStrum(m, at);
            r.strumAny = s.any; r.strumStored = s.stored; r.strumStart = s.start; r.strumLength = s.length; r.strumWhy = s.why;
        }
        ++rowCount; ++pr.count;
        }
        if (at == tail) { if (nx) { pr.error = "last_event_has_next"; return; } break; }
        if (!nx) { pr.error = "null_next_before_last_event"; return; }
        prev = at; at = nx;
    }
    // duplicate identities (15: duplicate_event_identity) -- a sorted copy of this part's ids
    static host16_rows::Table<uintptr_t> idRows; idRows.restart(); if (!idRows.room(pr.count)) { pr.error = host16_rows::kNoMemory; return; }
    uintptr_t* const ids = idRows;
    for (unsigned i = 0; i < pr.count && i < kMaxPartEvents; ++i) ids[i] = midiRows()[pr.firstRow + i].id;
    std::sort(ids, ids + (pr.count < kMaxPartEvents ? pr.count : kMaxPartEvents));
    for (unsigned i = 1; i < pr.count && i < kMaxPartEvents; ++i) if (ids[i] == ids[i - 1]) { pr.error = "duplicate_event_identity"; return; }
    // torn (events): every event's decoded window is read again after the walk; a write by another host thread since
    // its decode (the part edited while it was read) refuses the part
    for (unsigned i = 0; i < pr.count && pr.firstRow + i < kMaxRows; ++i) {
        const MRow& r = midiRows()[pr.firstRow + i];
        if (!unchanged(r, mp, r.previous, r.next, scope.editor || scope.auditFlags296)) { pr.error = "event_changed_during_read"; return; }
        if (audit402) inspectNote402(r,&noteCursor402);
        // The second ordinary read already confirmed identity, note ->
        // owner, and the original frame. Check the whole extra frame too.
        if (points && r.nested.projection252!=~0u) {
            const auto& before252=points->present(r.nested);
            const auto again252=expr::readProvider252(expr::Native{},r.expressionOwner,nullptr,r.id);
            if (!expr::same(before252,again252) || before252.provider252Seen!=again252.provider252Seen ||
                before252.nxp252Seen!=again252.nxp252Seen ||
                (before252.why && !strcmp(before252.why,"note_expression_list_changed_during_read"))) {
                pr.error="event_changed_during_read"; return;
            }
        }
    }
    for (unsigned i = 0; i < pr.lyrics && pr.firstLyric + i < kMaxLyricRows; ++i) {   // R19-N3: lyric tick / mute unchanged
        LyricRow& lr = lyricRows[pr.firstLyric + i];
        uintptr_t ownerNow = 0, prevNow = 0, nextNow = 0;
        FeatMem witness; witness.base = state.base;
        mf::Lyric value;
        if (!isLyricAt(lr.at) || !rdv(lr.at+kOwner,ownerNow) || ownerNow!=mp ||
            !rdv(lr.at+kPrev,prevNow) || prevNow!=lr.previous || !rdv(lr.at+kNext,nextNow) || nextNow!=lr.next ||
            !view301 || readScore301(witness, lr.at, value, view301->text) ||
            value.local!=lr.l.local || value.muted!=lr.l.muted ||
            (view301->text && !mf::sameLyricSource301(lr.l,value)) ||
            value.type!=lr.l.type || value.durationPpq!=lr.l.durationPpq || value.truncated!=lr.l.truncated ||
            value.chars!=lr.l.chars || memcmp(value.text,lr.l.text,sizeof(char16_t)*value.chars)) {
            pr.error = "lyric_event_changed_during_read"; return;
        }
        if (view301->text && !pr.clock.why && (view301->audit || lr.l.why)) {
            const double abs301 = pr.clock.at(lr.l.local);
            if (view301->inRange(abs301)) {
                if (lr.l.why) pr.incompleteLyric301 = true;
                if (!view301->audit) continue;
                bool seen301 = false;
                for (unsigned j=0; j < 4 && j < pr.carrierCount301; ++j)
                    if (mf::sameLyricCarrier301(lyricRows[pr.carrierIndex301[j]].l,lr.l)) { seen301=true; break; }
                if (!seen301) {
                    const unsigned slot301 = pr.carrierCount301;
                    if (slot301 < 4) {
                        observeLyricCarrier301(lr.l);
                        pr.carrierIndex301[slot301] = pr.firstLyric+i;
                        ++pr.carrierCount301;
                    } else pr.extraCarrier301=true;
                }
            }
        }
    }
    for (unsigned i=0; i<pr.nonLyric302; ++i) {
        if (!view301 || !sameOtherScore302(otherScoreRows302[i],mp)) {
            pr.error="score_event_changed_during_read"; return;
        }
        if (audit402) inspectScore402(otherScoreRows302[i],&scoreCursor402);
    }

    if (audit402) {
        score402::finish(pr.span402,noteCursor402,true);
        score402::finish(pr.span402,scoreCursor402,false);
    }
    // torn: the part's links and stored geometry are read again and must be what the walk used
    uintptr_t mp2 = 0, head2 = 0, tail2 = 0; double g[3] = {};
    if (!rdv(dp.pe + kPeData, mp2) || !rdv(mp + kListFirst, head2) || !rdv(mp + kListLast, tail2) || !rd(dp.pe + kPeOffset, g, sizeof(g)) ||
        mp2 != mp || head2 != head || tail2 != tail || !(g[0] == dp.offset) || !(g[1] == dp.start) || !(g[2] == dp.length) ||
        !vtIs(mp, 0, kMidiPartVt, kMidiPartClassName, 0) || !isPartEvent(dp.pe)) { pr.error = "part_changed_during_read"; return; }   // + still alive (vtables)
}

// ── request grammar (= 15 midi_part_tick::parseRead; positions parsed in all three units, resolved by tickOf below) ──
// The directory already enumerated Part headers for this request. Inspect only
// their selection bits when no Part ID was supplied. Never walk other Parts' events.
static const char* selectedMidiPart298(const Directory& d, uintptr_t& result298) {
    if (!directoryCoversMidi(d)) return "selected_midi_part_scope_incomplete";
    uintptr_t candidate298=0;
    for (unsigned i=0;i<d.partCount;++i) {
        const auto pe298=d.parts[i].pe;
        uint32_t flags298=0;
        if (!pe298 || !rdv(pe298+mdp::kFlags,flags298)) return "selected_midi_part_flags_unavailable";
        if (!(flags298&mdp::kSelectedBit)) continue;
        if (candidate298) return "multiple_midi_parts_selected";
        candidate298=pe298+mdp::kGeneric;
    }
    if (!candidate298) return "no_midi_part_selected";
    if (result298 && result298!=candidate298) return "selected_midi_part_changed_during_read";
    result298=candidate298;
    return nullptr;
}

// A missing top-level window is normal when the piano roll is docked.
// Reuse the active project's directory and only the selected events in its
// single selected MIDI Part. Do not manufacture a context or window. The
// ordinary selection filter and command's project/selection checks still apply.
namespace piano {
static const char* captureEvents(const Directory& directory,Binding& out, Search252* summary=nullptr) {
    const char* why = capture(directory,out,summary);
    if (!why || strcmp(why,"no_current_piano_editor_for_active_project")!=0) return why;
    uintptr_t id=0;
    const char* selection=selectedMidiPart298(directory,id);
    if (selection) return selection;
    out=Binding{};
    out.primary=id-mdp::kGeneric;
    out.eventMarks=true;
    return nullptr;
}
}
// This evidence refers to the Part and the event flags only. It neither
// identifies an editor nor supplies an editor selection stamp to a writer.
static void emitMarked298(FILE* f,uintptr_t root298,bool implicit298,const PartRead& pr,const ReadScope& scope) {
    fprintf(f,",\"selection_scope\":\"part_selection\",\"selection_complete\":true,"
              "\"selection_source\":\"native_midi_event_selected_bit\","
              "\"selection_part_source\":\"%s\",\"selection_root\":\"%llx\","
              "\"selection_part_id\":\"%llx\",\"selected_event_ids\":[",
              implicit298?"single_selected_midi_part":"explicit_part",
              static_cast<unsigned long long>(root298),static_cast<unsigned long long>(pr.id));
    bool comma298=false;
    for (unsigned j=0;j<pr.count;++j) {
        const auto& event298=midiRows()[pr.firstRow+j];
        if (!scope.includes(event298)) continue;
        fprintf(f,"%s\"%llx\"",comma298?",":"",static_cast<unsigned long long>(event298.id));
        comma298=true;
    }
    fputc(']',f);
}

// One requested family or the ordered union of non-CC lanes. The Part, time
// domains, cohort, score, shared-owner and content witnesses are unchanged.
struct RowPage310 {
    static constexpr int kLanes311 = static_cast<int>(mt::Other) + 1;  // a filter, not an event kind
    std::string query;
    int kind=0, offset=0, limit=0, channel=0, controller=-1, witnesses=0;
    bool hasLow=false, hasHigh=false;
    double low=0, high=0;
    bool parse(std::string_view value) {
        const auto v = mt::split(value, ',');
        if (kind || v.size()!=8) return false;
        if (v[0]=="lanes") kind=kLanes311;
        else if (!(kind=mt::kindFromName(v[0])) || kind>mt::SysEx) return false;
        if (!mt::parseSmall(v[1],0,2147483647,offset) || !mt::parseSmall(v[2],0,2147483647,limit) ||
            !mt::parseSmall(v[3],0,16,channel) || !mt::parseSmall(v[4],-1,127,controller) ||
            (kind!=mt::CC && controller!=-1) || !mt::parseSmall(v[7],0,1,witnesses)) return false;
        auto edge = [](std::string_view text, bool& present, double& tick) {
            if (text=="*") return true;
            if (text.empty() || text.size()>64) return false;
            std::string s(text);
            char* end=nullptr;
            tick = std::strtod(s.c_str(), &end);
            present = end==s.c_str()+s.size() && std::isfinite(tick);
            return present;
        };
        if (!edge(v[5],hasLow,low) || !edge(v[6],hasHigh,high)) return false;
        query.assign(value.data(),value.size());
        return true;
    }
    struct Counts { unsigned total=0, matched=0; };
    bool family311(const MRow& r) const {
        if (kind==kLanes311) return r.kind==mt::Program || r.kind==mt::Pressure || r.kind==mt::PitchBend ||
                                   r.kind==mt::PolyPressure || r.kind==mt::SysEx;
        return r.kind==kind && (controller<0 || r.word==controller);
    }
    bool matches311(const MRow& r, double tick) const {
        return (!channel || (!r.sysex && r.channel+1==channel)) &&
               (!hasLow || tick>=low) && (!hasHigh || tick<high);
    }
    bool includes(const MRow& r, double tick, Counts& counts) const {
        if (!kind) return true;
        if (!family311(r)) return false;
        ++counts.total;
        if (!matches311(r,tick)) return false;
        const int index=static_cast<int>(counts.matched++);
        return index>=offset && (!limit || index-offset<limit);
    }
};

struct ReadRequest { RowPage310 page310; bool owner310=false; bool scoreSiblings303=false; uintptr_t editorRoot=0, auditRoot296=0; uintptr_t markedRoot298=0; bool implicit298=false; bool expressionPoints=false, snapshot321=false; bool boundsOnly200=false;
                     std::vector<uintptr_t> parts; pw::Pos from, to; mt::Filter filter; bool seconds = true, cohort = false, details = false; const char* error = nullptr;
                     bool lyrics = false, strum = false, lyricAudit = false, strumAudit = false; };   // R19-N3: lyrics=1 / strum=1 (keys known only when the build flag is on)
static std::vector<std::string_view> sections(std::string_view w) {
    std::vector<std::string_view> o; size_t b = 0;
    for (size_t i = 0; i <= w.size(); ++i) {
        if (i < w.size() && w[i] != ':') continue;
        if (i < w.size() && i >= 2 && w[i - 2] == '=' && (w[i - 1] == 't' || w[i - 1] == 'b' || w[i - 1] == 's')) continue;
        o.push_back(w.substr(b, i - b)); b = i + 1;
    }
    return o;
}
static bool parseRead(std::string_view w, ReadRequest& r) {
    bool eventOption200=false, specified298=false;
    auto no = [&](const char* e) { r.error = e; return false; };
    for (auto sec : sections(w)) {
        auto eq = sec.find('='); if (sec.empty() || eq == std::string_view::npos) return no("section_without_value");
        auto k = sec.substr(0, eq), v = sec.substr(eq + 1);
        if (k=="bounds_only") {
            if (v!="1" || r.boundsOnly200) return no("invalid_bounds_only");
            r.boundsOnly200=true;
            continue;
        }
        if (k!="parts" && k!="part_id") eventOption200=true; else specified298=true;
        if (k == "parts" || k == "part_id") { for (auto x : mt::split(v, ',')) { uintptr_t id = 0; if (!mt::parseHex(x, id)) return no("invalid_part_id"); r.parts.push_back(id); } }
        else if (k == "kinds") { for (auto x : mt::split(v, ',')) { int kd = mt::kindFromName(x); if (!kd || kd > mt::SysEx) return no("unknown_kind"); r.filter.kinds |= 1u << kd; } }
        else if (k == "cc") { for (auto x : mt::split(v, ',')) { int n = 0; if (!mt::parseSmall(x, 0, 127, n)) return no("invalid_cc_number"); r.filter.controllers.push_back(n); } }
        else if (k == "pitch") { auto d = v.find('-'); if (d == std::string_view::npos || !mt::parseSmall(v.substr(0, d), 0, 127, r.filter.pitchLo) || !mt::parseSmall(v.substr(d + 1), 0, 127, r.filter.pitchHi) || r.filter.pitchLo > r.filter.pitchHi) return no("invalid_pitch_range"); r.filter.hasPitch = true; }
        else if (k == "seconds") { if (v != "0" && v != "1") return no("seconds_0_or_1"); r.seconds = v == "1"; }
        else if (k == "details") { if (v != "0" && v != "1") return no("details_0_or_1"); r.details = v == "1"; }
        else if (k == "part_owner") {
            if (v!="1" || r.owner310) return no("invalid_part_owner");
            r.owner310=true;
        }
        else if (k == "row_page") {
            if (!r.page310.parse(v)) return no("invalid_row_page");
        }
        else if (k == "score_siblings") {
            if (v!="1" || r.scoreSiblings303) return no("score_siblings_expected_once_with_1");
            r.scoreSiblings303=true;
        }
        // Explicit Part observation, never a fallback for editor_root.
        else if (k == "od2_root") {
            if (r.auditRoot296 || !mt::parseHex(v,r.auditRoot296) || !r.auditRoot296) return no("invalid_od2_root");
        }
        else if (k == "marked_root") {
            if (r.markedRoot298 || !mt::parseHex(v,r.markedRoot298) || !r.markedRoot298) return no("invalid_marked_project");
        }
        else if (k == "editor_root") {
            if (r.editorRoot || !mt::parseHex(v,r.editorRoot) || !r.editorRoot) return no("invalid_editor_project");
        }
        else if (k == "expression_snapshot") {
            if (v!="1" || r.snapshot321) return no("expression_snapshot_expected_once_with_1");
            r.snapshot321=true;
        }
        else if (k == "expression_points") {
            if (v!="0" && v!="1") return no("expression_points_0_or_1");
            r.expressionPoints=v=="1";
        }
        else if (k == "cohort") { if (v != "0" && v != "1") return no("cohort_0_or_1"); r.cohort = v == "1"; }
        else if (k == "from" || k == "to") { pw::Pos& p = k == "from" ? r.from : r.to; if (!pw::parse(v, p)) return no("invalid_range_position"); }
        else if (k == "lyrics" && v == "audit") { r.lyrics = r.lyricAudit = true; }   // R19-I
        else if (k == "strum" && v == "audit") { r.strum = r.strumAudit = true; }     // R19-I
        else if (mf::kLyricRead && k == "lyrics") { if (v != "0" && v != "1") return no("lyrics_0_or_1"); r.lyrics = v == "1"; }   // R19-N3
        else if (mf::kStrumRead && k == "strum") { if (v != "0" && v != "1") return no("strum_0_or_1"); r.strum = v == "1"; }      // R19-N3
        else return no("unknown_section");
    }
    if (r.boundsOnly200 && eventOption200) return no("bounds_only_requires_unfiltered_part_ids");
    // Exactly one active Part, as D156 editor_selection. Resolve it inside the same read.
    if (r.auditRoot296 && r.editorRoot) return no("od2_observes_explicit_parts_only");
    if (r.markedRoot298) {
        if (r.editorRoot || r.auditRoot296) return no("incompatible_midi_selection_scopes");
        if (!specified298) { r.implicit298=true; r.parts.push_back(0); }
        else if (r.parts.size()!=1 || !r.parts[0]) return no("one_marked_midi_part_required");
    }
    if (r.editorRoot && r.parts.empty()) r.parts.push_back(0);
    if (r.parts.empty()) return no("parts_required");
    if (r.snapshot321 && (!r.details || r.parts.size()!=1 || r.expressionPoints))
        return no("expression_snapshot_requires_one_detail_read");
    // A page has its own family, channel and range. Selection, score and
    // standalone expression requests keep their dedicated wire contracts.
    if (r.page310.kind && (r.parts.size()!=1 || !r.details || r.boundsOnly200 || r.expressionPoints ||
            r.editorRoot || r.markedRoot298 || r.auditRoot296 || r.lyrics || r.strumAudit || r.scoreSiblings303 ||
            r.filter.kinds || !r.filter.controllers.empty() || r.filter.hasPitch ||
            r.from.unit!=pw::Unit::None || r.to.unit!=pw::Unit::None))
        return no("row_page_requires_one_detailed_part");
    if ((r.editorRoot || r.expressionPoints || r.owner310) && r.parts.size()!=1) return no("one_current_part_required");
    if (r.parts.size() > kMaxRequestParts) return no("too_many_parts_for_one_request_on_build");
    return true;
}
// = 15 positionToTick (position-wire-native.inc). R14-A: bars.beats through the signature list read by the time base
// (tbr::meter, the 15 Meter, anchored exactly as 15 anchors it) and seconds through the tempo replica's inverse (the
// host's slot 5 arithmetic); called after tbr::readTimeBase. The 15 error names.
static bool tickOf(const pw::Pos& p, double& tick, const char** why) {
    if (p.unit == pw::Unit::Tick) { tick = static_cast<double>(p.tick); return true; }
    if (p.unit == pw::Unit::BarsBeats) {
        if (!tbr::meterOk) { *why = "bars_beats_needs_complete_time_signature_list"; return false; }
        long long n = 0; if (!pw::barsBeatsToTick(tbr::meterStore(), p.bar, p.beat, p.sub, n, why)) return false;
        tick = static_cast<double>(n); return true;
    }
    if (p.unit == pw::Unit::Seconds) {
        if (!tbr::tempo.secondsOk) { *why = tbr::tempo.secondsWhy ? tbr::tempo.secondsWhy : "tempo_map_unavailable"; return false; }
        tick = tbr::toTick(p.seconds);
        if (!std::isfinite(tick)) { *why = "seconds_to_tick_unrepresentable"; return false; }
        return true;
    }
    *why = "position_required";
    return false;
}

// ── shared request frame: busy / latch / signature / registry / guarded walk ──
static void refuseLatched(FILE* f) {
    fputs("\"ok\":false,\"read_only\":true,\"executed\":false,\"host_calls_this_request\":0,\"error\":\"midi_read_refused_after_host_fault_or_exception\",\"latched\":true,\"project_touched\":false}", f);
}
static void emitHostCalls(FILE* f) {   // = 15 emitCalls with every counter 0 (memory only)
    fputs("\"host_calls\":{\"whole_part_walks\":0,\"iterator\":0,\"query\":0,\"getter\":0,\"tempo_map\":0,\"stage\":0,\"part_resolutions\":0,\"total\":0}", f);
}
// R14-A: bbt when the signature list is anchored, seconds when the tempo replica is confirmed AND seconds were asked for
// (= 15: meter / secondsFromMap); otherwise null, as 15 emits them without meter / map.
static bool secondsOn = false;
// A path is built from the current directory, never copied from the client.
// Root ordinals are preserved; each direct child run is contiguous.
static bool boundsPath200(const Directory& d, const DirPart& dp, FILE* output) {
    unsigned route[kDirMaxDepth + 2] = {};
    unsigned used=0, ti=dp.track;
    if (d.torn || ti>=d.trackCount || ti>=kMaxTracks) return false;
    const auto& owner200=d.tracks[ti];
    if (!owner200.midi || owner200.container!=dp.list || dp.index>=owner200.partCount ||
        owner200.firstPart+dp.index>=d.partCount || d.parts[owner200.firstPart+dp.index].pe!=dp.pe) return false;
    route[used++]=dp.index;
    for (;;) {
        if (used>=kDirMaxDepth+2) return false;
        const auto& row200=d.tracks[ti];
        const unsigned parent200=row200.parent;
        if (!output) {
            // Validate only this path, even in a partially opaque directory.
            uintptr_t ownerNow=0, listNow=0;
            if (!rdv(row200.node+kOwner,ownerNow) || ownerNow!=row200.ownerList ||
                !rdv(row200.node+kTrackPartList,listNow) || listNow!=row200.container) return false;
        }
        if (parent200==kMaxTracks) {
            if (ti>=d.rootCount || row200.ownerList!=d.rootList) return false;
            route[used++]=ti;
            break;
        }
        if (parent200>=ti || parent200>=kMaxTracks || parent200>=d.trackCount) return false;
        const auto& folder200=d.tracks[parent200];
        if (!folder200.folder || folder200.container!=row200.ownerList || ti<folder200.firstChild ||
            ti-folder200.firstChild>=folder200.childCount) return false;
        route[used++]=ti-folder200.firstChild;
        ti=parent200;
    }
    if (output) {
        fputs(",\"part_path\":\"",output);
        while (used) { --used; fprintf(output,"%u%s",route[used],used ? "." : ""); }
        fputc('"',output);
    }
    return true;
}

static void emitSec(FILE* f, const char* key, double tick) { pw::emit(f, key, tick, tbr::meterOk ? &tbr::meterStore() : nullptr, secondsOn ? tbr::toSeconds(tick) : 0, secondsOn); }
static void emitTick(FILE* f, double t) { if (pw::integralTick(t)) fprintf(f, "%lld", static_cast<long long>(t)); else fprintf(f, "%.17g", t); }

namespace score402 {
struct Hit433 {
    uintptr_t note=0; // reference already emitted by the MIDI reader
    unsigned index=0, tag=0, ordinal=0;
    bool incomplete=false;
    std::string name;
};
struct Matches433 {
    bool requested=false, note438=false, direction438=false;
    const char* issue=nullptr;
    unsigned pool=0;
    std::string mapName;
    std::vector<Hit433> hits, directions438;
};
static const char* associate433(uintptr_t,const DirPart&,const PartRead&,Matches433&);
static void emitMatches433(FILE* f,const Matches433& out,bool direction438=false) {
    if (!(direction438?out.direction438:out.note438)) return;
    fputs(direction438?",\"direction_articulations\":{":",\"note_articulations\":{",f);
    fputs("\"source\":\"USlotVisuals.matches\"",f);
    if (out.issue) {
        fputs(",\"unavailable_reason\":",f);
        js(f,out.issue);
        fputc('}',f);
        return;
    }
    fprintf(f,",\"pool_ordinal\":%u,\"map_name\":",out.pool);
    js(f,out.mapName.c_str());
    fputs(",\"rows\":[",f);
    bool comma=false;
    for (const auto& hit:(direction438?out.directions438:out.hits)) {
        fprintf(f,"%s{\"event_id\":\"%llx\",\"member_ordinal\":%u,\"attribute_type\":",
                comma?",":"",static_cast<unsigned long long>(hit.note),hit.index+1);
        js(f,roles[hit.tag].label);
        fputs(",\"state\":",f);
        js(f,hit.incomplete?"unavailable":hit.ordinal?"mapped":"unmapped");
        if (hit.ordinal) {
            fprintf(f,",\"map_ordinal\":%u,\"name\":",hit.ordinal);
            if (!hit.name.empty()) js(f,hit.name.c_str()); else fputs("null",f);
        }
        fputc('}',f);
        comma=true;
    }
    fputs("]}",f);
}
} // namespace score402
}  // namespace mr

// read_midi_parts on 16 (level 0, memory). Reply = the 15 reply (midi-part-tick.inc inspectReadParts) with every value
// the 16 path cannot read emitted as 15 emits it when absent, plus trailing 16 members (memory_only, unavailable_on_build).
static void opReadMidiParts(FILE* f, const char* op) {
    using namespace mr;
    const unsigned long long callsBefore = state.hostCalls;
    const size_t n = host_profile::operationNameLength(op);
    const char* arg = op[n] == ':' ? op + n + 1 : op + n;
    static ReadRequest req; req = ReadRequest{};
    if (!parseRead(arg, req)) {
        fputs("\"ok\":false,\"error\":", f); js(f, req.error ? req.error : "invalid_request");
        fputs(",\"grammar\":\"read_midi_parts:parts=<hex>[,<hex>]:from=t:<tick>|b:<bar.beat.tick>|<seconds>:to=...:kinds=note,cc,program,pressure,pitch_bend,poly_pressure,sysex:cc=1,7:pitch=36-60:seconds=0|1:cohort=0|1:details=0|1:expression_points=0|1 or expression_snapshot=1 (single detailed Part) or read_midi_parts:marked_root=<hex>[:part_id=<hex>][:details=1][:expression_points=1] or read_midi_parts:editor_root=<hex>[:part_id=<hex>]:details=1[:expression_points=1]\",\"project_touched\":false}", f);
        return;
    }
    const char* why = nullptr; double fromTick = 0, toTick = 0;
    if (state.processLatched || state.hostFault) { refuseLatched(f); return; }
    if (const char* busy = state.sigTicks >= 2 ? hostBusyReason() : hostUiBusyReason()) { state.lastBusy = busy; ++state.busyDeferrals; emitBusy(f); return; }
    noteActivity(); gateLogReset();
    const RegistrySignature sigBefore = readSignature();
    static Registry g;
    if (!guardedRegistry(g)) {
        if (g.identityMismatch) latch("4_registry", g.error);
        fputs("\"ok\":false,\"read_only\":true,\"error\":", f); js(f, g.error ? g.error : "registry_unavailable"); fputs(",\"project_touched\":false}", f); return;
    }
    if (!g.activeRoot) { fputs("\"ok\":false,\"error\":\"no_current_project\",\"project_touched\":false}", f); return; }
    QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&t0);
    // R14-A: the time base (tempo + signatures) of the active project, in its OWN guarded window: a fault there makes
    // bbt / seconds unavailable (named), never the rows.
    tbr::resetTimeBase();
    auto timeBase = [&] { NativeRegionCacheScope regions; tbr::readTimeBase(g.activeRoot); };
    if (!H16_GUARD(timeBase, "host16_timebase_read")) tbr::markFault();
    if (req.from.unit != pw::Unit::None) { if (!tickOf(req.from, fromTick, &why)) { fputs("\"ok\":false,\"error\":", f); js(f, why); fputs(",\"project_touched\":false}", f); return; } req.filter.hasFrom = true; req.filter.from = fromTick; }
    if (req.to.unit != pw::Unit::None) { if (!tickOf(req.to, toTick, &why)) { fputs("\"ok\":false,\"error\":", f); js(f, why); fputs(",\"project_touched\":false}", f); return; } req.filter.hasTo = true; req.filter.to = toTick; }
    secondsOn = req.seconds && tbr::tempo.secondsOk;
    piano::Binding beforeEditor;
    piano::Search252 observer252;
    static piano::Audit296 audit296;
    const char* desktopError296=nullptr;
    static expr::Census expression;
    expression.restart();
    // Only the projection table changes. Raw nested rows remain the
    // token source. Do not request point output, change the score scope or
    // require a second read from the client.
    expression.project252=req.expressionPoints || req.snapshot321;
    score402::Matches433 associations433;
    uintptr_t ownerRef241=0;
    const char* ownerFamily241=nullptr;
    const char* error = nullptr;
    auto body = [&] {
        NativeRegionCacheScope regions;
        lyricClassesUsed301 = 0; verdictCount = 0; identityMismatch = false; identityWhy = nullptr; rowCount = 0; partReadCount = 0; midiRows().restart(); restartCohorts();
        beginDetails(req.details);
        lyricRows.restart(); lyricRowCount = 0; wantStrum = req.strum; lyricOn = req.lyrics && !req.boundsOnly200 && !req.editorRoot && !req.markedRoot298; strumOn = req.strum && (mf::kStrumRead || req.strumAudit);   // R19-N3
        if (!pinsOk()) { error = pinFailure; identityMismatch = true; identityWhy = pinFailure; return; }
        if (lyricOn || strumOn) {   // Ordinary, unadorned MIDI checks these lazily at its first score header.
            FeatMem m; m.base = state.base;
            if (const char* why = mf::pinsOk(m)) { error = why; identityMismatch = true; identityWhy = why; return; }
        }
        readDirectory(dir, g);
        if (!dir.ok) { error = dir.error; return; }
        if (req.markedRoot298) {
            if (req.markedRoot298!=g.activeRoot) { error="marked_project_changed"; return; }
            if (req.implicit298 && (error=selectedMidiPart298(dir,req.parts[0]))!=nullptr) return;
        }
        if (req.auditRoot296) {
            if (req.auditRoot296!=g.activeRoot) { error="editor_project_changed"; return; }
            audit296.start(g.activeRoot);
            observer252.audit296=&audit296;
            desktopError296=piano::capture(dir,beforeEditor,&observer252);
        }
        if (req.editorRoot) {
            if (req.editorRoot!=g.activeRoot) { error="editor_project_changed"; return; }
            if (const char* failure=piano::captureEvents(dir,beforeEditor,&observer252)) { error=failure; return; }
            const uintptr_t active=beforeEditor.primary+0x20;
            if (req.parts[0] && req.parts[0]!=active) { error="requested_part_not_current_in_key_editor"; return; }
            req.parts[0]=active;
        }
        const bool scoreText301 = lyricOn;
        ScoreView301 view301{lyricOn || strumOn, scoreText301, scoreText301 && req.lyricAudit, &req.filter};
        view301.attachments402=scoreText301 && !req.auditRoot296;
        score402::start();
        view301.siblings303=req.scoreSiblings303 && !req.editorRoot && !req.markedRoot298 &&
            !req.auditRoot296 && !req.expressionPoints && !req.lyrics && !req.strum;
        partReads.restart(); if (!partReads.room(req.parts.size())) { error = host16_rows::kNoMemory; return; }
        for (size_t i = 0; i < req.parts.size() && i < kMaxRequestParts; ++i) {
            if (partReadCount >= kMaxRequestParts) break;
            PartRead& pr = partReads[partReadCount++]; rc::resetInPlace(pr); pr.id = req.parts[i];
            for (unsigned k = 0; k < dir.partCount && k < kMaxDirParts; ++k) if (dir.parts[k].pe + 0x20 == pr.id) { pr.dirIndex = static_cast<int>(k); break; }   // compared, never read
            if (pr.dirIndex < 0) {
                pr.error = !dir.partsComplete ? "part_list_of_a_midi_track_invalid_part_not_resolvable"
                         : !directoryCoversMidi(dir) ? "part_not_found_in_listed_root_tracks_folder_children_unavailable_on_build"
                         : "part_resolution_failed";
                continue;
            }
            const DirPart& dp = dir.parts[pr.dirIndex];
            if (!dp.geometry) { pr.error = "part_geometry_unreadable"; continue; }
            pr.start = dp.start; pr.length = dp.length; pr.offset = dp.offset; pr.bounds = true; pr.data = dp.data;
            if (req.boundsOnly200) {
                if (!heapObject(dp.data) || !vtIs(dp.data,0,kMidiPartVt,kMidiPartClassName,0)) {
                    pr.error="part_data_not_a_validated_midi_part"; continue;
                }
                clockOf(dp,pr.clock); pr.origin=pr.clock.origin; pr.error=pr.clock.why;
                // Only the content container's domain is required. Do not walk
                // event links, build row/selection buffers, or issue edit tokens.
                continue;
            }
            clockOf(dp, pr.clock); pr.origin = pr.clock.origin;
            const ReadScope scope{req.editorRoot != 0 || req.markedRoot298 != 0, &req.filter, &pr.clock,true,req.auditRoot296!=0};
            readEvents(pr, dp, static_cast<unsigned>(i), scope, expression.project252 ? &expression : nullptr, &view301);
            if (identityMismatch) return;
            if (!pr.error) pr.error = pr.clock.why;
            if (!pr.error) lengthDomains(midiRows() + pr.firstRow, pr.count, pr.clock);
        }
        if (req.editorRoot) {
            piano::Binding afterEditor;
            if (piano::captureEvents(dir,afterEditor) || !afterEditor.same(beforeEditor)) { error="editor_context_changed_during_read"; return; }
        }
        if (req.markedRoot298) { HOST16_MIDI_READ_TEST_STEP(0u,~0u); }
        validateCohortData(dir);   // cohort=0 suppresses display, never weakens expected_part
        if (req.markedRoot298 && dir.torn) { error="marked_part_directory_changed_during_read"; return; }
        if (req.implicit298 && (error=selectedMidiPart298(dir,req.parts[0]))!=nullptr) return;
        // A single detailed Part. Validate the existing owner's links
        // with the same directory as the note rows, inside the guarded read.
        // An unavailable owner must not discard valid notes or point values.
        if ((req.expressionPoints || req.markedRoot298 || req.owner310) && partReadCount==1 && !partReads[0].error && partReads[0].dirIndex>=0 &&
            static_cast<unsigned>(partReads[0].dirIndex)<dir.partCount) {
            const auto& part241=dir.parts[partReads[0].dirIndex];
            // The event walk succeeded. validateCohortData may subsequently
            // have invalidated this exact Part's non-null data observation.
            // Loss of a peer, directory coverage or an owner label is distinct.
            if (req.markedRoot298 && partReads[0].data && part241.data!=partReads[0].data) {
                error="marked_part_data_changed_during_read"; return;
            }
            uintptr_t owningList241=0;
            if (part241.track < kMaxTracks && part241.track < dir.trackCount &&
                part241.data && part241.data==partReads[0].data &&
                rdv(part241.pe+kOwner,owningList241) && owningList241==part241.list &&
                boundsPath200(dir,part241,nullptr)) {
                const auto& track241=dir.tracks[part241.track];
                if (track241.type && track241.listed && track241.type->kind15 && track241.node) {
                    ownerRef241=track241.node+mdp::kGeneric;
                    ownerFamily241=track241.type->kind15;
                }
            }
        }
        if (req.boundsOnly200) {
            for (unsigned i=0; i<partReadCount && i<kMaxRequestParts; ++i) {
                auto& pr=partReads[i];
                if (pr.error || pr.dirIndex<0) continue;
                const auto& dp=dir.parts[pr.dirIndex];
                double geometry200[3]={}; uintptr_t owner200=0;
                if (!dp.data || dp.data!=pr.data || !isPartEvent(dp.pe) ||
                    !rdv(dp.pe+kOwner,owner200) || owner200!=dp.list ||
                    !rd(dp.pe+kPeOffset,geometry200,sizeof(geometry200)) ||
                    geometry200[0]!=dp.offset || geometry200[1]!=dp.start || geometry200[2]!=dp.length ||
                    !boundsPath200(dir,dp,nullptr)) pr.error="part_changed_during_bounds_read";
            }
        }
        // P433: only the explicit score + snapshot form of a single detailed Part.
        if (lyricOn && req.snapshot321 && req.details && !req.auditRoot296 && !req.lyricAudit &&
            partReadCount==1 && !partReads[0].error && partReads[0].dirIndex>=0 &&
            static_cast<unsigned>(partReads[0].dirIndex)<dir.partCount) {
            const auto& page433=partReads[0];
            associations433.issue=score402::associate433(g.activeRoot,dir.parts[page433.dirIndex],
                                                        page433,associations433);
        }
    };
    const bool guarded = H16_GUARD(body, "host16_read_chain_midi_read");
    const RegistrySignature sigAfter = readSignature();
    if (!sameSignature(sigBefore, sigAfter)) { state.lastBusy = "project_list_changed_during_midi_read"; ++state.busyDeferrals; emitBusy(f); return; }
    if (guarded && identityMismatch) latch("midi_read", identityWhy ? identityWhy : "midi_read_identity_mismatch");
    else if (guarded && error && dir.latch) latch("observation_anchors", error);
    if (!guarded || error || identityMismatch) {
        fputs("\"ok\":false,\"read_only\":true,\"error\":", f);
        js(f, !guarded ? "read_chain_guarded_read_fault" : identityMismatch ? (identityWhy ? identityWhy : "midi_read_identity_mismatch") : error);
        if (guarded && !identityMismatch && req.editorRoot && error &&
            !strcmp(error,"no_current_piano_editor_for_active_project")) observer252.emit(f);
        fprintf(f, ",\"latched\":%s,\"host_calls_this_request\":%llu,\"gate\":", jb(state.latchedForGood()), state.hostCalls - callsBefore); emitGateLog(f, true);
        fputs(",\"project_touched\":false}", f); return;
    }
    fprintf(f, "\"ok\":true,\"read_only\":true,\"ppq\":%lld,\"time_signature_list_read\":%s,\"columns\":[\"event_id\",\"kind\",\"channel\",\"data1\",\"data2_normalized\",\"tick\",\"length_tick\",\"bbt\",\"seconds\",\"length_seconds\",\"release_byte\",\"note_expression\",\"muted\"],\"parts\":[", pw::kPPQ, jb(tbr::meterOk));
    for (unsigned i = 0; i < partReadCount && i < kMaxRequestParts; ++i) {
        const PartRead& pr = partReads[i];
        if (i) fputc(',', f);
        fprintf(f, "{\"part_id\":\"%llx\",", static_cast<unsigned long long>(pr.id));
        if (pr.error) {
            fputs("\"ok\":false,\"error\":", f); js(f, pr.error);
            if (pr.blockedRole301) { fputs(",\"blocked_event_role\":", f); js(f,pr.blockedRole301); }
            fputc('}', f); continue;
        }
        fputs("\"ok\":true,\"time_base\":", f); emitTimeBase(f, pr.clock); fputc(',', f);
        emitSec(f, "origin", pr.origin);
        fputs(",\"bounds\":{", f); const double from = pr.clock.start, to = pr.clock.end, ticks = pr.clock.stored() ? pr.length : to - from; emitSec(f, "start", from); fputc(',', f); emitSec(f, "end", to); fputc(',', f);
        pw::emitLength(f, "length", ticks, secondsOn ? tbr::toSeconds(to) - tbr::toSeconds(from) : 0, secondsOn);   // = 15: t2s(end) - t2s(start)
        fprintf(f, ",\"start_equals_origin\":%s,\"source\":\"stored_Part_primary_start_length_pinned_getters\"}", jb(from == pr.origin));
        if (req.boundsOnly200) {
            boundsPath200(dir,dir.parts[pr.dirIndex],f); // no memory access into the project here
            fputc('}',f); continue;
        }
        if (!req.cohort) fputs(",\"shared_copy\":{\"scanned\":false,\"enable\":\"cohort=1\"}", f);
        else {
            static Cohort cohort;
            getCohort(cohort, pr.data, dir);
            emitCohort(f, cohort, pr.data);
        }
        if (req.editorRoot) piano::emit(f,beforeEditor,req.editorRoot,pr,req.filter);
        if (req.auditRoot296) piano::Audit296::flags(f,pr);
        if (req.editorRoot && (req.lyricAudit || (req.strum && !req.strumAudit)))
            piano::emitLyricBinding(f,beforeEditor,req.editorRoot,pr.id);
        const ReadScope scope{req.editorRoot != 0 || req.markedRoot298 != 0, &req.filter, &pr.clock};
        if (req.markedRoot298) emitMarked298(f,req.markedRoot298,req.implicit298,pr,scope);
        // A plain Part read still reports coverage for the whole Part. An editor
        // read or explicit point census reports only parents present in rows.
        const auto* display321 = (req.expressionPoints ||
            (req.snapshot321 && !expression.why)) ? &expression : nullptr;
        const auto summary = pr.expressionNotes ? expr::coverage(midiRows()+pr.firstRow,pr.count,
            req.editorRoot || req.markedRoot298 || req.expressionPoints ? scope : ReadScope{},display321) : expr::Coverage{};
        if (req.expressionPoints || req.markedRoot298 || req.owner310) {
            fputs(",\"part_owner_at_read\":",f);
            if (ownerRef241 && ownerFamily241) {
                fprintf(f,"{\"track_ref\":\"%llx\",\"native_class_family\":",static_cast<unsigned long long>(ownerRef241));
                js(f,ownerFamily241); fputc('}',f);
            } else fputs("null",f);
            if (req.expressionPoints) expr::emitPoints(f,expression,summary);
        }
        RowPage310::Counts pageRows310, pageDetails310;
        // An offset + limit picks one contiguous interval of the matching
        // subsequence. Remember two indices only, never a second event list.
        const bool paged311 = req.page310.kind!=0;
        unsigned first311=0, after311=paged311 ? 0u : pr.count;
        pageDetails310.matched=static_cast<unsigned>(req.page310.offset);
        bool hiddenPayloads311=true;
        size_t returned = 0; fputs(",\"rows\":[", f);
        for (unsigned k = 0; k < pr.count && pr.firstRow + k < kMaxRows; ++k) {
            const MRow& r = midiRows()[pr.firstRow + k];
            double abs = 0;
            if (paged311) {
                // The parser forbids combining a page with ordinary filters,
                // selections or explicit score/expression views.
                if (!req.page310.family311(r)) continue;
                const bool ranged311=req.page310.hasLow || req.page310.hasHigh;
                if (ranged311) abs = pr.clock.at(r.local);
                if (!req.page310.includes(r,abs,pageRows310)) {
                    // Full-read lane.complete includes payloads outside the
                    // public slice, even those skipped by channel or range.
                    if (r.sysex && hiddenPayloads311 && (r.sysexCount<=0 || !payloadReady311(r)))
                        hiddenPayloads311=false;
                    continue;
                }
                if (!ranged311) abs = pr.clock.at(r.local);
                if (!returned) first311=k;
                after311=k+1;
            } else {
                mt::Row x; x.kind = r.kind; x.word = r.word; x.local = abs = pr.clock.at(r.local);
                if (((req.editorRoot || req.markedRoot298) && !r.selected) || !req.filter.accept(x, 0)) continue;
            }
            const double len = r.hasLength ? pr.clock.span(r) : 0;
            if (returned++) fputc(',', f);
            fprintf(f, "[\"%llx\",\"%s\",%d,", static_cast<unsigned long long>(r.id), mt::kindName(r.kind), static_cast<int>(r.channel));
            if (r.sysex && r.payloadWhy) fputs("null", f); else fprintf(f, "%u", static_cast<unsigned>(r.word));   // R16-N12: a SysEx byte count not captured is null (named below)
            fprintf(f, ",%.17g,", r.norm);
            emitTick(f, abs); fputc(',', f);
            if (r.hasLength) { emitTick(f, len); fputc(',', f); } else fputs("null,", f);
            // R14-A: bbt, seconds, length_seconds exactly as 15 prints them (15 midi-part-tick.inc inspectReadParts)
            const auto bbt = tbr::meterOk ? pw::tickToBarsBeats(tbr::meterStore(), abs) : pw::Bbt{};
            if (bbt.ok) { if (pw::integralTick(bbt.sub)) fprintf(f, "\"%lld.%lld.%lld\",", bbt.bar, bbt.beat, static_cast<long long>(bbt.sub)); else fprintf(f, "\"%lld.%lld.%.6f\",", bbt.bar, bbt.beat, bbt.sub); }
            else fputs("null,", f);
            if (secondsOn) { const double s = tbr::toSeconds(abs); fprintf(f, "%.17g,", s); if (r.hasLength) fprintf(f, "%.17g,", tbr::toSeconds(abs + len) - s); else fputs("null,", f); }
            else fputs("null,null,", f);
            if (r.kind == mt::Note) fprintf(f, "%d,%s,", r.releaseByte, jb(r.expression)); else fputs("null,null,", f);
            fputs(r.muted ? "true]" : "false]", f);
        }
        fprintf(f, "],\"event_count\":%u,\"returned\":%zu,\"note_expression_notes\":%u,\"time_source\":\"%s\",\"seconds_source\":\"%s\"", pr.count, returned, summary.notes, pr.clock.content == 1 ? "stored_seconds_through_the_tempo_map" : pr.clock.periodic ? "stored_units_of_a_fixed_period_through_the_tempo_map" : "stored_native_ticks",
                !req.seconds ? "omitted" : secondsOn ? tbr::tempo.secondsSource : "omitted_tempo_map_unconfirmed");
        if (req.page310.kind) {
            fputs(",\"row_page\":{\"query\":",f); js(f,req.page310.query.c_str());
            fprintf(f,",\"total\":%u,\"matched\":%u",pageRows310.total,pageRows310.matched);
            if (req.page310.kind==RowPage310::kLanes311 || req.page310.kind==mt::SysEx)
                fputs(hiddenPayloads311 ? ",\"hidden_payloads_complete\":true" : ",\"hidden_payloads_complete\":false",f);
            fputc('}',f);
        }
        // Token covers every row, even on a filtered read. The read path and
        // the plan / apply / undo paths compute it from exactly the same inputs.
        if (summary.notes || req.expressionPoints) expr::describe(f,summary);
        uint64_t partToken = 0; SharedContent shared;
        const char* scoreScope303 = pr.nonLyric302 || pr.lyrics ? "score_events_not_in_the_midi_write_scope" : nullptr;
        const char* whyToken = scoreScope303 && pr.siblings303.count!=pr.nonLyric302+pr.lyrics ? scoreScope303 :
            contentToken(pr.id, pr.data, pr.start, pr.offset, pr.length, midiRows() + pr.firstRow, pr.count, partToken, &shared);
        if (!whyToken && pr.siblings303.count) pr.siblings303.bind(partToken);
        const uint64_t content = partToken;
        PartBinding binding;
        if (!whyToken && !pr.count && !pr.siblings303.count)
            fprintf(f,",\"empty_content_token\":\"%016llx\"",static_cast<unsigned long long>(partToken));
        if (!whyToken) whyToken = bindPart(dir,pr.id,pr.data,binding,partToken);
        // Explicit creation-local witness. An incomplete global cohort
        // remains incomplete. Never describe this as proof of no sharing.
        if (!whyToken && req.cohort && req.details && !pr.count && !pr.siblings303.count &&
            !binding.complete && binding.soleVisible444 && binding.ownerPath && pr.data)
            fprintf(f,",\"empty_sole_visible_data_token\":\"%llx\"",static_cast<unsigned long long>(pr.data));
        if (whyToken) { fputs(",\"expected_part\":null,\"expected_part_reason\":", f); js(f, whyToken); }
        else fprintf(f, ",\"expected_part\":\"%016llx\"", static_cast<unsigned long long>(partToken));
        if (host16_live::strum_editor_commands && req.editorRoot && req.strum && !req.strumAudit && !whyToken && pr.count) {
            bool entireSelection = true;
            for (unsigned j=0; j<pr.count; ++j) {
                const auto& r = midiRows()[pr.firstRow+j];
                if (r.selected && !scope.includes(r)) entireSelection = false;
            }
            const uint64_t selection = entireSelection ? piano::scoreSelection(
                beforeEditor,req.editorRoot,pr.id,partToken,midiRows()+pr.firstRow,pr.count) : 0;
            if (selection) {
                // P198 clients use the second key for the same selection.
                auto id = static_cast<unsigned long long>(selection);
                fprintf(f,",\"strum_editor_selection\":\"%016llx\",\"strum_trial_selection\":\"%016llx\"",id,id);
            }
        }
        const bool complete = !whyToken && shared.complete;
        emitSharedToken(f,"expected_target",complete ? targetToken(binding,pr.clock,content) : 0);
        emitSharedToken(f,"shared_content_token",complete && !pr.siblings303.count ? targetToken(binding,pr.clock,shared.values.h,true) : 0);
        if (complete && !pr.siblings303.count && req.details && !req.editorRoot && !req.markedRoot298 &&
                (returned == pr.count || req.page310.witnesses)) {
            emitOwner298(f,binding,pr.clock,pr.data);
            // A cooperative batch may need to distinguish two identical
            // events even if only one is on the public page. No hidden values.
            if (req.page310.witnesses && returned != pr.count && pr.data &&
                    targetToken(binding,pr.clock,1u,true)) {
                fputs(",\"row_witnesses\":[",f);
                for (unsigned k=0; k<pr.count; ++k) {
                    const MRow& r=midiRows()[pr.firstRow+k];
                    fprintf(f,"%s[\"%llx\",\"%016llx\"]",k?",":"",
                            static_cast<unsigned long long>(r.id),static_cast<unsigned long long>(sharedEventToken(r)));
                }
                fputc(']',f);
            }
        }
        if (req.details) {
            fputs(",\"event_details\":[", f); bool comma = false;
            unsigned cursor485=0;
            unsigned* page485=(req.snapshot321 && display321 && !summary.why &&
                summary.nodes==display321->count) ? &cursor485 : nullptr;
            for (unsigned k = first311; k < after311 && pr.firstRow + k < kMaxRows; ++k) {
                const MRow& r = midiRows()[pr.firstRow + k];
                if (paged311 && !req.page310.family311(r)) continue;
                mt::Row x; x.kind = r.kind; x.word = r.word; x.local = pr.clock.at(r.local);
                if (paged311) {
                    // Same order and predicate as rows, without counting the
                    // offset again. Nonmonotonic ticks and ties stay in order.
                    if (!req.page310.includes(r,x.local,pageDetails310)) continue;
                } else if (((req.editorRoot || req.markedRoot298) && !r.selected) || !req.filter.accept(x, 0)) continue;
                if (comma) fputc(',', f);
                comma = true; emitDetail(f, r, x.local, pr.clock.span(r),display321,page485);
            }
            fputc(']', f);
        }
        // R16-N12 (16 trailing): SysEx rows whose payload was not captured (data1 null), each by event id and the 15 reason
        unsigned sysexRows = 0; bool any = false;
        for (unsigned k = 0; k < pr.count && pr.firstRow + k < kMaxRows; ++k) {
            const MRow& r = midiRows()[pr.firstRow + k];
            if (!r.sysex || ((req.editorRoot || req.markedRoot298) && !scope.includes(r))) continue;
            ++sysexRows;
            if (!r.payloadWhy) continue;
            fputs(any ? "," : ",\"sysex_payload_unavailable\":[", f); any = true;
            fprintf(f, "{\"event_id\":\"%llx\",\"reason\":", static_cast<unsigned long long>(r.id)); js(f, r.payloadWhy); fputc('}', f);
        }
        if (any) fputc(']', f);
        if (sysexRows) fprintf(f, ",\"sysex_rows\":%u", sysexRows);   // present only for a part that holds SysEx (others unchanged)
        // Full Part copy frames omit score objects from MIDI rows. These
        // are counts of already validated headers, never a request for text.
        if (scoreScope303 && req.details && !req.scoreSiblings303 && !req.lyricAudit && !req.strumAudit &&
                !req.expressionPoints && !req.editorRoot && !req.markedRoot298 && !req.auditRoot296 &&
                !req.filter.hasFrom && !req.filter.hasTo && !req.filter.hasPitch &&
                !req.filter.kinds && req.filter.controllers.empty() && (returned == pr.count || req.page310.kind))
            fprintf(f,",\"score_event_counts\":{\"lyric\":%u,\"other\":%u}",pr.lyrics,pr.nonLyric302);
        // This explicit detailed, stable Part walk counted all independent
        // non-lyric score events, including a genuine zero after removal.
        if ((pr.nonLyric302 || (lyricOn && req.snapshot321 && req.details && !req.lyricAudit &&
             !req.auditRoot296 && !pr.span402.why && !pr.clock.why)) &&
                req.lyrics && !req.editorRoot && !req.markedRoot298 &&
                !req.filter.hasFrom && !req.filter.hasTo)
            fprintf(f,",\"non_lyric_events_in_part\":%u",pr.nonLyric302);
        // R19-N3 (16 trailing, flags only): lyric events (never in `rows`; tick filters apply) and per-note strum offsets
        if (lyricOn) {
            if (!req.auditRoot296) score402::emit(f,pr.span402);
            if (associations433.requested) {
                score402::emitMatches433(f,associations433);
                score402::emitMatches433(f,associations433,true);
            }
            fprintf(f, ",\"lyrics\":{\"count\":%u,\"returned\":", pr.lyrics);
            fputs("true,\"columns\":[\"event_id\",\"tick\",\"text\",\"syllable_type\",\"duration_ppq\",\"truncated\",\"muted\"", f);
            if (pr.incompleteLyric301) fputs(",\"unavailable_reason\"",f);
            fputs("],\"rows\":[",f);
            static char text[4 * mf::kMaxLyricChars + 1];
            size_t out = 0;
            for (unsigned k = 0; k < pr.lyrics && pr.firstLyric + k < kMaxLyricRows; ++k) {
                const LyricRow& lr = lyricRows[pr.firstLyric + k];
                const double abs = pr.clock.at(lr.l.local);
                double at = abs; { const double snapped = std::nearbyint(at); if (std::fabs(at - snapped) <= 1e-6) at = snapped; }   // = Filter::accept [from,to)
                if ((req.filter.hasFrom && at < req.filter.from) || (req.filter.hasTo && at >= req.filter.to)) continue;
                if (out++) fputc(',', f);
                fprintf(f, "[\"%llx\",", static_cast<unsigned long long>(lr.id)); emitTick(f, abs); fputc(',', f);
                if (lr.l.why) {
                    fprintf(f,"null,null,null,null,%s,",jb(lr.l.muted)); js(f,lr.l.why);
                } else {
                    mf::utf8(lr.l.text, lr.l.chars, text, sizeof(text)); js(f, text);
                    fprintf(f, ",%u,%u,%s,%s", lr.l.type, lr.l.durationPpq, jb(lr.l.truncated), jb(lr.l.muted));
                    if (pr.incompleteLyric301) fputs(",null",f);
                }
                fputc(']',f);
            }
            fprintf(f, "],\"returned_count\":%zu,\"range_filtered\":%s,\"source\":\"%s\"%s",
                    out, jb(req.filter.hasFrom || req.filter.hasTo),
                    pr.incompleteLyric301 ? "MScoreEvent_type_0x3e_partial" : "MScoreEvent_type_0x3e_ScLyricAttrib_memory",
                    mf::kLyricRead ? "" : ",\"evidence\":\"audit_unconfirmed_on_live_host\"");
            if (req.lyricAudit && pr.carrierCount301) {
                fputs(",\"carrier_evidence\":[",f);
                for (unsigned j=0; j < 4 && j < pr.carrierCount301; ++j) {
                    if (j) fputc(',',f);
                    emitLyricCarrier301(f,lyricRows[pr.carrierIndex301[j]].l);
                }
                fputc(']',f);
                if (pr.extraCarrier301) fputs(",\"carrier_evidence_truncated\":true",f);
            }
            fputc('}',f);
        }
        if (strumOn && req.strum) {
            unsigned strumRows = 0; bool bad = false;
            fputs(",\"strum_offsets\":{\"columns\":[\"event_id\",\"start_offset_tick\",\"length_offset_tick\"],\"rows\":[", f);
            for (unsigned k = 0; k < pr.count && pr.firstRow + k < kMaxRows; ++k) {
                const MRow& r = midiRows()[pr.firstRow + k];
                if (!r.strumAny || r.strumWhy || !scope.includes(r)) continue;
                if (strumRows++) fputc(',', f);
                fprintf(f, "[\"%llx\",", static_cast<unsigned long long>(r.id)); emitTick(f, r.strumStart); fputc(',', f); emitTick(f, r.strumLength); fputc(']', f);
            }
            fputs("],\"unreadable\":[", f);
            for (unsigned k = 0; k < pr.count && pr.firstRow + k < kMaxRows; ++k) {
                const MRow& r = midiRows()[pr.firstRow + k];
                if (!r.strumWhy || !scope.includes(r)) continue;
                fprintf(f, "%s{\"event_id\":\"%llx\",\"reason\":", bad ? "," : "", static_cast<unsigned long long>(r.id)); js(f, r.strumWhy); fputc('}', f); bad = true;
            }
            fputs("],\"stored_components\":{",f);
            bool storedComma = false;
            for (unsigned k = 0; k < pr.count && pr.firstRow + k < kMaxRows; ++k) {
                const MRow& r = midiRows()[pr.firstRow + k];
                if (!r.strumAny || r.strumWhy || !scope.includes(r)) continue;
                fprintf(f, "%s\"%llx\":%u", storedComma ? "," : "", static_cast<unsigned long long>(r.id), r.strumStored);
                storedComma = true;
            }
            fputs("},\"semantics\":\"unstrummed start = tick - start_offset_tick; unstrummed length = length_tick - length_offset_tick (host getters 0x2248300 / 0x2247f30)\"", f); fputs(mf::kStrumRead ? "}" : ",\"evidence\":\"audit_unconfirmed_on_live_host\"}", f);
        }
        fputc('}', f);
    }
    fputs("],", f);
    if (req.auditRoot296) {
        audit296.emit(f,beforeEditor,desktopError296);
        observer252.emit(f);
        fputs("},",f);
    }
    if (req.boundsOnly200)
        fprintf(f,"\"bounds_only\":true,\"event_payload_observed\":false,\"active_root\":\"%llx\",",
                static_cast<unsigned long long>(g.activeRoot));
    if (req.lyrics || req.strum) {
        fprintf(f,"\"score_project_root\":\"%llx\",",static_cast<unsigned long long>(g.activeRoot));
    }
    const auto matchCalls433=state.hostCalls-callsBefore;
    if (!matchCalls433) emitHostCalls(f);
    else fprintf(f,"\"host_calls\":{\"whole_part_walks\":0,\"iterator\":0,\"query\":%llu,"
                   "\"getter\":0,\"tempo_map\":0,\"stage\":0,\"part_resolutions\":0,\"total\":%llu},"
                   "\"articulation_match_calls\":%llu",matchCalls433,matchCalls433,matchCalls433);
    fputs(",\"note_expression_summary\":\"per_note_has_expression_flag; stored nodes via read_midi_parts:parts=<id>:details=1:expression_points=1\",\"project_touched\":false", f);
    fprintf(f, ",\"memory_only\":%s,\"host_calls_this_request\":%llu,\"host_writes\":0,\"host_verified_on_build\":false,"
               "\"unavailable_on_build\":[%s],\"time_base_replica\":",
            jb(!matchCalls433), matchCalls433, dir.folderPresent && directoryCoversMidi(dir) ? "" : "\"shared_copy_with_folder_tracks\"");
    tbr::emitReplicaSummary(f); fputc('}', f);
}

// R14-B: inspect_project_track_tree (R9-N10: root tracks + MIDI parts only) is replaced by the full nested tree of
// host16_tracks_read.inc (opTrackTree there); the R9 snapshot / name helpers that only it used are removed with it.
