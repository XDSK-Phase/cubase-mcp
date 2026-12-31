#pragma once
// The four calls of a modulation write (Automation::Modulators::Service, interface at +0x10). Data only.
// Source: results/fable-parallel181/static/modulation-r1/map.json, sha256 9fd7550a0cfe06f23e3b97d10c1e29b7de97c11d49412de01e2711f282303525
// (sealed static reading of the 16.0.5.174 image; nothing of it was run live). Every row is checked again on the live service object (class, offset, vtable, slot, prefix pin, whole-body FNV-1a64).
// Slots 49 / 50, named by an older map row for depth / on-off, are NOT these gestures.
#include <cstddef>
#include <cstdint>
#include "host16_call_targets.hpp"
namespace host16_modulation_calls {
namespace calls = host16::calls;
struct Id { int64_t device; int32_t tag; int32_t pad; };
struct Pair { Id source, target; };
struct Connection {
    Pair pair; double depth; int32_t polarity; uint8_t active, pad2d[3]; uint8_t flag30, pad31[7]; void* reference;
};
static_assert(sizeof(Pair) == 0x20 && sizeof(Connection) == 0x40 && offsetof(Connection, depth) == 0x20 && offsetof(Connection, polarity) == 0x28 &&
              offsetof(Connection, active) == 0x2c && offsetof(Connection, flag30) == 0x30 && offsetof(Connection, reference) == 0x38, "Model::Connection");
using AddFn = int (*)(void*, const Pair*, bool testOnly);
using RemoveFn = void (*)(void*, const Pair*);
using UpdateFn = void (*)(void*, Connection*);
using ActivateFn = void (*)(void*, const Pair*, bool on);
using LoadFn = void (*)(void*, const void* classId, void* slot);          // SetFx of the slot with the host's own arguments for a modulator
using UnloadFn = bool (*)(void*, void* slot, bool testOnly);              // false = nothing removed (the plug-in may refuse)
constexpr int kAllowed = 6;
constexpr const char* resultMeaning(int r) {   // Cubase's own answers of slot 7
    return r == 6 ? "allowed" : r == 1 ? "connection_exists_already" : r == 2 ? "destination_is_not_part_of_the_channel" : r == 3 ? "parameter_cannot_be_modulated" :
           r == 4 ? "not_in_this_project" : r == 5 ? "vst2_parameter_cannot_be_modulated" : "refused_without_a_reason";
}
constexpr const char kClass[] = ".?AVService@Modulators@Automation@Steinberg@@";
enum Index : unsigned { Add, Remove, Update, Activate, Load, Unload };
constexpr calls::CallTarget kTargets[] = {
    {"mod.add", calls::Role::Call, kClass, 16, 0x42a9790, 7, 0x1c16b50, "10:8c7f36df3fa8fbcbb442341f167cb9c0e7c656f9026507ecce85b813b6ae4692", 0x1c16b50, 468, 0xc921e64e09d8c083ull, host16::Confidence::High, true, nullptr, 0, "modulation-r1"},
    {"mod.remove", calls::Role::Call, kClass, 16, 0x42a9790, 8, 0x1c14ff0, "10:27b2c872f5502ac07801f04ca9b2d544511ed7cdfc6289effe6e8db47f6ca828", 0x1c14ff0, 385, 0x8e48fde743bfe7c0ull, host16::Confidence::High, true, nullptr, 0, "modulation-r1"},
    {"mod.update", calls::Role::Call, kClass, 16, 0x42a9790, 9, 0x1c17830, "10:090bd9ce238c50ce1e6048b65cece764a14511e00c303f321d4353efc3d8ef69", 0x1c17830, 1320, 0xbe81a8817969ce68ull, host16::Confidence::High, true, nullptr, 0, "modulation-r1"},
    {"mod.activate", calls::Role::Call, kClass, 16, 0x42a9790, 11, 0x1c0a4a0, "10:50a7855658f80cb0c6b87cd209a087f6a01c87136211d6e6e49ebeb0a413a778", 0x1c0a4a0, 485, 0x98d7399bc796c879ull, host16::Confidence::High, true, nullptr, 0, "modulation-r1"},
    {"mod.load", calls::Role::Call, kClass, 16, 0x42a9790, 51, 0x1c0a6f0, "10:c5e98c0f7628361934372ece62c6eda39964edd4a3b3849ea1b2b72efeb7ae07", 0x1c0a6f0, 85, 0xd0f2be237637b556ull, host16::Confidence::High, true, nullptr, 0, "modulation-r1"},
    {"mod.unload", calls::Role::Call, kClass, 16, 0x42a9790, 52, 0x1c15480, "10:c3ef587b2a94da2e09326376166d776b53045d3afdcea9f52034859cc8574f84", 0x1c15480, 338, 0xc1e62dfae6d317cfull, host16::Confidence::High, true, nullptr, 0, "modulation-r1"},
};
// The open modulation steps: std::map<i64 device of the target channel, scope> at Service+0x88 (Service = interface - 0x10).
constexpr uintptr_t kScopeMap = 0x88 - 0x10, kScopeCount = 0x90 - 0x10;
}  // namespace host16_modulation_calls
