#pragma once
// P9 batch 2: audio event split, fades, crossfade, the pure part (no host access). Built on host16_audio_edit_core.hpp.
// Units: cut and fade lengths arrive in seconds. The cut stays seconds (the host's split command takes project seconds); a fade
// length is source samples = seconds / (seconds per unit of the event's duration descriptor). Stored starts are never compared here.
#include "host16_audio_edit_core.hpp"
namespace host16_audio_join {
namespace ac = host16_audio_edit;
constexpr double kMinInteriorSeconds = 0.0001, kBoundaryToleranceSeconds = 5e-6;   // 15 p0_audio_event_split_core.hpp
constexpr uint16_t kLinkNextType = 0x00c2, kLinkPreviousType = 0x0082;             // 15 p0_audio_event_crossfade_core.hpp
enum Side : unsigned { kIn = 0, kOut = 1 };
static constexpr ac::CommandClass kFadeCommand[2] = {{".?AVMFadeInCurveCommand@Steinberg@@", 0x41b8f90, 0x41b90a0, 8}, {".?AVMFadeOutCurveCommand@Steinberg@@", 0x41b93f8, 0x41b9508, 8}};

// ── grammars. The 15 forms are byte-compatible; `items=` is the batch form (16 only) ──
struct Item { uintptr_t id; char token[65]; bool set[2]; double seconds[2]; double cut; bool setGain, setMute, mute; double gainDb; };   // set / seconds: fade in, fade out
struct Request { ac::Scope scope; bool batch; unsigned items; Item item[ac::kMaxItems]; };
inline Item* next(Request& r) { return r.items < ac::kMaxItems ? &r.item[r.items++] : nullptr; }
inline bool lengths(ac::Text in, ac::Text out, Item& i) {
    const ac::Text side[2] = {in, out};
    for (unsigned k = 0; k < 2; ++k) {
        i.set[k] = !(side[k].n == 4 && !memcmp(side[k].p, "keep", 4));
        if (i.set[k] && !ac::real(side[k], 0, ac::kMaxSeconds, i.seconds[k])) return false;
    }
    return i.set[kIn] || i.set[kOut];
}
// expected_pid:expected_root:event_id=:fade_in_seconds=<keep|s>:fade_out_seconds=<keep|s>:fade_curve_shape=linear:token=   (15)
// expected_pid:expected_root:fade_curve_shape=linear:items=<id>@<keep|s>@<keep|s>@<token>[,...]                            (batch)
inline bool parseFades(const char* wire, Request& r) {
    memset(&r, 0, sizeof(r)); ac::Text s{wire, wire ? strlen(wire) : 0};
    if (!ac::head(s, r.scope)) return false;
    r.batch = ac::take(s, "fade_curve_shape=linear:items=");
    if (!r.batch) {
        Item& i = *next(r);
        if (!ac::take(s, "event_id=") || !ac::reference(ac::until(s, ':'), i.id) || !ac::take(s, "fade_in_seconds=")) return false;
        const ac::Text in = ac::until(s, ':'); if (!ac::take(s, "fade_out_seconds=")) return false;
        const ac::Text out = ac::until(s, ':');
        return lengths(in, out, i) && ac::take(s, "fade_curve_shape=linear:token=") && ac::token(s, i.token);
    }
    if (!s.n || s.p[s.n - 1] == ',') return false;
    while (s.n) {
        ac::Text t = ac::until(s, ','); Item* i = next(r);
        if (!i || !ac::reference(ac::until(t, '@'), i->id)) return false;
        const ac::Text in = ac::until(t, '@'), out = ac::until(t, '@');
        if (!lengths(in, out, *i)) return false;
        if (memchr(t.p,'@',t.n)) {
            const ac::Text gain=ac::until(t,'@'), mute=ac::until(t,'@');
            ac::Item p{};
            if (!ac::property(gain,mute,p) || p.stretchRatio435 || p.pitchRatio433) return false;
            i->setGain=p.setGain; i->gainDb=p.gainDb; i->setMute=p.setMute; i->mute=p.mute;
        }
        if (!ac::token(t, i->token)) return false;
    }
    return true;
}
// expected_pid:expected_root:event_id=:position_seconds=<s>:token=      (15: exactly one cut)
// expected_pid:expected_root:items=<id>@<s>@<token>[,...]               (several events, one cut each)
inline bool parseSplit(const char* wire, Request& r) {
    memset(&r, 0, sizeof(r)); ac::Text s{wire, wire ? strlen(wire) : 0};
    if (!ac::head(s, r.scope)) return false;
    r.batch = ac::take(s, "items=");
    if (!r.batch) {
        Item& i = *next(r);
        return ac::take(s, "event_id=") && ac::reference(ac::until(s, ':'), i.id) && ac::take(s, "position_seconds=") && ac::real(ac::until(s, ':'), 0, ac::kMaxSeconds, i.cut) && ac::take(s, "token=") && ac::token(s, i.token);
    }
    if (!s.n || s.p[s.n - 1] == ',') return false;
    while (s.n) {
        ac::Text t = ac::until(s, ','); Item* i = next(r);
        if (!i || !ac::reference(ac::until(t, '@'), i->id) || !ac::real(ac::until(t, '@'), 0, ac::kMaxSeconds, i->cut) || !ac::token(t, i->token)) return false;
    }
    return true;
}
// expected_pid:expected_root:left_event_id=:right_event_id=:left_token=:right_token=   (15; item 0 = left, 1 = right)
inline bool parseCrossfade(const char* wire, Request& r) {
    memset(&r, 0, sizeof(r)); ac::Text s{wire, wire ? strlen(wire) : 0};
    if (!ac::head(s, r.scope)) return false;
    Item &a = *next(r), &b = *next(r);
    return ac::take(s, "left_event_id=") && ac::reference(ac::until(s, ':'), a.id) && ac::take(s, "right_event_id=") && ac::reference(ac::until(s, ':'), b.id) && a.id != b.id &&
           ac::take(s, "left_token=") && ac::token(ac::until(s, ':'), a.token) && ac::take(s, "right_token=") && ac::token(s, b.token);
}

// ── fades ──
inline double secondsPerUnit(const ac::Frame& f) {   // 15 secondsPerNative; 0 = the length has no scalar scale (musical clip)
    const double v = f.duration.kind == 10 ? ac::scaleOf(f.duration) : 0; return isfinite(v) && v > 0 ? v : 0;
}
// Only endpoint geometry uses this comparison. Endpoint gain, direction,
// curve identity, stored points and unmodified state checks remain exact.
inline bool sameFadeEnd465(double point, double length) {
    if (!isfinite(length) || !(length>0) || !isfinite(point) || !(point>0)) return false;
    const double error=fabs(point-length);
    return error<=length*(32.0*2.2204460492503131e-16) && error<=1.0e-6;
}
inline bool linear(const ac::Curve& c, unsigned side) {   // 15 matchesShape: (0,0)-(length,1) fades in, (0,1)-(length,0) fades out
    return c.object && c.linear && isfinite(c.length) && c.length > 0 && c.mode == 0 && c.px[0] == 0 && sameFadeEnd465(c.px[1], c.length) && c.py[0] == (side == kOut ? 1 : 0) && c.py[1] == (side == kOut ? 0 : 1);
}
inline bool ordinary(const ac::Fade& d, unsigned side) {   // 15 ordinary: no fade, or one linear curve and nothing saved beside it
    return !d.object || (d.raw == ac::kEmptyFadeRaw && !d.curve[1].object && linear(d.curve[0], side));
}
// Remove Fades can leave the inner curve in slot 1. Only the active slot is requested here.
// Re-link also requires a vacant active end. The native commands own the saved slot.
inline bool editableLinearFade(const ac::Fade& d, unsigned side) {
    if (!d.curve[1].object) return ordinary(d, side);
    return d.object && d.raw == ac::kEmptyFadeRaw && linear(d.curve[1], side) &&
           (!d.curve[0].object || (d.curve[0].object != d.curve[1].object && linear(d.curve[0], side)));
}
inline double fadeLength(const ac::Frame& f, unsigned side) { return f.fade[side].object ? f.fade[side].curve[0].length : 0; }

// ── crossfade ──
inline bool partialOverlap(const ac::Frame& l, const ac::Frame& r) { return l.seconds.start < r.seconds.start && r.seconds.start < l.seconds.end && l.seconds.end < r.seconds.end; }
inline bool onlyLink(const ac::Frame& f, bool next, uintptr_t peer) {   // exactly one attribute: the partner, by the host's key and type
    const ac::Attribute& a = f.attribute[0];
    return f.attributes == 1 && a.kind == 3 && a.key == (next ? ac::kLinkNext : ac::kLinkPrevious) && a.type == (next ? kLinkNextType : kLinkPreviousType) && a.raw == peer;
}

// ── split ──
inline bool interior(double cut, double start, double end) { return isfinite(cut) && cut - start >= kMinInteriorSeconds && end - cut >= kMinInteriorSeconds; }
// Project edges on a musical track are re-derived by the host from its ticks: 5 us (15, measured there). Clip lengths stay strict.
inline bool sameBoundary(double a, double b) { return ac::closeSeconds(a, b) || (isfinite(a) && isfinite(b) && fabs(a - b) <= kBoundaryToleranceSeconds); }
inline bool contiguous(const ac::Frame& old, const ac::Frame& l, const ac::Frame& r, double cut) {
    return l.raw.length > 0 && r.raw.length > 0 && sameBoundary(l.seconds.start, old.seconds.start) && sameBoundary(l.seconds.end, cut) && sameBoundary(r.seconds.start, cut) && sameBoundary(r.seconds.end, old.seconds.end) &&
           ac::closeSeconds(l.raw.offset, old.raw.offset) && ac::closeSeconds(r.raw.offset, old.raw.offset + l.raw.length) && ac::closeSeconds(l.raw.length + r.raw.length, old.raw.length);
}
}  // namespace host16_audio_join
