#pragma once
// R18-D (2026-12-22): the pure part of the project rungs of the 16 write ladder (no host access, no Windows call): the
// rung table, the sandbox path rules (lexical half; the filesystem half -- final paths, reparse points, existence -- is in
// host16/host16_project.inc), the containment test, and the decision flag. The request grammars and the transport
// verdicts are the 15 ones, reused unchanged (p0_transport_core.hpp, p0_project_lifecycle_wire.hpp).
// Unit-tested offline (tests/test_project16.inc, scenario r18_core). NOT host-verified.
//
// Rungs (R19-I merged numbers; default OFF; each a grant of its own on top of W5, single-use approval):
//   W5   transport: set_transport_position (api slot 9), transport_stop / transport_return_to_zero / transport_play,
//        set_transport_playback, transport_phrase_begin (command channel; R18-F), undo_render_in_place; set_transport_locators: R18-B
//   W13  start_render_in_place of a track of a sandbox project into a sandbox directory (R18-G; single use)
//   W14  start_headless_audio_export into the caller's sandbox (R18-E; single use: the rung is consumed by a call)
//   W15  save_project_copy into the caller's sandbox (single use: the rung is consumed by the call)
//   W16  save_native_project in place, bound file strictly inside the sandbox (R18-F; single use)
//   import, open / close / activate / quit: not wired on 16 (named refusals, no rung)
#include <stdint.h>
#include <string.h>
#include <string>
#include <string_view>

namespace host16_project_core {

// Decision flag (data). R18-F (owner decision 2026-12-22): saving in 16 is allowed, only on sandbox projects or copies.
//   kSaveInPlaceEnabled  W16 save_native_project is wired: the bound file must lie strictly inside the session sandbox by
//                        final path (plus the 15 save checks); the W16 raise needs a verified save_project_copy (W15 proof)
//                        and is single use. (open is not wired on 16: the bound file is one the user opened by hand.)
// set_transport_locators is NOT part of this lane: the R18-B tracks lane wires it (api slot 12 0x2b4dc20, its own rung);
// this code does not answer that op (set_transport_playback:locators_if_stopped refers to it by name).
constexpr bool kSaveInPlaceEnabled = true;
inline bool saveInPlaceEnabled() { return kSaveInPlaceEnabled; }   // (a call, not a constant condition, at the use sites)

// R19-I: the lane's private rung table is gone; the rungs are rows of the ONE table host16/host16_rungs.hpp (lane W5 -> W5,
// W7 -> W13, W8 -> W14, W9 -> W15, W10 -> W16; the lane's unwired W6 import and W11 lifecycle are named refusals, not rungs).
constexpr unsigned kTransportRung = 5, kRenderRung = 13, kExportRung = 14, kSaveCopyRung = 15, kSaveRung = 16;
static constexpr unsigned kProjectRungs[] = {kTransportRung, kRenderRung, kExportRung, kSaveCopyRung, kSaveRung};
constexpr bool sandboxRung(unsigned n) { return n == kTransportRung || n == kRenderRung || n == kExportRung || n == kSaveCopyRung; }   // the raises that may give sandbox_hex

// ── sandbox paths (lexical) ──
// A sandbox root or a file path: drive-absolute "<drive and absolute path>" only (no UNC, no \\?\ or \\.\ prefix, no forward slash, no
// relative or empty segment, no ':' after the drive (streams), no wildcard / quote / angle / pipe / control character,
// no segment ending in ' ' or '.', no DOS device name in any segment), at most kMaxPath characters.
constexpr size_t kMaxPath = 1024;
inline wchar_t fold(wchar_t c) { return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + 32) : c; }
inline bool deviceName(std::wstring_view seg) {
    const size_t dot = seg.find(L'.');
    std::wstring_view base = seg.substr(0, dot);
    while (!base.empty() && base.back() == L' ') base.remove_suffix(1);
    auto is = [&](const wchar_t* n) { const size_t k = wcslen(n); if (base.size() != k) return false; for (size_t i = 0; i < k; ++i) if (fold(base[i]) != n[i]) return false; return true; };
    if (is(L"con") || is(L"prn") || is(L"aux") || is(L"nul") || is(L"conin$") || is(L"conout$")) return true;
    if (base.size() == 4) {   // COM0-9 / LPT0-9 and the superscript-digit forms Windows also reserves
        const wchar_t a = fold(base[0]), b = fold(base[1]), c = fold(base[2]), d = base[3];
        const bool com = a == L'c' && b == L'o' && c == L'm', lpt = a == L'l' && b == L'p' && c == L't';
        if ((com || lpt) && ((d >= L'0' && d <= L'9') || d == 0xb9 || d == 0xb2 || d == 0xb3)) return true;
    }
    return false;
}
// nullptr = acceptable; else the named reason.
inline const char* lexicalPathError(std::wstring_view p, bool allowDriveRoot = false) {
    if (p.empty()) return "path_empty";
    if (p.size() > kMaxPath) return "path_longer_than_1024";
    if (p.find(L'\0') != std::wstring_view::npos) return "path_has_nul";
    if (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\') return "unc_or_device_prefix_refused";
    if (p.find(L'/') != std::wstring_view::npos) return "forward_slash_refused";
    if (p.size() < 3 || !((p[0] >= L'A' && p[0] <= L'Z') || (p[0] >= L'a' && p[0] <= L'z')) || p[1] != L':' || p[2] != L'\\') return "drive_absolute_path_required";
    if (p.size() == 3) return allowDriveRoot ? nullptr : "volume_root_refused";
    size_t start = 3;
    while (start <= p.size()) {
        size_t end = p.find(L'\\', start);
        if (end == std::wstring_view::npos) end = p.size();
        const auto seg = p.substr(start, end - start);
        if (seg.empty()) return end == p.size() ? "trailing_separator_refused" : "empty_segment_refused";
        if (seg == L"." || seg == L"..") return "relative_segment_refused";
        for (wchar_t c : seg)
            if (c < 32 || c == L'*' || c == L'?' || c == L'"' || c == L'<' || c == L'>' || c == L'|' || c == L':') return "reserved_character_in_segment";
        if (seg.back() == L' ' || seg.back() == L'.') return "segment_ends_in_space_or_dot";
        if (deviceName(seg)) return "dos_device_name_segment";
        if (end == p.size()) break;
        start = end + 1;
    }
    return nullptr;
}
// `path` lies strictly inside `root` (both already canonical, i.e. final paths): root + '\' + at least one segment.
// ASCII case folded (final paths carry the on-disk case; a non-ASCII case difference can only refuse).
inline bool strictlyInside(std::wstring_view root, std::wstring_view path) {
    if (root.empty() || path.size() <= root.size() + 1) return false;
    for (size_t i = 0; i < root.size(); ++i) if (fold(root[i]) != fold(path[i])) return false;
    return path[root.size()] == L'\\';
}
inline bool sameOrInside(std::wstring_view root, std::wstring_view path) {
    if (root.size() == path.size()) { for (size_t i = 0; i < root.size(); ++i) if (fold(root[i]) != fold(path[i])) return false; return true; }
    return strictlyInside(root, path);
}
// Extended drive paths (GetFinalPathNameByHandleW, VOLUME_NAME_DOS) -> "<drive and absolute path>"; anything else (a UNC final path, a volume GUID) -> "".
inline std::wstring stripFinalPrefix(std::wstring_view f) {
    if (f.size() >= 7 && f.substr(0, 4) == L"\\\\?\\" && f[5] == L':' && f[6] == L'\\') return std::wstring(f.substr(4));
    return std::wstring();
}
// Directory part / leaf of a validated path.
inline std::wstring_view parentOf(std::wstring_view p) { const size_t s = p.find_last_of(L'\\'); return s == std::wstring_view::npos ? std::wstring_view() : p.substr(0, s); }
inline std::wstring_view leafOf(std::wstring_view p) { const size_t s = p.find_last_of(L'\\'); return s == std::wstring_view::npos ? p : p.substr(s + 1); }

// sandbox_hex=<utf8 hex> in set_write_level: decoded with the 15 wire's hexDecode by the caller.
// The ladder's sandbox: established at the W5, W13, W14 or W15 raise, fixed while W5 stays granted.
struct Sandbox { bool set = false; wchar_t root[kMaxPath + 1] = {}; size_t length = 0; };

}  // namespace host16_project_core
