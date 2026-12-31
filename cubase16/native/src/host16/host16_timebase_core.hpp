#pragma once
// R14-A (2026-12-21): the Cubase 16.0.5.174 TIME BASE replica -- pure arithmetic, no memory access, no Windows call.
// Unit-tested on results/r12-map/project-time-export/c_timebase/test_vectors.json (210 rows) and on the real replies.
//
// Every function below restates the instruction order of one host function of the 16 exe (static reading, R12-S5
// design.md section 3; re-read for R14-A in results/r14-timebase/tools/timebase_pins16.json). The host bodies are
// pinned by FNV-1a 64 digest in host16_timebase_profile.hpp and checked in the LIVE image before any value is used:
//   t2sFixed / t2sMap      MTempoTrackEvent@0x1a8 slot 6 0x27701b0 (fast branch: flag byte set; slow branch: the map)
//   s2tFixed / s2tMap      MTempoTrackEvent@0x1a8 slot 5 0x2771610 (tempo-map result rounded to 1/1000 tick)
//   ramp                   0x276d5c0 (linear-BPM segment integral; log through the host's ucrtbase import)
//   recompute              0x2772e30 (cumulative seconds cache, MTempoEvent +0x50)
//   seekTick               0x2710e10 (binary search, first of equal ticks; count 2 -> 0x270fc00, same answer)
//   seekSeconds            inline in 0x2771610 (0x27717a3..0x277185f)
//   bpmOf                  MTempoEvent@0x40 slot 3 0x276e2c0: (float)(60 / (double)spq)
// No FMA / VEX instruction occurs in any of those bodies (timebase_pins16.json vex_or_fma 0), and this file is compiled
// with /fp:precise and fp_contract off, so each + - * / below is ONE IEEE-754 double operation, in the host's order.
// log / exp / floor are NOT the compiler's: the caller passes the host's own ucrtbase imports (MathFns).
#include <cstdint>
#include <cstring>
#include <climits>
#include <cmath>
#pragma fp_contract(off)

namespace host16_timebase {
constexpr double kPPQ = 480.0;          // host constant 0x41b5948
constexpr double kSixty = 60.0;         // host constant 0x41b5938
constexpr double kHalf = 0.5;           // host constant 0x4190650 (the "unknown event type" fallback factor)
constexpr double kRampEpsilon = 1e-08;  // host constant 0x41f2800
constexpr double kMilli = 1000.0;       // host constant 0x41b86b0
constexpr unsigned kMaxTempoEvents = 4096;

// No default member initializers in MathFns / Ev / SigEv: the bridge holds arrays of them in STATIC objects, which must be
// constant-initialized (zero) so no dynamic initializer runs on the DLL's inert load path (check_inert_paths.py).
struct MathFns { double (*log)(double); double (*exp)(double); double (*floor)(double); bool ok() const { return log && exp && floor; } };

// One MTempoEvent as the replica holds it (copied out of the validated snapshot).
struct Ev { float spq; double sec; double tick; int32_t type; };

inline float bpmOf(float spq) { return static_cast<float>(kSixty / static_cast<double>(spq)); }   // cvtps2pd, divsd, cvtpd2ps
inline float spqOfBpm(float bpm) { return static_cast<float>(kSixty / static_cast<double>(bpm)); }  // the fixed branch's own spq

// ── fixed tempo (flag byte T+0x1bc set): pure arithmetic of the two fast branches ──
inline double t2sFixed(float bpm, double v) { const float q = spqOfBpm(bpm); return (static_cast<double>(q) * v) / kPPQ; }
inline double s2tFixed(float bpm, double s) { const float q = spqOfBpm(bpm); return (s / static_cast<double>(q)) * kPPQ; }

// ── 0x276d5c0: seconds from a.tick to v inside the linear-BPM segment a -> b ──
inline double ramp(const Ev& a, const Ev& b, double v, const MathFns& m) {
    const double b0 = static_cast<double>(bpmOf(a.spq)), b1 = static_cast<double>(bpmOf(b.spq));
    const double t0 = a.tick;
    const double dt = b.tick - t0;
    if (kRampEpsilon > std::fabs(dt)) return 0.0;   // comisd 1e-8, |dt| (andps mask); NaN falls through as in the host
    const double k = ((b1 - b0) * kPPQ) / dt;
    const double c = b0 - (k * t0) / kPPQ;
    if (k == 0.0) return ((v - t0) * (kSixty / c)) / kPPQ;
    const double a6 = k / kPPQ;
    const double l1 = m.log(a6 * v + c);
    const double l0 = m.log(a6 * t0 + c);
    return (l1 - l0) * (kSixty / k);
}

// ── 0x2772e30: the cumulative-seconds cache (sec_0 = 0; sec_i = seg(i-1 -> i) + sec_{i-1}) ──
// The host forces the first tick to 0 first (a model write); the replica never writes: the caller refuses a first tick
// that is not 0 before calling this (tempo_map_first_event_not_zero).
inline void recompute(Ev* e, unsigned n, const MathFns& m) {
    if (!n) return;
    e[0].sec = 0.0;
    for (unsigned i = 1; i < n; ++i) {
        double seg;
        if (e[i].type == 0) seg = ((e[i].tick - e[i - 1].tick) * static_cast<double>(e[i - 1].spq)) / kPPQ;
        else if (e[i].type == 1) seg = ramp(e[i - 1], e[i], e[i].tick, m);
        else seg = 0.0;
        e[i].sec = seg + e[i - 1].sec;
    }
}

// ── 0x2710e10 (count >= 3) / 0x270fc00 (count 2) / count 1: index of the event in force at tick v ──
inline int seekTick(const Ev* e, unsigned n, double v) {
    if (n <= 1) return static_cast<int>(n) - 1;
    if (e[0].tick == v) return 0;
    int lo = 0, hi = static_cast<int>(n) - 1, mid = hi >> 1;
    for (;;) {
        const double p = e[mid].tick;
        if (p == v) { int i = mid; while (i - 1 >= 0 && e[i - 1].tick == v) --i; return i; }
        if (p <= v) lo = mid + 1; else hi = mid - 1;
        mid = (lo + hi) >> 1;
        if (!(hi >= lo)) break;
    }
    if (mid < 0) return 0;
    return mid < static_cast<int>(n) - 1 ? mid : static_cast<int>(n) - 1;
}

// ── 0x27717a3..0x277185f: index of the event in force at s seconds (by the cached seconds) ──
inline int seekSeconds(const Ev* e, unsigned n, double s) {
    if (n <= 1) return 0;
    int hi = static_cast<int>(n) - 1;
    if (s > e[hi].sec) return hi;
    int lo = 0, mid = hi >> 1;
    for (;;) {
        if (mid == 0) return 0;
        const double m = e[mid].sec;
        if (m == s) return mid;
        const int lower = mid - 1;
        if (m > s && s > e[lower].sec) return lower;
        int newhi;
        if (m <= s) { lo = mid + 1; newhi = hi; } else newhi = lower;
        hi = newhi;
        mid = (lo + hi) >> 1;
        if (!(hi >= lo)) return mid;
    }
}

// ── slot 6 slow branch: ticks -> seconds through the map ──
inline double t2sMap(const Ev* e, unsigned n, double v, const MathFns& m) {
    if (v < 0.0) return n ? (static_cast<double>(e[0].spq) * v) / kPPQ : (v * kHalf) / kPPQ;
    const int i = seekTick(e, n, v);
    if (i < 0) return (v * kHalf) / kPPQ;
    const Ev& cur = e[i];
    const Ev* nxt = static_cast<unsigned>(i) + 1 < n ? &e[i + 1] : nullptr;
    if (!nxt || nxt->type == 0) return (((v - cur.tick) * static_cast<double>(cur.spq)) / kPPQ) + cur.sec;
    if (nxt->type == 1) return ramp(cur, *nxt, v, m) + cur.sec;
    return (v * kHalf) / kPPQ;
}

// ── slot 5 slow branch: seconds -> ticks through the map, rounded to 1/1000 tick (s > 0) ──
inline double s2tMap(const Ev* e, unsigned n, double s, const MathFns& m) {
    if (!n) return s;   // not reached: the caller refuses an empty map
    if (!(0.0 < s)) return (s / static_cast<double>(e[0].spq)) * kPPQ;
    unsigned i = static_cast<unsigned>(seekSeconds(e, n, s));
    double raw = 0;
    for (unsigned guard = 0; guard <= n; ++guard) {   // bounded: the zero-length-ramp advance moves i forward only
        const Ev& cur = e[i];
        const Ev* nxt = i + 1 < n ? &e[i + 1] : nullptr;
        if (!nxt || nxt->type == 0) { raw = (((s - cur.sec) / static_cast<double>(cur.spq)) * kPPQ) + cur.tick; break; }
        if (nxt->type != 1) { raw = (s + s) * kPPQ; break; }
        const double b0 = static_cast<double>(bpmOf(cur.spq)), b1 = static_cast<double>(bpmOf(nxt->spq));
        const double t0 = cur.tick, dt = nxt->tick - t0;
        if (kRampEpsilon > std::fabs(dt)) { ++i; continue; }   // 0x2771902 -> 0x2771881: advance and retry
        const double k = ((b1 - b0) * kPPQ) / dt;
        const double c = b0 - (t0 * k) / kPPQ;
        if (k == 0.0) raw = (((s - cur.sec) * (c * kPPQ)) / kSixty) + t0;
        else {
            const double a6 = k / kPPQ;
            const double l0 = m.log(a6 * t0 + c);
            raw = (m.exp(l0 + ((s - cur.sec) * k) / kSixty) - c) / a6;
        }
        break;
    }
    return m.floor(raw * kMilli + kHalf) / kMilli;
}

// ── signatures: MTimeSignatureEvent +0x48 bar (0-based), +0x50 numerator, +0x52 denominator (u16 read as int16 by the
// host: movsx), +0x54 sub-numerator 1 (raw, reported only). Native start ticks by EXACT integer integration of the host's
// bar arithmetic num * (0x780 idiv den) at 0x2764e24 (15: 0x31cf795) -- the 15 timeGridSignatureNativeAnchors rules. ──
constexpr long long kWholeNote = 0x780;   // 4 * PPQ, the host's idiv constant
constexpr unsigned kMaxSignatureEvents = 1024;
struct SigEv { long long bar; int num, den, sub1; };
inline bool signatureSane(int num, int den) { return num >= 1 && num <= 64 && den >= 1 && den <= 128 && (den & (den - 1)) == 0; }
inline long long unitsPerBar(int num, int den) { return den > 0 ? static_cast<long long>(num) * (kWholeNote / den) : kWholeNote; }
// starts[i] for every event, or false (then no bar/beat value is produced at all): first bar 0, bars strictly
// increasing, every event sane, no overflow. = 15 time_grid.inc timeGridSignatureNativeAnchors.
inline bool signatureStarts(const SigEv* s, unsigned n, long long* starts) {
    if (!n || !s || !starts || s[0].bar != 0) return false;
    starts[0] = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (!signatureSane(s[i].num, s[i].den) || kWholeNote % s[i].den) return false;
        if (!i) continue;
        if (s[i].bar <= s[i - 1].bar || s[i - 1].bar < 0) return false;
        const long long delta = s[i].bar - s[i - 1].bar, span = unitsPerBar(s[i - 1].num, s[i - 1].den);
        if (span <= 0 || delta > (LLONG_MAX - starts[i - 1]) / span) return false;
        starts[i] = starts[i - 1] + delta * span;
    }
    return true;
}

// ── bit equality (the cache check compares bits, not values: -0.0 vs 0.0 and NaN payloads are differences) ──
inline bool sameBits(double a, double b) { uint64_t x = 0, y = 0; static_assert(sizeof(x) == sizeof(a), "64-bit double"); std::memcpy(&x, &a, 8); std::memcpy(&y, &b, 8); return x == y; }
}  // namespace host16_timebase
