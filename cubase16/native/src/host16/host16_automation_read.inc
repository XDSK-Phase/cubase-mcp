#pragma once
// R14-C (2026-12-21): automation READS of the Cubase 16.0.5.174 path -- level 0, memory only, zero host calls, no write.
// Included by host16_read_chain.inc inside namespace host16_read_chain, after host16_midi_read.inc (it uses the chain's
// guarded reads, address classes, RTTI reader, registry, the observation's anchors walk and mr::bytesAt / mr::heapObject /
// mr::trackClassPin). Built and offline-tested; NOT host-verified.
//
// Operations (the 15 ids; reply members of 15 first, in 15 order, then trailing 16 members):
//   inspect_mixer_automation_lane_candidates[:track=<n> | :track_ref=<hex>][:from=<n>][:audit=1]
//       15: automation-lane-reader-candidate.inc (no arguments). 16: every lane of the automation node of every ROOT track
//       (track +0x60), paged (64 lanes per reply, `next_from`); `audit=1` adds the observation section of each lane.
//   inspect_channel_automation_lane:expected_pid=<pid>:expected_root=<hex>:track_id=<16 track ref hex>:parameter_key=<k>
//       15: p0_channel_automation_native.inc inspect (k = volume|mute|pan|send<N>_level). 16: track_id is the 16 track
//       ref (event_ref of inspect_project_track_tree = track + 0x20); the 15 mixer channel id `<epoch>-<serial>` is refused
//       by name (mixer identities belong to the mixer group). k may also be native_<decimal key> (plugin lane = ParamID+0x1069).
//
// Rules (as host16_midi_read.inc):
//   * NO host call, nothing written; every read through H16_READ inside H16_GUARD with a NativeRegionCacheScope.
//   * every object validated before a field is used: 8-aligned committed private RW memory, the EXACT vtable(s) of its
//     class at every this-offset and the live RTTI of each (once per vtable per request); links: next, tail termination,
//     cycle, count bounds (no time limit, as 15). Ownership: node +0x30 == the active root's primary; point +0x38 == its list.
//   * code pins (slot targets + accessor bytes in the LIVE image) are checked before every walk.
//   * there is no read lock: the whole walk runs twice and must be identical (pointers, keys, every point field); on a
//     difference it runs once more and the last two must agree; otherwise the reply is incomplete (ok:false), never partial.
// Ordinary host entry. Leave internal checks to Cubase. Do not inspect or call the checks directly.


//   * fields below HIGH static confidence are used only when the profile confirms them (host16_automation_profile.hpp);
//     otherwise they are null / absent and named in `unavailable_on_build`.
// R16-N12 (2026-12-21, live R15-L12 data, build 9cfdefb343682772; offline only):
//   * kConfirm flipped by data (O1 / O4 / O5 / O7 true; start ticks and value normalisation for CHANNEL lanes; O6 false).
//   * plugin lanes (key >= 0x1069): start domain and value normalisation stay gated per lane (pluginStartGated /
//     pluginValueGated): points carry `raw_value` / `native_raw_value` with float null and the reason named.
//   * every point walk validates the WHOLE chain (up to kMaxPointsPerLane) and stores only the reply's cap; a listed
//     subset is never `points_complete` (points_listed / points_in_chain / points_incomplete_reason).
//   * N1: `complete` of the candidates census is false whenever a root track / lane was skipped (incomplete_reasons).
namespace au {
namespace ap = host16_automation_profile;
namespace aoff = host16_automation_profile::off;

static ap::Confirm confirm() {
#ifdef HOST16_AUTOMATION_TEST_CONFIRM
    ap::Confirm c = HOST16_AUTOMATION_TEST_CONFIRM();   // offline harness: exercise both sides of every flag
#else
    ap::Confirm c = ap::kConfirm;
#endif
#ifdef HOST16_OWNERSHIP_TEST_IDS     // test files only
    c.instrumentIds = HOST16_OWNERSHIP_TEST_IDS();
#endif
#ifdef HOST16_OWNERSHIP_TEST_LANE    // test files only
    c.instrumentOwnerLane = HOST16_OWNERSHIP_TEST_LANE();
#endif
    return c;
}
// P2 R32, same-window admission. A track kind that was never compared with Cubase 15 is refused by name. Its :audit=1 reply shows
// everything there is to compare and carries a ticket; the same request with :observed=<ticket> admits that kind until the bridge is
// unloaded, if a fresh walk still gives the same ticket. What is admitted is the layout of a class in this program, not a project or
// an object: the next build gets it as a record in kTrackNodeClasses / nestedTracks.
// One observation gives two separate flags, reads and writes. The write flag says only "this kind's lane layout is known". A write path
// asks trackKind(...).write and adds its own evidence (value codec, route switch, rung, an undone first edit); nothing here opens a write.
// Agreed with lane automation, 2026-12-23: its captures use allowAdmitted(q, admitted.writes) and trackKind(t, c, false).write.
struct KindFlags {
    unsigned kinds = 0, inFolders = 0;   // one bit per kind each: a kind observed in a folder says nothing about another kind there
    bool has(int cls) const { return cls >= 0 && (kinds >> cls & 1u); }
    bool has(int cls, bool inFolder) const { return has(cls) && (!inFolder || (inFolders >> cls & 1u)); }
    void admit(int cls, bool inFolder) { kinds |= 1u << cls; if (inFolder) inFolders |= 1u << cls; }
};
struct Admission {
    KindFlags reads, writes; bool owner = false;
    uint64_t issued[16] = {}; unsigned next = 0;
    bool knows(uint64_t t) const { for (const uint64_t x : issued) if (t && x == t) return true; return false; }
    void issue(uint64_t t) { if (!knows(t)) issued[next++ % 16] = t; }
};
static Admission admitted;
static bool ownerLaneServed() { return confirm().instrumentOwnerLane || admitted.owner; }
// The node getter of this class asks a delegate first, and no live record says that +0x60 is what it returns.
static bool nodeRouteOpen(int cls, const ap::Confirm& c) {
    return cls < 0 || (ap::kTrackNodeClasses[cls].delegated && !(c.midiNodeDelegation && (c.everyKind || ap::kTrackNodeClasses[cls].seen)));
}
#ifndef HOST16_AUTOMATION_TEST_STEP
#define HOST16_AUTOMATION_TEST_STEP(walk) ((void)(walk))
#endif

// ── code pins ──
static const char* pinFailure = nullptr;
static bool pinsOk() {
    pinFailure = nullptr;
    for (const auto& p : ap::kSlotPins) {
        uintptr_t t = 0;
        if (!rdv(state.base + p.vt + 8ull * p.slot, t) || t != state.base + p.target) { pinFailure = "automation_read_slot_target_differs"; return false; }
        if (!mr::bytesAt(p.target, p.hex)) { pinFailure = "automation_read_accessor_bytes_differ"; return false; }
    }
    for (const auto& p : ap::kInsPins) if (!mr::bytesAt(p.rva, p.hex)) { pinFailure = "automation_read_list_code_differs"; return false; }
// R18-A>> the owner-device getter and the nested track classes' node getters (host16_automation_write_profile.hpp)
    for (const auto& p : host16::automation_write_profile::kAutoReadPins) {
        uintptr_t t = 0;
        if (!rdv(state.base + p.vt + 8ull * p.slot, t) || t != state.base + p.target) { pinFailure = "automation_read_slot_target_differs"; return false; }
        if (!mr::bytesAt(p.target, p.hex)) { pinFailure = "automation_read_accessor_bytes_differ"; return false; }
    }
// R18-A<<
    return true;
}

// ── per-request vtable verdicts ──
struct VtVerdict { uintptr_t vt = 0; bool ok = false; };
static VtVerdict verdicts[48]; static unsigned verdictCount = 0;
static bool identityMismatch = false; static const char* identityWhy = nullptr;
static bool vtIs(uintptr_t object, uint32_t at, uintptr_t rva, const char* cls, uint32_t thisOffset) {
    uintptr_t vt = 0;
    if (!rdv(object + at, vt) || vt != state.base + rva) return false;
    for (unsigned i = 0; i < verdictCount && i < 48; ++i) if (verdicts[i].vt == vt) return verdicts[i].ok;
    const char* why = nullptr;
    const bool ok = vtableAddressOk(vt) && rc::rttiIs(state.report.image, vt, cls, thisOffset, Reader{}, &why);
    if (!ok && !identityMismatch) { identityMismatch = true; identityWhy = "automation_read_vtable_rtti_differs_from_file"; }
    if (verdictCount < 48) { verdicts[verdictCount].vt = vt; verdicts[verdictCount].ok = ok; ++verdictCount; }
    return ok;
}
// An object of the class whose rows (kClassRows) carry `cls`: every listed this-offset must hold its exact vtable.
static bool isClass(uintptr_t a, const char* cls) {
    if (!mr::heapObject(a)) return false;
    bool any = false;
    for (const auto& r : ap::kClassRows) {
        if (strcmp(r.rtti, cls)) continue;
        any = true;
        if (!vtIs(a, r.thisOffset, r.vtRva, r.rtti, r.thisOffset)) return false;
    }
    return any;
}
static bool isNode(uintptr_t a) { return isClass(a, ap::kNodeClass); }
static bool isLane(uintptr_t a) { return isClass(a, ap::kLaneClass); }
static bool isList(uintptr_t a) { return isClass(a, ap::kListClass); }
static bool isPoint(uintptr_t a) { return isClass(a, ap::kPointClass); }
static bool isDescriptor(uintptr_t a) { return isClass(a, ap::kDescClass) || isClass(a, ap::kDescBaseClass); }
static int curveKind(uintptr_t a, uintptr_t& vt) {   // 1 simple, 2 bezier, 0 not a curve object
    vt = 0;
    if (isClass(a, ap::kSimpleClass)) { vt = state.base + 0x44694d0; return 1; }
    if (isClass(a, ap::kBezierClass)) { vt = state.base + 0x41d5750; return 2; }
    return 0;
}
// The interpolator object (curve +0x10) may be a heap object or an image-resident singleton: 8-aligned, committed, its
// vtable one of the three SegmentOperator classes (exact + RTTI).
static bool interpolator(uintptr_t a, uintptr_t& vt) {
    vt = 0;
    if (!a || (a & 7)) return false;
    const char* c = regionClass(a);
    if (strcmp(c, "private_rw") && strcmp(c, "image_writable_data") && strcmp(c, "image_readonly_data")) return false;
    for (const char* cls : {ap::kLinearOpClass, ap::kStepOpClass, ap::kBezierOpClass})
        for (const auto& r : ap::kClassRows)
            if (!strcmp(r.rtti, cls) && vtIs(a, 0, r.vtRva, r.rtti, 0)) { vt = state.base + r.vtRva; return true; }
    return false;
}

// ── timing ──
static LARGE_INTEGER freq{};

constexpr unsigned kAuditParamLanes = 8;   // R19-I: per track, lanes with points only (each search walks the plug-in's parameter arrays)
// ── one walk (a snapshot); every row zero-filled before use so two snapshots compare with memcmp ──
struct TrackRow {
    uintptr_t track = 0, node = 0; int cls = -1; unsigned index = 0; const char* skipped = nullptr; const char* error = nullptr;
    unsigned firstLane = 0, laneCount = 0; bool listed = false, nodeAbsent = false, delegated = false;
    const char* folderChildren = nullptr;   // R16-N12 (N1): a root folder whose child tracks were not walked (root tracks only)
// R18-A>> a track resolved inside a folder (kConfirm.nestedTracks)
    bool nested = false;
    uintptr_t auditParentRef = 0;
    unsigned auditDepth = 0, auditChildIndex = 0;
// R18-A<<
    unsigned auditParams = 0;   // R19-I: plugin lanes whose parameter was searched for an observation (bounded)
};
struct PointRow {
    uintptr_t at = 0, next = 0, prev = 0, owner = 0, store = 0, curve = 0, curveVt = 0, interp = 0, interpVt = 0;
    double start = 0; float value = 0; uint32_t flags = 0; int shape = 0; float xyw[3] = {}; bool prevAgrees = false, ownerAgrees = false;
};
struct LaneRow {
    uintptr_t controller = 0;
    uintptr_t lane = 0, next = 0, prev18 = 0, owner38 = 0, owner = 0, ownerVt = 0, container = 0, desc = 0, listHead = 0, listTail = 0;
    unsigned long long listIdCounter = 0; uint32_t key = 0, flags = 0, descKey = 0, ownerThisOffset = 0;
    unsigned track = 0, index = 0; char ownerClass[128] = {};
    bool prevAgrees = false, ownerAgrees = false, ownerRead = false, containerValid = false, descValid = false, alt = false;
    bool pointsWalked = false, pointsServed = false, pointsEnded = false; const char* pointsError = nullptr;
    unsigned firstPoint = 0, pointCount = 0, prevAgreeCount = 0, ownerAgreeCount = 0; const char* auditError = nullptr;
    mr::Domain16 domain;         // of the point list (host16_time_domain16.inc, lane midi)
    unsigned storedPoints = 0;   // R16-N12: rows kept in Snapshot::points (pointCount = points walked to the chain end)
    bool chainBound = false;     // R16-N12: candidates only: the chain is longer than kMaxPointsPerLane (rows kept, never complete)
// R18-A>> the owner device: [lane+0x50] validated as MAutomationTrack, its +0xc8 (slot 28 leaf) and that object's RTTI class
    uintptr_t device = 0; uint32_t deviceThisOffset = 0; bool ownerIsAutomationTrack = false, deviceRead = false; char deviceClass[96] = {};
// R18-A<<
// R18-A>> pass 2 (O10): the plugin parameter of a plugin lane (memory walk; used only when kConfirm.pluginParamRoute)
    bool paramTried = false, paramFound = false, paramOwnerAgrees = false; const char* paramWhy = nullptr; uintptr_t param = 0;
    unsigned paramUnits = 0; host16_automation_codec::plugin::Range range;
// R18-A<<
};
struct Snapshot {
    bool ok = false, latch = false, trackListComplete = false, laneBound = false, pointBound = false, cycle = false;
    const char* error = nullptr;
    unsigned trackCount = 0, laneCount = 0, pointCount = 0, ownerTracks = 0, ownerUnseen = 0, ownerNodes = 0, ownerSkipped = 0;
    TrackRow tracks[kMaxCensus]; host16_automation_rows::Rows<LaneRow, ap::kMaxLanes> lanes; host16_automation_rows::Rows<PointRow, ap::kMaxPoints> points;
};
static Snapshot snaps[2];   // static: ~2.8 MB, never on the host thread's stack
struct WalkReq {
    long track = -1; uintptr_t trackRef = 0;   // filters (index / 16 track ref)
    long long pointsKey = -1; unsigned pointCap = ap::kCandidatePoints; bool audit = false;
    unsigned auditFrom = 0;  // first lane in this diagnostic page, not an SDK parameter offset
    bool ownerLookup = false, ownerAll = false;   // P2 R32: find the track by its lane's owner; ownerAll = every plug-in lane of that owner
    unsigned kinds = 0, inFolders = 0;   // P2 R32: track kinds, and kinds in folders, this walk may visit besides the confirmed ones
    bool channelTree201 = false;
    bool layer298 = false;   // scoped stock lane only
    bool given = false;                  // set by allowAdmitted: the caller chose its flags
    host16_plugin_scope::Owner rawOwner{};
    bool fxPosition = false;
    host16_plugin_scope::Owner nestedOwner{};
    bool resolveMissingCollection = false;  // W8 only: track, never an invented lane or parameter
};
static bool sameSnap(const Snapshot& a, const Snapshot& b) {
    if (a.ok != b.ok || a.error != b.error || a.trackCount != b.trackCount || a.laneCount != b.laneCount || a.pointCount != b.pointCount || a.ownerTracks != b.ownerTracks || a.ownerNodes != b.ownerNodes || a.ownerSkipped != b.ownerSkipped ||
        a.laneBound != b.laneBound || a.pointBound != b.pointBound || a.cycle != b.cycle) return false;
    return !memcmp(a.tracks, b.tracks, sizeof(TrackRow) * a.trackCount) && !memcmp(a.lanes.at, b.lanes.at, sizeof(LaneRow) * a.laneCount) &&
           !memcmp(a.points.at, b.points.at, sizeof(PointRow) * a.pointCount);
}

static host16_automation_rows::Seen pointSeen, laneSeen;   // the points of one lane, the lanes of one track
// R16-N12 (live R15-L12, L-cont 8 of 10): the walk used to STOP at the row cap (8 audit rows, 16 candidate points), so a
// longer lane was reported as walked-but-short (`points_read:8, reached_tail:false`). Now every walk validates the WHOLE
// chain to its tail (bound kMaxPointsPerLane) and only the STORED rows are capped: pointCount = points in the
// chain, storedPoints = rows kept. A lane is complete only when the tail was reached and every point is in the reply.
static void walkPoints(Snapshot& s, LaneRow& L, const WalkReq& q, const ap::Confirm& c) {
    const bool servable = c.pointList && c.pointLinks;
    L.firstPoint = s.pointCount; L.pointCount = 0; L.storedPoints = 0;
    if (!L.containerValid) { L.pointsError = "lane_container_not_a_validated_auto_list_node"; return; }
    if (L.alt) { L.pointsError = "alternate_container_flag_set_capability_path_never_evaluated"; return; }
    if (!servable) L.pointsError = !c.pointList ? "point_list_head_tail_unconfirmed_on_build" : "point_links_unconfirmed_on_build";
    if (!servable && !q.audit) return;
    const char** err = servable ? &L.pointsError : &L.auditError;   // an unconfirmed walk is an observation: its failures are audit facts
    L.pointsWalked = true;
    uintptr_t head = 0, tail = 0;
    if (!rdv(L.container + aoff::kListHead, head) || !rdv(L.container + aoff::kListTail, tail) || !rdv(L.container + aoff::kListIdCounter, L.listIdCounter)) { *err = "point_list_links_unreadable"; return; }
    L.listHead = head; L.listTail = tail;
    if (!head) { if (tail) *err = "point_list_first_null_last_set"; else L.pointsEnded = true; L.pointsServed = servable && !*err; return; }
    const unsigned storeCap = servable ? q.pointCap : ap::kAuditPoints;   // rows kept (15 candidates: 16; exact: 4096; audit: 8)
    pointSeen.begin();
    uintptr_t prev = 0, at = head;
    PointRow spare;   // a validated point beyond the row cap (checked like every other, not kept)
    for (unsigned n = 0;; ++n) {
        if (n >= ap::kMaxPointsPerLane) {   // exact op / audit: refused by name; candidates: the 15 cap rows stay, never complete
            if (servable && q.pointCap < ap::kMaxPointsPerLane && !q.audit) { L.chainBound = true; break; }
            *err = "point_chain_longer_than_bound"; return;
        }
        const bool keep = n < storeCap;
        if (keep && s.pointCount >= ap::kMaxPoints) { s.pointBound = true; *err = "request_point_bound_reached"; return; }
        if (!isPoint(at)) { *err = "point_list_element_not_a_validated_param_event"; return; }
        const int fresh = pointSeen.insert(at);
        if (fresh < 0) { *err = host16_automation_rows::kNoMemory; return; }
        if (!fresh) { *err = "point_list_cycle"; s.cycle = s.cycle || servable; return; }
        if (!keep && at == head) { *err = "point_list_cycle"; s.cycle = s.cycle || servable; return; }
        unsigned char b1[ap::kPointSize] = {}, b2[ap::kPointSize] = {};
        if (!rd(at, b1, sizeof(b1)) || !rd(at, b2, sizeof(b2))) { *err = "point_block_unreadable"; return; }
        if (memcmp(b1, b2, sizeof(b1))) { *err = "point_changed_during_read"; return; }
        if (keep && !s.points.room(s.pointCount + 1)) { *err = host16_automation_rows::kNoMemory; return; }
        PointRow& p = keep ? s.points[s.pointCount] : spare; memset(&p, 0, sizeof(p));
        p.at = at;
        memcpy(&p.next, b1 + aoff::kNext, 8); memcpy(&p.prev, b1 + aoff::kPrev, 8); memcpy(&p.owner, b1 + aoff::kOwner, 8);
        memcpy(&p.store, b1 + aoff::kPointStore, 8); memcpy(&p.flags, b1 + aoff::kPointFlags, 4); memcpy(&p.curve, b1 + aoff::kPointCurve, 8);
        memcpy(&p.start, b1 + aoff::kPointStart, 8); memcpy(&p.value, b1 + aoff::kPointValue, 4);
        p.prevAgrees = p.prev == prev; p.ownerAgrees = p.owner == L.container;
        if (p.prevAgrees) ++L.prevAgreeCount;
        if (p.ownerAgrees) ++L.ownerAgreeCount;
        if (servable && !p.prevAgrees) { *err = "point_previous_link_mismatch"; return; }
        if (servable && !p.ownerAgrees) { *err = "point_owner_is_not_this_lane_container"; return; }
        if (!std::isfinite(p.start) || !std::isfinite(p.value)) { *err = "point_start_or_value_not_finite"; return; }
        if (p.curve) {
            p.shape = curveKind(p.curve, p.curveVt);
            if (!p.shape) { *err = "point_curve_not_a_validated_curve_class"; return; }
            unsigned char c1[ap::kBezierSize] = {}, c2[ap::kBezierSize] = {};
            const size_t cn = p.shape == 2 ? ap::kBezierSize : ap::kSimpleSize;
            if (!rd(p.curve, c1, cn) || !rd(p.curve, c2, cn) || memcmp(c1, c2, cn)) { *err = "point_curve_changed_during_read"; return; }
            memcpy(&p.interp, c1 + aoff::kCurveInterp, 8);
            if (p.interp && !interpolator(p.interp, p.interpVt)) { *err = "curve_interpolator_not_a_validated_segment_operator"; return; }
            if (p.shape == 2) { memcpy(&p.xyw[0], c1 + aoff::kBezierX, 4); memcpy(&p.xyw[1], c1 + aoff::kBezierY, 4); memcpy(&p.xyw[2], c1 + aoff::kBezierW, 4); }
        }
        if (keep) { ++s.pointCount; ++L.storedPoints; }
        ++L.pointCount;
        if (at == tail) { if (p.next) { *err = "last_point_has_next"; return; } L.pointsEnded = true; break; }
        if (!p.next) { *err = "null_next_before_last_point"; return; }
        prev = at; at = p.next;
    }
    L.pointsServed = servable && !*err;
}

// R18-A>> pass 2 (O10): plugin lane -> VstParamValue, memory only (the host's own lane -> parameter route 16 0x18a6df0 is
// device.slot59(key) = VstCtrlInternalEffect 0x2068cb0 -> unit scan 0x2067a20 / 0x209afe0 -> unit slot 59 0x209b7b0; those
// write a cursor and rewrite the parameter's owner / key, so they are NEVER called: the same arrays are read instead).
// device D = [[lane+0x50]+0xc8] must be VstCtrlInternalEffect@0 or verified VstCtrlEQ@0; units = D's VstUnitNode children (CmArray [+0x38], count
// [+0x1c], items [+0x20]) and theirs, depth-first; parameters = [U+0x250][j], j < [U+0x268]; exactly one VstParamValue@0
// with [+0x24] == the lane key; [+0xc0] must equal it too; [+0x28] == D is reported (the unit lookup rewrites it).
// VstCtrlEQ has its own handler and access identities. Use the same three
// class tests as the Strip parameter reader; leave the unit/key, channel,
// wrapper, active controller and lane ownership tests in their original paths.
static bool matchedEqLaneDevice(const LaneRow& L) {
    namespace mxp = host16::mixer_write_profile::facts;
    namespace eqp = host16::strip;
    uintptr_t handler = 0, access = 0;
    return L.deviceRead && !L.deviceThisOffset && mr::heapObject(L.device) &&
           vtIs(L.device, 0, eqp::kEqVt0, eqp::kEqClass, 0) &&
           rdv(L.device + mxp::kNodeHandler, handler) && handler == state.base + eqp::kEqHandlerVt &&
           rdv(L.device + mxp::kNodeAccess, access) && access == state.base + eqp::kEqAccessVt;
}
static uintptr_t liveLaneController(const LaneRow& L) {
    namespace mf = host16::mixer_write_profile::facts;
    if (!L.ownerIsAutomationTrack || !L.deviceRead || L.deviceThisOffset || !mr::heapObject(L.device)) return 0;
    uintptr_t vt = 0, access = 0, wrapper = 0, controller = 0, cv = 0;
    if (!rdv(L.device,vt)) return 0;
    const bool eq = vt == state.base + host16::strip::kEqVt0;
    if ((eq ? !matchedEqLaneDevice(L) : vt != state.base + mf::kInternalEffectVt0) ||
        !rdv(L.device + mf::kNodeAccess,access) || access != state.base + (eq ? host16::strip::kEqAccessVt : mf::kAccessVt) ||
        !rdv(L.device + mf::kNodeAccess + mf::kAccessWrapper,wrapper) || !mr::heapObject(wrapper) ||
        !rdv(wrapper,vt) || vt != state.base + mf::kWrapperVt ||
        !rdv(wrapper + mf::kWrapperController,controller) || !objectAddressOk(controller) || !rdv(controller,cv) ||
        !cv || (cv >= state.base && cv < state.base + state.report.image.size &&
                    (!eq || cv == state.base + mf::kMissingControllerVt))) return 0;
    return controller;
}
struct ParamPage {
    struct Entry {
        uint32_t key = 0; unsigned count = 0; const char* why = nullptr;
        bool eligible = false;
    } entries[256];
    int bucket[512] = {}, next[256] = {};
    static unsigned slot(uint32_t key) { return (key * 2654435761u) >> 23; }
    void request(int i, uint32_t id, int32_t flags) {
        Entry& x = entries[i];
        if (!(flags & 1) || (flags & (2 | 0x10 | 0x8000))) { x.why = "not_an_automatable_parameter"; return; }
        if (!host16_plugin_scope::lookupKey(id,aoff::kPluginKeyBias,x.key)) { x.why = "automation_key_overflow"; return; }
        const unsigned hash = slot(x.key);
        for (int j = bucket[hash]; j; j = next[j-1]) if (entries[j-1].key == x.key) {
            x.why = entries[j-1].why = "non_unique_controller_parameter_id"; return;
        }
        next[i] = bucket[hash]; bucket[hash] = i + 1; x.eligible = true;
    }
    void record(uint32_t key,uintptr_t param,uintptr_t owner) {
        namespace wfacts = host16::automation_write_profile::facts;
        for (int j = bucket[slot(key)]; j; j = next[j-1]) {
            Entry& x = entries[j-1];
            if (x.key != key || x.why) continue;
            ++x.count;
            uintptr_t got = 0; uint32_t key2 = 0;
            if (x.count != 1) x.why = "multiple_native_parameters_for_key";
            else if (!rdv(param + wfacts::kParamKey2,key2) || key2 != key) x.why = "native_parameter_key_fields_disagree";
            else if (!rdv(param + wfacts::kParamOwner,got) || got != owner) x.why = "native_parameter_owner_not_confirmed";
        }
    }
};
template<class Sink> static void visitParams217(LaneRow& L, Sink* page) {
    namespace awf = host16::automation_write_profile::facts;
    L.paramTried = true;
    if (L.key < awf::kFirstPluginKey) { L.paramWhy = "native_key_below_the_plugin_parameter_range"; return; }
    if (!L.deviceRead || !L.device) { L.paramWhy = "plugin_lane_owner_device_unread"; return; }
    if (!vtIs(L.device, 0, awf::kInternalEffectVtRva, awf::kInternalEffectClass, 0) && !matchedEqLaneDevice(L)) { L.paramWhy = "plugin_lane_device_is_not_a_vst3_internal_effect"; return; }
    struct Item { uintptr_t unit; unsigned depth; };
    static Item stack[64];
    unsigned sp = 0, matches = 0;
    const char* why = nullptr;
    auto children = [&](uintptr_t node, unsigned depth) {
        uintptr_t arr = 0, items = 0; int32_t n = 0;
        if (!rdv(node + awf::kNodeChildren, arr)) { why = "plugin_unit_children_unreadable"; return; }
        if (!arr) return;
        if (!objectAddressOk(arr) || !vtIs(arr, 0, awf::kCmArrayVtRva, awf::kCmArrayClass, 0)) { why = "plugin_unit_children_not_a_CmArray"; return; }
        if (!rdv(arr + awf::kArrayCount, n) || !rdv(arr + awf::kArrayItems, items) || n < 0 || static_cast<unsigned>(n) > awf::kMaxChildren || (n && !items)) { why = "plugin_unit_children_bounds"; return; }
        for (int32_t i = n - 1; i >= 0 && !why; --i) {
            uintptr_t c = 0, vt = 0;
            if (!rdv(items + 8ull * static_cast<unsigned>(i), c)) { why = "plugin_unit_children_unreadable"; return; }
            if (!c || !objectAddressOk(c) || !rdv(c, vt) || vt != state.base + awf::kUnitNodeVtRva) continue;   // other node classes are not units
            if (!vtIs(c, 0, awf::kUnitNodeVtRva, awf::kUnitNodeClass, 0)) { why = "plugin_unit_class_differs"; return; }
            if (depth > awf::kMaxUnitDepth || sp >= 64) { why = "plugin_unit_tree_beyond_bound"; return; }
            stack[sp++] = Item{c, depth};
        }
    };
    children(L.device, 1);
    while (sp && !why) {
        const Item u = stack[--sp];
        if (++L.paramUnits > awf::kMaxUnits) { why = "plugin_unit_tree_beyond_bound"; break; }
        uintptr_t arr = 0; int32_t n = 0;
        if (!rdv(u.unit + awf::kUnitParams, arr) || !rdv(u.unit + awf::kUnitParamCount, n) || n < 0 || static_cast<unsigned>(n) > awf::kMaxUnitParams || (n && !arr)) { why = "plugin_unit_parameters_bounds"; break; }
        for (int32_t j = 0; j < n; ++j) {
            uintptr_t P = 0, vt = 0; uint32_t key = 0;
            if (!rdv(arr + 8ull * static_cast<unsigned>(j), P)) { why = "plugin_unit_parameters_unreadable"; break; }
            if (!P || !objectAddressOk(P) || !rdv(P, vt) || vt != state.base + awf::kParamValueVtRva) continue;
            if (!vtIs(P, 0, awf::kParamValueVtRva, awf::kParamValueClass, 0)) { why = "plugin_parameter_class_differs"; break; }
            if (!rdv(P + awf::kParamKey, key)) { why = "plugin_unit_parameters_unreadable"; break; }
            if (page) { page->record(key,P,L.device); continue; }
            if (key != L.key) continue;
            if (++matches == 1) L.param = P;
        }
        if (!why) children(u.unit, u.depth + 1);
    }
    if (why) { L.paramWhy = why; L.param = 0; return; }
    if (page) return;
    if (!matches) { L.paramWhy = "plugin_parameter_not_found_under_the_lane_device"; L.param = 0; return; }
    if (matches > 1) { L.paramWhy = "plugin_parameter_key_not_unique_under_the_device"; L.param = 0; return; }
    uint32_t key2 = 0, mode = 0; uintptr_t owner = 0; float mn = 0, mx = 0;
    if (!rdv(L.param + awf::kParamKey2, key2) || !rdv(L.param + awf::kParamMode, mode) || !rdv(L.param + awf::kParamOwner, owner) || !rdv(L.param + awf::kParamMin, mn) ||
        !rdv(L.param + awf::kParamMax, mx)) { L.paramWhy = "plugin_parameter_fields_unreadable"; L.param = 0; return; }
    if (key2 != L.key) { L.paramWhy = "plugin_parameter_key_fields_disagree"; L.param = 0; return; }
    L.paramOwnerAgrees = owner == L.device;
    if (!L.paramOwnerAgrees) { L.paramWhy = "native_parameter_owner_not_confirmed"; L.param = 0; return; }
    if (!std::isfinite(mn) || !std::isfinite(mx)) { L.paramWhy = "native_plugin_parameter_range_not_finite"; L.param = 0; return; }
    L.range.ok = true; L.range.min = mn; L.range.max = mx; L.range.mode = mode & 0xf;
    L.paramFound = true;
}
static void findParam(LaneRow& L, ParamPage* page = nullptr) { visitParams217(L,page); }
// R18-A<<
static bool ownsLane(const WalkReq& q, const LaneRow& L) {
    return (q.ownerAll ? L.key >= aoff::kPluginKeyBias : static_cast<long long>(L.key) == q.pointsKey) && L.ownerIsAutomationTrack && L.deviceRead && !L.deviceThisOffset &&
           host16_plugin_scope::match(q.rawOwner, true, L.device, L.controller);
}
static void walkLanes(Snapshot& s, TrackRow& t, const WalkReq& q, const ap::Confirm& c) {
    t.firstLane = s.laneCount; t.laneCount = 0;
    uintptr_t head = 0, tail = 0;
    if (!rdv(t.node + aoff::kListHead, head) || !rdv(t.node + aoff::kListTail, tail)) { t.error = "automation_node_lane_links_unreadable"; return; }
    if (!head) { if (tail) t.error = "lane_list_first_null_last_set"; else t.listed = true; return; }
    laneSeen.begin();
    uintptr_t prev = 0, at = head;
    for (unsigned n = 0;; ++n) {
        if (n >= ap::kMaxLanesPerNode) { t.error = "lane_list_longer_than_bound"; return; }
        if (s.laneCount >= ap::kMaxLanes) { s.laneBound = true; t.error = "request_lane_bound_reached"; return; }
        if (!isLane(at)) { t.error = "lane_list_element_not_a_validated_automation_lane"; return; }
        const int fresh = laneSeen.insert(at);
        if (!fresh) { s.cycle = true; t.error = "lane_list_cycle"; return; }
        if (fresh < 0 || !s.lanes.room(s.laneCount + 1)) { t.error = host16_automation_rows::kNoMemory; return; }
        LaneRow& L = s.lanes[s.laneCount]; memset(&L, 0, sizeof(L));
        L.lane = at; L.track = t.index; L.index = t.laneCount;
        if (!rdv(at + aoff::kNext, L.next) || !rdv(at + aoff::kPrev, L.prev18) || !rdv(at + aoff::kOwner, L.owner38) || !rdv(at + aoff::kLaneKey, L.key) ||
            !rdv(at + aoff::kLaneFlags, L.flags) || !rdv(at + aoff::kLaneContainer, L.container) || !rdv(at + aoff::kLaneOwner, L.owner) ||
            !rdv(at + aoff::kLaneDescriptorCached, L.desc)) { t.error = "lane_fields_unreadable"; return; }
        L.prevAgrees = L.prev18 == prev; L.ownerAgrees = L.owner38 == t.node;
        if (c.laneLinks && !L.prevAgrees) { t.error = "lane_previous_link_mismatch"; return; }
        if (c.laneLinks && !L.ownerAgrees) { t.error = "lane_owner_is_not_this_automation_node"; return; }
        L.alt = (L.flags & aoff::kAltContainerFlag) != 0;
        L.containerValid = isList(L.container);
        if (L.containerValid && !mr::domainOf(L.container, L.domain)) L.domain = mr::Domain16{};   // no time for this lane only; its values are served
        if (L.owner && objectAddressOk(L.owner) && rdv(L.owner, L.ownerVt) && vtableAddressOk(L.ownerVt)) {
            const auto v = rc::rttiOfVtable(state.report.image, L.ownerVt, Reader{});
            if (v.ok) { memcpy(L.ownerClass, v.name, sizeof(L.ownerClass)); L.ownerThisOffset = v.thisOffset; L.ownerRead = true; }
        }
// R18-A>> owner device (memory; the class is reported, the pan decision is gated by kConfirm.laneOwnerDevice)
        {
            namespace awf = host16::automation_write_profile::facts;
            L.ownerIsAutomationTrack = L.owner && mr::heapObject(L.owner) && vtIs(L.owner, 0, awf::kAutomationTrackVtRva, awf::kAutomationTrackClass, 0);
            uintptr_t dvt = 0;
            if (L.ownerIsAutomationTrack && rdv(L.owner + awf::kOwnerDeviceInAutomationTrack, L.device) && L.device && objectAddressOk(L.device) && rdv(L.device, dvt) && vtableAddressOk(dvt)) {
                const auto v = rc::rttiOfVtable(state.report.image, dvt, Reader{});
                if (v.ok) { memcpy(L.deviceClass, v.name, sizeof(L.deviceClass) - 1); L.deviceThisOffset = v.thisOffset; L.deviceRead = true; }
            }
        }
// R18-A<<
        const bool onAuditPage = q.audit && s.laneCount >= q.auditFrom && s.laneCount - q.auditFrom < ap::kPageLanes;
        if (L.key >= aoff::kPluginKeyBias && (onAuditPage || q.ownerAll || (q.pointsKey >= 0 && static_cast<long long>(L.key) == q.pointsKey)))
            L.controller = liveLaneController(L);  // the guarded, public-ABI object identity; no SDK call
        if (L.desc && isDescriptor(L.desc) && rdv(L.desc + aoff::kDescKey, L.descKey)) L.descValid = true;
        ++s.laneCount; ++t.laneCount;
        if (q.ownerLookup ? ownsLane(q, L) : q.pointsKey < 0 || static_cast<long long>(L.key) == q.pointsKey) walkPoints(s, L, q, c);   // gated inside: unconfirmed -> reason only, or the audit walk
        else L.pointsError = "points_not_requested";
// R18-A>> pass 2 (O10): the plugin parameter of the requested plugin lane
        if (q.pointsKey >= 0 && static_cast<long long>(L.key) == q.pointsKey && L.key >= aoff::kPluginKeyBias && (c.pluginParamRoute || ((q.ownerLookup || q.rawOwner.named()) && ownsLane(q, L)))) findParam(L);
        else if (onAuditPage && L.key >= aoff::kPluginKeyBias && L.storedPoints && t.auditParams < kAuditParamLanes) { ++t.auditParams; findParam(L); }   // R19-I: O10 can be observed before it is confirmed
// R18-A<<
        if (at == tail) { if (L.next) { t.error = "last_lane_has_next"; return; } t.listed = true; return; }
        if (!L.next) { t.error = "null_next_before_last_lane"; return; }
        prev = at; at = L.next;
    }
}

// R22. Already validated tree snapshot only. Parent included in both walks.
static void auditTreePosition(TrackRow& t,const tr::TNode& n,unsigned i) {
    t.auditDepth = n.depth; t.auditChildIndex = n.index;
    if (n.depth < 2 || n.parent <= 0 || static_cast<unsigned>(n.parent) >= i || i >= tr::kMaxNodes) return;
    const tr::TNode& parent = tr::snaps[0].nodes[n.parent];
    if (parent.obj && parent.kind == tr::Kind::Track && parent.depth + 1 == n.depth &&
            parent.obj <= UINTPTR_MAX - cg::kChildGenericInNode)
        t.auditParentRef = parent.obj + cg::kChildGenericInNode;
}
// R18-A>> nested tracks (kConfirm.nestedTracks): a track_ref that is not a root track is looked up in the tracks walk
// (host16_tracks_read.inc: exact classes + RTTI, links, owners, bounds) and, if it is a track whose class has a pinned
// automation node getter, its node is walked exactly as a root track's.
// P2 R32: a caller that wants points chooses its flags with allowAdmitted; one that does not choose gets none. Only the bare look-up of
// a named track (pointCap 0: the track-to-channel join) goes by itself where an observation of this session admitted reads.
static bool readFlags(const WalkReq& q) { return q.trackRef && !q.given && !q.pointCap; }
static KindFlags openFlags(const WalkReq& q) {
    KindFlags o = readFlags(q) ? admitted.reads : KindFlags{};
    o.kinds |= q.kinds; o.inFolders |= q.inFolders; return o;
}
static const char* layoutWhy(const TrackRow& t, const ap::Confirm& c, const KindFlags& flags);
// clip180b: an MInstrumentTrackEvent or MAudioTrackEvent is still the
// ordinary track class under a folder. The tree walk verifies every list
// edge. Do not promote an unobserved class, a delegate, or a session flag.
static bool instrumentTrack(int cls);
static bool deviceTrackRead(int cls);
// This filters the tree lookup only. MDeviceTrackEvent is shared with Group.
// nestedPluginOwner must still prove the registered Group/FX channel and device chain.
static bool nestedFxPlugin(const WalkReq& q, const TrackRow& t, const ap::Confirm& c) {
    return q.fxPosition && q.nestedOwner.named() && c.instrumentOwnerLane &&
           t.nested && t.auditDepth == 2 && t.auditParentRef && deviceTrackRead(t.cls) && !nodeRouteOpen(t.cls, c);
}
static bool regularPluginTrack(int cls, const ap::Confirm& c) {
    return c.instrumentOwnerLane && cls >= 0 && !nodeRouteOpen(cls, c) &&
           ap::kTrackNodeClasses[cls].seen &&
           (instrumentTrack(cls) || !strcmp(ap::kTrackNodeClasses[cls].rtti, ".?AVMAudioTrackEvent@Steinberg@@"));
}
static bool regularNestedPlugin(const TrackRow& t, const ap::Confirm& c) {
    return t.nested && t.auditDepth >= 2 && t.auditParentRef && regularPluginTrack(t.cls, c);
}
// A scoped channel read or edit may search the tree for this exact
// event_ref only. Matching the class here is not permission to use a lane.
// A live channel registration and the lane's actual device are checked below.
// sample290a/audit-sampler290: same four lanes at the root and under a
// folder. For this delegated class the node alone never proves the owner.
// Only the current mixer registration plus the actual lane can do that.
static bool samplerTrack291(int cls, const ap::Confirm& c) {
    return cls >= 0 && c.laneLinks && c.midiNodeDelegation &&
           !strcmp(ap::kTrackNodeClasses[cls].rtti, ".?AVMSamplerTrackEvent@Steinberg@@");
}
static bool samplerPlugin332(const WalkReq& q, const TrackRow& t, const ap::Confirm& c) {
    return c.instrumentOwnerLane && !q.audit && !q.ownerLookup && q.trackRef && t.track &&
           q.pointsKey >= static_cast<long long>(aoff::kPluginKeyBias) &&
           (q.rawOwner.named() || q.nestedOwner.named()) &&
           t.track + cg::kChildGenericInNode == q.trackRef && samplerTrack291(t.cls,c) &&
           (!t.nested || (t.auditDepth>=2 && t.auditParentRef));
}
// Same MInstrumentTrack layer identities as the registered mixer. Limit
// this extension to the requested stock parameter on one exact track.
static bool layerTrack298(int cls, const ap::Confirm& c) {
    return cls >= 0 && c.laneLinks && c.midiNodeDelegation &&
           mr::layerEvent204(ap::kTrackNodeClasses[cls].rtti) != nullptr;
}
static void allowLayer298(WalkReq& q, const ap::Confirm& c) {
    if (!q.trackRef || q.audit || q.ownerLookup || q.rawOwner.named() || q.nestedOwner.named() ||
            (q.pointsKey != 0x401 && q.pointsKey != 0x403 && q.pointsKey != aoff::kPluginKeyBias)) return;
    for (unsigned i=0; i<sizeof(ap::kTrackNodeClasses)/sizeof(ap::kTrackNodeClasses[0]); ++i) {
        if (!layerTrack298(static_cast<int>(i),c)) continue;
        q.layer298 = true;
        q.kinds |= 1u << i;
        q.inFolders |= 1u << i;
    }
}
static bool layerChannel298(const WalkReq& q, const TrackRow& t, const ap::Confirm& c) {
    return q.layer298 && layerTrack298(t.cls,c) && t.track + cg::kChildGenericInNode == q.trackRef &&
           (!t.nested || (t.auditDepth >= 2 && t.auditParentRef));
}
static bool channelTrack201(int cls, const ap::Confirm& c) {
    if (samplerTrack291(cls, c)) return true;
    if (cls < 0 || nodeRouteOpen(cls, c)) return false;
    return regularPluginTrack(cls, c) || deviceTrackRead(cls);
}
static bool canTryFolderDevice231(const ap::Confirm& c) {
    return c.laneLinks && !c.nestedTracks;
}
static void allowChannelTree201(WalkReq& q, const ap::Confirm& c) {
    if (!q.trackRef || !canTryFolderDevice231(c) || q.audit || q.ownerLookup ||
            q.nestedOwner.named() || q.rawOwner.named()) return;
    q.channelTree201 = true;
    for (unsigned i = 0; i < sizeof(ap::kTrackNodeClasses) / sizeof(ap::kTrackNodeClasses[0]); ++i)
        if (channelTrack201(static_cast<int>(i), c)) {
            q.inFolders |= 1u << i;
            // Root VCA volume: the same non-delegated MDeviceTrackEvent as a folder child.
            // Local to the requested channel. No class admission, owner lookup or other key.
            if (((q.pointsKey == 0x401 || q.pointsKey == 0x403) && deviceTrackRead(static_cast<int>(i))) ||
                samplerTrack291(static_cast<int>(i), c)) q.kinds |= 1u << i;
        }
}
static bool folderChannel201(const WalkReq& q, const TrackRow& t, const ap::Confirm& c) {
    if (!q.channelTree201 || t.track + cg::kChildGenericInNode != q.trackRef || !channelTrack201(t.cls, c)) return false;
    // Keep root and folder positions distinct. Read, point edit and lane capture all
    // require resolveChannel201 + checkLane201, including the channel's exact role.
    return t.nested ? (t.auditDepth >= 2 && t.auditParentRef) :
           (((q.pointsKey == 0x401 || q.pointsKey == 0x403) && deviceTrackRead(t.cls)) || samplerTrack291(t.cls, c));
}
static const char* ownerRows(Snapshot& s, const WalkReq& q, const ap::Confirm& c);
static const char* nestedTrack(Snapshot& s, const WalkReq& q, const ap::Confirm& c) {   // nullptr: done (found or not); else the walk error
    tr::verdictCount = 0; tr::identityMismatch = false; tr::identityWhy = nullptr; tr::fstringGated = false;
    if (!tr::pinsOk()) return tr::pinFailure;
    QueryPerformanceFrequency(&mr::freq); QueryPerformanceCounter(&mr::t0);
    const bool scopedPlugin = q.rawOwner.named() || q.nestedOwner.named();
    if (!tr::walk(tr::snaps[0], obs::anchors.rootPrimary, scopedPlugin || q.channelTree201 || q.layer298)) return tr::snaps[0].error ? tr::snaps[0].error : "track_tree_walk_failed";
    for (unsigned i = 1; i < tr::snaps[0].count && i < tr::kMaxNodes; ++i) {
        const tr::TNode& n = tr::snaps[0].nodes[i];
        if (n.kind != tr::Kind::Track || n.obj + cg::kChildGenericInNode != q.trackRef || n.depth == 0) continue;
        if (s.trackCount >= kMaxCensus) return nullptr;
        TrackRow& t = s.tracks[s.trackCount++]; memset(&t, 0, sizeof(t));
        t.track = n.obj; t.index = i; t.cls = -1; t.nested = true;
        if (q.audit || scopedPlugin || q.fxPosition || q.channelTree201 || q.layer298) auditTreePosition(t,n,i);
        uintptr_t vt0 = 0;
        if (rdv(n.obj, vt0))
            for (unsigned k = 0; k < sizeof(ap::kTrackNodeClasses) / sizeof(ap::kTrackNodeClasses[0]); ++k)
                if (vt0 == state.base + ap::kTrackNodeClasses[k].vtRva && vtIs(n.obj, 0, ap::kTrackNodeClasses[k].vtRva, ap::kTrackNodeClasses[k].rtti, 0)) t.cls = static_cast<int>(k);
        if (t.cls < 0) { t.skipped = "track_class_without_pinned_automation_node"; return nullptr; }
        if (!c.nestedTracks && !q.audit)   // here only by an admission: it must be for this kind
        {
            KindFlags nested = openFlags(q);
            nested.kinds |= nested.inFolders;   // local tree reads do not extend root eligibility
            if (const char* why = layoutWhy(t, c, nested)) { t.skipped = why; return nullptr; }
        }
        // A folder ref alone cannot prove owner uniqueness. Reuse the same
        // tracks-only snapshot and the same collection walk as track_id=owner.
        // Do not let a matching device on a different track redirect the request.
        const bool nestedFx = nestedFxPlugin(q, t, c);
        if (scopedPlugin && !q.audit && (regularNestedPlugin(t, c) || nestedFx || samplerPlugin332(q,t,c))) {
            WalkReq byOwner = q;
            byOwner.ownerLookup = true;
            if (!q.rawOwner.named()) byOwner.rawOwner = q.nestedOwner;
            const TrackRow requested = t;   // ownerRows reuses this slot
            s.trackCount = 0;   // provisional tree hit, not yet a lane
            if (const char* why = ownerRows(s, byOwner, c)) return why;
            if (identityMismatch) return nullptr;
            if (s.trackCount) {
                if (s.tracks[0].track + cg::kChildGenericInNode != q.trackRef)
                    return "plugin_instance_is_not_on_this_track";
                const TrackRow& found = s.tracks[0];
                if (found.cls != requested.cls || found.auditParentRef != requested.auditParentRef ||
                    found.auditDepth != requested.auditDepth ||
                    !(nestedFx ? nestedFxPlugin(q, found, c) :
                       (regularNestedPlugin(found, c) || samplerPlugin332(q,found,c))))
                    return "nested_plugin_track_identity_changed";
                return nullptr;
            }
            if (!q.resolveMissingCollection || q.rawOwner.named() || !q.nestedOwner.named())
                return "no_lane_for_current_plugin_instance_and_parameter";
            // The complete owner lookup found no such lane on ANY track. Only
            // W8 can now inspect the original track's actual collection. Its
            // instance, parameter and path must still resolve before creation.
            t = requested;
            s.trackCount = 1;
        }
        t.delegated = ap::kTrackNodeClasses[t.cls].delegated;
        if (!rdv(n.obj + aoff::kTrackNode, t.node)) { t.error = "track_automation_node_field_unreadable"; return nullptr; }
        if (!t.node) { t.nodeAbsent = true; t.listed = true; return nullptr; }
        if (!isNode(t.node)) { t.error = "automation_node_not_validated"; return nullptr; }
        uintptr_t root = 0;
        if (!rdv(t.node + aoff::kNodeRoot, root) || root != obs::anchors.rootPrimary) { t.error = "automation_node_not_owned_by_active_root"; return nullptr; }
        walkLanes(s, t, q, c);
        return nullptr;
    }
    return nullptr;
}
// R18-A<<
// P2 R32: track_id=owner. As 15 (pluginOwnerCollectionWalk: the whole project, whatever the track kind), every track of the
// validated tree is checked for a lane with this native key whose device and live controller are the requested pair. Track
// lists only: parts, audio events and markers are never visited. Only the matching track is kept in the snapshot. A track that cannot
// be read, a lane whose owner is unknown, or a second match refuses the lookup. A track class without a pinned node getter may hide
// a lane: a lane found elsewhere is still the right one (complete:false), but "no lane" is then refused by name.
// The ONE ownership routine: every reader and writer that names a plug-in instance finds its track here (WalkReq::ownerLookup).
static const char* ownerTrack(Snapshot& s, const WalkReq& q, const ap::Confirm& c) {
    if (!q.rawOwner.named() || (!q.ownerAll && q.pointsKey < static_cast<long long>(aoff::kPluginKeyBias))) return "plugin_owner_pair_required_for_native_key";
    tr::verdictCount = 0; tr::identityMismatch = false; tr::identityWhy = nullptr; tr::fstringGated = false;
    if (!tr::pinsOk()) return tr::pinFailure;
    QueryPerformanceFrequency(&mr::freq); QueryPerformanceCounter(&mr::t0);
    if (!tr::walk(tr::snaps[0], obs::anchors.rootPrimary, true)) return tr::snaps[0].error ? tr::snaps[0].error : "track_tree_walk_failed";
    return ownerRows(s, q, c);
}
static const char* ownerRows(Snapshot& s, const WalkReq& q, const ap::Confirm& c) {
    s.ownerNodes = tr::snaps[0].count;
    const char* uncovered = nullptr;
    for (unsigned i = 1; i < tr::snaps[0].count && i < tr::kMaxNodes; ++i) {
        const tr::TNode& n = tr::snaps[0].nodes[i];
        if (n.kind == tr::Kind::Opaque && n.trackSlot) { ++s.ownerSkipped; uncovered = "owner_lookup_incomplete_unknown_track_class_in_the_tree"; continue; }
        if (n.kind != tr::Kind::Track || n.depth == 0) continue;
        uintptr_t vt0 = 0;
        if (!rdv(n.obj, vt0)) return "owner_lookup_track_unreadable";
        int cls = -1;
        for (unsigned k = 0; k < sizeof(ap::kTrackNodeClasses) / sizeof(ap::kTrackNodeClasses[0]); ++k)
            if (vt0 == state.base + ap::kTrackNodeClasses[k].vtRva && vtIs(n.obj, 0, ap::kTrackNodeClasses[k].vtRva, ap::kTrackNodeClasses[k].rtti, 0)) cls = static_cast<int>(k);
        if (cls < 0) { ++s.ownerSkipped; if (!uncovered) uncovered = "owner_track_class_not_covered"; continue; }   // no pinned automation node getter
        if (s.trackCount >= kMaxCensus) return "track_list_longer_than_bound";
        ++s.ownerTracks;
        if (nodeRouteOpen(cls, c) && !admitted.reads.has(cls)) ++s.ownerUnseen;
        const unsigned lane0 = s.laneCount, point0 = s.pointCount;
        TrackRow& t = s.tracks[s.trackCount]; memset(&t, 0, sizeof(t));
        t.track = n.obj; t.index = n.depth == 1 ? n.index : i; t.cls = cls; t.nested = n.depth > 1; if (t.nested) auditTreePosition(t,n,i);
        t.delegated = ap::kTrackNodeClasses[cls].delegated;
        if (!rdv(n.obj + aoff::kTrackNode, t.node)) return "track_automation_node_field_unreadable";
        if (!t.node) continue;   // no automation on this track
        if (!isNode(t.node)) return "automation_node_not_validated";
        uintptr_t root = 0;
        if (!rdv(t.node + aoff::kNodeRoot, root) || root != obs::anchors.rootPrimary) return "automation_node_not_owned_by_active_root";
        walkLanes(s, t, q, c);
        if (identityMismatch) return nullptr;
        if (t.error) return t.error;
        bool owns = false;
        for (unsigned k = lane0; k < s.laneCount && k < ap::kMaxLanes; ++k) {
            const LaneRow& L = s.lanes[k];
            if (q.ownerAll ? L.key < aoff::kPluginKeyBias : static_cast<long long>(L.key) != q.pointsKey) continue;
            // Another device's lane cannot be ours, even when that device is gone. Only an unknown owner or our own node decides.
            uintptr_t device = 0;
            if (!L.ownerIsAutomationTrack || !rdv(L.owner + host16::automation_write_profile::facts::kOwnerDeviceInAutomationTrack, device) ||
                device != L.device || (device == q.rawOwner.node && !L.deviceRead)) return "plugin_lane_owner_device_unread";
            if (ownsLane(q, L)) owns = true;
            else if (L.device == q.rawOwner.node) return "plugin_lane_owner_controller_differs";
        }
        if (!owns) { s.laneCount = lane0; s.pointCount = point0; continue; }
        if (s.trackCount) return "plugin_owner_lane_on_more_than_one_track";
        ++s.trackCount;   // whether this kind of track may be answered is decided once, in trackKind
    }
    return s.trackCount ? nullptr : uncovered;
}
static void walk(Snapshot& s, Registry& g, const WalkReq& q) {
    const ap::Confirm c = confirm();
    s.ok = false; s.latch = false; s.error = "not_read"; s.trackCount = s.laneCount = s.pointCount = s.ownerTracks = s.ownerUnseen = s.ownerNodes = s.ownerSkipped = 0;
    s.trackListComplete = s.laneBound = s.pointBound = s.cycle = false;
    obs::anchors.g = &g;
    obs::readAnchors(obs::anchors);
    if (!obs::anchors.ok) { s.error = obs::anchors.error; s.latch = obs::anchors.latch; return; }
    s.trackListComplete = obs::anchors.trackListComplete;
    if (q.ownerLookup) {
        const char* why = ownerTrack(s, q, c);
        if (identityMismatch) return;
        if (tr::identityMismatch) { identityMismatch = true; identityWhy = tr::identityWhy ? tr::identityWhy : "tracks_read_identity_mismatch"; return; }
        if (why) { s.error = why; return; }
        s.ok = true; s.error = nullptr; return;
    }
    for (unsigned i = 0; i < obs::anchors.trackCount && i < kMaxCensus; ++i) {
        const uintptr_t track = obs::anchors.tracks[i];
        if (q.track >= 0 && static_cast<long>(i) != q.track) continue;
        if (q.trackRef && track + cg::kChildGenericInNode != q.trackRef) continue;
        TrackRow& t = s.tracks[s.trackCount++]; memset(&t, 0, sizeof(t));
        t.track = track; t.index = i; t.cls = -1;
        uintptr_t vt0 = 0;
        if (rdv(track, vt0))   // R19-I (F7): exact vtable + RTTI of the row decide (was: only the MIDI reader's classes)
// R18-A>> was:             for (unsigned k = 0; k < sizeof(ap::kTrackNodeClasses) / sizeof(ap::kTrackNodeClasses[0]); ++k)
            for (unsigned k = 0; k < sizeof(ap::kTrackNodeClasses) / sizeof(ap::kTrackNodeClasses[0]); ++k)
// R18-A<<
                if ((ap::kTrackNodeClasses[k].atRoot || q.audit || (openFlags(q).kinds >> k & 1u)) && vt0 == state.base + ap::kTrackNodeClasses[k].vtRva && vtIs(track, 0, ap::kTrackNodeClasses[k].vtRva, ap::kTrackNodeClasses[k].rtti, 0)) t.cls = static_cast<int>(k);
        if (t.cls < 0) {
            t.skipped = "track_class_without_pinned_automation_node";
            for (const auto& k : ap::kTrackNodeClasses) if (!k.atRoot && vt0 == state.base + k.vtRva) t.skipped = "track_kind_not_walked_at_root_in_this_build(audit=1_shows_it)";   // R19-I
            continue;
        }
        t.delegated = ap::kTrackNodeClasses[t.cls].delegated;
        if (!strcmp(ap::kTrackNodeClasses[t.cls].rtti, ".?AVMFolderTrack@Steinberg@@")) {   // R16-N12 (N1): its child tracks are not walked here
            namespace tp = host16_tracks;
            uintptr_t list = 0, first = 0;
            if (!rdv(track + tp::kContainer, list) || !mr::heapObject(list) || !vtIs(list, 0, tp::kTrackListVt, tp::kTrackListClass, 0) || !rdv(list + tp::kListFirst, first))
                t.folderChildren = "folder_track_list_not_validated_children_unknown";
            else if (first) t.folderChildren = "folder_child_tracks_not_walked_root_tracks_only";
            if (identityMismatch) return;
        }
        if (!rdv(track + aoff::kTrackNode, t.node)) { t.error = "track_automation_node_field_unreadable"; continue; }
        if (!t.node) { t.nodeAbsent = true; t.listed = true; continue; }
        if (!isNode(t.node)) { t.error = "automation_node_not_validated"; continue; }
        uintptr_t root = 0;
        if (!rdv(t.node + aoff::kNodeRoot, root) || root != obs::anchors.rootPrimary) { t.error = "automation_node_not_owned_by_active_root"; continue; }
        if (q.nestedOwner.named() && samplerPlugin332(q,t,c)) {
            WalkReq exact332=q;
            exact332.rawOwner=q.nestedOwner;
            walkLanes(s,t,exact332,c);
        } else walkLanes(s, t, q, c);
        if (identityMismatch) return;
    }
// R18-A>> nested lookup (only for an exact track_ref that is not a root track)
    if (q.trackRef && !s.trackCount && (c.nestedTracks || q.audit || openFlags(q).inFolders)) {   // R19-I: also for an observation (audit=1)
        const char* nestedError = nestedTrack(s, q, c);
        if (identityMismatch) return;
        if (tr::identityMismatch) { identityMismatch = true; identityWhy = tr::identityWhy ? tr::identityWhy : "tracks_read_identity_mismatch"; return; }
        if (nestedError) { s.error = nestedError; return; }
    }
// R18-A<<
    s.ok = true; s.error = nullptr;
}

// ── the request frame: two identical walks (retry once), guarded, signature before / after ──
struct Frame { bool guarded = false, stable = false, latched = false; unsigned walks = 0; const char* error = nullptr; const Snapshot* snap = nullptr; double ms = 0; };
static Frame run(Registry& g, const WalkReq& q, const char* label) {
    Frame fr;
    QueryPerformanceFrequency(&freq);
    LARGE_INTEGER start{}; QueryPerformanceCounter(&start);
    auto body = [&] {
        NativeRegionCacheScope regions;
        verdictCount = 0; identityMismatch = false; identityWhy = nullptr;
        if (!pinsOk()) { fr.error = pinFailure; identityMismatch = true; identityWhy = pinFailure; return; }
        unsigned cur = 0;
        for (unsigned w = 0; w < 3; ++w) {
            HOST16_AUTOMATION_TEST_STEP(w);
            walk(snaps[cur], g, q); ++fr.walks;
            fr.snap = &snaps[cur];
            if (identityMismatch) return;
            if (!snaps[cur].ok) { fr.error = snaps[cur].error; fr.latched = snaps[cur].latch; return; }
            if (w && sameSnap(snaps[0], snaps[1])) { fr.stable = true; return; }
            cur ^= 1u;
        }
    };
    fr.guarded = H16_GUARD(body, label);
    LARGE_INTEGER end{}; QueryPerformanceCounter(&end);
    fr.ms = freq.QuadPart ? double(end.QuadPart - start.QuadPart) * 1000.0 / double(freq.QuadPart) : 0;
    return fr;
}
// Common refusals before a walk; true = the reply was written.
static bool preflight(FILE* f) {
    if (state.processLatched || state.hostFault) {
        fputs("\"ok\":false,\"read_only\":true,\"executed\":false,\"host_calls_this_request\":0,\"error\":\"automation_read_refused_after_host_fault_or_exception\",\"latched\":true,\"project_touched\":false}", f);
        return true;
    }
    if (const char* busy = state.sigTicks >= 2 ? hostBusyReason() : hostUiBusyReason()) { state.lastBusy = busy; ++state.busyDeferrals; emitBusy(f); return true; }
    noteActivity(); gateLogReset();
    return false;
}
// After the walk: latch on identity mismatch / anchor latch; true = an error reply was written.
static bool postflight(FILE* f, const Frame& fr, const RegistrySignature& before, unsigned long long callsBefore, const char* busyName) {
    const RegistrySignature after = readSignature();
    if (!sameSignature(before, after)) { state.lastBusy = busyName; ++state.busyDeferrals; emitBusy(f); return true; }
    if (fr.guarded && identityMismatch) latch("automation_read", identityWhy ? identityWhy : "automation_read_identity_mismatch");
    else if (fr.guarded && fr.error && fr.latched) latch("observation_anchors", fr.error);
    if (!fr.guarded || fr.error || identityMismatch) {
        fputs("\"ok\":false,\"read_only\":true,\"error\":", f);
        js(f, !fr.guarded ? "read_chain_guarded_read_fault" : identityMismatch ? (identityWhy ? identityWhy : "automation_read_identity_mismatch") : fr.error);
        fprintf(f, ",\"latched\":%s,\"host_calls_this_request\":%llu,\"gate\":", jb(state.latchedForGood()), state.hostCalls - callsBefore); emitGateLog(f, true);
        fputs(",\"project_touched\":false}", f);
        return true;
    }
    return false;
}

// ── emit helpers ──
static void hex(FILE* f, uintptr_t v) { fprintf(f, "\"%llx\"", static_cast<unsigned long long>(v)); }
static void emitConfirm(FILE* f, const ap::Confirm& c) {
    fprintf(f, ",\"confirmation\":{\"point_list\":%s,\"point_links\":%s,\"lane_links\":%s,\"start_domain\":\"%s\",\"value_normalisation\":%s,\"property_store\":%s,"
               "\"descriptor_cached\":%s,\"lane_owner_kind\":%s,\"midi_node_delegation_ruled_out\":%s,\"source\":\"host16_automation_profile.hpp kConfirm (static; flipped only after the live observations of R14-C)\"}",
            jb(c.pointList), jb(c.pointLinks), jb(c.laneLinks),
            c.startDomain == ap::StartDomain::ProjectSeconds ? "project_seconds" : c.startDomain == ap::StartDomain::ProjectTicks480 ? "project_ticks_480" : "unconfirmed",
            jb(c.valueNormalisation), jb(c.propertyStore), jb(c.descriptorCached), jb(c.laneOwnerKind), jb(c.midiNodeDelegation));
}
static void emitCurveShapes(FILE* f) {
    fprintf(f, ",\"curve_shapes\":{\"image_base\":\"%llx\"", static_cast<unsigned long long>(state.base));
    for (const auto& s : ap::kCurveShapes) fprintf(f, ",\"%s\":\"%llx\"", s.clientName, static_cast<unsigned long long>(s.rva));
    fputs(",\"values\":\"RVAs in the 16 exe (client host_caps curve_shapes); shape_vtable / interpolator_vtable in replies are absolute = image_base + RVA\"}", f);
}
// R16-N12: with the stored start confirmed as PPQ-480 ticks, context_scalar_time = the tempo map replica's seconds of
// that tick when (and only when) the replica's seconds are confirmed (tbr::tempo.secondsOk, the read_midi_parts rule);
// the time base is read once per request in its own guard. Unconfirmed domain: nothing read, nothing served.
static bool tickSeconds = false;
// R19-I (reviewer F4): what a live comparison covers. One audit reply per track kind settles both the node route and the seconds.
constexpr char kKindSettles[] = "inspect_mixer_automation_lane_candidates:track=<root index>:audit=1 (a track in a folder: track_ref=<event_ref>:audit=1) on a track of this kind, compared with the 15 bridge's reply on the same copy";
constexpr char kKindSecondsWhy[] = "automation_seconds_never_compared_live_for_this_track_kind(ticks_served)";
static bool kindSeen(int cls, const ap::Confirm& c) { return c.everyKind || (cls >= 0 && ap::kTrackNodeClasses[cls].seen); }
static bool kindSecondsSeen(int cls, const ap::Confirm& c) { return c.everyKind || (cls >= 0 && ap::kTrackNodeClasses[cls].secondsSeen); }
static bool delegateOpen(const TrackRow& t, const ap::Confirm& c) { return t.delegated && !(c.midiNodeDelegation && kindSeen(t.cls, c)); }
static bool kindSeconds = true;   // of the lane being emitted
static void readTickSeconds(const ap::Confirm& c, uintptr_t activeRoot) {
    tbr::resetTimeBase(); tickSeconds = false;
    if (c.startDomain != ap::StartDomain::ProjectTicks480) return;
    auto body = [&] { NativeRegionCacheScope regions; tbr::readTimeBase(activeRoot); };
    if (!H16_GUARD(body, "host16_timebase_read")) tbr::markFault();
    tickSeconds = tbr::tempo.secondsOk;
}
// R16-N12: per lane KIND (live R15-L12 O2 / O3): a plugin lane (key >= 0x1069; 0x1069 is pan or ParamID 0) keeps its
// start domain unconfirmed and its value raw when the profile restricts the flag to channel lanes.
// Supplementary identity of the lane found by owner. Raw range only: no codec, no assignment, no edit permission.
static void emitRawParameter(FILE* f, const WalkReq& q, const LaneRow& L) {
    if (!ownsLane(q, L) || !L.paramTried || !L.paramFound || !L.param || L.paramWhy ||
        !L.paramOwnerAgrees || !host16_automation_codec::plugin::rangeOk(L.range)) {
        fputs(",\"native_parameter_evidence\":null,\"native_parameter_evidence_why\":", f);
        js(f, L.paramWhy ? L.paramWhy : "native_parameter_not_resolved"); return;
    }
    fprintf(f, ",\"native_parameter_evidence\":{\"native_key\":%u,\"parameter_identity_token\":", L.key); hex(f, L.param);
    fprintf(f, ",\"native_min\":%.9g,\"native_max\":%.9g,\"value_mode\":%u,\"owner_field_is_device\":true,\"raw_only\":true}",
            static_cast<double>(L.range.min), static_cast<double>(L.range.max), L.range.mode);
}
static bool pluginLane(uint32_t key) { return key >= aoff::kPluginKeyBias; }
static ap::StartDomain laneDomain(const ap::Confirm& c, uint32_t key) {
    return c.pluginStartGated && pluginLane(key) ? ap::StartDomain::Unconfirmed : c.startDomain;
}
static std::string periodText(const mr::Domain16& d) {   // seconds per stored unit; null for ticks and for what is not decoded
    char b[40] = "null"; if (d.seconds()) snprintf(b, sizeof(b), "%.17g", d.period); return b;
}
static ap::StartDomain laneDomain(const ap::Confirm& c, const LaneRow& L) { 
    const ap::StartDomain d = laneDomain(c, L.key); 
    return d != ap::StartDomain::ProjectTicks480 || L.domain.ticks() ? d : L.domain.seconds() ? ap::StartDomain::ProjectSeconds : ap::StartDomain::Unconfirmed;
}
static const char* valueGateWhy(const ap::Confirm& c, uint32_t key) {   // null = the native f32 is the 15 value
    if (!pluginLane(key) && key != 0x401 && !(key == 0x1001 && host16_automation_structure::now().sendLanes) && c.valueNormalisation && !c.channelKeysEvery) return "channel_lane_value_compared_live_on_volume_1025_only(settled_by_inspect_mixer_automation_lane_candidates:track=<index>:audit=1_on_a_lane_of_this_key_with_a_point)";   // R19-I (F4)
    return c.pluginValueGated && pluginLane(key) ? "plugin_lane_value_may_be_a_plain_step_index(parameter_range_route_built_but_unconfirmed_on_build)" : nullptr;
}
static const char* startGateWhy(const ap::Confirm& c, uint32_t key, const mr::Domain16& domain) {
    if (domain.kind == -1) return "automation_lane_time_domain_unreadable";
    if (!domain.known()) {   // the kind as stored, for the map
        static char why[80]; snprintf(why, sizeof(why), "automation_lane_time_domain_not_decoded(kind_%d)", domain.kind); return why;
    }
    return c.pluginStartGated && pluginLane(key) && c.startDomain != ap::StartDomain::Unconfirmed ? "start_time_domain_observed_on_channel_lanes_only" : nullptr;
}
static void emitContextTime(FILE* f, ap::StartDomain d, double start) {
    if (kindSeconds && d == ap::StartDomain::ProjectSeconds) fprintf(f, "%.17g", start);
    else if (d == ap::StartDomain::ProjectTicks480 && tickSeconds && kindSeconds) tbr::emitDouble(f, tbr::toSeconds(start));
    else fputs("null", f);
}
static void emitUnavailable(FILE* f, const ap::Confirm& c, bool exactOp) {
    fputs(",\"unavailable_on_build\":[", f);
    bool comma = false;
    auto item = [&](const char* s) { if (comma) fputc(',', f); comma = true; js(f, s); };
    if (!(c.pointList && c.pointLinks)) item(!c.pointList ? "points:point_list_head_tail_unconfirmed_on_build" : "points:point_links_unconfirmed_on_build");
    if (c.startDomain == ap::StartDomain::Unconfirmed) item("context_scalar_time:start_time_domain_unconfirmed");
    else if (c.startDomain == ap::StartDomain::ProjectTicks480 && !tickSeconds) item("context_scalar_time:seconds_need_the_tempo_map_stored_start_is_ticks");
    if (c.startDomain != ap::StartDomain::ProjectTicks480) item("project_tick:start_time_domain_unconfirmed_or_seconds_without_tempo_map");
    if (c.startDomain != ap::StartDomain::Unconfirmed && c.pluginStartGated) item("context_scalar_time.plugin_lanes:start_time_domain_observed_on_channel_lanes_only");
    if (!c.valueNormalisation) item("linear_gain_and_SDK_normalized:value_normalisation_unconfirmed");
    else if (c.pluginValueGated) item("native_float_value.plugin_lanes:stepped_values_are_plain_step_indices_raw_returned_parameter_range_route_unconfirmed");
    if (!c.propertyStore) item("generic_property_store_token:point_property_store_unconfirmed");
    if (!c.descriptorCached) item("descriptor:lane_descriptor_cache_unconfirmed");
    if (!c.laneOwnerKind && !c.laneOwnerDevice && !host16_automation_structure::now().panLanes) item("known_role_and_pan:lane_owner_device_unconfirmed");
    if (!c.midiNodeDelegation) item("midi_instrument_tracks:automation_node_delegate_not_evaluated");
    if (!host16_automation_structure::now().sendLanes) item("send_level_lanes:send_slot_owner_mapping_unavailable_on_build");
    item("mixer_channel_id:owned_by_the_mixer_group_use_track_ref");
    if (!c.nestedTracks && !exactOp) item("unscoped_folder_inventory:use_explicit_track_reference_for_supported_nested_lanes");
    item("context_vtable:time_context_is_a_host_call_on_15");
    if (exactOp) item("capture_phase_ms.read_write_flags_and_gain_law:automation_enable_flags_belong_to_the_mixer_group");
    fputc(']', f);
}
static void emitTail(FILE* f, const ap::Confirm& c, unsigned long long callsBefore, bool exactOp, bool qualifiedSeconds) {
    emitCurveShapes(f); emitConfirm(f, c);
    if (c.startDomain == ap::StartDomain::ProjectTicks480) {   // R16-N12: the seconds source of context_scalar_time
        fputs(",\"context_scalar_time_source\":", f); js(f, qualifiedSeconds && tickSeconds ? tbr::tempo.secondsSource : nullptr);
        fputs(",\"time_base_replica\":", f); tbr::emitReplicaSummary(f);
    }
    fprintf(f, ",\"memory_only\":true,\"host_calls_this_request\":%llu,\"host_writes\":0,\"host_verified_on_build\":false", state.hostCalls - callsBefore);
    emitUnavailable(f, c, exactOp);
}
static const char* shortClass(const char* rtti) {   // ".?AVName@Steinberg@@" -> "Name"
    static char o[96];
    const char* s = rtti && (!strncmp(rtti, ".?AV", 4) || !strncmp(rtti, ".?AU", 4)) ? rtti + 4 : (rtti ? rtti : "");
    size_t n = 0; while (s[n] && s[n] != '@' && n < sizeof(o) - 1) { o[n] = s[n]; ++n; } o[n] = 0;
    return o;
}
static bool ownerIsPanner(const LaneRow& L) { return L.ownerRead && !strcmp(L.ownerClass, ".?AVVstCtrlPanner@Steinberg@@"); }
// R18-A>> the 16 pan signal (R16-N12: every lane owner is MAutomationTrack): its device ([owner+0xc8]) is a VstCtrlPanner
static bool deviceIsPanner(const LaneRow& L) { return L.deviceRead && !strcmp(L.deviceClass, host16::automation_write_profile::facts::kPannerClass); }
static bool panLane(const LaneRow& L, const ap::Confirm& c) { return (c.laneOwnerKind && ownerIsPanner(L)) || (c.laneOwnerDevice && deviceIsPanner(L)); }
// R18-A<<
// R18-A>> pass 2: the value codecs' preconditions (memory only)
// A5: the gain law replica is valid while the four replicated bodies are the ones analysed (FNV-1a 64 of the image bytes)
// and the fader law is mode 0 ([[0x5943ad0]+0xc40] != 4.0, R16-D2's route; the VSTVolumeValue slot 81 reader is pinned).
static const char* gainLawWhy() {
    namespace awp = host16::automation_write_profile;
    namespace awf = host16::automation_write_profile::facts;
    for (const auto& b : awp::kGainLawBodies) {
        uint64_t h = 0xcbf29ce484222325ull;
        for (unsigned i = 0; i < b.length; ++i) { uint8_t x = 0; if (!rdv(state.base + b.rva + i, x)) return "gain_law_body_unreadable"; h ^= x; h *= 0x100000001b3ull; }
        if (h != b.fnv) return "gain_law_body_differs_from_the_analysed_build";
    }
    uintptr_t mixer = 0; double mode = 0;
    if (!rdv(state.base + awf::kMixerGlobalRva, mixer) || !mixer || !objectAddressOk(mixer) || !rdv(mixer + awf::kFaderMode, mode) || !std::isfinite(mode)) return "fader_law_mode_unreadable";
    if (mode == 4.0) return "fader_law_mode_1_unverified_on_build";
    return nullptr;
}
// O10: a plugin lane's codec is served only with the route confirmed and the parameter found with a valid range
static const char* pluginCodecWhy(const LaneRow& L, const ap::Confirm& c) {
    if (!c.pluginParamRoute) return "plugin_parameter_route_unconfirmed_on_build";
    if (!L.paramTried) return "plugin_parameter_not_resolved";
    if (!L.paramFound) return L.paramWhy ? L.paramWhy : "plugin_parameter_not_resolved";
    if (!host16_automation_codec::plugin::rangeOk(L.range)) return "plugin_parameter_range_invalid";
    return nullptr;
}
static void emitPluginParameter(FILE* f, const LaneRow& L, const ap::Confirm& c) {
    const char* why = pluginCodecWhy(L, c);
    fprintf(f, "{\"route_confirmed\":%s,\"resolved\":%s,\"why\":", jb(c.pluginParamRoute), jb(!why)); js(f, why);
    fprintf(f, ",\"parameter_id\":%u,\"parameter_object\":", L.key - aoff::kPluginKeyBias);
    if (L.paramFound) hex(f, L.param); else fputs("null", f);
    if (L.paramFound) fprintf(f, ",\"native_min\":%.9g,\"native_max\":%.9g,\"value_mode\":%u,\"stepped\":%s,\"owner_field_is_device\":%s,\"units_walked\":%u", static_cast<double>(L.range.min),
                              static_cast<double>(L.range.max), L.range.mode, jb(host16_automation_codec::plugin::steppedMode(L.range)), jb(L.paramOwnerAgrees), L.paramUnits);
    fputs(",\"route\":\"[[lane+0x50]+0xc8] VstCtrlInternalEffect/VstCtrlEQ -> VstUnitNode tree -> VstParamValue key +0x24\"}", f);
}
// R18-A<<

// One point in the 15 apx row shape (automation_exact_point_writer.inc apxEmitRows), gated members null.
static void emitApxRow(FILE* f, const PointRow& p, unsigned i, const ap::Confirm& c, const LaneRow& L, bool curveName = false, bool qualifiedStock = false) {
    const uint32_t key = L.key; const ap::StartDomain d = laneDomain(c, L);
    const bool rawOnly = !qualifiedStock && valueGateWhy(c, key) != nullptr;
    fprintf(f, "{\"index_observation\":%u,\"point_id\":\"%llx\",\"context_scalar_time\":", i, static_cast<unsigned long long>(p.at + aoff::kGeneric));
    emitContextTime(f, d, L.domain.seconds() ? L.domain.toSeconds(p.start) : p.start);
    fputs(",\"native_float_value\":", f);
    if (rawOnly) fputs("null", f); else fprintf(f, "%.9g", static_cast<double>(p.value));
    fprintf(f, ",\"native_flags_field30\":%u,\"generic_property_store_token\":", p.flags);
    if (c.propertyStore) hex(f, p.store); else fputs("null", f);
    fprintf(f, ",\"generic_property_contents_verified\":%s,\"shape_kind\":%d,\"shape_vtable\":\"%llx\",\"interpolator_vtable\":\"%llx\",\"shape_xyw\":[%.9g,%.9g,%.9g]",
            jb(c.propertyStore && !p.store), p.shape, static_cast<unsigned long long>(p.curveVt), static_cast<unsigned long long>(p.interpVt),
            static_cast<double>(p.xyw[0]), static_cast<double>(p.xyw[1]), static_cast<double>(p.xyw[2]));
    if (d == ap::StartDomain::ProjectTicks480) fprintf(f, ",\"project_tick\":%.17g", p.start);
    else if (d == ap::StartDomain::ProjectSeconds && tickSeconds) fprintf(f, ",\"project_tick\":%.17g", L.domain.toTick(p.start));
    if (rawOnly) fprintf(f, ",\"native_raw_value\":%.9g", static_cast<double>(p.value));   // R16-N12: raw only (O2 refuted for stepped plugin lanes)
    if (curveName) { fputs(",\"curve_shape\":", f); js(f, p.interpVt == state.base + 0x47ab080 ? "linear" : p.interpVt == state.base + 0x47ab0c8 ? "step" : p.interpVt == state.base + 0x47ab220 ? "bezier" : nullptr); }
    fputc('}', f);
}
// G. Evidence only. A shared key, an address or an order alone proves neither a parameter nor a send slot.
static void emitEvidence(FILE* f,const LaneRow& L,unsigned position,bool secondsQualified) {
    const bool primary = L.ownerIsAutomationTrack && L.deviceRead && L.device && !L.deviceThisOffset;
    const bool sdk = primary && L.controller && L.key >= aoff::kPluginKeyBias;
    const bool param = sdk && L.paramTried && L.paramFound && L.param && L.paramOwnerAgrees;
    const bool range = param && host16_automation_codec::plugin::rangeOk(L.range);
    fprintf(f, ",\"binding_observation\":{\"ordinal\":%u,\"device_identity_token\":",position);
    if (primary) hex(f,L.device); else fputs("null",f);
    fputs(",\"controller_identity_token\":",f);
    if (sdk) hex(f,L.controller); else fputs("null",f);
    fputs(",\"parameter_identity_token\":",f);
    if (param) hex(f,L.param); else fputs("null",f);
    fputs(",\"sdk_id_candidate\":",f);
    if (param) fprintf(f,"%u",L.key - aoff::kPluginKeyBias); else fputs("null",f);
    fprintf(f,",\"unique_key_and_owner\":%s,\"native_range_valid\":%s,\"send_level_key_candidate\":%s,"
              "\"seconds_qualified\":%s,\"seconds_if_ticks_is_diagnostic_only\":true,\"retry_audit_from\":",
              jb(param),jb(range),jb(L.key==0x1001),jb(secondsQualified));
    if (L.key>=aoff::kPluginKeyBias && L.storedPoints && !L.paramTried) fprintf(f,"%u",position);
    else fputs("null",f);
    fputs(",\"assignment_verified\":false,\"sdk_called\":false,\"automation_writes_enabled_by_this_observation\":false}",f);
}
static void emitAuditTrack(FILE* f,const TrackRow& t) {
    fputs(",\"audit_track\":{\"lookup\":",f); js(f,t.nested ? "tree" : "root");
    fputs(",\"node_identity_token\":",f);
    if (t.listed && t.node && !t.skipped && !t.error) hex(f,t.node); else fputs("null",f);
    if (t.nested) {
        fprintf(f,",\"tree_depth\":%u,\"tree_child_index\":%u,\"tree_parent_ref\":",t.auditDepth,t.auditChildIndex);
        if (t.auditParentRef) hex(f,t.auditParentRef); else fputs("null",f);
    }
    fputc('}',f);
}
static void emitAudit(FILE* f, const Snapshot& s, const LaneRow& L, unsigned position, bool secondsQualified) {
    fprintf(f, ",\"audit\":{\"kind\":\"unconfirmed_observation_not_data\",\"lane_prev18_is_previous_lane\":%s,\"lane_owner38_is_node\":%s,\"flags78\":\"%x\","
               "\"point_list_domain_type\":%d,\"point_list_domain_period\":%s,\"descriptor_cached_validated\":%s,\"descriptor_key\":", jb(L.prevAgrees), jb(L.ownerAgrees), L.flags, L.domain.kind, periodText(L.domain).c_str(), jb(L.descValid));
    if (L.descValid) fprintf(f, "%u", L.descKey); else fputs("null", f);
    fprintf(f, ",\"descriptor_key_equals_lane_key\":%s,\"container_validated\":%s,\"list_id_counter_a8\":%llu,\"point_walk\":{\"walked\":%s,\"error\":",
            jb(L.descValid && L.descKey == L.key), jb(L.containerValid), L.listIdCounter, jb(L.pointsWalked));
    js(f, L.pointsServed ? L.pointsError : L.auditError);
    fprintf(f, ",\"head_is_param_event\":%s,\"tail_is_param_event\":%s,\"points_read\":%u,\"reached_tail\":%s,\"prev18_agree\":%u,\"owner38_is_container\":%u,\"raw\":[",
            jb(L.storedPoints > 0 && s.points[L.firstPoint].at == L.listHead), jb(L.pointsEnded && L.pointCount > 0), L.pointCount, jb(L.pointsEnded),
            L.prevAgreeCount, L.ownerAgreeCount);
    const unsigned listed = L.storedPoints < ap::kAuditPoints ? L.storedPoints : ap::kAuditPoints;
    for (unsigned k = 0; k < listed && L.firstPoint + k < ap::kMaxPoints; ++k) {
        const PointRow& p = s.points[L.firstPoint + k];
        fprintf(f, "%s{\"start_f64_0x58\":%.17g,\"value_f32_0x60\":%.9g,\"flags_0x30\":%u,\"store_0x28_zero\":%s,\"shape_kind\":%d,\"interpolator\":", k ? "," : "",
                p.start, static_cast<double>(p.value), p.flags, jb(!p.store), p.shape);
        js(f, p.interpVt == state.base + 0x47ab080 ? "linear" : p.interpVt == state.base + 0x47ab0c8 ? "step" : p.interpVt == state.base + 0x47ab220 ? "bezier" : p.interpVt ? "other" : "none");
        fprintf(f, ",\"xyw\":[%.9g,%.9g,%.9g]", static_cast<double>(p.xyw[0]), static_cast<double>(p.xyw[1]), static_cast<double>(p.xyw[2]));
        fputs(",\"seconds_if_ticks\":", f); if (L.domain.seconds()) tbr::emitDouble(f, L.domain.toSeconds(p.start)); else if (tickSeconds) tbr::emitDouble(f, tbr::toSeconds(p.start)); else fputs("null", f);   // R19-I (F4): what is compared with 15
        fputc('}', f);
    }
    // R16-N12: the raw list is capped (kAuditPoints); the walk is not: points_read counts the whole chain
    fprintf(f, "],\"raw_listed\":%u,\"raw_cap\":%u}", listed, ap::kAuditPoints);
// R18-A>>
    emitEvidence(f,L,position,secondsQualified);
    fprintf(f, ",\"owner_device\":{\"owner_is_MAutomationTrack\":%s,\"device\":\"%llx\",\"device_class\":", jb(L.ownerIsAutomationTrack), static_cast<unsigned long long>(L.device));
    js(f, L.deviceRead ? shortClass(L.deviceClass) : nullptr);
    fputs(",\"device_this_offset\":", f); if (L.deviceRead) fprintf(f, "%u", L.deviceThisOffset); else fputs("null", f);
    fputs(",\"settles\":\"O8 (pan = VstCtrlPanner device) and O10 (plugin lane device)\"}", f);
    if (L.key >= aoff::kPluginKeyBias) {   // R19-I: O10 / O10b, an observation: the parameter and its range as found, never used while unconfirmed
        fprintf(f, ",\"plugin_parameter\":{\"searched\":%s,\"found\":%s,\"why\":", jb(L.paramTried), jb(L.paramFound));
        js(f, L.paramFound ? nullptr : L.paramTried ? L.paramWhy : (L.storedPoints ? "audit_parameter_limit_retry_from_ordinal" : "no_stored_points_on_this_lane"));
        if (L.paramFound) fprintf(f, ",\"native_min\":%.9g,\"native_max\":%.9g,\"value_mode\":%u,\"owner_field_is_device\":%s", static_cast<double>(L.range.min), static_cast<double>(L.range.max), L.range.mode, jb(L.paramOwnerAgrees));
        fputs(",\"settles\":\"O10 (range) and O10b (step count = max - min)\"}", f);
    }
    fputc('}', f);
// R18-A<<
}

// ── request grammars ──
static bool parseUnsigned(const char*& p, unsigned long long& v, unsigned long long max) {
    if (*p < '0' || *p > '9' || (p[0] == '0' && p[1] >= '0' && p[1] <= '9')) return false;
    v = 0; while (*p >= '0' && *p <= '9') { v = v * 10 + unsigned(*p - '0'); if (v > max) return false; ++p; }
    return true;
}
struct CandReq { long track = -1; unsigned long long ref = 0; unsigned from = 0; bool audit = false; const char* error = nullptr; };
static CandReq parseCandidates(const char* arg) {
    CandReq r; bool seenT = false, seenF = false, seenA = false;
    const char* p = arg;
    while (p && *p) {
        if (*p != ':') { r.error = "candidates_grammar_track_from_audit"; return r; }
        ++p;
        unsigned long long v = 0;
        if (!strncmp(p, "track=", 6) && !seenT) { p += 6; if (!parseUnsigned(p, v, 99999)) { r.error = "invalid_track_index"; return r; } r.track = static_cast<long>(v); seenT = true; }
        else if (!strncmp(p, "track_ref=", 10) && !seenT) {   // R19-I: the observation reaches a track inside a folder
            p += 10; const char* b = p; while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f')) { r.ref = r.ref << 4 | static_cast<unsigned>(*p <= '9' ? *p - '0' : *p - 'a' + 10); ++p; }
            if (p == b || p - b > 16 || !r.ref) { r.error = "invalid_track_ref"; return r; }
            seenT = true;
        }
        else if (!strncmp(p, "from=", 5) && !seenF) { p += 5; if (!parseUnsigned(p, v, 99999)) { r.error = "invalid_from"; return r; } r.from = static_cast<unsigned>(v); seenF = true; }
        else if (!strncmp(p, "audit=", 6) && !seenA && (p[6] == '0' || p[6] == '1')) { r.audit = p[6] == '1'; p += 7; seenA = true; }
        else { r.error = "candidates_grammar_track_from_audit"; return r; }
    }

    return r;
}
struct LaneReq {
    host16_plugin_scope::Owner plugin;
    unsigned pid = 0; unsigned long long root = 0, track = 0; char key[24] = {}; long long nativeKey = -1;
    const char* symbol = nullptr; int send = -1; bool pan = false; const char* error = nullptr;
    bool priorityHistory = false;
    bool ownerLookup = false, ownerAll = false, audit = false;   // P2 R32: track_id=owner, parameter_key=all, :audit=1
    unsigned long long observed = 0;                            // P2 R32: :observed=<ticket of an :audit=1 reply>
};
static LaneReq parseLane(const char* arg) {
    LaneReq r; int used = 0;
    if (!arg || strlen(arg) > host16_plugin_scope::kScopeBytes) { r.error = "channel_automation_exact_scope_and_supported_parameter_key_required"; return r; }
    char body[host16_plugin_scope::kScopeBytes + 1];   // P2 R32: a last :audit=1 or :observed=<ticket>, on either form
    memcpy(body, arg, strlen(arg) + 1);
    if (char* tail = strrchr(body, ':')) {
        char again[32] = {}; unsigned long long ticket = 0;
        if (!strcmp(tail, ":audit=1")) { r.audit = true; *tail = 0; }
        else if (!strcmp(tail, ":priority_history=1")) { r.priorityHistory = true; *tail = 0; }
        else if (sscanf_s(tail, ":observed=%llx", &ticket) == 1 && ticket && snprintf(again, sizeof(again), ":observed=%llx", ticket) > 0 && !strcmp(tail, again)) { r.observed = ticket; *tail = 0; }
    }
    arg = body;
    if (r.priorityHistory && !strstr(arg, ":track_id=owner:parameter_key=all:")) {
        r.error = "priority_history_requires_all_lanes_of_one_owner"; return r;
    }
    if (strstr(arg, ":track_id=owner:")) {   // exact text form only: a native plug-in key (or all) plus the instance that owns it
        const size_t len = strlen(arg);
        unsigned long long key = 0;
        char head[160] = {};
        r.error = "plugin_owner_pair_required_for_native_key";
        if (sscanf_s(arg, "expected_pid=%u:expected_root=%llx:", &r.pid, &r.root) != 2 || !r.pid || !r.root) return r;
        r.ownerAll = strstr(arg, ":parameter_key=all:") != nullptr;
        int hn = 0;
        if (r.ownerAll) hn = snprintf(head, sizeof(head), "expected_pid=%u:expected_root=%llx:track_id=owner:parameter_key=all", r.pid, r.root);
        else {
            if (sscanf_s(arg, "expected_pid=%*u:expected_root=%*llx:track_id=owner:parameter_key=native_%llu%n", &key, &used) != 1 ||
                key < aoff::kPluginKeyBias || key > 0xffffffffull) return r;
            hn = snprintf(head, sizeof(head), "expected_pid=%u:expected_root=%llx:track_id=owner:parameter_key=native_%llu", r.pid, r.root, key);
            if (hn != used) return r;
        }
        if (static_cast<size_t>(hn) >= len || memcmp(arg, head, static_cast<size_t>(hn)) ||
            !host16_plugin_scope::parseOwner(arg + hn, len - static_cast<size_t>(hn), r.plugin) || !r.plugin.named()) return r;
        if (r.ownerAll && r.observed) { r.error = "observation_ticket_belongs_to_one_lane"; return r; }
        r.error = nullptr; r.ownerLookup = true;
        if (r.ownerAll) { strcpy_s(r.key, "all"); return r; }
        snprintf(r.key, sizeof(r.key), "native_%llu", key);
        r.nativeKey = static_cast<long long>(key); return r;
    }
    unsigned long long a = 0, b = 0; unsigned serial = 0;
    if (sscanf_s(arg, "expected_pid=%u:expected_root=%llx:track_id=%llx-%u", &r.pid, &a, &b, &serial) == 4) { r.error = "mixer_channel_id_not_resolvable_on_build_use_track_ref_from_inspect_project_track_tree"; return r; }
    if (sscanf_s(arg, "expected_pid=%u:expected_root=%llx:track_id=%llx:parameter_key=%23[a-z0-9_]%n", &r.pid, &r.root, &r.track, r.key, static_cast<unsigned>(sizeof(r.key)), &used) != 4 ||
        used <= 0 || !r.pid || !r.root || !r.track) { r.error = "channel_automation_exact_scope_and_supported_parameter_key_required"; return r; }
    char canonical[192] = {};
    const int n = snprintf(canonical, sizeof(canonical), "expected_pid=%u:expected_root=%llx:track_id=%llx:parameter_key=%s", r.pid, r.root, r.track, r.key);
    if (n != used || memcmp(arg, canonical, static_cast<size_t>(n))) { r.error = "channel_automation_exact_scope_and_supported_parameter_key_required"; return r; }
    if (!host16_plugin_scope::parseOwner(arg + used, strlen(arg + used), r.plugin) ||
        (r.plugin.named() && strncmp(r.key, "native_", 7))) { r.error = "plugin_owner_pair_required_for_native_key"; return r; }
    if (!strncmp(r.key, "native_", 7)) {
        const char* p = r.key + 7; unsigned long long v = 0;
        if (!parseUnsigned(p, v, 0xffffffffull) || *p) { r.error = "native_key_decimal_required"; return r; }
        if (r.plugin.named() && (v < aoff::kPluginKeyBias || (r.key[7] == '0' && r.key[8]))) { r.error = "native_key_decimal_required"; return r; }
        r.nativeKey = static_cast<long long>(v); return r;
    }
    p0_channel_automation::Parameter prm{};
    if (!p0_channel_automation::selectParameter(r.key, prm)) { r.error = "channel_automation_exact_scope_and_supported_parameter_key_required"; return r; }
    r.symbol = prm.symbol; r.nativeKey = prm.key; r.send = prm.send; r.pan = prm.family == p0_channel_automation::ParameterFamily::Panner;
    return r;
}
// ── P2 R32: what the one-lane read adds ──
// Local walk only. Never change admitted.writes or the global class profile.
static bool deviceTrackRead(int cls) {
    return cls >= 0 && !strcmp(ap::kTrackNodeClasses[cls].rtti, ".?AVMDeviceTrackEvent@Steinberg@@");
}
static void allowReadTree(WalkReq& q, bool candidates) {
    const ap::Confirm c = confirm();
    for (unsigned i = 0; i < sizeof(ap::kTrackNodeClasses) / sizeof(ap::kTrackNodeClasses[0]); ++i) {
        // Explicit channel_keys or an exact plugin read. Neither admits this class for edits.
        if (q.trackRef && samplerTrack291(static_cast<int>(i), c) &&
            (candidates || (!q.audit && !q.ownerLookup && c.instrumentOwnerLane && q.rawOwner.named() &&
                            q.pointsKey >= static_cast<long long>(aoff::kPluginKeyBias)))) {
            q.kinds |= 1u << i;
            q.inFolders |= 1u << i;
        }
        if (candidates && q.trackRef && c.laneLinks && deviceTrackRead(static_cast<int>(i)) &&
            !nodeRouteOpen(static_cast<int>(i), c)) q.kinds |= 1u << i;
        if (deviceTrackRead(static_cast<int>(i)) ||
            ((candidates || q.rawOwner.named() || q.nestedOwner.named()) && regularPluginTrack(static_cast<int>(i), c)) ||
            (candidates && !strcmp(ap::kTrackNodeClasses[i].rtti, ".?AVMAudioTrackEvent@Steinberg@@")))
            q.inFolders |= 1u << i;
    }
}
static bool instrumentTrack(int cls) { return cls >= 0 && !strcmp(ap::kTrackNodeClasses[cls].rtti, ".?AVMInstrumentTrackEvent@Steinberg@@"); }
// Is the lane layout of this track's kind known? nullptr = yes, by a live record or by an observation of this session.
static const char* layoutWhy(const TrackRow& t, const ap::Confirm& c, const KindFlags& flags) {
    if (nodeRouteOpen(t.cls, c) && !flags.has(t.cls)) return "automation_node_route_never_compared_live_for_this_track_kind";
    if (t.nested && !c.nestedTracks && !flags.has(t.cls, true)) return "owner_track_inside_a_folder_unconfirmed_on_build";
    return nullptr;
}
// The ONE place that decides about a track kind. read: may a plain read answer. write: may a write path go on to its own checks.
struct KindVerdict { const char *read, *write; };
static KindVerdict trackKind(const TrackRow& t, const ap::Confirm& c, bool owner, bool scoped = false) {
    const bool shut = owner && !c.instrumentOwnerLane && !admitted.reads.has(t.cls);
    const char* write = layoutWhy(t, c, admitted.writes);
    if (!write && !kindSeen(t.cls, c) && !admitted.writes.has(t.cls)) write = "track_kind_never_observed_on_this_build";
    KindFlags reads = admitted.reads;
    if (c.instrumentOwnerLane && (owner || scoped) && t.nested && t.auditDepth == 2 && deviceTrackRead(t.cls)) reads.admit(t.cls, true);
    if ((owner || scoped) && regularNestedPlugin(t, c)) reads.admit(t.cls, true);
    return {shut ? "instrument_owner_lane_unconfirmed_on_build" : layoutWhy(t, c, reads), write};
}
// The walk of a read or a write path may enter what an observation admitted for it.
static void allowAdmitted(WalkReq& q, const KindFlags& flags) { q.kinds = flags.kinds; q.inFolders = flags.inFolders; q.given = true; }
// The writer's frame token of the same lane (host16_automation_write.inc capture): 15's `revision` is its expected_frame.
static uint64_t laneFrame(const Snapshot& s, const LaneRow& L, bool plugin,
                          const host16_automation_write_core::FolderChannel& route201) {
    namespace awc = host16_automation_write_core;
    static awc::Frame fr;
    fr.complete = true; fr.owner = L.owner; fr.lane = L.lane + aoff::kLaneLookupIface; fr.key = L.key; fr.count = L.pointCount;
    fr.folder201 = route201; fr.timeKind = L.domain.kind;
    fr.period = laneDomain(confirm(), L) == ap::StartDomain::ProjectSeconds ? L.domain.period : 0;
    fr.plugin = plugin; fr.binding = {}; fr.pmin = fr.pmax = 0; fr.pmode = 0; fr.param = 0;
    if (plugin) { fr.binding = {L.device, L.controller}; fr.pmin = L.range.min; fr.pmax = L.range.max; fr.pmode = L.range.mode; fr.param = L.param; }
    if (!fr.rows.room(L.pointCount)) return 0;
    for (unsigned k = 0; k < L.pointCount; ++k) {
        const PointRow& p = s.points[L.firstPoint + k]; awc::Row& r = fr.rows[k];
        r.id = p.at + aoff::kGeneric; r.tick = p.start; r.value = p.value; r.flags = p.flags; r.store = p.store; r.shape = p.shape;
        r.shapeVt = p.curveVt; r.interpVt = p.interpVt; memcpy(r.xyw, p.xyw, sizeof(r.xyw));
    }
    return awc::token(fr);
}
static uint64_t kindTicket(const TrackRow& t, uint64_t frame, bool owner) {
    host16_automation_write_core::Fnv h; h.add(frame); h.add(t.cls); h.add(t.nested); h.add(t.track); h.add(t.node); h.add(owner);
    return h.h ? h.h : 1;
}
// 15 needs no lane to know a track's automation node, in a folder or not. Without points the node itself is the evidence: exact class, active project,
// complete lane list (nestedTrack / the root walk checked them), read through a getter whose result is known for this class.
static bool nodeSettles(const TrackRow& t, const ap::Confirm& c) { return t.node && t.listed && !t.error && !t.skipped && (!nodeRouteOpen(t.cls, c) || admitted.reads.has(t.cls)); }
static uint64_t nodeTicket(const TrackRow& t) { host16_automation_write_core::Fnv h; h.add(0x6e6f6465u); h.add(t.laneCount); return kindTicket(t, h.h, false); }
// What Cubase plays for a stored plug-in point, 0..1, as 15 reports it (baseline-D156 client core/automation.py:820-831, 1212-1219).
// A continuous parameter stores that number itself, although its native range is 0..32767; a stepped one stores the step.
// Compared on 16: astra-live22b packet 46 (keys 4267: mode 2, 0..32767; 4266: mode 3, 0..23) against 15's reply for the same
// project (r16-native/fixtures/live-L12): 10 of 10 and 5 of 5 equal. codec::plugin in
// host16_automation_codec.hpp decodes the same two forms since R33. This function adds one thing: a range never compared is refused.
static const char* played(const host16_automation_codec::plugin::Range& r, float v, float& n) {
    namespace cp = host16_automation_codec::plugin;
    if (!cp::rangeOk(r)) return "plugin_parameter_range_invalid";
    const bool unit = r.min == 0 && r.max == 1;
    if (r.mode == cp::kModeContinuous && (unit || (r.min == 0 && r.max == 32767))) {
        if (!std::isfinite(v) || v < 0) return "stored_value_outside_the_parameter_range";
        n = v < 1 ? v : 1.0f; return nullptr;
    }
    if (r.mode == cp::kModeStepped || (r.mode == cp::kModeToggle && unit)) return cp::decode(r, v, n) ? nullptr : "stored_value_outside_the_parameter_range";
    return "plugin_value_range_never_compared_with_cubase_15";
}
static const char* playedWhy(const Snapshot& s, const LaneRow& L) {
    if (!L.paramFound) return L.paramWhy ? L.paramWhy : "plugin_parameter_not_resolved";
    float n = 0;
    if (!L.storedPoints) return played(L.range, L.range.min, n);
    for (unsigned k = 0; k < L.storedPoints; ++k) if (const char* why = played(L.range, s.points[L.firstPoint + k].value, n)) return why;
    return nullptr;
}
static void emitOwnerLookup(FILE* f, const Snapshot& s, const Frame& fr, bool audit) {
    fprintf(f, "{\"scope\":\"all_tracks\",\"complete\":%s,\"tracks_checked\":%u,\"tracks_not_covered\":%u,\"tracks_of_unconfirmed_kind\":%u,\"tree_nodes\":%u,\"walks\":%u,\"walk_ms\":%.3f,\"matches\":%u,\"observation_only\":%s}",
            jb(!s.ownerSkipped), s.ownerTracks, s.ownerSkipped, s.ownerUnseen, s.ownerNodes, fr.walks, fr.ms, s.trackCount, jb(audit));
}
// Everything a person or a script compares with Cubase 15 before it passes the ticket on. Not data.
static void emitKindObservation(FILE* f, const Snapshot& s, const TrackRow& t, const LaneRow* L, uint64_t ticket) {
    fputs(",\"kind_observation\":{\"track_class\":", f); js(f, shortClass(ap::kTrackNodeClasses[t.cls].rtti));
    fprintf(f, ",\"inside_folder\":%s,\"admitted\":%s,\"write_layout_admitted\":%s,\"ticket\":", jb(t.nested), jb(admitted.reads.has(t.cls, t.nested)), jb(admitted.writes.has(t.cls, t.nested)));
    if (ticket) hex(f, static_cast<uintptr_t>(ticket)); else fputs("null", f);
    fputs(",\"ticket_why\":", f); js(f, ticket || admitted.reads.has(t.cls) ? nullptr : "a_lane_without_points_settles_nothing");
    fputs(",\"settled_by\":", f); js(f, !ticket ? nullptr : L && L->pointCount ? "points" : "automation_node_of_this_track");
    fputs(",\"seconds_if_ticks\":", f);
    if (!L || !tickSeconds) { fputs("null}", f); return; }
    fputc('[', f);
    for (unsigned k = 0; k < L->storedPoints && k < 64; ++k) { if (k) fputc(',', f); const double at = s.points[L->firstPoint + k].start; tbr::emitDouble(f, L->domain.toSeconds(at)); }
    fputs("]}", f);
}
// No lane for the key, or parameter_key=all: every lane of this instance (15 inspect_plugin_automation_lanes, without its SDK columns).
static bool samplerOwner329(const Snapshot&, const TrackRow&, const ap::Confirm&, const LaneReq&, bool direct332=false);
static void ownerListing(FILE* f, const LaneReq& lr, const Frame& fr, const ap::Confirm& c, uintptr_t root, unsigned long long callsBefore, uint64_t historyBefore) {
    const Snapshot& s = *fr.snap;
    const TrackRow* t = s.trackCount ? &s.tracks[0] : nullptr;
    const char* why = !fr.stable ? "channel_automation_scope_changed_during_points_read" : t && !lr.audit && !samplerOwner329(s,*t,c,lr) ? trackKind(*t, c, true).read : nullptr;
    for (unsigned i = 0; t && !why && i < s.laneCount; ++i) if (s.lanes[i].device == lr.plugin.node && s.lanes[i].key >= aoff::kPluginKeyBias)
        for (unsigned k = i + 1; k < s.laneCount; ++k) if (s.lanes[k].key == s.lanes[i].key && s.lanes[k].device == lr.plugin.node) why = "native_key_not_unique_in_track_automation_node";
    const bool ok = lr.ownerAll && !why;
    fprintf(f, "\"ok\":%s,\"error\":", jb(ok)); js(f, why ? why : ok ? nullptr : "no_lane_for_current_plugin_instance_and_parameter");
    fputs(",\"read_only_project\":true,\"mutation_submitted\":false,\"project_touched\":false,\"parameter_key\":", f); js(f, lr.key);
    if (why) { fputc('}', f); return; }
    fprintf(f, ",\"owner_node\":\"%llx\",\"owner_controller\":\"%llx\",\"observed_pid\":%lu,\"active_root\":\"%llx\",\"observed_walks_equal\":true,\"owner_lookup\":",
            lr.plugin.node, lr.plugin.controller, GetCurrentProcessId(), static_cast<unsigned long long>(root));
    emitOwnerLookup(f, s, fr, lr.audit);
    if (lr.priorityHistory) {
        fputs(",\"owner_history_before\":", f);
        if (historyBefore) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(historyBefore));
        else fputs("null", f);
    }
    if (lr.ownerAll) {
        fputs(",\"track_ref\":", f); if (t) hex(f, t->track + cg::kChildGenericInNode); else fputs("null", f);
        fputs(",\"lanes\":[", f);
        bool first = true;
        for (unsigned i = 0; i < s.laneCount; ++i) {
            const LaneRow& L = s.lanes[i];
            if (L.key < aoff::kPluginKeyBias || L.device != lr.plugin.node) continue;
            fprintf(f, "%s{\"native_key\":%u,\"parameter_id\":%u,\"lane_ref\":", first ? "" : ",", L.key, L.key - aoff::kPluginKeyBias); hex(f, L.lane + aoff::kGeneric);
            fputs(",\"point_count\":", f); if (L.pointsServed && L.pointsEnded) fprintf(f, "%u", L.pointCount); else fputs("null", f);
            fputs(",\"points_error\":", f); js(f, L.chainBound ? "point_chain_longer_than_bound" : L.pointsError); fputc('}', f); first = false;
        }
        fputc(']', f);
    }
    fprintf(f, ",\"memory_only\":true,\"host_writes\":0,\"host_calls_this_request\":%llu}", state.hostCalls - callsBefore);
}
}  // namespace au

static const char* resolveChannel201(const au::Snapshot& s, const au::TrackRow& t, int sendIndex,
                                     bool pan, host16_automation_write_core::FolderChannel& route, bool& mismatch201, bool mute298 = false);
namespace au {
// ownerRows reduces the tree to one track only after testing each matching
// key's actual device AND controller. Verify its sampler mixer registration,
// as in the channel inventory, without granting a track class for writes.
static bool samplerOwner329(const Snapshot& s, const TrackRow& t, const ap::Confirm& c, const LaneReq& lr, bool direct332) {
    if ((!lr.ownerLookup && !direct332) || !lr.plugin.named() || lr.audit || lr.observed ||
        !c.instrumentOwnerLane || !samplerTrack291(t.cls,c) ||
        s.trackCount != 1 || !t.track || !t.node || t.skipped || s.cycle) return false;
    host16_automation_write_core::FolderChannel route{};
    bool mismatch=false;
    const char* why=resolveChannel201(s,t,-1,false,route,mismatch);
    if (mismatch) latch("mixer_read",why);
    return !why && !mismatch && route.track==t.track && route.channel;
}
}  // namespace au
// inspect_mixer_automation_lane_candidates on 16 (level 0, memory).
static void opAutomationLaneCandidates(FILE* f, const char* op) {
    using namespace au;
    const unsigned long long callsBefore = state.hostCalls;
    const size_t n = host_profile::operationNameLength(op);
    const CandReq cr = parseCandidates(op[n] ? op + n : nullptr);
    if (cr.error) { fputs("\"ok\":false,\"error\":", f); js(f, cr.error); fputs(",\"grammar\":\"inspect_mixer_automation_lane_candidates[:track=<n>|:track_ref=<hex>][:from=<n>][:audit=1]\",\"project_touched\":false}", f); return; }
    if (preflight(f)) return;
    const RegistrySignature sigBefore = readSignature();
    static Registry g;
    if (!guardedRegistry(g)) {
        if (g.identityMismatch) latch("4_registry", g.error);
        fputs("\"ok\":false,\"read_only\":true,\"error\":", f); js(f, g.error ? g.error : "registry_unavailable"); fputs(",\"project_touched\":false}", f); return;
    }
    if (!g.activeRoot) { fputs("\"ok\":false,\"error\":\"no_current_project\",\"project_touched\":false}", f); return; }
    const ap::Confirm c = confirm();
    WalkReq q; q.track = cr.track; q.trackRef = static_cast<uintptr_t>(cr.ref); q.pointCap = ap::kCandidatePoints; q.audit = cr.audit; q.auditFrom = cr.from;
    if (q.trackRef) allowAdmitted(q, admitted.reads);   // P2 R32
    if (q.trackRef && !cr.audit) allowReadTree(q, true);
    tickSeconds = false;
    const Frame fr = run(g, q, "host16_read_chain_automation_candidates");
    if (postflight(f, fr, sigBefore, callsBefore, "project_list_changed_during_automation_read")) return;
    readTickSeconds(c, g.activeRoot);
    const Snapshot& s = *fr.snap;
    if (cr.ref && !s.trackCount) { fputs("\"ok\":false,\"read_only\":true,\"error\":\"track_ref_not_found_in_the_track_tree\",\"project_touched\":false}", f); return; }   // R19-I
    if (cr.track >= 0 && !s.trackCount) { fputs("\"ok\":false,\"read_only\":true,\"error\":\"observation_track_index_out_of_range\",\"project_touched\":false}", f); return; }
    bool queryFailed = false;
    for (unsigned i = 0; i < s.trackCount && i < kMaxCensus; ++i) if (s.tracks[i].error) queryFailed = true;
    const unsigned end = cr.from + ap::kPageLanes < s.laneCount ? cr.from + ap::kPageLanes : s.laneCount;
    const bool truncated = end < s.laneCount || s.laneBound;
    const bool ok = fr.stable && !truncated && !s.cycle && !queryFailed;
    bool samplerBound291 = false;
    const char* samplerIssue291 = nullptr;
    if (cr.ref && !cr.audit && s.trackCount == 1 && fr.stable && !queryFailed && !s.cycle) {
        const TrackRow& row291 = s.tracks[0];
        if (samplerTrack291(row291.cls, c) && row291.listed && !row291.skipped && row291.node &&
            row291.track + cg::kChildGenericInNode == cr.ref) {
            host16_automation_write_core::FolderChannel route291{};
            bool mismatch291 = false;
            samplerIssue291 = resolveChannel201(s, row291, -1, false, route291, mismatch291);
            if (mismatch291) latch("mixer_read", samplerIssue291);
            samplerBound291 = !samplerIssue291 && !mismatch291 && route291.track == row291.track && route291.channel;
        }
    }
    bool everyReturnedTimeQualified = cr.from < end;
    fprintf(f, "\"ok\":%s,\"read_only_project\":true,\"active_project_unchanged\":true,\"walked\":%u,\"truncated\":%s,\"cycle\":%s,\"query_failed\":%s,\"lanes\":[",
            jb(ok), s.laneCount, jb(truncated), jb(s.cycle), jb(queryFailed));
    for (unsigned i = cr.from; i < end && i < ap::kMaxLanes; ++i) {
        const LaneRow& L = s.lanes[i];
        const TrackRow* t = nullptr;
        for (unsigned k = 0; k < s.trackCount && k < kMaxCensus; ++k) if (s.tracks[k].index == L.track && s.tracks[k].firstLane <= i && i < s.tracks[k].firstLane + s.tracks[k].laneCount) t = &s.tracks[k];
        if (i > cr.from) fputc(',', f);
        const bool desc = c.descriptorCached && L.descValid && L.descKey == L.key;
        const bool qualifiedPan = L.key == aoff::kPluginKeyBias &&
            (panLane(L, c) || (host16_automation_structure::now().panLanes && deviceIsPanner(L)));
        fprintf(f, "{\"session_generic\":\"%llx\",\"known_role\":%s,\"generic_vtable\":\"%llx\",\"lane_interface_vtable\":\"%llx\",\"descriptor_read\":%s,\"descriptor_session_pointer\":\"%llx\",\"descriptor_vtable\":\"%llx\",\"context_vtable\":\"0\",\"path\":[%u,%u]",
                static_cast<unsigned long long>(L.lane + aoff::kGeneric), jb(qualifiedPan),
                static_cast<unsigned long long>(state.base + 0x42094f8), static_cast<unsigned long long>(state.base + 0x4209670), jb(desc),
                static_cast<unsigned long long>(desc ? L.desc : 0), static_cast<unsigned long long>(desc ? state.base + 0x420d018 : 0), L.track, L.index);
        // R16-N12: complete = the tail was reached AND every point of the chain is in the reply (never a short list)
        const bool allListed = L.pointsServed && L.pointsEnded && L.storedPoints == L.pointCount;
        const ap::StartDomain dom = laneDomain(c, L);
        const char* valueWhy = qualifiedPan && c.valueNormalisation ? nullptr : valueGateWhy(c, L.key);
        everyReturnedTimeQualified = everyReturnedTimeQualified && kindSecondsSeen(t ? t->cls : -1,c) &&
            (dom==ap::StartDomain::ProjectSeconds || (dom==ap::StartDomain::ProjectTicks480 && tickSeconds));
        kindSeconds = kindSecondsSeen(t ? t->cls : -1, c);   // R19-I (F4)
        fprintf(f, ",\"points_complete\":%s,\"points\":[", jb(allListed));
        if (L.pointsServed)
            for (unsigned k = 0; k < L.storedPoints && L.firstPoint + k < ap::kMaxPoints; ++k) {
                const PointRow& p = s.points[L.firstPoint + k];
                fputs(k ? ",{\"context_scalar_time\":" : "{\"context_scalar_time\":", f);
                emitContextTime(f, dom, L.domain.seconds() ? L.domain.toSeconds(p.start) : p.start);
                if (valueWhy) fprintf(f, ",\"float_value\":null,\"raw_value\":%.9g}", static_cast<double>(p.value));
                else fprintf(f, ",\"float_value\":%.9g}", static_cast<double>(p.value));
            }
        fputs("],\"time_unit\":\"context_scalar_unqualified\",\"parameter_ID_mapping_verified\":false,\"shape_terminator_gap_metadata_read\":false", f);
        // 16 members
        fprintf(f, ",\"track_index\":%u,\"track_ref\":\"%llx\",\"track_class\":", L.track, static_cast<unsigned long long>(t ? t->track + cg::kChildGenericInNode : 0));
        js(f, t && t->cls >= 0 ? shortClass(ap::kTrackNodeClasses[t->cls].rtti) : nullptr);
        fputs(",\"node_route\":", f); js(f, t && t->delegated ? (samplerBound291 ? "track_0x60_registered_sampler" : !delegateOpen(*t, c) ? "track_0x60" : "track_0x60_delegate_not_evaluated") : "track_0x60");
        fprintf(f, ",\"native_key\":%u,\"plugin_parameter_id_if_plugin_owner\":", L.key);
        if (L.key >= aoff::kPluginKeyBias && !qualifiedPan) fprintf(f, "%u", L.key - aoff::kPluginKeyBias); else fputs("null", f);
        if (qualifiedPan) fputs(",\"parameter_key\":\"pan\"", f);
        fprintf(f, ",\"lane\":\"%llx\",\"owner_field\":\"%llx\",\"owner_class\":", static_cast<unsigned long long>(L.lane + aoff::kLaneLookupIface), static_cast<unsigned long long>(L.owner));
        js(f, L.ownerRead ? shortClass(L.ownerClass) : nullptr);
        fputs(",\"owner_this_offset\":", f); if (L.ownerRead) fprintf(f, "%u", L.ownerThisOffset); else fputs("null", f);
        fprintf(f, ",\"container\":\"%llx\",\"alternate_container_flag\":%s,\"points_available\":%s,\"stored_point_count\":", static_cast<unsigned long long>(L.container), jb(L.alt), jb(L.pointsServed));
        if (L.pointsServed && L.pointsEnded) fprintf(f, "%u", L.pointCount); else fputs("null", f);
        fputs(",\"points_error\":", f); js(f, L.pointsServed ? nullptr : L.pointsError);
        // R16-N12: points listed (15 cap 16) vs the chain, and the per-lane-kind gates (live R15-L12 O2 / O3)
        fprintf(f, ",\"points_listed\":%u,\"points_in_chain\":", L.pointsServed ? L.storedPoints : 0);
        if (L.pointsServed && L.pointsEnded) fprintf(f, "%u", L.pointCount); else fputs("null", f);
        fputs(",\"points_incomplete_reason\":", f);
        js(f, !L.pointsServed || allListed ? nullptr : L.chainBound ? "point_chain_longer_than_bound" : !L.pointsEnded ? "point_chain_not_ended"
                                                    : "candidate_point_cap_16_use_inspect_channel_automation_lane");
        fputs(",\"start_domain\":", f);
        js(f, dom == ap::StartDomain::ProjectTicks480 ? "project_ticks_480" : dom == ap::StartDomain::ProjectSeconds ? "project_seconds" : "unconfirmed");
        fprintf(f, ",\"point_list_domain_type\":%d,\"point_list_domain_period\":%s", L.domain.kind, periodText(L.domain).c_str());
        fputs(",\"start_domain_unavailable_why\":", f); js(f, startGateWhy(c, L.key, L.domain));
        fputs(",\"value_normalisation_unavailable_why\":", f); js(f, valueWhy);
        fputs(",\"seconds_unavailable_why\":", f); js(f, kindSeconds ? nullptr : kKindSecondsWhy); fputs(",\"settled_by\":", f); js(f, kindSeconds ? nullptr : kKindSettles);   // R19-I (F4)
        if (cr.audit) emitAudit(f,s,L,i,kindSeconds && (dom==ap::StartDomain::ProjectSeconds || (dom==ap::StartDomain::ProjectTicks480 && tickSeconds)));
        fputc('}', f);
    }
    fputs("],\"undo_kind\":\"NA_read_only\",\"timeline_writer_available\":false", f);
    // R16-N12 (N1): `complete` = no automation lane of the project (or of the requested track) can exist outside the reply:
    // besides the walk's own failures, a skipped track (class without a pinned node), an incomplete root track list, a
    // MIDI / Instrument node whose delegate was not evaluated, and a root folder whose child tracks were not walked each
    // make it false; `incomplete_reason` names the first, `incomplete_reasons` (16 trailing) all of them.
    const char* reasons[9] = {}; unsigned reasonCount = 0;
    auto because = [&](bool cond, const char* why) { if (cond && reasonCount < 9) reasons[reasonCount++] = why; };
    bool skipped = false, delegatedOpen = false, folderOpen = false;
    for (unsigned i = 0; i < s.trackCount && i < kMaxCensus; ++i) {
        const TrackRow& t = s.tracks[i];
        if (t.skipped) skipped = true;
        if (!samplerBound291 && delegateOpen(t, c)) delegatedOpen = true;
        if (t.folderChildren) folderOpen = true;
    }
    because(!fr.stable, "automation_changed_during_read_two_walks_differ_after_retry");
    because(s.laneBound, "request_lane_bound_reached");
    because(s.cycle, "lane_list_cycle");
    because(queryFailed, "track_automation_walk_failed");
    because(!s.trackListComplete, "track_list_incomplete");
    because(skipped, "track_class_without_pinned_automation_node");
    because(delegatedOpen, samplerIssue291 ? samplerIssue291 : "automation_node_route_never_compared_live_for_this_track_kind");
    because(folderOpen, "folder_child_tracks_not_walked_root_tracks_only");
    fprintf(f, ",\"complete\":%s,\"incomplete_reason\":", jb(reasonCount == 0));
    js(f, reasonCount ? reasons[0] : nullptr);
    fprintf(f, ",\"walks\":%u,\"from\":%u,\"returned\":%u,\"next_from\":", fr.walks, cr.from, end > cr.from ? end - cr.from : 0);
    if (end < s.laneCount) fprintf(f, "%u", end); else fputs("null", f);
    fputs(",\"tracks\":[", f);
    for (unsigned i = 0; i < s.trackCount && i < kMaxCensus; ++i) {
        const TrackRow& t = s.tracks[i];
        fprintf(f, "%s{\"track_index\":%u,\"track_ref\":\"%llx\",\"node_present\":%s,\"lanes\":%u,\"listed\":%s,\"skipped\":", i ? "," : "", t.index,
                static_cast<unsigned long long>(t.track + cg::kChildGenericInNode), jb(t.node != 0), t.laneCount, jb(t.listed));
        js(f, t.skipped); fputs(",\"error\":", f); js(f, t.error);
        fputs(",\"node_delegate_not_evaluated\":", f); fputs(jb(delegateOpen(t, c)), f);   // R16-N12 (N1)
        fputs(",\"folder_children\":", f); js(f, t.folderChildren);
        if (cr.audit) emitAuditTrack(f,t);
        fputc('}', f);
    }
    fprintf(f, "],\"track_list_complete\":%s,\"coverage\":\"%s\",\"walk_ms\":%.3f,\"incomplete_reasons\":[", jb(s.trackListComplete), cr.ref && !cr.audit ? "track_ref" : "root_tracks_only", fr.ms);
    for (unsigned i = 0; i < reasonCount; ++i) { if (i) fputc(',', f); js(f, reasons[i]); }
    fputc(']', f);
    if (cr.audit) fprintf(f,",\"observed_pid\":%lu,\"active_root\":\"%llx\",\"binding_audit_v1\":true,\"observed_walks_equal\":%s",
        GetCurrentProcessId(),static_cast<unsigned long long>(g.activeRoot),jb(fr.stable));
    if (cr.ref && !cr.audit) fprintf(f,",\"observed_pid\":%lu,\"active_root\":\"%llx\",\"observed_walks_equal\":%s",
        GetCurrentProcessId(),static_cast<unsigned long long>(g.activeRoot),jb(fr.stable));
    emitTail(f, c, callsBefore, false, everyReturnedTimeQualified);
    fputc('}', f);
}

static uintptr_t automationSendSlot(uintptr_t root, uintptr_t ref, const au::Snapshot& s, const au::TrackRow& t, int index, const char** why);   // host16_mixer_read.inc
static bool automationSendOwner(uintptr_t slot, const au::LaneRow& L);
static bool stockDevice202(const au::TrackRow& t, int send, bool pan) {
    return !t.nested && host16_automation_structure::scopedDevice202() && (send >= 0 || pan);
}
static void emitStock202(FILE* f, const host16_automation_write_core::FolderChannel& a, bool first = false) {
    const auto tag202 = host16_automation_write_core::deviceToken202(a);
    if (!tag202) return;
    if (!first) fputc(',',f);
    fprintf(f,"\"channel_device_scope\":{\"token\":\"%llx\",\"channel\":\"%llx\",\"device\":\"%llx\"",
            static_cast<unsigned long long>(tag202), static_cast<unsigned long long>(a.channel),
            static_cast<unsigned long long>(a.device));
    if (a.slot202 >= 0) fprintf(f,",\"send_slot\":%d,\"send_number\":%d,\"send_destination_id\":%d",a.slot202,a.slot202+1,a.destination202);
    fputc('}',f);
    if (first) fputc(',',f);
}
// Only called on matching keys. Unreadable owners cannot establish an
// absent lane for ensure. Sibling sends and plug-in parameter 0 are filtered
// by the normal index/owner predicates in each caller.
static const char* checkLane201(const host16_automation_write_core::FolderChannel& route,
                                const au::LaneRow& item, bool pan, int sendIndex, bool& sibling262, bool mute298 = false) {
    sibling262 = false;
    if (!route.track) return nullptr;
    if (!item.ownerAgrees || !item.ownerIsAutomationTrack || !item.deviceRead ||
            !item.device || item.deviceThisOffset > item.device)
        return "automation_folder_channel_lane_owner_unconfirmed";
    if (sendIndex >= 0 || (pan && !au::deviceIsPanner(item))) return nullptr;
    // resolveChannel201 has already proved that every readable panner
    // with this key belongs to this registered channel. Only its current
    // main panner may serve panX. Ignore siblings, not duplicate exact hits.
    if (pan && item.key == au::aoff::kPluginKeyBias && route.channel && route.device &&
            item.device - item.deviceThisOffset != route.device) {
        sibling262 = true; return nullptr;
    }
    // bird202a A1/A2/I1/FX1/G1: MAutomationTrack.device on a 0x401 lane
    // is the registered channel itself (@0), not its embedded volume value.
    // The member form below remains valid. No class/name-only or sibling match.
    if (!pan && sendIndex < 0 && item.key == (mute298 ? 0x403u : 0x401u) && !item.deviceThisOffset &&
            item.device == route.channel) return nullptr;
    return item.device - item.deviceThisOffset == route.device
        ? nullptr : "automation_folder_lane_not_on_current_channel";
}

// inspect_channel_automation_lane on 16 (level 0, memory).
namespace pp { static uint64_t ownerPriorityHistory(uintptr_t); }
static void opChannelAutomationLane(FILE* f, const char* op) {
    using namespace au;
    const unsigned long long callsBefore = state.hostCalls;
    const size_t n = host_profile::operationNameLength(op);
    const LaneReq lr = parseLane(op[n] == ':' ? op + n + 1 : nullptr);
    auto controlError = [&](const char* why) { fputs("\"ok\":false,\"error\":", f); js(f, why); fputs(",\"read_only_project\":true,\"mutation_submitted\":false,\"project_touched\":false}", f); };
    if (lr.error) return controlError(lr.error);
    if (lr.pid != GetCurrentProcessId()) return controlError("explicit_current_PID_root_required");
    const ap::Confirm c = confirm();
    if (lr.ownerLookup && !lr.audit && !lr.observed && !ownerLaneServed()) return controlError("instrument_owner_lane_unconfirmed_on_build");
    const bool candidate231 = lr.symbol && !lr.audit && !lr.observed && !lr.ownerLookup && !lr.plugin.named() &&
                              canTryFolderDevice231(c);
    const bool needsSend231 = lr.send >= 0 && !host16_automation_structure::now().sendLanes;
    if (needsSend231 && !candidate231) return controlError("send_level_lane_owner_mapping_unavailable_on_build");
// R18-A>> was:     if (lr.pan && !c.laneOwnerKind) return controlError("pan_lane_needs_lane_owner_device_unconfirmed_on_build");
    const bool needsPan231 = lr.pan && !c.laneOwnerKind && !c.laneOwnerDevice && !host16_automation_structure::now().panLanes;
    if (needsPan231 && !candidate231) return controlError("pan_lane_needs_lane_owner_device_unconfirmed_on_build");
// R18-A<<
    if (preflight(f)) return;
    const RegistrySignature sigBefore = readSignature();
    static Registry g;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return controlError(g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != static_cast<uintptr_t>(lr.root)) return controlError("expected_active_root_mismatch_no_lane_read");
    WalkReq q; q.trackRef = static_cast<uintptr_t>(lr.track); q.pointsKey = lr.nativeKey; q.pointCap = lr.ownerAll ? 1 : ap::kMaxPointsPerLane;   // a list counts points and keeps one
    if (lr.audit || lr.observed) { q.kinds = q.inFolders = ~0u; } else allowAdmitted(q, admitted.reads);
    if (lr.ownerLookup) { q.ownerLookup = true; q.ownerAll = lr.ownerAll; q.rawOwner = lr.plugin; }
    // Same owning device/controller and VstParamValue walk as track_id=owner, still restricted to this track.
    const bool scopedRead = !lr.ownerLookup && lr.plugin.named() && !lr.audit && !lr.observed &&
                            host16_automation_structure::built().pluginRoute;
    if (!lr.audit && !lr.observed && !lr.ownerLookup && !lr.plugin.named() && lr.symbol &&
            (!strcmp(lr.key, "volume") || !strcmp(lr.key, "mute") || lr.pan || lr.send >= 0))
        allowChannelTree201(q, c);
    if (candidate231 && (!strcmp(lr.key,"volume") || !strcmp(lr.key,"mute") || lr.pan)) allowLayer298(q,c);
    if (scopedRead) q.rawOwner = lr.plugin;
    if (scopedRead && c.instrumentOwnerLane) allowReadTree(q, false);
    tickSeconds = false;
    // Before, never after: a change during either walk must invalidate
    // the inventory when compared with the point-of-write history below.
    const uint64_t historyBefore = lr.priorityHistory ? pp::ownerPriorityHistory(g.activeRoot) : 0;
    const Frame fr = run(g, q, "host16_read_chain_automation_lane");
    if (postflight(f, fr, sigBefore, callsBefore, "project_list_changed_during_automation_read")) return;
    readTickSeconds(c, g.activeRoot);
    const Snapshot& s = *fr.snap;
    if (lr.ownerLookup && (lr.ownerAll || !s.trackCount)) return ownerListing(f, lr, fr, c, g.activeRoot, callsBefore, historyBefore);
// R18-A>> was:     if (!s.trackCount) return controlError(s.trackListComplete ? "track_ref_not_a_root_track_folder_children_unavailable_on_build" : "track_list_incomplete");
    if (!s.trackCount) return controlError(c.nestedTracks ? "track_ref_not_found_in_the_track_tree" : s.trackListComplete ? "track_ref_not_a_root_track_folder_children_unavailable_on_build" : "track_list_incomplete");
// R18-A<<
    const TrackRow& t = s.tracks[0];
    if (t.skipped) return controlError(t.skipped);
    if (t.error) return controlError(t.error);
    const bool layer298 = layerChannel298(q,t,c);
    if (q.layer298 && layerTrack298(t.cls,c) && (!layer298 || !t.node || !t.listed || t.nodeAbsent))
        return controlError("automation_layer_node_not_fully_observed");
    const bool mute298 = lr.symbol && !lr.plugin.named() && !lr.ownerLookup &&
                         !strcmp(lr.key,"mute") && lr.nativeKey == 0x403;
    const bool folderDevice231 = layer298 || folderChannel201(q, t, c);
    const bool inChannel201 = folderDevice231 || stockDevice202(t, lr.send, lr.pan);
    if (!folderDevice231 && needsSend231) return controlError("send_level_lane_owner_mapping_unavailable_on_build");
    if (!folderDevice231 && needsPan231) return controlError("pan_lane_needs_lane_owner_device_unconfirmed_on_build");
    if (q.channelTree201 && t.nested && !inChannel201) return controlError("automation_folder_track_identity_required");
    const bool samplerRead329=fr.stable && samplerOwner329(s,t,c,lr,scopedRead && samplerPlugin332(q,t,c));
    if (!lr.audit && !lr.observed && !inChannel201 && !samplerRead329) if (const char* why = trackKind(t, c, lr.ownerLookup, scopedRead).read) return controlError(why);
    if (!fr.stable) return controlError("channel_automation_scope_changed_during_points_read");
    uintptr_t slot = 0; const char* slotWhy = nullptr;
    host16_automation_write_core::FolderChannel route201{};
    if (inChannel201) {
        bool mismatch201 = false;
        if (const char* why = resolveChannel201(s, t, lr.send, lr.pan, route201, mismatch201, mute298)) {
            if (mismatch201) latch("mixer_read", why);
            return controlError(why);
        }
        if (lr.send >= 0) slot = route201.device;
    } else if (lr.send >= 0) { slot = automationSendSlot(g.activeRoot, static_cast<uintptr_t>(lr.track), s, t, lr.send, &slotWhy); if (slotWhy) return controlError(slotWhy); }
    const LaneRow* L = nullptr; unsigned matches = 0;
    for (unsigned i = t.firstLane; i < t.firstLane + t.laneCount && i < ap::kMaxLanes; ++i) {
        const LaneRow& x = s.lanes[i];
        if (static_cast<long long>(x.key) != lr.nativeKey) continue;
        if (!host16_plugin_scope::match(lr.plugin, x.deviceRead, x.device, x.controller)) continue;
        if (inChannel201) {
            bool sibling262 = false;
            if (const char* why = checkLane201(route201, x, lr.pan, lr.send, sibling262, mute298)) return controlError(why);
            if (sibling262) continue;
        }
// R18-A>> was:         if (lr.pan && !ownerIsPanner(x)) continue;
        if (lr.pan && !panLane(x, c) && !((folderDevice231 || host16_automation_structure::now().panLanes) && deviceIsPanner(x))) continue;
        if (lr.send >= 0 && !automationSendOwner(slot, x)) continue;
// R18-A<<
        ++matches; L = &x;
    }
    if (matches > 1) return controlError("native_key_not_unique_in_track_automation_node");
    const bool settled = (lr.audit || lr.observed) && !lr.ownerLookup && nodeSettles(t, c);
    if (!L && lr.plugin.named() && !settled) return controlError("no_lane_for_current_plugin_instance_and_parameter");
    const bool served = L && L->pointsServed && L->pointsEnded && L->storedPoints == L->pointCount;
    const uint64_t frame = served ? laneFrame(s, *L, !lr.symbol, route201) : 0, ticket = frame && L->pointCount ? kindTicket(t, frame, lr.ownerLookup) : settled ? nodeTicket(t) : 0;
    if (lr.observed) {   // the caller compared the audit reply; the same track, lane and points must still be there
        if (!ticket || ticket != lr.observed || !admitted.knows(ticket)) return controlError("observation_ticket_is_not_current(repeat_the_request_with_audit=1)");
        admitted.reads.admit(t.cls, t.nested); admitted.writes.admit(t.cls, t.nested); admitted.owner |= lr.ownerLookup;
    } else if (lr.audit && ticket) admitted.issue(ticket);
    const ap::StartDomain dom = L ? laneDomain(c, *L) : c.startDomain;
    // 0x1069 is also the first plug-in key. Only an owner-qualified pan may use
    // the stock pan codec here. A native_<key> lookup never gets that shortcut.
    const char* valueWhy = !L ? nullptr : !c.valueNormalisation ? "value_normalisation_unconfirmed_on_build" :
                           (lr.pan || mute298 || (folderDevice231 && lr.send >= 0)) ? nullptr : valueGateWhy(c, L->key);
    const bool verifiedParameter = (scopedRead || lr.ownerLookup) && served && ownsLane(q, *L) && L->paramFound &&
                             L->paramOwnerAgrees && L->param && !L->paramWhy && host16_automation_codec::plugin::rangeOk(L->range);
    const bool scopedKind = samplerRead329 || (!t.nested && instrumentTrack(t.cls)) ||
                            (c.instrumentOwnerLane && t.nested && t.auditDepth == 2 && deviceTrackRead(t.cls));
    kindSeconds = (inChannel201 && served && dom != ap::StartDomain::Unconfirmed) ||
                  kindSecondsSeen(t.cls, c) || admitted.reads.has(t.cls) || (lr.ownerLookup && instrumentTrack(t.cls))
                  || (scopedKind && verifiedParameter);
    fputs("\"ok\":true,\"read_only_project\":true,\"mutation_submitted\":false,\"parameter_key\":", f); js(f, lr.key);
    fputs(",\"formal_symbol\":", f); js(f, lr.symbol);
    fprintf(f, ",\"formal_native_key\":%lld,\"send_slot\":%s,\"owner\":\"%llx\",\"collection\":\"%llx\",\"lane_present\":%s,\"lane\":", lr.nativeKey, lr.send >= 0 ? std::to_string(lr.send).c_str() : "null",
            static_cast<unsigned long long>(L ? L->owner : 0), static_cast<unsigned long long>(t.node ? t.node + aoff::kNodeCollection : 0), jb(L != nullptr));
    if (L) hex(f, L->lane + aoff::kLaneLookupIface); else fputs("null", f);
    fprintf(f, ",\"points_complete\":%s,\"time_unit\":", jb(served));
    js(f, served ? ((kindSeconds && dom == ap::StartDomain::ProjectSeconds) || (dom == ap::StartDomain::ProjectTicks480 && tickSeconds && kindSeconds) ? "project_canonical_seconds"
                    : dom == ap::StartDomain::ProjectTicks480 ? "stored_native_ticks" : nullptr) : nullptr);
    fputs(",\"value_unit\":", f); js(f, served ? (valueWhy ? "native_raw_value_normalisation_unavailable" : "native_float_value") : nullptr);
    fputs(",\"points\":", f);
    if (served) {
        fputc('[', f);
        for (unsigned k = 0; k < L->storedPoints && L->firstPoint + k < ap::kMaxPoints; ++k) { if (k) fputc(',', f); emitApxRow(f, s.points[L->firstPoint + k], k, c, *L, true, (lr.pan || mute298) && !valueWhy); }
        fputc(']', f);
    } else fputs("null", f);
    emitStock202(f, route201);
    fputs(",\"points_error\":", f); js(f, served || !L ? nullptr : (L->pointsError ? L->pointsError : "point_chain_not_ended"));
    fprintf(f, ",\"capture_phase_ms\":{\"captures\":%u,\"fresh_checks\":%u,\"project_and_pending_guards\":0,\"directory_acquire\":0,\"bind_parameter_and_lane\":%.3f,"
               "\"read_write_flags_and_gain_law\":0,\"point_frame\":0,\"transport\":0,\"virtual_queries\":0,\"virtual_query_cache_hits\":0,\"virtual_query_ms\":0}",
            fr.walks, fr.walks ? fr.walks - 1 : 0, fr.ms);
    fputs(",\"lane_owner_walks\":0,\"lane_owner_walks_reused\":0", f);
    // 16 members
    fprintf(f, ",\"track_ref\":\"%llx\",\"track_index\":%u,\"lane_ref\":", static_cast<unsigned long long>(t.track + cg::kChildGenericInNode), t.index);
    if (L) hex(f, L->lane + aoff::kGeneric); else fputs("null", f);
    fputs(",\"owner_class\":", f); js(f, L && L->ownerRead ? shortClass(L->ownerClass) : nullptr);
    fprintf(f, ",\"alternate_container_flag\":%s,\"parameter_key_resolution\":", jb(L && L->alt));
// R18-A>> was:     js(f, lr.pan ? "native_key_0x1069_with_VstCtrlPanner_owner" : "native_key_unique_in_track_automation_node");
    js(f, lr.plugin.named() ? "native_key_and_plugin_instance" :
          lr.send >= 0 ? "native_key_0x1001_with_send_slot_owner" :
          lr.pan ? (L && deviceIsPanner(*L) && (c.laneOwnerDevice || folderDevice231 || host16_automation_structure::now().panLanes)
                     ? "native_key_0x1069_with_VstCtrlPanner_owner_device" : "native_key_0x1069_with_VstCtrlPanner_owner")
                 : "native_key_unique_in_track_automation_node");
// R18-A<<
    fprintf(f, ",\"lanes_in_node\":%u,\"walks\":%u", t.laneCount, fr.walks);
    fputs(",\"start_domain_unavailable_why\":", f); js(f, L ? startGateWhy(c, L->key, L->domain) : nullptr);   // R16-N12 (O3 per lane kind)
    fputs(",\"value_normalisation_unavailable_why\":", f); js(f, valueWhy);                         // R16-N12 (O2 per lane kind)
// R18-A>> the seconds source, the nested route and the owner device (trailing 16 members)
    fputs(",\"seconds_source\":", f); js(f, !served || !kindSeconds ? nullptr : dom == ap::StartDomain::ProjectSeconds ? "stored_project_seconds" : dom == ap::StartDomain::ProjectTicks480 && tickSeconds ? "time_base_replica_from_stored_ticks" : nullptr);
    if (L) {
        fputs(",\"time_domain\":", f);
        js(f, dom == ap::StartDomain::ProjectTicks480 ? "stored_project_ticks_480" : dom == ap::StartDomain::ProjectSeconds ? "stored_project_seconds" : "unconfirmed");
        fprintf(f, ",\"point_list_domain_type\":%d,\"point_list_domain_period\":%s", L->domain.kind, periodText(L->domain).c_str());
    }
    fputs(",\"seconds_unavailable_why\":", f); js(f, kindSeconds ? nullptr : kKindSecondsWhy); fputs(",\"settled_by\":", f); js(f, kindSeconds ? nullptr : kKindSettles);   // R19-I (F4)
    if (L && L->controller && L->deviceRead)
        fprintf(f, ",\"owner_node\":\"%llx\",\"owner_controller\":\"%llx\"", static_cast<unsigned long long>(L->device), static_cast<unsigned long long>(L->controller));
    fprintf(f, ",\"track_nested\":%s,\"owner_device_class\":", jb(t.nested)); js(f, L && L->deviceRead ? shortClass(L->deviceClass) : nullptr);
// R18-A<<
// R18-A>> pass 2: the 15 value units next to the stored floats (volume: linear_gain by the gain law; plugin: SDK_normalized)
    {
        namespace codec = host16_automation_codec;
        const bool volume = lr.nativeKey == 0x401 || lr.send >= 0, plugin = lr.nativeKey >= static_cast<long long>(aoff::kPluginKeyBias) && !lr.pan;
        ap::Confirm exact = c;
        const bool matched = scopedRead && verifiedParameter;
        if (matched) exact.pluginParamRoute = true;  // just this response, not PP1 or a writer
        const char* codecWhy = !served ? "points_unavailable" : !c.valueNormalisation ? "value_normalisation_unconfirmed_on_build" : (lr.ownerLookup || matched) ? playedWhy(s, *L) : volume ? gainLawWhy() : plugin ? pluginCodecWhy(*L, c) : nullptr;
        fputs(",\"value_codec\":", f);
        if (!volume && !plugin) fputs("null", f);
        else {
            fprintf(f, "{\"unit\":\"%s\",\"served\":%s,\"why\":", volume ? "linear_gain" : "SDK_normalized", jb(!codecWhy)); js(f, codecWhy);
            fputs(",\"values\":", f);
            if (codecWhy) fputs("null", f);
            else {
                fputc('[', f);
                for (unsigned k = 0; k < L->pointCount && L->firstPoint + k < ap::kMaxPoints; ++k) {
                    const float v = s.points[L->firstPoint + k].value; double lin = 0; float nv = 0;
                    if (k) fputc(',', f);
                    if (volume ? codec::gain::decode(v, lin) : (lr.ownerLookup || matched) ? !played(L->range, v, nv) : codec::plugin::decode(L->range, v, nv)) fprintf(f, "%.17g", volume ? lin : static_cast<double>(nv)); else fputs("null", f);
                }
                fputc(']', f);
            }
            if (plugin && !lr.ownerLookup) { fputs(",\"plugin_parameter\":", f); if (L) emitPluginParameter(f, *L, exact); else fputs("null", f); }
            fputc('}', f);
        }
    }
// R18-A<<
    fprintf(f,",\"observed_pid\":%lu,\"active_root\":\"%llx\",\"requested_plugin_owner_matched\":%s,\"observed_walks_equal\":%s",
            GetCurrentProcessId(),static_cast<unsigned long long>(g.activeRoot),jb(L && lr.plugin.named()),jb(fr.stable));
    if (lr.ownerLookup) {
        fputs(",\"owner_lookup\":", f); emitOwnerLookup(f, s, fr, lr.audit);
        fputs(",\"frame\":", f); if (frame) hex(f, static_cast<uintptr_t>(frame)); else fputs("null", f);
        emitRawParameter(f, q, *L);
    } else if (frame && (lr.symbol || lr.plugin.named())) {
        // The scoped writer uses this exact token. A raw numeric lane search is not a binding.
        fputs(",\"frame\":", f); hex(f, static_cast<uintptr_t>(frame));
        fputs(",\"frame_scope_v16\":true", f);
    }
    if (lr.audit || lr.observed) emitKindObservation(f, s, t, L, lr.observed ? 0 : ticket);
    emitTail(f, c, callsBefore, true, served && kindSeconds && dom==ap::StartDomain::ProjectTicks480 && tickSeconds);
    fputc('}', f);
}
