#pragma once
// The geometry stage of the shared part engine (partEngine), inside namespace wr, before it. Slip and both sizing modes use the
// engine, the receipt and the Undo of the part move; only the plan, the queued command and the read-back are here.
namespace geom16 {
namespace pg = host16_part_geometry;
namespace gp = host16::part_geometry_profile;
static constexpr GateTable kSetterTable = {gp::kSetOffset, 1, nullptr, 0};
constexpr uintptr_t kProjectTime = 0x5513120;   // the time descriptor of the project (seconds); also in host16_call_targets.hpp
enum Family : uint8_t { Move = 0, Size = 1, Slip = 2, SlipBatch = 3, Stretch = 4 };   // PartReceipt::geometry
static pg::Plan plan[kPartMax];
static const char* why = nullptr;
static bool opSingle(FILE* f, const char* kind, const char* args, const live_ui::Hold& hold);   // host16_part_geometry16_ops.inc
static bool batch = false;   // a parts= wire; 15 names an unchanged target differently there
static bool stop(const char* text) { why = text; return false; }

static uintptr_t fixedTarget(const char* id) {
    const auto* row = pg::row(id);
    const auto r = host16::fixed::check(state.base, row, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{});
    if (r.ok) return state.base + row->rva;
    if (!gateLog.id) { gateLog.id = id; gateLog.why = r.why; }
    why = "part_geometry_call_gate_refused";
    return 0;
}
namespace stretch { static bool is(pg::Kind k); static bool gates(); static bool prior(pg::Plan& p, uintptr_t part); }   // host16_part_stretch16.inc
// Every function this request may reach, against the live image, before the first host call.
static bool gates(unsigned i) {
    const pg::Kind k = plan[i].kind;
    static constexpr const char* const always[] = {"g.time.start", "g.time.end", "g.time.origin"};
    static constexpr const char* const slip[] = {"g.time.offset", "g.time.offsetToSeconds"};
    static constexpr const char* const size[] = {"g.time.toNative", "g.time.toSeconds", "g.alloc", "g.agg.append"};
    static constexpr const char* const edges[] = {"g.time.contentDesc", "g.time.ctxDesc", "g.time.convert", "g.size.ctor"};
    for (const char* id : always) if (!fixedTarget(id)) return false;
    if (k == pg::Kind::Slip) {
        for (const char* id : slip) if (!fixedTarget(id)) return false;
        return fgate(kSetterTable, pj.t[i].obj + ttp::kGeneric, "g.part.setOffset", true);
    }
    for (const char* id : size) if (!fixedTarget(id)) return false;
    if (k == pg::Kind::NormalLeft) return fixedTarget("g.size.startCtor") != 0;
    if (stretch::is(k)) return stretch::gates();
    for (const char* id : edges) if (!fixedTarget(id)) return false;
    return true;
}
static double map(const char* id, uintptr_t ctx, double v) {           // seconds <-> the domain of the track
    const uintptr_t t = fixedTarget(id); if (!t) return NAN;
    const double r = reinterpret_cast<double (*)(void*, double)>(callAddress(t))(reinterpret_cast<void*>(ctx), v); wcall(); return r;
}
static double ofPart(const char* id, uintptr_t ctx, uintptr_t part) {  // an edge of the Part in seconds
    const uintptr_t t = fixedTarget(id); if (!t) return NAN;
    const double r = reinterpret_cast<double (*)(void*, void*)>(callAddress(t))(reinterpret_cast<void*>(ctx), reinterpret_cast<void*>(part)); wcall(); return r;
}
static double offsetMap(const char* id, uintptr_t ctx, uintptr_t part, double v) {
    const uintptr_t t = fixedTarget(id); if (!t) return NAN;
    const double r = reinterpret_cast<double (*)(void*, void*, double)>(callAddress(t))(reinterpret_cast<void*>(ctx), reinterpret_cast<void*>(part), v); wcall(); return r;
}
static bool seconds(uintptr_t ctx, uintptr_t part, pg::Seconds& s) {
    s.start = ofPart("g.time.start", ctx, part); s.end = ofPart("g.time.end", ctx, part); s.origin = ofPart("g.time.origin", ctx, part);
    return std::isfinite(s.start) && std::isfinite(s.end) && std::isfinite(s.origin);
}
static bool raw(uintptr_t part, pg::Raw& r) {
    return rdv(part + ttp::kPartStart, r.start) && rdv(part + ttp::kPartLength, r.length) && rdv(part + ttp::kPartOffset, r.offset) && pg::usable(r);
}
static double toContent(uintptr_t descriptor, double s) {              // project seconds to the time domain of the content
    const uintptr_t t = fixedTarget("g.time.convert"); if (!t) return NAN;
    const double r = reinterpret_cast<double (*)(void*, void*, double)>(callAddress(t))(reinterpret_cast<void*>(state.base + kProjectTime), reinterpret_cast<void*>(descriptor), s); wcall(); return r;
}
static bool unchanged() { return stop(batch ? "whole_batch_refuses_no_change_target" : "no_change_requested"); }
static bool edgePlan(pg::Plan& p, uintptr_t ctx, uintptr_t part) {
    const uintptr_t tC = fixedTarget("g.time.contentDesc"), tT = fixedTarget("g.time.ctxDesc"); if (!tC || !tT) return false;
    const auto content = reinterpret_cast<uintptr_t (*)(void*, void*)>(callAddress(tC))(reinterpret_cast<void*>(ctx), reinterpret_cast<void*>(part)); wcall();
    const auto track = reinterpret_cast<uintptr_t (*)(void*)>(callAddress(tT))(reinterpret_cast<void*>(ctx)); wcall();
    pg::Descriptor a{}, b{};
    if (!content || !track || !rd(content, &a, sizeof(a)) || !rd(track, &b, sizeof(b))) return stop("part_time_descriptor_unreadable");
    p.sameDomain = pg::sameDomain(a, b);
    const bool right = pg::sizingRight(p.kind);
    if (p.sameDomain && right && p.native == p.before.start + p.before.length) return unchanged();
    if (p.sameDomain) right ? pg::rightEdge(p) : pg::leftEdge(p);
    else {
        const double end = toContent(content, p.was.end), target = toContent(content, p.canonical);
        if (!why && right && target == end) return unchanged();
        if (right) { const double start = toContent(content, p.was.start); pg::rightEdgeConverted(p, start, end, target); } else pg::leftEdgeConverted(p, end, target);
        if (why) return false;
    }
    return pg::usable(p.after) || stop(right ? "positive_right_sizing_span_required" : "left_boundary_mapping_or_positive_span_invalid");
}
// Before anything is queued: the present edges, the expected values of the wire, and what the request means in the domain of the Part.
static bool prior(unsigned i) {
    pg::Plan& p = plan[i]; const PartTarget& x = pj.t[i]; const uintptr_t ctx = pj.k[x.k].ctx - taf::kCtxIfaceInPrimary, part = x.obj;
    why = nullptr;
    if (!raw(part, p.before) || !seconds(ctx, part, p.was)) return why ? false : stop("formal_parent_and_raw_Part_geometry_required");
    if (p.hasExpected && (!closeSeconds(p.prior(), p.expected) || (p.kind == pg::Kind::NormalLeft && !closeSeconds(p.was.end, p.expectedEnd))))
        return stop("target_plan_disagrees_with_before_graph");   // 15 planMatchesBefore: the request was made from an older read
    p.after = p.before;
    if (p.kind == pg::Kind::Slip) {
        p.native = offsetMap("g.time.offset", ctx, part, p.was.start - p.requested);
        p.canonical = p.was.start + offsetMap("g.time.offsetToSeconds", ctx, part, -p.native);
        if (why) return false;
        if (!std::isfinite(p.native) || !pg::position(p.canonical, true)) return stop("native_geometry_plan_nonfinite_or_invalid");
        // The setter is called with the canonical origin: this is the offset it stores.
        p.after.offset = p.native = offsetMap("g.time.offset", ctx, part, p.was.start - p.canonical); p.flags = 8;
        if (why || !std::isfinite(p.native)) return why ? false : stop("native_geometry_plan_nonfinite_or_invalid");
        return p.native != p.before.offset || unchanged();
    }
    p.native = map("g.time.toNative", ctx, p.requested); p.canonical = map("g.time.toSeconds", ctx, p.native);
    if (why) return false;
    if (!std::isfinite(p.native) || !pg::position(p.canonical, false)) return stop("native_geometry_plan_nonfinite_or_invalid");
    if (stretch::is(p.kind)) return stretch::prior(p, part);
    if (pg::sizingRight(p.kind)) {
        if (p.canonical <= p.was.start) return stop("positive_right_sizing_span_required");
        return edgePlan(p, ctx, part);
    }
    if (p.canonical >= p.was.end) return stop("left_boundary_mapping_or_positive_span_invalid");
    if (p.native == p.before.start) return unchanged();
    return p.kind == pg::Kind::NormalLeft || edgePlan(p, ctx, part);   // normal_left: the host's own start command computes the rest (queue)
}
struct Command { uint16_t flags = 0; pg::Raw v{}; double factor = 0; uintptr_t event = 0, owner = 0; };
static bool readCommand(uintptr_t m, Command& c) {
    return rdv(m + gp::kSizeFlags, c.flags) && rdv(m + gp::kSizeStart, c.v.start) && rdv(m + gp::kSizeLength, c.v.length) && rdv(m + gp::kSizeOffset, c.v.offset) &&
           rdv(m + gp::kSizeFactor, c.factor) && rdv(m + gp::kSizeEvent, c.event) && rdv(m + gp::kSizeOwner, c.owner);
}
static uintptr_t allocate(size_t bytes = gp::kSizeBytes) {
    const uintptr_t t = fixedTarget("g.alloc"); if (!t) return 0;
    void* m = reinterpret_cast<void* (*)(size_t)>(callAddress(t))(bytes); wcall();
    if (!m) { stop("native_command_allocation_failed"); return 0; }
    memset(m, 0, bytes); return reinterpret_cast<uintptr_t>(m);
}
// The object the constructor returned is the command we asked for, for this Part and this track. Anything else is not touched again.
static bool isCommand(uintptr_t made, uintptr_t memory, const char* rtti, uintptr_t part, uintptr_t owner, Command& c) {
    uintptr_t vt = 0; uint32_t refs = 0; const char* detail = nullptr;
    if (made == memory && rdv(memory, vt) && rc::rttiIs(state.report.image, vt, rtti, 0, Reader{}, &detail) && rdv(memory + wf::kRefCountInPrimary, refs) && refs == 1 &&
        readCommand(memory, c) && c.event == part && c.owner == owner) return true;
    ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "part_size_command_identity_unverified";   // never released: we do not know what it is
    keptObject("w11_parts", "part_size_command_identity_unverified");
    return stop("part_size_command_identity_unverified");
}
static void append(uintptr_t t, uintptr_t agg, uintptr_t command) {   // the edit object owns the command from here, submitted or not
    reinterpret_cast<void (*)(void*, void*)>(callAddress(t))(reinterpret_cast<void*>(agg - wf::kAggPrimaryInIface), reinterpret_cast<void*>(command)); wcall();
}
static uintptr_t startCommand(pg::Plan& p, uintptr_t ctx, uintptr_t part, uintptr_t owner, Command& c) {   // left edge, the content stays in time
    const uintptr_t t = fixedTarget("g.size.startCtor"), m = t ? allocate() : 0; if (!m) return 0;
    void* made = reinterpret_cast<void* (*)(void*, void*, void*, double)>(callAddress(t))(reinterpret_cast<void*>(m), reinterpret_cast<void*>(part), reinterpret_cast<void*>(ctx), p.native); wcall();
    return isCommand(reinterpret_cast<uintptr_t>(made), m, ".?AVMSizeStartCommand@Steinberg@@", part, owner, c) ? m : 0;
}
static uintptr_t sizeCommand(const pg::Raw& v, uintptr_t part, uintptr_t owner, Command& c) {   // start, length and offset as given
    const uintptr_t t = fixedTarget("g.size.ctor"), m = t ? allocate() : 0; if (!m) return 0;
    void* made = reinterpret_cast<void* (*)(void*, void*, void*, double, double, double, double, bool)>(callAddress(t))(
        reinterpret_cast<void*>(m), reinterpret_cast<void*>(part), reinterpret_cast<void*>(owner), v.start, v.length, v.offset, -1.0, false); wcall();
    return isCommand(reinterpret_cast<uintptr_t>(made), m, ".?AVMSizeCommand@Steinberg@@", part, owner, c) ? m : 0;
}
#include "host16_part_stretch16.inc"
// One command of the host in the edit object. A command that is not what the plan says is handed over as well, so that the edit
// object frees it, and the request ends without a Submit.
static bool queue(unsigned i, uintptr_t agg) {
    pg::Plan& p = plan[i]; const PartTarget& x = pj.t[i]; const uintptr_t iface = pj.k[x.k].ctx, ctx = iface - taf::kCtxIfaceInPrimary, part = x.obj;
    why = nullptr;
    if (!setter_guard::allowed(part, iface, agg, {})) return stop("mode_zero_aggregate_required");
    if (p.kind == pg::Kind::Slip) {
        const uintptr_t gen = part + ttp::kGeneric, t = ftarget(kSetterTable, gen, "g.part.setOffset"); if (!t) return stop("part_geometry_call_gate_refused");
        const int32_t r = reinterpret_cast<SetTime>(callAddress(t))(reinterpret_cast<void*>(gen), reinterpret_cast<void*>(iface), p.was.start - p.canonical, reinterpret_cast<void*>(agg)); wcall();
        return r == 0 || stop("native_Part_geometry_setter_rejected");
    }
    uintptr_t owner = 0; Command c{}; pg::Raw now{};
    if (stretch::is(p.kind)) return stretch::queue(p, ctx, part, agg) && ((raw(part, now) && pg::same(now, p.before)) || stop("Stretch_factory_staging_changed_or_observation_unknown_no_submit"));
    if (!rdv(ctx + taf::kCtxOwner, owner) || !owner) return stop("retained_context_or_aggregate_identity_unavailable");
    const uintptr_t give = fixedTarget("g.agg.append"); if (!give) return false;   // before a command exists
    uintptr_t command = 0;
    if (p.kind == pg::Kind::NormalLeft) {
        command = startCommand(p, ctx, part, owner, c); if (!command) return false;
        const bool good = (c.flags & 0x1e) == 0x0e && c.v.start == p.native && pg::usable(c.v);
        p.after = c.v; p.flags = c.flags;
        append(give, agg, command);
        if (!good) return stop("normal_left_command_payload_or_owner_invalid");
    } else {
        command = sizeCommand(p.after, part, owner, c); if (!command) return false;
        const bool good = c.flags == 15 && c.factor == -1.0 && pg::same(c.v, p.after);
        p.flags = c.flags;
        append(give, agg, command);
        if (!good) return stop("original_sizing_moves_command_payload_or_precommit_mismatch");
    }
    return (raw(part, now) && pg::same(now, p.before)) || stop("constructor_changed_part_before_submit");
}
// After the Submit: the Part holds what the command says, and its context answers the edges in seconds.
static const char* effect(unsigned i, const double* g) {   // g: start, length, offset of the last tree walk
    const pg::Plan& p = plan[i];
    return pg::same({g[0], g[1], g[2]}, p.after) ? nullptr : "selected_Part_geometry_native_content_or_typed_CCshape_changed";
}
static bool readBack(unsigned i) {
    pg::Plan& p = plan[i]; const PartTarget& x = pj.t[i];
    p.read = seconds(pj.k[x.k].ctx - taf::kCtxIfaceInPrimary, x.obj, p.is);
    if (!p.read || !closeSeconds(p.accepted(), p.canonical)) return false;
    if (p.kind == pg::Kind::Slip) return closeSeconds(p.is.start, p.was.start) && closeSeconds(p.is.end, p.was.end);
    if (stretch::is(p.kind) && !stretch::stored()) return false;
    if (pg::sizingRight(p.kind) || p.kind == pg::Kind::StretchRight)
        return closeSeconds(p.is.start, p.was.start) && (p.kind != pg::Kind::NormalRight || closeSeconds(p.is.origin, p.was.origin));
    return closeSeconds(p.is.end, p.was.end) && (p.kind != pg::Kind::NormalLeft || closeSeconds(p.is.origin, p.was.origin));
}
}  // namespace geom16
