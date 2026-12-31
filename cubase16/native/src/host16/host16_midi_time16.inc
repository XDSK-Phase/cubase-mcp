// The times of the rows, converted by the host (lane "midi"). Inside namespace wr, after the Part's context was obtained.
// 15: midi-part-mixed-edit.inc:41-45, 96-97, 119-126 and position-wire-core.hpp nearestSeconds. The host's setters take project
// seconds and store them with the converter of the Part's context; the two functions called here are that converter and its
// inverse, so no copy of the tempo map decides about an edit. Values are relative to the Part's origin, as the stored ones are.
namespace midi_time {
struct Map {
    void* context = nullptr; uintptr_t toNative = 0, toSeconds = 0;
    double call(uintptr_t t, double v) const { const double r = reinterpret_cast<double (*)(void*, double)>(callAddress(t))(context, v); wcall(); ++run.conversionCalls; return r; }
    double native(double seconds) const { return call(toNative, seconds); }
    double seconds(double native) const { return call(toSeconds, native); }
    // The same Part, context and conversion span before any setter runs. Never reuse between calls.
    struct Edge { double local=0, sec=0; } edges[2]{};
    unsigned next=0;
    bool nearest(double native, double& s) {
        for (unsigned j=0;j<next && j<2;++j) {
            if (native==edges[j].local) { s=edges[j].sec; ++run.sharedEdges; return true; }
        }
        int probes = 0; bool exact = false;
        if (!position_wire::nearestSeconds(native, [&](double n) { return seconds(n); }, [&](double x) { return this->native(x); }, s, probes, exact)) return false;
        edges[next++ & 1u]={native,s}; return true;
    }
};
static uintptr_t gate(const char* id) {
    const auto* row = host16::fixed::find(host16::part_geometry_profile::kFixed, id);
    const auto r = host16::fixed::check(state.base, row, [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{});
    if (r.ok) return state.base + row->rva;
    if (!gateLog.id) { gateLog.id = id; gateLog.why = r.why; }
    return 0;
}
static double noise = wc::kTickNoise;   // how far a stored value may be from the requested one, in the unit it is stored in
// Every row that names a time, before the first setter. Rows of a Part stored in seconds are put into seconds here, so that
// everything after this compares what is stored.
static const char* rows(const EditReq& e, const PartFrame& pf, uintptr_t ctx) {
    noise = pf.clock.periodic ? 1e-9 / pf.clock.period : wc::kTickNoise;
    bool any = false; for (size_t i = 0; i < e.count; ++i) any = any || resolved[i].timed;
    if (!any) return nullptr;
    Map m; m.context = reinterpret_cast<void*>(ctx - 0xe0);   // its class and owner were checked (midiContextBelongs)
    if (!(m.toNative = gate("g.time.toNative")) || !(m.toSeconds = gate("g.time.toSeconds"))) return "part_time_converter_call_gate_refused";
    if (!pf.clock.stored()) {   // the read worked the origin out; the host's own answer must be the same place
        const double zero = m.seconds(0);
        if (!(pf.clock.periodic ? std::fabs(zero - pf.clock.zero) <= 1e-9 : std::fabs(tbr::toTick(zero) - pf.origin) <= 2 * noise)) return "tick_mapping_witness_failed_refusing_tick_edits";
    }
    // Reuse the old anchor in a chord only within this Part and this staging pass.
    double priorLocal306 = NAN, priorSeconds306 = 0;
    for (size_t i = 0; i < e.count; ++i) {
        wc::Row& r = reqRows[i]; Resolved& x = resolved[i]; if (!x.timed) continue;
        const bool fresh = r.inserting(); double start = r.hasTick ? r.tick : x.target->local, end = start + r.length;
        if (pf.clock.periodic) {
            const double tick = r.hasTick ? r.tick : pf.clock.at(start) - pf.origin;
            if (r.hasTick) start = m.native(tbr::toSeconds(pf.origin + tick));
            end = m.native(tbr::toSeconds(pf.origin + tick + r.length));
            if (start < 0 && start >= -noise) start = 0;   // the first tick of the Part, but for rounding
        }
        if (!m.nearest(start, x.startSeconds)) return fresh ? "insert_start_tick_has_no_seconds_value" : "start_tick_has_no_seconds_value";
        if (r.hasTick) r.tick = start;
        if (!r.hasLength) continue;
        // A queued setStart has not yet moved an attached note when setLength
        // converts the seconds span to a stored length. Use the same pre-edit
        // anchor as Cubase. A detached insert already sits at its new start.
        // Periodic content stores linear time: keep its target interval above.
        double lengthStart = x.startSeconds;
        if (!fresh && r.hasTick && !pf.clock.periodic && x.target->local != start) {
            const double prior = x.target->local;
            if (prior != priorLocal306) {
                priorSeconds306 = m.seconds(prior);
                if (!std::isfinite(priorSeconds306)) return "start_tick_has_no_seconds_value";
                priorLocal306 = prior;
            }
            lengthStart = priorSeconds306;
            end = prior + r.length;
        }
        double s = 0;
        if (!m.nearest(end, s)) return fresh ? "insert_end_tick_has_no_seconds_value" : "end_tick_has_no_seconds_value";
        x.lengthSeconds = s - lengthStart;
        if (pf.clock.periodic) r.length = end - start;
        if (!(x.lengthSeconds > 0) || !(r.length > 0)) return "length_must_be_positive";
    }
    return nullptr;
}
}  // namespace midi_time
