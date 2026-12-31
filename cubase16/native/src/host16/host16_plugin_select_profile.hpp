#pragma once
// Plug-in load / clear (R32 lane "load"): SetFx of the slot, and Cubase's own plug-in selection service. Data only.
// Every row is static reading of the 16.0.5.174 image and is checked again on the LIVE object before use
// (call_gate::check: RTTI class, this-offset, exact vtable, slot target, prefix pin, whole-body FNV-1a64).
//
// ps.select   PProjectUtilities@16 slot 8 = the function the 15 bridge calls to load (plugin_insert_probe.inc
//             insertPluginIntoEmptySlot: slot<...>(s,8)(s,p,&cid)). Twin 0x2912930: similarity 1000, calls 9/9/9.
// ps.selected slot 9 = readPluginSelection. Twin 0x2912ab0: similarity 929, calls 6/6/6.
// ps.clear    VstEffectTypeValue@16 slot 29 = removeOwnedPluginFromSlot's slot<...>(p,29)(p,0.0f,true). Twin 0x455aa20,
//             similarity 1000; the same body the mixer write rung calls on Value@Binding (mw.Value@16.slot29).
// ps.release  PProjectUtilities@16 slot 2. DERIVED, not read from a map: the @0 table's slot 2 is the shared release
//             0x15c31c0 and every @16 view of this build uses the thunk 0x15c31c8 (as w.agg.release). A different live
//             entry refuses the acquisition observation BEFORE the lookup (memory comparison of the image table).
//
// ps.setfx.*  virtual slot 138 of the slot object, as 15 (p0_background_plugin_load_profile.hpp slotLoad / synthLoad, +450h).
//             R20-F MAP section 1, rows F.setfx.insert, F.setfx.synth, F.params (HIGH): both bodies and the 30h parameter
//             block decoded, same layout as 15. The similarity number (378) is low because 16 builds one adapter inline; the
//             map therefore says: through the slot only. kSetFxBodies pins the two functions behind it, as 15 pins its own.
#include <string_view>
#include "host16_call_targets.hpp"
#include "host16_trial.hpp"
namespace host16_plugin_select {
namespace calls = host16::calls;
constexpr const char kServiceClass[] = ".?AVPProjectUtilities@Steinberg@@";
constexpr const char kSelectorClass[] = ".?AVVstEffectTypeValue@Steinberg@@";
constexpr const char kInsertSlotClass[] = ".?AVAPluginSlot@Steinberg@@";
constexpr const char kSynthSlotClass[] = ".?AVASynthSlot@Steinberg@@";
constexpr uintptr_t kServiceVt = 0x42e2ce0, kSelectorVt16 = 0x4380d98;
// pluginSelectionID: the 15 value (plugin_insert_probe.inc); present the same number of times in the 16 image.
constexpr unsigned char kServiceIid[16] = {0xce,0x1e,0x0c,0xf6,0xb5,0x52,0x61,0x44,0x85,0xdb,0x12,0x06,0x49,0x1e,0xfe,0x72};
constexpr calls::CallTarget kTargets[] = {
    {"ps.release", calls::Role::Call, kServiceClass, 16, kServiceVt, 2, 0x15c31c8, "09:24b4a5c68846bfa4f0e283ad960f888cfea595812a5d63ee25ade548b282633c", 0x3b89d20, 65, 0x7f46e2ffe1fec733ull, host16::Confidence::High, true, nullptr, 0, "derived_thunk_live_checked"},
    {"ps.select", calls::Role::Call, kServiceClass, 16, kServiceVt, 8, 0x1d2d330, "10:ea9f6ddbe839aaf8822887c36436de3e84ebd215df15c3443c33ead0dd901bb4", 0x1d2d330, 375, 0x165ea0463627caacull, host16::Confidence::High, true, nullptr, 0x2912930, "F.selection.set"},
    {"ps.selected", calls::Role::Call, kServiceClass, 16, kServiceVt, 9, 0x1d2cec0, "10:b7bbf3054d399b82aa153e4c4c51546177ba3623942c85a54a6e773d7ca24897", 0x1d2cec0, 221, 0xacc49470c4d28360ull, host16::Confidence::High, true, nullptr, 0x2912ab0, "F.selection.get"},
    {"ps.clear", calls::Role::Call, kSelectorClass, 16, kSelectorVt16, 29, 0x3a92100, "10:1f21dd9296ad79d7e49792a2c954f28c03d90808c1e0c242f57898eddc7dc232", 0x3a92100, 58, 0x0a01f493b7fc1007ull, host16::Confidence::High, true, nullptr, 0x455aa20, "mw.Value@16.slot29"},
    {"ps.setfx.insert", calls::Role::Call, kInsertSlotClass, 0, 0x41aa378, 138, 0x1634d50, "10:d2d32b794763bcade69c4b407a6c5c498a58baea96016717d310fe11031357ec", 0x1634d50, 619, 0xf1624725a493c0c9ull, host16::Confidence::High, true, nullptr, 0x1d46f10, "F.setfx.insert"},
    {"ps.setfx.synth", calls::Role::Call, kSynthSlotClass, 0, 0x41b1758, 138, 0x165a6d0, "10:a74e36adfddf23d604075ae2eceebcfa64bf4c322549e3503499d07871ad77f5", 0x165a6d0, 217, 0xcdfc73e7aa03b904ull, host16::Confidence::High, true, nullptr, 0x1d6b6e0, "F.setfx.synth"},
};
struct BodyPin { uintptr_t rva; size_t size; unsigned long long digest; };
constexpr BodyPin kSetFxBodies[] = {{0x1630270, 1928, 0xc8542f19312a69c4ull}, {0x1634120, 473, 0x3db7c5e48e274703ull}, {0x1634d50, 619, 0xf1624725a493c0c9ull}};
enum Index : unsigned { Release, Select, Selected, Clear, SetFxInsert, SetFxSynth };
// Build-time record. True only after inspect_plugin_selection_service with call=1 answered matches_expectation on a
// real Cubase 16 for an empty and an occupied insert and for an instrument slot. No request can change it.
// daily158a/audit-sel2, sel3, sel5, DLL 29d5b2f76620f43c, 16.0.5.174.
constexpr bool kServiceObserved = true;
inline bool enabled() {
#ifdef HOST16_PLUGIN_SELECT_TEST_OPEN
    return HOST16_PLUGIN_SELECT_TEST_OPEN();
#else
    return kServiceObserved;
#endif
}
// The SetFx route (15's default load, its scoped clear, the take-back of such a load) uses none of the service's calls, so it needs no
// ticket. W2e c-06/c-07: insert into empty, instrument load/replace and both clears. See the occupied case below.
constexpr bool kSetFxOpen = true;
inline bool setFxOpen() {
#ifdef HOST16_PLUGIN_SETFX_TEST_OPEN
    return HOST16_PLUGIN_SETFX_TEST_OPEN();
#else
    return kSetFxOpen;
#endif
}
// bind185c/029-030: replace an occupied Insert silently, reject the stale instance, read the new one.
constexpr bool kOccupiedInsertRecorded = true;
// A real build decides this only here. No observation ticket or client argument widens it.
#ifdef HOST16_PLUGIN_SETFX_TEST_OPEN
inline bool testOccupiedInsert = true;
#endif
inline bool setFxOccupiedInsert() {
#ifdef HOST16_PLUGIN_SETFX_TEST_OPEN
    return setFxOpen() && testOccupiedInsert;
#else
    return setFxOpen() && kOccupiedInsertRecorded;
#endif
}
constexpr const char kSetFxClosed[] = "setfx_route_not_opened_on_16";
constexpr const char kSetFxResolver[] = "SetFx is unavailable in this profile; suppress_editor_window=false uses the selection service";
constexpr const char kNotObserved[] = "plugin_selection_service_not_observed_on_16";
constexpr const char kResolver[] = "inspect_plugin_selection_service with call=1 on an empty and on an occupied insert slot; then send the change with :observation=<its ticket>";
// The same evidence, collected by THIS process (pl::select::admit): the bridge itself compared every observed value with
// the expected one. The bits say on which kind of slot. A change must carry the ticket. Gone with the process or a latch.
enum Evidence : unsigned { EmptyInsert = 1, OccupiedInsert = 2, InstrumentSlot = 4, Inserts = 3 };
inline unsigned evidence = 0;
inline unsigned long long ticket = 0;
inline bool admitted() { return ticket && (evidence & Inserts) == Inserts; }
inline bool open() { return enabled() || admitted(); }
// A changing call was made and its result is not proven yet (pl::select owns the record). The other families yield to it
// while its project is the active one.
inline bool receiptOpen = false;
inline uintptr_t receiptRoot = 0;
inline bool blocks(uintptr_t activeRoot) { return receiptOpen && (!activeRoot || activeRoot == receiptRoot); }
inline bool releasable() { return open() || setFxOpen() || receiptOpen; }
// Releases that record after the caller has said the unknown result is understood. Reading never does (15 the same).
constexpr const char kAcknowledge[] = "acknowledge_unverified_plugin_slot_change";
// 15's default load wires: SetFx with the editor kept closed.
constexpr const char kSilentInsert[] = "insert_plugin_suppress_editor_window", kSilentSynth[] = "load_instrument_suppress_editor_window";
inline bool serves(std::string_view op) { return op == kSilentInsert || op == kSilentSynth || op == "insert_plugin" || op == "load_instrument" || op == "clear_scoped_plugin_slot" || op == "undo_scoped_plugin_load"; }
}  // namespace host16_plugin_select
