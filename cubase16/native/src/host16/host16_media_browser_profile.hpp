#pragma once
#include "host16_trial.hpp"
// MediaBay: reads, search text, row selection, and the two commands of a track preset (lane "presets"; inventory rows 153-155). Data only.
// Classes: 15 table -> 16 table by RTTI name and this-offset (fable-presets/m3/mb_map.json, made with results/r20-map/tools/q20.py).
// Functions: the numbers of the same run; every row is checked again on the live image before use.
// The member offsets are those of 15 (baseline-D156/native/media-browser-*.hpp). Live item O8 reads them on 16; until then a class check
// on each object that they lead to decides.
#include "host16_fixed_gate.hpp"
#include "host16_plugin_preset_core.hpp"   // digest
#include <set>
#include <string>
#include <vector>
#include "../audio-event-string.hpp"
#include "../track-preset-job.hpp"
// The pure parts of 15's readers (text, path composition, component lookup, reply writers) are used unchanged; their address tables are not.
// They are read at file level, never inside a namespace: in the product 15's own code has read them before (#pragma once), and a namespace would stay empty.
// Where nothing has read them yet (test build), 15's stripBinaryIdentity() is missing; for that one read its name means the SHA-256 below.
namespace host16_media {
struct StripBinaryIdentity { bool valid = false; unsigned char digest[32]{}; };
inline StripBinaryIdentity stripBinaryIdentity(const std::vector<unsigned char>& bytes) {   // the name 15's header expects
    StripBinaryIdentity out; char text[65]{};
    if (!host16_preset::digest(bytes, text)) return out;
    for (int i = 0; i < 32; ++i) { unsigned v = 0; for (int k = 0; k < 2; ++k) { const char c = text[2 * i + k]; v = v * 16 + static_cast<unsigned>(c <= '9' ? c - '0' : (c | 32) - 'a' + 10); } out.digest[i] = static_cast<unsigned char>(v); }
    out.valid = true; return out;
}
}  // namespace host16_media
#define stripBinaryIdentity host16_media::stripBinaryIdentity
#include "../media-browser-search.hpp"
#undef stripBinaryIdentity
namespace host16_media {
using host16::fixed::Evidence;
constexpr host16::fixed::FixedTarget kFixed[] = {
    {"mb.path", 0x39cb6a0, "10:ca75e18fdcdbd41f6b2ec831d7f4d7f3d2cb364e7111fdc8590f0ed81a2d5878", 345, 0xa78aa0331e97cd44ull, 0x44c04a0, 906, 8, 8, 8, 1, true, Evidence::StaticMatch15, nullptr, true, nullptr, 0},
    {"mb.hwnd", 0x35f2d40, "10:15aefb6d4c39578d874540d0af9ab48d0511d1afa5fd2337fb86265f5d6c3fca", 26, 0x14611e5568994e60ull, 0x4760e00, 1000, 0, 0, 0, 1, true, Evidence::StaticMatch15, nullptr, true, nullptr, 0},
    {"mb.playing", 0x1757f90, "10:fd71928d46f9d1f6cb185f880dcc236f8008e9b301356e918ac82e451e7c8b59", 68, 0xc7b113fac327e1e0ull, 0x1f76bc0, 1000, 2, 2, 2, 1, true, Evidence::StaticMatch15, nullptr, true, nullptr, 0},
    {"mb.paused", 0x1757f40, "10:fd71928d46f9d1f6cb185f880dcc236f8008e9b301356e918ac82e451e7c8b59", 71, 0x72152f63958b9423ull, 0x1f76c10, 1000, 2, 2, 2, 1, true, Evidence::StaticMatch15, nullptr, true, nullptr, 0},
    {"mb.addref", 0x15c2c00, "05:8b01a0d9aed34d9ed8698fdaae3bf0e51b03308ef5500056caade0765826942e", 5, 0x3e4effbfe633902eull, 0x45bf810, 1000, 0, 0, 0, 3, true, Evidence::StaticMatch15, nullptr, true, nullptr, 0},
    {"mb.release", 0x15c31c0, "05:36d9a8465d26cb219ab9f183eeb887a5941e62d0cfbbbded744f5072f89fa20d", 5, 0xb7e7d086ca69c598ull, 0x45c09e0, 1000, 0, 0, 0, 3, true, Evidence::StaticMatch15, nullptr, true, nullptr, 0},
    // the view's two entries, slots 121 and 125 of its table (results/r20-map/B-tracks/rows.json, f.mb.viewSelect and f.mb.viewClear)
    {"mb.viewSelect", 0x36214d0, "10:2c0010372755c397558527a1d853b23faf3a403660f2187af76788dd3c13350c", 46, 0x691d8b3d5e774939ull, 0x46dd970, 1000, 0, 0, 0, 2, true, Evidence::StaticMatch15, nullptr, true, nullptr, 0},
    {"mb.viewClear", 0x3621460, "10:cbe20b9c0ff5797df71a238f597434024281e94ab49b1a597348614bc9837821", 95, 0x3425d83bece5661bull, 0x46ddc00, 1000, 3, 3, 3, 1, true, Evidence::StaticMatch15, nullptr, true, nullptr, 0},
    {"mb.search", 0x3a93f40, "10:e3bba39140893e2fb17f01aa9470556aff3f9f765ecba875245a973881365d76", 51, 0x5fc8424be48b8286ull, 0x455c2e0, 1000, 2, 2, 2, 20, true, Evidence::StaticMatch15, nullptr, true, nullptr, 0},
};
static_assert(host16::fixed::everyRowMeetsItsBar(kFixed), "a callable row fails the bar recorded in its own numbers");
enum Fixed : unsigned { PathOf, WindowHandle, Playing, Paused, AddRef, Release, ViewSelect, ViewClear, SetText, FixedCount };
namespace vt {   // tables on 16
constexpr uintptr_t kWindow = 0x419a788, kDocWindow = 0x41ecf60, kOwner = 0x44aa498, kOwnerIface = 0x44aa610, kFilter = 0x44966e0, kEditMain = 0x44972d0,
    kEditDetail = 0x4497aa0, kEditCategory = 0x4497678, kExtra = 0x4499508, kExtraIface = 0x4499650, kString = 0x4199dd0, kStringSet = 0x419a010, kValue = 0x4825c90,
    kListController = 0x44a3d30, kResults = 0x44a2710, kResultsIface = 0x44a2800, kResultsImp = 0x44a25d8, kResultsImpIface = 0x44a26c0, kSelected = 0x44a28d8,
    kSelectedIface = 0x44a29c0, kViews = 0x44a3890, kArray = 0x4825ab8, kPath = 0x4832b20, kPathIface = 0x4832cb0, kNamedPath = 0x4831bc0, kNamedPathIface = 0x4831d70,
    kPreview = 0x4494cc0, kAudio = 0x41deef8, kAudioIface = 0x41df060;
}
namespace at {   // members, from 15; the source line is in docs/parity15.md
constexpr uintptr_t kIface = 0x10, kBusy = 0x2c8, kParts = 0x388, kList = 0x400, kFilter = 0x410, kPreview = 0x420, kEdit = 0x108, kEditParts = 0x170, kExtraParams = 0xb0,
    kParameter = 0x1e8, kText = 0x40, kResults = 0xc8, kSelected = 0xd0, kViews = 0x1c8, kQuery = 0x20, kArray = 0x80, kMedium = 0x50, kLeaf = 0x18, kParent = 0xc8,
    kPreviewParams = 0x58, kPreviewActive = 0x118, kPreviewList = 0x158, kValueFlags = 0x20, kValueId = 0x24, kValueInt = 0x38;
constexpr unsigned kSelectSlot = 121, kClearSlot = 125;   // of the result view: 123 and 127 on 15 (results/r20-map/B-tracks/rows.json f.mb.viewSelect, f.mb.viewClear); O8 reports the class
}
// Build-time record: true only after live item O9 searched, selected and created tracks from a preset on a real Cubase 16.
constexpr bool kWriteObserved = true;  // extra252a/010-011, 014
inline bool enabled() {
#ifdef HOST16_MEDIA_WRITE_TEST_OPEN
    return HOST16_MEDIA_WRITE_TEST_OPEN();
#else
    return kWriteObserved;
#endif
}
// 15 track-preset-native.inc:14-30: a stop that comes while the command runs (Cubase can end the bridge from inside a dialog) waits until it returns.
inline bool commandRunning = false;
inline void (*stopAgain)() = nullptr;
inline bool deferStop(void (*again)()) { if (commandRunning) stopAgain = again; return commandRunning; }
constexpr const char kNotObserved[] = "media_browser_write_not_observed_on_16";
constexpr const char kResolver[] = "live items O8 and O9 of the presets lane";
// The one track preset job of this process. Other edits wait while it is queued or running, as on 15 (track-preset-native.inc:36-57).
inline track_preset_job::Job& presetJob() { static auto* p = new track_preset_job::Job; return *p; }
inline bool checkingOthers = false;
inline bool blocks() { return !checkingOthers && presetJob().busy(); }
inline void (*stopJob)() = nullptr;   // set with the timer; called when the bridge stops
}  // namespace host16_media
