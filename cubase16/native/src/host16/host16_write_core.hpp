#pragma once
// R16-W1 (2026-12-21): the pure part of the 16 write ladder (no host access, no Windows call): stages, the command
// whitelist, the request grammars, tokens and the 7-bit value encoding. Unit-tested offline (test_write_core.cpp) and
// used by host16/host16_write.inc. NOT host-verified.
//
// Ladder (above the read levels; default OFF = write level 0):
//   W1 undo-history READ (memory only)         requires read level 3 + the transport step proof
//   W2 command channel (whitelisted commands)  requires a W1 history read that passed
//   W3 one MIDI note write in an existing part requires a W2 command that was verified by readback
//   W4 CC events and batches                   requires a W3 write whose Edit>Undo restored the prior state
// Each raise: one step, this process's pid, a single-use nonce, a report-only pass of that rung's targets (60 s).
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <errno.h>
#include "host16_rungs.hpp"   // R19-I: the one rung table
#include "host16_rows.hpp"
#include "host16_stack_profile.hpp"   // R19-N2: the Mixer command name of the kNotWired row (generated data)

namespace host16_write_core {

constexpr unsigned kMaxWriteLevel = host16_rungs::kMaxRung;   // R19-I: the one rung table (was: W4; R18-A W5..W7; R18-B W5..W9)
inline const char* levelName(unsigned w) {
    return w <= kMaxWriteLevel ? host16_rungs::kRungs[w].name : "invalid";   // R19-I
}

// ── tokens: FNV-1a 64 over values (never over host bytes printed back) ──
struct Fnv {
    uint64_t h = 0xcbf29ce484222325ull;
    void bytes(const void* p, size_t n) { const unsigned char* b = static_cast<const unsigned char*>(p); for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 0x100000001b3ull; } }
    template <class T> void add(const T& v) { bytes(&v, sizeof(v)); }
};

// ── the command whitelist (S2). Everything else is refused with command_not_in_write_whitelist. ──
enum class Effect : uint8_t { TransportStopped, PositionAtLeft, PositionAtRight, PositionAtZero, HistoryUndone, HistoryRedone, TrackAdded };   // R18-B: TrackAdded
struct Command { const char* category; const char* name; Effect effect; bool needsHistoryToken; const char* readback; unsigned minLevel = 2; bool liveVerified = false; };   // R18-B: minLevel; R19-I: liveVerified = seen on the live 16 host (R17-L15): served without the ladder
static constexpr Command kWhitelist[] = {
    {"Transport", "Stop", Effect::TransportStopped, false, "transport playing byte (memory) false after"},
    {"Transport", "To Left Locator", Effect::PositionAtLeft, false, "transport position model == left locator model (memory)", 0, true},
    {"Transport", "To Right Locator", Effect::PositionAtRight, false, "transport position model == right locator model (memory)", 0, true},
    {"Transport", "Return to Zero", Effect::PositionAtZero, false, "transport position model == 0 (memory)", 0, true},
    {"Edit", "Undo", Effect::HistoryUndone, true, "history current node moved to the older node; the undone entry is the redo top (memory)"},
    {"Edit", "Redo", Effect::HistoryRedone, true, "history current node moved to the newer node; it carries the former redo top (memory)"},
    // R18-B (W10): 15 live: no dialog (ui_ops.py SAFE_EXACT); one chord track per project; the effect is read in the track tree
    {"AddTrack", "Chord", Effect::TrackAdded, true, "tracks walk (memory, twice): exactly one new MChordTrackEvent at root level, every other node unchanged but selection; history +1", 10},
};
constexpr size_t kWhitelistCount = sizeof(kWhitelist) / sizeof(kWhitelist[0]);
// Named refusals for commands the trial plan mentions but this build does not run (no independent readback on 16).
struct NotWired { const char* category; const char* name; const char* reason; };
static constexpr NotWired kNotWired[] = {
    {"Zoom", "Zoom In", "no_independent_memory_readback_of_zoom_on_16"},
    {"Zoom", "Zoom Out", "no_independent_memory_readback_of_zoom_on_16"},
    {"Transport", "Start", "use_transport_play_on_w5(verified_by_the_transport_readback)"},
    {"Transport", "Record", "recording_is_not_started_by_the_bridge"},
    {"File", "Save", "use_save_project_copy_on_w15_or_save_native_project_on_w16(sandbox_only)"},
    // R18-B: the AddTrack kinds left out (15 live / static reason) and the cycle toggle
    {"AddTrack", "Ruler", "opened_the_add_track_dialog_on_15_live(R6-L5)"},
    {"AddTrack", "Instrument", "opens_the_add_track_dialog_on_15_live(track_factory_create.inc)"},
    {"AddTrack", "MIDI", "may_open_the_add_track_dialog(plain_kind_like_instrument_on_15)"},
    {"AddTrack", "Audio", "may_open_the_add_track_dialog(plain_kind_like_instrument_on_15)"},
    {"AddTrack", "Sampler", "opens_the_add_track_dialog_on_15_live(ui_ops.py)"},
    {"AddTrack", "VCA Fader", "opens_the_add_track_dialog_on_15_live(ui_ops.py)"},
    {"AddTrack", "Group Channel", "may_open_the_add_track_dialog(plain_kind_like_instrument_on_15)"},
    {"AddTrack", "FX Channel", "opens_the_plugin_picker_dialog(effect_choice)"},
    {"AddTrack", "FolderGroup", "folder_creation_needs_the_track_factory_route(create_track_factory_is_refused)"},
    {"AddTrack", "Marker", "no_15_live_observation_of_the_dialog_state"},
    {"AddTrack", "Tempo", "tempo_track_changes_the_time_base_of_every_reply(not_wired)"},
    {"AddTrack", "Signature", "signature_track_changes_the_time_base_of_every_reply(not_wired)"},
    {"AddTrack", "Arranger", "on_the_15_command_deny_list"},
    {"Transport", "Cycle", "use_scoped_set_transport_cycle_on_w5_no_unconditional_toggle"},
    // R19-N2: new in 16 (command table row 0x4253108; name and category from the generated stack profile): removes plug-ins project-wide; no per-insert readback
    // of the insert "off" state on 16 and a multi-channel effect whose undo grouping is unobserved
    {host16_stack::kRemoveInsertsCategory, host16_stack::kRemoveInsertsName, "project_wide_insert_removal_is_destructive_undo_grouping_unobserved_on_16"},
};
inline const Command* whitelisted(const char* category, const char* name) {
    for (const auto& c : kWhitelist) if (!strcmp(c.category, category) && !strcmp(c.name, name)) return &c;
    return nullptr;
}
inline const char* notWiredReason(const char* category, const char* name) {
    for (const auto& c : kNotWired) if (!strcmp(c.category, category) && !strcmp(c.name, name)) return c.reason;
    return nullptr;
}

// ── percent decoding of one section value (a command name has spaces; the mailbox token has none) ──
inline bool percentDecode(const char* s, size_t n, char* out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; i < n; ++i) {
        if (o + 1 >= cap) return false;
        char c = s[i];
        if (c == '%') {
            if (i + 2 >= n) return false;   // "%x" at the end: s[i+1], s[i+2] must both be inside the value
            auto h = [](char x) { return x >= '0' && x <= '9' ? x - '0' : x >= 'a' && x <= 'f' ? x - 'a' + 10 : x >= 'A' && x <= 'F' ? x - 'A' + 10 : -1; };
            const int a = h(s[i + 1]), b = h(s[i + 2]);
            if (a < 0 || b < 0) return false;
            c = static_cast<char>(a * 16 + b); i += 2;
            if (!c) return false;
        }
        out[o++] = c;
    }
    out[o] = 0;
    return true;
}
// "key=value" sections separated by ':' after the operation name. Returns the value span of `key` (exactly one).
inline bool sectionValue(const char* args, const char* key, const char*& value, size_t& length, int& count) {
    count = 0; value = nullptr; length = 0;
    const size_t k = strlen(key);
    for (const char* p = args; p && *p;) {
        const char* end = strchr(p, ':'); const size_t n = end ? static_cast<size_t>(end - p) : strlen(p);
        if (n > k && !strncmp(p, key, k) && p[k] == '=') { ++count; value = p + k + 1; length = n - k - 1; }
        p = end ? end + 1 : nullptr;
    }
    return count == 1;
}
inline bool onlyKeys(const char* args, const char* const* keys, size_t n) {
    for (const char* p = args; p && *p;) {
        const char* end = strchr(p, ':'); const size_t len = end ? static_cast<size_t>(end - p) : strlen(p);
        const char* eq = static_cast<const char*>(memchr(p, '=', len));
        if (!eq) return false;
        bool known = false;
        for (size_t i = 0; i < n; ++i) if (strlen(keys[i]) == static_cast<size_t>(eq - p) && !strncmp(keys[i], p, eq - p)) known = true;
        if (!known) return false;
        p = end ? end + 1 : nullptr;
    }
    return true;
}
inline bool parseHex64(const char* s, size_t n, uint64_t& v) {
    if (!n || n > 16) return false;
    v = 0;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i]; int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0) return false;
        v = v * 16 + static_cast<unsigned>(d);
    }
    return true;
}
inline bool parseInt(const char* s, size_t n, long long lo, long long hi, long long& v) {
    if (!n || n > 18) return false;
    bool neg = false; size_t i = 0;
    if (s[0] == '-') { neg = true; i = 1; if (n == 1) return false; }
    v = 0;
    for (; i < n; ++i) { if (s[i] < '0' || s[i] > '9') return false; v = v * 10 + (s[i] - '0'); }
    if (neg) v = -v;
    return v >= lo && v <= hi;
}

// ── the MIDI edit grammar (S3 / S4) ──
// P1 MIDI grammar. Existing n+/c+/n=/c=/x rows are unchanged; optional named
// fields follow the positional ones. Channels are 0..15, bends are unsigned 14-bit.
// f+,pitch_bend|pressure|program,<tick>,<value>[,<channel>][,mute=0|1]
// f+,poly_pressure,<tick>,<value>,<channel>,<key>[,mute=0|1]
// f=,<id>[,value=...][,key=...][,tick=...][,ch=...][,mute=...]
// s+,<tick>,<hex>[,mute=0|1]   s=,<id>[,tick=...][,mute=...][,hex=...]
// c+, c=, f+ and f= (except program) accept curve=linear|hold|bezier[,x=...][,y=...][,w=...]
// n+ and n= accept rel=0..127. n= and c= accept ch=0..15.
// All note / CC / family rows can carry mute=0|1. One row per event.
enum class RowOp : uint8_t { InsertNote, InsertCC, Delete, ModifyNote, ModifyCC, InsertFamily, ModifyFamily, InsertSysex, ModifySysex };
enum class Family : uint8_t { None, Bend, Pressure, Poly, Program };
enum class Shape : int8_t { Unknown = -2, Implicit = -1, Linear = 0, Bezier = 1, Hold = 2 };
struct Curve {
    Shape shape = Shape::Implicit;
    float xyw[3] = {};
    bool same(const Curve& o) const { return shape == o.shape && !memcmp(xyw, o.xyw, sizeof(xyw)); }
};
struct Row {
    RowOp op = RowOp::Delete; uint64_t id = 0;
    bool hasNumber = false, hasValue = false, hasTick = false, hasLength = false, hasChannel = false;
    int number = 0, value = 0, channel = 0; double tick = 0, length = 0;   // may lie between two ticks
    bool beforeZero = false;   // only from a file import: the event may lie before the content zero of the Part, as on 15
    bool hasMute = false, mute = false, hasRelease = false, hasCurve = false;
    int release = 0;
    Family family = Family::None;
    Curve curve;
    const char* hex = nullptr; size_t hexCount = 0;  // borrowed request only; no retained pointer in receipt
    bool inserting() const { return op == RowOp::InsertNote || op == RowOp::InsertCC || op == RowOp::InsertFamily || op == RowOp::InsertSysex; }
};
constexpr size_t kMaxRows = host16_rows::kCeiling;   // same bound as the guarded readback
constexpr long long kMaxTick = 1000000000LL;
constexpr size_t kMaxSysEx = 65536;
// 15 midi-tick-core.hpp R83: tolerance cannot cross the local zero boundary.
// Existing negative starts are legal and must remain unchanged when untouched.
inline bool crossedOrigin(double stored, double wanted) { return stored < 0 && wanted >= 0; }
inline int nibble(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}
inline bool sysexText(const char* p, size_t n, Row& r) {
    if (r.hex || !n || n % 2 || n > 2 * kMaxSysEx) return false;
    for (size_t i = 0; i < n; ++i) if (nibble(p[i]) < 0) return false;
    r.hex = p; r.hexCount = n / 2; return true;
}
inline bool curveCoordinate(const char* s, size_t n, unsigned coord, float& value) {
    if (!n || n > 64 || coord > 2) return false;
    char b[65] = {};
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        if ((c < '0' || c > '9') && c != '.' && c != '-' && c != '+' && c != 'e' && c != 'E') return false;
        b[i] = c;
    }
    char* tail = nullptr; errno = 0; const float x = strtof(b, &tail);
    if (tail != b + n || errno || !isfinite(x)) return false;
    value = x == 0 ? 0.f : static_cast<float>(x); return true;
}
inline bool parseTick(const char* s, size_t n, bool positive, double& v) {   // "480" or "480.125", at most 9 decimals, no exponent, any locale
    size_t dot = n; for (size_t i = 0; i < n; ++i) if (s[i] == '.') { dot = i; break; }
    long long whole = 0, part = 0; double scale = 1;
    if (!dot || s[0] == '-' || !parseInt(s, dot, 0, kMaxTick, whole)) return false;
    if (dot < n) {
        if (n - dot - 1 > 9 || s[dot + 1] == '-' || !parseInt(s + dot + 1, n - dot - 1, 0, 999999999LL, part)) return false;
        for (size_t i = dot + 1; i < n; ++i) scale *= 10;
    }
    v = static_cast<double>(whole) + static_cast<double>(part) / scale;
    return v <= static_cast<double>(kMaxTick) && (!positive || v > 0);
}
inline bool framedSysex(const Row& r) {   // one whole message, F0 to F7, as 15 asks for it
    return r.hex && r.hexCount >= 2 && nibble(r.hex[0]) == 15 && nibble(r.hex[1]) == 0 && nibble(r.hex[2 * r.hexCount - 2]) == 15 && nibble(r.hex[2 * r.hexCount - 1]) == 7;
}
inline const char* parseRow(const char* s, size_t n, Row& r) {
    const char* f[12] = {}; size_t fl[12] = {}; size_t k = 0;
    for (size_t a = 0, i = 0; i <= n; ++i) {
        if (i < n && s[i] != ',') continue;
        if (k >= 12) return "row_has_too_many_fields";
        f[k] = s + a; fl[k] = i - a; ++k; a = i + 1;
    }
    auto is = [&](size_t i, const char* t) { return i < k && fl[i] == strlen(t) && !memcmp(f[i], t, fl[i]); };
    const bool note = is(0, "n+") || is(0, "n="), cc = is(0, "c+") || is(0, "c=");
    const bool family = is(0, "f+") || is(0, "f="), sysex = is(0, "s+") || is(0, "s=");
    const bool insert = is(0, "n+") || is(0, "c+") || is(0, "f+") || is(0, "s+");
    if (is(0, "x")) {
        r.op = RowOp::Delete;
        if (k != 2 || !parseHex64(f[1], fl[1], r.id) || !r.id) return "delete_needs_event_id_hex";
        return nullptr;
    }
    if (!note && !cc && !family && !sysex) return "row_kind_must_be_n+_c+_x_n=_c=_f+_f=_s+_s=";
    long long v = 0; size_t start = 2;
    if (insert) {
        r.op = note ? RowOp::InsertNote : cc ? RowOp::InsertCC : family ? RowOp::InsertFamily : RowOp::InsertSysex;
        if (family) {
            r.family = is(1, "program") ? Family::Program : is(1, "pressure") ? Family::Pressure : is(1, "pitch_bend") ? Family::Bend :
                       is(1, "poly_pressure") ? Family::Poly : Family::None;
            if (r.family == Family::None) return "family_must_be_program_pressure_pitch_bend_or_poly_pressure";
        }
        const size_t need = note ? 5 : sysex ? 3 : 4;
        if (k < need) return note ? "note_insert_needs_tick_length_pitch_velocity_channel" : cc ? "cc_insert_needs_tick_controller_value_channel" : "family_insert_requires_tick_and_value";
        const size_t pos = family ? 2 : 1;
        if (!parseTick(f[pos], fl[pos], false, r.tick)) return "insert_tick_out_of_range";
        r.hasTick = true;
        if (note) { if (!parseTick(f[2], fl[2], true, r.length)) return "note_length_must_be_positive_ticks"; r.hasLength = true; }
        if (note || cc) {
            if (!parseInt(f[need - 2], fl[need - 2], 0, 127, v)) return note ? "pitch_0_to_127" : "controller_0_to_127";
            r.number = static_cast<int>(v); r.hasNumber = true;
        }
        if (sysex) {
            if (!sysexText(f[2], fl[2], r)) return "sysex_requires_nonempty_even_hex_bytes";
        } else {
            if (!parseInt(f[need - 1], fl[need - 1], note ? 1 : 0, r.family == Family::Bend ? 16383 : 127, v))
                return note ? "velocity_1_to_127" : cc ? "cc_value_0_to_127" : r.family == Family::Bend ? "pitch_bend_0_to_16383" : "family_value_0_to_127";
            r.value = static_cast<int>(v); r.hasValue = true;
        }
        start = need;
        if (!sysex && k > need && !memchr(f[need], '=', fl[need])) {
            if (!parseInt(f[need], fl[need], 0, 15, v)) return "channel_0_to_15";
            r.channel = static_cast<int>(v); r.hasChannel = true; ++start;
        }
        if (r.family == Family::Poly) {
            if (!r.hasChannel || start >= k || !parseInt(f[start], fl[start], 0, 127, v)) return "poly_pressure_needs_channel_and_key_0_to_127";
            r.hasNumber = true; r.number = static_cast<int>(v); ++start;
        }
    } else {
        r.op = note ? RowOp::ModifyNote : cc ? RowOp::ModifyCC : family ? RowOp::ModifyFamily : RowOp::ModifySysex;
        if (k < 3 || !parseHex64(f[1], fl[1], r.id) || !r.id) return "modify_needs_event_id_hex_and_a_field";
    }
    unsigned coords = 0;
    for (size_t i = start; i < k; ++i) {
        const char* eq = static_cast<const char*>(memchr(f[i], '=', fl[i]));
        if (!eq) return "modify_field_without_value";
        const size_t kl = static_cast<size_t>(eq - f[i]); const char* val = eq + 1; const size_t vl = fl[i] - kl - 1;
        auto key = [&](const char* t) { return kl == strlen(t) && !memcmp(f[i], t, kl); };
        auto arg = [&](const char* t) { return vl == strlen(t) && !memcmp(val, t, vl); };
        const bool insertCurveField = (cc || (family && r.family != Family::Program)) &&
            (key("curve") || key("x") || key("y") || key("w"));
        if (key("mute")) {
            if (r.hasMute || (!arg("0") && !arg("1"))) return "mute_0_or_1_once";
            r.hasMute = true; r.mute = arg("1");
        } else if (note && key("rel")) {
            if (r.hasRelease || !parseInt(val, vl, 0, 127, v)) return "release_0_to_127_once";
            r.hasRelease = true; r.release = static_cast<int>(v);
        } else if (insert && !insertCurveField)
            return "insert_named_fields_are_mute_note_rel_and_controller_curve";
        else if (!sysex && key("ch")) {
            if (r.hasChannel || !parseInt(val, vl, 0, 15, v)) return "channel_0_to_15_once";
            r.hasChannel = true; r.channel = static_cast<int>(v);
        } else if (note && key("pitch")) { if (r.hasNumber || !parseInt(val, vl, 0, 127, v)) return "pitch_0_to_127_once"; r.number = static_cast<int>(v); r.hasNumber = true; }
        else if (note && key("vel")) { if (r.hasValue || !parseInt(val, vl, 0, 127, v)) return "velocity_0_to_127_once"; r.value = static_cast<int>(v); r.hasValue = true; }
        else if (note && key("len")) { if (r.hasLength || !parseTick(val, vl, true, r.length)) return "length_positive_ticks_once"; r.hasLength = true; }
        else if (cc && key("cc")) { if (r.hasNumber || !parseInt(val, vl, 0, 127, v)) return "controller_0_to_127_once"; r.number = static_cast<int>(v); r.hasNumber = true; }
        else if (family && key("key")) { if (r.hasNumber || !parseInt(val, vl, 0, 127, v)) return "poly_key_0_to_127_once"; r.number = static_cast<int>(v); r.hasNumber = true; }
        else if ((cc || family) && key("value")) {
            if (r.hasValue || !parseInt(val, vl, 0, family ? 16383 : 127, v)) return cc ? "cc_value_0_to_127_once" : "family_value_0_to_16383_once";
            r.value = static_cast<int>(v); r.hasValue = true;  // exact limit checked when family resolved
        } else if (sysex && key("hex")) {
            if (!sysexText(val, vl, r)) return "sysex_requires_nonempty_even_hex_bytes_once";
        } else if (key("tick")) { if (r.hasTick || !parseTick(val, vl, false, r.tick)) return "tick_out_of_range_once"; r.hasTick = true; }
        else if ((cc || family) && key("curve")) {
            if (r.hasCurve) return "curve_specified_twice";
            r.hasCurve = true;
            if (arg("linear")) r.curve.shape = Shape::Linear;
            else if (arg("hold")) r.curve.shape = Shape::Hold;
            else if (arg("bezier")) r.curve.shape = Shape::Bezier;
            else return "curve_linear_hold_or_bezier";
        } else if ((cc || family) && (key("x") || key("y") || key("w"))) {
            const unsigned j = key("x") ? 0 : key("y") ? 1 : 2;
            if ((coords & (1u << j)) || !curveCoordinate(val, vl, j, r.curve.xyw[j])) return "curve_requires_finite_float_xyw_once";
            coords |= 1u << j;
        } else return note ? "note_modify_fields_are_pitch_vel_tick_len_ch_rel_mute" : cc ? "cc_modify_fields_are_cc_value_tick_ch_mute_curve_xyw" :
               sysex ? "sysex_fields_are_hex_tick_mute" : "family_fields_are_value_key_tick_ch_mute_curve_xyw";
    }
    if (r.curve.shape == Shape::Bezier) {
        for (unsigned i = 0; i < 3; ++i) if (!(coords & (1u << i))) r.curve.xyw[i] = i == 2 ? 1.f : .5f;
    } else if (coords) return "xyw_need_curve_bezier";
    return nullptr;
}
using host16_rows::IdIndex;   // event and request ordinals
template <class Store> inline const char* parseInto(const char* s, size_t n, Store&& store, size_t& count) {
    count = 0;
    if (!n) return "rows_required";
    static IdIndex index; index.clear();  // one serving thread, no host calls while parsing
    for (size_t a = 0, i = 0; i <= n; ++i) {
        if (i < n && s[i] != ';') continue;
        if (count >= kMaxRows) return "more_rows_than_the_part_read_bound";
        Row r;
        if (const char* e = parseRow(s + a, i - a, r)) return e;
        if (r.id && !index.add(r.id, static_cast<unsigned>(count))) return "two_rows_for_the_same_event";
        if (!store(count, r)) return host16_rows::kNoMemory;
        ++count; a = i + 1;
    }
    return nullptr;
}
inline const char* parseRows(const char* s, size_t n, Row* rows, size_t& count) {   // the caller's array is large enough for the text
    return parseInto(s, n, [&](size_t i, const Row& r) { rows[i] = r; return true; }, count);
}
inline const char* parseRows(const char* s, size_t n, host16_rows::Table<Row>& rows, size_t& count) {
    rows.restart();
    return parseInto(s, n, [&](size_t i, const Row& r) { if (!rows.room(i + 1)) return false; rows[i] = r; return true; }, count);
}
inline unsigned stageOf(const Row* rows, size_t count, bool anyNonNote) {
    if (count == 1 && !anyNonNote && (rows[0].op == RowOp::InsertNote || rows[0].op == RowOp::ModifyNote || rows[0].op == RowOp::Delete)) return 3;
    return 4;
}
inline bool hostRangeOk(const Row& r) {
    if (r.hasNumber && (r.number < 0 || r.number > 127)) return false;
    if (r.hasValue && (r.value < (r.op == RowOp::InsertNote ? 1 : 0) || r.value > (r.family == Family::Bend ? 16383 : 127))) return false;
    if (r.hasChannel && (r.channel < 0 || r.channel > 15)) return false;
    if (r.hasRelease && (r.release < 0 || r.release > 127)) return false;
    if (r.hex && (!r.hexCount || r.hexCount > kMaxSysEx)) return false;
    if (r.hasCurve && r.curve.shape == Shape::Bezier) {
        for (unsigned i = 0; i < 3; ++i) {
            const float x = r.curve.xyw[i];
            if (!isfinite(x)) return false;
        }
    }
    return true;
}
inline double encode14(int raw) { return raw <= 8192 ? raw * (1. / 16384.) : (raw - 8192) * (1. / 16382.) + .5; }
inline int decode14(double x) { return x <= .5 ? static_cast<int>(x * 16384. + .5) : 8192 + static_cast<int>((x - .5) * 16382. + .5); }

// R17-W2 (R14-A): tick edits use the replica's seconds only when the host's own cache confirmed them (or the tempo is fixed);
// a bridge-recomputed map (host cache invalid) is not confirmed by the host.
inline bool secondsSourceConfirmed(const char* source) {
    return source && (!strcmp(source, "tempo_map_replica_host_cache_confirmed") || !strcmp(source, "tempo_map_replica_fixed_tempo"));
}

// The host's 7-bit value -> normalized encoding (15 midiExpectedEncodedValue) and the read's decoding (convert7).
inline double encode7(int v) { return v <= 64 ? v * (1.0 / 128.0) : (v - 64) * (1.0 / 126.0) + 0.5; }
inline int decode7(double norm) { return norm <= 0.5 ? static_cast<int>(norm * 128.0) : static_cast<int>((norm - 0.5) * 126.0 + 0.5) + 64; }
constexpr double kTickNoise = 1e-3;   // stored-tick tolerance: the host's seconds->tick conversion rounds to 1/1000 tick (s2tMap, R14-A)

// Our history label: recognisable, process- and serial-bound (ownership is equality with this text, never a prefix).
inline void label(wchar_t* out, size_t cap, unsigned long pid, unsigned long long serial, size_t rows) {
    if (!cap) return;
    // "Codex16 MIDI edit <pid> <serial> (<rows> rows)"
    wchar_t tmp[96] = {}; size_t o = 0;
    auto put = [&](const wchar_t* t) { while (*t && o + 1 < sizeof(tmp) / sizeof(tmp[0])) tmp[o++] = *t++; };
    auto num = [&](unsigned long long x) { wchar_t d[24]; size_t n = 0; do { d[n++] = static_cast<wchar_t>(L'0' + x % 10); x /= 10; } while (x && n < 24); while (n && o + 1 < sizeof(tmp) / sizeof(tmp[0])) tmp[o++] = d[--n]; };
    put(L"Codex16 MIDI edit "); num(pid); put(L" "); num(serial); put(L" ("); num(rows); put(rows == 1 ? L" row)" : L" rows)");
    size_t i = 0; for (; i + 1 < cap && tmp[i]; ++i) out[i] = tmp[i];
    out[i] = 0;
}

}  // namespace host16_write_core
// R18-A>> automation writes (W6 / W7 / W8): pure logic and the generated profile
#include "host16_automation_write_core.hpp"
#include "host16_automation_write_profile.hpp"
// R18-A<<
