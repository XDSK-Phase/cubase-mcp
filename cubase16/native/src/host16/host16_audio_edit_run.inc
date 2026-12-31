#pragma once
// P9 batch 1: the one edit sequence and the receipts (interface and order: host16_audio_edit_api.inc). Inside wr::ae.

// ── gates ──
struct FixedTable { const host16::fixed::FixedTarget* rows; size_t count; };
// FIXED TABLES: the audio edit rows first, then the shared ones (allocator, enqueue). Another operation family adds its table here.
static constexpr FixedTable kFixedTables[] = {{ap::kFixed, sizeof(ap::kFixed) / sizeof(ap::kFixed[0])}, {ajp::kFixed, sizeof(ajp::kFixed) / sizeof(ajp::kFixed[0])}, {host16::fixed::kRows, sizeof(host16::fixed::kRows) / sizeof(host16::fixed::kRows[0])}};
static constexpr const char* kAllocate = "fx.curve.alloc", *kEnqueue = "fx.curve.enqueue";
static uintptr_t fixedTarget(const char* id) {
    const host16::fixed::FixedTarget* row = nullptr;
    for (const auto& t : kFixedTables) for (size_t i = 0; !row && i < t.count; ++i) if (!strcmp(t.rows[i].id, id)) row = &t.rows[i];
    const auto r = host16::fixed::check(state.base, row, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{});
    if (r.ok) return state.base + row->rva;
    if (!gateLog.id) { gateLog.id = id; gateLog.why = r.why; }
    fail("audio_fixed_target_gate_refused");
    return 0;
}
static bool commandClassOk(const ac::CommandClass& c) {   // the pair of vtables a command from parts gets
    const char* why = nullptr;
    const bool ok = rc::rttiIs(state.report.image, state.base + c.vt, c.rtti, 0, Reader{}, &why) && rc::rttiIs(state.report.image, state.base + c.vt10, c.rtti, 0x10, Reader{}, &why);
    if (!ok && !gateLog.id) { gateLog.id = c.rtti; gateLog.why = why; }
    return ok;
}
static bool gatesOk() {   // everything an audio request may call, checked on the image before the first host call
    uint32_t kind = 0; double scale = 0; bool ctor = false;
    for (const auto& b : tap::kArrangeBodies) if (!strcmp(b.id, "a.ctx.baseCtor")) ctor = twbody(b).ok;
    if (!ctor || !fbodies(slotTable) || !fbodies(a9::formalTable) || !wbodiesOf(3)) return fail("audio_edit_call_targets_or_body_pins_unqualified");
    for (const GateTable* t : {&slotTable, &a9::formalTable, &a9::clipTable}) for (size_t i = 0; i < t->count; ++i) if (!twImageGate(t->rows[i])) return fail("audio_edit_call_targets_or_body_pins_unqualified");
    for (const auto& x : ap::kFixed) if (!fixedTarget(x.id)) return false;
    if (!fixedTarget(kAllocate) || !fixedTarget(kEnqueue)) return false;
    if (!commandClassOk(ac::kMuteCommand) || !commandClassOk(ac::kPriorityCommand)) return fail("audio_command_class_differs");
    if (!rdv(state.base + 0x5513120, kind) || kind != 1 || !rdv(state.base + 0x5513128, scale) || scale != 1.0) return fail("formal_audio_seconds_destination_unavailable");
    return true;
}

// ── the job ──
static Created* createdStore = nullptr; static unsigned createdRoom = 0;   // grows with the request; the pending receipt uses the same memory
static void open(ac::Kind kind) { memset(&job, 0, sizeof(job)); job.kind = kind; job.created = createdStore; }
static bool roomForCreated() {
    if (job.creates < createdRoom) return true;
    const unsigned room = createdRoom ? 2 * createdRoom : 64; void* p = realloc(createdStore, room * sizeof(Created));
    if (!p) return false;
    createdStore = job.created = static_cast<Created*>(p); createdRoom = room; return true;
}
bool Job::addTarget(uintptr_t id, const ac::Path& path, const char* token64) {
    if (targets >= ac::kMaxTargets || id <= ttp::kGeneric) return false;
    for (unsigned i = 0; i < targets; ++i) if (target[i].id == id) return false;
    Target& t = target[targets++]; t.id = id; t.path = path; memcpy(t.token, token64, sizeof(t.token)); return true;
}
static const Track& trackOf(const Target& t) { return t.part ? job.part[t.scope] : job.track[t.track]; }

// object -> index + 1, rebuilt per use: every tree step below is one pass over the nodes, whatever the number of targets
struct Index {
    static constexpr unsigned kSlots = 4 * tr::kMaxNodes; static_assert(!(kSlots & (kSlots - 1)), "power of two");
    uintptr_t key[kSlots]; unsigned value[kSlots];
    unsigned slot(uintptr_t k) const { unsigned i = static_cast<unsigned>(((k >> 4) * 0x9e3779b97f4a7c15ull) >> 40) & (kSlots - 1); while (key[i] && key[i] != k) i = (i + 1) & (kSlots - 1); return i; }
    void clear() { memset(key, 0, sizeof(key)); }
    void put(uintptr_t k, unsigned v) { const unsigned i = slot(k); key[i] = k; value[i] = v + 1; }
    int at(uintptr_t k) const { const unsigned i = slot(k); return key[i] ? static_cast<int>(value[i]) - 1 : -1; }
};
static Index targetAt, nodeAt;
static bool relocated = false;   // a target sits at another path than the request says (15: found by identity)
static ac::Path pathNow[ac::kMaxTargets];
// audio2e: properties may name a direct event or a Part occurrence + child.
// Never fall through from a child identity to a direct event. Other edits keep the direct path.
static const char* resolvePartProperties() {
    if (job.kind!=ac::Kind::Properties && job.kind!=ac::Kind::None) return "audio_part_properties_only";
    const auto& s=tr::snaps[1];
    nodeAt.clear();
    for (unsigned n=1;n<s.count && n<tr::kMaxNodes;++n) nodeAt.put(tr::nodeAt(s,n).obj,n);
    job.parts=job.children=0;
    for (unsigned i=0;i<job.targets;++i) {
        Target& t=job.target[i];
        if (t.part && (t.part<=ttp::kGeneric || nodeAt.at(t.id-ttp::kGeneric)>=0)) return "part_child_has_multiple_owners_or_invalid_parent";
        const int at=nodeAt.at((t.part?t.part:t.id)-ttp::kGeneric);
        if (at<0) return t.part?"requested_audio_part_not_found":"requested_audio_event_not_found";
        const tr::TNode& x=tr::nodeAt(s,static_cast<unsigned>(at));
        if (x.kind!=tr::Kind::Element || x.cls<0 || !x.geometry ||
            ttp::kElementClasses[x.cls].elem!=(t.part?ttp::Elem::AudioPart:ttp::Elem::AudioEvent))
            return "audio_part_or_direct_event_class_mismatch";
        const tr::TNode& p=tr::nodeAt(s,tr::parentIndex(x));
        if (p.kind!=tr::Kind::Track || p.cls<0 || strcmp(ttp::kTrackClasses[p.cls].shortName,"MAudioTrackEvent"))
            return "audio_track_parent_required";
        unsigned k=0; while (k<job.tracks && job.track[k].object!=p.obj) ++k;
        if (k==job.tracks) {
            Track& a=job.track[job.tracks++]; a.object=p.obj;
            if (!rdv(p.obj+ttp::kContainer,a.owner) || !tr::vtIs(a.owner,0,ttp::kListNodeVt,ttp::kListNodeClass,0))
                return "audio_track_event_list_class_unknown";
        }
        t.track=k; ++job.track[k].targets;
        if (!t.part) continue;
        unsigned b=0; while (b<job.parts && job.part[b].object!=x.obj) ++b;
        if (b==job.parts) {
            Track& a=job.part[job.parts++]; a.object=x.obj; a.outer=k+1;
            if (!rdv(x.obj+ttp::kPartData,a.owner) || !mr::heapObject(a.owner)) return "audio_part_content_unavailable";
        }
        t.scope=b; ++job.part[b].targets; ++job.children;
    }
    return nullptr;
}
static const char* resolve() {   // the targets in the last tree walk, grouped by track
    targetAt.clear(); job.tracks = 0; relocated = false; unsigned found = 0;
    for (unsigned i = 0; i < job.targets; ++i) targetAt.put(job.target[i].id - ttp::kGeneric, i);
    for (unsigned i=0;i<job.targets;++i) if (job.target[i].part) return resolvePartProperties();
    const tr::Snapshot& s = tr::snaps[1];
    for (unsigned n = 1; n < s.count && n < tr::kMaxNodes; ++n) {
        const tr::TNode& x = tr::nodeAt(s, n); const int at = targetAt.at(x.obj);
        if (at < 0) continue;
        if (x.kind != tr::Kind::Element || x.cls < 0) return "audio_event_ref_is_not_an_event";
        if (ttp::kElementClasses[x.cls].elem == ttp::Elem::AudioPart) return "audio_part_is_not_an_audio_event(use_child_id_for_gain_or_mute)";
        if (ttp::kElementClasses[x.cls].elem != ttp::Elem::AudioEvent || !x.geometry) return "audio_event_ref_is_not_an_audio_event";
        const tr::TNode& p = tr::nodeAt(s, tr::parentIndex(x));
        if (p.kind != tr::Kind::Track || p.cls < 0 || strcmp(ttp::kTrackClasses[p.cls].shortName, "MAudioTrackEvent")) return "direct_MAudioEvent_on_audio_track_required";
        Target& t = job.target[at]; ++found;
        uint32_t path[tr::kMaxDepth + 2] = {}; const unsigned depth = nodePath(s, x, path);
        if (depth > ac::kMaxDepth) return "audio_event_path_too_deep";
        pathNow[at].depth = depth; memcpy(pathNow[at].index, path, depth * sizeof(uint32_t));
        if (t.path.depth && (t.path.depth != depth || memcmp(t.path.index, path, depth * sizeof(uint32_t)))) relocated = true;
        unsigned k = 0; while (k < job.tracks && job.track[k].object != p.obj) ++k;
        if (k == job.tracks) {
            Track& w = job.track[job.tracks++]; memset(&w, 0, sizeof(w)); w.object = p.obj;
            if (!rdv(p.obj + ttp::kContainer, w.owner) || !tr::vtIs(w.owner, 0, ttp::kListNodeVt, ttp::kListNodeClass, 0)) return "audio_track_event_list_class_unknown";
        }
        t.track = k; ++job.track[k].targets;
    }
    return found == job.targets ? nullptr : "requested_audio_event_not_found(or inside an audio part: use part_id for child properties)";
}
static bool childLists(bool explicit312=false);
static bool acquireTracks(bool explicit312=false) {
    for (unsigned k = 0; k < job.tracks; ++k) {
        Track& t = job.track[k];
        t.lease = acquireContext(job.root, t.object + ttp::kGeneric);
        if (!t.lease) return fail(run.why ? run.why : "audio_track_context_missing");
        if (!trackWitness(t, t.witness)) return false;
    }
    if (!job.parts) return true;
    if (!childLists(explicit312)) return false;
    for (unsigned k=0;k<job.parts;++k) {
        Track& part=job.part[k];
        part.lease=acquireContext(job.root,part.object+ttp::kGeneric);
        if (!part.lease || !trackWitness(part,part.witness)) return fail("audio_part_context_unavailable");
    }
    return true;
}
static void releaseAll() {   // each lease is cleared before its release: a release that faults is not repeated
    if (job.aggregate) { const uintptr_t a = job.aggregate; job.aggregate = 0; releaseAgg(a); }
    for (unsigned k=0;k<job.parts;++k) if (const uintptr_t c=job.part[k].lease) { job.part[k].lease=0; releaseCtx(c); }
    for (unsigned k = 0; k < job.tracks; ++k) if (const uintptr_t c = job.track[k].lease) { job.track[k].lease = 0; releaseCtx(c); }
}
// As 15: the host's own answer (slot 90, true = locked) refuses for every kind. The lock flag refuses only where 15 looks at it:
// gain / mute (p0_audio_event_properties_operations.inc:246-250), fades (p0_audio_event_fades_operations.inc:384), crossfade
// (p0_audio_event_crossfade_operations.inc:67). 15 moves, trims, deletes, duplicates and splits an event with the flag.
static constexpr bool lockFlagRefuses(ac::Kind k) { return k == ac::Kind::Properties || k == ac::Kind::Fades || k == ac::Kind::Crossfade; }
static bool unlocked(const Target& t) {
    const uintptr_t target = ftarget(slotTable, t.id - ttp::kGeneric, "u.ev.locked");
    if (!target) return fail("Audio_native_editability_lock_guard_rejected");
    wcall(); ++run.calls;
    const bool locked = reinterpret_cast<bool (*)(void*)>(callAddress(target))(reinterpret_cast<void*>(t.id - ttp::kGeneric));
    return !(locked || (lockFlagRefuses(job.kind) && (t.before.raw.flags & ac::kLocked))) || fail("Audio_native_editability_lock_guard_rejected");
}

// 15 has one error per kind for an event it cannot use; the precise reason stays beside it as `event_resolution`.
static const char* besideError = nullptr;
static const char* unresolved(const Operation& op, const char* why) {
    if (strncmp(why, "requested_audio_event_not_found", 31) && strncmp(why, "audio_event_ref_is_not", 22) && strncmp(why, "audio_part_is_not", 17)) {   // in the project, but not a direct event
        if (strcmp(why, "direct_MAudioEvent_on_audio_track_required")) return why;
        if (op.kind == ac::Kind::Geometry) return why;   // the missing ability keeps its name (15 refuses too: audio-event-geometry-frame.inc:193)
        return op.kind == ac::Kind::Properties ? "editable_exact_audio_event_parent_content_and_clip_required"   // properties_operations.inc:251
             : op.kind == ac::Kind::Fades ? "exact_direct_audio_track_context_and_effective_sample_duration_required" : op.stale;   // fades_operations.inc:393
    }
    return op.kind == ac::Kind::Geometry ? "Audio_event_identity_not_in_project"            // geometry-operation.inc:265
         : op.kind == ac::Kind::Delete ? "all_audio_delete_targets_must_be_present" : op.stale;   // operations.inc:232; the others: find() fails -> the stale error
}
static const char* lockedError(const Operation& op, const char* why) {   // geometry: native-plan.inc:59,76
    return op.kind == ac::Kind::Geometry ? why : op.kind == ac::Kind::Properties ? "editable_exact_audio_event_parent_content_and_clip_required" : op.stale;
}

// ── queue helpers ──
using MapFn = double (*)(void*, double);
static bool map(const Track& t, const char* id, double in, double& out) {
    const uintptr_t target = fixedTarget(id); ac::Witness w{};
    if (!target || !trackWitness(t, w) || !ac::scope::sameContext(w, t.witness)) return fail("audio_track_context_changed");
    wcall(); ++run.calls;
    out = reinterpret_cast<MapFn>(callAddress(target))(reinterpret_cast<void*>(contextPrimary(t)), in);
    return std::isfinite(out) || fail("nonfinite_audio_time_conversion");
}
static bool toNative(const Track& t, double seconds, double& stored) { return map(t, "u.time.toNative", seconds, stored); }
static bool toSeconds(const Track& t, double stored, double& seconds) { return map(t, "u.time.toSeconds", stored, seconds); }
static bool leaked(const char* why) { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = why; return fail(why); }
static uintptr_t allocate(size_t bytes) {
    const uintptr_t target = fixedTarget(kAllocate);
    if (!target) return 0;
    wcall(); ++run.calls;
    void* m = reinterpret_cast<void* (*)(size_t)>(callAddress(target))(bytes);
    if (!m) { fail("host_allocation_failed"); return 0; }
    memset(m, 0, bytes); return reinterpret_cast<uintptr_t>(m);
}
static bool constructed(void* made, uintptr_t memory, const char* rtti, uintptr_t event, unsigned eventAt, uintptr_t owner, unsigned ownerAt) {
    uintptr_t vt = 0, e = 0, o = 0; uint32_t refs = 0; const char* why = nullptr;
    return (reinterpret_cast<uintptr_t>(made) == memory && rdv(memory, vt) && rc::rttiIs(state.report.image, vt, rtti, 0, Reader{}, &why) && rdv(memory + wf::kRefCountInPrimary, refs) && refs == 1 &&
            rdv(memory + eventAt, e) && e == event && rdv(memory + ownerAt, o) && o == owner) || leaked("audio_command_identity_unverified");
}
static uintptr_t commandFromParts(const ac::CommandClass& c, uintptr_t event, uintptr_t owner, const void* value, size_t bytes) {
    const uintptr_t ctor = fixedTarget("u.cmd.base.ctor");
    if (!ctor || bytes > 8 || !commandClassOk(c)) { fail("audio_command_class_differs"); return 0; }
    const uintptr_t m = allocate(0x40);
    if (!m) return 0;
    wcall(); ++run.calls;
    void* made = reinterpret_cast<void* (*)(void*, bool)>(callAddress(ctor))(reinterpret_cast<void*>(m), true);
    uint32_t refs = 0; uint16_t word = 0;
    if (reinterpret_cast<uintptr_t>(made) != m || !rdv(m + wf::kRefCountInPrimary, refs) || refs != 1 || !rdv(m + 0x20, word) || word != 1) { leaked("audio_command_base_unverified"); return 0; }
    auto* p = reinterpret_cast<unsigned char*>(m); const uintptr_t vt = state.base + c.vt, vt10 = state.base + c.vt10;
    memcpy(p, &vt, 8); memcpy(p + 0x10, &vt10, 8); memcpy(p + 0x28, &event, 8); memcpy(p + 0x30, &owner, 8); memcpy(p + 0x38, value, bytes);
    return m;
}
static bool aggregateReady() {
    return (job.aggregate && modeIsZero(job.aggregate) && setter_guard::mode0(job.aggregate) && wgate(job.aggregate, "w.agg.setMode", false)) || fail("aggregate_mode_changed_during_staging");
}
static bool enqueue(uintptr_t command) {
    const uintptr_t target = command ? fixedTarget(kEnqueue) : 0; uintptr_t macro = 0;
    if (!target) return command ? leaked("audio_command_not_queued") : false;
    if (!aggregateReady()) return leaked("audio_command_not_queued");
    wcall(); ++run.calls;
    reinterpret_cast<void (*)(void*, void*)>(callAddress(target))(reinterpret_cast<void*>(job.aggregate - wf::kAggPrimaryInIface), reinterpret_cast<void*>(command));
    ++job.commands;
    return (aggregateReady() && rdv(job.aggregate + wf::kAggMacro, macro) && macro) || fail("audio_command_not_in_the_aggregate");
}
static bool changeList(const Track& t, uintptr_t object, const char* id, const char* rejected) {
    const uintptr_t target = aggregateReady() ? wtarget(job.aggregate, id) : 0;
    if (!target || !wgate(t.lease, "w.ctx.release", false)) return fail("edit_aggregate_call_gate_refused");
    wcall(); ++run.calls;
    run.lastResult = reinterpret_cast<AddRemoveFn>(callAddress(target))(reinterpret_cast<void*>(job.aggregate), reinterpret_cast<void*>(t.lease), reinterpret_cast<void*>(object));
    if (run.lastResult != 0) return fail(rejected);
    ++job.commands; return true;
}
static bool expectCreated(unsigned track, unsigned source, double seconds) {
    if (job.creates >= ac::kMaxCreated || !roomForCreated()) return fail("too_many_new_audio_events");
    Created& c = job.created[job.creates++]; memset(&c, 0, sizeof(c)); c.track = track; c.source = source; c.seconds = seconds; return true;
}
static bool addEvent(const Track& t, uintptr_t reference, unsigned source, double seconds) {
    ++run.ledger.eventsObtained;   // our reference; the insert command takes it over
    if (!changeList(t, reference - ttp::kGeneric, "w.agg.add", "host_add_rejected"))   // 15 gives Add the primary, Remove the generic reference
        return leaked("detached_audio_event_not_taken_by_the_host");
    ++run.ledger.eventsAdded;
    if (!expectCreated(static_cast<unsigned>(&t - job.track), source, seconds)) return false;
    Created& c = job.created[job.creates - 1]; c.id = reference; c.clone = true; return true;
}
static bool removeEvent(const Track& t, Target& target) {
    if (!changeList(t, target.id, "w.agg.remove", "host_remove_rejected")) return false;
    target.removed = true; return true;
}
static const char* unchangedExcept(const ac::Frame& before, const ac::Frame& after, unsigned parts) { return ac::difference(before, after, parts); }

// ── what else changed: one pass over each tree ──
static int trackAt(uintptr_t object) { for (unsigned k = 0; k < job.tracks; ++k) if (job.track[k].object == object) return static_cast<int>(k); return -1; }
static bool samePlace(const PNode& x, const PNode& y) { return x.obj == y.obj && x.parentObj == y.parentObj && x.cls == y.cls && x.kind == y.kind; }
static bool isAudio(const PNode& x) { return x.kind == static_cast<uint8_t>(tr::Kind::Element) && x.cls >= 0 && ttp::kElementClasses[x.cls].elem == ttp::Elem::AudioEvent; }
static bool counted(const PNode& x) { return job.othersCounted && x.kind == static_cast<uint8_t>(tr::Kind::Element); }
// What this lane compares of a node, over the walk readTree just made: identity, parent, class and name (15 nodesSame, audio-event-geometry-
// frame.inc:309 ff) and, for an event, its place in time. As 15, not the order. keyNow and effectNow hold no flag word: selecting something or
// muting a track does not unsettle the result; what an audio event holds is compared in host16_audio_edit_others.inc. BEFORE a submit or
// an undo the value of nodesNow() also holds the flag word of the audio events, as 15 payloadSame does, without the selected bit; never that of a track.
static uint64_t keyNow[tr::kMaxNodes], keyBefore[tr::kMaxNodes], effectNow = 0;   // per node of pNow / of mBefore; the whole of keyNow
static uint64_t nodesNow() {
    const tr::Snapshot& s = tr::snaps[1]; uint64_t sum = 0, strict = 0;
    for (unsigned i = 0; i < pNow.count; ++i) {
        const tr::TNode& x = tr::nodeAt(s, i); const PNode& q = pNow.n[i]; wc::Fnv h;
        h.add(q.obj); h.add(q.parentObj); h.add(q.cls); h.add(q.kind); h.add(x.gvt); h.add(x.iterator); h.add(x.nameOk); h.add(x.nameLen);
        for (uint32_t k = 0; k < x.nameLen; ++k) { const wchar_t c = tr::poolAt(s, x.nameAt + k); h.add(c); }
        if (x.kind == tr::Kind::Opaque) { const char* o = tr::opaqueName(s, x.opaque); h.bytes(o, strlen(o)); }   // its class
        if (x.kind == tr::Kind::Element) { h.add(x.geometry); h.bytes(x.g, sizeof(x.g)); }
        sum += (keyNow[i] = h.h);
        if (isAudio(q)) h.add(q.flags & ~uint32_t(ttp::kSelectedBit));
        strict += h.h;
    }
    wc::Fnv h, k; h.add(sum); h.add(pNow.count); effectNow = h.h; k.add(strict); k.add(pNow.count); return k.h ? k.h : 1;
}
static const char* treeEffect(const Proj& b, const Proj& a) {   // keyBefore / keyNow belong to b / a
    static int side[tr::kMaxNodes];   // per after node: its track of the request, or -1
    unsigned fresh = 0, removed = 0, outsideBefore = 0, outsideAfter = 0;
    nodeAt.clear(); for (unsigned n = 0; n < b.count; ++n) nodeAt.put(b.n[n].obj, n);
    for (unsigned n = 0; n < b.count; ++n) outsideBefore += trackAt(b.n[n].parentObj) < 0 && !counted(b.n[n]);
    for (unsigned n = 0; n < a.count; ++n) {   // outside the tracks of the request: the same nodes, whatever their order
        side[n] = trackAt(a.n[n].parentObj);
        if (side[n] >= 0 || counted(a.n[n])) continue;
        const int at = nodeAt.at(a.n[n].obj); ++outsideAfter;
        if (at < 0) return "the_tree_outside_the_target_tracks_changed";
        if (!samePlace(b.n[at], a.n[n]) || keyBefore[at] != keyNow[n]) return "a_node_outside_the_target_tracks_changed";
    }
    if (outsideBefore != outsideAfter) return "the_tree_outside_the_target_tracks_changed";
    const unsigned expected = job.creates;
    unsigned beforeInside = 0, afterInside = 0, present = 0;
    for (unsigned n = 0; n < b.count; ++n) if (trackAt(b.n[n].parentObj) >= 0) ++beforeInside;
    for (unsigned n = 0; n < a.count; ++n) {
        if (side[n] < 0) continue;
        const PNode& y = a.n[n]; const int at = nodeAt.at(y.obj), t = targetAt.at(y.obj);
        if (at < 0) {   // new: one of ours (the clone we added, or the event a queued host command makes)
            unsigned c = 0;
            while (c < job.creates && job.created[c].id != y.obj + ttp::kGeneric) ++c;
            if (c == job.creates) { c = 0; while (c < job.creates && (job.created[c].id || job.created[c].track != static_cast<unsigned>(side[n]))) ++c; }
            if (c == job.creates && job.othersCounted) { if (isAudio(y) && job.creates < ac::kMaxCreated) { if (!expectCreated(static_cast<unsigned>(side[n]), kNotOurs, 0)) return failure(); job.created[c].id = y.obj + ttp::kGeneric; } continue; }
            if (c == job.creates || job.created[c].track != static_cast<unsigned>(side[n])) return "an_event_this_request_did_not_make_appeared";
            job.created[c].id = y.obj + ttp::kGeneric; ++fresh; ++afterInside; continue;
        }
        ++afterInside;
        if (job.othersCounted && t < 0) continue;
        if (!samePlace(b.n[at], y)) return "an_event_changed_track_or_class";
        if (t >= 0) { if (job.target[t].removed) return "a_deleted_audio_event_is_still_present"; ++present; continue; }   // compared by its frames
        if (keyBefore[at] != keyNow[n]) return "another_event_on_the_track_changed";
    }
    for (unsigned t = 0; t < job.targets; ++t) removed += job.target[t].removed;
    if (job.othersCounted) {
        for (unsigned n = 0; n < b.count; ++n) job.otherEvents -= isAudio(b.n[n]);
        for (unsigned n = 0; n < a.count; ++n) job.otherEvents += isAudio(a.n[n]);
        job.otherEvents -= static_cast<int>(expected) - static_cast<int>(removed);
    }
    if (present + job.children != job.targets - removed) return "a_target_event_disappeared";
    if (fresh != expected) return "a_requested_new_audio_event_is_missing";
    return job.othersCounted || afterInside == beforeInside - removed + fresh ? nullptr : "an_event_on_the_target_tracks_disappeared";
}

#include "host16_audio_edit_others.inc"
// The 15 Part owner rule: call only the *same* lock getter as a verified MAudioEvent.
// The Part class and primary vtable come from the existing typed tree. A different
// slot, body, class or nonzero this-adjustment cannot reach a call.
static bool childPartUnlocked(const ttp::ElementClass& type, uintptr_t object) {
    const auto* known=fentry(slotTable,"u.ev.locked");
    if (!known || known->thisOffset || type.elem!=ttp::Elem::AudioPart) return fail("part_event_lock_method_unverified");
    auto same=*known; same.rttiClass=type.rtti; same.vtableRva=type.vt0;
    const GateTable parentGate{&same,1,slotTable.bodies,slotTable.bodyCount};
    const uintptr_t target=ftarget(parentGate,object,same.id);
    if (!target) return fail("part_event_lock_method_unverified");
    wcall(); ++run.calls;
    return !reinterpret_cast<bool (*)(void*)>(callAddress(target))(reinterpret_cast<void*>(object)) || fail("part_event_locked");
}

// One pass per *Part*, not per child. Reused at inspect, before queue, before submit,
// after submit and by receipt undo. All named events get distinct complete frames.
// Other siblings use the same payload witness as direct peers, without host calls.
static bool childList(Track& part, const tr::TNode& x, bool explicit312) {
    const Track& track=job.track[part.outer-1];
    const auto& s=tr::snaps[1];
    uintptr_t list=0,owner=0,data=0,vt=0,first=0,last=0;
    uint32_t flags=0; double raw[3]={};
    if (x.obj!=part.object || !x.geometry || tr::nodeAt(s,tr::parentIndex(x)).obj!=track.object ||
        !rdv(track.object+ttp::kContainer,list) || list!=track.owner ||
        !rdv(part.object+ttp::kOwner,owner) || owner!=list || !rdv(part.object+ttp::kPartData,data) || data!=part.owner ||
        !rdv(part.object+ttp::kFlags,flags) ||
        ((flags^x.flags) & ~(explicit312 ? uint32_t(ttp::kSelectedBit) : 0u)) ||
        !tr::doubles(part.object+ttp::kPartOffset,raw,3) || raw[0]!=x.g[2] || raw[1]!=x.g[0] || raw[2]!=x.g[1])
        return fail("part_track_list_or_outer_event_changed");
    const auto* cls=rdv(data,vt)?cg::nameNodeClass(state.base,vt):nullptr;
    if (!cls || strcmp(cls->rttiClass,".?AVMAudioPart@Steinberg@@") || !tr::vtIs(data,0,vt-state.base,cls->rttiClass,0))
        return fail("part_content_not_verified_MAudioPart");
    if (flags&ac::kLocked) return fail("part_event_lock_flag");
    if (!childPartUnlocked(ttp::kElementClasses[x.cls],part.object)) return false;
    if (!rdv(data+ttp::kListFirst,first) || !rdv(data+ttp::kListLast,last) || !first || !last) return fail("part_child_list_unavailable");
    wc::Fnv shape,peers; bool incomplete=false;
    shape.add(track.object); shape.add(list); shape.add(part.object); shape.add(data); shape.add(vt);
    shape.add(flags&~uint32_t(ttp::kSelectedBit)); shape.bytes(raw,sizeof(raw));
    shape.add(x.nameOk); shape.add(x.nameLen);
    for (uint32_t i=0;i<x.nameLen;++i) shape.add(tr::poolAt(s,x.nameAt+i));
    unsigned count=0,found=0;
    uintptr_t prev=0;
    for (uintptr_t at=first;at;) {
        tr::LinkHead link{};
        if (count>=host16_rows::kCeiling || !mr::heapObject(at) || !rd(at,&link,sizeof(link)) || link.owner!=data ||
            link.prev!=prev || (!link.next)!=(at==last)) return fail("part_child_owner_or_link_mismatch");
        const int ci=tr::elementClassOf(at,link.vt);
        if (ci<0 || ttp::kElementClasses[ci].elem!=ttp::Elem::AudioEvent) return fail("part_child_identity_or_type_unavailable");
        shape.add(at); shape.add(link.generic); ++count;
        const int ti=targetAt.at(at);
        if (ti>=0) {
            if (job.target[ti].part!=part.object+ttp::kGeneric) return fail("part_child_wrong_parent");
            ++found;
        } else {
            OtherRow row{};
            if (audioOther(at,part.object,row)) incomplete=true;
            else { peers.add(row.object); peers.add(row.raw); peers.add(row.exact); }
        }
        prev=at; at=link.next;
    }
    if (found!=part.targets) return fail("requested_audio_part_child_missing");
    uintptr_t again=0;
    if (!rdv(part.object+ttp::kPartData,again) || again!=data || !rdv(data+ttp::kListFirst,again) || again!=first ||
        !rdv(data+ttp::kListLast,again) || again!=last) return fail("part_container_changed");
    if (part.partChildren) {
        if (count!=part.partChildren || shape.h!=part.partShape) return fail("audio_part_or_child_list_changed");
        if (!incomplete && !part.peerIncomplete && peers.h!=part.peerShape) part.peerChanged=true;
    } else {
        part.partChildren=count; part.partShape=shape.h; part.peerShape=peers.h;
    }
    if (incomplete) part.peerIncomplete=true;
    return true;
}

static bool childLists(bool explicit312) {
    if (!job.parts) return true;
    targetAt.clear(); nodeAt.clear();
    for (unsigned i=0;i<job.targets;++i) targetAt.put(job.target[i].id-ttp::kGeneric,i);
    for (unsigned i=0;i<job.parts;++i) {
        if (nodeAt.at(job.part[i].owner)>=0) return fail("shared_or_unknown_part_container");
        nodeAt.put(job.part[i].owner,i);
    }
    const auto& s=tr::snaps[1];
    unsigned found=0;
    for (unsigned i=1;i<s.count && i<tr::kMaxNodes;++i) {
        const auto& x=tr::nodeAt(s,i);
        const int at=targetAt.at(x.obj);
        if (at>=0 && job.target[at].part) return fail("part_child_has_multiple_owners");
        if (x.kind!=tr::Kind::Element || x.cls<0 || ttp::kElementClasses[x.cls].elem!=ttp::Elem::AudioPart) continue;
        uintptr_t data=0;
        if (!rdv(x.obj+ttp::kPartData,data)) return fail("part_container_owner_unavailable");
        const int k=nodeAt.at(data);
        if (k<0) continue;
        if (job.part[k].object!=x.obj) return fail("shared_or_unknown_part_container");
        if (!childList(job.part[k],x,explicit312)) return false;
        ++found;
    }
    return found==job.parts || fail("requested_audio_part_container_missing");
}

// ── receipts ──
struct Receipt {
    ac::Kind kind = ac::Kind::None; unsigned long long request = 0; unsigned pid = 0;
    uintptr_t root = 0, history = 0, entry = 0, node = 0, previousEntry = 0, previousNode = 0;
    uint64_t beforeToken = 0, afterToken = 0; bool owned = false, verified = false, afterRead = false, undoAttempted = false, undone = false;
    wchar_t label[96] = {};
};
static Receipt held;
// Our entry on top, directly above the entry that was on top before the edit. As 15 (audio-event-geometry: no scope epoch), a receipt survives
// a switch to another project and back; the project, manager, entry, node, predecessor and label still have to be the same.
static bool ownTop(const Receipt& r, const History& h, bool take = false) {   // take: a read while a take holds the group open
    return h.ok && h.countsComplete && (!h.busy || take) && r.root == h.root && r.history && r.history == h.history && r.entry && h.top.entry == r.entry &&
           h.top.node == r.node && h.olderNode == r.previousNode && fullLabel(h.top) && sameLabel(h.top, r.label);
}
static Job heldJob;   // the frames of the pending receipt (a new request may not start while it is pending)
static struct { unsigned long long submitted, verified, undone, released, unknown; } counters;
static bool pending() {
    if (held.request && (held.undone || projectClosed(held.root))) { rc::resetInPlace(held); ++counters.released; }
    return held.request != 0;
}

// ── the sequence ──
// 15 p0_audio_event_split_operations.inc:157-159: only a split of a crossfaded event may leave fade objects made anew with equal values.
static bool linkedSplit() { for (unsigned i = 0; job.kind == ac::Kind::Split && i < job.targets; ++i) if (ac::linked(job.target[i].before)) return true; return false; }
struct Flow { bool take, fault, staged, submitted, read, owned, oneStep, merged, zero, applied, historyRead; const char* effect; unsigned long long calls; int32_t mode; };
static Flow flow;
struct AfterDisposition { bool keep; bool unknown; };
static AfterDisposition afterDisposition(const Flow& f) {
    // A host merge cannot authorize undoing the previous gesture. A failed
    // readback must keep an inspectable receipt even if the history top survived.
    const bool knownUnowned=f.read && !f.effect && (f.merged || f.oneStep);
    const bool done=f.read && (f.zero || knownUnowned || f.applied);
    return {f.owned || !done, !f.read || (!f.owned && !done)};
}
static History h0, h1, hNow; static TransportMemory transport;

// Null for Remove Fades and Create Sampler Track. Both require the
// original raw tokens AND the actual selection. Only execute supplies this flag.
static bool framesBefore(bool* mismatch312=nullptr) {
    for (unsigned i = 0; i < job.targets; ++i) {
        auto& target = job.target[i];
        if (!readTwice(target.before, trackOf(target), target.id, false, mismatch312!=nullptr)) return false;
        if (mismatch312 && !matchesIdToken312(target.before, target.token)) *mismatch312 = true;
    }
    return true;
}
static void fault16(const char* where) { flow.fault = true; state.hostFault = true; latch(where, "read_chain_guarded_fault_during_host_call"); wdrop("host_fault"); }
static void balance() { if (!run.ledger.balanced()) keptObject("w11_audio", run.ledger.unreleasableWhy ? run.ledger.unreleasableWhy : "edit_object_ledger_unbalanced"); }
static void label(wchar_t* out, const Operation& op) {
    static unsigned long long serial = 0; wchar_t text[64];
    const wchar_t* title442=op.label;
    if (op.kind==ac::Kind::Fades) {
        bool shaped=false;
        for (unsigned i=0;i<job.targets && !shaped;++i)
            for (const auto& side: job.target[i].before.fade)
                if (side.curve[0].pointCount440) shaped=true;
        if (!shaped) title442=L"Codex Audio Event linear fades";
    }
    swprintf_s(text, L"%ls ", title442); partLabel(out, text, requestIdNow);
    if (op.serial) { const size_t n = wcslen(out); swprintf_s(out + n, 96 - n, L" %llu", ++serial); }
}

static void emitRun(FILE* f) {
    fputs(",\"history_before\":", f); emitHistory(f, h0);
    fputs(",\"history_after\":", f); if (flow.historyRead) emitHistory(f, h1); else fputs("null", f);
    fputc(',', f); emitLedger(f);
    fprintf(f, ",\"host_calls_this_request\":%llu,\"undo_route_16\":\"Edit|Undo command (host native)\",\"automatic_replay\":false,", flow.calls); emitLevelMembers(f);
    fprintf(f, ",\"saved\":false,\"host_verified_on_build\":false,\"project_touched\":%s}", flow.fault && flow.submitted ? "null" : jb(flow.submitted));
}
static void refused(FILE* f, const Operation& op, const char* why, bool framed) {   // nothing was submitted
    // A request whose result already holds, as 15 answers it: properties (properties_operations.inc:239) and fades (fades_operations.inc:418)
    // ok:true, changed:false; geometry (geometry-operation.inc:271) ok:false, no_change_requested, zero_effect. Other kinds have no such answer.
    const bool nothing = !strcmp(why, kNoChange);
    if (nothing && (op.kind == ac::Kind::Properties || op.kind == ac::Kind::Fades))
        fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"effect_verified\":true,\"changed\":false,\"receipt_preserved\":false,\"automatic_retry\":false,\"error\":null", f);
    else { ++ws.refusals; fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":", f); js(f, why); }
    if (nothing && op.kind == ac::Kind::Geometry) fputs(",\"zero_effect\":true,\"no_op\":true,\"zero_effect_reason\":\"event_already_at_requested_position_or_length\"", f);
    if (besideError) { fputs(",\"event_resolution\":", f); js(f, besideError); }
    emitUnread(f);
    if (job.resolver) { fputs(",\"live_observation_that_resolves_it\":", f); js(f, job.resolver); }
    if (gateLog.id && !nothing) { fputs(",\"gate\":", f); emitGateLog(f, true); }
    fprintf(f, ",\"undo_available\":false,\"queued_commands\":%u,\"unsubmitted_edit_released\":%s", job.commands, jb(run.ledger.balanced()));
    if (framed && op.members) op.members(f, false);
    emitRun(f);
}

static void execute(FILE* f, const Operation& op, unsigned pid, uintptr_t root) {
    static Registry g;
    rc::resetInPlace(flow); rc::resetInPlace(run); gateLogReset(); failed = nullptr; besideError = nullptr; othersLast = nullptr;
    if (!requestIdNow || !job.targets) return refuse15(f, "explicit_audio_targets_and_request_required");
    if (!partScope(f, pid, root, g, "expected_active_root_mismatch", "previous_Audio_geometry_receipt_pending")) return;
    if (const char* gate = editGateRefusal()) return refuse15(f, gate, gateResolver(gate));
    if (!profileEnabled()) return refuse15(f, kProfileOff, kProfileResolver);
    job.root = g.activeRoot;
    if (!guardedHistory(h0, root)) { if (h0.mismatch) latch("w1_history", h0.error); return refuse15(f, h0.error ? h0.error : "known_idle_project_history_required"); }
    if (const char* busy = hostBusyReason()) return busy15(f, busy);
    const bool take = audioTake(root, h0);   // the entry is the take's: no receipt, no undo from here, the result is proven by content
    if ((h0.busy && !take) || !h0.countsComplete) return refuse15(f, "known_idle_project_history_required");
    flow.take = take;
    if (!readTree(pNow, root)) return refuse15(f, pNow.error);
    if (const char* why = resolve()) { fputs("\"event_resolution\":", f); js(f, why); fputc(',', f); return refuse15(f, unresolved(op, why)); }
    mBefore = pNow; const uint64_t nodesBefore = nodesNow(), effectBefore = effectNow; memcpy(keyBefore, keyNow, pNow.count * sizeof(keyNow[0]));
    const unsigned long long callsBefore = state.hostCalls;
    bool framed = false; const char* why = nullptr;
    auto spent = [&] { flow.calls = state.hostCalls - callsBefore; };

    // 1. frames, tokens, locks, the operation's own check
    auto look = [&] {
        NativeRegionCacheScope regions;
        bool mismatch312 = false;
        if (!gatesOk() || !acquireTracks(true) || !framesBefore(&mismatch312)) { why = failure(); return; }
        framed = true;
        if (mismatch312) { why = op.stale; return; }
        // gain / mute asks in its own check, and only for events it changes: 15 answers a request without a change before it looks at the lock
        for (unsigned i = 0; op.kind != ac::Kind::Properties && i < job.targets; ++i) if (!unlocked(job.target[i])) { besideError = failure(); why = lockedError(op, besideError); return; }
        why = op.check ? op.check() : nullptr;
        if (!why && !readOthers(othersBefore)) why = failure();
    };
    // 2. one private aggregate, the commands
    auto stage = [&] {
        NativeRegionCacheScope regions;
        if ((why = registryCheck(false, false)) != nullptr) return;
        job.aggregate = acquireAggregate();
        if (!job.aggregate) { why = run.why ? run.why : "edit_aggregate_lookup_refused"; return; }
        const uintptr_t mode = wtarget(job.aggregate, "w.agg.setMode");
        if (!mode || !wtarget(job.aggregate, "w.agg.submit")) { why = "edit_aggregate_call_gate_refused"; return; }
        wcall(); ++run.calls;
        flow.mode = reinterpret_cast<ModeFn>(callAddress(mode))(reinterpret_cast<void*>(job.aggregate), 0);
        if (flow.mode != 0 || !aggregateReady()) { why = "private_mode0_aggregate_unavailable"; return; }
        if ((why = op.queue()) != nullptr) return;
        flow.staged = job.commands != 0;
        if (!flow.staged) why = kNoChange;
    };
    // 3. still the same project, events and history?
    auto recheck = [&] {
        NativeRegionCacheScope regions; static ac::Frame now;
        for (unsigned i = 0; i < job.targets; ++i)
            if (!readFrame(now, trackOf(job.target[i]), job.target[i].id, true) || !matchesIdToken312(now, job.target[i].before.token)) { why = "Audio_native_queue_or_full_graph_precommit_guard_failed"; return; }
        if (job.parts && !childLists(true)) { why=failure(); return; }
        if (op.precommit) why = op.precommit();
    };
    auto commit = [&] {
        NativeRegionCacheScope regions;
        const uintptr_t submit = aggregateReady() ? wtarget(job.aggregate, "w.agg.submit") : 0;
        if (!submit) { why = failure(); return; }
        if (!granted(11) || !projectIsActiveRoot(root)) { why = "submit_project_is_not_the_active_mroot(would_reach_the_global_history)"; return; }
        flow.submitted = true; ++ws.editsSubmitted; ++counters.submitted; wcall(); ++run.calls;
        reinterpret_cast<SubmitFn>(callAddress(submit))(reinterpret_cast<void*>(job.aggregate), reinterpret_cast<void*>(root), held.label);
    };
    auto drop = [&] { NativeRegionCacheScope regions; releaseAll(); };
    auto faultReply = [&] {
        fault16("w11_audio"); spent();
        if (flow.submitted) { ++counters.unknown; heldJob = job; } else rc::resetInPlace(held);
        fprintf(f, "\"ok\":false,\"submitted\":%s,\"submit_count\":%d,\"error\":\"read_chain_guarded_fault_during_host_call\",\"state_unknown\":true,\"result_unknown\":%s,\"undo_available\":false,\"receipt_preserved\":%s,\"%s\":%llu,"
                   "\"what_to_do\":\"look at Cubase: Edit menu shows the top undo entry; the bridge is latched\"", jb(flow.submitted), flow.submitted ? 1 : 0, jb(flow.submitted), jb(flow.submitted), op.requestKey, requestIdNow);
        emitRun(f);
    };

    if (!H16_GUARD(look, "host16_audio_edit_frames")) return faultReply();
    if (!why && !audioSame(h0, hNow, take)) why = "project_history_or_control_changed_before_staging";
    if (!why && !H16_GUARD(stage, "host16_audio_edit_stage")) return faultReply();
    if (!why && (!readTree(pNow, root) || nodesNow() != nodesBefore)) why = "Audio_native_queue_or_full_graph_precommit_guard_failed";
    if (!why && !H16_GUARD(recheck, "host16_audio_edit_recheck")) return faultReply();
    if (!why && !audioSame(h0, hNow, take)) why = "history_changed_or_busy_before_submit";
    if (!why) {
        rc::resetInPlace(held);
        held.kind = op.kind; held.request = requestIdNow; held.pid = pid; held.root = root; held.history = h0.history;
        held.previousEntry = h0.top.entry; held.previousNode = h0.top.node; held.beforeToken = effectBefore; label(held.label, op);
        if (!H16_GUARD(commit, "host16_audio_edit_submit")) return faultReply();
    }
    if (!flow.submitted) {
        rc::resetInPlace(held);
        if (!H16_GUARD(drop, "host16_audio_edit_release")) return faultReply();
        balance(); spent(); if (flow.calls) wuse();
        return refused(f, op, why ? why : failure(), framed);
    }

    // 4. whose entry is it, and what does the project hold now
    flow.historyRead = audioHistoryAfter(root, h1);
    flow.oneStep = !take && flow.historyRead && oneNewStep(h0, h1);
    flow.owned = flow.oneStep && fullLabel(h1.top) && sameLabel(h1.top, held.label);
    flow.merged = !take && flow.historyRead && !flow.oneStep && h0.top.entry && h1.top.entry == h0.top.entry && h1.top.node == h0.top.node && ownedEntry(h0, h0.top) && h1.token != h0.token;
    const bool treeRead = freshProject(root, ws.scopeEpoch) && readTree(pNow, root); const uint64_t nodesAfter = treeRead ? nodesNow() : 0;
    flow.effect = !treeRead ? (pNow.error ? pNow.error : "after_state_unreadable") : treeEffect(mBefore, pNow);
    failed = nullptr;
    auto readback = [&] {
        NativeRegionCacheScope regions;
        bool zero312 = (take || (flow.historyRead && h1.token == h0.token)) && effectNow == effectBefore;
        if (treeRead && (!job.parts || childLists(true))) {
            job.afterRead = true;
            for (unsigned i = 0; i < job.targets; ++i) {
                auto& target = job.target[i];
                if (target.removed) { zero312 = false; continue; }
                if (!readTwice(target.after, trackOf(target), target.id, false, true)) job.afterRead = false;
                else if (zero312 && !matchesIdToken312(target.after, target.before.token)) zero312 = false;
            }
            for (unsigned i = 0; i < job.creates; ++i) if (!job.created[i].id || !readTwice(job.created[i].after, job.track[job.created[i].track], job.created[i].id, false, true)) {
                if (job.othersCounted && job.created[i].id) { memset(&job.created[i].after, 0, sizeof(ac::Frame)); failed = nullptr; } else job.afterRead = false;
            }
        }
        if (!job.afterRead) { if (!flow.effect) flow.effect = failure(); }
        else {
            flow.zero = zero312;
            const char* others = !readOthers(othersAfter) ? failure() : job.othersCounted ? nullptr   // 15 relaxedPair judges no other event (p0_audio_event_split_operations.inc:111-137)
                               : othersDiffer(othersBefore, othersAfter, linkedSplit());
            if (others) flow.zero = false;   // something did change
            if (!flow.effect) flow.effect = op.compare();
            if (!flow.effect) flow.effect = others;
            if (!othersAfter.read) job.afterRead = false;   // no memory for the rows
        }
        releaseAll();
    };
    if (!H16_GUARD(readback, "host16_audio_edit_readback")) return faultReply();
    balance(); spent(); wuse();
    // An object that stayed with us is in the ledger and in status; as on 15 it decides nothing (audio-event-geometry-operation.inc:296-302, 310-311).
    flow.read = job.afterRead;
    const bool effectOk = flow.read && !flow.effect, verified = flow.owned && effectOk;
    flow.applied = take && effectOk; const bool ok = verified || flow.applied;
    // Same witness as automation and note edits. A mouse move elsewhere is
    // not evidence against this exact owned, one-step, fully read-back submit.
    // A partial or foreign result must never fall through to timing alone.
    fold16::confirmSubmit222(h0,h1,held.label,verified && !take);
    held.owned = flow.owned; held.verified = verified; held.afterRead = flow.read; held.afterToken = nodesAfter;
    if (flow.owned) { held.entry = h1.top.entry; held.node = h1.top.node; noteOwned(h1); }
    if (flow.merged) noteOwned(h1);
    if (ok) ++counters.verified;
    const char* disposition = flow.applied ? "applied_while_recording" : verified ? "verified_owned_history_entry" : flow.owned ? "owned_history_effect_unverified" : flow.zero ? "zero_effect" : flow.merged ? "merged_into_previous_bridge_entry" :
                              flow.oneStep && effectOk ? "applied_history_entry_not_shown_as_bridge_entry" : "unknown";
    const auto result=afterDisposition(flow);
    const bool keep=result.keep;
    if (result.unknown) ++counters.unknown;
    const bool relocatedNow = relocated;
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"queued_commands\":%u,\"effect_verified\":%s,\"complete_after_frame\":%s,\"complete_and_stable_after\":%s,\"history_ownership\":%s,\"native_history_owned\":%s,"
               "\"unowned_submission\":%s,\"undo_available\":%s,\"receipt_preserved\":%s,\"result_unknown\":%s,\"history_grew_by_one\":%s,\"zero_effect\":%s,\"merged_into_previous_entry\":%s,\"disposition\":\"%s\",\"error\":",
            jb(ok), job.commands, jb(effectOk), jb(flow.read), jb(flow.read), jb(flow.owned), jb(flow.owned), jb(!flow.owned), jb(flow.owned && flow.read), jb(keep), jb(result.unknown),
            jb(flow.oneStep), jb(flow.zero), jb(flow.merged), disposition);
    js(f, ok ? nullptr : take ? (flow.zero ? "cubase_did_not_apply_the_edit_while_recording" : "edit_effect_unverified_while_recording_receipt_kept") :
          flow.zero ? "submitted_but_nothing_changed" : op.unverified);
    if (take) fprintf(f, ",\"undo_bracket\":\"unavailable_while_recording\",\"verified_by\":\"content_read_back\",\"receipt_kept\":%s,\"cubase_did_not_apply_while_recording\":%s,"   // bridge-edit-ambient.hpp:302-314
                         "\"take_effect_unknown\":%s,\"effect_unknown_no_receipt\":false", jb(keep), jb(flow.zero), jb(keep));
    fputs(",\"effect_difference\":", f); js(f, flow.effect);
    fprintf(f, ",\"%s\":%llu,\"owned_entry\":", op.requestKey, requestIdNow);
    if (flow.owned) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(held.entry)); else fputs("null", f);
    fputs(",\"label\":", f); jw(f, held.label);
    fprintf(f, ",\"target_path_relocated_by_identity\":%s,\"identity_is_object_address\":true", jb(relocatedNow));
    if (op.members) op.members(f, true);
    if (job.parts) {
        // The scoped write names these children only. A sibling's gain or mute
        // can change independently; never infer a cause or write it back.
        bool changed=false, complete=job.afterRead, havePeers=false;
        for (unsigned k=0;k<job.parts;++k) {
            const auto& part=job.part[k];
            havePeers |= part.partChildren>part.targets;
            changed |= part.peerChanged;
            complete &= !part.peerIncomplete;
        }
        if (havePeers) fprintf(f,",\"part_sibling_payload_changed\":%s",changed?"true":complete?"false":"null");
    }
    emitOthers(f); emitUnread(f);
    emitRun(f);
    if (keep) heldJob = job; else rc::resetInPlace(held);
}

// ── retain / undo / acknowledge ──
static bool sameFrames(bool after, bool& objects) {   // the live events against the receipt (contexts must be held); objects: host-made copies were seen
    static ac::Frame now;
    for (unsigned i = 0; i < job.targets; ++i) {
        const Target& t = job.target[i];
        if (after && t.removed) continue;
        const ac::Frame& want = after ? t.after : t.before;
        if (!readFrame(now, trackOf(t), t.id)) return false;
        if (!strcmp(now.token, want.token)) continue;
        if (after || ac::difference(want, now, ac::kObjects)) return fail("audio_event_differs_from_the_receipt");
        objects = true;
    }
    for (unsigned i = 0; after && i < job.creates; ++i)
        if (job.created[i].after.token[0] && (!readFrame(now, job.track[job.created[i].track], job.created[i].id) || strcmp(now.token, job.created[i].after.token))) return fail("audio_event_differs_from_the_receipt");
    return true;
}
static void control(FILE* f, const char* args, ac::Kind kind, Control what) {
    ac::ReceiptKey key{}; static Registry g;
    if (!args || !*args || !ac::parseReceipt(args, what != Control::Acknowledge, key))
        return refuse15(f, "explicit_pid_root_entry_and_request_required_no_control");
    if (!held.request || held.kind != kind) return refuse15(f, "matching_Audio_receipt_kind_required_no_control");
    if (key.scope.pid != held.pid || key.scope.root != held.root || key.request != held.request || (what != Control::Acknowledge && key.entry != held.entry))
        return refuse15(f, "Audio_geometry_receipt_identity_changed_no_release");
    if (what == Control::Retain || what == Control::Acknowledge) {
        if (what == Control::Retain ? !(held.undone || (held.owned && !held.undoAttempted)) : held.undone || (held.verified && !held.undoAttempted))
            return refuse15(f, what == Control::Retain ? "qualified_owned_Audio_history_and_complete_known_frame_required" : "verified_Audio_receipt_needs_retain_or_undo_not_acknowledge");
        // As 15: retain needs the project of the receipt active (audio-event-geometry-operation.inc:308); acknowledge is independent of any live
        // project (p0_audio_event_operations.inc:357-370). Both release only the ledger entry.
        if (what == Control::Retain && (!guardedRegistry(g) || g.activeRoot != held.root)) {
            fputs("\"receipt_preserved\":true,\"receipt_released\":false,\"history_command_called\":false,\"saved\":false,\"automatic_replay\":false,", f);
            return refuse15(f, "audio_receipt_active_project_unconfirmed_no_release",
                            "Return to the original project and inspect its open audio receipt. Do not replay the edit.");
        }
        const bool unknown = !held.owned || held.undoAttempted, undone = held.undone;
        rc::resetInPlace(held); ++counters.released;
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"history_command_called\":false,\"saved\":false,\"after_undo\":%s,\"unknown_effect_acknowledged\":%s,\"no_automatic_undo\":true,\"host_calls_this_request\":0}", jb(undone), jb(what == Control::Acknowledge && unknown));
        return;
    }
    if (held.undone || !held.owned || !held.afterRead) return refuse15(f, "qualified_owned_Audio_history_and_complete_known_frame_required");
    if (const char* refusal = hostCallRefusal()) return refuse15(f, refusal);
    if (!guardedRegistry(g) || g.activeRoot != held.root) return refuse15(f, "expected_active_root_mismatch");
    if (const char* gate = editGateRefusal()) return refuse15(f, gate, gateResolver(gate));
    if (!guardedTransportMemory(transport, held.root)) return refuse15(f, transport.error ? transport.error : "transport_memory_unavailable");
    if (!guardedHistory(h0, held.root) || !ownTop(held, h0)) return refuse15(f, "owned_audio_entry_is_not_the_top_undo_entry_no_undo");
    if (const char* busy = hostBusyReason()) return busy15(f, busy);
    if (!readTree(pNow, held.root) || nodesNow() != held.afterToken) return refuse15(f, "project_changed_since_the_audio_receipt_no_undo");
    rc::resetInPlace(flow); rc::resetInPlace(run); gateLogReset(); failed = nullptr;
    job = heldJob; job.created = createdStore; job.aggregate = 0; for (unsigned k = 0; k < job.tracks; ++k) job.track[k].lease = 0;
    for (unsigned k=0;k<job.parts;++k) job.part[k].lease=0;
    const unsigned long long callsBefore = state.hostCalls;
    bool same = false, objects = false, called = false;
    auto compare = [&] { NativeRegionCacheScope regions; same = acquireTracks() && sameFrames(!called, objects) && othersAre(called ? othersBefore : othersAfter); releaseAll(); };
    auto lost = [&](const char* where) {
        fault16(where);
        fprintf(f, "\"ok\":false,\"history_command_called\":%s,\"result_unknown\":%s,\"whole_frame_restored\":false,\"receipt_preserved\":true,\"undo_available\":false,\"automatic_replay\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"host_calls_this_request\":%llu,",
                jb(held.undoAttempted), jb(held.undoAttempted), state.hostCalls - callsBefore);
        emitLevelMembers(f); fputs(",\"project_touched\":null}", f);
    };
    if (!H16_GUARD(compare, "host16_audio_undo_before")) return lost("w11_audio_undo");
    balance();
    if (!same) {
        fputs("\"ok\":false,\"error\":", f); js(f, failure());
        fprintf(f, ",\"history_command_called\":false,\"whole_frame_restored\":false,\"receipt_preserved\":true,\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore);
        emitLevelMembers(f); fputs(",\"project_touched\":false}", f); return;
    }
    static CmdRun r; bool faulted = false;
    undoTop16(r, faulted, h0, transport, pNow.token);
    called = r.attempted; if (called) held.undoAttempted = true;
    if (faulted) return lost("w11_audio_undo");
    const bool back = r.executed && audioHistoryAfter(held.root, h1) && confirmMove(r, h0, h1, true, false) && h1.top.entry == held.previousEntry && h1.top.node == held.previousNode &&
                      h1.redo.entry == held.entry && sameLabel(h1.redo, held.label);
    const bool tree = back && readTree(pNow, held.root) && nodesNow() && effectNow == held.beforeToken;
    same = false; failed = nullptr;
    if (tree) { if (!H16_GUARD(compare, "host16_audio_undo_after")) return lost("w11_audio_undo"); balance(); }
    const bool restored = tree && same;
    if (restored) {
        held.undone = true; ++counters.undone;
        if (granted(11)) prove(ws.stepRung[11], g.activeRoot);
        if (Owned* o = ownedEntry(h0, h0.top)) o->undoWitness = h1.token;
    }
    wuse();
    fprintf(f, "\"ok\":%s,\"history_command_called\":%s,\"native_result\":%s,\"whole_frame_restored\":%s,\"restored_by\":\"%s\",\"fade_objects_recreated_by_host\":%s,\"history_back_at_previous_entry\":%s,\"undo_available\":false,"
               "\"redo_available\":%s,\"receipt_preserved\":true,\"result_unknown\":%s,\"automatic_replay\":false,\"undo_route\":\"Edit|Undo command (host native)\",\"error\":",
            jb(restored), jb(r.attempted), jb(r.executed), jb(restored), !restored ? "none" : objects ? "content_frame_fade_and_crossfade_objects_recreated" : "exact_frame", jb(restored && objects), jb(back), jb(restored), jb(r.attempted && !restored));
    js(f, restored ? nullptr : !r.attempted ? (r.why ? r.why : "undo_not_called") : failed ? failed : "owned_Undo_result_unknown_or_restore_unverified_no_replay");
    fputc(',', f); emitLedger(f);
    fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - callsBefore); emitLevelMembers(f);
    fprintf(f, ",\"saved\":false,\"project_touched\":%s}", jb(r.attempted));
}

// ── the seven receipt reads of 15 ──
// The nine members of 15 (geometry-operation.inc:307), then `pending_receipt`: it names the open receipt whatever kind was asked for, so a
// client that lost its memory can retain, undo or acknowledge it. Without arguments, or with the exact identity as on 15. Changes nothing.
static const char* tokenClosed();   // _read.inc
struct KindOps { const char *edit, *key, *retain, *undo, *acknowledge, *identity; };
static constexpr KindOps kKindOps[] = {{},
    {"edit_audio_event_geometry", "geometry_request_id", "retain_audio_event_geometry_owned", "undo_audio_event_geometry", "acknowledge_unverified_audio_event_geometry", "exact_audio_geometry_receipt_identity_required_no_control"},
    {"edit_audio_event_properties", "audio_properties_request_id", "retain_audio_event_properties", "undo_audio_event_properties", "acknowledge_unverified_audio_event_properties", "exact_audio_properties_receipt_identity_required_no_control"},
    {"delete_audio_events", "audio_delete_request_id", "retain_deleted_audio_events", "undo_deleted_audio_events", "acknowledge_unverified_audio_event_delete", "exact_audio_delete_receipt_identity_required_no_control"},
    {"duplicate_audio_event", "audio_duplicate_request_id", "retain_duplicate_audio_event", "undo_duplicate_audio_event", "acknowledge_unverified_audio_event_duplicate", "exact_audio_duplicate_receipt_identity_required_no_control"},
    {"split_audio_event", "audio_split_request_id", "retain_split_audio_event", "undo_split_audio_event", "acknowledge_unverified_audio_event_split", "exact_audio_split_receipt_identity_required_no_control"},
    {"edit_audio_event_fades", "audio_fades_request_id", "retain_audio_event_fades", "undo_audio_event_fades", "acknowledge_unverified_audio_event_fades", "exact_audio_fades_receipt_identity_required_no_control"},
    {"create_crossfade", "audio_crossfade_request_id", "retain_crossfade", "undo_crossfade", "acknowledge_unverified_crossfade", "exact_audio_crossfade_receipt_identity_required_no_control"}};
static_assert(static_cast<unsigned>(ac::Kind::Split) == 5 && static_cast<unsigned>(ac::Kind::Fades) == 6 && static_cast<unsigned>(ac::Kind::Crossfade) == 7, "kKindOps follows ac::Kind");
static bool namesHeld(const char* args) {   // the entry may be left out or 0 when the receipt has none
    ac::ReceiptKey k{}; std::string wire = args; bool entry = true;
    const size_t at = wire.find(":expected_entry=0:"); if (at != std::string::npos) wire.erase(at, sizeof("expected_entry=0:") - 1);
    if (!ac::parseReceipt(wire.c_str(), true, k)) { entry = false; if (!ac::parseReceipt(wire.c_str(), false, k)) return false; }
    return held.request && k.scope.pid == held.pid && k.scope.root == held.root && k.request == held.request && (entry ? k.entry == held.entry : !held.entry);
}
static void inspectReceipt(FILE* f, const char* args, ac::Kind kind) {
    static Registry g; const bool any = held.request != 0 && !projectClosed(held.root); const ac::Kind have = any ? held.kind : ac::Kind::Geometry;   // 15: an empty receipt is a geometry receipt
    const char* error = have != kind ? "matching_Audio_receipt_kind_required_no_control" : *args && !namesHeld(args) ? kKindOps[static_cast<unsigned>(kind)].identity : nullptr;
    const unsigned long long callsBefore = state.hostCalls; const char* unread = nullptr; bool here = false, same = false, objects = false, compared = false, take = false;
    const bool live = any && !held.undone && held.owned && held.afterRead;
    if (!error && live) here = guardedRegistry(g) && g.activeRoot == held.root && guardedHistory(h0, held.root) && ((take = audioTake(held.root, h0)), ownTop(held, h0, take)) && readTree(pNow, held.root) && nodesNow() == held.afterToken;
    if (here) {   // the full frames need host getters: only where the token read may run too
        if (const char* gate = tokenClosed()) unread = gate;
        else if (!granted(2)) unread = "write_level_2_required";
        else if ((unread = hostCallRefusal()) == nullptr) unread = hostBusyReason();
        if (!unread) {
            rc::resetInPlace(run); gateLogReset(); failed = nullptr;
            job = heldJob; job.created = createdStore; job.aggregate = 0; for (unsigned k = 0; k < job.tracks; ++k) job.track[k].lease = 0;
            for (unsigned k=0;k<job.parts;++k) job.part[k].lease=0;
            auto look = [&] { NativeRegionCacheScope regions; same = gatesOk() && acquireTracks() && sameFrames(true, objects) && othersAre(othersAfter); releaseAll(); };
            compared = H16_GUARD(look, "host16_audio_receipt_read");
            if (compared) {
                balance();
                if (!audioSame(h0, hNow, take) || !ownTop(held, hNow, take) ||
                         !readTree(pNow, held.root) || nodesNow() != held.afterToken) unread = "audio_receipt_changed_during_read";
                if (unread) same = false;
            } else { fault16("w2_audio_receipt"); unread = "audio_scoped_read_fault"; same = false; }
            wuse();
        }
    }
    const char* undo = (live && error) || (here && unread) ? "null" : jb(here && same && !take);   // null: not compared, the undo itself compares
    const bool retain = any && (held.undone || (held.owned && !held.undoAttempted)), acknowledge = any && !held.undone && (!held.verified || held.undoAttempted);
    if (error) { fputs("\"ok\":false,\"error\":", f); js(f, error); }
    else {
        fprintf(f, "\"ok\":true,\"applied\":%s,\"redo\":false,\"unowned\":%s,\"whole_frame_matches\":%s,\"undo_available\":%s,\"redo_available\":false,\"retain_available\":%s,\"owned_entry\":\"%llx\",\"automatic_replay\":false",
                jb(any && held.owned && !held.undone), jb(any && !held.owned), here && unread ? "null" : jb(here && same), undo, jb(retain), static_cast<unsigned long long>(held.entry));
        fputs(",\"whole_frame_not_compared\":", f); js(f, unread);
    }
    fputs(",\"read_only\":true,\"submitted\":false,\"pending_receipt\":", f);
    if (!any) fputs("null", f);
    else {
        const KindOps& o = kKindOps[static_cast<unsigned>(held.kind)];
        fprintf(f, "{\"operation\":\"%s\",\"request_id\":%llu,\"request_id_member\":\"%s\",\"owned_entry\":", o.edit, held.request, o.key);
        if (held.entry) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(held.entry)); else fputs("null", f);
        fprintf(f, ",\"project_root\":\"%llx\",\"pid\":%u,\"label\":", static_cast<unsigned long long>(held.root), held.pid); jw(f, held.label);
        fprintf(f, ",\"effect_verified\":%s,\"undone\":%s,\"undo_attempted\":%s,\"blocks_new_edits\":%s,\"retain_operation\":\"%s\",\"retain_available\":%s,\"undo_operation\":\"%s\",\"undo_available\":%s,\"acknowledge_operation\":\"%s\",\"acknowledge_available\":%s}",
                jb(held.verified), jb(held.undone), jb(held.undoAttempted), jb(!held.undone), o.retain, jb(retain), o.undo, undo, o.acknowledge, jb(acknowledge));
    }
    ai::emitWavObservation(f);  // independent ledger, metadata only
    fprintf(f, ",\"host_calls_this_request\":%llu,\"native_mutation_calls\":0,\"host_verified_on_build\":false}", state.hostCalls - callsBefore);
}
