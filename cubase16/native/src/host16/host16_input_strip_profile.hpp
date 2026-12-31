#pragma once
// The pre section of a channel (preGain, phaseInvert, preLowCut[On], preHighCut[On]): the 15 field names, served on the route of
// the other mixer values. Offsets: results/astra-values/G-values/MAP.md section 4 (fixed members) and
// results/r18-mixer/scratch/pass3/I/MAP.md section 5 (the walk to the two cut frequencies). NOT host-verified.
// Gated before a call: kSlots, and the existing rows mw.Param@16.* / mw.Param@0.* and mw.owner.VstCtrlInputFilter@0.*.
#include <cstdint>
#include <cstring>
#include "host16_mixer_write_profile.hpp"
namespace host16 { namespace input_strip {
namespace mp = mixer_write_profile;
using calls::Role;
// Seen live in W2 (windows c-01 and c-02, 2026-12-23): preGain and preLowCut written, read back and taken back (M14).
// The two entries this lane calls on a VstParamValue. Class, slot, target, pin and digest are those of mw.Param@16.slot15 / slot29,
// which the bridge so far only reached through a proxy; mw.Value@16.slot15 / slot29 are the same two functions. Both were called
// live in M14 of W2. Both only forward to the object's own table, and there a pre-section value runs other bodies (mw.Param@0.slot45,
// 46, 34, 71, 72) than a fader or switch (mw.Value@0.slot45, 46, 34). A passing M5 therefore says nothing about them; only M14 does.
static constexpr calls::CallTarget kSlots[] = {
    {"is.Param@16.slot15", Role::Call, ".?AVVstParamValue@Steinberg@@", 16, 0x4385fe8, 15, 0x3a91f80, "10:a274f18d8ac8068a1c62f9867038ec2d066358309df0f44a4866b91fb59b6c9c", 0x3a91f80, 28, 0x671a831a53a39059ull, Confidence::High, true, nullptr, 0x0, "r18c"},
    {"is.Param@16.slot29", Role::Call, ".?AVVstParamValue@Steinberg@@", 16, 0x4385fe8, 29, 0x3a92100, "10:1f21dd9296ad79d7e49792a2c954f28c03d90808c1e0c242f57898eddc7dc232", 0x3a92100, 58, 0x0a01f493b7fc1007ull, Confidence::High, true, nullptr, 0x0, "r18c"},
};
namespace mf = mixer_write_profile::facts;
// tagMember: where the filter records the tag of a fixed member (0: not recorded). Field::offset 0: no fixed member, found by the walk.
struct Strip { mp::Field field; uint32_t tagMember; };
constexpr mp::Field row(const char* name, const char* key, uint32_t member, mp::Kind kind) {
    return {name, key, mp::Owner::Channel, member, mp::kClassParam, 0, 0u, 0, kind, mp::Path::Direct, mf::kInputFilter, mf::kInputFilterVt0, mp::kClassParam, 0, true};
}
static constexpr Strip kStrip[] = {
    {row("preGain", "inputGain", mf::kInGain, mp::Kind::Normalized), mf::kInGainTag},
    {row("phaseInvert", "inputPhase", mf::kInPhase, mp::Kind::Switch), mf::kInPhaseTag},
    {row("preLowCutOn", "lowCutOn", mf::kInLowCutOn, mp::Kind::Switch), 0},
    {row("preHighCutOn", "highCutOn", mf::kInHighCutOn, mp::Kind::Switch), 0},
    {row("preLowCut", "lowCutFreq", 0, mp::Kind::Normalized), 0},
    {row("preHighCut", "highCutFreq", 0, mp::Kind::Normalized), 0},
};
inline const Strip* of(const mp::Field* f) { for (const auto& s : kStrip) if (&s.field == f) return &s; return nullptr; }
inline const mp::Field* named(const char* name) { for (const auto& s : kStrip) if (!strcmp(s.field.name, name)) return &s.field; return nullptr; }
inline const mp::Field* keyed(const char* key) { for (const auto& s : kStrip) if (!strcmp(s.field.key, key) || !strcmp(s.field.name, key)) return &s.field; return nullptr; }
constexpr const char* kFilterClass = ".?AVVstCtrlInputFilter@Steinberg@@";
// The walk: name -> id in the filter's dictionary, then tag 0x1069 + id in its unit nodes.
constexpr uint32_t kDict = 0xa98, kDictVt = 0x45433d0, kDictCount = 0x28, kDictHead = 0x30, kDictString = 8, kDictId = 0x20, kStringVt = 0x41c5b78;
constexpr uint32_t kFirstTag = 0x1069, kUnitNodeVt0 = 0x4386ad8;
constexpr uint32_t kUnitItems = 0x250, kUnitItemsEnd = 0x258, kUnitCount = 0x268, kUnitListHead = 0x278, kUnitBuckets = 0x288, kUnitBucketsEnd = 0x290, kUnitMask = 0x2a0, kUnitOwner = 0x2b0;
}}  // namespace host16::input_strip
