#pragma once
// R18-C (2026-12-22): pure logic of the 16 mixer value writes (no host access): the 15 wire grammar of
// set_mixer_field_raw (mixer-field-cas-core.hpp parse, re-stated so the 15 file and its send bound stay untouched),
// the CAS domains, the automation-write guard and the 15 solo-context token. Offline-tested; NOT host-verified.
#include <io.h>      // _commit / _fileno: the write-ahead journal is made durable before the setter (as 15)
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "host16_mixer_write_profile.hpp"
#include "host16_input_strip_profile.hpp"
#include "host16_mixer_routing_profile.hpp"
#include "host16_plugin_param_core.hpp"   // R18-C pass 2: the plug-in parameter rung's pure logic

namespace host16_mixer_write_core {
namespace mp = host16::mixer_write_profile;

constexpr int kMaxSendSlotIndex = 64;   // grammar sanity only; the bound that counts is the LIVE Sends folder child count

struct Request {
    unsigned pid = 0, serial = 0;
    unsigned long long root = 0, epoch = 0;
    char field[32]{};
    int slot = 0;
    float expected = 0, value = 0;
    int expectedRead = -1;
    unsigned long long expectedSolo = 0;
    const mp::Field* definition = nullptr;
    const mp::Refused* refusedField = nullptr;   // a 15 field that is named but not wired on 16
};

inline bool switchValue(float v) { return v == 0.0f || v == 1.0f; }

// The 15 grammar, byte for byte (canonical re-print must equal the input):
//   set_mixer_field_raw:expected_pid=<u>:expected_root|expected_active_root=<hex>:track_id=<hex>-<u>:field=<name>:send_slot=<d>
//       :expected_raw=<f>:value=<f>[:expected_read=<0|1> (writeEnable only) | :expected_solo=<16 hex> (mute only)]
// Returns nullptr on success, else the 15 refusal ("invalid_mixer_field_raw_request") or a named 16 refusal.
inline const char* parse(const char* op, Request& r) {
    constexpr char prefix[] = "set_mixer_field_raw:";
    if (!op || strlen(op) > 512 || strncmp(op, prefix, sizeof(prefix) - 1)) return "invalid_mixer_field_raw_request";
    const char* scope = op + sizeof(prefix) - 1;
    int scopeEnd = 0, used = 0;
    char rootName[24]{};
    if (sscanf_s(scope, "expected_pid=%u:%23[^=]=%llx:track_id=%llx-%u%n", &r.pid, rootName, static_cast<unsigned>(sizeof(rootName)), &r.root, &r.epoch,
                 &r.serial, &scopeEnd) != 5 || !scopeEnd || !r.pid || !r.root || !r.epoch || !r.serial ||
        (strcmp(rootName, "expected_root") && strcmp(rootName, "expected_active_root"))) return "invalid_mixer_field_raw_request";
    char canonical[160];
    snprintf(canonical, sizeof(canonical), "expected_pid=%u:%s=%llx:track_id=%llx-%u", r.pid, rootName, r.root, r.epoch, r.serial);
    if (static_cast<size_t>(scopeEnd) != strlen(canonical) || strncmp(scope, canonical, static_cast<size_t>(scopeEnd))) return "invalid_mixer_field_raw_request";
    const char* body = scope + scopeEnd;
    if (sscanf_s(body, ":field=%31[^:]:send_slot=%d%n", r.field, static_cast<unsigned>(sizeof(r.field)), &r.slot, &used) != 2 || !used) return "invalid_mixer_field_raw_request";
    snprintf(canonical, sizeof(canonical), ":field=%s:send_slot=%d", r.field, r.slot);
    if (static_cast<size_t>(used) != strlen(canonical) || strncmp(body, canonical, static_cast<size_t>(used))) return "invalid_mixer_field_raw_request";
    r.definition = nullptr; r.refusedField = nullptr;
    for (const auto& f : mp::kFields) if (f.fieldCas && !strcmp(f.name, r.field)) { r.definition = &f; break; }   // 15 fields only
    if (!r.definition) r.definition = host16::input_strip::named(r.field);
    if (!r.definition) {
        for (const auto& f : mp::kFieldsRefused) if (!strcmp(f.id, r.field)) { r.refusedField = &f; return "mixer_field_not_wired_on_16"; }
        return "invalid_mixer_field_raw_request";
    }
    const bool send = r.definition->owner == mp::Owner::Send;
    if (send ? r.slot < 0 || r.slot >= kMaxSendSlotIndex : r.slot != 0) return "invalid_mixer_field_raw_request";
    const char* edit = body + used;
    used = 0;
    if (sscanf_s(edit, ":expected_raw=%f:value=%f%n", &r.expected, &r.value, &used) != 2 || !used || !std::isfinite(r.expected) || !std::isfinite(r.value))
        return "invalid_mixer_field_raw_request";
    const auto kind = r.definition->kind;
    if (kind == mp::Kind::AutomationWrite) {
        const char* read = edit + used;
        constexpr char key[] = ":expected_read=";
        if (strncmp(read, key, sizeof(key) - 1)) return "invalid_mixer_field_raw_request";
        read += sizeof(key) - 1;
        if ((*read != '0' && *read != '1') || read[1]) return "invalid_mixer_field_raw_request";
        r.expectedRead = *read - '0';
        if (r.expected == 1.0f && r.expectedRead != 1) return "invalid_mixer_field_raw_request";
    } else if (edit[used]) {
        const char* suffix = edit + used;
        constexpr char key[] = ":expected_solo=";
        if (strcmp(r.field, "mute") || strncmp(suffix, key, sizeof(key) - 1)) return "invalid_mixer_field_raw_request";
        suffix += sizeof(key) - 1;
        if (strlen(suffix) != 16 || strspn(suffix, "0123456789abcdef") != 16 || sscanf_s(suffix, "%llx", &r.expectedSolo) != 1 || !r.expectedSolo)
            return "invalid_mixer_field_raw_request";
    }
    const bool ok = kind == mp::Kind::Normalized ? r.expected >= 0 && r.expected <= 1 && r.value >= 0 && r.value <= 1
                                                 : switchValue(r.expected) && switchValue(r.value);
    return ok ? nullptr : "invalid_mixer_field_raw_request";
}

inline void key(const Request& r, char (&out)[64]) {
    if (r.definition->owner == mp::Owner::Send) snprintf(out, sizeof(out), r.definition->key, r.slot);
    else snprintf(out, sizeof(out), "%s", r.definition->key);
}
inline bool isAutomationWrite(const Request& r) { return r.definition && r.definition->kind == mp::Kind::AutomationWrite; }
// core15v200 automationGuard: a normal mixer gesture does not turn off the user's W button. While W is on Cubase decides whether it is recorded;
// on writeEnable, W and R must be the expected pair before, and the requested pair after (W on enables R).
inline bool automationGuard(const Request& r, float write, float read, bool after) {
    if (!isAutomationWrite(r)) return true;
    return write == (after ? r.value : r.expected) && read == (after && r.value == 1.0f ? 1.0f : static_cast<float>(r.expectedRead));
}
// Record arm and input monitoring are individual switches. Neither uses
// automation Write as input. Keep the field CAS, identity and depth checks.
// For gestures that may record points a W transition still changes the job.
inline bool inputSwitch313(const mp::Field* def) {
    return def == &mp::kFields[4] || def == &mp::kFields[5];
}
inline bool sameWrite(const Request& r, float before, float now) {
    return isAutomationWrite(r) || inputSwitch313(r.definition) || before == now || (before != before && now != now);
}
inline const char* sendPosition(float v) { return v == 1.0f ? "pre_fader" : v == 0.0f ? "post_fader" : nullptr; }

// 15 SoloContext: serials and both solo switches (solo, soloDefeat) in census order; missing and off differ.
struct SoloContext {
    unsigned long long token = 14695981039346656037ULL;
    void append(unsigned long long v) { token = (token ^ v) * 1099511628211ULL; }
    void addChannel(unsigned serial) { append(serial); }
    void addSwitch(bool available, float v) { append(!available ? 2 : !switchValue(v) ? 3 : v == 1.0f ? 1 : 0); }
    unsigned long long value() const { return token ? token : 1; }
};

// The normalized value exactly as the host getters compute it (single precision, same operation order):
//   Value / MixerSoloValue @16 slot 28 0x3a91640: (int - min) / (max - min), min 0 (0x15c2c40), max 1 (0x15c6b20)
//   VSTVolumeValue @16 slot 28 0x3aac590: max == min ? 0 : (v - min) / (max - min)
inline float boolNormalized(uint32_t flags) { return static_cast<float>(static_cast<int>((flags >> mp::facts::kBoolBit) & 1u) - 0) / static_cast<float>(1 - 0); }
inline float volumeNormalized(float v, float lo, float hi) { return hi == lo ? 0.0f : (v - lo) / (hi - lo); }

// ── pass 2: the other 15 wires of the mixer family (same grammar as 15, canonical re-print where 15 has one) ──
inline const mp::Field* fieldNamed(const char* name) { for (const auto& f : mp::kFields) if (!strcmp(f.name, name)) return &f; return host16::input_strip::named(name); }
struct Scope { unsigned pid = 0, serial = 0; unsigned long long root = 0, epoch = 0; char rootName[24]{}; };
// "expected_pid=<u>:<expected_root|expected_active_root>=<hex>:track_id=<hex>-<u>" at p; advances p; canonical text only
inline bool parseScope(const char*& p, Scope& s, bool anyRootName = true, const char* onlyRootName = nullptr) {
    int end = 0;
    if (sscanf_s(p, "expected_pid=%u:%23[^=]=%llx:track_id=%llx-%u%n", &s.pid, s.rootName, static_cast<unsigned>(sizeof(s.rootName)), &s.root, &s.epoch, &s.serial, &end) != 5 ||
        !end || !s.pid || !s.root || !s.epoch || !s.serial) return false;
    if (onlyRootName ? strcmp(s.rootName, onlyRootName) != 0 : (!anyRootName || (strcmp(s.rootName, "expected_root") && strcmp(s.rootName, "expected_active_root")))) return false;
    char c[160];
    snprintf(c, sizeof(c), "expected_pid=%u:%s=%llx:track_id=%llx-%u", s.pid, s.rootName, s.root, s.epoch, s.serial);
    if (static_cast<size_t>(end) != strlen(c) || strncmp(p, c, static_cast<size_t>(end))) return false;
    p += end; return true;
}
inline bool switchOnly(const mp::Field* f) { return f && f->kind != mp::Kind::Normalized; }
inline bool inDomain(const mp::Field* f, float v) { return std::isfinite(v) && (switchOnly(f) ? switchValue(v) : v >= 0 && v <= 1); }

// set_channel_parameter:<epochHex>-<serial>|<s|r|g>|<payload>:<key>   (15 channel_parameter_write.inc; key last, may hold ':')
// 16 serves the PROFILED keys as a key -> member table (no lookup call: the free-key lookup reaches the feature service
// call at 0x29a211e, out of bounds); mode s (display text) is refused (slot 18 / 17 @0 dispatch not decoded).
struct ChannelParam { unsigned long long epoch = 0; unsigned serial = 0; char mode = 0; float raw = 0; char key[96]{}; const mp::Field* def = nullptr; int slot = 0; };
inline const char* mapKey(const char* key, const mp::Field*& def, int& slot) {
    def = nullptr; slot = 0;
    static const struct { const char* key; const char* field; } plain[] = {
        {"volume", "volume_raw"}, {"mute", "mute"}, {"solo", "solo"}, {"recordEnable", "recordEnable"}, {"monitor", "monitor"},
        {"readEnable", "readEnable"}, {"writeEnable", "writeEnable"}, {"pan", "pan"}, {"panX", "pan"}, {"panner:panX", "pan"}};
    for (const auto& k : plain) if (!strcmp(key, k.key)) { def = fieldNamed(k.field); return def ? nullptr : "parameter_key_not_found_on_16_profile"; }
    if ((def = host16::input_strip::keyed(key)) != nullptr) return nullptr;
    int n = -1, used = 0; char rest[48]{};
    if (sscanf_s(key, "Sends[%d]:%47s%n", &n, rest, static_cast<unsigned>(sizeof(rest)), &used) == 2 && used && !key[used] && n >= 0 && n < kMaxSendSlotIndex) {
        char canon[96]; snprintf(canon, sizeof(canon), "Sends[%d]:%s", n, rest);
        if (strcmp(canon, key)) return "parameter_key_not_found_on_16_profile";
        const char* field = !strcmp(rest, "on") ? "send_on" : !strcmp(rest, "prePost") ? "send_pre" : !strcmp(rest, "volume") ? "send_volume" :
                            !strcmp(rest, "panner:panX") || !strcmp(rest, "pan") ? "send_pan" : nullptr;
        if (!field) return "parameter_key_not_found_on_16_profile";
        def = fieldNamed(field); slot = n; return def ? nullptr : "parameter_key_not_found_on_16_profile";
    }
    return "parameter_key_not_found_on_16_profile";
}
inline const char* parseChannelParameter(const char* op, ChannelParam& c) {
    constexpr char prefix[] = "set_channel_parameter:";
    if (!op || strlen(op) > 400 || strncmp(op, prefix, sizeof(prefix) - 1)) return "invalid_channel_parameter_request";
    const char* p = op + sizeof(prefix) - 1;
    int end = 0;
    if (sscanf_s(p, "%llx-%u|%c|%n", &c.epoch, &c.serial, &c.mode, 1u, &end) != 3 || !end || !c.epoch || !c.serial) return "invalid_channel_parameter_request";
    const char* payload = p + end;
    const char* colon = strchr(payload, ':');
    if (!colon || colon == payload || !colon[1]) return "invalid_channel_parameter_request";
    const size_t keyLen = strlen(colon + 1);
    if (keyLen >= sizeof(c.key)) return "invalid_channel_parameter_request";
    memcpy(c.key, colon + 1, keyLen + 1);
    char text[48]{}; const size_t pn = static_cast<size_t>(colon - payload);
    if (pn >= sizeof(text)) return "invalid_channel_parameter_request";
    memcpy(text, payload, pn);
    if (c.mode == 's') return "display_text_mode_not_wired_on_16(@16 slot 18 0x3a91390 / slot 17 0x3a92400 string<->value @0 dispatch not decoded)";
    if (c.mode == 'g') { if (strcmp(text, "0")) return "invalid_channel_parameter_request"; }
    else if (c.mode == 'r') {
        char* e = nullptr; const double v = strtod(text, &e);
        if (!e || *e || e == text || !std::isfinite(v)) return "invalid_channel_parameter_request";
        c.raw = static_cast<float>(v);
    } else return "invalid_channel_parameter_request";
    if (const char* why = mapKey(c.key, c.def, c.slot)) return why;
    if (c.mode == 'r' && !inDomain(c.def, c.raw)) return "channel_parameter_value_out_of_domain";
    return nullptr;
}

// set_mixer_solo_transition:<scope with expected_active_root>:expected_frame=<hex>:expected_raw=<f>:value=<f>:effect_policy=<policy>
enum class SoloPolicy : uint8_t { None, LinkedSoloAndMute, LinkedMuteOnly };
struct SoloTransition { Scope s; unsigned long long frame = 0; float expected = 0, value = 0; SoloPolicy policy = SoloPolicy::None; char policyText[80]{}; };
inline const char* parseSoloTransition(const char* op, SoloTransition& t) {
    constexpr char prefix[] = "set_mixer_solo_transition:";
    if (!op || strlen(op) > 400 || strncmp(op, prefix, sizeof(prefix) - 1)) return "invalid_explicit_mixer_Solo_transition_request";
    const char* p = op + sizeof(prefix) - 1;
    if (!parseScope(p, t.s, false, "expected_active_root")) return "invalid_explicit_mixer_Solo_transition_request";
    int end = 0;
    if (sscanf_s(p, ":expected_frame=%llx:expected_raw=%f:value=%f:effect_policy=%79s%n", &t.frame, &t.expected, &t.value, t.policyText,
                 static_cast<unsigned>(sizeof(t.policyText)), &end) != 4 || !end || p[end] || !t.frame) return "invalid_explicit_mixer_Solo_transition_request";
    if (!switchValue(t.expected) || !switchValue(t.value)) return "invalid_explicit_mixer_Solo_transition_request";   // equal values: as on 15 (mute-only answers no_change)
    if (!strcmp(t.policyText, "allow_native_linked_solo_and_mute_changes")) t.policy = SoloPolicy::LinkedSoloAndMute;
    else if (!strcmp(t.policyText, "allow_native_linked_mute_changes")) t.policy = SoloPolicy::LinkedMuteOnly;
    else return "unsupported_explicit_Solo_effect_policy_no_setter";
    return nullptr;
}
// The 16 solo frame: per channel (census order) serial, solo, soloDefeat and mute cells; missing and off differ.
struct SoloFrame {
    SoloContext all, others;   // others: every channel except the target (the mute-only policy requires it unchanged in solo)
};

// set_insert_slot_bypass / set_insert_slot_power (15 p0_insert_slots_core.hpp / p0_insert_power_core.hpp)
//   :<scope with expected_root>[:section=Strips]:slot=<d>:expected_cid=<32 hex>:expected_instance=<hex>:expected_<what>=<0|1>:<what>=<0|1>
// inspect_insert_slot_controls:<scope>[:section=Strips]:slot=<d>
struct InsertSwitch { Scope s; bool instrument=false,checkController=false; unsigned long long controller=0,slotToken=0; bool strips = false, power = false, inspect = false; int slot = -1; char cid[33]{}; unsigned long long instance = 0; unsigned expected = 0, value = 0; };
inline const char* parseInsertSwitch(const char* op, InsertSwitch& r) {
    const char* p = nullptr;
    if (!op || strlen(op) > 400) return "invalid_insert_slot_request";
    if (!strncmp(op, "set_insert_slot_bypass:", 23)) p = op + 23;
    else if (!strncmp(op, "set_insert_slot_power:", 22)) { p = op + 22; r.power = true; }
    else if (!strncmp(op, "inspect_insert_slot_controls:", 29)) { p = op + 29; r.inspect = true; }
    else return "invalid_insert_slot_request";
    if (!parseScope(p, r.s, false, "expected_root")) return "invalid_insert_slot_request";
    static constexpr char modSection461[] = ":section=Modulators";
    const bool mod461 = !strncmp(p,modSection461,sizeof(modSection461)-1);
    if (mod461) {
        if (!r.inspect && !r.power) return "modulator_slot_power_only";
        p+=sizeof(modSection461)-1;
    }
    else if (!strncmp(p, ":section=Strips", 15)) { r.strips = true; p += 15; }
    else if (!strncmp(p, ":section=Instrument", 19)) {
        if (!r.inspect && !r.power) return "instrument_power_only";
        r.instrument=true; p+=19;
    }
    int end = 0;
    if (sscanf_s(p, ":slot=%d%n", &r.slot, &end) != 1 || !end || r.slot < 0 || r.slot > 63) return "invalid_insert_slot_request";
    { char c[24]; snprintf(c, sizeof(c), ":slot=%d", r.slot); if (static_cast<size_t>(end) != strlen(c) || strncmp(p, c, static_cast<size_t>(end))) return "invalid_insert_slot_request"; }
    p += end;
    if (mod461) {
        if (r.slot>=::host16_slot_kind::kModulatorSlots) return "modulator_slot_out_of_bounds";
        r.slot+=::host16_slot_kind::kModulatorBase;
    }
    if (r.instrument && r.slot!=0) return "instrument_slot_must_be_zero";
    if (r.inspect) return *p ? "invalid_insert_slot_request" : nullptr;
    const char* what = r.power ? "power" : "bypass";
    char fmt[160];
    snprintf(fmt, sizeof(fmt), ":expected_cid=%%32[0-9A-Fa-f]:expected_instance=%%llx:expected_%s=%%u:%s=%%u%%n", what, what);
    end = 0;
    if (sscanf_s(p, fmt, r.cid, static_cast<unsigned>(sizeof(r.cid)), &r.instance, &r.expected, &r.value, &end) != 4 || !end || strlen(r.cid) != 32 ||
        !r.instance || r.expected > 1 || r.value > 1) return "invalid_insert_slot_request";
    p+=end;
    if (!strncmp(p,":expected_controller=",21)) {
        end=0;
        if (sscanf_s(p,":expected_controller=%16llx%n",&r.controller,&end)!=1 || !end || !r.controller)
            return "invalid_expected_controller";
        char canonical[48];
        snprintf(canonical,sizeof(canonical),":expected_controller=%llx",r.controller);
        if (static_cast<size_t>(end)!=strlen(canonical) || strncmp(canonical,p,end)) return "invalid_expected_controller";
        r.checkController=true;
        p+=end;
    }
    if (*p) {
        end=0;
        if (sscanf_s(p,":expected_slot_token=%16llx%n",&r.slotToken,&end)!=1 || !end || p[end] || !r.slotToken)
            return "invalid_expected_slot_token";
        char canonical[48];
        snprintf(canonical,sizeof(canonical),":expected_slot_token=%llx",r.slotToken);
        if (static_cast<size_t>(end)!=strlen(canonical) || strncmp(canonical,p,end)) return "invalid_expected_slot_token";
        p+=end;
    }
    if (r.instrument && (!r.checkController || !r.slotToken)) return "instrument_slot_and_controller_tokens_required";
    if (mod461 && (!r.checkController || !r.slotToken))
        return "modulator_slot_and_controller_tokens_required";
    return nullptr;
}

// undo_mixconsole_step / redo_mixconsole_step / inspect_mixconsole_history :expected_pid=<u>:expected_root=<hex>[:track_id=..:slot=..:expect_cid=..]
struct MixHistoryRequest { unsigned pid = 0; unsigned long long root = 0; bool undo = false, redo = false, inspect = false, slotClause = false; unsigned long long epoch = 0; unsigned serial = 0; int slot = -1; char cid[33] = {}; };
inline const char* parseMixHistory(const char* op, MixHistoryRequest& r) {
    const char* p = nullptr;
    if (!op || strlen(op) > 300) return "invalid_mixconsole_history_request";
    if (!strncmp(op, "undo_mixconsole_step:", 21)) { p = op + 21; r.undo = true; }
    else if (!strncmp(op, "redo_mixconsole_step:", 21)) { p = op + 21; r.redo = true; }
    else if (!strncmp(op, "inspect_mixconsole_history:", 27)) { p = op + 27; r.inspect = true; }
    else return "invalid_mixconsole_history_request";
    int end = 0;
    if (sscanf_s(p, "expected_pid=%u:expected_root=%llx%n", &r.pid, &r.root, &end) != 2 || !end || !r.pid || !r.root) return "invalid_mixconsole_history_request";
    char c[80]; snprintf(c, sizeof(c), "expected_pid=%u:expected_root=%llx", r.pid, r.root);
    if (static_cast<size_t>(end) != strlen(c) || strncmp(p, c, static_cast<size_t>(end))) return "invalid_mixconsole_history_request";
    p += end;
    if (*p) {
        end = 0;   // 15 parseVerify: the slot whose plug-in the step puts back
        if (r.inspect || sscanf_s(p, ":track_id=%llx-%u:slot=%d:expect_cid=%32[0-9a-fA-F]%n", &r.epoch, &r.serial, &r.slot, r.cid, static_cast<unsigned>(sizeof(r.cid)), &end) != 4 ||
            !end || p[end] || r.slot < 0 || r.slot > 15 || strlen(r.cid) != 32 || strspn(r.cid, "0") == 32) return "invalid_mixconsole_history_request";
        r.slotClause = true;
    }
    return nullptr;
}

// set_mixer_volume_db:<scope with expected_active_root>:expected_raw=<f>:db=<f>[:send_slot=<d>]
// frame_raw=<channel-frame>,<control-read> is only for a sampled absolute channel adjustment.
struct VolumeDb { Scope s; float expected = 0; double db = 0; int slot = -1; bool sampled=false; float cell=0; };
inline const char* parseVolumeDb(const char* op, VolumeDb& v) {
    constexpr char prefix[] = "set_mixer_volume_db:";
    if (!op || strlen(op) > 300 || strncmp(op, prefix, sizeof(prefix) - 1)) return "invalid_mixer_volume_db_request";
    const char* p = op + sizeof(prefix) - 1;
    if (!parseScope(p, v.s, false, "expected_active_root")) return "invalid_mixer_volume_db_request";
    int end = 0;
    v.sampled=!strncmp(p,":frame_raw=",11);
    if (v.sampled) {
        if (v.slot>=0 || sscanf_s(p,":frame_raw=%f,%f:db=%lf%n",&v.expected,&v.cell,&v.db,&end)!=3 ||
            !end || p[end] || !std::isfinite(v.cell) || v.cell<0 || v.cell>1) return "invalid_mixer_volume_db_request";
    } else if (sscanf_s(p, ":expected_raw=%f:db=%lf%n", &v.expected, &v.db, &end) != 2 || !end) return "invalid_mixer_volume_db_request";
    p += end;
    if (*p) { end = 0; if (sscanf_s(p, ":send_slot=%d%n", &v.slot, &end) != 1 || !end || p[end] || v.slot < 0 || v.slot >= kMaxSendSlotIndex) return "invalid_mixer_volume_db_request"; }
    if (!std::isfinite(v.expected) || v.expected < 0 || v.expected > 1 || !std::isfinite(v.db) || v.db < -60.0 || v.db > 6.0) return "invalid_mixer_volume_db_request";
    return nullptr;
}
// The inverse of the replicated fader curve (R16-D2 faderGain, monotone non-decreasing in n): the f32 normalized value
// whose dB (20*log10(gain)) is nearest the request. Bisection on double, then the nearest float and a +-64 ulp scan
// (A: 13202 requests over [-60, 6] at 0.01 dB). false when the nearest is more than 0.005 dB away.
inline bool invertDb(double db, double (*gain)(double), double (*log10fn)(double), float& out, double& achieved) {
    if (!gain || !log10fn || !std::isfinite(db)) return false;
    auto dbOf = [&](double n) { const double g = gain(n); return g > 0 ? 20.0 * log10fn(g) : -HUGE_VAL; };
    double lo = 0.0, hi = 1.0;
    if (dbOf(hi) < db - 0.005 || dbOf(lo) > db + 0.005) return false;
    for (int i = 0; i < 80; ++i) { const double mid = 0.5 * (lo + hi); if (dbOf(mid) < db) lo = mid; else hi = mid; }
    float best = static_cast<float>(hi); double bestErr = HUGE_VAL;
    float f = static_cast<float>(hi);
    for (int i = 0; i < 64 && f > 0.0f; ++i) f = std::nextafter(f, 0.0f);
    for (int i = 0; i <= 128 && f <= 1.0f; ++i, f = std::nextafter(f, 2.0f)) {
        const double err = std::fabs(dbOf(f) - db);
        if (err < bestErr) { bestErr = err; best = f; }
    }
    if (!(bestErr <= 0.005)) return false;
    out = best; achieved = dbOf(best); return true;
}

// The field rows the readback indexes directly (generated order; a regenerated profile that moves them fails here).
static_assert(mp::kFields[1].absentBit == mp::kAbsentSolo && mp::kFields[1].offset == 0x8c0 && mp::kFields[1].valueClass == mp::kClassSolo, "solo row");
static_assert(mp::kFields[4].offset == 0x7b0 && mp::kFields[5].offset == 0x840, "recordEnable / monitor rows");
static_assert(mp::kFields[6].offset == 0x118 && mp::kFields[7].offset == 0xd8 && mp::kFields[7].kind == mp::Kind::AutomationWrite, "readEnable / writeEnable rows");

}  // namespace host16_mixer_write_core
