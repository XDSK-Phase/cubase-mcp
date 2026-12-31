#pragma once
// split_midi_part with crossing_note_policy, and its controls, inside namespace wr, after host16_part_geometry16_ops.inc. The host's own
// builder makes two detached Parts from the source; they are read and compared with the plan, then Add, Add and Remove go into one edit object.
namespace split16 {
namespace sp = host16_part_split;
namespace pg = host16_part_geometry;
struct Receipt { PartReceipt r{}; uintptr_t source = 0, half[2] = {}; bool submitted = false; };
static Receipt rec;
static Proj treeBefore, treeAfter;   // compared without the selection: a click on another Part is no change of the music
using EventRows = host16_rows::Table<sp::Event>;
static EventRows source, want[2], made[2], again;
static host16_rows::Table<bool> used;
static bool pending() { if (rec.r.serial && projectClosed(rec.r.root)) { rc::resetInPlace(rec); ++acount.released; } return rec.r.serial != 0; }

struct Job {
    uintptr_t part = 0, ctx = 0, agg = 0, half[2] = {}, content = 0; bool ours[2] = {}, sameDomain = true, prefNotes = false, prefControllers = false, extra[2] = {};
    pg::Raw raw{}, halfRaw[2]{}; pg::Seconds was{}, is[2]{}; double native = 0, cut = 0, cutUnits = 0; unsigned count = 0, halfCount[2] = {}; sp::Counts planned{}; uint32_t flags = 0;
    const char* why = nullptr; const char* detail = nullptr; bool fault = false; unsigned queued = 0;
};
static Job job;
constexpr uint32_t kLockBits = 0x4048, kMuteAndLocks = 0x404a;   // 15 part-native-lock-state.hpp, p0_split_policy_stage.inc namesAndLock

static bool stop(const char* why, const char* detail = nullptr) { if (!job.why) { job.why = why; job.detail = detail; } return false; }
static uintptr_t fixedTarget(const char* id) {
    const auto* row = sp::row(id);
    const auto r = host16::fixed::check(state.base, row, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{});
    if (r.ok) return state.base + row->rva;
    if (!gateLog.id) { gateLog.id = id; gateLog.why = r.why; }
    stop("exact_native_crossing_note_split_profile_required"); return 0;
}
static bool gates() {
    static constexpr const char* const time[] = {"g.time.start", "g.time.end", "g.time.origin", "g.time.toNative", "g.time.toSeconds", "g.time.contentDesc", "g.time.ctxDesc", "g.time.convert"};
    for (const char* id : time) if (!geom16::fixedTarget(id)) return stop("exact_native_crossing_note_split_profile_required");
    uintptr_t slot = 0;
    if (!fixedTarget("g.split.build") || !fixedTarget("g.split.stockTest")) return false;
    return (rdv(state.base + sp::rows::kStockVt + 8, slot) && slot == state.base + sp::row("g.split.stockTest")->rva) || stop("exact_native_crossing_note_split_profile_required");
}
static bool preferences(bool& notes, bool& controllers) {
    uintptr_t at = 0; uint8_t a = 0, b = 0;
    if (!rdv(state.base + sp::rows::kPrefs, at) || !at || !rdv(at + sp::rows::kSplitNotes, a) || !rdv(at + sp::rows::kSplitControllers, b)) return false;
    notes = a != 0; controllers = b != 0; return true;
}
// The events of one Part, attached or not. `base` is the place of the content's zero on the project's line, in units of the content.
static const char* events(uintptr_t part, double base, EventRows& out, unsigned& count) {
    mr::DirPart dp{}; dp.pe = part; pg::Raw g{};
    if (!mr::isPartEvent(part) || !rdv(part + mr::kPeData, dp.data) || !mr::heapObject(dp.data) || !geom16::raw(part, g)) return "midi_part_owner_or_data_unavailable";
    dp.start = g.start; dp.length = g.length; dp.offset = g.offset; dp.geometry = true;
    mr::rowCount = mr::lyricRowCount = 0; mr::beginDetails(false);
    mr::PartRead pr{}; pr.id = part + ttp::kGeneric; mr::readEvents(pr, dp, 0);
    if (mr::identityMismatch) return mr::identityWhy ? mr::identityWhy : "midi_read_identity_mismatch";
    if (pr.error) return pr.error;
    if (pr.lyrics || pr.count != mr::rowCount) return pr.lyrics ? "lyric_events_are_not_compared" : "midi_part_incomplete";
    if (pr.count > mr::kMaxPartEvents || !out.room(pr.count + (pr.count == 0))) return host16_rows::kNoMemory;
    const mr::MRow* rows = mr::midiRows();
    for (unsigned i = 0; i < pr.count; ++i) {
        const mr::MRow& r = rows[i]; sp::Event& e = out[i]; e = sp::Event{};
        if (r.attrWhy) return r.attrWhy;
        if (r.curveWhy || r.curve.shape == mr::mc::Shape::Unknown) return "full_curve_snapshot_needed_for_edit_verification";
        if (r.sysex && (r.payloadWhy || r.sysexCount < 0)) return "full_sysex_payload_needed_for_edit_verification";
        if (r.expression) return "note_expression_is_not_split";
        e.at = r.at; e.kind = r.kind; e.note = r.kind == mr::mt::Note; e.channel = r.channel; e.word = r.word; e.norm = r.norm; e.muted = r.muted; e.release = r.releaseByte; e.releaseNorm = r.releaseNorm;
        e.start = base + r.local; e.end = e.start + (r.hasLength ? r.length : 0); e.shape = static_cast<uint8_t>(r.curve.shape); memcpy(e.curve, r.curve.xyw, sizeof(e.curve));
        e.payloadBytes = r.sysexCount; e.payload = r.payloadHash; e.attributes = r.attrHash;
        if (!std::isfinite(e.start) || !std::isfinite(e.end) || e.end < e.start) return "midi_event_time_invalid";
    }
    count = pr.count; return nullptr;
}
static double place(double native, double seconds) { return job.sameDomain ? native : geom16::toContent(job.content, seconds); }
static uintptr_t descriptor(uintptr_t part, pg::Descriptor& d) {
    const uintptr_t t = geom16::fixedTarget("g.time.contentDesc"); if (!t) return 0;
    const auto at = reinterpret_cast<uintptr_t (*)(void*, void*)>(callAddress(t))(reinterpret_cast<void*>(job.ctx - taf::kCtxIfaceInPrimary), reinterpret_cast<void*>(part)); wcall();
    return at && rd(at, &d, sizeof(d)) ? at : 0;
}
// Before anything is made: the cut in the track's own time, the content, and what each side must hold.
static bool prepare(const sp::Request& q) {
    const uintptr_t ctx = job.ctx - taf::kCtxIfaceInPrimary, tT = geom16::fixedTarget("g.time.ctxDesc"); pg::Descriptor a{}, b{};
    if (!tT || !geom16::raw(job.part, job.raw) || !geom16::seconds(ctx, job.part, job.was)) return stop("complete_before_split_frame_required", geom16::why);
    job.content = descriptor(job.part, a);
    const auto track = reinterpret_cast<uintptr_t (*)(void*)>(callAddress(tT))(reinterpret_cast<void*>(ctx)); wcall();
    if (!job.content || !track || !rd(track, &b, sizeof(b))) return stop("complete_before_split_frame_required", "part_time_descriptor_unreadable");
    job.sameDomain = pg::sameDomain(a, b);
    job.native = geom16::map("g.time.toNative", ctx, q.seconds); job.cut = geom16::map("g.time.toSeconds", ctx, job.native);
    const double nativeAgain = geom16::map("g.time.toNative", ctx, job.cut), again16 = geom16::map("g.time.toSeconds", ctx, nativeAgain);
    if (!std::isfinite(job.native) || !std::isfinite(job.cut) || again16 != job.cut || !(job.was.start < job.cut && job.cut < job.was.end)) return stop("strictly_interior_canonical_Part_cut_and_complete_note_projection_required");
    job.cutUnits = place(job.native, job.cut); const double begin = place(job.raw.start, job.was.start);
    if (!std::isfinite(job.cutUnits) || !std::isfinite(begin)) return stop("strictly_interior_canonical_Part_cut_and_complete_note_projection_required");
    if (const char* why = events(job.part, begin - job.raw.offset, source, job.count)) return stop("complete_before_split_frame_required", why);
    for (unsigned side = 0; side < 2; ++side) {
        if (!want[side].room((job.count ? job.count : 1u)) || !made[side].room((job.count ? job.count : 1u))) return stop(host16_rows::kNoMemory);
    }
    if (!again.room((job.count ? job.count : 1u)) || !used.room((job.count ? job.count : 1u))) return stop(host16_rows::kNoMemory);
    sp::plan(source, job.count, job.cutUnits, q.split, want[0], want[1], job.planned);
    return job.planned.left <= mr::kMaxPartEvents && job.planned.right <= mr::kMaxPartEvents;
}
static bool ofSource(const sp::Event& e) { for (unsigned i = 0; i < job.count; ++i) if (source[i].kind == mr::mt::CC && e.kind == mr::mt::CC && source[i].word == e.word) return true; return false; }
static bool verify(unsigned side, EventRows& out) {   // one half: its edges, and every event where and as the plan says
    static constexpr const char bad[] = "detached_Split_results_did_not_verify_requested_Note_policy";
    const uintptr_t part = job.half[side]; pg::Descriptor a{}, b{}; pg::Raw& g = job.halfRaw[side];
    if (!geom16::raw(part, g) || !geom16::seconds(job.ctx - taf::kCtxIfaceInPrimary, part, job.is[side])) return stop(bad, "half_geometry_unreadable");
    if (!closeSeconds(job.is[side].start, side ? job.cut : job.was.start) || !closeSeconds(job.is[side].end, side ? job.was.end : job.cut)) return stop(bad, "half_edges_differ");
    if (!descriptor(part, b) || !rd(job.content, &a, sizeof(a)) || !pg::sameDomain(a, b)) return stop(bad, "half_time_domain_differs");
    const double base = place(g.start, job.is[side].start) - g.offset;
    if (const char* why = events(part, base, out, job.halfCount[side])) return stop(bad, why);
    if (!used.room(job.halfCount[side])) return stop(host16_rows::kNoMemory);
    return sp::matches(out, job.halfCount[side], want[side], side ? job.planned.right : job.planned.left, used, job.cutUnits, job.prefControllers, ofSource, job.extra[side]) || stop(bad, side ? "right_events_differ" : "left_events_differ");
}
static bool dataOf(uintptr_t part, uintptr_t& data) { return rdv(part + mr::kPeData, data) && data; }
static bool alone(uintptr_t data, uintptr_t except) {   // no other Part of the project shows this content
    uintptr_t other = 0; const tr::Snapshot& s = tr::snaps[1];
    for (unsigned i = 1; i < s.count; ++i) {
        const tr::TNode& n = tr::nodeAt(s, i);
        if (n.kind != tr::Kind::Element || n.cls < 0 || ttp::kElementClasses[n.cls].elem != ttp::Elem::MidiPart || n.obj == except) continue;
        if (!dataOf(n.obj, other) || other == data) return false;
    }
    return true;
}
static bool build(bool split) {
    const uintptr_t make = fixedTarget("g.split.build"), stock = fixedTarget("g.split.stockTest"); if (!make || !stock) return false;
    sp::Predicate p; p.vt = &sp::kPredicateVt; p.noteVt = state.base + sp::rows::kNoteVt; p.stockTest = reinterpret_cast<bool (*)(void*, void*)>(callAddress(stock)); p.stock.vt = state.base + sp::rows::kStockVt; p.split = split;
    void* out[2] = {};
    const bool ok = reinterpret_cast<bool (*)(void*, void*, double, const sp::Predicate*, void**, void**)>(callAddress(make))(
        reinterpret_cast<void*>(job.part), reinterpret_cast<void*>(job.ctx - taf::kCtxIfaceInPrimary), job.cut, &p, &out[0], &out[1]); wcall();
    for (unsigned i = 0; i < 2; ++i) if (out[i]) {
        const uintptr_t at = reinterpret_cast<uintptr_t>(out[i]); ++run.ledger.eventsObtained;
        if (at == job.part || (i && at == job.half[0]) || !mr::isPartEvent(at) || !setter_guard::detached(at)) {
            ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "split_result_is_not_a_new_detached_part"; stop("detached_Split_results_did_not_verify_requested_Note_policy", run.ledger.unreleasableWhy); continue;
        }
        job.half[i] = at; job.ours[i] = true;
    }
    if (job.why || !ok || !job.half[0] || !job.half[1]) return stop("detached_Split_results_did_not_verify_requested_Note_policy", "builder_did_not_return_two_parts");
    uintptr_t from = 0, l = 0, r = 0;
    if (!dataOf(job.part, from) || !dataOf(job.half[0], l) || !dataOf(job.half[1], r) || l == r || l == from || r == from || !alone(l, 0) || !alone(r, 0)) return stop("detached_Split_result_identity_or_data_alias");
    return verify(0, made[0]) && verify(1, made[1]);
}
template <class F> static void phase(const char* name, F&& body) {
    if (job.fault) return;
    auto in = [&] { NativeRegionCacheScope regions; body(); };
    if (H16_GUARD(in, name)) return;
    job.fault = true; state.hostFault = true; latch("w11_part_split", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
}
static void drop() {   // a half that was not added goes back only while it is provably alone
    phase("host16_part_split_release", [] {
        for (unsigned i = 0; i < 2; ++i) if (job.ours[i]) {
            job.ours[i] = false; const uintptr_t typed = job.half[i] + p5::create33::kTypedInPrimary, t = setter_guard::detached(job.half[i]) ? ftarget(p5::kTable, typed, "c.part.releaseInit") : 0;
            if (t) { reinterpret_cast<ReleaseFn>(callAddress(t))(reinterpret_cast<void*>(typed)); wcall(); ++run.ledger.eventsReleased; }
            else { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "detached_part_shared_linked_or_release_gate_refused"; }
        }
        if (job.agg) { const uintptr_t x = job.agg; job.agg = 0; releaseAgg(x); }
        if (job.ctx) { const uintptr_t x = job.ctx; job.ctx = 0; releaseCtx(x); }
    });
    if (!job.fault && !run.ledger.balanced()) keptObject("w11_part_split", run.ledger.unreleasableWhy ? run.ledger.unreleasableWhy : "edit_object_ledger_unbalanced");
}
static bool sameName(const tr::TNode& n, const PartTarget& t) {
    if (!n.nameOk || n.nameTruncated || n.nameLen != t.nameLen) return false;
    for (unsigned i = 0; i < t.nameLen; ++i) if (tr::poolAt(tr::snaps[1], n.nameAt + i) != t.name[i]) return false;
    return true;
}
// The tree as before, except the source gone and its two halves on the same track (15 sameUntargetedTree, namesAndLock).
static const char* treeEffect(const Proj& b, const Proj& a, const PartTarget& t) {
    if (a.count != b.count + 1) return "the_part_count_did_not_grow_by_one";
    unsigned i = 0, seen = 0;
    for (unsigned j = 0; j < a.count; ++j) {
        const PNode& y = a.n[j];
        if (y.obj == job.half[0] || y.obj == job.half[1]) {
            const tr::TNode* n = nodeOfObj(y.obj);
            if (y.parentObj != t.track || !n || (y.flags & kMuteAndLocks) != (job.flags & kMuteAndLocks) || !sameName(*n, t)) return "a_half_has_another_track_name_mute_or_lock";
            ++seen; continue;
        }
        if (i < b.count && b.n[i].obj == t.obj) ++i;
        if (i >= b.count) return "an_unknown_node_appeared";
        const PNode& x = b.n[i++];
        if (x.obj != y.obj || x.parentObj != y.parentObj || x.cls != y.cls || x.kind != y.kind || ((x.flags ^ y.flags) & ~ttp::kSelectedBit) || x.content != y.content || (x.index != y.index && y.parentObj != t.track)) return "another_node_changed";
    }
    return seen == 2 ? nullptr : "a_half_is_not_in_the_tree";
}
static bool sameEvents(uintptr_t part, unsigned side) {   // attached, exactly what was read while detached
    unsigned n = 0; const double base = place(job.halfRaw[side].start, job.is[side].start) - job.halfRaw[side].offset; pg::Raw g{};
    if (!geom16::raw(part, g) || !pg::same(g, job.halfRaw[side]) || events(part, base, again, n) || n != job.halfCount[side]) return false;
    for (unsigned i = 0; i < n; ++i) if (again[i].at != made[side][i].at || again[i].start != made[side][i].start || again[i].end != made[side][i].end || !sp::alike(again[i], made[side][i])) return false;
    return true;
}
static unsigned kinds(unsigned side, bool note) { unsigned n = 0; for (unsigned i = 0; i < job.halfCount[side]; ++i) n += made[side][i].note == note; return n; }

static void emit(FILE* f, const sp::Request& q, const char* error, bool submitted) {   // 15 p0_split::emit
    const PartReceipt& r = rec.r; const bool kept = r.serial == requestIdNow && r.serial, verified = kept && r.verified;
    fprintf(f, "\"ok\":%s,\"submitted\":%s,\"submit_count\":%u,\"queued_commands\":%u,\"effect_verified\":%s,\"native_history_owned\":%s,\"undo_available\":%s,\"receipt_preserved\":%s,\"unowned_submission\":%s,"
               "\"automatic_retry\":false,\"save_called\":false,\"crossing_note_policy\":\"%s\",\"mutation_request_id\":%llu,\"requested_position_seconds\":%.17g,\"after\":",
            jb(verified), jb(submitted), submitted ? 1u : 0u, job.queued, jb(verified), jb(kept && r.applied), jb(kept && r.applied), jb(kept), jb(kept && submitted && !r.applied), q.split ? "split" : "keep_left", requestIdNow, q.seconds);
    if (kept && rec.submitted && r.afterStable && !job.detail) {   // 15 names both halves as soon as they are read back as planned, also when the history entry is not proved
        fprintf(f, "{\"source_removed\":true,\"crossing_note_count\":%u", job.planned.crossings);
        for (unsigned s = 0; s < 2; ++s)
            fprintf(f, ",\"%s\":{\"part_id\":\"%llx\",\"start_seconds\":%.17g,\"end_seconds\":%.17g,\"stored_note_count\":%u,\"stored_controller_count\":%u}", s ? "right" : "left",
                    static_cast<unsigned long long>(job.half[s] + ttp::kGeneric), job.is[s].start, job.is[s].end, kinds(s, true), kinds(s, false));
        fprintf(f, "},\"left_Part_id\":\"%llx\",\"right_Part_id\":\"%llx\",\"accepted_position_seconds\":%.17g,\"controllers_split_at_cut\":%s,\"controller_mute_verified\":true",
                static_cast<unsigned long long>(job.half[0] + ttp::kGeneric), static_cast<unsigned long long>(job.half[1] + ttp::kGeneric), job.cut, jb(job.extra[0] || job.extra[1]));
    } else fputs("null", f);
    // The scoped receipt captured the resolved source before Submit. Never echo an unbound request.
    if (kept && rec.submitted && rec.source)
        fprintf(f, ",\"source_Part_id\":\"%llx\",\"expected_root\":\"%llx\"",
                static_cast<unsigned long long>(rec.source + ttp::kGeneric), static_cast<unsigned long long>(r.root));
    fputs(",\"error\":", f); js(f, error); fputs(",\"detail\":", f); js(f, job.detail);
}
static void opSplit(FILE* f, const char* args) {
    if (!sp::splitOpen()) return refuse15(f, sp::kOff, sp::kResolver);
    constexpr const char kArgs[] = "explicit_current_PID_root_Part_position_and_crossing_note_policy_required";
    struct ScopeRows { ~ScopeRows() { source.drop(); again.drop(); used.drop(); for (unsigned s = 0; s < 2; ++s) { want[s].drop(); made[s].drop(); } } } releaseRows;
    sp::Request q; unsigned count = 0; rc::resetInPlace(pj); rc::resetInPlace(job);
    if (!sp::parse(args, q) || !geom16::addTarget(count, q.path, strlen(q.path), q.id, strlen(q.id), pg::Kind::None, q.seconds)) return refuse15(f, kArgs);
    pj.n = 1;
    static Registry g; static TransportMemory t; static History h, hp, h1;
    if (!partScope(f, q.pid, q.root, g, kArgs, "native_mailbox_thread_and_resolved_pending_mutations_required")) return;
    if (!requestIdNow) return refuse15(f, kArgs);
    const uintptr_t root = g.activeRoot; const PartTarget& x = pj.t[0]; gateLogReset(); rc::resetInPlace(run);
    if (!guardedTransportMemory(t, root)) return refuse15(f, "stable_split_preferences_and_readable_transport_required", t.error);
    if (!guardedHistory(h, root)) { if (h.mismatch) latch("w1_history", h.error); return refuse15(f, h.error ? h.error : "native_root_owned_ungrouped_history_required"); }
    if (const char* busy = userBusy(&t, &h, Take::Refuse)) return busy15(f, busy);   // 15 p0_split_policy_operation.inc:121,334: an idle history
    if (!readTree(pNow, root)) return refuse15(f, pNow.error);
    if (const char* bad = resolveAll()) return refuse15(f, "fresh_explicit_Part_path_and_identity_required", bad);
    if (!x.nameOk) return refuse15(f, "MIDI_part_name_not_readable");
    uintptr_t data = 0, attributes = 0; uint64_t attributeHash = 0; int32_t items = 0;
    if (!dataOf(x.obj, data) || !alone(data, x.obj)) return refuse15(f, "shared_source_Part_data_requires_separate_policy");
    if (!rdv(x.obj + ttp::kFlags, job.flags) || (job.flags & kLockBits) || !rdv(x.obj + mr::mf::kEvAttrList, attributes) || mr::captureAttributes(attributes, attributeHash) ||
        (attributes && (!rdv(attributes + mr::mf::kArrCount, items) || items))) return refuse15(f, "concrete_unlocked_Part_without_opaque_attributes_and_exact_parent_required", (job.flags & kLockBits) ? "part_is_locked" : "part_has_attributes");
    if (!preferences(job.prefNotes, job.prefControllers)) return refuse15(f, "stable_split_preferences_and_readable_transport_required");
    if (const char* gate = editGateRefusal()) return refuse15(f, gate, gateResolver(gate));
    mBefore = pNow; job.part = x.obj; const uintptr_t id = x.obj + ttp::kGeneric;
    static pm::Music before; if (const char* why = guardedPartMusic(before, &id, 1, true)) return refuse15(f, "complete_before_split_frame_required", why);
    const unsigned long long callsBefore = state.hostCalls;
    auto stable = [&] {   // 15 stableBefore: project, content, history and transport as they were
        bool a = false, b = false;
        return freshProject(root, ws.scopeEpoch) && readTree(pNow, root) && sameBoundTree312(pNow,mBefore) && musicMatches(before, &id, 1) && beforeEditSubmit(11, t, h, hp) && preferences(a, b) && a == job.prefNotes && b == job.prefControllers;
    };
    auto finish = [&](bool touched) { fputc(',', f); emitLedger(f); fprintf(f, ",\"host_calls_this_request\":%llu,\"undo_route_16\":\"Edit|Undo command (host native)\",", state.hostCalls - callsBefore); emitLevelMembers(f);
                                       fprintf(f, ",\"saved\":false,\"host_verified_on_build\":false,\"project_touched\":%s}", touched ? "true" : "false"); };
    auto fail = [&](const char* why) {   // nothing was submitted
        drop(); wuse(); ++ws.refusals;
        if (!job.fault && !stable()) { rec.r.serial = requestIdNow; rec.r.pid = q.pid; rec.r.root = root; rec.r.epoch = ws.scopeEpoch; rec.r.unknown = true; rec.source = x.obj; }   // 15 stageFailed: the receipt says that something moved
        emit(f, q, why, false); if (job.fault) fputs(",\"state_unknown\":true", f); finish(false);
    };
    phase("host16_part_split_prepare", [&] {
        const uintptr_t gen = x.obj + ttp::kGeneric;
        if (!fbodies(kArrangeTable) || !wbodiesOf(3) || !fgate(kArrangeTable, gen, "a.part.MMidiPartEvent.getStart", true) || !fgate(kArrangeTable, x.track, x.container, false) || !gates()) { stop("exact_native_crossing_note_split_profile_required"); return; }
        job.ctx = acquireContext(root, x.track + ttp::kGeneric);
        if (!job.ctx) { stop("concrete_unlocked_Part_without_opaque_attributes_and_exact_parent_required", run.why); return; }
        if (const char* why = trackContextCheck(job.ctx, x.track, x.container)) { stop("native_Split_track_container_and_context_owner_disagree", why); return; }
        prepare(q);
    });
    if (job.fault || job.why) return fail(job.fault ? "read_chain_guarded_fault_during_host_call" : job.why);
    if (!stable()) return fail("split_target_project_history_or_transport_changed_before_staging");
    uintptr_t tSubmit = 0;
    phase("host16_part_split_build", [&] {
        if (!build(q.split)) return;
        static constexpr const char none[] = "empty_native_mode_zero_aggregate_required";
        if (registryCheck(false, false) || !(job.agg = acquireAggregate())) { stop(none, run.why); return; }
        const uintptr_t tMode = wtarget(job.agg, "w.agg.setMode"), tAdd = wtarget(job.agg, "w.agg.add"), tRemove = wtarget(job.agg, "w.agg.remove"); tSubmit = wtarget(job.agg, "w.agg.submit");
        void* const agg = reinterpret_cast<void*>(job.agg);
        if (!tMode || !tAdd || !tRemove || !tSubmit) { stop(none, "edit_aggregate_call_gate_refused"); return; }
        const int32_t mode = reinterpret_cast<ModeFn>(callAddress(tMode))(agg, 0); wcall();
        if (mode != 0 || !modeIsZero(job.agg)) { stop(none); return; }
        for (unsigned i = 0; i < 2; ++i) {
            if (!projectIsActiveRoot(root) || !setter_guard::allowed(job.half[i], job.ctx, 0, setter_guard::Fresh{job.half[i], job.agg})) { stop("native_Split_project_or_history_changed_before_Submit"); return; }
            const int32_t r = reinterpret_cast<AddRemoveFn>(callAddress(tAdd))(agg, reinterpret_cast<void*>(job.ctx), reinterpret_cast<void*>(job.half[i])); wcall();
            if (r != 0) { stop("native_Split_detached_Add_refused"); return; }
            job.ours[i] = false; ++run.ledger.eventsAdded; ++job.queued;   // the edit object owns it now, submitted or dropped
        }
        const int32_t r = reinterpret_cast<AddRemoveFn>(callAddress(tRemove))(agg, reinterpret_cast<void*>(job.ctx), reinterpret_cast<void*>(id)); wcall();
        if (r != 0) { stop("native_Split_source_Remove_refused"); return; }
        ++job.queued;
    });
    if (job.fault || job.why) return fail(job.fault ? "read_chain_guarded_fault_during_host_call" : job.why);
    if (!stable()) return fail("native_Split_project_or_history_changed_before_Submit");

    rc::resetInPlace(rec); PartReceipt& r = rec.r;
    r.serial = requestIdNow; r.pid = q.pid; r.root = root; r.epoch = ws.scopeEpoch; r.history = h.history; r.previousEntry = h.top.entry; r.previousNode = h.top.node; r.beforeToken = mBefore.token; treeBefore = mBefore; r.musicBefore = before; r.unknown = true;
    partLabel(r.label, L"Codex16 crossing Note Split ", requestIdNow);
    rec.source = x.obj; rec.half[0] = job.half[0]; rec.half[1] = job.half[1]; r.n = 2; r.ids[0] = job.half[0] + ttp::kGeneric; r.ids[1] = job.half[1] + ttp::kGeneric;
    phase("host16_part_split_submit", [&] {
        if (!modeIsZero(job.agg) || !granted(11) || !projectIsActiveRoot(root)) return;
        rec.submitted = true; ++ws.editsSubmitted; ++acount.submitted; wcall();
        reinterpret_cast<SubmitFn>(callAddress(tSubmit))(reinterpret_cast<void*>(job.agg), reinterpret_cast<void*>(root), r.label);
    });
    if (!rec.submitted) { rc::resetInPlace(rec); return fail("native_Split_project_or_history_changed_before_Submit"); }
    if (job.fault) { emit(f, q, "read_chain_guarded_fault_during_host_call", true); fputs(",\"state_unknown\":true", f); return finish(true); }
    const bool hOk = readSubmittedHistory(11, t, h, h1);
    r.applied = hOk && oneNewStep(h, h1) && fullLabel(h1.top) && sameLabel(h1.top, r.label); r.unknown = !r.applied;
    if (r.applied) { r.entry = h1.top.entry; r.node = h1.top.node; }
    const char* effect = freshProject(root, ws.scopeEpoch) && readTree(pNow, root) ? nullptr : "after_state_unreadable"; const bool read = !effect;
    if (read) { r.afterToken = pNow.token; treeAfter = pNow; effect = treeEffect(mBefore, pNow, x); }
    const char* musicWhy = read ? guardedPartMusic(r.musicAfter, r.ids, 2, true) : nullptr;
    r.afterStable = read && !musicWhy;
    if (!effect) effect = musicWhy;
    if (!effect && (r.musicAfter.siblingCount != before.siblingCount || r.musicAfter.siblings.h != before.siblings.h)) effect = "another_midi_part_changed";
    phase("host16_part_split_readback", [&] { if (!effect && !(sameEvents(job.half[0], 0) && sameEvents(job.half[1], 1))) effect = "a_half_changed_after_the_submit"; });
    drop();
    r.verified = r.applied && r.afterStable && !effect && !job.fault; job.detail = effect;
    fold16::confirmSubmit222(h, h1, r.label, r.verified);
    if (r.verified) { ++acount.verified; noteOwned(h1); }
    wuse(); emit(f, q, r.verified ? nullptr : "submitted_Split_history_or_independent_effect_unverified", true);
    fputs(",\"label\":", f); jw(f, r.label); finish(true);
}

// ── inspect / undo / retain / reconcile ──
struct Subject { const History* before; uint64_t serial; };
static bool stillCurrent(uintptr_t root, const void* context) {
    const auto& s = *static_cast<const Subject*>(context); const PartReceipt& r = rec.r;
    return s.serial && r.serial == s.serial && r.root == root && r.applied && receiptHistoryTop(r, *s.before) && readTree(pNow, root) && sameIgnoringSelection(treeAfter, pNow) && musicMatches(r.musicAfter, r.ids, 2);
}
enum class Control : uint8_t { Inspect, Undo, Retain, Reconcile };
static void opControl(FILE* f, const char* args, Control what) {
    unsigned pid = 0; unsigned long long root = 0, request = 0; PartReceipt& r = rec.r;
    if (!sp::parseControl(args, pid, root, request) || pid != GetCurrentProcessId() || !r.serial || r.serial != request || r.root != static_cast<uintptr_t>(root)) return refuse15(f, "current_PID_exact_split_root_and_original_request_required");
    static Registry g; static History h, h1; static TransportMemory t;
    const bool active = guardedRegistry(g) && g.activeRoot == r.root;   // as 15: the project of the receipt is active; whether another one was in between does not matter
    const bool top = active && guardedHistory(h, r.root) && receiptHistoryTop(r, h);
    if (what == Control::Reconcile) {   // releases the receipt of a result the other controls cannot settle; calls nothing
        if (r.verified && r.applied && !r.undoAttempted && top) return refuse15(f, "verified_split_receipt_use_scoped_undo_or_retain");
        const bool submitted = rec.submitted; rc::resetInPlace(rec); ++acount.released;
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"original_submit_called\":%s,\"history_command_called\":false,\"project_content_changed\":false,\"replay_authorized\":false,\"saved\":false,\"host_calls_this_request\":0}", jb(submitted)); return;
    }
    if (!active) return refuse15(f, "expected_active_split_root_mismatch_no_receipt_control");
    if (what == Control::Inspect) {
        fprintf(f, "\"ok\":true,\"applied\":%s,\"redo\":false,\"unowned_submission\":%s,\"verified\":%s,\"receipt_preserved\":true,\"automatic_retry\":false,\"host_calls_this_request\":0}", jb(r.applied), jb(r.unknown), jb(r.verified)); return;
    }
    if (what == Control::Retain) {
        if (!r.applied || !r.verified || r.undoAttempted) return refuse15(f, "no_verified_part_split_state_to_retain");
        if (!top) return refuse15(f, "part_split_state_changed_before_retain");
        rc::resetInPlace(rec); ++acount.released;
        fputs("\"ok\":true,\"retained_state\":\"applied\",\"receipt_released\":true,\"retained_state_basis\":\"last_verified_owned_operation\",\"current_content_rechecked\":false,\"saved\":false,\"project_content_changed\":false,\"history_command_called\":false,\"host_calls_this_request\":0}", f); return;
    }
    if (!needLevel(f, 11)) return;
    if (!r.applied || r.undoAttempted) return refuse15(f, "no_owned_part_split_undo_receipt");
    if (const char* refusal = hostCallRefusal()) return refuse15(f, refusal);
    if (!top) return refuse15(f, "owned_part_split_not_current_undo_top");
    if (r.afterStable && (!readTree(pNow, r.root) || !sameIgnoringSelection(treeAfter, pNow) || !musicMatches(r.musicAfter, r.ids, 2))) return refuse15(f, "part_split_part_changed_since_receipt");
    if (!guardedTransportMemory(t, r.root)) return refuse15(f, t.error ? t.error : "transport_memory_unavailable");
    if (const char* busy = userBusy(&t, &h, Take::Refuse)) return busy15(f, busy);   // 15 p0_split_policy_operation.inc:121,334: an idle history
    gateLogReset(); const unsigned long long callsBefore = state.hostCalls; static CmdRun c; bool faulted = false;
    const Subject evidence{&h, r.serial}; const CommandSubject subject{stillCurrent, &evidence, "part_split_part_changed_since_receipt"};
    undoTop16(c, faulted, h, t, pNow.token, &subject, nullptr); r.undoAttempted = c.attempted;
    const uintptr_t id = rec.source + ttp::kGeneric;
    const bool back = !faulted && c.executed && readSubmittedHistory(11, t, h, h1) && h1.top.entry == r.previousEntry && h1.top.node == r.previousNode && h1.redo.entry == r.entry && sameLabel(h1.redo, r.label);
    const bool restored = back && readTree(pNow, r.root) && sameIgnoringSelection(treeBefore, pNow) && musicMatches(r.musicBefore, &id, 1);
    if (restored) { ++acount.undone; if (granted(11)) prove(ws.stepRung[11], g.activeRoot); if (Owned* o = ownedEntry(h, h.top)) o->undoWitness = h1.token; }
    wuse();
    if (!restored) { fputs("\"error\":", f); js(f, faulted ? "read_chain_guarded_fault_during_host_call" : c.why ? c.why : c.attempted ? "undo_result_is_not_the_state_before_the_split" : "owned_part_Undo_not_dispatched"); fputc(',', f); }
    fprintf(f, "\"ok\":%s,\"undo_called\":%s,\"restored_before_snapshot\":%s,\"redo_available\":false,\"receipt_preserved\":%s,\"undo_route\":\"Edit|Undo command (host native)\",\"host_calls_this_request\":%llu,", jb(restored), jb(c.attempted), jb(restored), jb(!restored), state.hostCalls - callsBefore);
    emitLevelMembers(f); fprintf(f, ",\"result_unknown\":%s,\"project_touched\":%s}", jb(c.attempted && !restored), jb(c.attempted));
    if (restored) rc::resetInPlace(rec);
}
static bool dispatch(FILE* f, const char* op, size_t n) {
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    if (is("split_midi_part")) { if (needLevel(f, 11)) opSplit(f, argsOf(op)); return true; }
    if (is("inspect_midi_part_split_receipt")) { opControl(f, argsOf(op), Control::Inspect); return true; }
    if (is("undo_midi_part_split")) { opControl(f, argsOf(op), Control::Undo); return true; }
    if (is("retain_midi_part_split")) { opControl(f, argsOf(op), Control::Retain); return true; }
    if (is("reconcile_midi_part_split")) { opControl(f, argsOf(op), Control::Reconcile); return true; }
    return false;
}
}  // namespace split16
