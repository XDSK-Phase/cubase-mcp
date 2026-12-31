#pragma once
// Lane midi, milestone 2: the parameterless default factories 15 calls too (family-detached-factory-pins.hpp, sysex-command-native.inc).
// Numbers: results/r20-map/D-midi-events/rows.json, written by fable-midi/tools/gen_targets.py. NOT host-verified.
#include "host16_fixed_gate.hpp"
namespace host16 { namespace midi_family16 {
static constexpr fixed::FixedTarget kFixed[] = {
    // Host-owned macro and existing aggregate append; R20-D §7 and OD-1.
    {"ne.scaffold", 0x2246810, "10:e2392880b7aca7a41365bf3195451af755ac20cce389453237b2c9fb78888641", 503, 0xd10af6736b6fdbdfull, 0x1bb04b0, 935, 23, 23, 23, 29, true, fixed::Evidence::StaticMatch15, nullptr, true, nullptr, 4},
    {"cmd.append", 0x2722540, "10:7f6128dcfb3bd921d47d5eaabe4e2d3b8dd3841122570f16b56bdb91c20bb74c", 206, 0x12e5dc36ed4b9aedull, 0x3183740, 1000, 7, 7, 7, 13, true, fixed::Evidence::StaticMatch15, nullptr, true, nullptr, 4},
    {"fac.noteChange", 0x2245a20, "10:55eaf41573e18219e198e4e717b5ccf07d3aa921027c2977d8ae5e436a7b24cd", 54, 0xce308ac926f80141ull, 0x1bbcf80, 1000, 2, 2, 2, 12, true, fixed::Evidence::StaticMatch15, nullptr, true, nullptr, 4},
    {"fac.pitchBend", 0x2245940, "10:200b0d518e056b9cbf21e9269b2643f5bab7a9be2304e238911e4f2898cecd5c", 50, 0xd6374790897e202dull, 0x1bbcea0, 1000, 2, 2, 2, 63, true, fixed::Evidence::StaticMatch15, nullptr, true, nullptr, 4},   // detached MMidiPitchBend, one reference
    {"fac.pressure", 0x2245870, "10:64ae9b12a56cfaad6ae0ffa4c96480197d9399ab7dc7d4607259c4fec4fce0f0", 68, 0xcda6e87efbc3aab5ull, 0x1bbcdd0, 1000, 3, 3, 3, 62, true, fixed::Evidence::StaticMatch15, nullptr, true, nullptr, 4},   // detached MMidiAfterTouch, one reference
    {"fac.polyPressure", 0x2245980, "10:54ccac41cd13079f735224567f3d897cc7a047e5258ff0410331d1d3d01008a0", 50, 0x60e08e59017cfcddull, 0x1bbcee0, 1000, 2, 2, 2, 63, true, fixed::Evidence::StaticMatch15, nullptr, true, nullptr, 4},   // detached MMidiPolyPressure, one reference
    {"fac.program", 0x22459c0, "10:edd091bf17cc82b192067c8d34eed8121f8114a1905032f92c9ecd261d4a9098", 47, 0xb24f92574da9bf2eull, 0x1bbcf20, 1000, 2, 2, 2, 62, true, fixed::Evidence::StaticMatch15, nullptr, true, nullptr, 4},   // detached MMidiProgramChange, one reference
    {"fac.sysex", 0x22459f0, "10:cc287477b735353b5b20189a942394f9b68de82334b5debaf78bb3810a94014b", 45, 0x5b4c76f97428a97bull, 0x1bbcf50, 1000, 2, 2, 2, 14, true, fixed::Evidence::StaticMatch15, nullptr, true, nullptr, 4},   // detached MMidiSysex, one reference
    {"cmd.value.new", 0x22158c0, "10:ed7a75c333ddc3d242fab0e652f4484936ce5edf0387cfb8e1a7d540326c949a", 102, 0x58f74fa123ccc8bfull, 0x1b79890, 1000, 3, 3, 3, 10, true, fixed::Evidence::StaticMatch15, nullptr, true, nullptr, 4},   // empty MMidiSetValueCommand, one reference
    {"cmd.sysex.new", 0x2215930, "10:e6fe3519e57a65c92444cd593b42377837131a6336e8684f03ecc1e9a099b56a", 78, 0xecc269387cb4cf8dull, 0x1b79900, 1000, 2, 2, 2, 9, true, fixed::Evidence::StaticMatch15, nullptr, true, nullptr, 4},   // empty MMidiSysexCommand, one reference
};
static_assert(fixed::everyRowMeetsItsBar(kFixed), "a MIDI factory row below the bar");
}}  // namespace host16::midi_family16
