#pragma once
// Unified project-internal native Copy / Paste / Duplicate / Shared Copy / To Real Copy / Duplicate Tracks
// for Cubase 16.0.5.174 (included inside host16_read_chain::wr after host16_neon450.inc).
//
// Core project-internal primitives (ZERO Project Window, ZERO selection mutation, ZERO UI command dispatch):
//   1. native_copy_paste_events : unified MListNode::clone(mode) + g32.setStart/setName + PProjectEdit::Add + Submit
//      covering MIDI Parts (deep & shared), Audio Parts (deep & shared), Audio Events (same/cross-track),
//      Markers & Range Markers (auto unique ID), Chords, Arranger sections, Tempo events,
//      MIDI Part child events (Notes, CCs, Pitch Bend / Program / Pressure / SysEx), and Tracks
//      (Audio, MIDI, Instrument, Folder, Marker, Drum, Sampler).
//   2. native_to_real_copy      : unified MPartData::clone0 + MSetNodeCommand + PProjectEdit::Submit
//      detaching shared MIDI Parts and Audio Parts into independent real copies in one Undo step.
//   3. native_clipboard_copy / native_clipboard_inspect / native_clipboard_paste / native_clipboard_clear :
//      project-scoped in-bridge native clipboard (stores verified refs + timing offsets, ZERO retained native
//      heap pointers across calls, auto-invalidated on project/epoch change) backed by the exact same core.

namespace copy453 {

struct PinRow {
    const char* id;
    uintptr_t rva;
    const char* prefixDigest;
    uint32_t length;
    uint64_t fnv;
};

static constexpr PinRow kPinCloneMidiPart    = {"cp453.clone.midiPart",   0x22537f0, "10:1ac5d30dafb47ad57d6d4b67f97e9ffccf04fe64a89cc16313569b37e97a80a5",   74, 0xee647e233a4cb92cull};
static constexpr PinRow kPinCloneAudioPart   = {"cp453.clone.audioPart",  0x17453f0, "10:1ac5d30dafb47ad57d6d4b67f97e9ffccf04fe64a89cc16313569b37e97a80a5",   74, 0xa3c916bfd19b33eeull};
static constexpr PinRow kPinCloneAudioEvent  = {"cp453.clone.audioEvent", 0x166fa90, "10:410d162b64f7510f5f835a3a0af2fbacef84be2ae266290e3f0d625f0c31bf7a",   60, 0x0baec6c5a3a2dc43ull};
static constexpr PinRow kPinCloneListNode    = {"cp453.clone.listNode",   0x2741500, "10:93097c655b45ed3f1638797051b99a586d07747c3b2db845b8789ead4cb05e19",   30, 0x003a300db70812ceull};
static constexpr PinRow kPinCloneMidiEvent   = {"cp453.clone.midiEvent",  0x2240640, "07:9651e4f3844fa64067774f39ddc7ff9601227fb9c4a4c6ebf32426c591f57987",    7, 0x1628f48ff74fba48ull};
static constexpr PinRow kPinCloneAudioTrk    = {"cp453.clone.audioTrk",   0x174b5d0, "10:5747f9b91ed6ea5f285f69f340150bdd7598ea37f84f3c20f193d9ef55228c36",  475, 0xa5f7564a03ed0d21ull};
static constexpr PinRow kPinCloneMidiTrk     = {"cp453.clone.midiTrk",    0x22692a0, "10:d2e00b1adedf4fb3cf5a05bee11b9023eca921a45a99d3a84ea341749ee3a629",  920, 0x5ae40824db4bcd16ull};
static constexpr PinRow kPinCloneInstTrk     = {"cp453.clone.instTrk",    0x1ae7350, "10:f38bddeded68cfbee11a1b5c479089ed2d509253d634c869717f0b5b1ab53e48",   44, 0x14ac2389a7862cbdull};
static constexpr PinRow kPinCloneFolderTrk   = {"cp453.clone.folderTrk",  0x27c2ad0, "10:912e38325ea44e3446b14ccd8842a8da95013323c5e537d433d6b436aa52f3f4",  692, 0x2771b2d2645aee5cull};
static constexpr PinRow kPinCloneMarkerTrk   = {"cp453.clone.markerTrk",  0x1958c40, "0b:2e37d6c12400d554fa2f69dc42b1c25a9369ccb8471b499f8f43a866aa272d80",   11, 0xebc7ce4b60125fdeull};
static constexpr PinRow kPinGenGetStart      = {"cp453.gen.getStart",     0x27403e0, "10:86f849edaf2a3876a90ee0bd8d0d30e56462c4b8ecc894e5e57c23ec63c4d04b",  159, 0x28367ec2ba224cf3ull};
static constexpr PinRow kPinGenGetLength     = {"cp453.gen.getLength",    0x273fdd0, "10:86f849edaf2a3876a90ee0bd8d0d30e56462c4b8ecc894e5e57c23ec63c4d04b",  159, 0x5cbc98324f471209ull};
static constexpr PinRow kPinGenSetStart      = {"cp453.gen.setStart",     0x2743060, "10:482595c60aaa0dd96b036a33b36b433d6ef64a7cc5a78f8adfb70b7755ac8005",  471, 0x42f171812c6e228eull};
static constexpr PinRow kPinGenSetName       = {"cp453.gen.setName",      0x2743240, "10:38988c497d6eac4467aa6af6ef077d7760a5bf7864b9a6d873f451a0fb8370d5",  290, 0xa4eacc9317d37f37ull};
static constexpr PinRow kPinFolderSetName    = {"cp453.folder.setName",   0x27c4c40, "10:734c8613243cf80d908527f5b6f068d3747c76e2889f20c52625913ee4e5bd7a",  540, 0x4e176c1fd31e46b6ull};
static constexpr PinRow kPinMarkerSetId      = {"cp453.marker.setId",     0x1745820, "04:d94ef11eefaf1886c3c1734a903f9fa79d3e89648df191c371f27e871cac0ac1",    4, 0x13dafae42e16162aull};
static constexpr PinRow kPinEvLocked         = {"cp453.ev.locked",        0x15cb310, "03:01cb47d078b4841b8408ec4fe278efa83115c6f6e101972987507d2b2b57dcf0",    3, 0x62941518298855c4ull};
static constexpr PinRow kPinObjReleaseThunk  = {"cp453.obj.relThunk",     0x15c31c0, "05:36d9a8465d26cb219ab9f183eeb887a5941e62d0cfbbbded744f5072f89fa20d",    5, 0xb7e7d086ca69c598ull};
static constexpr PinRow kPinObjReleaseBody   = {"cp453.obj.relBody",      0x3b89d20, "10:b704259208d8bcf2b85a754006347063b67813d4ee9c8c6c1ccc01f5e4af3755",   65, 0x7f46e2ffe1fec733ull};
static constexpr PinRow kPinMidiPartClone0   = {"cp453.part.midiClone0",  0x2253880, "10:c2b0b41699adf517103f0cf9bfa9c67515c6cae3a5cca912f619cbd1ada211e5",   88, 0xb24afc7b110023deull};
static constexpr PinRow kPinAudioPartClone0  = {"cp453.part.audioClone0", 0x17454b0, "10:c2b0b41699adf517103f0cf9bfa9c67515c6cae3a5cca912f619cbd1ada211e5",   88, 0x2b7537caeb27ad0dull};
static constexpr PinRow kPinPartOwnerCount   = {"cp453.part.ownerCount",  0x272da00, "10:089ffa5d397c6a462479bce55968fba0a98270de5cd7d95982d14ab0e0922405",  325, 0xb5f6d0656959c41bull};
static constexpr PinRow kPinSetNodeCmdCtor   = {"cp453.cmd.setNodeCtor",  0x2717370, "10:ca528a36c4a50a108b5f8050df65beda77c2a06250c1fadaa38a25efd8666fc7",  126, 0x342cade7a0e64267ull};
static constexpr PinRow kPinOpNew            = {"cp453.alloc.new",        0x3b9b244, "10:db459c7764896729a17b710773f2292080b30b112fc9173214d0a8d45022bc26",   60, 0x0cd5827aab4d5951ull};
static constexpr PinRow kPinAggAppend        = {"cp453.agg.append",       0x2722540, "10:7f6128dcfb3bd921d47d5eaabe4e2d3b8dd3841122570f16b56bdb91c20bb74c",  206, 0x12e5dc36ed4b9aedull};
static constexpr PinRow kPinTrackCanDup      = {"cp453.trk.canDup",       0x1faa5e0, "09:e9c76fb49e4402f61063268391aa35fb1dfd48f915b4f4374d85166096e2590e",    9, 0x0e610a083eea0e7full};
static constexpr PinRow kPinFolderCanDup     = {"cp453.fld.canDup",       0x27c13f0, "10:3eecd7b23a8ff11f029a9078b6006970beb1d19f254e24588c85f07607d1a7bc",  254, 0x7963133a7dda2777ull};
static constexpr PinRow kPinCtxForEvent      = {"cp453.ctx.forEvent",     0x2732380, "10:298773d767d0e49ec2b6ef30b068268ff970d89d13a249dcf5b921dfadaf618d",  372, 0x6f800bd56d5adfc9ull};

static constexpr uintptr_t kMidiPartDataVtRva      = 0x43dc3c8;
static constexpr uintptr_t kAudioPartDataVtRva     = 0x41dbae8;
static constexpr uintptr_t kSetNodeCmdVt0Rva       = 0x428c208;
static constexpr uintptr_t kSetNodeCmdVt16Rva      = 0x428c318;
static constexpr char      kMidiPartDataRtti[]     = ".?AVMMidiPart@Steinberg@@";
static constexpr char      kAudioPartDataRtti[]    = ".?AVMAudioPart@Steinberg@@";
static constexpr char      kSetNodeCmdRtti[]       = ".?AVMSetNodeCommand@Steinberg@@";

static constexpr unsigned kMaxItems = 256;
static constexpr unsigned kMaxListWalk = 65536;
static constexpr double   kMaxSeconds = 1.0e7;

enum class Family : uint8_t {
    MidiPart,
    AudioPart,
    AudioEvent,
    Marker,
    RangeMarker,
    Chord,
    Arranger,
    Tempo,
    MidiChild,
    Track,
};

struct ClassSpec {
    const char* kind;
    const char* rtti;
    uintptr_t vt0;
    uintptr_t vt32;
    Family family;
    bool supportsShared;
    bool isTrack;
    bool isPart;
    const PinRow* clonePin;
    const PinRow* setNamePin;
    const PinRow* canDupPin;
};

static constexpr ClassSpec kClasses[] = {
    {"midi_part",        ".?AVMMidiPartEvent@Steinberg@@",            0x43dbea0, 0x43dc258, Family::MidiPart,    true,  false, true,  &kPinCloneMidiPart,   &kPinGenSetName,    nullptr},
    {"audio_part",       ".?AVMAudioPartEvent@Steinberg@@",           0x41db5f8, 0x41db9b0, Family::AudioPart,   true,  false, true,  &kPinCloneAudioPart,  &kPinGenSetName,    nullptr},
    {"audio_event",      ".?AVMAudioEvent@Steinberg@@",               0x41b61e0, 0x41b6588, Family::AudioEvent,  false, false, false, &kPinCloneAudioEvent, &kPinGenSetName,    nullptr},
    {"marker",           ".?AVMMarkerEvent@Steinberg@@",              0x4297e18, 0x42981d0, Family::Marker,      false, false, false, &kPinCloneListNode,   &kPinGenSetName,    nullptr},
    {"range_marker",     ".?AVMRangeMarkerEvent@Steinberg@@",         0x4298310, 0x42986c8, Family::RangeMarker, false, false, false, &kPinCloneListNode,   &kPinGenSetName,    nullptr},
    {"chord",            ".?AVMChordEvent@Steinberg@@",               0x43d7258, 0x43d7630, Family::Chord,       false, false, false, &kPinCloneMidiEvent,  &kPinGenSetName,    nullptr},
    {"arranger_section", ".?AVMPlayRangeEvent@Steinberg@@",           0x42c2f28, 0x42c32d0, Family::Arranger,    false, false, false, &kPinCloneListNode,   &kPinGenSetName,    nullptr},
    {"tempo",            ".?AVMTempoEvent@Steinberg@@",               0x44757b0, 0x4475b58, Family::Tempo,       false, false, false, &kPinCloneListNode,   &kPinGenSetName,    nullptr},
    {"midi_note",        ".?AVMMidiNote@Steinberg@@",                 0x43d7fe8, 0x43d83c0, Family::MidiChild,   false, false, false, &kPinCloneMidiEvent,  &kPinGenSetName,    nullptr},
    {"midi_cc",          ".?AVMMidiController@Steinberg@@",           0x43d9830, 0x43d9c08, Family::MidiChild,   false, false, false, &kPinCloneMidiEvent,  &kPinGenSetName,    nullptr},
    {"midi_event",       ".?AVMMidiEvent@Steinberg@@",                0x43d7a10, 0x43d7de8, Family::MidiChild,   false, false, false, &kPinCloneMidiEvent,  &kPinGenSetName,    nullptr},
    {"audio_track",      ".?AVMAudioTrackEvent@Steinberg@@",          0x41dc7e0, 0x41dccb0, Family::Track,       false, true,  false, &kPinCloneAudioTrk,   &kPinGenSetName,    &kPinTrackCanDup},
    {"midi_track",       ".?AVMMidiTrackEvent@Steinberg@@",           0x425d0b8, 0x425d590, Family::Track,       false, true,  false, &kPinCloneMidiTrk,    &kPinGenSetName,    &kPinTrackCanDup},
    {"instrument_track", ".?AVMInstrumentTrackEvent@Steinberg@@",     0x425d948, 0x425de28, Family::Track,       false, true,  false, &kPinCloneInstTrk,    &kPinGenSetName,    &kPinTrackCanDup},
    {"folder_track",     ".?AVMFolderTrack@Steinberg@@",              0x4482f80, 0x4483450, Family::Track,       false, true,  false, &kPinCloneFolderTrk,  &kPinFolderSetName, &kPinFolderCanDup},
    {"marker_track",     ".?AVMMarkerTrackEvent@Steinberg@@",         0x4299b00, 0x4299fd0, Family::Track,       false, true,  false, &kPinCloneMarkerTrk,  &kPinGenSetName,    &kPinTrackCanDup},
    {"drum_track",       ".?AVMDrumTrackEvent@DrumTrack@Steinberg@@", 0x425e1e0, 0x425e6c0, Family::Track,       false, true,  false, &kPinCloneInstTrk,    &kPinGenSetName,    &kPinTrackCanDup},
    {"sampler_track",    ".?AVMSamplerTrackEvent@Steinberg@@",        0x4333590, 0x4333a80, Family::Track,       false, true,  false, &kPinCloneInstTrk,    &kPinGenSetName,    &kPinTrackCanDup},
};
static constexpr size_t kClassCount = sizeof(kClasses) / sizeof(kClasses[0]);

// These MIDI Part children are points. Cubase's generic length can be
// a sentinel (0x7fffffff ticks) and cannot contribute to the group span.
static bool copyPointEvent(const ClassSpec& c) {
    return c.family == Family::MidiChild &&
           (!strcmp(c.kind, "midi_cc") || !strcmp(c.kind, "midi_event"));
}

static bool pinOk(const PinRow& p, const char*& why) {
    if (!state.exactIdentity || !state.report.passed || state.hostFault || state.latchedForGood()) {
        why = "host_identity_or_chain_not_ready";
        return false;
    }
    if (!p.rva || !p.length || p.length > 1024) { why = "pin_malformed"; return false; }
    const uintptr_t at = state.base + p.rva;
    if (rc::imageClass(state.report.image, at) != rc::AddressClass::ImageCode ||
        rc::imageClass(state.report.image, at + p.length - 1) != rc::AddressClass::ImageCode) {
        why = "pin_not_in_image_code";
        return false;
    }
    unsigned char got[32] = {};
    size_t n = 0;
    if (!::compat16::length(p.prefixDigest, sizeof(got), n) || n < 3 || n > p.length) {
        why = "pin_prologue_malformed";
        return false;
    }
    if (!rd(at, got, n) || !::compat16::matches(p.prefixDigest, got, n)) {
        why = "pin_prologue_mismatch";
        return false;
    }
    static unsigned char body[1024];
    if (!rd(at, body, p.length) || cg::fnv1a64(body, p.length) != p.fnv) {
        why = "pin_body_digest_mismatch";
        return false;
    }
    return true;
}

static bool vtableRttiOk(uintptr_t vtRva, const char* cls, unsigned off) {
    const char* why = nullptr;
    return rc::rttiIs(state.report.image, state.base + vtRva, cls, off, Reader{}, &why);
}

static bool slotMatchesPin(uintptr_t vtRva, unsigned slot, const PinRow& pin, const char*& why) {
    uintptr_t entry = 0;
    if (!rdv(state.base + vtRva + static_cast<uintptr_t>(slot) * sizeof(uintptr_t), entry) ||
        entry != state.base + pin.rva) {
        why = "vtable_slot_target_mismatch";
        return false;
    }
    return pinOk(pin, why);
}

static const ClassSpec* classifyObject(uintptr_t obj) {
    uintptr_t vt0 = 0, vt32 = 0;
    if (!mr::heapObject(obj) || !rdv(obj, vt0) || !rdv(obj + ttp::kGeneric, vt32)) return nullptr;
    for (size_t i = 0; i < kClassCount; ++i) {
        if (vt0 == state.base + kClasses[i].vt0 && vt32 == state.base + kClasses[i].vt32) {
            return &kClasses[i];
        }
    }
    return nullptr;
}

static bool classPinsOk(const ClassSpec& c, bool needName, const char*& why) {
    if (!vtableRttiOk(c.vt0, c.rtti, 0) || !vtableRttiOk(c.vt32, c.rtti, ttp::kGeneric)) {
        why = "class_rtti_mismatch";
        return false;
    }
    if (!slotMatchesPin(c.vt0, 2, kPinObjReleaseThunk, why)) return false;
    if (!pinOk(kPinObjReleaseBody, why)) return false;
    if (!slotMatchesPin(c.vt0, 25, *c.clonePin, why)) return false;
    if (!slotMatchesPin(c.vt0, 90, kPinEvLocked, why)) return false;
    if (!c.isTrack) {
        if (!slotMatchesPin(c.vt32, 20, kPinGenGetStart, why)) return false;
        if (!slotMatchesPin(c.vt32, 21, kPinGenSetStart, why)) return false;
        if (!slotMatchesPin(c.vt32, 22, kPinGenGetLength, why)) return false;
    }
    if (c.canDupPin && !slotMatchesPin(c.vt0, 134, *c.canDupPin, why)) return false;
    if (needName && c.setNamePin && !slotMatchesPin(c.vt32, 11, *c.setNamePin, why)) return false;
    if ((c.family == Family::Marker || c.family == Family::RangeMarker) &&
        !slotMatchesPin(c.vt0, 117, kPinMarkerSetId, why)) return false;
    return true;
}

// ── Wire parsing helpers (reuse neon450 primitives directly; zero duplication) ──
static bool parseDoubleStrict(const char* p, size_t n, double& out) {
    if (!p || !n || n > 48) return false;
    char buf[64] = {};
    memcpy(buf, p, n);
    buf[n] = '\0';
    char* end = nullptr;
    const double v = strtod(buf, &end);
    if (!end || end != buf + n || !std::isfinite(v)) return false;
    out = v;
    return true;
}

static bool splitKV(const char* p, size_t n, std::string& key, std::string& val) {
    const char* eq = static_cast<const char*>(memchr(p, '=', n));
    if (!eq || eq == p) return false;
    key.assign(p, static_cast<size_t>(eq - p));
    val.assign(eq + 1, n - static_cast<size_t>(eq - p) - 1);
    return true;
}

// ── Safe linked-list walker for MListNode containers (tracks + parts + chords + arranger + tempo + MIDI) ──
static bool walkContainerNodes(uintptr_t containerObj, std::vector<uintptr_t>& out, bool& complete) {
    out.clear();
    complete = false;
    if (!mr::heapObject(containerObj)) return false;
    uintptr_t first = 0, last = 0;
    if (!rdv(containerObj + ttp::kListFirst, first) || !rdv(containerObj + ttp::kListLast, last)) return false;
    if (!first) { complete = (last == 0); return true; }
    std::unordered_set<uintptr_t> seen;
    uintptr_t cur = first, prev = 0;
    while (cur && out.size() < kMaxListWalk) {
        if (!mr::heapObject(cur) || !seen.insert(cur).second) return false;
        uintptr_t pPrev = 0, pNext = 0, pOwner = 0;
        if (!rdv(cur + ttp::kPrev, pPrev) || !rdv(cur + ttp::kNext, pNext) || !rdv(cur + ttp::kOwner, pOwner)) return false;
        if (pPrev != prev || pOwner != containerObj) return false;
        out.push_back(cur);
        prev = cur;
        cur = pNext;
    }
    complete = (cur == 0 && prev == last);
    return complete;
}

// Check whether destination track class accepts the source event family
static bool destinationAccepts(Family fam, const char* dstTrackShortName) {
    if (!dstTrackShortName) return false;
    switch (fam) {
    case Family::MidiPart:
        return !strcmp(dstTrackShortName, "MMidiTrackEvent") ||
               !strcmp(dstTrackShortName, "MInstrumentTrackEvent") ||
               !strcmp(dstTrackShortName, "MDrumTrackEvent") ||
               !strcmp(dstTrackShortName, "MSamplerTrackEvent");
    case Family::AudioPart:
    case Family::AudioEvent:
        return !strcmp(dstTrackShortName, "MAudioTrackEvent");
    case Family::Marker:
    case Family::RangeMarker:
        return !strcmp(dstTrackShortName, "MMarkerTrackEvent");
    case Family::Chord:
        return !strcmp(dstTrackShortName, "MChordTrackEvent");
    case Family::Arranger:
        return !strcmp(dstTrackShortName, "MPlayRangeTrackEvent");
    case Family::Tempo:
        return !strcmp(dstTrackShortName, "MTempoTrackEvent");
    default:
        return false;
    }
}

struct TrackEntry {
    uintptr_t obj = 0;
    uintptr_t ref = 0;
    uintptr_t parentObj = 0;
    uintptr_t container = 0;
    const char* shortName = nullptr;
};

struct ProjectIndex {
    uintptr_t rootObj = 0;
    uintptr_t rootContainer = 0;
    std::vector<TrackEntry> tracks;
    std::unordered_map<uintptr_t, size_t> trackByRef;
    std::unordered_map<uintptr_t, size_t> trackByObj;
    // Direct part/event lookup: generic ref -> (obj, parentTrackObj, partDataOrZero)
    struct NodeLoc {
        uintptr_t obj = 0;
        uintptr_t parentObj = 0;    // owning track or owning part
        uintptr_t containerObj = 0; // MListNode container holding obj
        uintptr_t partData = 0;     // for MidiPart / AudioPart
        bool inPart = false;
    };
    std::unordered_map<uintptr_t, NodeLoc> nodesByRef;
    std::unordered_map<uintptr_t, std::vector<uintptr_t>> partCohort; // partData -> [partRef...]

    const TrackEntry* findTrackByRef(uintptr_t ref) const {
        auto it = trackByRef.find(ref);
        return it == trackByRef.end() ? nullptr : &tracks[it->second];
    }
    const TrackEntry* findTrackByObj(uintptr_t obj) const {
        auto it = trackByObj.find(obj);
        return it == trackByObj.end() ? nullptr : &tracks[it->second];
    }
    const NodeLoc* findNodeByRef(uintptr_t ref) const {
        auto it = nodesByRef.find(ref);
        return it == nodesByRef.end() ? nullptr : &it->second;
    }
};

static bool buildProjectIndex(uintptr_t rootIface, const Proj& snap, ProjectIndex& out) {
    out.rootObj = snap.rootObj;
    out.rootContainer = 0;
    out.tracks.clear();
    out.trackByRef.clear();
    out.trackByObj.clear();
    out.nodesByRef.clear();
    out.partCohort.clear();
    if (!out.rootObj || !rdv(out.rootObj + ttp::kContainer, out.rootContainer) || !out.rootContainer) return false;
    for (unsigned i = 1; i < snap.count; ++i) {
        const PNode& n = snap.n[i];
        if (n.kind == static_cast<uint8_t>(tr::Kind::Track) && n.cls >= 0) {
            TrackEntry te;
            te.obj = n.obj;
            te.ref = n.obj + ttp::kGeneric;
            te.parentObj = n.parentObj;
            te.shortName = ttp::kTrackClasses[n.cls].shortName;
            rdv(n.obj + ttp::kContainer, te.container);
            const size_t idx = out.tracks.size();
            out.tracks.push_back(te);
            out.trackByRef[te.ref] = idx;
            out.trackByObj[te.obj] = idx;
        }
    }
    // Also index the project's dedicated MTempoTrackEvent at rootIface + kTempoInRoot (not always in root track list)
    {
        namespace tp = host16_timebase_profile;
        uintptr_t tTrk = 0, tVt = 0, tNode = 0, tNodeVt = 0;
        if (rootIface && rdv(rootIface + tp::kTempoInRoot, tTrk) && mr::heapObject(tTrk) &&
            rdv(tTrk, tVt) && tVt == state.base + tp::kTempoTrackVt0 &&
            rdv(tTrk + tp::kNodeInTrack, tNode) && mr::heapObject(tNode) &&
            rdv(tNode, tNodeVt) && tNodeVt == state.base + tp::kTempoNodeVt &&
            !out.trackByObj.count(tTrk)) {
            TrackEntry te;
            te.obj = tTrk;
            te.ref = tTrk + ttp::kGeneric;
            te.parentObj = out.rootObj;
            te.container = tNode;
            te.shortName = "MTempoTrackEvent";
            const size_t idx = out.tracks.size();
            out.tracks.push_back(te);
            out.trackByRef[te.ref] = idx;
            out.trackByObj[te.obj] = idx;
        }
    }
    // Walk every track's container (covers MIDI/Audio parts, Audio events, Markers, Chords, Arranger, Tempo!)
    std::vector<uintptr_t> kids;
    for (const auto& t : out.tracks) {
        if (!t.container || !t.shortName) continue;
        if (!strcmp(t.shortName, "MFolderTrack") || !strcmp(t.shortName, "MTimeScaleTrack") ||
            !strcmp(t.shortName, "MAutomationTrackEvent") || !strcmp(t.shortName, "MDeviceTrackEvent"))
            continue;
        bool ok = false;
        if (!strcmp(t.shortName, "MTempoTrackEvent")) {
            namespace tp = host16_timebase_profile;
            kids.clear();
            uintptr_t arrVt = 0, dataPtr = 0;
            int32_t cnt = 0;
            if (rdv(t.container + tp::kArrayInNode, arrVt) && arrVt == state.base + tp::kEventArrayVt &&
                rdv(t.container + tp::kCountInNode, cnt) && cnt > 0 && static_cast<unsigned>(cnt) <= tp::kMaxTempoEvents &&
                rdv(t.container + tp::kDataInNode, dataPtr) && mr::heapObject(dataPtr)) {
                ok = true;
                kids.reserve(static_cast<size_t>(cnt));
                for (int32_t ci = 0; ci < cnt; ++ci) {
                    uintptr_t evPtr = 0;
                    if (!rdv(dataPtr + static_cast<uintptr_t>(ci) * sizeof(uintptr_t), evPtr) || !mr::heapObject(evPtr)) {
                        ok = false; break;
                    }
                    kids.push_back(evPtr);
                }
            }
        } else {
            bool listComplete = false;
            ok = walkContainerNodes(t.container, kids, listComplete) && listComplete;
        }
        if (!ok) continue;
        for (uintptr_t obj : kids) {
            const ClassSpec* cs = classifyObject(obj);
            if (!cs || cs->isTrack) continue;
            ProjectIndex::NodeLoc loc;
            loc.obj = obj;
            loc.parentObj = t.obj;
            loc.containerObj = t.container;
            if (cs->isPart) {
                rdv(obj + ttp::kPartData, loc.partData);
                if (loc.partData) out.partCohort[loc.partData].push_back(obj + ttp::kGeneric);
            }
            out.nodesByRef[obj + ttp::kGeneric] = loc;
        }
    }
    return true;
}

static uintptr_t acquireChildContext(uintptr_t root, uintptr_t keyObj,
                                     std::vector<std::pair<uintptr_t, uintptr_t>>& cache) {
    for (const auto& kv : cache) if (kv.first == keyObj) return kv.second;
    if (keyObj == 0) {
        const uintptr_t c = acquireContext(root, 0);
        if (c) cache.emplace_back(0, c);
        return c;
    }
    uintptr_t c = acquireContext(root, keyObj + ttp::kGeneric);
    if (!c) {
        // Fallback for root-attached tracks (e.g. MTempoTrackEvent): rootCtx->for_event(keyObj + 0x20)
        const char* why = nullptr;
        if (vtableRttiOk(wf::kEditCtxVtRva, ".?AVMEditContext@Steinberg@@", tap::facts::kCtxIfaceInPrimary) &&
            slotMatchesPin(wf::kEditCtxVtRva, 3, kPinCtxForEvent, why)) {
            const uintptr_t rootCtx = acquireChildContext(root, 0, cache);
            if (rootCtx) {
                wcall();
                const uintptr_t sub = reinterpret_cast<uintptr_t>(
                    reinterpret_cast<ContextFn>(callAddress(state.base + kPinCtxForEvent.rva))(
                        reinterpret_cast<void*>(rootCtx), reinterpret_cast<void*>(keyObj + ttp::kGeneric)));
                uintptr_t svt = 0;
                if (sub && mr::heapObject(sub) && rdv(sub, svt) && svt == state.base + wf::kEditCtxVtRva &&
                    wgate(sub, "w.ctx.release", true)) {
                    ++run.ledger.ctxObtained;
                    c = sub;
                }
            }
        }
    }
    if (c) cache.emplace_back(keyObj, c);
    return c;
}

static bool resolveChildInPart(uintptr_t partObj, uintptr_t childRef, ProjectIndex::NodeLoc& out) {
    uintptr_t pdata = 0;
    if (!rdv(partObj + ttp::kPartData, pdata) || !mr::heapObject(pdata)) return false;
    std::vector<uintptr_t> kids;
    bool ok = false;
    if (!walkContainerNodes(pdata, kids, ok) || !ok) return false;
    for (uintptr_t obj : kids) {
        if (obj + ttp::kGeneric == childRef) {
            out.obj = obj;
            out.parentObj = partObj;
            out.containerObj = pdata;
            out.partData = 0;
            out.inPart = true;
            return true;
        }
    }
    return false;
}

// ── Shared request/result types ──
enum class SecMode : uint8_t { Explicit, Keep, After };

struct CopyItemReq {
    uintptr_t srcRef = 0;
    uintptr_t dstRef = 0;   // 0 => same parent as source
    uintptr_t partRef = 0;  // non-zero => srcRef is a child event inside partRef
    SecMode secMode = SecMode::Keep;
    double seconds = 0.0;
    std::wstring name;
};

struct CopyItemResolved {
    const ClassSpec* cls = nullptr;
    uintptr_t srcObj = 0;
    uintptr_t srcRef = 0;
    uintptr_t srcParentObj = 0;     // track or part (or folder/root for tracks)
    uintptr_t srcPartData = 0;      // for MidiPart / AudioPart
    uintptr_t dstParentObj = 0;     // destination track or part or folder/root
    uintptr_t dstContainerObj = 0;  // MListNode container where copy will land
    bool dstIsRoot = false;
    bool dstIsPart = false;
    SecMode secMode = SecMode::Keep;
    double reqSeconds = 0.0;
    double resolvedSeconds = 0.0;
    std::wstring name;
    std::vector<uintptr_t> beforeCohort;
    // Output fields populated during/after execute:
    uintptr_t createdObj = 0;
    uintptr_t createdRef = 0;
    uintptr_t createdPartData = 0;
    double afterStartSec = 0.0;
    double afterEndSec = 0.0;
    bool afterTimingOk = false;
    uint32_t assignedMarkerId = 0;
    std::vector<uintptr_t> afterCohort;
};

struct CopyRequest {
    uint32_t pid = 0;
    uint64_t root = 0;
    int mode = 0; // 0 = independent deep copy, 2 = shared copy
    bool peek = false; // for native_clipboard_copy: measure timings/offsets without modifying clipboard
    std::vector<CopyItemReq> items;
};

// ── Project-scoped in-bridge native clipboard (ZERO retained native heap pointers!) ──
struct ClipboardItem {
    uintptr_t srcRef = 0;
    uintptr_t parentRef = 0;
    uintptr_t partRef = 0;
    const char* kind = nullptr;
    bool isTrack = false;
    double startSeconds = 0.0;
    double endSeconds = 0.0;
    double offsetSeconds = 0.0;
};

struct ClipboardState {
    bool valid = false;
    uint32_t pid = 0;
    uintptr_t root = 0;
    uint64_t scopeEpoch = 0;
    double anchorSeconds = 0.0;
    std::vector<ClipboardItem> items;
};

static ClipboardState& clipboard() {
    static ClipboardState* s = nullptr;
    if (!s) s = new ClipboardState();
    return *s;
}

static bool clipboardValidFor(uintptr_t root) {
    const auto& cb = clipboard();
    return cb.valid && cb.root == root && cb.scopeEpoch == ws.scopeEpoch && cb.pid == GetCurrentProcessId() && !cb.items.empty();
}

static bool parseCopyItems(const std::string& raw, std::vector<CopyItemReq>& out) {
    out.clear();
    if (raw.empty()) return false;
    size_t pos = 0;
    while (pos < raw.size()) {
        if (out.size() >= kMaxItems) return false;
        size_t semi = raw.find(';', pos);
        if (semi == std::string::npos) semi = raw.size();
        const size_t segLen = semi - pos;
        if (!segLen) return false;
        CopyItemReq item;
        bool hasSrc = false;
        size_t fpos = pos;
        while (fpos < semi) {
            size_t comma = raw.find(',', fpos);
            if (comma == std::string::npos || comma > semi) comma = semi;
            std::string k, v;
            if (!splitKV(raw.data() + fpos, comma - fpos, k, v)) return false;
            if (k == "src") {
                uint64_t u = 0;
                if (!neon450::parseU64(v.data(), v.size(), 16, u) || u <= ttp::kGeneric) return false;
                item.srcRef = static_cast<uintptr_t>(u);
                hasSrc = true;
            } else if (k == "dst") {
                uint64_t u = 0;
                if (!neon450::parseU64(v.data(), v.size(), 16, u)) return false;
                item.dstRef = static_cast<uintptr_t>(u);
            } else if (k == "part") {
                uint64_t u = 0;
                if (!neon450::parseU64(v.data(), v.size(), 16, u)) return false;
                item.partRef = static_cast<uintptr_t>(u);
            } else if (k == "sec") {
                if (v == "keep") {
                    item.secMode = SecMode::Keep;
                } else if (v == "after") {
                    item.secMode = SecMode::After;
                } else {
                    double s = 0.0;
                    if (!parseDoubleStrict(v.data(), v.size(), s) || s < 0.0 || s > kMaxSeconds) return false;
                    item.secMode = SecMode::Explicit;
                    item.seconds = s;
                }
            } else if (k == "name") {
                if (!v.empty()) {
                    std::string u8;
                    if (!neon450::decodeHexUtf8(v.data(), v.size(), u8, 512) ||
                        !neon450::utf8ToWideStrict(u8, item.name)) return false;
                }
            } else {
                return false;
            }
            fpos = (comma < semi) ? (comma + 1) : semi;
        }
        if (!hasSrc) return false;
        out.push_back(std::move(item));
        pos = (semi < raw.size()) ? (semi + 1) : raw.size();
    }
    return !out.empty();
}

static bool parseCopyPasteWire(const char* op, CopyRequest& req) {
    req = CopyRequest{};
    const char* p = strchr(op, ':');
    if (!p) return false;
    ++p;
    bool hasPid = false, hasRoot = false, hasItems = false;
    while (*p) {
        const char* next = strchr(p, ':');
        const size_t n = next ? static_cast<size_t>(next - p) : strlen(p);
        std::string k, v;
        if (!splitKV(p, n, k, v)) return false;
        if (k == "expected_pid") {
            uint64_t u = 0;
            if (!neon450::parseU64(v.data(), v.size(), 10, u) || !u || u > UINT32_MAX) return false;
            req.pid = static_cast<uint32_t>(u); hasPid = true;
        } else if (k == "expected_root") {
            uint64_t u = 0;
            if (!neon450::parseU64(v.data(), v.size(), 16, u) || !u) return false;
            req.root = u; hasRoot = true;
        } else if (k == "mode") {
            uint64_t u = 0;
            if (!neon450::parseU64(v.data(), v.size(), 10, u) || (u != 0 && u != 2)) return false;
            req.mode = static_cast<int>(u);
        } else if (k == "peek") {
            uint64_t u = 0;
            if (!neon450::parseU64(v.data(), v.size(), 10, u) || (u != 0 && u != 1)) return false;
            req.peek = (u == 1);
        } else if (k == "items") {
            if (!parseCopyItems(v, req.items)) return false;
            hasItems = true;
        } else {
            return false;
        }
        if (!next) break;
        p = next + 1;
    }
    return hasPid && hasRoot && hasItems;
}

static void emitRefusal(FILE* f, const char* opName, const char* err, unsigned long long callsBefore,
                        const char* detail = nullptr) {
    ++ws.refusals;
    fputs("\"ok\":false,\"operation\":", f); js(f, opName);
    fputs(",\"submitted\":false,\"submit_count\":0,\"executed\":false,\"effect_verified\":false,\"outcome\":\"not_submitted\",\"error\":", f);
    js(f, err);
    if (detail) { fputs(",\"detail\":", f); js(f, detail); }
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore);
    emitLevelMembers(f);
    fputs(",\"project_touched\":false}", f);
}

static void emitFaultUnknown(FILE* f, const char* opName, const char* err, unsigned long long callsBefore) {
    fputs("\"ok\":false,\"operation\":", f); js(f, opName);
    fputs(",\"submitted\":false,\"submit_count\":0,\"executed\":false,\"effect_verified\":false,"
          "\"state_unknown\":true,\"result_unknown\":true,\"automatic_retry_allowed\":false,\"outcome\":\"unknown\",\"error\":", f);
    js(f, err);
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore);
    emitLevelMembers(f);
    fputs(",\"project_touched\":null}", f);
}

// ── Shared Execution Core for native_copy_paste_events AND native_clipboard_paste ──
static void executeCopyPasteCore(FILE* f, const char* opName, const CopyRequest& req) {
    const unsigned long long callsBefore = state.hostCalls;
    // Check if any item targets a track -> requires W12, otherwise W11
    if (!needLevel(f, 11)) return;
    if (const char* gate = editGateRefusal()) return emitRefusal(f, opName, gate, callsBefore);
    if (const char* regWhy = registryCheck(false, false)) return emitRefusal(f, opName, "edit_aggregate_unavailable", callsBefore, regWhy);

    static Registry reg;
    if (!partScope(f, req.pid, req.root, reg, "expected_active_root_mismatch", "pending_arrangement_receipt")) return;
    const uintptr_t root = reg.activeRoot;
    const uint64_t epoch = ws.scopeEpoch;

    static TransportMemory tm0;
    static History h0, h1;
    rc::resetInPlace(tm0); rc::resetInPlace(h0); rc::resetInPlace(h1);
    if (!guardedTransportMemory(tm0, root) || !guardedHistory(h0, root) || !h0.countsComplete)
        return emitRefusal(f, opName, "project_history_or_transport_unreadable", callsBefore);
    if (const char* busy = userBusy(&tm0, &h0, Take::Refuse))
        return emitRefusal(f, opName, busy, callsBefore);

    static Proj cpBefore, cpAfter;
    if (!readTree(cpBefore, root))
        return emitRefusal(f, opName, "before_project_tree_unreadable", callsBefore, cpBefore.error);

    static ProjectIndex* idxBefore = nullptr;
    if (!idxBefore) idxBefore = new ProjectIndex();
    if (!buildProjectIndex(root, cpBefore, *idxBefore))
        return emitRefusal(f, opName, "before_project_index_unavailable", callsBefore);

    // Resolve and validate every requested item BEFORE any host call
    std::vector<CopyItemResolved> plan;
    plan.reserve(req.items.size());
    bool anyTrack = false;
    bool anyMarker = false;
    const char* pinWhy = nullptr;

    if (!wbodiesOf(3)) return emitRefusal(f, opName, "edit_aggregate_body_pins_unqualified", callsBefore);

    for (const auto& item : req.items) {
        CopyItemResolved r;
        r.srcRef = item.srcRef;
        r.secMode = item.secMode;
        r.reqSeconds = item.seconds;
        r.name = item.name;

        if (item.partRef) {
            // Child event inside a MIDI Part or Audio Part
            const auto* srcPartLoc = idxBefore->findNodeByRef(item.partRef);
            if (!srcPartLoc) return emitRefusal(f, opName, "source_part_not_found", callsBefore);
            const ClassSpec* partCls = classifyObject(srcPartLoc->obj);
            if (!partCls || !partCls->isPart) return emitRefusal(f, opName, "source_part_class_unsupported", callsBefore);
            ProjectIndex::NodeLoc childLoc;
            if (!resolveChildInPart(srcPartLoc->obj, item.srcRef, childLoc))
                return emitRefusal(f, opName, "source_part_child_event_not_found", callsBefore);
            const ClassSpec* cs = classifyObject(childLoc.obj);
            if (!cs || cs->isTrack || cs->isPart) return emitRefusal(f, opName, "source_child_class_unsupported", callsBefore);
            if (req.mode == 2) return emitRefusal(f, opName, "shared_copy_requires_midi_or_audio_part", callsBefore);
            r.cls = cs;
            r.srcObj = childLoc.obj;
            r.srcParentObj = srcPartLoc->obj;
            const uintptr_t dstPartRef = item.dstRef ? item.dstRef : item.partRef;
            const auto* dstPartLoc = idxBefore->findNodeByRef(dstPartRef);
            if (!dstPartLoc) return emitRefusal(f, opName, "destination_part_not_found", callsBefore);
            const ClassSpec* dstPartCls = classifyObject(dstPartLoc->obj);
            if (!dstPartCls || dstPartCls->family != partCls->family || !dstPartLoc->partData)
                return emitRefusal(f, opName, "destination_part_class_mismatch", callsBefore);
            r.dstParentObj = dstPartLoc->obj;
            r.dstContainerObj = dstPartLoc->partData;
            r.dstIsPart = true;
        } else if (const auto* te = idxBefore->findTrackByRef(item.srcRef)) {
            // Source is a Track
            const ClassSpec* cs = classifyObject(te->obj);
            if (!cs || !cs->isTrack) return emitRefusal(f, opName, "source_track_class_unsupported", callsBefore);
            if (req.mode == 2) return emitRefusal(f, opName, "shared_copy_requires_midi_or_audio_part", callsBefore);
            if (item.secMode != SecMode::Keep) return emitRefusal(f, opName, "track_copy_does_not_accept_timeline_position", callsBefore);
            anyTrack = true;
            r.cls = cs;
            r.srcObj = te->obj;
            r.srcParentObj = te->parentObj;
            if (!item.dstRef || item.dstRef == idxBefore->rootObj + ttp::kGeneric || item.dstRef == root) {
                r.dstParentObj = (item.dstRef ? idxBefore->rootObj : te->parentObj);
                if (r.dstParentObj == idxBefore->rootObj) {
                    r.dstIsRoot = true;
                    r.dstContainerObj = idxBefore->rootContainer;
                } else {
                    const auto* fld = idxBefore->findTrackByObj(r.dstParentObj);
                    if (!fld || !fld->shortName || strcmp(fld->shortName, "MFolderTrack") || !fld->container)
                        return emitRefusal(f, opName, "destination_parent_folder_unavailable", callsBefore);
                    r.dstContainerObj = fld->container;
                }
            } else {
                const auto* dstFld = idxBefore->findTrackByRef(item.dstRef);
                if (!dstFld || !dstFld->shortName || strcmp(dstFld->shortName, "MFolderTrack") || !dstFld->container)
                    return emitRefusal(f, opName, "destination_folder_track_required", callsBefore);
                r.dstParentObj = dstFld->obj;
                r.dstContainerObj = dstFld->container;
            }
        } else if (const auto* loc = idxBefore->findNodeByRef(item.srcRef)) {
            // Track-level timeline object (MIDI Part, Audio Part, Audio Event, Marker, Range Marker, Chord, Arranger, Tempo)
            const ClassSpec* cs = classifyObject(loc->obj);
            if (!cs || cs->isTrack) return emitRefusal(f, opName, "source_event_class_unsupported", callsBefore);
            if (req.mode == 2 && !cs->supportsShared)
                return emitRefusal(f, opName, "shared_copy_requires_midi_or_audio_part", callsBefore);
            if (cs->family == Family::Marker || cs->family == Family::RangeMarker) anyMarker = true;
            r.cls = cs;
            r.srcObj = loc->obj;
            r.srcParentObj = loc->parentObj;
            r.srcPartData = loc->partData;
            if (cs->isPart) {
                if (!r.srcPartData) return emitRefusal(f, opName, "source_part_data_unavailable", callsBefore);
                auto cit = idxBefore->partCohort.find(r.srcPartData);
                if (cit != idxBefore->partCohort.end()) r.beforeCohort = cit->second;
            }
            const TrackEntry* dstTrk = item.dstRef ? idxBefore->findTrackByRef(item.dstRef)
                                                   : idxBefore->findTrackByObj(loc->parentObj);
            if (!dstTrk || !dstTrk->container || !destinationAccepts(cs->family, dstTrk->shortName))
                return emitRefusal(f, opName, "destination_track_missing_or_incompatible", callsBefore);
            r.dstParentObj = dstTrk->obj;
            r.dstContainerObj = dstTrk->container;
        } else {
            return emitRefusal(f, opName, "source_object_not_found_in_active_project", callsBefore);
        }

        if (!classPinsOk(*r.cls, !r.name.empty(), pinWhy))
            return emitRefusal(f, opName, "copy_paste_call_gate_refused", callsBefore, pinWhy);
        plan.push_back(std::move(r));
    }

    if (anyTrack && !needLevel(f, 12)) return;

    // Track max marker ID per destination marker track so cloned markers never collide on ID
    std::unordered_map<uintptr_t, uint32_t> nextMarkerIdByContainer;
    if (anyMarker) {
        std::vector<uintptr_t> existing;
        for (const auto& r : plan) {
            if (r.cls->family != Family::Marker && r.cls->family != Family::RangeMarker) continue;
            if (nextMarkerIdByContainer.count(r.dstContainerObj)) continue;
            uint32_t maxId = 0;
            bool ok = false;
            if (walkContainerNodes(r.dstContainerObj, existing, ok) && ok) {
                for (uintptr_t m : existing) {
                    uint32_t mid = 0;
                    if (rdv(m + ttp::kMarkerId, mid) && mid > maxId) maxId = mid;
                }
            }
            nextMarkerIdByContainer[r.dstContainerObj] = maxId;
        }
    }

    // Check aggregate & context acquisition and perform all clones + placements + adds in ONE Submit!
    uintptr_t agg = 0;
    std::vector<std::pair<uintptr_t, uintptr_t>> ctxCache; // key (0 for root, else parentObj) -> MEditContext@224
    auto getCtx = [&](uintptr_t keyObj) -> uintptr_t {
        return acquireChildContext(root, keyObj, ctxCache);
    };
    auto releaseResources = [&]() {
        if (agg) { const uintptr_t a = agg; agg = 0; releaseAgg(a); }
        for (size_t idx = ctxCache.size(); idx-- > 0; ) {
            if (ctxCache[idx].second) { const uintptr_t c = ctxCache[idx].second; ctxCache[idx].second = 0; releaseCtx(c); }
        }
        ctxCache.clear();
    };

    const char* execErr = nullptr;
    const char* execDetail = nullptr;
    bool submitted = false;
    bool faulted = false;
    wchar_t undoLabel[128] = {};
    if (anyTrack) swprintf_s(undoLabel, L"Codex Duplicate Tracks %lu %llu", GetCurrentProcessId(), requestIdNow);
    else if (req.mode == 2) swprintf_s(undoLabel, L"Codex Shared Copy %lu %llu", GetCurrentProcessId(), requestIdNow);
    else swprintf_s(undoLabel, L"Codex Native Copy Paste %lu %llu", GetCurrentProcessId(), requestIdNow);

    using CloneFn = uintptr_t (*)(void*, int);
    using LockedFn = bool (*)(void*);
    using CanDupFn = bool (*)(void*);
    using GetDoubleFn = double (*)(void*, void*);
    using SetStartFn = int32_t (*)(void*, void*, double, void*);
    using SetNameFn = int32_t (*)(void*, void*, const wchar_t*, void*);
    using CpSetIdFn = void (*)(void*, uint32_t);
    using RelFn = uint32_t (*)(void*);

    std::unordered_set<uintptr_t> createdSet;

    auto stageAndSubmit = [&]() {
        NativeRegionCacheScope regions;
        agg = acquireAggregate();
        if (!agg) { execErr = "edit_aggregate_unavailable"; execDetail = run.why; return; }
        const uintptr_t tMode = wtarget(agg, "w.agg.setMode");
        const uintptr_t tAdd = wtarget(agg, "w.agg.add");
        const uintptr_t tSubmit = wtarget(agg, "w.agg.submit");
        if (!tMode || !tAdd || !tSubmit) { execErr = "edit_aggregate_call_gate_refused"; return; }
        wcall();
        if (reinterpret_cast<ModeFn>(callAddress(tMode))(reinterpret_cast<void*>(agg), 0) != 0 || !modeIsZero(agg)) {
            execErr = "supported_mode_zero_edit_aggregate_required"; return;
        }

        const uintptr_t pGetStart  = state.base + kPinGenGetStart.rva;
        const uintptr_t pGetLength = state.base + kPinGenGetLength.rva;
        const uintptr_t pSetStart  = state.base + kPinGenSetStart.rva;
        const uintptr_t pSetId     = state.base + kPinMarkerSetId.rva;
        const uintptr_t pRelThunk  = state.base + kPinObjReleaseThunk.rva;

        for (size_t i = 0; i < plan.size(); ++i) {
            auto& r = plan[i];
            const ClassSpec& c = *r.cls;

            // Acquire target context (0 => root track list; else parent track/part/folder)
            const uintptr_t dstKey = r.dstIsRoot ? 0 : r.dstParentObj;
            const uintptr_t dstCtx = getCtx(dstKey);
            if (!dstCtx || !wgate(dstCtx, "w.ctx.release", false)) {
                execErr = "destination_edit_context_unavailable"; execDetail = run.why; return;
            }
            // Verify context owner matches expected destination container!
            uintptr_t ctxOwner = 0;
            if (!rdv(dstCtx - tap::facts::kCtxIfaceInPrimary + tap::facts::kCtxOwner, ctxOwner) || ctxOwner != r.dstContainerObj) {
                execErr = "destination_context_container_mismatch"; return;
            }

            // Track duplicability check
            if (c.isTrack && c.canDupPin) {
                wcall();
                const bool okDup = reinterpret_cast<CanDupFn>(callAddress(state.base + c.canDupPin->rva))(reinterpret_cast<void*>(r.srcObj));
                if (!okDup) { execErr = "source_track_not_duplicable"; return; }
            }

            // If SecMode::After, measure source start + length in project seconds via source context
            double targetSec = r.reqSeconds;
            if (!c.isTrack && r.secMode == SecMode::After) {
                const uintptr_t srcCtx = getCtx(r.srcParentObj);
                if (!srcCtx) { execErr = "source_edit_context_unavailable"; execDetail = run.why; return; }
                wcall();
                const double s0 = reinterpret_cast<GetDoubleFn>(callAddress(pGetStart))(reinterpret_cast<void*>(r.srcObj + ttp::kGeneric), reinterpret_cast<void*>(srcCtx));
                double len = 0.0;
                if (!copyPointEvent(c)) {
                    wcall();
                    len = reinterpret_cast<GetDoubleFn>(callAddress(pGetLength))(reinterpret_cast<void*>(r.srcObj + ttp::kGeneric), reinterpret_cast<void*>(srcCtx));
                }
                if (!std::isfinite(s0) || !std::isfinite(len) || len < 0.0 || s0 + len < 0.0 || s0 + len > kMaxSeconds) {
                    execErr = "source_event_bounds_unreadable_for_after_placement"; return;
                }
                targetSec = s0 + len;
            }
            r.resolvedSeconds = targetSec;

            // Lock check on source
            wcall();
            if (reinterpret_cast<LockedFn>(callAddress(state.base + kPinEvLocked.rva))(reinterpret_cast<void*>(r.srcObj))) {
                execErr = "source_object_locked"; return;
            }

            // Clone! (mode=0 independent deep copy, mode=2 native shared copy for MIDI/Audio Part)
            wcall();
            const uintptr_t copy = reinterpret_cast<CloneFn>(callAddress(state.base + c.clonePin->rva))(
                reinterpret_cast<void*>(r.srcObj), req.mode);
            if (!copy || copy == r.srcObj || !createdSet.insert(copy).second) {
                execErr = "native_clone_returned_null_or_aliased"; return;
            }

            // Verify detached clone identity & invariants BEFORE touching or releasing it!
            // Never call releaseDetached() if primary identity, detached ownership, or refcount failed.
            uintptr_t cvt0 = 0, cvt32 = 0, cOwner = 1;
            uint32_t cRefs = 0;
            if (!mr::heapObject(copy) ||
                !rdv(copy, cvt0) || cvt0 != state.base + c.vt0 ||
                !rdv(copy + ttp::kGeneric, cvt32) || cvt32 != state.base + c.vt32 ||
                !rdv(copy + ttp::kOwner, cOwner) || cOwner != 0 ||
                !rdv(copy + wf::kRefCountInPrimary, cRefs) || cRefs == 0) {
                execErr = "detached_clone_identity_unverified"; return;
            }

            auto releaseDetached = [&]() {
                wcall();
                reinterpret_cast<RelFn>(callAddress(pRelThunk))(reinterpret_cast<void*>(copy));
            };

            if (c.isPart) {
                uintptr_t cData = 0;
                if (!rdv(copy + ttp::kPartData, cData) || !mr::heapObject(cData)) {
                    releaseDetached();
                    execErr = "detached_part_clone_data_missing"; return;
                }
                if (req.mode == 0 && cData == r.srcPartData) {
                    releaseDetached();
                    execErr = "independent_part_clone_aliased_source_data"; return;
                }
                if (req.mode == 2 && cData != r.srcPartData) {
                    releaseDetached();
                    execErr = "shared_part_clone_did_not_share_source_data"; return;
                }
                r.createdPartData = cData;
            }

            // Position cloned timeline object if Explicit or After
            if (!c.isTrack && r.secMode != SecMode::Keep) {
                wcall();
                const int32_t sr = reinterpret_cast<SetStartFn>(callAddress(pSetStart))(
                    reinterpret_cast<void*>(copy + ttp::kGeneric), reinterpret_cast<void*>(dstCtx), targetSec, nullptr);
                if (sr != 0) {
                    releaseDetached();
                    execErr = "detached_clone_set_start_rejected"; return;
                }
            }

            // Assign fresh unique marker ID for cloned markers
            if (c.family == Family::Marker || c.family == Family::RangeMarker) {
                const uint32_t mid = ++nextMarkerIdByContainer[r.dstContainerObj];
                wcall();
                reinterpret_cast<CpSetIdFn>(callAddress(pSetId))(reinterpret_cast<void*>(copy), mid);
                r.assignedMarkerId = mid;
            }

            // Optional name override on detached object (zero extra Undo step)
            if (!r.name.empty() && c.setNamePin) {
                wcall();
                const int32_t nr = reinterpret_cast<SetNameFn>(callAddress(state.base + c.setNamePin->rva))(
                    reinterpret_cast<void*>(copy + ttp::kGeneric), reinterpret_cast<void*>(dstCtx), r.name.c_str(), nullptr);
                if (nr != 0) {
                    releaseDetached();
                    execErr = "detached_clone_set_name_rejected"; return;
                }
            }

            // Queue into aggregate via w.agg.add (takes ownership on success!)
            if (!modeIsZero(agg)) { releaseDetached(); execErr = "aggregate_mode_changed_during_staging"; return; }
            wcall();
            const int32_t ar = reinterpret_cast<AddRemoveFn>(callAddress(tAdd))(
                reinterpret_cast<void*>(agg), reinterpret_cast<void*>(dstCtx), reinterpret_cast<void*>(copy));
            if (ar != 0) {
                releaseDetached();
                execErr = "host_aggregate_add_rejected"; return;
            }
            r.createdObj = copy;
            r.createdRef = copy + ttp::kGeneric;
        }

        // Final scope & history pre-submit check
        static History hp;
        rc::resetInPlace(hp);
        if (!granted(anyTrack ? 12 : 11) || !freshProject(root, epoch) || !projectIsActiveRoot(root) ||
            !guardedHistory(hp, root) || hp.busy || hp.top.entry != h0.top.entry || hp.top.node != h0.top.node ||
            !modeIsZero(agg)) {
            execErr = "project_or_history_changed_before_submit";
            return;
        }

        // Commit entire batch in ONE single native Cubase Undo step!
        submitted = true;
        ++ws.editsSubmitted;
        wcall();
        reinterpret_cast<SubmitFn>(callAddress(tSubmit))(
            reinterpret_cast<void*>(agg), reinterpret_cast<void*>(root), undoLabel);
    };

    if (!H16_GUARD(stageAndSubmit, "host16_copy453_execute")) {
        faulted = true;
        state.hostFault = true;
        latch("w11_copy453", "read_chain_guarded_fault_during_host_call");
        wdrop("host_fault");
        execErr = "copy_paste_guarded_fault";
    }
    auto cleanup = [&]() { releaseResources(); };
    if (!H16_GUARD(cleanup, "host16_copy453_cleanup")) {
        faulted = true;
        state.hostFault = true;
    }

    wuse();

    if (!submitted) {
        if (faulted) {
            return emitFaultUnknown(f, opName, execErr ? execErr : "copy_paste_guarded_fault", callsBefore);
        }
        return emitRefusal(f, opName, execErr ? execErr : "copy_paste_not_submitted", callsBefore, execDetail);
    }

    // Independent post-readback & verification!
    bool verifiedAll = !faulted && freshProject(root, epoch) && readTree(cpAfter, root);
    static ProjectIndex* idxAfter = nullptr;
    if (!idxAfter) idxAfter = new ProjectIndex();
    if (verifiedAll) verifiedAll = buildProjectIndex(root, cpAfter, *idxAfter);

    if (verifiedAll) {
        // Verify each created item landed in its exact destination container & measure its exact post-commit timing!
        std::vector<std::pair<uintptr_t, uintptr_t>> rCtx;
        auto readAfterTimings = [&]() {
            NativeRegionCacheScope regions;
            const uintptr_t pGetStart  = state.base + kPinGenGetStart.rva;
            const uintptr_t pGetLength = state.base + kPinGenGetLength.rva;
            auto getRCtx = [&](uintptr_t keyObj) -> uintptr_t {
                return acquireChildContext(root, keyObj, rCtx);
            };
            for (auto& r : plan) {
                bool present = false;
                if (r.cls->isTrack) {
                    const auto* te = idxAfter->findTrackByRef(r.createdRef);
                    present = te && te->obj == r.createdObj && te->parentObj == r.dstParentObj;
                } else if (r.dstIsPart) {
                    ProjectIndex::NodeLoc childLoc;
                    present = resolveChildInPart(r.dstParentObj, r.createdRef, childLoc) && childLoc.obj == r.createdObj;
                } else {
                    const auto* loc = idxAfter->findNodeByRef(r.createdRef);
                    present = loc && loc->obj == r.createdObj && loc->parentObj == r.dstParentObj;
                    if (present && r.cls->isPart) {
                        r.createdPartData = loc->partData;
                        if (req.mode == 0) present = (loc->partData != 0 && loc->partData != r.srcPartData);
                        else if (req.mode == 2) present = (loc->partData == r.srcPartData);
                        auto cit = idxAfter->partCohort.find(loc->partData);
                        if (cit != idxAfter->partCohort.end()) r.afterCohort = cit->second;
                    }
                }
                if (!present) { verifiedAll = false; continue; }
                if (!r.cls->isTrack) {
                    const uintptr_t c = getRCtx(r.dstParentObj);
                    if (c) {
                        wcall();
                        const double s0 = reinterpret_cast<GetDoubleFn>(callAddress(pGetStart))(reinterpret_cast<void*>(r.createdObj + ttp::kGeneric), reinterpret_cast<void*>(c));
                        double ln = 0.0;
                        if (!copyPointEvent(*r.cls)) {
                            wcall();
                            ln = reinterpret_cast<GetDoubleFn>(callAddress(pGetLength))(reinterpret_cast<void*>(r.createdObj + ttp::kGeneric), reinterpret_cast<void*>(c));
                        }
                        if (std::isfinite(s0) && std::isfinite(ln)) {
                            r.afterStartSec = s0;
                            r.afterEndSec = s0 + (ln > 0.0 ? ln : 0.0);
                            r.afterTimingOk = true;
                        }
                    }
                }
            }
        };
        if (!H16_GUARD(readAfterTimings, "host16_copy453_readback")) {
            verifiedAll = false;
            faulted = true;
            state.hostFault = true;
        }
        auto releaseRCtx = [&]() {
            for (size_t idx = rCtx.size(); idx-- > 0; ) {
                if (rCtx[idx].second) { const uintptr_t c = rCtx[idx].second; rCtx[idx].second = 0; releaseCtx(c); }
            }
            rCtx.clear();
        };
        if (!H16_GUARD(releaseRCtx, "host16_copy453_readback_cleanup")) {
            faulted = true;
            state.hostFault = true;
        }
    }

    const bool hOk = !faulted && freshProject(root, epoch) && guardedHistory(h1, root) && !h1.busy;
    const bool oneStep = hOk && oneNewStep(h0, h1);
    const bool owned = oneStep && fullLabel(h1.top) && sameLabel(h1.top, undoLabel);
    if (owned) noteOwned(h1);

    const bool ok = verifiedAll && !faulted;
    fold16::confirmSubmit222(h0, h1, undoLabel, ok && owned);
    fputs("\"ok\":", f); fputs(jb(ok), f);
    fputs(",\"operation\":", f); js(f, opName);
    fprintf(f, ",\"native_project_internal\":true,\"mode\":%d,\"shared\":%s,\"submitted\":true,\"submit_count\":1,\"executed\":true,"
               "\"effect_verified\":%s,\"expected_pid\":%u,\"active_root\":\"%llx\","
               "\"one_host_undo_step\":%s,\"history_ownership\":%s,\"result_unknown\":%s,\"automatic_retry_allowed\":false,"
               "\"outcome\":",
            req.mode, jb(req.mode == 2), jb(verifiedAll), req.pid, static_cast<unsigned long long>(root),
            jb(oneStep), jb(owned), jb(faulted));
    js(f, ok ? "applied" : (faulted ? "unknown" : "unverified"));
    fputs(",\"created\":[", f);
    for (size_t i = 0; i < plan.size(); ++i) {
        const auto& r = plan[i];
        fputs(i ? ",{\"ref\":\"" : "{\"ref\":\"", f);
        fprintf(f, "%llx\",\"source_ref\":\"%llx\",\"target_parent_ref\":\"%llx\",\"kind\":",
                static_cast<unsigned long long>(r.createdRef),
                static_cast<unsigned long long>(r.srcRef),
                static_cast<unsigned long long>(r.dstIsRoot ? (idxBefore->rootObj + ttp::kGeneric) : (r.dstParentObj + ttp::kGeneric)));
        js(f, r.cls->kind);
        if (r.dstIsPart) {
            fprintf(f, ",\"source_part_ref\":\"%llx\",\"part_ref\":\"%llx\"",
                    static_cast<unsigned long long>(r.srcParentObj + ttp::kGeneric),
                    static_cast<unsigned long long>(r.dstParentObj + ttp::kGeneric));
        }
        if (r.afterTimingOk) {
            fprintf(f, ",\"start_seconds\":%.17g,\"end_seconds\":%.17g", r.afterStartSec, r.afterEndSec);
        }
        if (r.assignedMarkerId) {
            fprintf(f, ",\"marker_id\":%u", r.assignedMarkerId);
        }
        if (r.cls->isPart) {
            fprintf(f, ",\"part_data_ref\":\"%llx\",\"source_part_data_ref\":\"%llx\",\"shared_with_source\":%s",
                    static_cast<unsigned long long>(r.createdPartData),
                    static_cast<unsigned long long>(r.srcPartData),
                    jb(r.createdPartData && r.createdPartData == r.srcPartData));
            fputs(",\"before_cohort_refs\":[", f);
            for (size_t k = 0; k < r.beforeCohort.size(); ++k)
                fprintf(f, "%s\"%llx\"", k ? "," : "", static_cast<unsigned long long>(r.beforeCohort[k]));
            fputs("],\"after_cohort_refs\":[", f);
            for (size_t k = 0; k < r.afterCohort.size(); ++k)
                fprintf(f, "%s\"%llx\"", k ? "," : "", static_cast<unsigned long long>(r.afterCohort[k]));
            fputc(']', f);
        }
        fputc('}', f);
    }
    fputs("],\"error\":", f);
    js(f, ok ? nullptr : (faulted ? "copy_paste_guarded_fault" : "created_objects_post_readback_unverified"));
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore);
    emitLevelMembers(f);
    fputs(",\"project_touched\":true}", f);
}

static void opNativeCopyPasteEvents(FILE* f, const char* op) {
    CopyRequest req;
    if (!parseCopyPasteWire(op, req))
        return emitRefusal(f, "native_copy_paste_events", "invalid_native_copy_paste_wire", state.hostCalls);
    executeCopyPasteCore(f, "native_copy_paste_events", req);
}

// ── Operation 2: native_to_real_copy (MMidiPartEvent AND MAudioPartEvent, single or batch, ZERO UI!) ──
static void opNativeToRealCopy(FILE* f, const char* op) {
    static constexpr const char* kOp = "native_to_real_copy";
    const unsigned long long callsBefore = state.hostCalls;
    if (!needLevel(f, 11)) return;
    if (const char* gate = editGateRefusal()) return emitRefusal(f, kOp, gate, callsBefore);
    if (const char* regWhy = registryCheck(false, false)) return emitRefusal(f, kOp, "edit_aggregate_unavailable", callsBefore, regWhy);

    // Parse: native_to_real_copy:expected_pid=<dec>:expected_root=<hex>:parts=<hex1>,<hex2>,...
    uint32_t pid = 0; uint64_t reqRoot = 0;
    bool hasPid = false, hasRoot = false;
    std::vector<uintptr_t> partRefs;
    const char* p = strchr(op, ':');
    if (!p) return emitRefusal(f, kOp, "invalid_to_real_copy_wire", callsBefore);
    ++p;
    while (*p) {
        const char* next = strchr(p, ':');
        const size_t n = next ? static_cast<size_t>(next - p) : strlen(p);
        std::string k, v;
        if (!splitKV(p, n, k, v)) return emitRefusal(f, kOp, "invalid_to_real_copy_wire", callsBefore);
        if (k == "expected_pid") {
            uint64_t u = 0;
            if (!neon450::parseU64(v.data(), v.size(), 10, u) || !u || u > UINT32_MAX) return emitRefusal(f, kOp, "invalid_pid", callsBefore);
            pid = static_cast<uint32_t>(u); hasPid = true;
        } else if (k == "expected_root") {
            uint64_t u = 0;
            if (!neon450::parseU64(v.data(), v.size(), 16, u) || !u) return emitRefusal(f, kOp, "invalid_root", callsBefore);
            reqRoot = u; hasRoot = true;
        } else if (k == "parts") {
            size_t pos = 0;
            std::unordered_set<uintptr_t> seen;
            while (pos < v.size()) {
                size_t c = v.find(',', pos);
                if (c == std::string::npos) c = v.size();
                uint64_t u = 0;
                if (!neon450::parseU64(v.data() + pos, c - pos, 16, u) || u <= ttp::kGeneric ||
                    !seen.insert(static_cast<uintptr_t>(u)).second || partRefs.size() >= kMaxItems)
                    return emitRefusal(f, kOp, "invalid_part_ref_list", callsBefore);
                partRefs.push_back(static_cast<uintptr_t>(u));
                pos = (c < v.size()) ? (c + 1) : v.size();
            }
        } else {
            return emitRefusal(f, kOp, "unknown_to_real_copy_arg", callsBefore);
        }
        if (!next) break;
        p = next + 1;
    }
    if (!hasPid || !hasRoot || partRefs.empty())
        return emitRefusal(f, kOp, "explicit_part_refs_required", callsBefore);

    static Registry reg;
    if (!partScope(f, pid, reqRoot, reg, "expected_active_root_mismatch", "pending_arrangement_receipt")) return;
    const uintptr_t root = reg.activeRoot;
    const uint64_t epoch = ws.scopeEpoch;

    static TransportMemory tm0;
    static History h0, h1;
    rc::resetInPlace(tm0); rc::resetInPlace(h0); rc::resetInPlace(h1);
    if (!guardedTransportMemory(tm0, root) || !guardedHistory(h0, root) || !h0.countsComplete)
        return emitRefusal(f, kOp, "project_history_or_transport_unreadable", callsBefore);
    if (const char* busy = userBusy(&tm0, &h0, Take::Refuse))
        return emitRefusal(f, kOp, busy, callsBefore);

    // Pin gate check for MSetNodeCommand + MPartData::clone0 / ownerCount / release / alloc / append
    const char* pinWhy = nullptr;
    if (!wbodiesOf(3) ||
        !pinOk(kPinOpNew, pinWhy) || !pinOk(kPinAggAppend, pinWhy) || !pinOk(kPinSetNodeCmdCtor, pinWhy) ||
        !pinOk(kPinObjReleaseBody, pinWhy) || !pinOk(kPinPartOwnerCount, pinWhy) ||
        !vtableRttiOk(kSetNodeCmdVt0Rva, kSetNodeCmdRtti, 0) ||
        !vtableRttiOk(kSetNodeCmdVt16Rva, kSetNodeCmdRtti, 16) ||
        !vtableRttiOk(kMidiPartDataVtRva, kMidiPartDataRtti, 0) ||
        !vtableRttiOk(kAudioPartDataVtRva, kAudioPartDataRtti, 0) ||
        !slotMatchesPin(kMidiPartDataVtRva, 2, kPinObjReleaseBody, pinWhy) ||
        !slotMatchesPin(kMidiPartDataVtRva, 24, kPinMidiPartClone0, pinWhy) ||
        !slotMatchesPin(kMidiPartDataVtRva, 30, kPinPartOwnerCount, pinWhy) ||
        !slotMatchesPin(kAudioPartDataVtRva, 2, kPinObjReleaseBody, pinWhy) ||
        !slotMatchesPin(kAudioPartDataVtRva, 24, kPinAudioPartClone0, pinWhy) ||
        !slotMatchesPin(kAudioPartDataVtRva, 30, kPinPartOwnerCount, pinWhy))
        return emitRefusal(f, kOp, "to_real_copy_call_gate_refused", callsBefore, pinWhy);

    static Proj trBefore, trAfter;
    if (!readTree(trBefore, root))
        return emitRefusal(f, kOp, "before_project_tree_unreadable", callsBefore, trBefore.error);
    static ProjectIndex* idxBefore = nullptr;
    if (!idxBefore) idxBefore = new ProjectIndex();
    if (!buildProjectIndex(root, trBefore, *idxBefore))
        return emitRefusal(f, kOp, "before_project_index_unavailable", callsBefore);

    struct TargetPart {
        uintptr_t ref = 0, obj = 0, container = 0, oldData = 0, newData = 0;
        const ClassSpec* cls = nullptr;
        uint32_t ownerCountBefore = 0;
        bool converted = false;
        std::vector<uintptr_t> beforeCohort, afterCohort;
    };
    std::vector<TargetPart> targets;
    targets.reserve(partRefs.size());

    for (uintptr_t pr : partRefs) {
        const auto* loc = idxBefore->findNodeByRef(pr);
        if (!loc) return emitRefusal(f, kOp, "requested_part_not_found", callsBefore);
        const ClassSpec* cs = classifyObject(loc->obj);
        if (!cs || !cs->isPart || !loc->partData || !loc->containerObj)
            return emitRefusal(f, kOp, "to_real_copy_requires_midi_or_audio_part", callsBefore);
        if (!vtableRttiOk(cs->vt0, cs->rtti, 0) || !slotMatchesPin(cs->vt0, 90, kPinEvLocked, pinWhy))
            return emitRefusal(f, kOp, "to_real_copy_call_gate_refused", callsBefore, pinWhy);
        // Verify partData vtable matches MMidiPart or MAudioPart!
        uintptr_t dvt = 0;
        const uintptr_t expectedDvt = state.base + (cs->family == Family::MidiPart ? kMidiPartDataVtRva : kAudioPartDataVtRva);
        if (!rdv(loc->partData, dvt) || dvt != expectedDvt)
            return emitRefusal(f, kOp, "part_data_vtable_mismatch", callsBefore);
        TargetPart tp;
        tp.ref = pr; tp.obj = loc->obj; tp.container = loc->containerObj;
        tp.oldData = loc->partData; tp.cls = cs;
        auto cit = idxBefore->partCohort.find(tp.oldData);
        if (cit != idxBefore->partCohort.end()) tp.beforeCohort = cit->second;
        targets.push_back(std::move(tp));
    }

    using LockedFn = bool (*)(void*);
    using OwnerCntFn = uint32_t (*)(void*, int32_t, bool);
    using CloneDataFn = uintptr_t (*)(void*);
    using AllocFn = void* (*)(size_t);
    using SetNodeCtorFn = void* (*)(void*, void*, void*, void*);
    using AppendFn = void (*)(void*, void*);
    using RelFn = uint32_t (*)(void*);

    uintptr_t agg = 0;
    const char* execErr = nullptr;
    bool submitted = false;
    bool faulted = false;
    unsigned sharedFound = 0;
    wchar_t undoLabel[128] = {};
    swprintf_s(undoLabel, L"Codex To Real Copy %lu %llu", GetCurrentProcessId(), requestIdNow);

    auto runDetach = [&]() {
        NativeRegionCacheScope regions;
        // Lock check + host ownerCount cross-check on every target part before staging
        for (auto& tp : targets) {
            wcall();
            if (reinterpret_cast<LockedFn>(callAddress(state.base + kPinEvLocked.rva))(reinterpret_cast<void*>(tp.obj))) {
                execErr = "source_object_locked"; return;
            }
            wcall();
            tp.ownerCountBefore = reinterpret_cast<OwnerCntFn>(callAddress(state.base + kPinPartOwnerCount.rva))(
                reinterpret_cast<void*>(tp.oldData), -1, false);
            if (tp.ownerCountBefore <= 1 && tp.beforeCohort.size() > 1) {
                execErr = "shared_owner_count_mismatch"; return;
            }
            if (tp.ownerCountBefore > 1) ++sharedFound;
        }
        if (!sharedFound) return; // All requested parts are already independent -> clean no_change!

        agg = acquireAggregate();
        if (!agg) { execErr = "edit_aggregate_unavailable"; return; }
        const uintptr_t tMode = wtarget(agg, "w.agg.setMode");
        const uintptr_t tSubmit = wtarget(agg, "w.agg.submit");
        if (!tMode || !tSubmit) { execErr = "edit_aggregate_call_gate_refused"; return; }
        wcall();
        if (reinterpret_cast<ModeFn>(callAddress(tMode))(reinterpret_cast<void*>(agg), 0) != 0 || !modeIsZero(agg)) {
            execErr = "supported_mode_zero_edit_aggregate_required"; return;
        }

        const uintptr_t pAlloc = state.base + kPinOpNew.rva;
        const uintptr_t pCtor  = state.base + kPinSetNodeCmdCtor.rva;
        const uintptr_t pApp   = state.base + kPinAggAppend.rva;
        const uintptr_t pRel   = state.base + kPinObjReleaseBody.rva;

        for (auto& tp : targets) {
            if (tp.ownerCountBefore <= 1) continue;
            const uintptr_t cloneRva = (tp.cls->family == Family::MidiPart) ? kPinMidiPartClone0.rva : kPinAudioPartClone0.rva;
            const uintptr_t expectVt = state.base + (tp.cls->family == Family::MidiPart ? kMidiPartDataVtRva : kAudioPartDataVtRva);
            wcall();
            const uintptr_t cloned = reinterpret_cast<CloneDataFn>(callAddress(state.base + cloneRva))(reinterpret_cast<void*>(tp.oldData));
            uintptr_t cvt = 0; uint32_t crefs = 0;
            if (!cloned || cloned == tp.oldData || !rdv(cloned, cvt) || cvt != expectVt ||
                !rdv(cloned + wf::kRefCountInPrimary, crefs) || crefs != 1) {
                if (cloned && cloned != tp.oldData && rdv(cloned, cvt) && cvt == expectVt) {
                    wcall(); reinterpret_cast<RelFn>(callAddress(pRel))(reinterpret_cast<void*>(cloned));
                }
                execErr = "cloned_part_data_identity_unverified"; return;
            }
            wcall();
            void* mem = reinterpret_cast<AllocFn>(callAddress(pAlloc))(0x40);
            if (!mem) {
                wcall(); reinterpret_cast<RelFn>(callAddress(pRel))(reinterpret_cast<void*>(cloned));
                execErr = "host_allocation_failed"; return;
            }
            memset(mem, 0, 0x40);
            wcall();
            void* made = reinterpret_cast<SetNodeCtorFn>(callAddress(pCtor))(
                mem, reinterpret_cast<void*>(tp.obj), reinterpret_cast<void*>(tp.container), reinterpret_cast<void*>(cloned));
            const uintptr_t cmd = reinterpret_cast<uintptr_t>(made);
            uintptr_t vt0 = 0, vt16 = 0, fEv = 0, fCont = 0, fData = 0;
            uint32_t cmdRefs = 0;
            if (made != mem || !rdv(cmd, vt0) || vt0 != state.base + kSetNodeCmdVt0Rva ||
                !rdv(cmd + 0x10, vt16) || vt16 != state.base + kSetNodeCmdVt16Rva ||
                !rdv(cmd + wf::kRefCountInPrimary, cmdRefs) || cmdRefs != 1 ||
                !rdv(cmd + 0x28, fEv) || fEv != tp.obj ||
                !rdv(cmd + 0x30, fCont) || fCont != tp.container ||
                !rdv(cmd + 0x38, fData) || fData != cloned) {
                wcall(); reinterpret_cast<RelFn>(callAddress(pRel))(reinterpret_cast<void*>(cloned));
                execErr = "set_node_command_identity_unverified"; return;
            }
            if (!modeIsZero(agg)) {
                wcall(); reinterpret_cast<RelFn>(callAddress(pRel))(reinterpret_cast<void*>(cmd));
                wcall(); reinterpret_cast<RelFn>(callAddress(pRel))(reinterpret_cast<void*>(cloned));
                execErr = "aggregate_mode_changed_during_staging"; return;
            }
            wcall();
            reinterpret_cast<AppendFn>(callAddress(pApp))(
                reinterpret_cast<void*>(agg - wf::kAggPrimaryInIface), reinterpret_cast<void*>(cmd));
            // Drop our extra ref to cloned (MSetNodeCommand::ctor addRef'd it, matching 0x27378b7)
            wcall();
            reinterpret_cast<RelFn>(callAddress(pRel))(reinterpret_cast<void*>(cloned));
            uintptr_t macro = 0;
            if (!rdv(agg + wf::kAggMacro, macro) || !macro) {
                execErr = "set_node_command_not_enqueued"; return;
            }
            tp.newData = cloned;
            tp.converted = true;
        }

        static History hp;
        rc::resetInPlace(hp);
        if (!granted(11) || !freshProject(root, epoch) || !projectIsActiveRoot(root) ||
            !guardedHistory(hp, root) || hp.busy || hp.top.entry != h0.top.entry || hp.top.node != h0.top.node ||
            !modeIsZero(agg)) {
            execErr = "project_or_history_changed_before_submit"; return;
        }

        submitted = true;
        ++ws.editsSubmitted;
        wcall();
        reinterpret_cast<SubmitFn>(callAddress(tSubmit))(
            reinterpret_cast<void*>(agg), reinterpret_cast<void*>(root), undoLabel);
    };

    if (!H16_GUARD(runDetach, "host16_copy453_to_real_copy")) {
        faulted = true;
        state.hostFault = true;
        latch("w11_to_real_copy453", "read_chain_guarded_fault_during_host_call");
        wdrop("host_fault");
        execErr = "to_real_copy_guarded_fault";
    }
    auto cleanup = [&]() { if (agg) { const uintptr_t a = agg; agg = 0; releaseAgg(a); } };
    if (!H16_GUARD(cleanup, "host16_copy453_to_real_copy_cleanup")) {
        faulted = true; state.hostFault = true;
    }

    wuse();

    if (!submitted && !sharedFound && !execErr && !faulted) {
        // Already independent -> clean no_change!
        fputs("\"ok\":true,\"operation\":\"native_to_real_copy\",\"native_project_internal\":true,"
              "\"submitted\":false,\"submit_count\":0,\"executed\":false,\"effect_verified\":true,\"outcome\":\"no_change\",", f);
        fprintf(f, "\"expected_pid\":%u,\"active_root\":\"%llx\",\"one_host_undo_step\":false,\"history_ownership\":false,"
                   "\"result_unknown\":false,\"automatic_retry_allowed\":false,\"parts\":[",
                pid, static_cast<unsigned long long>(root));
        for (size_t i = 0; i < targets.size(); ++i) {
            const auto& tp = targets[i];
            fprintf(f, "%s{\"part_ref\":\"%llx\",\"kind\":", i ? "," : "", static_cast<unsigned long long>(tp.ref));
            js(f, tp.cls->kind);
            fprintf(f, ",\"converted\":false,\"owner_count_before\":%u,\"part_data_ref\":\"%llx\",\"before_cohort_refs\":[",
                    tp.ownerCountBefore, static_cast<unsigned long long>(tp.oldData));
            for (size_t k = 0; k < tp.beforeCohort.size(); ++k)
                fprintf(f, "%s\"%llx\"", k ? "," : "", static_cast<unsigned long long>(tp.beforeCohort[k]));
            fputs("],\"after_cohort_refs\":[", f);
            for (size_t k = 0; k < tp.beforeCohort.size(); ++k)
                fprintf(f, "%s\"%llx\"", k ? "," : "", static_cast<unsigned long long>(tp.beforeCohort[k]));
            fputs("]}", f);
        }
        fprintf(f, "],\"error\":null,\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore);
        emitLevelMembers(f);
        fputs(",\"project_touched\":false}", f);
        return;
    }

    if (!submitted) {
        if (faulted) {
            return emitFaultUnknown(f, kOp, execErr ? execErr : "to_real_copy_guarded_fault", callsBefore);
        }
        return emitRefusal(f, kOp, execErr ? execErr : "to_real_copy_not_submitted", callsBefore);
    }

    // Independent post-readback
    bool verifiedAll = !faulted && freshProject(root, epoch) && readTree(trAfter, root);
    static ProjectIndex* idxAfter = nullptr;
    if (!idxAfter) idxAfter = new ProjectIndex();
    if (verifiedAll) verifiedAll = buildProjectIndex(root, trAfter, *idxAfter);
    if (verifiedAll) {
        for (auto& tp : targets) {
            const auto* loc = idxAfter->findNodeByRef(tp.ref);
            if (!loc || !loc->partData) { verifiedAll = false; continue; }
            auto cit = idxAfter->partCohort.find(loc->partData);
            if (cit != idxAfter->partCohort.end()) tp.afterCohort = cit->second;
            if (tp.converted) {
                if (loc->partData != tp.newData || loc->partData == tp.oldData ||
                    tp.afterCohort.size() != 1 || tp.afterCohort[0] != tp.ref)
                    verifiedAll = false;
            } else {
                if (loc->partData != tp.oldData || tp.afterCohort.size() != 1)
                    verifiedAll = false;
            }
        }
    }

    const bool hOk = !faulted && freshProject(root, epoch) && guardedHistory(h1, root) && !h1.busy;
    const bool oneStep = hOk && oneNewStep(h0, h1);
    const bool owned = oneStep && fullLabel(h1.top) && sameLabel(h1.top, undoLabel);
    if (owned) noteOwned(h1);
    const bool ok = verifiedAll && !faulted;
    fold16::confirmSubmit222(h0, h1, undoLabel, ok && owned);

    fprintf(f, "\"ok\":%s,\"operation\":\"native_to_real_copy\",\"native_project_internal\":true,"
               "\"submitted\":true,\"submit_count\":1,\"executed\":true,\"effect_verified\":%s,\"outcome\":",
            jb(ok), jb(verifiedAll));
    js(f, ok ? "applied" : (faulted ? "unknown" : "unverified"));
    fprintf(f, ",\"expected_pid\":%u,\"active_root\":\"%llx\",\"one_host_undo_step\":%s,\"history_ownership\":%s,"
               "\"result_unknown\":%s,\"automatic_retry_allowed\":false,\"parts\":[",
            pid, static_cast<unsigned long long>(root), jb(oneStep), jb(owned), jb(faulted));
    for (size_t i = 0; i < targets.size(); ++i) {
        const auto& tp = targets[i];
        fprintf(f, "%s{\"part_ref\":\"%llx\",\"kind\":", i ? "," : "", static_cast<unsigned long long>(tp.ref));
        js(f, tp.cls->kind);
        fprintf(f, ",\"converted\":%s,\"owner_count_before\":%u,\"old_part_data_ref\":\"%llx\",\"part_data_ref\":\"%llx\",\"before_cohort_refs\":[",
                jb(tp.converted), tp.ownerCountBefore,
                static_cast<unsigned long long>(tp.oldData),
                static_cast<unsigned long long>(tp.converted ? tp.newData : tp.oldData));
        for (size_t k = 0; k < tp.beforeCohort.size(); ++k)
            fprintf(f, "%s\"%llx\"", k ? "," : "", static_cast<unsigned long long>(tp.beforeCohort[k]));
        fputs("],\"after_cohort_refs\":[", f);
        for (size_t k = 0; k < tp.afterCohort.size(); ++k)
            fprintf(f, "%s\"%llx\"", k ? "," : "", static_cast<unsigned long long>(tp.afterCohort[k]));
        fputs("]}", f);
    }
    fputs("],\"error\":", f);
    js(f, ok ? nullptr : (faulted ? "to_real_copy_guarded_fault" : "to_real_copy_post_readback_unverified"));
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore);
    emitLevelMembers(f);
    fputs(",\"project_touched\":true}", f);
}

// ── Operation 3: Project-scoped Native Clipboard (copy / inspect / clear / paste) ──
static void emitClipboardJson(FILE* f, const ClipboardState& cb, bool validNow) {
    fprintf(f, "\"has_items\":%s,\"item_count\":%zu,\"anchor_seconds\":%.17g,\"project_root\":\"%llx\",\"items\":[",
            jb(validNow), validNow ? cb.items.size() : 0u, validNow ? cb.anchorSeconds : 0.0,
            static_cast<unsigned long long>(validNow ? cb.root : 0));
    if (validNow) {
        for (size_t i = 0; i < cb.items.size(); ++i) {
            const auto& it = cb.items[i];
            fprintf(f, "%s{\"ref\":\"%llx\",\"parent_ref\":\"%llx\",\"part_ref\":\"%llx\",\"kind\":",
                    i ? "," : "",
                    static_cast<unsigned long long>(it.srcRef),
                    static_cast<unsigned long long>(it.parentRef),
                    static_cast<unsigned long long>(it.partRef));
            js(f, it.kind ? it.kind : "unknown");
            fprintf(f, ",\"is_track\":%s,\"start_seconds\":%.17g,\"end_seconds\":%.17g,\"offset_seconds\":%.17g}",
                    jb(it.isTrack), it.startSeconds, it.endSeconds, it.offsetSeconds);
        }
    }
    fputc(']', f);
}

static void opNativeClipboardCopy(FILE* f, const char* op) {
    static constexpr const char* kOp = "native_clipboard_copy";
    const unsigned long long callsBefore = state.hostCalls;
    // Read-only capture into bridge clipboard: needs W11 only because g32.getStart/getLength calls host getters
    if (!needLevel(f, 11)) return;
    if (const char* gate = editGateRefusal()) return emitRefusal(f, kOp, gate, callsBefore);

    CopyRequest req;
    if (!parseCopyPasteWire(op, req))
        return emitRefusal(f, kOp, "invalid_clipboard_copy_wire", callsBefore);

    static Registry reg;
    if (!partScope(f, req.pid, req.root, reg, "expected_active_root_mismatch", "pending_arrangement_receipt")) return;
    const uintptr_t root = reg.activeRoot;

    const char* pinWhy = nullptr;
    if (!pinOk(kPinGenGetStart, pinWhy) || !pinOk(kPinGenGetLength, pinWhy))
        return emitRefusal(f, kOp, "clipboard_copy_gate_refused", callsBefore, pinWhy);

    static Proj sNow;
    if (!readTree(sNow, root))
        return emitRefusal(f, kOp, "project_tree_unreadable", callsBefore, sNow.error);
    static ProjectIndex* idx = nullptr;
    if (!idx) idx = new ProjectIndex();
    if (!buildProjectIndex(root, sNow, *idx))
        return emitRefusal(f, kOp, "project_index_unavailable", callsBefore);

    std::vector<ClipboardItem> captured;
    captured.reserve(req.items.size());
    std::vector<std::pair<uintptr_t, uintptr_t>> ctxCache;
    auto getCtx = [&](uintptr_t parentObj) -> uintptr_t {
        return acquireChildContext(root, parentObj, ctxCache);
    };

    const char* err = nullptr;
    using GetDoubleFn = double (*)(void*, void*);
    auto captureFn = [&]() {
        NativeRegionCacheScope regions;
        const uintptr_t pGS = state.base + kPinGenGetStart.rva;
        const uintptr_t pGL = state.base + kPinGenGetLength.rva;
        for (const auto& it : req.items) {
            ClipboardItem ci;
            ci.srcRef = it.srcRef;
            ci.partRef = it.partRef;
            uintptr_t obj = 0, parentObj = 0;
            if (it.partRef) {
                const auto* pl = idx->findNodeByRef(it.partRef);
                ProjectIndex::NodeLoc cl;
                if (!pl || !resolveChildInPart(pl->obj, it.srcRef, cl)) { err = "source_child_event_not_found"; return; }
                obj = cl.obj; parentObj = pl->obj;
                ci.parentRef = it.partRef;
            } else if (const auto* te = idx->findTrackByRef(it.srcRef)) {
                obj = te->obj; parentObj = te->parentObj;
                ci.parentRef = (te->parentObj == idx->rootObj) ? 0 : (te->parentObj + ttp::kGeneric);
            } else if (const auto* loc = idx->findNodeByRef(it.srcRef)) {
                obj = loc->obj; parentObj = loc->parentObj;
                ci.parentRef = loc->parentObj + ttp::kGeneric;
            } else {
                err = "source_object_not_found_in_active_project"; return;
            }
            const ClassSpec* cs = classifyObject(obj);
            if (!cs) { err = "source_object_class_unsupported"; return; }
            ci.kind = cs->kind;
            ci.isTrack = cs->isTrack;
            if (!cs->isTrack) {
                const uintptr_t c = getCtx(parentObj);
                if (!c) { err = "source_edit_context_unavailable"; return; }
                wcall();
                const double s0 = reinterpret_cast<GetDoubleFn>(callAddress(pGS))(reinterpret_cast<void*>(obj + ttp::kGeneric), reinterpret_cast<void*>(c));
                double ln = 0.0;
                if (!copyPointEvent(*cs)) {
                    wcall();
                    ln = reinterpret_cast<GetDoubleFn>(callAddress(pGL))(reinterpret_cast<void*>(obj + ttp::kGeneric), reinterpret_cast<void*>(c));
                }
                if (!std::isfinite(s0)) { err = "source_event_start_unreadable"; return; }
                ci.startSeconds = s0;
                ci.endSeconds = s0 + ((std::isfinite(ln) && ln > 0.0) ? ln : 0.0);
            }
            captured.push_back(ci);
        }
    };
    bool faulted = false;
    if (!H16_GUARD(captureFn, "host16_copy453_clipboard_copy")) {
        faulted = true; state.hostFault = true;
        latch("w11_clipboard_copy", "read_chain_guarded_fault_during_host_call");
        wdrop("host_fault");
        err = "clipboard_copy_guarded_fault";
    }
    auto relAll = [&]() {
        for (size_t idx = ctxCache.size(); idx-- > 0; ) {
            if (ctxCache[idx].second) { const uintptr_t c = ctxCache[idx].second; ctxCache[idx].second = 0; releaseCtx(c); }
        }
        ctxCache.clear();
    };
    if (!H16_GUARD(relAll, "host16_copy453_clipboard_rel")) { faulted = true; state.hostFault = true; }

    if (faulted) return emitFaultUnknown(f, kOp, err ? err : "clipboard_copy_guarded_fault", callsBefore);
    if (err) return emitRefusal(f, kOp, err, callsBefore);

    // Compute anchor (min start_seconds across non-track items) and per-item relative offsets
    double anchor = 0.0;
    bool haveAnchor = false;
    for (const auto& ci : captured) {
        if (!ci.isTrack && (!haveAnchor || ci.startSeconds < anchor)) {
            anchor = ci.startSeconds; haveAnchor = true;
        }
    }
    for (auto& ci : captured) ci.offsetSeconds = ci.isTrack ? 0.0 : (ci.startSeconds - anchor);

    if (req.peek) {
        ClipboardState tmp;
        tmp.valid = true;
        tmp.pid = GetCurrentProcessId();
        tmp.root = root;
        tmp.scopeEpoch = ws.scopeEpoch;
        tmp.anchorSeconds = anchor;
        tmp.items = std::move(captured);
        fputs("\"ok\":true,\"operation\":\"native_clipboard_copy\",\"native_project_internal\":true,\"read_only\":true,"
              "\"clipboard_modified\":false,\"submitted\":false,\"submit_count\":0,\"executed\":true,\"effect_verified\":true,\"outcome\":\"measured\",", f);
        fprintf(f, "\"expected_pid\":%u,\"active_root\":\"%llx\",", req.pid, static_cast<unsigned long long>(root));
        emitClipboardJson(f, tmp, true);
        fprintf(f, ",\"error\":null,\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore);
        emitLevelMembers(f);
        fputs(",\"project_touched\":false}", f);
        return;
    }

    auto& cb = clipboard();
    cb.valid = true;
    cb.pid = GetCurrentProcessId();
    cb.root = root;
    cb.scopeEpoch = ws.scopeEpoch;
    cb.anchorSeconds = anchor;
    cb.items = std::move(captured);

    fputs("\"ok\":true,\"operation\":\"native_clipboard_copy\",\"native_project_internal\":true,\"read_only\":true,"
          "\"clipboard_modified\":true,\"submitted\":false,\"submit_count\":0,\"executed\":true,\"effect_verified\":true,\"outcome\":\"copied\",", f);
    fprintf(f, "\"expected_pid\":%u,\"active_root\":\"%llx\",", req.pid, static_cast<unsigned long long>(root));
    emitClipboardJson(f, cb, true);
    fprintf(f, ",\"error\":null,\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore);
    emitLevelMembers(f);
    fputs(",\"project_touched\":false}", f);
}

static void opNativeClipboardInspect(FILE* f, const char* op) {
    const unsigned long long callsBefore = state.hostCalls;
    uint32_t pid = 0; uint64_t reqRoot = 0;
    bool hasPid = false, hasRoot = false;
    const char* p = strchr(op, ':');
    if (p) {
        ++p;
        while (*p) {
            const char* next = strchr(p, ':');
            const size_t n = next ? static_cast<size_t>(next - p) : strlen(p);
            std::string k, v;
            if (splitKV(p, n, k, v)) {
                uint64_t u = 0;
                if (k == "expected_pid" && neon450::parseU64(v.data(), v.size(), 10, u)) { pid = static_cast<uint32_t>(u); hasPid = true; }
                else if (k == "expected_root" && neon450::parseU64(v.data(), v.size(), 16, u)) { reqRoot = u; hasRoot = true; }
            }
            if (!next) break;
            p = next + 1;
        }
    }
    uintptr_t root = 0;
    if (hasPid && hasRoot) {
        static Registry reg;
        if (!partScope(f, pid, reqRoot, reg, "expected_active_root_mismatch", "pending_arrangement_receipt")) return;
        root = reg.activeRoot;
    } else {
        root = clipboard().root;
    }
    const bool validNow = root && clipboardValidFor(root);
    fputs("\"ok\":true,\"operation\":\"native_clipboard_inspect\",\"native_project_internal\":true,\"read_only\":true,", f);
    emitClipboardJson(f, clipboard(), validNow);
    fprintf(f, ",\"error\":null,\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore);
    emitLevelMembers(f);
    fputs(",\"project_touched\":false}", f);
}

static void opNativeClipboardClear(FILE* f, const char* op) {
    (void)op;
    auto& cb = clipboard();
    cb.valid = false; cb.pid = 0; cb.root = 0; cb.scopeEpoch = 0; cb.anchorSeconds = 0.0; cb.items.clear();
    fputs("\"ok\":true,\"operation\":\"native_clipboard_clear\",\"native_project_internal\":true,\"cleared\":true,"
          "\"has_items\":false,\"item_count\":0,\"error\":null,\"host_calls_this_request\":0,", f);
    emitLevelMembers(f);
    fputs(",\"project_touched\":false}", f);
}

static void opNativeClipboardPaste(FILE* f, const char* op) {
    static constexpr const char* kOp = "native_clipboard_paste";
    const unsigned long long callsBefore = state.hostCalls;
    if (!needLevel(f, 11)) return;
    // Wire: native_clipboard_paste:expected_pid=<dec>:expected_root=<hex>:mode=<0|2>:sec=<double|keep|after>:dst=<hex|0>:count=<1..64>
    uint32_t pid = 0; uint64_t reqRoot = 0;
    int mode = 0;
    uintptr_t dstOverride = 0;
    SecMode secMode = SecMode::Keep;
    double baseSec = 0.0;
    uint32_t count = 1;
    bool hasPid = false, hasRoot = false;
    const char* p = strchr(op, ':');
    if (!p) return emitRefusal(f, kOp, "invalid_clipboard_paste_wire", callsBefore);
    ++p;
    while (*p) {
        const char* next = strchr(p, ':');
        const size_t n = next ? static_cast<size_t>(next - p) : strlen(p);
        std::string k, v;
        if (!splitKV(p, n, k, v)) return emitRefusal(f, kOp, "invalid_clipboard_paste_wire", callsBefore);
        if (k == "expected_pid") {
            uint64_t u = 0;
            if (!neon450::parseU64(v.data(), v.size(), 10, u) || !u || u > UINT32_MAX) return emitRefusal(f, kOp, "invalid_pid", callsBefore);
            pid = static_cast<uint32_t>(u); hasPid = true;
        } else if (k == "expected_root") {
            uint64_t u = 0;
            if (!neon450::parseU64(v.data(), v.size(), 16, u) || !u) return emitRefusal(f, kOp, "invalid_root", callsBefore);
            reqRoot = u; hasRoot = true;
        } else if (k == "mode") {
            uint64_t u = 0;
            if (!neon450::parseU64(v.data(), v.size(), 10, u) || (u != 0 && u != 2)) return emitRefusal(f, kOp, "invalid_mode", callsBefore);
            mode = static_cast<int>(u);
        } else if (k == "dst") {
            uint64_t u = 0;
            if (!neon450::parseU64(v.data(), v.size(), 16, u)) return emitRefusal(f, kOp, "invalid_dst", callsBefore);
            dstOverride = static_cast<uintptr_t>(u);
        } else if (k == "sec") {
            if (v == "keep") secMode = SecMode::Keep;
            else if (v == "after") secMode = SecMode::After;
            else {
                if (!parseDoubleStrict(v.data(), v.size(), baseSec) || baseSec < 0.0 || baseSec > kMaxSeconds)
                    return emitRefusal(f, kOp, "invalid_paste_seconds", callsBefore);
                secMode = SecMode::Explicit;
            }
        } else if (k == "count") {
            uint64_t u = 0;
            if (!neon450::parseU64(v.data(), v.size(), 10, u) || u < 1 || u > 64) return emitRefusal(f, kOp, "invalid_paste_count", callsBefore);
            count = static_cast<uint32_t>(u);
        } else {
            return emitRefusal(f, kOp, "unknown_clipboard_paste_arg", callsBefore);
        }
        if (!next) break;
        p = next + 1;
    }
    if (!hasPid || !hasRoot) return emitRefusal(f, kOp, "invalid_clipboard_paste_wire", callsBefore);

    static Registry reg;
    if (!partScope(f, pid, reqRoot, reg, "expected_active_root_mismatch", "pending_arrangement_receipt")) return;
    if (!clipboardValidFor(reg.activeRoot))
        return emitRefusal(f, kOp, "project_clipboard_empty_or_stale", callsBefore);

    const auto& cb = clipboard();
    if (cb.items.size() * count > kMaxItems)
        return emitRefusal(f, kOp, "paste_batch_exceeds_limit", callsBefore);

    if (secMode == SecMode::Keep && count > 1 && dstOverride != 0) {
        for (const auto& ci : cb.items) {
            if (ci.partRef != 0 && dstOverride != ci.partRef)
                return emitRefusal(f, kOp, "cross_part_keep_paste_with_count_requires_explicit_position", callsBefore);
        }
    }

    // Compute group span for multi-count pasting (e.g. count=3 pastes back-to-back preserving relative offsets!)
    double span = 0.0;
    for (const auto& ci : cb.items) {
        if (!ci.isTrack) {
            const double relEnd = ci.endSeconds - cb.anchorSeconds;
            if (relEnd > span) span = relEnd;
        }
    }

    CopyRequest req;
    req.pid = pid;
    req.root = reqRoot;
    req.mode = mode;
    req.items.reserve(cb.items.size() * count);
    for (uint32_t rep = 0; rep < count; ++rep) {
        for (const auto& ci : cb.items) {
            CopyItemReq it;
            it.srcRef = ci.srcRef;
            it.partRef = ci.partRef;
            it.dstRef = dstOverride ? dstOverride : 0;
            if (ci.isTrack) {
                it.secMode = SecMode::Keep;
            } else if (secMode == SecMode::Explicit) {
                it.secMode = SecMode::Explicit;
                it.seconds = baseSec + ci.offsetSeconds + static_cast<double>(rep) * span;
            } else if (secMode == SecMode::After) {
                it.secMode = SecMode::Explicit;
                it.seconds = cb.anchorSeconds + span + ci.offsetSeconds + static_cast<double>(rep) * span;
            } else {
                it.secMode = (rep == 0) ? SecMode::Keep : SecMode::Explicit;
                it.seconds = cb.anchorSeconds + ci.offsetSeconds + static_cast<double>(rep) * span;
            }
            req.items.push_back(std::move(it));
        }
    }
    executeCopyPasteCore(f, kOp, req);
}

}  // namespace copy453
