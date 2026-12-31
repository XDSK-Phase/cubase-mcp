#pragma once
#include <cmath>
// R19-N1 (2026-12-22): Cubase 16 track MODULATORS -- the pure logic of the level-0 reads and of the modulation write rung.
// No Windows, no host: every memory access goes through the caller's Reader (read(addr, out, n) -> bool; heap(addr) ->
// bool), so the offline test drives it over fabricated memory. Used by host16/host16_modulators.inc.
//
//   * walkRoutings: the published record of the Service's lock-free connection store (triple buffer; the host mutates it
//     on the main thread only and the bridge reads on that thread) -> outer MSVC map <source DeviceParamID, Source>,
//     inner map <target DeviceParamID, ConnectedTarget> -> {depth, polarity, active}. Bounded, cycle-checked, sizes
//     cross-checked against the maps' own counts; any inconsistency refuses the whole reply (never a partial list).
//   * routingsToken: FNV-1a 64 over every routing (the whole store); connectionToken: one routing (the stale-write token).
//   * parseDeviceParam / parseWrite: the write grammar (source=<dev>.<tag>:target=<dev>.<tag>:expected_connection=<16 hex|none>...).
//   * Rung: the modulation write rung (default OFF; raise = pid + single-use nonce + a report-only pass within 60 s + at
//     least one High target; idle drop). A target is High when its flag in host16_live_records.hpp is true; with none the raise is refused by name.
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <cstdio>

namespace host16_modulators_core {

constexpr unsigned kMaxSources = 1024;          // outer map size bound (above: refused)
constexpr unsigned kMaxTargetsPerSource = 256;  // inner map size bound
constexpr unsigned kMaxRoutings = 4096;         // total bound of one reply
constexpr unsigned kMaxClimb = 128;             // parent climb bound of one in-order step (tree height of a valid map << 128)
constexpr unsigned long long kApprovalMs = 12ull * 3600 * 1000, kIdleMs = 12ull * 3600 * 1000;

struct Layout {   // filled from host16/host16_modulators_profile.hpp by the caller (kept data, not code)
    uint32_t publishedIndex, recordBase, recordStride, recordMapHead, recordMapSize;
    uint32_t nodeLeft, nodeParent, nodeRight, nodeIsNil, nodeKey, nodeValue, keyDevice, keyTag;
    uint32_t sourceInnerHead, sourceInnerSize, targetConfig, configDepth, configPolarity, configActive;
};

struct DeviceParam { int64_t device = 0; int32_t tag = 0; };
struct Routing {
    DeviceParam source, target;
    bool configRead = false;   // the ConnectedTarget pointer was non-null and its config readable
    double depth = 0; int32_t polarity = -1; uint8_t active = 0;
};
struct SourceRow { DeviceParam key; uint32_t targets = 0; };   // one registered modulator output, connected or not
inline const char* polarityName(int32_t p) { return p == 0 ? "bipolar" : p == 1 ? "unipolar" : nullptr; }

struct WalkResult {
    bool ok = false; const char* why = nullptr;
    int32_t publishedIndex = -1; uint64_t sources = 0, routings = 0; bool truncated = false;
};

// One in-order MSVC _Tree walk with every step bounded. Visit(node) returns false to stop with an error already set.
template <class R, class Visit>
inline bool walkTree(const R& r, const Layout& L, uint64_t head, uint64_t size, uint64_t bound, const char*& why, Visit visit) {
    uint8_t nil = 0; uint64_t node = 0;
    if (!r.heap(head) || !r.read(head + L.nodeIsNil, &nil, 1) || nil != 1) { why = "map_head_not_a_sentinel"; return false; }
    if (size > bound) { why = "map_size_above_bound"; return false; }
    if (!r.read(head + L.nodeLeft, &node, 8)) { why = "map_head_unreadable"; return false; }
    uint64_t count = 0;
    while (node != head) {
#ifndef R19_MUTATE_NO_COUNT_BOUND
        if (count >= size) { why = "map_walk_exceeds_its_size"; return false; }
#endif
        if (!r.heap(node) || !r.read(node + L.nodeIsNil, &nil, 1) || nil != 0) { why = "map_node_invalid"; return false; }
        if (!visit(node)) return false;
        ++count;
        uint64_t right = 0; uint8_t rnil = 1;
        if (!r.read(node + L.nodeRight, &right, 8) || !r.heap(right) || !r.read(right + L.nodeIsNil, &rnil, 1)) { why = "map_node_link_unreadable"; return false; }
        if (!rnil) {   // leftmost of the right subtree
            node = right; unsigned d = 0;
            for (;;) {
                uint64_t left = 0; uint8_t lnil = 1;
                if (++d > kMaxClimb) { why = "map_descent_above_bound"; return false; }
                if (!r.read(node + L.nodeLeft, &left, 8) || !r.heap(left) || !r.read(left + L.nodeIsNil, &lnil, 1)) { why = "map_node_link_unreadable"; return false; }
                if (lnil) break;
                node = left;
            }
        } else {       // climb while we are a right child
            uint64_t parent = 0, pr = 0; unsigned d = 0;
            for (;;) {
                if (++d > kMaxClimb) { why = "map_climb_above_bound"; return false; }
                if (!r.read(node + L.nodeParent, &parent, 8) || !r.heap(parent)) { why = "map_node_link_unreadable"; return false; }
                uint8_t pnil = 0;
                if (!r.read(parent + L.nodeIsNil, &pnil, 1)) { why = "map_node_link_unreadable"; return false; }
                if (pnil) { node = parent; break; }   // reached the head: end
                if (!r.read(parent + L.nodeRight, &pr, 8)) { why = "map_node_link_unreadable"; return false; }
                if (pr != node) { node = parent; break; }
                node = parent;
            }
        }
    }
#ifndef R19_MUTATE_NO_SIZE_CHECK
    if (count != size) { why = "map_size_differs_from_walk"; return false; }
#endif
    return true;
}

template <class R>
inline bool readKey(const R& r, const Layout& L, uint64_t node, DeviceParam& k) {
    return r.read(node + L.nodeKey + L.keyDevice, &k.device, 8) && r.read(node + L.nodeKey + L.keyTag, &k.tag, 4);
}

// lfd = IService + kLfdFromIService. out may be null (count only); cap = its capacity.
template <class R>
inline WalkResult walkRoutings(const R& r, const Layout& L, uint64_t lfd, Routing* out, unsigned cap, SourceRow* outputs = nullptr, unsigned outputCap = 0) {
    WalkResult w;
    int32_t idx = -1;
    if (!r.read(lfd + L.publishedIndex, &idx, 4)) { w.why = "published_index_unreadable"; return w; }
    w.publishedIndex = idx;
#ifndef R19_MUTATE_NO_INDEX_CHECK
    if (idx < 0 || idx > 2) { w.why = "published_index_out_of_range"; return w; }
#endif
    const uint64_t rec = lfd + L.recordBase + static_cast<uint64_t>(L.recordStride) * static_cast<uint64_t>(idx);
    uint64_t head = 0, size = 0;
    if (!r.read(rec + L.recordMapHead, &head, 8) || !r.read(rec + L.recordMapSize, &size, 8)) { w.why = "record_unreadable"; return w; }
    const char* why = nullptr;
    const bool ok = walkTree(r, L, head, size, kMaxSources, why, [&](uint64_t node) {
        DeviceParam src; uint64_t source = 0, ih = 0, is = 0;
        if (!readKey(r, L, node, src) || !r.read(node + L.nodeValue, &source, 8)) { why = "source_entry_unreadable"; return false; }
        if (!r.heap(source)) { why = "source_object_invalid"; return false; }
        if (!r.read(source + L.sourceInnerHead, &ih, 8) || !r.read(source + L.sourceInnerSize, &is, 8)) { why = "source_inner_map_unreadable"; return false; }
        if (outputs && w.sources < outputCap) outputs[w.sources] = SourceRow{src, static_cast<uint32_t>(is)};
        ++w.sources;
        return walkTree(r, L, ih, is, kMaxTargetsPerSource, why, [&](uint64_t inner) {
            Routing x; x.source = src; uint64_t ct = 0;
            if (!readKey(r, L, inner, x.target) || !r.read(inner + L.nodeValue, &ct, 8)) { why = "target_entry_unreadable"; return false; }
            if (ct) {
                if (!r.heap(ct)) { why = "connected_target_invalid"; return false; }
                const uint64_t c = ct + L.targetConfig;
                x.configRead = r.read(c + L.configDepth, &x.depth, 8) && r.read(c + L.configPolarity, &x.polarity, 4) && r.read(c + L.configActive, &x.active, 1);
                if (!x.configRead) { why = "connection_config_unreadable"; return false; }
            }
            if (w.routings >= kMaxRoutings) { why = "routing_count_above_bound"; return false; }
            if (out && w.routings < cap) out[w.routings] = x; else if (out) w.truncated = true;
            ++w.routings;
            return true;
        });
    });
    if (!ok) { w.why = why ? why : "map_walk_failed"; return w; }
    w.ok = true; return w;
}

inline void fnvAdd(uint64_t& h, const void* p, size_t n) {
    const unsigned char* b = static_cast<const unsigned char*>(p);
    for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 0x100000001b3ull; }
}
inline uint64_t routingsToken(const Routing* r, unsigned n, int32_t publishedIndex) {
    uint64_t h = 0xcbf29ce484222325ull;
    (void)publishedIndex;   // the token is content only: a republish of the same content keeps it
    for (unsigned i = 0; i < n; ++i) {
        fnvAdd(h, &r[i].source.device, 8); fnvAdd(h, &r[i].source.tag, 4); fnvAdd(h, &r[i].target.device, 8); fnvAdd(h, &r[i].target.tag, 4);
#ifndef R19_MUTATE_TOKEN_IGNORES_CONFIG
        fnvAdd(h, &r[i].depth, 8); fnvAdd(h, &r[i].polarity, 4); fnvAdd(h, &r[i].active, 1);
#endif
    }
    return h;
}

// One connection as a caller read it: the stale-write token of an edit. 0 = there was no such connection ("none" on the wire).
inline uint64_t connectionToken(const Routing* r) { const uint64_t h = r ? routingsToken(r, 1, 0) : 0; return r && !h ? 1 : h; }

// ── the tag of a plug-in target ──
// Two readings are possible: the host's native key (ParamID + bias, as an automation lane) or the raw VST3 ParamID. One host uses one of
// them everywhere, so every plug-in target of the read is a witness: a reading that names no parameter of one plug-in is out for all.
enum class TagReading : uint8_t { Unknown = 0, NativeKey = 1, ParameterId = 2 };
struct TagWitness { bool known = false, asKey = false, asId = false; };   // known: the plug-in's parameter list was walked to its end
inline TagReading tagReading(const TagWitness* w, unsigned n) {
    bool key = true, id = true, seen = false;
    for (unsigned i = 0; i < n; ++i) if (w[i].known) { seen = true; key = key && w[i].asKey; id = id && w[i].asId; }
    return !seen || key == id ? TagReading::Unknown : key ? TagReading::NativeKey : TagReading::ParameterId;
}

// ── write grammar ──
// <dev>.<tag>: dev = signed decimal int64 (the runtime device id the read reports), tag = unsigned decimal (param tag).
inline bool parseHex16(const char* s, size_t n, uint64_t& out) {
    if (n != 16) return false;
    out = 0;
    for (size_t i = 0; i < 16; ++i) { const char c = s[i]; if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false; out = out << 4 | static_cast<unsigned>(c <= '9' ? c - '0' : c - 'a' + 10); }
    return true;
}
inline bool parseDeviceParam(const char* s, size_t n, DeviceParam& out) {
    char buf[48];
    if (!n || n >= sizeof(buf)) return false;
    memcpy(buf, s, n); buf[n] = 0;
    char* dot = strchr(buf, '.');
    if (!dot || dot == buf || !dot[1]) return false;
    *dot = 0;
    for (char* p = buf + (buf[0] == '-'); *p; ++p) if (*p < '0' || *p > '9') return false;
    for (char* p = dot + 1; *p; ++p) if (*p < '0' || *p > '9') return false;
    if (strlen(dot + 1) > 10) return false;
    char* e = nullptr;
    const long long d = strtoll(buf, &e, 10);
    const unsigned long long t = strtoull(dot + 1, &e, 10);
    if (t > 0xffffffffull) return false;
    out.device = d; out.tag = static_cast<int32_t>(static_cast<uint32_t>(t));
    return true;
}

struct WriteRequest {
    uint64_t finishAdd = 0; // optional link to the Add that left NEW settings unsent
    bool hasSourceAt = false, hasTargetAt = false; uint64_t sourceAt = 0, targetAt = 0;   // which objects the devices were when the caller read them; target 0 = in no place of the mixer
    bool joins = false;      // a further edit of the same tool call on the same target channel: it goes into the step its predecessor opened
    bool testOnly = false;   // add only: Cubase answers whether it would make the connection and changes nothing
    bool hasSource = false, hasTarget = false, hasToken = false, hasDepth = false, hasPolarity = false, hasActive = false;
    DeviceParam source, target; uint64_t token = 0; /* of the one connection */ double depth = 0; int32_t polarity = -1; uint8_t active = 0;
    const char* error = nullptr;
};
// args: the text after the operation name (":k=v:k=v..."). Unknown keys, duplicates and malformed values are refused.
inline WriteRequest parseWrite(const char* args) {
    WriteRequest q;
    const char* p = args;
    while (*p) {
        if (*p != ':') { q.error = "argument_must_start_with_colon"; return q; }
        ++p;
        const char* eq = strchr(p, '=');
        const char* end = strchr(p, ':'); if (!end) end = p + strlen(p);
        if (!eq || eq > end) { q.error = "argument_without_value"; return q; }
        const size_t kn = static_cast<size_t>(eq - p), vn = static_cast<size_t>(end - eq - 1);
        const char* v = eq + 1;
        auto key = [&](const char* k) { return strlen(k) == kn && !memcmp(k, p, kn); };
        char val[40];
        if (!vn || vn >= sizeof(val)) { q.error = "argument_value_length"; return q; }
        memcpy(val, v, vn); val[vn] = 0;
        if (key("source")) { if (q.hasSource || !parseDeviceParam(v, vn, q.source)) { q.error = "source_must_be_device.tag_once"; return q; } q.hasSource = true; }
        else if (key("target")) { if (q.hasTarget || !parseDeviceParam(v, vn, q.target)) { q.error = "target_must_be_device.tag_once"; return q; } q.hasTarget = true; }
        else if (key("expected_connection")) {
            if (q.hasToken || (strcmp(val, "none") && !parseHex16(val, vn, q.token))) { q.error = "expected_connection_must_be_16_hex_or_none_once"; return q; }
            q.hasToken = true;
        } else if (key("depth")) {
            char* e = nullptr; const double d = strtod(val, &e);
            if (q.hasDepth || !e || *e || !std::isfinite(d)) { q.error = "depth_must_be_a_finite_number_once"; return q; }   // Cubase's own range is not known: it decides
            q.depth = d; q.hasDepth = true;
        } else if (key("polarity")) {
            if (q.hasPolarity) { q.error = "polarity_once"; return q; }
            if (!strcmp(val, "bipolar")) q.polarity = 0; else if (!strcmp(val, "unipolar")) q.polarity = 1; else { q.error = "polarity_must_be_bipolar_or_unipolar"; return q; }
            q.hasPolarity = true;
        } else if (key("source_at") || key("target_at")) {
            const bool source = key("source_at"); bool& given = source ? q.hasSourceAt : q.hasTargetAt; uint64_t& at = source ? q.sourceAt : q.targetAt;
            if (given || !((!source && !strcmp(val, "none")) || parseHex16(val, vn, at))) { q.error = source ? "source_at_must_be_16_hex_once" : "target_at_must_be_16_hex_or_none_once"; return q; }
            given = true;
        } else if (key("active")) {
            if (q.hasActive || (strcmp(val, "0") && strcmp(val, "1"))) { q.error = "active_must_be_0_or_1_once"; return q; }
            q.active = val[0] == '1'; q.hasActive = true;
        } else if (key("finish_add")) {
            if (q.finishAdd || !parseHex16(val, vn, q.finishAdd) || !q.finishAdd) { q.error = "invalid_finish_add"; return q; }
        } else if (key("continue")) {
            if (q.joins || strcmp(val, "1")) { q.error = "continue_must_be_1_once"; return q; }
            q.joins = true;
        } else if (key("test_only")) {
            if (q.testOnly || strcmp(val, "1")) { q.error = "test_only_must_be_1_once"; return q; }
            q.testOnly = true;
        } else { q.error = "unknown_argument"; return q; }
        p = end;
    }
    return q;
}
// Which arguments each write needs (before any lookup): a request missing one is refused with the name.
inline const char* requireWrite(const char* op, const WriteRequest& q) {
    if (q.error) return q.error;
    if (q.finishAdd && (strcmp(op, "set_modulation_routing") || !q.joins || !q.token || !q.hasDepth || q.testOnly))
        return "finish_add_requires_continuing_set_with_existing_connection";
    if (!q.hasToken) return "expected_connection_required(the \"connection\" of the routing in inspect_modulation_routings, or none)";
    const bool routing = !strcmp(op, "set_modulation_routing") || !strcmp(op, "add_modulation_routing") ||
                         !strcmp(op, "remove_modulation_routing") || !strcmp(op, "set_modulation_routing_active");
    if (routing && (!q.hasSource || !q.hasTarget)) return "source_and_target_required";
    if (!strcmp(op, "set_modulation_routing") && !q.hasDepth && !q.hasPolarity) return "depth_or_polarity_required";
    if (!strcmp(op, "set_modulation_routing_active") && !q.hasActive) return "active_required";
    if (q.testOnly && strcmp(op, "add_modulation_routing")) return "test_only_belongs_to_add_modulation_routing";
    if (!strcmp(op, "add_modulation_routing") && !q.hasDepth && !q.testOnly) return "depth_required";
    return nullptr;
}

// ── the modulation write rung (MOD1), default OFF ──
struct Rung {
    bool level = false;
    bool approved = false; unsigned long long approvalMs = 0, lastUseMs = 0, raisedMs = 0;
    char used[64][17] = {}; unsigned usedCount = 0;
    unsigned long long raiseRefusals = 0, drops = 0; const char* lastDrop = nullptr;
};
inline void rungIdle(Rung& r, unsigned long long now) {
    if (r.approved && now - r.approvalMs > kApprovalMs) r.approved = false;
#ifndef R19_MUTATE_NO_IDLE_DROP
    if (r.level && now - r.lastUseMs > kIdleMs) { r.level = false; ++r.drops; r.lastDrop = "modulation_rung_idle_timeout"; }
#endif
}
inline void rungApprove(Rung& r, unsigned long long now) { r.approved = true; r.approvalMs = now; }   // the report-only pass
// Returns nullptr on success; else the named reason. highTargets = number of High write rows (0 on this build).
inline const char* rungRaise(Rung& r, unsigned long long now, unsigned long pidArg, unsigned long myPid, const char* nonce, unsigned highTargets) {
    rungIdle(r, now);
    if (pidArg != myPid) { ++r.raiseRefusals; return "pid_mismatch"; }
    if (!nonce || strlen(nonce) != 16) { ++r.raiseRefusals; return "nonce_must_be_16_hex"; }
    for (int i = 0; i < 16; ++i) { const char c = nonce[i]; if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) { ++r.raiseRefusals; return "nonce_must_be_16_hex"; } }
#ifndef R19_MUTATE_NONCE_REUSE
    for (unsigned i = 0; i < r.usedCount && i < 64; ++i) if (!strcmp(r.used[i], nonce)) { ++r.raiseRefusals; return "nonce_already_used"; }
#endif
    memcpy(r.used[r.usedCount % 64], nonce, 17); ++r.usedCount;
#ifndef R19_MUTATE_RAISE_WITHOUT_HIGH
    if (!highTargets) { ++r.raiseRefusals; return "no_modulation_write_is_available_in_this_build(level_cannot_be_raised)"; }   // R19-I: before the approval: no report can help
#endif
    if (!r.approved) { ++r.raiseRefusals; return "report_only_pass_required_within_60s(inspect_modulation_write_targets)"; }
    r.approved = false;   // single use
    r.level = true; r.raisedMs = r.lastUseMs = now;
    return nullptr;
}
inline void rungLower(Rung& r) { r.level = false; r.approved = false; }

}  // namespace host16_modulators_core
