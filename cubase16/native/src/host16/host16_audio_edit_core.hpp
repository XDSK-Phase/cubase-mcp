#pragma once
// P9 batch 1: audio event edits, the pure part (no host access): frame, state token, comparisons, request grammars, policies.
// The token is the 15 one (audio-event-geometry-operation.inc token): SHA-256 over the same raw little-endian bytes in the
// same order. It contains object addresses, so it is valid only inside one Cubase session, on both versions.
// Times are never converted here: stored start is the track's own coordinate, length / offset are source units, seconds come
// from the host's formal getters.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host16_audio_scope_core.hpp"
#include "../audio-extend-policy.hpp"
#include "../audio-dynamic-trim-policy.hpp"
namespace host16_audio_edit {
namespace scope = host16_audio_scope;
using scope::Witness;
// Geometry, fades, deletion etc. still use the short command envelope.
// The property operations are dynamic in mailbox_operation_read.h. As
// on 15, page at 256 direct events; a Part or mixed page keeps its old bound.
constexpr unsigned kMaxItems = 128;
constexpr unsigned kMaxTargets = 3 * kMaxItems;   // a split also watches the two crossfade partners an event can have
constexpr unsigned kDirectProperties = 256;
static_assert(kDirectProperties <= kMaxTargets && kMaxItems <= kDirectProperties, "audio edit frame capacity");
constexpr unsigned kMaxCreated = 4096 /* more than one 8 KB request can name */, kMaxCopyRows = 512 /* detail rows that fit the reply buffer */, kMaxAttributes = 128, kMaxDepth = 64, kMaxName = 255, kMaxText = 4096;
constexpr double kMaxSeconds = 1000000;
constexpr uint64_t kEmptyFadeRaw = 0x3fe0000000000000ull;   // a wrapper without curves and this value = no fade (15)
constexpr uint32_t kLinkNext = 0x744e4643u, kLinkPrevious = 0x76504643u;   // 'CFNt', 'CFPv': the crossfade partner
constexpr uint32_t kMuted = 2, kLocked = 0x4000, kGrouped = 0x400;

enum class Kind : unsigned char { None, Geometry, Properties, Delete, Duplicate, Split, Fades, Crossfade };

// ── SHA-256 (FIPS 180-4), streaming ──
class Sha256 {
    uint32_t h_[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    unsigned char block_[64] = {}; uint64_t bytes_ = 0;
    static uint32_t rot(uint32_t v, unsigned n) { return v >> n | v << (32 - n); }
    void compress() {
        static constexpr uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (unsigned i = 0; i < 16; ++i) w[i] = uint32_t(block_[4 * i]) << 24 | uint32_t(block_[4 * i + 1]) << 16 | uint32_t(block_[4 * i + 2]) << 8 | block_[4 * i + 3];
        for (unsigned i = 16; i < 64; ++i)
            w[i] = w[i - 16] + w[i - 7] + (rot(w[i - 15], 7) ^ rot(w[i - 15], 18) ^ w[i - 15] >> 3) + (rot(w[i - 2], 17) ^ rot(w[i - 2], 19) ^ w[i - 2] >> 10);
        uint32_t v[8]; memcpy(v, h_, sizeof(v));
        for (unsigned i = 0; i < 64; ++i) {
            const uint32_t a = v[7] + (rot(v[4], 6) ^ rot(v[4], 11) ^ rot(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
            const uint32_t b = (rot(v[0], 2) ^ rot(v[0], 13) ^ rot(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            memmove(v + 1, v, 7 * sizeof(v[0])); v[4] += a; v[0] = a + b;
        }
        for (unsigned i = 0; i < 8; ++i) h_[i] += v[i];
    }
public:
    void bytes(const void* p, size_t n) {
        const auto* c = static_cast<const unsigned char*>(p);
        while (n--) { block_[bytes_++ % 64] = *c++; if (!(bytes_ % 64)) compress(); }
    }
    template <class T> void add(const T& v) { bytes(&v, sizeof(v)); }   // 15 `add`: the raw object bytes
    void finish(unsigned char (&out)[32]) {
        const uint64_t bits = bytes_ * 8; const unsigned char one = 0x80, zero = 0;
        bytes(&one, 1); while (bytes_ % 64 != 56) bytes(&zero, 1);
        unsigned char len[8]; for (unsigned i = 0; i < 8; ++i) len[i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
        bytes(len, 8);
        for (unsigned i = 0; i < 32; ++i) out[i] = static_cast<unsigned char>(h_[i / 4] >> (24 - 8 * (i % 4)));
    }
};

// ── the frame ──
struct Curve {
    uintptr_t object, interpolator, interpolatorVt; float x, y, w;   // simple / Bezier owner; a linear curve keeps zeros here (15)
    bool linear; double length; uint32_t mode; double px[2], py[2];
    // Non-default MLinearInterpolator. Preserve the original token for
    // ordinary two-point mode-zero fades. Capture all other point values.
    uint32_t pointCount440;
    unsigned char exact440[32],shape440[32];  // linear: length in source samples, two gain points
};
struct Fade { uintptr_t object, vt; uint64_t raw; Curve curve[2]; };
struct Attribute { uintptr_t object, vt; uint32_t key; uint16_t type; uint64_t raw; int32_t kind; };   // kind 1 int, 2 float, 3 crossfade partner
struct OwnText { uintptr_t vt; uint32_t count; bool wide; unsigned char digest[32]; };   // SHA-256 of the stored characters
struct Frame {
    bool complete;
    unsigned partChildren; uint64_t partShape;   // child-only witness, zero on direct events
    scope::Raw raw; uintptr_t vt;                                  // steps 2..8
    uint32_t nameLength; uint16_t name[kMaxName + 1];              // step 9: the host's display name
    float sampleRate; uintptr_t rateFn, clipVt;                    // step 10
    scope::Descriptor duration;                                    // step 11
    scope::Witness parent, own;                                    // steps 12, 14
    scope::Timing seconds; int64_t clipFrames;                     // step 13 is seconds.end; the others are reply fields
    uintptr_t rateOwner, provider, providerVt, providerFn;         // step 15, all 0 unless the rates differ
    Fade fade[2];                                                  // step 16
    OwnText text;                                                  // step 17
    uintptr_t listVt, listStorage; int32_t listCapacity, attributes; Attribute attribute[kMaxAttributes];   // step 18
    char token[65];
};
inline bool linked(const Frame& f) { for (int i = 0; i < f.attributes; ++i) if (f.attribute[i].kind == 3) return true; return false; }
inline bool hasFade(const Frame& f, unsigned side) { return f.fade[side].object != 0; }

// `text`: the stored own-text bytes (count, or 2 * count when wide). The order is the 15 order; do not touch it.
inline void makeToken(Frame& f, const unsigned char* text) {
    Sha256 h; const scope::Raw& r = f.raw;
    static constexpr char kTag[] = "Audio-event-geometry-typed-v1", kRates[] = "independent_effective_duration_rate";
    h.bytes(kTag, sizeof(kTag) - 1);
    if (f.partChildren) {
        static constexpr char tag[]="Audio-Part-child-properties-v1";
        h.bytes(tag,sizeof(tag)-1); h.add(r.track); h.add(r.owner); h.add(f.partChildren); h.add(f.partShape);
    }
    h.add(r.event); h.add(r.object); h.add(f.vt); h.add(r.clip); h.add(r.model); h.add(r.flags); h.add(r.gain);
    h.add(r.priorityStart); h.add(r.priorityEnd); h.add(r.audioFlags); h.add(r.byteA0);
    h.add(r.start); h.add(r.length); h.add(r.offset); h.add(r.snap);
    h.bytes(f.name, f.nameLength * sizeof(uint16_t));
    auto descriptor = [&](const scope::Descriptor& d) { h.add(d.kind); h.add(d.provider); h.add(d.payload); };
    h.add(f.sampleRate); h.add(f.rateFn); h.add(f.clipVt); descriptor(f.duration);
    h.add(f.parent.owner); h.add(f.own.owner); h.add(f.seconds.end);
    for (const auto* w : {&f.parent, &f.own}) { descriptor(w->base); descriptor(w->originDesc); h.add(w->origin); }
    if (f.rateOwner) { h.bytes(kRates, sizeof(kRates) - 1); h.add(f.rateOwner); h.add(f.provider); h.add(f.providerVt); h.add(f.providerFn); }
    for (const Fade& d : f.fade) {
        h.add(d.object); h.add(d.vt); h.add(d.raw);
        for (const Curve& c : d.curve) {
            h.add(c.object); h.add(c.interpolator); h.add(c.interpolatorVt); h.add(c.x); h.add(c.y); h.add(c.w);
            if (c.linear) { h.add(c.length); h.add(c.mode); for (unsigned i = 0; i < 2; ++i) { h.add(c.px[i]); h.add(c.py[i]); } }
            if (c.pointCount440) {
                h.add(c.length); h.add(c.mode); h.add(c.pointCount440); h.bytes(c.exact440,sizeof(c.exact440));
            }
        }
    }
    h.add(f.text.vt); h.add(f.text.count);
    if (f.text.count) { h.add(f.text.wide); h.bytes(text, f.text.count * (f.text.wide ? size_t{2} : size_t{1})); }
    if (f.attributes) {
        h.add(r.attributes); h.add(f.listVt); h.add(f.listStorage); h.add(f.listCapacity); h.add(f.attributes);
        for (int i = 0; i < f.attributes; ++i) {
            const Attribute& a = f.attribute[i];
            h.add(a.object); h.add(a.vt); h.add(a.key); h.add(a.type); h.add(a.raw); h.add(a.kind);
        }
    }
    unsigned char out[32]; h.finish(out);
    static constexpr char kHex[] = "0123456789abcdef";
    for (unsigned i = 0; i < 32; ++i) { f.token[2 * i] = kHex[out[i] >> 4]; f.token[2 * i + 1] = kHex[out[i] & 15]; }
    f.token[64] = 0;
}

// ── comparison ──
enum Part : unsigned { kNothing = 0, kStart = 1, kLength = 2, kOffset = 4, kStartMode = 8, kGain = 16, kMute = 32, kFadeIn = 64, kFadeOut = 128,
                       kLinks = 256, kSnap = 512, kIdentity = 1024,       // kIdentity: another event object (a copy)
                       kObjects = 2048,                                   // fade / curve / attribute objects may be new ones with equal values (host undo)
                       kAttributes = 4096 };                              // the whole attribute list
template <class T> inline bool bits(const T& a, const T& b) { return !memcmp(&a, &b, sizeof(T)); }
inline bool sameCurve(const Curve& a, const Curve& b, bool objects) {
    return (objects ? !a.object == !b.object && !a.interpolator == !b.interpolator : a.object == b.object && a.interpolator == b.interpolator) &&
           a.interpolatorVt == b.interpolatorVt && bits(a.x, b.x) && bits(a.y, b.y) && bits(a.w, b.w) && a.linear == b.linear && bits(a.length, b.length) &&
           a.pointCount440 == b.pointCount440 && (!a.pointCount440 || bits(a.exact440,b.exact440)) &&
           a.mode == b.mode && bits(a.px, b.px) && bits(a.py, b.py);
}
inline bool sameFade(const Fade& a, const Fade& b, bool objects) {
    return (objects ? !a.object == !b.object : a.object == b.object) && a.vt == b.vt && a.raw == b.raw && sameCurve(a.curve[0], b.curve[0], objects) && sameCurve(a.curve[1], b.curve[1], objects);
}
inline bool sameAttributes(const Frame& a, const Frame& b, bool objects, bool links) {   // links: partner entries are not compared
    int i = 0, j = 0;
    if (!objects && !links && a.attributes && (a.raw.attributes != b.raw.attributes || a.listStorage != b.listStorage || a.listCapacity != b.listCapacity)) return false;
    for (;;) {
        while (links && i < a.attributes && a.attribute[i].kind == 3) ++i;
        while (links && j < b.attributes && b.attribute[j].kind == 3) ++j;
        if (i >= a.attributes || j >= b.attributes) return i >= a.attributes && j >= b.attributes;
        const Attribute &x = a.attribute[i++], &y = b.attribute[j++];
        if ((!objects && x.object != y.object) || x.vt != y.vt || x.key != y.key || x.type != y.type || x.raw != y.raw || x.kind != y.kind) return false;
    }
}
inline const char* difference(const Frame& a, const Frame& b, unsigned parts) {
    const scope::Raw &x = a.raw, &y = b.raw; const bool objects = (parts & (kObjects | kIdentity)) != 0;
    if (!a.complete || !b.complete) return "frame_incomplete";
    if (a.partChildren!=b.partChildren || a.partShape!=b.partShape) return "audio_part_changed";
    if (!(parts & kIdentity) && (x.object != y.object || x.event != y.event)) return "event_identity";
    if (x.track != y.track || x.owner != y.owner || a.vt != b.vt) return "parent_track_or_class";
    if (x.clip != y.clip || a.clipVt != b.clipVt || a.rateFn != b.rateFn || !bits(a.sampleRate, b.sampleRate) || a.clipFrames != b.clipFrames) return "source_clip";
    if (parts & kIdentity ? !x.model != !y.model : x.model != y.model) return "volume_model";
    if ((x.flags ^ y.flags) & ~(parts & kMute ? kMuted : 0u)) return "flags";
    if (!(parts & kGain) && !bits(x.gain, y.gain)) return "gain";
    if ((!(parts & kStartMode) && x.priorityStart != y.priorityStart) || x.priorityEnd != y.priorityEnd) return "priority";
    if (x.audioFlags != y.audioFlags || x.byteA0 != y.byteA0) return "audio_flags";
    if (!(parts & kStart) && !bits(x.start, y.start)) return "stored_start";
    if (!(parts & kLength) && !bits(x.length, y.length)) return "stored_length";
    if (!(parts & kOffset) && !bits(x.offset, y.offset)) return "stored_offset";
    if (!(parts & kSnap) && !bits(x.snap, y.snap)) return "snap_point";
    if (a.nameLength != b.nameLength || memcmp(a.name, b.name, a.nameLength * sizeof(a.name[0]))) return "name";
    if (!scope::equalDescriptors(a.duration, b.duration) || a.rateOwner != b.rateOwner || a.provider != b.provider || a.providerVt != b.providerVt || a.providerFn != b.providerFn) return "duration_domain";
    if (!scope::sameContext(a.parent, b.parent)) return "track_context";
    if (!scope::equalDescriptors(a.own.base, b.own.base) || !scope::equalDescriptors(a.own.originDesc, b.own.originDesc) || a.own.owner != b.own.owner) return "event_context";
    if (!(parts & (kStart | kOffset | kIdentity)) && !bits(a.own.origin, b.own.origin)) return "event_origin";
    if (!(parts & kStart) && !bits(a.seconds.start, b.seconds.start)) return "formal_start";
    if (!(parts & (kStart | kLength)) && !bits(a.seconds.end, b.seconds.end)) return "formal_end";
    if (!(parts & kFadeIn) && !sameFade(a.fade[0], b.fade[0], objects)) return "fade_in";
    if (!(parts & kFadeOut) && !sameFade(a.fade[1], b.fade[1], objects)) return "fade_out";
    if (a.text.vt != b.text.vt || a.text.count != b.text.count || (a.text.count && (a.text.wide != b.text.wide || memcmp(a.text.digest, b.text.digest, 32)))) return "own_text";
    if (!(parts & kAttributes) && !sameAttributes(a, b, objects, (parts & kLinks) != 0)) return "attributes";
    return nullptr;
}

// ── an event the request does not name (15 audio-event-payload.hpp:56-77): payloadSame + times; `objects` false = sameContent ──
template <class H> inline void otherFields(H& h, const Frame& f) {   // everything that needs no pointer followed
    const scope::Raw& r = f.raw;
    h.add(r.object); h.add(r.track); h.add(r.owner); h.add(f.vt); h.add(r.clip); h.add(r.model); h.add(r.flags & ~1u /* selected: Cubase's view, no content */); h.add(r.gain); h.add(r.snap);
    h.add(r.priorityStart); h.add(r.priorityEnd); h.add(r.audioFlags); h.add(r.byteA0); h.add(r.start); h.add(r.length); h.add(r.offset);
}
template <class H> inline void otherContent(H& h, const Frame& f, bool objects) {
    auto object = [&](uintptr_t v) { if (objects) h.add(v); else h.add(v != 0); };
    for (const Fade& d : f.fade) {
        object(d.object); h.add(d.vt); h.add(d.raw);
        for (const Curve& c : d.curve) {
            object(c.object); object(c.interpolator); h.add(c.interpolatorVt); h.add(c.x); h.add(c.y); h.add(c.w);
            h.add(c.linear); h.add(c.length); h.add(c.mode); for (unsigned i = 0; i < 2; ++i) { h.add(c.px[i]); h.add(c.py[i]); }
            if (c.pointCount440) { h.add(c.pointCount440); h.bytes(c.exact440,sizeof(c.exact440)); }
        }
    }
    h.add(f.text.vt); h.add(f.text.count); h.add(f.text.wide); h.bytes(f.text.digest, sizeof(f.text.digest));
    h.add(f.attributes);
    if (f.attributes && objects) { h.add(f.raw.attributes); h.add(f.listStorage); h.add(f.listCapacity); }
    for (int i = 0; i < f.attributes; ++i) { const Attribute& a = f.attribute[i]; object(a.object); h.add(a.vt); h.add(a.key); h.add(a.type); h.add(a.raw); h.add(a.kind); }
}

// ── source domain (15 audio-source-unit-domain / audio-sample-unit-join) ──
inline double scaleOf(const scope::Descriptor& d) { double v = 0; memcpy(&v, &d.provider, sizeof(v)); return v; }   // kind 10: +8 holds seconds per unit
inline bool sampleDomain(const Frame& f) {
    return f.duration.kind == 10 && isfinite(f.sampleRate) && f.sampleRate > 0 && scaleOf(f.duration) == 1.0 / static_cast<double>(f.sampleRate);
}
inline bool trackDomain(const Frame& f) {   // musical / tempo-following clip: length and offset in the track's own units
    return f.duration.kind == 0 && f.duration.provider && f.duration.payload && scope::equalDescriptors(f.duration, f.parent.base) && scope::equalDescriptors(f.duration, f.parent.originDesc);
}
inline bool closeSeconds(double a, double b) {   // 15 duplicate sameSeconds: 16 eps of the larger magnitude (at least 1)
    const double m = fmax(1.0, fmax(fabs(a), fabs(b))); return isfinite(a) && isfinite(b) && fabs(a - b) <= 16 * 2.220446049250313e-16 * m;
}

// ── commands built from parts (MAP.md section 0): written only into memory from the host allocator ──
struct CommandClass { const char* rtti; uintptr_t vt, vt10; uint32_t valueBytes; };   // RVAs of the vtables at +0 and +0x10
static constexpr CommandClass kMuteCommand = {".?AVMMuteCommand@Steinberg@@", 0x446c468, 0x446c578, 1};
static constexpr CommandClass kPriorityCommand = {".?AVMPriorityCommand@Steinberg@@", 0x446c308, 0x446c418, 4};

// ── grammars. The 15 forms are byte-compatible; `items=` is the batch form (16 only) ──
struct Path { unsigned depth; uint32_t index[kMaxDepth]; };
struct Text { const char* p; size_t n; };
inline bool take(Text& s, const char* what) { const size_t n = strlen(what); if (s.n < n || memcmp(s.p, what, n)) return false; s.p += n; s.n -= n; return true; }
inline Text until(Text& s, char c) {   // up to c (consumed) or the end
    const void* at = s.n ? memchr(s.p, c, s.n) : nullptr; Text r{s.p, at ? static_cast<size_t>(static_cast<const char*>(at) - s.p) : s.n};
    const size_t used = at ? r.n + 1 : r.n; s.p += used; s.n -= used; return r;
}
inline bool whole(Text s, unsigned base, uint64_t limit, uint64_t& v) {   // canonical: lowercase, no leading zero, not zero-padded
    if (!s.n || (s.n > 1 && *s.p == '0')) return false;
    v = 0;
    for (size_t i = 0; i < s.n; ++i) {
        const char c = s.p[i]; const unsigned d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 99;
        if (d >= base || v > (limit - d) / base) return false;
        v = v * base + d;
    }
    return true;
}
inline bool reference(Text s, uintptr_t& id) { uint64_t v = 0; if (!whole(s, 16, UINT64_MAX, v) || !v) return false; id = static_cast<uintptr_t>(v); return true; }
inline bool path(Text s, Path& p) {
    p.depth = 0;
    if (!s.n || s.p[s.n - 1] == '.') return false;
    while (s.n) { uint64_t v = 0; if (p.depth >= kMaxDepth || !whole(until(s, '.'), 10, (1u << 22) - 1, v)) return false; p.index[p.depth++] = static_cast<uint32_t>(v); }
    return p.depth >= 2;
}
inline bool real(Text s, double low, double high, double& v) {
    char b[512]; if (!s.n || s.n >= sizeof(b)) return false;
    for (size_t i = 0; i < s.n; ++i) if (!strchr("0123456789+-.eE", s.p[i])) return false;
    memcpy(b, s.p, s.n); b[s.n] = 0; char* end = nullptr; v = strtod(b, &end);
    return end == b + s.n && isfinite(v) && v >= low && v <= high;
}
inline bool token(Text s, char (&out)[65]) {
    if (s.n != 64) return false;
    for (size_t i = 0; i < 64; ++i) if (!((s.p[i] >= '0' && s.p[i] <= '9') || (s.p[i] >= 'a' && s.p[i] <= 'f'))) return false;
    memcpy(out, s.p, 64); out[64] = 0; return true;
}
struct Scope { unsigned pid; uintptr_t root; };
inline bool head(Text& s, Scope& r) {
    uint64_t pid = 0;
    if (!take(s, "expected_pid=") || !whole(until(s, ':'), 10, UINT32_MAX, pid) || !pid || !take(s, "expected_root=") || !reference(until(s, ':'), r.root)) return false;
    r.pid = static_cast<unsigned>(pid); return true;
}

enum class Action : unsigned char { Move, TrimLeft, TrimRight, ExtendLeft, ExtendRight, ToFront, ToBack };
static constexpr const char* kActionNames[] = {"move", "trim_left", "trim_right", "extend_left", "extend_right", "to_front", "to_back"};
inline bool action(Text s, Action& a) {
    for (unsigned i = 0; i < 7; ++i) if (strlen(kActionNames[i]) == s.n && !memcmp(kActionNames[i], s.p, s.n)) { a = static_cast<Action>(i); return true; }
    return false;
}
inline bool layer(Action a) { return a == Action::ToFront || a == Action::ToBack; }
inline bool left(Action a) { return a == Action::TrimLeft || a == Action::ExtendLeft; }
inline bool outward(Action a) { return a == Action::ExtendLeft || a == Action::ExtendRight; }
struct Item { uintptr_t id, part; Path path; char token[65]; Action action; double seconds; bool setGain, setMute, mute; double gainDb; unsigned first, positions; double pitchRatio433, stretchRatio435; };
struct Request { Scope scope; unsigned items; bool batch; Item item[kDirectProperties]; unsigned positions; double position[kMaxCreated]; };

inline Item* next(Request& r, unsigned limit=kMaxItems) { if (r.items >= limit || r.items >= kDirectProperties) return nullptr; Item& i = r.item[r.items++]; memset(&i, 0, sizeof(i)); return &i; }
// expected_pid:expected_root:event_path=:event_id=:action=:position=:token=      (15)
// expected_pid:expected_root:items=<path>@<id>@<action>@<seconds>@<token>[,...]  (batch)
inline bool parseGeometry(const char* wire, Request& r) {
    memset(&r, 0, sizeof(r)); Text s{wire, wire ? strlen(wire) : 0};
    if (!head(s, r.scope)) return false;
    r.batch = take(s, "items=");
    if (!r.batch) {
        Item& i = *next(r);
        return take(s, "event_path=") && path(until(s, ':'), i.path) && take(s, "event_id=") && reference(until(s, ':'), i.id) && take(s, "action=") && action(until(s, ':'), i.action) &&
               take(s, "position=") && real(until(s, ':'), 0, kMaxSeconds, i.seconds) && take(s, "token=") && token(s, i.token);
    }
    if (!s.n || s.p[s.n - 1] == ',') return false;
    while (s.n) {
        Text t = until(s, ','); Item* i = next(r);
        if (!i || !path(until(t, '@'), i->path) || !reference(until(t, '@'), i->id) || !action(until(t, '@'), i->action) || !real(until(t, '@'), 0, kMaxSeconds, i->seconds) || !token(t, i->token)) return false;
    }
    return true;
}
inline bool property(Text gain, Text mute, Item& i) {
    const auto keep = [](Text t) { return t.n == 4 && !memcmp(t.p, "keep", 4); };
    if (take(gain,"s")) {
        if (!keep(mute) || i.part) return false;
        const bool hasPitch435=memchr(gain.p,'p',gain.n)!=nullptr;
        const Text factor435=until(gain,'p');
        if (!real(factor435,0.0,HUGE_VAL,i.stretchRatio435) || !(i.stretchRatio435>0.0)) return false;
        return !hasPitch435 || (real(gain,0.0,HUGE_VAL,i.pitchRatio433) && i.pitchRatio433>0.0);
    }
    if (take(gain,"p")) {
        if (!keep(mute) || i.part) return false;
        return real(gain,0.0,HUGE_VAL,i.pitchRatio433) && i.pitchRatio433>0.0;
    }
    i.setGain = !keep(gain); i.setMute = !keep(mute);
    if (i.setGain && !real(gain, -60, 24, i.gainDb)) return false;
    if (i.setMute) { if (mute.n != 1 || (*mute.p != '0' && *mute.p != '1')) return false; i.mute = *mute.p == '1'; }
    return i.setGain || i.setMute;
}
// expected_pid:expected_root:event_id=:gain_db=<keep|dB>:muted=<keep|0|1>:token=   (15)
// expected_pid:expected_root:items=<id>@<keep|dB>@<keep|0|1>@<token>[,...]         (batch)
inline bool propertyRef(Text s, uintptr_t& id, uintptr_t& part) {
    part=0;
    if (!memchr(s.p,'.',s.n)) return reference(s,id);
    return reference(until(s,'.'),part) && reference(s,id) && part!=id;
}
inline bool propertyParent(Text& s, uintptr_t& part) {
    part=0;
    return !take(s,"part_id=") || reference(until(s,':'),part);
}
inline bool parseProperties(const char* wire, Request& r) {
    memset(&r, 0, sizeof(r)); Text s{wire, wire ? strlen(wire) : 0};
    if (!head(s, r.scope)) return false;
    r.batch = take(s, "items=");
    if (!r.batch) {
        Item& i = *next(r); Text gain{}, mute{};
        if (!propertyParent(s,i.part) || !take(s, "event_id=") || !reference(until(s, ':'), i.id) || i.part==i.id || !take(s, "gain_db=")) return false;
        gain = until(s, ':'); if (!take(s, "muted=")) return false;
        mute = until(s, ':');
        return property(gain, mute, i) && take(s, "token=") && token(s, i.token);
    }
    if (!s.n || s.p[s.n - 1] == ',') return false;
    bool children = false;
    while (s.n) {
        Text t = until(s, ','); Item* i = next(r, kDirectProperties);
        if (!i || !propertyRef(until(t, '@'),i->id,i->part)) return false;
        children = children || i->part != 0;
        if (children && r.items > kMaxItems) return false;
        const Text gain = until(t, '@'), mute = until(t, '@');
        if (!property(gain, mute, *i) || !token(t, i->token)) return false;
    }
    return true;
}
// expected_pid:expected_root:targets=<id>,<token>[|...]   (15; already a batch)
inline bool parseDelete(const char* wire, Request& r) {
    memset(&r, 0, sizeof(r)); Text s{wire, wire ? strlen(wire) : 0};
    if (!head(s, r.scope) || !take(s, "targets=") || !s.n || s.p[s.n - 1] == '|') return false;
    r.batch = true;
    while (s.n) { Text t = until(s, '|'); Item* i = next(r); if (!i || !reference(until(t, ','), i->id) || !token(t, i->token)) return false; }
    return true;
}
inline bool positions(Text s, char separator, Request& r, Item& i) {
    i.first = r.positions;
    if (!s.n || s.p[s.n - 1] == separator) return false;
    while (s.n) {
        if (r.positions >= kMaxCreated || !real(until(s, separator), 0, kMaxSeconds, r.position[r.positions])) return false;
        ++r.positions; ++i.positions;
    }
    return true;
}
// expected_pid:expected_root:event_id=:position_seconds=<s>[,<s>...]:token=          (15)
// expected_pid:expected_root:items=<id>@<s>[;<s>...]@<token>[,...]                   (several sources)
inline bool parseDuplicate(const char* wire, Request& r) {
    memset(&r, 0, sizeof(r)); Text s{wire, wire ? strlen(wire) : 0};
    if (!head(s, r.scope)) return false;
    r.batch = take(s, "items=");
    if (!r.batch) {
        Item& i = *next(r);
        return take(s, "event_id=") && reference(until(s, ':'), i.id) && take(s, "position_seconds=") && positions(until(s, ':'), ',', r, i) && take(s, "token=") && token(s, i.token);
    }
    if (!s.n || s.p[s.n - 1] == ',') return false;
    while (s.n) { Text t = until(s, ','); Item* i = next(r); if (!i || !reference(until(t, '@'), i->id) || !positions(until(t, '@'), ';', r, *i) || !token(t, i->token)) return false; }
    return true;
}
// expected_pid:expected_root:expected_entry=:expected_request_id=   (retain / undo); acknowledge: without expected_entry
struct ReceiptKey { Scope scope; uintptr_t entry; uint64_t request; };
inline bool parseReceipt(const char* wire, bool withEntry, ReceiptKey& r) {
    memset(&r, 0, sizeof(r)); Text s{wire, wire ? strlen(wire) : 0};
    return head(s, r.scope) && (!withEntry || (take(s, "expected_entry=") && reference(until(s, ':'), r.entry))) && take(s, "expected_request_id=") && whole(s, 10, UINT64_MAX, r.request) && r.request;
}

// ── plans ──
inline float linearGain(double db) { return static_cast<float>(pow(10.0, db * 0.05)); }   // 15
struct Values { double start, length, offset; };
// The trim constructors do not clamp to the clip, so the bridge does (15 audio-extend-policy / audio-dynamic-trim-policy).
inline const char* trimResult(Action a, const Frame& before, double target, const Values& v) {
    const scope::Raw& r = before.raw; const bool isLeft = left(a);
    if (isfinite(v.length) && v.length == r.length && (!isLeft || v.start == r.start)) return "no_change_requested";
    const bool grows = outward(a);
    if (!isfinite(v.start) || !isfinite(v.length) || !isfinite(v.offset) || v.length <= 0 || (grows ? v.length <= r.length : v.length >= r.length))
        return grows ? "original_Audio_Normal_trim_payload_not_positive_outward" : "original_Audio_Normal_trim_payload_not_positive_inward";
    if (grows && !audio_extend_policy::outward(isLeft, {r.start, r.length, r.offset}, {v.start, v.length, v.offset}, before.clipFrames)) return "Audio_extend_beyond_clip_bounds";
    if (before.duration.kind == 0 && !audio_dynamic_trim::constructorPayload(isLeft, r.start, r.length, r.offset, target, v.start, v.length, v.offset)) return "original_dynamic_Audio_Trim_payload_not_equal_descriptor_semantics";
    return nullptr;
}
}  // namespace host16_audio_edit
