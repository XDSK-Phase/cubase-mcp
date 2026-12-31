#pragma once
// P5. Included in wr after resolveAll. The tracks walk supplies parent/child
// identities (including nested tracks); P1 supplies the validated full event
// walk, content snapshot, note attributes, SysEx, curves and expression.
namespace pm = host16_parts_core;
static_assert(kPartMax == pm::kTargets, "target indexing agrees with the request parser");

static bool asideInScan = false;            // only the scans of the part engine and its controls leave the receipt's own offset and length aside
static const char* stretchSeen(uintptr_t obj, const mr::DirPart& dp, unsigned count, unsigned scoreCount304);   // host16_part_geometry16_ops.inc
static bool geometryAside(uintptr_t obj);   // host16_part_geometry16_ops.inc
static const char* beginPartContent() {
    QueryPerformanceFrequency(&mr::freq); QueryPerformanceCounter(&mr::t0);
    mr::verdictCount = 0; mr::identityMismatch = false; mr::identityWhy = nullptr;
    mr::lyricOn = mr::strumOn = mr::wantStrum = false;
    if (!mr::pinsOk()) { mr::identityMismatch = true; return mr::pinFailure ? mr::pinFailure : "midi_read_pins_unavailable"; }
    return nullptr;
}

// All host reads must be made under H16_GUARD. Geometry on the track side is
// [start,length,offset]. P1 compares all three with the actual event again.
static const char* concretePart(uintptr_t obj, uintptr_t track, const double* geometry, mr::DirPart& dp, pm::Item& item,
                                bool details = false, bool withStart = false, mr::ScoreView301* inventory304 = nullptr) {
    uintptr_t owner = 0;
    dp.pe = obj;
    if (!mr::isPartEvent(obj) || !rdv(track + mr::kTrackPartList, dp.list) || !mr::heapObject(dp.list) ||
        !mr::vtIs(dp.list, 0, mr::kListNodeVt, mr::kListNodeClass, 0) || !rdv(obj + mr::kOwner, owner) || owner != dp.list ||
        !rdv(obj + mr::kPeData, dp.data) || !dp.data) return "midi_part_owner_or_data_unavailable";
    dp.start = geometry[0]; dp.length = geometry[1]; dp.offset = geometry[2]; dp.geometry = true;
    mr::rowCount = mr::lyricRowCount = 0;
    mr::beginDetails(details);
    mr::PartRead pr{}; pr.id = obj + ttp::kGeneric;
    mr::readEvents(pr, dp, 0, {}, nullptr, inventory304);
    if (mr::identityMismatch) return mr::identityWhy ? mr::identityWhy : "midi_read_identity_mismatch";
    if (pr.error) return pr.error;
    if (pr.count != mr::rowCount) return "midi_part_incomplete";
    if (pr.siblings303.count != pr.lyrics + pr.nonLyric302) return "score_event_frame_incomplete";
    uintptr_t list2 = 0, owner2 = 0;
    if (!rdv(track + mr::kTrackPartList, list2) || !rdv(obj + mr::kOwner, owner2) || owner2 != owner || list2 != owner)
        return "midi_part_owner_changed_during_read";
    item.id = pr.id; item.track = track; item.data = dp.data;
    // Stored count is also the deletion content check. Keep MIDI array
    // indexing separate, including when the Part has only score objects.
    item.count = pr.count + pr.siblings303.count;
    // W11 compares the project start separately (tree + context getter);
    // exclude only that one number for moves. No requested value is inserted.
    if (const char* why = mr::contentToken(pr.id, dp.data, withStart ? dp.start : 0.0, geometryAside(obj) ? 0.0 : dp.offset, geometryAside(obj) ? 0.0 : dp.length, mr::midiRows(), pr.count, item.music)) return why;
    pr.siblings303.bind(item.music);
    return stretchSeen(obj, dp, pr.count, pr.siblings303.count);
}
static const char* scanPartMusic(pm::Music& out, const uintptr_t* ids, unsigned n, bool include, pm::Goal goal) {
    const tr::Snapshot& s = tr::snaps[1]; // just returned by readTree (two matching walks)
    if (!s.count || s.count > tr::kMaxNodes || !n || n > kPartMax) return "midi_tree_or_target_count_unavailable";
    if (const char* why = beginPartContent()) return why;
    mr::ScoreView301 inventory304{};
    inventory304.siblings303 = true;
    for (unsigned i = 1; i < s.count; ++i) {
        const tr::TNode& node = tr::nodeAt(s, i);
        if (node.kind != tr::Kind::Element || node.cls < 0 || ttp::kElementClasses[node.cls].elem != ttp::Elem::MidiPart) continue;
        if (!node.geometry || node.parent < 0 || tr::parentIndex(node) >= i) return "midi_part_parent_or_geometry_unavailable";
        const tr::TNode& track = tr::nodeAt(s, tr::parentIndex(node));
        if (track.kind != tr::Kind::Track || track.cls < 0) return "midi_part_parent_not_a_validated_track";
        mr::DirPart dp{}; pm::Item item{};
        if (const char* why = concretePart(node.obj, track.obj, node.g, dp, item, false, false, &inventory304)) return why;
        if (const char* why = pm::append(out, item, ids, n, include, goal)) return why;
    }
    return pm::finish(out, n, goal);
}
static const char* guardedPartMusic(pm::Music& out, const uintptr_t* ids, unsigned n, bool include, bool removed = false) {
    rc::resetInPlace(out);
    const char* why = nullptr;
    auto read = [&] {
        NativeRegionCacheScope regions;
        why = scanPartMusic(out, ids, n, include, removed ? pm::Goal::Absent : pm::Goal::Present);
    };
    asideInScan = true; const bool scanned = H16_GUARD(read, "host16_parts_music"); asideInScan = false;
    if (!scanned) { out.complete = false; return "read_chain_guarded_read_fault"; }
    if (mr::identityMismatch) latch("midi_read", why ? why : "midi_read_identity_mismatch");
    return why;
}
static bool musicMatches(const pm::Music& old, const uintptr_t* ids, unsigned n, bool include = true, bool removed = false) {
    static pm::Music now;   // 20 KB: not on the stack of the serving thread (check_frames16.py, 16 KB); guardedPartMusic resets it
    return old.complete && !guardedPartMusic(now, ids, n, include, removed) && pm::same(old, now);
}
