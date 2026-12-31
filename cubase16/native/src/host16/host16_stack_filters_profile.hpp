#pragma once
// Instrument Stack layer filters of Cubase 16.0.5.174: offsets, the code that embeds them, and the setters. DATA ONLY.
// Source: results/fable-parallel181/static/stack-filters-r1 and -r1b (map.json; SEAL.json of r1b sha256 196e230563faebc7e7e22d0d541f2344337911f9380c844997c891e5a4ac4e15),
// a static reading of the exe file. Nothing here was observed live. The path is the host's own, step by step:
//   folder +0x1e8 stack MIDI track -> +0x50 track data -> +0xc8 PMidiChannel -> +0x2be8[slot] "MIDI Modifiers" -> value objects
#include <cstdint>
#include "host16_call_targets.hpp"
#include "host16_live_records.hpp"
namespace host16_stack_filters {
namespace calls = host16::calls;
constexpr bool kReadObserved = host16_live::stack_filters_read, kSetObserved = host16_live::stack_filters_read && host16_live::stack_filters_set;
// Coordinator, 2026-12-28: a stack that plays through VstInstrumentMidiChannel has its own flag. Opens when LIVE-STEPS step 1 has recorded for the live stack: (a) its marks are one complete class set, (b) the target layer's automation_object reads none. Nothing else is a condition.
constexpr bool kSetDerivedObserved = kSetObserved && host16_live::stack_filters_set_derived;
// A transpose set as one edit: edit(true), set, edit(false), as the mixer path of this bridge and Cubase 15's write do it. Two steps, each closed until it was seen live:
// kEdit: LIVE-STEPS A (value_facts of the live transpose: form value, edit call the same, owner the layer's effect, flag clear).
// kRepair: LIVE-STEPS B (after a bracketed set the number in use is the stored one, and the new pitch is heard). Then an equal number may be sent once more.
constexpr bool kEditObserved = kSetObserved, kRepairObserved = kEditObserved;
constexpr const char* kReadClosed = "instrument_stack_layer_filters_not_yet_compared_with_a_live_cubase_16";
constexpr const char* kSetClosed = "instrument_stack_layer_filter_write_not_yet_observed_on_a_live_cubase_16";
constexpr const char* kReadResolver = "lane filters, LIVE-STEPS 1 and 2: the read shows the numbers of a split made by hand in Cubase's stack panel";
constexpr const char* kSetResolver = "lane filters, LIVE-STEPS 3 to 6: a set through the bridge is seen in Cubase's stack panel and its undo call restores it";

constexpr uint32_t kData = 0x50, kChannel = 0xc8, kEffects = 0x2be8, kSwitches = 0x1368, kSwitchStride = 0x40, kActive = 0xee0;
constexpr uint32_t kTranspose = 0xe98, kTarget[2] = {0x1080, 0x1088}, kRange[4] = {0x10b0, 0x10b8, 0x10c0, 0x10c8};   // key low, key high, velocity low, velocity high
constexpr uint32_t kInner = 0x48, kNumber = 0x40, kNoteNumber = 0x48, kSwitchState = 0x20, kSwitchBit = 0x100, kSwitchFace = 0x10;
constexpr int kWanted[2] = {4, 2};      // range 1 acts on the key, range 2 on the velocity
constexpr uint32_t kMidiTrackVt = 0x425d0b8, kTrackDataVt = 0x43dcb38, kChannelVt = 0x4276f70, kEffectVt = 0x43cbc00, kRangeVt = 0x43cc738, kNoteVt = 0x4249f58,
                   kIntVt = 0x419c750, kIntDefVt = 0x419caf8, kListVt = 0x419cea0, kValueVt = 0x4825c90, kValueFaceVt = 0x4825ec8;
struct Code { uint32_t rva; const char* hex; };
constexpr Code kCode[] = {   // every offset above as an operand of the host's own code; one that differs closes the read and the write
    {0x15ea080, "04:97354dc99cf2faf8093087276f865e2449dc753524bae5a456b6f5db7587d15d"}, {0x22649b0, "04:8910f7bce1a227b5dbd3401971b595c6843f7022a942b6656c15c13b70bd4f72"}, {0x1c80010, "07:4e066966113f8e3d90f3e910bb05153ee7e1b7c8f394777cc36beb87c689bddd"}, {0x27b8600, "08:486563811ffe4d3146d486c20f9cd8f76b5b1ee0e0aa723e556a37e53c6b5b19"}, {0x21fed6c, "07:e4edf769ba9007d069b855197ad5d798ccc20df166cbb0c746435e76189b486d"},
    {0x21fee0a, "07:990917e144f33fb5c04bc74181aba94371df1ca68dbb9a96e800c0e2911294c7"}, {0x21fee13, "07:91aa6d99583fc09ce104e0ad36ccf5317da7857a70a7217e879e358ede243f1a"}, {0x21fee1c, "07:adb39bbfffb0b8c9798191c9bd2ba319929ad5462d2648aaa0fdc861fc0fe378"}, {0x21fee25, "07:c6c41aefb11472448d8e0201f585443719d84e7ed7b2865948cbac7fb5722169"}, {0x21fee2e, "07:bdd8d995fcca7b8806697024918189b8b8debedb77958468335a7440c10da61f"},
    {0x21fee37, "07:26e36b21a2812e8906afdda8327c5e6ebb54a5f3f10745655375ef21da3ec8d0"}, {0x18bf270, "04:68b70ba1e6ad2356c69cac8e846649e599945994fa7690a0bf4af28fa25c24a5"}, {0x3aaa2f3, "04:3a1002614050d9ac4c1b08fa34077358665ba802d15f27f07ee21b2a98a7f7e5"}, {0x1741620, "04:c457a21475f0993cd612344db74fe1c4287440f229189a422307139bc254cd00"}, {0x3a916e0, "0a:862b93dfe7e8f1019a79a78ba3247d24e4c9c17ecbc0225c22265e12e7f1d3ee"},
    {0x231ebe6, "07:faad3c5740ab86cd8202528edfbe5d3fd6d6e494ec85e669f6d04a7de937421d"}, {0x231ec00, "0b:6cd781409da4078c7b2a26c622e43739e8d02ea9c29693e26451a39e07a943e0"}, {0x232de7c, "08:017b138bab49846cdc89855ab1b09f11ad0947092889505645c231e56e10cfac"},
    {0x23304e5, "06:3bc78bc09260739912bdbc98f984491b376b6b18619b22607905c1aa96d11994"}, {0x2335a56, "0a:03592cd2227ac5635cffbe4a5546d8979849467b85c213239e6c94017c696d5c"},   // the channel's own member table: "sendOn1".."sendOn8" = +0x1368 + slot * 0x40
    // static/stack-filters-r2, SEAL.json sha256 c3fd43d36b870626a1f2e0902c090bcce688f6b21ea3ee284873ac337711afa0:
    {0x27b7db2, "05:6c47e9fb6f03c1279669c1c8ce4618122656a4d6ff495fddb3612b6e866eec1d"}, {0x1aef583, "05:d4110942f3e66c34907e42be0816772e6da7c91b273c8e8ae13fb2e77e7dc4fe"}, {0x1aef422, "05:276c420eaab9361c01713c1b412eecc2b9fedcc94cba8e8ccb5db99842914e2f"},   // a stack's channel is VstInstrumentMidiChannel; both its constructors call the PMidiChannel one on the same pointer
    {0x232de49, "08:a65749fea1aa9eb938d3e8ba8a7b74aeae395d1cfabfc53959a485d9dc4df0be"}, {0x232dee2, "07:98f8e1a60d3d3644a8fb053968acadcfbcb42c8ffef6466c705e4a79bd744441"},                    // the re-sync (one body for both classes) uses the same effect and switch offsets
    {0x233dd55, "07:2abfcc4f0e0b55153f196700148c2df4cb7c7599da6476fff40cf716ea022ad0"}, {0x233b441, "07:c11d50b5ffc4961cb8a7923c2e3bb5617e487004020e6615f32c12b53a4c4b45"},   // owner +0x30f8, sends bypass +0x2ba1: reported only
    // static/stack-filters-r2b, SEAL.json sha256 cb5e13607e34e658d85f1fd53763eb8057fb21d962a77d6c4229b4d9be323353:
    {0x2998508, "07:8c00f882da0ebfd6c2d37c8a896cd929a78029ae0a5ed9b47835945a7b055923"},                                  // a device node's automation object +0xd0, the same for the effect and the channel: reported only
};
// The channel at track data +0xc8 (r2 MAP section 6): exactly one of these two sets of tables, never a mixture. VstInstrumentMidiChannel is PMidiChannel plus
// 0x100 bytes at its end, so every offset of this file holds for both. This list is for the stack filters only: an ordinary MIDI output keeps PMidiChannel alone.
constexpr uint32_t kFaces[3] = {0, 0x40, 0x48}, kOwner = 0x30f8, kBypass = 0x2ba1, kAutomation = 0xd0;
struct ChannelClass { const char* rtti; uint32_t vt[3]; };
constexpr ChannelClass kChannels[2] = {{".?AVPMidiChannel@Steinberg@@", {kChannelVt, 0x4277358, 0x42773c0}}, {".?AVVstInstrumentMidiChannel@Steinberg@@", {0x4278040, 0x4278428, 0x4278490}}};
// The number the note filter 0x2203a30 adds to a key: two instructions "add edi,[effect+0xeb0]" (static/stack-filters-r2c, C ranges, both rows open). Which register
// holds the effect: the same function loads the range targets of kTarget through its own copy (0x2203dd2: +0x1080, 0x2203e23: +0x1088).
// INFERRED, not proven: that this number is the layer's transpose, copied when Cubase applies the value (the rows for the copy are withdrawn, ERRATA-3).
// A difference here makes transpose_in_use null. It closes nothing.
constexpr uint32_t kTransposeInUse = 0xeb0;
constexpr Code kInUseCode[] = {{0x2203c01, "06:054c58f419a564a6b108924c046d531e1fb6fbd9def0e61ef9e877a2a4aa8bd0"}, {0x2203e93, "06:054c58f419a564a6b108924c046d531e1fb6fbd9def0e61ef9e877a2a4aa8bd0"}};
struct Getter { uint32_t vt, slot, rva; };
constexpr Getter kGetters[] = {   // the class answers with the number this file reads
    {kRangeVt, 28, 0x3aaa2f0}, {kNoteVt, 28, 0x1741620}, {kIntVt, 28, 0x18bf270}, {kIntDefVt, 28, 0x18bf270}, {kListVt, 28, 0x18bf270}, {kValueVt, 28, 0x3a916e0}, {kTrackDataVt, 51, 0x1c80010},
};
using SetInt = void (*)(void*, int);
enum Row : unsigned { Range, Note, Int, Transpose, Target };
// The layer switch has a setter too. It is not here: Cubase writes the switch again from the layer order, mute and solo (r1b MAP a.4), so a value set is lost.
constexpr calls::CallTarget kTargets[] = {
    {"sf.range.set", calls::Role::Call, ".?AVPTPRangeValue@Steinberg@@", 0, kRangeVt, 27, 0x3613d80, "10:be919f4c7095aecd8571161bf0344e101eef76f4af8c3ddba6d548b55f9810f7", 0x3613d80, 19, 0x37d0887ecd74abb0ull, host16::Confidence::High, true, nullptr, 0, "stack-filters-r1"},
    {"sf.range.key(internal)", calls::Role::Internal, ".?AVPMidiNoteValue@Steinberg@@", 0, kNoteVt, 27, 0x21cd6c0, "10:f0cad7352578e640ba4fc04441b93fbc05527fca9ed6dda864c4ec57be5ea455", 0x21cd6c0, 52, 0xe53ecdfdc8194353ull, host16::Confidence::High, false, nullptr, 0, "stack-filters-r1b"},
    {"sf.range.velocity(internal)", calls::Role::Internal, ".?AVIntValue@Binding@Steinberg@@", 0, kIntVt, 27, 0x2deb1f0, "10:f0cad7352578e640ba4fc04441b93fbc05527fca9ed6dda864c4ec57be5ea455", 0x2deb1f0, 52, 0x81bafd6b23c94293ull, host16::Confidence::High, false, nullptr, 0, "stack-filters-r1b"},
    {"sf.transpose.set", calls::Role::Call, ".?AVIntDefValue@Binding@Steinberg@@", 0, kIntDefVt, 27, 0x2deb1f0, "10:f0cad7352578e640ba4fc04441b93fbc05527fca9ed6dda864c4ec57be5ea455", 0x2deb1f0, 52, 0x81bafd6b23c94293ull, host16::Confidence::High, true, nullptr, 0, "stack-filters-r1b"},
    {"sf.target.set", calls::Role::Call, ".?AVStringListValue@Binding@Steinberg@@", 0, kListVt, 27, 0x2deb1f0, "10:f0cad7352578e640ba4fc04441b93fbc05527fca9ed6dda864c4ec57be5ea455", 0x2deb1f0, 52, 0x81bafd6b23c94293ull, host16::Confidence::High, true, nullptr, 0, "stack-filters-r1b"},
};
}  // namespace host16_stack_filters
