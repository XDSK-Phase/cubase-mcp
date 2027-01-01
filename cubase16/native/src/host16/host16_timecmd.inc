// fable-timecmd (2026-12-24): tempo, time signature and menu commands on 16. Inside namespace host16_read_chain::wr. NOT host-verified.
// Wire, replies, error names, receipts: 15 p0_tempo_operations.inc, p0_tempo_track_operations.inc, p0_time_signature_operations.inc, command_dispatch.inc,
// expanded_operations.inc:30-66. The edit objects are those of host16_track_lifecycle.inc (one mode 0 aggregate, one Submit, one native step).
// Differences from 15: the node's own setters queue the bpm / curve command (its command constructors are inlined or below the bar on 16);
// Add / Remove of the aggregate queue the membership commands; Undo is the Edit|Undo command, as for every edit on 16.
namespace fold16 {
struct Top { bool have = false; uintptr_t root = 0, history = 0, node = 0, entry = 0; bool inputKnown = false; DWORD input = 0; uint64_t previous = 0; uintptr_t redo = 0; bool dedicated = false, command = false; };
static void topBefore(Top&, bool = false);
static const char* finishStrum204(const Top&, uintptr_t, uint64_t, bool, uintptr_t&);
}
namespace tcmd {
namespace tq = host16_timecmd; namespace pf = host16::timecmd_profile; namespace tp = host16_timebase_profile; namespace tb = host16_timebase;
static const GateTable kTable = {pf::kSlots, pf::kSlotCount, nullptr, 0};
static uintptr_t fixedTarget(const char* id) {
    const auto* row = host16::fixed::find(pf::kFixed, id);
    const auto r = host16::fixed::check(state.base, row, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{});
    if (r.ok) return state.base + row->rva;
    if (!gateLog.id) { gateLog.id = id; gateLog.why = r.why; }
    return 0;
}
static bool imageRow(const char* id) { return twImageGate(*fentry(kTable, id)); }

// ── the shared course of an edit ──
static void refuse(FILE* f, const char* why) {   // 15's refusal, with the true number of calls when something was staged before it
    ++ws.refusals; fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":", f); js(f, why);
    if (lr.why) { fputs(",\"detail\":", f); js(f, lr.why); }
    if (gateLog.id) { fputs(",\"gate\":", f); emitGateLog(f, true); }
    lifeTail(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
}
// The Lab's shared wait (PARADIGM 14). Recording: tempo and time signature edits refuse while a take holds the history group open, with the
// error of 15 (p0_tempo_operations.inc:290, p0_tempo_track_operations.inc:151, p0_time_signature_operations.inc:431, bridge-edit-ambient.hpp:294);
// recording without an open group refuses nothing. Commands have no gate of this kind, as 15.
static const char* yield() { return userBusy(nullptr, nullptr); }
static bool sameHistoryTop() { return freshProject(ls.g.activeRoot, ws.scopeEpoch) && guardedHistory(ls.hp, ls.g.activeRoot) && !ls.hp.busy && ls.hp.token == ls.h0.token; }
static bool peers();
static bool begin(FILE* f, unsigned pid, unsigned long long root, const char* arguments, const char* pending, const char* project, const char* idle) {
    lifeStart(); gateLogReset();
    if (pid != GetCurrentProcessId() || !requestIdNow) return refuse(f, arguments), false;
    if (peers()) return refuse(f, pending), false;
    if (const char* why = hostCallRefusal()) return refuse(f, why), false;
    if (!guardedRegistry(ls.g) || !ls.g.activeRoot || ls.g.activeRoot != static_cast<uintptr_t>(root)) { if (ls.g.identityMismatch) latch("4_registry", ls.g.error); return refuse(f, project), false; }
    if (!guardedHistory(ls.h0, ls.g.activeRoot)) {
        if (ls.h0.mismatch) latch("w1_history", ls.h0.error);
        if (ls.h0.error && !strcmp(ls.h0.error, "history_changed_during_read")) return busy15(f, ls.h0.error), false;
        return refuse(f, idle), false;
    }
    if (ls.h0.busy) return refuse(f, idle), false;
    if (const char* busy = yield()) return busy15(f, busy), false;
    return true;
}
static uintptr_t ownerContext(uintptr_t owner, uintptr_t collection) {   // MAP section 2, steps 2 and 3
    const uintptr_t root = acquireContext(ls.g.activeRoot, 0); if (!root) return 0;
    lifeContexts().emplace_back(ls.g.activeRoot, root);
    const uintptr_t t = ftarget(kTable, root, "tc.ctx.for_event"); if (!t) return 0;
    const uintptr_t ctx = reinterpret_cast<uintptr_t>(reinterpret_cast<ContextFn>(callAddress(t))(reinterpret_cast<void*>(root), reinterpret_cast<void*>(owner + 0x20))); wcall();
    if (!ctx) return 0;
    ++run.ledger.ctxObtained; uintptr_t vt = 0, event = 0, list = 0;
    if (!rdv(ctx, vt) || vt != state.base + wf::kEditCtxVtRva) { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "context_of_a_foreign_class_not_released"; return 0; }
    lifeContexts().emplace_back(owner, ctx);
    return rdv(ctx - 0xe0 + 0x28, event) && event == owner && rdv(ctx - 0xe0 + 0x30, list) && list == collection ? ctx : 0;
}
static bool queued() { uintptr_t macro = 0; return modeIsZero(lr.agg) && rdv(lr.agg + wf::kAggMacro, macro) && macro; }
static bool emptyAggregate() { uintptr_t macro = 1; return rdv(lr.agg + wf::kAggMacro, macro) && !macro; }
static uintptr_t hostNew(size_t bytes) { const uintptr_t t = fixedTarget("tc.alloc"); if (!t) return 0; const auto p = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(size_t)>(callAddress(t))(bytes)); wcall(); return p; }
static bool append(uintptr_t command) {   // takes our reference
    const uintptr_t t = fixedTarget("tc.agg.append"); if (!t) return false;
    reinterpret_cast<void (*)(void*, void*)>(callAddress(t))(reinterpret_cast<void*>(lr.agg - wf::kAggPrimaryInIface), reinterpret_cast<void*>(command)); wcall(); return queued();
}
static bool addEvent(uintptr_t ctx, uintptr_t event, const char* release) {   // the insert command owns the event once Add took it, else it is released
    ++run.ledger.eventsObtained; const uintptr_t t = wtarget(lr.agg, "w.agg.add");
    if (t) { lr.last = reinterpret_cast<AddRemoveFn>(callAddress(t))(reinterpret_cast<void*>(lr.agg), reinterpret_cast<void*>(ctx), reinterpret_cast<void*>(event)); wcall(); }
    if (t && !lr.last) { ++run.ledger.eventsAdded; return queued(); }
    if (const uintptr_t r = ftarget(kTable, event, release)) { reinterpret_cast<ReleaseFn>(callAddress(r))(reinterpret_cast<void*>(event)); wcall(); ++run.ledger.eventsReleased; }
    else { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "detached_event_release_gate_refused"; }
    return false;
}
static bool removeEvent(uintptr_t ctx, uintptr_t event) {
    const uintptr_t t = wtarget(lr.agg, "w.agg.remove"); if (!t) return false;
    lr.last = reinterpret_cast<AddRemoveFn>(callAddress(t))(reinterpret_cast<void*>(lr.agg), reinterpret_cast<void*>(ctx), reinterpret_cast<void*>(event + 0x20)); wcall(); return !lr.last && queued();
}
struct Owner { unsigned pid = 0; uintptr_t root = 0; unsigned long long request = 0; uintptr_t history = 0, entry = 0, node = 0, previousEntry = 0, previousNode = 0; wchar_t label[96] = {}; };
static void claim(Owner& o, unsigned pid) { o.pid = pid; o.root = ls.g.activeRoot; o.request = requestIdNow; o.history = ls.h0.history; o.previousEntry = ls.h0.top.entry; o.previousNode = ls.h0.top.node; }
static bool ourTop(const History& h, const Owner& o) { return h.ok && !h.busy && h.history == o.history && h.top.entry && h.top.entry != o.previousEntry && fullLabel(h.top) && sameLabel(h.top, o.label); }
static bool takeEntry(Owner& o) {   // after Submit
    if (!freshProject(o.root, ws.scopeEpoch) || !guardedHistory(ls.h1, o.root) || !ourTop(ls.h1, o)) return false;
    o.entry = ls.h1.top.entry; o.node = ls.h1.top.node; return true;
}
static bool stillTop(const Owner& o) { return o.entry && guardedHistory(ls.h0, o.root) && ourTop(ls.h0, o) && ls.h0.top.entry == o.entry && ls.h0.top.node == o.node; }
static void emitOwner(FILE* f, const Owner& o) {
    fprintf(f, "{\"project_root\":\"%llx\",\"history\":\"%llx\",\"entry\":\"%llx\",\"label\":", static_cast<unsigned long long>(o.root), static_cast<unsigned long long>(o.history), static_cast<unsigned long long>(o.entry));
    jw(f, o.label); fputc('}', f);
}
static bool activeNow(uintptr_t root) { return guardedRegistry(ls.g) && ls.g.activeRoot == root; }
static bool undoOwn(FILE* f, const Owner& o, const CommandSubject& subject, CmdRun& r) {   // false = faulted and answered
    static TransportMemory t; if (!guardedTransportMemory(t, o.root)) { rc::resetInPlace(r); r.why = "transport_memory_unavailable"; return true; }
    bool faulted = false; undoTop16(r, faulted, ls.h0, t, 0, &subject); if (faulted) lifeUndoFault(f, "tc_undo", r); return !faulted;
}
static bool undoMoved(const Owner& o, CmdRun& r) {
    return r.executed && guardedHistory(ls.h1, o.root) && confirmMove(r, ls.h0, ls.h1, true, true) && ls.h1.top.entry == o.previousEntry && ls.h1.top.node == o.previousNode && ls.h1.redo.entry == o.entry;
}

// ── tempo ──
struct TNode { uintptr_t at = 0; uint32_t spbBits = 0, other = 0, flags = 0; float spb = 0; double tick = 0; int type = 0; uint64_t cached = 0; unsigned char raw[28] = {}; };
struct Tempo { bool ok = false, seconds = false; uintptr_t owner = 0, collection = 0; unsigned char fixed = 0; float bpm = 0; std::vector<TNode> n; };
static bool readTempo(Tempo& s) {
    s = Tempo{}; tbr::readTimeBase(ls.g.activeRoot); const auto& t = tbr::tempo; if (!t.ownerOk || !t.nodesOk || !t.snap || !std::isfinite(t.bpm)) return false;
    const auto& w = *t.snap; s.owner = w.track; s.collection = w.node; s.bpm = t.bpm; s.seconds = t.secondsOk; if (!rdv(w.track + tp::kFixedFlagInTrack, s.fixed) || s.fixed > 1) return false;
    s.n.resize(t.n);
    for (unsigned i = 0; i < t.n; ++i) {
        TNode& x = s.n[i]; const unsigned char* b = w.win[i]; x.at = w.ev[i]; x.spb = t.ev[i].spq; x.tick = t.ev[i].tick; x.type = t.ev[i].type; x.cached = t.cachedBits[i];
        x.spbBits = tbr::word<uint32_t>(b, tp::kEvSpq); x.other = tbr::word<uint32_t>(b, tp::kEvSpq + 4); x.flags = tbr::word<uint32_t>(b, pf::kFlags); memcpy(x.raw, b + tp::kEvSpq, sizeof(x.raw));
    }
    return s.ok = true;
}
static bool takeTempo(Tempo& s) { auto body = [&] { NativeRegionCacheScope regions; if (!readTempo(s)) s.ok = false; }; if (!H16_GUARD(body, "tc_tempo_read")) { tbr::markFault(); s = Tempo{}; } return s.ok; }
static void emitTempo(FILE* f, const Tempo& s) {   // 15 emitSnapshot + emitTempoNativeFrame
    fprintf(f, "{\"mode\":\"%s\",\"fixed_bpm\":%.9g,\"tempo_map\":{\"schema\":\"tempo_native_snapshot_v2\",\"complete\":true,\"count\":%zu,\"nodes\":[", s.fixed ? "fixed" : "track", static_cast<double>(s.bpm), s.n.size());
    for (size_t i = 0; i < s.n.size(); ++i) {
        const TNode& x = s.n[i]; double cached = 0; memcpy(&cached, &x.cached, 8);
        fprintf(f, "%s{\"index\":%zu,\"primary\":\"%llx\",\"generic\":\"%llx\",\"payload_valid\":true,\"seconds_per_beat_raw\":", i ? "," : "", i, static_cast<unsigned long long>(x.at), static_cast<unsigned long long>(x.at + 0x20));
        tbr::emitDouble(f, static_cast<double>(x.spb));
        fprintf(f, ",\"spb_storage\":\"ieee754_float32_primary48\",\"spb_bits_hex\":\"%08x\",\"bpm_native_getter_semantics\":%.9g,\"unknown4c_raw_hex\":\"%08x\",\"cached_seconds_raw\":", x.spbBits, static_cast<double>(tb::bpmOf(x.spb)), x.other);
        tbr::emitDouble(f, cached); fputs(",\"position_native_coordinate\":", f); tbr::emitTickNum(f, x.tick); fprintf(f, ",\"curve_type_raw\":%d,\"raw_payload48_to63_hex\":\"", x.type);
        for (unsigned char b : x.raw) fprintf(f, "%02x", b);
        fputs("\"}", f);
    }
    fputs("],\"native_coordinate_unit\":\"ticks_ppq_480\"}}", f);
}
struct Plan { bool fixed = false, changeBpm = false, add = false, remove = false; int node = -1, curve = -1; float bpm = 0; double wide = 0, tick = 0; uintptr_t inserted = 0; };
static bool sameNode(const TNode& a, const TNode& b) { return a.at == b.at && a.tick == b.tick && a.spbBits == b.spbBits && a.type == b.type; }
static bool effect(const Tempo& a, const Tempo& b, const Plan& p = {}) {   // 15 effect + membershipEffect
    if (!a.ok || !b.ok || a.owner != b.owner || a.collection != b.collection || a.fixed != b.fixed || b.bpm != (p.fixed ? p.bpm : a.bpm)) return false;
    const size_t want = a.n.size() + (p.add ? 1 : 0) - (p.remove ? 1 : 0), at = static_cast<size_t>(p.node < 0 ? 0 : p.node); if (b.n.size() != want) return false;
    for (size_t i = 0; i < want; ++i) {
        const TNode& now = b.n[i];
        if (p.add && i == at) { const float s = tq::spb(p.bpm); if (!p.inserted || now.at != p.inserted || now.tick != p.tick || memcmp(&s, &now.spbBits, 4) || now.type != p.curve) return false; continue; }
        TNode old = a.n[p.add ? i - (i > at) : p.remove ? i + (i >= at) : i];
        if ((p.add || p.remove) && old.other != now.other) return false;
        if (!p.add && !p.remove && p.node >= 0 && i == at) { if (p.changeBpm) { const float s = tq::spb(p.bpm); memcpy(&old.spbBits, &s, 4); } if (p.curve >= 0) old.type = p.curve; }
        if (!sameNode(old, now)) return false;
    }
    return true;
}
struct TempoReceipt { bool valid = false, owned = false, verified = false, undoTried = false; Owner o; Plan plan; Tempo before, after; };
static TempoReceipt* tempoReceiptSlot = nullptr;
static TempoReceipt& tempoReceipt() { auto& p = tempoReceiptSlot; if (!p) p = new TempoReceipt(); return *p; }
static int findNode(const Tempo& s, const tq::TempoRequest& q) {   // the globals of the reader belong to the same read
    if (q.seconds && !s.seconds) return -1;
    int found = -1;
    for (size_t i = 0; i < s.n.size(); ++i) { if ((q.seconds ? tbr::toSeconds(s.n[i].tick) : s.n[i].tick) != q.coordinate) continue; if (found >= 0) return -1; found = static_cast<int>(i); }
    return found;
}
static const char* planEdit(const Tempo& s, const tq::TempoRequest& q, tq::Act act, Plan& p) {   // 15 p0_tempo_operations.inc:301-333
    p = Plan{}; p.wide = q.bpm; p.bpm = static_cast<float>(q.bpm); p.fixed = act == tq::Act::Fixed || (act == tq::Act::Set && s.fixed == 1);
    if (p.fixed) { if (s.fixed != 1) return "fixed_tempo_mode_required"; p.changeBpm = s.bpm != p.bpm; return nullptr; }
    if (act == tq::Act::Set && s.n.size() != 1) return "multiple_tempo_nodes_use_edit_tempo_node_with_position";
    p.node = act == tq::Act::Set ? 0 : findNode(s, q); if (p.node < 0) return "unique_existing_tempo_node_required";
    const TNode& x = s.n[static_cast<size_t>(p.node)]; p.changeBpm = q.hasBpm && tq::spb(p.bpm) != x.spb;
    if (p.changeBpm && tq::spb(tb::bpmOf(x.spb)) != x.spb) return "current_tempo_bpm_does_not_roundtrip_for_exact_native_undo";
    if (q.curve != x.type) p.curve = q.curve;
    return nullptr;
}
static const char* planMember(const Tempo& s, const tq::TempoRequest& q, bool add, Plan& p) {   // 15 p0_tempo_track_operations.inc:18-63, 170-194
    p = Plan{};
    for (size_t i = 1; i < s.n.size(); ++i) if (!(s.n[i - 1].tick < s.n[i].tick)) return "strictly_ordered_complete_native_tempo_map_required";
    if (!add) {
        p.node = findNode(s, q); if (p.node < 0) return "unique_existing_tempo_node_required";
        if (!p.node) return "initial_tempo_node_must_be_preserved";
        if (s.n[static_cast<size_t>(p.node)].flags & pf::kInitial) return "ordinary_noninitial_native_tempo_node_required";
        p.remove = true; p.tick = s.n[static_cast<size_t>(p.node)].tick; return nullptr;
    }
    double tick = q.coordinate;
    if (q.seconds) {
        tick = s.seconds ? tbr::toTick(q.coordinate) : NAN; const double back = std::isfinite(tick) ? tbr::toSeconds(tick) : NAN;
        if (!std::isfinite(back) || std::fabs(back - q.coordinate) > 1e-10 * (std::max)(1.0, std::fabs(q.coordinate))) return "tempo_insertion_coordinate_does_not_roundtrip_on_current_map";
    }
    if (tick <= s.n[0].tick) return "insert_tempo_node_after_initial_anchor";
    if (s.n.size() >= tp::kMaxTempoEvents) return "complete_tempo_reader_capacity_reached";
    p.node = static_cast<int>(s.n.size());
    for (size_t i = 0; i < s.n.size(); ++i) { if (std::fabs(s.n[i].tick - tick) < 0.0001) return "tempo_node_already_exists_at_requested_position"; if (p.node == static_cast<int>(s.n.size()) && s.n[i].tick > tick) p.node = static_cast<int>(i); }
    p.add = true; p.changeBpm = true; p.tick = tick; p.wide = q.bpm; p.bpm = static_cast<float>(q.bpm); p.curve = q.curve; return nullptr;
}
static bool stageFixed(const Tempo& s, const Plan& p) {   // blank command of the host's own factory; owner + reference and bpm filled in as 0x2770040 does
    const uintptr_t make = fixedTarget("tc.tempo.fixed_factory"); if (!make) return false;
    uintptr_t vt = 0, addRef = 0, held = 1; if (!rdv(s.owner, vt) || vt != state.base + tp::kTempoTrackVt0 || !rdv(vt + 8, addRef) || rc::imageClass(state.report.image, addRef) != rc::AddressClass::ImageCode) return false;
    const uintptr_t c = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)()>(callAddress(make))()); wcall(); if (!c || !rdv(c + pf::kFixedOwner, held) || held) return lifeFail("stage", "fixed_tempo_command_not_blank");
    reinterpret_cast<ReleaseFn>(callAddress(addRef))(reinterpret_cast<void*>(s.owner)); wcall();
    memcpy(reinterpret_cast<void*>(c + pf::kFixedOwner), &s.owner, 8); memcpy(reinterpret_cast<void*>(c + pf::kFixedBpm), &p.wide, 8); return append(c);
}
static bool stageTempo(const Tempo& s, Plan& p) {
    if (p.fixed) return stageFixed(s, p);
    const uintptr_t ctx = ownerContext(s.owner, s.collection); if (!ctx) return lifeFail("context", "tempo_owner_context_differs");
    if (p.remove) return removeEvent(ctx, s.n[static_cast<size_t>(p.node)].at);
    if (p.add) {
        const uintptr_t make = fixedTarget("tc.tempo.event_ctor"), m = make ? hostNew(pf::kTempoEventBytes) : 0; if (!m) return false;
        const uintptr_t e = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(void*, double, float, int)>(callAddress(make))(reinterpret_cast<void*>(m), p.tick, p.bpm, p.curve)); wcall();
        uintptr_t v0 = 0, v1 = 0, v2 = 0; double tick = 0; float spq = 0; int type = -1;
        if (e != m || !rdv(e, v0) || v0 != state.base + tp::kTempoEventVt0 || !rdv(e + 0x20, v1) || v1 != state.base + tp::kTempoEventVt20 || !rdv(e + 0x40, v2) || v2 != state.base + tp::kTempoEventVt40 ||
            !rdv(e + tp::kEvTick, tick) || tick != p.tick || !rdv(e + tp::kEvSpq, spq) || spq != tq::spb(p.bpm) || !rdv(e + tp::kEvType, type) || type != p.curve) return lifeFail("stage", "new_tempo_event_differs(not released: its identity is unproven)");
        p.inserted = e; return addEvent(ctx, e, "tc.tempo.event_release");
    }
    const uintptr_t typed = s.n[static_cast<size_t>(p.node)].at + 0x40;   // the edit is never null here: with null the setters write at once, without history
    if (p.changeBpm) { const uintptr_t t = ftarget(kTable, typed, "tc.tempo.set_bpm"); if (!t) return false; reinterpret_cast<void (*)(void*, void*, float, void*)>(callAddress(t))(reinterpret_cast<void*>(typed), reinterpret_cast<void*>(ctx), p.bpm, reinterpret_cast<void*>(lr.agg)); wcall(); if (!queued()) return false; }
    if (p.curve >= 0) { const uintptr_t t = ftarget(kTable, typed, "tc.tempo.set_type"); if (!t) return false; reinterpret_cast<void (*)(void*, void*, int, void*)>(callAddress(t))(reinterpret_cast<void*>(typed), reinterpret_cast<void*>(ctx), p.curve, reinterpret_cast<void*>(lr.agg)); wcall(); if (!queued()) return false; }
    return true;
}
static bool tempoStillThere(uintptr_t, const void* want) { static Tempo now; return readTempo(now) && effect(*static_cast<const Tempo*>(want), now); }
static void editTempo(FILE* f, const char* args, tq::Act act) {
    if (!needLevel(f, 12)) return;
    const bool member = act == tq::Act::AddNode || act == tq::Act::DeleteNode; tq::TempoRequest q; static Tempo before, now; Plan p;
    const char* bad = member ? "current_PID_root_and_valid_tempo_membership_arguments_required" : "fresh_PID_root_and_valid_tempo_arguments_required";
    if (!tq::parseTempo(args, act, q)) { lifeStart(); gateLogReset(); return refuse(f, bad); }
    if (!begin(f, q.pid, q.root, bad, "finish_pending_receipts_before_tempo_edit", "fresh_project_tempo_owner_required", member ? "idle_supported_native_history_required" : "typed_idle_project_history_required")) return;
    if (!takeTempo(before)) { lr.why = tbr::tempo.why ? tbr::tempo.why : tbr::tempo.nodesWhy; return refuse(f, member ? "strictly_ordered_complete_native_tempo_map_required" : "complete_project_tempo_map_required"); }
    const char* why = nullptr; auto plan = [&] { why = member ? planMember(before, q, act == tq::Act::AddNode, p) : planEdit(before, q, act, p); };
    if (!H16_GUARD(plan, "tc_tempo_plan")) return refuse(f, "complete_project_tempo_map_required");
    if (why) return refuse(f, why);
    if (!takeTempo(now) || !effect(before, now) || !sameHistoryTop()) return refuse(f, "tempo_owner_payload_or_history_changed_before_staging");
    if (!member && !p.changeBpm && p.curve < 0) {
        wuse(); fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"no_op\":true,\"after\":", f); emitTempo(f, now); lifeTail(f); fputs(",\"project_touched\":false}", f); return;
    }
    const char* failed = member ? "tempo_membership_command_queue_or_precommit_guard_failed" : "tempo_native_stage_or_precommit_verification_failed";
    auto stage = [&] {
        NativeRegionCacheScope regions;
        if (!wbodiesOf(3) || !lifeAggregate() || !emptyAggregate()) { lr.error = member ? "supported_mode_zero_edit_aggregate_required" : "mode_zero_aggregate_required"; return; }
        if (!stageTempo(before, p)) lr.error = member && lr.error && !strcmp(lr.error, "context") ? "typed_tempo_owner_and_collection_context_required" : failed;
    };
    if (!H16_GUARD(stage, "tc_tempo_stage")) return lifeFault(f, "tc_tempo");
    if (!lr.error && (!takeTempo(now) || !effect(before, now) || !sameHistoryTop())) { lr.error = failed; lr.why = "the tempo map or the history changed while the edit was prepared"; }
    if (!lr.error) if (const char* busy = yield()) { lr.error = failed; lr.why = busy; }
    TempoReceipt& r = tempoReceipt();
    if (!lr.error) { r = TempoReceipt{}; r.valid = true; r.plan = p; r.before = before; claim(r.o, q.pid); swprintf_s(r.o.label, L"Codex tempo edit %u %llu", q.pid, requestIdNow); }
    if (!lifeSubmit(r.o.label)) return lifeFault(f, "tc_tempo");
    lifeBalance("tc_tempo"); wuse();
    if (!lr.submitted) { r = TempoReceipt{}; return refuse(f, lr.error); }
    const bool read = takeTempo(now); r.owned = takeEntry(r.o); const bool good = read && effect(before, now, p); r.verified = r.owned && good; if (read) r.after = now;
    if (r.verified) noteOwned(ls.h1);
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"native_aggregate_submitted\":true,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_readback\":%s,", jb(r.verified), jb(r.owned), jb(member ? r.verified : good), jb(read));
    if (member) fprintf(f, "\"result_unknown\":%s,", jb(!r.verified));
    fprintf(f, "\"undo_available\":%s,\"retain_available\":%s,", jb(r.owned && read), jb(r.verified));
    if (member) fprintf(f, "\"requires_foreground_ui\":false,\"semantic_action\":\"%s\",\"expected_root\":\"%llx\",\"mutation_request_id\":\"%llu\",\"resolved_project_tick\":%.17g,\"input_position_basis\":\"%s\",\"before\":", p.add ? "add" : "delete",
                        q.root, r.o.request, p.tick, q.seconds ? "seconds_on_pre_edit_tempo_map" : "project_tick");
    else fprintf(f, "\"expected_root\":\"%llx\",\"mutation_request_id\":\"%llu\",\"requires_foreground_ui\":false,\"before_bpm\":%.9g,\"before\":", q.root, r.o.request, static_cast<double>(p.fixed ? before.bpm : tb::bpmOf(before.n[static_cast<size_t>(p.node)].spb)));
    emitTempo(f, r.before); fputs(",\"after\":", f); if (read) emitTempo(f, r.after); else fputs("null", f);
    fputs(",\"error\":", f); js(f, r.verified ? nullptr : member ? "tempo_membership_submit_effect_or_history_unverified" : "tempo_submit_effect_or_history_unverified");
    lifeTail(f); fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f);
}
static void tempoControl(FILE* f, const char* args, MoveFinish what) {
    if (what == MoveFinish::Undo && !needLevel(f, 12)) return;
    lifeStart(); gateLogReset(); TempoReceipt& r = tempoReceipt(); unsigned pid = 0; unsigned long long root = 0, id = 0; const bool ack = what == MoveFinish::Acknowledge;
    const bool parsed = twc::parseControl(args, pid, root, id, ack) && pid == GetCurrentProcessId(), ours = parsed && r.valid && r.o.request == id && r.o.pid == pid && r.o.root == static_cast<uintptr_t>(root);
    if (ack ? !ours || (r.verified && !r.undoTried) || !activeNow(r.o.root) : !parsed) return refuse(f, ack ? "explicit_acknowledgment_and_matching_unresolved_tempo_receipt_required" : "explicit_PID_root_and_tempo_mutation_request_required");
    static Tempo now, again;
    if (ack) {
        const bool stable = takeTempo(now) && takeTempo(again) && effect(now, again); if (!activeNow(r.o.root)) return refuse(f, "tempo_receipt_project_changed_during_acknowledgment");
        const char* is = !stable ? "unknown" : effect(r.before, now) ? "before_matches" : effect(r.before, now, r.plan) ? "requested_tempo_matches" : "different";
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"unknown_effect_acknowledged\":true,\"project_content_changed\":false,\"history_command_called\":false,\"current_frame_state\":\"%s\",\"mutation_request_id\":\"%llu\",\"current\":", is, id);
        if (stable) emitTempo(f, now); else fputs("null", f);
        fputs(",\"host_calls_this_request\":0}", f); r = TempoReceipt{}; return;
    }
    if (!ours || !r.owned || r.undoTried) return refuse(f, "matching_owned_tempo_receipt_required");
    if (!activeNow(r.o.root)) return refuse(f, "tempo_receipt_project_is_no_longer_active");
    if (what == MoveFinish::Retain) {
        if (!r.verified) return refuse(f, "verified_tempo_effect_required_for_retain");
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"project_content_changed\":false,\"history_command_called\":false,\"mutation_request_id\":\"%llu\",\"undo_owner\":", id); emitOwner(f, r.o); fputs(",\"host_calls_this_request\":0}", f); r = TempoReceipt{}; return;
    }
    if (const char* why = hostCallRefusal()) return refuse(f, why);
    if (!r.after.ok || !stillTop(r.o) || !takeTempo(now) || !effect(r.after, now)) return refuse(f, "tempo_after_frame_or_native_history_changed_no_Undo");
    if (const char* busy = yield()) return busy15(f, busy);
    static CmdRun c; const CommandSubject subject{tempoStillThere, &r.after, "tempo_after_frame_or_native_history_changed_no_Undo"};
    if (!undoOwn(f, r.o, subject, c)) { r.undoTried = true; return; }
    if (!c.attempted) return refuse(f, c.why ? c.why : "tempo_after_frame_or_native_history_changed_no_Undo");   // nothing was sent: the receipt stays usable
    r.undoTried = true; const bool restored = undoMoved(r.o, c) && takeTempo(now) && effect(r.before, now); wuse();
    fprintf(f, "\"ok\":%s,\"native_undo_called\":true,\"native_undo_verified\":%s,\"full_tempo_nodes_restored\":%s,\"mutation_request_id\":\"%llu\",\"host_calls_this_request\":%llu,", jb(restored), jb(restored), jb(restored), id, state.hostCalls - lr.callsBefore);
    emitLevelMembers(f); fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f); if (restored) r = TempoReceipt{};
}

// ── time signature ──
struct SRow { uintptr_t at = 0; long long bar = 0, tick = 0; unsigned num = 0, den = 0; uint16_t sub[4] = {}; uintptr_t click = 0; bool initial = false; };
struct Sigs { bool ok = false; uintptr_t owner = 0, collection = 0; std::vector<SRow> n; };
static bool sameSigs(const Sigs& a, const Sigs& b) {
    if (!a.ok || !b.ok || a.owner != b.owner || a.collection != b.collection || a.n.size() != b.n.size()) return false;
    for (size_t i = 0; i < a.n.size(); ++i) { const SRow &x = a.n[i], &y = b.n[i]; if (x.at != y.at || x.bar != y.bar || x.tick != y.tick || x.num != y.num || x.den != y.den || memcmp(x.sub, y.sub, 8) || x.click != y.click || x.initial != y.initial) return false; }
    return true;
}
static bool anchors(Sigs& s) {
    std::vector<tb::SigEv> e(s.n.size()); std::vector<long long> at(s.n.size());
    for (size_t i = 0; i < e.size(); ++i) { e[i].bar = s.n[i].bar; e[i].num = static_cast<int>(s.n[i].num); e[i].den = static_cast<int>(s.n[i].den); }
    if (!tb::signatureStarts(e.data(), static_cast<unsigned>(e.size()), at.data())) return false;
    for (size_t i = 0; i < e.size(); ++i) { if (at[i] > (1ll << 53)) return false; s.n[i].tick = at[i]; }
    return true;
}
static bool readSigs(Sigs& s) {
    s = Sigs{}; tbr::readTimeBase(ls.g.activeRoot); const auto& r = tbr::sig; if (r.why || !r.snap) return false;
    s.owner = r.snap->track; s.collection = r.snap->node; s.n.resize(r.n);
    for (unsigned i = 0; i < r.n; ++i) {
        SRow& x = s.n[i]; const unsigned char* b = r.snap->win[i]; x.at = r.snap->ev[i]; x.bar = r.ev[i].bar; x.num = static_cast<unsigned>(r.ev[i].num); x.den = static_cast<unsigned>(r.ev[i].den);
        memcpy(x.sub, b + tp::kSigSub1, 8); x.initial = (tbr::word<uint32_t>(b, pf::kFlags) & pf::kInitial) != 0;
        if (tbr::word<uintptr_t>(b, pf::kProperties)) {   // no property list: no custom click (15 the same)
            const uintptr_t t = fixedTarget("tc.sig.click_find"); if (!t) return false;
            x.click = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(void*, uint32_t)>(callAddress(t))(reinterpret_cast<void*>(x.at + pf::kProperties), pf::kClickKey)); wcall();
        }
    }
    return s.ok = anchors(s);
}
static bool takeSigs(Sigs& s, bool& faulted) { auto body = [&] { NativeRegionCacheScope regions; if (!readSigs(s)) s.ok = false; }; if (!H16_GUARD(body, "tc_signature_read")) { faulted = true; tbr::markFault(); s = Sigs{}; } return s.ok; }
static void emitSigs(FILE* f, const Sigs& s) {
    fprintf(f, "{\"owner_ref\":\"%llx\",\"map_ref\":\"%llx\",\"collection_ref\":\"%llx\",\"bar_index_basis\":\"zero_based_bar_index\",\"events\":[", static_cast<unsigned long long>(s.owner), static_cast<unsigned long long>(s.owner + tp::kMapInTrack), static_cast<unsigned long long>(s.collection));
    for (size_t i = 0; i < s.n.size(); ++i) {
        const SRow& x = s.n[i];
        fprintf(f, "%s{\"event_ref\":\"%llx\",\"bar_index\":%lld,\"position_native\":%lld,\"numerator\":%u,\"denominator\":%u,\"sub_numerators\":[%u,%u,%u,%u],\"custom_click_pattern\":%s,\"initial\":%s}", i ? "," : "", static_cast<unsigned long long>(x.at + 0x20), x.bar, x.tick,
                x.num, x.den, x.sub[0], x.sub[1], x.sub[2], x.sub[3], jb(x.click != 0), jb(x.initial));
    }
    fputs("]}", f);
}
static const char* planSig(const Sigs& s, const tq::SigRequest& q, tq::SigAct act, Sigs& want, size_t& at, bool& noOp) {   // 15 projectChange
    want = s; at = 0; noOp = false; while (at < s.n.size() && s.n[at].bar < q.bar) ++at;
    const bool found = at < s.n.size() && s.n[at].bar == q.bar;
    if (act == tq::SigAct::Add) { if (found) return "time_signature_event_already_exists_at_bar"; SRow x; x.bar = q.bar; x.num = q.num; x.den = q.den; want.n.insert(want.n.begin() + static_cast<ptrdiff_t>(at), x); }
    else {
        if (!found) return "unique_existing_time_signature_event_required";
        SRow& x = want.n[at]; if (act == tq::SigAct::Edit && x.num == q.num && x.den == q.den) { noOp = true; return nullptr; }
        if (x.click || x.sub[0] || x.sub[1] || x.sub[2] || x.sub[3]) return "ordinary_meter_target_required_custom_click_or_additive_meter_present";
        if (act == tq::SigAct::Delete) { if (x.initial || !q.bar) return "initial_time_signature_event_must_be_preserved"; want.n.erase(want.n.begin() + static_cast<ptrdiff_t>(at)); }
        else { x.num = q.num; x.den = q.den; }
    }
    return anchors(want) ? nullptr : "projected_time_signature_bar_anchors_unrepresentable";
}
static bool stageSig(const Sigs& s, const tq::SigRequest& q, tq::SigAct act, Sigs& want, size_t at) {
    const uint16_t num = static_cast<uint16_t>(q.num), den = static_cast<uint16_t>(q.den);
    if (act == tq::SigAct::Edit) {
        const uintptr_t make = fixedTarget("tc.sig.cmd_ctor"), m = make ? hostNew(pf::kSigCommandBytes) : 0; if (!m) return false;
        using Make = void* (*)(void*, void*, void*, uint16_t, uint16_t, const uint16_t*, const void*);
        const uintptr_t c = reinterpret_cast<uintptr_t>(reinterpret_cast<Make>(callAddress(make))(reinterpret_cast<void*>(m), reinterpret_cast<void*>(s.n[at].at), reinterpret_cast<void*>(s.collection), num, den, nullptr, nullptr)); wcall();
        return c == m && append(c);
    }
    const uintptr_t ctx = ownerContext(s.owner, s.collection); if (!ctx) return lifeFail("context", "signature_owner_context_differs");
    if (act == tq::SigAct::Delete) return removeEvent(ctx, s.n[at].at);
    const uintptr_t make = fixedTarget("tc.sig.event_ctor"), m = make ? hostNew(pf::kSigEventBytes) : 0; if (!m) return false;
    const uintptr_t e = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(void*)>(callAddress(make))(reinterpret_cast<void*>(m))); wcall();
    uintptr_t vt = 0; uint32_t flags = 0; long long bar = -1;
    if (e != m || !rdv(e, vt) || vt != state.base + tp::kSigEventVt0 || !rdv(e + pf::kFlags, flags) || !(flags & pf::kInitial) || !rdv(e + tp::kSigBar, bar) || bar) return lifeFail("stage", "new_signature_event_differs(not released: its identity is unproven)");
    flags &= ~pf::kInitial; memcpy(reinterpret_cast<void*>(e + pf::kFlags), &flags, 4); memcpy(reinterpret_cast<void*>(e + tp::kSigBar), &q.bar, 8);   // still detached
    memcpy(reinterpret_cast<void*>(e + tp::kSigNum), &num, 2); memcpy(reinterpret_cast<void*>(e + tp::kSigDen), &den, 2);
    want.n[at].at = e; return addEvent(ctx, e, "tc.sig.event_release");
}
struct SigReceipt { bool valid = false, owned = false, verified = false, undoTried = false; Owner o; Sigs before, want, after; };
static SigReceipt* sigReceiptSlot = nullptr;
static SigReceipt& sigReceipt() { auto& p = sigReceiptSlot; if (!p) p = new SigReceipt(); return *p; }
static bool sigsStillThere(uintptr_t, const void* want) { static Sigs now; return readSigs(now) && sameSigs(*static_cast<const Sigs*>(want), now); }
static void editSig(FILE* f, const char* args, tq::SigAct act) {
    if (!needLevel(f, 12)) return;
    static const char kBad[] = "current_PID_root_and_valid_time_signature_arguments_required"; tq::SigRequest q; static Sigs before, now, want; size_t at = 0; bool noOp = false, faulted = false;
    if (!tq::parseSignature(args, act, q)) { lifeStart(); gateLogReset(); return refuse(f, kBad); }
    if (!begin(f, q.pid, q.root, kBad, "finish_pending_receipts_before_time_signature_edit", "active_project_or_time_signature_profile_mismatch", "idle_supported_native_history_required")) return;
    if (!takeSigs(before, faulted)) { if (faulted) return lifeFault(f, "tc_signature"); lr.why = tbr::sig.why; return refuse(f, "complete_native_time_signature_grid_required"); }
    if (const char* why = planSig(before, q, act, want, at, noOp)) return refuse(f, why);
    const bool still = takeSigs(now, faulted) && sameSigs(before, now) && sameHistoryTop(); if (faulted) return lifeFault(f, "tc_signature");
    if (!still) return refuse(f, noOp ? "time_signature_or_history_changed_during_read" : "time_signature_or_history_changed_before_staging");
    if (noOp) { wuse(); fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"no_op\":true,\"after\":", f); emitSigs(f, now); lifeTail(f); fputs(",\"project_touched\":false}", f); return; }
    static const char kGuard[] = "time_signature_command_queue_or_precommit_guard_failed";
    auto stage = [&] {
        NativeRegionCacheScope regions;
        if (!wbodiesOf(3) || !lifeAggregate()) { lr.error = "supported_mode_zero_edit_aggregate_required"; return; }
        if (!emptyAggregate()) { lr.error = "empty_private_edit_aggregate_required"; return; }
        if (!stageSig(before, q, act, want, at)) lr.error = lr.error && !strcmp(lr.error, "context") ? "typed_time_signature_owner_context_required" : "typed_time_signature_command_construction_failed";
    };
    if (!H16_GUARD(stage, "tc_signature_stage")) return lifeFault(f, "tc_signature");
    if (!lr.error && (!takeSigs(now, faulted) || !sameSigs(before, now) || !sameHistoryTop())) { lr.error = kGuard; lr.why = "the time signatures or the history changed while the edit was prepared"; }
    if (faulted) return lifeFault(f, "tc_signature");
    if (!lr.error) if (const char* busy = yield()) { lr.error = kGuard; lr.why = busy; }
    SigReceipt& r = sigReceipt();
    if (!lr.error) { r = SigReceipt{}; r.valid = true; r.before = before; r.want = want; claim(r.o, q.pid); swprintf_s(r.o.label, L"Codex time signature %u %llu", q.pid, requestIdNow); }
    if (!lifeSubmit(r.o.label)) return lifeFault(f, "tc_signature");
    lifeBalance("tc_signature"); wuse();
    if (!lr.submitted) { r = SigReceipt{}; return refuse(f, lr.error); }
    const bool read = takeSigs(now, faulted); if (faulted) return lifeFault(f, "tc_signature");
    r.owned = takeEntry(r.o); if (read) r.after = now; r.verified = r.owned && read && sameSigs(r.want, now); if (r.verified) noteOwned(ls.h1);
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"native_aggregate_submitted\":true,\"native_history_undo\":%s,\"history_ownership\":%s,\"independent_readback\":%s,\"effect_verified\":%s,\"result_unknown\":%s,\"retain_available\":%s,\"undo_available\":%s,"
               "\"requires_foreground_ui\":false,\"semantic_action\":\"%s\",\"expected_root\":\"%llx\",\"bar_index\":%lld,\"mutation_request_id\":\"%llu\",\"before\":", jb(r.verified), jb(r.owned), jb(r.owned), jb(read), jb(r.verified), jb(!r.verified), jb(r.verified), jb(r.owned && read),
            act == tq::SigAct::Add ? "add" : act == tq::SigAct::Edit ? "edit" : "delete", q.root, q.bar, r.o.request);
    emitSigs(f, r.before); fputs(",\"after\":", f); if (read) emitSigs(f, r.after); else fputs("null", f);
    fputs(",\"undo_owner\":", f); if (r.owned) emitOwner(f, r.o); else fputs("null", f);
    fputs(",\"error\":", f); js(f, r.verified ? nullptr : "time_signature_submit_effect_or_history_unverified"); lifeTail(f); fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f);
}
static void sigControl(FILE* f, const char* args, MoveFinish what) {
    if (what == MoveFinish::Undo && !needLevel(f, 12)) return;
    lifeStart(); gateLogReset(); SigReceipt& r = sigReceipt(); unsigned pid = 0; unsigned long long root = 0, id = 0; const bool ack = what == MoveFinish::Acknowledge; bool faulted = false; static Sigs now, again;
    if (!twc::parseControl(args, pid, root, id, ack) || pid != GetCurrentProcessId() || !r.valid || r.o.request != id || r.o.pid != pid || r.o.root != static_cast<uintptr_t>(root) || !activeNow(r.o.root)) return refuse(f, "matching_PID_active_root_and_original_time_signature_request_required");
    if (what == MoveFinish::Retain) {
        if (!r.verified || r.undoTried) return refuse(f, "verified_applied_time_signature_edit_required_for_retain");
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"history_command_called\":false,\"project_content_changed\":false,\"mutation_request_id\":\"%llu\",\"undo_owner\":", id); emitOwner(f, r.o); fputs(",\"host_calls_this_request\":0}", f); r = SigReceipt{}; return;
    }
    if (ack) {
        if (r.verified && !r.undoTried) return refuse(f, "unresolved_time_signature_outcome_required");
        const bool stable = !hostCallRefusal() && takeSigs(now, faulted) && takeSigs(again, faulted) && sameSigs(now, again); if (!activeNow(r.o.root)) return refuse(f, "time_signature_project_changed_during_acknowledgment");
        const char* is = !stable ? "unknown" : sameSigs(now, r.before) ? "before_matches" : sameSigs(now, r.want) ? "requested_time_signature_matches" : "different";
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"unknown_effect_acknowledged\":true,\"project_content_changed\":false,\"history_command_called\":false,\"current_frame_state\":\"%s\",\"mutation_request_id\":\"%llu\",\"current\":", is, id);
        if (stable) emitSigs(f, now); else fputs("null", f);
        fprintf(f, ",\"host_calls_this_request\":%llu}", state.hostCalls - lr.callsBefore); r = SigReceipt{}; return;
    }
    static const char kNo[] = "time_signature_after_frame_or_owned_history_changed_no_Undo"; if (const char* why = hostCallRefusal()) return refuse(f, why);
    const bool there = !r.undoTried && r.after.ok && stillTop(r.o) && takeSigs(now, faulted) && sameSigs(r.after, now); if (faulted) return lifeFault(f, "tc_signature");
    if (!there) return refuse(f, kNo);
    if (const char* busy = yield()) return busy15(f, busy);
    static CmdRun c; const CommandSubject subject{sigsStillThere, &r.after, kNo};
    if (!undoOwn(f, r.o, subject, c)) { r.undoTried = true; return; }
    if (!c.attempted) return refuse(f, c.why ? c.why : kNo);
    r.undoTried = true; const bool moved = undoMoved(r.o, c), read = takeSigs(now, faulted), restored = moved && read && sameSigs(r.before, now); wuse();
    fprintf(f, "\"ok\":%s,\"history_command_called\":true,\"native_undo_called\":true,\"native_undo_verified\":%s,\"full_time_signature_map_restored\":%s,\"receipt_released\":%s,\"result_unknown\":%s,\"mutation_request_id\":\"%llu\",\"after\":", jb(restored), jb(restored), jb(restored), jb(restored), jb(!restored), id);
    if (read) emitSigs(f, now); else fputs("null", f);
    fputs(",\"error\":", f); js(f, restored ? nullptr : "time_signature_native_undo_outcome_unverified"); fprintf(f, ",\"host_calls_this_request\":%llu,", state.hostCalls - lr.callsBefore); emitLevelMembers(f); fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f);
    if (restored) r = SigReceipt{};
}
static bool receiptOpen() {   // the receipt of a closed project is dropped first
    if (tempoReceipt().valid && projectClosed(tempoReceipt().o.root)) tempoReceipt() = TempoReceipt{};
    if (sigReceipt().valid && projectClosed(sigReceipt().o.root)) sigReceipt() = SigReceipt{};
    return tempoReceipt().valid || sigReceipt().valid;
}
static bool peers() { return lifeReceiptOpen(); }

// ── menu commands ──
using StateFn = int32_t (*)(void*, const char*, const char*);
// This is a closed continuation, never a batch of arbitrary commands. The
// initial pair is still the ordinary Tool | Range Tool request.
struct RangeEdit412 {
    RangeFrame412 frame;
    const char* action = nullptr;
    const char* name = nullptr;
    const char* reason = nullptr;
    bool selectAttempted = false, editAttempted = false;
    int32_t selectResult = -1, editResult = -1;
    bool parse(std::string_view tail) {
        std::string_view key;
        if (!frame.parse(tail,false) || !p0_transport::take(tail,"range_action=",key) || !tail.empty()) return false;
        if (key=="insert_silence") { action="insert_silence"; name="Insert Silence"; }
        else if (key=="split_range") { action="split_range"; name="Split Range"; }
        else if (key=="crop_range") { action="crop_range"; name="Crop Range"; }
        else return false;
        return true;
    }
    void emit(FILE* f) const {
        if (!action) return;
        fprintf(f,",\"range_edit\":{\"action\":\"%s\",\"left_seconds\":%.17g,\"right_seconds\":%.17g,"
                  "\"select_attempted\":%s,\"edit_attempted\":%s",
                action,frame.left,frame.right,jb(selectAttempted),jb(editAttempted));
        if (selectAttempted) fprintf(f,",\"select_result\":%d",selectResult);
        if (editAttempted) fprintf(f,",\"edit_result\":%d",editResult);
        if (reason) { fputs(",\"error\":",f); js(f,reason); }
        fputc('}',f);
    }
};

struct Deferred {
    RangeEdit412 range412;
    bool armed = false, inFlight = false, attempted = false, startTake403 = false;
    int takeAfter403 = -1;
    int fixedGoal453 = -1;
    tq::Command c; unsigned long long request = 0, lastRequest = 0;
    uintptr_t scorePart = 0; uint64_t scoreSelection = 0; bool legacyScore = false;
    fold16::Top scoreBefore204{};
    uintptr_t scoreAfter204 = 0;
    const char* scoreHistory204 = nullptr;
    uintptr_t root = 0; unsigned long long epoch = 0;
    int32_t result = 0; bool fault = false; const char* dropped = nullptr; UINT_PTR timer = 0;
};
static Deferred job;
// The optional binding is outside the legacy percent-encoded name. Keep encoded
// colons literal and pass only the original pair to the very same decoder and deny list.
static bool parseDispatch(const char* raw, Deferred& d) {
    const char* bar = raw ? strchr(raw, '|') : nullptr;
    if (!bar) return false;
    const char* suffix = strstr(bar + 1, ":expected_root");
    if (!suffix) return tq::parseCommand(raw, d.c);
    uint64_t root = 0;
    if (strncmp(suffix, ":expected_root=", 15)) return false;
    const char* trial = strchr(suffix + 15, ':');
    if (!wc::parseHex64(suffix + 15, trial ? static_cast<size_t>(trial - (suffix + 15)) : strlen(suffix + 15), root) || !root)
        return false;
    if (trial && !strcmp(trial,":tempo_fixed=1")) d.fixedGoal453=1;
    else if (trial && !strcmp(trial,":tempo_fixed=0")) d.fixedGoal453=0;
    else if (trial && !strcmp(trial,":start_take=1")) d.startTake403=true;
    else if (trial && !strncmp(trial,":expected_epoch=",16)) {
        if (!d.range412.parse(trial+1)) return false;
    }
    else if (trial) {
        if (!host16_live::strum_editor_commands) return false;
        static constexpr char tag[] = ":strum_editor=", legacy[] = ":strum_trial=";
        d.legacyScore = !strncmp(trial,legacy,sizeof(legacy)-1);
        if (!d.legacyScore && strncmp(trial,tag,sizeof(tag)-1)) return false;
        const char* part = trial + (d.legacyScore ? sizeof(legacy)-1 : sizeof(tag)-1);
        const char* comma = strchr(part,',');
        uint64_t ref = 0;
        if (!comma || !wc::parseHex64(part, static_cast<size_t>(comma-part), ref) || !ref ||
            strlen(comma+1)!=16 || !wc::parseHex64(comma+1,16,d.scoreSelection) || !d.scoreSelection)
            return false;
        d.scorePart = static_cast<uintptr_t>(ref);
    }
    d.root = static_cast<uintptr_t>(root);
    char pair[sizeof(d.c.category) + sizeof(d.c.name)] = {};
    const size_t n = static_cast<size_t>(suffix - raw);
    if (n >= sizeof(pair)) return false;
    memcpy(pair, raw, n);
    if (!tq::parseCommand(pair, d.c)) return false;
    if (d.range412.action) return !strcmp(d.c.category,"Tool") && !strcmp(d.c.name,"Range Tool");
    if (d.fixedGoal453>=0)
        return !strcmp(d.c.category,"Transport") && !strcmp(d.c.name,"Tempo Track Rehearsal Mode On/Off");
    if (d.startTake403) return !strcmp(d.c.category,"Transport") && !strcmp(d.c.name,"Record");
    return !d.scorePart || (!strcmp(d.c.category,"MIDI") &&
         (!strcmp(d.c.name,"Apply Strum") || !strcmp(d.c.name,"Reset Strum")));
}
// This W2 route already requires an active project. Bind even legacy requests,
// using the registry's existing generation for an observed A -> B -> A.
static const char* commandProject(Deferred& d, bool bind = false) {
    // writeDispatch already called wcheck() before needLevel. Reuse that exact
    // observation to bind. Revalidate after a host call and at timer execution.
    if (!bind) {
        if (state.probeLevel != rc::kMaxProbeLevel || !state.report.passed ||
            state.latched || state.hostFault || state.processLatched) return "command_project_unavailable";
        wcheck();
    }
    const uintptr_t active = scopeRoot();
    if (!active) return "command_project_unavailable";
    if (d.root && d.root != active) return "command_project_changed";
    if (d.range412.action && d.range412.frame.epoch!=state.scopeEpoch) return "command_project_changed";
    if (bind) { d.root = active; d.epoch = state.scopeEpoch; }
    else if (!d.root || d.epoch != state.scopeEpoch) return "command_project_changed";
    return nullptr;
}
static void bytes(FILE* f, const char* s) {   // 15 jsonString: byte_escape_u00xx
    if (!s) { fputs("null", f); return; }
    fputc('"', f); for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) { if (*p == '"' || *p == '\\') { fputc('\\', f); fputc(*p, f); } else if (*p < 0x20 || *p >= 0x7f) fprintf(f, "\\u%04x", *p); else fputc(*p, f); } fputc('"', f);
}
static void cmdError(FILE* f, const char* why) { ++ws.refusals; fputs("\"ok\":false,\"error\":", f); js(f, why); fputc('}', f); }
static void commandFaulted(FILE* f, const char* where) { state.hostFault = true; latch(where, "read_chain_guarded_fault_during_host_call"); wdrop("host_fault"); cmdError(f, "read_chain_guarded_fault_during_host_call"); }
static void opList(FILE* f) {
    if (!needLevel(f, 2)) return;
    if (const char* why = hostCallRefusal()) return cmdError(f, why);
    gateLogReset(); static std::string text; text.clear(); const char* error = nullptr;
    struct Category { bool named = false; std::string name; int count = 0; std::vector<std::pair<bool, std::string>> commands; }; static std::vector<Category> all; all.clear(); int total = 0;
    auto body = [&] {
        NativeRegionCacheScope regions; static Cmd c; if (!commandService(c)) { error = "command_service_unavailable"; return; }
        const uintptr_t n = ftarget(p7::catalogGate, c.iface, "p7.cmd.categoryCount"), cn = ftarget(p7::catalogGate, c.iface, "p7.cmd.categoryName"), mc = ftarget(p7::catalogGate, c.iface, "p7.cmd.memberCount"), mn = ftarget(p7::catalogGate, c.iface, "p7.cmd.memberName");
        if (!n || !cn || !mc || !mn) { error = "command_service_unavailable"; return; }
        void* self = reinterpret_cast<void*>(c.iface); const int count = reinterpret_cast<int32_t (*)(void*)>(callAddress(n))(self); wcall();
        if (count < 0 || count > 512) { error = "command_category_count_out_of_bounds"; return; }
        for (int i = 0; i < count; ++i) {
            Category k; const char* p = nullptr; char b[512]; const int r = reinterpret_cast<int32_t (*)(void*, int32_t, const char**)>(callAddress(cn))(self, i, &p); wcall();
            if (!r && p7::nameBytes(p, b, sizeof(b))) { k.named = true; k.name = b; }
            k.count = reinterpret_cast<int32_t (*)(void*, int32_t)>(callAddress(mc))(self, i); wcall();
            if (k.named && k.count >= 0 && k.count <= 10000) for (int j = 0; j < k.count && total < 16384; ++j, ++total) {
                p = nullptr; const int q = reinterpret_cast<int32_t (*)(void*, int32_t, int32_t, const char**)>(callAddress(mn))(self, i, j, &p); wcall(); const bool ok = !q && p7::nameBytes(p, b, sizeof(b)); k.commands.emplace_back(ok, ok ? b : "");
            }
            all.push_back(std::move(k));
        }
    };
    if (!H16_GUARD(body, "tc_command_list")) return commandFaulted(f, "tc_command_list");
    if (error) return cmdError(f, error);
    wuse(); fputs("\"ok\":true,\"execution_verified\":false,\"identifier_encoding\":\"byte_escape_u00xx\",\"categories\":[", f); bool cut = false, errors = false;
    for (size_t i = 0; i < all.size(); ++i) {
        const Category& k = all[i]; fprintf(f, "%s{\"index\":%zu,\"name\":", i ? "," : "", i); bytes(f, k.named ? k.name.c_str() : nullptr); fprintf(f, ",\"reported_count\":%d,\"commands\":[", k.count);
        if (!k.named || k.count < 0 || k.count > 10000) { errors = true; fputs("],\"error\":\"invalid_category_or_count\"}", f); continue; }
        for (size_t j = 0; j < k.commands.size(); ++j) { if (j) fputc(',', f); bytes(f, k.commands[j].first ? k.commands[j].second.c_str() : nullptr); errors = errors || !k.commands[j].first; }
        const bool short_ = k.commands.size() < static_cast<size_t>(k.count); cut = cut || short_; fprintf(f, "],\"truncated\":%s}", jb(short_));
    }
    fprintf(f, "],\"entry_count\":%d,\"truncated\":%s,\"partial_errors\":%s}", total, jb(cut), jb(errors));
}
static bool askState(const tq::Command& q, int32_t& raw, bool& faulted) {
    bool asked = false; auto body = [&] { NativeRegionCacheScope regions; static Cmd c; if (!commandService(c)) return; const uintptr_t t = wtarget(c.iface, "w.cmd.isEnabled"); if (!t) return; wcall(); raw = reinterpret_cast<StateFn>(callAddress(t))(reinterpret_cast<void*>(c.iface), q.category, q.name); asked = true; };
    if (!H16_GUARD(body, "tc_command_state")) faulted = true;
    return asked && !faulted;
}
static void names(FILE* f, const tq::Command& c) { fputs("\"category\":", f); bytes(f, c.category); fputs(",\"command\":", f); bytes(f, c.name); }
// 16's MixConsole History handler does the step for the question too (sealed map fable-static/mixhistory-r2, section 8): never asked, enabled null.
static bool neverAsked(const tq::Command& c) { return !_stricmp(c.category, "MixConsole History"); }
static void opQuery(FILE* f, const char* args) {
    if (!needLevel(f, 2)) return;
    tq::Command c; int32_t raw = -1; bool faulted = false; if (!tq::parseCommand(args, c)) return cmdError(f, "invalid_command_payload");
    if (const char* why = hostCallRefusal()) return cmdError(f, why);
    gateLogReset(); if (!neverAsked(c) && !askState(c, raw, faulted)) return faulted ? commandFaulted(f, "tc_command_state") : cmdError(f, "command_service_unavailable");
    wuse(); fputs("\"ok\":true,\"read_only\":true,\"commands_executed\":false,", f); names(f, c);
    if (neverAsked(c)) fputs(",\"enabled_note\":\"not asked: on Cubase 16 this question makes the step itself; read inspect_mixconsole_history for what can be undone or redone\"", f);
    fprintf(f, ",\"raw_tresult\":%d,\"enabled\":%s,\"state_kind\":\"enabled_check_not_toggle_or_playback_state\",\"wire_grammar\":\"percent_decoded_v1\",\"modal_risk\":%s}", raw, raw == 0 ? "true" : raw == 1 ? "false" : "null", jb(tq::denied(c.category, c.name)));
}
// Only the two editor-bound Strum commands use this observation. No project selection fallback.
static const char* trialStrumTarget(const Deferred& d) {
    if (!d.scorePart) return nullptr;
    static Registry active;
    if (!guardedRegistry(active) || active.activeRoot != d.root || state.scopeEpoch != d.epoch)
        return "strum_trial_project_changed";
    static PartFrame current;
    static mr::Rows captured;
    if (!guardedPart(current,captured,d.scorePart,active))
        return current.error ? current.error : "strum_trial_part_unavailable";
    if (!current.count) return "strum_trial_selection_empty";
    const char* why = nullptr;
    auto observe = [&] {
        NativeRegionCacheScope regions;
        mr::piano::Binding binding;
        why = mr::piano::captureEvents(mr::dir,binding);
        if (why) return;
        if (mr::piano::scoreSelection(binding,d.root,d.scorePart,current.token,
                                    &captured[0],current.count) != d.scoreSelection) {
            why = "strum_trial_editor_part_or_selection_changed"; return;
        }
        for (unsigned i = 0; i < current.count; ++i) {
            const auto& r = captured[i];
            if (!mr::unchanged(r,current.data,r.previous,r.next,true)) {
                why = "strum_trial_note_or_selection_changed"; return;
            }
        }
        mr::piano::Binding now;
        if (mr::piano::captureEvents(mr::dir,now) || !binding.same(now))
            why = "strum_trial_editor_changed";
    };
    if (!H16_GUARD(observe,"strum_trial_editor_check")) return "strum_trial_editor_read_fault";
    return why;
}
static void commandReceipt(FILE* f, const Deferred& d) {
    d.range412.emit(f);
    if (d.startTake403) {
        fputs(",\"start_take\":true",f);
        if (!d.inFlight && d.attempted && !d.fault && !d.dropped)
            fprintf(f,",\"recording_after_dispatch\":%s",
                    d.takeAfter403<0 ? "null" : jb(d.takeAfter403==1));
    }
    if (d.scorePart) fprintf(f,",\"%s\":true,\"strum_history_v1\":true,\"effect_verified\":false,\"strum_part\":\"%llx\"",
                            d.legacyScore ? "strum_trial" : "strum_editor_v1",
                            static_cast<unsigned long long>(d.scorePart));
    fprintf(f, ",\"dispatch_attempted\":%s,\"scope_epoch\":%llu,\"project_root\":", jb(d.attempted), d.epoch);
    if (d.root) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(d.root));
    else fputs("null", f);
}
// Embedded in project_features, with no new polling. The single last slot can be
// superseded; the caller must match queued_request before interpreting any result.
static void appendDeferredStatus(FILE* f) {
    const char* error = job.fault ? "read_chain_guarded_fault_during_host_call" : job.dropped;
    const char* phase = job.armed || (job.inFlight && !job.attempted) ? "queued" :
        job.inFlight ? "running" : error ? (job.attempted ? "unknown" : "refused") :
        job.attempted ? "returned" : "none";
    fprintf(f,",\"tempo_mode_goal_v1\":%s",jb(tq::dispatchOpen() && tq::tempoOpen()));
    fprintf(f,",\"range_edit_timer_v1\":%s",jb(tq::dispatchOpen()));
    fprintf(f, ",\"record_start_v1\":%s,\"command_dispatch_project_v1\":%s,\"command_dispatch_job\":{\"request\":%llu,\"state\":\"%s\"",
            jb(tq::dispatchOpen()), jb(tq::dispatchOpen()), job.request, phase);
    commandReceipt(f, job);
    if (job.scorePart && job.attempted && !job.inFlight && !job.fault && !job.dropped && job.scoreHistory204) {
        fputs(",\"strum_history\":{\"state\":", f); js(f, job.scoreHistory204);
        if (strcmp(job.scoreHistory204, "unavailable")) {
            fprintf(f,",\"before_entry\":\"%llx\",\"after_entry\":\"%llx\"",
                    static_cast<unsigned long long>(job.scoreBefore204.entry),
                    static_cast<unsigned long long>(job.scoreAfter204));
            if (!strcmp(job.scoreHistory204,"registered"))
                fprintf(f,",\"owner_request_id\":\"%llu\"", job.request);
        }
        fputc('}',f);
    }
    if (job.request) { fputc(',', f); names(f, job.c); }
    if (job.attempted && !job.inFlight && !job.fault) fprintf(f, ",\"native_result\":%d", job.result);
    if (error) {
        fputs(",\"error\":", f); js(f, error);
        fputs(job.attempted ? ",\"result_unknown\":true,\"do_not_replay\":true,\"automatic_retry_allowed\":false" :
                              ",\"outcome\":\"not_submitted\"", f);
    }
    fputc('}', f);
}
static void stopTimer() {
    if (job.timer) KillTimer(nullptr, job.timer);
    if (job.armed) { job.dropped = "dispatch_cancelled_on_shutdown"; job.lastRequest = job.request; }
    job.timer = 0; job.armed = false;
}
// Cubase 16 must execute on the host UI thread. A matching timer has exactly
// one turn. In particular, never leave it armed across another user's menu,
// modal interaction or move/size operation, even if no project switch occurred.
// No mailbox turn, UI pumping, retries or locator writes between these steps.
// The actual range belongs to Cubase. Matching the loop does not prove what
// was selected. Query enablement only when the preceding step has returned.
static const char* rangeReady412(Deferred& d) {
    if (const char* why=commandProject(d)) return why;
    if (!granted(2)) return "write_level_2_required";
    if (const char* why=hostCallRefusal()) return why;
    if (const char* why=yield()) return why;
    static LocatorRead observed;
    if (!readLocators(observed,d.root)) {
        if (observed.mismatch) latch("7_transport",observed.why);
        return "range_locators_unavailable";
    }
    if (const char* why=commandProject(d)) return why;
    if (!granted(2)) return "write_level_2_required";
    if (!d.range412.frame.matches(observed.x.values)) return "range_locators_changed";
    return yield();
}

static const char* rangeFault412(Deferred& d, const char* where) {
    d.fault=true;
    state.hostFault=true;
    latch(where,"read_chain_guarded_fault_during_host_call");
    wdrop("host_fault");
    return "read_chain_guarded_fault_during_host_call";
}

// W2 same service, permission, deny list, isEnabled and execute as dispatch.
// Keep d.c stable throughout for status readers, even during nested callbacks.
static const char* rangeMember412(Deferred& d, const tq::Command& q, bool& attempted, int32_t& result) {
    if (const char* why=commandProject(d)) return why;
    if (!granted(2)) return "write_level_2_required";
    if (const char* why=hostCallRefusal()) return why;
    if (const char* why=yield()) return why;
    if (tq::denied(q.category,q.name) || neverAsked(q)) return "command_refused_as_modal_risk";
    bool faulted=false;
    int32_t enabled=-1;
    if (!askState(q,enabled,faulted))
        return faulted ? rangeFault412(d,"tc_command_state") : "command_service_unavailable";
    if (enabled) return "command_not_enabled";
    if (const char* why=rangeReady412(d)) return why;
    uintptr_t target=0;
    static Cmd c;
    auto gate=[&] {
        NativeRegionCacheScope regions;
        if (commandService(c)) target=wtarget(c.iface,"w.cmd.execute");
    };
    if (!H16_GUARD(gate,"tc_command_gate") || !target) return "command_service_unavailable";
    if (const char* why=commandProject(d)) return why;
    if (!granted(2)) return "write_level_2_required";
    if (const char* why=yield()) return why;
    auto invoke=[&] {
        attempted=true;
        wcall();
        ++ws.commandsExecuted;
        result=reinterpret_cast<StateFn>(callAddress(target))(reinterpret_cast<void*>(c.iface),q.category,q.name);
    };
    if (!H16_GUARD(invoke,"tc_command_run")) return rangeFault412(d,"tc_command_run");
    if (const char* why=commandProject(d)) return why;
    return result ? "command_returned_nonzero" : nullptr;
}

static void rangeRun412(Deferred& d) {
    RangeEdit412& r=d.range412;
    tq::Command selectLoop{}, edit{};
    strcpy_s(selectLoop.category,"Edit");
    strcpy_s(selectLoop.name,"Select in Loop");
    strcpy_s(edit.category,"Edit");
    strcpy_s(edit.name,r.name);
    r.reason=rangeMember412(d,d.c,d.attempted,d.result);
    if (!r.reason) r.reason=rangeMember412(d,selectLoop,r.selectAttempted,r.selectResult);
    if (!r.reason) r.reason=rangeMember412(d,edit,r.editAttempted,r.editResult);
    // An attempted edit without a stable, successful terminal return is never
    // a refusal. A stopped preparation records which steps did and did not run.
    if (r.reason && (!d.attempted || r.editAttempted)) d.dropped=r.reason;
}

static void CALLBACK runDeferred(HWND, UINT, UINT_PTR id, DWORD) {
    if (!job.armed || job.inFlight || !id || id != job.timer) return;
    KillTimer(nullptr, id); job.timer = 0; job.armed = false; job.lastRequest = job.request;
    job.inFlight = true;
    if (state.busy) job.dropped = "other_host_operation_in_flight";
    else if (!tq::dispatchOpen()) job.dropped = tq::kDispatchBlock;
    else job.dropped = hostCallRefusal();
    if (!job.dropped) job.dropped = commandProject(job);
    if (!job.dropped && !granted(2)) job.dropped = "write_level_2_required";
    if (!job.dropped && job.scorePart) {
        // Only the heads, never the complete undo list. Unavailable is no proof either way.
        auto capture204 = [&] { fold16::topBefore(job.scoreBefore204,true); };
        if (!H16_GUARD(capture204,"strum_history_before")) job.dropped = "strum_history_read_fault";
    }
    if (!job.dropped) job.dropped = trialStrumTarget(job);
    if (!job.dropped) job.dropped = yield();
    // An operator may start recording after isEnabled. Never toggle it off.
    if (!job.dropped && job.startTake403) {
        static TransportMemory current403;
        if (!guardedTransportMemory(current403,job.root) || !current403.recording.read)
            job.dropped="take_state_unavailable";
        else if (current403.recording.value) job.dropped="take_already_started";
    }
    // Express set_mode as a goal, even if the artist changed it while
    // the command was queued. No node scan, no write to the tempo track.
    if (!job.dropped && job.fixedGoal453 >= 0) {
        int current = -1;
        auto sampleMode = [&] {
            NativeRegionCacheScope regions;
            uintptr_t track=0, vt=0;
            unsigned char flag=0;
            if (rdv(job.root+tp::kTempoInRoot,track) && track && rdv(track,vt) &&
                vt==state.base+tp::kTempoTrackVt0 &&
                rdv(track+tp::kFixedFlagInTrack,flag) && flag<=1) current=flag;
        };
        if (!H16_GUARD(sampleMode,"tempo_command_mode") || current < 0)
            job.dropped="tempo_mode_unavailable";
        else if (current==job.fixedGoal453) job.dropped="tempo_mode_already_set";
    }
    if (job.dropped) { job.inFlight = false; return; }
    if (job.range412.action) {
        rangeRun412(job);
        job.inFlight=false;
        return;
    }
    uintptr_t t = 0; static Cmd c;
    auto gate = [&] { NativeRegionCacheScope regions; if (commandService(c)) t = wtarget(c.iface, "w.cmd.execute"); };
    if (!H16_GUARD(gate, "tc_command_gate") || !t) job.dropped = "command_service_unavailable";
    else {
        const unsigned long long calls204 = state.hostCalls;
        auto call = [&] {
            job.attempted = true; wcall(); ++ws.commandsExecuted;
            job.result = reinterpret_cast<StateFn>(callAddress(t))(reinterpret_cast<void*>(c.iface), job.c.category, job.c.name);
        };
        if (!H16_GUARD(call, "tc_command_run")) { job.fault = true; state.hostFault = true; latch("tc_command_run", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault"); }
        else job.dropped = commandProject(job);  // switched while inside execute: do not imply success or replay
        // Match the same project and one successful command before attributing
        // the immediate recording bit. No calls, waits or retries in this sample.
        if (job.startTake403 && job.attempted && !job.fault && !job.dropped &&
            job.result==0 && state.hostCalls==calls204+1 && job.epoch==state.scopeEpoch) {
            static TransportMemory observed403;
            if (guardedTransportMemory(observed403,job.root) && observed403.recording.read)
                job.takeAfter403=observed403.recording.value ? 1 : 0;
        }
        if (job.scorePart && job.attempted && !job.fault && !job.dropped) {
            auto capture204 = [&] {
                job.scoreHistory204 = fold16::finishStrum204(job.scoreBefore204,job.root,job.request,
                    job.result == 0 && state.hostCalls == calls204 + 1 && job.epoch == state.scopeEpoch,
                    job.scoreAfter204);
            };
            if (!H16_GUARD(capture204,"strum_history_after")) job.scoreHistory204 = "unavailable";
        }
    }
    job.inFlight = false;
}
static void opDispatch(FILE* f, const char* args) {
    if (!needLevel(f, 2)) return;
    Deferred d; d.request = requestIdNow; auto& c = d.c; int32_t raw = -1; bool faulted = false;
    static const char kTail[] = ",\"queued\":false,\"dispatch_attempted\":false,\"outcome\":\"not_submitted\",\"dispatched\":false,\"project_untouched_by_this_request\":true}";
    auto no = [&](const char* why) { ++ws.refusals; fputs("\"ok\":false,\"error\":", f); js(f, why); fputc(',', f); names(f, c); };
    auto refuseQueue = [&](const char* why) { no(why); fputs(kTail, f); };
    if (!parseDispatch(args, d)) return refuseQueue("invalid_command_payload");
    if (tq::denied(c.category, c.name)) { no("command_refused_as_modal_risk"); fputs(",\"dispatch_outcome\":\"REFUSED_MODAL_RISK_nothing_was_queued_and_nothing_ran\"", f); fputs(kTail, f); return; }
    if (job.armed || job.inFlight) { no("another_dispatch_is_pending"); fprintf(f, ",\"pending_request\":%llu,\"in_flight\":%s,\"dispatch_outcome\":\"REFUSED_SLOT_BUSY_nothing_was_queued_another_dispatch_is_in_flight\"", job.request, jb(job.inFlight)); fputs(kTail, f); return; }
    if (const char* why = hostCallRefusal()) return refuseQueue(why);
    if (const char* why = commandProject(d, true)) return refuseQueue(why);
    if (const char* why = trialStrumTarget(d)) return refuseQueue(why);
    gateLogReset();
    if (!neverAsked(c)) {
        if (!askState(c, raw, faulted)) return faulted ? commandFaulted(f, "tc_command_state") : refuseQueue("command_service_unavailable");
        // isEnabled may pump the UI. Never queue in the newly active project.
        if (const char* why = commandProject(d)) return refuseQueue(why);
        if (!granted(2)) return refuseQueue("write_level_2_required");
        if (raw) { no("command_not_enabled"); fprintf(f, ",\"raw_state_before\":%d,\"dispatch_outcome\":\"REFUSED_COMMAND_DISABLED_nothing_was_queued_the_host_reports_this_command_as_not_enabled\"", raw); fputs(kTail, f); return; }
    }
    if (const char* why = trialStrumTarget(d)) return refuseQueue(why);
    if (const char* why = yield()) return refuseQueue(why);
    if (d.range412.action) {
        if (const char* why=rangeReady412(d)) return refuseQueue(why);
    }
    const UINT_PTR timer = SetTimer(nullptr, 0, 10, runDeferred); if (!timer) return refuseQueue("command_service_unavailable");
    d.armed = true; d.timer = timer; job = d; wuse();
    fputs("\"ok\":true,\"queued\":true,", f); names(f, c); commandReceipt(f, job);
    fprintf(f, ",\"raw_state_before\":%d,\"queued_request\":%llu,\"wire_grammar\":\"percent_decoded_v1\",\"dispatch_outcome\":\"QUEUED_ON_THE_HOST_UI_TIMER_nothing_dispatched_yet_this_reply_is_an_acknowledgement\",\"dispatched\":false,"
               "\"execution_deferred_to_worker_thread\":false,\"dispatch_thread\":\"host_ui_timer\",\"dispatch_result_proves_nothing\":true,\"confirmation_required\":\"independent state read by the caller once the queued dispatch has run\"}", raw, job.request);
}
// 15 selection_commands.inc:521-581 zoom_view, for project_view_range: a closed list of commands without a dialog, so it runs inside the request
static void opZoom(FILE* f, const char* wire) {
    if (!needLevel(f, 2)) return;
    static const char* const table[][2] = {{"in", "Zoom In"}, {"out", "Zoom Out"}, {"full", "Zoom Full"}, {"to_locators", "Zoom to Locators"}, {"undo", "Undo Zoom"}, {"redo", "Redo Zoom"}};
    if (!wire || !*wire) return cmdError(f, "missing_zoom_target");
    const char* name = nullptr; for (const auto& row : table) if (!strcmp(row[0], wire)) name = row[1];
    if (!name) { ++ws.refusals; fputs("\"ok\":false,\"error\":\"unknown_zoom_target\",\"requested\":", f); bytes(f, wire); fputs(",\"accepted\":[\"in\",\"out\",\"full\",\"to_locators\",\"undo\",\"redo\"]}", f); return; }
    auto head = [&](const char* why) { ++ws.refusals; fputs("\"ok\":false,\"error\":", f); js(f, why); fputs(",\"operation\":\"zoom_view\"", f); };
    if (job.armed || job.inFlight) { head("another_dispatch_is_pending"); fputs(",\"dispatched\":false}", f); return; }
    if (const char* why = hostCallRefusal()) return cmdError(f, why);
    if (const char* busy = yield()) return busy15(f, busy);
    gateLogReset(); int32_t raw = -1, history[4] = {-1, -1, -1, -1}; bool faulted = false; tq::Command c, undo, redo;
    strcpy_s(c.category, "Zoom"); strcpy_s(c.name, name); undo = redo = c; strcpy_s(undo.name, "Undo Zoom"); strcpy_s(redo.name, "Redo Zoom");
    const bool asked = askState(undo, history[0], faulted) && askState(redo, history[1], faulted) && askState(c, raw, faulted);
    if (!asked) return faulted ? commandFaulted(f, "tc_zoom") : cmdError(f, "command_service_unavailable");
    if (raw) { head("command_not_enabled"); fputs(",\"category\":\"Zoom\",\"command\":", f); js(f, name); fprintf(f, ",\"raw_state_before\":%d,\"state_checked_before_dispatch\":true,\"dispatched\":false,\"project_untouched_by_this_request\":true}", raw); return; }
    bool ran = false; auto call = [&] { static Cmd s; uintptr_t t = 0; { NativeRegionCacheScope regions; if (commandService(s)) t = wtarget(s.iface, "w.cmd.execute"); } if (!t) return; ran = true; wcall(); ++ws.commandsExecuted; reinterpret_cast<StateFn>(callAddress(t))(reinterpret_cast<void*>(s.iface), c.category, c.name); };
    if (!H16_GUARD(call, "tc_zoom")) return commandFaulted(f, "tc_zoom");
    if (!ran) return cmdError(f, "command_service_unavailable");
    askState(undo, history[2], faulted); askState(redo, history[3], faulted); if (faulted) return commandFaulted(f, "tc_zoom"); wuse();
    const bool changed = history[0] != history[2] || history[1] != history[3];
    fputs("\"ok\":true,\"operation\":\"zoom_view\",\"target\":", f); js(f, wire); fputs(",\"command\":", f); js(f, name);
    fprintf(f, ",\"raw_state_before\":%d,\"dispatched\":true,\"settled\":true,\"undo_zoom_before\":%d,\"redo_zoom_before\":%d,\"undo_zoom_after\":%d,\"redo_zoom_after\":%d,\"verified\":%s,\"verification\":\"%s\",\"proves\":\"that the zoom command had an effect, never the resulting zoom level\","
               "\"state_checked_before_dispatch\":true,\"project_data_changed\":false,\"native_undo_verified\":false,\"undo_kind\":\"none_zoom_is_host_ui_state_not_a_project_edit\"}",
            raw, history[0], history[1], history[2], history[3], jb(changed), changed ? "zoom_history_bit_changed" : "no_zoom_history_bit_changed_it_may_already_be_at_that_limit");
}
// ── routing ──
static constexpr const char* kOps[] = {"set_tempo", "set_fixed_tempo", "edit_tempo_node", "add_tempo_node", "delete_tempo_node", "retain_tempo_edit", "undo_tempo_edit", "acknowledge_unverified_tempo_edit",
    "add_time_signature_event", "edit_time_signature_event", "delete_time_signature_event", "retain_time_signature_edit", "undo_time_signature_edit", "acknowledge_unverified_time_signature_edit", "dispatch_command", "zoom_view"};
static bool commandForm(const char* op, size_t n) {   // the 15 form of the two reads; the older 16 form (expected_pid=...) keeps its route
    const std::string_view name(op, n); return (name == "list_native_commands" && !op[n]) || (name == "query_command_state" && strncmp(op + n, ":expected_pid=", 14));
}
static bool owns(const char* op, size_t n) { for (const char* x : kOps) if (strlen(x) == n && !memcmp(x, op, n)) return true; return commandForm(op, n); }
static void dispatch(FILE* f, const char* op, size_t n) {
    const std::string_view name(op, n); const char* a = argsOf(op); using tq::Act; using tq::SigAct;
    if (name.find("time_signature") != name.npos) { if (!tq::signatureOpen()) return refuse15(f, tq::kSignatureBlock, tq::kSignatureObservation); }
    else if (name.find("tempo") != name.npos) { if (!tq::tempoOpen()) return refuse15(f, tq::kTempoBlock, tq::kTempoObservation); }
    else if ((name == "dispatch_command" || name == "zoom_view") && !tq::dispatchOpen()) return refuse15(f, tq::kDispatchBlock, tq::kDispatchObservation);
    if (name == "set_tempo") return editTempo(f, a, Act::Set);
    if (name == "set_fixed_tempo") return editTempo(f, a, Act::Fixed);
    if (name == "edit_tempo_node") return editTempo(f, a, Act::Node);
    if (name == "add_tempo_node") return editTempo(f, a, Act::AddNode);
    if (name == "delete_tempo_node") return editTempo(f, a, Act::DeleteNode);
    if (name == "retain_tempo_edit") return tempoControl(f, a, MoveFinish::Retain);
    if (name == "undo_tempo_edit") return tempoControl(f, a, MoveFinish::Undo);
    if (name == "acknowledge_unverified_tempo_edit") return tempoControl(f, a, MoveFinish::Acknowledge);
    if (name == "add_time_signature_event") return editSig(f, a, SigAct::Add);
    if (name == "edit_time_signature_event") return editSig(f, a, SigAct::Edit);
    if (name == "delete_time_signature_event") return editSig(f, a, SigAct::Delete);
    if (name == "retain_time_signature_edit") return sigControl(f, a, MoveFinish::Retain);
    if (name == "undo_time_signature_edit") return sigControl(f, a, MoveFinish::Undo);
    if (name == "acknowledge_unverified_time_signature_edit") return sigControl(f, a, MoveFinish::Acknowledge);
    if (name == "dispatch_command") return opDispatch(f, a);
    if (name == "zoom_view") return opZoom(f, a);
    if (name == "list_native_commands") return opList(f);
    return opQuery(f, a);
}
}  // namespace tcmd

// Project chord track. Existing context + W12 mode-0 submit, no editor.
// IChordEvent order / receiver: johannhartmann/cubase-mcp c2a9763,
// project_api.cpp:544-553,582-597,8195-8217,8269-8294. All object
// identities are specific to 16.0.5.174. No foreign function addresses.
namespace pr { namespace harmony {
static constexpr const char* kClass = ".?AVMChordEvent@Steinberg@@";
// Windows GUID byte order of the public class identifier, only a match key.
// The actual argument to w.broker.lookup comes from the local registry.
static constexpr unsigned char kMatch[16] = {
    0xa3,0x97,0x3c,0xf7,0x1b,0x0f,0x1e,0x4b,0xa5,0x42,0x5d,0xe4,0x96,0x8e,0xd9,0x7e
};
struct View { unsigned off; uintptr_t vt; };
// Only R12 views deriving FUnknown. The harmonic-aware pitch interface
// at 160 is not IChordEvent. ProjectObject2 is at 32, IChordEvent at 264.
static constexpr View kViews[] = {
    {0,0x43d7258},{32,0x43d7630},{64,0x43d7740},{152,0x43d77e8},
    {160,0x43d7828},{264,0x43d78d0}
};
static constexpr unsigned kRoles[] = {3,4,5,9,10,11};
struct Trace {
    unsigned char key[16]={};
    uintptr_t roleTargets[6]={};
    unsigned controls=0, matches=0, calls=0, ordinal=0, roleMask=0;
    bool creator=false, pair=false, knownRelease=false;


    const char* label="not_examined";
    const char* why=nullptr;
};
// Existing local class-factory layout and three positive controls. Only the
// single requested key's optional label and creator presence are inspected.
static bool hasType(uintptr_t p, uintptr_t rva, const char* name) {
    uintptr_t vt=0;
    const char* why=nullptr;
    return objectAddressOk(p) && rdv(p,vt) && vt==state.base+rva &&
        rc::rttiIs(state.report.image,vt,name,0,Reader{},&why);
}
static const char* labelOf(uintptr_t entry) {
    uintptr_t p=0;
    if (!rdv(entry,p)) return "unreadable";
    if (!p) return "null";
    char buf[32]={};
    for (size_t i=0;i+1<sizeof(buf);++i) {
        if (!i || !((p+i)&4095)) {
            const char* tag=regionClass(p+i);
            if (strcmp(tag,"image_readonly_data") && strcmp(tag,"image_writable_data") &&
                strcmp(tag,"private_ro") && strcmp(tag,"private_rw")) return "unreadable";
        }
        if (!rdv(p+i,buf[i])) return "unreadable";
        if (!buf[i] && !i) return "empty";
        bool prefix=false;
        for (const char* name:{"MChordEvent","IChordEvent","Steinberg::MChordEvent","Steinberg::IChordEvent"}) {
            if (!buf[i] && !strcmp(buf,name)) return "matched";
            if (buf[i] && !strncmp(buf,name,i+1)) prefix=true;
        }
        if (!prefix) return "conflict";
    }
    return "conflict";
}
static const char* registration(Trace& x) {
    uintptr_t reg=0,byName=0,buckets=0;
    if (!rdv(state.base+wf::kRegistrySingletonRva,reg) || !reg) return "registry_absent";
    if (!hasType(reg,0x483c260,".?AVClassFactory@Steinberg@@")) return "registry_layout";
    if (!rdv(reg+0x10,byName) ||
        !hasType(byName,0x483c368,".?AV?$THashTable@USorterByName@MetaClasses@Steinberg@@@Steinberg@@"))
        return "registry_by_name_layout";
    const uintptr_t byId=byName+0x30;
    if (!hasType(byId,0x483c468,".?AV?$THashTable@USorterByCID@MetaClasses@Steinberg@@@Steinberg@@"))
        return "registry_by_id_layout";
    unsigned bucketCount=0,elements=0,seen=0;
    if (!rdv(byId+0x10,bucketCount) || !rdv(byId+0x20,elements) || !rdv(byId+0x28,buckets) ||
        !bucketCount || !elements || bucketCount>65536 || elements>65536 || !objectAddressOk(buckets))
        return "registry_header";
    for (unsigned i=0;i<bucketCount;++i) {
        const uintptr_t row=buckets+uintptr_t(i)*0x18;
        unsigned n=0; uintptr_t node=0;
        if (!rdv(row,n) || n>elements-seen || !rdv(row+8,node)) return "registry_bucket";
        for (unsigned j=0;j<n;++j) {
            uintptr_t entry=0,next=0; unsigned char key[16]={};
            if (!objectAddressOk(node) || !rdv(node,next) || !rdv(node+8,entry) ||
                !entry || !rd(entry+wf::kRegIid,key,sizeof(key))) return "registry_chain";
            for (unsigned k=0;k<3;++k)
                if (entry==state.base+wp::kRegs[k].entryRva && !memcmp(key,wp::kRegs[k].iid,16))
                    x.controls|=1u<<k;
            if (!memcmp(key,kMatch,16)) {
                ++x.matches; x.ordinal=seen;
                memcpy(x.key,key,16);
                x.label=labelOf(entry);
                uintptr_t creator=0;
                x.creator=rdv(entry+wf::kRegCreator,creator) &&
                          rc::imageClass(state.report.image,creator)==rc::AddressClass::ImageCode;
            }
            ++seen; node=next;
        }
        if (node) return "registry_chain_length";
    }
    if (seen!=elements || x.controls!=7) return "registry_controls";
    if (x.matches!=1) return "chord_class_not_uniquely_registered";
    if (!x.creator) return "chord_creator_unavailable";
    if (strcmp(x.label,"matched") && strcmp(x.label,"null") && strcmp(x.label,"empty"))
        return "chord_registration_name_conflict";
    return nullptr;
}
static bool table(const View& v) {
    const char* why=nullptr;
    return rc::rttiIs(state.report.image,state.base+v.vt,kClass,v.off,Reader{},&why);
}
static bool viewIs(uintptr_t obj,const View& v) {
    uintptr_t vt=0;
    return objectAddressOk(obj+v.off) && rdv(obj+v.off,vt) &&
           vt==state.base+v.vt && table(v);
}
// Reuse the very same checked @32 shared release on the common IProjectObject2.
// Never call a previously unknown method. Check the actual identity again
// immediately before release independently of the acquired view offset.
static bool releaseRow(calls::CallTarget& row, uintptr_t receiver=0) {
    const auto* src=cg::entry("child[MChordTrackEvent].generic.release");
    if (!src || src->slot!=2 || src->thisOffset!=kViews[1].off) return false;
    row=*src; row.id="chord.generic.release";
    row.rttiClass=kClass; row.vtableRva=kViews[1].vt;
    const uintptr_t vt=state.base+row.vtableRva;
    uintptr_t actual=0;
    if (!table(kViews[1]) || !rdv(vt+2*sizeof(uintptr_t),actual) ||
        actual!=state.base+row.targetRva) return false;
    if (receiver) return cg::check(state.report.image,state.base,receiver,&row,true,Reader{}).ok;
    return cg::check(state.report.image,state.base,0,&row,true,Reader{},vt).ok;
}
static void preflight(Trace& x,bool creating) {
    if (creating) { NativeRegionCacheScope regions; x.why=registration(x); }
    if (x.why) return;
    x.pair=table(kViews[0]) && table(kViews[1]) && table(kViews[5]);
    if (!x.pair) { x.why="chord_interface_class_mismatch"; return; }
    calls::CallTarget row{};
    x.knownRelease=releaseRow(row);
    if (!x.knownRelease) { x.why="shared_generic_release_mismatch"; return; }
    // Resolve only the six declared chord roles for this one request.
    for (unsigned i=0;i<6;++i) {
        uintptr_t t=0;
        if (rdv(state.base+kViews[5].vt+kRoles[i]*sizeof(uintptr_t),t) &&
            rc::imageClass(state.report.image,t)==rc::AddressClass::ImageCode) { x.roleTargets[i]=t; x.roleMask|=1u<<i; }
    }
}
struct Shape { int key, bass, structure; };
struct Observed {
    Shape raw{};
    unsigned getters=0, setters=0;
};
static_assert(kRoles[0]==3 && kRoles[1]==4 && kRoles[2]==5 &&
              kRoles[3]==9 && kRoles[4]==10 && kRoles[5]==11, "public interface role order");
static_assert(kViews[5].off==264 && sizeof(uintptr_t)==8,"Win64 IChordEvent");
using ValueReader=int32_t(*)(void*);
using ValueWriter=int32_t(*)(void*,int32_t);
static uintptr_t role(const Trace& x,uintptr_t primary,unsigned which) {
    if (which>=6 || x.roleMask!=63 ||
        (which>=3 && !setter_guard::detached(primary)) || !viewIs(primary,kViews[0]) ||
        !viewIs(primary,kViews[1]) || !viewIs(primary,kViews[5])) return 0;
    uintptr_t t=0;
    if (!rdv(state.base+kViews[5].vt+kRoles[which]*sizeof(uintptr_t),t) ||
        !t || t!=x.roleTargets[which] || rc::imageClass(state.report.image,t)!=rc::AddressClass::ImageCode)
        return 0;
    return t;
}
static bool getOne(Trace& x,uintptr_t primary,unsigned which,int& out,Observed& row) {
    if (which>=3) return false;
    const uintptr_t target=role(x,primary,which);
    if (!target) return false;
    pcall(x.calls);
    const int32_t result=reinterpret_cast<ValueReader>(callAddress(target))(
        reinterpret_cast<void*>(primary+kViews[5].off));
    const int low=static_cast<int>(static_cast<uint16_t>(result));
    out=(which==0 || low<32768)?low:low-65536;
    ++row.getters;
    return true;
}
static bool getThree(Trace& x,uintptr_t primary,Observed& row) {
    return getOne(x,primary,1,row.raw.key,row) && getOne(x,primary,2,row.raw.bass,row) &&
           getOne(x,primary,0,row.raw.structure,row);
}
static bool setOne(Trace& x,uintptr_t primary,unsigned which,int value,Observed& row) {
    if (which<3) return false;
    const uintptr_t target=role(x,primary,which);
    if (!target) return false;
    pcall(x.calls);
    // The setter return is not a confirmation of the new value.
    (void)reinterpret_cast<ValueWriter>(callAddress(target))(
        reinterpret_cast<void*>(primary+kViews[5].off),static_cast<int32_t>(value));
    ++row.setters;
    return true;
}

using ChordPage=tr::chordrows390::Page;
struct Row { uintptr_t ref; double seconds; Shape shape; };
struct Data {
    Row rows[tr::kMaxPerList];
    unsigned count,scales;
    wc::IdIndex index;
    void clear() { count=scales=0; index.clear(); }
};
struct Job {
    unsigned pid;
    uintptr_t root,track;
    unsigned long long epoch;
    unsigned nAdd,nRemove;
    Row add[tr::kMaxPerList];
    uintptr_t remove[tr::kMaxPerList];
    wc::IdIndex removals;
};
static Data readback;
static Job request;
static bool integer(std::string_view v,unsigned base,uintptr_t maximum,uintptr_t& n) {
    if (v.empty()) return false;
    n=0;
    for (char c:v) {
        const unsigned digit=c>='0' && c<='9'?static_cast<unsigned>(c-'0'):
            c>='a' && c<='f'?static_cast<unsigned>(c-'a')+10u:base;
        if (digit>=base || digit>maximum || n>(maximum-digit)/base) return false;
        n=n*base+digit;
    }
    return true;
}
static bool split(std::string_view& v,char sep,std::string_view& prefix) {
    const auto i=v.find(sep);
    if (!i || i==v.npos || i+1==v.size()) return false;
    prefix=v.substr(0,i); v.remove_prefix(i+1); return true;
}
static bool takePrefix(std::string_view& v,std::string_view prefix) {
    if (v.substr(0,prefix.size())!=prefix) return false;
    v.remove_prefix(prefix.size()); return true;
}
static bool popRow(std::string_view& v,char sep,std::string_view& token) {
    if (v.find(sep)!=v.npos) return split(v,sep,token);
    token=v; v={}; return !token.empty();
}
static bool parse(const char* wire,bool edit,Job& q) {
    tr::Run r;
    q.nRemove=q.nAdd=0; q.track=0; q.removals.clear();
    if (!wire || !tr::parseScope(wire,r)) return false;
    q.pid=r.pid; q.root=r.root; q.epoch=ws.scopeEpoch;
    if (!edit) return !*wire;
    std::string_view v(wire),f,ids;
    if (!takePrefix(v,":track_ref=") || !split(v,':',f) || !integer(f,16,UINTPTR_MAX,q.track) || !q.track ||
        !takePrefix(v,"remove=") || !split(v,':',ids) || !takePrefix(v,"add=") || v.empty()) return false;
    if (ids!="-") while (!ids.empty()) {
        uintptr_t id=0;
        if (q.nRemove>=tr::kMaxPerList || !popRow(ids,',',f) ||
            !integer(f,16,UINTPTR_MAX,id) || !id || !q.removals.add(id,q.nRemove)) return false;
        q.remove[q.nRemove++]=id;
    }
    if (v!="-") while (!v.empty()) {
        std::string_view row,stamp,k,b;
        if (q.nAdd>=tr::kMaxPerList || !popRow(v,';',row) || !split(row,',',stamp) ||
            !split(row,',',k) || !split(row,',',b) || stamp.size()>=64u) return false;
        char buf[64]={}; memcpy(buf,stamp.data(),stamp.size());
        if (stamp.find_first_not_of("+-.0123456789Ee")!=stamp.npos) return false;
        char* end=nullptr;
        const double t=strtod(buf,&end);
        uintptr_t key=0,bass=0,bits=0;
        if (end!=buf+stamp.size() || !std::isfinite(t) || t<0 ||
            !integer(k,10,11,key) || !integer(b,10,11,bass) || !integer(row,10,2047,bits) || !bits) return false;
        q.add[q.nAdd++]={0,t,{static_cast<int>(key),static_cast<int>(bass),static_cast<int>(bits)}};
    }
    return q.nAdd || q.nRemove;
}
// W11 markers and W9 parts already resolve these common IProjectObject2
// methods. The new view is accepted only if the local slot, RTTI and whole
// existing implementation agree. The edited object is always the new one.
static uintptr_t timeTarget(uintptr_t receiver,bool change) {
    const auto* src=fentry(kArrangeTable,change?"a.marker.MMarkerEvent.setStart":"a.marker.MMarkerEvent.getStart");
    if (!src || src->thisOffset!=32 || static_cast<unsigned>(src->slot)!=(change?21u:20u)) return 0;
    calls::CallTarget row=*src;
    row.id=change?"chord.set_start":"chord.get_start";
    row.rttiClass=kClass; row.vtableRva=kViews[1].vt;
    if (!cg::check(state.report.image,state.base,receiver,&row,true,Reader{}).ok) return 0;
    return state.base+row.targetRva;
}
static const char* scan(const Job& q,ChordPage& p) {
    NativeRegionCacheScope regions;
    tr::verdictCount=0; tr::identityMismatch=false; tr::identityWhy=nullptr; tr::fstringGated=false;
    if (!tr::pinsOk()) return "track_identity_unavailable";
    tr::stackPins=tr::stackPinsOk();
    auto& s=tr::snaps[0];
    if (!tr::walk(s,q.root-cg::kRootInPrimary,true,false,&p)) return s.error?s.error:"track_tree_unavailable";
    if (p.why) return p.why;
    if (q.track && q.track!=p.track) return "chord_track_changed";
    if (!p.track) return nullptr;
    if (!p.owner || !freshProject(q.root,q.epoch)) return "chord_track_no_longer_current";
    return nullptr;
}
static uintptr_t context(const Job& q,const ChordPage& p) {
    const uintptr_t ctx=acquireContext(q.root,p.track);
    if (!ctx) return 0;
    lifeContexts().emplace_back(p.track,ctx);
    uintptr_t evt=0,list=0;
    const uintptr_t primary=ctx-taf::kCtxIfaceInPrimary;
    if (!fgate(kArrangeTable,primary,"a.ctx.owner(memory)",false) ||
        !rdv(primary+taf::kCtxEvent,evt) || evt!=p.track-32 ||
        !rdv(primary+taf::kCtxOwner,list) || list!=p.owner) return 0;
    return ctx;
}
static bool current(const Job& q,const ChordPage& p) {
    uintptr_t c=0;
    return freshProject(q.root,q.epoch) && rdv(p.track-32+taf::kTrackContainer,c) && c==p.owner;
}
static const char* observe(Trace& x,const Job& q,ChordPage& p,Data& got) {
    got.clear();
    if (const char* why=scan(q,p)) return why;
    if (!p.track) return nullptr;
    for (unsigned i=0;i<p.count;++i) if (p.items[i].scale) ++got.scales;
    if (got.scales==p.count) return nullptr;
    const uintptr_t ctx=context(q,p);
    if (!ctx) return "chord_context_unavailable";
    for (unsigned i=0;i<p.count;++i) {
        const auto item=p.items[i]; if (item.scale) continue;
        const uintptr_t event=item.ref-32;
        uintptr_t owner=0;
        if (!rdv(event+mr::kOwner,owner) || owner!=p.owner ||
            !got.index.add(item.ref,got.count)) return "chord_reference_changed";
        const uintptr_t t=timeTarget(item.ref,false);
        if (!t) return "chord_start_reader_unavailable";
        Observed row{};
        if (!getThree(x,event,row)) return "chord_values_unavailable";
        const double stamp=reinterpret_cast<GetTimeFn>(callAddress(t))(
            reinterpret_cast<void*>(item.ref),reinterpret_cast<void*>(ctx));
        pcall(x.calls);
        if (!std::isfinite(stamp)) return "chord_position_unknown";
        got.rows[got.count++]={item.ref,stamp,row.raw};
    }
    return current(q,p)?nullptr:"chord_track_changed_during_read";
}
static const char* put(Trace& x,const Job& q,uintptr_t ctx,Row& row) {
    const uintptr_t broker=state.base+calls::facts::kStaticContextRva+wf::kBrokerInContext;
    const uintptr_t factory=wtarget(broker,"w.broker.lookup");
    if (!factory || !granted(12)) return "chord_factory_unavailable";
    void* out=nullptr;
    suspendNativeRegionCache();
    pcall(x.calls);
    const auto result=reinterpret_cast<LookupFn>(callAddress(factory))(reinterpret_cast<void*>(broker),x.key,&out);
    if (!out) return "chord_creation_refused";
    ++run.ledger.eventsObtained;
    const uintptr_t fresh=reinterpret_cast<uintptr_t>(out);
    // The registration returns the IChordEvent reference. Add consumes that
    // reference on success; removals, positions and stable event ids use @32.
    const uintptr_t event=fresh>264?fresh-264:0, generic=event+32;
    calls::CallTarget drop{};
    if (!event || !viewIs(event,kViews[0]) || !viewIs(event,kViews[1]) || !viewIs(event,kViews[5]) ||
        !setter_guard::detached(event) || !releaseRow(drop,generic)) {
        ++run.ledger.unreleasable; run.ledger.unreleasableWhy="chord_factory_identity_changed";
        return run.ledger.unreleasableWhy;
    }
    auto prepare=[&]() -> const char* {
        if (result || !freshProject(q.root,q.epoch)) return "chord_factory_or_project_changed";
        const uintptr_t start=timeTarget(generic,true);
        if (!start || !timeTarget(generic,false) || !setter_guard::allowed(event,ctx,0,{event,lr.agg}))
            return "chord_start_setter_unavailable";
        pcall(x.calls);
        const auto rcStart=reinterpret_cast<SetTime>(callAddress(start))(
            reinterpret_cast<void*>(generic),reinterpret_cast<void*>(ctx),row.seconds,nullptr);
        if (rcStart) return "chord_start_refused";
        Observed write{};
        if (!setOne(x,event,4,row.shape.key,write) || !setOne(x,event,5,row.shape.bass,write) ||
            !setOne(x,event,3,row.shape.structure,write)) return "chord_value_target_changed";
        if (!setter_guard::detached(event) || !modeIsZero(lr.agg) ||
            wtarget(lr.agg,"w.agg.add")!=lr.tAdd || !freshProject(q.root,q.epoch)) return "chord_insert_scope_changed";
        pcall(x.calls);
        lr.last=reinterpret_cast<AddRemoveFn>(callAddress(lr.tAdd))(
            reinterpret_cast<void*>(lr.agg),reinterpret_cast<void*>(ctx),out);
        if (lr.last) return "chord_insert_refused";
        ++run.ledger.eventsAdded; row.ref=generic;
        return tcmd::queued()?nullptr:"chord_not_queued";
    };
    const char* why=prepare();
    if (!row.ref) {
        if (!setter_guard::detached(event) || !releaseRow(drop,generic)) {
            ++run.ledger.unreleasable; run.ledger.unreleasableWhy="chord_reference_changed";
            return run.ledger.unreleasableWhy;
        }
        pcall(x.calls);
        reinterpret_cast<ReleaseFn>(callAddress(state.base+drop.targetRva))(reinterpret_cast<void*>(generic));
        ++run.ledger.eventsReleased;
    }
    return why;
}
static const char* queue(Trace& x,Job& q,ChordPage& p) {
    if (const char* why=scan(q,p)) return why;
    if (!p.track || p.track!=q.track) return "chord_track_required";
    unsigned found=0;
    for (unsigned i=0;i<p.count;++i) if (!p.items[i].scale && q.removals.at(p.items[i].ref)>=0) ++found;
    if (found!=q.nRemove) return "requested_chord_event_no_longer_on_track";
    if (!wbodiesOf(3) || !lifeAggregate() || !tcmd::emptyAggregate()) return "edit_aggregate_unavailable";
    const uintptr_t ctx=context(q,p);
    if (!ctx) return "chord_context_unavailable";
    for (unsigned i=0;i<q.nRemove;++i) {
        const uintptr_t obj=q.remove[i]-32;
        uintptr_t owner=0;
        if (!rdv(obj+mr::kOwner,owner) || owner!=p.owner || !viewIs(obj,kViews[0]) ||
            !viewIs(obj,kViews[1]) || !tcmd::removeEvent(ctx,obj)) return "chord_remove_refused";
    }
    for (unsigned i=0;i<q.nAdd;++i) {
        if (const char* why=put(x,q,ctx,q.add[i])) return why;
    }
    if (!current(q,p) || !tcmd::queued()) return "chord_edit_target_changed";
    return nullptr;
}
static void hexId(FILE* f,uintptr_t id) {
    if (id) fprintf(f,"\"%llx\"",static_cast<unsigned long long>(id));
    else fputs("null",f);
}
static void emitRead(FILE* f,const ChordPage& p,const Data& data,bool read) {
    fputs(",\"track_ref\":",f); hexId(f,p.track);
    if (!read) { fputs(",\"items\":null,\"scale_count\":null",f); return; }
    fprintf(f,",\"scale_count\":%u,\"items\":[",data.scales);
    for (unsigned i=0;i<data.count;++i) {
        const auto& r=data.rows[i];
        const auto& shape=r.shape;
        const int bass=shape.bass>=24 && shape.bass<=35?shape.bass-24:shape.bass;
        fprintf(f,"%s{\"event_ref\":\"%llx\",\"seconds\":%.17g,\"key\":%d,\"bass\":%d,\"bass_raw\":%d,\"structure\":%d}",
                i?",":"",static_cast<unsigned long long>(r.ref),r.seconds,shape.key,bass,shape.bass,shape.structure);
    }
    fputc(']',f);
}
static void handle(FILE* f,const char* wire,bool edit) {
    if (!needLevel(f,edit?12u:pc::kTransportRung)) return;
    Job& q=request;
    if (!parse(wire,edit,q)) return projectError(f,"chord_scope_or_rows_invalid");
    if (!freshProject(q.root,q.epoch)) return projectError(f,"active_project_changed");
    if (edit) {
        if (!tcmd::begin(f,q.pid,q.root,"chord_scope_required","edit_receipt_pending","active_project_changed","history_busy")) return;
    } else {
        if (const char* why=hostCallRefusal()) return projectError(f,why);
        lifeStart(); gateLogReset();
    }
    struct Busy { Busy() { state.busy=true; } ~Busy() { state.busy=false; } } busy;
    alignas(16) Trace x;
    ChordPage& page=tr::chordrows390::pages[1];
    page.track=0;
    const char* why=nullptr;
    bool read=false, owned=false;
    auto before=[&] {
        preflight(x,q.nAdd!=0);
        if (x.why || x.roleMask!=63) { why=x.why?x.why:"chord_roles_unavailable"; return; }
        if (edit) why=queue(x,q,page);
    };
    if (!H16_GUARD(before,"chord_prepare")) return lifeFault(f,"chord_prepare");
    if (edit) {
        tcmd::Owner o{};
        if (why) lifeFail(why,why);
        if (!lr.error && (!granted(12) || !current(q,page))) lifeFail("chord_scope_changed","project_or_track_changed");
        if (!lr.error) {
            tcmd::claim(o,q.pid);
            swprintf_s(o.label,L"Codex chords %u %llu",q.pid,requestIdNow);
        }
        if (!lifeSubmit(o.label)) return lifeFault(f,"chord_submit");
        if (lr.submitted) {
            owned=tcmd::takeEntry(o);
            fold16::confirmSubmit222(ls.h0,ls.h1,o.label,owned);
            if (lr.error) why=lr.error;
            if (owned) noteOwned(ls.h1);
        } else if (!why) why=lr.error?lr.error:"chord_not_submitted";
    }
    if (!why && (!edit || lr.submitted)) {
        auto after=[&] {
            if (!freshProject(q.root,q.epoch)) why="project_changed_before_chord_readback";
            else why=observe(x,q,page,readback);
            lifeRelease();
        };
        if (!H16_GUARD(after,"chord_read")) return lifeFault(f,"chord_read");
        read=!why;
        if (edit && read) {
            for (unsigned i=0;i<q.nAdd;++i)
                if (readback.index.at(q.add[i].ref)<0) why="submitted_chord_identity_not_observed";
            for (unsigned i=0;i<q.nRemove;++i)
                if (readback.index.at(q.remove[i])>=0) why="removed_chord_still_observed";
        }
    }
    if (!run.ledger.balanced()) {
        keptObject("chord_edit","chord_reference_unbalanced");
        why="chord_reference_unbalanced";
    }
    if (x.calls || lr.submitted) wuse();
    fprintf(f,"\"ok\":%s,\"expected_pid\":%u,\"active_root\":\"%llx\",\"submitted\":%s,"
        "\"history_ownership\":%s,\"independent_readback\":%s,\"submit_count\":%u,\"result_unknown\":%s,"
        "\"project_touched\":%s,\"automatic_retry_allowed\":false,\"error\":",
        jb(!why),q.pid,static_cast<unsigned long long>(q.root),jb(lr.submitted),jb(owned),jb(read),
        lr.submitted?1u:0u,jb(lr.submitted && why),jb(lr.submitted));
    if (why) js(f,why); else fputs("null",f);
    emitRead(f,page,readback,read);
    if (edit) {
        fputs(",\"added_refs\":[",f);
        if (lr.submitted) for (unsigned i=0;i<q.nAdd;++i) { if (i) fputc(',',f); hexId(f,q.add[i].ref); }
        fputs("],\"removed_refs\":[",f);
        if (lr.submitted) for (unsigned i=0;i<q.nRemove;++i) { if (i) fputc(',',f); hexId(f,q.remove[i]); }
        fputc(']',f);
    }
    lifeTail(f);
    fputc('}',f);
}
} } // namespace pr::harmony
// Inside wr after pr::harmony. P400 observed @32 sharing all four time
// methods with W11. This path never substitutes the marker object or ID.
// John's writeArrangerSections removes the section's project-object view
// in the track context. We use that same native remove and W11 mode 0 for edits.
namespace pr {
// Inside wr::pr. Reuse the *actual* exact MPlayRangeEvent by-name row from
// the current class factory. No fallback to a key, another label or address.
namespace factory421 {
static bool hasType(uintptr_t p, uintptr_t rva, const char* name) {
    uintptr_t vt=0;
    const char* why=nullptr;
    return objectAddressOk(p) && rdv(p,vt) && vt==state.base+rva &&
        rc::rttiIs(state.report.image,vt,name,0,Reader{},&why);
}
static bool dataOnly(uintptr_t p) {
    if (!p) return false;
    const char* kind=regionClass(p);
    return !strcmp(kind,"image_readonly_data") || !strcmp(kind,"image_writable_data") ||
           !strcmp(kind,"private_ro") || !strcmp(kind,"private_rw");
}
// Exact class name comparison only. No host names emitted.
static const char* exactName(uintptr_t entry) {
    uintptr_t p=0;
    if (!rdv(entry,p)) return "unreadable";
    if (!p) return "null";
    constexpr const char* shortName="MPlayRangeEvent";
    constexpr const char* fullName="Steinberg::MPlayRangeEvent";
    bool a=true,b=true;
    for (unsigned i=0;i<sizeof("Steinberg::MPlayRangeEvent");++i) {
        char c=0;
        if (p+i<p || !dataOnly(p+i) || !rdv(p+i,c)) return "unreadable";
        if (!i && !c) return "empty";
        a=a && i<sizeof("MPlayRangeEvent") && c==shortName[i];
        b=b && c==fullName[i];
        if (!a && !b) return "different";
        if (!c) return "matched";
    }
    return "different";
}
struct Data420 {
    unsigned matches=0;
    bool hasCreator=false, hasKey=false, nameComplete=false;
    uintptr_t registry=0, table=0, entry=0, creator=0;
    const char* err=nullptr;
};
static const char* named(Data420& x) {
    uintptr_t reg=0,table=0,buckets=0;
    if (!rdv(state.base+wf::kRegistrySingletonRva,reg) || !reg ||
        !hasType(reg,0x483c260,".?AVClassFactory@Steinberg@@") ||
        !rdv(reg+0x10,table) ||
        !hasType(table,0x483c368,".?AV?$THashTable@USorterByName@MetaClasses@Steinberg@@@Steinberg@@"))
        return "registry_by_name_layout";
    unsigned count=0,elements=0,seen=0;
    if (!rdv(table+0x10,count) || !rdv(table+0x20,elements) || !rdv(table+0x28,buckets) ||
        !count || count>65536 || elements>65536 || !objectAddressOk(buckets))
        return "registry_by_name_header";
    uintptr_t target=0;
    for (unsigned i=0;i<count;++i) {
        const auto row=buckets+uintptr_t(i)*0x18;
        unsigned n=0;
        uintptr_t node=0;
        if (!rdv(row,n) || n>elements-seen || !rdv(row+8,node)) return "registry_by_name_bucket";
        for (unsigned j=0;j<n;++j) {
            uintptr_t entry=0,next=0;
            if (!objectAddressOk(node) || !rdv(node,next) || !rdv(node+8,entry) ||
                entry+7<entry || !dataOnly(entry) || !dataOnly(entry+7)) return "registry_by_name_chain";
            const char* tag=exactName(entry);
            if (!strcmp(tag,"unreadable")) return "unreadable_class_label";
            if (!strcmp(tag,"matched")) { ++x.matches; target=entry; }
            ++seen;
            node=next;
        }
        if (node) return "registry_by_name_chain_length";
    }
    if (seen!=elements) return "registry_by_name_size_changed";
    x.nameComplete=true;
    if (x.matches!=1) return nullptr;
    uintptr_t entryPoint=0;
    unsigned char cid[16]={};
    if (strcmp(exactName(target),"matched") || target+wf::kRegCreator+7<target ||
        target+wf::kRegIid+15<target || !dataOnly(target+wf::kRegCreator) ||
        !dataOnly(target+wf::kRegCreator+7) || !rdv(target+wf::kRegCreator,entryPoint) ||
        !dataOnly(target+wf::kRegIid) || !dataOnly(target+wf::kRegIid+15) ||
        !rd(target+wf::kRegIid,cid,16)) return "section_registration_unreadable";
    x.hasCreator=entryPoint && rc::imageClass(state.report.image,entryPoint)==rc::AddressClass::ImageCode;
    x.registry=reg; x.table=table; x.entry=target; x.creator=entryPoint;
    for (auto c:cid) if (c) x.hasKey=true;
    return nullptr;
}

constexpr uintptr_t eventVt=0x42c2f28,genericVt=0x42c32d0;
constexpr const char* name421=".?AVMPlayRangeEvent@Steinberg@@";
static_assert(wf::kRegCreator==0x28 && wf::kRegIid==0x18,"registration layout");
static bool table421(uintptr_t vt,unsigned view) {
    const char* why=nullptr;
    return vtableAddressOk(state.base+vt) &&
        rc::rttiIs(state.report.image,state.base+vt,name421,view,Reader{},&why);
}
static uintptr_t releaseTarget(uintptr_t generic=0) {
    const auto* slot=cg::entry("child[MPlayRangeTrackEvent].generic.release");
    if (!slot || slot->thisOffset!=32 || slot->slot!=2 || !table421(genericVt,32)) return 0;
    calls::CallTarget r=*slot;
    r.id="arranger.section.release";
    r.vtableRva=genericVt; r.rttiClass=name421;
    const uintptr_t vt=state.base+genericVt;
    uintptr_t actual=0;
    if (!rdv(vt+2*sizeof(uintptr_t),actual) || actual!=state.base+r.targetRva) return 0;
    if (generic) return cg::check(state.report.image,state.base,generic,&r,true,Reader{}).ok?actual:0;
    return cg::check(state.report.image,state.base,0,&r,true,Reader{},vt).ok?actual:0;
}
struct Source {
    Data420 registration{};
    uintptr_t release=0;
};
struct Single {
    uintptr_t got=0,primary=0;
    bool attempted=false,returned=false,typed=false,detached=false,released=false;
    int view=-1;
};
static const char* resolve(Source& src) {
    NativeRegionCacheScope regions;
    auto& r=src.registration;
    if (auto err=named(r)) return err;
    if (!r.nameComplete || r.matches!=1 || r.hasKey || !r.hasCreator || !r.entry || !r.creator)
        return "exact_arranger_class_registration_missing";
    if (!table421(eventVt,0) || !(src.release=releaseTarget())) return "section_release_unavailable";
    return nullptr;
}
static bool current(const Source& src) {
    const auto& r=src.registration;
    uintptr_t reg=0,table=0,creator=0;
    return rdv(state.base+wf::kRegistrySingletonRva,reg) && reg==r.registry &&
           rdv(reg+0x10,table) && table==r.table &&
           !strcmp(exactName(r.entry),"matched") &&
           rdv(r.entry+wf::kRegCreator,creator) && creator==r.creator &&
           rc::imageClass(state.report.image,creator)==rc::AddressClass::ImageCode;
}
static bool hasGeneric421(uintptr_t obj) {
    uintptr_t vt=0;
    return obj && obj+32>obj && objectAddressOk(obj+32) && rdv(obj+32,vt) &&
           vt==state.base+genericVt && table421(genericVt,32);
}
static bool identities(const Single& s) {
    return s.primary && hasType(s.primary,eventVt,name421) &&
        hasGeneric421(s.primary) && setter_guard::detached(s.primary);
}
static const char* acquire(const Source& src,Single& s,uintptr_t root,unsigned long long epoch,unsigned& calls) {
    if (!freshProject(root,epoch) || !current(src) || releaseTarget()!=src.release)
        return "section_factory_or_scope_changed";
    // Win16 .174 host16_write_profile.hpp w.broker.lookup: *out = [entry+0x28]().
    // The by-name table contains the precise class. Do not feed a null CID to the broker.
    using Create421=void*(*)();
    suspendNativeRegionCache();
    s.attempted=true;
    pcall(calls);
    void* result=reinterpret_cast<Create421>(callAddress(src.registration.creator))();
    s.returned=true;
    s.got=reinterpret_cast<uintptr_t>(result);
    if (!s.got) return "section_factory_returned_null";
    uintptr_t vt=0;
    if (!objectAddressOk(s.got) || !rdv(s.got,vt)) return "section_unrecognized_reference";
    if (vt==state.base+eventVt) s.view=0;
    else if (vt==state.base+genericVt && s.got>32) s.view=32;
    else return "section_unrecognized_view";
    s.primary=s.got-static_cast<unsigned>(s.view);
    s.typed=hasType(s.primary,eventVt,name421) && hasGeneric421(s.primary);
    s.detached=s.typed && setter_guard::detached(s.primary);
    if (!s.detached) return "section_detachment_unverified";
    return nullptr;
}
static bool release(const Source& src,Single& s,unsigned& calls) {
    if (!s.detached || s.released || !identities(s) || !src.release ||
        releaseTarget(s.primary+32)!=src.release) return false;
    pcall(calls);
    reinterpret_cast<ReleaseFn>(callAddress(src.release))(reinterpret_cast<void*>(s.primary+32));
    s.released=true;
    return true;
}
} // namespace factory421
// Existing P421 exact-name lookup and P440 validated classes only.
// Never cache a factory, class entry or object between project operations.
namespace registry440 {
using factory421::Data420;
using factory421::dataOnly;
using factory421::hasType;
static const char* exact441(uintptr_t entry,unsigned role) {
    uintptr_t p=0;
    if (!rdv(entry,p)) return "unreadable";
    if (!p) return "null";
    constexpr const char* lyricNames[]={"ScLyricAttrib","Scores::NG::ScLyricAttrib","Steinberg::Scores::NG::ScLyricAttrib"};
    constexpr const char* eventNames[]={"MScoreEvent","Steinberg::MScoreEvent"};
    const auto* names=role==0?lyricNames:eventNames;
    unsigned live=role==0?7u:3u;
    for (unsigned i=0;i<sizeof("Steinberg::Scores::NG::ScLyricAttrib") && live;++i) {
        char c=0;
        if (p+i<p || !dataOnly(p+i) || !rdv(p+i,c)) return "unreadable";
        for (unsigned j=0;j<3;++j) if (live&(1u<<j)) {
            if (names[j][i]!=c) live&=~(1u<<j);
            else if (!c) return "matched";
        }
        if (!c) break;
    }
    return "different";
}
static const char* named441(Data420& x,unsigned role) {
    uintptr_t reg=0,table=0,buckets=0;
    if (!rdv(state.base+wf::kRegistrySingletonRva,reg) || !reg ||
        !hasType(reg,0x483c260,".?AVClassFactory@Steinberg@@") ||
        !rdv(reg+0x10,table) ||
        !hasType(table,0x483c368,".?AV?$THashTable@USorterByName@MetaClasses@Steinberg@@@Steinberg@@"))
        return "registry_by_name_layout";
    unsigned count=0,elements=0,seen=0;
    if (!rdv(table+0x10,count) || !rdv(table+0x20,elements) || !rdv(table+0x28,buckets) ||
        !count || count>65536 || elements>65536 || !objectAddressOk(buckets))
        return "registry_by_name_header";
    uintptr_t target=0;
    for (unsigned i=0;i<count;++i) {
        const auto row=buckets+uintptr_t(i)*0x18;
        unsigned n=0;
        uintptr_t node=0;
        if (!rdv(row,n) || n>elements-seen || !rdv(row+8,node)) return "registry_by_name_bucket";
        for (unsigned j=0;j<n;++j) {
            uintptr_t entry=0,next=0;
            if (!objectAddressOk(node) || !rdv(node,next) || !rdv(node+8,entry) ||
                entry+7<entry || !dataOnly(entry) || !dataOnly(entry+7)) return "registry_by_name_chain";
            const char* tag=exact441(entry,role);
            if (!strcmp(tag,"unreadable")) return "unreadable_class_label";
            if (!strcmp(tag,"matched")) { ++x.matches; target=entry; }
            ++seen;
            node=next;
        }
        if (node) return "registry_by_name_chain_length";
    }
    if (seen!=elements) return "registry_by_name_size_changed";
    x.nameComplete=true;
    if (x.matches!=1) return nullptr;
    uintptr_t entryPoint=0;
    unsigned char cid[16]={};
    if (strcmp(exact441(target,role),"matched") || target+wf::kRegCreator+7<target ||
        target+wf::kRegIid+15<target || !dataOnly(target+wf::kRegCreator) ||
        !dataOnly(target+wf::kRegCreator+7) || !rdv(target+wf::kRegCreator,entryPoint) ||
        !dataOnly(target+wf::kRegIid) || !dataOnly(target+wf::kRegIid+15) ||
        !rd(target+wf::kRegIid,cid,16)) return "score_registration_unreadable";
    x.hasCreator=entryPoint && rc::imageClass(state.report.image,entryPoint)==rc::AddressClass::ImageCode;
    x.registry=reg; x.table=table; x.entry=target; x.creator=entryPoint;
    for (auto c:cid) if (c) x.hasKey=true;
    return nullptr;
}


namespace lyricType440=host16::midifeat;
struct Type440 { uintptr_t vt; const char* name; };
static constexpr Type440 types440[]={
    {lyricType440::kLyricAttribVt,".?AVScLyricAttrib@NG@Scores@Steinberg@@"},
    {0x4279940,".?AVScTextAttrib@Scores@Steinberg@@"},
    {lyricType440::kScoreEventVt0,lyricType440::kScoreEventClass}
};
static uintptr_t primaryRelease440(unsigned k,uintptr_t obj) {
    const auto& t=types440[k];
    if (obj) return artq433::releaseTarget433(obj,t.vt,t.name);
    const auto* direct=wentry("w.curve.simpleRelease");
    uintptr_t fn=0;
    const auto vt=state.base+t.vt;
    if (!direct || direct->thisOffset || direct->slot!=2 || !vtableAddressOk(vt) ||
        !rdv(vt+2*sizeof(uintptr_t),fn)) return 0;
    const calls::CallTarget* use=direct;
    if (fn!=state.base+use->targetRva) {
        use=nullptr;
        for (const auto& alt:host16::project_profile::kProjectTargets) {
            if (!strcmp(alt.id,"p.file.release[FNPath]") && alt.bodyRva==direct->bodyRva &&
                alt.bodyFnv==direct->bodyFnv && !alt.thisOffset && alt.slot==2 &&
                fn==state.base+alt.targetRva) {use=&alt; break;}
        }
    }
    if (!use) return 0;
    auto row=*use;
    row.id="lab.score.primary.release440"; row.rttiClass=t.name; row.vtableRva=t.vt;
    return cg::check(state.report.image,state.base,0,&row,true,Reader{},vt).ok?fn:0;
}
static bool releaseMethod440(unsigned k,uintptr_t obj,uintptr_t& method,unsigned& offset) {
    offset=0;
    method=primaryRelease440(k,obj);
    return method!=0;
}
static bool exact440(unsigned k,uintptr_t primary) {
    const auto& role=types440[k];
    if (!primary || !mr::heapObject(primary) || !hasType(primary,role.vt,role.name)) return false;
    return k!=2 || (mr::vtIs(primary,32,lyricType440::kScoreEventVt32,role.name,32) &&
                    mr::vtIs(primary,64,lyricType440::kScoreEventVt64,role.name,64));
}

struct Fresh441 {
    uintptr_t object=0,release=0;
    unsigned offset=0;
};
struct Source441 {
    Data420 reg{};
    uintptr_t release=0;
    unsigned offset=0,role=0;
};
static const char* lost441(const char* why) {
    ++run.ledger.unreleasable;
    run.ledger.unreleasableWhy=why;
    return why;
}
static bool current441(const Source441& src) {
    const auto& r=src.reg;
    uintptr_t reg=0,table=0,creator=0;
    return (src.role==0 || src.role==2) && r.nameComplete && r.matches==1 && r.hasCreator &&
        !r.hasKey && r.entry && r.creator && src.release &&
        rdv(state.base+wf::kRegistrySingletonRva,reg) && reg==r.registry &&
        rdv(reg+0x10,table) && table==r.table &&
        !strcmp(exact441(r.entry,src.role),"matched") &&
        rdv(r.entry+wf::kRegCreator,creator) && creator==r.creator &&
        rc::imageClass(state.report.image,creator)==rc::AddressClass::ImageCode;
}
static const char* resolve441(unsigned role,Source441& src) {
    if (role!=0 && role!=2) return "unrecognized_score_factory";
    NativeRegionCacheScope scope;
    src=Source441{};
    src.role=role;
    if (auto why=named441(src.reg,role)) return why;
    if (!releaseMethod440(role,0,src.release,src.offset) || !current441(src))
        return "score_factory_or_release_unavailable";
    return nullptr;
}
static bool valid441(const Fresh441& f,unsigned role,uint32_t expected) {
    uint32_t refs=0;
    uintptr_t release=0;
    unsigned offset=0;
    return f.object && f.release && exact440(role,f.object) &&
        artq433::references433(f.object,refs) && refs==expected &&
        (role!=2 || setter_guard::detached(f.object)) &&
        releaseMethod440(role,f.object,release,offset) && release==f.release && offset==f.offset;
}
static const char* acquire441(uintptr_t root,uint64_t epoch,const Source441& src,Fresh441& f) {
    if (f.object || !freshProject(root,epoch) || !current441(src)) return "score_factory_or_project_changed";
    const auto k=src.role;
    using Make441=void*(*)();
    suspendNativeRegionCache();
    wcall(); ++run.calls;
    const auto got=reinterpret_cast<uintptr_t>(reinterpret_cast<Make441>(callAddress(src.reg.creator))());
    if (!got) return "score_factory_returned_null";
    if (k==2) ++run.ledger.eventsObtained;
    Fresh441 item{};
    item.offset=src.offset; item.release=src.release;
    const unsigned view=k==0?0u:0u;
    if (got<=view || !objectAddressOk(got)) return lost441("score_factory_reference_invalid");
    item.object=got-view;
    if (!valid441(item,k,1)) return lost441("score_factory_reference_unverified");
    f=item;
    return nullptr;
}
static bool drop441(Fresh441& f,unsigned role,uint32_t expected) {
    if (!valid441(f,role,expected)) {
        lost441("score_factory_release_unverified");
        return false;
    }
    suspendNativeRegionCache();
    wcall(); ++run.calls;
    reinterpret_cast<ReleaseFn>(callAddress(f.release))(reinterpret_cast<void*>(f.object+f.offset));
    if (role==2) ++run.ledger.eventsReleased;
    f=Fresh441{};
    return true;
}
static const char* acquireScore441(uintptr_t root,uint64_t epoch,Fresh441& f) {
    Source441 source{};
    if (auto why=resolve441(2,source)) return why;
    return acquire441(root,epoch,source,f);
}
static bool dropScore441(Fresh441& f) {return drop441(f,2,1);}
} // namespace registry440



}
namespace pr { namespace ranges420 {
constexpr uintptr_t primary=0x42c2f28, generic=0x42c32d0;
constexpr const char* sectionName=".?AVMPlayRangeEvent@Steinberg@@";
struct Delta {
    uintptr_t ref;
    bool hasStart,hasEnd;
    double start,end;
    double priorStart,priorLength;
    bool move,resize,rename;
    const wchar_t* priorName;
    const char* label;
    size_t labelBytes;
};
struct Request420 {
    unsigned pid;
    unsigned long long epoch;
    uintptr_t root,track;
    bool erase,create,withOrder435;
    unsigned count;
    Delta changes[tr::kMaxPerList];
    wc::IdIndex unique;
};
struct Timed { uintptr_t ref; double start,length; const wchar_t* name; const char* nameIssue; };
struct Sections {
    uintptr_t track,owner;
    unsigned count;
    Timed times[tr::kMaxPerList];
    wc::IdIndex index;
    void clear() { track=owner=count=0; index.clear(); }
};
static Request420 input420;
static Sections view420;
static bool field(std::string_view s,bool& present,double& value) {
    present=s!="-";
    return !present || markerSeconds(s.data(),s.size(),value);
}
static bool parse420(const char* wire,bool change,Request420& q) {
    tr::Run r;
    q.count=0; q.track=0; q.withOrder435=q.erase=q.create=false; q.unique.clear();
    if (!wire || !tr::parseScope(wire,r)) return false;
    q.pid=r.pid; q.epoch=ws.scopeEpoch; q.root=r.root;
    if (!change) {
        q.withOrder435=!strcmp(wire,":order=1");
        return q.withOrder435 || !*wire;
    }
    using namespace harmony;
    std::string_view v(wire),ref;
    if (!takePrefix(v,":track_ref=") || !split(v,':',ref) ||
        !integer(ref,16,UINTPTR_MAX,q.track) || !q.track) return false;
    q.erase=takePrefix(v,"remove=");
    q.create=!q.erase && takePrefix(v,"add=");
    if (!q.create && !q.erase && !takePrefix(v,"geometry=")) return false;
    if (v.empty() || v.back()==';') return false;
    while (!v.empty()) {
        std::string_view row,stamp;
        if (q.count>=tr::kMaxPerList || !popRow(v,';',row)) return false;
        Delta d{};
        if (q.create) {
            std::string_view first,last;
            if (!split(row,',',first) || !split(row,',',last) ||
                !markerSeconds(first.data(),first.size(),d.start) ||
                !markerSeconds(last.data(),last.size(),d.end) ||
                !(d.end>d.start) || !std::isfinite(d.end-d.start)) return false;
            wchar_t text[256]={};
            if (row!="_" && !markerDescription(row.data(),row.size(),text)) return false;
            d.label=row.data(); d.labelBytes=row.size();
            q.changes[q.count++]=d;
            continue;
        }
        if (q.erase) ref=row;
        else {
            if (!split(row,',',ref) || !split(row,',',stamp) || !field(stamp,d.hasStart,d.start)) return false;
            auto end=row;
            if (row.find(',')!=row.npos) {
                wchar_t name[256]={};
                if (!split(row,',',end) || !markerDescription(row.data(),row.size(),name)) return false;
                d.label=row.data(); d.labelBytes=row.size();
            }
            if (!field(end,d.hasEnd,d.end) || (!d.hasStart && !d.hasEnd && !d.labelBytes)) return false;
        }
        if (!integer(ref,16,UINTPTR_MAX,d.ref) || d.ref<=32 || !q.unique.add(d.ref,q.count)) return false;
        q.changes[q.count++]=d;
    }
    return q.count!=0;
}
// Reuse a verified implementation only on the exact MPlayRangeEvent view.
// P400 reported equality. Recheck the current slot, class and implementation.
static uintptr_t method(uintptr_t receiver,unsigned slot) {
    const auto& ids=kMarkerIds[1];
    const char* id=slot==11?ids.setName:slot==20?ids.getStart:slot==21?ids.setStart:slot==22?ids.getLength:slot==23?ids.setLength:nullptr;
    if (!id) return 0;
    const auto* src=fentry(kArrangeTable,id);
    if (!src || src->thisOffset!=32 || static_cast<unsigned>(src->slot)!=slot ||
        !src->rttiClass || strcmp(src->rttiClass,".?AVMRangeMarkerEvent@Steinberg@@")) return 0;
    calls::CallTarget row=*src;
    row.id="arranger.section.time";
    row.rttiClass=sectionName; row.vtableRva=generic;
    return cg::check(state.report.image,state.base,receiver,&row,true,Reader{}).ok?
           state.base+row.targetRva:0;
}
static bool inScope(const Request420& q,const Sections& v) {
    uintptr_t owner=0,vt=0;
    return v.track>32 && v.owner && freshProject(q.root,q.epoch) &&
        rdv(v.track,vt) && vt==state.base+0x42c47a8 &&
        rdv(v.track-32+taf::kTrackContainer,owner) && owner==v.owner;
}
static bool belongs(const Sections& v,uintptr_t ref) {
    uintptr_t vt=0,at=0,owner=0;
    return ref>32 && rdv(ref-32,vt) && vt==state.base+primary && rdv(ref,at) && at==state.base+generic &&
        rdv(ref-32+mr::kOwner,owner) && owner==v.owner;
}
static const char* scan(const Request420& q,Sections& v) {
    v.clear();
    NativeRegionCacheScope regions;
    tr::verdictCount=0; tr::identityMismatch=false; tr::identityWhy=nullptr; tr::fstringGated=false;
    if (!tr::pinsOk()) return "track_identity_unavailable";
    tr::stackPins=tr::stackPinsOk();
    auto& s=tr::snaps[0];
    if (!tr::walk(s,q.root-cg::kRootInPrimary,true,false,nullptr,true))
        return s.error?s.error:"track_tree_unavailable";
    const unsigned a=s.arranger394;
    if (!a) return q.track?"arranger_track_no_longer_present":nullptr;
    if (a>=s.count) return "arranger_track_ambiguous";
    const auto& t=tr::nodeAt(s,a);
    tr::order394::Verify394 type;
    if (t.kind!=tr::Kind::Track || !type.type(0,t.obj,0x42c4920,".?AVMPlayRangeTrackEvent@Steinberg@@",424))
        return "arranger_track_identity";
    v.track=t.obj+32;
    if (q.track && q.track!=v.track) return "arranger_track_changed";
    if (!t.iterator || t.childrenWhy || !rdv(t.obj+taf::kTrackContainer,v.owner) || !inScope(q,v))
        return "arranger_list_unavailable";
    for (unsigned i=a+1;i<s.count;++i) {
        const auto& child=tr::nodeAt(s,i);
        if (child.parent!=static_cast<int>(a)) break;
        const uintptr_t ref=child.obj+32;
        if (v.count>=tr::kMaxPerList || !type.type(1,child.obj,primary,sectionName) ||
            !type.type(2,child.obj,generic,sectionName,32) || !belongs(v,ref) || !v.index.add(ref,v.count))
            return "arranger_section_identity";
        v.times[v.count++]={ref,0,0,nullptr,nullptr};
    }
    return nullptr;
}
static uintptr_t getContext(const Request420& q,const Sections& v) {
    const uintptr_t ctx=acquireContext(q.root,v.track);
    if (!ctx) return 0;
    lifeContexts().emplace_back(v.track,ctx);
    const uintptr_t base=ctx-taf::kCtxIfaceInPrimary;
    uintptr_t owner=0,event=0;
    if (!fgate(kArrangeTable,base,"a.ctx.owner(memory)",false) ||
        !rdv(base+taf::kCtxEvent,event) || event!=v.track-32 ||
        !rdv(base+taf::kCtxOwner,owner) || owner!=v.owner || !inScope(q,v)) return 0;
    return ctx;
}
static const char* times420(const Sections& v,uintptr_t ctx,Timed& t,unsigned& calls) {
    const auto a=method(t.ref,20), b=method(t.ref,22);
    if (!a || !b || !belongs(v,t.ref)) return "arranger_time_method_changed";
    auto* p=reinterpret_cast<void*>(t.ref);
    auto* c=reinterpret_cast<void*>(ctx);
    pcall(calls);
    t.start=reinterpret_cast<GetTimeFn>(callAddress(a))(p,c);
    if (!belongs(v,t.ref)) return "arranger_changed_during_read";
    pcall(calls);
    t.length=reinterpret_cast<GetTimeFn>(callAddress(b))(p,c);
    if (!std::isfinite(t.start) || !std::isfinite(t.length) || !std::isfinite(t.start+t.length))
        return "arranger_time_unavailable";
    return nullptr;
}
// Existing mode-zero scope only, freshly owned MPlayRangeEvent, no detour
// through the marker factory. Returned reference transferred exactly once.
static const char* addOne(const Request420& q, const Sections& v, uintptr_t ctx,
                          const factory421::Source& src, Delta& d, unsigned& calls) {
    factory421::Single s{};
    if (!inScope(q,v) || !setter_guard::mode0(lr.agg)) return "arranger_insert_scope_changed";
    const char* err=factory421::acquire(src,s,q.root,q.epoch,calls);
    if (s.got) ++run.ledger.eventsObtained;
    // A prior Add may own the only reference while its event remains
    // detached. Never initialize or release that event as a new one.
    if (s.primary && (q.unique.at(s.primary+32)>=0 || v.index.at(s.primary+32)>=0)) {
        ++run.ledger.unreleasable;
        run.ledger.unreleasableWhy="section_factory_reference_already_owned";
        return run.ledger.unreleasableWhy;
    }
    auto stage=[&]() -> const char* {
        if (s.view!=0 || !s.detached || !s.typed) return "section_factory_view_changed";
        const uintptr_t ref=s.primary+32;
        auto valid=[&]{
            return inScope(q,v) && factory421::identities(s) &&
                   setter_guard::allowed(s.primary,ctx,0,{s.primary,lr.agg});
        };
        auto time=[&](unsigned slot,double value){
            const auto fn=method(ref,slot);
            if (!fn || !valid()) return false;
            pcall(calls);
            lr.last=reinterpret_cast<SetTime>(callAddress(fn))(reinterpret_cast<void*>(ref),
                reinterpret_cast<void*>(ctx),value,nullptr);
            return lr.last==0;
        };
        if (!time(21,d.start) || !time(23,d.end-d.start)) return "detached_section_time_refused";
        if (std::string_view(d.label,d.labelBytes)!="_") {
            wchar_t label[256]={};
            if (!markerDescription(d.label,d.labelBytes,label)) return "arranger_name_invalid";
            const auto fn=method(ref,11);
            if (!fn || !valid()) return "detached_section_name_unavailable";
            pcall(calls);
            lr.last=reinterpret_cast<SetNameFn>(callAddress(fn))(reinterpret_cast<void*>(ref),
                reinterpret_cast<void*>(ctx),label,nullptr);
            if (lr.last) return "detached_section_name_refused";
        }
        if (!valid() || !lr.tAdd || wtarget(lr.agg,"w.agg.add")!=lr.tAdd) return "arranger_add_unavailable";
        // John hands the factory's original FUnknown to Insert, like our chord path.
        pcall(calls);
        lr.last=reinterpret_cast<AddRemoveFn>(callAddress(lr.tAdd))(
            reinterpret_cast<void*>(lr.agg),reinterpret_cast<void*>(ctx),reinterpret_cast<void*>(s.got));
        if (lr.last) return "arranger_add_refused";
        ++run.ledger.eventsAdded;
        d.ref=ref;
        return nullptr;
    };
    if (!err) err=stage();
    if (s.got && !d.ref) {
        if (!factory421::release(src,s,calls)) {
            ++run.ledger.unreleasable;
            run.ledger.unreleasableWhy="section_ownership_changed";
            return run.ledger.unreleasableWhy;
        }
        ++run.ledger.eventsReleased;
    }
    return err;
}
// Exact MPlayRangeEvent instance, borrowed IProjectObject2::Name. Slot 10
// matches the verified .174 getter (P400 r09). Never infer +0x58 from a marker.
// This is not the project-tree track census. Names only on explicit section requests.
struct Names423 {
    unsigned used;
    wchar_t text[tr::kNamePool];
};
static const char* sectionName423(const Sections& v,uintptr_t ref,unsigned& calls,
                                  Names423& pool,const wchar_t*& out) {
    out=nullptr;
    if (pool.used>=tr::kNamePool) return "section_name_buffer_full";
    const auto* src=cg::entry("child[MPlayRangeTrackEvent].generic.name");
    if (!src || src->thisOffset!=32 || src->slot!=10 || !src->callable ||
        !src->rttiClass || strcmp(src->rttiClass,".?AVMPlayRangeTrackEvent@Steinberg@@"))
        return "section_name_role_unavailable";
    calls::CallTarget role=*src;
    role.id="arranger.section.name";
    role.rttiClass=sectionName; role.vtableRva=generic;
    if (!belongs(v,ref) || !cg::check(state.report.image,state.base,ref,&role,true,Reader{}).ok)
        return "section_name_receiver_changed";
    // The shared getter forwards to slot 55 of the *section*. This is an
    // ordinary getter, not a call to the primary implementation by address.
    uintptr_t method55=0;
    if (!rdv(state.base+primary+55*sizeof(uintptr_t),method55) ||
        rc::imageClass(state.report.image,method55)!=rc::AddressClass::ImageCode)
        return "section_name_dispatch_unavailable";
    suspendNativeRegionCache();
    pcall(calls);
    const auto* borrowed=reinterpret_cast<NameFn>(callAddress(state.base+role.targetRva))(reinterpret_cast<void*>(ref));
    if (!borrowed) return "section_name_null";
    const auto p=reinterpret_cast<uintptr_t>(borrowed);
    if (p%alignof(wchar_t)) return "section_name_alignment";
    NativeRegionCacheScope regions;
    const unsigned first=pool.used;
    for (unsigned i=0;i<tr::kNamePool-first;++i) {
        const uintptr_t u=p+i*sizeof(wchar_t);
        wchar_t ch=0;
        if (u<p || ((!i || !(u&4095u)) && !factory421::dataOnly(u)) || !rdv(u,ch))
            return "section_name_unreadable";
        pool.text[first+i]=ch;
        if (!ch) {
            out=pool.text+first;
            pool.used=first+i+1;
            return nullptr;
        }
    }
    return "section_name_buffer_full";
}
static const char* collectNames(const Request420& q,Sections& v,unsigned& calls) {
    static Names423 pool;
    pool.used=0;
    for (unsigned i=0;i<v.count;++i) {
        auto& r=v.times[i];
        if (!inScope(q,v) || !belongs(v,r.ref)) return "arranger_section_changed";
        r.nameIssue=sectionName423(v,r.ref,calls,pool,r.name);
        if (!belongs(v,r.ref)) return "arranger_section_changed";
    }
    return nullptr;
}

static const char* inspect(const Request420& q,Sections& v,unsigned& calls) {
    if (auto why=scan(q,v)) return why;
    if (q.withOrder435) tr::order394::collect(tr::snaps[0],0);
    if (!v.count) {
        if (q.withOrder435) tr::order394::collect(tr::snaps[0],1);
        return nullptr;
    }
    const auto ctx=getContext(q,v);
    if (!ctx) return "arranger_context_changed";
    for (unsigned i=0;i<v.count;++i)
        if (auto why=times420(v,ctx,v.times[i],calls)) return why;
    if (auto why=collectNames(q,v,calls)) return why;
    if (q.withOrder435) tr::order394::collect(tr::snaps[0],1);
    return inScope(q,v)?nullptr:"arranger_track_changed";
}
static bool changeTime(const Sections& v,uintptr_t ctx,uintptr_t ref,unsigned slot,double value,unsigned& calls) {
    const auto fn=method(ref,slot);
    if (!fn || !belongs(v,ref) || !setter_guard::allowed(ref-32,ctx,lr.agg,{})) return false;
    pcall(calls);
    lr.last=reinterpret_cast<SetTime>(callAddress(fn))(reinterpret_cast<void*>(ref),
            reinterpret_cast<void*>(ctx),value,reinterpret_cast<void*>(lr.agg));
    return !lr.last; // Aggregate presence says nothing about this one setter.
}
// Same W11 SetName role as detached P422 sections. An attached event always
// receives the live mode-zero aggregate, so the host owns undo with the time edit.
static bool renameSection423(const Request420& q,const Sections& v,uintptr_t ctx,uintptr_t ref,
                             const wchar_t* text,unsigned& calls) {
    const auto fn=method(ref,11);
    if (!fn || !inScope(q,v) || !belongs(v,ref) || !setter_guard::allowed(ref-32,ctx,lr.agg,{}))
        return false;
    pcall(calls);
    lr.last=reinterpret_cast<SetNameFn>(callAddress(fn))(reinterpret_cast<void*>(ref),
        reinterpret_cast<void*>(ctx),text,reinterpret_cast<void*>(lr.agg));
    return !lr.last;
}
static bool matched423(const Delta& d,const Timed& seen) {
    wchar_t target[256]={};
    return seen.name && markerDescription(d.label,d.labelBytes,target) && !wcscmp(target,seen.name);
}

static const char* prepare(Request420& q,Sections& v,unsigned& calls,unsigned& attempted,unsigned& at) {
    static Names423 prior;
    prior.used=0;
    if (auto why=scan(q,v)) return why;
    factory421::Source src{};
    if (q.create) {
        if (auto why=factory421::resolve(src)) return why;
    } else for (at=0;at<q.count;++at)
        if (v.index.at(q.changes[at].ref)<0) return "arranger_section_no_longer_on_track";
    if (!wbodiesOf(3) || !lifeAggregate() || !tcmd::emptyAggregate()) return "arranger_aggregate_unavailable";
    const auto ctx=getContext(q,v);
    if (!ctx) return "arranger_context_changed";
    for (at=0;at<q.count;++at) {
        Delta& d=q.changes[at];
        if (q.create) {
            if (auto why=addOne(q,v,ctx,src,d,calls)) return why;
            if (!q.unique.add(d.ref,at)) return "repeated_arranger_add_reference";
            ++attempted;
            continue;
        }
        if (!inScope(q,v) || !belongs(v,d.ref)) return "arranger_section_changed";
        if (q.erase) {
            if (!tcmd::removeEvent(ctx,d.ref-32)) return "arranger_remove_refused";
        } else {
            auto& row=v.times[v.index.at(d.ref)];
            if (auto why=times420(v,ctx,row,calls)) return why;
            const double start=d.hasStart?d.start:row.start;
            const double length=d.hasEnd?d.end-start:row.length;
            if ((d.hasStart || d.hasEnd) && (!std::isfinite(length) || !std::isfinite(start+length) || !(length>0)))
                return "invalid_arranger_span";
            const bool move=d.hasStart && row.start!=start;
            const bool resize=d.hasEnd && d.end!=start+row.length && length!=row.length;
            d.priorStart=row.start; d.priorLength=row.length;
            d.move=move; d.resize=resize;
            wchar_t label[256]={};
            if (d.labelBytes) {
                if (!markerDescription(d.label,d.labelBytes,label)) return "arranger_name_invalid";
                (void)sectionName423(v,d.ref,calls,prior,d.priorName);
                if (!inScope(q,v) || !belongs(v,d.ref)) return "arranger_section_changed";
                d.rename=!d.priorName || wcscmp(label,d.priorName)!=0;
            }
            if (!move && !resize && !d.rename) continue;
            if (move && !changeTime(v,ctx,d.ref,21,start,calls)) return "arranger_start_refused";
            if (resize && !changeTime(v,ctx,d.ref,23,length,calls)) return "arranger_length_refused";
            if (d.rename && !renameSection423(q,v,ctx,d.ref,label,calls)) return "arranger_name_refused";
        }
        ++attempted;
    }
    if (!inScope(q,v)) return "arranger_target_changed";
    return !attempted || tcmd::queued()?nullptr:"empty_arranger_edit_aggregate";
}
static void handle(FILE* f,const char* wire,bool edit) {
    if (!needLevel(f,edit?12u:pc::kTransportRung)) return;
    auto& q=input420;
    if (!parse420(wire,edit,q)) return projectError(f,"arranger_scope_or_rows_invalid");
    if (!freshProject(q.root,q.epoch)) return projectError(f,"active_project_changed");
    if (edit) {
        if (!tcmd::begin(f,q.pid,q.root,"arranger_scope_required","edit_receipt_pending","active_project_changed","history_busy")) return;
    } else {
        if (const char* why=hostCallRefusal()) return projectError(f,why);
        lifeStart(); gateLogReset();
    }
    struct Busy { Busy() { state.busy=true; } ~Busy() { state.busy=false; } } busy;
    bool owned=false,read=false;
    const char* why=nullptr;
    unsigned calls=0,attempted=0,changed=0,missed=0,at=q.count;
    auto& data=view420;
    if (edit) {
        auto plan=[&]{ why=prepare(q,data,calls,attempted,at); };
        if (!H16_GUARD(plan,"arranger_prepare")) return lifeFault(f,"arranger_prepare");
        if (why) lifeFail(why,why);
        tcmd::Owner o{};
        if (!lr.error && attempted) {
            if (!granted(12) || !inScope(q,data)) lifeFail("arranger_scope_changed","project_or_track_changed");
            else {
                tcmd::claim(o,q.pid);
                swprintf_s(o.label,L"Codex arranger %u %llu",q.pid,requestIdNow);
            }
        }
        if (lr.error || !attempted) {
            auto release=[&]{ lifeRelease(); };
            if (!H16_GUARD(release,"arranger_discard")) return lifeFault(f,"arranger_discard");
            if (lr.error && !why) why=lr.error;
        } else {
            if (!lifeSubmit(o.label)) return lifeFault(f,"arranger_submit");
            if (lr.submitted) {
                owned=tcmd::takeEntry(o);
                fold16::confirmSubmit222(ls.h0,ls.h1,o.label,owned);
                if (owned) noteOwned(ls.h1);
            }
            if (lr.error || !lr.submitted) why=lr.error?lr.error:"arranger_not_submitted";
        }
    }
    if (!why) {
        auto after=[&]{
            if (!freshProject(q.root,q.epoch)) why="project_changed_before_arranger_readback";
            else why=inspect(q,data,calls);
            lifeRelease();
        };
        if (!H16_GUARD(after,"arranger_read")) return lifeFault(f,"arranger_read");
        read=!why;
        // An aggregate may exist even if later setters queued nothing. Count
        // effects only in the already collected, ID-keyed final inventory.
        if (read && edit) for (unsigned i=0;i<q.count;++i) {
            const auto& d=q.changes[i];
            const int j=data.index.at(d.ref);
            if (q.erase) {
                if (j<0) ++changed;
                else ++missed;
                continue;
            }
            if (j<0) { why="arranger_section_identity_changed"; at=i; break; }
            if (q.create) {
                ++changed; // Added ID exists, even when its returned range is unusable.
                if (!(data.times[j].length>0 &&
                      data.times[j].start+data.times[j].length>data.times[j].start)) ++missed;
                continue;
            }
            const auto& observed=data.times[j];
            const bool moved=d.move && observed.start!=d.priorStart;
            const bool resized=d.resize && observed.length!=d.priorLength;
            const bool named=d.rename && matched423(d,observed);
            const bool renamed=d.rename && observed.name && (d.priorName ? wcscmp(d.priorName,observed.name)!=0 : named);
            if (moved || resized || renamed) ++changed;
            if ((d.rename && !named) || (d.move && !moved) || (d.resize && !resized &&
                observed.start+observed.length!=d.end)) ++missed;
        }
    }
    if (!run.ledger.balanced()) { keptObject("arranger_edit","arranger_reference_unbalanced"); why="arranger_reference_unbalanced"; }
    if (calls || lr.submitted) wuse();
    const bool measured=read && !why;
    const char* error=why?why:missed?"arranger_requested_change_not_observed":nullptr;
    fprintf(f,"\"ok\":%s,\"expected_pid\":%u,\"active_root\":\"%llx\",\"submitted\":%s,"
              "\"history_ownership\":%s,\"independent_readback\":%s,\"submit_count\":%u,"
              "\"result_unknown\":%s,\"project_touched\":%s,\"automatic_retry_allowed\":false,"
              "\"attempted_count\":%u,\"changed_count\":",jb(!error),q.pid,static_cast<unsigned long long>(q.root),
              jb(lr.submitted),jb(owned),jb(read),lr.submitted?1u:0u,jb(lr.submitted && why),jb(lr.submitted),
              lr.submitted?attempted:0u);
    if (measured || !lr.submitted) fprintf(f,"%u",lr.submitted?changed:0u); else fputs("null",f);
    if (edit && measured) {
        fprintf(f,",\"incomplete_count\":%u,\"%s\":[",missed,q.create?"added":"before");
        for (unsigned i=0;i<q.count;++i) {
            const auto& d=q.changes[i];
            fprintf(f,"%s{\"event_ref\":\"%llx\"",i?",":"",static_cast<unsigned long long>(d.ref));
            if (!q.erase && !q.create) fprintf(f,",\"start_seconds\":%.17g,\"length_seconds\":%.17g,"
                "\"move\":%s,\"resize\":%s",d.priorStart,d.priorLength,jb(d.move),jb(d.resize));
            if (!q.erase && !q.create && d.labelBytes) {
                fprintf(f,",\"rename\":%s,\"name\":",jb(d.rename));
                if (d.priorName) jw(f,d.priorName); else fputs("null",f);
            }
            fputc('}',f);
        }
        fputc(']',f);
    }
    fputs(",\"failed_index\":",f);
    if (why && at<q.count) fprintf(f,"%u",at); else fputs("null",f);
    fputs(",\"error\":",f);
    if (error) js(f,error); else fputs("null",f);
    fputs(",\"track_ref\":",f); harmony::hexId(f,data.track);
    fputs(",\"sections\":",f);
    if (!read) fputs("null",f);
    else {
        fputc('[',f);
        for (unsigned i=0;i<data.count;++i) {
            const auto& row=data.times[i];
            fprintf(f,"%s{\"event_ref\":\"%llx\",\"start_seconds\":%.17g,\"end_seconds\":%.17g,\"length_seconds\":%.17g,\"name\":",
                    i?",":"",static_cast<unsigned long long>(row.ref),row.start,row.start+row.length,row.length);
            if (row.name) jw(f,row.name); else fputs("null",f);
            if (row.nameIssue) { fputs(",\"name_issue\":",f); js(f,row.nameIssue); }
            fputc('}',f);
        }
        fputc(']',f);
    }
    if (!edit && q.withOrder435 && measured) tr::order394::emit(f);
    lifeTail(f);
    fputc('}',f);
}
} } // pr::ranges420

// Inside wr after tcmd and pr::harmony. A lyric is its own MScoreEvent.
// Resolve by ID in the active Part, never by note timing or by a supplied pointer.
namespace pr { namespace lyrics426 {
namespace mf=host16::midifeat;
struct Label {
    size_t offset;
    unsigned length;
    bool truncated;
};
struct Metadata441 {
    uintptr_t attr;
    uint64_t others;
    double local;
    uint32_t type,duration;
    bool muted;
};
struct Change {
    Metadata441 meta{};
    uintptr_t replacement=0;
    bool sameContent=true, sameFields=true, replaced=false;
    uintptr_t id, event;
    Label wanted,before,after;
    bool needs,found;
};
struct Packet {
    unsigned pid,count,requested,at;
    uintptr_t root,part,partEvent,data;
    uint64_t epoch;
    double when;
    bool hasWhen;
    size_t used;
    host16_rows::Table<Change> rows;
    host16_rows::Table<char> bytes;
    host16_rows::Table<wchar_t> text;
    wc::IdIndex ids;
};
static Packet input426;
static const wchar_t* text(const Packet& q,const Label& l) { return &q.text[l.offset]; }
static bool same(const Packet& q,const Label& a,const Label& b) {
    return !a.truncated && !b.truncated && a.length==b.length &&
        !memcmp(text(q,a),text(q,b),a.length*sizeof(wchar_t));
}
static wchar_t* reserve(Packet& q,Label& l,size_t n) {
    if (n>INT32_MAX || q.used>SIZE_MAX/sizeof(wchar_t)-1-n || !q.text.room(q.used+n+1)) return nullptr;
    l={q.used,static_cast<unsigned>(n),false};
    q.used+=n+1;
    q.text[l.offset+n]=0;
    return &q.text[l.offset];
}
static bool utf8Label(Packet& q,std::string_view hex,Label& l) {
    if (hex=="-") return reserve(q,l,0)!=nullptr;
    const size_t n=hex.size()/2;
    if (!n || n>INT32_MAX || (hex.size()&1) || !q.bytes.room(n)) return false;
    for (size_t i=0;i<n;++i) {
        uint64_t b=0;
        if (!wc::parseHex64(hex.data()+2*i,2,b) || !b) return false;
        q.bytes[i]=static_cast<char>(b);
    }
    const auto length=static_cast<int>(n);
    const int size=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,&q.bytes[0],length,nullptr,0);
    if (size<=0) return false;
    auto* p=reserve(q,l,static_cast<size_t>(size));
    return p && MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,&q.bytes[0],length,p,size)==size;
}
static bool parse426(const char* wire,Packet& q) {
    tr::Run r;
    q.count=q.at=q.requested=0; q.used=0; q.partEvent=q.data=0;
    q.hasWhen=false;
    q.rows.restart(); q.bytes.restart(); q.text.restart(); q.ids.clear();
    if (!wire || !tr::parseScope(wire,r)) return false;
    q.pid=r.pid; q.epoch=ws.scopeEpoch; q.root=r.root;
    std::string_view v(wire),ref;
    if (!harmony::takePrefix(v,":part_ref=") || !harmony::split(v,':',ref) ||
        !harmony::integer(ref,16,UINTPTR_MAX,q.part) || !q.part) return false;
    if (harmony::takePrefix(v,"at=")) {
        uint64_t bits=0;
        if (!harmony::split(v,':',ref) || ref.size()!=sizeof(bits)*2 ||
            !wc::parseHex64(ref.data(),ref.size(),bits)) return false;
        static_assert(sizeof(bits)==sizeof(q.when),"binary64 position");
        memcpy(&q.when,&bits,sizeof(bits));
        if (!std::isfinite(q.when)) return false;
        q.hasWhen=true;
    }
    if (!harmony::takePrefix(v,"set=") || v.empty() || v.back()==';') return false;
    while (!v.empty()) {
        std::string_view row;
        Change d{};
        if (q.count>=wc::kMaxRows || !harmony::popRow(v,';',row) ||
            !harmony::split(row,',',ref) || !harmony::integer(ref,16,UINTPTR_MAX,d.id) ||
            !q.ids.add(d.id,q.count) || !utf8Label(q,row,d.wanted) || !q.rows.room(q.count+1ull))
            return false;
        q.rows[q.count++]=d;
    }
    return q.count!=0;
}
static bool owns426(const Packet& q,const Change& d) {
    uintptr_t actual=0,owner=0;
    mr::FeatMem m{}; m.base=state.base;
    return q.partEvent && d.event && d.event+32==d.id &&
        rdv(q.partEvent+mr::kPeData,actual) && actual==q.data &&
        rdv(d.event+mr::kOwner,owner) && owner==q.data &&
        mf::isLyricEvent(m,d.event);
}
// A long lyric uses the same MSVC string header as the P302 reader. Complete
// it while the owner and header are current. Never confirm by prefix.
static const char* captureText(Packet& q,const Change& d,Label& target) {
    mr::FeatMem m{}; m.base=state.base;
    mf::Lyric l{};
    if (!owns426(q,d)) return "lyric_does_not_belong_to_part";
    if (auto why=mf::readLyric(m,d.event,l)) return why;
    if (l.why || !l.source301.attribute) return "lyric_text_unavailable";
    if (!l.truncated) {
        auto* t=reserve(q,target,l.chars);
        if (!t) return host16_rows::kNoMemory;
        memcpy(t,l.text,l.chars*sizeof(wchar_t));
        return nullptr;
    }
    const auto word=l.source301.attribute+mf::kLyrText;
    uintptr_t data=0,other=0;
    uint64_t size=0,capacity=0,endSize=0,endCapacity=0;
    if (!rdv(word+mf::kStrSize,size) || !rdv(word+mf::kStrRes,capacity) ||
        size<=l.chars || size>capacity || size>INT32_MAX || !rdv(word,data) ||
        !m.obj(data&~uintptr_t(7)) || data>UINTPTR_MAX-2*size) return "long_lyric_header_changed";
    auto* t=reserve(q,target,static_cast<size_t>(size));
    if (!t) return host16_rows::kNoMemory;
    if (!rd(data,t,static_cast<size_t>(size)*sizeof(wchar_t)) || memcmp(t,l.text,l.chars*sizeof(wchar_t)) ||
        !rdv(word,other) || other!=data || !rdv(word+mf::kStrSize,endSize) || size!=endSize ||
        !rdv(word+mf::kStrRes,endCapacity) || capacity!=endCapacity) return "long_lyric_text_changed";
    return nullptr;
}
// A word is one member of the currently addressed score event. The other
// members may remain present. Check their identities in order, excluding only
// the word this request changes. Do not read payloads of unrelated classes.
static constexpr const char* lyricClass441=".?AVScLyricAttrib@NG@Scores@Steinberg@@";
static const char* inspect441(const Packet& q,const Change& d,Metadata441& m) {
    if (!owns426(q,d)) return "lyric_does_not_belong_to_part";
    mr::FeatMem mem{}; mem.base=state.base;
    mf::Lyric lyric{};
    if (auto why=mf::readLyric(mem,d.event,lyric)) return why;
    const auto attr=lyric.source301.attribute;
    const auto bag=lyric.source301.object;
    if (!attr || !bag || !mr::vtIs(attr,0,mf::kLyricAttribVt,lyricClass441,0))
        return "lyric_attribute_not_verified";
    m.attr=attr; m.local=lyric.local; m.muted=lyric.muted;
    if (!rdv(attr+mf::kLyrType,m.type) || !rdv(attr+mf::kLyrDuration,m.duration))
        return "lyric_metadata_unavailable";
    int32_t count=0;
    uintptr_t items=0;
    if (!rdv(bag+mf::kArrCount,count) || count<=0 || static_cast<unsigned>(count)>mf::kMaxScoreAttribs ||
        !rdv(bag+mf::kArrItems,items) || !items || (items&7) ||
        items>UINTPTR_MAX-sizeof(uintptr_t)*static_cast<size_t>(count))
        return "lyric_members_unreadable";
    wc::Fnv h;
    unsigned words=0;
    h.add(count);
    for (int32_t i=0;i<count;++i) {
        uintptr_t obj=0,vt=0;
        if (!rdv(items+sizeof(obj)*static_cast<size_t>(i),obj) || !mr::heapObject(obj) || !rdv(obj,vt))
            return "lyric_member_unreadable";
        if (vt==state.base+mf::kLyricAttribVt) {
            if (obj!=attr || ++words!=1) return "multiple_lyrics_in_one_score_event";
        } else { h.add(obj); h.add(vt); }
    }
    if (words!=1) return "lyric_member_changed";
    m.others=h.h;
    return nullptr;
}
static bool same441(const Metadata441& a,const Metadata441& b) {
    return a.local==b.local && a.muted==b.muted && a.type==b.type &&
        a.duration==b.duration && a.others==b.others;
}
static const char* current441(Packet& q,const Change& d) {
    Metadata441 now{};
    if (auto why=inspect441(q,d,now)) return why;
    if (now.attr!=d.meta.attr || now.type!=d.meta.type || now.duration!=d.meta.duration)
        return "lyric_member_changed_before_submit";
    const auto held=q.used;
    Label observed{};
    if (auto why=captureText(q,d,observed)) return why;
    const bool sameWord=same(q,d.before,observed);
    q.used=held;
    return sameWord ? nullptr : "lyric_text_changed_before_submit";
}


static const char* capture426(Packet& q,bool initial) {
    static Registry g;
    static PartFrame frame;
    static mr::Rows notes;
    q.at=q.count;
    if (!freshProject(q.root,q.epoch) || !guardedRegistry(g) || g.activeRoot!=q.root)
        return "active_project_changed";
    if (!guardedPart(frame,notes,q.part,g,false,true)) return frame.error?frame.error:"lyric_part_unavailable";
    if (initial && q.hasWhen && !(frame.clock.start<=q.when && q.when<frame.clock.end))
        return "part_at_outside_selected_midi_part";
    if (initial) {q.partEvent=frame.partEvent;q.data=frame.data;}
    if (frame.partId!=q.part || frame.partEvent!=q.partEvent || !frame.data || frame.data!=q.data)
        return "lyric_part_binding_changed";
    for (unsigned i=0;i<q.count;++i) q.rows[i].found=false;
    for (unsigned i=0;i<mr::lyricRowCount;++i) {
        const auto& actual=mr::lyricRows[i];
        const int index=q.ids.at(actual.id);
        if (index<0) continue;
        q.at=static_cast<unsigned>(index);
        auto& d=q.rows[q.at];
        if (d.found || (!initial && d.event!=actual.at)) return "lyric_event_identity_changed";
        d.found=true;
        if (initial) d.event=actual.at;
        if (auto why=captureText(q,d,initial?d.before:d.after)) return why;
        Metadata441 now{};
        if (auto why=inspect441(q,d,now)) return why;
        if (initial) d.meta=now;
        else {
            d.sameContent=now.type==d.meta.type && now.duration==d.meta.duration;
            d.sameFields=same441(d.meta,now);
            d.replaced=(now.attr==d.replacement && now.attr!=d.meta.attr);
        }
        if (initial) {
            d.needs=!same(q,d.wanted,d.before);
            if (d.needs) ++q.requested;
        }
    }
    for (q.at=0;q.at<q.count;++q.at) if (!q.rows[q.at].found) return "lyric_not_in_this_part";
    return nullptr;
}
static const char* lost441(const char* why) {
    ++run.ledger.unreleasable;
    run.ledger.unreleasableWhy=why;
    return why;
}
static const char* fill441(const Packet& q,const Change& d,uintptr_t obj) {
    // Only the fresh, singly owned attribute may be initialized. Use the
    // existing empty host string's typed inline assignment, never a heap
    // transfer, reassignment of a live attribute, or shallow object copy.
    static_assert(sizeof(std::u16string)==32 && sizeof(wchar_t)==sizeof(char16_t),"P440 x64 short word");
    const auto field=obj+mf::kLyrText;
    uint64_t count=0,cap=0;
    uint32_t type=0,duration=0;
    char16_t first=0;
    if (!rdv(field+mf::kStrSize,count) || count || !rdv(field+mf::kStrRes,cap) ||
        cap!=mf::kStrInline || !rdv(field,first) || first || !rdv(obj+mf::kLyrType,type) ||
        !rdv(obj+mf::kLyrDuration,duration)) return "lyric_factory_default_changed";
    if (type!=d.meta.type || duration!=d.meta.duration) return "lyric_nondefault_syllable_or_duration";
    if (d.wanted.length>mf::kStrInline) return "lyric_inline_range_exceeded";
    auto& word=*reinterpret_cast<std::u16string*>(field);
    if (word.size()!=0 || word.capacity()!=mf::kStrInline ||
        reinterpret_cast<uintptr_t>(word.data())!=field) return "lyric_inline_storage_unavailable";
    char16_t desired[mf::kStrInline+1]{};
    memcpy(desired,text(q,d.wanted),d.wanted.length*sizeof(char16_t));
    word.assign(desired,d.wanted.length);
    if (word.size()!=d.wanted.length || word.capacity()!=mf::kStrInline ||
        reinterpret_cast<uintptr_t>(word.data())!=field ||
        memcmp(word.data(),desired,(d.wanted.length+1)*sizeof(char16_t)))
        return "lyric_detached_word_not_initialized";
    return nullptr;
}
struct Batch441 {
    registry440::Source441 factory{};
    uintptr_t add=0,remove=0,append=0;
    unsigned staged=0;
};
static const char* append441(Batch441& b,const Packet& q,const Change& d,bool adding,uintptr_t attribute,
                             bool* retained=nullptr) {
    const auto& kind=adding?artq433::add433:artq433::remove433;
    const auto ctor=adding?b.add:b.remove;
    const auto memory=tcmd::hostNew(64);
    if (!memory) return "score_command_allocation_failed";
    if (!mr::heapObject(memory) || memory==attribute || memory==d.event || memory==q.data)
        return lost441("score_command_allocation_ambiguous");
    using Construct=void* (*)(void*,void*,void*,void*);
    suspendNativeRegionCache();
    wcall();
    reinterpret_cast<Construct>(callAddress(ctor))(reinterpret_cast<void*>(memory),
        reinterpret_cast<void*>(d.event),reinterpret_cast<void*>(q.data),reinterpret_cast<void*>(attribute));
    if (!artq433::commandClass433(memory,kind))
        return lost441("lyric_member_command_identity_unverified");
    // The new command holds its own reference before the queue takes it.
    // Keep that fact even if a subsequent queue-tail observation fails.
    if (retained) {
        uint32_t refs=0;
        *retained=artq433::references433(attribute,refs) && refs==2;
    }
    using Append=void(*)(void*,void*);
    wcall();
    reinterpret_cast<Append>(callAddress(b.append))(
        reinterpret_cast<void*>(lr.agg-wf::kAggPrimaryInIface),reinterpret_cast<void*>(memory));
    release381::End tail{};
    uintptr_t node=0;
    if (!release381::readEnd(lr.agg,tail) || !tail.macro || tail.count<=0 ||
        static_cast<unsigned>(tail.count)!=b.staged+1 ||
        !rdv(tail.tail+host16_part_stretch::kNodeItem,node) || (node!=memory && node!=memory+16))
        return "lyric_member_command_not_queued";
    ++b.staged;
    return nullptr;
}
static wc::IdIndex claimed441;
static const char* exchange441(Batch441& b,Packet& q,Change& d) {
    if (auto why=current441(q,d)) return why;
    registry440::Fresh441 fresh{};
    if (auto why=registry440::acquire441(q.root,q.epoch,b.factory,fresh)) return why;
    const auto attribute=fresh.object;
    if (claimed441.at(attribute)>=0) return lost441("lyric_factory_reference_alias");
    const char* why=nullptr;
    if (!claimed441.add(attribute,q.at)) why=host16_rows::kNoMemory;
    if (!why) why=fill441(q,d,attribute);
    if (!why) why=current441(q,d);
    bool retained=false;
    if (!why) why=append441(b,q,d,true,attribute,&retained);
    if (!why && !retained) return lost441("lyric_reference_transfer_unverified");
    if (!registry440::drop441(fresh,0,retained?2u:1u)) return "lyric_reference_transfer_unverified";
    if (why) return why;
    d.replacement=attribute;
    // Keep a lyric attached throughout. Reverse Undo reattaches the borrowed
    // original before removing the addition. The original is never released here.
    if (auto issue=current441(q,d)) return issue;
    return append441(b,q,d,false,d.meta.attr);
}
static const char* stage426(Packet& q) {
    if (!state.exactIdentity || !state.report.passed || state.hostFault) return "lyric_host_unavailable";
    Batch441 b{};
    b.add=state.base+0x1ef3ec0;
    b.remove=state.base+0x1ef4080;
    if (rc::imageClass(state.report.image,b.add)!=rc::AddressClass::ImageCode ||
        rc::imageClass(state.report.image,b.remove)!=rc::AddressClass::ImageCode)
        return "lyric_member_commands_unavailable";
    if (auto why=registry440::resolve441(0,b.factory)) return why;
    b.append=tcmd::fixedTarget("tc.agg.append");
    if (!b.append || !tcmd::fixedTarget("tc.alloc") || !registry440::current441(b.factory))
        return "lyric_member_factory_unavailable";
    claimed441.clear();
    for (q.at=0;q.at<q.count;++q.at) {
        const auto& d=q.rows[q.at];
        if (d.needs && d.wanted.length>mf::kStrInline) return "lyric_inline_range_exceeded";
        if (claimed441.at(d.meta.attr)<0 && !claimed441.add(d.meta.attr,q.at))
            return host16_rows::kNoMemory;
    }
    if (!wbodiesOf(3) || !lifeAggregate() || !tcmd::emptyAggregate())
        return "lyric_edit_aggregate_unavailable";
    for (q.at=0;q.at<q.count;++q.at) if (q.rows[q.at].needs) {
        if (!midiAggregate(lr.agg)) return "lyric_aggregate_changed";
        if (auto why=exchange441(b,q,q.rows[q.at])) return why;
    }
    if (b.staged!=2*q.requested || !tcmd::queued()) return "lyric_member_batch_not_queued";
    for (q.at=0;q.at<q.count;++q.at) if (q.rows[q.at].needs)
        if (auto why=current441(q,q.rows[q.at])) return why;
    return nullptr;
}


static void handle(FILE* f,const char* wire) {
    if (!needLevel(f,12)) return;
    auto& q=input426;
    if (!parse426(wire,q)) return projectError(f,"lyric_scope_id_or_text_invalid");
    if (!tcmd::begin(f,q.pid,q.root,"lyric_scope_required","edit_receipt_pending","active_project_changed","history_busy")) return;
    struct Busy { Busy() {state.busy=true;} ~Busy() {state.busy=false;} } busy;
    const char* why=nullptr;
    bool read=false,owned=false;
    tcmd::Owner o{};
    auto prepare=[&] {
        if ((why=capture426(q,true))) return;
        if (!q.requested) {
            for (unsigned i=0;i<q.count;++i) q.rows[i].after=q.rows[i].before;
            read=true;
            return;
        }
        why=stage426(q);
    };
    if (!H16_GUARD(prepare,"lyric_prepare")) return lifeFault(f,"lyric_prepare");
    if (!why && !read && !lr.error) {
        if (!granted(12) || !freshProject(q.root,q.epoch) || !tcmd::sameHistoryTop())
            why="lyric_scope_changed_before_submit";
    }
    if (why || lr.error || read) {
        auto release=[&]{ lifeRelease(); };
        if (!H16_GUARD(release,"lyric_discard")) return lifeFault(f,"lyric_discard");
        if (!why) why=lr.error;
    } else {
        tcmd::claim(o,q.pid);
        swprintf_s(o.label,L"Codex lyrics %u %llu",q.pid,requestIdNow);
        if (!lifeSubmit(o.label)) return lifeFault(f,"lyric_submit");
        if (lr.submitted) {
            owned=tcmd::takeEntry(o) && oneNewStep(ls.h0,ls.h1);
            fold16::confirmSubmit222(ls.h0,ls.h1,o.label,owned);
            if (owned) noteOwned(ls.h1);
            auto after=[&]{ why=capture426(q,false); };
            if (!H16_GUARD(after,"lyric_readback")) return lifeFault(f,"lyric_readback");
            read=!why;
            if (!why && lr.error) why=lr.error;
        } else why=lr.error?lr.error:"lyric_not_submitted";
    }
    if (!run.ledger.balanced()) {keptObject("edit_midi_lyrics","lyric_reference_unbalanced");why="lyric_reference_unbalanced";}
    if (state.hostCalls!=lr.callsBefore) wuse();
    unsigned changed=0,missed=0;
    if (read) for (unsigned i=0;i<q.count;++i) {
        const auto& d=q.rows[i];
        if (!same(q,d.before,d.after)) ++changed;
        if (!same(q,d.wanted,d.after) || !d.sameContent) {
            if (!missed && !why) q.at=i;
            ++missed;
        }
    }
    const auto* error=why?why:missed?"lyric_text_not_observed":nullptr;
    fprintf(f,"\"ok\":%s,\"operation\":\"edit_midi_lyrics\",\"expected_pid\":%u,\"active_root\":\"%llx\","
              "\"part_ref\":\"%llx\",\"submitted\":%s,\"submit_count\":%u,\"history_ownership\":%s,"
              "\"independent_readback\":%s,\"result_unknown\":%s,\"project_touched\":%s,"
              "\"automatic_retry_allowed\":false,\"changed_count\":",
            jb(!error),q.pid,static_cast<unsigned long long>(q.root),static_cast<unsigned long long>(q.part),
            jb(lr.submitted),lr.submitted?1u:0u,jb(owned),jb(read),jb(lr.submitted && why),jb(lr.submitted));
    if (read || !lr.submitted) fprintf(f,"%u",changed); else fputs("null",f);
    fputs(",\"failed_index\":",f);
    if (error && q.at<q.count) fprintf(f,"%u",q.at); else fputs("null",f);
    fputs(",\"error\":",f); if (error) js(f,error); else fputs("null",f);
    fputs(",\"lyrics\":",f);
    if (!read) fputs("null",f);
    else {
        fputc('[',f);
        for (unsigned i=0;i<q.count;++i) {
            const auto& d=q.rows[i];
            fprintf(f,"%s{\"event_ref\":\"%llx\",\"before\":",i?",":"",static_cast<unsigned long long>(d.id));
            wideJson16(f,text(q,d.before),d.before.length,nullptr,false);
            fputs(",\"text\":",f); wideJson16(f,text(q,d.after),d.after.length,nullptr,false);
            fprintf(f,",\"before_truncated\":false,\"truncated\":false,\"changed\":%s,\"matched\":%s,"
                      "\"same_syllable_and_duration\":%s,\"same_score_fields\":%s,\"new_attribute_observed\":%s}",
                    jb(!same(q,d.before,d.after)),jb(same(q,d.wanted,d.after) && d.sameContent),
                    jb(d.sameContent),jb(d.sameFields),jb(d.replaced));
        }
        fputc(']',f);
    }
    lifeTail(f);
    fputc('}',f);
}
} } // pr::lyrics426

// Inside host16_read_chain::wr immediately after pr::ranges420.
// Not instantiated until a separately confirmed .174 adapter is supplied.
// All Input references are equality keys only. Resolve in the current snapshot.
namespace pr { namespace chain424 {
static constexpr bool enableAppend=true,enableRepeats=true;
using Frame=tr::order394::Frame394;
using Chain=tr::order394::Chain;
using Item=tr::order394::Item;
enum class Op { Append, Repeats, Move, Drop };
struct Input {
    Op op;
    uintptr_t chain, section, item, anchor, anchorSection;
    unsigned entry;
    unsigned expectedWhole454, extend454;
    double repeats;
};
// These are semantic objects, not an ABI. The adapter is responsible for
// selecting and checking the actual views and encoding native parameters.
struct Operation {
    Op op;
    uintptr_t trackPrimary, list, sectionPrimary, item;
    unsigned entry;
    double repeats;
};
struct Result {
    uintptr_t list, section;
    unsigned entry, beforeCount, afterCount;
    double previous, observed;
    bool prior, have, merged, changed;
};
static const Chain* findList(const Frame& v,uintptr_t ref) {
    if (!ref) return nullptr;
    const Chain* match=nullptr;
    for (unsigned i=0;i<v.chains;++i) {
        if (v.arrangerChains394[i].ref!=ref) continue;
        if (match) return nullptr;
        match=&v.arrangerChains394[i];
    }
    return match;
}
static const Item* itemAt(const Frame& v,const Chain& c,unsigned entry) {
    if (!entry || entry>c.count || c.first>v.count || c.count>v.count-c.first) return nullptr;
    return &v.items[c.first+entry-1];
}
static double repeatsOf(const Item& item) {
    return static_cast<double>(item.whole)+item.fraction;
}
static bool parse(const char* wire,ranges420::Request420& q,Input& x) {
    tr::Run r;
    if (!wire || !tr::parseScope(wire,r)) return false;
    q.pid=r.pid; q.root=r.root; q.epoch=ws.scopeEpoch;
    using namespace harmony;
    std::string_view v(wire),track,list,event,entry;
    if (!takePrefix(v,":track_ref=") || !split(v,':',track) ||
        !integer(track,16,UINTPTR_MAX,q.track)) return false;
    if (takePrefix(v,"drop=")) {
        x.op=Op::Drop;
        return split(v,',',list) && split(v,',',entry) &&
            integer(list,16,UINTPTR_MAX,x.chain) && x.chain &&
            integer(entry,16,UINTPTR_MAX,x.item) && x.item &&
            integer(v,16,UINTPTR_MAX,x.section) && x.section>32;
    }
    if (takePrefix(v,"move_before=")) {
        std::string_view anchor;
        x.op=Op::Move;
        return split(v,',',list) && split(v,',',entry) && split(v,',',event) && split(v,',',anchor) &&
            integer(list,16,UINTPTR_MAX,x.chain) && x.chain &&
            integer(entry,16,UINTPTR_MAX,x.item) && x.item &&
            integer(event,16,UINTPTR_MAX,x.section) && x.section>32 &&
            integer(anchor,16,UINTPTR_MAX,x.anchor) && x.anchor &&
            integer(v,16,UINTPTR_MAX,x.anchorSection) && x.anchorSection>32;
    }
    if (takePrefix(v,"extend_tail=")) {
        if (!enableAppend || !enableRepeats || !q.track) return false;
        std::string_view item, expected;
        uintptr_t index=0, prior=0, more=0;
        if (!split(v,',',list) || !split(v,',',item) || !split(v,',',event) ||
            !split(v,',',entry) || !split(v,',',expected) ||
            !integer(list,16,UINTPTR_MAX,x.chain) || !x.chain ||
            !integer(item,16,UINTPTR_MAX,x.item) || !x.item ||
            !integer(event,16,UINTPTR_MAX,x.section) || x.section<=32 ||
            !integer(entry,10,tr::kMaxPerList,index) || !index ||
            !integer(expected,10,2147483647u,prior) || prior<2 ||
            !integer(v,10,2147483647u-prior,more) || more<2) return false;
        x.entry=static_cast<unsigned>(index);
        x.expectedWhole454=static_cast<unsigned>(prior);
        x.extend454=static_cast<unsigned>(more);
        x.op=Op::Repeats;
        x.repeats=static_cast<double>(prior+more);
        return true;
    }
    if (takePrefix(v,"append=")) {
        if (!enableAppend) return false;
        x.op=Op::Append;
        return split(v,',',list) && integer(list,16,UINTPTR_MAX,x.chain) &&
               integer(v,16,UINTPTR_MAX,x.section) && x.section>32;
    }
    uintptr_t n=0;
    if (!enableRepeats || !takePrefix(v,"repeats=") || !split(v,',',list) || !split(v,',',entry) ||
        !split(v,',',event) || !integer(list,16,UINTPTR_MAX,x.chain) ||
        !integer(entry,10,tr::kMaxPerList,n) || !n || !integer(event,16,UINTPTR_MAX,x.section) ||
        !markerSeconds(v.data(),v.size(),x.repeats) || x.repeats<0 || x.repeats>=2147483648.0)
        return false;
    x.entry=static_cast<unsigned>(n);
    x.op=Op::Repeats;
    return true;
}
static const char* readPage(ranges420::Request420& q,Frame& page) {
    if (!freshProject(q.root,q.epoch)) return "active_project_changed";
    auto& v=ranges420::view420;
    if (const char* why=ranges420::scan(q,v)) return why;
    if (!v.track) return "arranger_track_required";
    q.track=v.track;
    page.why=tr::order394::read394(tr::snaps[0],page);
    if (page.why) return page.why;
    if (page.track!=q.track || !ranges420::inScope(q,v)) return "arranger_track_changed";
    return nullptr;
}
static const char* resolve(const Frame& v,const Input& x,Operation& op,Result& result,bool& noop) {
    op.op=x.op;
    op.trackPrimary=v.track-32;
    const auto* list=findList(v,x.chain?x.chain:v.active);
    if (!list) return x.chain?"arranger_chain_not_found":"arranger_active_chain_required";
    op.list=result.list=list->ref;
    result.beforeCount=list->count;
    const auto& data=ranges420::view420;
    if (x.op==Op::Append) {
        if (v.active!=op.list) return "arranger_append_targets_active_chain_only";
        const auto sectionIndex=data.index.at(x.section);
        if (sectionIndex<0 || !ranges420::belongs(data,x.section))
            return "arranger_section_not_found";
        op.sectionPrimary=data.times[sectionIndex].ref-32;
        result.section=x.section;
        return nullptr;
    }
    const auto* item=itemAt(v,*list,x.entry);
    if (!item) return "arranger_entry_not_found";
    if (x.extend454) {
        // Reuse the live target, never a request pointer or a stale ordinal.
        if (v.active!=op.list || list->count!=x.entry || item->ref!=x.item ||
            item->fraction!=0.0 || static_cast<double>(item->whole)!=x.expectedWhole454)
            return "arranger_tail_changed_before_extension";
        for (unsigned i=1;i<x.entry;++i) {
            const auto* other=itemAt(v,*list,i);
            if (!other || other->ref==item->ref) return "arranger_extension_item_ambiguous";
        }
    }
    const auto event=item->event+32;
    if ((x.section && x.section!=event) || data.index.at(event)<0 || !ranges420::belongs(data,event))
        return "arranger_entry_section_changed";
    result.section=event;
    op.sectionPrimary=item->event;
    op.entry=result.entry=x.entry; op.item=item->ref;
    op.repeats=x.repeats;
    result.prior=true; result.previous=repeatsOf(*item);
    noop=result.previous==op.repeats;
    if (noop) {
        result.observed=result.previous; result.have=true;
        result.afterCount=result.beforeCount;
    }
    return nullptr;
}
// An append can add an item or extend the last item. An edited row is checked by the
// list, ordinal and actual section, including repeated occurrences of one ID.
static const char* effect(const Frame& before,const Frame& after,const Operation& op,Result& r) {
    const auto* list=findList(after,op.list);
    if (!list) return "arranger_chain_readback_missing";
    r.afterCount=list->count;
    if (op.op==Op::Repeats) {
        const auto* row=itemAt(after,*list,op.entry);
        if (!row || row->event!=op.sectionPrimary || (row->ref!=op.item && r.beforeCount!=r.afterCount))
            return "arranger_entry_changed_during_edit";
        r.observed=repeatsOf(*row); r.have=true;
        r.changed=r.observed!=r.previous;
        return nullptr;
    }
    if (r.afterCount!=r.beforeCount && r.afterCount!=r.beforeCount+1)
        return "arranger_append_count_ambiguous";
    if (!r.afterCount) return nullptr;
    const auto* row=itemAt(after,*list,r.afterCount);
    if (!row) return "arranger_append_tail_missing";
    if (r.afterCount==r.beforeCount) {
        const auto* old=findList(before,op.list);
        const auto* prev=old?itemAt(before,*old,r.beforeCount):nullptr;
        if (!prev || prev->event!=row->event) return "arranger_append_tail_changed";
        if (row->event!=op.sectionPrimary || repeatsOf(*row)==repeatsOf(*prev)) return nullptr;
        if (repeatsOf(*row)<repeatsOf(*prev)) return "arranger_append_tail_decreased";
        r.merged=true; r.prior=true; r.previous=repeatsOf(*prev);
    } else if (row->event!=op.sectionPrimary) return "arranger_append_section_mismatch";
    r.changed=true; r.entry=r.afterCount; r.have=true; r.observed=repeatsOf(*row);
    return nullptr;
}

// Within pr::chain424. Only existing entries from the active list. Plan by
// equality against a current P394 page. Request numbers are never pointers.
struct Move442 {
    uintptr_t chain=0,item=0,anchor=0,section=0,anchorSection=0;
    unsigned from=0,to=0,count=0;
    double repeats=0;
    unsigned actual=0,seen=0;
    double observed=0;
    bool others=false,dropping=false;
};
static const char* planMove442(const Frame& page,const Input& x,Move442& m) {
    const auto* list=findList(page,x.chain);
    if (!list || page.active!=list->ref) return "arranger_active_chain_changed";
    const auto& v=ranges420::view420;
    m.chain=list->ref;
    m.count=list->count;
    unsigned anchorAt=0;
    for (unsigned i=1;i<=m.count;++i) {
        const auto* row=itemAt(page,*list,i);
        if (!row) return "arranger_chain_entry_missing";
        if (row->ref==x.item) {
            if (m.item) return "arranger_entry_ambiguous";
            m.from=i;
            m.item=row->ref;
            m.section=row->event+32;
            m.repeats=repeatsOf(*row);
        }
        if (row->ref==x.anchor) {
            if (m.anchor) return "arranger_before_entry_ambiguous";
            anchorAt=i;
            m.anchor=row->ref;
            m.anchorSection=row->event+32;
        }
    }
    if (!m.item || m.section!=x.section || v.index.at(m.section)<0 || !ranges420::belongs(v,m.section))
        return "arranger_entry_or_section_changed";
    if (x.op==Op::Drop) {
        m.dropping=true;
        m.seen=m.count;
        const auto* first=itemAt(page,*list,1);
        if (!first) return "arranger_first_item_unobserved";
        m.anchor=first->ref;
        m.anchorSection=first->event+32;
        return nullptr;
    }
    if (!m.anchor || m.anchorSection!=x.anchorSection || v.index.at(m.anchorSection)<0 ||
        !ranges420::belongs(v,m.anchorSection)) return "arranger_before_entry_or_section_changed";
    m.to=anchorAt-(m.from<anchorAt?1u:0u);
    m.actual=m.from;
    m.seen=m.count;
    m.observed=m.repeats;
    return nullptr;
}
static bool sameItem442(const Item* a,const Item* b) {
    return a && b && a->ref==b->ref && a->event==b->event &&
           a->whole==b->whole && a->fraction==b->fraction;
}
static unsigned source442(unsigned at,const Move442& m) {
    if (at==m.to) return m.from;
    if (m.from<m.to && at>=m.from && at<m.to) return at+1;
    if (m.to<m.from && at>m.to && at<=m.from) return at-1;
    return at;
}
static const char* observeMove442(const Frame& before,const Frame& after,Move442& m,bool& changed) {
    const auto* a=findList(before,m.chain);
    const auto* b=findList(after,m.chain);
    if (!a || !b || before.track!=after.track || a->count!=m.count)
        return "arranger_target_chain_changed_during_move";
    m.seen=b->count;
    if (m.dropping) {
        bool kept=m.count==m.seen,alone=m.count==m.seen+1;
        bool stillThere=false;
        for (unsigned i=1;i<=m.seen;++i) {
            const auto* seen=itemAt(after,*b,i);
            if (!seen) return "arranger_entry_unobserved";
            if (seen->ref==m.item) {
                if (stillThere || seen->event+32!=m.section) return "arranger_removed_entry_ambiguous";
                stillThere=true;
            }
            if (kept && !sameItem442(itemAt(before,*a,i),seen)) kept=false;
            if (alone && !sameItem442(itemAt(before,*a,i+(i>=m.from)),seen)) alone=false;
        }
        if (stillThere) return kept?nullptr:"arranger_entry_still_in_edited_chain";
        // The removed reference is only an equality token. Source sections
        // are identified through the newly obtained track snapshot.
        const auto& v=ranges420::view420;
        if (v.index.at(m.section)<0 || !ranges420::belongs(v,m.section))
            return "source_section_not_observed_after_removing_chain_entry";
        changed=true;
        m.others=!alone;
        return nullptr;
    }
    bool moved=m.count==m.seen,kept=moved;
    unsigned pos=0,anchor=0;
    for (unsigned i=1;i<=m.seen;++i) {
        const auto* seen=itemAt(after,*b,i);
        if (!seen) return "arranger_entry_unobserved";
        if (seen->ref==m.item) {
            if (pos || seen->event+32!=m.section) return "arranger_source_entry_changed";
            pos=i; m.observed=repeatsOf(*seen);
        }
        if (seen->ref==m.anchor) {
            if (anchor || seen->event+32!=m.anchorSection) return "arranger_anchor_entry_changed";
            anchor=i;
        }
        if (moved && !sameItem442(itemAt(before,*a,source442(i,m)),seen)) moved=false;
        if (kept && !sameItem442(itemAt(before,*a,i),seen)) kept=false;
    }
    if (!pos || !anchor) return "arranger_entry_or_anchor_unobserved";
    m.actual=pos;
    changed=pos+1==anchor;
    m.others=changed && !moved;
    if (!changed && !kept) return "arranger_entry_order_changed_during_move";
    return nullptr;
}

// P440/P441: the same MTemplateListMoveBeforeCommand in both history stacks.
// The third field is the destination successor *before* submission (Redo
// witness), and is exchanged for the old successor by the host on execution.
// All three are existing object identities. Do not take or drop references.
static constexpr ae::ac::CommandClass moveClass442{
    ".?AV?$MTemplateListMoveBeforeCommand@VCmLinkedList@Steinberg@@@Steinberg@@",0x42c4e08,0x42c4f18,8
};
static bool linked442(const Move442& m) {
    const auto& v=ranges420::view420;
    if (v.track<=32 || !ae::holds(v.track-32+472,m.chain) ||
        !ae::is(m.chain,0x42c3728) || !ranges420::belongs(v,m.section) ||
        !ranges420::belongs(v,m.anchorSection)) return false;
    tr::order394::List394 list{};
    if (!list.read(m.chain)) return false;
    bool source=false,anchor=false;
    for (int32_t i=0;i<list.count;++i) {
        uintptr_t ref=0;
        if (!list.next(i,ref)) return false;
        if (ref==m.item) {
            if (source || !ae::is(ref,0x42c3658) || !ae::holds(ref+16,m.section-32)) return false;
            source=true;
        } else if (ref==m.anchor) {
            if (anchor || !ae::is(ref,0x42c3658) || !ae::holds(ref+16,m.anchorSection-32)) return false;
            anchor=true;
        }
    }
    return source && anchor;
}
static const char* queueMove442(const Move442& m) {
    static_assert(sizeof(uintptr_t)==8,"P441 x64 list references");
    const auto append=tcmd::fixedTarget("tc.agg.append");
    if (!append || !setter_guard::mode0(lr.agg) || !tcmd::emptyAggregate() || !linked442(m))
        return "arranger_move_source_or_destination_changed";
    // Reuse the ordinary W11 MCommand base and its existing transfer API.
    // The edit is owned by W12, not the audio-event operation's Job.
    const char* prior=ae::failed;
    const auto command=ae::commandFromParts(moveClass442,m.chain,m.item,&m.anchor,sizeof(m.anchor));
    ae::failed=prior;
    if (!command) return "arranger_move_command_unavailable";
    // The target is resolved before allocation. The aggregate owns the
    // reference on entry. A queue failure never retries or releases it twice.
    using Append=void (*)(void*,void*);
    suspendNativeRegionCache();
    wcall(); ++run.calls;
    reinterpret_cast<Append>(callAddress(append))(reinterpret_cast<void*>(lr.agg-wf::kAggPrimaryInIface),
        reinterpret_cast<void*>(command));
    release381::End tail{};
    uintptr_t member=0;
    if (!release381::readEnd(lr.agg,tail) || tail.count!=1 || !tail.macro ||
        !rdv(tail.tail+host16_part_stretch::kNodeItem,member) || member!=command ||
        !ae::is(command,moveClass442.vt) || !ae::is(command+16,moveClass442.vt10) ||
        !ae::holds(command+wf::kRefCountInPrimary,uint32_t{1}) ||
        !ae::holds(command+0x20,uint16_t{1}) || !ae::holds(command+0x28,m.chain) ||
        !ae::holds(command+0x30,m.item) || !ae::holds(command+0x38,m.anchor))
        return "arranger_move_queue_changed";
    if (!linked442(m)) return "arranger_move_entry_changed_before_submit";
    return nullptr;
}


// W12 owns the aggregate. P442 proved a head removal with zero in the
// final field twice. Never infer an index or predecessor for another row.
static constexpr ae::ac::CommandClass dropClass443{
    ".?AV?$MTemplateListRemoveCommand@VCmLinkedList@Steinberg@@@Steinberg@@",0x42c4b48,0x42c4c58,8
};
static bool liveDrop443(const Move442& m,uint32_t& itemRefs) {
    const auto& v=ranges420::view420;
    if (!m.dropping || !m.from || v.track<=32 || !ae::holds(v.track-32+472,m.chain) ||
        !ae::is(m.chain,0x42c3728) || !ranges420::belongs(v,m.section) ||
        !ranges420::belongs(v,m.anchorSection)) return false;
    tr::order394::List394 list{};
    if (!list.read(m.chain) || !list.count) return false;
    bool found=false;
    for (int32_t i=0;i<list.count;++i) {
        uintptr_t ref=0;
        if (!list.next(i,ref)) return false;
        if (!i && (ref!=m.anchor || !ae::is(ref,0x42c3658) ||
                   !ae::holds(ref+16,m.anchorSection-32))) return false;
        if (ref==m.item) {
            if (found || (i==0)!=(m.from==1) || !ae::is(ref,0x42c3658) ||
                !ae::holds(ref+16,m.section-32) ||
                !rdv(ref+wf::kRefCountInPrimary,itemRefs) || !itemRefs) return false;
            found=true;
        }
    }
    return found;
}
static const char* queueDrop443(const Move442& m) {
    const bool placeFirst=m.from!=1;
    const auto append=tcmd::fixedTarget("tc.agg.append");
    uint32_t refs=0;
    if (!append || !setter_guard::mode0(lr.agg) || !tcmd::emptyAggregate() ||
        !liveDrop443(m,refs) || !ae::commandClassOk(dropClass443))
        return "arranger_removal_target_or_command_changed";
    // The previously verified move constructs and enqueues one command.
    // It does not submit. With a non-head target the host applies Move, Drop,
    // then on Undo reinstates the exact item at the front and reverses Move.
    release381::End prefix{};
    uintptr_t first=0;
    if (placeFirst) {
        if (const char* why=queueMove442(m)) return why;
        if (!release381::readEnd(lr.agg,prefix) || !prefix.macro || prefix.count!=1 ||
            !rdv(prefix.head+host16_part_stretch::kNodeItem,first) || !first)
            return "arranger_removal_missing_move";
    }
    // The item remains owned by the original chain until Submit. The UI
    // sample's same command on Redo holds no extra reference while linked.
    // Neither acquire nor free an item reference. Never follow it after Drop.
    constexpr uintptr_t zero=0;
    const char* prior=ae::failed;
    const auto command=ae::commandFromParts(dropClass443,m.chain,m.item,&zero,sizeof(zero));
    ae::failed=prior;
    if (!command) return "arranger_removal_command_unavailable";
    using Append=void (*)(void*,void*);
    suspendNativeRegionCache();
    wcall(); ++run.calls;
    reinterpret_cast<Append>(callAddress(append))(reinterpret_cast<void*>(lr.agg-wf::kAggPrimaryInIface),
        reinterpret_cast<void*>(command));
    release381::End tail{};
    uintptr_t member=0;
    if (!release381::readEnd(lr.agg,tail) || !tail.macro || tail.count!=prefix.count+1 ||
        !rdv(tail.tail+host16_part_stretch::kNodeItem,member) || member!=command ||
        !ae::is(command,dropClass443.vt) || !ae::is(command+16,dropClass443.vt10) ||
        !ae::holds(command+wf::kRefCountInPrimary,uint32_t{1}) ||
        !ae::holds(command+0x20,uint16_t{1}) || !ae::holds(command+0x28,m.chain) ||
        !ae::holds(command+0x30,m.item) || !ae::holds(command+0x38,zero))
        return "arranger_removal_queue_changed";
    if (placeFirst && (tail.macro!=prefix.macro || tail.head!=prefix.head || command==first ||
        !ae::holds(tail.head+host16_part_stretch::kNodeItem,first) ||
        !ae::holds(tail.head+host16_part_stretch::kNodeNext,tail.tail) ||
        !ae::holds(tail.tail+16,tail.head) || !ae::is(first,moveClass442.vt) ||
        !ae::is(first+16,moveClass442.vt10) || !ae::holds(first+0x28,m.chain) ||
        !ae::holds(first+0x30,m.item) || !ae::holds(first+0x38,m.anchor)))
        return "arranger_move_and_removal_order_changed";
    uint32_t after=0;
    if (!liveDrop443(m,after) || after!=refs) return "arranger_removal_changed_before_submit";
    return nullptr;
}

static void performMove442(FILE* f,ranges420::Request420& q,const Input& x) {
    auto& before=tr::order394::page[0];
    auto& after=tr::order394::page[1];
    Move442 m{};
    tcmd::Owner owner{};
    const char* why=nullptr;
    bool changed=false,observed=false,owned=false;
    auto plan=[&]() {
        why=readPage(q,before);
        if (!why) why=planMove442(before,x,m);
        if (why || m.from==m.to) return;
        if (!wbodiesOf(3) || !lifeAggregate() || !tcmd::emptyAggregate()) {
            why="arranger_aggregate_unavailable"; return;
        }
        if ((why=(m.dropping?queueDrop443(m):queueMove442(m)))) return;
        if (!granted(12) || !ranges420::inScope(q,ranges420::view420) || !tcmd::queued()) {
            why="arranger_scope_changed"; return;
        }
        tcmd::claim(owner,q.pid);
        if (m.dropping) swprintf_s(owner.label,L"Codex arranger remove item %u %llu",q.pid,requestIdNow);
        else swprintf_s(owner.label,L"Codex arranger move %u %llu",q.pid,requestIdNow);
    };
    if (!H16_GUARD(plan,"arranger_move_prepare")) return lifeFault(f,"arranger_move_prepare");
    if (why || lr.error || m.from==m.to) {
        auto release=[&]{lifeRelease();};
        if (!H16_GUARD(release,"arranger_move_discard")) return lifeFault(f,"arranger_move_discard");
        if (why || lr.error) return tcmd::refuse(f,why?why:lr.error);
        observed=true;
    } else {
        if (!lifeSubmit(owner.label)) return lifeFault(f,"arranger_move_submit");
        if (!lr.submitted) return tcmd::refuse(f,lr.error?lr.error:"arranger_move_not_submitted");
        owned=tcmd::takeEntry(owner) && oneNewStep(ls.h0,ls.h1);
        fold16::confirmSubmit222(ls.h0,ls.h1,owner.label,owned);
        if (owned) noteOwned(ls.h1);
        auto verify=[&]() {
            why=readPage(q,after);
            if (!why) why=observeMove442(before,after,m,changed);
            observed=!why;
            if (!why && !changed) why="arranger_chain_change_not_observed";
        };
        if (!H16_GUARD(verify,"arranger_move_observe")) return lifeFault(f,"arranger_move_observe");
    }
    wuse();
    fprintf(f,"\"ok\":%s,\"expected_pid\":%u,\"active_root\":\"%llx\",\"submitted\":%s,"
        "\"submit_count\":%u,\"result_unknown\":%s,\"automatic_retry_allowed\":false,"
        "\"project_touched\":%s,\"history_ownership\":%s,\"one_history_step\":%s,"
        "\"independent_readback\":%s,\"changed\":%s,\"track_ref\":",
        jb(!why),q.pid,static_cast<unsigned long long>(q.root),jb(lr.submitted),lr.submitted?1u:0u,
        jb(lr.submitted && !observed),observed?jb(changed):"null",jb(owned),
        owned?"true":lr.submitted?"null":"false",jb(observed),observed?jb(changed):"null");
    harmony::hexId(f,q.track);
    fputs(",\"error\":",f);if (why) js(f,why);else fputs("null",f);
    if (observed) {
        fputs(",\"chain_ref\":",f);harmony::hexId(f,m.chain);
        fputs(",\"active_chain_ref\":",f);harmony::hexId(f,lr.submitted?after.active:before.active);
        fputs(",\"item_ref\":",f);harmony::hexId(f,m.item);
        fputs(",\"section_ref\":",f);harmony::hexId(f,m.section);
        if (m.dropping) {
            fprintf(f,",\"removed\":%s,\"previous_entry\":%u,\"entry_count\":%u,"
                      "\"previous_entry_count\":%u,\"previous_repeats\":%.17g,\"other_chain_changes\":%s",
                    jb(changed),m.from,m.seen,m.count,m.repeats,jb(m.others));
        } else {
        fputs(",\"before_item_ref\":",f);harmony::hexId(f,m.anchor);
        fputs(",\"before_section_ref\":",f);harmony::hexId(f,m.anchorSection);
        fprintf(f,",\"entry\":%u,\"previous_entry\":%u,\"entry_count\":%u,"
                  "\"previous_entry_count\":%u,\"repeats\":%.17g,\"previous_repeats\":%.17g,"
                  "\"other_chain_changes\":%s,\"merged\":false",
                m.actual,m.from,m.seen,m.count,m.observed,m.repeats,jb(m.others));
        }
    }
    lifeTail(f);fputc('}',f);
}

// Adapter::prepare validates the exact same-version method, returns nullptr on
// success or a pre-submit refusal. It cannot mutate Cubase or pump messages.
// Adapter::issue makes exactly one checked call and does not claim an undo.
// No addresses, signatures, default adapters or trial invocation here.
template<class Adapter>
static void perform(FILE* f,const char* wire) {
    if (!needLevel(f,12u)) return;
    auto& q=ranges420::input420;
    Input x{};
    if (!parse(wire,q,x)) return projectError(f,"arranger_chain_arguments_invalid");
    if (!freshProject(q.root,q.epoch)) return projectError(f,"active_project_changed");
    if (!tcmd::begin(f,q.pid,q.root,"arranger_scope_required","edit_receipt_pending",
                     "active_project_changed","history_busy")) return;
    struct Busy { Busy() { state.busy=true; } ~Busy() { state.busy=false; } } busy;
    if (x.op==Op::Move || x.op==Op::Drop) return performMove442(f,q,x);
    auto& before=tr::order394::page[0];
    auto& after=tr::order394::page[1];
    Operation op{};
    Result r{};
    bool noop=false, measured=false, history=false, oneStep=false;
    unsigned calls=0;
    const char* why=nullptr;
    auto attempt=[&]{
        why=readPage(q,before);
        if (!why) why=resolve(before,x,op,r,noop);
        if (why) return;
        if (noop) { measured=true; return; }
        Adapter native{};
        if ((why=native.prepare(op))!=nullptr) return;
        if (!granted(12) || !ranges420::inScope(q,ranges420::view420)) {
            why="arranger_scope_changed"; return;
        }
        // No modal operation, UI input, extra history or separate creation
        // between validation of the live references and this single call.
        suspendNativeRegionCache();
        lr.submitted=true;
        pcall(calls);
        native.issue(op);
        why=readPage(q,after);
        if (why) return;
        why=effect(before,after,op,r);
        measured=!why;
        if (freshProject(q.root,q.epoch) && guardedHistory(ls.h1,q.root) && !ls.h1.busy) {
            history=true; oneStep=oneNewStep(ls.h0,ls.h1);
        }
    };
    if (!H16_GUARD(attempt,"arranger_chain_edit")) return lifeFault(f,"arranger_chain_edit");
    if (calls) wuse();
    if (!lr.submitted && why) return tcmd::refuse(f,why);
    const bool unknown=lr.submitted && !measured;
    if (!why && !noop && !r.changed) why="arranger_chain_change_not_observed";
    const auto& current=noop?before:after;
    fprintf(f,"\"ok\":%s,\"expected_pid\":%u,\"active_root\":\"%llx\","
              "\"submitted\":%s,\"submit_count\":%u,\"result_unknown\":%s,"
              "\"automatic_retry_allowed\":false,\"project_touched\":%s,"
              "\"history_ownership\":false,\"one_history_step\":%s,"
              "\"independent_readback\":%s,\"changed\":%s,\"track_ref\":",
               jb(!why),q.pid,static_cast<unsigned long long>(q.root),jb(lr.submitted),
               lr.submitted?1u:0u,jb(unknown),unknown || (lr.submitted && !r.changed)?"null":jb(r.changed),
               history?jb(oneStep):"null",jb(measured),measured?jb(r.changed):"null");
    harmony::hexId(f,q.track);
    fputs(",\"error\":",f); if (why) js(f,why); else fputs("null",f);
    if (measured) {
        fputs(",\"chain_ref\":",f); harmony::hexId(f,r.list);
        fputs(",\"active_chain_ref\":",f); harmony::hexId(f,current.active);
        fputs(",\"section_ref\":",f); harmony::hexId(f,r.section);
        if ((op.op==Op::Append && r.changed) || op.op==Op::Repeats) {
            const auto* observedList=findList(current,r.list);
            const auto* observedItem=observedList?itemAt(current,*observedList,r.entry):nullptr;
            if (observedItem) {
                unsigned occurrences=0;
                for (unsigned i=0;i<observedList->count;++i)
                    if (current.items[observedList->first+i].ref==observedItem->ref) ++occurrences;
                if (occurrences==1) {
                    fputs(",\"item_ref\":",f); harmony::hexId(f,observedItem->ref);
                    // The receipt advertises just the supported case. A float
                    // total alone could round whole+tiny_fraction to whole.
                    if (op.op==Op::Append && r.changed && current.active==r.list &&
                        observedItem->fraction==0.0 && r.entry==r.afterCount) {
                        const auto* oldList=findList(before,r.list);
                        const auto* old=(oldList && r.merged)?itemAt(before,*oldList,r.entry):nullptr;
                        if (!r.merged && observedItem->whole==1)
                            fputs(",\"whole_tail_v1\":\"new\"",f);
                        else if (old && old->ref==observedItem->ref && old->event==observedItem->event &&
                                 old->whole>0 && old->fraction==0.0 &&
                                 repeatsOf(*observedItem)==repeatsOf(*old)+1.0)
                            fputs(",\"whole_tail_v1\":\"merged\"",f);
                    }
                    if (x.extend454 && observedItem->ref==x.item)
                        fprintf(f,",\"exact_extension_v1\":%s",jb(observedItem->fraction==0.0 &&
                               static_cast<double>(observedItem->whole)==x.repeats));
                }
            }
        }
        fprintf(f,",\"entry\":%u,\"entry_count\":%u,\"merged\":%s",r.entry,r.afterCount,jb(r.merged));
        fprintf(f,",\"previous_entry_count\":%u",r.beforeCount);
        if (r.prior) fprintf(f,",\"previous_repeats\":%.17g",r.previous);
        if (r.have) fprintf(f,",\"repeats\":%.17g",r.observed);
    }
    lifeTail(f); fputc('}',f);
}
} } // namespace pr::chain424

namespace pr { namespace chain424 {

struct BindAppend426 {
    uintptr_t target=0;
    const char* prepare(const Operation& op) {
        if (!op.trackPrimary || !op.sectionPrimary || !op.list) return "arranger_track_and_section_required";
        uintptr_t current=0;
        if (!rdv(op.trackPrimary+472,current) || current!=op.list)
            return "arranger_active_chain_changed";
        target=state.base+0x1c966b0;
        if (rc::imageClass(state.report.image,target)!=rc::AddressClass::ImageCode)
            return "arranger_append_unavailable";
        return nullptr;
    }
    void issue(const Operation& op) {
        using Append=void(__fastcall*)(void*,void*);
        reinterpret_cast<Append>(target)(reinterpret_cast<void*>(op.trackPrimary),
                                          reinterpret_cast<void*>(op.sectionPrimary));
    }
};

struct BindRepeats451 {
    uintptr_t target=0;
    int32_t whole=0;
    double fraction=0.0;
    const char* prepare(const Operation& op) {
        if (!op.trackPrimary || !op.list || !op.item || !op.sectionPrimary)
            return "arranger_repeat_target_required";
        if (!std::isfinite(op.repeats) || op.repeats<0.0 || op.repeats>=2147483648.0)
            return "arranger_repeat_value_out_of_range";
        if (!ae::is(op.list,0x42c3728) || !ae::is(op.item,0x42c3658) ||
            !ae::holds(op.item+16,op.sectionPrimary))
            return "arranger_repeat_item_identity_mismatch";
        constexpr uintptr_t kSetRepeatRva=0x1c93e40;
        constexpr size_t kSetRepeatLen=190;
        constexpr uint64_t kSetRepeatFnv=0x83c996b7a2dc76edull;
        target=state.base+kSetRepeatRva;
        if (rc::imageClass(state.report.image,target)!=rc::AddressClass::ImageCode ||
            rc::imageClass(state.report.image,target+kSetRepeatLen-1)!=rc::AddressClass::ImageCode)
            return "arranger_repeat_unavailable";
        static unsigned char body[kSetRepeatLen];
        if (!rd(target,body,kSetRepeatLen) || cg::fnv1a64(body,kSetRepeatLen)!=kSetRepeatFnv)
            return "arranger_repeat_pin_mismatch";
        const double floored=std::floor(op.repeats);
        whole=static_cast<int32_t>(floored);
        fraction=op.repeats-floored;
        return nullptr;
    }
    void issue(const Operation& op) {
        using SetRepeat=void(__fastcall*)(void*,void*,void*,int32_t,double);
        reinterpret_cast<SetRepeat>(callAddress(target))(reinterpret_cast<void*>(op.trackPrimary),
                                                         reinterpret_cast<void*>(op.list),
                                                         reinterpret_cast<void*>(op.item),
                                                         whole,fraction);
    }
};

struct BindExisting426 {
    BindAppend426 append;
    BindRepeats451 repeats;
    const char* prepare(const Operation& op) {
        if (op.op==Op::Append) return append.prepare(op);
        if (op.op==Op::Repeats) return repeats.prepare(op);
        return "arranger_order_action_unavailable";
    }
    void issue(const Operation& op) {
        if (op.op==Op::Append) append.issue(op);
        else if (op.op==Op::Repeats) repeats.issue(op);
    }
};
static void handle(FILE* f,const char* wire) { perform<BindExisting426>(f,wire); }
} }


