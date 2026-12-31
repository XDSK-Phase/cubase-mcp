#pragma once
// R18-B (2026-12-22): TRACKS / ARRANGEMENT writes on the 16 write ladder (host16_write.inc). Included by
// host16_write.inc inside namespace host16_read_chain::wr, after the ladder's own code (it uses the ladder's gates,
// history read, command service, yields, refusals and the R14-B tracks walk). Built and offline-tested; NOT
// host-verified. Default OFF: every write below needs its rung (W9 / W10), raised one step at a time with a single-use
// nonce, a fresh report-only pass of the targets and the previous rung's proof.
//
// Operations (owned through writeOwns / writeDispatch; the 15 op ids, arguments and reply members):
//   rename_track_by_ref:expected_pid=:expected_root=:track_ref=:new_name_utf8_hex=          W9
//   retain_track_rename_by_ref:expected_pid=:expected_root=:mutation_request_id=            (bridge-local, no call)
//   undo_track_rename_by_ref:expected_pid=:expected_root=:mutation_request_id=              W9 (Edit|Undo, host native)
//   acknowledge_unverified_track_rename_by_ref:...:mutation_request_id=:acknowledge_unknown_effect=1   (no call)
//   execute_16_command:category=AddTrack:name=Chord:expected_root=:expected_history=        W10 (S2 whitelist row)
//   undo_16_track_command:receipt=<serial>:expected_root=<hex>                              W10 (Edit|Undo, host native)
//   inspect_track_write_coverage                                                            wired / refused / read gaps
//   every other 15 op id of this group                                                      refused by name + resolver
//
// The rename is the 15 route exactly: the edit aggregate in mode 0, the track's generic slot 11 SetName(generic, parent
// context, name, edit) queues ONE MRenameCommand (never merges: MRenameCommand@16 slot 6 = xor al,al; ret), Submit
// pushes one history entry with our label; verification is an independent memory readback (the R14-B tree walk, two
// walks each time): every node unchanged except the target's name, which equals the request; our entry on top, count +1.
// HOST-NATIVE UNDO ONLY (Edit|Undo through the S2 command route, as W1). Nothing is saved; the modified state is the
// host's (reported before / after, never set).
//
// Guards (each has an offline test that fails without it): rung, grammar (15 canonical), pid / root, pending receipt,
// visible host window, registry identity, yields (busy; a history group open without a take), tree read twice
// equal, class refusals (channel tracks and folders behind their switches; automation: the name readback is unavailable
// on 16), call gate on every call (class + vtable + slot + pin + body), body pins of the rename semantics, mode 0 before
// and after staging, precommit re-read (nothing changed before Submit), history token unchanged before Submit, host
// call budget, readback (tree + history + label), the 15 receipt rules (retain only verified + owned; undo only with our
// entry on top and the after state unchanged; acknowledge only unverified).
namespace twc = host16_tracks_write_core;
namespace twp = host16::tracks_write_profile;
namespace ttp = host16_tracks;

static unsigned long long requestIdNow = 0;   // set by the service's answer() before dispatch (the 15 mutation_request_id)
constexpr unsigned kRenameBudget = 8;         // R17-W2 route: lookup + context + setMode + SetName + Submit + context release + aggregate release (+1 spare)
constexpr unsigned kTrackCommandBudget = 2;   // isEnabled + execute; no inferred global Undo

struct TrackWriteState { unsigned long long renamesSubmitted = 0, renamesVerified = 0, trackCommandsExecuted = 0, refusedOps = 0, rollbacks = 0; };
static TrackWriteState tws;

// ── gates over the tracks write profile (the same call_gate::check as every other 16 call) ──
static const calls::CallTarget* twentry(const char* id) {
    for (const auto& t : twp::kTrackWriteTargets) if (!strcmp(t.id, id)) return &t;
    for (const auto& t : host16::track_view_profile::kRename) if (!strcmp(t.id, id)) return &t;   // Group / FX / VCA / input / output tracks and folders
    return nullptr;
}
static bool twgate(uintptr_t object, const char* id, bool forCall) {
    const auto* e = twentry(id);
    if (!e || !object || !objectAddressOk(object)) {
        if (!gateLog.id) { gateLog.id = id; gateLog.why = !e ? "call_target_not_in_tracks_write_table" : "callee_object_not_in_committed_memory"; gateLog.object = object; }
        return false;
    }
    ++gateLog.checked;
    const auto g = cg::check(state.report.image, state.base, object, e, forCall, Reader{});
    if (!g.ok && !gateLog.id) { gateLog.id = id; gateLog.why = g.why; gateLog.object = object; if (g.seen.rttiOk) memcpy(gateLog.rtti, g.seen.rtti, sizeof(gateLog.rtti)); }
    return g.ok;
}
static uintptr_t twtarget(uintptr_t object, const char* id) { if (!twgate(object, id, true)) return 0; return state.base + twentry(id)->targetRva; }
static bool twImageGate(const calls::CallTarget& e, cg::GateResult* out = nullptr) {   // a row checked on its image vtable (no object)
    const auto g = cg::check(state.report.image, state.base, 0, &e, false, Reader{}, state.base + e.vtableRva);
    if (out) *out = g;
    if (!g.ok && !gateLog.id) { gateLog.id = e.id; gateLog.why = g.why; }
    return g.ok;
}
static cg::BodyResult twbody(const calls::BodyPin& b) {
    cg::BodyResult r;
    if (rc::imageClass(state.report.image, state.base + b.rva) != rc::AddressClass::ImageCode || !b.length || b.length > cg::kMaxBody) { r.why = "body_pin_not_in_image_code"; return r; }
    unsigned char want[32] = {}, got[32] = {}; size_t n = 0;
    if (!::compat16::length(b.pinHex, sizeof(want), n) || !n || n > 16) { r.why = "body_pin_malformed"; return r; }
    r.pinOk = rd(state.base + b.rva, got, n) && ::compat16::matches(b.pinHex, got, n);
    if (!r.pinOk) { r.why = "body_pin_mismatch"; return r; }
    static unsigned char body[cg::kMaxBody];
    r.bodyOk = rd(state.base + b.rva, body, b.length) && cg::fnv1a64(body, b.length) == b.bodyFnv;
    if (!r.bodyOk) { r.why = "body_digest_mismatch"; return r; }
    r.ok = true; r.why = nullptr; return r;
}
static bool twbodies() {   // the rename semantics' code (ctor, append, context converter) and the never-merge proof
    for (const auto& b : twp::kTrackWriteBodies) { const auto r = twbody(b); if (!r.ok) { if (!gateLog.id) { gateLog.id = b.id; gateLog.why = r.why; } return false; } }
    for (const auto& e : twp::kTrackWriteTargets) if (e.role == calls::Role::Memory && !twImageGate(e)) return false;
    return true;
}
// ── the same gates over any family table (R18-B second pass: transport / arrangement / structure families) ──
struct GateTable { const calls::CallTarget* rows; size_t count; const calls::BodyPin* bodies; size_t bodyCount; };
static const calls::CallTarget* fentry(const GateTable& t, const char* id) { for (size_t i = 0; i < t.count; ++i) if (!strcmp(t.rows[i].id, id)) return &t.rows[i]; return nullptr; }
static bool fgate(const GateTable& t, uintptr_t object, const char* id, bool forCall) {
    const auto* e = fentry(t, id);
    if (!e || !object || !objectAddressOk(object)) {
        if (!gateLog.id) { gateLog.id = id; gateLog.why = !e ? "call_target_not_in_family_table" : "callee_object_not_in_committed_memory"; gateLog.object = object; }
        return false;
    }
    ++gateLog.checked;
    const auto g = cg::check(state.report.image, state.base, object, e, forCall, Reader{});
    if (!g.ok && !gateLog.id) { gateLog.id = id; gateLog.why = g.why; gateLog.object = object; if (g.seen.rttiOk) memcpy(gateLog.rtti, g.seen.rtti, sizeof(gateLog.rtti)); }
    return g.ok;
}
static uintptr_t ftarget(const GateTable& t, uintptr_t object, const char* id) { if (!fgate(t, object, id, true)) return 0; return state.base + fentry(t, id)->targetRva; }
static bool fbodies(const GateTable& t) {   // every body pin of the family + its memory-role rows on their image vtables
    for (size_t i = 0; i < t.bodyCount; ++i) { const auto r = twbody(t.bodies[i]); if (!r.ok) { if (!gateLog.id) { gateLog.id = t.bodies[i].id; gateLog.why = r.why; } return false; } }
    for (size_t i = 0; i < t.count; ++i) if (t.rows[i].role == calls::Role::Memory && !twImageGate(t.rows[i])) return false;
    return true;
}
// the report-only rows of a family table (no host call); false when any row / body does not match the 16 file
static bool freport(FILE* f, const char* member, const GateTable& t, const unsigned* stageOf) {
    bool all = state.report.passed;
    fprintf(f, ",\"%s_targets\":[", member);
    for (size_t i = 0; i < t.count; ++i) {
        const auto& e = t.rows[i]; cg::GateResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = cg::check(state.report.image, state.base, 0, &e, e.role == calls::Role::Call, Reader{}, state.base + e.vtableRva); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_tracks_family_report_gate")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        if (!r.ok) all = false;
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, e.id); fprintf(f, ",\"stage\":%u,\"role\":", stageOf[i]); js(f, cg::roleName(e.role));
        fprintf(f, ",\"class_ok\":%s,\"vtable_ok\":%s,\"slot_ok\":%s,\"pin_ok\":%s,\"body_ok\":%s,\"target_ok\":%s,\"why\":", jb(r.classOk), jb(r.vtableOk), jb(r.slotOk), jb(r.pinOk), jb(r.bodyOk), jb(r.ok));
        js(f, r.why); fputc('}', f);
    }
    fprintf(f, "],\"%s_bodies\":[", member);
    for (size_t i = 0; i < t.bodyCount; ++i) {
        cg::BodyResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = twbody(t.bodies[i]); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_tracks_family_report_body")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        if (!r.ok) all = false;
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, t.bodies[i].id); fprintf(f, ",\"pin_ok\":%s,\"digest_ok\":%s,\"why\":", jb(r.pinOk), jb(r.bodyOk)); js(f, r.why); fputc('}', f);
    }
    fputc(']', f);
    return all;
}
static const twp::RenameClass kMoreRenameClasses[] = {   // 15 p0_track_rename_operations.inc:70-86: the class's own setter decides, these two included
    {host16::track_view_profile::kRenameRows[0].shortName, host16::track_view_profile::kRenameRows[0].target, host16::track_view_profile::kRenameRows[0].uiOffersRename15, host16::track_view_profile::kRenameRows[0].genericVt15},
    {host16::track_view_profile::kRenameRows[1].shortName, host16::track_view_profile::kRenameRows[1].target, host16::track_view_profile::kRenameRows[1].uiOffersRename15, host16::track_view_profile::kRenameRows[1].genericVt15}};
static const twp::RenameClass* renameClassOf(int cls) {
    if (cls < 0 || static_cast<size_t>(cls) >= sizeof(ttp::kTrackClasses) / sizeof(ttp::kTrackClasses[0])) return nullptr;
    for (const auto& r : twp::kRenameClasses) if (!strcmp(r.shortName, ttp::kTrackClasses[cls].shortName)) return &r;
    for (const auto& r : kMoreRenameClasses) if (!strcmp(r.shortName, ttp::kTrackClasses[cls].shortName)) return &r;
    return nullptr;
}
static int trackClassIndex(const char* shortName) {
    for (size_t i = 0; i < sizeof(ttp::kTrackClasses) / sizeof(ttp::kTrackClasses[0]); ++i) if (!strcmp(ttp::kTrackClasses[i].shortName, shortName)) return static_cast<int>(i);
    return -1;
}

// ── the tree as a projection (the R14-B walk, twice, equal) ──
struct PNode { uintptr_t obj, parentObj; uint64_t content; uint32_t index, flags; int16_t cls; uint8_t kind; uint8_t trackSlot; };
struct Proj { bool ok, selected312, children312; const char* error; unsigned count; uint64_t token; uintptr_t rootObj; PNode n[tr::kMaxNodes]; };
static Proj pBefore, pAfter, pNow;   // static (zero-initialized at load): ~0.6 MB each, never on the host thread's stack
struct TView {   // one track as the 15 reply shows it (track_ref, parent_ref, event_path, name)
    bool found, nameOk; uintptr_t obj, parentObj; int cls; uint32_t flags; const char* nameWhy; unsigned depth; uint32_t path[tr::kMaxDepth + 2]; wchar_t name[256];
};
static uint64_t contentOf(const tr::Snapshot& s, const tr::TNode& n) {
    wc::Fnv h; h.add(n.kind); h.add(n.cls); h.add(n.gvt); h.add(n.nameOk); h.add(n.nameLen); h.add(n.nameTruncated);
    for (uint32_t i = 0; i < n.nameLen; ++i) { const wchar_t c = tr::poolAt(s, n.nameAt + i); h.add(c); }
    h.add(reinterpret_cast<uintptr_t>(n.nameWhy)); h.add(n.muted); h.add(n.geometry); h.bytes(n.g, sizeof(n.g)); h.add(n.markerId); h.add(n.iterator);
    // An opaque index is encounter order, not a class. Tempo and Signature
    // exchange indices when reordered. The bounded display name may also
    // turn into the overflow label. The captured class is stable in-process.
    const bool unwalked299 = n.childrenClass != 0xffff;
    h.add(unwalked299);
    if (n.kind == tr::Kind::Opaque || unwalked299) h.add(n.opaqueVt299);
    return h.h;
}
// P312. Selected flags are display state for writes already bound by stable
// ids. Opaque objects and classes without a confirmed selection flag stay exact.
// Never use this comparison to choose a target, issue a selection command,
// handle Glue, or authorize Undo. Keep the original token and flags untouched.
static uint32_t boundFlags312(const PNode& x) {
    if (x.cls<0) return x.flags;
    const bool known = (x.kind==static_cast<uint8_t>(tr::Kind::Track) &&
        static_cast<size_t>(x.cls)<sizeof(ttp::kTrackClasses)/sizeof(ttp::kTrackClasses[0]) &&
        ttp::kTrackClasses[x.cls].selection) ||
        (x.kind==static_cast<uint8_t>(tr::Kind::Element) &&
        static_cast<size_t>(x.cls)<sizeof(ttp::kElementClasses)/sizeof(ttp::kElementClasses[0]));
    return known ? x.flags & ~ttp::kSelectedBit : x.flags;
}
// Only needed for an explicit removal plan or an inert Retain. Hash the cached
// value projection, not the host tree. No second scan when no item is selected.
static uint64_t boundToken312(const Proj& p) {
    if (!p.selected312) return p.token;
    wc::Fnv t;
    for (unsigned i=0;i<p.count;++i) {
        const auto& q=p.n[i];
        const auto flags=boundFlags312(q);
        t.add(q.obj); t.add(q.parentObj); t.add(q.index); t.add(flags); t.add(q.cls); t.add(q.kind); t.add(q.content);
    }
    t.add(p.children312);
    return t.h;
}
static bool sameBoundTree312(const Proj& a, const Proj& b) {
    if (!a.ok || !b.ok) return false;
    if (a.token==b.token) return true;
    if (a.rootObj!=b.rootObj || a.count!=b.count || a.children312!=b.children312) return false;
    for (unsigned i=0;i<a.count;++i) {
        const auto& x=a.n[i]; const auto& y=b.n[i];
        if (x.obj!=y.obj || x.parentObj!=y.parentObj || x.index!=y.index || x.cls!=y.cls ||
            x.kind!=y.kind || x.trackSlot!=y.trackSlot || x.content!=y.content ||
            boundFlags312(x)!=boundFlags312(y)) return false;
    }
    return true;
}
static void projectSnapshot(const tr::Snapshot& s, Proj& p) {
    p.selected312=false; p.children312=s.childrenComplete;
    p.count = s.count < tr::kMaxNodes ? s.count : tr::kMaxNodes;
    wc::Fnv t;
    for (unsigned i = 0; i < p.count; ++i) {
        const tr::TNode& n = tr::nodeAt(s, i); PNode& q = p.n[i];
        q.obj = n.obj; q.parentObj = n.parent < 0 ? 0 : tr::nodeAt(s, tr::parentIndex(n)).obj; q.index = n.index; q.flags = n.flags;
        q.cls = n.cls; q.kind = static_cast<uint8_t>(n.kind); q.trackSlot = static_cast<uint8_t>(n.trackSlot); q.content = contentOf(s, n);
        if (q.flags & ttp::kSelectedBit) p.selected312=true;
        t.add(q.obj); t.add(q.parentObj); t.add(q.index); t.add(q.flags); t.add(q.cls); t.add(q.kind); t.add(q.content);
    }
    t.add(s.childrenComplete);
    p.token = t.h; p.rootObj = p.count ? p.n[0].obj : 0;
}
static void viewOf(const tr::Snapshot& s, uintptr_t obj, TView& v) {
    rc::resetInPlace(v); v.cls = -1;
    for (unsigned i = 1; i < s.count && i < tr::kMaxNodes; ++i) {
        const tr::TNode& n = tr::nodeAt(s, i);
        if (n.obj != obj || n.kind != tr::Kind::Track) continue;
        v.found = true; v.obj = n.obj; v.cls = n.cls; v.flags = n.flags; v.nameOk = n.nameOk; v.nameWhy = n.nameWhy;
        v.parentObj = n.parent < 0 ? 0 : tr::nodeAt(s, tr::parentIndex(n)).obj;
        uint32_t rev[tr::kMaxDepth + 2] = {}; unsigned k = 0;
        for (const tr::TNode* at = &n; at->parent >= 0 && k < tr::kMaxDepth + 2; at = &tr::nodeAt(s, tr::parentIndex(*at))) rev[k++] = at->index;
        v.depth = k; for (unsigned j = 0; j < k; ++j) v.path[j] = rev[k - 1 - j];
        const uint32_t len = n.nameLen < 255 ? n.nameLen : 255;
        for (uint32_t j = 0; j < len; ++j) v.name[j] = tr::poolAt(s, n.nameAt + j);
        v.name[len] = 0;
        return;
    }
}
// Two walks of the live tree, equal, under the guard; the projection of the second (and an optional view of one track).
static bool readTreePair318(Proj& p, uintptr_t activeRoot, uintptr_t viewObj, TView* view,
                            bool priorClip318, unsigned* walks318) {
    p.ok = false; p.error = "not_read"; p.count = 0; p.token = 0;
    if (view) { rc::resetInPlace(*view); view->cls = -1; }
    QueryPerformanceFrequency(&mr::freq); QueryPerformanceCounter(&mr::t0);
    bool stable = false; const char* err = nullptr;
    auto body = [&] {
        NativeRegionCacheScope regions;
        tr::verdictCount = 0; tr::identityMismatch = false; tr::identityWhy = nullptr; tr::fstringGated = false;
        if (!tr::pinsOk()) { err = tr::pinFailure; tr::identityMismatch = true; tr::identityWhy = tr::pinFailure; return; }
        tr::stackPins = tr::stackPinsOk();   // the folder links are read here too: a rename of a folder may be the first request of a session
        const uintptr_t rootPrimary = activeRoot - cg::kRootInPrimary;
        // The first observation of every clip page takes the ordinary fresh pair.
        // A later one ALWAYS takes a new full walk. Its predecessor, retained
        // only in this synchronous request, can replace one walk only when
        // all sameSnapshot fields agree. A difference gets a fresh second
        // observation, not a new rejection or a retry of any host call.
        if (!priorClip318) {
            if (walks318) ++*walks318;
            if (!tr::walk(tr::snaps[0], rootPrimary)) { err = tr::snaps[0].error; return; }
        }
        if (walks318) ++*walks318;
        if (!tr::walk(tr::snaps[1], rootPrimary)) { err = tr::snaps[1].error; return; }
        stable = tr::sameSnapshot(tr::snaps[0], tr::snaps[1]);
        if (priorClip318 && !stable) {
            if (walks318) ++*walks318;
            if (!tr::walk(tr::snaps[0], rootPrimary)) { err = tr::snaps[0].error; return; }
            stable = tr::sameSnapshot(tr::snaps[0], tr::snaps[1]);
        }
        if (!stable) err = "track_tree_changed_during_read";
    };
    if (!H16_GUARD(body, "host16_tracks_write_tree_read")) { p.error = "tracks_read_window_fault"; return false; }
    if (tr::identityMismatch) { latch("tracks_write", tr::identityWhy ? tr::identityWhy : "tracks_read_identity_mismatch"); wdrop("tracks_identity_mismatch"); p.error = tr::identityWhy ? tr::identityWhy : "tracks_read_identity_mismatch"; return false; }
    if (!stable) { p.error = err ? err : "track_tree_unreadable"; return false; }
    projectSnapshot(tr::snaps[1], p);
    if (view && viewObj) viewOf(tr::snaps[1], viewObj, *view);
    p.ok = true; p.error = nullptr; return true;
}
static bool readTree(Proj& p, uintptr_t activeRoot, uintptr_t viewObj = 0, TView* view = nullptr) {
    return readTreePair318(p,activeRoot,viewObj,view,false,nullptr);
}
static int findNode(const Proj& p, uintptr_t obj) { for (unsigned i = 0; i < p.count; ++i) if (p.n[i].obj == obj) return static_cast<int>(i); return -1; }
// rename: every node identical except the target's content (its name); the target keeps class, parent, place and all flags except display selection
// a folder's group track takes the folder's name with it (15 effect(): before.pair == after.pair, pairName == newName)
static const char* renameEffect(const Proj& b, const Proj& a, uintptr_t obj, const TView& after, const wchar_t* name, uintptr_t pair = 0, const TView* pairAfter = nullptr) {
    if (a.count != b.count) return "node_count_changed";
    bool seen = false;
    for (unsigned i = 0; i < a.count; ++i) {
        const PNode& x = b.n[i]; const PNode& y = a.n[i];
        if (x.obj != y.obj || x.parentObj != y.parentObj || x.index != y.index || x.cls != y.cls || x.kind != y.kind || boundFlags312(x) != boundFlags312(y)) return "tree_structure_or_flags_changed";
        if (x.obj == obj) { seen = true; continue; }
        if (pair && x.obj == pair) continue;
        if (x.content != y.content) return "another_node_changed";
    }
    if (pair && (!pairAfter || !pairAfter->found || !pairAfter->nameOk || wcscmp(pairAfter->name, name))) return "folder_group_track_name_differs_from_request";
    if (!seen || !after.found) return "target_missing_after";
    if (!after.nameOk) return "target_name_unreadable_after";
    if (wcscmp(after.name, name)) return "target_name_differs_from_request";
    return nullptr;
}
// add track: the before sequence with exactly one new leaf track of the wanted class at root level; selection may move
struct AddVerdict { const char* why = "not_checked"; uintptr_t added = 0; unsigned rootIndex = 0, selectionChanged = 0; };
static AddVerdict addEffect(const Proj& b, const Proj& a, int wantCls) {
    AddVerdict v;
    if (a.count != b.count + 1) { v.why = "node_count_did_not_grow_by_exactly_one"; return v; }
    unsigned i = 0, j = 0; bool inserted = false, shifted = false;
    while (i < a.count) {
        const PNode& y = a.n[i];
        if (j < b.count && b.n[j].obj == y.obj) {
            const PNode& x = b.n[j];
            if (x.parentObj != y.parentObj || x.cls != y.cls || x.kind != y.kind || x.content != y.content) { v.why = "an_existing_node_changed"; return v; }
            if ((x.flags & ~ttp::kSelectedBit) != (y.flags & ~ttp::kSelectedBit)) { v.why = "existing_flags_changed_beyond_selection"; return v; }
            if ((x.flags ^ y.flags) & ttp::kSelectedBit) ++v.selectionChanged;
            const bool rootSibling = y.parentObj == a.rootObj;
            if (x.index != y.index && !(rootSibling && shifted && y.index == x.index + 1)) { v.why = "existing_node_moved"; return v; }
            ++i; ++j; continue;
        }
        if (inserted || findNode(b, y.obj) >= 0) { v.why = "existing_nodes_reordered"; return v; }
        inserted = true; shifted = true;
        if (y.kind != static_cast<uint8_t>(tr::Kind::Track) || y.cls != wantCls) { v.why = "new_node_is_not_the_wanted_track_class"; return v; }
        if (y.parentObj != a.rootObj) { v.why = "new_track_not_at_root_level"; return v; }
        v.added = y.obj; v.rootIndex = y.index; ++i;
    }
    if (!inserted || j != b.count) { v.why = "no_new_track_found"; return v; }
    v.why = nullptr; return v;
}
// undo of an add: the before sequence again (exact = flags included; content = selection may differ)
static bool sameIgnoringSelection(const Proj& x, const Proj& y) {
    if (x.count != y.count) return false;
    for (unsigned i = 0; i < x.count; ++i) {
        const PNode& a = x.n[i]; const PNode& b = y.n[i];
        if (a.obj != b.obj || a.parentObj != b.parentObj || a.index != b.index || a.cls != b.cls || a.kind != b.kind || a.content != b.content ||
            (a.flags & ~ttp::kSelectedBit) != (b.flags & ~ttp::kSelectedBit)) return false;
    }
    return true;
}

// ── replies (the 15 shapes; 16 members appended) ──
static void emitView(FILE* f, const TView& v, const TView* pair = nullptr) {
    if (!v.found) { fputs("null", f); return; }
    fprintf(f, "{\"track_ref\":\"%llx\",\"parent_ref\":\"%llx\",\"event_path\":[", static_cast<unsigned long long>(v.obj + ttp::kGeneric), static_cast<unsigned long long>(v.parentObj + ttp::kGeneric));
    for (unsigned i = 0; i < v.depth; ++i) fprintf(f, "%s%u", i ? "," : "", v.path[i]);
    fputs("],\"name\":", f); if (v.nameOk) jw(f, v.name); else fputs("null", f);
    fputs(",\"associated_folder_name\":", f); if (pair && pair->found && pair->nameOk) jw(f, pair->name); else fputs("null", f);
    fputc('}', f);
}
static void refuse15(FILE* f, const char* why, const char* resolver = nullptr) {   // the 15 refusal shape, then the 16 members
    ++ws.refusals;
    fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":", f); js(f, why);
    if (resolver) { fputs(",\"live_observation_that_resolves_it\":", f); js(f, resolver); }
    fputs(",\"executed\":false,\"host_calls_this_request\":0,", f); emitLevelMembers(f);
    fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}
static void busy15(FILE* f, const char* why) {
    ++ws.busy; state.lastBusy = why; ++state.busyDeferrals;
    fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":\"host_busy\",\"busy_reason\":", f); js(f, why);
    fputs(",\"counted_as_failure\":false,\"retry\":\"later\",\"yielded_to_user\":true,\"executed\":false,\"host_calls_this_request\":0,", f);
    emitLevelMembers(f); fputs(",\"project_touched\":false}", f);
}
static void emitModified(FILE* f, int m) { fputs(m < 0 ? "null" : m ? "true" : "false", f); }

// ── W9: rename by ref ──
struct RenameReceipt {
    uint64_t observation=0, observationEpoch=0;
    uintptr_t window=0;
    bool pending = false, owned = false, verified = false, afterRead = false, undoAttempted = false;
    unsigned long long mutation = 0; unsigned pid = 0; uintptr_t root = 0, obj = 0, history = 0, entry = 0, node = 0, previousEntry = 0, previousNode = 0, epoch = 0;
    const char* uiOffers = "unknown"; uintptr_t gvtRva = 0; int modifiedBefore = -1;
    wchar_t name[256] = {}; wchar_t label[96] = {};
    TView before, after;
    uintptr_t pair = 0; TView pairBefore, pairAfter;   // a folder's group track
};
static RenameReceipt rr;
static const TView* pairView(const TView& v) { return rr.pair ? &v : nullptr; }
// The group track of the folder readTree has just read: 0 = none; false = 15's folder_sidecar_pair_unverified.
static bool folderPair(const TView& folder, uintptr_t& pair, TView& view) {
    pair = 0; rc::resetInPlace(view); view.cls = -1;
    if (strcmp(ttp::kTrackClasses[folder.cls].shortName, "MFolderTrack")) return true;
    for (unsigned i = 1; i < tr::snaps[1].count; ++i) {
        const tr::TNode& n = tr::nodeAt(tr::snaps[1], i);
        if (n.obj != folder.obj) continue;
        if (n.folderExt != tr::FxOk) return false;
        if (!n.groupTrack) return true;
        pair = n.groupTrack; viewOf(tr::snaps[1], pair, view);
        return view.found && view.nameOk && view.parentObj == folder.obj;
    }
    return false;
}
// The edit objects for a track rename (15: broker editAggregateID + the context of resolve(project, tree, track).parent),
// on the R17-W2 route: a FRESH PProjectEdit@16 from broker slot 3 (acquireAggregate: class, mode 0, no macro, refcount 1)
// and the PARENT's context from MRoot@152 slot 16 (acquireContext): null = the root context for a root-level track (15:
// slot 16(nullptr)), the folder's generic interface for a nested one. Both are counted in the W2 ledger (run.ledger) and
// released on every path. Gated by the W2 acquisition data flag (edit_object_acquisition_unconfirmed until O1..O6 are seen).
static uintptr_t renameParentEvent(const TView& v, uintptr_t rootObj) { return v.parentObj == rootObj ? 0 : v.parentObj + ttp::kGeneric; }
struct RenameRun { bool staged = false, submitted = false, released = false; const char* why = nullptr; unsigned calls = 0; int32_t modeResult = 0, setNameResult = 0; };
static RenameRun rrun;
using SetNameFn = int32_t (*)(void*, void*, const wchar_t*, void*);
static const char* classRefusal(int cls, const char*& resolver) {
    resolver = nullptr;
    if (cls < 0) return "track_class_unknown";
    const char* s = ttp::kTrackClasses[cls].shortName;
    namespace lcs = host16_track_lifecycle;
    if (!strcmp(s, "MFolderTrack") && !lcs::folderRenameOpen()) { resolver = lcs::kFolderRenameObservation; return lcs::kFolderRenameBlock; }
    if (ttp::kTrackClasses[cls].name == ttp::NameRule::ChannelOrChain && !lcs::channelRenameOpen()) { resolver = lcs::kChannelRenameObservation; return lcs::kChannelRenameBlock; }
    if (ttp::kTrackClasses[cls].name == ttp::NameRule::Unavailable) { resolver = "the automation track name getter decoded to a memory chain"; return "automation_track_name_readback_unavailable_on_16"; }
    if (ttp::kTrackClasses[cls].name == ttp::NameRule::ChainOrDefault) { resolver = "the localized default name of tempo / signature tracks read on 16"; return "track_name_readback_shows_a_localized_default_on_16"; }
    if (!renameClassOf(cls)) { resolver = "the class's generic slot 11 confirmed as the shared SetName 0x2743240 in the 16 file and added to the profile"; return "track_kind_has_no_known_rename_method"; }
    return nullptr;
}
static void report15(FILE* f, bool submitted, const char* error, const History& h0, const History& h1, bool h1Ok, unsigned long long calls, bool unchanged = false) {
    fprintf(f, "\"ok\":%s,\"submitted\":%s,\"submit_count\":%d,\"effect_verified\":%s,\"history_ownership\":%s,\"result_unknown\":%s,\"undo_available\":%s,\"retain_available\":%s,"
               "\"project_saved\":false,\"completion_log_committed\":false,\"expected_root\":\"%llx\",\"mutation_request_id\":\"%llu\",\"cubase_ui_offers_rename\":\"%s\",\"generic_vtable_rva\":\"%llx\",\"before\":",
            jb(rr.verified), jb(submitted), submitted ? 1 : 0, jb(rr.verified), jb(rr.owned), jb(!rr.verified && !unchanged), jb(rr.owned && rr.afterRead && (!rr.observation || rr.verified)), jb(rr.verified),
            static_cast<unsigned long long>(rr.root), rr.mutation, rr.uiOffers, static_cast<unsigned long long>(rr.gvtRva));
    emitView(f, rr.before, pairView(rr.pairBefore));
    fputs(",\"after\":", f); if (rr.afterRead) emitView(f, rr.after, pairView(rr.pairAfter)); else fputs("null", f);
    fputs(",\"error\":", f); js(f, error);
    fputs(",\"label\":", f); jw(f, rr.label);
    fprintf(f, ",\"undo_route_16\":\"Edit|Undo command (host native)\",\"host_results\":{\"set_mode\":%d,\"set_name\":%d,\"trusted\":false},\"history_before\":", rrun.modeResult, rrun.setNameResult);
    emitHistory(f, h0); fputs(",\"history_after\":", f); if (h1Ok) emitHistory(f, h1); else fputs("null", f);
    fputs(",\"modified_before\":", f); emitModified(f, h0.modified); fputs(",\"modified_after\":", f); emitModified(f, h1Ok ? h1.modified : -1);
    fputs(",", f); emitLedger(f);   // the W2 route's object ledger (aggregate / context obtained = released)
    fprintf(f, ",\"host_calls_this_request\":%llu,\"budget\":%u,", calls, kRenameBudget); emitLevelMembers(f);
    fprintf(f, ",\"project_touched\":%s,\"saved\":false,\"host_verified_on_build\":false}", jb(submitted));
}
struct TrackCommandReceipt { bool valid = false; unsigned long long serial = 0; uintptr_t root = 0, history = 0, entry = 0, node = 0, previousEntry = 0, previousNode = 0, epoch = 0, added = 0; wchar_t label[256] = {}; };
static TrackCommandReceipt tcr;

static void opRenameTrack(FILE* f, const char* op) {
    if (!needLevel(f, 9)) return;
    static twc::RenameRequest q; rc::resetInPlace(q);
    live_ui::Hold hold(argsOf(op),true);
    wchar_t oldName[256]={};
    if (!hold.valid || (hold.bound && !twc::hexName(hold.nameBytes,hold.nameSize,oldName)))
        return refuse15(f,"invalid_rename_guard_or_observation");
    if (!twc::parseRename(hold.args(), q) || q.pid != GetCurrentProcessId()) return refuse15(f, "current_PID_root_track_ref_and_valid_UTF8_name_required");
    if (rr.pending && projectClosed(rr.root)) rc::resetInPlace(rr);   // R19-I: as 15
    if (rr.pending) return refuse15(f, "finish_pending_receipts_before_track_rename");
    if (!requestIdNow) return refuse15(f, "bridge_request_id_unavailable");
    if (const char* refusal = hostCallRefusal()) return refuse15(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t; static History h0, h1, hc;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return refuse15(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != static_cast<uintptr_t>(q.root)) return refuse15(f, "active_project_or_rename_profile_mismatch");
    if (!guardedTransportMemory(t, g.activeRoot)) return refuse15(f, t.error ? t.error : "transport_memory_unavailable");
    if (!guardedHistory(h0, g.activeRoot)) { if (h0.mismatch) latch("w1_history", h0.error); return h0.error && !strcmp(h0.error, "history_changed_during_read") ? busy15(f, h0.error) : refuse15(f, h0.error); }
    const uintptr_t obj = static_cast<uintptr_t>(q.track) - ttp::kGeneric;
    static TView before, pairNow; uintptr_t pair = 0;
    if (!readTree(pNow, g.activeRoot, obj, &before)) return refuse15(f, pNow.error);   // read into pNow: a refusal keeps every receipt's frames
    if (!before.found) return refuse15(f, "track_ref_not_a_track_in_the_current_project_tree");
    const char* resolver = nullptr;
    if (const char* why = classRefusal(before.cls, resolver)) {
        if (!strcmp(why, "track_kind_has_no_known_rename_method")) {   // the 15 member names
            ++ws.refusals;
            fprintf(f, "\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":\"track_kind_has_no_known_rename_method\",\"generic_vtable_rva\":\"%llx\",\"track_class\":", static_cast<unsigned long long>(ttp::kTrackClasses[before.cls].vt32));
            js(f, ttp::kTrackClasses[before.cls].shortName); fputs(",\"live_observation_that_resolves_it\":", f); js(f, resolver);
            fputs(",\"executed\":false,\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
        }
        return refuse15(f, why, resolver);
    }
    if (!before.nameOk) return refuse15(f, "fresh_formal_track_and_name_snapshot_required");
    if (!folderPair(before, pair, pairNow)) return refuse15(f, "folder_sidecar_pair_unverified");   // 15 capture()
    if (q.ifName[0] && wcscmp(q.ifName,before.name))
        return refuse15(f,"track_name_changed_during_plugin_load");
    if (hold.bound && (wcscmp(oldName,before.name) || !hold.before(h0)))
        return refuse15(f,"track_name_history_or_user_changed");
    if (!wcscmp(before.name, q.name) && (!pair || !wcscmp(pairNow.name, q.name))) {   // the 15 no-op
        fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"no_op\":true,\"after\":", f); emitView(f, before, pair ? &pairNow : nullptr);
        fputs(",\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
    }
    // 15 p0_track_rename_operations.inc:243-248, 300-305: a history held open by a running take does not block; the result is proved by the names read back
    if (const char* busy = userBusy(&t, &h0, Take::Serve)) return busy15(f, busy);
    const bool takeOpen = t.recording.read && t.recording.value && h0.busy;
    const twp::RenameClass* rc5 = renameClassOf(before.cls);
    // the gates of every call this request can make, before the first one
    const uintptr_t generic = obj + ttp::kGeneric;
    bool gated = false;
    auto gates = [&] { NativeRegionCacheScope regions; gated = twbodies() && wbodiesOf(3) && twtarget(generic, rc5->target) != 0; };
    if (!H16_GUARD(gates, "host16_tracks_write_gates") || !gated) {
        ++ws.refusals;
        fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":\"target_rename_slot_or_formal_parent_context_unqualified\",\"gate\":", f); emitGateLog(f, true);
        fputs(",\"executed\":false,\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
    }
    if (const char* gate = editGateRefusal()) return refuse15(f, gate, gateResolver(gate));   // the W2 data flag: zero host calls
    const uintptr_t parentEvent = renameParentEvent(before, pNow.rootObj);
    pBefore = pNow; tcr.valid = false;   // from here the frames are this rename's (a track-command receipt cannot be checked any more)
    // the receipt (15: pending from here; value copies only, no host object retained)
    rc::resetInPlace(rr);
    rr.pending = true; rr.mutation = requestIdNow; rr.pid = q.pid; rr.root = g.activeRoot; rr.obj = obj; rr.history = h0.history; rr.epoch = ws.scopeEpoch;
    rr.previousEntry = h0.top.entry; rr.previousNode = h0.top.node; rr.uiOffers = rc5->uiOffersRename15; rr.gvtRva = ttp::kTrackClasses[before.cls].vt32;
    if (hold.bound) {
        rr.window=hold.window; rr.observation=live_ui::claim;
        rr.observationEpoch=live_ui::observationEpoch;
    }
    rr.modifiedBefore = h0.modified; wcscpy_s(rr.name, q.name); rr.before = before; rr.pair = pair; rr.pairBefore = pairNow;
    twc::renameLabel(rr.label, 96, GetCurrentProcessId(), rr.mutation);
    const unsigned long long callsBefore = state.hostCalls;
    rc::resetInPlace(rrun); rc::resetInPlace(run);
    uintptr_t aggU = 0, ctxU = 0;
    uintptr_t tMode = 0, tSubmit = 0, tSetName = 0;
    auto release = [&] {   // every path after an object was obtained: the context, then the aggregate (W2 ledger)
        if (rrun.released) return;
        if (ctxU) releaseCtx(ctxU);
        if (aggU) releaseAgg(aggU);
        rrun.released = true;
    };
    auto stage = [&] {
        NativeRegionCacheScope regions;
        if (const char* why = registryCheck(false, false)) { rrun.why = why; return; }   // the aggregate entry (memory) before the lookup
        if (!hold.before(h0)) { rrun.why="rename_handoff_before_staging"; return; }
        aggU = acquireAggregate();
        if (!aggU) { rrun.why = run.why ? run.why : "edit_aggregate_lookup_refused"; return; }
        ctxU = acquireContext(g.activeRoot, parentEvent);
        if (!ctxU) { rrun.why = run.why ? run.why : "parent_context_refused"; release(); return; }
        tMode = wtarget(aggU, "w.agg.setMode"); tSubmit = wtarget(aggU, "w.agg.submit"); tSetName = twtarget(generic, rc5->target);
        if (!tMode || !tSubmit || !tSetName) { rrun.why = "edit_aggregate_or_rename_call_gate_refused"; release(); return; }
        void* agg = reinterpret_cast<void*>(aggU);
        rrun.modeResult = reinterpret_cast<ModeFn>(callAddress(tMode))(agg, 0); wcall(); ++rrun.calls;
        if (rrun.modeResult != 0 || !modeIsZero(aggU)) { rrun.why = "supported_mode_zero_edit_aggregate_required"; release(); return; }
        if (hold.bound && (!beforeEditSubmit(9,t,h0,hc,Take::Serve) || !hold.before(hc) ||
            !readTree(pNow,g.activeRoot) || pNow.token!=pBefore.token || !hold.after(g.activeRoot))) {
            rrun.why="rename_handoff_before_set";release();return;
        }
        // never a null edit: SetName with a null / mode-2 edit renames DIRECTLY with no undo (decoded 0x2743240)
        rrun.setNameResult = reinterpret_cast<SetNameFn>(callAddress(tSetName))(reinterpret_cast<void*>(generic), reinterpret_cast<void*>(ctxU), q.name, agg); wcall(); ++rrun.calls;
        if (rrun.setNameResult != 0) { rrun.why = "host_rename_rejected(track_locked_or_invalid_context)"; release(); return; }
        if (!modeIsZero(aggU)) { rrun.why = "aggregate_mode_changed_during_staging"; release(); return; }
        rrun.staged = true;
    };
    if (!H16_GUARD(stage, "host16_tracks_write_rename_stage")) {
        state.hostFault = true; latch("w9_rename", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault"); rr.pending = false;
        fprintf(f, "\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":\"read_chain_guarded_fault_during_host_call\",\"state_unknown\":true,\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore);
        emitLevelMembers(f); fputs(",\"project_touched\":null,\"what_to_do\":\"look at Cubase: Edit menu shows the top undo entry; the bridge is latched\"}", f); return;
    }
    // precommit (15: captureActive + same + exactHistory): mode 0 queued the rename, nothing executed yet
    static TView check; static History hp;
    const char* precommit = nullptr;
    if (rrun.staged) {
        if (!readTree(pNow, g.activeRoot, obj, &check) || (hold.bound ? pNow.token!=pBefore.token : !sameBoundTree312(pNow,pBefore))) precommit = "staging_changed_the_track_tree_before_submit";
        else if (!beforeEditSubmit(9, t, h0, hp, Take::Serve)) precommit = "history_changed_or_busy_before_submit";
    }
    auto commit = [&] {
        NativeRegionCacheScope regions;
        if (rrun.staged && !precommit) {
            if (!granted(9) || !projectIsActiveRoot(g.activeRoot)) { rrun.why = "submit_project_is_not_the_active_mroot(would_reach_the_global_history)"; release(); return; }
            if (hold.bound && (!beforeEditSubmit(9,t,h0,hc,Take::Serve) || !hold.before(hc))) {
                rrun.why="rename_handoff_before_submit";release();return;
            }
            rrun.submitted = true; ++ws.editsSubmitted; ++tws.renamesSubmitted; wcall(); ++rrun.calls;
            reinterpret_cast<SubmitFn>(callAddress(tSubmit))(reinterpret_cast<void*>(aggU), reinterpret_cast<void*>(g.activeRoot), rr.label);
        }
        release();
    };
    if (!H16_GUARD(commit, "host16_tracks_write_rename_submit")) {
        state.hostFault = true; latch("w9_rename", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        fprintf(f, "\"ok\":false,\"submitted\":%s,\"submit_count\":%d,\"error\":\"read_chain_guarded_fault_during_host_call\",\"state_unknown\":true,\"result_unknown\":true,\"host_calls_this_request\":%llu,",
                jb(rrun.submitted), rrun.submitted ? 1 : 0, state.hostCalls - callsBefore);
        emitLevelMembers(f); fputs(",\"project_touched\":null,\"what_to_do\":\"look at Cubase: Edit menu shows the top undo entry; the bridge is latched\"}", f); return;
    }
    rrun.calls += run.calls;   // + the W2 route's lookup / context / releases
    if (!rrun.submitted) {   // 15: native_rename_queue_or_history_guard_refused_no_submit (the aggregate released, nothing reached the history)
        rr.pending = false; ++ws.refusals;
        fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":\"native_rename_queue_or_history_guard_refused_no_submit\",\"why\":", f); js(f, precommit ? precommit : rrun.why);
        fprintf(f, ",\"host_results\":{\"set_mode\":%d,\"set_name\":%d,\"trusted\":false},\"aggregate_released\":%s,\"nothing_reached_the_history\":true,\"host_calls_this_request\":%llu,\"gate\":",
                rrun.modeResult, rrun.setNameResult, jb(rrun.released), state.hostCalls - callsBefore);
        emitGateLog(f, true); fputc(',', f); emitLedger(f); fputc(',', f); emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
    }
    // readback: the tree (independent of the host's answers) and the history (our label on top, one step)
    rr.afterRead = freshProject(g.activeRoot, ws.scopeEpoch) && readTree(pAfter, g.activeRoot, obj, &rr.after);
    if (rr.afterRead && rr.pair) viewOf(tr::snaps[1], rr.pair, rr.pairAfter);
    const bool hOk = readSubmittedHistory(9, t, h0, h1, Take::Serve);
    const bool oneStep = hOk && !h1.busy && oneNewStep(h0, h1);
    const bool ownTop = oneStep && fullLabel(h1.top) && sameLabel(h1.top, rr.label);
    rr.owned = ownTop; rr.entry = ownTop ? h1.top.entry : 0; rr.node = ownTop ? h1.top.node : 0;
    const char* effect = rr.afterRead ? renameEffect(pBefore, pAfter, obj, rr.after, q.name, rr.pair, &rr.pairAfter) : (pAfter.error ? pAfter.error : "after_state_unreadable");
    const bool keptScope=hold.after(g.activeRoot);
    rr.verified = (ownTop || takeOpen) && !effect && keptScope;
    fold16::confirmSubmit222(h0, h1, rr.label, ownTop && rr.verified && !takeOpen);
    const bool inTake = takeOpen && !ownTop, unchanged = inTake && !rr.verified && rr.afterRead && pAfter.token == pBefore.token;
    if (hold.bound) {
        fprintf(f,"\"history_step_added\":%s,\"name_and_tree_match\":%s,\"scope_current\":%s,",
            jb(oneStep),jb(!effect),jb(keptScope));
    }
    if (ownTop && rr.verified) noteOwned(h1);
    if (rr.verified) ++tws.renamesVerified;
    wuse();
    if (inTake) {   // 15 :372-381: applied, or not applied, is known from the names and keeps no receipt; anything else keeps it
        const bool known = rr.verified || unchanged;
        fprintf(f, "\"undo_bracket\":\"unavailable_while_recording\",\"verified_by\":\"content_read_back\",\"receipt_kept\":%s,\"cubase_did_not_apply_while_recording\":%s,\"take_effect_unknown\":%s,", jb(!known), jb(unchanged), jb(!known));
        report15(f, true, rr.verified ? nullptr : unchanged ? "cubase_did_not_apply_the_rename_while_recording" : "track_rename_outcome_requires_review", h0, h1, hOk, state.hostCalls - callsBefore, unchanged);
        if (known) rc::resetInPlace(rr);
        return;
    }
    const char* error = rr.verified ? nullptr : !keptScope ? "rename_scope_changed_after_submit" : !oneStep ? "track_rename_outcome_requires_review(history_did_not_grow_by_exactly_one)" : !ownTop ? "track_rename_outcome_requires_review(our_label_is_not_the_history_top)" : effect;
    (void)hc;
    report15(f, true, error, h0, h1, hOk, state.hostCalls - callsBefore);
}

static bool controlArgs(FILE* f, const char* op, bool acknowledge, unsigned& pid, unsigned long long& root, unsigned long long& mutation) {
    if (!twc::parseControl(argsOf(op), pid, root, mutation, acknowledge) || pid != GetCurrentProcessId() || !rr.pending || rr.root != static_cast<uintptr_t>(root) || rr.mutation != mutation) {
        refuse15(f, "matching_PID_root_and_original_track_rename_request_required"); return false;
    }
    return true;
}
static void opRetainRename(FILE* f, const char* op) {   // bridge-local: no host call, no level needed (a receipt is never stranded)
    unsigned pid = 0; unsigned long long root = 0, mutation = 0;
    if (!controlArgs(f, op, false, pid, root, mutation)) return;
    if (!rr.owned || rr.undoAttempted) return refuse15(f, "owned_track_rename_receipt_required");
    if (!rr.verified) return refuse15(f, "verified_track_rename_effect_required_for_retain");
    fprintf(f, "\"ok\":true,\"receipt_released\":true,\"project_content_changed\":false,\"history_command_called\":false,\"mutation_request_id\":\"%llu\",\"undo_owner\":{\"project_root\":\"%llx\",\"history\":\"%llx\",\"entry\":\"%llx\",\"label\":",
            mutation, root, static_cast<unsigned long long>(rr.history), static_cast<unsigned long long>(rr.entry));
    jw(f, rr.label);
    fputs("},\"host_calls_this_request\":0}", f);
    rc::resetInPlace(rr);
}
static void opAcknowledgeRename(FILE* f, const char* op) {   // reads the tree (memory), no host call
    unsigned pid = 0; unsigned long long root = 0, mutation = 0;
    if (!controlArgs(f, op, true, pid, root, mutation)) return;
    if (rr.verified && !rr.undoAttempted) return refuse15(f, "verified_rename_uses_retain_or_undo");
    static Registry g; static TView now;
    static TView pairNow;
    const bool read = !hostCallRefusal() && guardedRegistry(g) && g.activeRoot == rr.root && readTree(pNow, g.activeRoot, rr.obj, &now);
    if (read && rr.pair) viewOf(tr::snaps[1], rr.pair, pairNow);
    const char* frame = !read ? "unknown" : pNow.token == pBefore.token ? "before_matches" : (!renameEffect(pBefore, pNow, rr.obj, now, rr.name, rr.pair, &pairNow) ? "requested_name_matches" : "different");
    fprintf(f, "\"ok\":true,\"receipt_released\":true,\"unknown_effect_acknowledged\":true,\"current_frame_state\":\"%s\",\"project_content_changed\":false,\"history_command_called\":false,\"current\":", frame);
    if (read) emitView(f, now, pairView(pairNow)); else fputs("null", f);
    fputs(",\"host_calls_this_request\":0}", f);
    rc::resetInPlace(rr);
}
// Edit|Undo of our own top entry (the S2 route), inside a guard. Shared by the rename undo and the track-command undo.
static bool treeStillCurrent(uintptr_t root, const void* context) {
    const auto token = *static_cast<const uint64_t*>(context);
    return freshProject(root, ws.scopeEpoch) && readTree(pNow, root) && pNow.token == token;
}
static void undoTop16(CmdRun& r, bool& faulted, const History& before, const TransportMemory& t, uint64_t token,
                      const CommandSubject* subject = nullptr, const uint64_t* mix = nullptr) {
    const CommandSubject tree{treeStillCurrent, &token, "track_tree_changed_before_undo"};
    rc::resetInPlace(r); faulted = false;
    static Cmd c;
    bool gated = false;
    auto body = [&] { NativeRegionCacheScope regions; gated = commandService(c); if (gated) runCommand(c, "Edit", "Undo", r, before.root, &before, &t, mix, subject ? subject : &tree); };
    if (!H16_GUARD(body, "host16_tracks_write_undo")) { state.hostFault = true; latch("w9_undo", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault"); faulted = true; return; }
    if (!gated) r.why = c.why;
    if (r.executed) ++ws.undosExecuted;
}
static void opUndoRename(FILE* f, const char* op) {
    unsigned pid = 0; unsigned long long root = 0, mutation = 0;
    if (!needLevel(f, 9)) return;
    live_ui::Hold hold(op);
    if (!hold.valid) return refuse15(f,"invalid_rename_undo_observation");
    if (!controlArgs(f, hold.args(), false, pid, root, mutation)) return;
    if (rr.observation && (!rr.verified || !hold.bound || rr.observation!=live_ui::claim ||
        rr.window!=hold.window || rr.observationEpoch!=live_ui::observationEpoch))
        return refuse15(f,"rename_undo_requires_original_observation");
    if (!rr.owned || rr.undoAttempted) return refuse15(f, "owned_track_rename_receipt_required");
    if (const char* refusal = hostCallRefusal()) return refuse15(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t; static History h0, h1; static TView now;
    if (!guardedRegistry(g) || g.activeRoot != rr.root) return refuse15(f, "owned_rename_history_or_after_state_changed_no_Undo");
    if (!guardedTransportMemory(t, g.activeRoot)) return refuse15(f, t.error ? t.error : "transport_memory_unavailable");
    const bool hOk = guardedHistory(h0, g.activeRoot);
    if (!rr.afterRead || !hOk || !hold.before(h0) || !receiptHistoryTop(rr, h0) ||
        !readTree(pNow, g.activeRoot, rr.obj, &now) || pNow.token != pAfter.token) return refuse15(f, "owned_rename_history_or_after_state_changed_no_Undo");
    if (const char* busy = userBusy(&t, &h0, Take::Refuse)) return busy15(f, busy);   // 15 control(): exactHistory without takeOk
    const unsigned long long callsBefore = state.hostCalls;
    static CmdRun r; bool faulted = false;
    undoTop16(r, faulted, h0, t, pNow.token);
    rr.undoAttempted = r.attempted;
    if (faulted) {
        fprintf(f, "\"ok\":false,\"native_undo_called\":%s,\"result_unknown\":%s,\"native_undo_verified\":false,\"restored\":false,\"after\":null,\"error\":\"read_chain_guarded_fault_during_host_call\",\"host_calls_this_request\":%llu,", jb(r.attempted), jb(r.attempted), state.hostCalls - callsBefore);
        emitLevelMembers(f); fputs(",\"project_touched\":null}", f); return;
    }
    const bool hBack = r.executed && readSubmittedHistory(9, t, h0, h1, Take::Refuse) && confirmMove(r, h0, h1, true, false) && h1.top.entry == rr.previousEntry && h1.top.node == rr.previousNode && h1.redo.entry == rr.entry && sameLabel(h1.redo, rr.label);
    const bool read = hBack && readTree(pNow, g.activeRoot, rr.obj, &now);
    static TView pairNow; if (read && rr.pair) viewOf(tr::snaps[1], rr.pair, pairNow);
    const bool treeRestored = hBack && read && pNow.token == pBefore.token;
    const bool keptScope = hold.after(g.activeRoot);
    const bool restored = treeRestored && keptScope;
    if (hold.bound) {
        fprintf(f,"\"tree_restored\":%s,\"scope_current\":%s,",jb(treeRestored),jb(keptScope));
    }
    if (restored) { prove(ws.stepRename, g.activeRoot); }   // the W11 proof: a W9 rename whose Edit|Undo restored the exact prior tree
    if (restored) if (Owned* o = ownedEntry(h0, h0.top)) o->undoWitness = h1.token;
    wuse();
    fprintf(f, "\"ok\":%s,\"native_undo_called\":%s,\"native_undo_verified\":%s,\"restored\":%s,\"after\":", jb(restored), jb(r.executed), jb(restored), jb(restored));
    if (read) emitView(f, now, pairView(pairNow)); else fputs("null", f);
    fprintf(f, ",\"undo_route\":\"Edit|Undo command (host native)\",\"is_enabled_raw\":%d,\"host_result\":%d,\"host_result_trusted\":false,\"history_back_at_previous_entry\":%s,\"why\":",
            r.enabledRaw, r.result, jb(hBack));
    js(f, restored ? nullptr : !r.executed ? (r.why ? r.why : "edit_undo_not_executed") : !keptScope ? "rename_scope_changed_during_undo" : !hBack ? "history_not_back_at_the_previous_entry" : "track_tree_not_restored_to_the_prior_state");
    fputs(",\"modified_before_rename\":", f); emitModified(f, rr.modifiedBefore); fputs(",\"modified_now\":", f); emitModified(f, hBack ? h1.modified : -1);
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f);
    fprintf(f, ",\"result_unknown\":%s,\"project_touched\":%s,\"saved\":false,\"host_verified_on_build\":false}", jb(r.attempted && !restored), jb(r.attempted));
    if (restored) rc::resetInPlace(rr);
}

// ── W10: command-route global track creation (S2 whitelist rows with minLevel 10; reached from opExecuteCommand) ──
static void opTrackCommand(FILE* f, const char* args, const wc::Command* cmd, const char* category, const char* name) {
    const twp::TrackCommand* tc = nullptr;
    for (const auto& x : twp::kTrackCommands) if (!strcmp(x.category, category) && !strcmp(x.name, name)) tc = &x;
    if (!tc) return refuseWrite(f, "track_command_not_in_the_tracks_profile");
    const int wantCls = trackClassIndex(tc->trackClass);
    if (wantCls < 0) return refuseWrite(f, "track_command_class_not_in_the_tracks_read");
    uint64_t root = 0, token = 0;
    if (!argHex(args, "expected_root", root)) return refuseWrite(f, "expected_root_required");
    if (!argHex(args, "expected_history", token)) return refuseWrite(f, "expected_history_token_required_for_history_commands");
    if (rr.pending && projectClosed(rr.root)) rc::resetInPlace(rr);   // R19-I: as 15
    if (rr.pending) return refuseWrite(f, "finish_pending_receipts_before_track_creation(track_rename_receipt_pending)");
    if (const char* refusal = hostCallRefusal()) return refuseWrite(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t0; static History h0, h1;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return refuseWrite(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != root) return refuseWrite(f, "expected_root_is_not_the_active_project");
    if (!guardedTransportMemory(t0, g.activeRoot)) return refuseWrite(f, t0.error ? t0.error : "transport_memory_unavailable");
    if (!guardedHistory(h0, g.activeRoot)) { if (h0.mismatch) latch("w1_history", h0.error); return h0.error && !strcmp(h0.error, "history_changed_during_read") ? wbusy(f, h0.error) : refuseWrite(f, h0.error); }
    if (token != h0.token) return refuseWrite(f, "history_changed_since_read_stale_token");
    if (!readTree(pNow, g.activeRoot)) return refuseWrite(f, pNow.error);   // read into pNow: a refusal keeps the receipt's frames
    for (unsigned i = 1; i < pNow.count; ++i) if (pNow.n[i].kind == static_cast<uint8_t>(tr::Kind::Track) && pNow.n[i].cls == wantCls)
        return refuseWrite(f, "a_chord_track_already_exists(cubase_allows_one_per_project)");
    if (const char* busy = userBusy(&t0, &h0, Take::Refuse)) return wbusy(f, busy);   // 15 track_factory_create.inc:170, historyBusy
    if (ws.receiptSerial == ~0ull) return refuseWrite(f, "receipt_serial_exhausted");
    if (!h0.countsComplete) return refuseWrite(f, "project_history_incomplete_no_command");
    const CommandSubject tree{treeStillCurrent, &pBefore.token, "track_tree_changed_before_execute"};
    pBefore = pNow; tcr.valid = false;   // from here the frames are this command's
    const unsigned long long callsBefore = state.hostCalls;
    static Cmd c; static CmdRun r; rc::resetInPlace(r);
    bool gated = false;
    auto body = [&] { NativeRegionCacheScope regions; gated = commandService(c); if (gated) runCommand(c, category, name, r, g.activeRoot, &h0, &t0, nullptr, &tree); };
    if (!H16_GUARD(body, "host16_tracks_write_command")) {
        state.hostFault = true; latch("w10_track_command", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        return commandFault(f, r);
    }
    if (!gated) { if (c.why && strstr(c.why, "mismatch")) latch("w10_track_command", c.why); fputs("\"ok\":false,\"error\":", f); js(f, c.why); fputs(",\"executed\":false,\"host_calls_this_request\":0,\"gate\":", f); emitGateLog(f, true); fputs(",\"project_touched\":false}", f); return; }
    if (r.executed) ++tws.trackCommandsExecuted;
    const bool hOk = readSubmittedHistory(10, t0, h0, h1, Take::Refuse);
    const bool aOk = hOk && readTree(pAfter, g.activeRoot);
    const bool oneStep = hOk && oneNewStep(h0, h1);
    AddVerdict v; if (aOk) v = addEffect(pBefore, pAfter, wantCls); else v.why = hOk ? pAfter.error : "track_command_project_or_history_changed";
    const bool ok = r.executed && oneStep && aOk && !v.why && fullLabel(h1.top) && freshProject(g.activeRoot, r.epoch);
    // AddTrack has no request-specific label. If its observed effect differs,
    // an extra history entry alone never authorizes a global Edit|Undo.
    if (ok) {
        rc::resetInPlace(tcr);
        noteOwned(h1);   // R19-I (F1)
        tcr.valid = true; tcr.serial = ++ws.receiptSerial; tcr.root = g.activeRoot; tcr.history = h1.history; tcr.epoch = ws.scopeEpoch; tcr.entry = h1.top.entry; tcr.node = h1.top.node;
        tcr.previousEntry = h0.top.entry; tcr.previousNode = h0.top.node; tcr.added = v.added;
        if (h1.top.label.ok) wcscpy_s(tcr.label, h1.top.label.text);
    }
    wuse();
    fprintf(f, "\"ok\":%s,\"executed\":%s,\"command\":{\"category\":", jb(ok), jb(r.executed)); js(f, category); fputs(",\"name\":", f); js(f, name);
    fputs("},\"readback\":", f); js(f, cmd->readback);
    fprintf(f, ",\"is_enabled_raw\":%d,\"enabled\":%s,\"host_result\":%d,\"host_result_trusted\":false,\"effect_observed\":%s,\"effect_why\":", r.enabledRaw, jb(r.enabled), r.result, jb(ok));
    js(f, !r.executed ? r.why : ok ? nullptr : !oneStep ? "history_did_not_grow_by_exactly_one(queued_refused_or_dialog)" : v.why);
    fputs(",\"track\":", f);
    if (ok) { fprintf(f, "{\"track_ref\":\"%llx\",\"class\":", static_cast<unsigned long long>(v.added + ttp::kGeneric)); js(f, tc->trackClass); fprintf(f, ",\"root_index\":%u}", v.rootIndex); }
    else fputs("null", f);
    fprintf(f, ",\"selection_changed_tracks\":%u,\"one_history_step\":%s,\"history_before\":", v.selectionChanged, jb(oneStep)); emitHistory(f, h0);
    fputs(",\"history_after\":", f); if (hOk) emitHistory(f, h1); else fputs("null", f);
    fputs(",\"modified_before\":", f); emitModified(f, h0.modified); fputs(",\"modified_after\":", f); emitModified(f, hOk ? h1.modified : -1);
    fprintf(f, ",\"rolled_back\":false,\"rollback_restored\":false,\"state_unknown\":%s,\"automatic_undo\":false,\"receipt\":", jb(r.attempted && !ok));
    if (ok) fprintf(f, "{\"serial\":%llu,\"undo\":\"undo_16_track_command:receipt=%llu:expected_root=%llx\"}", tcr.serial, tcr.serial, static_cast<unsigned long long>(g.activeRoot));
    else fputs("null", f);
    fprintf(f, ",\"host_calls_this_request\":%llu,\"budget\":%u,", state.hostCalls - callsBefore, kTrackCommandBudget); emitLevelMembers(f);
    fprintf(f, ",\"project_touched\":%s,\"saved\":false,\"host_verified_on_build\":false}", jb(r.executed));
}
static void opUndoTrackCommand(FILE* f, const char* op) {
    if (!needLevel(f, 10)) return;
    const char* args = argsOf(op);
    static const char* const keys[] = {"receipt", "expected_root"};
    if (!wc::onlyKeys(args, keys, 2)) return refuseWrite(f, "unknown_section_in_undo_request");
    const char* s = nullptr; size_t n = 0; int count = 0; long long serial = 0; uint64_t root = 0;
    if (!wc::sectionValue(args, "receipt", s, n, count) || !wc::parseInt(s, n, 1, 0x7fffffffffffffffLL, serial)) return refuseWrite(f, "receipt_serial_required");
    if (!argHex(args, "expected_root", root)) return refuseWrite(f, "expected_root_required");
    if (!tcr.valid || tcr.serial != static_cast<unsigned long long>(serial)) return refuseWrite(f, "no_such_receipt(only_the_last_verified_track_command_is_kept)");
    if (const char* refusal = hostCallRefusal()) return refuseWrite(f, refusal);
    gateLogReset();
    static Registry g; static TransportMemory t; static History h0, h1;
    if (!guardedRegistry(g)) return refuseWrite(f, g.error ? g.error : "registry_unavailable");
    if (!g.activeRoot || g.activeRoot != root || root != tcr.root) return refuseWrite(f, "expected_root_is_not_the_receipts_project");
    if (!guardedTransportMemory(t, g.activeRoot)) return refuseWrite(f, t.error ? t.error : "transport_memory_unavailable");
    if (!guardedHistory(h0, g.activeRoot)) return refuseWrite(f, h0.error);
    if (!receiptHistoryTop(tcr, h0)) return refuseWrite(f, "our_entry_is_not_the_history_top(another_edit_came_after)");
    if (!readTree(pNow, g.activeRoot) || !sameIgnoringSelection(pNow, pAfter)) return refuseWrite(f, "track_tree_changed_since_the_command_stale_receipt");
    if (const char* busy = userBusy(&t, &h0, Take::Refuse)) return wbusy(f, busy);   // 15 track_factory_undo.inc:119, historyBusy
    const unsigned long long callsBefore = state.hostCalls;
    static CmdRun r; bool faulted = false;
    undoTop16(r, faulted, h0, t, pNow.token);
    if (r.attempted) tcr.valid = false;
    if (faulted) return commandFault(f, r);
    const bool hBack = r.executed && readSubmittedHistory(10, t, h0, h1, Take::Refuse) && confirmMove(r, h0, h1, true, false) && h1.top.entry == tcr.previousEntry && h1.top.node == tcr.previousNode && h1.redo.entry == tcr.entry;
    const bool read = hBack && readTree(pNow, g.activeRoot);
    const bool content = read && sameIgnoringSelection(pNow, pBefore), exact = read && pNow.token == pBefore.token;
    const bool ok = hBack && content;
    if (ok) if (Owned* o = ownedEntry(h0, h0.top)) o->undoWitness = h1.token;
    if (ok) tcr.valid = false;
    if (ok && exact && granted(10)) prove(ws.stepRung[10], g.activeRoot);   // recorded (no rung stands on it): a W10 track command undone to the exact prior tree
    wuse();
    fprintf(f, "\"ok\":%s,\"undo_route\":\"Edit|Undo command (host native)\",\"edit_undo_executed\":%s,\"is_enabled_raw\":%d,\"host_result\":%d,\"host_result_trusted\":false,\"history_back_at_previous_entry\":%s,\"restored_exact\":%s,\"restored_content\":%s,\"why\":",
            jb(ok), jb(r.executed), r.enabledRaw, r.result, jb(hBack), jb(exact), jb(content));
    js(f, ok ? nullptr : !r.executed ? (r.why ? r.why : "edit_undo_not_executed") : !hBack ? "history_not_back_at_the_previous_entry" : "track_tree_not_restored_to_the_prior_state");
    fputs(",\"history_before\":", f); emitHistory(f, h0); fputs(",\"history_after\":", f); if (r.executed && h1.ok) emitHistory(f, h1); else fputs("null", f);
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f);
    fprintf(f, ",\"result_unknown\":%s,\"project_touched\":%s,\"saved\":false,\"host_verified_on_build\":false}", jb(r.attempted && !ok), jb(r.attempted));
}

// ── R18-B second pass: the op families above W10, each in its own files (own generated profile, own harness section).
// A family owns its op ids (wired or refused with its own reason): the core kOps rows of the same ids are shadowed.
// R19-I: constant tables of function pointers live in their own .rdata group. The frame / inert-path gates read 16 slots past
// every constant whose address is taken; a function-pointer table that the linker happens to place right after such a constant
// (it did: the host-resolution retry delays) would count as reachable from there. The group keeps them apart in every link.
#pragma section(".rdata$zz", read)
#define HOST16_FNTABLE __declspec(allocate(".rdata$zz"))
struct TrackFamily {
    const char* name; unsigned rung; bool usesEditAggregate;
    bool (*owns)(const char* op, size_t n);
    bool (*dispatch)(FILE* f, const char* op, size_t n);
    bool (*report)(FILE* f);                         // the report-only rows (members of its own); true = every row matches
    void (*ladderWired)(FILE* f, bool& comma);
    const twc::OpRow* rows; size_t rowCount;         // coverage rows of its op ids
};
#include "host16_tracks_write_transport.inc"   // W5: set_transport_locators (R18-B second pass)
#include "host16_tracks_write_arrange.inc"     // W11: markers, MIDI parts, audio events (R18-B second pass)
#include "host16_tracks_write_structure.inc"   // W12: track create by factory, reorder, move to folder (R18-B second pass)
#include "host16_track_management.inc"     // P6: exact ids, never a generic command
static const TrackFamily* const kFamilies[] = {&kFamilyTransport, &kFamilyArrange, &kFamilyStructure};
static const twc::OpRow* familyRow(const char* op, size_t n) {
    for (const TrackFamily* fam : kFamilies) for (size_t i = 0; i < fam->rowCount; ++i) if (strlen(fam->rows[i].op) == n && !memcmp(fam->rows[i].op, op, n)) return &fam->rows[i];
    return nullptr;
}
// ── refused 15 op ids and the coverage table (no host call, any level) ──
static void opRefusedTrackOp(FILE* f, const twc::OpRow& row) {
    ++tws.refusedOps; ++ws.refusals;
    fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":\"not_wired_on_16\",\"operation\":", f); js(f, row.op);
    fputs(",\"family\":", f); js(f, row.family); fputs(",\"reason\":", f); js(f, row.reason);
    fputs(",\"live_observation_that_resolves_it\":", f); js(f, row.resolver);
    fputs(",\"executed\":false,\"write_attempted\":false,\"host_calls_this_request\":0,", f); emitLevelMembers(f);
    fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}
static void opTrackCoverage(FILE* f, const char* op) {
    if (*argsOf(op)) return refuseWrite(f, "inspect_track_write_coverage_takes_no_arguments");
    fputs("\"ok\":true,\"read_only\":true,\"operations\":[", f);
    bool first = true;
    // A lifecycle handler opened in the current build owns its verb before
    // the older fallback refusal. Same condition as structureOwns, no host call.
    auto row = [&](const twc::OpRow& fallback) {
        twc::OpRow r = fallback;
        if (lifecycleOpen(r.op, strlen(r.op))) {
            r.wiring = twc::Wiring::Wired;
            r.reason = r.resolver = nullptr;
            const bool preview = !strncmp(r.op,"preview_",8) || !strncmp(r.op,"inspect_",8);
            const bool isReceipt204 = !strcmp(r.op,"retain_track_color_edit") || !strcmp(r.op,"acknowledge_unverified_track_color_edit");
            r.rung = isReceipt204 ? 0 : preview ? 2 : 12;
        }
        if (!first) fputc(',', f); first = false;
        fputs("{\"operation\":", f); js(f, r.op); fputs(",\"family\":", f); js(f, r.family);
        fprintf(f, ",\"wired\":%s,\"write_level\":", jb(r.wiring == twc::Wiring::Wired)); if (r.rung) fprintf(f, "%u", r.rung); else fputs("null", f);
        fputs(",\"reason\":", f); js(f, r.reason); fputs(",\"live_observation\":", f); js(f, r.resolver); fputc('}', f);
    };
    for (const TrackFamily* fam : kFamilies) for (size_t i = 0; i < fam->rowCount; ++i) row(fam->rows[i]);   // the families' own rows first
    for (size_t i = 0; i < twc::kOpCount; ++i) if (!familyRow(twc::kOps[i].op, strlen(twc::kOps[i].op))) row(twc::kOps[i]);   // then the core rows not shadowed
    fputs("],\"rename_classes\":[", f);
    for (size_t i = 0; i < sizeof(twp::kRenameClasses) / sizeof(twp::kRenameClasses[0]); ++i) {
        const auto& c = twp::kRenameClasses[i];
        if (i) fputc(',', f);
        fputs("{\"class\":", f); js(f, c.shortName); fputs(",\"call_target\":", f); js(f, c.target); fputs(",\"cubase_ui_offers_rename_15\":", f); js(f, c.uiOffersRename15); fputc('}', f);
    }
    fputs("],\"track_commands\":[", f);
    for (size_t i = 0; i < sizeof(twp::kTrackCommands) / sizeof(twp::kTrackCommands[0]); ++i) {
        const auto& c = twp::kTrackCommands[i];
        if (i) fputc(',', f);
        fputs("{\"category\":", f); js(f, c.category); fputs(",\"name\":", f); js(f, c.name); fputs(",\"track_class\":", f); js(f, c.trackClass); fputs(",\"evidence\":", f); js(f, c.evidence); fputc('}', f);
    }
    fputs("],\"read_gaps\":[", f);
    for (size_t i = 0; i < twc::kReadGapCount; ++i) {
        const auto& r = twc::kReadGaps[i];
        if (i) fputc(',', f);
        fputs("{\"field\":", f); js(f, r.field); fprintf(f, ",\"confirmed\":%s,\"reason\":", jb(r.confirmed)); js(f, r.reason); fputs(",\"live_observation\":", f); js(f, r.resolver); fputc('}', f);
    }
    fprintf(f, "],\"receipts\":{\"track_rename_pending\":%s,\"track_command\":", jb(rr.pending));
    if (tcr.valid) fprintf(f, "{\"serial\":%llu}", tcr.serial); else fputs("null", f);
    fprintf(f, "},\"counters\":{\"renames_submitted\":%llu,\"renames_verified\":%llu,\"track_commands_executed\":%llu,\"rollbacks\":%llu,\"refused_ops\":%llu},", tws.renamesSubmitted, tws.renamesVerified, tws.trackCommandsExecuted, tws.rollbacks, tws.refusedOps);
#ifdef HOST16_WRITE_TEST_CONFIRM   // R18-B: the offline harness overrides (the W2 data flag / buttons); the acquisition itself is the W2 route
    fputs("\"offline_test_hooks_compiled\":true,", f);
#else
    fputs("\"offline_test_hooks_compiled\":false,", f);
#endif
    emitLevelMembers(f); fputs(",\"host_calls_this_request\":0,\"host_verified_on_build\":false}", f);
}

// ── the report-only pass (called by opWriteTargets; no host call): rung 9 / 10 approvals ──
static void trackRenameAddReport317(FILE* f, bool* stageOk) {
    fputs(",\"track_write_targets\":[", f);
    bool stage9 = state.report.passed, stage10 = state.report.passed, pins = false, chord = false, strings = true;
    for (size_t i = 0; i < twp::kTrackWriteTargetCount; ++i) {
        const auto& e = twp::kTrackWriteTargets[i];
        cg::GateResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = cg::check(state.report.image, state.base, 0, &e, e.role == calls::Role::Call, Reader{}, state.base + e.vtableRva); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_tracks_write_report_gate")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        if (!r.ok) stage9 = false;
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, e.id); fprintf(f, ",\"stage\":%u,\"role\":", twp::kTrackWriteTargetStage[i]); js(f, cg::roleName(e.role));
        fprintf(f, ",\"class_ok\":%s,\"vtable_ok\":%s,\"slot_ok\":%s,\"pin_ok\":%s,\"body_ok\":%s,\"target_ok\":%s,\"why\":", jb(r.classOk), jb(r.vtableOk), jb(r.slotOk), jb(r.pinOk), jb(r.bodyOk), jb(r.ok));
        js(f, r.why); fputc('}', f);
    }
    fputs("],\"track_write_bodies\":[", f);
    for (size_t i = 0; i < sizeof(twp::kTrackWriteBodies) / sizeof(twp::kTrackWriteBodies[0]); ++i) {
        cg::BodyResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = twbody(twp::kTrackWriteBodies[i]); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_tracks_write_report_body")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        if (!r.ok) stage9 = false;
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, twp::kTrackWriteBodies[i].id); fprintf(f, ",\"stage\":9,\"pin_ok\":%s,\"digest_ok\":%s,\"why\":", jb(r.pinOk), jb(r.bodyOk)); js(f, r.why); fputc('}', f);
    }
    auto w10 = [&] {
        NativeRegionCacheScope regions;
        pins = tr::pinsOk();
        const int ci = trackClassIndex("MChordTrackEvent");
        const char* why = nullptr;
        chord = ci >= 0 && rc::rttiIs(state.report.image, state.base + ttp::kTrackClasses[ci].vt0, ttp::kTrackClasses[ci].rtti, 0, Reader{}, &why);
        for (const auto& c : twp::kTrackCommands) {
            char got[32] = {}; const size_t len = strlen(c.name) + 1;
            if (len > sizeof(got) || !rd(state.base + c.nameStringRva, got, len) || memcmp(got, c.name, len)) strings = false;
        }
    };
    if (!state.report.passed || !H16_GUARD(w10, "host16_tracks_write_report_w10")) { pins = chord = false; strings = false; }
    stage10 = stage10 && pins && chord && strings;
    stageOk[9] = stage9 && stageOk[3];   // the rename also uses the aggregate rows of W3
    stageOk[10] = stage10 && stageOk[2];   // the add track is an S2 command; its readback is the tracks walk
    fprintf(f, "],\"track_w10_checks\":{\"tracks_read_pins\":%s,\"chord_track_class\":%s,\"command_names_in_file\":%s}", jb(pins), jb(chord), jb(strings));
}
static void trackReport(FILE* f, bool* stageOk, bool onlyW2) {
    if (!onlyW2) trackRenameAddReport317(f,stageOk);
    const bool registryReady = freport(f, "p7_command_catalog", p7::catalogGate, p7::catalogStages);
    fprintf(f, ",\"p7_catalog_profile_matches\":%s",jb(registryReady));
    // This single-level report still needs the W2 management rows.
    // The family functions below populate only W5/W11/W12 and use W3.
    if (onlyW2) {
        managementReport(f,stageOk);
        return;
    }
    for (const TrackFamily* fam : kFamilies) stageOk[fam->rung] = fam->report(f) && (!fam->usesEditAggregate || stageOk[3]);   // a family rung: its own rows (+ the W2 aggregate rows when it edits)
    managementReport(f,stageOk);
    fprintf(f, ",\"track_stage_targets_match\":{\"9\":%s,\"10\":%s,\"5\":%s,\"11\":%s,\"12\":%s}", jb(stageOk[9]), jb(stageOk[10]), jb(stageOk[5]), jb(stageOk[11]), jb(stageOk[12]));
}
static void trackLadderWired(FILE* f, unsigned stage, bool& comma) {
    if (stage == 2 || stage == 5) {
        const auto& extra = (stage == 2 ? p7::catalogGate : p7::cycleGate);
        for (size_t i = 0; i < extra.count; ++i) { if (comma) fputc(',', f); comma = true; js(f,extra.rows[i].id); }
    }
    for (size_t i = 0; i < twp::kTrackWriteTargetCount; ++i) if (twp::kTrackWriteTargetStage[i] == stage) { if (comma) fputc(',', f); comma = true; js(f, twp::kTrackWriteTargets[i].id); }
    if (stage == 10) for (const auto& c : twp::kTrackCommands) { if (comma) fputc(',', f); comma = true; fputc('"', f); fputs(c.category, f); fputc('|', f); fputs(c.name, f); fputc('"', f); }
    for (const TrackFamily* fam : kFamilies) if (fam->rung == stage) fam->ladderWired(f, comma);
    for (unsigned i=0; i<sizeof(host16_track_management::kSignatures)/sizeof(host16_track_management::kSignatures[0]); ++i) {
        const auto& sig=host16_track_management::kSignatures[i];
        if (stage!=sig.rung || !mgmt::enabled(static_cast<host16_track_management::Action>(i))) continue;
        if (comma) fputc(',',f);
        comma=true; js(f,sig.id);
    }
}

static constexpr const char* kTrackWriteOps[] = {"rename_track_by_ref", "retain_track_rename_by_ref", "undo_track_rename_by_ref", "acknowledge_unverified_track_rename_by_ref",
                                                  "undo_16_track_command", "inspect_track_write_coverage"};
static bool trackWriteOwns(const char* op, size_t n) {
    if (managementOwns(op,n)) return true;
    for (const char* name : kTrackWriteOps) if (strlen(name) == n && !memcmp(name, op, n)) return true;
    for (const TrackFamily* fam : kFamilies) if (fam->owns(op, n) || familyRow(op, n)) return true;
    return twc::refusedOp(op, n) != nullptr;
}
static bool trackWriteDispatch(FILE* f, const char* op, size_t n) {
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    if (managementDispatch(f,op,n)) return true;
    if (is("rename_track_by_ref")) { opRenameTrack(f, op); return true; }
    if (is("retain_track_rename_by_ref")) { opRetainRename(f, op); return true; }
    if (is("undo_track_rename_by_ref")) { opUndoRename(f, op); return true; }
    if (is("acknowledge_unverified_track_rename_by_ref")) { opAcknowledgeRename(f, op); return true; }
    if (is("undo_16_track_command")) { opUndoTrackCommand(f, op); return true; }
    if (is("inspect_track_write_coverage")) { opTrackCoverage(f, op); return true; }
    for (const TrackFamily* fam : kFamilies) if (fam->owns(op, n)) return fam->dispatch(f, op, n);   // a family's wired ops
    if (const twc::OpRow* row = familyRow(op, n)) { if (row->wiring == twc::Wiring::Refused) { opRefusedTrackOp(f, *row); return true; } }
    if (const twc::OpRow* row = twc::refusedOp(op, n)) { if (!familyRow(op, n)) { opRefusedTrackOp(f, *row); return true; } }
    return false;
}
