#pragma once
// Create one empty MIDI Part on a MIDI or instrument track (lane "parts", P1 R33). Data and geometry.
// 15 reference: baseline-D156/native/midi-part-create-core.hpp:8 (geometry), :39 (overlap), :40 (detachedExact);
// midi-part-create-operation.inc:122-140 (the order of the calls).
//
// Part setLength (slot 23) is below the static bar (747 permille, 14/14 calls, 11 aligned) and Part setStart (slot 21,
// an existing row) is 713. Both were observed on a real Cubase 16 on 2026-12-23 on a MIDI track, on this image
// (results/astra-values/int/w1/live/b-01: 023-e1d stored 1920 / 2400 / 0; 036 and 045 created parts; reviewed in
// handoff/reviews/ASTRA-W1-live-postreview.md), and on instrument tracks, also inside a folder (w2b/live/p-01: 028-p2,
// 155-i1-create, 167-f1-create, each undone, the project saved afterwards). Creation is therefore open on both like any
// other observed row; the pins of both functions are still checked before every request.
#include <cmath>
#include <cstdint>
#include "host16_call_targets.hpp"
namespace host16_part_create {
namespace calls = host16::calls;
constexpr const char kPartClass[] = ".?AVMMidiPartEvent@Steinberg@@";
constexpr calls::CallTarget kTimeTargets[] = {
    {"pc.part.getLength", calls::Role::Call, kPartClass, 32, 0x43dc258, 22, 0x273fdd0, "10:86f849edaf2a3876a90ee0bd8d0d30e56462c4b8ecc894e5e57c23ec63c4d04b", 0x273fdd0, 159, 0x5cbc98324f471209ull, host16::Confidence::High, true, nullptr, 0x31a9020, "r33_static_match_15"},
    {"pc.part.setLength", calls::Role::Call, kPartClass, 32, 0x43dc258, 23, 0x27427a0, "10:38988c497d6eac4467aa6af6ef077d7760a5bf7864b9a6d873f451a0fb8370d5", 0x27427a0, 494, 0x01b7b5f286f343ccull, host16::Confidence::High, true, nullptr, 0x31a90d0, "r33_observed_live_e1d"},
};
// Read by nothing. The wiring schema wants a default-false switch for every new write; creation needs no observation per
// process any more, on no kind of track.
constexpr bool kPerProcessObservation = false;
// A creation was submitted (or may have been) and its receipt is not settled. The other write families yield to it.
inline bool receiptOpen = false;

// 15 closeSeconds: the tolerance the Lab already uses for formal seconds, here also for ticks.
inline bool close(double a, double b) {
    const double m = std::fabs(b) > 1.0 ? std::fabs(b) : 1.0;
    return std::fabs(a - b) <= 1e-9 * m;
}
struct Geometry {
    bool available = false;
    double start = 0, end = 0, nativeStart = 0, nativeEnd = 0, localStart = 0, length = 0, origin = 0;
    const char* error = "parent_endpoint_mapping_unavailable";
    double seconds() const { return end - start; }
    bool same(const Geometry& x) const {
        return available && x.available && start == x.start && end == x.end && nativeStart == x.nativeStart &&
               nativeEnd == x.nativeEnd && origin == x.origin;
    }
};
// toNative answers relative to the parent's origin; toSeconds takes that value back. Three calls per endpoint, as 15.
template <class ToNative, class ToSeconds>
Geometry geometry(double start, double end, double origin, ToNative toNative, ToSeconds toSeconds) {
    Geometry g;
    if (!std::isfinite(start) || !std::isfinite(end) || start < 0 || !(start < end)) {
        g.error = "finite_nonnegative_ordered_canonical_endpoints_required"; return g;
    }
    const double a = toNative(start), as = toSeconds(a), a2 = toNative(as);
    const double b = toNative(end), bs = toSeconds(b), b2 = toNative(bs);
    if (!std::isfinite(a) || !std::isfinite(as) || !std::isfinite(b) || !std::isfinite(bs) || !std::isfinite(origin) ||
        !close(a2, a) || !close(b2, b)) return g;
    g.start = as; g.end = bs; g.localStart = a; g.origin = origin;
    g.nativeStart = a + origin; g.nativeEnd = b + origin; g.length = b - a;
    if (!(g.start < g.end) || !(g.length > 0)) { g.error = "mapped_endpoint_order_or_parent_origin_unverified"; return g; }
    g.available = true; g.error = nullptr;
    return g;
}
inline bool overlap(double a, double b, double s, double e) { return a < e && s < b; }
struct Timing { double converted = 0, storedStart = 0, storedLength = 0, storedOffset = 0, formalStart = 0, formalLength = 0; };
inline bool detachedExact(const Geometry& g, const Timing& t) {
    return g.available && close(t.storedStart, g.localStart) && close(t.storedLength, g.length) &&
           close(t.formalStart, g.start) && close(t.formalLength, g.seconds()) && close(t.converted, g.length);
}
}  // namespace host16_part_create
