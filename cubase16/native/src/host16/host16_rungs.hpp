#pragma once
// R19-I (2026-12-22): the ONE rung table of the merged 16 write ladder (pure data + pure rules; no host access).
// Before this file every lane numbered its own rungs W5.. on its own copy of the ladder; the merged numbers are here, the
// old ones in handoff/notes/R19-I-integration.md. W1..W4 keep their numbers (client contract).
//
// Rules:
//  * W1..W4 are raised one step at a time, as before (R16-W1).
//  * A rung above W4 is a GRANT of its own (its report-only approval, a single-use nonce, its proof) on top of its base
//    rung: raising W5 (locators) does not grant W3 / W4, whose edit objects may be unconfirmed on this build. A write
//    needs exactly its own rung granted; no numeric "level >= n" shortcut exists.
//  * needsAggregate: the rung edits through the host's edit aggregate; it cannot be raised, approved or used until the
//    recorded live observations confirm the acquisition (host16_write_confirm.hpp).
//  * proofs (what each raise needs) keep the meaning the lanes gave them; where a lane's proof was only its neighbour in
//    that lane's private numbering, the proof of the rung's own base is used instead (stated in `proof`).
#include <stdint.h>
namespace host16_rungs {
enum Proof : unsigned char { kTransportRead, kHistoryRead, kCommandVerified, kNoteEditUndone, kBatchUndone, kAutomationPreview, kAutomationEditUndone,
                             kRenameUndone, kArrangementUndone, kTransportPosition, kSaveCopyVerified, kProofCount };
static constexpr const char* kProofNames[] = {"transport_read", "history_read", "command_verified", "note_edit_undone_exactly", "w4_edit_undone_exactly", "automation_preview_passed",
                                              "automation_edit_undone_by_receipt", "track_rename_undone_exactly", "arrangement_edit_undone_exactly",
                                              "project_transport_read", "save_project_copy_verified"};
static_assert(sizeof(kProofNames) / sizeof(kProofNames[0]) == kProofCount, "one name per proof");
struct Rung { unsigned level; const char* name; const char* operations; unsigned base; bool needsAggregate; Proof proof; const char* proofMissing; };
static constexpr Rung kRungs[] = {
    {0, "write_off", "", 0, false, kTransportRead, nullptr},
    {1, "w1_undo_history_read", "inspect_undo_history", 0, false, kTransportRead, "transport_read_at_level_3_must_pass_first"},
    {2, "w2_command_channel", "execute_16_command", 1, false, kHistoryRead, "inspect_undo_history_must_pass_first"},
    {3, "w3_midi_note_write", "apply_16_midi_edit (one Note row), undo_16_midi_edit", 2, true, kHistoryRead, "inspect_undo_history_must_pass_first"},
    {4, "w4_cc_and_batch", "apply_16_midi_edit (CC rows, batches)", 3, true, kHistoryRead, "inspect_undo_history_must_pass_first"},
    {5, "w5_transport", "set_transport_locators, set_transport_position, transport_play, transport_stop, transport_return_to_zero, set_transport_playback, transport_phrase_begin, undo_render_in_place", 2, false, kHistoryRead, "inspect_undo_history_must_pass_first"},
    {6, "w6_automation_point_write", "edit_channel_automation_points (one row), edit_channel_automation_curve, undo / redo / retain / reconcile_channel_automation_points, undo / retain / reconcile_channel_automation_curve", 4, true, kAutomationPreview, "an_automation_preview_must_pass_at_w4_first"},
    {7, "w7_automation_batch", "edit_channel_automation_points (batches)", 6, true, kAutomationPreview, "an_automation_preview_must_pass_at_w4_first"},
    {8, "w8_automation_lane_create", "ensure_channel_automation_lane (create), undo_channel_automation_lane (compensating remove)", 4, true, kHistoryRead, "inspect_undo_history_must_pass_first"},
    {9, "w9_track_rename", "rename_track_by_ref + retain / undo / acknowledge", 4, true, kHistoryRead, "inspect_undo_history_must_pass_first"},
    {10, "w10_global_track_add", "execute_16_command AddTrack|Chord, undo_16_track_command", 2, false, kHistoryRead, "inspect_undo_history_must_pass_first"},
    {11, "w11_arrangement_edit", "markers, MIDI parts (move, delete)", 9, true, kHistoryRead, "inspect_undo_history_must_pass_first"},
    {12, "w12_track_structure", "track reorder, move to folder (creating and removing tracks is refused by name)", 11, true, kHistoryRead, "inspect_undo_history_must_pass_first"},
    // R18-D..G (project lane). Four unrelated capabilities: each stands on W5 alone, so none needs another one's raise. Each is
    // single use (the call drops exactly this grant) and observes the sandbox given at a raise. Daily W14 may create a new WAV without a sandbox.
    {13, "w13_render_in_place", "start_render_in_place (sandbox project, sandbox output directory, single use)", 5, false, kTransportPosition, "this_project_transport_and_history_read_required"},
    {14, "w14_export", "start_headless_audio_export (new .wav only, single use, respects sandbox if bound)", 5, false, kTransportPosition, "this_project_transport_and_history_read_required"},
    {15, "w15_save_copy", "save_project_copy (sandbox, new file only, single use)", 5, false, kTransportPosition, "this_project_transport_and_history_read_required"},
    {16, "w16_save", "save_native_project (bound file inside the sandbox, single use)", 5, false, kSaveCopyVerified, "a_save_project_copy_must_be_verified_first"},
};
constexpr unsigned kMaxRung = sizeof(kRungs) / sizeof(kRungs[0]) - 1;
constexpr bool numbered() { for (unsigned i = 0; i <= kMaxRung; ++i) if (kRungs[i].level != i || (i && kRungs[i].base >= i)) return false; return true; }
static_assert(numbered(), "the table is indexed by its level; a base is below its rung");
// every rung standing on an aggregate rung is itself marked (a rung that can never be raised must say why)
constexpr bool aggregateClosed() { for (unsigned i = 1; i <= kMaxRung; ++i) if (kRungs[kRungs[i].base].needsAggregate && !kRungs[i].needsAggregate) return false; return true; }
static_assert(aggregateClosed(), "needsAggregate is inherited from the base rung");
static_assert(kMaxRung < 32, "grants are one 32-bit mask");
// grants: bit n = rung n is granted
constexpr uint32_t bit(unsigned n) { return 1u << n; }
constexpr unsigned highest(uint32_t grants) { unsigned n = 0; for (unsigned i = 1; i <= kMaxRung; ++i) if (grants & bit(i)) n = i; return n; }
constexpr uint32_t supported(uint32_t g) {   // a grant without its base goes
    for (unsigned i = 1; i <= kMaxRung; ++i) if ((g & bit(i)) && kRungs[i].base && !(g & bit(kRungs[i].base))) g &= ~bit(i);
    return g;
}
constexpr uint32_t keepUpTo(uint32_t grants, unsigned n) { return supported(grants & ((bit(n) << 1) - 1)); }   // a lowering: rungs above n go, and whatever stood on them
constexpr uint32_t without(uint32_t grants, unsigned n) { return supported(grants & ~bit(n)); }                 // a single-use rung spent by its call
}  // namespace host16_rungs
