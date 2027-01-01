// Where the events of one Part lie in project ticks (lane "partgeo"), for the .mid export of host16_parts_exchange.inc. Inside namespace wr.
// 15 converts every event to seconds with the time context of the Part and back to ticks with the tempo map (p0_smf_export_operation.inc:49-60),
// so it needs no rule about the kind of track. Here the host gives the edges of the Part in seconds. For tick descriptors we check
// those edges against the stored ticks. Other units take the existing host conversion, even if the numbers happen to coincide.
namespace p5 { namespace clock16 {
struct Span { double start = 0, end = 0; };
static host16_part_geometry::Seconds edges;
static std::vector<Span>& spans() { static auto* const p = new std::vector<Span>; return *p; }   // project ticks of every row, only when !stored; nothing is constructed when the DLL loads
static double endTick = 0;
static bool stored = false;           // every start AND every duration is stored in project ticks
static bool faulted = false;
static uint64_t calls = 0;

// D156 Tempo::same / tempoNativeFramesEqual. readTempo has separately
// validated each observation (including any valid cached seconds). Do
// not compare a derived seconds cache, padding or transient object flags
// as if they were edits to the tempo map. Keep node identity and order.
struct Timeline {
    struct Node { uintptr_t id; double tick; float spq; int type; };
    uintptr_t root = 0, owner = 0, collection = 0;
    uint32_t bpm = 0;
    uint8_t mode = 0;
    unsigned count = 0;
    Node events[tbr::tp::kMaxTempoEvents];  // static instances only

    static bool readable(uintptr_t project) {
        const auto& t = tbr::tempo;
        return t.attempted && t.ownerOk && t.fixedRead && t.snap && t.snap->root == project &&
               (t.fixed || t.nodesOk) && t.n <= tbr::tp::kMaxTempoEvents;
    }
    void capture() {
        const auto& t = tbr::tempo;
        root = t.snap->root; owner = t.snap->track; collection = t.snap->node;
        bpm = t.bpmBits; mode = t.snap->trackWords[tbr::tp::kFixedFlagInTrack];
        count = t.n;
        for (unsigned i=0; i<count; ++i)
            events[i] = {t.snap->ev[i], t.ev[i].tick, t.ev[i].spq, t.ev[i].type};
    }
    bool current() const {
        const auto& t = tbr::tempo;
        if (!readable(root) || t.snap->track != owner || t.snap->node != collection ||
            t.bpmBits != bpm || t.snap->trackWords[tbr::tp::kFixedFlagInTrack] != mode || t.n != count) return false;
        for (unsigned i=0; i<count; ++i) {
            const auto& e = events[i];
            if (e.id != t.snap->ev[i] || e.tick != t.ev[i].tick ||
                e.spq != t.ev[i].spq || e.type != t.ev[i].type) return false;
        }
        return true;
    }
};

static double toProject(uintptr_t descriptor, double v) {   // the time domain of the content to project seconds
    const uintptr_t t = geom16::fixedTarget("g.time.convert"); if (!t) return NAN;
    const double r = reinterpret_cast<double (*)(void*, void*, double)>(callAddress(t))(reinterpret_cast<void*>(descriptor), reinterpret_cast<void*>(state.base + geom16::kProjectTime), v); wcall(); return r;
}
static bool gates() {
    static constexpr const char* const used[] = {"g.time.start", "g.time.end", "g.time.origin", "g.time.contentDesc", "g.time.ctxDesc", "g.time.convert"};
    for (const char* id : used) if (!geom16::fixedTarget(id)) return false;
    return true;
}
static bool ticksOf(double seconds, double tick) { return closeSeconds(seconds, tbr::toSeconds(tick)); }
// The Note Expression list owns the unit of the Note length, even on a
// musical Part with a fully populated tempo cache. Snapshot this separately:
// the ordinary Part content token covers children, not the list descriptor.
// This runs under the same guard on both sides of SMF encoder/publication.
struct LengthDomains {
    uint64_t stamp = 0;
    unsigned ticks = 0, periodic = 0;
};
static const char* captureLengths(LengthDomains& out) {
    mr::mc::Fnv hash;
    out = LengthDomains{};
    for (unsigned i = 0; i < mr::rowCount; ++i) {
        auto& r = mr::midiRows()[i];
        if (!r.expressionOwner) continue;
        bool nestedOk = r.nested.complete && !r.nested.why;
        if (!nestedOk && r.kind == mr::mt::Note && r.expression && r.nested.why &&
            !strcmp(r.nested.why, "note_expression_list_class_unverified")) {
            namespace ex = mr::expr;
            const ex::Native mem;
            if (mem.object(r.expressionOwner) && mem.is(r.expressionOwner, 0, ex::providerVt252, ex::provider252)) {
                const auto observed = ex::readProvider252(mem, r.expressionOwner, nullptr, r.id);
                if (observed.complete && !observed.why && observed.provider252Seen) {
                    r.nested = observed;
                    nestedOk = true;
                }
            }
        }
        mr::Domain16 length;
        if (!r.hasLength || !nestedOk || !mr::domainOf(r.expressionOwner, length))
            return "smf_note_length_time_domain_unreadable";
        if (!length.known()) return "smf_note_length_time_domain_unconfirmed";
        // Compare exactly the domain fields that Parts::Units compares. +4 is
        // padding, +16 is part of the tick provider and has no periodic meaning.
        hash.add(r.id); hash.add(r.expressionOwner);
        if (r.nested.provider252Seen) mr::expr::addToken(hash, r.nested);
        hash.add(length.kind); hash.add(length.period);
        if (!length.periodic()) hash.add(length.payload);
        r.lengthKind = length.kind;
        r.lengthPeriod = length.seconds() ? length.period : 0;
        if (length.ticks()) ++out.ticks; else ++out.periodic;
    }
    out.stamp = hash.h;
    return nullptr;
}
static const char* convert(uintptr_t ctx, uintptr_t part, const double (&g)[3], const LengthDomains& lengths, bool tickOwners) {
    if (!geom16::seconds(ctx, part, edges)) return "smf_part_edges_unreadable_from_the_host";
    const uintptr_t tC = geom16::fixedTarget("g.time.contentDesc"), tT = geom16::fixedTarget("g.time.ctxDesc"); if (!tC || !tT) return "part_geometry_call_gate_refused";
    const auto content = reinterpret_cast<uintptr_t (*)(void*, void*)>(callAddress(tC))(reinterpret_cast<void*>(ctx), reinterpret_cast<void*>(part)); wcall();
    const auto track = reinterpret_cast<uintptr_t (*)(void*)>(callAddress(tT))(reinterpret_cast<void*>(ctx)); wcall();
    host16_part_geometry::Descriptor a{}, b{};
    if (!content || !track || !rd(content, &a, sizeof(a)) || !rd(track, &b, sizeof(b))) return "part_time_descriptor_unreadable";
    const bool contentTicks = tickOwners && a.kind == 0 && host16_part_geometry::sameDomain(a, b) && ticksOf(edges.start, g[0]) &&
        ticksOf(edges.end, g[0] + g[1]) && ticksOf(edges.origin, g[0] - g[2]);
    stored = contentTicks && !lengths.periodic;
    if (stored) return nullptr;
    const double origin = contentTicks ? g[0] - g[2] : geom16::toContent(content, edges.origin);
    endTick = contentTicks ? g[0] + g[1] : tbr::toTick(edges.end);
    if (!std::isfinite(origin) || !std::isfinite(endTick)) return "smf_part_end_roundtrip_failed";
    for (unsigned i = 0; i < mr::rowCount; ++i) {
        const auto& r = mr::midiRows()[i]; Span& s = spans()[i];
        const double at = origin + r.local;
        const double startSeconds = contentTicks ? 0 : toProject(content, at);
        if (!std::isfinite(at) || !std::isfinite(startSeconds)) return "smf_unverified_or_negative_event_tick";
        s.start = contentTicks ? at : tbr::toTick(startSeconds);
        if (!std::isfinite(s.start)) return "smf_unverified_or_negative_event_tick";
        if (!r.hasLength) s.end = s.start;
        else if (r.expressionOwner) {
            mr::Domain16 own; own.kind = r.lengthKind; own.period = r.lengthPeriod;
            if (own.ticks()) s.end = s.start + r.length;
            else if (own.seconds()) {
                // Convert the absolute end through the tempo map. A duration
                // multiplied by the onset BPM would drift across tempo changes.
                const double off = (contentTicks ? tbr::toSeconds(s.start) : startSeconds) + r.length * own.period;
                if (!std::isfinite(off)) return "smf_note_length_time_conversion_failed";
                s.end = tbr::toTick(off);
            } else return "smf_note_length_time_domain_unconfirmed";
        } else s.end = contentTicks ? at + r.length : tbr::toTick(toProject(content, at + r.length));
        if (!std::isfinite(s.end)) return "smf_unverified_or_negative_event_tick";
    }
    return nullptr;
}
// After the rows of the Part were read. Memory of the project is not changed: a context is taken and given back.
static const char* measure(uintptr_t root, uintptr_t part, uintptr_t track, const char* container, const double (&g)[3], const LengthDomains& lengths, bool tickOwners) {
    const uint64_t before = state.hostCalls; const char* why = nullptr; uintptr_t ctx = 0;
    spans().assign(mr::rowCount, Span{}); stored = faulted = false; rc::resetInPlace(run); rc::resetInPlace(edges); geom16::why = nullptr;
    auto ask = [&] {
        if (!fgate(kArrangeTable, track, container, false) || !gates()) { why = "part_geometry_call_gate_refused"; return; }
        ctx = acquireContext(root, track + ttp::kGeneric);
        if (!ctx) { why = run.why ? run.why : "part_context_call_gate_refused"; return; }
        if ((why = trackContextCheck(ctx, track, container)) != nullptr) return;
        why = convert(ctx - taf::kCtxIfaceInPrimary, part, g, lengths, tickOwners);
    };
    auto drop = [&] { releaseCtx(ctx); };
    if (!H16_GUARD(ask, "host16_part_smf_time")) { faulted = true; why = "read_chain_guarded_fault_during_host_call"; }
    if (ctx && !H16_GUARD(drop, "host16_part_smf_context")) { faulted = true; why = "read_chain_guarded_fault_during_host_call"; }
    calls = state.hostCalls - before;
    return why;
}
}}  // namespace p5::clock16
