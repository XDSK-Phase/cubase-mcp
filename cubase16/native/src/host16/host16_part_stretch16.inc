#pragma once
// The stretch stage of the shared part engine, inside namespace wr::geom16, before queue(). The host's own edit methods compute every
// new time into one private macro; this file reads that macro, hands it to the edit object and compares what was stored.
namespace stretch {
namespace ps = host16_part_stretch;
static host16_rows::Table<ps::Child> now, before, planned;
static unsigned nowCount = 0, beforeCount = 0;
static uint64_t nowRest = 0, beforeRest = 0;   // the content token of the children without their times
static ps::Plan plan;
static bool is(pg::Kind k) { return k == pg::Kind::StretchLeft || k == pg::Kind::StretchRight; }

static uintptr_t fixedTarget(const char* id) {
    const auto* row = ps::row(id);
    const auto r = host16::fixed::check(state.base, row, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{});
    if (r.ok) return state.base + row->rva;
    if (!gateLog.id) { gateLog.id = id; gateLog.why = r.why; }
    why = "part_geometry_call_gate_refused"; return 0;
}
// The stretch function: 2155 bytes, more than the shared gate reads, so its whole body is digested here.
static bool body() {
    const auto* row = ps::row("g.methods.stretch"); const uintptr_t at = state.base + row->rva;
    static unsigned char b[ps::rows::kStretchBody];
    auto code = [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; };
    const char* bad = !code(at) || !code(at + sizeof(b) - 1) ? "fixed_target_not_in_image_code" : !rd(at, b, sizeof(b)) || host16::fixed::fnv(b, sizeof(b)) != row->bodyFnv ? "fixed_target_body_digest_mismatch" : nullptr;
    if (!bad) return true;
    if (!gateLog.id) { gateLog.id = "g.methods.stretch"; gateLog.why = bad; }
    return stop("part_geometry_call_gate_refused");
}
static bool gates() { return fixedTarget("g.methods.get") && fixedTarget("g.macro.ctor") && body(); }
static uintptr_t method(uintptr_t object) {   // slot 13 of one of the six edit method classes, as 15 (stretch-native-stage.inc:21)
    uintptr_t vt = 0, target = 0; const char* detail = nullptr;
    if (object && rdv(object, vt)) for (const auto& c : ps::rows::kMethods)
        if (vt == state.base + c.vtable && rc::rttiIs(state.report.image, vt, c.rtti, 0, Reader{}, &detail) && rdv(vt + 8ull * ps::rows::kStretchSlot, target) &&
            target == state.base + ps::row("g.methods.stretch")->rva && body()) return target;
    if (!why) stop("Stretch_formal_parent_factory_slot68_required");
    return 0;
}
// Every scan of the engine passes the stretched Part here, right after its rows were read and tokenized.
// 15 stretch-frame.inc::payload and stretch-command-plan.hpp::matches both
// use event identity. A Note and CC at one tick can change list order. The
// native-order token for the receipt has already been captured in concretePart.
// Join only the post-submit scratch rows; keep the receipt, precommit scans,
// siblings, history and Undo comparison in their original order.
struct Check199 {
    const char* failed = nullptr;
    unsigned index = ~0u;
    uintptr_t eventId = 0;
    bool rejoined = false;
    bool miss(const char* what, unsigned row = ~0u, uintptr_t childAt = 0) {
        failed = what; index = row; eventId = childAt ? childAt + ttp::kGeneric : 0; return false;
    }
};
static Check199 diagnostic199;
static void align199(mr::MRow* rows199, unsigned count199) {
    if (count199 != beforeCount) return; // sameButTimes reports any count change.
    unsigned first199 = 0;
    while (first199 < count199 && rows199[first199].at == before[first199].at) ++first199;
    if (first199 == count199) return;
    // No allocation in the usual case. readEvents proved unique IDs, all
    // owner links, and stability in native order before we get here.
    static host16_rows::IdIndex original199;
    original199.clear();
    struct Clear199 { host16_rows::IdIndex& index199; ~Clear199() { index199.clear(); } } clear199{original199};
    for (unsigned i = first199; i < count199; ++i) {
        if (!original199.add(before[i].at, i)) {
            diagnostic199.miss("event_index_unavailable", i, before[i].at);
            return;
        }
    }
    for (unsigned i = first199; i < count199; ++i) {
        while (rows199[i].at != before[i].at) {
            const int target199 = original199.at(rows199[i].at);
            if (target199 < 0) {
                diagnostic199.miss("event_identity", i, rows199[i].at);
                return;
            }
            const unsigned pos199 = static_cast<unsigned>(target199);
            if (pos199 <= i || pos199 >= count199 || rows199[pos199].at == before[pos199].at) {
                diagnostic199.miss("event_duplicate", i, rows199[i].at);
                return;
            }
            std::swap(rows199[i], rows199[pos199]); // one more event is now in its original slot
        }
    }
    diagnostic199.rejoined = true;
}
static const char* seen(const mr::DirPart& dp, uintptr_t id, unsigned count, bool submitted199) {
    nowCount = 0; nowRest = 0;
    if (count > mr::kMaxPartEvents || !now.room(count)) return host16_rows::kNoMemory;
    mr::MRow* rows = mr::midiRows();
    if (submitted199 && plan.children) align199(rows, count);
    for (unsigned i = 0; i < count; ++i) {
        ps::Child& c = now[i]; c.at = rows[i].at; c.kind = rows[i].kind; c.start = rows[i].local; c.hasLength = rows[i].hasLength; c.length = rows[i].hasLength ? rows[i].length : 0; c.expression = rows[i].expression;
        rows[i].local = 0; rows[i].length = 0;   // the rows are not used again; the next scan reads them anew
    }
    nowCount = count;
    return mr::contentToken(id, dp.data, 0, 0, 0, rows, count, nowRest);
}
static bool alone(uintptr_t part) {   // 15 guard: no other Part shows the same content
    uintptr_t data = 0, other = 0; const tr::Snapshot& s = tr::snaps[1];
    if (!rdv(part + mr::kPeData, data)) return stop("Stretch_complete_before_frame_required");
    for (unsigned i = 1; i < s.count; ++i) {
        const tr::TNode& node = tr::nodeAt(s, i);
        if (node.kind != tr::Kind::Element || node.cls < 0 || ttp::kElementClasses[node.cls].elem != ttp::Elem::MidiPart || node.obj == part) continue;
        if (!rdv(node.obj + mr::kPeData, other)) return stop("Stretch_complete_before_frame_required");
        if (other == data) return stop("Stretch_shared_source_aliases_require_explicit_future_policy");
    }
    return true;
}
// After the common part of prior(): edges in seconds, native and canonical boundary are known.
static bool prior(pg::Plan& p, uintptr_t part) {
    const bool left = p.kind == pg::Kind::StretchLeft;
    if ((left ? p.canonical >= p.was.end : p.canonical <= p.was.start) || p.canonical == p.prior()) return stop("Stretch_positive_changed_native_span_required");
    if (!alone(part)) return false;
    if (!nowCount) return stop("Stretch_1_or_more_known_children_required");
    const double lo = p.before.offset, hi = lo + p.before.length, slack = 1e-6;   // units of the content; only the rounding of the sum
    for (unsigned i = 0; i < nowCount; ++i) {
        const ps::Child& c = now[i];
        if (c.kind != mr::mt::Note && c.kind != mr::mt::CC) return stop("Stretch_first_contract_only_Note_and_CC_children");
        if (c.expression) return stop("Stretch_nonempty_expression_queued_commands_not_yet_assessed");
        if (c.start < lo - slack || c.start >= hi || c.start + c.length > hi + slack) return stop("Stretch_outside_or_boundary_crossing_child_policy_unassessed");
    }
    if (!before.copy(now, nowCount) || !planned.room(nowCount)) return stop(host16_rows::kNoMemory);
    beforeCount = nowCount; beforeRest = nowRest; return true;
}
struct Memory {
    bool rd(uintptr_t a, void* out, size_t n) const { return a && host16_read_chain::rd(a, out, n); }
    uintptr_t base() const { return state.base; }
    bool sizeCommand(uintptr_t vt) const { const char* detail = nullptr; return rc::rttiIs(state.report.image, vt, ".?AVMSizeCommand@Steinberg@@", 0, Reader{}, &detail); }
};
static uintptr_t macro() {
    const uintptr_t make = fixedTarget("g.macro.ctor"), m = make ? allocate(ps::kMacroBytes) : 0; if (!m) return 0;
    const auto made = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(void*)>(callAddress(make))(reinterpret_cast<void*>(m))); wcall();
    uintptr_t a = 0, b = 0;
    if (made == m && rdv(m, a) && rdv(m + 0x10, b) && a == state.base + ps::kMacroVt && b == state.base + ps::kMacroVt16) return m;
    ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "Stretch_native_macro_constructor_role_mismatch_no_unknown_release";
    keptObject("w11_parts", run.ledger.unreleasableWhy); stop(run.ledger.unreleasableWhy); return 0;
}
static bool queue(pg::Plan& p, uintptr_t ctx, uintptr_t part, uintptr_t agg) {
    const uintptr_t give = geom16::fixedTarget("g.agg.append"), get = fixedTarget("g.methods.get"); if (!give || !get) return false;
    const auto methods = reinterpret_cast<uintptr_t (*)(void*)>(callAddress(get))(reinterpret_cast<void*>(ctx)); wcall();
    const uintptr_t fn = method(methods); if (!fn) return false;
    const uintptr_t m = macro(); if (!m) return false;
    const bool ok = reinterpret_cast<bool (*)(void*, void*, void*, void*, double, bool)>(callAddress(fn))(reinterpret_cast<void*>(methods), reinterpret_cast<void*>(part), reinterpret_cast<void*>(ctx),
        reinterpret_cast<void*>(m), p.canonical, p.kind == pg::Kind::StretchLeft); wcall();
    memcpy(&planned[0], &before[0], beforeCount * sizeof(before[0]));
    plan = ps::Plan{}; plan.part = part; plan.partValue = {p.before.start, p.before.length, p.before.offset}; plan.children = planned; plan.count = beforeCount; plan.limit = 8 * beforeCount + 64;
    const bool read = ps::walk(plan, Memory{}, m, 0);
    append(give, agg, m);   // the edit object owns the macro from here, also when the request ends without a Submit
    if (!ok) return stop("Stretch_original_factory_refused");
    if (!read) return stop(plan.why);
    p.after = {plan.partValue.start, plan.partValue.length, plan.partValue.offset};
    bool music = false; for (unsigned i = 0; i < beforeCount && !music; ++i) music = !ps::bits(planned[i].start, before[i].start) || !ps::bits(planned[i].length, before[i].length);
    if (!music || pg::same(p.after, p.before)) return stop("Stretch_requires_actual_child_timing_and_Part_change");
    return pg::usable(p.after) || stop("Stretch_command_nonfinite_active_payload");
}
static bool sameButTimes(const pm::Music& a, const pm::Music& b) {
    const pm::Item &x = a.targeted[0], &y = b.targeted[0];
    if (!a.complete || !b.complete || a.present != b.present) return diagnostic199.miss("part_set");
    if (a.siblingCount != b.siblingCount || a.siblings.h != b.siblings.h) return diagnostic199.miss("other_part_changed");
    if (x.id != y.id || x.track != y.track) return diagnostic199.miss("part_or_track");
    if (x.data != y.data) return diagnostic199.miss("part_data");
    if (x.count != y.count || nowCount != beforeCount) return diagnostic199.miss("event_count");
    if (diagnostic199.failed) return false;
    return nowRest == beforeRest || diagnostic199.miss("event_payload");
}
static bool stored() {   // the children hold exactly what the commands said
    if (nowCount != beforeCount) return diagnostic199.miss("event_count");
    for (unsigned i = 0; i < nowCount; ++i) {
        if (now[i].at != planned[i].at) return diagnostic199.miss("event_identity", i, now[i].at);
        if (!ps::bits(now[i].start, planned[i].start)) return diagnostic199.miss("event_start", i, now[i].at);
        if (!ps::bits(now[i].length, planned[i].length)) return diagnostic199.miss("event_length", i, now[i].at);
    }
    return true;
}
}  // namespace stretch
