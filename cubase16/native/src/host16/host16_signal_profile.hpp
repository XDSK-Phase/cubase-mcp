#pragma once
// Lane "signal": call rows and switches of the side-chain activation and the MIDI routing writes.
// Rows: results/r20-map/H-routing/rows.json (sealed map). Not host-verified.
#include "host16_call_targets.hpp"
#include "host16_fixed_gate.hpp"
namespace host16 { namespace signal_profile {
using calls::CallTarget; using calls::Role;
// Each constant opens one family; all ship closed until its live block has run (docs/live-checklist.md).
constexpr bool kSidechainObserved = true; // bind185c 021-028: activation, send, copy and both ways back
constexpr bool kMidiTrackIoObserved = true;   // S6/S7 passed on 16.0.5.174 (W2d p-03, W2e p-04).
constexpr bool kMidiOutputObserved = true;    // S8 passed in W2e p-04, including a changed destination saved before restoration.
constexpr const char kNotObserved[] = "write_not_yet_observed_on_a_live_cubase_16";
constexpr const char kSidechainResolver[] = "live items S2 to S5: one activation, one assignment and both ways back";
constexpr const char kMidiTrackIoResolver[] = "live items S6 and S7: channel and input, each there and back";
constexpr const char kMidiOutputResolver[] = "live item S8: another destination and back, with a copy saved in between";
static constexpr CallTarget kSlots[] = {
    {"sc.act.set", Role::Call, ".?AVValue@Binding@Steinberg@@", 16, 0x4825ec8, 6, 0x2b2e240, "10:a5bfb748dee5b85a40cd6d1722bff0c469b5630503045c9214fe28a5a07e9e95", 0x2b2e240, 41, 0x068a110bc28a1f7eull, Confidence::High, true, nullptr, 0x45595f0, "R20_H_ROUTING"},
    {"mi.port.in.connect", Role::Call, ".?AVPMidiInput@Steinberg@@", 0, 0x43e47a0, 41, 0x29aee30, "10:75862074f004d21bedc0287a7d7e9097074e9088c48d3c6fdb0fac3988d36779", 0x29aee30, 94, 0x70f1e0cb7eb1cf6bull, Confidence::High, true, nullptr, 0x3332de0, "R20_H_ROUTING"},
    {"mi.port.in.clear", Role::Call, ".?AVPMidiInput@Steinberg@@", 0, 0x43e47a0, 43, 0x29aeef0, "10:cc42c0bc351fedeea108f928801f827376f07b4839781d742e1666b043fdbed9", 0x29aeef0, 147, 0xa8c3f6bb861dc0b5ull, Confidence::High, true, nullptr, 0x3332eb0, "R20_H_ROUTING"},
    // Live on 16 (int/w2d/live/p-03, packets 020 and 030): the output of a MIDI track is a PCollectPort (0x43fb4f8). Its class is read from the port, see portTarget.
    {"mi.port.out.connect", Role::Call, ".?AVPMidiOutput@Steinberg@@", 0, 0x43832d0, 41, 0x29aee30, "10:75862074f004d21bedc0287a7d7e9097074e9088c48d3c6fdb0fac3988d36779", 0x29aee30, 94, 0x70f1e0cb7eb1cf6bull, Confidence::High, true, nullptr, 0x3332de0, "R20_H_ROUTING"},
    {"mi.port.out.clear", Role::Call, ".?AVPMidiOutput@Steinberg@@", 0, 0x43832d0, 43, 0x29aeef0, "10:cc42c0bc351fedeea108f928801f827376f07b4839781d742e1666b043fdbed9", 0x29aeef0, 147, 0xa8c3f6bb861dc0b5ull, Confidence::High, true, nullptr, 0x3332eb0, "R20_H_ROUTING"},
};
// An ordinary setter; the query inside it is there on 15 as well (owner decision of 2026-12-22).
static constexpr fixed::FixedTarget kFixed[] = {
    {"mi.channel", 0x2272a10, "10:93672404c352ffd152fdac415e2483b15bbe8e06172bcd9c2a4f1a1b6605c147", 258, 0x49c655c4f3034583ull, 0x1bd6350, 939, 11, 11, 11, 8, true,
     fixed::Evidence::StaticMatch15, nullptr, true, nullptr, 1, true, true},
};
static_assert(fixed::everyRowMeetsItsBar(kFixed), "a callable row must meet its bar");
}}  // namespace host16::signal_profile
