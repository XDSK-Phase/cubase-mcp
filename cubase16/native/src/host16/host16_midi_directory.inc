#pragma once
// Included inside mr. Preserve root ordinals. Append direct children in runs,
// breadth first, so no recursion, heap, second track-tree call or audio walk.
namespace mdp = host16_tracks;
namespace mds = host16_stack;
namespace mdt = host16_timebase_profile;
static_assert(kTrackPartList == mdp::kContainer && kListFirst == mdp::kListFirst &&
              kListLast == mdp::kListLast && kPrev == mdp::kPrev && kOwner == mdp::kOwner &&
              kNext == mdp::kNext && cg::kChildGenericInNode == mdp::kGeneric, "one track layout");
constexpr unsigned kDirMaxDepth = 64;
static bool directoryCoversMidi(const Directory& d) {
    return d.ok && !d.torn && d.trackListComplete && d.partsComplete && !d.otherPresent &&
           d.trackCount <= kMaxTracks && d.partCount <= kMaxDirParts;
}
// The table is per walk and bounded. Reject cycles and aliases across tracks,
// including two tracks claiming the same list, even when the list is empty.
static bool rememberDirObject(Directory& d, uintptr_t node) {
    if (!node) return false;
    constexpr unsigned size = 4 * kMaxTracks + 1;
    unsigned slot = static_cast<unsigned>((node >> 3) % size);
    for (unsigned probe = 0; probe < size; ++probe) {
        auto& at = d.seen[slot];
        if (!at) { at = node; return true; }
        if (at == node) return false;
        if (++slot == size) slot = 0;
    }
    return false;
}
static const mdp::TrackClass* dirClass(uintptr_t node) {
    uintptr_t primary = 0;
    if (!heapObject(node) || !rdv(node, primary)) return nullptr;
    for (const auto& c : mdp::kTrackClasses) if (primary == state.base + c.vt0)
        return vtIs(node, 0, c.vt0, c.rtti, 0) && vtIs(node, mdp::kGeneric, c.vt32, c.rtti, mdp::kGeneric) ? &c : nullptr;
    return nullptr;
}
static bool dirEdges(uintptr_t list, uintptr_t first, uintptr_t last) {
    uintptr_t a = 0, b = 0;
    return list && rdv(list + kListFirst, a) && a == first && rdv(list + kListLast, b) && b == last;
}
static bool dirLinks(uintptr_t node, uintptr_t owner, uintptr_t prev, uintptr_t next) {
    uintptr_t x = 0;
    return rdv(node + kOwner, x) && x == owner && rdv(node + kPrev, x) && x == prev &&
           rdv(node + kNext, x) && x == next;
}
static bool dirTrackList(uintptr_t list) {
    return heapObject(list) && vtIs(list, 0, mdp::kTrackListVt, mdp::kTrackListClass, 0);
}
// Only exempt known non-MIDI tracks with the actual typed container.
// A Device has Optional children. Never presume what an occupied list holds.
// For known audio/marker tracks check only the list header, never its events.
static bool dirNonMidi(const DirTrack& t) {
    if (!t.type) return false;
    const char* name = t.type->shortName;
    const uintptr_t c = t.container;
    const bool device = !strcmp(name, "MDeviceTrackEvent");
    const bool ruler = !strcmp(name, "MTimeScaleTrack");
    if (!c) return device || ruler;
    if (!heapObject(c)) return false;
    if (!strcmp(name, "MTempoTrackEvent")) return vtIs(c, 0, mdt::kTempoNodeVt, mdt::kTempoNode, 0);
    if (!strcmp(name, "MSignatureTrackEvent")) return vtIs(c, 0, mdt::kSigNodeVt, mdt::kSigNode, 0);
    if ((ruler || device) && vtIs(c, 0, mdp::kDataNodeVt, mdp::kDataNodeClass, 0)) return true;
    const bool chord444=!strcmp(name,"MChordTrackEvent");
    const bool trans444=!strcmp(name,"MTransposeTrackEvent");
    if (chord444 || trans444) {
        const auto* role444=chord444 ? ".?AVMChordTrackNode@Steinberg@@" : ".?AVMTransposeTrackNode@Steinberg@@";
        for (const auto& r:host16_observe::kClasses) {
            if (r.role!=host16_observe::Role::Container || r.thisOffset || strcmp(r.rttiClass,role444)) continue;
            if (!vtIs(c,0,r.vtableRva,r.rttiClass,0)) return false;
            if (trans444) return true;
            // P390: MChordTrackNode uses the MListNode first/last pair.
            uintptr_t first444=0,last444=0;
            return rdv(c+kListFirst,first444) && rdv(c+kListLast,last444) &&
                   ((!first444 && !last444) || (heapObject(first444) && heapObject(last444)));
        }
        return false;
    }
    const bool arranger444=!strcmp(name,"MPlayRangeTrackEvent") &&
        vtIs(t.node,424,0x42c4920,".?AVMPlayRangeTrackEvent@Steinberg@@",424);
    if (!device && !arranger444 && strcmp(name, "MAudioTrackEvent") && strcmp(name, "MMarkerTrackEvent")) return false;
    if (!vtIs(c, 0, mdp::kListNodeVt, mdp::kListNodeClass, 0)) return false;
    uintptr_t head = 0, tail = 0;
    return rdv(c + kListFirst, head) && rdv(c + kListLast, tail) &&
           ((!head && !tail) || (!device && head && tail));
}
static bool dirFolderFields(uintptr_t node, uintptr_t& midi, uintptr_t& group) {
    return vtIs(node, mds::kIFolderInPrimary, mds::kIFolderVtRva, mds::kFolderClass, mds::kIFolderInPrimary) &&
           rdv(node + mds::kStackMidiTrack, midi) && rdv(node + mds::kGroupTrack, group);
}
static bool appendDirChildren(Directory& d, unsigned parent) {
    auto& folder = d.tracks[parent];
    auto list = folder.container;
    uintptr_t at = 0, tail = 0, previous = 0;
    if (folder.depth >= kDirMaxDepth || !dirTrackList(list) ||
        !dirFolderFields(folder.node, folder.stackMidi, folder.group) ||
        !rdv(list + kListFirst, at) || !rdv(list + kListLast, tail) || (!at != !tail)) return false;
    // Publish a run only after its entire sibling chain checks out. Never
    // follow a stack/group pointer. It must be accounted for in that run.
    bool foundMidi = !folder.stackMidi, foundGroup = !folder.group;
    unsigned nextFree = d.trackCount;
    while (at) {
        if (nextFree >= kMaxTracks || !heapObject(at) || !rememberDirObject(d, at)) return false;
        uintptr_t prev = 0, owner = 0, next = 0, generic = 0;
        if (!rdv(at + kPrev, prev) || prev != previous || !rdv(at + kOwner, owner) || owner != list ||
            !rdv(at + kNext, next) || ((at == tail) != !next) || !rdv(at + mdp::kGeneric, generic)) return false;
        auto& child = d.tracks[nextFree++];
        rc::resetInPlace(child);
        child.node = at; child.entry = cg::childClassByGenericVtable(state.base, generic);
        child.parent = parent; child.depth = folder.depth + 1; child.ownerList = list;
        if (at == folder.stackMidi) {
            const auto* type = dirClass(at);
            if (!type || strcmp(type->shortName, mds::kStackMidiClass)) return false;
            foundMidi = true;
        }
        if (at == folder.group) foundGroup = true;
        previous = at; at = next;
    }
    if (!foundMidi || !foundGroup || previous != tail) return false;
    folder.firstChild = d.trackCount; folder.childCount = nextFree - d.trackCount;
    d.trackCount = nextFree;
    return true;
}
// Repeat only the bounded topology checks. This catches a changed child
// list, appended peer or a reparenting while event values were being read.
static bool dirSameRun(const Directory& d, uintptr_t list, unsigned first, unsigned count) {
    if (!dirTrackList(list) || first > d.trackCount || count > d.trackCount - first) return false;
    return dirEdges(list, count ? d.tracks[first].node : 0, count ? d.tracks[first + count - 1].node : 0);
}
static bool dirStillBound(const Directory& d) {
    uintptr_t list = 0;
    if (!rdv(d.rootPrimary + cg::kTrackListInRootPrimary, list) || list != d.rootList ||
        !dirSameRun(d, list, 0, d.rootCount)) return false;
    for (unsigned i = 0; i < d.trackCount; ++i) {
        const auto& t = d.tracks[i];
        const auto* parent = t.parent < i ? &d.tracks[t.parent] : nullptr;
        const unsigned first = parent ? parent->firstChild : 0, count = parent ? parent->childCount : d.rootCount;
        if (i < first || i - first >= count || !t.type || dirClass(t.node) != t.type ||
            !dirLinks(t.node, t.ownerList, i == first ? 0 : d.tracks[i-1].node,
                      i+1 == first+count ? 0 : d.tracks[i+1].node) ||
            !rdv(t.node + kTrackPartList, list) || list != t.container) return false;
        if (t.folder) {
            uintptr_t midi = 0, group = 0;
            if (!dirFolderFields(t.node, midi, group) || midi != t.stackMidi || group != t.group ||
                !dirSameRun(d, list, t.firstChild, t.childCount)) return false;
        } else if (t.midi) {
            const unsigned a = t.firstPart, b = a + t.partCount;
            if (!heapObject(list) || !vtIs(list, 0, kListNodeVt, kListNodeClass, 0) || b > d.partCount ||
                !dirEdges(list, a < b ? d.parts[a].pe : 0, a < b ? d.parts[b-1].pe : 0)) return false;
            for (unsigned j = a; j < b; ++j) {
                const auto& p = d.parts[j];
                if (p.list != list || !isPartEvent(p.pe) ||
                    !dirLinks(p.pe, list, j == a ? 0 : d.parts[j-1].pe, j+1 == b ? 0 : d.parts[j+1].pe)) return false;
            }
        } else if (!dirNonMidi(t)) return false;
    }
    return true;
}
static void readDirectory(Directory& d, Registry& g) {
    d.ok = false; d.error = "not_read"; d.latch = false; d.trackCount = 0; d.partCount = 0; d.parts.restart();
    d.trackListComplete = d.partsComplete = d.folderPresent = d.otherPresent = d.torn = false;
    obs::anchors.g = &g;
    obs::readAnchors(obs::anchors);
    if (!obs::anchors.ok) { d.error = obs::anchors.error; d.latch = obs::anchors.latch; return; }
    d.rootPrimary = obs::anchors.rootPrimary; d.rootList = obs::anchors.trackList;
    memset(d.seen, 0, sizeof(d.seen));
    d.trackListComplete = obs::anchors.trackListComplete && obs::anchors.trackCount <= kMaxTracks &&
                          dirTrackList(d.rootList) && rememberDirObject(d, d.rootList);
    for (unsigned i = 0; i < obs::anchors.trackCount && i < kMaxCensus && i < kMaxTracks; ++i) {
        DirTrack& t = d.tracks[i]; rc::resetInPlace(t);
        t.node = obs::anchors.tracks[i]; t.entry = obs::anchors.trackEntry[i]; t.ownerList = d.rootList;
        if (!rememberDirObject(d, t.node)) d.trackListComplete = false;
        ++d.trackCount;
    }
    d.rootCount = d.trackCount;
    bool allListed = true, checkedStack = false, stackOk = false;
    for (unsigned i = 0; i < d.trackCount; ++i) {
        auto& t = d.tracks[i];
        t.type = dirClass(t.node);
        if (!t.type || (t.entry && strcmp(t.type->rtti, t.entry->rttiClass)) ||
            !rdv(t.node + kTrackPartList, t.container)) { d.otherPresent = true; continue; }
        t.classPin = trackClassPin(t.node);
        t.folder = t.type->kids == mdp::Kids::TrackList && t.type->vt0 == mds::kFolderVt0Rva;
        t.midi = t.classPin >= 0 && t.entry && isMidiTrackClass(t.type->rtti);
        if (t.container && !rememberDirObject(d, t.container)) { d.trackListComplete = false; continue; }
        if (t.midi) {
            readTrackParts(d, i);
            if (!t.listed) allListed = false;
        } else if (t.folder) {
            d.folderPresent = true;
            if (!checkedStack) { checkedStack = true; stackOk = tr::stackPinsOk(); }
            if (!stackOk || !appendDirChildren(d, i)) d.trackListComplete = false;
        } else if (!dirNonMidi(t)) d.otherPresent = true;
    }
    d.partsComplete = allListed;
    d.ok = true; d.error = nullptr;
}
