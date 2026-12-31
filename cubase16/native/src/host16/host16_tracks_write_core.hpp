#pragma once
// R18-B (2026-12-22): the pure part of the 16 tracks / arrangement writes (no host access, no Windows call): the 15
// request grammar of rename_track_by_ref and its controls, the UTF-8 hex name (15 tnHexName rules), our history label,
// the coverage tables (wired / refused 15 op ids with the live observation that settles each, the read gaps with
// per-field confirmed flags). Used by host16/host16_tracks_write.inc; unit-tested offline. NOT host-verified.
#include <stdint.h>
#include <string.h>
#include <stdio.h>

namespace host16_tracks_write_core {

// ── the 15 scope prefix: expected_pid=<pid>:expected_root=<hex> (canonical: no leading zeros, lower-case hex) ──
inline bool parseScope(const char*& wire, unsigned& pid, unsigned long long& root) {
    pid = 0; root = 0;
    if (!wire || strlen(wire) >= 4096) return false;
    for (const char* p = wire; *p; ++p) if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') return false;
    int used = 0;
    if (sscanf_s(wire, "expected_pid=%u:expected_root=%llx%n", &pid, &root, &used) != 2 || !used || wire[used] != ':' || !pid || !root) return false;
    char canonical[72] = {};
    if (snprintf(canonical, sizeof(canonical), "expected_pid=%u:expected_root=%llx", pid, root) != used || memcmp(wire, canonical, static_cast<size_t>(used))) return false;
    wire += used + 1;
    return *wire != 0;
}

// ── UTF-8 hex -> UTF-16 (the 15 tnHexName rules: even length 2..2040, lower-case hex, no NUL byte, valid UTF-8,
//    1..255 UTF-16 units, no control character (< 32 or 127)); strict decoder: no overlong, no surrogate, <= U+10FFFF ──
inline bool hexName(const char* s, size_t n, wchar_t* out /* [256] */) {
    if (!n || n > 2040 || (n & 1)) return false;
    unsigned char bytes[1020] = {}; const size_t nb = n / 2;
    for (size_t i = 0; i < n; i += 2) {
        auto d = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
        const int a = d(s[i]), b = d(s[i + 1]);
        if (a < 0 || b < 0) return false;
        bytes[i / 2] = static_cast<unsigned char>(a << 4 | b);
        if (!bytes[i / 2]) return false;
    }
    size_t o = 0;
    for (size_t i = 0; i < nb;) {
        const unsigned c = bytes[i]; unsigned cp = 0; size_t k = 0;
        if (c < 0x80) { cp = c; k = 1; }
        else if (c >= 0xc2 && c <= 0xdf) { cp = c & 0x1f; k = 2; }
        else if (c >= 0xe0 && c <= 0xef) { cp = c & 0x0f; k = 3; }
        else if (c >= 0xf0 && c <= 0xf4) { cp = c & 0x07; k = 4; }
        else return false;
        if (i + k > nb) return false;
        for (size_t j = 1; j < k; ++j) { if ((bytes[i + j] & 0xc0) != 0x80) return false; cp = cp << 6 | (bytes[i + j] & 0x3f); }
        if ((k == 3 && cp < 0x800) || (k == 4 && cp < 0x10000) || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return false;
        if (cp < 32 || cp == 127) return false;
        if (cp >= 0x10000) {
            if (o + 2 > 255) return false;
            cp -= 0x10000; out[o++] = static_cast<wchar_t>(0xd800 + (cp >> 10)); out[o++] = static_cast<wchar_t>(0xdc00 + (cp & 0x3ff));
        } else {
            if (o + 1 > 255) return false;
            out[o++] = static_cast<wchar_t>(cp);
        }
        i += k;
    }
    out[o] = 0;
    return o >= 1;
}

// rename_track_by_ref:expected_pid=<pid>:expected_root=<hex>:track_ref=<hex>:new_name_utf8_hex=<hex> (15 p0_track_rename::parse)
struct RenameRequest { unsigned pid = 0; unsigned long long root = 0, track = 0; wchar_t name[256] = {}, ifName[256] = {}; };
inline bool parseRename(const char* wire, RenameRequest& r) {
    if (!parseScope(wire, r.pid, r.root)) return false;
    unsigned long long target = 0; int used = 0;
    if (sscanf_s(wire, "track_ref=%llx:new_name_utf8_hex=%n", &target, &used) != 1 || !used || !target) return false;
    char canonical[80] = {};
    if (snprintf(canonical, sizeof(canonical), "track_ref=%llx:new_name_utf8_hex=", target) != used || memcmp(wire, canonical, static_cast<size_t>(used))) return false;
    const char* start=wire+used;
    constexpr char match[]=":if_name_utf8_hex=";
    const char* limit=strstr(start,match);
    r.ifName[0]=0;
    if(limit) {
        const char* value=limit+sizeof(match)-1;
        if(!hexName(value,strlen(value),r.ifName)) return false;
    }
    if (!hexName(start, limit ? static_cast<size_t>(limit-start):strlen(start), r.name)) return false;
    r.track = target;
    return true;
}
// retain_ / undo_ / acknowledge_unverified_track_rename_by_ref:<scope>:mutation_request_id=<n>[:acknowledge_unknown_effect=1]
inline bool parseControl(const char* wire, unsigned& pid, unsigned long long& root, unsigned long long& mutation, bool acknowledge) {
    mutation = 0;
    if (!parseScope(wire, pid, root) || sscanf_s(wire, "mutation_request_id=%llu", &mutation) != 1 || !mutation) return false;
    char canonical[96] = {};
    snprintf(canonical, sizeof(canonical), "mutation_request_id=%llu%s", mutation, acknowledge ? ":acknowledge_unknown_effect=1" : "");
    return !strcmp(wire, canonical);
}

// our history label (ownership = exact equality; the 15 text was "Codex track rename by ref <pid> <request>")
inline void renameLabel(wchar_t* out, size_t cap, unsigned long pid, unsigned long long serial) {
    if (!cap) return;
    wchar_t tmp[96] = {}; size_t o = 0;
    auto put = [&](const wchar_t* t) { while (*t && o + 1 < sizeof(tmp) / sizeof(tmp[0])) tmp[o++] = *t++; };
    auto num = [&](unsigned long long x) { wchar_t d[24]; size_t n = 0; do { d[n++] = static_cast<wchar_t>(L'0' + x % 10); x /= 10; } while (x && n < 24); while (n && o + 1 < sizeof(tmp) / sizeof(tmp[0])) tmp[o++] = d[--n]; };
    put(L"Codex16 track rename by ref "); num(pid); put(L" "); num(serial);
    size_t i = 0; for (; i + 1 < cap && tmp[i]; ++i) out[i] = tmp[i];
    out[i] = 0;
}

// ── coverage: the 15 op ids of this group on 16 ──
enum class Wiring : uint8_t { Wired, Refused };
struct OpRow { const char* op; const char* family; Wiring wiring; unsigned rung; const char* reason; const char* resolver; };
// wired (rung 9 / 10) and refused (named reason + the live observation that would settle it)
static constexpr OpRow kOps[] = {   // R19-I: the ids of a family (arrange, structure, transport) live in its own table only
    {"rename_track_by_ref", "rename", Wiring::Wired, 9, nullptr, "readback + history + modified + Undo on a sandbox copy"},
    {"retain_track_rename_by_ref", "rename", Wiring::Wired, 9, nullptr, nullptr},
    {"undo_track_rename_by_ref", "rename", Wiring::Wired, 9, nullptr, nullptr},
    {"acknowledge_unverified_track_rename_by_ref", "rename", Wiring::Wired, 9, nullptr, nullptr},
    {"execute_16_command(AddTrack|Chord)", "add_track", Wiring::Wired, 10, nullptr, "no dialog on 16, one MChordTrackEvent, one history entry"},
    {"undo_16_track_command", "add_track", Wiring::Wired, 10, nullptr, nullptr},
    {"rename_root_track", "rename", Wiring::Refused, 0, "use_rename_track_by_ref_on_16(the_15_root_identity_census_is_not_kept)", "none needed: rename_track_by_ref covers root tracks by event_ref"},
    {"set_project_track_color", "colour", Wiring::Refused, 0, "palette_object_identity_and_edit_ownership_unconfirmed_on_16", "verify the existing UColorSet vtable and entry lookup, owned command and rollback; the 797-permille folder macro cannot be used"},
    {"duplicate_audio_event", "audio_event", Wiring::Refused, 0, "audio_event_copy_route_not_found_on_16", "audioevent duplicate helpers re-pinned on 16"},
    {"edit_audio_event_fades", "audio_event", Wiring::Refused, 0, "fade_objects_not_reached_by_a_validated_chain(read_gap)", "the 15 fade getters aligned on 16 + one fade by hand read back"},
};
constexpr size_t kOpCount = sizeof(kOps) / sizeof(kOps[0]);
// a row names a real 15 wire op id unless it carries a "(" (coverage-only rows: a command or a sub-capability)
inline bool isWireOp(const char* op) { return !strchr(op, '('); }
inline const OpRow* refusedOp(const char* op, size_t n) {
    for (const auto& r : kOps) if (r.wiring == Wiring::Refused && isWireOp(r.op) && strlen(r.op) == n && !memcmp(r.op, op, n)) return &r;
    return nullptr;
}
// the read gaps of this group on 16 (every flag false until the named observation is made)
struct ReadGap { const char* field; bool confirmed; const char* reason; const char* resolver; };
static constexpr ReadGap kReadGaps[] = {
    {"project_name", false, "project_name_getter_is_not_a_memory_chain", "the MRoot name getter decoded to a memory chain, compared with the window title on a sandbox"},
    {"audio_event_names", false, "audio_event_name_getter_not_a_memory_chain", "the audio event slot-55 name source decoded (clip vs event description)"},
    {"automation_track_names", false, "automation_track_name_getter_not_a_memory_chain", "the MAutomationTrackEvent name getter decoded"},
    {"audio_event_fades", false, "fade_objects_not_reached_by_a_validated_chain", "the 15 fade getters aligned on 16 + one fade by hand"},
    {"audio_part_inner_events", false, "MAudioPart_event_list_not_walked", "MAudioPartEvent +0x58 -> MAudioPart first / last, owner = the part"},
    {"nested_folder_list_layout", false, "folder_MTrackList_layout_taken_from_the_root_list", "each folder's +0x58 list and child owner on a sandbox with nested folders"},
    {"ruler_leaf_rule", false, "ruler_container_null_rule_inferred", "ruler +0x58 null or an empty list"},
};
constexpr size_t kReadGapCount = sizeof(kReadGaps) / sizeof(kReadGaps[0]);

}  // namespace host16_tracks_write_core
