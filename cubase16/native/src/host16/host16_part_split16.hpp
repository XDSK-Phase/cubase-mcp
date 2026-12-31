#pragma once
// Splitting a MIDI Part with a stated policy for notes that cross the cut (lane "partgeo"): switch, wire, plan and comparison. No host access.
// 15 reference: baseline-D156/native/p0_split_policy_core.hpp, p0_split_policy_operation.inc, p0_split_policy_stage.inc, p0_midi_split_policy_native.hpp.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "host16_part_split16_rows.hpp"
#include "host16_trial.hpp"
namespace host16_part_split {
namespace rows = host16::part_split_profile;
constexpr bool kSplit = true;   // strip193a 021-022, split/read/one owned Undo
inline bool splitOpen() {
#ifdef HOST16_PART_SPLIT_TEST_CLOSED
    if (HOST16_PART_SPLIT_TEST_CLOSED()) return false;
#endif
    const auto* make = host16::fixed::find(rows::kFixed, "g.split.build");
    const auto* stock = host16::fixed::find(rows::kFixed, "g.split.stockTest");
    return kSplit && make && stock && make->callable && stock->callable &&
           host16::fixed::meetsBar(*make) && host16::fixed::meetsBar(*stock);
}
constexpr const char kOff[] = "part_split_not_wired_on_16";
constexpr const char kResolver[] = "live items D1 to D3 of lane partgeo: Parts split with both policies, read back and undone";
inline const host16::fixed::FixedTarget* row(const char* id) { return host16::fixed::find(rows::kFixed, id); }

// ── the wire: 15 p0_split::parse, the same fields in the same order ──
struct Request { unsigned pid = 0; unsigned long long root = 0; char path[96] = {}, id[24] = {}; double seconds = 0; bool split = false; };
inline bool field(const char*& s, const char* key, char* out, size_t cap) {
    const size_t k = strlen(key); if (strncmp(s, key, k)) return false;
    s += k; const char* end = strchr(s, ':'); const size_t n = end ? static_cast<size_t>(end - s) : strlen(s);
    if (!n || n >= cap || (end && !end[1])) return false;
    memcpy(out, s, n); out[n] = 0; s = end ? end + 1 : s + n; return true;
}
inline bool canonical(const char* s, int base, unsigned long long& v) {
    if (!*s || (*s == '0' && s[1])) return false;
    for (const char* c = s; *c; ++c) if (!((*c >= '0' && *c <= '9') || (base == 16 && *c >= 'a' && *c <= 'f'))) return false;
    if (strlen(s) > (base == 16 ? 16u : 19u)) return false;
    v = strtoull(s, nullptr, base); return v != 0;
}
inline bool scope(const char*& s, unsigned& pid, unsigned long long& root) {
    char b[24] = {}; unsigned long long p = 0;
    if (!field(s, "expected_pid=", b, sizeof(b)) || !canonical(b, 10, p) || p > 0xffffffffull || !field(s, "expected_root=", b, sizeof(b)) || !canonical(b, 16, root)) return false;
    pid = static_cast<unsigned>(p); return true;
}
inline bool parse(const char* s, Request& r) {
    char b[64] = {}; unsigned long long hwnd = 0;
    if (!s || strlen(s) > 300 || strpbrk(s, " \t\r\n") || !scope(s, r.pid, r.root)) return false;
    if (!strncmp(s, "hwnd=", 5) && (!field(s, "hwnd=", b, sizeof(b)) || !canonical(b, 16, hwnd))) return false;   // 15 takes a window; nothing here needs one
    if (!field(s, "part_path=", r.path, sizeof(r.path)) || !field(s, "part_id=", r.id, sizeof(r.id)) || !field(s, "position=", b, sizeof(b))) return false;
    for (const char* c = b; *c; ++c) if (!((*c >= '0' && *c <= '9') || strchr("-+.eE", *c))) return false;
    char* end = nullptr; r.seconds = strtod(b, &end);
    if (end == b || *end || !std::isfinite(r.seconds) || r.seconds < 0 || r.seconds > 1000000) return false;
    if (!field(s, "crossing_note_policy=", b, sizeof(b)) || *s) return false;
    r.split = !strcmp(b, "split"); return r.split || !strcmp(b, "keep_left");
}
inline bool parseControl(const char* s, unsigned& pid, unsigned long long& root, unsigned long long& request) {
    char b[24] = {}; return s && scope(s, pid, root) && field(s, "mutation_request_id=", b, sizeof(b)) && canonical(b, 10, request) && !*s;
}

// ── the content of a Part, placed on the project's line in units of the content ──
struct Event {
    double start = 0, end = 0, norm = 0, releaseNorm = 0; uintptr_t at = 0; uint64_t payload = 0, attributes = 0; float curve[3] = {};
    int32_t payloadBytes = -1; int release = -1; uint16_t word = 0; uint8_t kind = 0, shape = 0; int8_t channel = -1; bool note = false, muted = false;
};
constexpr double kSlack = 1e-4;   // units; only the rounding of sums (a tenth of a microsecond at 480 per quarter)
inline bool nearly(double a, double b) { return std::fabs(a - b) <= kSlack; }
inline bool alike(const Event& a, const Event& b) {   // everything 15 compares except the place, and the payloads of the kinds 15 does not take
    return a.kind == b.kind && a.note == b.note && a.channel == b.channel && a.word == b.word && a.norm == b.norm && a.muted == b.muted && a.release == b.release && a.releaseNorm == b.releaseNorm &&
           a.shape == b.shape && !memcmp(a.curve, b.curve, sizeof(a.curve)) && a.payloadBytes == b.payloadBytes && a.payload == b.payload && a.attributes == b.attributes;
}
struct Counts { unsigned left = 0, right = 0, crossings = 0; };
inline void plan(const Event* source, unsigned n, double cut, bool split, Event* left, Event* right, Counts& c) {   // 15 p0_split::plan
    c = Counts{};
    for (unsigned i = 0; i < n; ++i) {
        const Event& e = source[i];
        if (e.start >= cut - kSlack) { right[c.right++] = e; continue; }
        const bool crossing = e.note && e.end > cut + kSlack; c.crossings += crossing;
        left[c.left] = e;
        if (crossing && split) { left[c.left].end = cut; right[c.right] = e; right[c.right++].start = cut; }
        ++c.left;
    }
}
// Every planned event is there once. What is there besides must be a controller at the cut that the source also uses, and only with the
// preference "split MIDI controllers" on (15 payloadMatches). Order does not matter; `used` has room for `n` flags.
template <class Controller> inline bool matches(const Event* now, unsigned n, const Event* want, unsigned m, bool* used, double cut, bool cutControllers, Controller controllerOfSource, bool& extra) {
    memset(used, 0, n * sizeof(bool)); extra = false; if (n < m) return false;
    unsigned from = 0;
    for (unsigned i = 0; i < m; ++i) {
        bool found = false;
        for (unsigned step = 0; step < n && !found; ++step) {   // nearly always the next one
            const unsigned j = (from + step) % n;
            if (!used[j] && nearly(now[j].start, want[i].start) && nearly(now[j].end, want[i].end) && alike(now[j], want[i])) { used[j] = found = true; from = j + 1; }
        }
        if (!found) return false;
    }
    for (unsigned j = 0; j < n; ++j) if (!used[j]) {
        if (!cutControllers || now[j].note || std::fabs(now[j].start - cut) > 2e-3 || !(now[j].norm >= 0 && now[j].norm <= 1) || !controllerOfSource(now[j])) return false;   // 15: within a microsecond of the cut
        extra = true;
    }
    return true;
}

// ── the predicate the host asks for every event that crosses the cut ──
struct Predicate;
struct PredicateVt { void* (*destroy)(Predicate*, unsigned); bool (*test)(Predicate*, void*); };
struct Stock { uintptr_t vt = 0; };
struct Predicate { const PredicateVt* vt = nullptr; uintptr_t noteVt = 0; bool (*stockTest)(void*, void*) = nullptr; Stock stock{}; bool split = false; };
static_assert(sizeof(void*) == 8 && offsetof(Predicate, vt) == 0);
inline void* keep(Predicate* self, unsigned) { return self; }   // lives on our stack; the host never owns it
inline bool test(Predicate* self, void* event) { return event && *static_cast<uintptr_t*>(event) == self->noteVt ? self->split : self->stockTest(&self->stock, event); }
inline constexpr PredicateVt kPredicateVt{keep, test};
}  // namespace host16_part_split
