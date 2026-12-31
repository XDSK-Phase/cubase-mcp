#pragma once
// Preset state of an instrument (lane "presets"; inventory rows 215, 242, 245). Data only.
// The state itself goes through the plug-in's own VST3 interfaces, as on 15. Two host functions follow a write, the ones 15 calls
// (instrument-preset-host-dirty.hpp:44-74): setDirty(1), then restartComponent(values + titles).
// Numbers: sealed map results/r20-map/F-plugins/rows.json (F.handler2.dirty, F.handler.restart). Checked again on the live object before use.
#include "host16_call_targets.hpp"
#include "../instrument-preset-state-archive.hpp"   // 15, unchanged: DurableArchive
namespace host16_instrument_state {
namespace calls = host16::calls;
constexpr char kNodeClass[] = ".?AVVstCtrlInternalEffect@Steinberg@@";
constexpr calls::CallTarget kDirty = {"is.dirty", calls::Role::Call, kNodeClass, 1160, 0x437db18, 3, 0x2079ee0, "10:0a2b0b0e1e4dbb78de7a45ef007045cf2378865bbed306c826c3aa6e2399db1b",
                                      0x2079ee0, 39, 0xa91ab321d221c856ull, host16::Confidence::High, true, nullptr, 0x2c189a0, "F.handler2.dirty"};
constexpr calls::CallTarget kRestart = {"is.restart", calls::Role::Call, kNodeClass, 1152, 0x437dad8, 6, 0x2077150, "10:912e38325ea44e3446b14ccd8842a8da95013323c5e537d433d6b436aa52f3f4",
                                        0x2077150, 1194, 0x6ae4213991486716ull, host16::Confidence::High, true, nullptr, 0x2c17a30, "F.handler.restart"};
constexpr uint32_t kRestartView = 0x480, kDirtyView = 0x488;
constexpr int32_t kPresetChange = (1 << 2) | (1 << 4);   // 15 presetChangeFlags
// The object at [node+5A8h] whose +28h is the plug-in's IComponent. Class seen on a real Cubase 16 on two instrument instances
// (results/astra-live30/window-01/observations 41, 42, 46: wrapper_class_rva 437b0e0).
constexpr uintptr_t kComponentWrapperVt = 0x437b0e0;
constexpr char kComponentWrapperClass[] = ".?AVVstAudioComponent@Steinberg@@";
// W2e c-03 PI1-6: capture, apply, restore and settle on instrument channels. No PP1 or editor grant.
constexpr bool kStateObserved = true;
inline bool enabled() {
#ifdef HOST16_INSTRUMENT_STATE_TEST_OPEN
    return HOST16_INSTRUMENT_STATE_TEST_OPEN();
#else
    return kStateObserved;
#endif
}
constexpr const char kNotObserved[] = "instrument_preset_state_not_observed_on_16";
constexpr const char kResolver[] = "live items PI1 and PI2 of the presets lane";
inline bool receiptOpen = false;
inline uintptr_t receiptRoot = 0;
inline bool blocks(uintptr_t activeRoot) { return receiptOpen && (!activeRoot || activeRoot == receiptRoot); }
}  // namespace host16_instrument_state
