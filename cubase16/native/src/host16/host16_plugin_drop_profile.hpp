#pragma once
#include "host16_trial.hpp"
// The file drop on a plug-in's editor (lane "presets"; inventory rows 245, 249, 250, 251). The switch only: no address of Cubase is used.
namespace host16_plugin_drop {
// field251b/017, field252e/015-016: one Kontakt instrument and its subsequent slot read.
constexpr bool kDropObserved = true;
inline bool enabled() {
#ifdef HOST16_PLUGIN_DROP_TEST_OPEN
    return HOST16_PLUGIN_DROP_TEST_OPEN();
#else
    return kDropObserved;
#endif
}
constexpr const char kNotObserved[] = "plugin_file_drop_not_observed_on_16";
constexpr const char kResolver[] = "live items PK1 and PK2 of the presets lane";
}  // namespace host16_plugin_drop
