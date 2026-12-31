#pragma once
// R18-D (2026-12-22): the filesystem half of the sandbox rules and the file facts of save_project_copy on 16 (Windows
// file APIs only; no host object, no host call). File scope (included by host16_read_chain.inc before the read chain).
// The facts are the 15 ones (p0_project_lifecycle_native.inc facts(): exists, readable, size, last write, CPR container,
// SHA-256) so the reply carries the 15 shape. NOT host-verified; unit-tested offline under results/r18-project.
#include <windows.h>
#include <intrin.h>   // R18-E: _ReturnAddress (the export directory callback's call-site check)
#include <bcrypt.h>
#include <stdint.h>
#include <string>
#include <string_view>
#include <vector>
#include "host16_project_core.hpp"
#include "../p0_project_lifecycle_wire.hpp"
#include "../p0_mixdown_headless_wire.hpp"   // R18-E: the 15 export grammar / terminal classification / RIFF-WAVE read, verbatim
#include "../p0_mixdown_active_status.hpp"   // the 15 export-owned status mapping, verbatim (p0_mixdown_headless_native.inc:21)
#include "../p0_rip_headless_wire.hpp"        // R18-G: the 15 render-in-place grammar / result contract, verbatim
#include "host16_export_profile.hpp"          // R18-E: the export rung's generated profile (file scope, next to the project profile)
#include "../phrase_job.hpp"                  // R18-F: the 15 phrase job (page + D72 tap reader, Win32 only) for transport_phrase_begin on 16
#pragma comment(lib, "bcrypt.lib")

namespace host16_project_fs {
namespace pc = host16_project_core;

inline bool toWide(const std::string& utf8, std::wstring& out) {
    out.clear();
    if (utf8.empty() || utf8.size() > 4 * pc::kMaxPath) return false;
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) return false;
    out.resize(static_cast<size_t>(n));
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), &out[0], n) == n;
}
inline std::string toUtf8(std::wstring_view w) {
    std::string out;
    if (w.empty()) return out;
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return out;
    out.resize(static_cast<size_t>(n));
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), static_cast<int>(w.size()), &out[0], n, nullptr, nullptr);
    return out;
}

struct Facts {
    bool exists = false, readable = false, cpr = false;
    uint64_t size = 0;
    FILETIME written{};
    DWORD volume = 0, links = 0;
    uint64_t index = 0;
    char sha256[65] = {};
};
// Only a stable, singly linked file can back a save proof. Compare on the
// same handle as the digest and recheck the named file at the call boundary.
inline bool sameFile(const Facts& a, const Facts& b) {
    return a.index && a.volume == b.volume && a.index == b.index;
}
inline bool observedFile(const Facts& a, const BY_HANDLE_FILE_INFORMATION& b) {
    return a.index && a.links == 1 && b.nNumberOfLinks == 1 && a.volume == b.dwVolumeSerialNumber &&
        a.index == ((uint64_t(b.nFileIndexHigh) << 32) | b.nFileIndexLow) &&
        a.size == ((uint64_t(b.nFileSizeHigh) << 32) | b.nFileSizeLow) &&
        CompareFileTime(&a.written, &b.ftLastWriteTime) == 0 && !(b.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}
inline bool stillNamed(const wchar_t* path, const Facts& a) {
    HANDLE f = CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(f, &info) && observedFile(a, info);
    CloseHandle(f);
    return ok;
}
inline bool sha256File(HANDLE file, char out[65]) {
    BCRYPT_ALG_HANDLE alg = nullptr; BCRYPT_HASH_HANDLE hash = nullptr; unsigned char digest[32] = {};
    static unsigned char buffer[1 << 16];   // static: frame gate (single-threaded use on the serving thread / the test)
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 && BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    LARGE_INTEGER zero{};
    ok = ok && SetFilePointerEx(file, zero, nullptr, FILE_BEGIN);
    while (ok) {
        DWORD count = 0;
        if (!ReadFile(file, buffer, sizeof(buffer), &count, nullptr)) { ok = false; break; }
        if (!count) break;
        ok = BCryptHashData(hash, buffer, count, 0) >= 0;
    }
    ok = ok && BCryptFinishHash(hash, digest, 32, 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return false;
    static const char digits[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) { out[2 * i] = digits[digest[i] >> 4]; out[2 * i + 1] = digits[digest[i] & 15]; }
    out[64] = 0;
    return true;
}
inline Facts facts(const std::wstring& path) {
    Facts r;
    const DWORD a = GetFileAttributesW(path.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_DIRECTORY)) return r;
    r.exists = true;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return r;
    BY_HANDLE_FILE_INFORMATION info{}; unsigned char head[16] = {}; DWORD got = 0;
    if (GetFileInformationByHandle(f, &info) && ReadFile(f, head, sizeof(head), &got, nullptr)) {
        r.size = (uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        r.written = info.ftLastWriteTime;
        r.volume = info.dwVolumeSerialNumber; r.links = info.nNumberOfLinks;
        r.index = (uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
        r.cpr = p0_project_lifecycle_wire::cprContainer(head, got, r.size);
        r.readable = sha256File(f, r.sha256);
    }
    CloseHandle(f);
    return r;
}
inline bool sameWrite(const Facts& a, const Facts& b) { return CompareFileTime(&a.written, &b.written) == 0; }
inline bool sameVerifiedFile(const Facts& a, const Facts& b) {
    return a.readable && b.readable && a.links == 1 && b.links == 1 && sameFile(a, b) && sameWrite(a, b) &&
        a.size == b.size && !strcmp(a.sha256, b.sha256);
}

// The final path of an existing file or directory ("<drive and absolute path>" form), and its own attributes (reparse flag of the LAST
// component, not followed). false: missing, not openable, not a local drive path.
inline bool finalPath(const std::wstring& path, std::wstring& out, DWORD& attributes) {
    out.clear();
    attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return false;
    HANDLE h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    std::vector<wchar_t> buf(pc::kMaxPath + 16);
    const DWORD n = GetFinalPathNameByHandleW(h, buf.data(), static_cast<DWORD>(buf.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    CloseHandle(h);
    if (!n || n >= buf.size()) return false;
    out = pc::stripFinalPrefix(std::wstring_view(buf.data(), n));
    return !out.empty();
}
// Junctions / symlinks between the root and a file: the containment test compares FINAL paths (every link resolved), and
// a request must equal its own final path, so a path through a link is refused as non-canonical or as outside.
inline bool fileSize(const std::wstring& path, uint64_t& size) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d) || (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    size = (uint64_t(d.nFileSizeHigh) << 32) | d.nFileSizeLow;
    return true;
}
// The sandbox root: lexically valid, an existing directory, not a reparse point, its final path equal to the request
// (no alias: 8.3 names, case or a link would make the containment test unsound), not under the Windows or Program Files
// trees. Returns nullptr and the final path, or the named refusal.
inline const char* sandboxRoot(const std::wstring& requested, std::wstring& finalRoot) {
    if (const char* e = pc::lexicalPathError(requested)) return e;
    DWORD a = 0;
    if (!finalPath(requested, finalRoot, a)) return "sandbox_root_missing_or_not_a_local_drive_path";
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) return "sandbox_root_not_a_directory";
    if (a & FILE_ATTRIBUTE_REPARSE_POINT) return "sandbox_root_is_a_reparse_point";
    if (!p0_project_lifecycle_wire::samePathInsensitive(finalRoot, requested)) return "sandbox_root_not_canonical_use_its_final_path";
    wchar_t sys[MAX_PATH + 1] = {};
    const wchar_t* vars[] = {L"SystemRoot", L"ProgramFiles", L"ProgramFiles(x86)", L"ProgramW6432", L"ProgramData"};
    for (const wchar_t* v : vars) {
        const DWORD n = GetEnvironmentVariableW(v, sys, MAX_PATH);
        if (!n || n >= MAX_PATH) continue;
        std::wstring dir(sys, n);
        while (dir.size() > 3 && dir.back() == L'\\') dir.pop_back();
        if (pc::sameOrInside(dir, finalRoot) || pc::strictlyInside(finalRoot, dir)) return "sandbox_root_overlaps_a_system_or_program_tree";
    }
    return nullptr;
}
// A new .cpr file to be created inside the sandbox: 15 absoluteCprPath + the lexical rules; its directory exists, is a
// directory, is same-or-inside the sandbox by FINAL path; the request equals the canonical path (directory final path +
// leaf: no link, no 8.3 alias on the way); the leaf does not exist (no overwrite).
inline const char* newFileInSandbox(const std::wstring& root, const std::wstring& target, std::wstring& finalTarget) {
    finalTarget.clear();
    if (!p0_project_lifecycle_wire::absoluteCprPath(target)) return "target_path_not_absolute_cpr";
    if (const char* e = pc::lexicalPathError(target)) return e;
    const std::wstring parent(pc::parentOf(target)), leaf(pc::leafOf(target));
    std::wstring finalParent; DWORD a = 0;
    if (parent.empty() || !finalPath(parent, finalParent, a)) return "target_directory_missing";
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) return "target_directory_missing";
    if (!pc::sameOrInside(root, finalParent)) return "target_outside_the_sandbox_root";
    finalTarget = finalParent + L"\\" + leaf;
    if (!p0_project_lifecycle_wire::samePathInsensitive(finalTarget, target)) return "target_path_not_canonical_use_the_final_directory_path";
    SetLastError(0);
    if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND) return "target_exists_overwrite_refused";
    return nullptr;
}
// R18-E: a new export product (.wav) inside the sandbox: the same rules as newFileInSandbox (lexical rules, the directory's
// FINAL path same-or-inside the root, the leaf absent; another spelling of the directory is resolved, not refused) for the 15 export target dir + '\' + stem + ext.
// `directory` is returned as its final path (what the host is given: the canonical directory, so the host composes the
// canonical target). The 15 limits: directory <= 1000, stem <= 200, target <= 1023 characters.
inline const char* newExportFileInSandbox(const std::wstring& root, const std::wstring& directory, const std::wstring& stem, const wchar_t* ext,
                                          std::wstring& finalDirectory, std::wstring& finalTarget) {
    finalDirectory.clear(); finalTarget.clear();
    if (directory.empty() || stem.empty() || directory.size() > 1000 || stem.size() > 200) return "literal_absolute_directory_and_file_stem_required";
    for (wchar_t c : stem) if (c < 32 || c == L'\\' || c == L'/' || c == L':') return "literal_absolute_directory_and_file_stem_required";
    if (stem.back() == L'.' || stem.back() == L' ') return "literal_absolute_directory_and_file_stem_required";
    std::wstring dir(directory);
    while (dir.size() > 3 && dir.back() == L'\\') dir.pop_back();
    const std::wstring target = dir + L"\\" + stem + ext;
    if (target.size() > 1023) return "literal_absolute_directory_and_file_stem_required";
    if (const char* e = pc::lexicalPathError(target)) return e;
    DWORD a = 0;
    if (!finalPath(dir, finalDirectory, a) || !(a & FILE_ATTRIBUTE_DIRECTORY)) { finalDirectory.clear(); return "target_directory_missing"; }
    if (!root.empty() && !pc::sameOrInside(root, finalDirectory)) return "target_outside_the_sandbox_root";   // no sandbox given: any folder, as 15 (p0_mixdown_headless_native.inc:295-309)
    finalTarget = finalDirectory + L"\\" + stem + ext;
    if (finalTarget.size() > 1023) return "literal_absolute_directory_and_file_stem_required";
    SetLastError(0);
    if (GetFileAttributesW(finalTarget.c_str()) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND) return "target_exists_overwrite_refused";
    return nullptr;
}
// R18-G: an existing directory (the render output): lexical rules, a plain directory, same-or-inside the sandbox by FINAL
// path. Trailing separators are dropped first (15). The 15 limits: 4..1000 characters, drive-absolute.
// existingDirectory is the 15 part alone (p0_rip_headless_native.inc:311-318).
inline const char* existingDirectory(const std::wstring& requested, std::wstring& finalDirectory) {
    finalDirectory.clear();
    std::wstring dir(requested);
    if (dir.size() < 4 || dir.size() > 1000 || !p0_project_lifecycle_wire::driveAbsolute(dir)) return "output_dir_must_be_absolute_local_directory";
    while (dir.size() > 3 && dir.back() == L'\\') dir.pop_back();
    if (const char* e = pc::lexicalPathError(dir)) return e;
    DWORD a = 0;
    if (!finalPath(dir, finalDirectory, a) || !(a & FILE_ATTRIBUTE_DIRECTORY)) { finalDirectory.clear(); return "output_dir_missing"; }
    return nullptr;
}
inline const char* existingDirectoryInSandbox(const std::wstring& root, const std::wstring& requested, std::wstring& finalDirectory) {
    if (const char* e = existingDirectory(requested, finalDirectory)) return e;
    if (!pc::sameOrInside(root, finalDirectory)) return "output_dir_outside_the_sandbox_root";
    return nullptr;
}
// An existing plain file (not a directory, not itself a link) strictly inside the sandbox by final path.
inline const char* existingFileInSandbox(const std::wstring& root, const std::wstring& path, std::wstring& finalFile) {
    if (const char* e = pc::lexicalPathError(path)) return e;
    DWORD a = 0;
    if (!finalPath(path, finalFile, a)) return "source_project_file_missing";
    if (a & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return "source_project_file_not_a_plain_file";
    if (!pc::strictlyInside(root, finalFile)) return "source_project_not_inside_the_sandbox_root";
    return nullptr;
}
// The entries of a directory (names only, bounded) -- to report what a save left next to the copy.
inline bool listDir(const std::wstring& dir, std::vector<std::wstring>& names, size_t cap = 512) {
    names.clear();
    WIN32_FIND_DATAW d{};
    HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool complete = true;
    do {
        if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue;
        if (names.size() >= cap) { complete = false; break; }
        names.emplace_back(d.cFileName);
    } while (FindNextFileW(h, &d));
    FindClose(h);
    return complete;
}
inline bool freeBytes(const std::wstring& dir, uint64_t& available) {
    ULARGE_INTEGER a{}, t{}, f{};
    if (!GetDiskFreeSpaceExW(dir.c_str(), &a, &t, &f)) return false;
    available = a.QuadPart;
    return true;
}

}  // namespace host16_project_fs
