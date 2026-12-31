#pragma once
// Moving and reordering insert effects (lane "presets"; inventory rows 216, 217, 218). Data only.
// 15 calls the stock transfer writer (p0_insert_move_native.inc:260 nativeMove). Its 16 twin 0x164b1b0 fails the bar (646, 49/47 calls).
// Its host caller qualifies: the slot folder's own handler of the message "ASlotDragging", which passes the writer the same eight
// arguments. The host builds that message itself in F.move.post (0x1c0ff30), the model for the order below.
// Numbers: sealed map results/r20-map/F-plugins/rows.json (F.move.*). Every row is checked again on the live image before use.
#include "../p0_insert_move_wire.hpp"
#include "host16_call_targets.hpp"
#include "host16_fixed_gate.hpp"
namespace host16_insert_move {
namespace calls = host16::calls;
using host16::fixed::Evidence;
constexpr host16::fixed::FixedTarget kFixed[] = {
    {"im.msg.ctor", 0x3a8b230, "10:654e0ba1917fc1c9abed4afde1d709c3899fbca1e46b95120dae62ef39699124", 144, 0x5e77fbe20431c65cull, 0x4555d10, 1000, 1, 1, 1, 6, true, Evidence::StaticMatch15, nullptr, true, nullptr, 0},
    {"im.msg.dtor", 0x3a8b490, "10:057eb9357ed6aa636b24af390ff3058622b2fff40186c2ec5e4493ca89733c27", 97, 0x1927c0cdbf09c179ull, 0x4555db0, 1000, 2, 2, 2, 3, true, Evidence::StaticMatch15, nullptr, true, nullptr, 0},
    {"im.drop", 0x1649db0, "10:f0c802b9e92377b51e764423ff35602090272c62ec9756d8a74af0335548aaa5", 935, 0x8d08813bb7477b67ull, 0x1d60dc0, 971, 25, 25, 25, 281, true, Evidence::StaticMatch15, nullptr, true, nullptr, 0},
};
static_assert(host16::fixed::everyRowMeetsItsBar(kFixed), "a callable row fails the bar recorded in its own numbers");
enum Fixed : unsigned { Ctor, Dtor, Drop };
// FMessage attribute set(name, object, false) on the view at +18h.
constexpr calls::CallTarget kSet = {"im.msg.set", calls::Role::Call, ".?AVFMessage@Steinberg@@", 24, 0x4825630, 2, 0x3a8b760, "10:b1f1545444ef02b2948198cbfe6496baa6d5645f7c9e05281b01068ba4affefd",
                                    0x3a8b760, 30, 0x29e4a2b44021f397ull, host16::Confidence::High, true, nullptr, 0, "r20_map_F_move_msgset"};
constexpr uint32_t kMessageView = 0x18, kMessageBytes = 0x40;
constexpr uint32_t kFolderInSlot = 0x30, kOrdinalInSlot = 0x280, kFlagsInSlot = 0x258, kRestricted = 0x40;   // F.slot.folder, F.slot.forbidden
constexpr unsigned kFolderMessageSlot = 22;            // F.move.folder: the entry that hands "ASlotDragging" to im.drop
constexpr uintptr_t kFolderMessageRva = 0x16405b0;
// Build-time record: true only after live item PM2 moved an effect and moved it back on a real Cubase 16.
constexpr bool kMoveObserved = true;
inline bool enabled() {
#ifdef HOST16_INSERT_MOVE_TEST_OPEN
    return HOST16_INSERT_MOVE_TEST_OPEN();
#else
    return kMoveObserved;
#endif
}
constexpr const char kNotObserved[] = "insert_slot_move_not_observed_on_16";
constexpr const char kResolver[] = "live items PM1 and PM2 of the presets lane";
inline bool receiptOpen = false;
inline uintptr_t receiptRoot = 0;
inline bool blocks(uintptr_t activeRoot) { return receiptOpen && (!activeRoot || activeRoot == receiptRoot); }
}  // namespace host16_insert_move
