#pragma once
// Generated from R20-F. All entries are MEMORY proofs only, with zero callable slots.
namespace facts {
static constexpr calls::CallTarget targets[] = {
    {"f.desc.maxinst", calls::Role::Memory, ".?AVFComponentDescription@Steinberg@@", 16, 0x44d6f60, 3, 0x1741610, "04:7e6bda0a031f94dbe8477fe3ce3ba2b7e3d761a050d55625bc7d92212670e60c", 0x1741610, 4, 0x1da58ef6ffbd5a78ull, host16::Confidence::High, false, nullptr, 0x1981680, "R20-F-read-only"},
    {"f.desc.subcat", calls::Role::Memory, ".?AVFComponentDescription@Steinberg@@", 16, 0x44d6f60, 14, 0x29dcf60, "10:a2ce21832147aa54ba5c8c7cc64ac72fa3cb0da468c2c2eaca23b1c81f4b7ca7", 0x29dcf60, 47, 0x0ad0088941ae93b2ull, host16::Confidence::High, false, nullptr, 0, "R20-F-read-only"},
    {"f.desc.enabled", calls::Role::Memory, ".?AVFComponentDescription@Steinberg@@", 16, 0x44d6f60, 16, 0x1881fe0, "10:f9397b9f82efe020d8398741e471bf9a481d3a3cd7bf35fbb94023be1824c0d9", 0x1881fe0, 20, 0xc1c174149fe8a66cull, host16::Confidence::High, false, nullptr, 0, "R20-F-read-only"},
    {"f.device.cid", calls::Role::Memory, ".?AVVstCtrlInternalEffect@Steinberg@@", 0, 0x437d398, 135, 0x2b84260, "10:92b7d2b067fa262e6c399adb4f12d2d042ea723dd3d7906c8bee3336d5cec342", 0x2b84260, 37, 0x92f71d6f1fe8aacfull, host16::Confidence::High, false, nullptr, 0x34a5d10, "R20-F-read-only"},
    {"f.slot.device.insert", calls::Role::Memory, ".?AVAPluginSlot@Steinberg@@", 0, 0x41aa378, 117, 0x16319e0, "08:60506c35c788b974ef54a94835f441ad93a371152fad6517a99085239042dacb", 0x16319e0, 8, 0xb50ad304a7c569c2ull, host16::Confidence::High, false, nullptr, 0x1d4ee00, "R20-F-read-only"},
    {"f.slot.device.synth", calls::Role::Memory, ".?AVASynthSlot@Steinberg@@", 0, 0x41b1758, 117, 0x16319e0, "08:60506c35c788b974ef54a94835f441ad93a371152fad6517a99085239042dacb", 0x16319e0, 8, 0xb50ad304a7c569c2ull, host16::Confidence::High, false, nullptr, 0x1d4ee00, "R20-F-read-only"},
    {"f.channel.synthslot.instrument", calls::Role::Memory, ".?AVVstInstrumentChannel@Steinberg@@", 0, 0x42776a0, 158, 0x1a45d20, "10:7b80c34986ca625a93d846cbdd12b092d09706e59c4f8416c510c39592fddb2d", 0x1a45d20, 19, 0xa7bd2b3736325a35ull, host16::Confidence::High, false, nullptr, 0x1f913f0, "R20-F-read-only"},
    {"f.channel.synthslot.sampler", calls::Role::Memory, ".?AVVstSamplerChannel@Steinberg@@", 0, 0x4337118, 158, 0x1a45d20, "10:7b80c34986ca625a93d846cbdd12b092d09706e59c4f8416c510c39592fddb2d", 0x1a45d20, 19, 0xa7bd2b3736325a35ull, host16::Confidence::High, false, nullptr, 0x1f913f0, "R20-F-read-only"},
    {"f.channel.synthslot.drum", calls::Role::Memory, ".?AVVstDrumChannel@DrumTrack@Steinberg@@", 0, 0x425b7f0, 158, 0x1a45d20, "10:7b80c34986ca625a93d846cbdd12b092d09706e59c4f8416c510c39592fddb2d", 0x1a45d20, 19, 0xa7bd2b3736325a35ull, host16::Confidence::High, false, nullptr, 0x1f913f0, "R20-F-read-only"},
    {"f.slot.forbidden", calls::Role::Memory, ".?AVAPluginSlot@Steinberg@@", 0, 0x41aa378, 127, 0x1632870, "0c:adb553f78923f0e044da1e023d693a2953111fefd2df3db9e90f0fe6bccccbf4", 0x1632870, 12, 0xe716701041acd210ull, host16::Confidence::High, false, nullptr, 0x1d4f0d0, "R20-F-read-only"},
};
enum Index : unsigned { MaxInstances, Subcategory, Enabled, DeviceCID, InsertDevice, SynthDevice,
                        InstrumentChannel, SamplerChannel, DrumChannel, InsertRestricted };
constexpr uintptr_t registry = 0x599ca28, registryVt = 0x4827228;
constexpr uintptr_t descriptorVt = 0x44d6e78, descriptorView = 0x44d6f60;
constexpr uintptr_t pluginVt = 0x48276a8, pluginView = 0x4827790;   // FPluginComponent: 859 of 1023 descriptors of a real Cubase 16 (c-03, 022-G1)
constexpr const char pluginClass[] = ".?AVFPluginComponent@Steinberg@@";
constexpr uintptr_t fuidVt = 0x418c4d8;
constexpr uintptr_t componentOffset = 0x5a8, controllerOffset = 0x5b0;
constexpr uintptr_t handler2Vt = 0x437db18;
}  // namespace facts
