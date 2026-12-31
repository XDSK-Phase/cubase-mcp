#pragma once
// R17-I / R19-I: the build-time data switch of every rung that edits through the host's edit aggregate (PProjectEdit):
// W3, W4, W6..W9, W11, W12 (host16_rungs.hpp needsAggregate). Data only; no request, approval, nonce or level can change it.
//
// It is on only when this build carries recorded live observations (host16_live_records.hpp, generated from
// tools/live_records16.json) of the three gated calls E1 (a fresh PProjectEdit@16 per broker lookup), E1b (detached note /
// controller events) and E8 (the part's MEditContext), AND the six memory-only observations of R16-S8 4.1 are recorded
// (tools/live_observations16.json -> host16_write_profile.hpp kAcquisitionConfirmed). The bridge makes the three calls only in the explicit
// observation request inspect_midi_edit_observations:call=<e1|e1b|e8|a2>, which submits nothing.
#include "host16_live_records.hpp"
#include "host16_write_profile.hpp"
namespace host16_write_confirm {
constexpr bool kEditObjectAcquisitionConfirmed = host16_live::e1_edit_aggregate && host16_live::e1b_detached_events && host16_live::e8_part_context && host16::write_profile::kAcquisitionConfirmed;
constexpr const char kEditUnconfirmedReason[] = "edit_object_acquisition_unconfirmed";
constexpr const char kEditUnconfirmedResolver[] =
    "one live window: inspect_midi_edit_observations (six memory observations, recorded in tools/live_observations16.json) and inspect_midi_edit_observations:call=e1, e1b, e8 (gated calls, nothing submitted, recorded in tools/live_records16.json), then a new build";
}  // namespace host16_write_confirm
