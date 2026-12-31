// The stored time domain of a list, Part or event container (owner: lane "midi"; also for automation lists). Inside namespace mr.
// Map: results/astra-values/fable-static/timedomain (sealed 2026-12-24). 24 bytes at +0x38 of the object: kind 0 = ticks of the
// tempo map whose pointer follows; 0x11 = through the tempo and signature maps (not decoded); every other kind = a period, project
// seconds per stored unit (kind 1: 1.0, so seconds; kind 10: one sample).
// The start of an event is in the domain of the list that owns it. Memory only; tbr::readTimeBase must have run.
struct Domain16 {
    int32_t kind = -1, pad = 0; double period = 0; uint64_t payload = 0;
    bool ticks() const { return kind == 0; }
    bool periodic() const { return kind > 0 && kind != 0x11; }
    bool seconds() const { return periodic() && std::isfinite(period) && period > 0; }   // project seconds = stored value * period
    bool known() const { return ticks() || seconds(); }
    double toSeconds(double v) const { return seconds() ? v * period : tbr::toSeconds(v); }
    double toTick(double v) const { return seconds() ? wholeTick(tbr::toTick(v * period)) : v; }
    static double wholeTick(double t) { const double n = std::nearbyint(t); return std::fabs(t - n) <= 1e-6 ? n : t; }   // 15: kTickNoise
};
static_assert(sizeof(Domain16) == 24, "the stored domain");
constexpr uint32_t kDomainAt = 0x38;
struct DomainSlot { uintptr_t vt; unsigned slot; uintptr_t target; const char* hex; };   // the getter that names the field
static bool domainPin(const DomainSlot& p) {
    uintptr_t t = 0; return rdv(state.base + p.vt + 8ull * p.slot, t) && t == state.base + p.target && bytesAt(p.target, p.hex);
}
static bool domainOf(uintptr_t object, Domain16& d) {
    Domain16 again; return object && rd(object + kDomainAt, &d, sizeof(d)) && rd(object + kDomainAt, &again, sizeof(again)) && !memcmp(&d, &again, sizeof(d));
}
