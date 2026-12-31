#pragma once
// R18-A (2026-12-22): automation WRITES on 16 -- the PURE logic (no memory read, no call): the request grammar of the 15
// channel point ops on the 16 scope, value units, the 15 validation (apxValidate), the expected frame (apxBuildExpected),
// the effect verdict (apxExpectedEffect) and the frame token. Ported from the 15 headers (automation_point_transaction_core.hpp,
// p0_channel_automation_points_wire.hpp) to rows that grow without exceptions (host16_automation_rows.hpp); the offline harness compares
// this port with the 15 functions on the same inputs (r18a_core). Built and offline-tested; NOT host-verified.
//
// 16 differences (each named in handoff/notes/R18-A-automation-write.md):
//   * scope: track_id is the 16 track ref (inspect_project_track_tree event_ref), as the 16 read (15: mixer <epoch>-<serial>);
//   * time: a row time is project seconds (15) OR `<n>t` project ticks (480 PPQ; 15 rewrote ticks to seconds bridge-wide);
//   * stored domain: the 16 point start is project ticks (R16-N12 O3); seconds are derived with the time base replica;
//   * time comparison: ticks within kTickNoise (15 compared the host's canonical seconds bit for bit, read back from a
//     detached probe point; that factory is LOW on 16, so the move canonical is the replica's inverse).
#include <stdint.h>
#include "host16_plugin_scope.hpp"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <wchar.h>
#include <algorithm>
#include "host16_automation_structure_profile.hpp"
#include "host16_automation_rows.hpp"

namespace host16_automation_write_core {

using host16_automation_rows::Rows; using host16_automation_rows::kNoMemory;
constexpr size_t kMaxRows = host16_automation_rows::kItems;       // rows per request, as 15
constexpr size_t kMaxWire = host16_automation_rows::kWireBytes;   // bytes of one edit wire, as 15
constexpr size_t kMaxFrameRows = host16_automation_rows::kItems;  // points of one lane = host16_automation_profile::kMaxPointsPerLane
constexpr double kSecondsNoise = 1e-9;   // a lane that stores seconds: the host only divides by the period (converter 1 -> 1), 15 compares it bit for bit
constexpr double kTickNoise = 1e-3;       // stored-tick comparison: through a tempo map the host rounds seconds -> ticks to 1/1000 (host16_timebase_core.hpp s2tMap; the MIDI write's tolerance)
constexpr double kMaxSeconds = 1000000;   // 15 apxValidate
constexpr double kMaxTick = 1e12;

enum class Unit : uint8_t { None, LinearGain, PanNormalized, MuteBinary, SdkNormalized };   // SdkNormalized: plugin lanes (pass 2, O10)
enum class Key : uint8_t { Volume, Mute, Pan, Send, Native };
struct Scope {
    host16_plugin_scope::Owner plugin;
    unsigned pid = 0; unsigned long long root = 0, track = 0; char key[24] = {}; Key kind = Key::Volume; uint32_t nativeKey = 0; int send = -1;
};
struct Spec { int action = 0; uintptr_t id = 0; double time = 0; bool ticks = false; double value = 0;
    int curve = -1; float xyw[3] = {};
};   // 1 add 2 value 3 time 4 both 5 remove 6 curve alone
struct Request {
    Scope scope; unsigned long long owner = 0, lane = 0, frame = 0; Unit unit = Unit::None;
    Rows<Spec> rows; size_t count = 0;
};
struct Row { uintptr_t id = 0; double tick = 0; float value = 0; uint32_t flags = 0; uintptr_t store = 0; int shape = 0; uintptr_t shapeVt = 0, interpVt = 0; float xyw[3] = {};
             bool moved = false; };   // moved: an expected row whose stored tick is the replica's, not a tick read from the host
// On the folder route keep the *actual* registered channel and
// level member / panner / indexed send. Do not infer an owner from key 4201.
// Empty on all pre-existing paths, which retain their byte-for-byte tokens.
struct FolderChannel {
    uintptr_t track = 0, channel = 0, device = 0;
    int slot202 = -2;          // -2 other, -1 panner, >=0 exact send
    int32_t destination202 = 0;  // native bus id, including the unassigned value
    bool operator==(const FolderChannel& other) const {
        return track == other.track && channel == other.channel && device == other.device &&
               slot202 == other.slot202 && destination202 == other.destination202;
    }
};
struct FrameHead { FolderChannel folder201{}; bool complete = false; double period = 0;   // period: 0 = Row::tick is a tick; else project seconds per stored unit (time domain of the lane, lane midi's host16_time_domain16.inc)
                   int timeKind = 0;   // 0 = ticks, including empty lanes. Keep undecoded/native kinds distinct.
                   uintptr_t owner = 0, lane = 0; uint32_t key = 0; size_t count = 0;
                   host16_plugin_scope::Owner binding; bool plugin = false; float pmin = 0, pmax = 0; uint32_t pmode = 0; uintptr_t param = 0; };   // pass 2: the plugin parameter range is part of the frame
struct Frame : FrameHead {
    Rows<Row, kMaxFrameRows> rows;
    Frame() = default; Frame(const Frame&) = delete;
    Frame& operator=(const Frame& f) {   // without memory the copy is not complete, and every comparison with it fails
        if (this == &f) return *this;
        static_cast<FrameHead&>(*this) = f;
        if (!rows.copy(f.rows, f.count)) { complete = false; count = 0; }
        return *this;
    }
};

inline Unit unitOf(Key k) {   // 15 pointValueUnit: volume / sends -> linear gain, pan (0x1069) -> pan_normalized, mute (0x403) -> mute_binary
    return k == Key::Volume || k == Key::Send ? Unit::LinearGain : k == Key::Pan ? Unit::PanNormalized : k == Key::Mute ? Unit::MuteBinary : k == Key::Native ? Unit::SdkNormalized : Unit::None;
}
inline const char* unitName(Unit u) {
    return u == Unit::LinearGain ? "linear_gain" : u == Unit::PanNormalized ? "pan_normalized" : u == Unit::MuteBinary ? "mute_binary" : u == Unit::SdkNormalized ? "SDK_normalized" : "none";
}
inline bool writesValue(int action) { return action == 1 || action == 2 || action == 4; }
inline bool encodeStock(Unit u, double value, float& raw) {   // 15 encodeStockPointValue
    if (!isfinite(value) || value < 0 || value > 1) return false;
    if (u != Unit::PanNormalized && (u != Unit::MuteBinary || (value != 0 && value != 1))) return false;
    raw = value == 0 ? 0.0f : static_cast<float>(value);
    return true;
}

// ── tokens (the 15 apx token rules) ──
inline bool unsignedToken(const char* s, size_t n, unsigned base, uint64_t maximum, uint64_t& out) {
    if (!n) return false;
    out = 0;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        const unsigned d = c >= '0' && c <= '9' ? unsigned(c - '0') : c >= 'a' && c <= 'f' ? unsigned(c - 'a' + 10) : c >= 'A' && c <= 'F' ? unsigned(c - 'A' + 10) : 99u;
        if (d >= base || d > maximum || out > (maximum - d) / base) return false;
        out = out * base + d;
    }
    return true;
}
inline bool doubleToken(const char* s, size_t n, double& out) {
    if (!n || n > 64) return false;
    char b[72] = {};
    for (size_t i = 0; i < n; ++i) { const char c = s[i]; if (!((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E')) return false; b[i] = c; }
    char* end = nullptr; errno = 0;
    out = strtod(b, &end);
    return !errno && end && !*end && isfinite(out);
}
// a row time: seconds (15) or `<decimal>t` ticks (16)
inline bool timeToken(const char* s, size_t n, double& out, bool& ticks) {
    ticks = n > 1 && s[n - 1] == 't';
    return doubleToken(s, ticks ? n - 1 : n, out);
}

// ── the scope (16): expected_pid=<pid>:expected_root=<hex>:track_id=<16 track ref hex>:parameter_key=<volume|mute|pan|send<N>_level|native_<key>>
inline bool sendIndex(const char* name, int& index) {   // 15 sendLevelIndex, 16 bound (16 send slots)
    const size_t n = strlen(name);
    if (n < 11 || n > 12 || strncmp(name, "send", 4)) return false;
    const size_t digits = n - 10;
    if (strcmp(name + 4 + digits, "_level")) return false;
    int v = 0;
    for (size_t i = 0; i < digits; ++i) { const char c = name[4 + i]; if (c < '0' || c > '9') return false; v = v * 10 + (c - '0'); }
    if (digits == 2 && name[4] == '0') return false;
    if (v >= 16) return false;
    index = v; return true;
}
inline bool selectKey(const char* name, Scope& s) {
    if (!strcmp(name, "volume")) { s.kind = Key::Volume; s.nativeKey = 0x401; }
    else if (!strcmp(name, "mute")) { s.kind = Key::Mute; s.nativeKey = 0x403; }
    else if (!strcmp(name, "pan")) { s.kind = Key::Pan; s.nativeKey = 0x1069; }
    else if (sendIndex(name, s.send)) { s.kind = Key::Send; s.nativeKey = 0x1001; }
    else if (!strncmp(name, "native_", 7)) {   // pass 2 (O10): a plugin lane by its native key = ParamID + 0x1069, canonical decimal
        uint64_t k = 0; const char* d = name + 7; const size_t n = strlen(d);
        if (!n || n > 10 || (n > 1 && d[0] == '0') || !unsignedToken(d, n, 10, 0xffffffffull, k) || k < 0x1069) return false;
        s.kind = Key::Native; s.nativeKey = static_cast<uint32_t>(k);
    }
    else return false;
    return true;
}
// Parses the scope prefix of n bytes (canonical re-print required, as 15 parseScope).
inline bool parseScope(const char* text, size_t n, Scope& out) {
    if (!text || n == 0 || n > host16_plugin_scope::kScopeBytes) return false;
    char b[host16_plugin_scope::kScopeBytes + 1] = {}; memcpy(b, text, n);
    Scope s; int used = 0;
    if (sscanf_s(b, "expected_pid=%u:expected_root=%llx:track_id=%llx:parameter_key=%23[a-z0-9_]%n", &s.pid, &s.root, &s.track, s.key, static_cast<unsigned>(sizeof(s.key)), &used) != 4 ||
        used <= 0 || static_cast<size_t>(used) > n || !s.pid || !s.root || !s.track) return false;
    char canonical[192] = {};
    const int k = snprintf(canonical, sizeof(canonical), "expected_pid=%u:expected_root=%llx:track_id=%llx:parameter_key=%s", s.pid, s.root, s.track, s.key);
    if (k != used || memcmp(b, canonical, static_cast<size_t>(k))) return false;
    if (!selectKey(s.key, s)) return false;
    if (!host16_plugin_scope::parseOwner(b + used, n - static_cast<size_t>(used), s.plugin) ||
        (s.plugin.named() && s.kind != Key::Native)) return false;
    out = s; return true;
}

// ── 15 apxValidate on the 16 rows (ticks bounded instead of the seconds window when a row time is `<n>t`) ──
// id -> row, sorted in place; every membership scan of a request is O(n log n)
struct IdIndex {
    struct Entry { uintptr_t id; uint32_t at; }; Rows<Entry> e; size_t n = 0;   // add: after e.room
    void add(uintptr_t id, size_t at) { e[n++] = Entry{id, static_cast<uint32_t>(at)}; }
    bool close() {   // false: one id twice
        std::sort(e.at, e.at + n, [](const Entry& a, const Entry& b) { return a.id < b.id; });
        for (size_t i = 1; i < n; ++i) if (e[i].id == e[i - 1].id) return false;
        return true;
    }
    bool build(const Frame& f) { n = 0; if (!e.room(f.count)) return false; for (size_t i = 0; i < f.count; ++i) add(f.rows[i].id, i); return close(); }
    int find(uintptr_t id) const {
        const Entry* p = std::lower_bound(e.at, e.at + n, id, [](const Entry& a, uintptr_t b) { return a.id < b; });
        return p != e.at + n && p->id == id ? static_cast<int>(p->at) : -1;
    }
};
// a set of object addresses (the detached points of one request)
struct PtrSet {
    Rows<uintptr_t, 4 * kMaxRows> slot; size_t size = 0;
    bool clear(size_t items) { size = 4 * (items ? items : 1); if (!slot.room(size)) return false; memset(slot.at, 0, size * sizeof(uintptr_t)); return true; }
    bool insert(uintptr_t p) {   // false: already there
        for (size_t i = (p >> 4) * 0x9e3779b97f4a7c15ull >> 32;; ++i) { uintptr_t& s = slot[i % size]; if (s == p) return false; if (!s) { s = p; return true; } }
    }
};
inline const char* validate(const Request& r) {
    if (!r.scope.pid) return "automation_expected_pid_required";
    if (!r.scope.root || !r.owner) return "automation_expected_project_and_owner_required";
    if (!r.count || r.count > kMaxRows) return "automation_edit_count_invalid";
    for (size_t i = 0; i < r.count; ++i) {
        const Spec& e = r.rows[i];
        if (e.action < 1 || e.action > 6) return "automation_action_invalid";
        if (e.curve < -1 || e.curve > 2 || (e.action == 5 && e.curve >= 0) || (e.action == 6 && e.curve < 0))
            return "invalid_point_curve";
        if ((e.action == 1) != (e.id == 0)) return "automation_add_requires_zero_id_other_actions_exact_nonzero_id";
        if ((e.action == 1 || e.action == 3 || e.action == 4) && (!isfinite(e.time) || e.time < 0 || e.time > (e.ticks ? kMaxTick : kMaxSeconds))) return "automation_context_time_invalid";
        if ((e.action == 1 || e.action == 2 || e.action == 4) && (!isfinite(e.value) || e.value < 0)) return "automation_linear_gain_invalid";
        if ((e.action == 2 || e.action == 5 || e.action == 6) && (e.time != 0 || e.ticks)) return "automation_unused_time_must_be_zero";
        if ((e.action == 3 || e.action == 5 || e.action == 6) && e.value != 0) return "automation_unused_gain_must_be_zero";
    }
    static IdIndex ids; ids.n = 0;
    if (!ids.e.room(r.count)) return kNoMemory;
    for (size_t i = 0; i < r.count; ++i) if (r.rows[i].action != 1) ids.add(r.rows[i].id, i);
    return ids.close() ? nullptr : "automation_duplicate_point_id";
}

// edit_channel_automation_points wire (16): <scope>:expected_owner=<hex>:expected_lane=<hex>:expected_frame=<hex>:
//   time_unit=project_canonical_seconds:value_unit=<unit>:edits=<action>,<id hex>,<time>,<value>|...
// Returns nullptr or the first failing rule (the op answers 15's single error name and reports this as `detail`).
// Same 0=linear, 2=step, 1,x,y,w grammar as p0_channel_automation_points_wire on 15.
inline bool inlineCurve(const char* p, const char* end, Spec& e) {
    if (p >= end || *p < '0' || *p > '2') return false;
    e.curve = *p++ - '0';
    if (e.curve != 1) return p == end;
    for (unsigned i = 0; i < 3; ++i) {
        if (p >= end || *p++ != ',') return false;
        const char* first = p;
        while (p < end && *p != ',') ++p;
        double v = 0;
        if (!doubleToken(first, static_cast<size_t>(p - first), v) ||
            v < (i == 2 ? 0.05 : 0.0) || v > (i == 2 ? 20.0 : 1.0)) return false;
        e.xyw[i] = v == 0.0 ? 0.f : static_cast<float>(v);
    }
    return p == end;
}
inline const char* parseEdits(const char* wire, Request& out) {
    if (!wire) return "wire_required";
    const size_t total = strlen(wire);
    if (total > kMaxWire) return "automation_point_wire_too_long";
    const char* tail = strstr(wire, ":expected_owner=");
    if (!tail) return "expected_owner_required";
    Request& r = out; r.count = 0;
    if (!parseScope(wire, static_cast<size_t>(tail - wire), r.scope)) return "scope_invalid";
    char units[16] = {}; int used = 0;
    if (sscanf_s(tail, ":expected_owner=%llx:expected_lane=%llx:expected_frame=%llx:time_unit=project_canonical_seconds:value_unit=%15[A-Za-z_]:edits=%n",
                 &r.owner, &r.lane, &r.frame, units, static_cast<unsigned>(sizeof(units)), &used) != 4 || !used || !r.owner || !r.lane || !r.frame) return "owner_lane_frame_units_required";
    const Unit declared = unitOf(r.scope.kind);
    r.unit = Unit::None;
    if (strcmp(units, unitName(declared))) {   // legacy move / delete clients used "none" for pan and mute (15)
        if (strcmp(units, "none") || (declared != Unit::PanNormalized && declared != Unit::MuteBinary)) return "value_unit_differs_from_the_parameter";
    } else r.unit = declared;
    char canonical[224] = {};
    const int k = snprintf(canonical, sizeof(canonical), ":expected_owner=%llx:expected_lane=%llx:expected_frame=%llx:time_unit=project_canonical_seconds:value_unit=%s:edits=",
                           r.owner, r.lane, r.frame, unitName(r.unit));
    if (k != used || memcmp(tail, canonical, static_cast<size_t>(k))) return "non_canonical_tail";
    const char* p = tail + used; const char* end = wire + total;
    if (p >= end) return "edits_required";
    while (p <= end) {
        const char* q = p; while (q < end && *q != '|') ++q;
        if (!r.rows.room(r.count + 1)) return r.count >= kMaxRows ? "automation_edit_count_invalid" : kNoMemory;
        const char* f[4] = {}; size_t fn[4] = {}; unsigned nf = 0; const char* a = p;
        const char* suffix = p; while (suffix < q && *suffix != '~') ++suffix;
        for (const char* c = p; c <= suffix; ++c) if (c == suffix || *c == ',') { if (nf < 4) { f[nf] = a; fn[nf] = static_cast<size_t>(c - a); } ++nf; a = c + 1; }
        if (nf != 4) return "four_fields_required";
        Spec& e = r.rows[r.count]; e = Spec{};   // row storage is reused
        if (suffix < q && !inlineCurve(suffix + 1, q, e)) return "invalid_added_point_curve_values";
        uint64_t action = 0, id = 0;
        if (!unsignedToken(f[0], fn[0], 10, 6, action) || action < 1 || !unsignedToken(f[1], fn[1], 16, UINTPTR_MAX, id) || !timeToken(f[2], fn[2], e.time, e.ticks) ||
            !doubleToken(f[3], fn[3], e.value)) return "field_invalid";
        e.action = static_cast<int>(action); e.id = static_cast<uintptr_t>(id);
        if (writesValue(e.action) && r.unit == Unit::SdkNormalized && !(e.value >= 0 && e.value <= 1)) return "sdk_normalized_value_outside_0_1";   // pass 2: the range codec runs at the edit
        if (writesValue(e.action) && r.unit != Unit::LinearGain && r.unit != Unit::SdkNormalized) { float raw = 0; if (!encodeStock(r.unit, e.value, raw)) return "stock_value_outside_parameter_domain"; }
        ++r.count;
        if (q == end) break;
        p = q + 1;
    }
    if (const char* why = validate(r)) return why;
    return nullptr;
}
// <scope>:receipt=<decimal> (15 parsePointReceipt)
inline bool parseReceipt(const char* wire, Scope& scope, uint64_t& number) {
    if (!wire || strlen(wire) > host16_plugin_scope::kScopeBytes + 29) return false;
    const char* tail = strstr(wire, ":receipt=");
    if (!tail || !parseScope(wire, static_cast<size_t>(tail - wire), scope)) return false;
    const char* n = tail + 9;
    return unsignedToken(n, strlen(n), 10, UINT64_MAX, number) && number;
}
inline bool sameScope(const Scope& a, const Scope& b) { return a.pid == b.pid && a.root == b.root && a.track == b.track && a.plugin == b.plugin && !strcmp(a.key, b.key); }

// ── frames (15 apxPayloadEqual / apxFrameEqual / apxBuildExpected / apxExpectedEffect, static) ──
inline bool sameTime(double a, double b, double period) { return fabs(a - b) <= (period > 0 ? kSecondsNoise / period : kTickNoise); }
inline bool payloadEqual(const Row& a, const Row& b, bool exactTime, double period = 0) {
    return (exactTime ? !memcmp(&a.tick, &b.tick, sizeof(double)) : sameTime(a.tick, b.tick, period)) && !memcmp(&a.value, &b.value, sizeof(float)) && a.flags == b.flags &&
           a.store == b.store && a.shape == b.shape && a.shapeVt == b.shapeVt && a.interpVt == b.interpVt && !memcmp(a.xyw, b.xyw, sizeof(a.xyw));
}
inline bool frameEqual(const Frame& a, const Frame& b) {
    if (!a.complete || !b.complete || a.timeKind != b.timeKind || a.period != b.period || a.owner != b.owner || a.lane != b.lane || a.key != b.key || a.count != b.count) return false;
    if (!(a.folder201 == b.folder201) || a.plugin != b.plugin || !(a.binding == b.binding) || (a.plugin && (memcmp(&a.pmin, &b.pmin, sizeof(float)) || memcmp(&a.pmax, &b.pmax, sizeof(float)) || a.pmode != b.pmode || a.param != b.param))) return false;
    for (size_t i = 0; i < a.count; ++i) if (a.rows[i].id != b.rows[i].id || !payloadEqual(a.rows[i], b.rows[i], true)) return false;
    return true;
}
inline int rowIndex(const Frame& f, uintptr_t id) { for (size_t i = 0; i < f.count; ++i) if (f.rows[i].id == id) return static_cast<int>(i); return -1; }
// Memory of the two checks around Submit, taken before anything is queued, so that neither can fail for it afterwards.
struct Scratch { IdIndex ids, was, is; Rows<unsigned char, kMaxFrameRows> removed; Rows<uint32_t, 2 * kMaxFrameRows> order; Rows<Row, 2 * kMaxFrameRows> sorted; };
inline Scratch& scratch() { static Scratch s; return s; }
inline bool reserveChecks(size_t before, size_t after) {
    Scratch& s = scratch();
    return s.ids.e.room(before) && s.was.e.room(before) && s.is.e.room(after) && s.removed.room(before) && s.order.room(after) && s.sorted.room(after);
}
// canonical[i]: the row each edit produces (value / tick); for adds the detached point read back (15 makeDetached).
inline bool buildExpected(const Frame& before, const Request& r, const Row* canonical, Frame& expected) {
    if (!before.complete) return false;
    size_t adds = 0;
    for (size_t i = 0; i < r.count; ++i) if (r.rows[i].action == 1) ++adds;
    if (!reserveChecks(before.count, before.count + adds) || !expected.rows.room(before.count + adds)) return false;
    Scratch& s = scratch(); IdIndex& ids = s.ids; auto& removed = s.removed; auto& order = s.order; auto& sorted = s.sorted;
    expected.complete = before.complete; expected.timeKind = before.timeKind; expected.period = before.period; expected.owner = before.owner; expected.lane = before.lane; expected.key = before.key; expected.count = before.count;
    expected.folder201 = before.folder201; expected.binding = before.binding; expected.plugin = before.plugin; expected.pmin = before.pmin; expected.pmax = before.pmax; expected.pmode = before.pmode; expected.param = before.param;
    for (size_t i = 0; i < before.count; ++i) { expected.rows[i] = before.rows[i]; removed[i] = 0; }
    if (!ids.build(before)) return false;
    for (size_t i = 0; i < r.count; ++i) {
        const Spec& e = r.rows[i];
        if (e.action == 1) continue;
        const int at = e.id ? ids.find(e.id) : -1;
        if (at < 0 || removed[at]) return false;
        if (e.action == 5) { removed[at] = 1; continue; }
        if (e.curve >= 0) {
            Row& target = expected.rows[at]; const Row& row = canonical[i];
            target.shape = row.shape; target.shapeVt = row.shapeVt; target.interpVt = row.interpVt;
            memcpy(target.xyw, row.xyw, sizeof(target.xyw));
        }
        if (e.action == 2 || e.action == 4) expected.rows[at].value = canonical[i].value;
        if (e.action == 3 || e.action == 4) { expected.rows[at].tick = canonical[i].tick; expected.rows[at].moved = true; }
    }
    size_t w = 0;
    for (size_t k = 0; k < expected.count; ++k) if (!removed[k]) { if (w != k) expected.rows[w] = expected.rows[k]; ++w; }
    if (w + adds > kMaxFrameRows) return false;
    for (size_t i = 0; i < r.count; ++i) if (r.rows[i].action == 1) { Row x = canonical[i]; x.id = 0; expected.rows[w++] = x; }
    expected.count = w;
    // stable by time (15 std::stable_sort): the row's position breaks a tie
    for (size_t i = 0; i < w; ++i) order[i] = static_cast<uint32_t>(i);
    std::sort(order.at, order.at + w, [&](uint32_t a, uint32_t b) { return expected.rows[a].tick != expected.rows[b].tick ? expected.rows[a].tick < expected.rows[b].tick : a < b; });
    for (size_t i = 0; i < w; ++i) sorted[i] = expected.rows[order[i]];
    for (size_t i = 0; i < w; ++i) expected.rows[i] = sorted[i];
    return true;
}
inline bool expectedEffect(const Frame& before, const Frame& expected, const Frame& after) {
    if (!(expected.folder201 == after.folder201) || expected.plugin != after.plugin || !(expected.binding == after.binding)) return false;
    if (expected.plugin && (expected.param != after.param || expected.pmin != after.pmin || expected.pmax != after.pmax || expected.pmode != after.pmode)) return false;
    if (!expected.complete || !after.complete || expected.timeKind != after.timeKind || expected.period != after.period || expected.owner != after.owner || expected.lane != after.lane || expected.key != after.key || expected.count != after.count) return false;
    IdIndex& was = scratch().was; IdIndex& is = scratch().is;
    if (!was.build(before) || !is.build(after)) return false;
    for (size_t i = 0; i < expected.count; ++i) {
        const Row& e = expected.rows[i]; const Row& a = after.rows[i];
        if (!a.id || !payloadEqual(e, a, false, expected.period)) return false;
        if (e.id ? e.id != a.id : was.find(a.id) >= 0) return false;
    }
    return true;
}
// The bound edit's stricter half: a point the request did not move keeps its stored tick bit for bit. (expectedEffect ran first:
// same rows, same order. A new point's tick was read back from the detached point, a moved one's comes from the time replica.)
inline bool unmovedExact(const Frame& expected, const Frame& after) {
    if (expected.count != after.count) return false;
    for (size_t i = 0; i < expected.count; ++i)
        if (expected.rows[i].id && !expected.rows[i].moved && !payloadEqual(expected.rows[i], after.rows[i], true)) return false;
    return true;
}
// Host calls the rows of one request make: value 1, time 1, both 2, remove 1, add 3 (time, value, insert) + the detached point's own.
inline unsigned long long rowCalls(const Request& r, unsigned detached) {
    unsigned long long n = 0;
    for (size_t i = 0; i < r.count; ++i) n += r.rows[i].action == 1 ? 3ull + detached : r.rows[i].action == 4 ? 2ull : 1ull;
    return n;
}
struct Fnv {
    uint64_t h = 0xcbf29ce484222325ull;
    void bytes(const void* p, size_t n) { const unsigned char* b = static_cast<const unsigned char*>(p); for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 0x100000001b3ull; } }
    template <class T> void add(const T& v) { bytes(&v, sizeof(v)); }
};
// A missing lane has no frame. Bind its addressed device across
// preview -> inspect -> ensure and retain, independently of the new lane.
inline uint64_t deviceToken202(const FolderChannel& a) {
    if (a.slot202 < -1 || !a.track || !a.channel || !a.device) return 0;
    Fnv h; h.add(a.track); h.add(a.channel); h.add(a.device);
    h.add(a.slot202); h.add(a.destination202); return h.h ? h.h : 1;
}
// The 16 frame token (15: ppxFrameToken + seconds key + flags + gain mode): owner, lane, key and every row (id + payload).
inline uint64_t token(const Frame& f) {
    if (!f.complete) return 0;
    Fnv t;
    if (f.folder201.track) { t.add(f.folder201.track); t.add(f.folder201.channel); t.add(f.folder201.device); }
    if (f.folder201.slot202 >= -1) { t.add(f.folder201.slot202); t.add(f.folder201.destination202); }
    t.add(f.owner); t.add(f.lane); t.add(f.key); t.add(f.count);
    // A time-base switch can leave every stored number unchanged (empty lane, or one point at 0).
    // Keep existing tick tokens. A non-tick lane is tied to its observed kind and period.
    if (f.timeKind != 0 || f.period != 0) { t.add(f.timeKind); t.add(f.period); }
    if (f.plugin) { t.add(f.binding.node); t.add(f.binding.controller); t.add(f.pmin); t.add(f.pmax); t.add(f.pmode); t.add(f.param); }   // pass 2: a changed parameter range makes the token stale
    for (size_t i = 0; i < f.count; ++i) {
        const Row& r = f.rows[i];
        t.add(r.id); t.add(r.tick); t.add(r.value); t.add(r.flags); t.add(r.store); t.add(r.shape); t.add(r.shapeVt); t.add(r.interpVt); t.bytes(r.xyw, sizeof(r.xyw));
    }
    return t.h ? t.h : 1;
}
// 15 label: L"Codex channel automation %lu %llu %llu" (pid, request, serial)
inline void label(wchar_t* out, size_t n, unsigned long pid, unsigned long long request, unsigned long long serial) {
    swprintf_s(out, n, L"Codex channel automation %lu %llu %llu", pid, request, serial);
}
// stage of a request: one row = W6, several rows = W7 (batches)
inline unsigned stageOf(const Request& r) { return r.count <= 1 ? 6u : 7u; }

// ── pass 3, A3: the 15 curve wire (p0_channel_automation_curve_wire.hpp), on the 16 scope ──
//   <scope>:expected_owner=<hex>:expected_lane=<hex>:expected_frame=<hex>:point_id=<hex>:shape_kind=<linear|ramp|step|hold|bezier>[:shape_xyw=x,y,w]
enum class Shape : int { Linear = 0, Bezier = 1, Step = 2 };   // 15 values (factory argument)
struct CurveReq { Scope scope; uintptr_t owner = 0, lane = 0, point = 0; uint64_t frame = 0; Shape shape = Shape::Linear; float xyw[3] = {}; };
inline const char* shapeName(Shape s) { return s == Shape::Linear ? "linear" : s == Shape::Step ? "step" : s == Shape::Bezier ? "bezier" : nullptr; }
inline bool parseCurve(const char* wire, CurveReq& out) {
    if (!wire || strlen(wire) > 576) return false;
    const char* tail = strstr(wire, ":expected_owner=");
    CurveReq r;
    if (!tail || !parseScope(wire, static_cast<size_t>(tail - wire), r.scope)) return false;
    const char* f[7] = {}; size_t fn[7] = {}; unsigned nf = 0; const char* a = tail + 1; const char* end = wire + strlen(wire);
    for (const char* c = a; c <= end; ++c) if (c == end || *c == ':') { if (nf < 7) { f[nf] = a; fn[nf] = static_cast<size_t>(c - a); } ++nf; a = c + 1; }
    if (nf != 5 && nf != 6) return false;
    static const char* const keys[] = {"expected_owner=", "expected_lane=", "expected_frame=", "point_id="};
    uint64_t v[4] = {};
    for (unsigned i = 0; i < 4; ++i) {
        const size_t k = strlen(keys[i]);
        if (fn[i] <= k || memcmp(f[i], keys[i], k) || !unsignedToken(f[i] + k, fn[i] - k, 16, i == 2 ? UINT64_MAX : UINTPTR_MAX, v[i]) || !v[i]) return false;
    }
    auto is = [&](unsigned i, const char* s) { return fn[i] == strlen(s) && !memcmp(f[i], s, fn[i]); };
    if (is(4, "shape_kind=linear") || is(4, "shape_kind=ramp")) r.shape = Shape::Linear;
    else if (is(4, "shape_kind=step") || is(4, "shape_kind=hold")) r.shape = Shape::Step;
    else if (is(4, "shape_kind=bezier")) r.shape = Shape::Bezier;
    else return false;
    if (r.shape == Shape::Bezier) {
        if (nf != 6 || fn[5] <= 10 || memcmp(f[5], "shape_xyw=", 10)) return false;
        const char* p = f[5] + 10; const char* e = f[5] + fn[5];
        for (unsigned i = 0; i < 3; ++i) {
            const char* q = p; while (q < e && *q != ',') ++q;
            if ((i < 2) != (q < e)) return false;
            double n = 0;
            if (!doubleToken(p, static_cast<size_t>(q - p), n) || n < (i == 2 ? 0.05 : 0.0) || n > (i == 2 ? 20.0 : 1.0)) return false;
            r.xyw[i] = n == 0.0 ? 0.0f : static_cast<float>(n);
            p = q + 1;
        }
    } else if (nf != 5) return false;
    r.owner = static_cast<uintptr_t>(v[0]); r.lane = static_cast<uintptr_t>(v[1]); r.frame = v[2]; r.point = static_cast<uintptr_t>(v[3]);
    out = r; return true;
}
// 15 observedKind / matchesShape on a 16 row (shape 1 = simple curve, 2 = bezier; vtables are the live image's)
struct CurveVts { uintptr_t simple = 0, bezier = 0, linearOp = 0, stepOp = 0; };
inline int observedKind(const Row& r, const CurveVts& v) {
    if (r.shape == 1 && r.shapeVt == v.simple) {
        if (r.interpVt == v.linearOp) return static_cast<int>(Shape::Linear);
        if (r.interpVt == v.stepOp) return static_cast<int>(Shape::Step);
    }
    if (r.shape == 2 && r.shapeVt == v.bezier && r.interpVt && isfinite(r.xyw[0]) && isfinite(r.xyw[1]) && isfinite(r.xyw[2])) return static_cast<int>(Shape::Bezier);
    return -1;
}
inline bool matchesShape(const Row& r, const CurveReq& q, const CurveVts& v) {
    return observedKind(r, v) == static_cast<int>(q.shape) && (q.shape != Shape::Bezier || !memcmp(r.xyw, q.xyw, sizeof(r.xyw)));
}

// ── pass 3, A4: the 15 created-lane predicates (p0_channel_lane_settle_core.hpp, deploy 20 split) ──
struct CreatedCheck {
    bool createdIsBound = false, structural = false, history = false, displayedSame = false, parentFlagsSame = false, laneEmpty = false,
         laneDisplayed = false, viewFlagsClear = false, childrenDelta = false, flagsRead = false;
    uint32_t laneFlags = 0, trackFlags = 0;
};
inline bool settleable(const CreatedCheck& c) { return c.createdIsBound && c.structural && c.history && c.laneEmpty && c.childrenDelta; }
// 15: settleable && value && Read flag unchanged. 16 reads neither the live value nor the Read flag in this piece (reported null),
// so display-only is the structural part alone.
inline bool displayOnly(const CreatedCheck& c) { return settleable(c); }
inline bool removable(const CreatedCheck& c) { return settleable(c) && !c.laneDisplayed; }
// children == before + exactly `lane`, original order kept (15 childDeltaIsOnlyLane)
inline bool childDeltaIsOnlyLane(const uintptr_t* before, size_t nb, const uintptr_t* after, size_t na, uintptr_t lane) {
    if (!lane || nb + 1 != na) return false;
    size_t k = 0;
    for (size_t i = 0; i < na; ++i) {
        if (after[i] == lane) continue;
        if (k == nb || before[k++] != after[i]) return false;
    }
    return k == nb;
}

}  // namespace host16_automation_write_core
