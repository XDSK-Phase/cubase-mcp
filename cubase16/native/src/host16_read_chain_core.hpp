#pragma once
// R2pre-N3 (2026-12-18). Cubase 16.0.5.174 MINIMAL READ-ONLY CHAIN -- the DECIDING half (pure C++, no <windows.h>).
//
// STATUS: built and offline-tested only. NOTHING here has run inside a Cubase process. Not host-verified.
//
// Uses only the statically derived 16 data in host16/host16_minimal_readonly_profile.hpp (R1-N2). No 15 address.
// The Win32 half (guarded reads of the live image and objects, probe-level host calls, replies) is
// host16_read_chain.inc; this header is its test seam: every function here takes a reader
//     bool read(uintptr_t address, void* out, size_t size)   // guarded: never faults
// so the offline tests run it against the 16 / 15 exe FILE images and against synthetic objects.
//
// LAYERS (each fail-closed):
//   (a) exe identity  -- decided before this header is used (host_profile::resolve: exact 16.0.5.174 SHA-256).
//   (b) self-check    -- runSelfCheck(): PE identity, every read-path byte pin, read-path slot pin and RTTI
//                        anchor of the header, plus anchors this file adds (TransportDevice RTTI, layout decoded
//                        from the verified getter bytes, track classes derived from the verified constructor
//                        pins and confirmed by RTTI). Reported per group. Run once per process.
//   (c) confidence    -- decide(): an operation runs at probe level 0 ("memory" mode) only if every entry it
//                        uses is at or above kConfidenceBar AND the self-check passed; otherwise it is refused
//                        with not_available_on_build + the exact missing entries, unless the default-OFF probe
//                        level is raised to the operation's level ("verification" mode, every reply flagged).
//   (d) per-pointer   -- rttiOfVtable()/imageClass() here; guarded reads and region classes in the .inc.
//   (e) read-only     -- level 0 makes no host call at all. Host calls exist only at probe levels 1..3.
//
// RTTI is the durable anchor: 16 ships MSVC RTTI for every class of this chain (15 did not). Every object
// whose class 16 names is checked by its vtable's Complete Object Locator (signature, self RVA, this-offset,
// decorated name) at runtime, not only by a vtable constant. A future build re-pins by class name.
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifndef CUBASE16_STATIC_PROFILE_OPT_IN
#define CUBASE16_STATIC_PROFILE_OPT_IN 1   // the opt-in the generated header demands; this file is that opt-in
#endif
#include "host16/host16_minimal_readonly_profile.hpp"
#include <new>
#include <type_traits>

namespace read_chain {

using host16::Confidence;

// R6-N7 (review R5-V5 F1): value-initialise an object IN PLACE. `x = T{}` on a large aggregate makes the compiler
// build the temporary on the stack first (opTrackNames: a ~342 KB frame on the serving GUI thread). Every reset of a
// read-chain aggregate goes through this; check_frames16.py then holds every 16-path frame to <= 16 KB at build time.
template <class T> inline void resetInPlace(T& object) {
    static_assert(std::is_trivially_destructible<T>::value, "resetInPlace: only for trivially destructible aggregates");
    ::new (static_cast<void*>(&object)) T();
}

// The bar. Medium = "unique match, relaxed masking or one consistent vote" in R1-N2's grading (§3). Low and
// NotFound entries never run at probe level 0.
constexpr Confidence kConfidenceBar = Confidence::Medium;

enum ProbeLevel : unsigned {
    kProbeMemoryOnly = 0,       // default: memory reads of the mapped image and of host objects; no host call
    kProbeBroker = 1,           // + host context QueryInterface(broker) + release (R3-N4: broker slot 3 is refused, below bar)
    kProbeTrackCensus = 2,      // + root QueryInterface, event iterator slot 28, iterator slots 4/3, name slot 10
    kProbeTransportCalls = 3,   // + transport api slots 5/7/8/13/14/16/17/21
};
constexpr unsigned kMaxProbeLevel = 3;

inline const char* confidenceName(Confidence c) {
    switch (c) {
        case Confidence::High: return "high";
        case Confidence::Medium: return "medium";
        case Confidence::Low: return "low";
        default: return "not_found";
    }
}
inline const char* probeLevelName(unsigned level) {
    switch (level) {
        case kProbeMemoryOnly: return "memory_only";
        case kProbeBroker: return "broker";
        case kProbeTrackCensus: return "track_census";
        case kProbeTransportCalls: return "transport_calls";
        default: return "invalid";
    }
}

// ── anchors added by this round (read offline from the 16 exe FILE: results/r2pre-native/scratch/rtti_probe.py) ──
// TransportDevice is RTTI-named in 16 at this-offset 0 (main) and 704 (= api +0x2c0), as R1-N2 §2 noted.
static constexpr host16::RttiPin kExtraRttiPins[] = {
    {"transport.mainVT", 0x4533de8, ".?AVTransportDevice@Transport@Steinberg@@", 0},
    {"transport.apiVT", 0x4534360, ".?AVTransportDevice@Transport@Steinberg@@", 704},
};

// Track classes: the 16 vtables are DERIVED AT RUNTIME from the two RIP-relative `lea rax,[rip+d]` of each
// self-checked constructor pin (primary, then generic at +0x20), then confirmed by RTTI name + this-offset.
// A pin whose derived vtables do not carry the expected class is rejected (p0 does exactly that offline:
// its Low match points at a std::_Func_impl vtable -- the mechanism, not a table, catches it).
struct TrackClassPin { const char* pinId; const char* rttiName; const char* kind; bool isTrack; };
static constexpr TrackClassPin kTrackClassPins[] = {
    {"tracktype.p0@1bc34ad", ".?AVMMidiPartEvent@Steinberg@@", "midi_part", false},
    {"tracktype.p1@1bd10f3", ".?AVMMidiTrackEvent@Steinberg@@", "native_midi_track_event", true},
    {"tracktype.p2@260d823", ".?AVMInstrumentTrackEvent@Steinberg@@", "native_instrument_track_event", true},
    {"tracktype.p3@1e28675", ".?AVMAudioEvent@Steinberg@@", "audio_event", false},
    {"tracktype.p4@1e831e6", ".?AVMAudioPartEvent@Steinberg@@", "audio_part", false},
    {"tracktype.p5@1e8b06a", ".?AVMAudioTrackEvent@Steinberg@@", "native_audio_track_event_UI_subtype_unassessed", true},
    {"tracktype.p6@3222dbe", ".?AVMFolderTrack@Steinberg@@", "native_folder_track", true},
};
constexpr size_t kTrackClassPinCount = sizeof(kTrackClassPins) / sizeof(kTrackClassPins[0]);

// ── lookups into the generated header (by id; an unknown id is NotFound = fail closed) ──────────────────────
inline const host16::BytePin* bytePin(const char* id) {
    for (const auto& p : host16::kBytePins) if (!strcmp(p.id, id)) return &p;
    return nullptr;
}
inline const host16::SlotPin* slotPin(const char* id) {
    for (const auto& s : host16::kSlotPins) if (!strcmp(s.id, id)) return &s;
    return nullptr;
}
static constexpr const host16::Address* kAddresses[] = {
    &host16::activation::managerSlot, &host16::activation::managerVT, &host16::activation::serviceVT,
    &host16::activation::listVT, &host16::activation::rootVT, &host16::activation::currentRootGetter,
    &host16::activation::activate, &host16::activation::managerAdd, &host16::activation::managerRelease,
    &host16::activation::rootQuery, &host16::activation::rootAdd, &host16::activation::rootRelease,
    &host16::transport::transportSlot, &host16::transport::mainTable, &host16::transport::apiTable,
    &host16::transport::parameterTable, &host16::transport::parameterBitGetter, &host16::transport::timeTable,
    &host16::transport::storedTimeTable, &host16::transport::secondsDescriptor, &host16::transport::metronomeKey,
    &host16::transport::componentSlot, &host16::transport::componentTable,
    &host16::tracks::rulerTrackGenericVT, &host16::tracks::midiTrackGenericVT, &host16::tracks::audioTrackGenericVT,
    &host16::tracks::folderTrackGenericVT, &host16::tracks::midiTrackPrimaryVT, &host16::tracks::getSelected,
};
static constexpr const host16::Offset* kOffsets[] = {
    &host16::activation::serviceOffset, &host16::activation::busyFlag, &host16::activation::blockedFlag,
    &host16::activation::listOffset, &host16::activation::activeObject, &host16::activation::otherController,
    &host16::activation::listCount, &host16::activation::listHead, &host16::activation::listTail,
    &host16::activation::nodeObject, &host16::activation::objectRoot,
    &host16::transport::transportApi, &host16::transport::recordParameter, &host16::transport::cycleParameter,
    &host16::transport::punchLinkParameter, &host16::transport::positionModel, &host16::transport::leftModel,
    &host16::transport::rightModel, &host16::transport::punchInModel, &host16::transport::punchOutModel,
    &host16::transport::locatorBlock, &host16::transport::boundEngine, &host16::transport::alternateEngine,
    &host16::transport::timeValue, &host16::transport::timeDescriptor, &host16::transport::timeBounds,
    &host16::transport::metronomeParameter, &host16::transport::parameterBits, &host16::tracks::genericToPrimary,
};
// Entries R1-N2 lists but the generated header has no object for: IIDs (bytes present in the 16 image, the
// broker's live answer is the only proof) and the slots that are NOT derivable statically.
struct ExtraEntry { const char* id; Confidence confidence; const char* status; };
static constexpr ExtraEntry kExtraEntries[] = {
    {"iid.projectContext", Confidence::Medium, "iid_bytes_present_in_16_image_broker_answer_unverified"},
    {"iid.genericEvent", Confidence::Medium, "iid_bytes_present_in_16_image_broker_answer_unverified"},
    {"iid.trackCompatible", Confidence::Medium, "iid_bytes_present_in_16_image_broker_answer_unverified"},
    {"iid.broker", Confidence::Medium, "iid_bytes_present_in_16_image_broker_answer_unverified"},
    // R3-N4: derived from the exe files (results/r3-native/derive_call_targets.py -> host16/host16_call_targets.hpp).
    // The broker lookup stays below the bar: never called (level 1 is the context QueryInterface alone).
    {"slots.brokerLookup3", Confidence::Low, "r3_target_0x3ab0b90_differs_from_15_in_3_callees_and_tail_dispatches_via_registered_entry_pointer"},
    {"slots.iteratorNext3", Confidence::High, "r3_call_target_iterator.next_0x270fba0_shape_equal_15"},
    {"slots.iteratorEnd4", Confidence::High, "r3_memory_entry_iterator.end_0x274f440_whole_body_pinned_never_called"},
    {"slots.trackPrimaryName55", Confidence::High, "r3_internal_entry_primary.name55_0x27401b0_shape_equal_15"},
};

struct EntryInfo { bool known = false; Confidence confidence = Confidence::NotFound; bool readPath = false; const char* kind = "unknown"; };
inline EntryInfo entryInfo(const char* id) {
    EntryInfo e;
    for (const auto* a : kAddresses) if (!strcmp(a->id, id)) { e = {true, a->confidence, a->readPath, "address"}; return e; }
    for (const auto* o : kOffsets) if (!strcmp(o->id, id)) { e = {true, o->confidence, o->readPath, "offset"}; return e; }
    if (const auto* p = bytePin(id)) { e = {true, p->confidence, p->readPath, "byte_pin"}; return e; }
    if (const auto* s = slotPin(id)) { e = {true, s->confidence, s->readPath, "slot_pin"}; return e; }
    for (const auto& x : kExtraEntries) if (!strcmp(x.id, id)) { e = {true, x.confidence, true, "extra"}; return e; }
    return e;
}
// Below the bar, not on the read path, or not known at all = not usable at probe level 0.
inline bool atOrAboveBar(const char* id) {
    const auto e = entryInfo(id);
    return e.known && e.readPath && e.confidence >= kConfidenceBar;
}

// ── image model (section table of the MAPPED image, read through the guarded reader) ────────────────────────
enum class AddressClass : uint8_t { Null, ImageHeader, ImageCode, ImageReadOnly, ImageData, ImageOther, OutsideImage };
inline const char* addressClassName(AddressClass c) {
    // R18-G: a name table, not a switch. The switch compiled to a jump table behind a leaf without unwind data; the frame gate
    // disassembles such a leaf up to the next function, and with an unlucky layout an entry read as a jump (a recursion that does not exist).
    static constexpr const char* names[] = {"null", "image_header", "image_code", "image_readonly_data", "image_writable_data", "image_other"};
    const size_t i = static_cast<size_t>(c);
    return i < sizeof(names) / sizeof(names[0]) ? names[i] : "outside_image";
}
struct Section { char name[9] = {}; uint32_t rva = 0, size = 0, characteristics = 0; };
constexpr unsigned kMaxSections = 32;
struct ImageMap {
    uintptr_t base = 0; uint32_t size = 0, timestamp = 0, headerSize = 0; unsigned count = 0; bool valid = false;
    Section sections[kMaxSections];
};
template <class Read>
inline bool readImageMap(uintptr_t base, Read read, ImageMap& m) {
    resetInPlace(m);
    uint16_t dos = 0, machine = 0, sectionCount = 0, optionalSize = 0, magic = 0; uint32_t nt = 0, sig = 0;
    if (!base || !read(base, &dos, 2) || dos != 0x5a4d || !read(base + 0x3c, &nt, 4) || nt < 0x40 || nt > 0x1000 ||
        !read(base + nt, &sig, 4) || sig != 0x4550 || !read(base + nt + 4, &machine, 2) || machine != 0x8664 ||
        !read(base + nt + 6, &sectionCount, 2) || !read(base + nt + 8, &m.timestamp, 4) ||
        !read(base + nt + 0x14, &optionalSize, 2) || !read(base + nt + 0x18, &magic, 2) || magic != 0x20b ||
        !read(base + nt + 0x18 + 0x38, &m.size, 4) || !read(base + nt + 0x18 + 0x3c, &m.headerSize, 4))
        return false;
    if (!sectionCount || sectionCount > kMaxSections || !m.size) return false;
    const uintptr_t table = base + nt + 0x18 + optionalSize;
    for (unsigned i = 0; i < sectionCount && i < kMaxSections; ++i) {
        unsigned char raw[40] = {};
        if (!read(table + 40 * i, raw, sizeof(raw))) return false;
        Section& s = m.sections[i];
        memcpy(s.name, raw, 8); s.name[8] = 0;
        memcpy(&s.size, raw + 8, 4); memcpy(&s.rva, raw + 12, 4); memcpy(&s.characteristics, raw + 36, 4);
        if (s.rva >= m.size || s.size > m.size - s.rva) return false;
    }
    m.count = sectionCount; m.base = base; m.valid = true;
    return true;
}
constexpr uint32_t kScnCode = 0x00000020, kScnExecute = 0x20000000, kScnRead = 0x40000000, kScnWrite = 0x80000000;
inline AddressClass imageClass(const ImageMap& m, uintptr_t a) {
    if (!a) return AddressClass::Null;
    if (!m.valid || a < m.base || a - m.base >= m.size) return AddressClass::OutsideImage;
    const uint32_t rva = static_cast<uint32_t>(a - m.base);
    if (rva < m.headerSize) return AddressClass::ImageHeader;
    for (unsigned i = 0; i < m.count && i < kMaxSections; ++i) {
        const Section& s = m.sections[i];
        if (rva < s.rva || rva - s.rva >= s.size) continue;
        const uint32_t c = s.characteristics;
        if (c & (kScnExecute | kScnCode)) return AddressClass::ImageCode;
        if (c & kScnWrite) return AddressClass::ImageData;
        if (c & kScnRead) return AddressClass::ImageReadOnly;
        return AddressClass::ImageOther;
    }
    return AddressClass::ImageOther;
}

// ── RTTI (MSVC x64 Complete Object Locator) ──────────────────────────────────────────────────────────────────
struct RttiView { bool ok = false; uint32_t thisOffset = 0; char name[128] = {}; const char* why = "not_read"; };
template <class Read>
inline RttiView rttiOfVtable(const ImageMap& m, uintptr_t vtable, Read read) {
    RttiView v;
    if (imageClass(m, vtable) != AddressClass::ImageReadOnly) { v.why = "vtable_not_in_image_readonly_data"; return v; }
    uintptr_t col = 0;
    if (!read(vtable - 8, &col, 8)) { v.why = "locator_pointer_unreadable"; return v; }
    if (imageClass(m, col) != AddressClass::ImageReadOnly) { v.why = "locator_not_in_image_readonly_data"; return v; }
    uint32_t fields[6] = {};
    if (!read(col, fields, sizeof(fields))) { v.why = "locator_unreadable"; return v; }
    if (fields[0] != 1) { v.why = "locator_signature_not_1"; return v; }
    if (m.base + fields[5] != col) { v.why = "locator_self_rva_mismatch"; return v; }
    const uintptr_t td = m.base + fields[3];
    const AddressClass tdClass = imageClass(m, td);
    if (tdClass != AddressClass::ImageData && tdClass != AddressClass::ImageReadOnly) { v.why = "type_descriptor_outside_image_data"; return v; }
    char name[sizeof(v.name)] = {};
    if (!read(td + 16, name, sizeof(name) - 1)) {
        // The name may end close to a section end: retry byte by byte.
        memset(name, 0, sizeof(name));
        size_t n = 0;
        for (; n + 1 < sizeof(name); ++n) { char c = 0; if (!read(td + 16 + n, &c, 1)) break; name[n] = c; if (!c) break; }
        if (n + 1 >= sizeof(name)) { v.why = "type_name_unterminated"; return v; }
    }
    name[sizeof(name) - 1] = 0;
    if (strncmp(name, ".?A", 3) || !memchr(name, 0, sizeof(name) - 1)) { v.why = "type_name_not_msvc_decorated"; return v; }
    memcpy(v.name, name, sizeof(v.name));
    v.thisOffset = fields[1]; v.ok = true; v.why = nullptr;
    return v;
}
template <class Read>
inline bool rttiIs(const ImageMap& m, uintptr_t vtable, const char* expectedName, uint32_t expectedOffset, Read read, const char** why) {
    const auto v = rttiOfVtable(m, vtable, read);
    if (!v.ok) { if (why) *why = v.why; return false; }
    if (strcmp(v.name, expectedName)) { if (why) *why = "rtti_class_name_mismatch"; return false; }
    if (v.thisOffset != expectedOffset) { if (why) *why = "rtti_this_offset_mismatch"; return false; }
    return true;
}

// ── layout decoded from the verified getter bytes (a getter fully contained in its pin = memory semantics) ─
inline int32_t le32(const unsigned char* p) { int32_t v; memcpy(&v, p, 4); return v; }

struct DecodedLayout {
    bool ok = false; const char* why = "not_decoded";
    uint32_t playingByteInApi = 0;                         // 0f b6 81 d32 c3            (playing_reader)
    uint32_t recordParameterInApi = 0, recordSlot = 0;     // add rcx,d32; call [rax+s]   (recording_reader)
    uint32_t parameterBitsOffset = 0, parameterBitShift = 0;  // mov eax,[rcx+d8]; shr eax,s; and eax,1 (bit getter)
    uint32_t metronomeParameterInMain = 0, metronomeSlot = 0; // lea rcx,[rdi+d32]; call [rdx+s] (persistence reader)
    // R8-N9: the readers pinned as "punch_in_reader@3463070" / "punch_out_reader@34630e0" (ids keep the 15 source names)
    // are api slots 17 / 21: they read the PRE-ROLL / POST-ROLL models (main+0x2580/+0x2640 + 0x80). Renamed here.
    uint32_t positionTimeInApi = 0, leftTimeInApi = 0, rightTimeInApi = 0, preRollTimeInApi = 0, postRollTimeInApi = 0;
    uint32_t cycleGuardQwordInApi = 0, cycleGuardByteInApi = 0;      // cmp qword [rcx+d32],0 / test byte [rcx+d32],1
    uint32_t serviceActiveObject = 0, objectRoot = 0;      // currentRoot getter: mov rdx,[rcx+d32] ... lea rax,[rdx+d32]
    uint32_t listCount = 0;                                // mov eax,[rcx+d8]; ret
    unsigned assertions = 0, assertionsPassed = 0; const char* firstFailedAssertion = nullptr;
};
struct CheckedLayoutSources {
    static constexpr size_t count = sizeof(host16::kBytePins) / sizeof(host16::kBytePins[0]);
    struct Item { unsigned char bytes[32]; size_t length; };
    Item values[count]{};
    void remember(const host16::BytePin& p, const unsigned char* data, size_t n) {
        // p is a member of the same array from this translation unit.
        const size_t i = static_cast<size_t>(&p - host16::kBytePins);
        if (i >= count) return;
        Item& v = values[i];
        if (n && n <= sizeof(v.bytes)) {
            memcpy(v.bytes, data, n);
            v.length = n;
        }
    }
    bool get(const char* id, unsigned char* out, size_t cap, size_t& n) const {
        const auto* p = bytePin(id);
        n = 0;
        if (!p || !p->readPath) return false;
        const size_t i = static_cast<size_t>(p - host16::kBytePins);
        if (i >= count) return false;
        const Item& v = values[i];
        if (!v.length || v.length > cap) return false;
        memcpy(out, v.bytes, v.length);
        n = v.length;
        return true;
    }
};
inline DecodedLayout decodeLayout(const CheckedLayoutSources& verified) {
    auto pinBytes = [&](const char* id, unsigned char* out, size_t cap, size_t& n) {
        return verified.get(id, out, cap, n);
    };
    DecodedLayout d; unsigned char b[32] = {}; size_t n = 0;
    auto fail = [&](const char* why) { d.why = why; return d; };
    if (!pinBytes("transport.playing_reader@3451fc0", b, sizeof(b), n) || n != 8 || b[0] != 0x0f || b[1] != 0xb6 || b[2] != 0x81 || b[7] != 0xc3)
        return fail("playing_reader_shape");
    d.playingByteInApi = static_cast<uint32_t>(le32(b + 3));
    if (!pinBytes("transport.recording_reader@3452750", b, sizeof(b), n) || n < 18 || b[4] != 0x48 || b[5] != 0x81 || b[6] != 0xc1 ||
        b[11] != 0x48 || b[12] != 0x8b || b[13] != 0x01 || b[14] != 0xff || b[15] != 0x90)
        return fail("recording_reader_shape");
    d.recordParameterInApi = static_cast<uint32_t>(le32(b + 7)); d.recordSlot = static_cast<uint32_t>(le32(b + 16)) / 8;
    if (!pinBytes("transport.parameterBitCode@4559080", b, sizeof(b), n) || n != 10 || b[0] != 0x8b || b[1] != 0x41 ||
        b[3] != 0xc1 || b[4] != 0xe8 || b[6] != 0x83 || b[7] != 0xe0 || b[8] != 0x01 || b[9] != 0xc3)
        return fail("parameter_bit_getter_shape");
    d.parameterBitsOffset = b[2]; d.parameterBitShift = b[5];
    if (!pinBytes("transport.metronomePersistenceReader@345a824", b, sizeof(b), n) || n < 16 || b[0] != 0x48 || b[1] != 0x8d ||
        b[2] != 0x8f || b[7] != 0x48 || b[8] != 0x8b || b[9] != 0x11 || b[10] != 0xff || b[11] != 0x92)
        return fail("metronome_reader_shape");
    d.metronomeParameterInMain = static_cast<uint32_t>(le32(b + 3)); d.metronomeSlot = static_cast<uint32_t>(le32(b + 12)) / 8;
    struct Add { const char* id; uint32_t* out; };
    const Add adds[] = {{"transport.position_reader@3462f10", &d.positionTimeInApi}, {"transport.left_locator_reader@3463030", &d.leftTimeInApi},
                        {"transport.right_locator_reader@3463050", &d.rightTimeInApi}, {"transport.punch_in_reader@3463070", &d.preRollTimeInApi},
                        {"transport.punch_out_reader@34630e0", &d.postRollTimeInApi}};   // R8-N9: pre/post-roll (see above)
    for (const auto& a : adds) {
        if (!pinBytes(a.id, b, sizeof(b), n) || n < 7 || b[0] != 0x48 || b[1] != 0x81 || b[2] != 0xc1) return fail("time_reader_shape");
        *a.out = static_cast<uint32_t>(le32(b + 3));
    }
    if (!pinBytes("transport.cycle_reader@3452bb0", b, sizeof(b), n) || n < 21 || b[4] != 0x48 || b[5] != 0x83 || b[6] != 0xb9 ||
        b[11] != 0x00 || b[14] != 0xf6 || b[15] != 0x81 || b[20] != 0x01)
        return fail("cycle_reader_shape");
    d.cycleGuardQwordInApi = static_cast<uint32_t>(le32(b + 7)); d.cycleGuardByteInApi = static_cast<uint32_t>(le32(b + 16));
    if (!pinBytes("activation.expected@3228ff0", b, sizeof(b), n) || n != 24 || b[0] != 0x48 || b[1] != 0x8b || b[2] != 0x91 ||
        b[12] != 0x48 || b[13] != 0x8d || b[14] != 0x82 || b[23] != 0xc3)
        return fail("current_root_getter_shape");
    d.serviceActiveObject = static_cast<uint32_t>(le32(b + 3)); d.objectRoot = static_cast<uint32_t>(le32(b + 15));
    if (!pinBytes("activation.expected@19b73d0", b, sizeof(b), n) || n != 4 || b[0] != 0x8b || b[1] != 0x41 || b[3] != 0xc3)
        return fail("list_count_getter_shape");
    d.listCount = b[2];

    // Cross-checks against the header's offsets. Each is a consistency statement that ALSO holds in 15
    // (checked against the 15 pins of p0_transport_profiles.hpp / project-activation-readonly.hpp).
    namespace a = host16::activation; namespace t = host16::transport;
    auto check = [&](bool ok, const char* name) { ++d.assertions; if (ok) ++d.assertionsPassed; else if (!d.firstFailedAssertion) d.firstFailedAssertion = name; };
    check(d.recordParameterInApi + t::transportApi.value16 == t::recordParameter.value16, "record_parameter_from_reader");
    check(d.recordSlot == host16::slots::parameterBitGetter, "record_reader_calls_parameter_slot_28");
    check(d.metronomeSlot == host16::slots::parameterBitGetter, "metronome_reader_calls_parameter_slot_28");
    check(d.metronomeParameterInMain == t::metronomeParameter.value16, "metronome_parameter_from_reader");
    check(d.parameterBitsOffset == t::parameterBits.value16 && d.parameterBitShift == 8, "parameter_bit_8_at_0x20");
    check(d.positionTimeInApi + t::transportApi.value16 == t::positionModel.value16 + t::timeValue.value16, "position_model_time_from_reader");
    check(d.leftTimeInApi + t::transportApi.value16 == t::leftModel.value16 + t::timeValue.value16, "left_model_time_from_reader");
    check(d.rightTimeInApi + t::transportApi.value16 == t::rightModel.value16 + t::timeValue.value16, "right_model_time_from_reader");
    check(d.serviceActiveObject + a::serviceOffset.value16 == a::activeObject.value16, "active_object_from_current_root_getter");
    check(d.objectRoot == a::objectRoot.value16, "object_root_from_current_root_getter");
    check(d.listCount == a::listCount.value16, "list_count_from_getter");
    d.ok = d.assertions == d.assertionsPassed; d.why = d.ok ? nullptr : "layout_assertion_failed";
    return d;
}

// ── track classes derived from the constructor pins ────────────────────────────────────────────────────────
struct TrackClass { const TrackClassPin* pin = nullptr; uintptr_t primaryVtRva = 0, genericVtRva = 0; bool usable = false; const char* why = "not_derived"; };
template <class Read>
inline TrackClass deriveTrackClass(const ImageMap& m, const TrackClassPin& tp, Read read, const CheckedLayoutSources& verified) {
    TrackClass t; t.pin = &tp;
    const auto* p = bytePin(tp.pinId);
    unsigned char b[32] = {}; size_t n = 0;
    if (!p || !verified.get(tp.pinId, b, sizeof(b), n)) { t.why = "pin_missing"; return t; }
    uintptr_t leas[2] = {}; unsigned found = 0;
    for (size_t i = 0; i < 25 && i + 7 <= n && found < 2; ++i)   // 25 = sizeof(b) - 7
        if (b[i] == 0x48 && b[i + 1] == 0x8d && b[i + 2] == 0x05) { leas[found] = p->rva16 + i + 7 + static_cast<intptr_t>(le32(b + i + 3)); ++found; i += 6; }
    if (found != 2) { t.why = "constructor_pin_not_two_lea"; return t; }
    t.primaryVtRva = leas[0]; t.genericVtRva = leas[1];
    const char* why = nullptr;
    if (!rttiIs(m, m.base + t.primaryVtRva, tp.rttiName, 0, read, &why)) { t.why = why ? why : "primary_rtti"; return t; }
    if (!rttiIs(m, m.base + t.genericVtRva, tp.rttiName, static_cast<uint32_t>(host16::tracks::genericToPrimary.value16), read, &why)) {
        t.why = why ? why : "generic_rtti"; return t;
    }
    if (p->confidence < kConfidenceBar) { t.why = "constructor_pin_below_confidence_bar"; return t; }
    t.usable = true; t.why = nullptr;
    return t;
}

// ── self-check with per-group detail ─────────────────────────────────────────────────────────────────────────
struct GroupResult { char group[24] = {}; char kind[12] = {}; unsigned checked = 0, passed = 0; const char* firstFailure = nullptr; const char* why = nullptr; };
constexpr unsigned kMaxGroups = 40;
struct SelfCheckReport {
    bool ran = false, passed = false, peIdentity = false, headerSelfCheck = false;
    const char* headerFailure = nullptr; const char* firstFailure = nullptr;
    ImageMap image;
    GroupResult groups[kMaxGroups]; unsigned groupCount = 0; bool groupOverflow = false;
    DecodedLayout layout;
    TrackClass trackClasses[kTrackClassPinCount]; unsigned trackClassCount = 0;
    unsigned excludedWriteGatePins = 0;
};
inline void groupOf(const char* id, char (&out)[24]) {
    size_t n = 0;
    while (id[n] && id[n] != '.' && id[n] != '@' && n + 1 < sizeof(out)) { out[n] = id[n]; ++n; }
    out[n < sizeof(out) ? n : sizeof(out) - 1] = 0;
}
inline GroupResult* groupSlot(SelfCheckReport& r, const char* id, const char* kind) {
    char g[24] = {}; groupOf(id, g);
    for (unsigned i = 0; i < r.groupCount && i < kMaxGroups; ++i)
        if (!strcmp(r.groups[i].group, g) && !strcmp(r.groups[i].kind, kind)) return &r.groups[i];
    if (r.groupCount >= kMaxGroups) { r.groupOverflow = true; return nullptr; }
    GroupResult& x = r.groups[r.groupCount++];
    memcpy(x.group, g, sizeof(x.group));   // groupOf() terminates g within its 24 bytes
    const size_t kindLength = strlen(kind);
    memcpy(x.kind, kind, kindLength < sizeof(x.kind) - 1 ? kindLength : sizeof(x.kind) - 1);
    return &x;
}
inline void note(SelfCheckReport& r, const char* id, const char* kind, bool ok, const char* why) {
    GroupResult* g = groupSlot(r, id, kind);
    if (!g) { if (!ok && !r.firstFailure) r.firstFailure = id; return; }
    ++g->checked;
    if (ok) ++g->passed;
    else { if (!g->firstFailure) { g->firstFailure = id; g->why = why; } if (!r.firstFailure) r.firstFailure = id; }
}
template <class Read>
inline void runSelfCheck(uintptr_t base, Read read, SelfCheckReport& r) {
    resetInPlace(r);
    r.ran = true;
    // PE identity of the MAPPED image: timestamp and SizeOfImage of the 16 row.
    const bool mapped = readImageMap(base, read, r.image);
    r.peIdentity = mapped && r.image.timestamp == host16::ntTimestamp && r.image.size == host16::imageSize;
    note(r, "pe", "identity", r.peIdentity, mapped ? "host16_pe_identity_mismatch" : "pe_header_unreadable");
    if (!r.peIdentity) { r.passed = false; return; }   // no address of the 16 table may be touched on another image
    CheckedLayoutSources verified{};
    for (const auto& p : host16::kBytePins) {
        if (!p.readPath) { ++r.excludedWriteGatePins; continue; }
        unsigned char want[32] = {}, got[32] = {}; size_t n = 0;
        bool ok = ::compat16::length(p.hex16, sizeof(want), n) && n <= sizeof(got);
        const bool readable = ok && read(base + p.rva16, got, n);
        ok = readable && ::compat16::matches(p.hex16, got, n) && imageClass(r.image, base + p.rva16) == AddressClass::ImageCode;
        if (ok) verified.remember(p, got, n);
        note(r, p.id, "byte", ok, !readable ? "pin_unreadable" : "pin_bytes_mismatch_or_not_code");
    }
    for (const auto& s : host16::kSlotPins) {
        if (!s.readPath) { ++r.excludedWriteGatePins; continue; }
        uintptr_t v = 0;
        const bool readable = read(base + s.table16 + 8 * s.index, &v, sizeof(v));
        const bool ok = readable && v == base + s.target16 && imageClass(r.image, v) == AddressClass::ImageCode;
        note(r, s.id, "slot", ok, readable ? "slot_target_mismatch" : "slot_unreadable");
    }
    for (const auto& x : host16::kRttiPins) {
        const char* why = nullptr;
        const bool ok = rttiIs(r.image, base + x.vtable16, x.typeName, x.thisOffset, read, &why);   // before `why` is passed on
        note(r, x.id, "rtti", ok, why);
    }
    for (const auto& x : kExtraRttiPins) {
        const char* why = nullptr;
        const bool ok = rttiIs(r.image, base + x.vtable16, x.typeName, x.thisOffset, read, &why);   // before `why` is passed on
        note(r, x.id, "rtti", ok, why);
    }
    r.layout = decodeLayout(verified);
    note(r, "decoded.layout", "layout", r.layout.ok, r.layout.ok ? nullptr : (r.layout.firstFailedAssertion ? r.layout.firstFailedAssertion : r.layout.why));
    // Track classes: a class whose pin is below the bar or whose derived vtables carry another class is simply
    // not usable for the census (reported); only the four track classes the census accepts must be usable.
    for (size_t i = 0; i < kTrackClassPinCount; ++i) {
        r.trackClasses[i] = deriveTrackClass(r.image, kTrackClassPins[i], read, verified);
        r.trackClassCount = static_cast<unsigned>(i + 1);
        if (kTrackClassPins[i].isTrack) note(r, kTrackClassPins[i].pinId, "class", r.trackClasses[i].usable, r.trackClasses[i].why);
    }
    // The generated header's own all-or-nothing check must agree.
    const char* why = nullptr;
    r.headerSelfCheck = host16::selfCheck(base, read, &why);
    r.headerFailure = why;
    note(r, "header.selfCheck", "header", r.headerSelfCheck, why);
    bool all = !r.groupOverflow;
    for (unsigned i = 0; i < r.groupCount && i < kMaxGroups; ++i) all = all && r.groups[i].checked == r.groups[i].passed;
    r.passed = all;
}

// ── operations of the chain: requirements and the decision (data) ───────────────────────────────────────────
struct OpRow {
    const char* operation;
    bool memoryImplementation;   // true: a level-0 implementation exists (memory reads only, no host call)
    unsigned probeLevel;         // level at which the operation may run in verification mode
    const char* const* requirements; size_t requirementCount;
    const char* step;            // R1-N2 §7 step it serves
};
static constexpr const char* kRegistryRequirements[] = {
    "activation.managerSlot", "activation.managerVT", "activation.serviceVT", "activation.listVT", "activation.rootVT",
    "activation.serviceOffset", "activation.listOffset", "activation.list.count", "activation.list.head",
    "activation.list.tail", "activation.node.object", "activation.object.root", "activation.activeObject",
};
// R3-N4: the broker step is the context QueryInterface(broker) only; the lookup (slot 3, Low) is refused by the gate.
static constexpr const char* kBrokerRequirements[] = {"iid.broker"};
static constexpr const char* kCensusRequirements[] = {
    "activation.managerSlot", "activation.managerVT", "activation.serviceVT", "activation.listVT", "activation.rootVT",
    "activation.node.object", "activation.object.root", "activation.activeObject",
    "reference.root.queryInterface", "reference.bytes@31cd924", "iid.genericEvent", "iid.trackCompatible",
    "tracks.event.iterator.slot28[midi]", "slot-target@31a9890", "slots.iteratorEnd4", "slots.iteratorNext3",
    "tracks.event.name.slot10[midi]", "slot-target@1b72cb0", "slots.trackPrimaryName55", "tracks.genericToPrimary",
};
static constexpr const char* kTransportRequirements[] = {
    "activation.managerSlot", "activation.managerVT", "activation.serviceVT", "activation.listVT", "activation.rootVT",
    "activation.object.root", "activation.activeObject",
    "transport.transportSlot", "transport.mainVT", "transport.apiVT", "transport.parameterVT", "transport.parameterBitCode@4559080",
    "transport.timeModelVT", "transport.storedTimeVT", "transport.apiOff", "transport.recordParameter", "transport.cycleParameter",
    "transport.punchLinkParameter", "transport.positionModel", "transport.leftModel", "transport.rightModel",
    "transport.punchInModel", "transport.punchOutModel", "transport.timeValue", "transport.timeDescriptor", "transport.timeBounds",
    "transport.metronomeParameter", "transport.parameterBits",
    "transport.slot@6252b70[5]", "transport.slot@6252b70[7]", "transport.slot@6252b70[8]", "transport.slot@6252b70[13]",
    "transport.slot@6252b70[14]", "transport.slot@6252b70[16]", "transport.slot@6252b70[17]", "transport.slot@6252b70[21]",
    "transport.slot@6596630[28]", "transport.playing_reader@3451fc0", "transport.recording_reader@3452750",
    "transport.position_reader@3462f10", "transport.left_locator_reader@3463030", "transport.right_locator_reader@3463050",
    "transport.cycle_reader@3452bb0", "transport.punch_in_reader@3463070", "transport.punch_out_reader@34630e0",
};
#define READ_CHAIN_N(a) (sizeof(a) / sizeof((a)[0]))
static constexpr OpRow kOperations[] = {
    {"inspect_project", true, kProbeBroker, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "4_registry(+5_broker at probe>=1)"},
    {"inspect_native_project_activation", true, kProbeBroker, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "4_registry(+5_broker at probe>=1)"},
    {"inspect_root_track_names", false, kProbeTrackCensus, kCensusRequirements, READ_CHAIN_N(kCensusRequirements), "6_track_census"},
    {"inspect_native_transport_positions", false, kProbeTransportCalls, kTransportRequirements, READ_CHAIN_N(kTransportRequirements), "7_transport"},
    // R5-N6: the observation facility (host16_observe.inc): level 0, memory reads only, zero host calls, whitelisted shapes.
    {"inspect_object_graph", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "observation(level 0, memory only)"},
    // R9-N10: MIDI reads (host16_midi_read.inc): level 0, memory reads only, zero host calls; the 15 ids and reply shapes.
    {"read_midi_parts", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "midi_read(level 0, memory only)"},
    {"inspect_project_track_tree", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "tracks_read(level 0, memory only)"},   // R14-B: full nested tree (was R9 midi_part_listing)
    // R14-A: the time base reads (host16_timebase_ops.inc): level 0, memory reads only, zero host calls; the 15 ids and plain-form reply shapes.
    {"inspect_tempo_map", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "timebase(level 0, memory only)"},
    {"inspect_time_grid", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "timebase(level 0, memory only)"},
    // D13: Cubase's MIDI Display Resolution (host16/host16_display_resolution.inc); the 15 id and reply.
    {"inspect_midi_display_resolution", true, kProbeMemoryOnly, nullptr, 0, "display_resolution(level 0, memory only)"},
    // R14-B: tracks and arrangement reads (host16_tracks_read.inc): level 0, memory reads only, zero host calls; the 15 ids and reply shapes.
    {"inspect_project_track_row_selection", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "tracks_read(level 0, memory only)"},
    {"inspect_audio_events_all", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "tracks_read(level 0, memory only)"},
    {"inspect_marker_tracks", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "tracks_read(level 0, memory only)"},
    // R14-C: automation reads (host16/host16_automation_read.inc): level 0, memory only, zero host calls; the 15 ids.
    {"inspect_mixer_automation_lane_candidates", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "automation_read(level 0, memory only)"},
    {"inspect_channel_automation_lane", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "automation_read(level 0, memory only)"},
    // R14-D: mixer reads (host16/host16_mixer_read.inc): level 0, memory only; the 15 ids and reply shapes.
    {"inspect_mixer_channel_state", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "mixer_read(level 0, memory only)"},
    {"inspect_mixer_controls_state", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "mixer_read(level 0, memory only)"},
    {"inspect_overview_mixer_state", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "mixer_read(level 0, memory only)"},
    {"inspect_mixer_scopes", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "mixer_read(level 0; :cross_check at probe>=2)"},
    {"inspect_project_track_mixer_identity", true, kProbeMemoryOnly, kRegistryRequirements, READ_CHAIN_N(kRegistryRequirements), "mixer_read(level 0, memory only)"},
};
// Sub-step of inspect_project / inspect_native_project_activation that runs only at probe >= 1.
static constexpr OpRow kBrokerStep = {"step.broker_cross_check", false, kProbeBroker, kBrokerRequirements, READ_CHAIN_N(kBrokerRequirements), "5_broker"};
// Always routed on the exact 16 identity (no host object behind them, or bridge-local state only).
static constexpr const char* kServiceOperations[] = {"inspect_read_chain_diagnostic", "set_read_chain_probe_level", "inspect_read_chain_call_targets"};
constexpr size_t kOperationCount = READ_CHAIN_N(kOperations);

inline const OpRow* operationRow(const char* op, size_t nameLength) {
    for (const auto& row : kOperations) if (strlen(row.operation) == nameLength && !memcmp(row.operation, op, nameLength)) return &row;
    return nullptr;
}
inline bool isServiceOperation(const char* op, size_t nameLength) {
    for (const char* name : kServiceOperations) if (strlen(name) == nameLength && !memcmp(name, op, nameLength)) return true;
    return false;
}

constexpr unsigned kMaxMissing = 48;
struct OpDecision {
    bool enabled = false;
    const char* mode = nullptr;          // "memory" | "verification"
    const char* reason = nullptr;        // when refused
    unsigned probeLevelRequired = 0;
    const char* missing[kMaxMissing] = {}; Confidence missingConfidence[kMaxMissing] = {}; unsigned missingCount = 0;
};
inline OpDecision decide(const OpRow& row, bool exactIdentity, bool selfCheckPassed, unsigned probeLevel, bool probeLatched) {
    OpDecision d;
    d.probeLevelRequired = row.probeLevel;
    for (size_t i = 0; i < row.requirementCount; ++i) {
        const char* id = row.requirements[i];
        if (atOrAboveBar(id)) continue;
        if (d.missingCount < kMaxMissing) { d.missing[d.missingCount] = id; d.missingConfidence[d.missingCount] = entryInfo(id).confidence; ++d.missingCount; }
    }
    if (!exactIdentity) { d.reason = "host_identity_not_c16_0_5_174"; return d; }
    if (!selfCheckPassed) { d.reason = "read_chain_self_check_failed"; return d; }
    if (!d.missingCount && row.memoryImplementation) { d.enabled = true; d.mode = "memory"; return d; }
    if (probeLevel >= row.probeLevel && !probeLatched) { d.enabled = true; d.mode = "verification"; return d; }
    d.reason = probeLatched ? "probe_latched_after_mismatch" : d.missingCount ? "prerequisites_below_confidence_bar" : "probe_level_required";
    return d;
}

}  // namespace read_chain
