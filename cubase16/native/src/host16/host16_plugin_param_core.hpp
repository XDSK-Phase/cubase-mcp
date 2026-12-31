#pragma once
#include "host16_slot_kind.hpp"
// R18-C pass 2 (2026-12-22): pure logic of the 16 PLUG-IN PARAMETER rung (no host access): the 15 wires of
// inspect_plugin_parameters / set_plugin_parameter (plugin_surface.inc, plugin-target-guard.hpp), the VST3 ParameterInfo
// layout (792 bytes, public SDK ABI) and the sanity rules for answers from third-party code. Offline-tested only.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace host16_plugin_param_core {

struct ParameterInfo {   // Steinberg::Vst::ParameterInfo (pluginterfaces/vst/ivsteditcontroller.h), as 15 controller_readonly.inc
    uint32_t id;
    char16_t title[128], shortTitle[128], units[128];
    int32_t stepCount;
    double defaultNormalizedValue;
    int32_t unitId, flags;
};
static_assert(sizeof(ParameterInfo) == 792 && offsetof(ParameterInfo, title) == 4 && offsetof(ParameterInfo, shortTitle) == 260 &&
              offsetof(ParameterInfo, units) == 516 && offsetof(ParameterInfo, stepCount) == 772 && offsetof(ParameterInfo, defaultNormalizedValue) == 776 &&
              offsetof(ParameterInfo, unitId) == 784 && offsetof(ParameterInfo, flags) == 788, "VST3 ParameterInfo layout");
constexpr int32_t kFlagCanAutomate = 0x1, kFlagReadOnly = 0x2, kFlagHidden = 0x10;
constexpr int32_t kMaxParameterCount = 65536;   // 15: parameter_count_out_of_bounds above
constexpr unsigned kSlowCallMs = 250;           // a call above this is reported (never pre-empted: UI-thread calls cannot be)
// IEditController (FUnknown 0..2, IPluginBase 3..4) slots the rung uses; IComponentHandler slots on the host handler
enum : unsigned { kQi = 0, kAddRef = 1, kRelease = 2, kCount = 8, kInfo = 9, kGet = 14, kSet = 15 };
static const unsigned char kEditControllerIid[16] = {0xe3, 0xbb, 0xd7, 0xdc, 0x42, 0x77, 0x8d, 0x44, 0xa8, 0x74, 0xaa, 0xcc, 0x97, 0x9c, 0x75, 0x9e};   // 15 controller_readonly.inc

// A char16 field copied with a forced terminator (a plug-in may fill all 128 units) and folded to UTF-8 for the reply.
inline unsigned boundedUtf16(const char16_t* in, size_t cap, char* out, size_t outCap) {
    size_t o = 0; unsigned n = 0;
    for (size_t i = 0; i < cap && in[i] && o + 4 < outCap; ++i, ++n) {
        const uint32_t c = in[i];
        if (c < 0x80) out[o++] = static_cast<char>(c);
        else if (c < 0x800) { out[o++] = static_cast<char>(0xc0 | (c >> 6)); out[o++] = static_cast<char>(0x80 | (c & 0x3f)); }
        else if (c >= 0xd800 && c <= 0xdfff) out[o++] = '?';   // a lone surrogate half is not passed on
        else { out[o++] = static_cast<char>(0xe0 | (c >> 12)); out[o++] = static_cast<char>(0x80 | ((c >> 6) & 0x3f)); out[o++] = static_cast<char>(0x80 | (c & 0x3f)); }
    }
    out[o] = 0; return n;
}
inline bool normalizedOk(double v) { return std::isfinite(v) && v >= 0.0 && v <= 1.0; }
// A parameter whose cell holds a pointer to data (a curve, a pattern): the plug-in hands the raw cell out as "normalized", and its number
// setter writes over it without a test (static map modulation-r3, S9). Such a value is a nonzero subnormal, tested by its bits because a
// thread may treat subnormals as zero. An empty pointer reads 0.0 and is not seen here.
constexpr const char kDataParameter[] = "parameter_is_data_not_a_number";
inline bool dataNumber(double v) {
    unsigned long long bits = 0; static_assert(sizeof(bits) == sizeof(v), "binary64"); std::memcpy(&bits, &v, sizeof(v));
    // Only the plausible x64 address band needs the fallback. This
    // classification is conservative. It never treats any bits as an address.
    return bits >= 0x10000ull && bits < (1ull << 48);
}
inline bool bitsFinite(uint32_t bits) { return ((bits >> 23) & 0xffu) != 0xffu; }
inline float bitsToFloat(uint32_t bits) { float v; memcpy(&v, &bits, 4); return v; }
// 15 plugin-normalized-target.hpp fromWire (stepped parameters land on a step; a half-step tie only at its exact float)
inline double fromWire(float wire, int steps) {
    if (steps <= 0 || !std::isfinite(wire) || wire < 0 || wire > 1) return wire;
    const double scaled = double(wire) * steps;
    const double low = std::floor(scaled);
    if (low >= steps) return 1.;
    const bool tie = steps <= 8388608 && wire == float((low + .5) / steps);
    return (low + ((tie || scaled - low >= .5) ? 1. : 0.)) / steps;
}

static bool decimal(const char* b, const char* e, unsigned long long max, unsigned long long& v) {
    if (!b || b >= e || e - b > 20) return false;
    v = 0;
    for (const char* p = b; p < e; ++p) { if (*p < '0' || *p > '9') return false; v = v * 10 + static_cast<unsigned>(*p - '0'); if (v > max) return false; }
    return !(e - b > 1 && *b == '0');
}
static bool hex(const char* b, const char* e, unsigned maxDigits, unsigned long long& v) {
    if (!b || b >= e || static_cast<unsigned>(e - b) > maxDigits) return false;
    v = 0;
    for (const char* p = b; p < e; ++p) {
        const char c = *p; unsigned d;
        if (c >= '0' && c <= '9') d = static_cast<unsigned>(c - '0'); else if (c >= 'a' && c <= 'f') d = static_cast<unsigned>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = static_cast<unsigned>(c - 'A' + 10); else return false;
        v = (v << 4) | d;
    }
    return true;
}
// inspect_plugin_parameters:<serial>:<slot 0..15|instrument>:<offset>[:<limit 1..256>]
constexpr int kInstrument = -1;
inline bool pluginSlot(const char* p, const char* end, int& slot) {
    if (!p || p >= end) return false;
    if ((end - p) == 10 && !memcmp(p, "instrument", 10)) { slot = kInstrument; return true; }
    if ((end - p) == 6 && !memcmp(p, "strip", 5) && p[5] >= '0' && p[5] <= '5') { slot = ::host16_slot_kind::kStripBase + (p[5] - '0'); return true; }   // strip0..strip5
    unsigned long long i = 0;
    if ((end - p) > 9 && !memcmp(p, "modulator", 9)) { if (!decimal(p + 9, end, ::host16_slot_kind::kModulatorSlots - 1, i)) return false; slot = ::host16_slot_kind::kModulatorBase + static_cast<int>(i); return true; }
    if (!decimal(p, end, 15, i)) return false;
    slot = static_cast<int>(i); return true;
}
struct InspectRequest { unsigned serial = 0; int slot = 0; int32_t offset = 0, limit = 64; };
inline const char* parseInspect(const char* op, InspectRequest& r) {
    constexpr char prefix[] = "inspect_plugin_parameters:";
    if (!op || strlen(op) > 200 || strncmp(op, prefix, sizeof(prefix) - 1)) return "invalid_plugin_slot";
    r = {};
    const char* p = op + sizeof(prefix) - 1; const char* end = p + strlen(p);
    const char* c1 = strchr(p, ':'); const char* c2 = c1 ? strchr(c1 + 1, ':') : nullptr; const char* c3 = c2 ? strchr(c2 + 1, ':') : nullptr;
    unsigned long long s = 0, o = 0, l = 64;
    if (!c1 || !c2 || !decimal(p, c1, 0xffffffffull, s) || !s || !pluginSlot(c1 + 1, c2, r.slot) || !decimal(c2 + 1, c3 ? c3 : end, 65535, o)) return "invalid_plugin_slot";
    if (::host16_slot_kind::parametersClosed(r.slot, false)) return ::host16_slot_kind::kModulatorParametersClosed;
    if (c3 && !decimal(c3 + 1, end, 65535, l)) return "invalid_plugin_slot";
    if (l < 1 || l > 256) return "invalid_page_size";
    r.serial = static_cast<unsigned>(s); r.offset = static_cast<int32_t>(o); r.limit = static_cast<int32_t>(l);
    return nullptr;
}
// set_plugin_parameter:<epochHex>-<serial>:<slot 0..15|instrument>:<paramId>:<binary32 bits, 1..8 hex>[:expected_pid=<d>:expected_root=<hex>:node=<hex>:controller=<hex>]
struct SetRequest { unsigned long long epoch = 0; unsigned serial = 0; int slot = 0; uint32_t id = 0, bits = 0; float value = 0;
                    bool guard = false; unsigned long long pid = 0, root = 0, node = 0, controller = 0;
                    bool hasExpectedBefore = false; double expectedBefore = 0; };
inline const char* parseSet(const char* op, SetRequest& r) {
    constexpr char prefix[] = "set_plugin_parameter:";
    if (!op || strlen(op) > 300 || strncmp(op, prefix, sizeof(prefix) - 1)) return "invalid_set_plugin_parameter";
    r = {};
    const char* p = op + sizeof(prefix) - 1; const char* end = p + strlen(p);
    if (const char* g = strstr(p, ":expected_pid=")) {   // D151 guard: all four or none. Only PP2 accepts a trailing exact value.
        const char* q = g + 1; unsigned long long* const m[4] = {&r.pid, &r.root, &r.node, &r.controller};
        static const char* const names[4] = {"expected_pid=", "expected_root=", "node=", "controller="};
        for (int k = 0; k < 4; ++k) {
            const size_t n = strlen(names[k]);
            if (strncmp(q, names[k], n)) return "plugin_target_guard_malformed";
            q += n; const char* e = strchr(q, ':'); if (!e) e = end;
            if (k == 3 && e != end) {
                // Optional IEEE binary64 bits, NOT the rounded binary32 target bits.
                // Fixed length also rejects duplicate conditions and arbitrary trailing fields.
                constexpr char field[] = ":expected_before_f64=";
                constexpr size_t prefixBytes = sizeof(field) - 1;
                unsigned long long word = 0;
                if (size_t(end-e) != prefixBytes+16 || memcmp(e,field,prefixBytes) ||
                    !hex(e+prefixBytes,end,16,word)) return "plugin_target_guard_malformed";
                static_assert(sizeof(word)==sizeof(r.expectedBefore),"expected binary64");
                memcpy(&r.expectedBefore,&word,sizeof(word));
                if (!normalizedOk(r.expectedBefore)) return "expected_before_normalized_out_of_range";
                r.hasExpectedBefore = true;
            }
            if (!(k == 0 ? decimal(q, e, 0xffffffffull, *m[k]) : hex(q, e, 16, *m[k])) || !*m[k]) return "plugin_target_guard_malformed";
            q = e + (e != end);
        }
        r.guard = true; end = g;
    } else if (strstr(p, ":expected_root=") || strstr(p, ":node=") || strstr(p, ":controller=")) return "plugin_target_guard_malformed";
    const char* dash = strchr(p, '-');
    const char* c1 = dash && dash < end ? strchr(dash + 1, ':') : nullptr; const char* c2 = c1 && c1 < end ? strchr(c1 + 1, ':') : nullptr;
    const char* c3 = c2 && c2 < end ? strchr(c2 + 1, ':') : nullptr;
    unsigned long long e = 0, s = 0, id = 0, bits = 0;
    if (!dash || !c1 || !c2 || !c3 || c3 >= end || !hex(p, dash, 16, e) || !e || !decimal(dash + 1, c1, 0xffffffffull, s) || !s || !pluginSlot(c1 + 1, c2, r.slot) ||
        !decimal(c2 + 1, c3, 0xffffffffull, id) || !hex(c3 + 1, end, 8, bits)) return "invalid_set_plugin_parameter";
    if (::host16_slot_kind::parametersClosed(r.slot, true)) return ::host16_slot_kind::kModulatorParametersClosed;
    if (r.slot == kInstrument && !r.guard) return "plugin_target_guard_required_for_instrument";
    r.epoch = e; r.serial = static_cast<unsigned>(s); r.id = static_cast<uint32_t>(id); r.bits = static_cast<uint32_t>(bits);
    if (!bitsFinite(r.bits)) return "nonfinite_value";
    r.value = bitsToFloat(r.bits);
    if (!(r.value >= 0.0f && r.value <= 1.0f)) return "value_out_of_range";
    return nullptr;
}

}  // namespace host16_plugin_param_core
