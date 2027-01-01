#pragma once
// R14-B (2026-12-21): tracks and arrangement READS of the 16 path, level 0, memory only. Built and offline-tested; NOT
// host-verified. Included by host16_read_chain.inc inside namespace host16_read_chain, after host16_midi_read.inc (it
// uses the chain's guarded reads, address classes, RTTI reader, registry, gates and the MIDI read's timing / pin
// helpers). Replaces the R9-N10 root-only inspect_project_track_tree.
//
// Operations (the SAME ids, grammar and reply shapes as the Cubase 15 bridge; 15 code: project-track-tree.inc emit,
// project-track-row-selection.inc, p0_audio_event_fades_operations.inc inspectAll, p0_marker_inspect_operation.inc):
//   inspect_project_track_tree:expected_pid=<pid>:expected_root=<hex>
//   inspect_project_track_row_selection:expected_pid=<pid>:expected_root=<hex>[:view=tracks]
//   inspect_audio_events_all:expected_pid=<pid>:expected_root=<hex>[:offset=K][:limit=L][:track=<hex>][:fields=both|geometry|fades][:expected_capture=<hex>]
//   inspect_marker_tracks:expected_pid=<pid>:expected_root=<hex>
// Identities are the 15 ones: a node's event_ref is its object + 0x20 (generic interface), the root's is the root
// primary + 0x20 (= expected_root - 0x78, as on 15); event_path = index path from the root ([] for the root).
//
// The walk (one per snapshot, two snapshots per request, compared):
//   root primary (MRoot, exact vtable + RTTI, the anchors' gate) -> [+0x58] MTrackList -> tracks; a folder's [+0x58]
//   MTrackList -> its tracks (any depth); a MIDI / Instrument / Audio / Marker track's [+0x58] MListNode -> its direct
//   elements (MIDI parts, audio events, audio parts, markers). Pre-order, explicit stack (no recursion).
//   Every list: exact vtable + RTTI, first [+0xb0] / last [+0xb8] both set or both null. Every element: 8-aligned
//   committed private RW memory outside the image, [+0x18] previous == the element before (0 for the first),
//   [+0x38] owner == this list (a link into another folder's list is refused), [+0x10] next, last's next == 0, never
//   seen before in this walk (cycle). A known class needs ALL its vtables exact + RTTI; an unknown class (vtable in
//   the image's read-only data with a readable class name) is an OPAQUE node with its class name, never descended,
//   nothing but its vtable and the shared link words read; a vtable outside read-only data stops the walk (named).
//   Bounds: kMaxNodes nodes, kMaxDepth (= the 15 nesting ceiling, 64) levels, kMaxPerList elements per list. No time
//   limit, as 15 (LIVE-FINDINGS F14). Any structural failure: ok false, NO nodes (no inferred tree), the failure named, nothing latched.
//   An exact vtable whose RTTI differs from the file, or a pinned accessor that differs: identity mismatch (latched).
//   Torn reads: every value block is read twice (a difference refuses the snapshot), every name string's header is
//   read again after its text, and the two snapshots must be equal (nodes, links, classes, names, values); the
//   project-list signature is compared before / after (a change: host_busy).
// Code pins (host16/host16_tracks_profile.hpp, generated + verified against the 16 exe file by
// results/r14-tracks/tools/make_tracks_profile_r14.py): every accessor whose memory field is read is checked in the
// LIVE image (slot target + bytes) before any walk, so every value is exactly what that getter returns.
// Not read (named in `unavailable_on_build`): audio event names, clips and fades, the project name, automation
// track names, tempo / signature default names, the undo history.
// R16-N12: marker / audio seconds are served per column only when host16/host16_seconds_domain.hpp confirms the stored
// value's domain AND the tempo map replica's seconds are confirmed (else null + named, `seconds_columns`); the element
// reads say `complete` / `incomplete_reasons` (census gaps: opaque track positions, unwalked track children).
// R19-N2 (2026-12-22): Instrument Stacks (new in 16), memory only, in the SAME tree walk. For every MFolderTrack the
// walk also reads its IFolderTrack interface (+0x1d8, exact vtable + RTTI MFolderTrack@472) and, twice, primary+0x1e0
// (folder-group track) and primary+0x1e8 (stack MIDI track; non-null = the folder IS an Instrument Stack). The three
// accessors that return them (IFolderTrack slots 8 / 9 / 10, host16/host16_stack_profile.hpp) are pinned in the LIVE
// image per request; a pin difference makes the stack facts unavailable (named), never the tree (not latched: the
// tree's own pins are unchanged). Both members are children of the folder's MTrackList, so they are ordinary nodes of
// the tree; the trailing member `instrument_stacks` maps them (stack MIDI track, group track, layers = the instrument /
// sampler / drum children) by event_path. It is served only when host16_stack_confirm::kMembersConfirmed (false in this
// build): until then `instrument_stacks` is null + named and the raw facts are an AUDIT on request
// (inspect_project_track_tree:...:instrument_stacks=audit). Per-layer key / velocity ranges, transpose, mute / solo are
// host parameters behind a virtual lookup: unavailable, named.
namespace tr {
namespace tp = host16_tracks;
namespace sk = host16_stack;
static bool stackMembersConfirmed() {
#ifdef HOST16_STACK_TEST_CONFIRM_MEMBERS
    return HOST16_STACK_TEST_CONFIRM_MEMBERS();
#else
    return host16_stack_confirm::kMembersConfirmed;
#endif
}
enum FolderExt : uint8_t { FxNone = 0, FxOk = 1, FxVtable = 2, FxTorn = 3, FxPins = 4 };
static const char* folderExtName(uint8_t x) {
    return x == FxOk ? "ok" : x == FxVtable ? "folder_interface_vtable_differs" : x == FxTorn ? "folder_stack_members_changed_while_read" :
           x == FxPins ? "instrument_stack_accessor_pins_differ_in_live_image" : "not_read";
}
constexpr unsigned kMaxNodes = 16384;                       // nodes per snapshot (tracks + elements + root)
constexpr unsigned kMaxDepth = 64;                          // = bridge_ceiling::kNestingDepth (15): track nesting levels
constexpr unsigned kMaxPerList = 8192;                      // elements in ONE list (tracks of a folder, elements of a track)
constexpr unsigned kNamePool = 1u << 19;                    // UTF-16 code units of names per snapshot
constexpr unsigned kMaxOpaqueClasses = 64;
constexpr unsigned kVisitedSlots = 1u << 16;                // open-addressing set (>= 2 * (nodes + lists))
static_assert(kVisitedSlots >= 2 * (2 * kMaxNodes), "the visited set holds every node and every list of a snapshot");
static_assert(tp::kOwner + 8 <= 0x40 && tp::kNext + 8 <= 0x40 && tp::kPrev + 8 <= 0x40, "link words inside the shared 0x40-byte link head");
static_assert(tp::kAudioOffset + 8 <= 320 && tp::kPartData + 8 <= 120 && tp::kRangeLength + 8 <= 136 && tp::kMarkerId + 4 <= 128,
              "element reads stay inside the smallest object of their class (sized delete)");
static_assert(tp::kListLast + 8 <= tp::kListSize, "list reads stay inside MTrackList / MListNode");

enum class Kind : uint8_t { Root, Track, Element, Opaque };
// TNode / Snapshot have NO default member initializers: the static snapshots are zero-initialized at load (no dynamic
// initializer on the DLL's inert path); every node is set up by fresh() before use.
struct TNode {
    uintptr_t obj, gvt;                                     // object (primary) and its generic vtable (+0x20); gvt 0 for opaque
    int parent; uint32_t index; uint16_t depth;
    Kind kind; int8_t cls;                                  // index into kTrackClasses / kElementClasses
    bool iterator, nameOk, nameTruncated, selected, muted, geometry;
    bool arrangerSection437;
    bool trackSlot;                                         // R16-N12: listed in an MTrackList (a track position), known class or opaque
    uint16_t opaque;                                       // opaque class (index into Snapshot::opaqueNames)
    uint16_t childrenClass;                                 // children not enumerated: the container's class
    // Already read by walk. The opaque label table is local to a traversal
    // and can overflow. Keep the actual type for cross-order comparisons.
    uintptr_t opaqueVt299;    // opaque node: vt0, unwalked track container: cvt
    const char* nameWhy; const char* childrenWhy;
    uint32_t flags, nameAt, nameLen; int32_t markerId, markerDomain;
    double g[3];                                            // element values (see Elem) / marker: start, length
    uint32_t foldFlags; bool foldRead;  // P6: read separately, no effect on existing tree and stack validity
    uintptr_t stackMidi, groupTrack; uint8_t folderExt; bool midiWordKnown, groupWordKnown;     // R19-N2: MFolderTrack +0x1e8 / +0x1e0 and how they were read
};
static void fresh(TNode& n) { n = TNode{}; n.parent = -1; n.cls = -1; n.kind = Kind::Root; n.opaque = 0xffff; n.childrenClass = 0xffff; }
struct Snapshot {
    unsigned count, poolUsed, opaqueCount; const char* error; int errorNode;
    bool childrenComplete; double ms;
    unsigned arranger394;
    TNode nodes[kMaxNodes]; wchar_t pool[kNamePool]; char opaqueNames[kMaxOpaqueClasses][96];
};
static Snapshot snaps[2];                                   // static (zero-initialized): ~2 x 2.9 MB, never on the host thread's stack
static uintptr_t visited[kVisitedSlots];
struct LinkHead { uintptr_t vt, w08, next, prev, generic, w28, w30, owner; };
static_assert(offsetof(LinkHead, next) == tp::kNext && offsetof(LinkHead, prev) == tp::kPrev && offsetof(LinkHead, owner) == tp::kOwner && offsetof(LinkHead, generic) == tp::kGeneric && sizeof(LinkHead) == 0x40, "the link head layout");
struct Frame { int node; uintptr_t list, at, prev, last; uint32_t index; bool tracks; };
static Frame frames[kMaxDepth + 2];
// bounded accessors (every subscript of the snapshot arrays goes through these: an index out of range reads slot 0)
static TNode& nodeAt(Snapshot& s, unsigned i) { if (i >= kMaxNodes) i = 0; return s.nodes[i]; }
static const TNode& nodeAt(const Snapshot& s, unsigned i) { if (i >= kMaxNodes) i = 0; return s.nodes[i]; }
static unsigned parentIndex(const TNode& n) { return n.parent < 0 ? 0u : static_cast<unsigned>(n.parent); }
static wchar_t poolAt(const Snapshot& s, unsigned i) { if (i >= kNamePool) return L'?'; return s.pool[i]; }
static const char* opaqueName(const Snapshot& s, unsigned i) { if (i >= kMaxOpaqueClasses) i = 0; return s.opaqueNames[i]; }

// ── identity: exact vtables, one RTTI read per vtable per request ──
struct Verdict { uintptr_t vt = 0; bool ok = false; };
static Verdict verdicts[128]; static unsigned verdictCount = 0;
static bool identityMismatch = false; static const char* identityWhy = nullptr;
static bool vtIs(uintptr_t object, uint32_t at, uintptr_t rva, const char* cls, uint32_t off) {
    uintptr_t vt = 0;
    if (!rdv(object + at, vt) || vt != state.base + rva) return false;
    for (unsigned i = 0; i < verdictCount && i < 128; ++i) if (verdicts[i].vt == vt) return verdicts[i].ok;
    const char* why = nullptr;
    const bool ok = vtableAddressOk(vt) && rc::rttiIs(state.report.image, vt, cls, off, Reader{}, &why);
    if (!ok && !identityMismatch) { identityMismatch = true; identityWhy = "tracks_read_vtable_rtti_differs_from_file"; }
    if (verdictCount < 128) { verdicts[verdictCount].vt = vt; verdicts[verdictCount].ok = ok; ++verdictCount; }
    return ok;
}
static const char* pinFailure = nullptr;
static bool pinsOk() {
    pinFailure = nullptr;
    for (const auto& p : tp::kPins) {
        uintptr_t t = 0;
        if (!rdv(state.base + p.vt + 8ull * p.slot, t) || t != state.base + p.target) { pinFailure = "tracks_read_slot_target_differs"; return false; }
        if (p.jumpTo) {
            unsigned char j[5] = {}; int32_t rel = 0;
            if (!rd(t, j, 5) || j[0] != 0xe9) { pinFailure = "tracks_read_slot_jump_differs"; return false; }
            memcpy(&rel, j + 1, 4);
            if (p.target + 5 + static_cast<intptr_t>(rel) != p.jumpTo || !mr::bytesAt(p.jumpTo, p.hex)) { pinFailure = "tracks_read_accessor_bytes_differ"; return false; }
        } else if (!mr::bytesAt(p.target, p.hex)) { pinFailure = "tracks_read_accessor_bytes_differ"; return false; }
    }
    // R16-N12 (N8): the MIDI part geometry this walk reads (MMidiPartEvent +0x48 start / +0x50 length / +0x40 offset) is
    // what the MMidiPartEvent slots 27 / 29 / 31 return; those three pins are NOT in the generated tracks profile (its
    // generator pinned them for MAudioPartEvent only) but they are in the MIDI read's verified pin table (mr::kPins,
    // results/r9-native/tools/midi_read_pins16.json): the same rows are checked here, in the LIVE image, before any walk.
    unsigned geometryPins = 0;
    for (const auto& p : mr::kPins) {
        if (p.vt != mr::kPartEv0 || (p.slot != 27 && p.slot != 29 && p.slot != 31) || p.jumpTo) continue;
        uintptr_t t = 0;
        if (!rdv(state.base + p.vt + 8ull * p.slot, t) || t != state.base + p.target) { pinFailure = "tracks_read_slot_target_differs"; return false; }
        if (!mr::bytesAt(p.target, p.hex)) { pinFailure = "tracks_read_accessor_bytes_differ"; return false; }
        ++geometryPins;
    }
    if (geometryPins != 3) { pinFailure = "tracks_read_midi_part_geometry_pins_missing"; return false; }   // start, length, offset
    return true;
}
// R19-N2: the IFolderTrack accessors whose fields the folder read takes (slot -> target, target bytes), in the LIVE image.
// Non-fatal for the tree: a difference only makes the stack facts unavailable (FxPins), named.
static bool stackPins = false;
static bool stackPinsOk() {
    for (const auto& p : sk::kPins) {
        uintptr_t t = 0;
        if (!rdv(state.base + sk::kIFolderVtRva + 8ull * p.slot, t) || t != state.base + p.target) return false;
        if (!mr::bytesAt(p.target, p.hex)) return false;
    }
    return true;
}
// Called for a node already identified as MFolderTrack (vt0 + vt32 exact + RTTI). Reads stay inside the 0x1f0 object.
static void readFolderExt(TNode& n) {
    n.foldRead = rdv(n.obj + 0x78, n.foldFlags); // native expander flag, not effective UI visibility

    uintptr_t vt = 0;
    if (!stackPins) n.folderExt = FxPins;
    else if (!rdv(n.obj + sk::kIFolderInPrimary, vt) || vt != state.base + sk::kIFolderVtRva) n.folderExt = FxVtable;
    else if (!vtIs(n.obj, sk::kIFolderInPrimary, sk::kIFolderVtRva, sk::kFolderClass, sk::kIFolderInPrimary)) { n.folderExt = FxVtable; return; }   // RTTI differs: vtIs latched
    uintptr_t g2 = 0, m2 = 0;
    const bool g1 = rdv(n.obj + sk::kGroupTrack, n.groupTrack), m1 = rdv(n.obj + sk::kStackMidiTrack, n.stackMidi);
    n.groupWordKnown = g1 && rdv(n.obj + sk::kGroupTrack, g2) && n.groupTrack == g2;
    n.midiWordKnown = m1 && rdv(n.obj + sk::kStackMidiTrack, m2) && n.stackMidi == m2;
    if (n.folderExt == FxNone) n.folderExt = n.groupWordKnown && n.midiWordKnown ? FxOk : FxTorn;
}
// -1: not a known class; -2: an exact vtable whose other vtables / RTTI do not match (identityMismatch set by vtIs, or
// a partial match: refused as a walk error); >= 0: the class row.
static int trackClassOf(uintptr_t a, uintptr_t vt0) {
    for (unsigned i = 0; i < sizeof(tp::kTrackClasses) / sizeof(tp::kTrackClasses[0]); ++i) {
        const auto& c = tp::kTrackClasses[i];
        if (vt0 != state.base + c.vt0) continue;
        return vtIs(a, 0, c.vt0, c.rtti, 0) && vtIs(a, tp::kGeneric, c.vt32, c.rtti, 32) ? static_cast<int>(i) : -2;
    }
    return -1;
}
static int elementClassOf(uintptr_t a, uintptr_t vt0) {
    for (unsigned i = 0; i < sizeof(tp::kElementClasses) / sizeof(tp::kElementClasses[0]); ++i) {
        const auto& c = tp::kElementClasses[i];
        if (vt0 != state.base + c.vt0) continue;
        return vtIs(a, 0, c.vt0, c.rtti, 0) && vtIs(a, tp::kGeneric, c.vt32, c.rtti, 32) && vtIs(a, c.off3, c.vt3, c.rtti, c.off3) ? static_cast<int>(i) : -2;
    }
    return -1;
}
static bool visit(uintptr_t a) {   // false: already seen in this snapshot (or the set is full)
    unsigned h = static_cast<unsigned>((a >> 3) * 0x9E3779B97F4A7C15ull >> 48) & (kVisitedSlots - 1);
    for (unsigned n = 0; n < kVisitedSlots; ++n, h = (h + 1) & (kVisitedSlots - 1)) {
        if (h >= kVisitedSlots) return false;
        if (visited[h] == a) return false;
        if (!visited[h]) { visited[h] = a; return true; }
    }
    return false;
}
static uint16_t opaqueIndex(Snapshot& s, uintptr_t vt) {
    const auto v = rc::rttiOfVtable(state.report.image, vt, Reader{});
    char name[96] = {}; copyName(name, sizeof(name), v.ok ? v.name : "unreadable_class");
    for (unsigned i = 0; i < s.opaqueCount && i < kMaxOpaqueClasses; ++i) if (!strcmp(s.opaqueNames[i], name)) return static_cast<uint16_t>(i);
    if (s.opaqueCount >= kMaxOpaqueClasses) return static_cast<uint16_t>(kMaxOpaqueClasses - 1);   // the last slot then names "more classes"
    copyName(s.opaqueNames[s.opaqueCount], sizeof(s.opaqueNames[0]), s.opaqueCount + 1 == kMaxOpaqueClasses ? "more_opaque_classes_than_bound" : name);
    return static_cast<uint16_t>(s.opaqueCount++);
}

// ── names (memory only: exactly what the pinned getter chain returns) ──
static bool fstringGated = false;   // the FString class gate (vtable, slots, pins) is checked once per request
// An FString object at `string`: vtable FString, buffer +8, flags +0x10 (length | wide << 30); its text is copied
// into the snapshot's pool (<= 255 code units; longer: truncated), the header re-read afterwards (torn read).
static bool readFString(Snapshot& s, TNode& n, uintptr_t string) {
    auto fail = [&](const char* why) { n.nameWhy = why; return false; };
    namespace fx = calls::facts;
    uintptr_t svt = 0;
    if (!rdv(string, svt)) return fail("name_string_unreadable");
    if (svt != state.base + fx::kFStringVtRva) return fail("name_string_class_not_fstring");
    if (!fstringGated) {
        if (!gateOk(string, "nameString.FString.slot4(memory)", false) || !gateOk(string, "nameString.FString.text16(memory)", false)) {
            if (!identityMismatch) { identityMismatch = true; identityWhy = "name_string_gate_refused"; }
            return fail("name_string_gate_refused");
        }
        fstringGated = true;
    }
    uint32_t flags = 0, flags2 = 0; uintptr_t buffer = 0, buffer2 = 0;
    if (!rdv(string + fx::kFStringFlags, flags) || !rdv(string + fx::kFStringBuffer, buffer)) return fail("name_string_unreadable");
    const uint32_t length = flags & fx::kFStringLenMask; const bool wide = (flags >> fx::kFStringWideBit & 1u) != 0;
    wchar_t text[256] = {}; unsigned out = 0; bool truncated = false;
    if (buffer && length) {
        const unsigned take = length > 255 ? 255 : length;
        truncated = length > 255;
        if (wide) {
            if (!rd(buffer, text, sizeof(wchar_t) * take)) return fail("name_buffer_unreadable");
            wchar_t term = 1; if (!truncated && (!rdv(buffer + sizeof(wchar_t) * take, term) || term)) return fail("name_string_not_terminated");
            out = take;
        } else {   // narrow: converted as text16 would (CP_ACP, MB_ERR_INVALID_CHARS), the host string untouched
            char tmp[257] = {};
            if (take >= 257) return fail("name_length_bound");
            if (!rd(buffer, tmp, take + (truncated ? 0 : 1))) return fail("name_buffer_unreadable");
            if (!truncated && tmp[take]) return fail("name_string_not_terminated");
            const int w = MultiByteToWideChar(CP_ACP, truncated ? 0 : MB_ERR_INVALID_CHARS, tmp, static_cast<int>(take), text, 255);
            if (w <= 0) return fail("narrow_name_not_convertible");
            out = static_cast<unsigned>(w < 256 ? w : 255);
        }
    }
    if (!rdv(string + fx::kFStringFlags, flags2) || !rdv(string + fx::kFStringBuffer, buffer2) || flags2 != flags || buffer2 != buffer) return fail("name_string_changed_while_read");
    if (s.poolUsed + out > kNamePool) return fail("name_pool_bound");
    memcpy(s.pool + s.poolUsed, text, sizeof(wchar_t) * out);
    n.nameAt = s.poolUsed; n.nameLen = out; s.poolUsed += out; n.nameTruncated = truncated; n.nameOk = true; n.nameWhy = nullptr;
    return true;
}
// The generic name chain (slot 55 = 0x27401b0: slot 70 -> [holder + 0x58] = X; X slot 26 -> X + 0x18 = FString;
// FString slot 4 -> text): X must be an allowlisted name-node class (exact vtable + RTTI) whose slot 26 is pinned.
static bool readChainName(Snapshot& s, TNode& n, uintptr_t holder) {
    auto fail = [&](const char* why) { n.nameWhy = why; return false; };
    uintptr_t x = 0, vt = 0;
    if (!rdv(holder + tp::kContainer, x)) return fail("name_node_unreadable");
    if (!x) return fail("name_node_null");
    if (!mr::heapObject(x) || !rdv(x, vt)) return fail("name_node_unreadable");
    const auto* cls = cg::nameNodeClass(state.base, vt);
    if (!cls) return fail("name_node_class_not_in_allowlist");
    if (!vtIs(x, 0, vt - state.base, cls->rttiClass, 0)) return fail("name_node_class_mismatch");
    uintptr_t live26 = 0;
    if (!rdv(vt + 8ull * 26, live26) || live26 != state.base + 0x1649b80 || !mr::bytesAt(0x1649b80, "05:813b00f48d4cf0d99dea047ab4852415937c2c310855ec0ec2bda6184b705ba3")) {
        if (!identityMismatch) { identityMismatch = true; identityWhy = "name_node_slot26_differs"; }
        return fail("name_node_slot26_differs");
    }
    return readFString(s, n, x + calls::facts::kNameStringInNode);
}
// The channel of a device track (Group, FX, VCA, input, output) is [[track +0x50] +0xc8]: live W2b c-01, replies 073 (a new
// Group: VSTGroupChannel) and 080 (a new FX: VSTFxChannel). Its user name is the "name" value the mixer read serves
// (host16_mixer_values_profile.hpp). `state` = [track +0x50].
static bool readChannelName(Snapshot& s, TNode& n, uintptr_t trackState) {
    namespace hm = host16::mixer; namespace hv = host16::mixer_values;
    auto fail = [&](const char* why) { n.nameWhy = why; return false; };
    uintptr_t ch = 0, vt = 0;
    if (!rdv(trackState + hm::kAudioTrackChannel, ch) || !mr::heapObject(ch) || !rdv(ch, vt) || !vtableAddressOk(vt)) return fail("device_track_channel_unreadable");
    const auto r = rc::rttiOfVtable(state.report.image, vt, Reader{});
    if (!r.ok || r.thisOffset >= ch || !rdv(ch - r.thisOffset, vt)) return fail("device_track_channel_unreadable");
    ch -= r.thisOffset;
    bool known = false; for (const auto& c : hm::kNodeClasses) known = known || vt == state.base + c.vt0;
    if (!known) return fail("device_track_channel_class_unknown");
    if (!vtIs(ch + hv::kChannelMembers[hv::cmName].offset, 0, hv::kVtStringValue0, ".?AVStringValue@Binding@Steinberg@@", 0)) return fail("device_track_channel_name_unreadable");
    return readFString(s, n, ch + hv::off::kChannelNameFString);
}
static void readTrackName(Snapshot& s, TNode& n) {
    const auto& c = tp::kTrackClasses[n.cls];
    switch (c.name) {
        case tp::NameRule::Chain: readChainName(s, n, n.obj); return;
        case tp::NameRule::ChainOrDefault:
            if (readChainName(s, n, n.obj) && !n.nameLen) { n.nameOk = false; n.nameWhy = "empty_name_shows_a_localized_default_unavailable_on_build"; }
            return;
        case tp::NameRule::ChannelOrChain: {
            uintptr_t channel = 0;
            if (!rdv(n.obj + tp::kData, channel)) { n.nameWhy = "device_track_channel_unreadable"; return; }
            if (channel) { readChannelName(s, n, channel); return; }
            readChainName(s, n, n.obj); return;
        }
        case tp::NameRule::Unavailable: n.nameWhy = "automation_track_name_getter_not_a_memory_chain"; return;
    }
}

// ── one snapshot ──
static bool stop(Snapshot& s, const char* why, int at = -1) { if (!s.error) { s.error = why; s.errorNode = at; } return false; }
static bool doubles(uintptr_t a, double* out, size_t n) {   // read twice; equal and finite
    double b[3] = {};
    if (n > 3 || !rd(a, out, sizeof(double) * n) || !rd(a, b, sizeof(double) * n) || memcmp(out, b, sizeof(double) * n)) return false;
    for (size_t i = 0; i < n; ++i) if (!std::isfinite(out[i])) return false;
    return true;
}
static bool pushList(Snapshot& s, unsigned& sp, int node, uintptr_t list, bool tracks) {
    uintptr_t first = 0, last = 0;
    if (!rdv(list + tp::kListFirst, first) || !rdv(list + tp::kListLast, last)) return stop(s, "list_links_unreadable", node);
    if (!first != !last) return stop(s, "list_first_last_inconsistent", node);
    if (!visit(list)) return stop(s, "repeated_list_identity_no_inferred_tree", node);
    if (sp >= kMaxDepth + 2) return stop(s, "track_nesting_deeper_than_bound", node);
    frames[sp] = Frame{node, list, first, 0, last, 0, tracks}; ++sp;
    return true;
}
#include "host16/host16_audio_fields.inc"
// P180. Same read-only contents contract as 15 readPartContents, using only
// sealed 16 list links and accessors. Inside tr. No child ever becomes a
// top-level tree node, editable peer or selectable project event.
namespace part180 {
using Domain = mr::Domain16;
struct Part {
    uintptr_t list, data, first, last;
    Domain track, content;
    bool trackRead, partRead, attached;
    unsigned start, count;
    const char* issue;
};
struct Child {
    TNode node;
    audio21::Details details;
    Domain source;
    bool sourceRead;
};
// Sparse request rows, not a new DLL constructor. Same aggregate allocation
// ceiling and lifecycle as the existing 16 MIDI event tables.
static host16_rows::Table<Part> parts;
static host16_rows::Table<Child> kids;
static uintptr_t owners[kMaxNodes];                  // validated list during walk
static unsigned used, priorUsed;
static bool usesTempo;
static bool sameDomain(const Domain& a, const Domain& b) {
    return a.kind==b.kind && !memcmp(&a.period,&b.period,sizeof(a.period)) &&
           (a.periodic() || a.payload==b.payload);
}
static bool samePart(const Part& a, const Part& b) {
    return a.list==b.list && a.data==b.data && a.first==b.first && a.last==b.last &&
           a.trackRead==b.trackRead && a.partRead==b.partRead && a.attached==b.attached &&
           sameDomain(a.track,b.track) && sameDomain(a.content,b.content) &&
           a.start==b.start && a.count==b.count && a.issue==b.issue;
}
static bool sameChild(const Child& a, const Child& b) {
    const TNode& x=a.node; const TNode& y=b.node;
    // sameSnapshot also compares all actually read UTF-16 units in the pool.
    return x.obj==y.obj && x.flags==y.flags && x.gvt==y.gvt &&
           x.nameAt==y.nameAt && x.nameOk==y.nameOk && x.nameLen==y.nameLen &&
           x.nameTruncated==y.nameTruncated && x.geometry==y.geometry &&
           !memcmp(x.g,y.g,sizeof(x.g)) && a.details.same(b.details) &&
           a.sourceRead==b.sourceRead && sameDomain(a.source,b.source);
}
static bool descriptor(uintptr_t obj, Domain& d) {
    Domain seen;
    if (!mr::domainOf(obj,seen)) return false;
    d=seen;
    if (d.ticks()) usesTempo=true;
    return true;
}
static const char* contents(Snapshot& s, const TNode& outer, Part& p, bool second) {
    const TNode& track=nodeAt(s,parentIndex(outer));
    uintptr_t list=0, owner=0, vt=0;
    if (track.kind!=Kind::Track || !p.list || !rdv(track.obj+tp::kContainer,list) || list!=p.list ||
        !rdv(outer.obj+tp::kOwner,owner) || owner!=list || !vtIs(list,0,tp::kListNodeVt,tp::kListNodeClass,0)) {
        audio21::stable=false;
        return "part_track_list_changed";
    }
    if (!rdv(outer.obj+tp::kPartData,p.data) || !mr::heapObject(p.data) || !rdv(p.data,vt))
        return "part_container_unavailable";
    const auto* cls=cg::nameNodeClass(state.base,vt);
    if (!cls || strcmp(cls->rttiClass,".?AVMAudioPart@Steinberg@@") ||
        !vtIs(p.data,0,vt-state.base,cls->rttiClass,0)) return "part_container_class_unconfirmed";
    p.attached=true;
    // timedomain/map.json: MListNode and MAudioPart (not MMidiPart)
    // share slot 32, target and bytes. An unproved time unit never hides
    // otherwise readable children.
    auto getter=mr::kDescriptorSlots[0];
    p.trackRead=mr::domainPin(getter) && descriptor(list,p.track);
    getter.vt=vt-state.base;
    p.partRead=mr::domainPin(getter) && descriptor(p.data,p.content);
    if (!rdv(p.data+tp::kListFirst,p.first) || !rdv(p.data+tp::kListLast,p.last))
        return "part_list_unreadable";
    if ((!p.first)!=(!p.last)) return "part_first_last_inconsistent";
    uintptr_t prev=0;
    // Every node has just one previous link. Starting with null, a cycle
    // must fail the previous-link test. Shared Parts can have the same
    // underlying list, so identity is scoped to this outer occurrence.
    for (uintptr_t at=p.first;at;) {
        if (used>=host16_rows::kCeiling) return "part_child_limit";
        LinkHead l{};
        if (!mr::heapObject(at) || !rd(at,&l,sizeof(l))) return "part_child_unreadable";
        if (l.owner!=p.data) return "part_child_owner_mismatch";
        if (l.prev!=prev || (!l.next)!=(at==p.last)) return "part_child_link_mismatch";
        const int ci=elementClassOf(at,l.vt);
        if (ci<0 || tp::kElementClasses[ci].elem!=tp::Elem::AudioEvent)
            return "part_child_identity_or_type_unavailable";
        Child c{}; TNode& n=c.node; fresh(n);
        n.obj=at; n.gvt=l.generic; n.kind=Kind::Element; n.cls=static_cast<int8_t>(ci);
        if (!rdv(at+tp::kFlags,n.flags)) return "part_child_flags_unreadable";
        n.muted=(n.flags&tp::kMutedBit)!=0;
        n.geometry=doubles(at+tp::kAudioStart,n.g,3);
        if (!n.geometry) return "part_child_position_unavailable";
        (void)readFString(s,n,at+0xa8);
        c.details=audio21::readStored(n);
        // PAudioClip +0x38 is a stored observation, not a call to refresh,
        // the file's sample rate, nor a substitute for a context getter.
        c.sourceRead=c.details.clipKnown && descriptor(c.details.clip,c.source);
        if (!second) {
            if (!kids.room(used+1ull)) return host16_rows::kNoMemory;
            kids[used]=c;
        } else if (used>=priorUsed || !sameChild(kids[used],c)) audio21::stable=false;
        ++used; ++p.count;
        prev=at; at=l.next;
    }
    uintptr_t again=0;
    if (!rdv(track.obj+tp::kContainer,again) || again!=p.list ||
        !rdv(outer.obj+tp::kOwner,again) || again!=p.list ||
        !rdv(outer.obj+tp::kPartData,again) || again!=p.data ||
        !rdv(p.data+tp::kListFirst,again) || again!=p.first ||
        !rdv(p.data+tp::kListLast,again) || again!=p.last) {
        audio21::stable=false;
        return "part_container_changed";
    }
    return nullptr;
}
static void collect(Snapshot& s,unsigned long long filter,int pass) {
    if (!pass) { parts.restart(); kids.restart(); usesTempo=false; priorUsed=0; }
    used=0;
    for (unsigned i=0;i<s.count && i<kMaxNodes;++i) {
        const TNode& n=nodeAt(s,i);
        if (n.kind!=Kind::Element || tp::kElementClasses[n.cls].elem!=tp::Elem::AudioPart ||
            (filter && filter!=nodeAt(s,parentIndex(n)).obj+tp::kGeneric)) continue;
        if (!parts.room(i+1ull)) { audio21::stable=false; return; }
        Part p{}; p.list=owners[i]; p.start=used;
        p.issue=contents(s,n,p,pass!=0);
        if (!pass) parts[i]=p;
        else if (!samePart(parts[i],p)) audio21::stable=false;
    }
    if (!pass) priorUsed=used;
    else if (priorUsed!=used) audio21::stable=false;
}
template<class One,class Add> static void hash(unsigned long long filter,const One& one,const Add& add) {
    const auto meta=[&](const TNode& n) {
        one(n.nameOk); one(n.nameLen); one(n.nameTruncated);
        if (n.nameOk) for (unsigned a=0;a<n.nameLen;++a) one(poolAt(snaps[1],n.nameAt+a));
    };
    const auto clock=[&](const Domain& d) {
        one(d.kind); one(d.period); if (!d.periodic()) one(d.payload);
    };
    if (usesTempo) {
        one(tbr::tempo.secondsOk);
        if (tbr::tempo.secondsOk && tbr::tempo.snap) one(tbr::tempo.snap->track);
    }
    for (unsigned i=0;i<snaps[1].count && i<kMaxNodes;++i) {
        const TNode& n=nodeAt(snaps[1],i);
        if (n.kind!=Kind::Element || tp::kElementClasses[n.cls].elem!=tp::Elem::AudioPart ||
            (filter && filter!=nodeAt(snaps[1],parentIndex(n)).obj+tp::kGeneric)) continue;
        const Part& p=parts[i];
        meta(n); one(p.list); one(p.data); one(p.first); one(p.last); one(p.count);
        one(p.trackRead); one(p.partRead); one(p.attached); clock(p.track); clock(p.content);
        if (p.issue) { add(p.issue,strlen(p.issue)); continue; }
        for (unsigned j=0;j<p.count;++j) {
            const Child& c=kids[p.start+j]; const auto& d=c.details;
            one(c.node.obj); one(c.node.gvt); one(c.node.flags); one(c.node.g); meta(c.node);
            one(d.clip); one(d.model); one(d.read); one(d.gain); one(d.snap); one(d.clipKnown); one(d.modelKnown);
            one(c.sourceRead); clock(c.source);
        }
    }
}
} // namespace part180

static bool readElement(Snapshot& s, TNode& n) {
    const auto& c = tp::kElementClasses[n.cls];
    if (!rdv(n.obj + tp::kFlags, n.flags)) return stop(s, "element_fields_unreadable", static_cast<int>(&n - s.nodes));
    n.muted = (n.flags >> 1 & 1u) != 0;   // slot 43 (pinned): (dword +0x30 >> 1) & 1
    switch (c.elem) {
        case tp::Elem::MidiPart: case tp::Elem::AudioPart: {
            double g[3] = {};   // +0x40 offset, +0x48 start, +0x50 length
            n.geometry = doubles(n.obj + tp::kPartOffset, g, 3);
            n.g[0] = g[1]; n.g[1] = g[2]; n.g[2] = g[0];   // start, length, offset
            readChainName(s, n, n.obj);   // slot 55 = the generic chain through the part's data node (MMidiPart / MAudioPart)
            break;
        }
        case tp::Elem::AudioEvent:
            n.geometry = doubles(n.obj + tp::kAudioStart, n.g, 3);   // +0x60 start, +0x68 length, +0x70 offset
            if (audio21::phase) (void)readFString(s,n,n.obj+0xa8); // only the explicit name, never the clip fallback
            audio21::sample(s,n);
            n.nameWhy = "audio_event_name_getter_not_a_memory_chain";
            break;
        case tp::Elem::Marker: case tp::Elem::RangeMarker: {
            n.geometry = doubles(n.obj + tp::kMarkerStart, n.g, 1);
            if (c.elem == tp::Elem::RangeMarker && !doubles(n.obj + tp::kRangeLength, n.g + 1, 1)) n.geometry = false;
            int32_t id = 0, id2 = 1;
            if (!rdv(n.obj + tp::kMarkerId, id) || !rdv(n.obj + tp::kMarkerId, id2) || id != id2) return stop(s, "marker_id_changed_while_read", static_cast<int>(&n - s.nodes));
            n.markerId = id;
            readFString(s, n, n.obj + tp::kMarkerText);   // slot 55 = mov rax,[rcx+58h]; add rcx,58h; jmp [rax+20h]: the embedded FString
            break;
        }
    }
    return true;
}
// Optional sidecar of inspect_project_track_tree. No generic child traversal,
// host method, timeline/pitch interpretation, selection change or edit.
// The exact MChordTrackNode type inherits MListNode at offset 0. Only its
// immediate list links and the EventLeaf link headers are used.
namespace chordrows390 {
struct Item { uintptr_t ref; bool scale; };
struct Page {
    uintptr_t track, owner;
    unsigned count;
    const char* why;
    Item items[kMaxPerList];
};
static Page pages[2];

static bool knownView(uintptr_t vt, host16_observe::Role role, const char* cls, uint32_t offset) {
    for (const auto& row : host16_observe::kClasses) {
        if (row.role!=role || row.thisOffset!=offset || row.vtableRva+state.base!=vt ||
            strcmp(row.rttiClass,cls)) continue;
        const char* why=nullptr;
        return vtableAddressOk(vt) && rc::rttiIs(state.report.image,vt,row.rttiClass,offset,Reader{},&why);
    }
    return false;
}

// Cache two exact, already-confirmed (primary, generic) vtable pairs only
// for this one list and this one frame. Never guess from the track name.
struct Pair { uintptr_t primary, generic; };
static const char* collect(Page& page, uintptr_t track, uintptr_t owner, uintptr_t cvt) {
    if (page.track) return "multiple_chord_tracks";
    page.track=track+tp::kGeneric;
    page.owner=owner;
    if (!owner || !knownView(cvt,host16_observe::Role::Container,".?AVMChordTrackNode@Steinberg@@",0))
        return "chord_container_unconfirmed";
    uintptr_t first=0,last=0;
    if (!rdv(owner+tp::kListFirst,first) || !rdv(owner+tp::kListLast,last) || (!first)!=(!last))
        return "chord_list_bounds_unconfirmed";
    Pair seen[2]{};
    uintptr_t prev=0;
    for (uintptr_t at=first; at;) {
        if (page.count>=kMaxPerList) return "chord_list_beyond_tree_bound";
        LinkHead link{};
        if (!mr::heapObject(at) || !rd(at,&link,sizeof(link)) || !link.vt || !link.generic ||
            link.prev!=prev || link.owner!=owner || ((at==last)!=(link.next==0)))
            return "chord_list_link_unconfirmed";
        bool scale=false;
        if (link.vt==seen[0].primary) { if (link.generic!=seen[0].generic) return "chord_view_changed"; }
        else if (link.vt==seen[1].primary) {
            if (link.generic!=seen[1].generic) return "scale_view_changed";
            scale=true;
        } else {
            const char* role=mr::scoreRole301(at,link.vt,owner,prev);
            if (!role || (strcmp(role,"MChordEvent") && strcmp(role,"MScaleEvent")))
                return "unconfirmed_chord_list_item";
            scale=!strcmp(role,"MScaleEvent");
            Pair& view=scale?seen[1]:seen[0];
            if (view.primary || !knownView(link.generic,host16_observe::Role::EventLeaf,
                    scale?".?AVMScaleEvent@Steinberg@@":".?AVMChordEvent@Steinberg@@",tp::kGeneric))
                return "chord_item_view_unconfirmed";
            view={link.vt,link.generic};
        }
        page.items[page.count++]={at+tp::kGeneric,scale};
        prev=at;
        at=link.next;
    }
    uintptr_t again=0;
    if (!rdv(track+tp::kContainer,again) || again!=owner || !rdv(owner,again) || again!=cvt ||
        !rdv(owner+tp::kListFirst,again) || again!=first || !rdv(owner+tp::kListLast,again) || again!=last)
        return "chord_list_changed";
    return nullptr;
}

static void emit(FILE* f) {
    const Page& a=pages[0];
    const Page& b=pages[1];
    if (!a.track && !b.track) return;
    const char* why=a.why?a.why:b.why;
    if (!why && (a.count>kMaxPerList || b.count>kMaxPerList)) why="chord_list_beyond_tree_bound";
    if (!why && (a.track!=b.track || a.owner!=b.owner || a.count!=b.count)) why="chord_list_changed";
    if (!why) for (unsigned i=0;i<a.count && i<kMaxPerList;++i) {
        if (a.items[i].ref!=b.items[i].ref || a.items[i].scale!=b.items[i].scale) { why="chord_list_changed"; break; }
    }
    fputs(",\"chord_list390\":{\"values_read\":false,",f);
    if (why) {
        fputs("\"stable\":false,\"reason\":",f);
        js(f,why);
        fputc('}',f);
        return;
    }
    fprintf(f,"\"stable\":true,\"track_ref\":\"%llx\",\"count\":%u,\"items\":[",
            static_cast<unsigned long long>(a.track),a.count);
    for (unsigned i=0;i<a.count && i<kMaxPerList;++i)
        fprintf(f,"%s{\"event_ref\":\"%llx\",\"class\":\"%s\"}",i?",":"",
                static_cast<unsigned long long>(a.items[i].ref),a.items[i].scale?"MScaleEvent":"MChordEvent");
    fputs("]}",f);
}
} // namespace chordrows390

namespace order394 {
struct Verify394 {
    uintptr_t seen[6]{};
    bool type(unsigned i,uintptr_t at,uintptr_t vtRva,const char* name,uint32_t off=0) {
        uintptr_t vt=0;
        if (!at || i>=6 || !rdv(at+off,vt) || vt!=state.base+vtRva) return false;
        if (seen[i]==vt) return true;
        const char* why=nullptr;
        if (!vtableAddressOk(vt) || !rc::rttiIs(state.report.image,vt,name,off,Reader{},&why)) return false;
        seen[i]=vt;
        return true;
    }
};
} // namespace order394
static bool walk(Snapshot& s, uintptr_t rootPrimary, bool tracksOnly = false, bool readMarkerDomain = false, chordrows390::Page* harmony = nullptr, bool arrangerOnly420 = false) {   // P2 R32: tracksOnly = track lists, no parts / events / markers
    order394::Verify394 sectionTypes437;
    if (harmony) { harmony->track=harmony->owner=0; harmony->count=0; harmony->why=nullptr; }
    s.count = 0; s.poolUsed = 0; s.opaqueCount = 0; s.arranger394=0; s.error = nullptr; s.errorNode = -1; s.childrenComplete = true; s.ms = 0;
    memset(visited, 0, sizeof(visited));
    LARGE_INTEGER a{}; QueryPerformanceCounter(&a);
    // the root: MRoot, exact vtable + RTTI (MRoot@0) and the anchors' gate
    TNode& root = nodeAt(s, s.count++); fresh(root);
    root.obj = rootPrimary; root.kind = Kind::Root; root.iterator = true; root.nameWhy = "project_name_getter_not_a_memory_chain";
    if (!vtIs(rootPrimary, 0, 0x4471c40, ".?AVMRoot@Steinberg@@", 0)) return stop(s, "root_primary_not_a_validated_MRoot", 0);
    if (!gateOk(rootPrimary, "root.primary.slot70(internal,memory getter)", false)) { if (!identityMismatch) { identityMismatch = true; identityWhy = "anchor_gate_refused"; } return stop(s, "anchor_gate_refused", 0); }
    if (!rdv(rootPrimary + tp::kGeneric, root.gvt)) return stop(s, "root_unreadable", 0);
    uintptr_t list = 0;
    if (!rdv(rootPrimary + tp::kContainer, list) || !mr::heapObject(list) || !vtIs(list, 0, tp::kTrackListVt, tp::kTrackListClass, 0)) return stop(s, "root_track_list_not_a_validated_MTrackList", 0);
    visit(rootPrimary);
    unsigned sp = 0;
    if (!pushList(s, sp, 0, list, true)) return false;
    while (sp) {
        const unsigned top = sp - 1;
        if (top >= kMaxDepth + 2) return stop(s, "track_nesting_deeper_than_bound");
        Frame& fr = frames[top];
        if (!fr.at) { --sp; continue; }
        if (identityMismatch) return stop(s, identityWhy ? identityWhy : "tracks_read_identity_mismatch");
        const uintptr_t at = fr.at;
        if (s.count >= kMaxNodes) return stop(s, "track_tree_larger_than_bound", fr.node);
        if (fr.index >= kMaxPerList) return stop(s, "list_longer_than_bound", fr.node);
        LinkHead link{};   // the shared link head: +0x00 vtable, +0x10 next, +0x18 previous, +0x38 owner
        if (!mr::heapObject(at) || !rd(at, &link, sizeof(link))) return stop(s, "list_element_not_a_committed_heap_object", fr.node);
        const uintptr_t vt0 = link.vt;
        if (link.prev != fr.prev) return stop(s, "previous_link_mismatch", fr.node);
        if (link.owner != fr.list) return stop(s, "element_owner_is_not_this_list", fr.node);
        if (!visit(at)) return stop(s, "repeated_generic_event_identity_no_inferred_tree", fr.node);
        const uintptr_t next = link.next;
        const int idx = static_cast<int>(s.count);
        TNode& n = nodeAt(s, s.count++); fresh(n);
        n.obj = at; n.parent = fr.node; n.index = fr.index++; n.depth = static_cast<uint16_t>(nodeAt(s, static_cast<unsigned>(fr.node)).depth + 1);
        const bool inTrackList = fr.tracks;
        n.trackSlot = inTrackList;
        if (at == fr.last) { if (next) return stop(s, "last_element_has_next", idx); fr.at = 0; }
        else { if (!next) return stop(s, "null_next_before_last_element", idx); fr.prev = at; fr.at = next; }
        const int cls = inTrackList ? trackClassOf(at, vt0) : elementClassOf(at, vt0);
        if (identityMismatch) return stop(s, identityWhy ? identityWhy : "tracks_read_identity_mismatch", idx);
        if (cls == -2) return stop(s, "partial_class_identity", idx);
        if (cls == -1) {   // unknown class: opaque, named, never descended
            if (!vtableAddressOk(vt0)) return stop(s, "element_vtable_not_in_image_readonly_data", idx);
            n.kind = Kind::Opaque; n.opaque = opaqueIndex(s, vt0); n.opaqueVt299 = vt0; n.nameWhy = "opaque_class";
            // The walk already checked this link's owner, previous/next and
            // uniqueness. A name alone is never proof. Keep unknown leaves,
            // other owners and incomplete views in the original census.
            if (!inTrackList && fr.node>0 && static_cast<unsigned>(fr.node)==s.arranger394 &&
                vt0==state.base+0x42c2f28 && link.generic==state.base+0x42c32d0) {
                const auto& owner437=nodeAt(s,static_cast<unsigned>(fr.node));
                n.arrangerSection437=owner437.kind==Kind::Track && owner437.cls>=0 &&
                    tp::kTrackClasses[owner437.cls].vt0==0x42c42d8 &&
                    sectionTypes437.type(0,owner437.obj,0x42c4920,".?AVMPlayRangeTrackEvent@Steinberg@@",424) &&
                    sectionTypes437.type(1,at,0x42c2f28,".?AVMPlayRangeEvent@Steinberg@@") &&
                    sectionTypes437.type(2,at,0x42c32d0,".?AVMPlayRangeEvent@Steinberg@@",32);
                if (n.arrangerSection437) {
                    static_assert(offsetof(LinkHead,w30)==tp::kFlags,"shared event flags");
                    n.selected=(link.w30 & tp::kSelectedBit)!=0;
                    n.nameWhy="arranger_name_available_via_sections";
                }
            }
            // R16-N12 (N2): an opaque node in a TRACK list is a track position whose children were not walked (it may be a
            // folder or hold parts / events / markers): the children traversal is then incomplete, and named.
            if (inTrackList) { s.childrenComplete = false; n.childrenClass = n.opaque; n.childrenWhy = "opaque_class_in_track_list_children_not_walked"; }
            continue;
        }
        n.cls = static_cast<int8_t>(cls);
        if (!rdv(at + tp::kGeneric, n.gvt)) return stop(s, "element_fields_unreadable", idx);
        if (!inTrackList) {
            n.kind = Kind::Element;
            if (!readElement(s, n)) return false;
            if (audio21::phase && tp::kElementClasses[cls].elem == tp::Elem::AudioPart) {
                const unsigned ownerIndex=static_cast<unsigned>(idx);
                if (ownerIndex>=kMaxNodes) return stop(s,"track_tree_larger_than_bound",fr.node);
                part180::owners[ownerIndex]=fr.list;
            }
            continue;
        }
        n.kind = Kind::Track;
        const auto& tc = tp::kTrackClasses[cls];
        uint32_t f2 = 0;
        if (tc.vt0==0x42c42d8) s.arranger394=s.arranger394?kMaxNodes:static_cast<unsigned>(idx);
        if (!rdv(at + tp::kFlags, n.flags) || !rdv(at + tp::kFlags, f2) || f2 != n.flags) return stop(s, "track_flags_changed_while_read", idx);
        n.selected = (n.flags & tp::kSelectedBit) != 0;   // slot 40 (pinned): byte +0x30 & 1
        readTrackName(s, n);
        uintptr_t c = 0, cvt = 0;
        if (!rdv(at + tp::kContainer, c)) return stop(s, "track_container_unreadable", idx);
        if (c && (!mr::heapObject(c) || !rdv(c, cvt))) return stop(s, "track_container_not_a_committed_heap_object", idx);
        const bool isTrackList = c && vtIs(c, 0, tp::kTrackListVt, tp::kTrackListClass, 0);
        const bool isListNode = c && !isTrackList && vtIs(c, 0, tp::kListNodeVt, tp::kListNodeClass, 0);
        const bool isDataNode = c && !isTrackList && !isListNode && vtIs(c, 0, tp::kDataNodeVt, tp::kDataNodeClass, 0);
        if (identityMismatch) return stop(s, identityWhy ? identityWhy : "tracks_read_identity_mismatch", idx);
        if (harmony && !strcmp(tc.shortName, "MChordTrackEvent"))
            harmony->why=chordrows390::collect(*harmony,at,c,cvt);
        if (readMarkerDomain && !strcmp(tc.shortName, "MMarkerTrackEvent")) {
            // Same validated MListNode as mr::clock16. The container at +0x58 owns every
            // direct child (link.owner), not the marker's embedded description at +0x58.
            mr::Domain16 d;
            n.markerDomain = isListNode && mr::domainPin(mr::kDescriptorSlots[0]) && mr::domainOf(c, d) ? d.kind : -1;
        }
        bool descend = false, descendTracks = false;
        switch (tc.kids) {
            case tp::Kids::TrackList:
                if (!isTrackList) return stop(s, "folder_track_list_not_a_validated_MTrackList", idx);
                descend = descendTracks = true; break;
            case tp::Kids::ElementList:
                if (!isListNode) return stop(s, "track_element_list_not_a_validated_MListNode", idx);
                descend = !tracksOnly; break;
            case tp::Kids::Leaf:
            case tp::Kids::Optional:
                if (isListNode && tc.kids == tp::Kids::Optional) { descend = !tracksOnly || (arrangerOnly420 && tc.vt0==0x42c42d8); break; }
                if (!c || isDataNode) break;   // no element list (ruler: MDataNode, live J17)
                n.childrenClass = opaqueIndex(s, cvt); n.opaqueVt299 = cvt; n.childrenWhy = "container_class_not_an_element_list_on_build";
                s.childrenComplete = false; break;
        }
        if (tc.vt0 == sk::kFolderVt0Rva) { readFolderExt(n); if (identityMismatch) return stop(s, identityWhy ? identityWhy : "tracks_read_identity_mismatch", idx); }   // R19-N2
        if (descend) {
            if (n.depth >= kMaxDepth) return stop(s, "track_nesting_deeper_than_bound", idx);
            n.iterator = true;
            if (!pushList(s, sp, idx, c, descendTracks)) return false;
        }
    }
    LARGE_INTEGER b{}; QueryPerformanceCounter(&b);
    s.ms = mr::freq.QuadPart ? double(b.QuadPart - a.QuadPart) * 1000.0 / double(mr::freq.QuadPart) : 0;
    return true;
}
static bool sameSnapshot(const Snapshot& a, const Snapshot& b) {
    if (a.count != b.count || a.poolUsed != b.poolUsed || a.opaqueCount != b.opaqueCount || a.childrenComplete != b.childrenComplete) return false;
    for (unsigned i = 0; i < a.count && i < kMaxNodes; ++i) {
        const TNode& x = nodeAt(a, i); const TNode& y = nodeAt(b, i);
        if (x.obj != y.obj || x.gvt != y.gvt || x.parent != y.parent || x.index != y.index || x.kind != y.kind || x.cls != y.cls || x.iterator != y.iterator
            || x.nameOk != y.nameOk || x.nameAt != y.nameAt || x.nameLen != y.nameLen || x.nameWhy != y.nameWhy || x.selected != y.selected || x.flags != y.flags
            || x.geometry != y.geometry || memcmp(x.g, y.g, sizeof(x.g)) || x.markerId != y.markerId || x.opaque != y.opaque || x.childrenClass != y.childrenClass || x.opaqueVt299 != y.opaqueVt299
            || x.arrangerSection437 != y.arrangerSection437 || x.trackSlot != y.trackSlot || x.childrenWhy != y.childrenWhy
            || x.folderExt != y.folderExt || (x.folderExt == FxOk && (x.stackMidi != y.stackMidi || x.groupTrack != y.groupTrack))) return false;   // R19-N2
    }
    if (memcmp(a.pool, b.pool, sizeof(wchar_t) * a.poolUsed)) return false;
    for (unsigned i = 0; i < a.opaqueCount && i < kMaxOpaqueClasses; ++i) if (strcmp(opaqueName(a, i), opaqueName(b, i))) return false;
    return true;
}

// ── the shared request frame (as opReadMidiParts / the R9 tree): parse, refuse, busy, signature, two guarded walks ──
// Optional project tree view. Local 16.0.5 RTTI + list links checked in both
// existing frames. Compare John c2a9763 project_api.cpp:8342-8416. No new calls.
namespace order394 {
struct Chain { uintptr_t ref; unsigned first, count; };
struct Item { uintptr_t ref, event; int32_t whole; double fraction; };
struct Frame394 {
    const char* why;
    uintptr_t track, active;
    unsigned events, chains, count;
    uintptr_t section[kMaxPerList];
    Chain arrangerChains394[kMaxPerList];
    Item items[kMaxPerList];
};
static Frame394 page[2];
struct List394 {
    int32_t count=0;
    uintptr_t at=0,tail=0;
    bool read(uintptr_t list) {
        return rdv(list+16,count) && count>=0 && static_cast<unsigned>(count)<=kMaxPerList &&
           rdv(list+24,at) && rdv(list+32,tail) && (count ? at && tail : !at && !tail);
    }
    bool next(int32_t i,uintptr_t& value) {
        if (!at || ((i+1==count)!=(at==tail)) || !rdv(at+8,value) || !mr::heapObject(value)) return false;
        uintptr_t nextNode=0;
        if (!rdv(at,nextNode) || ((i+1==count)!=(nextNode==0))) return false;
        at=nextNode;
        return true;
    }
};
static const char* read394(const Snapshot& s, Frame394& p) {
    p.track=p.active=0;
    p.count=p.chains=p.events=0;
    const unsigned index=s.arranger394;
    if (!index) return nullptr;
    if (index>=s.count) return "arranger_identity_ambiguous";
    Verify394 v;
    const auto& track=nodeAt(s,index);
    const uintptr_t at=track.obj;
    p.track=at+tp::kGeneric;
    if (track.kind!=Kind::Track || !v.type(0,at,0x42c4920,".?AVMPlayRangeTrackEvent@Steinberg@@",424))
        return "arranger_order_interface_unconfirmed";
    if (!track.iterator || track.childrenWhy) return "arranger_section_list_unobserved";
    for (unsigned i=index+1;i<s.count;++i) {
        const auto& child=nodeAt(s,i);
        if (child.parent!=static_cast<int>(index)) break;
        if (p.events>=kMaxPerList ||
            !v.type(1,child.obj,0x42c2f28,".?AVMPlayRangeEvent@Steinberg@@") ||
            !v.type(2,child.obj,0x42c32d0,".?AVMPlayRangeEvent@Steinberg@@",32))
            return "arranger_section_unidentified";
        p.section[p.events++]=child.obj;
    }
    const uintptr_t all=at+432;
    List394 chains;
    if (!v.type(3,all,0x4192350,".?AVCmLinkedList@Steinberg@@") || !chains.read(all) || !rdv(at+472,p.active))
        return "arranger_chain_container_unconfirmed";
    unsigned activeSeen=0;
    for (int32_t i=0;i<chains.count;++i) {
        uintptr_t list=0;
        List394 entries;
        if (!chains.next(i,list) || !v.type(4,list,0x42c3728,".?AVMPlayOrderList@Steinberg@@") || !entries.read(list))
            return "arranger_chain_unconfirmed";
        if (list==p.active) ++activeSeen;
        if (static_cast<unsigned>(entries.count)>kMaxPerList-p.count) return "arranger_entries_beyond_page";
        if (p.chains>=kMaxPerList) return "arranger_chains_beyond_page";
        p.arrangerChains394[p.chains++]={list,p.count,static_cast<unsigned>(entries.count)};
        for (int32_t j=0;j<entries.count;++j) {
            if (p.count>=kMaxPerList) return "arranger_entries_beyond_page";
            Item& item=p.items[p.count++];
            if (!entries.next(j,item.ref) || !v.type(5,item.ref,0x42c3658,".?AVMPlayRangeListItem@Steinberg@@") ||
                !rdv(item.ref+16,item.event) || !item.event || !rdv(item.ref+24,item.whole) ||
                !rdv(item.ref+32,item.fraction) || !std::isfinite(item.fraction) || item.whole<0 ||
                item.fraction<0 || item.fraction>=1)
                return "arranger_entry_unconfirmed";
        }
    }
    if (activeSeen!=(p.active?1u:0u)) return "active_chain_outside_arranger";
    return nullptr;
}
static void collect(const Snapshot& s,unsigned i) { if (i<2) page[i].why=read394(s,page[i]); }
static bool same(const Frame394& a,const Frame394& b) {
    if (a.chains>kMaxPerList || a.events>kMaxPerList || a.count>kMaxPerList) return false;
    if (a.track!=b.track || a.active!=b.active || a.chains!=b.chains || a.count!=b.count || a.events!=b.events) return false;
    for (unsigned i=0;i<a.events && i<kMaxPerList;++i) if (a.section[i]!=b.section[i]) return false;
    for (unsigned i=0;i<a.chains && i<kMaxPerList;++i) {
        if (a.arrangerChains394[i].first!=b.arrangerChains394[i].first || a.arrangerChains394[i].first>a.count || a.arrangerChains394[i].count>a.count-a.arrangerChains394[i].first) return false;
        if (a.arrangerChains394[i].ref!=b.arrangerChains394[i].ref || a.arrangerChains394[i].count!=b.arrangerChains394[i].count) return false;
    }
    for (unsigned i=0;i<a.count && i<kMaxPerList;++i) {
        const auto& x=a.items[i]; const auto& y=b.items[i];
        if (x.ref!=y.ref || x.event!=y.event || x.whole!=y.whole || x.fraction!=y.fraction) return false;
    }
    return true;
}
static void emit(FILE* f) {
    const auto& a=page[0]; const auto& b=page[1];
    if (!a.track && !b.track && !a.why && !b.why) return;
    const char* why=b.why?b.why:a.why?a.why:same(a,b)?nullptr:"arranger_changed_between_frames";
    fputs(",\"arranger_order394\":{",f);
    if (why) {
        fputs("\"stable\":false,\"reason\":",f);js(f,why);fputs("}",f); return;
    }
    fprintf(f,"\"stable\":true,\"track_ref\":\"%llx\",\"section_refs\":[",static_cast<unsigned long long>(b.track));
    for (unsigned i=0;i<b.events && i<kMaxPerList;++i)
        fprintf(f,"%s\"%llx\"",i?",":"",static_cast<unsigned long long>(b.section[i]+tp::kGeneric));
    fprintf(f,"],\"count\":%u,\"chains\":[",b.count);
    for (unsigned i=0;i<b.chains && i<kMaxPerList;++i) {
        const auto& c=b.arrangerChains394[i];
        fprintf(f,"%s{\"ref\":\"%llx\",\"active\":%s,\"entries\":[",i?",":"",static_cast<unsigned long long>(c.ref),jb(c.ref==b.active));
        for (unsigned j=0;j<c.count && c.first+j<kMaxPerList;++j) {
            const auto& x=b.items[c.first+j];
            fprintf(f,"%s{\"section_ref\":\"%llx\",\"item_ref\":\"%llx\",\"whole\":%d,\"fraction\":%.17g}",j?",":"",
                     static_cast<unsigned long long>(x.event+tp::kGeneric),static_cast<unsigned long long>(x.ref),
                     static_cast<int>(x.whole),x.fraction);
        }
        fputs("]}",f);
    }
    fputs("]}",f);
}
} // namespace order394

struct Run {
    unsigned pid = 0; unsigned long long root = 0; uintptr_t activeRoot = 0;
    bool guarded = false, stable = false, rootSame = false; const char* error = nullptr; bool controlRefused = false; bool details=false; uint64_t epoch=0;
    unsigned long long callsBefore = 0;
    unsigned long long partTrack = 0;
    bool readMarkerDomain = false;
    bool readChordRows = false;
    bool readOrder394 = false;
};
static bool parseScope(const char*& arg, Run& r) {   // expected_pid=<pid>:expected_root=<hex> (the 15 sscanf grammar), rest after it
    int used = 0;
    if (!arg || sscanf_s(arg, "expected_pid=%u:expected_root=%llx%n", &r.pid, &r.root, &used) != 2 || !used || !r.pid || !r.root || r.pid != GetCurrentProcessId()) return false;
    arg += used;
    return true;
}
static void trControlError(FILE* f, const char* why) { fputs("\"ok\":false,\"error\":", f); js(f, why); fputs(",\"read_only\":true,\"project_touched\":false}", f); }
// Returns false when a reply was already written (refusal, busy, control error).
static bool run(FILE* f, Run& r, const char* rootMismatch, const char* stepName) {
    r.callsBefore = state.hostCalls;
    if (state.processLatched || state.hostFault) { fputs("\"ok\":false,\"read_only\":true,\"executed\":false,\"host_calls_this_request\":0,\"error\":\"tracks_read_refused_after_host_fault_or_exception\",\"latched\":true,\"project_touched\":false}", f); return false; }
    if (const char* busy = state.sigTicks >= 2 ? hostBusyReason() : hostUiBusyReason()) { state.lastBusy = busy; ++state.busyDeferrals; emitBusy(f); return false; }
    noteActivity(); gateLogReset();
    const RegistrySignature sigBefore = readSignature();
    static Registry g, g2;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); trControlError(f, g.error ? g.error : "registry_unavailable"); return false; }
    if (!g.activeRoot || g.activeRoot != static_cast<uintptr_t>(r.root)) { trControlError(f, rootMismatch); return false; }
    r.activeRoot = g.activeRoot; r.epoch=state.scopeEpoch;
    QueryPerformanceFrequency(&mr::freq); QueryPerformanceCounter(&mr::t0);
    auto body = [&] {
        NativeRegionCacheScope regions;
        verdictCount = 0; identityMismatch = false; identityWhy = nullptr; fstringGated = false;
        if (!pinsOk()) { r.error = pinFailure; identityMismatch = true; identityWhy = pinFailure; return; }
        stackPins = stackPinsOk();   // R19-N2: non-fatal (stack facts only)
        audio21::Scope audioCensusScope(r.details);
        if (r.details && !audio21::layout()) { r.error="audio_event_layout_unconfirmed"; return; }
        const uintptr_t rootPrimary = g.activeRoot - cg::kRootInPrimary;
        if (!walk(snaps[0], rootPrimary, false, r.readMarkerDomain, r.readChordRows ? &chordrows390::pages[0] : nullptr)) { r.error = snaps[0].error; return; }
        if (r.details) part180::collect(snaps[0], r.partTrack, 0);
        if (r.readOrder394) order394::collect(snaps[0],0);
#ifdef HOST16_READ_CHAIN_TEST_STEP
        HOST16_READ_CHAIN_TEST_STEP(stepName);   // offline harness: the project changes between the two snapshots
#else
        (void)stepName;
#endif
        audioCensusScope.second();
        if (!walk(snaps[1], rootPrimary, false, r.readMarkerDomain, r.readChordRows ? &chordrows390::pages[1] : nullptr)) { r.error = snaps[1].error; return; }
        if (r.details) part180::collect(snaps[1], r.partTrack, 1);
        if (r.readOrder394) order394::collect(snaps[1],1);
        r.stable = sameSnapshot(snaps[0], snaps[1]) && (!r.details || audio21::stable);
    };
    r.guarded = H16_GUARD(body, "host16_read_chain_tracks_read");
    const RegistrySignature sigAfter = readSignature();
    if (!sameSignature(sigBefore, sigAfter)) { state.lastBusy = "project_list_changed_during_tracks_read"; ++state.busyDeferrals; emitBusy(f); return false; }
    if (r.guarded && identityMismatch) latch("tracks_read", identityWhy ? identityWhy : "tracks_read_identity_mismatch");
    if (!r.guarded || identityMismatch) {
        fputs("\"ok\":false,\"read_only\":true,\"error\":", f);
        js(f, !r.guarded ? "tracks_read_window_fault" : identityWhy ? identityWhy : "tracks_read_identity_mismatch");
        fprintf(f, ",\"latched\":%s,\"host_calls_this_request\":%llu,\"gate\":", jb(state.latchedForGood()), state.hostCalls - r.callsBefore); emitGateLog(f, true);
        fputs(",\"project_touched\":false}", f);
        return false;
    }
    r.rootSame = guardedRegistry(g2) && g2.activeRoot == g.activeRoot;
    return true;
}

// ── emit helpers ──
static const Snapshot& S() { return snaps[1]; }
static unsigned long long ref(const TNode& n) { return static_cast<unsigned long long>(n.obj + tp::kGeneric); }
static unsigned long long parentRef(const TNode& n) { return n.parent < 0 ? 0ull : ref(nodeAt(S(), parentIndex(n))); }
static void emitPath(FILE* f, const TNode& n) {
    uint32_t path[kMaxDepth + 2] = {}; unsigned k = 0;
    for (const TNode* p = &n; p->parent >= 0 && k < kMaxDepth + 2; p = &nodeAt(S(), parentIndex(*p))) { path[k] = p->index; ++k; }
    fputc('[', f);
    for (unsigned i = 0; i < k; ++i) fprintf(f, "%s%u", i ? "," : "", path[k - 1 - i]);
    fputc(']', f);
}
static void emitName(FILE* f, const TNode& n) {
    if (!n.nameOk) { fputs("null", f); return; }
    fputc('"', f);
    for (unsigned i = 0; i < n.nameLen; ++i) { const unsigned ch = static_cast<unsigned>(poolAt(S(), n.nameAt + i)); if (ch >= 32 && ch < 127 && ch != '"' && ch != '\\') fputc(static_cast<int>(ch), f); else fprintf(f, "\\u%04x", ch); }
    fputc('"', f);
}
static const char* kind15(const TNode& n) {
    if (n.kind == Kind::Track) return tp::kTrackClasses[n.cls].kind15;
    if (n.kind == Kind::Element) return tp::kElementClasses[n.cls].kind15;
    return "";
}
static const char* shortClass(const TNode& n) {
    if (n.kind == Kind::Track) return tp::kTrackClasses[n.cls].shortName;
    if (n.kind == Kind::Element) return tp::kElementClasses[n.cls].shortName;
    if (n.kind == Kind::Root) return "MRoot";
    return opaqueName(S(), n.opaque);
}
// The 15 node (project-track-tree.inc emit), member for member.
static bool folderRead(unsigned i, bool& value) {
    if (i >= snaps[0].count || i >= snaps[1].count || i >= kMaxNodes) return false;
    const TNode& a = nodeAt(snaps[0], i);
    const TNode& b = nodeAt(snaps[1], i);
    if (a.obj != b.obj || a.cls != b.cls || a.kind != Kind::Track || b.kind != Kind::Track ||
        a.cls < 0 || tp::kTrackClasses[a.cls].vt0 != sk::kFolderVt0Rva ||
        !host16_track_management::sameFlag(a.foldRead,a.foldFlags,b.foldRead,b.foldFlags)) return false;
    value = host16_track_management::expanded(b.foldFlags);
    return true;
}
static void emitFolderFlag(FILE* f, const TNode& n, unsigned i) {
    if (n.kind != Kind::Track || n.cls < 0 || tp::kTrackClasses[n.cls].vt0 != sk::kFolderVt0Rva) return;
    bool value = false;
    const bool known = folderRead(i,value);
    fprintf(f, ",\"folder_expanded\":%s,\"folder_view_confirmed\":false", known ? jb(value) : "null");
    if (!known) fputs(",\"folder_expansion_error\":\"native_folder_state_changed_or_unreadable\"",f);
}
static const char* observedTrackFamily458(const tp::TrackClass& c) {
    if (c.name == tp::NameRule::ChannelOrChain) return "native_device_track_event";
    if (!*c.kind15) {
        if (const auto* layer = mr::layerEvent204(c.rtti)) return layer->family;
    }
    return c.kind15;
}
static void emitNode(FILE* f, const TNode& n, unsigned i) {
    const char* kind = n.kind == Kind::Track ? observedTrackFamily458(tp::kTrackClasses[n.cls]) : kind15(n);
    const bool verified = *kind != 0;
    fprintf(f, "{\"event_ref\":\"%llx\",\"parent_event_ref\":\"%llx\",\"event_path\":", ref(n), parentRef(n));
    emitPath(f, n);
    fputs(",\"name\":", f); emitName(f, n);
    fprintf(f, ",\"name_complete\":%s,\"formal_track_compatible\":%s,\"iterator_observed\":%s,\"native_class_rva\":", jb(n.nameOk && !n.nameTruncated), jb(n.kind == Kind::Track), jb(n.iterator));
    if (n.gvt && rvaOf(n.gvt) && rvaOf(n.gvt) < 0x8000000) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(rvaOf(n.gvt))); else fputs("null", f);
    fprintf(f, ",\"subtype\":null,\"native_concrete_class_verified\":%s,\"native_concrete_class\":", jb(verified));
    js(f, verified ? shortClass(n) : ""); fputs(",\"native_class_family\":", f); js(f, kind);
    if (verified) fprintf(f, ",\"native_primary_ref\":\"%llx\",\"type_evidence_error\":\"\"", static_cast<unsigned long long>(n.obj));
    else fputs(",\"native_primary_ref\":null,\"type_evidence_error\":\"native_generic_class_not_in_source_proven_map\"", f);
    fputs(",\"typed_content_identity\":", f);
    if (verified && n.kind == Kind::Element) { fputs("{\"kind\":", f); js(f, kind); fprintf(f, ",\"generic_event_id\":\"%llx\",\"parent_event_ref\":\"%llx\",\"identity_only_not_payload_or_edit_eligibility\":true}", ref(n), parentRef(n)); }
    else fputs("null", f);
    // Same flags and two-pass capture as select16::opInspect. No extra tree read for overview.
    if (verified && n.kind==Kind::Element && tp::kElementClasses[n.cls].elem==tp::Elem::MidiPart)
        fprintf(f,",\"part_selected\":%s",jb((n.flags & tp::kSelectedBit)!=0));
    if (verified && n.kind==Kind::Element && (tp::kElementClasses[n.cls].elem==tp::Elem::AudioEvent ||
            tp::kElementClasses[n.cls].elem==tp::Elem::AudioPart))
        fprintf(f,",\"clip_selected\":%s",jb((n.flags & tp::kSelectedBit)!=0));
    emitFolderFlag(f,n,i);
    fputs(",\"nontrack_payload_read\":false}", f);
}
static void emitNodes(FILE* f, bool tracksOnly) {
    fputc('[', f); bool comma = false;
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        const TNode& n = nodeAt(S(), i);
        if (tracksOnly && n.kind != Kind::Root && n.kind != Kind::Track && !(n.kind == Kind::Opaque && n.trackSlot)) continue;   // R16-N12 (N4): opaque track positions too
        if (comma) fputc(',', f); comma = true;
        emitNode(f, n, i);
    }
    fputc(']', f);
}
// 16 trailing members: what the 15 node shape cannot say (each class by name; never an address).
static void emitTrailing16(FILE* f, const Run& r) {
    fprintf(f, ",\"memory_only\":true,\"host_calls_this_request\":%llu,\"host_writes\":0,\"host_verified_on_build\":false,\"native_classes\":[", state.hostCalls - r.callsBefore);
    bool comma = false;
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {   // every node whose class 15 does not name (unverified), by path
        const TNode& n = nodeAt(S(), i);
        if (*kind15(n)) continue;
        if (comma) fputc(',', f); comma = true;
        fputs("{\"event_path\":", f); emitPath(f, n); fputs(",\"class\":", f); js(f, shortClass(n));
        fprintf(f, ",\"opaque\":%s,\"name_unavailable\":", jb(n.kind == Kind::Opaque));
        if (n.nameOk) fputs("null", f); else js(f, n.nameWhy ? n.nameWhy : "not_read");
        if (n.arrangerSection437) fputs(",\"arranger_section_verified\":true",f);
        fputc('}', f);
    }
    fputs("],\"children_unavailable\":[", f); comma = false;
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        const TNode& n = nodeAt(S(), i);
        if (!n.childrenWhy) continue;
        if (comma) fputc(',', f); comma = true;
        fputs("{\"event_path\":", f); emitPath(f, n); fputs(",\"container_class\":", f); js(f, opaqueName(S(), n.childrenClass));
        fputs(",\"reason\":", f); js(f, n.childrenWhy); fputc('}', f);
    }
    fputs("],\"names_unavailable\":[", f); comma = false;   // verified nodes whose name is not read, by path and reason
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        const TNode& n = nodeAt(S(), i);
        if (n.nameOk || !*kind15(n)) continue;
        if (comma) fputc(',', f); comma = true;
        fputs("{\"event_path\":", f); emitPath(f, n); fputs(",\"reason\":", f); js(f, n.nameWhy ? n.nameWhy : "not_read"); fputc('}', f);
    }
    fputc(']', f);
}
static const char* treeError(const Run& r) {
    return r.error ? r.error : !r.rootSame ? "active_project_changed" : !r.stable ? "track_hierarchy_changed" : nullptr;
}

// ── R19-N2: Instrument Stacks over the walked snapshot (no further memory read) ──
constexpr const char* kLayerValuesUnavailable =
    "per_layer_key_velocity_transpose_mute_solo_are_host_parameters_behind_a_virtual_lookup_not_wired_on_build";
static bool isFolderNode(const TNode& n) { return n.kind == Kind::Track && tp::kTrackClasses[n.cls].vt0 == sk::kFolderVt0Rva; }
static bool isStackNode(const TNode& n) { return isFolderNode(n) && n.folderExt == FxOk && n.stackMidi; }
static bool isLayerClass(const TNode& n) {
    if (n.kind != Kind::Track) return false;
    for (const char* c : sk::kLayerClasses) if (!strcmp(c, shortClass(n))) return true;
    return false;
}
static int childOf(const Snapshot& s, unsigned folder, uintptr_t obj) {   // the direct child of `folder` that IS obj, -1 if none
    if (!obj) return -1;
    for (unsigned i = 0; i < s.count && i < kMaxNodes; ++i) { const TNode& c = nodeAt(s, i); if (c.parent == static_cast<int>(folder) && c.obj == obj) return static_cast<int>(i); }
    return -1;
}
// A folder's link to its group track or to its stack MIDI track. Where the accessor code or the interface was not the expected one (folderExt), the
// word itself still proves a link when it is a direct child of that folder; 0 = none, or not known.
// Both passes must confirm a word, including a zero. readFolderExt already
// verified the concrete folder before reading either field. No late third read.
static bool folderWord194(unsigned folder, bool midi, uintptr_t& word) {
    const auto& a = nodeAt(snaps[0], folder);
    const auto& b = nodeAt(snaps[1], folder);
    if (!isFolderNode(b) || a.obj != b.obj) return false;
    if (midi ? (!a.midiWordKnown || !b.midiWordKnown) : (!a.groupWordKnown || !b.groupWordKnown)) return false;
    word = midi ? b.stackMidi : b.groupTrack;
    return word == (midi ? a.stackMidi : a.groupTrack);
}
static uintptr_t linkedTrack(unsigned folder, bool midi) {
    const TNode& n = nodeAt(S(), folder);
    if (!isFolderNode(n)) return 0;
    if (n.folderExt == FxOk) return midi ? n.stackMidi : n.groupTrack;
    uintptr_t word = 0;
    if (!folderWord194(folder, midi, word)) return 0;
    const int at = childOf(S(), folder, word);
    return at >= 0 && (!midi || !strcmp(shortClass(nodeAt(S(), static_cast<unsigned>(at))), sk::kStackMidiClass)) ? word : 0;
}
static bool isStackFolder(unsigned i) { return linkedTrack(i, true) != 0; }
static bool linksUnknown(unsigned i) { return isFolderNode(nodeAt(S(), i)) && nodeAt(S(), i).folderExt != FxOk && !isStackFolder(i); }
static void emitTrackRef(FILE* f, const TNode& n) {
    fprintf(f, "{\"event_ref\":\"%llx\",\"event_path\":", ref(n)); emitPath(f, n);
    fputs(",\"name\":", f); emitName(f, n); fputs(",\"class\":", f); js(f, shortClass(n)); fputc('}', f);
}
// One stack entry: the folder, its stack MIDI track, its group track, its layers (child order), its other children.
// Index the parent links of this already verified read in snapshot order.
// Rebuilt at the first stack of each emission/scene. The current frame alone
// determines first[] and every next[] reached from it. No cross-read cache.
struct StackChildren204 {
    unsigned first[kMaxNodes], next[kMaxNodes];
    void build(const Snapshot& snap) {
        const unsigned count = snap.count < kMaxNodes ? snap.count : kMaxNodes;
        for (unsigned i = 0; i < count && i < kMaxNodes; ++i) first[i] = kMaxNodes;
        for (unsigned i = count; i; ) {
            --i;
            const int parent = nodeAt(snap,i).parent;
            const unsigned p = static_cast<unsigned>(parent);
            if (parent < 0 || p >= kMaxNodes || p >= count) continue;
            next[i] = first[p];
            first[p] = i;
        }
    }
    int child(const Snapshot& snap, unsigned folder, uintptr_t obj) const {
        if (!obj || folder >= snap.count || folder >= kMaxNodes) return -1;
        for (unsigned k = first[folder]; k < kMaxNodes; k = next[k])
            if (nodeAt(snap,k).obj == obj) return static_cast<int>(k);
        return -1;
    }
};
static StackChildren204 directStackChildren;
static void emitStack(FILE* f, unsigned i) {
    if (i >= kMaxNodes || i >= S().count) { fputs("null", f); return; }
    const TNode& fo = nodeAt(S(), i);
    fputs("{\"folder\":", f); emitTrackRef(f, fo);
    const int m = directStackChildren.child(S(), i, fo.stackMidi), g = directStackChildren.child(S(), i, fo.groupTrack);
    const bool midiOk = m >= 0 && nodeAt(S(), static_cast<unsigned>(m)).kind == Kind::Track && !strcmp(shortClass(nodeAt(S(), static_cast<unsigned>(m))), sk::kStackMidiClass);
    fputs(",\"stack_midi_track\":", f); if (midiOk) emitTrackRef(f, nodeAt(S(), static_cast<unsigned>(m))); else fputs("null", f);
    fputs(",\"stack_midi_track_why\":", f); js(f, midiOk ? nullptr : m < 0 ? "stack_midi_track_not_a_child_of_the_folder" : "stack_midi_track_class_unexpected");
    fputs(",\"group_track\":", f); if (g >= 0) emitTrackRef(f, nodeAt(S(), static_cast<unsigned>(g))); else fputs("null", f);
    fputs(",\"group_track_why\":", f); js(f, g >= 0 ? nullptr : fo.groupTrack ? "group_track_not_a_child_of_the_folder" : "no_folder_group_track");
    fputs(",\"layers\":[", f);
    unsigned layers = 0; bool comma = false;
    for (unsigned k = directStackChildren.first[i]; k < kMaxNodes; k = directStackChildren.next[k]) {
        const TNode& c = nodeAt(S(), k);
        if (c.parent != static_cast<int>(i) || static_cast<int>(k) == m || static_cast<int>(k) == g || !isLayerClass(c)) continue;
        if (comma) fputc(',', f); comma = true;
        fprintf(f, "{\"layer_position\":%u,\"track\":", layers++); emitTrackRef(f, c); fputc('}', f);
    }
    fputs("],\"other_children\":[", f); comma = false;
    for (unsigned k = directStackChildren.first[i]; k < kMaxNodes; k = directStackChildren.next[k]) {
        const TNode& c = nodeAt(S(), k);
        if (c.parent != static_cast<int>(i) || static_cast<int>(k) == m || static_cast<int>(k) == g || isLayerClass(c)) continue;
        if (comma) fputc(',', f); comma = true;
        emitPath(f, c);
    }
    fprintf(f, "],\"layer_count\":%u,\"layer_count_within_host_bound\":%s,\"layer_position_to_host_layer_index\":\"child_order_medium_unconfirmed\"}", layers, jb(layers <= sk::kMaxLayers));
}
static void emitStackArray(FILE* f) {
    fputc('[', f); bool comma = false;
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        if (!isStackNode(nodeAt(S(), i))) continue;
        if (!comma) directStackChildren.build(S());
        if (comma) fputc(',', f); comma = true;
        emitStack(f, i);
    }
    fputc(']', f);
}
static unsigned foldersNotRead() {
    unsigned k = 0;
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) { const TNode& n = nodeAt(S(), i); if (isFolderNode(n) && n.folderExt != FxOk) ++k; }
    return k;
}
// Trailing members of inspect_project_track_tree (ok replies): served when confirmed, else null + named; audit on request.
static void emitStackMembers(FILE* f, const Run& r, bool audit) {
    const bool served = stackMembersConfirmed();
    fputs(",\"instrument_stacks\":", f);
    if (served) emitStackArray(f); else fputs("null", f);
    fputs(",\"instrument_stacks_unavailable\":", f); js(f, served ? nullptr : host16_stack_confirm::kMembersUnconfirmedReason);
    fprintf(f, ",\"instrument_stacks_complete\":%s", served ? jb(foldersNotRead() == 0) : "null");
    fputs(",\"instrument_stacks_unread_folders\":", f);   // "not known" is said per folder: every other folder outside the list above is not a stack
    if (served) {
        fputc('[', f); bool first = true;
        for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) { const TNode& n = nodeAt(S(), i); if (isFolderNode(n) && n.folderExt != FxOk) { fprintf(f, "%s\"%llx\"", first ? "" : ",", ref(n)); first = false; } }
        fputc(']', f);
    } else fputs("null", f);
    fputs(",\"instrument_stack_layer_values\":null,\"instrument_stack_layer_values_unavailable\":", f); js(f, kLayerValuesUnavailable);
    if (!audit) {
        if (!served) fprintf(f, ",\"instrument_stacks_audit\":\"inspect_project_track_tree:expected_pid=%u:expected_root=%llx:instrument_stacks=audit\"", r.pid, r.root);
        return;
    }
    fprintf(f, ",\"instrument_stacks_audit\":{\"audit_only_not_a_served_value\":%s,\"members_confirmed\":%s,\"live_observation_that_resolves_it\":", jb(!served), jb(served));
    js(f, served ? nullptr : host16_stack_confirm::kMembersResolver);
    fprintf(f, ",\"accessor_pins_ok\":%s,\"folders\":[", jb(stackPins));
    bool comma = false;
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        const TNode& n = nodeAt(S(), i);
        if (!isFolderNode(n)) continue;
        if (comma) fputc(',', f); comma = true;
        fputs("{\"event_path\":", f); emitPath(f, n); fputs(",\"folder_interface\":", f); js(f, folderExtName(n.folderExt));
        const bool read = n.folderExt == FxOk;
        fprintf(f, ",\"is_instrument_stack\":%s,\"has_group_track\":%s}", read ? jb(isStackNode(n)) : "null", read ? jb(n.groupTrack != 0) : "null");
    }
    fputs("],\"stacks\":", f); emitStackArray(f);
    fprintf(f, ",\"folders_not_read\":%u}", foldersNotRead());
}
// For the write ladder (host16_write.inc): the stack facts of one stable pair of walks, no reply written. Runs inside the
// caller's guard on the initialize thread. Every value is memory; the walk is the tree read's own.
struct StackScene {
    bool ok; const char* why; unsigned stacks, selectedCount; bool foldersComplete;
    static constexpr unsigned kSelectedMax = kMaxNodes;
    unsigned long long selected[kMaxNodes];
    bool selectedLayer[kMaxNodes];
    // Each direct child occurs in only one folder. The three scenes have
    // independent static storage. Never reset or copy their unused tails.
    struct One {
        unsigned long long folder;
        unsigned layers;
        const unsigned long long* layer;
        unsigned long long midiRef, groupRef;
    } stack[kMaxNodes];
    unsigned long long layerRefs[kMaxNodes];
    unsigned stackRows;
};
static bool sceneFrom(StackScene& sc) {
    sc.stacks = sc.selectedCount = sc.stackRows = 0;
    sc.foldersComplete = true;
    const auto& snap = S();
    if (snap.count > kMaxNodes) { sc.why = "track_tree_larger_than_bound"; return false; }
    unsigned usedLayers = 0;
    for (unsigned i = 0; i < snap.count; ++i) {
        const TNode& n = nodeAt(snap,i);
        if (n.kind == Kind::Track && n.selected) {
            const unsigned at = sc.selectedCount;
            if (at >= kMaxNodes) { sc.why = "track_tree_larger_than_bound"; return false; }
            ++sc.selectedCount;
            sc.selected[at] = ref(n);
            sc.selectedLayer[at] = isLayerClass(n);
        }
        if (isFolderNode(n) && n.folderExt != FxOk) sc.foldersComplete = false;
        if (!isStackNode(n)) continue;
        if (!sc.stackRows) directStackChildren.build(snap);
        if (sc.stackRows >= kMaxNodes) { sc.why = "track_tree_larger_than_bound"; return false; }
        StackScene::One& o = sc.stack[sc.stackRows++];
        o.folder = ref(n); o.layers = 0;
        o.layer = sc.layerRefs + usedLayers;
        o.midiRef = o.groupRef = 0;
        for (unsigned k = directStackChildren.first[i]; k < kMaxNodes; k = directStackChildren.next[k]) {
            const auto& child = nodeAt(snap,k);
            const bool midi = n.stackMidi && child.obj == n.stackMidi;
            const bool group = n.groupTrack && child.obj == n.groupTrack;
            if (midi && child.kind == Kind::Track && !strcmp(shortClass(child), sk::kStackMidiClass))
                o.midiRef = ref(child);   // same direct-child and type proof as emitStack
            if (group) o.groupRef = ref(child);
            if (midi || group || !isLayerClass(child)) continue;
            if (usedLayers >= kMaxNodes) { sc.why = "track_tree_larger_than_bound"; return false; }
            sc.layerRefs[usedLayers++] = ref(child);
            ++o.layers;
        }
        ++sc.stacks;
    }
    return true;
}
static bool sceneRead(StackScene& sc, uintptr_t activeRoot) {
    sc.ok = false; sc.why = "not_read";
    verdictCount = 0; identityMismatch = false; identityWhy = nullptr; fstringGated = false;
    QueryPerformanceFrequency(&mr::freq); QueryPerformanceCounter(&mr::t0);
    if (!pinsOk()) { sc.why = pinFailure; identityMismatch = true; identityWhy = pinFailure; return false; }
    stackPins = stackPinsOk();
    if (!stackPins) { sc.why = folderExtName(FxPins); return false; }
    const uintptr_t rootPrimary = activeRoot - cg::kRootInPrimary;
    if (!walk(snaps[0], rootPrimary)) { sc.why = snaps[0].error; return false; }
    if (!walk(snaps[1], rootPrimary)) { sc.why = snaps[1].error; return false; }
    if (!sameSnapshot(snaps[0], snaps[1])) { sc.why = "track_hierarchy_changed"; return false; }
    if (!sceneFrom(sc)) return false;
    if (!sc.foldersComplete) { sc.why = "a_folder_stack_member_read_failed"; return false; }
    sc.ok = true; sc.why = nullptr; return true;
}
}  // namespace tr

namespace tr {
static bool trackPosition16(const TNode& x) { return x.kind == Kind::Track || (x.kind == Kind::Opaque && x.trackSlot); }
static bool selectedKnown16(const TNode& x) { return x.kind == Kind::Track && tp::kTrackClasses[x.cls].selection; }
static bool emitRowScope(FILE* f,const Run& r,const char* treeWhy,bool standalone) {
    // R16-N12 (N4): every TRACK POSITION counts -- a known track class and an opaque node in a track list (unknown class:
    // its selection is unknown, never "not selected"); the opaque positions make the traversal and the set incomplete.
    unsigned tracks = 0, opaqueTracks = 0; bool known = true;
    if (!treeWhy) for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        const TNode& x = nodeAt(S(), i); if (!trackPosition16(x)) continue;
        ++tracks; if (x.kind == Kind::Opaque) ++opaqueTracks;
        if (!selectedKnown16(x)) known = false;
    }
    const bool complete = !treeWhy && known;
    if (standalone)
        fprintf(f, "\"ok\":%s,\"read_only\":true,\"expected_pid\":%u,\"active_root\":\"%llx\",\"active_root_unchanged\":%s,\"history_unchanged\":null,\"two_track_snapshots_stable\":%s,",
                jb(complete), r.pid, r.root, jb(r.rootSame), jb(!r.error && r.stable));
    else fputs(",\"track_selection_from_snapshot\":true,",f);
    fprintf(f, "\"formal_track_traversal_complete\":%s,\"selected_set_complete\":%s,\"track_count\":%u,\"selected_track_refs\":[",
               jb(!r.error && !opaqueTracks), jb(complete), tracks);
    bool comma = false;
    if (!treeWhy) for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) { const TNode& x = nodeAt(S(), i); if (selectedKnown16(x) && x.selected) { fprintf(f, "%s\"%llx\"", comma ? "," : "", ref(x)); comma = true; } }
    fputs("],\"unknown_selection_track_refs\":[", f); comma = false;
    if (!treeWhy) for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) { const TNode& x = nodeAt(S(), i); if (trackPosition16(x) && !selectedKnown16(x)) { fprintf(f, "%s\"%llx\"", comma ? "," : "", ref(x)); comma = true; } }
    fputc(']',f);
    return complete;
}
} // namespace tr

// inspect_project_track_tree on 16 (level 0, memory): the full nested tree in the 15 node shape.
static void opTrackTree(FILE* f, const char* op) {
    using namespace tr;
    const size_t n = host_profile::operationNameLength(op);
    const char* arg = op[n] == ':' ? op + n + 1 : nullptr;
    Run r;
    if (!parseScope(arg, r)) return trControlError(f, "explicit_current_PID_root_required");
    // One optional section, either the Stack audit or the selection snapshot used by the 15 client.
    const bool stackAudit = !strcmp(arg, ":instrument_stacks=audit");
    r.readOrder394 = !strcmp(arg, ":with_selection=1:chord_items=1:arranger=1");
    r.readChordRows = r.readOrder394 || !strcmp(arg, ":with_selection=1:chord_items=1");
    const bool withSelection = r.readChordRows || !strcmp(arg, ":with_selection=1");
    if (*arg && !stackAudit && !withSelection) return trControlError(f, "explicit_current_PID_root_required");
    if (!run(f, r, "expected_active_root_mismatch_no_tree_read", "track_tree_between_snapshots")) return;
    const char* why = treeError(r);
    const bool ok = !why;
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"expected_pid\":%u,\"active_root\":\"%llx\",\"active_root_unchanged\":%s,\"history_unchanged\":null,\"two_track_snapshots_stable\":%s,"
               "\"formal_track_children_traversal_complete\":%s,\"all_Track_View_objects_classified\":false,\"persistent_identity\":false,\"UI_visibility_or_selection_observed\":false,"
               "\"known_part_payload_census_required\":false,\"node_count\":%u,\"nodes\":",
            jb(ok), r.pid, r.root, jb(r.rootSame), jb(!r.error && r.stable), jb(ok && S().childrenComplete), ok ? S().count : 0u);
    if (ok) emitNodes(f, false); else fputs("[]", f);
    if (withSelection && ok) emitRowScope(f,r,nullptr,false);
    if (r.readChordRows && ok) chordrows390::emit(f);
    if (r.readOrder394 && ok) order394::emit(f);
    fputs(",\"error\":", f); js(f, why);
    fputs(",\"scope\":\"project_root_formal_tracks_and_direct_unclassified_children_no_nontrack_descent\",\"native_edit_calls\":0,\"time_getter_calls\":0,\"selection_changed\":false", f);
    if (ok) { emitTrailing16(f, r); emitStackMembers(f, r, stackAudit); }   // R19-N2: + the Instrument Stack members
    else fprintf(f, ",\"memory_only\":true,\"host_calls_this_request\":%llu,\"host_writes\":0,\"host_verified_on_build\":false", state.hostCalls - r.callsBefore);
    fputs(",\"unavailable_on_build\":[\"history_unchanged\",\"project_name\",\"audio_event_names\",\"automation_track_names\","
          "\"tempo_signature_default_names\",\"children_of_containers_other_than_MTrackList_MListNode\"]}", f);
}

// inspect_project_track_row_selection on 16 (level 0, memory): every formal track's selection bit (slot 40, pinned).
static void opTrackRowSelection(FILE* f, const char* op) {
    using namespace tr;
    const size_t n = host_profile::operationNameLength(op);
    const char* arg = op[n] == ':' ? op + n + 1 : nullptr;
    Run r;
    if (!parseScope(arg, r)) return trControlError(f, "explicit_current_PID_root_required");
    const bool tracksView = !strcmp(arg, ":view=tracks");
    if (*arg && !tracksView) {
        if (!strcmp(arg, ":view=midi") || !strncmp(arg, ":view=page:", 11)) return trControlError(f, "row_view_midi_or_page_unavailable_on_build");
        return trControlError(f, "explicit_current_PID_root_required");
    }
    if (!run(f, r, "expected_active_root_mismatch_no_track_selection_read", "track_selection_between_snapshots")) return;
    const char* treeWhy = treeError(r);
    if (tracksView) fputs("\"row_view\":\"tracks\",", f);
    const bool complete=emitRowScope(f,r,treeWhy,true);
    fputs(",\"tracks\":[", f); bool comma = false;
    if (!treeWhy) for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        const TNode& x = nodeAt(S(), i); if (!trackPosition16(x)) continue;
        const bool k = selectedKnown16(x);
        fprintf(f, "%s{\"track_ref\":\"%llx\",\"selection_known\":%s,\"selected\":%s,\"formal_primary_ref\":\"%llx\",\"getter_rva\":", comma ? "," : "", ref(x), jb(k), k ? jb(x.selected) : "null", static_cast<unsigned long long>(x.obj));
        if (k) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(tp::kSelectedGetterRva)); else fputs("null", f);
        emitFolderFlag(f,x,i);
        fputs(",\"error\":", f); js(f, k ? nullptr : x.kind == Kind::Opaque ? "opaque_class_in_track_list_selection_unknown" : "automation_track_selection_getter_not_pinned_on_build"); fputc('}', f);
        comma = true;
    }
    fprintf(f, "],\"node_count\":%u,\"tree\":", treeWhy ? 0u : S().count);
    if (!treeWhy) emitNodes(f, tracksView); else fputs("[]", f);
    fputs(",\"error\":", f); js(f, treeWhy ? treeWhy : !complete ? "some_track_selection_unknown" : nullptr);
    fputs(",\"scope\":\"formal_project_track_model_selection_not_Part_or_Mixer_selection\",\"current_main_track_observed\":false,\"UI_visible_or_collapsed_observed\":false,"
          "\"linked_mixer_selection_observed\":false,\"persistent_identity\":false,\"write_supported\":false,\"native_edit_calls\":0,\"Note_CC_payload_reads\":0,\"selection_changed\":false", f);
    fprintf(f, ",\"memory_only\":true,\"host_calls_this_request\":%llu,\"host_writes\":0,\"host_verified_on_build\":false,\"selection_source\":\"track_primary_slot40_byte_0x30_bit0\","
               "\"unavailable_on_build\":[\"history_unchanged\",\"row_view_midi\",\"row_view_page\",\"automation_track_selection\"]}", state.hostCalls - r.callsBefore);
}

// inspect_audio_events_all on 16 (level 0, memory): every DIRECT audio event of every track (15: direct track-typed
// Audio events only) with the raw stored geometry and mute flag; seconds, names, clips, fades: null + named.
namespace tr {
struct AllOptions { unsigned long long offset = 0, limit = ~0ull, track = 0, expected = 0; bool hasExpected = false, geometry = true, fades = true, seconds = false, details = false; double from = -INFINITY, to = INFINITY; };
// the 15 grammar (parseAllOptions); from_s / to_s served only while both audio seconds columns are (R16-N12), else refused
static bool parseAll(const char* p, AllOptions& o) {
    bool seen[7] = {};
    while (*p) {
        if (*p != ':') return false;
        ++p;
        const char* end = strchr(p, ':'); const size_t len = end ? static_cast<size_t>(end - p) : strlen(p);
        const char* eq = static_cast<const char*>(memchr(p, '=', len));
        if (!eq || eq + 1 == p + len || len > 64) return false;
        char k[24] = {}, v[48] = {};
        const size_t kl = static_cast<size_t>(eq - p), vl = len - kl - 1;
        if (kl >= sizeof(k) || vl >= sizeof(v)) return false;
        memcpy(k, p, kl); memcpy(v, eq + 1, vl); p += len;
        char* stop = nullptr; int slot = -1;
        if ((!strcmp(k,"offset") || !strcmp(k,"limit") || !strcmp(k,"track") || !strcmp(k,"expected_capture")) &&
            (v[0]=='-' || v[0]=='+' || v[0]<=' ')) return false;
        errno=0;
        if (!strcmp(k, "offset")) { slot = 0; o.offset = strtoull(v, &stop, 10); }
        else if (!strcmp(k, "limit")) { slot = 1; o.limit = strtoull(v, &stop, 10); if (!o.limit) return false; }
        else if (!strcmp(k, "track")) { slot = 2; o.track = strtoull(v, &stop, 16); if (!o.track) return false; }
        else if (!strcmp(k, "expected_capture")) { slot = 3; o.expected = strtoull(v, &stop, 16); o.hasExpected = o.expected != 0; if (!o.hasExpected) return false; }
        else if (!strcmp(k, "from_s") || !strcmp(k, "to_s")) { slot = k[0] == 'f' ? 4 : 5; const double d = strtod(v, &stop); if (!std::isfinite(d)) return false; o.seconds = true; (k[0] == 'f' ? o.from : o.to) = d; }
        else if (!strcmp(k, "fields")) {
            if (seen[6]) return false;
            seen[6]=true; o.details=!strcmp(v,"details");
            if (!o.details && strcmp(v, "both") && strcmp(v, "geometry") && strcmp(v, "fades")) return false;
            o.geometry = strcmp(v, "fades") != 0; o.fades = !o.details && strcmp(v, "geometry") != 0; continue;
        } else return false;
        if (slot < 0 || slot >= 6 || !stop || stop==v || *stop || errno==ERANGE || seen[slot]) return false;
        seen[slot] = true;
    }
    return o.from < o.to;   // = 15 parseAllOptions
}
static unsigned long long captureToken(const AllOptions& o, uintptr_t root, const host16_seconds_domain::Domains& dom, bool startOn, bool endOn) {   // FNV-1a 64 over every node (ref, parent ref, generic vtable) and every audio event's stored values
    unsigned long long h = 14695981039346656037ULL;
    auto add = [&](const void* p, size_t n) { auto b = static_cast<const unsigned char*>(p); for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ULL; } };
    const auto one=[&](const auto& v){ add(&v,sizeof(v)); };
    one(root); one(state.scopeEpoch);
    one(o.track); one(o.geometry); one(o.fades); one(o.details); one(o.seconds); one(o.from); one(o.to);
    one(startOn); one(endOn); one(dom.audioEventStart); one(dom.audioEventLength);
    if (o.details) part180::hash(o.track,one,add);
    if ((startOn && dom.audioEventStart==host16_seconds_domain::RawDomain::ProjectTicks480) ||
        (o.details && part180::usesTempo && tbr::tempo.secondsOk)) {
        const auto& t=tbr::tempo;
        one(t.fixed);
        if (t.fixed) one(t.bpmBits);
        else {
            one(t.n);
            for (unsigned q=0;q<t.n && q<_countof(t.ev);++q) {
                const auto& e=t.ev[q];
                one(e.tick); one(e.spq); one(e.type); one(e.sec);
            }
        }
    }
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        const TNode& n = nodeAt(S(), i); const unsigned long long id = ref(n), parent = parentRef(n);
        add(&id, 8); add(&parent, 8); add(&n.gvt, sizeof(n.gvt));
        if (n.kind == Kind::Element) { add(n.g, sizeof(n.g)); add(&n.flags, 4); }
        one(n.geometry); one(n.kind); one(n.index); one(n.depth); one(n.cls); one(n.trackSlot); one(n.iterator);
        if (o.details && n.kind==Kind::Element && tp::kElementClasses[n.cls].elem==tp::Elem::AudioEvent) {
            const auto& d=audio21::at(i);
            one(n.nameOk); one(n.nameLen); one(n.nameTruncated);
            if (n.nameOk) for (unsigned a=0; a<n.nameLen; ++a) one(poolAt(S(), n.nameAt+a));
            one(d.clip); one(d.model); one(d.gain); one(d.snap); one(d.read); one(d.clipKnown); one(d.modelKnown);
        }
    }
    return h ? h : 1;
}
static bool isElem(const TNode& n, tp::Elem e) { return n.kind == Kind::Element && tp::kElementClasses[n.cls].elem == e; }
static void emitNum(FILE* f, bool ok, double v) { if (ok) fprintf(f, "%.17g", v); else fputs("null", f); }
namespace part180 {
static void maybe(FILE* f, const char* text) {
    if (text) js(f,text); else fputs("null",f);
}
static void domain(FILE* f, bool seen, const Domain& d) {
    if (!seen) { fputs("null",f); return; }
    fprintf(f,"{\"kind\":%d,\"period\":",static_cast<int>(d.kind));
    emitNum(f,d.seconds(),d.period);
    fputs(",\"unit\":",f);
    maybe(f,d.ticks()?"ticks":!d.seconds()?nullptr:
          d.kind==1 && d.period==1.0?"seconds":d.kind==10?"samples":"periodic");
    fputc('}',f);
}
// 16: timedomain/MAP.md (b-e), mr::clockOf and host16_audio_scope.
// Do not borrow another project's map or reuse a previous request's replica.
static const char* usable(const Domain& d) {
    if (!d.known()) return "time_domain_not_decoded";
    if (!d.ticks()) return nullptr;
    const auto& t=tbr::tempo;
    if (!t.secondsOk || !t.snap || t.n>_countof(t.ev)) return "tempo_replica_unavailable";
    uintptr_t provider=0;
    static_assert(sizeof(provider)==sizeof(d.period),"tempo provider word");
    memcpy(&provider,&d.period,sizeof(provider));
    if (!host16_audio_scope::joinsTempoOwner(t.snap->track,provider)) return "tempo_provider_not_active_track";
    return nullptr;
}
struct Span { double start, end, zero, originTicks; };
static const char* timing(const Part& p, const TNode& n, Span& x) {
    if (!p.trackRead || !p.partRead) return "part_domains_unavailable";
    if (const char* why=usable(p.track)) return why;
    if (const char* why=usable(p.content)) return why;
    if (!n.geometry || n.g[1]<0) return "part_geometry_unavailable";
    x.start=p.track.toSeconds(n.g[0]);
    if (!std::isfinite(x.start)) return "part_start_not_finite";
    if (p.content.ticks()) {
        const double tick=p.track.toTick(n.g[0]);
        x.originTicks=tick-n.g[2];
        if (!std::isfinite(x.originTicks) || !std::isfinite(tick+n.g[1])) return "part_tick_range_not_finite";
        x.zero=tbr::toSeconds(x.originTicks);
        x.end=tbr::toSeconds(tick+n.g[1]);
    } else {
        x.zero=x.start-n.g[2]*p.content.period;
        x.end=x.start+n.g[1]*p.content.period;
    }
    return std::isfinite(x.zero) && std::isfinite(x.end-x.start) && x.end>=x.start ?
           nullptr : "part_span_unavailable";
}
static const char* childTiming(const Part& p,const Span& x,const Child& c,double& start,double& length) {
    if (!c.sourceRead) return "child_clip_duration_descriptor_unavailable";
    if (const char* why=usable(c.source)) return why;
    if (c.node.g[1]<0) return "child_negative_duration";
    // 15 readPartContents: these are coordinates in the Part context.
    // Convert through its own shifted origin once. No extra project-start
    // addition; the raw child length belongs to the clip descriptor.
    const double tick=x.originTicks+c.node.g[0];
    if (p.content.ticks() && !std::isfinite(tick)) return "child_tick_range_not_finite";
    start=p.content.ticks()?tbr::toSeconds(tick):x.zero+c.node.g[0]*p.content.period;
    if (!std::isfinite(start)) return "child_start_not_finite";
    if (c.source.ticks()) {
        const double at=p.content.ticks()?tick:Domain::wholeTick(tbr::toTick(start));
        if (!std::isfinite(at+c.node.g[1])) return "child_tick_range_not_finite";
        length=tbr::toSeconds(at+c.node.g[1])-start;
    } else length=c.node.g[1]*c.source.period;
    return std::isfinite(length) && length>=0 && std::isfinite(start+length) ?
           nullptr : "child_span_unavailable";
}
static void quality(FILE* f,const char* why) {
    fprintf(f,",\"timing_status\":\"%s\",\"timing_issue\":",why?"unavailable":"observed");
    maybe(f,why);
}
static void emitChild(FILE* f,const Part& p,const TNode& outer,const Span& x,const char* parentWhy,const Child& c) {
    const TNode& n=c.node; const auto& d=c.details;
    fprintf(f,"{\"event_ref\":\"%llx\",\"parent_event_ref\":\"%llx\",\"name\":",ref(n),ref(outer));
    emitName(f,n);
    fprintf(f,",\"explicit_name_truncated\":%s,\"muted\":%s,\"editable\":false,\"owner_matches_part\":true",
            jb(n.nameTruncated),jb(n.muted));
    fprintf(f,",\"native_start_raw\":%.17g,\"native_length_raw\":%.17g,\"native_offset_raw\":%.17g",
            n.g[0],n.g[1],n.g[2]);
    fputs(",\"source_clip\":",f); audio21::pointer(f,d.clip,d.clipKnown);
    fputs(",\"length_domain\":",f); domain(f,c.sourceRead,c.source);
    const bool gain=d.read && std::isfinite(d.gain) && d.gain>=0;
    fputs(",\"gain_native_linear\":",f); emitNum(f,gain,d.gain);
    fputs(",\"gain_db\":",f);
    if (gain && d.gain>0) emitNum(f,true,20.0*std::log10(static_cast<double>(d.gain)));
    else fputs("null",f);
    fprintf(f,",\"details_status\":\"%s\",\"clip_descriptor_refreshed\":false",
            !d.read?"unavailable":gain && d.clipKnown && n.nameOk && !n.nameTruncated?"observed":"partial");
    double start=0, length=0;
    const char* why=parentWhy?parentWhy:childTiming(p,x,c,start,length);
    quality(f,why);
    fputs(",\"unit\":",f); maybe(f,why?nullptr:"part_context");
    fputs(",\"native_start\":",f); emitNum(f,!why,start);
    fputs(",\"native_duration\":",f); emitNum(f,!why,length);
    fputc('}',f);
}
static void emit(FILE* f, const TNode& outer,unsigned i) {
    const Part& p=parts[i];
    fprintf(f,",\"part_observation_v1\":true,\"part_owner_matched\":%s,\"track_domain\":",jb(p.attached));
    domain(f,p.trackRead,p.track);
    fputs(",\"part_domain\":",f); domain(f,p.partRead,p.content);
    Span x{}; const char* why=timing(p,outer,x);
    quality(f,why);
    fputs(",\"project_start_seconds\":",f); emitNum(f,!why,x.start);
    fputs(",\"project_end_seconds\":",f); emitNum(f,!why,x.end);
    fputs(",\"project_duration_seconds\":",f); emitNum(f,!why,x.end-x.start);
    fputs(",\"part_zero_seconds\":",f); emitNum(f,!why,x.zero);
    fprintf(f,",\"contents_complete\":%s,\"contents_issue\":",jb(!p.issue));
    maybe(f,p.issue);
    if (p.issue) { fputs(",\"child_count\":null,\"children\":null",f); return; }
    fprintf(f,",\"child_count\":%u,\"children\":[",p.count);
    for (unsigned j=0;j<p.count;++j) {
        if (j) fputc(',',f);
        emitChild(f,p,outer,x,why,kids[p.start+j]);
    }
    fputc(']',f);
}
} // namespace part180


// ── R16-N12 (N3): census gaps of the element reads (audio events, markers) ──
// A read that lists "every X of the project" is complete only when no track position could hold an X that was not
// walked: an opaque node in a track list (unknown class: maybe a folder or a track holding X), a known track whose
// children were not enumerated (except exact known value containers, which do not hold tracks or clips), and
// -- for audio events -- an opaque node inside an element list (an element class this build does not know).
struct Gaps { unsigned opaqueTracks = 0, unwalkedTracks = 0, opaqueElements = 0; };
// Use only the class already captured during the two walks. The opaque
// number is per snapshot, never an owner identity. This distinction does
// not prove an empty collection. childrenWhy and childrenComplete stay raw.
static bool valueContainer302(const Snapshot& s, const TNode& x) {
    if (x.kind != Kind::Track || !x.childrenWhy || x.iterator || !x.opaqueVt299 ||
        x.childrenClass >= s.opaqueCount || x.childrenClass >= kMaxOpaqueClasses ||
        strcmp(x.childrenWhy,"container_class_not_an_element_list_on_build")) return false;
    const char* track = shortClass(x);
    const char* node = opaqueName(s, x.childrenClass);
    return (!strcmp(track,"MTempoTrackEvent") && !strcmp(node,".?AVMTempoTrackNode@Steinberg@@")) ||
           (!strcmp(track,"MSignatureTrackEvent") && !strcmp(node,".?AVMSignatureTrackNode@Steinberg@@")) ||
           (!strcmp(track,"MChordTrackEvent") && !strcmp(node,".?AVMChordTrackNode@Steinberg@@")) ||
           (!strcmp(track,"MTransposeTrackEvent") && !strcmp(node,".?AVMTransposeTrackNode@Steinberg@@"));
}
static Gaps censusGaps(bool audioOnly437=false) {
    Gaps g;
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        const TNode& x = nodeAt(S(), i);
        if (x.kind == Kind::Opaque) { if (x.trackSlot) ++g.opaqueTracks; else if (!audioOnly437 || !x.arrangerSection437) ++g.opaqueElements; continue; }
        if (x.kind != Kind::Track || !x.childrenWhy) continue;
        if (!valueContainer302(S(), x)) ++g.unwalkedTracks;
    }
    return g;
}
// complete + the named reasons (15 has no such member: 16 trailing; `two_complete_snapshots_stable` uses `complete`)
static bool emitCompleteness(FILE* f, const Gaps& g, bool elementsMatter) {
    const bool complete = !g.opaqueTracks && !g.unwalkedTracks && (!elementsMatter || !g.opaqueElements);
    fprintf(f, ",\"complete\":%s,\"incomplete_reasons\":[", jb(complete));
    bool comma = false;
    auto reason = [&](const char* why) { fprintf(f, "%s\"%s\"", comma ? "," : "", why); comma = true; };
    if (g.opaqueTracks) reason("opaque_class_in_track_list_children_not_walked");
    if (g.unwalkedTracks) reason("track_children_container_not_an_element_list_on_build");
    if (elementsMatter && g.opaqueElements) reason("opaque_class_in_element_list");
    fprintf(f, "],\"census_gaps\":{\"opaque_track_list_nodes\":%u,\"tracks_children_not_walked\":%u,\"opaque_element_list_nodes\":%u}", g.opaqueTracks, g.unwalkedTracks, g.opaqueElements);
    return complete;
}

// ── R16-N12: seconds columns, "confirmed bit-equal or refuse per column" (host16/host16_seconds_domain.hpp) ──
namespace sd = host16_seconds_domain;
static sd::Domains domains() {
#ifdef HOST16_SECONDS_DOMAIN_TEST
    return HOST16_SECONDS_DOMAIN_TEST();   // offline harness: a row flipped as the next change set would flip it
#else
    return sd::kDomains;
#endif
}
struct SecondsColumn { bool on = false; sd::RawDomain domain = sd::RawDomain::Unconfirmed; const char* source = nullptr; const char* why = nullptr; };
// the time base is read (its own guard, as read_midi_parts) only when a confirmed column needs the tempo map
static void timeBaseFor(bool needed, uintptr_t activeRoot) {
    tbr::resetTimeBase();
    if (!needed) return;
    auto body = [&] { NativeRegionCacheScope regions; tbr::readTimeBase(activeRoot); };
    if (!H16_GUARD(body, "host16_timebase_read")) tbr::markFault();
}
static SecondsColumn startColumn(sd::RawDomain d, const char* domainWhy) {
    SecondsColumn c; c.domain = d;
    if (d == sd::RawDomain::Unconfirmed) { c.why = domainWhy; return c; }
    if (d == sd::RawDomain::ProjectSeconds) { c.on = true; c.source = "stored_value_is_project_seconds"; return c; }
    if (!tbr::tempo.secondsOk) { c.why = tbr::tempo.secondsWhy ? tbr::tempo.secondsWhy : "tempo_map_unavailable"; return c; }
    c.on = true; c.source = tbr::tempo.secondsSource; return c;
}
// an end column needs its start column and a length stored in the SAME confirmed domain
static SecondsColumn endColumn(const SecondsColumn& start, sd::RawDomain length) {
    SecondsColumn c = start;
    if (!start.on) return c;
    if (length != start.domain) { c.on = false; c.source = nullptr; c.why = sd::kWhyLengthDomain; }
    return c;
}
static double secondsOf(sd::RawDomain d, double raw) { return d == sd::RawDomain::ProjectSeconds ? raw : tbr::toSeconds(raw); }
static void emitColumn(FILE* f, const char* name, const SecondsColumn& c, bool comma) {
    fprintf(f, "%s\"%s\":{\"served\":%s,\"source\":", comma ? "," : "", name, jb(c.on)); js(f, c.source);
    fputs(",\"unavailable_why\":", f); js(f, c.on ? nullptr : c.why); fputc('}', f);
}
}  // namespace tr
static void opAudioEventsAll(FILE* f, const char* op) {
    using namespace tr;
    LARGE_INTEGER h0{}, hf{}; QueryPerformanceFrequency(&hf); QueryPerformanceCounter(&h0);
    auto ms = [&] { LARGE_INTEGER t{}; QueryPerformanceCounter(&t); return hf.QuadPart ? double(t.QuadPart - h0.QuadPart) * 1000.0 / double(hf.QuadPart) : 0.0; };
    const size_t n = host_profile::operationNameLength(op);
    const char* arg = op[n] == ':' ? op + n + 1 : nullptr;
    Run r; static AllOptions o; o = AllOptions{};
    if (!parseScope(arg, r) || !parseAll(arg, o)) return trControlError(f, "explicit_current_pid_and_root_required_options_offset_limit_track_from_s_to_s_fields");
    // R16-N12: seconds per column (host16_seconds_domain.hpp); from_s / to_s only while both audio columns can be served
    const sd::Domains dom = domains();
    if (o.seconds && (dom.audioEventStart == sd::RawDomain::Unconfirmed || dom.audioEventLength != dom.audioEventStart)) return trControlError(f, "from_s_to_s_need_project_seconds_unavailable_on_build");
    if (o.offset > 0 && !o.hasExpected) {   // 15 build 46: a later page needs the first page's capture token
        fprintf(f, "\"ok\":false,\"read_only\":true,\"error\":\"later_page_requires_expected_capture_from_offset_0_page\",\"offset\":%llu,\"paging_note\":\"send expected_capture=<capture_token of the offset-0 page> with every later page\",\"elapsed_ms\":%.3f}", o.offset, ms());
        return;
    }
    r.details=o.details; r.partTrack=o.track;
    if (!run(f, r, "expected_active_root_mismatch_no_audio_read", "audio_events_between_snapshots")) return;
    if (const char* why = treeError(r)) return trControlError(f, !strcmp(why, "track_hierarchy_changed") ? "stable_typed_audio_snapshots_required" : why);
    timeBaseFor(dom.audioEventStart == sd::RawDomain::ProjectTicks480 || (o.details && part180::usesTempo), r.activeRoot);
    const SecondsColumn startCol = startColumn(dom.audioEventStart, sd::kWhyAudioDomain), endCol = endColumn(startCol, dom.audioEventLength);
    if (o.seconds && !(startCol.on && endCol.on)) return trControlError(f, "from_s_to_s_need_project_seconds_unavailable_on_build");
    if (startCol.on && startCol.domain==sd::RawDomain::ProjectTicks480 && (!tbr::tempo.secondsOk || tbr::tempo.n>_countof(tbr::tempo.ev))) return trControlError(f,"audio_time_base_unavailable");
    if (state.scopeEpoch!=r.epoch) return trControlError(f,"active_project_changed");
    const unsigned long long token = captureToken(o,r.activeRoot,dom,startCol.on,endCol.on);
    if (o.hasExpected && token != o.expected) {
        fprintf(f, "\"ok\":false,\"read_only\":true,\"error\":\"project_changed_between_pages_restart_at_offset_0\",\"expected_capture\":\"%llx\",\"capture_token\":\"%llx\",\"elapsed_ms\":%.3f}", o.expected, token, ms());
        return;
    }
    // = 15: a row overlaps [from_s, to_s) by project seconds (formalEnd > from && parentStart < to)
    auto startSec = [&](const TNode& x) { return secondsOf(startCol.domain, x.g[0]); };
    auto endSec = [&](const TNode& x) { return secondsOf(startCol.domain, x.g[0] + x.g[1]); };
    auto matches = [&](const TNode& x) { return (!o.track || parentRef(x) == o.track) && (!o.seconds || (x.geometry && endSec(x) > o.from && startSec(x) < o.to)); };
    unsigned long long audio = 0, midi = 0, matching = 0, returned = 0;
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        const TNode& x = nodeAt(S(), i);
        if (isElem(x, tp::Elem::MidiPart)) ++midi;
        if (!isElem(x, tp::Elem::AudioEvent)) continue;
        ++audio;
        if (x.geometry && ((startCol.on && !std::isfinite(startSec(x))) ||
            (endCol.on && (!std::isfinite(endSec(x)) || endSec(x)<startSec(x)))))
            return trControlError(f,"audio_event_time_geometry_invalid");
        if (o.seconds && !x.geometry) return trControlError(f, "audio_event_stored_geometry_unreadable_for_from_s_to_s");
        if (matches(x)) ++matching;
    }
    const Gaps gaps = censusGaps(true);
    const bool complete = !gaps.opaqueTracks && !gaps.unwalkedTracks && !gaps.opaqueElements;
    const unsigned long long first = o.offset < matching ? o.offset : matching;
    const unsigned long long last = o.limit < matching-first ? first + o.limit : matching;
    // R16-N12 (N3): two snapshots are taken for every page; "complete" also needs a census without gaps (named below)
    fprintf(f, "\"ok\":true,\"read_only\":true,\"two_complete_snapshots_stable\":%s,\"capture_token\":\"%llx\",\"capture_matches_expected\":%s,\"audio_events\":[",
            jb(r.stable && complete), token, o.hasExpected ? "true" : "null");
    unsigned long long k = 0;
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        const TNode& x = nodeAt(S(), i);
        if (!isElem(x, tp::Elem::AudioEvent) || !matches(x)) continue;
        if (k++ < first || k > last) continue;
        fprintf(f, "%s{\"parent_event_ref\":\"%llx\"", returned++ ? "," : "", parentRef(x));
        if (o.geometry) {
            fprintf(f, ",\"geometry\":{\"event_id\":\"%llx\",\"name\":null,\"event_path\":", ref(x)); emitPath(f, x);
            fputs(",\"state_token\":null", f);
            if (o.details) audio21::links(f,i); else fputs(",\"source_clip\":null,\"auxiliary_model\":null", f);
            fputs(",\"source_sample_rate\":null,\"native_start_parent_domain\":", f); emitNum(f, x.geometry, x.g[0]);
            fputs(",\"native_length_raw\":", f); emitNum(f, x.geometry, x.g[1]);
            fputs(",\"native_offset_raw\":", f); emitNum(f, x.geometry, x.g[2]);
            fputs(",\"source_duration_descriptor_kind\":null,\"native_length_sample_domain\":null,\"native_offset_sample_domain\":null,\"project_start_seconds\":", f);
            emitNum(f, x.geometry && startCol.on, x.geometry && startCol.on ? startSec(x) : 0);
            fputs(",\"project_end_seconds\":", f);
            emitNum(f, x.geometry && endCol.on, x.geometry && endCol.on ? endSec(x) : 0);
            fprintf(f, ",\"complete_known_payload\":false,\"geometry_read_eligible\":false,\"Move_source_units_eligible\":false,\"Trim_source_units_eligible\":false,\"write_editability_and_history_require_fresh_checks\":true,"
                       "\"PCM_or_source_file_hash_verified\":false,\"integer_sample_alignment_verified\":false,\"duration_unit_scope\":null,\"offset_unit_scope\":null,\"sample_unit_scope\":null,"
                       "\"cross_object_payload16_identity_required\":null,\"each_descriptor_owning_frame_stability_required\":true,\"dynamic_source_Move_supported\":false,\"dynamic_source_Trim_supported\":false,"
                       "\"stretch_or_MusicalMode_unequal_duration_child_units_supported\":false,\"Move_preserves_raw_length_offset_without_unit_conversion\":null,\"source_unit_observation\":null,\"muted\":%s,\"layer\":null", jb(x.muted));
            if (o.details) {
                audio21::extra(f,i,x.geometry && startCol.on,x.geometry && endCol.on);
                fputs(",\"explicit_name\":",f); emitName(f,x);
                fprintf(f,",\"explicit_name_truncated\":%s",jb(x.nameTruncated));
            }
            fputc('}',f);
        }
        if (o.fades) fprintf(f, ",\"fades\":{\"event_ref\":\"%llx\",\"state_token\":null,\"crossfade_linked\":null,\"fade_in_seconds\":null,\"fade_in_curve_shape\":null,\"fade_out_seconds\":null,\"fade_out_curve_shape\":null}", ref(x));
        fputc('}', f);
    }
    fprintf(f, "],\"observed_Audio_events\":%llu,\"observed_MIDI_Parts\":%llu,\"matching_rows\":%llu,\"offset\":%llu,\"returned\":%llu,\"next_offset\":", audio, midi, matching, first, returned);
    if (last < matching) fprintf(f, "%llu,", last); else fputs("null,", f);
    fprintf(f, "\"elapsed_ms\":%.3f,\"capture_diagnostics\":{\"lite\":false,\"graph_capture_ms\":[%.3f,%.3f],\"audio_read_ms\":null,\"midi_content_ms\":null,\"nodes\":%u,\"audio_events_read\":%llu,"
               "\"audio_events_identity_only\":0,\"midi_parts\":%llu,\"first\":null}", ms(), snaps[0].ms, snaps[1].ms, S().count, audio, midi);
    // 16 trailing members: the audio parts (stored values of the pinned part getters), the same track filter, not paged
    fputs(",\"audio_parts\":[", f); bool comma = false;
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        const TNode& x = nodeAt(S(), i);
        if (!isElem(x, tp::Elem::AudioPart) || (o.track && parentRef(x) != o.track)) continue;
        fprintf(f, "%s{\"event_ref\":\"%llx\",\"parent_event_ref\":\"%llx\",\"event_path\":", comma ? "," : "", ref(x), parentRef(x)); comma = true;
        emitPath(f, x); fputs(",\"name\":", f); emitName(f, x);
        fputs(",\"native_start_raw\":", f); emitNum(f, x.geometry, x.g[0]); fputs(",\"native_length_raw\":", f); emitNum(f, x.geometry, x.g[1]);
        fputs(",\"native_offset_raw\":", f); emitNum(f, x.geometry, x.g[2]); fprintf(f, ",\"muted\":%s,\"inner_events\":null", jb(x.muted));
        if (o.details) part180::emit(f, x, i);
        fputc('}', f);
    }
    fputc(']', f);
    emitCompleteness(f, gaps, true);
    fputs(",\"seconds_columns\":{", f); emitColumn(f, "project_start_seconds", startCol, false); emitColumn(f, "project_end_seconds", endCol, true); fputc('}', f);
    if (startCol.domain == sd::RawDomain::ProjectTicks480) { fputs(",\"time_base_replica\":", f); tbr::emitReplicaSummary(f); }
    fprintf(f, ",\"memory_only\":true,\"host_calls_this_request\":%llu,\"host_writes\":0,\"host_verified_on_build\":false,\"raw_value_getters\":{\"audio_event\":\"slots 27/29/31 = +0x60/+0x68/+0x70\",\"audio_part\":\"slots 27/29/31 = +0x48/+0x50/+0x40\",\"muted\":\"slot 43 = (+0x30 >> 1) & 1\"},"
               "\"unavailable_on_build\":[\"name\",\"state_token\",%s\"source_sample_rate\",\"source_duration_descriptor_kind\",\"native_length_sample_domain\",\"native_offset_sample_domain\",",
            state.hostCalls - r.callsBefore, o.details ? "" : "\"source_clip\",\"auxiliary_model\",");
    if (!startCol.on) fputs("\"project_start_seconds\",", f);
    if (!endCol.on) fputs("\"project_end_seconds\",", f);
    fputs("\"unit_scopes\",\"layer\",\"fades\",\"crossfade_linked\",", f);
    if (!(startCol.on && endCol.on)) fputs("\"from_s_to_s\",", f);
    if (o.details) fputs("\"audio_part_verified_time\",\"audio_part_child_geometry_and_fades\"]}", f);
    else fputs("\"audio_part_inner_events\",\"audio_part_unit\"]}", f);
}

// inspect_marker_tracks on 16 (level 0, memory): every marker track of the tree (any depth) with its markers.
static void opMarkerTracks(FILE* f, const char* op) {
    using namespace tr;
    const size_t n = host_profile::operationNameLength(op);
    const char* arg = op[n] == ':' ? op + n + 1 : nullptr;
    Run r;
    if (!parseScope(arg, r) || *arg) return trControlError(f, "explicit_current_PID_and_project_root_required");
    r.readMarkerDomain = true;
    if (!run(f, r, "active_project_and_qualified_marker_binary_required", "marker_tracks_between_snapshots")) return;
    if (const char* why = treeError(r)) return trControlError(f, !strcmp(why, "track_hierarchy_changed") || !strcmp(why, "active_project_changed") ? "complete_stable_project_marker_frame_required" : why);
    // 15 refuses the whole frame when a marker track holds anything but markers, or a marker's text is unreadable
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        const TNode& x = nodeAt(S(), i);
        if (x.parent < 0 || nodeAt(S(), parentIndex(x)).kind != Kind::Track || strcmp(tp::kTrackClasses[nodeAt(S(), parentIndex(x)).cls].shortName, "MMarkerTrackEvent")) continue;
        if (!isElem(x, tp::Elem::Marker) && !isElem(x, tp::Elem::RangeMarker)) return trControlError(f, "marker_track_element_class_not_a_marker");
        if (!x.nameOk || !x.geometry) return trControlError(f, x.nameOk ? "marker_position_unreadable" : "marker_text_unreadable");
    }
    // P200. R15-L12 gamma and cluster199a: musical MListNode only. Domain 1, 10,
    // 0x11 etc. remain raw. Never infer a second track's clock from this one.
    const auto markerTrack = [](const TNode& n) {
        return n.kind == Kind::Track && !strcmp(tp::kTrackClasses[n.cls].shortName, "MMarkerTrackEvent");
    };
    const auto markerClock = [](unsigned i) -> int32_t {
        const auto a = nodeAt(snaps[0], i).markerDomain, b = nodeAt(snaps[1], i).markerDomain;
        return a == b ? a : -1;
    };
    bool anyTicks = false, rawTrack = false;
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) if (markerTrack(nodeAt(S(), i))) {
        if (markerClock(i) == 0) anyTicks = true; else rawTrack = true;
    }
    timeBaseFor(anyTicks, r.activeRoot);
    if (anyTicks && tbr::tempo.secondsOk && tbr::tempo.n > _countof(tbr::tempo.ev))
        return trControlError(f, "marker_time_base_unavailable");
    const auto ticks = startColumn(sd::RawDomain::ProjectTicks480, sd::kWhyMarkerDomain);
    const auto unknown = startColumn(sd::RawDomain::Unconfirmed, sd::kWhyMarkerDomain);
    // Legacy global column flags mean "served for every track". On mixed frames
    // the per-track annotation remains authoritative for individual markers.
    const auto& startCol = anyTicks && !rawTrack ? ticks : unknown;
    const auto& endCol = startCol;
    fputs("\"ok\":true,\"read_only\":true,\"tracks\":[", f);
    bool comma = false;
    for (unsigned i = 0; i < S().count && i < kMaxNodes; ++i) {
        const TNode& t = nodeAt(S(), i);
        if (!markerTrack(t)) continue;
        const int32_t domain = markerClock(i);
        const auto& current = domain == 0 ? ticks : unknown;
        fprintf(f, "%s{\"track_ref\":\"%llx\",\"name\":", comma ? "," : "", ref(t)); comma = true;
        emitName(f, t);
        fputs(",\"markers\":[", f);
        unsigned index = 0;
        for (unsigned j = i + 1; j < S().count && j < kMaxNodes; ++j) {
            const TNode& m = nodeAt(S(), j);
            if (m.parent != static_cast<int>(i)) continue;
            const bool cycle = isElem(m, tp::Elem::RangeMarker);
            fprintf(f, "%s{\"marker_id\":%d,\"index\":%u,\"event_ref\":\"%llx\",\"type\":\"%s\",\"start_seconds\":", index ? "," : "", m.markerId, index, ref(m), cycle ? "cycle" : "position");
            const double start = current.on ? secondsOf(current.domain, m.g[0]) : 0;
            emitNum(f, current.on && std::isfinite(start), start);
            fputs(",\"end_seconds\":", f);
            const double endTick = cycle ? m.g[0] + m.g[1] : 0;
            const bool hasEnd = cycle && std::isfinite(endTick);
            // Convert the endpoint through the tempo map, never convert a duration at the start BPM.
            const double end = hasEnd && current.on ? start + (secondsOf(current.domain, endTick) - start) : 0;
            emitNum(f, hasEnd && current.on && std::isfinite(end), end);
            fputs(",\"name\":", f);
            ++index;
            emitName(f, m); fputs(",\"description\":", f); emitName(f, m);
            if (domain == 0) {
                fprintf(f, ",\"project_tick\":%.17g", m.g[0]);
                if (hasEnd) fprintf(f, ",\"project_end_tick\":%.17g", endTick);
            }
            fprintf(f, ",\"native_start_raw\":%.17g,\"native_length_raw\":", m.g[0]);
            if (cycle) fprintf(f, "%.17g}", m.g[1]); else fputs("null}", f);
        }
        fputs("],\"marker_time_base\":{\"domain_type\":", f);
        if (domain >= 0) fprintf(f, "%d", domain); else fputs("null", f);
        fputs(",\"unit\":", f); js(f, domain == 0 ? "project_ticks_480" : nullptr);
        fputs(",\"source\":\"MListNode.Domain.Type\",\"seconds_served\":", f); fputs(jb(current.on), f);
        fputs(",\"unavailable_why\":", f); js(f, current.on ? nullptr : current.why);
        fputs("}}", f);
    }
    fputs("],\"transport_changed\":false,\"selection_changed\":false", f);
    emitCompleteness(f, censusGaps(), false);   // R16-N12 (N3): a marker track behind an opaque / unwalked track position is not listed
    fputs(",\"seconds_columns\":{", f); emitColumn(f, "start_seconds", startCol, false); emitColumn(f, "end_seconds", endCol, true); fputc('}', f);
    if (anyTicks) { fputs(",\"time_base_replica\":", f); tbr::emitReplicaSummary(f); }
    fprintf(f, ",\"memory_only\":true,\"host_calls_this_request\":%llu,\"host_writes\":0,\"host_verified_on_build\":false,"
               "\"raw_value_getters\":{\"start\":\"primary slot 27 = +0x50\",\"length\":\"MRangeMarkerEvent primary slot 29 = +0x80 (15 end = start + this length, converted)\",\"marker_id\":\"@0x40 slot 3 = +0x70\",\"text\":\"primary slot 55 = embedded FString +0x58\"},"
               "\"unavailable_on_build\":[", state.hostCalls - r.callsBefore);
    if (!startCol.on) fputs("\"start_seconds\",", f);
    if (!endCol.on) fputs("\"end_seconds\",", f);
    fputs("\"history_unchanged\"]}", f);
}
