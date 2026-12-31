// Separate P7 tables. No modification to any generated host profile.
namespace p7 {
static constexpr calls::CallTarget slots[] = {
    {"p7.cmd.categoryCount", calls::Role::Call, ".?AVGCommandManager@Steinberg@@", 24, 0x4714598, 9, 0x362d180, "0f:3c853cb490c42dfa57cad30a37c2ea2f42a1408ca4d3395e1052f6ab820e0d02", 0x362d180, 15, 0xf609a281ded1ab90ull, ::host16::Confidence::High, true, nullptr, 0x47a7a50, "p7_r20_a"},
    {"p7.cmd.categoryName", calls::Role::Call, ".?AVGCommandManager@Steinberg@@", 24, 0x4714598, 10, 0x367f650, "10:6dce5deedfd8a88c52fc6d1490c801cf99daa7814d15a193749c03f30113e343", 0x367f650, 72, 0xcedcb6a84e34fa09ull, ::host16::Confidence::High, true, nullptr, 0x47ac4c0, "p7_r20_a"},
    {"p7.cmd.memberCount", calls::Role::Call, ".?AVGCommandManager@Steinberg@@", 24, 0x4714598, 13, 0x367c570, "10:10215cb1e7835186896a2a951f3ef956e7efe89e7c4ac701470b2665f1475988", 0x367c570, 45, 0x3aab417b1305b9c9ull, ::host16::Confidence::High, true, nullptr, 0x47ac700, "p7_r20_a"},
    {"p7.cmd.memberName", calls::Role::Call, ".?AVGCommandManager@Steinberg@@", 24, 0x4714598, 14, 0x367f380, "10:dccebc76f713f3c651d27627e48bfd1c4db03257c4fc7cec33e0e22b26df47c3", 0x367f380, 98, 0xa9b76b87f5a454bdull, ::host16::Confidence::High, true, nullptr, 0x47ac740, "p7_r20_a"},
    {"p7.tr.setCycle", calls::Role::Call, ".?AVTransportDevice@Transport@Steinberg@@", 704, 0x4534360, 15, 0x2b4dcb0, "10:99a5e4ee61c1e474ccec22d396faae8b4e8869cf53d8e8299462c11dbb4cfe18", 0x2b4dcb0, 31, 0x7f878c1f056947a3ull, ::host16::Confidence::High, true, nullptr, 0x3452b80, "p7_r20_a"},
};
static constexpr unsigned catalogStages[] = {2,2,2,2};
static constexpr unsigned cycleStages[] = {5};
static const GateTable catalogGate = {slots, 4, nullptr, 0};
static const GateTable cycleGate = {slots + 4, 1, nullptr, 0};
static_assert(sizeof(slots)/sizeof(slots[0]) == 5, "P7 allows exactly four catalog methods and one Cycle setter");
static constexpr uintptr_t kTransportApiOffset = 704, kHold = 0x870;
} // namespace p7
