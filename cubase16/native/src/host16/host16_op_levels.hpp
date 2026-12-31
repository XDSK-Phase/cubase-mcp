#pragma once
#include "host16_track_management_switches.hpp"
// R19-I (2026-12-22): which switch and level every served operation needs (pure data, for inspect_write_ladder "operation_levels").
// The level checks themselves stay in the operations; the offline harness asks every row at level 0 and compares the answer.
// Refused operations are not listed here: they are printed from the lanes' own refusal tables ("refused_operations").
namespace host16_op_levels {
enum class Switch : unsigned char { None, Write, Mixer, Plugin, Modulation, ReadProbe };
enum class Also : unsigned char { None, StackCommand, NewPoint, AudioEdit, AudioToken, AudioPool };   // a condition beside the level, asked of its lane when the row is printed
struct Row { const char* operation; const char* form; Switch sw; unsigned level; Also also = Also::None; const char* never = nullptr; };
// form: which requests of the operation the row is for (nullptr = all); never: this form is refused at every level, with this reason
static constexpr const char* kSwitchOps[] = {nullptr, "set_write_level", "set_mixer_write_level", "set_plugin_parameter_level", "set_modulation_write_level", "set_read_chain_probe_level"};
static constexpr Row kRows[] = {
    {"inspect_write_ladder", nullptr, Switch::None, 0}, {"inspect_write_call_targets", nullptr, Switch::None, 0}, {"set_write_level", nullptr, Switch::None, 0},
    {"inspect_mixer_scopes", ":cross_check", Switch::ReadProbe, 2},
    {"inspect_undo_history", nullptr, Switch::Write, 1},
    {"execute_16_command", "Transport: To Left Locator, To Right Locator, Return to Zero", Switch::ReadProbe, 3},
    {"execute_16_command", "Transport Stop, Edit Undo / Redo", Switch::Write, 2},
    {"execute_16_command", "Move Tracks To New Instrument Stack", Switch::Write, 2, Also::StackCommand},
    {"execute_16_command", "AddTrack Chord", Switch::Write, 10},
    {"apply_16_note_expression_values", nullptr, Switch::Write, 4},
    {"apply_16_note_articulations", nullptr, Switch::Write, 4},
    {"assign_track_expression_map", nullptr, Switch::Write, 4},
    {"import_expression_map_file", nullptr, Switch::Write, 4},
    {"load_track_preset_file", nullptr, Switch::Write, 4},
    {"save_track_preset_file", nullptr, Switch::Write, 4},
    {"apply_16_note_expression_initialize", nullptr, Switch::Write, 4},
    {"apply_16_note_expression_fields", nullptr, Switch::Write, 4},
    {"apply_16_note_expression_collection", nullptr, Switch::Write, 4},
    {"plan_16_midi_edit", nullptr, Switch::Write, 1},
    {"apply_16_midi_edit", "one note row", Switch::Write, 3}, {"apply_16_midi_edit", "CC rows, batches", Switch::Write, 4}, {"undo_16_midi_edit", nullptr, Switch::Write, 3},
    {"inspect_audio_event_geometry", "explicit event raw geometry; formal methods only on qualified W2 builds", Switch::None, 0},
    {"inspect_audio_event_properties", nullptr, Switch::None, 0},
    // P9 b2 (host16_audio_import.inc): source files and the pool read call the host only at level 2 (files=1); the import and its
    // receipts are W11 and refused on this build until E-A2 (audio_pool_read) and the edit-acquisition records exist
    {"inspect_audio_event_source_files", "gated read calls (count, getAt) + memory paths", Switch::Write, 2}, {"inspect_wav_file_preflight", "Win32 file reads only (the 15 operation)", Switch::None, 0},
    {"inspect_audio_pool_state", "memory only (E-A2)", Switch::None, 0}, {"inspect_audio_pool_state", ":files=1 (pool row iterator and source-file reads per clip)", Switch::Write, 2},
    {"import_wav_to_track_headless", nullptr, Switch::Write, 11, Also::AudioPool},
    {"retain_wav_import", "readback calls the host", Switch::Write, 11, Also::AudioPool},
    {"undo_wav_import", nullptr, Switch::Write, 11, Also::AudioPool},
    {"reconcile_wav_import", "readback calls the host", Switch::Write, 11, Also::AudioPool},
    {"inspect_midi_edit_observations", "memory only", Switch::Write, 1}, {"inspect_midi_edit_observations", "call=e1|e1b|e8|a2", Switch::Write, 2},
    // transport and project (sandbox) operations
    {"inspect_project_windows", nullptr, Switch::None, 0},
    {"inspect_native_project_path", nullptr, Switch::None, 0}, {"inspect_project_history_tops", nullptr, Switch::None, 0},
    {"set_transport_cycle", nullptr, Switch::Write, 5},
    {"list_native_commands", nullptr, Switch::Write, 2}, {"query_command_state", nullptr, Switch::Write, 2},
    {"set_transport_locators", nullptr, Switch::Write, 5}, {"set_transport_position", nullptr, Switch::Write, 5}, {"transport_play", nullptr, Switch::Write, 5},
    {"transport_stop", nullptr, Switch::Write, 5}, {"transport_return_to_zero", nullptr, Switch::Write, 5}, {"set_transport_playback", nullptr, Switch::Write, 5},
    {"inspect_transport_playback", nullptr, Switch::None, 0}, {"transport_phrase_begin", nullptr, Switch::Write, 5},
    {"undo_render_in_place", nullptr, Switch::Write, 5},
    {"retain_render_in_place", nullptr, Switch::None, 0}, {"reconcile_render_in_place", nullptr, Switch::None, 0},
    {"poll_headless_audio_export", nullptr, Switch::None, 0},
    {"cancel_headless_audio_export", nullptr, Switch::None, 0}, {"inspect_headless_audio_export_signal_path", nullptr, Switch::None, 0},
    {"save_project_copy", nullptr, Switch::Write, 15}, {"save_native_project", nullptr, Switch::Write, 16},
    // automation
    {"preview_channel_automation_points", nullptr, Switch::Write, 1}, {"edit_channel_automation_points", "one existing point", Switch::Write, 6},
    {"edit_channel_automation_points", "batches of existing points", Switch::Write, 7}, {"edit_channel_automation_points", "a new point (from level 6; in a batch from level 7)", Switch::Write, 6, Also::NewPoint},
    {"undo_channel_automation_points", nullptr, Switch::Write, 6}, {"redo_channel_automation_points", nullptr, Switch::Write, 6},
    {"retain_channel_automation_points", nullptr, Switch::Write, 6}, {"reconcile_channel_automation_points", nullptr, Switch::Write, 6},
    {"undo_existing_automation_points", nullptr, Switch::None, 0}, {"redo_existing_automation_points", nullptr, Switch::None, 0},
    {"retain_existing_automation_points", nullptr, Switch::None, 0}, {"reconcile_existing_automation_points", nullptr, Switch::None, 0},
    {"ensure_channel_automation_lane", "the lane exists", Switch::Write, 1}, {"ensure_channel_automation_lane", "the lane is created", Switch::Write, 8},
    {"undo_channel_automation_lane", nullptr, Switch::Write, 8}, {"retain_channel_automation_lane", nullptr, Switch::Write, 1},
    {"reconcile_channel_automation_lane", nullptr, Switch::Write, 1}, {"inspect_channel_automation_lane_receipt", nullptr, Switch::Write, 1},
    {"edit_channel_automation_curve", nullptr, Switch::Write, 6}, {"undo_channel_automation_curve", nullptr, Switch::Write, 6},
    {"retain_channel_automation_curve", nullptr, Switch::Write, 6}, {"reconcile_channel_automation_curve", nullptr, Switch::Write, 6},
    // tracks, markers, parts (a receipt operation needs no level: a receipt is never stranded)
    {"inspect_track_creation_configurations", nullptr, Switch::None, 0},
    {"inspect_project_track_color", "index and color property presence only, independent profile", Switch::Write, 2, Also::None, host16_track_management::kColorBlock},
    {"rename_track_by_ref", nullptr, Switch::Write, 9}, {"undo_track_rename_by_ref", nullptr, Switch::Write, 9},
    {"retain_track_rename_by_ref", nullptr, Switch::None, 0}, {"acknowledge_unverified_track_rename_by_ref", nullptr, Switch::None, 0},
    {"undo_16_track_command", nullptr, Switch::Write, 10}, {"inspect_track_write_coverage", nullptr, Switch::None, 0},
    {"create_marker", nullptr, Switch::Write, 11}, {"edit_marker", nullptr, Switch::Write, 11}, {"delete_marker", nullptr, Switch::Write, 11}, {"undo_marker_edit", nullptr, Switch::Write, 11},
    {"retain_marker_edit", nullptr, Switch::None, 0}, {"acknowledge_unverified_marker_edit", nullptr, Switch::None, 0},
    {"preview_delete_midi_parts", nullptr, Switch::None, 0}, {"inspect_deleted_midi_parts_receipt", nullptr, Switch::None, 0},
    {"delete_midi_parts", nullptr, Switch::Write, 11}, {"control_deleted_midi_parts", "undo", Switch::Write, 11}, {"control_deleted_midi_parts", "retain, abandon", Switch::None, 0}, {"move_midi_parts_by_delta", nullptr, Switch::Write, 11},
    {"edit_midi_part_geometry", "action=move", Switch::Write, 11},
    {"undo_midi_part_geometry", nullptr, Switch::Write, 11}, {"retain_midi_part_geometry", nullptr, Switch::None, 0},
    // audio events (P9 batch 1)
    {"inspect_audio_event_geometry_receipt", nullptr, Switch::None, 0}, {"inspect_audio_event_properties_receipt", nullptr, Switch::None, 0}, {"inspect_deleted_audio_events_receipt", nullptr, Switch::None, 0}, {"inspect_duplicate_audio_event_receipt", nullptr, Switch::None, 0}, {"inspect_audio_event_fades_receipt", nullptr, Switch::None, 0}, {"inspect_crossfade_receipt", nullptr, Switch::None, 0}, {"inspect_split_audio_event_receipt", nullptr, Switch::None, 0},
    {"edit_audio_event_geometry", nullptr, Switch::Write, 11, Also::AudioEdit}, {"edit_audio_event_properties", nullptr, Switch::Write, 11, Also::AudioEdit}, {"delete_audio_events", nullptr, Switch::Write, 11, Also::AudioEdit}, {"duplicate_audio_event", nullptr, Switch::Write, 11, Also::AudioEdit},
    {"retain_audio_event_geometry", nullptr, Switch::None, 0}, {"retain_audio_event_geometry_owned", nullptr, Switch::None, 0}, {"undo_audio_event_geometry", nullptr, Switch::Write, 11, Also::AudioEdit}, {"acknowledge_unverified_audio_event_geometry", nullptr, Switch::None, 0},
    {"retain_audio_event_properties", nullptr, Switch::None, 0}, {"undo_audio_event_properties", nullptr, Switch::Write, 11, Also::AudioEdit}, {"acknowledge_unverified_audio_event_properties", nullptr, Switch::None, 0},
    {"retain_deleted_audio_events", nullptr, Switch::None, 0}, {"undo_deleted_audio_events", nullptr, Switch::Write, 11, Also::AudioEdit}, {"acknowledge_unverified_audio_event_delete", nullptr, Switch::None, 0},
    {"retain_duplicate_audio_event", nullptr, Switch::None, 0}, {"undo_duplicate_audio_event", nullptr, Switch::Write, 11, Also::AudioEdit}, {"acknowledge_unverified_audio_event_duplicate", nullptr, Switch::None, 0},
    // audio events (P9 batch 2: fades, crossfade, split)
    {"edit_audio_event_fades", nullptr, Switch::Write, 11, Also::AudioEdit}, {"retain_audio_event_fades", nullptr, Switch::None, 0}, {"undo_audio_event_fades", nullptr, Switch::Write, 11, Also::AudioEdit}, {"acknowledge_unverified_audio_event_fades", nullptr, Switch::None, 0},
    {"create_crossfade", nullptr, Switch::Write, 11, Also::AudioEdit}, {"retain_crossfade", nullptr, Switch::None, 0}, {"undo_crossfade", nullptr, Switch::Write, 11, Also::AudioEdit}, {"acknowledge_unverified_crossfade", nullptr, Switch::None, 0},
    {"split_audio_event", nullptr, Switch::Write, 11, Also::AudioEdit}, {"retain_split_audio_event", nullptr, Switch::None, 0}, {"undo_split_audio_event", nullptr, Switch::Write, 11, Also::AudioEdit}, {"acknowledge_unverified_audio_event_split", nullptr, Switch::None, 0},
    {"inspect_audio_event_fades", nullptr, Switch::Write, 2, Also::AudioToken},
    {"inspect_project_folder_roles", nullptr, Switch::Write, 12},
    {"reorder_project_tracks", nullptr, Switch::Write, 12}, {"move_tracks_to_folder", nullptr, Switch::Write, 12}, {"undo_project_track_move", nullptr, Switch::Write, 12},
    {"retain_project_track_move", nullptr, Switch::None, 0}, {"acknowledge_unverified_project_track_move", nullptr, Switch::None, 0},
    // mixer values
    {"inspect_mixer_write_ladder", nullptr, Switch::None, 0}, {"inspect_mixer_write_targets", nullptr, Switch::None, 0}, {"set_mixer_write_level", nullptr, Switch::None, 0},
    {"set_channel_parameter", "mode g (read)", Switch::None, 0}, {"set_channel_parameter", "mode r (write; the keys inspect_mixer_write_targets lists as fields, not fields_refused)", Switch::Mixer, 1},
    {"set_channel_parameter", "mode s (display text)", Switch::Mixer, 1, Also::None, "display_text_mode_not_wired_on_16"}, {"set_mixer_field_raw", nullptr, Switch::Mixer, 1},
    {"set_mixer_volume_db", nullptr, Switch::Mixer, 1}, {"set_mixer_solo_transition", nullptr, Switch::Mixer, 1}, {"set_insert_slot_bypass", nullptr, Switch::Mixer, 1},
    {"set_insert_slot_power", nullptr, Switch::Mixer, 1}, {"inspect_insert_slot_controls", nullptr, Switch::None, 0}, {"inspect_mixer_routing_destinations", nullptr, Switch::None, 0},
    {"inspect_mixer_channel_meter", "channel or page", Switch::None, 0},
    {"inspect_mixer_channel_meters", "channel or page", Switch::None, 0},
    {"inspect_master_loudness", "metadata audit=1 only", Switch::None, 0},
    {"inspect_midi_track_io", "read only", Switch::None, 0},
    {"inspect_midi_track_routing", "read only", Switch::None, 0},
    {"midi_output_routing", "read only without snapshot/destinations", Switch::None, 0},
    {"vst_instrument_output_routing", "F2 slot memory audit only without snapshot/destinations", Switch::None, 0},
    {"inspect_plugin_sidechain_activation", "read only with explicit insert scope", Switch::None, 0},
    {"inspect_plugin_sidechain_endpoints", "count and activation audit only", Switch::None, 0},
    {"inspect_mixconsole_history", nullptr, Switch::None, 0}, {"undo_mixconsole_step", nullptr, Switch::Mixer, 2}, {"redo_mixconsole_step", nullptr, Switch::Mixer, 2},
    // P3: memory observations only (no registry/SDK call and no write).
    {"inspect_plugin_registry", nullptr, Switch::None, 0}, {"inspect_instrument_load", nullptr, Switch::None, 0},
    {"inspect_instrument_slot", nullptr, Switch::None, 0}, {"inspect_plugin_state_binding", nullptr, Switch::None, 0},
    // plug-in parameters (the plug-in's own code runs)
    {"inspect_master_loudness_h3", "existing BigMeter controller, observation only", Switch::Plugin, 1},
    {"inspect_plugin_parameter_ladder", nullptr, Switch::None, 0}, {"inspect_plugin_parameter_targets", nullptr, Switch::None, 0}, {"set_plugin_parameter_level", nullptr, Switch::None, 0},
    {"inspect_plugin_parameters", nullptr, Switch::Plugin, 1}, {"inspect_plugin_parameter_values", nullptr, Switch::Plugin, 1},
    {"inspect_plugin_program_lists", nullptr, Switch::Plugin, 1}, {"inspect_plugin_state_snapshot", nullptr, Switch::Plugin, 1},
    {"inspect_insert_preset_targets", nullptr, Switch::Plugin, 2}, {"apply_insert_preset", nullptr, Switch::Plugin, 2}, {"set_plugin_parameter", nullptr, Switch::Plugin, 2},
    // modulators
    {"inspect_track_modulators", nullptr, Switch::None, 0}, {"inspect_modulation_routings", nullptr, Switch::None, 0}, {"inspect_modulation_write_targets", nullptr, Switch::None, 0},
    {"set_modulation_step_wait", nullptr, Switch::None, 0}, {"set_modulation_write_level", nullptr, Switch::None, 0}, {"set_modulation_routing", nullptr, Switch::Modulation, 1}, {"add_modulation_routing", nullptr, Switch::Modulation, 1},
    {"remove_modulation_routing", nullptr, Switch::Modulation, 1}, {"set_modulation_routing_active", nullptr, Switch::Modulation, 1},
};
}  // namespace host16_op_levels
