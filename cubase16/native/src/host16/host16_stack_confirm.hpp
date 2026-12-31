#pragma once
// R19-N2 (2026-12-22): the build-time data flags of the Instrument Stack reads / write. DATA ONLY; no code.
// The active release values come from host16_live_records. The offline harness still injects
// negative cases so missing facts in an older bridge cannot be reported as successful.
// kMembersConfirmed = false: inspect_project_track_tree serves "instrument_stacks": null with the reason below; the raw
// facts stay available as an AUDIT (the same op with :instrument_stacks=audit) for the live comparison that flips it.
// kCommandConfirmed = false: execute_16_command refuses the stack command (Project | Folding: Move Tracks To New
// Instrument Stack) by name, before any host call, with the observation that would settle it.
#include "host16_live_records.hpp"
namespace host16_stack_confirm {
constexpr bool kMembersConfirmed = host16_live::stack_members;   // R19-I: a recorded live observation only
constexpr const char* kMembersUnconfirmedReason = "instrument_stack_members_unconfirmed_on_live_host";
constexpr const char* kMembersResolver =
    "on a sandbox copy holding one Instrument Stack made by hand (2 layers: an instrument and a sampler track), "
    "inspect_project_track_tree:...:instrument_stacks=audit lists exactly that folder with interface_ok true, "
    "stack_midi_track found as its child (class MMidiTrackEvent), the two layer paths in the GUI's layer order, and every "
    "other folder with stack_midi_track null";
constexpr bool kCommandConfirmed = host16_live::stack_command && host16_live::stack_members;   // R19-I: a recorded live observation only
constexpr const char* kCommandUnconfirmedReason = "instrument_stack_command_unconfirmed_on_live_host";
constexpr const char* kCommandResolver =
    "after kMembersConfirmed: on a sandbox copy, two instrument tracks selected by hand, the user runs Project > Folding: "
    "Move Tracks To New Instrument Stack once from the menu; the audit then shows ONE new stack holding exactly the two "
    "tracks as layers, the undo history grows by exactly ONE entry, and one Edit > Undo restores the audit of before";
}  // namespace host16_stack_confirm
