#pragma once
// Channel strip on Cubase 16 (rows 212, 230-235). Data only. Sources: results/r20-map/G-values (rows.json, MAP.md sections 0 and 5),
// computed there from the 16.0.5.174 image and checked again on the live object before use. No strip slot was read on a live 16 yet.
#include "host16_call_targets.hpp"
#include "host16_slot_kind.hpp"
namespace host16 { namespace strip {
constexpr const char kEqClass[] = ".?AVVstCtrlEQ@Steinberg@@", kSelector[] = ".?AVVstEffectTypeValue@Steinberg@@";
constexpr uint32_t kEqVt0 = 0x4541410, kEqHandlerVt = 0x4541b50, kEqAccessVt = 0x4541d90;   // hnd.eq.*, acc.eq
constexpr uint32_t kSelected = 0x5a8 + 0x40, kMenu = 0x5a8 + 0x58;   // id of the selected item, 0 = empty; the cached menu
constexpr calls::CallTarget kRows[] = {
    {"pp.EQ@0.slot59", calls::Role::Memory, kEqClass, 0, kEqVt0, 59, 0x2068cb0, "10:7edc0a73b726b1a524d460d87348d2c015ad6d2950b1aa84c19f06b3795be72d", 0x2068cb0, 107, 0xd8eae0d35476ef0bull, Confidence::High, false, nullptr, 0, "eq.bytag"},
    {"pp.EQ@1152.slot3", calls::Role::Call, kEqClass, 1152, kEqHandlerVt, 3, 0x205ff30, "10:089ffa5d397c6a462479bce55968fba0a98270de5cd7d95982d14ab0e0922405", 0x205ff30, 493, 0x1d9cbdc5fd16d45eull, Confidence::High, true, nullptr, 0, "hnd.eq.beginEdit"},
    {"pp.EQ@1152.slot4", calls::Role::Call, kEqClass, 1152, kEqHandlerVt, 4, 0x2074180, "10:83ad872ba637052863706e4734e3a04861ff66e8079dea39303d46386cb2be15", 0x2074180, 667, 0xab367f381287dcecull, Confidence::High, true, nullptr, 0, "hnd.eq.performEdit"},
    {"pp.EQ@1152.slot5", calls::Role::Call, kEqClass, 1152, kEqHandlerVt, 5, 0x20669f0, "10:089ffa5d397c6a462479bce55968fba0a98270de5cd7d95982d14ab0e0922405", 0x20669f0, 597, 0x0ff977dc549edb0dull, Confidence::High, true, nullptr, 0, "hnd.eq.endEdit"},
    {"pp.EQ@1248.slot3", calls::Role::Memory, kEqClass, 1248, kEqAccessVt, 3, 0x2068d20, "10:21cfd07f9659d9ac785a78bea1943133afd803daeac3db5470da73810666c1c4", 0x2068d20, 18, 0x7511c9297ac7f67cull, Confidence::High, false, nullptr, 0, "acc.eq"},
    {"st.menu.prepare", calls::Role::Call, kSelector, 0, 0x4380b50, 70, 0x207e940, "10:a1850f10f0c8b5ba198669aa267bb00bd9e3b8bb3a7ea556b258141cb53e8dce", 0x207e940, 233, 0xe1c8640c55f34e48ull, Confidence::High, true, nullptr, 0, "menu.prepare"},
};
inline const calls::CallTarget* row(const char* id) { for (const auto& t : kRows) if (!strcmp(t.id, id)) return &t; return nullptr; }
constexpr bool kObserved = true;   // opened for good after the live items T1 to T7
constexpr bool kReplacementObserved = true;   // private strip214 experiment   // separate evidence for occupied strips
constexpr bool kPresetObserved = true;   // presets on a strip slot: opened after T9 to T11
constexpr const char kNotObserved[] = "write_not_yet_observed_on_a_live_cubase_16";
constexpr const char kResolver[] = "live items T1 to T7 of the lane strip";
constexpr const char kPresetResolver[] = "live items T9 to T11 of the lane strip: an EQ preset onto itself, another state, a saved copy";
} }
