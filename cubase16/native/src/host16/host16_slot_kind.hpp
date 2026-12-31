#pragma once
#include <cstdint>
#include "host16_live_records.hpp"
// What kind of slot a plug-in slot object is. 15: a slot is a channel strip slot only for native type 2 AND module category
// 4..9 (p0-slot-operations.inc, qualifyStripSetFx: +0x284 and +0x610). Live 16.0.5.174: an ordinary insert (StudioEQ on an
// audio track) reads type 2 and category 0 (results/astra-live32a2/window-02/batch/08-ax-binding.json), so type 2 alone says
// nothing. The caller still proves the slot itself: the channel's one "Inserts" folder, slot class, child and effect.
namespace host16_slot_kind {
constexpr uint32_t kCategoryInSlot = 0x610;
// Channel strip slots 0..5 are carried as 100..105 inside the bridge. Only the parsers of section=Strips and strip<N> make such a number.
constexpr int kStripBase = 100, kStripSlots = 6;
constexpr bool isStrip(int slot) { return slot >= kStripBase && slot < kStripBase + kStripSlots; }
// Track modulator slots (folder "Modulators", the same slot class): carried as 200.., made only by section=Modulators and modulator<N>.
constexpr int kModulatorBase = 200, kModulatorSlots = 16;
constexpr bool isModulator(int slot) { return slot >= kModulatorBase && slot < kModulatorBase + kModulatorSlots; }
inline bool modulatorParametersOpen() {
#ifdef HOST16_MODULATOR_PARAMETERS_TEST_OPEN
    return HOST16_MODULATOR_PARAMETERS_TEST_OPEN();
#else
    return host16_live::modulator_parameters;
#endif
}
inline bool modulatorParametersReadOpen() {
#ifdef HOST16_MODULATOR_PARAMETERS_READ_TEST_OPEN
    return HOST16_MODULATOR_PARAMETERS_READ_TEST_OPEN() || modulatorParametersOpen();
#else
    return host16_live::modulator_parameters_read || modulatorParametersOpen();
#endif
}
constexpr const char* kModulatorParametersClosed = "modulator_parameters_not_observed_on_16";
inline bool parametersClosed(int slot, bool write) { return isModulator(slot) && !(write ? modulatorParametersOpen() : modulatorParametersReadOpen()); }   // asked by every parser of a plug-in parameter request
constexpr int shown(int slot) { return isStrip(slot) ? slot - kStripBase : isModulator(slot) ? slot - kModulatorBase : slot; }
constexpr bool modulator(uint32_t type, uint32_t category) { return type == 2u && category == 10u; }
constexpr bool strip(uint32_t type, uint32_t category) { return type == 2u && category >= 4u && category <= 9u; }
}
