#pragma once
// sameBytes and copyAudio of 15 (p0_headless_wav_import_file.hpp:68-168), unchanged but for the three 64 KB buffers: 15 keeps them on the
// stack, 16 runs on the host's thread with a frame limit, so the caller hands in one heap block, taken before the first host call.
#include "../p0_headless_wav_import_file.hpp"
#include <new>
namespace host16_audio_wav_copy {
using namespace p0_headless_wav_import;
constexpr size_t kChunk = 65536;
static std::unique_ptr<unsigned char[]> buffers() {   // two chunks; empty when there is no memory
#ifdef HOST16_AUDIO_IMPORT_TEST_NO_MEMORY
    if (HOST16_AUDIO_IMPORT_TEST_NO_MEMORY()) return {};   // offline harness only
#endif
    return std::unique_ptr<unsigned char[]>(new (std::nothrow) unsigned char[2 * kChunk]);
}
static bool sameBytes(const Input& a, const Input& b, unsigned char* left) {
    if (a.bytes() != b.bytes()) return false;
    unsigned char* const right = left + kChunk;
    for (uint64_t at = 0; at < a.bytes();) {
        const auto n = (size_t)(std::min<uint64_t>)(a.bytes() - at, kChunk);
        if (!a.readAt(at, left, n) || !b.readAt(at, right, n) ||
            memcmp(left, right, n)) return false;
        at += n;
    }
    return a.stable() && b.stable();
}

// This copies only to an independently resolved existing project Audio folder.
// It cannot overwrite, convert, delete any pre-existing file, or stand in for Undo.
static std::unique_ptr<Input> copyAudio(const Input& source, std::wstring folder,
        uint64_t id, bool& created, std::wstring& createdPath, const char*& error, unsigned char* buffer) {
    created = false;
    createdPath.clear();
    error = nullptr;
    if (folder.size() > 2 && folder.back() == L'\\') folder.pop_back();
    Handle directory;
    if (!project_path_native::driveAbsolute(folder) ||
        GetDriveTypeW(folder.substr(0, 3).c_str()) != DRIVE_FIXED) {
        error = "qualified_existing_project_Audio_folder_required"; return {};
    }
    directory.value = CreateFileW(folder.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    FILE_ATTRIBUTE_TAG_INFO attrs{};
    std::wstring actual;
    if (!directory || !GetFileInformationByHandleEx(directory.value, FileAttributeTagInfo, &attrs, sizeof(attrs)) ||
        (attrs.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !(attrs.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        !normalizedLocal(directory.value, actual) || !equalPath(folder, actual)) {
        error = "qualified_existing_project_Audio_folder_required"; return {};
    }
    const auto leaf = source.path.substr(source.path.find_last_of(L'\\') + 1);
    auto dest = folder + L"\\" + leaf;
    auto existing = std::make_unique<Input>();
    if (existing->open(dest) && sameBytes(source, *existing, buffer)) return existing;

    Handle output;
    for (unsigned collision = 0; collision < 32; ++collision) {
        if (collision) {
            dest = folder + L"\\" + leaf.substr(0, leaf.size() - 4) + L" - " +
                std::to_wstring(id) + L"_" + std::to_wstring(collision) + L".wav";
        }
        // Record the request-owned path before the exclusive create. Any
        // failure after that call can still be recovered without path guessing.
        createdPath = dest;
        output.value = CreateFileW(dest.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE,
            FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (output) break;
        if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) break;
    }
    if (!output) {
        createdPath.clear();
        error = "exclusive_project_Audio_copy_create_failed";
        return {};
    }
    created = true;
    const auto fail = [&] {
        // Only an incomplete private copy, prior to Pool insertion. Use its
        // actual creation handle, not a path that could now name another file.
        FILE_DISPOSITION_INFO discard{TRUE};
        if (SetFileInformationByHandle(output.value, FileDispositionInfo, &discard, sizeof(discard))) {
            created = false;
            createdPath.clear();
        }
        error = "byte_preserving_project_Audio_copy_failed";
    };
    if (!normalizedLocal(output.value, actual) || !equalPath(dest, actual)) { fail(); return {}; }
    for (uint64_t at = 0; at < source.bytes();) {
        const auto n = (DWORD)(std::min<uint64_t>)(source.bytes() - at, kChunk);
        DWORD put = 0;
        if (!source.readAt(at, buffer, n) || !WriteFile(output.value, buffer, n, &put, nullptr) || put != n) {
            fail(); return {};
        }
        at += n;
    }
    BY_HANDLE_FILE_INFORMATION written{};
    if (!source.stable() || !FlushFileBuffers(output.value) || !fileIdentity(output.value, written)) {
        fail(); return {};
    }
    // GetFileInformationByHandle can report last-write only once its writing
    // handle closes. Check the exact file ID and bytes once re-opened.
    output.close();
    auto copy = std::make_unique<Input>();
    if (!copy->open(dest) || copy->identity.dwVolumeSerialNumber != written.dwVolumeSerialNumber ||
        copy->identity.nFileIndexHigh != written.nFileIndexHigh || copy->identity.nFileIndexLow != written.nFileIndexLow ||
        !sameBytes(source, *copy, buffer)) {
        error = "project_Audio_copy_closed_but_readback_unverified"; return {};
    }
    return copy;
}
}  // namespace host16_audio_wav_copy
