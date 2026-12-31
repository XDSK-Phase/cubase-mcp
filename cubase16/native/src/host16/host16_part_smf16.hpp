#pragma once
// One MIDI Part to a new .mid file, and one track of a .mid file into a Part (lane "partgeo"): switches. No host access.
// 15 reference: baseline-D156/native/p0_smf_export_operation.inc, p0_smf_import_operation.inc.
#include <charconv>
#include <string_view>
#include "host16_part_geometry16.hpp"
#include "host16_trial.hpp"
#include "../p0_smf_disk.hpp"
#include "../p0_smf_import_plan.hpp"
namespace host16_part_smf {
constexpr bool kExport = true;   // strip193a 019, one new file
constexpr bool kImport = true;   // strip193a 020, same file into another Part
// The publisher still enforces W14 and trial sandbox rules. The import runs under W4.
inline bool importOpen() {
#ifdef HOST16_PART_IMPORT_TEST_CLOSED
    if (HOST16_PART_IMPORT_TEST_CLOSED()) return false;
#endif
    return kImport;
}
inline bool servedImport(std::string_view op) { return importOpen() && (op == "import_midi_file_headless" || op.find("_midi_file_import") != op.npos); }
inline bool exportOpen() {
#ifdef HOST16_PART_SMF_TEST_CLOSED
    if (HOST16_PART_SMF_TEST_CLOSED()) return false;
#endif
    return kExport;
}
constexpr const char kOff[] = "part_smf_export_not_wired_on_16";
constexpr const char kResolver[] = "live items X1 to X3 of lane partgeo: Parts exported and compared with their own notes";
constexpr const char kImportOff[] = "part_smf_import_not_wired_on_16";
constexpr const char kImportResolver[] = "live items X4 to X6 of lane partgeo: a file track imported, compared and undone";
}  // namespace host16_part_smf
