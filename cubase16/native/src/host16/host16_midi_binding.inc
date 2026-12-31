#pragma once
// 16 only. A visible instance can have sibling parts that share the event list.
// Scope only these siblings, never unrelated events, note values or the current selection.
struct PartBinding {
    uintptr_t track = 0, list = 0, ownerList = 0;
    // Neighbours serve the O(1) callback check only. Unrelated, valid edits
    // outside the gesture must not invalidate a Part token.
    uintptr_t previous = 0, next = 0;
    int trackClass = -1;
    bool complete = false, visibleData = true;
    uint64_t members = 0, ownerPath = 0;   // target only; equality intentionally stays strict
    // Explicit Undo of a verified follow edit compares a set of owners. The
    // edit tokens, staged comparison and exact verification do not use it.
    uint64_t undoMembers=0, undoCheck=0;
    bool undoOwnersKnown=false;
    bool soleVisible444=false;
    bool sharedOwners298=false;   // read-side only; no change to identity, write, or Undo rules
    bool operator==(const PartBinding& b) const { return track == b.track && ownerList == b.ownerList && list == b.list && members == b.members && complete == b.complete && visibleData == b.visibleData; }
};
static bool snapshotBinding(const Directory& table, uintptr_t partId, uintptr_t data, PartBinding& out, bool forUndo=false) {
    out = {};
    if (!table.ok || table.torn || !data || !partId || table.partCount > kMaxDirParts || table.trackCount > kMaxTracks) return false;
    mc::Fnv h, owner; unsigned count = 0;
    h.add(table.partsComplete); h.add(table.trackListComplete); h.add(table.folderPresent); h.add(table.otherPresent);
    for (unsigned i = 0; i < table.partCount; ++i) {
        const DirPart& x = table.parts[i];
        if (!x.data) out.visibleData = false;
        if (x.data != data) continue;
        if (x.track >= table.trackCount || !x.pe || !x.list || !x.geometry) return false;
        const DirTrack& t = table.tracks[x.track];
        if (!t.node || !t.listed || !t.midi) return false;
        const bool target = x.pe + 0x20 == partId;
        // One fingerprint *per link*. Reordering the same siblings after a
        // save must not change the scope. Moving any one to a different list,
        // track or ancestor does, even when member IDs and count are unchanged.
        mc::Fnv link;
        if (forUndo) { link.add(x.pe); link.add(x.list); link.add(t.node); link.add(t.classPin); }
        if (target) {
            owner.add(partId); owner.add(x.list); owner.add(t.node); owner.add(t.classPin);
            owner.add(x.start); owner.add(x.offset); owner.add(x.length);
            if (out.track) return false;
            if (x.index>=t.partCount || i!=t.firstPart+x.index || (x.index && !i) ||
                (x.index+1<t.partCount && i+1>=table.partCount)) return false;
            out.track=t.node; out.ownerList=t.ownerList; out.list=x.list; out.trackClass=t.classPin;
            if (x.index) out.previous=table.parts[i-1].pe;
            if (x.index+1<t.partCount) out.next=table.parts[i+1].pe;
        }
        h.add(x.pe); h.add(x.list); h.add(t.node); h.add(t.classPin);
        // Bind each member to its actual owner path. No sibling ordinal,
        // unrelated note value or folder expansion state in the token.
        for (unsigned child = x.track;;) {
            const auto& row = table.tracks[child];
            h.add(row.ownerList); if (target) owner.add(row.ownerList);
            if (forUndo) link.add(row.ownerList);
            if (row.parent == kMaxTracks) break;
            if (row.parent >= child) return false;
            const auto& folder = table.tracks[row.parent];
            if (!folder.folder || folder.container != row.ownerList) return false;
            h.add(folder.node); h.add(folder.stackMidi); h.add(folder.group);
            if (forUndo) { link.add(folder.node); link.add(folder.stackMidi); link.add(folder.group); }
            if (target) { owner.add(folder.node); owner.add(folder.stackMidi); owner.add(folder.group); }
            child = row.parent;
        }
        if (forUndo) { out.undoMembers += link.h; out.undoCheck ^= link.h; }
        h.add(x.start); h.add(x.offset); h.add(x.length);
        ++count;
    }
    out.complete = count && out.visibleData && directoryCoversMidi(table);
    out.soleVisible444 = count==1;
    out.sharedOwners298 = out.complete && count > 1;
    h.add(out.visibleData); h.add(out.complete); h.add(count); out.members = h.h;
    if (out.track && out.list && count) out.ownerPath = owner.h;
    out.undoOwnersKnown = forUndo && out.complete && out.track && out.list;
    return out.track && out.list && count;
}
// Keep the P95 strict token byte-for-byte. Only a local, validated change to
// the peer set may refresh that token immediately before one native Submit.
static uint64_t boundToken(uint64_t content, const PartBinding& binding) {
    mc::Fnv h; h.add(content); h.add(state.scopeEpoch); h.add(binding.track); h.add(binding.list); h.add(binding.members);
    return h.h;
}
static uint64_t targetToken(const PartBinding& binding, const Clock16& clock, uint64_t content, bool portable=false) {
    if (!content || !binding.complete || !binding.ownerPath || clock.why || !scopeRoot()) return 0;
    mc::Fnv h; h.add(portable); h.add(state.scopeEpoch); h.add(scopeRoot()); h.add(binding.ownerPath);
    h.add(clock.track); h.add(clock.content); h.add(clock.periodic); h.add(clock.period);
    h.add(clock.zero); h.add(clock.origin); h.add(clock.start); h.add(clock.end);
    h.add(content);
    return h.h;
}
// Read evidence only, never accepted in place of expected_target or expected_part.
// Use the existing owner path, clock, root, epoch, and Part data observation.
// The caller has already walked the directory and the full event list once.
static void emitOwner298(FILE* f, const PartBinding& b, const Clock16& clock, uintptr_t data) {
    const uint64_t owner = targetToken(b, clock, 1u, true);
    if (!owner || !data) return;
    mc::Fnv storage;
    storage.add(owner); storage.add(data);
    emitSharedToken(f,"shared_owner_token",owner);
    emitSharedToken(f,"shared_stream_token",storage.h);
    fprintf(f,",\"shared_owner_multiple\":%s",jb(b.sharedOwners298));
}
static const char* bindPart(const Directory& table, uintptr_t partId, uintptr_t data, PartBinding& binding, uint64_t& token, bool forUndo=false) {
    if (!snapshotBinding(table,partId,data,binding,forUndo)) { token=0; return "midi_part_track_or_visible_shared_binding_unavailable"; }
    token=boundToken(token,binding);
    return nullptr;
}
