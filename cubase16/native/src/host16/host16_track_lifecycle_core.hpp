#pragma once
// fable-tracks (2026-12-23): requests of create_tracks, undo_created_tracks, preview_remove_tracks_any and remove_tracks_any.
// Pure: no host access. The plan / readback logic is 15's own headers (unified-track-create-kind.hpp,
// unified-track-create-observer.hpp, track-remove-any-core.hpp), included, not copied. The parsers live in 15 in functions
// that also touch the host, so they are carried over here line for line: same grammar, same error texts, same order.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>
#include "../bridge-collection-ceiling.hpp"
#include "../unified-track-create-kind.hpp"
#include "../unified-track-create-observer.hpp"
#include "../track-remove-any-core.hpp"
namespace host16_track_lifecycle {
#pragma warning(push)
#pragma warning(disable : 4996)   // sscanf as in 15
// 15 unified-track-create-operation.inc unifiedTrackHexDecode
inline bool hexDecode(const char* in, char* out, size_t capacity) {
    const size_t n = strlen(in);
    if (!n || (n & 1) || n / 2 >= capacity) return false;
    auto nib = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    for (size_t i = 0; i < n / 2; ++i) {
        const int a = nib(in[2 * i]), b = nib(in[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        out[i] = static_cast<char>((a << 4) | b);
        if (!out[i]) return false;
    }
    out[n / 2] = 0; return true;
}
// Keep the shared 15 kind table intact. D156 track_factory_create uses this exact native type.
static constexpr UnifiedTrackKind kSamplerKind16{"sampler", "Sampler"};
static constexpr UnifiedTrackKind kDrumKind16{"drum", "Drum"};
static constexpr UnifiedTrackKind kArranger392{"arranger", "arranger"};
static constexpr UnifiedTrackKind kChord392{"chord", "chord"};
static inline const UnifiedTrackKind* createKind16(const char* kind) {
    if (!strcmp(kind, kArranger392.kind)) return &kArranger392;
    if (!strcmp(kind, kChord392.kind)) return &kChord392;
    if (!strcmp(kind, kDrumKind16.kind)) return &kDrumKind16;
    return !strcmp(kind, kSamplerKind16.kind) ? &kSamplerKind16 : unifiedTrackKind(kind);
}
struct CreateRequest {
    unsigned pid = 0, count = 0; unsigned long long root = 0; std::string kind; bool mixed = false, color = false, speaker = false, output = false;
    std::vector<std::string> kinds;      // per item, also for one kind
    std::vector<std::wstring> names;
    int speakerId = -1, colorIndex = -1; unsigned long long speakerToken = 0, paletteToken = 0;
    std::vector<int> speakers;           // per item: registered arrangement id, -1 = the host's default
    bool anySettings() const { return speaker || output; }
};
// 15 unifiedCreateTracks: the channel settings suffix. nullptr = none or canonical; base = the request without it.
inline const char* parseSettings(const std::string& original, std::string& base, CreateRequest& r) {
    base = original;
    const size_t offset = original.find(":speaker_id=");
    if (offset == std::string::npos) return nullptr;
    char token[17]{}, tree[17]{}, path[64]{}, placement[24]{}; unsigned long long epoch = 0; int used = 0, speaker = -1, output = 0; unsigned serial = 0;
    if (sscanf(original.c_str() + offset, ":speaker_id=%d:speaker_token=%16[0-9a-f]:output_anchor=%llx-%u:output_id=%d:output_tree=%16[0-9a-f]:output_path=%63[0-9.a-z]:placement=%23[a-z_]%n",
               &speaker, token, &epoch, &serial, &output, tree, path, placement, &used) != 8 || original[offset + used] || strlen(token) != 16 || strlen(tree) != 16)
        return "canonical_shared_channel_settings_suffix_required";
    r.speakerId = speaker; r.speaker = speaker >= 0; r.output = serial != 0;
    const unsigned long long speakerToken = r.speakerToken = strtoull(token, nullptr, 16), outputTree = strtoull(tree, nullptr, 16);
    if (r.output) {
        const std::string q = path; size_t at = 0, parts = 0;
        while (at < q.size()) {
            size_t stop = q.find('.', at); if (stop == std::string::npos) stop = q.size();
            const std::string part = q.substr(at, stop - at); const int value = atoi(part.c_str());
            if (part.empty() || std::to_string(value) != part || value > 1023 || parts >= 5) return "canonical_output_option_path_required";
            ++parts; at = stop + 1;
        }
        if (!epoch || !parts) return "formal_output_choice_required";
    }
    if ((!r.speaker && (speaker != -1 || speakerToken)) || (!r.output && (epoch || output || outputTree || strcmp(path, "none"))) || strcmp(placement, "native_default") || !r.anySettings())
        return "explicit_settings_or_native_default_sentinels_required";
    char canonical[400];
    snprintf(canonical, sizeof(canonical), ":speaker_id=%d:speaker_token=%016llx:output_anchor=%llx-%u:output_id=%d:output_tree=%016llx:output_path=%s:placement=%s", speaker, speakerToken, epoch, serial, output, outputTree, path, placement);
    if (original.substr(offset) != canonical) return "noncanonical_channel_settings";
    base = original.substr(0, offset); return nullptr;
}
// 16 only: a mixed request may carry a speaker choice per item, ":item_speakers=<id|x>,..:speaker_token=<16 hex>" at its end. 15's tool
// reaches the same with several requests in one transaction, which 16 does not have. Takes the suffix off; the rest is 15's grammar.
inline const char* parseItemSpeakers(std::string& s, CreateRequest& r) {
    const size_t at = s.find(":item_speakers="); if (at == std::string::npos) return nullptr;
    const size_t list = at + 15, end = s.find(":speaker_token=", list); static const char kWhy[] = "canonical_item_speakers_and_token_required";
    if (end == std::string::npos || s.size() != end + 31 || s.find_first_not_of("0123456789abcdef", end + 15) != std::string::npos) return kWhy;
    for (size_t i = list; i <= end;) {
        size_t stop = s.find(',', i); if (stop == std::string::npos || stop > end) stop = end;
        const std::string part = s.substr(i, stop - i); const int value = part == "x" ? -1 : atoi(part.c_str());
        if (part != "x" && (value < 0 || std::to_string(value) != part)) return kWhy;
        r.speakers.push_back(value); r.speaker = r.speaker || value >= 0; i = stop + 1;
    }
    r.speakerToken = strtoull(s.c_str() + end + 15, nullptr, 16);
    if (!r.speaker) return kWhy;
    s.resize(at); return nullptr;
}
// 15 unifiedCreateTracks, up to its first look at the host. nullptr = parsed. Looser than 15's one request, equal to 15's tool: Marker tracks
// may stand in a mixed request and may be more than one (15 sends one request per Marker track inside one transaction).
inline const char* parseCreate(const char* wire, CreateRequest& r) {
    r = CreateRequest{};
    if (!wire || strlen(wire) >= bridge_ceiling::kWireBytes) return "bounded_channel_creation_request_required";
    std::string base; if (const char* e = parseSettings(wire, base, r)) return e;
    if (const char* e = parseItemSpeakers(base, r)) return e;
    const char* op = base.c_str();
    static const char kTail[] = ":configuration=native_default:output=native_default:parent=project_root";
    char kind[24]{}; int head = 0;
    const char* nameAt = strstr(op, ":name_hex="); const char* tailAt = nameAt ? strstr(nameAt, kTail) : nullptr; const char* kindsAt = nullptr; std::string kindList;
    if (nameAt && !strncmp(op, "create_tracks:", 14)) { const char* k = strstr(op, ":kinds="); if (k && k < nameAt) { kindList.assign(k + 7, nameAt); kindsAt = k; } }
    if (!nameAt || !tailAt || sscanf(op, "create_tracks:expected_pid=%u:expected_root=%llx:kind=%23[^:]:count=%u%n", &r.pid, &r.root, kind, &r.count, &head) != 4 ||
        op + head != (kindsAt ? kindsAt : nameAt) || !r.pid || !r.root || r.count < 1 || r.count > static_cast<unsigned>(bridge_ceiling::kMixerChannels))
        return "one_to_" BRIDGE_CEILING_CHANNELS_TEXT "_same_kind_explicit_names_native_default_project_root_required";
    const std::string hex(nameAt + 10, tailAt);
    if (hex.empty() || hex.find(':') != std::string::npos) return "explicit_name_hex_list_required";
    const char* rest = tailAt + sizeof(kTail) - 1;
    int colorIndex = -1, consumed = 0; char palette[17]{}; r.color = *rest != 0; r.kind = kind;
    if (r.color && (sscanf(rest, ":color_index=%d:palette_token=%16[0-9a-f]%n", &colorIndex, palette, &consumed) != 2 || strlen(palette) != 16 || rest[consumed] || colorIndex < 0 || colorIndex > 511))
        return "canonical_explicit_palette_index_token_required";
    char text[200]; snprintf(text, sizeof(text), "create_tracks:expected_pid=%u:expected_root=%llx:kind=%s:count=%u", r.pid, r.root, kind, r.count);
    std::string canonical = text; if (kindsAt) canonical += ":kinds=" + kindList;
    canonical += ":name_hex=" + hex + kTail;
    if (r.color) { snprintf(text, sizeof(text), ":color_index=%d:palette_token=%s", colorIndex, palette); canonical += text; }
    if (canonical != base) return "noncanonical_create_tracks_request";
    if (r.color) { r.colorIndex = colorIndex; r.paletteToken = strtoull(palette, nullptr, 16); }
    r.mixed = r.kind == "mixed";
    if (r.mixed != (kindsAt != nullptr)) return "kinds_list_only_with_kind_mixed_and_required_for_it";
    if (r.mixed) {
        for (size_t at = 0; at <= kindList.size();) {
            const size_t next = kindList.find(',', at); const std::string k = kindList.substr(at, next == std::string::npos ? std::string::npos : next - at);
            if (k.empty() || !createKind16(k.c_str())) return "mixed_kind_entry_unsupported_or_empty";
            r.kinds.push_back(k); if (next == std::string::npos) break; at = next + 1;
        }
        if (r.kinds.size() != r.count) return "mixed_kinds_count_mismatch";
        if (r.color) return "mixed_kinds_with_color_not_supported_create_per_kind_or_color_after";
    } else if (!createKind16(kind)) return "unsupported_unified_track_kind";
    std::string list = hex; char* context = nullptr;
    for (char* part = strtok_s(&list[0], ",", &context); part; part = strtok_s(nullptr, ",", &context)) {
        char utf8[1024]{}; wchar_t name[128]{};
        if (!hexDecode(part, utf8, sizeof(utf8)) || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, name, 128) || !name[0]) return "valid_one_to127_UTF16_names_required";
        for (const wchar_t* c = name; *c; ++c) if (*c < 32) return "control_character_in_track_name";
        r.names.emplace_back(name);
    }
    if (r.names.size() != r.count || hex.find(",,") != std::string::npos || hex.front() == ',' || hex.back() == ',') return "explicit_count_names_mismatch";
    if (r.kind == "marker" && (r.color || r.anySettings())) return "marker_track_creation_requires_count1_native_defaults_no_factory";
    if (r.mixed ? r.speakerId >= 0 || r.output : !r.speakers.empty()) return "mixed_kinds_take_native_default_channel_settings_only";
    if (r.mixed && r.speaker) {
        if (r.speakers.size() != r.count) return "mixed_kinds_count_mismatch";
        for (size_t i = 0; i < r.count; ++i) if (r.speakers[i] >= 0 && r.kinds[i] != "audio" && r.kinds[i] != "group" && r.kinds[i] != "fx") return "explicit_channel_settings_only_Audio_Group_FX_no_factory";
    } else if (r.anySettings()) {
        const bool audio = r.kind == "audio";
        if (audio && (!r.speaker || r.output)) return "audio_only_accepts_registered_speaker_setting_no_factory";
        if (!audio && r.kind != "group" && r.kind != "fx") return "explicit_channel_settings_only_Audio_Group_FX_no_factory";
    }
    if (!r.mixed) { r.kinds.assign(r.count, r.kind); r.speakers.assign(r.count, r.speakerId); }
    if (r.speakers.empty()) r.speakers.assign(r.count, -1);
    return nullptr;
}
// 15 track_factory_undo.inc bridgeLabelShapeOk
inline bool labelShapeOk(const wchar_t* label) {
    static const wchar_t kPrefix[] = L"Codex ", kSuffix[] = L" track creation proof ";
    const size_t length = wcslen(label), prefix = wcslen(kPrefix), suffix = wcslen(kSuffix);
    if (length < 16 || length > 255 || length <= prefix + suffix || wcsncmp(label, kPrefix, prefix)) return false;
    const wchar_t* found = wcsstr(label + prefix, kSuffix); if (!found) return false;
    const size_t kind = static_cast<size_t>(found - (label + prefix)); if (!kind || kind > 8) return false;
    for (size_t i = 0; i < kind; ++i) if (label[prefix + i] < L'a' || label[prefix + i] > L'z') return false;
    return true;
}
struct UndoRequest { unsigned pid = 0; unsigned long long root = 0; wchar_t label[512] = {}; };
// 15 unifiedUndoCreatedTracks
inline const char* parseUndo(const char* op, UndoRequest& r) {
    r = UndoRequest{}; char hex[1024]{}; int n = 0;
    if (!op || strlen(op) > 1300 || sscanf(op, "undo_created_tracks:expected_pid=%u:expected_root=%llx:undo_label_hex=%1023s%n", &r.pid, &r.root, hex, &n) != 3 || op[n] || !r.pid || !r.root)
        return "explicit_creation_PID_root_exact_returned_label_required";
    char canonical[1300]; snprintf(canonical, sizeof(canonical), "undo_created_tracks:expected_pid=%u:expected_root=%llx:undo_label_hex=%s", r.pid, r.root, hex);
    if (strcmp(op, canonical)) return "noncanonical_creation_undo_request";
    char label[512]{}; if (!hexDecode(hex, label, sizeof(label))) return "valid_returned_creation_label_hex_required";
    for (size_t i = 0; label[i]; ++i) {
        const unsigned char c = static_cast<unsigned char>(label[i]);
        if (c < 32 || c > 126) return "only_actual_ASCII_creation_label_supported";
        r.label[i] = c;
    }
    return labelShapeOk(r.label) ? nullptr : "label_does_not_have_this_bridge's_shape";
}
// Private failure cleanup names one Audio channel, or one Synth channel and its expected instance.
// No user option and no relaxation of the ordinary content policy.
struct TemporaryInstrument {
    unsigned long long epoch = 0, node = 0, controller = 0;
    unsigned serial = 0;
    char cid[33]{};
    std::string wire;
    bool audio = false;
    unsigned long long mixRequest = 0;
};
inline bool parseTemporaryInstrument(const std::string& value, TemporaryInstrument& x) {
    int n = 0;
    if (value.size() > 94 || sscanf(value.c_str(), "%16llx-%10u.%16llx.%16llx.%32[0-9A-F]%n",
        &x.epoch, &x.serial, &x.node, &x.controller, x.cid, &n) != 5 ||
        static_cast<size_t>(n) != value.size() || !x.epoch || !x.serial) return false;
    char canonical[96];
    snprintf(canonical, sizeof(canonical), "%llx-%u.%llx.%llx.%s", x.epoch, x.serial, x.node, x.controller, x.cid);
    if (value != canonical) return false;
    if (!x.node || !x.controller) {
        if (x.node || x.controller || strcmp(x.cid, "0")) return false;
    } else if (strlen(x.cid) != 32 || strspn(x.cid, "0") == 32) return false;
    x.wire = value;
    return true;
}
struct RemoveRequest {
    TemporaryInstrument cleanup;
    unsigned pid = 0; unsigned long long root = 0, hwnd = 0, token = 0; std::vector<uintptr_t> selected;
    track_remove_any_core::Policy policy = track_remove_any_core::Policy::RefuseContents;
};
inline const char* policyName(track_remove_any_core::Policy p) {
    using P = track_remove_any_core::Policy;
    return p == P::IncludeFolderContents ? "include_folder_contents" : p == P::IncludeContents ? "include_contents" : "refuse_contents";
}
// 15 track-remove-operation.inc:53 + track-folder-operation.inc:9. Two differences: hwnd=0 says "no window named" (nothing on this
// route goes through a window; 15 needs it for its selection and command receiver), and the targets are bounded by the wire only: 15's 64 per
// request is no limit of its tool, which sends as many requests as it needs.
inline bool parseRemove(const char* args, RemoveRequest& r, bool apply) {
    using P = track_remove_any_core::Policy;
    r = RemoveRequest{}; if (!args || strlen(args) >= bridge_ceiling::kWireBytes) return false;
    std::string s = args; bool policy = false;
    auto cut = [&](const std::string& tail) { if (s.size() <= tail.size() || s.compare(s.size() - tail.size(), tail.size(), tail)) return false; s.resize(s.size() - tail.size()); return true; };
    for (P p : {P::IncludeFolderContents, P::IncludeContents, P::RefuseContents}) if (!policy && cut(std::string(":content_policy=") + policyName(p))) { policy = true; r.policy = p; }
    if (!policy || !cut(":side_effect_policy=keep_native_behavior")) return false;
    // An audio witness is just the current channel handle. Use the tested
    // canonical epoch/serial parser, but never admit a Synth binding here.
    static constexpr char audioGuard[] = ":cleanup_audio=";
    static constexpr char guard[] = ":cleanup_instrument=";
    const size_t audioAt = s.find(audioGuard);
    if (audioAt != std::string::npos) {
        const auto owner = s.substr(audioAt + sizeof(audioGuard) - 1);
        const auto at = owner.find('@');
        if (r.policy != P::RefuseContents || s.find(guard) != std::string::npos ||
            !parseTemporaryInstrument(owner.substr(0, at) + ".0.0.0", r.cleanup)) return false;
        if (at != std::string::npos) {
            // The full owner@request string is part of the existing removal plan token.
            const auto id = owner.substr(at + 1);
            if (id.empty() || id.size() > 20 || id.find_first_not_of("0123456789") != std::string::npos) return false;
            r.cleanup.mixRequest = strtoull(id.c_str(), nullptr, 10);
            if (!r.cleanup.mixRequest || id != std::to_string(r.cleanup.mixRequest)) return false;
        }
        r.cleanup.audio = true;
        r.cleanup.wire = owner;
        s.resize(audioAt);
    }
    const size_t guardAt = s.find(guard);
    if (guardAt != std::string::npos) {
        if (r.policy != P::RefuseContents ||
            !parseTemporaryInstrument(s.substr(guardAt + sizeof(guard) - 1), r.cleanup)) return false;
        s.resize(guardAt);
    }
    int n = 0; char text[120];
    if (sscanf(s.c_str(), "expected_pid=%u:expected_root=%llx:hwnd=%llx:selected=%n", &r.pid, &r.root, &r.hwnd, &n) != 3 || !n || !r.pid || !r.root) return false;
    snprintf(text, sizeof(text), "expected_pid=%u:expected_root=%llx:hwnd=%llx:selected=", r.pid, r.root, r.hwnd);
    if (s.compare(0, static_cast<size_t>(n), text)) return false;
    size_t stop = s.size();
    if (apply) {
        const size_t plan = s.find(":expected_plan=", static_cast<size_t>(n));
        if (plan == std::string::npos || s.size() != plan + 31 || s.find_first_not_of("0123456789abcdef", plan + 15) != std::string::npos) return false;
        r.token = strtoull(s.c_str() + plan + 15, nullptr, 16); stop = plan; if (!r.token) return false;
    }
    std::unordered_set<uintptr_t> seen;
    for (size_t at = static_cast<size_t>(n); at <= stop;) {
        size_t end = s.find(',', at); if (end == std::string::npos || end > stop) end = stop;
        const std::string piece = s.substr(at, end - at);
        if (piece.empty() || piece.size() > 16 || piece.find_first_not_of("0123456789abcdef") != std::string::npos) return false;
        const uintptr_t value = strtoull(piece.c_str(), nullptr, 16); snprintf(text, 20, "%llx", static_cast<unsigned long long>(value));
        if (!value || piece != text || !seen.insert(value).second) return false;
        r.selected.push_back(value); at = end + 1;
    }
    return r.cleanup.wire.empty() || (r.selected.size() == 1 && !r.hwnd);
}
// 15 p0_track_color_operations.inc setColor: scope, track_ref, palette_index 0..511. nullptr = parsed
struct ColorRequest { unsigned pid = 0, index = 0; unsigned long long root = 0, target = 0; };
inline const char* parseColor(const char* args, ColorRequest& r) {
    r = ColorRequest{}; char text[160];
    if (!args || sscanf(args, "expected_pid=%u:expected_root=%llx:track_ref=%llx:palette_index=%u", &r.pid, &r.root, &r.target, &r.index) != 4 || !r.pid || !r.root || !r.target || r.index > 511)
        return "explicit_pid_root_track_and_palette_index_required";
    snprintf(text, sizeof(text), "expected_pid=%u:expected_root=%llx:track_ref=%llx:palette_index=%u", r.pid, r.root, r.target, r.index);
    return strcmp(args, text) ? "canonical_track_color_request_and_idle_host_required" : nullptr;
}
// 15 unified-track-create-operation.inc:187 unifiedInspectCreationPalette
inline const char* parsePalette(const char* args, unsigned& pid, unsigned long long& root) {
    char text[80]; pid = 0; root = 0;
    if (!args || sscanf(args, "expected_pid=%u:expected_root=%llx", &pid, &root) != 2 || !pid || !root) return "canonical_fresh_PID_root_required";
    snprintf(text, sizeof(text), "expected_pid=%u:expected_root=%llx", pid, root);
    return strcmp(args, text) ? "noncanonical_palette_request" : nullptr;
}
// 15 unified-track-color.hpp: Palette, same, token. Copied, not included: the bridge's 15 half needs that header's production part, and this file would come first
struct Palette { bool available = false; uintptr_t project = 0, object = 0; std::vector<uint32_t> colors; const char* error = "not_read"; };
inline bool samePalette(const Palette& a, const Palette& b) { return a.available && b.available && a.project == b.project && a.object == b.object && a.colors == b.colors && !a.colors.empty() && a.colors.size() <= 512; }
inline uint64_t paletteToken(const Palette& p, unsigned pid, uintptr_t root) {
    uint64_t h = 1469598103934665603ull; auto add = [&](uint64_t v) { for (int i = 0; i < 8; ++i) { h ^= (v >> (i * 8)) & 255; h *= 1099511628211ull; } };
    add(pid); add(root); add(p.project); add(p.object); add(p.colors.size()); for (auto v : p.colors) add(v);
    return h;
}
#pragma warning(pop)
}
