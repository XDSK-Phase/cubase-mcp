// Where a MIDI Part and its events lie in project ticks (lane "midi"). Inside namespace mr; memory only.
// 15 reads the origin from the Part's own time context (midi-part-tick.inc:94 partTime) and the time base from the list that
// owns the Part (track-time-base.inc). Here both come from the stored domains: the track list's is the unit of the Part's
// start, the Part data's the unit of its length, offset and events.
#include "host16_time_domain16.inc"
static constexpr DomainSlot kDescriptorSlots[] = {{kListNodeVt, 32, 0x1731c30, "05:15339e5f42f2ebe914e6de52f3913b787c35a77e36a6082f8a587b0a27328abf"}, {kMidiPartVt, 34, 0x272e310, "08:892c83b7b308d6848e3cb382c0501704b67c0007ee10fe96710408af5b5a2a6f"}};
struct Clock16 {
    const char* why = "not_read"; const char* baseWhy = "not_read"; int track = -1, content = -1;   // kinds of the two domains
    bool periodic = false;                                    // the content is stored in units of a period, not in ticks
    double origin = 0, start = 0, end = 0;                    // project ticks
    double zero = 0, period = 1;                              // the content's zero in project seconds and its unit; only when periodic
    bool stored() const { return track == 0 && content == 0; }
    static double tick(double seconds) { return Domain16::wholeTick(tbr::toTick(seconds)); }
    double at(double local) const { return periodic ? tick(zero + local * period) : origin + local; }
    bool asks(double requested, double local) const {         // a request (ticks in the Part) that names the stored value
        return periodic ? std::fabs(at(local) - origin - requested) <= 1e-6 : local == requested;
    }
    // Cubase takes the length of a note with Note Expression data in the domain of that data (0x272a1d0): lengthDomains.
    double span(const MRow& r) const {
        Domain16 own; own.kind = r.lengthKind; own.period = r.lengthPeriod;
        if (own.ticks()) return r.length;
        if (own.seconds()) return tick(tbr::toSeconds(at(r.local)) + r.length * own.period) - at(r.local);
        return periodic ? at(r.local + r.length) - at(r.local) : r.length;
    }
};
static const char* domainWhy(const Domain16& d) {   // a refusal that names the stored kind
    static char names[16][64]; static unsigned next = 0; char now[64];
    snprintf(now, sizeof(now), d.periodic() ? "part_time_domain_kind_%d_without_a_usable_period" : "part_time_domain_kind_%d_not_decoded", d.kind);
    for (const auto& n : names) if (!strcmp(n, now)) return n;
    char* n = names[next++ % 16]; memcpy(n, now, sizeof(now)); return n;
}
static void clockOf(const DirPart& dp, Clock16& c) {   // after tbr::readTimeBase; the directory has checked both objects' classes
    c = Clock16{}; Domain16 track, content;
    if (!domainPin(kDescriptorSlots[0]) || !domainPin(kDescriptorSlots[1])) { c.why = c.baseWhy = "time_base_pin_mismatch"; return; }
    if (!domainOf(dp.list, track)) { c.why = c.baseWhy = "domain_type_unreadable"; return; }
    c.baseWhy = nullptr; c.track = track.kind;
    if (!domainOf(dp.data, content)) { c.why = "part_context_time_snapshot_unavailable"; return; }
    c.content = content.kind; c.periodic = content.periodic();
    if (!track.known() || !content.known()) { c.why = domainWhy(track.known() ? content : track); return; }
    if (c.stored()) { c.origin = dp.start - dp.offset; c.start = dp.start; c.end = dp.start + dp.length; c.why = nullptr; return; }
    if (!tbr::tempo.secondsOk) { c.why = "part_origin_or_map_unreadable"; return; }
    c.start = track.toTick(dp.start);
    if (c.periodic) {
        const double s = track.toSeconds(dp.start); c.period = content.period;
        c.zero = s - dp.offset * c.period; c.origin = Clock16::tick(c.zero); c.end = Clock16::tick(s + dp.length * c.period);
    } else { c.origin = c.start - dp.offset; c.end = c.start + dp.length; }
    c.why = std::isfinite(c.origin) && std::isfinite(c.start) && std::isfinite(c.end) ? nullptr : "part_origin_or_map_unreadable";
}
// Notes whose length is stored in another unit than their Part (Note Expression data with its own domain; never seen live). They are
// read with that unit; everything but a new position or length of such a note goes through. 15 does not look at this domain.
static constexpr int32_t kLengthUnread = -2;
static void lengthDomains(MRow* rows, unsigned count, const Clock16& c) {
    if (c.why || c.stored()) return;
    for (unsigned i = 0; i < count; ++i) {
        MRow& r = rows[i]; Domain16 d; if (!r.expressionOwner) continue;
        if (!domainOf(r.expressionOwner, d)) r.lengthKind = kLengthUnread;
        else if (d.kind != c.content || (c.periodic && d.period != c.period)) { r.lengthKind = d.kind; r.lengthPeriod = d.period; }
    }
}
static const char* lengthDomainWhy(const MRow& r) {   // before a setter of this note's position or length
    return r.lengthKind == -1 ? nullptr : r.lengthKind == kLengthUnread ? "note_length_time_domain_unreadable" : "note_length_time_domain_differs_from_the_part";
}
static void emitTimeBase(FILE* f, const Clock16& c) {   // the shape of 15 (track-time-base.inc emit)
    if (c.baseWhy) { fputs("{\"value\":null,\"error\":", f); js(f, c.baseWhy); fputc('}', f); return; }
    fputs("{\"value\":", f); js(f, c.track == 0 ? "musical" : c.track == 1 ? "linear" : nullptr);
    fprintf(f, ",\"domain_type\":%d,\"container_vtable_rva\":\"%llx\",\"source\":\"owner container Domain.Type (+0x38); 0=musical (static), 1=linear (inferred)\"}", c.track, static_cast<unsigned long long>(kListNodeVt));
}
