// R18-B second pass (2026-12-22): the W12 family "structure" (w12_track_structure). Included by host16_tracks_write.inc
// inside namespace host16_read_chain::wr. Built and offline-tested; NOT host-verified. Default OFF: every write needs
// rung 12, reached only by the ladder (the W11 proof stepRung[11], a fresh report of this family's rows + the W2 aggregate
// rows, a single-use nonce) and the W2 acquisition data flag.
//
//   reorder_project_tracks:<scope>:track_refs=<hex>[|<hex>...][:before_ref=<hex>]                     W12
//   move_tracks_to_folder:<scope>:track_refs=<hex>[|<hex>...]:folder_ref=<hex|0>[:before_ref=<hex>]     W12
//   retain_project_track_move / acknowledge_unverified_project_track_move:<scope>:mutation_request_id=<n>[:acknowledge_unknown_effect=1]   (no call)
//   undo_project_track_move:<scope>:mutation_request_id=<n>                                             W12 (Edit|Undo, host native)
//
// The 15 route (p0_track_move_operation.inc): the same grammar, the same plan (positionPlan: destination = the folder /
// root for a move, the first track's parent for a reorder; the before anchor a child of the destination; no selected
// ancestor; no track into its own subtree; one step per track whose parent or index changes), the same no-op, ONE
// destination context, the edit aggregate in mode 0, per step the owner check then PProjectEdit@16 slot 8
// StageMove(edit, context, track generic, index) (0x2723db0, 15 0x3184060: a NEW MMoveTrackCommand appended to the
// macro), the precommit re-read (tree + history unchanged), ONE Submit with our label = ONE history entry, the readback
// (the expected tree exactly), the 15 receipt (retain / Edit|Undo / acknowledge).
//
// 15 -> 16 differences (named; the two 15 helpers whose 16 counterparts are MEDIUM are never called):
//  - the destination context: 15 took the folder's context through the parent's generic slot 3 and checked it with
//    MEditContext slot 3 (0x2732380 on 16, MEDIUM). 16 takes it through the W2 route MRoot@152 slot 16 (w.root.context,
//    null = the root, else the folder's generic: the W9 rename's parent route) and checks it in memory: MEditContext
//    primary class, event +0x28 = the destination, owner +0x30 = the destination's child list (StageMove moves into
//    exactly that owner: context slot 26).
//  - P302. An explicit folder move uses the host's own device-folder
//    classification for ambiguous root folders. It does not depend on
//    a name, creation entry, saved session, or a caller-supplied decision.
//    Stack / linked-Group and independent device qualifications stay separate.
//  - exact independent tracks also include the non-device kinds in the 15 move table.
//    Device roles (Group, FX and VCA) and a folder's internal Group are separate from these tracks.
//  - the owner check: 15 called slot 75 on the track; 16 reads it ([track+0x38], the same single load) = [parent+0x58].
namespace tsp = host16::tracks_structure_profile;
namespace tsf = host16::tracks_structure_profile::facts;
static const GateTable kStructureTable = {tsp::kStructureTargets, tsp::kStructureTargetCount, tsp::kStructureBodies, tsp::kStructureBodyCount};
using StageMoveFn = int32_t (*)(void*, void*, void*, int32_t);
constexpr unsigned kMoveMax = 16;          // track refs per request (15: unbounded vector; 16: static frames)
constexpr unsigned kMoveBudget = 26;       // lookup + context + setMode + StageMove x16 + Submit + context / aggregate release (+ spare)

struct MoveRequest { unsigned pid; unsigned long long root; unsigned n; uintptr_t refs[kMoveMax]; uintptr_t folder, before; bool hasFolder; };
static bool moveRef(const char* s, size_t n, uintptr_t& out) {   // 15 reference(): from_chars base 16, canonical (no leading 0 unless "0")
    out = 0;
    if (!n || n > 16 || (n > 1 && s[0] == '0')) return false;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i]; unsigned v = 0;
        if (c >= '0' && c <= '9') v = static_cast<unsigned>(c - '0'); else if (c >= 'a' && c <= 'f') v = static_cast<unsigned>(c - 'a' + 10); else if (c >= 'A' && c <= 'F') v = static_cast<unsigned>(c - 'A' + 10); else return false;
        out = (out << 4) | v;
    }
    return true;
}
static bool parseMove(const char* wire, MoveRequest& r, bool move) {
    rc::resetInPlace(r);
    if (!twc::parseScope(wire, r.pid, r.root)) return false;
    static const char kTracks[] = "track_refs=", kFolder[] = ":folder_ref=", kBefore[] = ":before_ref=";
    if (strncmp(wire, kTracks, sizeof(kTracks) - 1)) return false;
    const char* p = wire + sizeof(kTracks) - 1;
    for (;;) {
        size_t k = 0; while (p[k] && p[k] != '|' && p[k] != ':') ++k;
        uintptr_t ref = 0;
        if (!moveRef(p, k, ref) || !ref || r.n >= kMoveMax) return false;
        for (unsigned i = 0; i < r.n; ++i) if (r.refs[i] == ref) return false;   // unique
        r.refs[r.n++] = ref; p += k;
        if (*p != '|') break;
        ++p;
    }
    if (move) {
        if (strncmp(p, kFolder, sizeof(kFolder) - 1)) return false;
        p += sizeof(kFolder) - 1;
        size_t k = 0; while (p[k] && p[k] != ':') ++k;
        if (!moveRef(p, k, r.folder)) return false;   // 0 = the root
        r.hasFolder = true; p += k;
    }
    if (!*p) return true;
    if (strncmp(p, kBefore, sizeof(kBefore) - 1)) return false;
    p += sizeof(kBefore) - 1;
    return moveRef(p, strlen(p), r.before) && r.before;
}
static void moveLabel(wchar_t* out, size_t cap, unsigned long pid, unsigned long long request) { swprintf_s(out, cap, L"Codex16 move tracks %lu %llu", pid, request); }

// ── the plan (15 positionPlan) on the projection ──
static Proj sBefore, sAfter;   // static (~0.6 MB each): this family's before / after frames
struct MoveList { uintptr_t parent; unsigned n; uint32_t idx[tr::kMaxPerList]; };
static MoveList mlists[kMoveMax + 1];   // static: the child lists the plan touches (each source parent + the destination)
static unsigned mlistCount;
static int32_t pParent[tr::kMaxNodes];  // static: projection index of each node's parent (-1 for the root)
struct MoveStep { uintptr_t track; int32_t index; uintptr_t sourceList; };
struct DeviceMove299 {
    struct Row { uintptr_t track, data, iface, primary; int role; };
    Row rows[kMoveMax]; unsigned count;
};
struct FolderRoles302 {
    uintptr_t objects[kMoveMax+1];
    bool hasDevices[kMoveMax+1];
    unsigned n;
};
struct MovePlan { FolderRoles302 roles302; DeviceMove299 devices299; unsigned sourceCount302; int sourceNodes302[kMoveMax]; int additionalDest299; uintptr_t destination; unsigned steps; MoveStep step[kMoveMax]; const char* why; bool stackTouched, layerNumbersChanged, stackUnknown, ordinaryNest297; };
static MovePlan mplan;
constexpr unsigned kStackChildren = 10;   // IFolderTrack slot 12 (static/stack-r1/MAP.md 7, 10.3)
static bool isTrackNode(const PNode& x) { return x.kind == static_cast<uint8_t>(tr::Kind::Track); }
static const char* clsName(int cls) { return cls >= 0 && static_cast<size_t>(cls) < sizeof(ttp::kTrackClasses) / sizeof(ttp::kTrackClasses[0]) ? ttp::kTrackClasses[cls].shortName : ""; }
static bool movableClass(int cls, bool /*transfer231*/ = false) { const char* s = clsName(cls); return !strcmp(s, "MMidiTrackEvent") || !strcmp(s, "MInstrumentTrackEvent") || !strcmp(s, "MAudioTrackEvent") || !strcmp(s, "MFolderTrack") ||
    !strcmp(s, "MDrumTrackEvent") ||
    ((host16_track_lifecycle::kSamplerTransferObserved231 || host16_track_lifecycle::stackMoveOpen()) && !strcmp(s, "MSamplerTrackEvent")); }
// p0_track_move_profile.hpp kExtraMovableTracks, using the classes of
// the 16 tree, already checked as Track nodes (primary, generic and RTTI).
// This only concerns a requested reorder or move. It does not certify the
// status of an enclosing folder or a different operation on a selection.
static bool independentMove299(int cls) {
    const char* s = clsName(cls);
    return !strcmp(s,"MMarkerTrackEvent") || !strcmp(s,"MChordTrackEvent") ||
           !strcmp(s,"MPlayRangeTrackEvent") || !strcmp(s,"MTempoTrackEvent") ||
           !strcmp(s,"MSignatureTrackEvent") || !strcmp(s,"MTimeScaleTrack") ||
           !strcmp(s,"MTransposeTrackEvent") || !strcmp(s,"MVideoTrackEvent");
}
static bool isFolderCls(int cls) { return !strcmp(clsName(cls), "MFolderTrack"); }
static void parentsOf(const Proj& p) {   // pre-order: a node's parent is the nearest open ancestor with its parentObj
    static int32_t stack[tr::kMaxDepth + 4]; unsigned sp = 0;
    if (!p.count) return;
    pParent[0] = -1; stack[sp++] = 0;
    for (unsigned i = 1; i < p.count; ++i) {
        while (sp && p.n[stack[sp - 1]].obj != p.n[i].parentObj) --sp;
        pParent[i] = sp ? stack[sp - 1] : -1;
        if (sp < sizeof(stack) / sizeof(stack[0])) stack[sp++] = static_cast<int32_t>(i);
    }
}
static bool within(int node, int ancestor) { for (int a = node; a >= 0; a = pParent[a]) if (a == ancestor) return true; return false; }
// Folder links (host16_stack_profile.hpp): the walk that made the projection holds them under the same index.
struct FolderLinks194 {
    struct ObservedLink { unsigned index; bool midi; uintptr_t word; };
    std::vector<ObservedLink> entries;
    bool watch(int index, bool midi) {
        if (index <= 0) return true;   // root
        const unsigned fi = static_cast<unsigned>(index);
        const auto& folder = tr::nodeAt(tr::snaps[1], fi);
        if (!tr::isFolderNode(folder)) return true;
        if (!entries.empty() && entries.back().index == fi && entries.back().midi == midi) return true;
        uintptr_t word = 0;
        if (!tr::folderWord194(fi, midi, word)) return false;
        if (midi && word) {   // a foreign or unclassified track cannot prove which child must stay
            const int at = tr::childOf(tr::snaps[1], fi, word);
            if (at < 0) return false;
            const auto& child = tr::nodeAt(tr::snaps[1], static_cast<unsigned>(at));
            if (child.kind != tr::Kind::Track || strcmp(tr::shortClass(child), host16_stack::kStackMidiClass)) return false;
        }
        entries.push_back({fi, midi, word});
        return true;
    }
    bool held() const {   // only after readTree has also confirmed the ordinary projection token
        for (const auto& e : entries) {
            uintptr_t word = 0;
            if (!tr::folderWord194(e.index, e.midi, word) || word != e.word) return false;
        }
        return true;
    }
    uint64_t bind(uint64_t token) const {   // affect only existing per-operation preview receipts
        for (const auto& e : entries) if (e.word) {
            token ^= e.index; token *= 1099511628211ull;
            token ^= e.word; token *= 1099511628211ull;
            token ^= (e.midi ? 1ull : 2ull); token *= 1099511628211ull;
        }
        return token ? token : 1;
    }
};
static bool linkedFromParent(const Proj& p, int node, bool midi) {
    const int up = node > 0 ? pParent[node] : -1;
    return up > 0 && tr::nodeAt(tr::snaps[1], static_cast<unsigned>(up)).obj == p.n[up].obj && tr::linkedTrack(static_cast<unsigned>(up), midi) == p.n[node].obj;
}
static bool ownGroupTrack(const Proj& p, int node) { return linkedFromParent(p, node, false); }   // the folder's own group channel, not a channel a system folder holds
static bool ownStackMidi(const Proj& p, int node) { return linkedFromParent(p, node, true); }
static bool subtreeHasDevice(const Proj& p, int node, bool ownGroupToo) {   // the memory proxy for a system folder (its channels are device tracks)
    for (unsigned i = static_cast<unsigned>(node) + 1; i < p.count && within(static_cast<int>(i), node); ++i)
        if (isTrackNode(p.n[i]) && !strcmp(clsName(p.n[i].cls), "MDeviceTrackEvent") && (ownGroupToo || !ownGroupTrack(p, static_cast<int>(i)))) return true;
    return false;
}
// As a destination only the folder itself counts (15: p0_track_move_operation.inc:112-114): the group track of a stack or folder further inside is no obstacle.
static bool destinationRefused(const Proj& p, int dest, bool stack231) {
    if (subtreeHasDevice(p, dest, false)) return true;
    if (host16_track_lifecycle::stackMoveOpen() ||
        (stack231 && host16_track_lifecycle::kStackDestinationObserved231)) return false;
    for (unsigned i = static_cast<unsigned>(dest) + 1; i < p.count && within(static_cast<int>(i), dest); ++i)
        if (pParent[i] == dest && ownGroupTrack(p, static_cast<int>(i))) return true;
    return false;
}
// What waits for its live step says so; what the bridge cannot tell apart keeps its own reason.
static const char* classRefusal(int /*cls*/) {
    return "track_class_not_moved_on_16(midi_instrument_audio_folder_sampler_drum)";
}
static const char* deviceRefusal(const Proj& p, int node, const char* system, const char* waits) { return subtreeHasDevice(p, node, false) ? system : waits; }
static MoveList* listOf(uintptr_t parent, const Proj& p) {   // the child list of parent (tracks only), made on first use
    for (unsigned i = 0; i < mlistCount; ++i) if (mlists[i].parent == parent) return &mlists[i];
    if (mlistCount >= sizeof(mlists) / sizeof(mlists[0])) return nullptr;
    MoveList& l = mlists[mlistCount++]; l.parent = parent; l.n = 0;
    for (unsigned i = 1; i < p.count; ++i) if (p.n[i].parentObj == parent) {
        if (!isTrackNode(p.n[i])) { mplan.why = "track_list_holds_an_unclassified_node"; return nullptr; }   // the readback rebuilds whole lists
        if (l.n >= tr::kMaxPerList) { mplan.why = "track_list_too_large"; return nullptr; }
        l.idx[l.n++] = i;
    }
    return &l;
}
// A layer that stays in its stack under another number: Cubase keeps the per-layer filters by number (MAP.md 1.3, inferred), so the reply says it.
static void noteLayerNumbers(const Proj& b, const MoveList& after) {
    const int at = findNode(b, after.parent);
    if (at < 1) return;
    if (tr::nodeAt(tr::snaps[1], static_cast<unsigned>(at)).obj != b.n[at].obj) return;
    if (!tr::isStackFolder(static_cast<unsigned>(at))) { mplan.stackUnknown = mplan.stackUnknown || tr::linksUnknown(static_cast<unsigned>(at)); return; }
    mplan.stackTouched = true;
    unsigned number = 0;
    for (unsigned i = static_cast<unsigned>(at) + 1; i < b.count && within(static_cast<int>(i), at); ++i) {
        if (b.n[i].parentObj != after.parent || !tr::isLayerClass(tr::nodeAt(tr::snaps[1], i))) continue;
        unsigned now = 0; bool stays = false;
        for (unsigned k = 0; k < after.n && !stays; ++k) { if (after.idx[k] == i) stays = true; else if (tr::isLayerClass(tr::nodeAt(tr::snaps[1], after.idx[k]))) ++now; }
        if (stays && now != number) mplan.layerNumbersChanged = true;
        ++number;
    }
}
// The 15 operation asks about the actual folder, not the tracks inside it.
// Keep regular nested folders, folders with ordinary tracks and established
// stacks on their original fast path. Check an ambiguous root folder when
// planning an explicit folder move only. Gather first; do not perform a call
// until all track refs, anchors, links and the normal write gates have passed.
static void considerRole302(const Proj& b,int node,bool independentDevices) {
    if (node<=0 || pParent[node]!=0) return;
    const unsigned start=static_cast<unsigned>(node)+1;
    if (!independentDevices && start<b.count && pParent[start]==node) return;
    auto& roles=mplan.roles302;
    // One destination plus at most kMoveMax unique sources. A self move
    // fails the cycle test before any of these references could be used.
    roles.objects[roles.n]=b.n[node].obj;
    roles.hasDevices[roles.n]=independentDevices;
    ++roles.n;
}
// Ordinary transfers still require a plain, identified folder with no
// private stack MIDI / associated Group. No creation-history surrogate.
static bool ordinaryFolder297(const Proj& b,int node,FolderLinks194& links) {
    if (node <= 0 || !isTrackNode(b.n[node]) || !isFolderCls(b.n[node].cls)) return false;
    const auto& f = tr::nodeAt(tr::snaps[1], static_cast<unsigned>(node));
    return f.obj==b.n[node].obj && f.folderExt==tr::FxOk && !f.groupTrack && !f.stackMidi &&
           links.watch(node,true) && links.watch(node,false);
}
// 15 p0_track_move_operation.inc:87-100: exact event pair + 1/7/10.
// The 16 tree already proved the pair. Role is not part of the projection.
// Keep the device identity alongside the move, never infer it from a name.
static bool moveRole299(int role) { return role == 1 || role == 7 || role == 10; }
static bool independentDevice299(const Proj& b, int node, int dest, FolderLinks194& links) {
    const auto& x = b.n[node];
    if (strcmp(clsName(x.cls),"MDeviceTrackEvent")) return false;
    const int role = deviceRole(x.obj);
    if (!moveRole299(role) || mplan.devices299.count >= kMoveMax) return false;
    const int up = pParent[node];
    if (up < 0 || !links.watch(up,false) || !links.watch(up,true) ||
        (up != dest && (!links.watch(dest,false) || !links.watch(dest,true)))) {
        mplan.why = "device_folder_link_unconfirmed";
        return false;
    }
    if (ownGroupTrack(b,node)) {
        mplan.why = "folder_group_track_stays_with_its_folder";
        return false;
    }
    auto& id = mplan.devices299.rows[mplan.devices299.count++];
    id.track = x.obj; id.role = role;
    return true;
}

// Only ordinary folders with independent Group / FX / VCA children.
// No new authority for I/O, private Groups or stack destinations.
static bool additionalChild299(const Proj& b,int dest,FolderLinks194& links,bool* regular302=nullptr) {
    if (!ordinaryFolder297(b,dest,links)) return false;
    bool device = false;
    for (unsigned i = static_cast<unsigned>(dest) + 1; i < b.count && within(static_cast<int>(i),dest); ++i) {
        const auto& x = b.n[i];
        if (regular302 && pParent[i]==dest && isTrackNode(x) &&
            (movableClass(x.cls) || independentMove299(x.cls))) *regular302=true;
        if (!isTrackNode(x) || strcmp(clsName(x.cls),"MDeviceTrackEvent")) continue;
        if (!moveRole299(deviceRole(x.obj))) return false;
        device = true;
    }
    return device;
}

// Only after the existing tree token equality check. The role word is
// outside that token. Recheck the very same eligibility on these subtrees,
// without re-running the folder predicate or enumerating the mixer.
static bool sourcesEligible302(const Proj& now,FolderLinks194& links) {
    for (unsigned i=0; i<mplan.sourceCount302; ++i)
        if (!additionalChild299(now,mplan.sourceNodes302[i],links)) return false;
    return true;
}

// Read only the current track registration, one shared owner index per
// batch phase. Neither channel strips nor automation lanes are scanned.
// An independent Group must not be a forward target of a different folder.
static bool deviceOwners299(DeviceMove299& devices, bool capture) {
    if (!devices.count) return true;
    bool ok = false;
    auto read = [&] {
        NativeRegionCacheScope regions;
        const auto& snap = tr::snaps[1];
        for (unsigned i = 1; i < snap.count; ++i) {
            const auto& f = tr::nodeAt(snap,i);
            if (!tr::isFolderNode(f)) continue;
            const auto& old = tr::nodeAt(tr::snaps[0],i);
            if (!(f.groupTrack || f.stackMidi || old.groupTrack || old.stackMidi)) continue;
            for (unsigned k = 0; k < devices.count; ++k) {
                const uintptr_t target = devices.rows[k].track;
                if (f.groupTrack == target || f.stackMidi == target || old.groupTrack == target || old.stackMidi == target) return;
            }
        }
        mx::resetRequest();
        if (!mx::pinsOk()) return;
        static mx::MixRoot mixer;
        mx::findRoot(mixer);
        if (mixer.error || mixer.channelsMatches != 1) return;
        static mx::OwnerIndex table;
        table.prepare(mixer);
        for (unsigned k = 0; k < devices.count; ++k) {
            auto& id = devices.rows[k];
            mx::MixJoin j{};
            if (!mx::observedOwner(id.track,mixer,j,&table) || !j.provenField || !j.primary ||
                j.deviceRole != id.role || !moveRole299(j.deviceRole)) return;
            if (capture) {
                for (unsigned p = 0; p < k; ++p) if (devices.rows[p].primary == j.primary) return;
                id.data = j.data; id.iface = j.iface; id.primary = j.primary;
            } else if (j.data != id.data || j.iface != id.iface || j.primary != id.primary) return;
        }
        ok = !mx::mismatch;
    };
    return H16_GUARD(read,"host16_tracks_structure_device_owners") && ok;
}

static bool planMove(const Proj& b, const MoveRequest& q, bool move, FolderLinks194& links194) {
    rc::resetInPlace(mplan); mlistCount = 0; mplan.why = "known_track_subtrees_and_valid_insertion_point_required";
    if (!b.count || !q.n) return false;
    parentsOf(b);
    const int first = findNode(b, q.refs[0] - ttp::kGeneric);
    if (first < 1 || !isTrackNode(b.n[first])) { mplan.why = "track_ref_not_a_track_of_this_project"; return false; }
    const uintptr_t rootObj = b.rootObj;
    mplan.destination = move ? (q.folder ? q.folder - ttp::kGeneric : rootObj) : b.n[first].parentObj;
    const int dest = findNode(b, mplan.destination);
    if (dest < 0) { mplan.why = "destination_not_in_this_project"; return false; }
    if (dest > 0) {
        if (!isTrackNode(b.n[dest]) || !isFolderCls(b.n[dest].cls)) { mplan.why = "destination_is_not_a_folder_track"; return false; }
        // What a stack does not take is said first: no live step opens it (basis: at the layer count below). Tracks already inside stay free.
        const bool stack231 = move && tr::nodeAt(tr::snaps[1], static_cast<unsigned>(dest)).obj == b.n[dest].obj &&
            tr::isStackFolder(static_cast<unsigned>(dest));
        if (stack231) for (unsigned k = 0; k < q.n; ++k) {
            const int n = findNode(b, q.refs[k] - ttp::kGeneric);
            if (n > 0 && isTrackNode(b.n[n]) && b.n[n].parentObj != mplan.destination && !tr::isLayerClass(tr::nodeAt(tr::snaps[1], static_cast<unsigned>(n)))) { mplan.why = "an_instrument_stack_takes_only_instrument_sampler_and_drum_tracks"; return false; }
        }
        // 15 asks for a system folder only when moving: here (p0_track_move_operation.inc:112-114) and for a moved folder that does not go to the root (:77-80)
        bool regular302=false;
        if (move && destinationRefused(b, dest, stack231)) {
            if (additionalChild299(b,dest,links194,&regular302)) mplan.additionalDest299 = dest;
            else { mplan.why = deviceRefusal(b, dest, "destination_folder_holds_device_tracks(role_or_link_not_supported)", "a_destination_holding_a_folders_own_group_track_is_not_yet_opened_on_this_build(live steps S1a, S1b, S1d)"); return false; }
        }
        if (move && !regular302) considerRole302(b,dest,mplan.additionalDest299!=0);
    }
    if (q.before) {
        const int a = findNode(b, q.before - ttp::kGeneric);
        if (a < 1 || !isTrackNode(b.n[a]) || b.n[a].parentObj != mplan.destination) { mplan.why = "before_ref_not_a_child_of_the_destination"; return false; }
        for (unsigned i = 0; i < q.n; ++i) if (q.refs[i] == q.before) { mplan.why = "before_ref_is_a_moved_track"; return false; }
    }
    MoveList* target = listOf(mplan.destination, b);
    if (!target) return false;
    for (unsigned k = 0; k < q.n; ++k) {
        const int node = findNode(b, q.refs[k] - ttp::kGeneric);
        if (node < 1 || !isTrackNode(b.n[node])) { mplan.why = "track_ref_not_a_track_of_this_project"; return false; }
        const PNode& x = b.n[node];
        if (!movableClass(x.cls, move) && !independentMove299(x.cls)) {
            mplan.why = "track_class_not_moved_on_16(device_role_or_track_without_a_verified_move_route)";
            if (!independentDevice299(b,node,dest,links194)) return false;
            mplan.why = "known_track_subtrees_and_valid_insertion_point_required";
        }
        const bool mayNest231 = host16_track_lifecycle::folderNestOpen() ||
            (move && mplan.destination != rootObj && isFolderCls(x.cls) &&
             host16_track_lifecycle::kStackNestObserved231 &&
             tr::nodeAt(tr::snaps[1], static_cast<unsigned>(node)).obj == x.obj &&
             tr::isStackFolder(static_cast<unsigned>(node)));
        bool devices302=false;
        if (move && mplan.destination != rootObj && isFolderCls(x.cls)) {
            bool ordinaryChild302=false;
            devices302=subtreeHasDevice(b,node,!mayNest231);
            if (devices302 && !additionalChild299(b,node,links194,&ordinaryChild302)) {
                mplan.why=deviceRefusal(b,node,"folder_holds_device_tracks(role_or_link_not_supported)",
                    "a_folder_with_its_own_group_track_into_a_folder_is_not_yet_opened_on_this_build(live step S1e)");
                return false;
            }
            // One index per requested folder that actually used this path.
            if (devices302) mplan.sourceNodes302[mplan.sourceCount302++]=node;
            if (!ordinaryChild302 && x.parentObj!=mplan.destination) considerRole302(b,node,devices302);
        }
        // Out of its stack only: the stack's link to it needs it as a child (15 has the same rule for
        // deleting: track-remove-any-operation.inc:201-206, a link goes only together with what it leads to).
        if ((!strcmp(clsName(x.cls), "MMidiTrackEvent") && !links194.watch(pParent[node], true)) ||
            (x.parentObj != mplan.destination && !links194.watch(dest, true))) {
            mplan.why = "folder_midi_link_unconfirmed"; return false;
        }
        if (x.parentObj != mplan.destination && ownStackMidi(b, node)) { mplan.why = "instrument_stack_midi_track_stays_with_its_stack"; return false; }
        if (within(dest, node)) { mplan.why = "destination_inside_a_moved_track"; return false; }
        if (move && isFolderCls(x.cls) && mplan.destination != rootObj && x.parentObj != mplan.destination && !mayNest231) {
            if (!devices302 && !ordinaryFolder297(b,node,links194)) {
                mplan.why = "source_folder_not_identified_as_a_user_folder"; return false;
            }
            if (!mplan.additionalDest299 && !mplan.ordinaryNest297 && !ordinaryFolder297(b,dest,links194)) {
                mplan.why = "destination_folder_not_identified_as_a_user_folder"; return false;
            }
            mplan.ordinaryNest297 = true;
        }
        if (!move && x.parentObj != mplan.destination) { mplan.why = "reorder_tracks_must_share_the_first_tracks_parent"; return false; }
        for (int a = pParent[node]; a > 0; a = pParent[a]) for (unsigned i = 0; i < q.n; ++i) if (b.n[a].obj + ttp::kGeneric == q.refs[i]) { mplan.why = "a_moved_track_inside_another_moved_track"; return false; }
        MoveList* source = listOf(x.parentObj, b);
        if (!source) return false;
        unsigned at = source->n;
        for (unsigned i = 0; i < source->n; ++i) if (source->idx[i] == static_cast<uint32_t>(node)) at = i;
        if (at == source->n) return false;
        const unsigned originalIndex = at;
        for (unsigned i = at; i + 1 < source->n; ++i) source->idx[i] = source->idx[i + 1];
        --source->n;
        unsigned anchor = target->n;
        for (unsigned i = 0; i < target->n; ++i) if (b.n[target->idx[i]].obj + ttp::kGeneric == q.before) { anchor = i; break; }
        if (target->n >= tr::kMaxPerList) { mplan.why = "track_list_too_large"; return false; }
        for (unsigned i = target->n; i > anchor; --i) target->idx[i] = target->idx[i - 1];
        target->idx[anchor] = static_cast<uint32_t>(node); ++target->n;
        if (x.parentObj != mplan.destination || originalIndex != anchor) {
            uintptr_t list = 0;
            if (!rdv(x.parentObj + tsf::kChildList, list) || !list) { mplan.why = "source_list_unreadable"; return false; }
            mplan.step[mplan.steps++] = {x.obj, static_cast<int32_t>(anchor), list};
        }
    }
    // Cubase's move does not check what goes into a stack; its own test for one track does (IFolderTrack slot 12, 0x27c0fb0): instrument, sampler and drum
    // tracks while there are fewer than 10 children, or a track already inside. A ninth layer would get no MIDI: the re-sync serves output slots 0..7 only.
    // Basis: static/stack-r1/MAP.md "7, 10 Limit of eight". Only for what this request adds.
    if (dest > 0 && tr::nodeAt(tr::snaps[1], static_cast<unsigned>(dest)).obj == b.n[dest].obj && tr::isStackFolder(static_cast<unsigned>(dest))) {
        unsigned layers = 0; bool added = false;
        for (unsigned i = 0; i < target->n; ++i) {
            const bool layer = tr::isLayerClass(tr::nodeAt(tr::snaps[1], target->idx[i])), fresh = b.n[target->idx[i]].parentObj != mplan.destination;
            layers += layer; added = added || fresh;
        }
        if (added && layers > host16_stack::kMaxLayers) { mplan.why = "an_instrument_stack_holds_at_most_8_layers"; return false; }
        if (added && target->n > kStackChildren) { mplan.why = "an_instrument_stack_holds_at_most_10_tracks_with_its_hidden_ones"; return false; }
    }
    for (unsigned i = 0; i < mlistCount; ++i) noteLayerNumbers(b, mlists[i]);
    // As in 15, A,B before C on A,B,C is unchanged even though the planner
    // visits B,A,C. All moves have one destination. If a source is another
    // parent, at least one final parent changes, so only compare a single list.
    if (mplan.steps && mlistCount == 1) {
        unsigned same = 0;
        for (; same < target->n; ++same) {
            const PNode& was = b.n[target->idx[same]];
            if (was.parentObj != target->parent || was.index != same) break;
        }
        if (same == target->n) mplan.steps = 0;
    }
    mplan.why = nullptr; return true;
}
static void emitLayerNumbers(FILE* f) {   // null: whether that folder is a stack is not known
    if (mplan.stackTouched || mplan.stackUnknown) fprintf(f, ",\"stack_layer_numbers_changed\":%s", mplan.layerNumbersChanged ? "true" : mplan.stackUnknown ? "null" : "false");
}
// the readback: the after projection is the before tree with exactly the planned child lists (pre-order, every node's
// parent / index / class / content / flags)
static bool moveSelectionKnown204(const PNode& x) {
    return isTrackNode(x) && x.cls >= 0 &&
        static_cast<size_t>(x.cls) < sizeof(ttp::kTrackClasses)/sizeof(ttp::kTrackClasses[0]) &&
        ttp::kTrackClasses[x.cls].selection;
}
static const char* moveEffect(const Proj& b, const Proj& a) {
    if (a.count != b.count) return "node_count_changed";
    static uint32_t seq[tr::kMaxNodes]; static uintptr_t par[tr::kMaxNodes]; static uint32_t pos[tr::kMaxNodes];
    struct Frame { uint32_t node; unsigned next; };
    static Frame st[tr::kMaxDepth + 4]; unsigned sp = 0, out = 0;
    // children of node i: a touched list (tracks in the new order, then the node's non-track children) or the before order
    auto childAt = [&](uint32_t i, unsigned k, uint32_t& child) -> bool {
        const MoveList* l = nullptr;
        for (unsigned j = 0; j < mlistCount; ++j) if (mlists[j].parent == b.n[i].obj) l = &mlists[j];
        if (l) {
            if (k < l->n) { child = l->idx[k]; return true; }
            k -= l->n;
            for (unsigned c = i + 1; c < b.count; ++c) if (pParent[c] == static_cast<int32_t>(i) && !isTrackNode(b.n[c])) { if (!k) { child = c; return true; } --k; }
            return false;
        }
        for (unsigned c = i + 1; c < b.count; ++c) if (pParent[c] == static_cast<int32_t>(i)) { if (!k) { child = c; return true; } --k; }
        return false;
    };
    seq[out] = 0; par[out] = 0; pos[out] = b.n[0].index; ++out; st[sp++] = {0, 0};
    while (sp) {
        Frame& fr = st[sp - 1]; uint32_t c = 0;
        if (!childAt(fr.node, fr.next, c)) { --sp; continue; }
        if (out >= b.count) return "expected_tree_larger_than_before";
        seq[out] = c; par[out] = b.n[fr.node].obj; pos[out] = fr.next; ++out; ++fr.next;
        if (sp >= sizeof(st) / sizeof(st[0])) return "expected_tree_too_deep";
        st[sp++] = {c, 0};
    }
    if (out != b.count) return "expected_tree_incomplete";
    for (unsigned k = 0; k < a.count; ++k) {
        const PNode& x = b.n[seq[k]]; const PNode& y = a.n[k];
        if (x.obj != y.obj) return "track_order_differs_from_the_plan";
        if (k && (y.parentObj != par[k] || y.index != pos[k])) return "track_parent_or_index_differs_from_the_plan";
        if (x.cls != y.cls || x.kind != y.kind || x.content != y.content || boundFlags312(x)!=boundFlags312(y)) return "a_node_changed_beyond_its_place";
    }
    return nullptr;
}

// ── the destination context (memory check; replaces the 15 MEditContext slot 3 check) ──
static const char* moveContextCheck(uintptr_t ctxU, uintptr_t destObj) {
    const uintptr_t p = ctxU - tsf::kCtxIfaceInPrimary;
    uintptr_t vt = 0, event = 0, owner = 0, list = 0;
    if (!rdv(p, vt) || vt != state.base + tsf::kEditCtxPrimaryVtRva || !fgate(kStructureTable, p, "s.ctx.owner(memory)", false)) return "move_context_primary_class_mismatch";
    if (!rdv(p + tsf::kCtxEvent, event) || event != destObj) return "move_context_is_not_the_destinations(event)";
    if (!rdv(p + tsf::kCtxOwner, owner) || !rdv(destObj + tsf::kChildList, list) || !owner || owner != list) return "move_context_owner_is_not_the_destination_list";
    return nullptr;
}

// ── the receipt (15 pendingMove; value copies only, no host object retained) ──
struct MoveReceipt {
    DeviceMove299 devices299{};
    unsigned long long request = 0; unsigned pid = 0; uintptr_t root = 0, history = 0, entry = 0, node = 0, previousEntry = 0, previousNode = 0, epoch = 0, destination = 0;
    uint64_t beforeToken = 0, afterToken = 0; unsigned steps = 0; bool observed = false, owned = false, verified = false, undoAttempted = false;
    wchar_t label[96] = {};
};
static MoveReceipt smr;
struct StructureCounters { unsigned long long submitted = 0, verified = 0, noOps = 0, undone = 0, released = 0; };
static StructureCounters scount;
struct MoveRun { bool staged = false, submitted = false, released = false; const char* why = nullptr; unsigned calls = 0, stagedSteps = 0; int32_t modeResult = 0, lastResult = 0; };
static MoveRun srun;

static void moveRefusal(FILE* f, const char* error, const char* why, const char* resolver = nullptr) {
    ++ws.refusals;
    fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":", f); js(f, error);
    fputs(",\"why\":", f); js(f, why);
    if (resolver) { fputs(",\"live_observation_that_resolves_it\":", f); js(f, resolver); }
    fputs(",\"executed\":false,\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}
static void moveStageFailure(FILE* f, const char* error, const char* why, unsigned long long calls) {
    ++ws.refusals;
    fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":", f); js(f, error); fputs(",\"why\":", f); js(f, why);
    fprintf(f, ",\"host_results\":{\"set_mode\":%d,\"last\":%d,\"trusted\":false},\"staged_moves\":%u,\"aggregate_released\":%s,\"nothing_reached_the_history\":true,\"host_calls_this_request\":%llu,\"gate\":",
            srun.modeResult, srun.lastResult, srun.stagedSteps, jb(run.ledger.aggObtained == run.ledger.aggReleased), calls);
    emitGateLog(f, true); fputc(',', f); emitLedger(f); fputc(',', f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f);
}
static void moveFault(FILE* f, bool submitted, unsigned long long calls) {
    state.hostFault = true; latch("w12_move", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
    fprintf(f, "\"ok\":false,\"submitted\":%s,\"submit_count\":%d,\"error\":\"read_chain_guarded_fault_during_host_call\",\"state_unknown\":true,\"result_unknown\":true,\"host_calls_this_request\":%llu,",
            jb(submitted), submitted ? 1 : 0, calls);
    emitLevelMembers(f); fputs(",\"project_touched\":null,\"what_to_do\":\"look at Cubase: Edit menu shows the top undo entry; the bridge is latched\"}", f);
}

// Only direct flags in the two already captured trees. No claim about delayed UI changes.
static void moveSelection203(FILE* f, const Proj& p, const char* field) {
    fprintf(f, ",\"%s\":[", field);
    bool comma = false;
    unsigned unknown = 0;
    for (unsigned i = 1; i < p.count && i < tr::kMaxNodes; ++i) {
        const PNode& x = p.n[i];
        if (!moveSelectionKnown204(x)) {
            if (isTrackNode(x) || (x.kind == static_cast<uint8_t>(tr::Kind::Opaque) && x.trackSlot)) ++unknown;
            continue;
        }
        if (!(x.flags & ttp::kSelectedBit)) continue;
        fprintf(f, "%s\"%llx\"", comma ? "," : "", static_cast<unsigned long long>(x.obj + ttp::kGeneric));
        comma = true;
    }
    fprintf(f, "],\"%s_unobserved\":%u", field, unknown);
}
static constexpr host16::fixed::FixedTarget kFolderRole299 = {
    "s.dev.folderCheck", 0x2784530, "10:a874aa4b075d7e90d725033fb14d28218975612afefdbd3fec61960fdb00f9ab", 63, 0x809041b79d2fff43ull, 0x31f7a00, 955, 2, 2, 2, 27, true,
    host16::fixed::Evidence::StaticMatch15, nullptr, true, nullptr, 12
};
static_assert(host16::fixed::meetsBar(kFolderRole299), "folder role observation needs a qualified 15 counterpart");

// kFolderRole299 already gates the explicit audit on this version. Share its
// receiver and fixed-target gate, not its standalone project/history walks.
static bool readRoles302(FILE* f,uintptr_t root,const uintptr_t* objects,unsigned n,
                         bool* values,unsigned& seen,const char*& issue,bool& fixedOk,
                         unsigned long long calls,bool moving,bool& yielded) {
    auto inspect = [&] {
        {
            NativeRegionCacheScope regions;
            const auto gate = host16::fixed::check(state.base,&kFolderRole299,
                [](uintptr_t a) { return rc::imageClass(state.report.image,a) == rc::AddressClass::ImageCode; },Reader{});
            if (!gate.ok) { issue = gate.why; return; }
            fixedOk = true;
            for (unsigned i = 0; i < n; ++i) {
                if (!fgate(kStructureTable,objects[i],"s.folder.container(memory)",false)) {
                    issue = "folder_object_gate_refused"; return;
                }
            }
        }
        // 15 p0_track_move_operation.inc:68-71 takes the actual folder
        // primary, not its generic interface and not its track list.
        using ReadRole299 = bool (*)(void*);
        const auto read = reinterpret_cast<ReadRole299>(callAddress(state.base+kFolderRole299.rva));
        for (unsigned i = 0; i < n; ++i) {
            if (!granted(12) || !projectIsActiveRoot(root)) { issue = "active_project_changed"; return; }
            if (const char* busy = hostBusyReason()) { issue = busy; yielded=true; return; }
            if (!fgate(kStructureTable,objects[i],"s.folder.container(memory)",false)) {
                issue = "folder_identity_changed"; return;
            }
            wcall();
            values[i] = read(reinterpret_cast<void*>(objects[i]));
            ++seen;
            if (moving && values[i]) return;  // one system folder precludes the requested nesting
        }
        // Give user takeover inside the last role call the same precedence
        // as takeover between items, before acquiring an edit context.
        if (moving) {
            if (!granted(12) || !projectIsActiveRoot(root)) { issue="active_project_changed"; return; }
            if (const char* busy=hostBusyReason()) { issue=busy; yielded=true; return; }
        }
    };
    if (!H16_GUARD(inspect,"host16_structure_read_device_folder_role")) {
        state.hostFault = true; latch("w12_folder_role","read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        fprintf(f,"\"ok\":false,\"read_only\":true,\"submitted\":false,\"write_attempted\":false,"
                  "\"error\":\"read_chain_guarded_fault_during_host_call\",\"result_unknown\":true,"
                  "\"host_calls_this_request\":%llu,\"project_touched\":null,"
                  "\"what_to_do\":\"Folder roles were not confirmed. The bridge is latched. Do not retry automatically.\"}",
                  state.hostCalls-calls);
        return false;
    }
    return true;
}

static bool moveRoles302(FILE* f,uintptr_t root,unsigned long long calls) {
    const auto& roles=mplan.roles302;
    if (!roles.n) return true;
    bool values[kMoveMax+1]{}, fixedOk=false, yielded=false;
    const char* issue=nullptr;
    unsigned seen=0;
    if (!readRoles302(f,root,roles.objects,roles.n,values,seen,issue,fixedOk,calls,true,yielded)) return false;
    const bool system=!issue && seen && values[seen-1];
    if (system) {
        const bool dest=roles.objects[seen-1]==mplan.destination;
        issue=dest ? "destination_is_a_Cubase_system_folder" : "a_Cubase_system_folder_cannot_be_nested";
        if (roles.hasDevices[seen-1])
            issue=dest ? "destination_folder_holds_device_tracks(Cubase_system_folder)" :
                         "folder_holds_device_tracks(Cubase_system_folder)";
    }
    if (!issue && seen==roles.n && fixedOk) return true;
    // Role lookups are real read-only host calls. An interrupted lookup
    // neither starts a receipt nor reports an unobserved role as false.
    if (yielded) { ++ws.busy; state.lastBusy=issue; ++state.busyDeferrals; }
    else ++ws.refusals;
    fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"executed\":false,\"write_attempted\":false,\"error\":",f);
    js(f,yielded ? "host_busy" : system ? issue : "native_folder_role_unconfirmed");
    fputs(",\"why\":",f); js(f,issue);
    if (yielded) {
        fputs(",\"busy_reason\":",f); js(f,issue);
        fputs(",\"counted_as_failure\":false,\"retry\":\"later\",\"yielded_to_user\":true",f);
    }
    if (system) fprintf(f,",\"system_folder_ref\":\"%llx\"",
                        static_cast<unsigned long long>(roles.objects[seen-1]+ttp::kGeneric));
    fprintf(f,",\"host_calls_this_request\":%llu,",state.hostCalls-calls);
    emitLevelMembers(f); fputs(",\"project_touched\":false}",f);
    return false;
}
static void opMoveTracks(FILE* f, const char* op, bool move) {
    if (!needLevel(f, 12)) return;
    static MoveRequest q;
    if (smr.request && projectClosed(smr.root)) { rc::resetInPlace(smr); ++scount.released; }   // R19-I: as 15
    if (!requestIdNow || !parseMove(argsOf(op), q, move) || q.pid != GetCurrentProcessId() || smr.request)
        return refuse15(f, "qualified_project_track_move_and_unresolved_receipt_check_required");
    if (const char* refusal = hostCallRefusal()) return refuse15(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t; static History h0, h1, hp;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return refuse15(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != static_cast<uintptr_t>(q.root)) return refuse15(f, "active_project_changed");
    if (!guardedTransportMemory(t, g.activeRoot)) return refuse15(f, t.error ? t.error : "transport_memory_unavailable");
    if (!guardedHistory(h0, g.activeRoot)) { if (h0.mismatch) latch("w1_history", h0.error); return h0.error && !strcmp(h0.error, "history_changed_during_read") ? busy15(f, h0.error) : refuse15(f, "native_history_required"); }
    if (!readTree(sBefore, g.activeRoot)) return refuse15(f, sBefore.error);
    FolderLinks194 links194;
    if (!planMove(sBefore, q, move, links194))
        return moveRefusal(f, "known_track_subtrees_and_valid_insertion_point_required", mplan.why,
                           strstr(mplan.why, "not_yet_opened") ?
                           "the live step named in why: on a sandbox copy, one such move with its undo, the tree read before and after" : nullptr);
    if (!mplan.steps) {   // the 15 no-op
        ++scount.noOps; wuse();
        fputs("\"ok\":true,\"submitted\":false,\"changed\":false,\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
    }
    if (const char* busy = userBusy(&t, &h0, Take::Refuse)) return busy15(f, busy);   // 15 track-folder-operation.inc:84, historyBusy
    if (!deviceOwners299(mplan.devices299,true))
        return moveRefusal(f,"registered_independent_device_track_required",
                          "Group_FX_or_VCA_track_channel_registration_or_folder_link_unconfirmed");
    // the gates of every call this request can make, before the first one
    const bool toRoot = mplan.destination == sBefore.rootObj;
    bool gated = false;
    auto gates = [&] {
        NativeRegionCacheScope regions;
        gated = fbodies(kStructureTable) && wbodiesOf(3) && twImageGate(tsp::kStructureTargets[0]);   // the destination's class: the tracks read (exact vtables)
    };
    if (!H16_GUARD(gates, "host16_tracks_structure_gates") || !gated) {
        ++ws.refusals;
        fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":\"track_move_call_targets_or_body_pins_unqualified\",\"gate\":", f); emitGateLog(f, true);
        fputs(",\"executed\":false,\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
    }
    if (const char* gate = editGateRefusal()) return refuse15(f, gate, gateResolver(gate));   // the W2 data flag: zero host calls
    const unsigned long long callsBefore = state.hostCalls;
    if (!moveRoles302(f,g.activeRoot,callsBefore)) return;
    rc::resetInPlace(srun); rc::resetInPlace(run);
    uintptr_t aggU = 0, ctxU = 0, tMode = 0, tSubmit = 0, tStage = 0;
    auto release = [&] {   // every path after an object was obtained: the context, the aggregate (W2 ledger)
        if (srun.released) return;
        if (ctxU) releaseCtx(ctxU);
        if (aggU) releaseAgg(aggU);
        srun.released = true;
    };
    // phase A: the ONE destination context (root: null event; folder: its generic), checked in memory
    auto phaseA = [&] {
        NativeRegionCacheScope regions;
        ctxU = acquireContext(g.activeRoot, toRoot ? 0 : mplan.destination + ttp::kGeneric);
        if (!ctxU) { srun.why = run.why ? run.why : "destination_context_refused"; return; }
        if (const char* why = moveContextCheck(ctxU, mplan.destination)) { srun.why = why; release(); return; }
    };
    if (!H16_GUARD(phaseA, "host16_tracks_structure_context")) return moveFault(f, false, state.hostCalls - callsBefore);
    if (srun.why) {
        return moveStageFailure(f, "exact_project_or_folder_collection_context_required", srun.why, state.hostCalls - callsBefore);
    }
    // the receipt (15: pending from here)
    rc::resetInPlace(smr);
    smr.request = requestIdNow; smr.pid = q.pid; smr.root = g.activeRoot; smr.history = h0.history; smr.epoch = ws.scopeEpoch; smr.previousEntry = h0.top.entry; smr.previousNode = h0.top.node;
    smr.beforeToken = sBefore.token; smr.destination = mplan.destination; smr.steps = mplan.steps;
    smr.devices299 = mplan.devices299;
    moveLabel(smr.label, 96, GetCurrentProcessId(), smr.request);
    const char* stageError = "mode_zero_native_track_move_aggregate_required";
    // phase B: the aggregate, mode 0, one StageMove per step (15 stage)
    auto stage = [&] {
        NativeRegionCacheScope regions;
        if (const char* why = registryCheck(false, false)) { srun.why = why; release(); return; }
        aggU = acquireAggregate();
        if (!aggU) { srun.why = run.why ? run.why : "edit_aggregate_lookup_refused"; release(); return; }
        tMode = wtarget(aggU, "w.agg.setMode"); tSubmit = wtarget(aggU, "w.agg.submit"); tStage = ftarget(kStructureTable, aggU, "s.agg.stageMove");
        if (!tMode || !tSubmit || !tStage) { srun.why = "edit_aggregate_call_gate_refused"; release(); return; }
        void* agg = reinterpret_cast<void*>(aggU);
        srun.modeResult = reinterpret_cast<ModeFn>(callAddress(tMode))(agg, 0); wcall(); ++srun.calls;
        if (srun.modeResult != 0 || !modeIsZero(aggU)) { srun.why = "supported_mode_zero_edit_aggregate_required"; release(); return; }
        stageError = "native_track_move_stage_failed";
        for (unsigned i = 0; i < mplan.steps; ++i) {
            const MoveStep& s = mplan.step[i];
            uintptr_t owner = 0;
            if (!rdv(s.track + tsf::kOwnerList, owner) || owner != s.sourceList) { srun.why = "moved_track_owner_list_changed_before_stage"; release(); return; }
            srun.lastResult = reinterpret_cast<StageMoveFn>(callAddress(tStage))(agg, reinterpret_cast<void*>(ctxU), reinterpret_cast<void*>(s.track + ttp::kGeneric), s.index); wcall(); ++srun.calls;
            if (srun.lastResult != 0) { srun.why = "host_stage_move_rejected"; release(); return; }
            ++srun.stagedSteps;
        }
        if (!modeIsZero(aggU)) { srun.why = "aggregate_mode_changed_during_staging"; release(); return; }
        srun.staged = true;
    };
    if (!H16_GUARD(stage, "host16_tracks_structure_stage")) { smr.request = 0; return moveFault(f, false, state.hostCalls - callsBefore); }
    // precommit (15: tree and history exactly as before, mode 0): nothing executed before Submit
    const char* precommit = nullptr;
    if (srun.staged) {
        if (!readTree(pNow, g.activeRoot) || !sameBoundTree312(pNow,sBefore)) precommit = "staging_changed_the_track_tree_before_submit";
        else if (!links194.held()) precommit = "folder_link_changed_before_submit";
        else if (mplan.additionalDest299 && !additionalChild299(pNow,mplan.additionalDest299,links194))
            precommit = "destination_device_role_changed_before_submit";
        else if (mplan.sourceCount302 && !sourcesEligible302(pNow,links194))
            precommit = "source_device_role_changed_before_submit";
        else if (!deviceOwners299(smr.devices299,false)) precommit = "device_registration_or_folder_link_changed_before_submit";
        else if (!beforeEditSubmit(12, t, h0, hp, Take::Refuse)) precommit = "history_changed_or_busy_before_submit";
    }
    auto commit = [&] {
        NativeRegionCacheScope regions;
        if (!srun.staged || precommit) { release(); return; }
        if (!modeIsZero(aggU)) { srun.why = "aggregate_mode_changed_before_submit"; release(); return; }
        if (!granted(12) || !projectIsActiveRoot(g.activeRoot)) { srun.why = "submit_project_is_not_the_active_mroot(would_reach_the_global_history)"; release(); return; }
        srun.submitted = true; ++ws.editsSubmitted; ++scount.submitted; wcall(); ++srun.calls;
        reinterpret_cast<SubmitFn>(callAddress(tSubmit))(reinterpret_cast<void*>(aggU), reinterpret_cast<void*>(g.activeRoot), smr.label);
        release();
    };
    if (!H16_GUARD(commit, "host16_tracks_structure_submit")) return moveFault(f, srun.submitted, state.hostCalls - callsBefore);
    if (!srun.submitted) {
        smr.request = 0;
        auto rel = [&] { NativeRegionCacheScope regions; release(); };
        if (!H16_GUARD(rel, "host16_tracks_structure_release")) return moveFault(f, false, state.hostCalls - callsBefore);
        return moveStageFailure(f, precommit ? "before_track_tree_changed_before_submit" : stageError, precommit ? precommit : srun.why, state.hostCalls - callsBefore);
    }
    // readback: the tree (memory, two walks) against the plan; the history (our entry on top, +1)
    smr.observed = freshProject(g.activeRoot, ws.scopeEpoch) && readTree(sAfter, g.activeRoot);
    const char* effect = !smr.observed ? (sAfter.error ? sAfter.error : "after_state_unreadable") : moveEffect(sBefore, sAfter);
    if (!effect && !deviceOwners299(smr.devices299,false)) {
        effect = "device_registration_or_folder_link_changed_after_submit";
        smr.observed = false;  // the move's complete after-identity is not ours to undo
    }
    smr.afterToken = sAfter.token;
    const bool hOk = readSubmittedHistory(12, t, h0, h1, Take::Refuse);
    const bool oneStep = hOk && oneNewStep(h0, h1);
    const bool ownTop = oneStep && fullLabel(h1.top) && sameLabel(h1.top, smr.label);
    smr.owned = ownTop; smr.entry = ownTop ? h1.top.entry : 0; smr.node = ownTop ? h1.top.node : 0;
    smr.verified = ownTop && oneStep && smr.observed && !effect;
    fold16::confirmSubmit222(h0, h1, smr.label, smr.verified);
    if (smr.verified) noteOwned(h1);
    if (smr.verified) ++scount.verified;
    srun.calls += run.calls;   // + the W2 route's lookup / context / releases
    wuse();
    const char* error = smr.verified ? nullptr : !oneStep ? "track_move_outcome_requires_review(history_did_not_grow_by_exactly_one)" :
                        !ownTop ? "track_move_outcome_requires_review(our_label_is_not_the_history_top)" : effect;
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"effect_verified\":%s,\"independent_readback\":%s,\"mutation_request_id\":%llu,\"staged_moves\":%u,\"destination_ref\":\"%llx\"",
            jb(smr.verified), jb(smr.verified), jb(smr.observed), smr.request, mplan.steps, static_cast<unsigned long long>(mplan.destination + ttp::kGeneric));
    fputs(",\"submit_count\":1,\"history_ownership\":", f); fputs(jb(smr.owned), f);
    fprintf(f, ",\"undo_available\":%s,\"error\":", jb(smr.owned && smr.observed)); js(f, error); fputs(",\"label\":", f); jw(f, smr.label);
    if (mplan.ordinaryNest297) fputs(",\"ordinary_folder_transfer\":true", f);
    emitLayerNumbers(f);
    if (smr.observed) {
        moveSelection203(f,sBefore,"selected_before_commit");
        moveSelection203(f,sAfter,"selected_at_commit");
    }
    fputs(",\"undo_route_16\":\"Edit|Undo command (host native)\",\"history_before\":", f);
    emitHistory(f, h0); fputs(",\"history_after\":", f); if (hOk) emitHistory(f, h1); else fputs("null", f);
    fputs(",\"modified_before\":", f); emitModified(f, h0.modified); fputs(",\"modified_after\":", f); emitModified(f, hOk ? h1.modified : -1);
    fputc(',', f); emitLedger(f);
    fprintf(f, ",\"host_calls_this_request\":%llu,\"budget\":%u,", state.hostCalls - callsBefore, kMoveBudget + mplan.roles302.n); emitLevelMembers(f);
    fputs(",\"project_touched\":true,\"saved\":false,\"host_verified_on_build\":false}", f);
}

// ── the receipt controls (15 finish): retain / acknowledge need no level and make no call; undo is W12 Edit|Undo ──
enum class MoveFinish : uint8_t { Retain, Undo, Acknowledge };
static void opMoveFinish(FILE* f, const char* op, MoveFinish action) {
    if (action == MoveFinish::Undo && !needLevel(f, 12)) return;
    unsigned pid = 0; unsigned long long root = 0, request = 0;
    static Registry g;
    const bool parsed = twc::parseControl(argsOf(op), pid, root, request, action == MoveFinish::Acknowledge);
    const bool active = parsed && !hostCallRefusal() && guardedRegistry(g) && g.activeRoot == static_cast<uintptr_t>(root);
    if (!parsed || pid != GetCurrentProcessId() || !smr.request || request != smr.request || smr.root != static_cast<uintptr_t>(root) || !active)
        return refuse15(f, "matching_track_move_receipt_and_active_project_required");
    if (action != MoveFinish::Undo) {
        const bool ack = action == MoveFinish::Acknowledge;
        if (ack ? (smr.verified && !smr.undoAttempted) : (!smr.verified || smr.undoAttempted)) return refuse15(f, "track_move_receipt_state_does_not_allow_requested_close");
        rc::resetInPlace(smr); ++scount.released;
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"native_undo_called\":false,\"unknown_effect_acknowledged\":%s,\"host_calls_this_request\":0}", jb(ack));
        return;
    }
    gateLogReset();
    static TransportMemory t; static History h0, h1;
    const bool hOk = guardedHistory(h0, g.activeRoot);
    if (!smr.observed || !smr.entry || smr.undoAttempted || !hOk || !receiptHistoryTop(smr, h0) ||
        !readTree(pNow, g.activeRoot) || pNow.token != smr.afterToken || !deviceOwners299(smr.devices299,false)) return refuse15(f, "track_move_native_undo_ownership_or_tree_changed");
    if (!guardedTransportMemory(t, g.activeRoot)) return refuse15(f, t.error ? t.error : "transport_memory_unavailable");
    if (const char* busy = userBusy(&t, &h0, Take::Refuse)) return busy15(f, busy);   // 15 track-folder-operation.inc:84, historyBusy
    const unsigned long long callsBefore = state.hostCalls;
    static CmdRun r; bool faulted = false;
    undoTop16(r, faulted, h0, t, pNow.token);
    smr.undoAttempted = r.attempted;
    if (faulted) {
        fprintf(f, "\"ok\":false,\"native_undo_called\":%s,\"result_unknown\":%s,\"restored_before\":false,\"receipt_released\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"host_calls_this_request\":%llu,", jb(r.attempted), jb(r.attempted), state.hostCalls - callsBefore);
        emitLevelMembers(f); fputs(",\"project_touched\":null}", f); return;
    }
    const bool hBack = r.executed && readSubmittedHistory(12, t, h0, h1, Take::Refuse) && confirmMove(r, h0, h1, true, false) && h1.top.entry == smr.previousEntry && h1.top.node == smr.previousNode && h1.redo.entry == smr.entry && sameLabel(h1.redo, smr.label);
    const bool restored = hBack && readTree(pNow, g.activeRoot) && pNow.token == smr.beforeToken && deviceOwners299(smr.devices299,false);
    if (restored) ++scount.undone;
    if (restored) if (Owned* o = ownedEntry(h0, h0.top)) o->undoWitness = h1.token;
    wuse();
    fprintf(f, "\"ok\":%s,\"native_undo_called\":%s,\"restored_before\":%s,\"receipt_released\":%s,\"undo_route\":\"Edit|Undo command (host native)\",\"is_enabled_raw\":%d,\"host_result\":%d,\"host_result_trusted\":false,\"history_back_at_previous_entry\":%s,\"why\":",
            jb(restored), jb(r.executed), jb(restored), jb(restored), r.enabledRaw, r.result, jb(hBack));
    js(f, restored ? nullptr : !r.executed ? (r.why ? r.why : "edit_undo_not_executed") : !hBack ? "history_not_back_at_the_previous_entry" : "track_tree_not_restored_to_the_prior_state");
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f);
    fprintf(f, ",\"result_unknown\":%s,\"project_touched\":%s,\"saved\":false,\"host_verified_on_build\":false}", jb(r.attempted && !restored), jb(r.attempted));
    if (restored) rc::resetInPlace(smr);
}

#include "host16_track_lifecycle.inc"   // create_tracks / remove_tracks_any (shipped closed)
#include "host16_track_view.inc"        // selection, a new folder from tracks, fold / automation view (shipped closed)
#include "host16_track_layout.inc"      // mono / stereo of an existing track (shipped closed)
// ── the older creation requests: refused (the brief's gate: a detached track whose Add is rejected must have a HIGH release path) ──
static const char kCreateRefusal[] =
    "track_factory_lifecycle_not_independently_qualified_on_16(MRoot@152 slot 17 createObject 0x2757a50; R20-B mapped rejected-Add ownership, but per-kind callbacks, release, O1 speaker descriptors and O2 native undo remain unobserved)";
static const char kCreateResolver[] =
    "review the kind-specific factory and release closure first; O1 native configuration checks then O2 sandbox creation and Undo, mode 0 only";
// ── the family: its op ids (wired at W12 / refused by name), report rows, ladder listing ──
// Explicit observation keeps its own scope and post-read tree/history checks.
static void opFolderRole299(FILE* f, const char* op) {
    if (!needLevel(f,12)) return;
    MoveRequest q{};
    if (!parseMove(argsOf(op),q,false) || q.before) return refuse15(f,"scope_and_unique_folder_track_refs_required");
    if (!lifeScope(f,q.pid,q.root,"expected_active_project_root_mismatch","transport_unreadable")) return;
    if (const char* busy = userBusy(&ls.t,&ls.h0,Take::Refuse)) return busy15(f,busy);
    const uintptr_t root = ls.g.activeRoot;
    if (!readTree(pNow,root)) return refuse15(f,pNow.error);
    const uint64_t token = pNow.token;
    uintptr_t objects[kMoveMax]{};
    bool values[kMoveMax]{};
    for (unsigned i = 0; i < q.n; ++i) {
        const int index = findNode(pNow,q.refs[i]-ttp::kGeneric);
        if (index < 1 || !isTrackNode(pNow.n[index]) || !isFolderCls(pNow.n[index].cls))
            return refuse15(f,"folder_track_of_current_project_required");
        objects[i] = pNow.n[index].obj;
    }
    const char* issue = nullptr;
    unsigned seen = 0;
    bool fixedOk = false;
    const unsigned long long calls = state.hostCalls;
    bool yielded302=false;
    if (!readRoles302(f,root,objects,q.n,values,seen,issue,fixedOk,calls,false,yielded302)) return;
    const bool sameTree = seen && freshProject(root,ws.scopeEpoch) && readTree(pNow,root) && pNow.token == token;
    const bool sameHistory = sameTree && guardedHistory(ls.h1,root) && ls.h1.token == ls.h0.token;
    if (!issue && !sameTree) issue = "folder_observation_project_tree_changed_or_unreadable";
    if (!issue && !sameHistory) issue = "folder_observation_history_changed_or_unreadable";
    const bool valid = !issue && sameTree && sameHistory && seen == q.n;
    fprintf(f,"\"ok\":%s,\"read_only\":true,\"submitted\":false,\"write_attempted\":false,"
              "\"fixed_target_verified\":%s,\"host_calls_this_request\":%llu,\"error\":",
            jb(valid),jb(fixedOk),state.hostCalls-calls);
    js(f,issue);
    fprintf(f,",\"tree_unchanged\":%s,\"history_unchanged\":%s,\"folders\":[",
            seen ? jb(sameTree) : "null", sameTree ? jb(sameHistory) : "null");
    for (unsigned i = 0; i < q.n; ++i) {
        fprintf(f,"%s{\"track_ref\":\"%llx\",\"observed\":%s,\"system_folder\":%s}",
                i ? "," : "",static_cast<unsigned long long>(q.refs[i]),jb(i < seen),
                valid && i < seen ? jb(values[i]) : "null");
    }
    fputs("]}",f);
}

static constexpr twc::OpRow kStructureRows[] = {
    {"inspect_project_folder_roles", "folder", twc::Wiring::Wired, 12, nullptr, nullptr},
    {"reorder_project_tracks", "move", twc::Wiring::Wired, 12, nullptr, nullptr},
    {"move_tracks_to_folder", "move", twc::Wiring::Wired, 12, nullptr, nullptr},
    {"retain_project_track_move", "move", twc::Wiring::Wired, 12, nullptr, nullptr},
    {"undo_project_track_move", "move", twc::Wiring::Wired, 12, nullptr, nullptr},
    {"acknowledge_unverified_project_track_move", "move", twc::Wiring::Wired, 12, nullptr, nullptr},
    {"create_track_factory", "add_track", twc::Wiring::Refused, 0, kCreateRefusal, kCreateResolver},
    {"create_tracks", "add_track", twc::Wiring::Refused, 0, lc::kCreateBlock, lc::kCreateObservation},   // these four: refused here while closed, claimed by structureOwns once open
    {"undo_created_tracks", "add_track", twc::Wiring::Refused, 0, lc::kCreateBlock, lc::kCreateObservation},
    {"inspect_track_creation_state", "add_track", twc::Wiring::Wired, 0, nullptr, nullptr},
    {"undo_bridge_track", "add_track", twc::Wiring::Refused, 0, kCreateRefusal, kCreateResolver},
    {"remove_project_tracks", "delete_track", twc::Wiring::Refused, 0,
     "track_removal_not_qualified(PTrackListCollection owner unconfirmed; R20-B MCommandPreparer remove slot 44/45/43 not an approved dynamic target)",
     "O4: independent review of the whole preparer including linked tracks, then exact removal and Undo on a sandbox"},
    {"preview_remove_tracks_any", "delete_track", twc::Wiring::Refused, 0, lc::kPreviewBlock, lc::kRemoveObservation},
    {"remove_tracks_any", "delete_track", twc::Wiring::Refused, 0, lc::kRemoveBlock, lc::kRemoveObservation},
    {"inspect_track_creation_palette", "colour", twc::Wiring::Refused, 0, lc::kPaletteBlock, lc::kColorObservation},   // these four: as create_tracks, claimed once open
    {"retain_track_color_edit", "colour", twc::Wiring::Refused, 0, lc::kColorBlock, lc::kColorObservation},
    {"undo_track_color_edit", "colour", twc::Wiring::Refused, 0, lc::kColorBlock, lc::kColorObservation},
    {"acknowledge_unverified_track_color_edit", "colour", twc::Wiring::Refused, 0, lc::kColorBlock, lc::kColorObservation},
    {"preview_project_track_selection", "select", twc::Wiring::Refused, 0, lc::kSelectBlock, lc::kSelectObservation},   // from here on: as create_tracks, claimed once open
    {"set_project_track_selection", "select", twc::Wiring::Refused, 0, lc::kSelectBlock, lc::kSelectObservation},
    {"select_project_tracks_current", "select", twc::Wiring::Refused, 0, lc::kSelectBlock, lc::kSelectObservation},
    {"preview_selected_tracks_new_folder", "folder", twc::Wiring::Refused, 0, lc::kNewFolderBlock, lc::kNewFolderObservation},
    {"create_selected_tracks_new_folder", "folder", twc::Wiring::Refused, 0, lc::kNewFolderBlock, lc::kNewFolderObservation},
    {"track_view_visibility", "view", twc::Wiring::Refused, 0, host16_track_management::kViewBlock, lc::kViewObservation},
    {"inspect_project_track_channel_settings", "layout", twc::Wiring::Refused, 0, lc::kLayoutReadBlock, lc::kLayoutObservation},
    {"set_project_track_channel_settings", "layout", twc::Wiring::Refused, 0, lc::kLayoutBlock, lc::kLayoutObservation},
};
constexpr size_t kStructureRowCount = sizeof(kStructureRows) / sizeof(kStructureRows[0]);
static bool lifecycleOpen(const char* op, size_t n) {   // asked before the table: a closed one falls through to its refused row
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    return ((is("create_tracks") || is("undo_created_tracks")) && lc::createOpen()) || (is("preview_remove_tracks_any") && lc::previewOpen()) || (is("remove_tracks_any") && lc::removeOpen()) || (is("inspect_track_creation_palette") && lc::paletteOpen()) ||
           ((is("set_project_track_color") || is("retain_track_color_edit") || is("undo_track_color_edit") || is("acknowledge_unverified_track_color_edit")) && lc::colorWriteOpen()) ||
           ((is("preview_project_track_selection") || is("set_project_track_selection") || is("select_project_tracks_current")) && lc::selectOpen()) ||
           ((is("preview_selected_tracks_new_folder") || is("create_selected_tracks_new_folder")) && lc::newFolderOpen()) || (is("track_view_visibility") && lc::viewOpen()) ||
           (is("inspect_project_track_channel_settings") && lc::layoutReadOpen()) || (is("set_project_track_channel_settings") && lc::layoutWriteOpen());
}
static bool structureOwns(const char* op, size_t n) {
    if (lifecycleOpen(op, n)) return true;
    for (const auto& r : kStructureRows) if (r.wiring == twc::Wiring::Wired && strlen(r.op) == n && !memcmp(r.op, op, n)) return true;
    return false;
}
static bool structureDispatch(FILE* f, const char* op, size_t n) {
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    if (is("reorder_project_tracks")) { opMoveTracks(f, op, false); return true; }
    if (is("move_tracks_to_folder")) { opMoveTracks(f, op, true); return true; }
    if (is("retain_project_track_move")) { opMoveFinish(f, op, MoveFinish::Retain); return true; }
    if (is("undo_project_track_move")) { opMoveFinish(f, op, MoveFinish::Undo); return true; }
    if (is("acknowledge_unverified_project_track_move")) { opMoveFinish(f, op, MoveFinish::Acknowledge); return true; }
    if (is("create_tracks")) { opCreateTracks(f, op); return true; }
    if (is("undo_created_tracks")) { opUndoCreated(f, op); return true; }
    if (is("preview_remove_tracks_any")) { opRemoveTracks(f, op, false); return true; }
    if (is("remove_tracks_any")) { opRemoveTracks(f, op, true); return true; }
    if (is("inspect_track_creation_palette")) { tcol::opPalette(f, op); return true; }
    if (is("set_project_track_color")) { tcol::opSet(f, op); return true; }
    if (is("retain_track_color_edit")) { tcol::opFinish(f, op, MoveFinish::Retain); return true; }
    if (is("undo_track_color_edit")) { tcol::opFinish(f, op, MoveFinish::Undo); return true; }
    if (is("acknowledge_unverified_track_color_edit")) { tcol::opFinish(f, op, MoveFinish::Acknowledge); return true; }
    if (is("preview_project_track_selection")) { opSelect(f, op, false, false); return true; }
    if (is("set_project_track_selection")) { opSelect(f, op, true, true); return true; }
    if (is("select_project_tracks_current")) { opSelect(f, op, true, false); return true; }
    if (is("preview_selected_tracks_new_folder")) { opNewFolder(f, op, false); return true; }
    if (is("create_selected_tracks_new_folder")) { opNewFolder(f, op, true); return true; }
    if (is("track_view_visibility")) { opView(f, op); return true; }
    if (is("inspect_project_track_channel_settings")) { opLayoutRead(f, op); return true; }
    if (is("set_project_track_channel_settings")) { opLayoutSet(f, op); return true; }
    if (is("inspect_project_folder_roles")) { opFolderRole299(f, op); return true; }
    if (is("inspect_track_creation_state")) { opCreationState(f, op); return true; }
    return false;
}
static bool structureReport(FILE* f) {   // the report-only rows of rung 12 (no host call)
    const bool rows = freport(f, "structure", kStructureTable, tsp::kStructureTargetStage);
    fprintf(f, ",\"structure_receipt\":{\"track_move_pending\":%s},\"structure_counters\":{\"submitted\":%llu,\"verified\":%llu,\"no_ops\":%llu,\"undone\":%llu,\"released\":%llu}",
            jb(smr.request != 0), scount.submitted, scount.verified, scount.noOps, scount.undone, scount.released);
    lifecycleReport(f);   // its own member: a mismatch there closes adding / deleting, not the track moves
    trackViewReport(f); layoutReport(f);
    return rows;
}
static void structureLadderWired(FILE* f, bool& comma) {
    for (size_t i = 0; i < kStructureTable.count; ++i) if (kStructureTable.rows[i].role == calls::Role::Call) { if (comma) fputc(',', f); comma = true; js(f, kStructureTable.rows[i].id); }
}
HOST16_FNTABLE static const TrackFamily kFamilyStructure = {"structure", 12, true, &structureOwns, &structureDispatch, &structureReport, &structureLadderWired, kStructureRows, kStructureRowCount};
