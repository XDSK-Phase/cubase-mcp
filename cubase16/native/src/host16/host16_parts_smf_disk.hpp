#pragma once
#include "host16_project_fs.hpp"
#include "host16_parts_smf.hpp"
#include <cstddef>
#include <cstring>

namespace host16_parts_smf {
namespace fs = host16_project_fs;
namespace pc = host16_project_core;
namespace lw = p0_project_lifecycle_wire;
struct Destination { std::wstring target, directory; };
inline const char* destination(const std::wstring& root, const std::wstring& path, Destination& d) {
    if (const char* why = pc::lexicalPathError(path)) return why;
    const size_t slash = path.find_last_of(L'\\'), dot = path.find_last_of(L'.');
    if (slash == path.npos || dot == path.npos || dot <= slash + 1 ||
        (_wcsicmp(path.c_str() + dot, L".mid") && _wcsicmp(path.c_str() + dot, L".midi")))
        return "canonical_new_midi_destination_required";
    if (const char* why = fs::existingDirectoryInSandbox(root, path.substr(0, slash), d.directory)) return why;
    d.target = d.directory + path.substr(slash);
    if (!pc::strictlyInside(root, d.target) || !lw::samePathInsensitive(d.target, path)) return "midi_destination_outside_canonical_sandbox";
    SetLastError(0);
    if (GetFileAttributesW(d.target.c_str()) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND)
        return "target_exists_overwrite_refused";
    return nullptr;
}
inline bool matchesHandle(HANDLE f, const std::wstring& name, uint64_t bytes) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(f, &info) || info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) ||
        ((uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow) != bytes) return false;
    static wchar_t finalName[pc::kMaxPath + 16];
    DWORD n = GetFinalPathNameByHandleW(f, finalName, static_cast<DWORD>(pc::kMaxPath + 16), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    return n && n < pc::kMaxPath + 16 && lw::samePathInsensitive(name, pc::stripFinalPrefix(std::wstring_view(finalName, n)));
}
inline bool compareBytes(HANDLE f, const smf::Bytes& bytes) {
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(f, zero, nullptr, FILE_BEGIN)) return false;
    static unsigned char buf[16384];
    for (size_t at = 0; at < bytes.size();) {
        const DWORD n = static_cast<DWORD>((std::min)(bytes.size() - at, sizeof(buf)));
        DWORD got = 0;
        if (!ReadFile(f, buf, n, &got, nullptr) || got != n || memcmp(buf, bytes.data()+at, n)) return false;
        at += n;
    }
    return true;
}
inline bool byteDigest(const smf::Bytes& bytes, char out[65]) {
    if (bytes.empty() || bytes.size() > MAXDWORD) return false;
    BCRYPT_ALG_HANDLE alg = nullptr; BCRYPT_HASH_HANDLE hash = nullptr; unsigned char digest[32] = {};
    const bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) >= 0 &&
        BCryptHashData(hash, const_cast<PUCHAR>(bytes.data()), static_cast<ULONG>(bytes.size()), 0) >= 0 &&
        BCryptFinishHash(hash, digest, 32, 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return false;
    constexpr char digits[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) { out[2*i] = digits[digest[i] >> 4]; out[2*i+1] = digits[digest[i] & 15]; }
    out[64] = 0; return true;
}
struct Publication {
    bool attempted = false, moved = false, verified = false, stageCleanupFailed = false;
    char digest[65] = {};
};
struct Stage {
    HANDLE file = INVALID_HANDLE_VALUE;
    Publication& report;
    ~Stage() {
        if (file == INVALID_HANDLE_VALUE) return;
        if (!report.moved) {
            // Only our CREATE_NEW object, by its own still-open handle. No
            // path-based deletes, no changes to a pre-existing target.
            FILE_DISPOSITION_INFO disposition{}; disposition.DeleteFile = TRUE;
            if (!SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition))) report.stageCleanupFailed = true;
        }
        if (!CloseHandle(file) && !report.moved) report.stageCleanupFailed = true;
    }
};
template<class Check>
const char* publish(const std::wstring& root, const std::wstring& path, uint64_t id, const smf::Bytes& bytes,
                    Publication& rep, Check& check, bool trialReserve = true) {
    if (!id || bytes.empty() || bytes.size() > MAXDWORD || rep.attempted) return "fresh_nonempty_verified_midi_bytes_required";
    Destination d;
    if (const char* why = destination(root, path, d)) return why;
    uint64_t free = 0;
    if (trialReserve && (!fs::freeBytes(d.directory, free) || free < uint64_t(bytes.size()) * 2 + (64ull << 20)))
        return "target_volume_free_space_below_2x_estimate_plus_64_mb";
    const std::wstring temp = d.directory + L"\\.smf-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(id) + L".tmp";
    if (const char* why = check()) return why;
    rep.attempted = true;
    Stage stage{CreateFileW(temp.c_str(), GENERIC_READ|GENERIC_WRITE|DELETE, 0, nullptr, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT, nullptr), rep};
    if (stage.file == INVALID_HANDLE_VALUE) return "midi_stage_create_new_failed";
    if (!matchesHandle(stage.file, temp, 0)) return "midi_stage_identity_unverified";
    DWORD written = 0;
    if (!WriteFile(stage.file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
        written != bytes.size() || !FlushFileBuffers(stage.file) || !matchesHandle(stage.file, temp, bytes.size()) ||
        !compareBytes(stage.file, bytes) || !fs::sha256File(stage.file, rep.digest)) return "midi_stage_write_or_readback_failed";
    Destination again;
    if (const char* why = destination(root, path, again)) return why;
    if (again.target != d.target || !matchesHandle(stage.file, temp, bytes.size())) return "midi_publish_identity_changed";
    const size_t byteLen = d.target.size() * sizeof(wchar_t);
    alignas(FILE_RENAME_INFO) static unsigned char buf[sizeof(FILE_RENAME_INFO) + (pc::kMaxPath+1)*sizeof(wchar_t)];
    memset(buf, 0, sizeof(buf));
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buf);
    rename->ReplaceIfExists = FALSE;
    rename->FileNameLength = static_cast<DWORD>(byteLen);
    memcpy(rename->FileName, d.target.data(), byteLen);
    if (const char* why = check()) return why;
    if (!SetFileInformationByHandle(stage.file, FileRenameInfo, rename, static_cast<DWORD>(sizeof(FILE_RENAME_INFO) + byteLen)))
        return "midi_publish_without_replace_failed";
    rep.moved = true;
    if (!matchesHandle(stage.file, d.target, bytes.size()) || !compareBytes(stage.file, bytes)) return "published_midi_readback_unverified_no_retry";
    rep.verified = true;
    return nullptr;
}
} // namespace host16_parts_smf
