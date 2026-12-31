#pragma once
// P6. Explicit build decisions, independent of the caller, existing rungs and each other.
// Only an independent review/observation build can change these. No request override.
namespace host16_track_management {
static constexpr bool kFolderProfile = false;
// test169d 041–043: native colour inspection and actual assigned indices.
static constexpr bool kColorProfile = true;
static constexpr const char* kViewBlock = kFolderProfile ? nullptr : "folder_view_setter_not_independently_enabled";
static constexpr const char* kColorBlock = kColorProfile ? nullptr : "track_color_inspection_not_independently_enabled";
}
