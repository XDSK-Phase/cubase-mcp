#pragma once
#include "host16_trial.hpp"
// Plug-in editor operations (lane "ui"; inventory rows 243, 246). The switch and the unchanged headers of 15.
#ifdef HOST16_UI_TEST_WINDOWS   // the shared harness replaces these for its invented windows; this lane is tested on real ones
#pragma push_macro("GetWindowThreadProcessId")
#pragma push_macro("GetAncestor")
#pragma push_macro("IsWindowVisible")
#pragma push_macro("SetWindowPos")
#undef GetWindowThreadProcessId
#undef GetAncestor
#undef IsWindowVisible
#undef SetWindowPos
#endif
#include "../plugin-file-drop.hpp"
#include "../plugin-editor-input.hpp"
#include "../plugin-file-activity.hpp"
#ifdef HOST16_UI_TEST_WINDOWS
#pragma pop_macro("SetWindowPos")
#pragma pop_macro("IsWindowVisible")
#pragma pop_macro("GetAncestor")
#pragma pop_macro("GetWindowThreadProcessId")
#endif
namespace host16_plugin_editor {
// The slot's "edit" member, 15 p0_plugin_editor_native.inc:6-8. Same place and tag on 16 (lane load, map R20-F: +3E8h, 1005h);
// it is written with the two calls that already set "on" (+348h) of the same slot, a proxy of the same class.
constexpr uintptr_t kEditMember = 0x3e8;
constexpr uint32_t kEditTag = 0x1005;
// U15, glue198a/audit-own-retro: open a Synth, verify ownership, close by receipt, observe it gone.
// The Insert case and U16's input actions have independent evidence records.
constexpr bool kEditorObserved = true;
// U15 Insert, cluster199a/audit-u15-ax-bmp: AX StudioEQ, exact receipt gone, history unchanged.
constexpr bool kInsertEditorObserved = true;
// cluster199a, Retrologue: receipt-owned wait/capture and completed click via runMessage.
// The physical and virtual drivers are distinct. Keep the legacy full-input bit separate.
constexpr bool kMessageObserved = true;
constexpr bool kInputObserved = false;
#ifdef HOST16_PLUGIN_EDITOR_TEST_OPEN
inline bool testInsertEditor = true;
inline bool testEditorInput = true;
inline bool testMessageOnly = false;
#endif
inline bool enabled() {
#ifdef HOST16_PLUGIN_EDITOR_TEST_OPEN
    return HOST16_PLUGIN_EDITOR_TEST_OPEN();
#else
    return kEditorObserved;
#endif
}
inline bool insertEnabled() {
#ifdef HOST16_PLUGIN_EDITOR_TEST_OPEN
    return enabled() && testInsertEditor;
#else
    return enabled() && kInsertEditorObserved;
#endif
}
inline bool inputEnabled() {
#ifdef HOST16_PLUGIN_EDITOR_TEST_OPEN
    return enabled() && testEditorInput;
#else
    return enabled() && kInputObserved;
#endif
}
inline bool messagesEnabled() {
#ifdef HOST16_PLUGIN_EDITOR_TEST_OPEN
    return inputEnabled() || (enabled() && testMessageOnly);
#else
    return inputEnabled() || (enabled() && kMessageObserved);
#endif
}
constexpr const char kNotObserved[] = "plugin_editor_switch_not_observed_on_16";
constexpr const char kResolver[] = "U15 open and close by editor receipt";
constexpr const char kInsertNotObserved[] = "insert_editor_switch_not_observed_on_16";
constexpr const char kInsertResolver[] = "U15 open and close an Insert by editor receipt";
constexpr const char kInputNotObserved[] = "plugin_editor_input_not_observed_on_16";
constexpr const char kInputResolver[] = "U16 drive an owned editor and observe input completion";
}  // namespace host16_plugin_editor
