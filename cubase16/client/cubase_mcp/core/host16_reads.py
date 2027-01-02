"""Cubase 16 read path behind the EXISTING read tools. No new tool and no 16-only entry point: the facade methods the
model already calls on Cubase 15 come here when the census meets a read-chain bridge (core/host._census ->
ReadChainOnly), and return the 15 result shape.

R11-C4: arrangement_read, midi_read_notes, midi_read_controls (root-track MIDI parts in ticks).
R16-C5: the R15 bridge's level-0 memory reads, each used only when the bridge's availability table enables it:
  inspect_time_grid / inspect_tempo_map   meter + tempo map (15 reply shape; parsed by the 15 ScoreGrid / TempoMap)
                                          -> bar.beat.16th.tick positions and seconds in every read below
  inspect_project_track_tree              the nested track tree (15 node shape): folders, part names, audio items
  inspect_project_track_row_selection     selected tracks
  inspect_audio_events_all                audio events (mute, raw geometry; seconds not converted on 16)
  inspect_marker_tracks                   marker tracks (names, ids, types; seconds not converted on 16)
  inspect_channel_automation_lane / inspect_mixer_automation_lane_candidates   lanes; points only when the bridge
                                          serves them (its confirmation flags), never guessed
  inspect_mixer_channel_state / _overview_mixer_state / inspect_mixer_scopes / inspect_project_track_mixer_identity
                                          the channel census, the live send slot count, insert/send scopes and the
                                          track -> channel join; every control VALUE is unavailable on 16 (named)
R18-E: a value cell the bridge serves (`available` true, R16-D2 once confirmed live) is used and the field drops out of
`unavailable_on_build`; mixer scopes are paged to the end (R16-N12 cursor / next_cursor) and an incomplete census says
why; a listed subset of automation points is shown as such (points_incomplete_reason).
Which operations exist is decided by the bridge (status.availability.enabled_operations minus read_chain rows marked
disabled), never by a client-side build list: a newer 16 bridge build is used for what it enables.

Every field the bridge cannot serve is returned as None and named in `unavailable_on_build` (field -> reason with the
bridge's own reason code and what to use instead) - never 0, never silently missing. Writes and every other project
operation stay refused with ReadChainOnly before anything is sent: the real reason, that nothing was sent, what does
work, and the alternatives (Cubase 15, by hand, or a later bridge build).
"""
from __future__ import annotations

from dataclasses import replace as _replace
import math
import re

from .mailbox import BridgeError, MailboxSession

GATE = "inspect_native_project_activation_gate"
ACTIVATION = "inspect_native_project_activation"
TREE = "inspect_project_track_tree"
READ = "read_midi_parts"
READ_OPS = (ACTIVATION, TREE, READ)
GRID = "inspect_time_grid"
TEMPO = "inspect_tempo_map"
SELECTION = "inspect_project_track_row_selection"
AUDIO = "inspect_audio_events_all"
MARKERS = "inspect_marker_tracks"
LANE = "inspect_channel_automation_lane"
LANES = "inspect_mixer_automation_lane_candidates"
MIXER = "inspect_mixer_channel_state"
MIXER_OVERVIEW = "inspect_overview_mixer_state"
SCOPES = "inspect_mixer_scopes"
JOIN = "inspect_project_track_mixer_identity"
TRANSPORT = "inspect_native_transport_positions"
COLUMNS = ["event_id", "kind", "channel", "data1", "data2_normalized", "tick", "length_tick", "bbt", "seconds",
           "length_seconds", "release_byte", "note_expression", "muted"]
REQUEST_PARTS = 64          # the bridge's per-request part bound (R9-N10 §1)
SECONDS_SOURCES = ("tempo_map_replica_host_cache_confirmed", "tempo_map_replica_fixed_tempo",
                   "tempo_map_replica_bridge_recomputed")
_HEX = re.compile(r"[1-9a-f][0-9a-f]{0,15}", re.ASCII)
_PART_ID = re.compile(r"[1-9][0-9]*\.[1-9][0-9]*\.[0-9a-f]+\.[0-9a-f]+", re.ASCII)
_MIXER_ID = re.compile(r"[1-9][0-9]*\.[1-9][0-9]*\.[0-9a-f]+\.[0-9a-f]{1,16}-[1-9][0-9]{0,9}", re.ASCII)
_CHANNEL = re.compile(r"[0-9a-f]{1,16}-[1-9][0-9]{0,9}", re.ASCII)
_FIELD_REASON = re.compile(r"([A-Za-z0-9_.]+):(.+)", re.ASCII)
# The existing tools that answer on a read-chain host, by the operations each needs (all must be enabled).
TOOL_OPS = (
    ("arrangement_read", (ACTIVATION, TREE)),
    ("midi_read_notes / midi_read_controls", READ_OPS),
    ("project_overview", (ACTIVATION, TREE)),
    ("transport_read", (ACTIVATION, GRID)),
    ("mixer_read", (ACTIVATION, MIXER)),
    ("automation_read", (ACTIVATION, TREE, LANE)),
    ("audio_event_read", (ACTIVATION, TREE, AUDIO)),
)


def enabled_operations(status: dict) -> set[str]:
    availability = status.get("availability") if isinstance(status.get("availability"), dict) else {}
    ops = {o for o in availability.get("enabled_operations") or [] if isinstance(o, str)}
    chain = status.get("read_chain") if isinstance(status.get("read_chain"), dict) else {}
    for row in chain.get("operations") or []:
        if isinstance(row, dict) and row.get("enabled") is False:
            ops.discard(row.get("operation"))
    return ops


def working_tools(enabled: set[str]) -> list[str]:
    return [tool for tool, ops in TOOL_OPS if all(op in enabled for op in ops)]


def modulation_parts(chain: dict) -> tuple[str, dict]:
    """(one word for connecting, {kind of edit: word}). One flag per kind of edit; an older bridge reports only add, set and remove together."""
    flags = chain.get("plugin_features") if isinstance(chain.get("plugin_features"), dict) else {}
    word = lambda key: {True: "open", False: "not_opened_yet"}.get(flags.get(key), "unknown") if type(flags.get(key)) is bool else "unknown"
    parts = {verb: word(f"modulation_{verb}_v1") for verb in ("add", "set", "remove", "active")}
    kinds = set(parts.values())
    if kinds == {"unknown"}:
        whole = word("modulation_write_v1")
        return whole, {**dict.fromkeys(("add", "set", "remove"), "open"), "active": "unknown"} if whole == "open" else parts
    return kinds.pop() if len(kinds) == 1 else "partly_open" if "open" in kinds else "partly_reported", parts


def modulator_status(chain: dict) -> dict:
    """What this very bridge reports about track modulators. "unknown": it does not say."""
    flags = chain.get("plugin_features") if isinstance(chain.get("plugin_features"), dict) else {}

    def word(key):
        field = flags.get(key)
        return "open" if field is True else "not_opened_yet" if field is False else "unknown"
    parameters = word("modulator_parameters_v1")
    if parameters != "open" and flags.get("modulator_parameters_read_v1") is True:
        parameters = "read_only"
    connect, parts = modulation_parts(chain)
    sidechain = word("sidechain_connect_v1")
    mix = chain.get("mixer_write")
    assign = mix.get("routing_assign_open") if isinstance(mix, dict) else None
    if assign is False:
        sidechain = "not_opened_yet"
    elif sidechain == "open" and assign is not True:
        sidechain = "unknown"
    if sidechain == "open" and flags.get("modulation_read_v1") is not True:
        sidechain = "unknown"  # An older bridge may only report insert support.
    return {"read": word("modulation_read_v1"), "connect": connect, **({"connect_parts": parts} if len(set(parts.values())) > 1 else {}), "load": word("modulator_slots_v1"),
            "parameters": parameters, "sidechain": sidechain,
            "move": word("modulator_slot_move_v1"),
            "curve": _modulator_preset_status(chain, flags),
            "script": _modulator_preset_status(chain, flags),
            **({"apply_preset": _modulator_preset_status(chain, flags)} if "sdk_modulator_apply_v1" in flags else {})}


def _modulator_preset_status(chain, flags):
    life = chain.get("plugin_lifecycle")
    life = life if isinstance(life, dict) else {}
    needed = (flags.get("sdk_modulator_apply_v1"), flags.get("sdk_snapshot_v1"),
              flags.get("sdk_insert_apply_v1"), flags.get("modulator_parameters_v1"),
              life.get("state_binding_audit"), life.get("report_only"))
    if any(v is False for v in needed):
        return "not_opened_yet"
    return "open" if all(v is True for v in needed) else "unknown"


_CONNECT_WORDS = {"add": "connecting it", "set": "changing the depth or polarity of a connection", "active": "switching a connection on or off",
                  "remove": "removing a connection"}
_BY_HAND = (("plugin_remove", "By hand: remove the modulator in the channel's Modulators section."),
            ("remove_modulation_routing", "By hand: remove the connection in the channel's Modulators section."),
            ("set_modulation_routing", "By hand: change the connection in the channel's Modulators section."),
            ("plugin_parameters", "By hand: set the modulator in the channel's Modulators section."),
            ("automation_", "By hand: automate the modulator's setting in Cubase."))
_DRAWN = ("Without a modulator the same movement can be drawn now, in one cubase_batch. Switch Read on first for the track that holds the lane, so that the "
          "points stay one undo; Read itself stays on after that undo: mixer_edit(edits=[{'channel':<channel>,'automation_read':True}]), then automation_edit(target='plugin_parameter', "
          "plugin_id=<its plug-in>, parameter_id=<its ID or title>, action='add_points', points=[{'offset':0,'normalized':0.2,'curve_shape':'bezier'},"
          "{'offset':'0.4 beats','normalized':0.8},{'offset':'470 ticks','normalized':0.8}], repeat={'every':'1 beats','count':16}, position='1:1'): low on the "
          "beat, back at 0.4 beats, held until just before the next (a beat of 480 ticks). 0.8 stands for the parameter's present resting value, 0.2 for the ducked "
          "one: read the present value first. For the channel's fader: target='channel_lane', channel=<channel>, parameter_key='volume', and in every point 'db' with "
          "a level in dB instead of 'normalized', for example 'db':-9 for the dip and 'db':0 for a fader that rests at 0 dB.")
_PUMP = ("For a pump choose a saw-type wave instead of Sine: Saw or Ramp, which of them falls over the beat is not known, so take the other if it swells into the beat. For a certain "
         "shape use the Step Modulator, its connection left bipolar: step value 0 is the resting level, 1 with a negative depth the dip (not seen live). With the LFO make the connection unipolar with a negative depth, small at first: depth is "
         "a share of the fader's travel, not dB (inferred). To follow another track use an Envelope Follower with its side-chain on and that track as "
         "source; its Attack is 1 ms per percent and its Release 15 ms per percent (150 ms = 10 %; read in code, not seen live). ")
_COMPRESSOR = "plugin_load a compressor on this channel, then sidechain_connect from that track. "


def modulator_by_hand(only, what: str = "") -> str:
    """For every refusal around track modulators: what is closed here in one go, the way by hand for what was asked, and what works today.
    What a bridge does not report is said to be unreported, never closed."""
    chain = (getattr(only, "status", None) or {}).get("read_chain") or {}
    state, (_, parts) = modulator_status(chain), modulation_parts(chain)
    words = [(state["load"], "loading a modulator"), (state["parameters"], "setting it")] + (
        [(state["connect"], "connecting it")] if state["connect"] not in ("partly_open", "partly_reported") else [(parts[k], text) for k, text in _CONNECT_WORDS.items()])
    shut = [text for now, text in words if now in ("not_opened_yet", "read_only")]
    silent = [text for now, text in words if now == "unknown"]
    told = (f"Closed on this build: {', '.join(shut)}. " if shut else "") + (f"Not reported by this bridge: {', '.join(silent)}. " if silent else "")
    for key, text in _BY_HAND:
        if key in what:
            return told + text
    if not told:
        return "By hand: the Modulators section of the channel."
    today = "By tool, where this bridge serves sidechain_connect: " + _COMPRESSOR if state["sidechain"] == "unknown" else ""
    return (told + "By hand in Cubase, in one go: add the modulator in the channel's Modulators section, set it there, then right-click the parameter "
            "to move and choose Assign to Modulator. mixer_read(fields=['modulators']) then shows the connection. " + _PUMP + today + _DRAWN)


def advertised_features(chain: dict, *, trial: bool | None = None) -> dict:
    """Report bridge declarations alongside the read-only observation, never a token or an inferred grant."""
    fields = {
        "write_ladder": ("compiled", "write_level", "write_level_name", "edits_submitted",
                         "commands_executed", "undos_executed", "host_calls"),
        "project_features": ("project_windows", "hwnd_binding", "project_path", "history_tops", "open_native_project", "activate_native_project", "ui_lane"),
        "audio_features": ("details","gain","source","timing","source_ref","host_verified"),
        "audio_event_features": ("typed_properties","geometry_read","formal_seconds","clip_statistics",
                                 "event_own_text","write_token","clip_frame_v1","formal_read_level","host_verified_on_build"),
        "track_features": ("creation_configurations","selection_read", "folder_expansion_read", "folder_visibility", "track_color_read",
                           "track_color_set", "selection_write", "preview_project_track_selection",
                           "preview_remove_project_tracks", "folder_view_write_level", "color_read_level",
                           "host_verified", "host_verified_on_build"),
        "project_rungs": ("positions_set", "save_copy_attempts", "saves_copied", "verify_position_only",
                          "scoped_transport_commands"),
        "mixer_write": ("compiled", "slot_identity_v1", "track_mix_scope_v1", "mixer_write_level", "mixer_write_level_name", "writes", "verified", "host_calls"),
        "plugin_parameters": ("compiled", "plugin_parameter_level", "plugin_parameter_level_name",
                              "writes", "verified", "faulted"),
        "midi_features": ("lyrics", "strum", "strum_editor_v1", "editor_selection", "part_selection_v1", "expression_points", "details", "expected_part", "edit_acquisition_confirmed"),
        "plugin_features": ("instrument", "instrument_slot_audit", "lane_identity", "sampler", "drum", "sdk_values_v1",
                            "sdk_programs_v1", "sdk_snapshot_v1", "sdk_insert_apply_v1"),
        "plugin_lifecycle": ("report_only", "registry_audit", "instrument_audit", "state_binding_audit",
                             "selection_service_used", "load", "clear", "capture", "preset_apply", "preset_scope",
                             "native_undo_verified", "registry_layout_verified", "host_verified_on_build",
                             "insert_reason", "instrument_reason", "state_read_reason", "state_write_reason"),
        "midi_part_features": ("empty_only", "full_midi_children", "bounds_only_v1", "part_registry_observation",
                               "detached_part_observation", "smf_memory_audit", "smf_export", "smf_export_midi",
                               "smf_export_instrument", "smf_export_linear", "smf_import", "create", "host_verified"),
    }
    extra_flags = {
        "audio_event_features": ("part_child_properties", "part_child_replace_clip", "bounds_write_token"),
        "midi_features": ("creation_binding_v1", "edit_context_v1", "shared_follow_v1", "row_page_v1", "lane_page_v1",
                          "editor_event_marks_v1", "note_selection_v1", "native_strum_settings_v1", "native_strum_contour_v1", "native_strum_keep_end_v1", "native_strum_spread_v1", "native_strum_enables_v1", "native_transpose_settings_v1", "native_transpose_amount_write_v1", "native_transpose_range_v1", "native_transpose_scale_v1", "native_length_settings_v1", "native_scale_settings_v1"),
        "midi_part_features": ("cooperative_part_move",),
        "plugin_lifecycle": ("selection_service_observation_v1", "setfx_observation_v1", "setfx_occupied_insert_v1"),
        "mixer_write": ("routing_assign_open", "routing_prepare_open", "mix_frames_v1", "write_on_gesture_v1",
                        "routing_track_scope_v1", "sidechain_sender_scope_v1", "send_destination_scope_v1", "absolute_modulated_fader_v1",
                        "pre_section_open",
                        "slot_track_scope_v1", "guarded_send_menu_v1"),
        "project_features": ("track_rename_v1", "track_move_reorder_v1", "track_move_drum_v1", "stack_members",
                             "stack_command", "folder_rename_v1", "channel_rename_v1",
                             "midi_note_edit_v1", "midi_batch_edit_v1", "part_move_delete_v1",
                             "marker_edit_v1", "channel_automation_point_edit_v1", "channel_automation_batch_v1",
                             "channel_lane_create_v1", "transport_set_v1", "project_save_copy_v1",
                             "project_save_v1", "headless_audio_export_v1", "render_in_place_v1",
                             "audio_event_edit_v1", "wav_import_v1", "wav_preflight_v1",
                             "part_stretch_control_v1", "registered_history_owner_v1", "mixer_channel_meters_v1",
                             "master_loudness_v1", "existing_loudness_observation_v1", "native_meter_start_v1",
                             "project_row_frame_v1", "chord_item_identities_v1", "arranger_order_v1", "track_channel_map_v1", "automation_point_rows_v1", "automation_curves_v1",
                             "automation_points_inline_curves_v1", "automation_mixed_curves_v1",
                             "automation_plugin_lane_create_v1", "automation_track_channel_v1",
                             "automation_send_lane_v1", "automation_pan_owner_v1", "automation_device_scope_v1", "automation_candidate_track_ref_v1",
                             "track_create_v1", "track_create_sampler_v1", "track_create_drum_v1", "chord_edit_v1", "track_versions_read_v1", "track_versions_edit_v1", "duplicate_tracks_v1", "track_create_chord_v1", "track_create_arranger_v1", "track_create_color_v1", "track_remove_v1", "track_cleanup_owner_v1",
                             "track_color_v1", "track_select_v1", "track_new_folder_v1", "track_view_v1",
                             "track_layout_read_v1", "track_layout_v1", "track_palette_v1",
                             "stack_layer_filters_v1", "stack_layer_filters_set_v1",
                             "drawn_close_id_v1", "drawn_open_id_v1", "open_compare_v1", "open_origin_v1", "native_documents_v1",
                             "part_create", "tempo_edit_v1", "time_signature_edit_v1",
                             "sampler_midi_part_v1", "drum_midi_part_v1",
                             "command_dispatch_v1", "midi_track_io_set_v1", "midi_output_routing_set_v1",
                             "midi_instrument_bindings_v1",
                             "part_resize", "part_resize_right_normal_v1", "part_slip", "part_stretch", "part_glue_v1", "part_shared_copy_v1", "part_split", "part_select", "clip_select_v1",
                             "native_copy_paste_v1", "native_duplicate_tracks_v1",
                             "transaction_v1", "retain_v1"),
        "plugin_features": ("sdk_modulator_apply_v1", "modulator_slots_v1", "modulator_parameters_v1", "modulator_parameters_read_v1", "modulation_read_v1",
                            "modulation_add_v1", "modulation_set_v1", "modulation_remove_v1",
                            "modulation_active_v1",
                            "instrument_sdk_ids_v1", "instrument_sdk_table_v1", "instrument_sdk_metadata_v1",
                            "instrument_expression_catalog_v1", "instrument_preset_read_v1", "sampler_instrument_read_v1", "sampler_instrument_state_v1", "sampler_instrument_static_v1", "sampler_instrument_lane_v1",
                            "instrument_static_trial_v1", "instrument_static_v1", "instrument_static_priority_v1", "instrument_priority_owner_history_v1",
                            "expected_before_f64", "parameter_route_confirmed", "insert_static_priority_v1", "instrument_lane_evidence_v1", "plugin_editor_v1", "plugin_editor_owner_v1",
                            "plugin_editor_open_v1", "plugin_editor_insert_v1", "plugin_editor_input_v1",
                            "plugin_editor_message_v1",
                            "sidechain_connect_v1", "channel_strip_read_v1", "channel_strip_edit_v1",
                            "channel_strip_slot_scope_v1", "channel_strip_silent_load_v1", "channel_strip_replace_v1", "channel_strip_replace_switches_v1",
                            "channel_strip_preset_v1", "insert_slot_move_v1", "instrument_preset_state_v1",
                            "instrument_preset_owner_v1", "plugin_file_drop_v1", "media_browser_read_v1",
                            "media_browser_write_v1", "media_browser_project_recipient_v1"),
    }
    out = {}
    for family, keys in fields.items():
        group = chain.get(family)
        if isinstance(group, dict):
            selected = {k: group[k] for k in keys if isinstance(group.get(k), (str, int, bool))}
            if family == "project_features" and (trial is not None or "save_prompt_observe_v1" in group):
                lifecycle = ("prompt_census", "native_open", "open_project", "close_project",
                             "answer_save_prompt", "save_prompt_observe_v1", "close_snapshot_v1", "sandbox_bind_held_w5_v1")
                selected.update({k: group[k] for k in lifecycle if type(group.get(k)) is bool})
                if any(k in selected for k in lifecycle) and trial is not None:
                    selected["lifecycle_trial_build"] = trial is True
                    selected["lifecycle_grant_inferred"] = False
            selected.update({k: group[k] for k in extra_flags.get(family, ()) if type(group.get(k)) is bool})
            if family == "midi_features" and isinstance(group.get("extended_rows"), list):
                selected["extended_rows"] = [item for item in group["extended_rows"] if isinstance(item, str)]
            if selected:
                out[family] = selected
    return out


def status_capabilities16(raw: dict) -> dict:
    """Project 16's declarations onto stable feature names. Never a grant or a dispatch check.

    Return no overrides on a 15 census, an untyped service, or a gate-capable host.
    A missing declaration is unknown. A false one is meaningful for that path only.
    """
    def obj(v):
        return v if isinstance(v, dict) else {}

    def flag(group, key):
        v = group.get(key)
        return v if type(v) is bool else None

    def both(*values):
        if False in values:
            return False
        return True if values and None not in values else None

    available = obj(raw.get("availability")).get("enabled_operations")
    chain = raw.get("read_chain")
    if (not isinstance(chain, dict) or not isinstance(available, list) or GATE in available
            or isinstance(raw.get("diagnostic_operations"), list)):
        return {}
    out = {}

    def put(key, *values):
        value = both(*values)
        if value is not None:
            out[key] = value

    def copy(group, mapping):
        for key, field in mapping.items():
            put(key, flag(group, field))

    # enabled_operations on 16 is primarily a census of *reads*. A missing
    # verb does not prove a write is disabled. An explicit disabled row wins.
    available = {op for op in available if isinstance(op, str)}
    rows = chain.get("operations")
    denied = {r["operation"]:r.get("reason") for r in rows if isinstance(r, dict)
              and isinstance(r.get("operation"), str) and r.get("enabled") is False} if isinstance(rows, list) else {}

    def reads(*names):
        # An unmet probe level, busy or latched session is not a build verdict.
        return True if all(op in available and op not in denied for op in names) else None

    pr = obj(chain.get("project_features"))
    tr = obj(chain.get("track_features"))
    mid = obj(chain.get("midi_features"))
    part = obj(chain.get("midi_part_features"))
    mix = obj(chain.get("mixer_write"))
    pp = obj(chain.get("plugin_parameters"))
    pf = obj(chain.get("plugin_features"))
    life = obj(chain.get("plugin_lifecycle"))
    copy(pr, {
        "project_document_path": "project_path", "project_switch": "activate_native_project",
        "headless_project_close": "close_project", "headless_project_save": "project_save_v1",
        "headless_project_save_copy": "project_save_copy_v1", "direct_transport_seconds": "transport_set_v1",
        "tempo_edit": "tempo_edit_v1", "time_signature_edit": "time_signature_edit_v1",
        "track_create": "track_create_v1", "track_rename": "track_rename_v1",
        "track_create_sampler": "track_create_sampler_v1",
        "track_create_drum": "track_create_drum_v1",
        "chords_edit": "chord_edit_v1",
        "read_versions": "track_versions_read_v1", "track_versions_edit": "track_versions_edit_v1",
        "duplicate_tracks": "duplicate_tracks_v1",
        "track_create_chord": "track_create_chord_v1",
        "track_create_arranger": "track_create_arranger_v1",
        "nested_track_rename": "track_rename_v1", "track_move_reorder": "track_move_reorder_v1",
        "track_move_drum": "track_move_drum_v1",
        "track_delete": "track_remove_v1", "track_select": "track_select_v1", "track_view": "track_view_v1",
        "track_layout_read": "track_layout_read_v1", "track_layout_edit": "track_layout_v1",
        "stack_members": "stack_members", "stack_command": "stack_command",
        "folder_rename": "folder_rename_v1", "channel_track_rename": "channel_rename_v1",
        "midi_output_routing": "midi_output_routing_set_v1", "midi_track_io": "midi_track_io_set_v1",
        "part_resize": "part_resize", "part_resize_right_normal": "part_resize_right_normal_v1", "part_stretch": "part_stretch", "part_split": "part_split",
        "midi_split_crossing_policy": "part_split", "midi_part_signed_slip": "part_slip",
        "audio_event_geometry": "audio_event_edit_v1",
        "audio_event_delete": "audio_event_edit_v1", "audio_event_properties": "audio_event_edit_v1",
        "audio_event_fades": "audio_event_edit_v1", "audio_crossfade": "audio_event_edit_v1",
        "audio_event_duplicate": "audio_event_edit_v1", "audio_event_split": "audio_event_edit_v1",
        "headless_wav_import": "wav_import_v1", "wav_file_preflight_native": "wav_preflight_v1",
        "headless_audio_export": "headless_audio_export_v1", "render_in_place": "render_in_place_v1",
    })
    put("headless_project_open", flag(pr,"native_open"), flag(pr,"open_project"), flag(pr,"open_compare_v1"))
    put("tempo_map_read", reads(TEMPO, GRID))
    put("marker_tracks_crud", reads(MARKERS), flag(pr,"marker_edit_v1"))
    put("track_create_and_rename", flag(pr,"track_create_v1"), flag(pr,"track_rename_v1"))
    color = flag(pr, "track_color_v1") if "track_color_v1" in pr else flag(tr,"track_color_set")
    put("track_color_edit", color, flag(pr,"track_palette_v1"))
    put("track_delete_and_folder", flag(pr,"track_remove_v1"), flag(pr,"track_new_folder_v1"))
    child_support = flag(obj(chain.get("audio_event_features")), "part_child_properties")
    if child_support is not None:
        put("audio_part_child_properties", child_support, flag(pr,"audio_event_edit_v1"))
    put("audio_remove_crossfade", flag(pr,"audio_event_edit_v1"), flag(pr,"clip_select_v1"))
    put("part_create", flag(pr,"part_create"), flag(part,"create"))
    put("sampler_midi_part", flag(pr,"sampler_midi_part_v1"))
    put("drum_midi_part", flag(pr,"drum_midi_part_v1"))
    put("part_geometry_and_delete", flag(pr,"part_move_delete_v1"), flag(pr,"part_resize"))
    put("part_split_and_batch_move", flag(pr,"part_split"), flag(pr,"part_move_delete_v1"))
    put("midi_part_background_glue", flag(pr,"part_glue_v1"), flag(pr,"part_select"), flag(pr,"clip_select_v1"))
    put("midi_part_shared_copy", flag(pr,"part_shared_copy_v1"))
    put("smf_headless_io", flag(part,"smf_import"), flag(part,"smf_export"))
    copy(mid, {"midi_note_selection": "note_selection_v1", "note_expression_read": "expression_points", "strum_read": "strum",
               "strum_editor": "strum_editor_v1", "midi_shared_follow": "shared_follow_v1",
               "native_strum_settings": "native_strum_settings_v1", "native_strum_contour": "native_strum_contour_v1", "native_strum_keep_end": "native_strum_keep_end_v1", "native_strum_spread": "native_strum_spread_v1", "native_strum_enables": "native_strum_enables_v1",
               "native_transpose_settings": "native_transpose_settings_v1", "native_transpose_amount_write": "native_transpose_amount_write_v1", "native_transpose_range": "native_transpose_range_v1", "native_transpose_scale": "native_transpose_scale_v1",
               "native_length_settings": "native_length_settings_v1", "native_scale_settings": "native_scale_settings_v1"})
    # Do not infer an expression writer from a successful per-note census.
    batch = both(flag(pr,"midi_batch_edit_v1"), flag(mid,"edit_acquisition_confirmed"))
    put("midi_edit_delete", batch)
    extended = mid.get("extended_rows")
    if isinstance(extended, list):
        kinds = {k for k in extended if isinstance(k,str)}
        put("midi_event_channels", batch, "ch" in kinds)
        put("midi_cc_and_lanes", batch, {"cc_combined","f","f_insert"} <= kinds)
    put("mixer_and_routing", reads(MIXER), flag(mix,"routing_assign_open"))
    put("mixer_extended_cas", flag(mix,"compiled"), flag(mix,"mix_frames_v1"), reads("inspect_mixer_controls_state"))
    copy(mix, {"routing_assign": "routing_assign_open", "routing_prepare": "routing_prepare_open"})
    put("mixer_channel_meters", flag(pr,"mixer_channel_meters_v1"))
    put("master_loudness", flag(pr,"master_loudness_v1"))
    put("existing_loudness_observation", flag(pr,"existing_loudness_observation_v1"))
    put("native_meter_start", flag(pr,"native_meter_start_v1"))
    slots = both(flag(mix,"compiled"), flag(mix,"slot_identity_v1"))
    for key in ("insert_slot_bypass", "insert_slot_power"):
        put(key, slots)
    for key in ("strip_slot_bypass", "strip_slot_power"):
        put(key, slots, flag(pf,"channel_strip_read_v1"), flag(pf,"channel_strip_edit_v1"))
    put("sidechain_connect", flag(pf,"sidechain_connect_v1"), flag(mix,"routing_assign_open"))
    selection = both(flag(life,"report_only"), flag(life,"selection_service_observation_v1"))
    put("background_plugin_load", selection, flag(life,"load"))
    put("instrument_slot_clear", selection, flag(life,"clear"))
    copy(pf, {
        "insert_slot_move": "insert_slot_move_v1", "instrument_preset_load": "instrument_preset_state_v1",
        "channel_strip_read": "channel_strip_read_v1", "channel_strip_preset": "channel_strip_preset_v1",
        "media_browser_read": "media_browser_read_v1", "media_browser_write": "media_browser_write_v1",
        "modulator_slots": "modulator_slots_v1", "modulator_parameters": "modulator_parameters_v1",
        "modulator_parameters_read": "modulator_parameters_read_v1",
        "modulation_read": "modulation_read_v1", "modulation_add": "modulation_add_v1",
        "modulation_set": "modulation_set_v1", "modulation_remove": "modulation_remove_v1",
        "modulation_active": "modulation_active_v1",
    })
    editor = flag(pf,"plugin_editor_open_v1" if "plugin_editor_open_v1" in pf else "plugin_editor_v1")
    full_input = flag(pf,"plugin_editor_input_v1" if "plugin_editor_input_v1" in pf else "plugin_editor_v1")
    put("plugin_editor_open", editor)
    put("plugin_editor_insert", editor, flag(pf,"plugin_editor_insert_v1"))
    put("plugin_editor_message", editor, flag(pf,"plugin_editor_message_v1") if "plugin_editor_message_v1" in pf else full_input)
    put("plugin_file_drop", editor, flag(pf,"plugin_file_drop_v1"))
    put("track_preset_load", reads("inspect_track_preset_job"), flag(pf,"media_browser_write_v1"))
    put("insert_plugin_preset", flag(pf,"sdk_snapshot_v1"), flag(pf,"sdk_insert_apply_v1"), flag(life,"state_binding_audit"))
    if "sdk_modulator_apply_v1" in pf:
        put("modulator_preset", flag(pf,"sdk_modulator_apply_v1"), flag(pf,"modulator_parameters_v1"),
            flag(pf,"sdk_snapshot_v1"), flag(pf,"sdk_insert_apply_v1"), flag(life,"state_binding_audit"), flag(life,"report_only"))
    put("channel_strip_edit", flag(pf,"channel_strip_edit_v1"), flag(pf,"channel_strip_silent_load_v1"))
    put("strip_slot_clear", flag(pf,"channel_strip_edit_v1"), flag(life,"clear"), flag(pf,"channel_strip_slot_scope_v1"))
    # A generic SetFx operation alone cannot promise a state-bound strip replacement.
    if "channel_strip_read" in out:
        put("strip_slot_replace", life.get("report_only") is True, life.get("state_binding_audit") is True,
            all(pf.get(k) is True for k in (
            "channel_strip_replace_v1", "channel_strip_edit_v1", "channel_strip_slot_scope_v1",
            "channel_strip_silent_load_v1", "channel_strip_preset_v1", "sdk_snapshot_v1", "sdk_insert_apply_v1")))
    sdk = both(flag(pp,"compiled"), flag(pf,"sdk_values_v1"))
    put("plugin_direct_set_and_clear", sdk, selection, flag(life,"clear"))
    if pf.get("instrument") is False:
        ids = both(sdk, flag(pf,"instrument_sdk_ids_v1"))
        put("instrument_parameter_ids", ids)
        table = both(ids, flag(pf,"instrument_sdk_table_v1"))
        put("instrument_parameter_table", table)
        if "instrument_static_v1" in pf:
            static = both(flag(pf,"instrument_static_v1"), flag(pf,"instrument_static_priority_v1"),
                          flag(pf,"instrument_lane_evidence_v1"))
        else:
            static = flag(pf,"instrument_static_trial_v1")
        put("instrument_parameter_set", table, static, flag(pf,"expected_before_f64"))
        if "sampler_instrument_static_v1" in pf:
            put("sampler_parameter_set", table, static, flag(pf,"expected_before_f64"), flag(pf,"instrument_static_v1"),
                flag(pf,"sampler_instrument_read_v1"), flag(pf,"sampler_instrument_static_v1"))
    lane = both(reads(LANE), flag(pr,"automation_point_rows_v1"), flag(pr,"channel_automation_point_edit_v1"))
    put("channel_automation_lanes", lane)
    put("channel_automation_lane_create", flag(pr,"channel_lane_create_v1"))
    put("channel_automation_curve_edit", lane, flag(pr,"automation_curves_v1"))
    # Explicit IDs on ordinary instruments use the scoped lane evidence, even
    # when the generic legacy instrument and parameter-route flags are off.
    instrument_lane = both(sdk, flag(pf,"instrument_lane_evidence_v1"), flag(pf,"lane_identity"))
    put("instrument_plugin_automation", instrument_lane, lane, flag(pr,"automation_curves_v1"))
    if "sampler_instrument_lane_v1" in pf:
        put("sampler_plugin_automation", instrument_lane, lane, flag(pr,"automation_plugin_lane_create_v1"),
            flag(pf,"sampler_instrument_read_v1"), flag(pf,"sampler_instrument_lane_v1"))
    put("automation_volume_and_plugin", lane, instrument_lane)
    # Same five states as stack/inc5 for the resource and tool. No extra
    # inspect_write_ladder (especially on old bridges that report no stack flags).
    stack = obj(pr.get("instrument_stack_functions"))
    states = {}
    for k, alias in (("read","stack_members"), ("create","stack_command"), ("add_layer","stack_add_layer"),
                     ("rename","stack_rename"), ("delete","stack_delete")):
        value = flag(stack,k)
        if value is None:
            value = out.get(alias)
        elif alias in out and value != out[alias]:
            del out[alias]
            value = None
        else:
            out[alias] = value
        states[k] = "unknown" if value is None else "open" if value else "not_yet_opened"
    # Layer filters. The last one is for a stack whose layers show filter_access='read_only'.
    for k, name in (("filters_read","stack_layer_filters_v1"), ("filters_set","stack_layer_filters_set_v1"),
                    ("filters_set_instrument_channel","stack_layer_filters_set_derived_v1")):
        if (value := flag(pr, name)) is not None:
            states[k] = "open" if value else "not_yet_opened"
    context = {"source": "read_chain", "grants_inferred": False}
    for group, key, name in ((raw, "trial", "trial"), (chain, "host_verified_on_build", "host_verified_on_build"),
                             (chain, "probe_latched", "probe_latched"), (chain, "self_check_passed", "self_check_passed"),
                             (chain, "started", "started"), (chain, "exact_identity", "exact_identity"),
                             (chain, "cpp_exception", "cpp_exception"),
                             (pp, "faulted", "plugin_parameter_faulted")):
        if flag(group, key) is not None:
            context[name] = group[key]
    if denied:
        context["disabled_reads"] = list(denied)
        reasons = {op:why for op,why in denied.items() if isinstance(why, str) and why}
        if reasons:
            context["disabled_read_reasons"] = reasons
    extra = {"instrument_stacks":states} if any(v != "unknown" for v in states.values()) else {}
    return {**extra, "capabilities": out, "capability_context": context,
            "capabilities_note": ("16 build features, not tool names or live verification. Omitted means unknown. "
                                   "Write levels, active target and project conditions are evaluated at use. "
                                   "project_switch denotes activation. headless_project_open denotes opening by path. "
                                  "Use audio_event_edit(action=...) or audio_events_delete for audio edits.")}


class ReadChainOnly(BridgeError):
    """The answering bridge serves only an allow-list of reads on this host (Cubase 16 identity service): the 15
    census gate and every edit are not available on this build yet. Nothing was sent by the refused call."""

    code = "not_available_on_build"
    no_rerun = True

    def __init__(self, status: dict) -> None:
        from .host_identity import from_status
        self.status = status
        self.enabled = enabled_operations(status)
        self.reads = all(op in self.enabled for op in READ_OPS)
        try:
            self.version = from_status(status).version or "(version unknown)"
        except Exception:  # noqa: BLE001 - a malformed identity block still gets the refusal
            self.version = "(version unknown)"
        self.build = status.get("build_id") if isinstance(status.get("build_id"), str) else "?"
        major = self.version.split(".")[0]
        tools = working_tools(self.enabled)
        works = (f"What works on this host now (read-only): cubase_status, {', '.join(tools)}."
                 if tools else f"What works on this host now: cubase_status ({self.bridge_reason()}).")
        from .host16_contract import edits_text
        if tools and (edits := edits_text(status)):
            works = f"Reads that work on this host: cubase_status, {', '.join(tools)}. {edits}"
        super().__init__(
            f"not_available_on_build: Cubase {self.version} (bridge {self.build}): this call needs the project "
            "census / edit path, which this bridge build does not serve on this host yet. Nothing was sent to "
            f"Cubase. {works} Alternatives: do this step in Cubase 15 using its separate MCP client if the project is compatible, do it by hand in "
            f"Cubase {major}, or wait for a bridge build that enables it on {self.version}.",
            outcome="not_submitted")

    @property
    def label(self) -> str:
        return f"Cubase {self.version}"

    def bridge_reason(self) -> str:
        """The bridge's own reason why project reads are off (unknown build, self-check, pins), for the text."""
        host = self.status.get("host") if isinstance(self.status.get("host"), dict) else {}
        chain = self.status.get("read_chain") if isinstance(self.status.get("read_chain"), dict) else {}
        availability = self.status.get("availability") if isinstance(self.status.get("availability"), dict) else {}
        if host.get("known") is False:
            return f"the bridge does not know this Cubase build: {host.get('unknown_reason') or 'unknown build'}"
        if chain.get("self_check_passed") is False:
            return f"the bridge's read-chain self-check failed: {chain.get('self_check_first_failure') or 'unnamed'}"
        if chain.get("probe_latched") is True:
            return "the bridge's read chain is latched off for this process"
        return f"the bridge enables no project read: {availability.get('default_reason') or 'not_available_on_build'}"

    def why_off(self, op: str) -> str:
        """Why one operation is not enabled, in the bridge's words."""
        chain = self.status.get("read_chain") if isinstance(self.status.get("read_chain"), dict) else {}
        for row in chain.get("operations") or []:
            if isinstance(row, dict) and row.get("operation") == op and row.get("enabled") is False:
                return (f"{op} is not enabled by bridge {self.build} on {self.label} "
                        f"({row.get('reason') or 'disabled'})")
        availability = self.status.get("availability") if isinstance(self.status.get("availability"), dict) else {}
        return (f"{op} is not enabled by bridge {self.build} on {self.label} "
                f"({availability.get('default_reason') or 'not_available_on_build'})")


def read_chain_only(status: object) -> ReadChainOnly | None:
    """The census meets a read-chain bridge that does not serve the gate (no diagnostic_operations, an availability
    table without the gate). A Cubase 15 bridge (diagnostic_operations) never matches: its path is unchanged."""
    if not isinstance(status, dict) or isinstance(status.get("diagnostic_operations"), list):
        return None
    availability = status.get("availability")
    if not isinstance(availability, dict) or not isinstance(availability.get("enabled_operations"), list):
        return None
    if GATE in availability["enabled_operations"]:
        return None
    return ReadChainOnly(status)


# --------------------------------------------------------------------------------------------- shared reads
_REASONS = {
    "position": "bar.beat.16th.tick needs Cubase's meter map",
    "bbt": "needs Cubase's meter map",
    "start_position": "bar.beat.16th.tick needs Cubase's meter map; use the ticks",
    "end_position": "bar.beat.16th.tick needs Cubase's meter map; use the ticks",
    "at": "needs the meter and tempo maps",
    "seconds": "needs Cubase's tempo map; use the ticks",
    "length_seconds": "needs Cubase's tempo map",
    "part_names": "part names are not readable on this host yet (use the part ID and track_name)",
    "part_name": "part names are not readable on this host yet (use the part ID)",
    "folder_children": "tracks inside folder tracks and their MIDI parts are not listed on this host yet",
    "audio_events_and_parts": "audio events and audio parts are not listed on this host yet",
    "sysex_rows": "a MIDI part that contains SysEx is refused as a whole on this host yet (read it on Cubase 15)",
    "curve_shape": "controller curve shapes are not read on this host yet",
}


def _unavailable(only: ReadChainOnly, names, why: dict | None = None) -> dict[str, str]:
    """{field: reason}: `why` (a measured cause: an operation not enabled, a bridge reason) wins over the generic."""
    out = {}
    for name in names:
        if not isinstance(name, str) or name in out:
            continue
        reason = (why or {}).get(name) or _REASONS.get(name, "reported unavailable_on_build by the bridge")
        out[name] = f"{reason} ({only.label}, bridge {only.build}: unavailable_on_build)."
    return out


def bridge_unavailable(reply: dict, prefix: str = "") -> dict[str, str]:
    """A 16 reply's own `unavailable_on_build` list ('field:reason' or a bare name) as {field: reason}."""
    out = {}
    for entry in reply.get("unavailable_on_build") or [] if isinstance(reply, dict) else []:
        if not isinstance(entry, str):
            continue
        m = _FIELD_REASON.fullmatch(entry)
        field, reason = (m[1], m[2]) if m else (entry, "unavailable_on_build")
        out[prefix + field] = reason
    return out


def _refused(op: str, reply: dict, only: ReadChainOnly, extra: str = "") -> BridgeError:
    error = reply.get("error") or reply.get("reason") or "incomplete reply"
    exc = BridgeError(f"{op}: {error}. {only.label}: nothing was changed (read-only). {extra}".rstrip(),
                      outcome="not_submitted", request_id=reply.get("id"))
    exc.native_reply = reply
    return exc


def gap_reason(exc) -> str:
    """Why a lane could not be checked, for a reply whose write went on: the word of the bridge, not the text of a refused read."""
    reply = getattr(exc, "native_reply", None)
    return str(exc) if reply is None else str(reply.get("error") or reply.get("reason") or "incomplete reply")


def _require(only: ReadChainOnly, *ops: str) -> None:
    missing = [op for op in ops if op not in only.enabled]
    if missing:
        raise BridgeError(f"{only.why_off(missing[0])}. Nothing was sent to Cubase. "
                          + (f"What works on this host now: {', '.join(working_tools(only.enabled))}. "
                             if working_tools(only.enabled) else "")
                          + f"Alternatives: read it in Cubase 15 using its separate MCP client if the project is compatible, look in Cubase {only.version} by hand, "
                          "or wait for a bridge build that enables it.", outcome="not_submitted")


def _require_reads(only: ReadChainOnly) -> None:
    if not only.reads:
        raise only


def _clock_matches(reply, project):
    """A legacy grid may have no scope. Never adopt another project's meter or tempo."""
    if not isinstance(reply, dict):
        return False
    if "timebase_scope" not in reply:
        return True
    scope = reply["timebase_scope"]
    if not isinstance(scope, dict):
        return False
    root = scope.get("root")
    epoch = scope.get("scope_epoch")
    return (type(scope.get("pid")) is int and scope["pid"] == project.pid
            and isinstance(root, str) and bool(root)
            and root.lower().removeprefix("0x").lstrip("0") == project.root.lower().removeprefix("0x").lstrip("0")
            and scope.get("registry_stable") is True and scope.get("write_authorized", False) is False
            and ("scope_epoch" not in scope or isinstance(epoch, str) and epoch.isdecimal()))


def _ok_reply(reply, project) -> bool:
    return (isinstance(reply, dict) and reply.get("ok") is True and reply.get("pid", project.pid) == project.pid
            and reply.get("thread", project.thread) == project.thread
            and reply.get("expected_root", project.root) == project.root)


def batch_attention(session):
    """One fresh activation, never a 15 gate, focus test or dialog action."""
    from .host import read_bridge_status
    from .mailbox import ModalDialogUp
    try:
        only = read_chain_only(read_bridge_status(session))
        if only is None or ACTIVATION not in only.enabled:
            return {"note": "Cubase 16 project observation unavailable."}
        reply = session.call(ACTIVATION)
        project = _observed(session, only, reply)
    except ModalDialogUp as exc:
        return {"blocking_window": exc.names[:3] or ["modal_dialog_open"],
                "note": "Cubase reported a modal window. Leave it to the user."}
    except BridgeError as exc:
        return {"note": f"Could not verify the current project: {exc}"}
    out = {}
    notes = []
    rows = reply.get("active_receipt_kinds", [])  # pre-extension bridge: never promise zero
    if not isinstance(rows, list) or not all(isinstance(k, str) and k for k in rows):
        notes.append("Could not verify Cubase's active-project receipt list.")
    elif rows:
        out.update(pending_receipts=len(rows), pending_receipt_kinds=sorted(set(rows)),
                   project_id=project.id, do_not_replay=True)
        notes.append("Open native edit receipts. Inspect the corresponding results before resuming. Do not replay edits.")
    if "inspect_plugin_windows" in only.enabled:
        try:
            frame = session.call("inspect_plugin_windows")
            if _ok_reply(frame, project) and frame.get("read_only") is True:
                likely = [str(w.get("title") or w.get("class") or "untitled") for w in frame.get("windows") or []
                          if isinstance(w, dict) and w.get("likely_modal") is True]
                if likely:
                    out["blocking_window"] = likely[:3]
                    notes.append("Cubase reports a possible modal window. Leave it to the user.")
                elif (frame.get("disabled_visible_roots") or 0) > 0:
                    out["disabled_visible_roots"] = frame["disabled_visible_roots"]
                    notes.append("Cubase reports disabled windows. Cause unknown.")
            else:
                notes.append("The window state could not be verified.")
        except ModalDialogUp as exc:
            out["blocking_window"] = exc.names[:3] or ["modal_dialog_open"]
            notes.append("Cubase reported a modal window. Leave it to the user.")
        except BridgeError as exc:
            notes.append(f"Window check unavailable: {exc}")
    if notes:
        out["note"] = " ".join(notes)
    return out


def observe_project(session: MailboxSession, only: ReadChainOnly):
    """The active project from the bridge's read-only registry observation: a Project usable as an ID namespace for
    the reads below (never a write credential: every write still meets ReadChainOnly at the census)."""
    if ACTIVATION not in only.enabled:
        raise only
    return _observed(session, only, session.call(ACTIVATION))


def _observed(session, only, reply):
    from .host import Project
    if not isinstance(reply, dict) or reply.get("ok") is not True:
        raise _refused(ACTIVATION, reply if isinstance(reply, dict) else {}, only, "Call cubase_status.")
    root = reply.get("active_project_root")
    if not isinstance(root, str) or not root:
        hints = []
        info = status_capabilities16(getattr(only, "status", None) or {})
        caps = info.get("capabilities", {})
        disabled = info.get("capability_context", {}).get("disabled_reads", ())
        opened = reply.get("open_projects")
        if not isinstance(opened, list) or opened:
            if caps.get("project_switch") is True and "activate_native_project" not in disabled:
                hints.append("For an already open project, use project_switch(target_root=<its ID from cubase_status.open_projects>).")
            elif opened:
                hints.append(f"Activate the intended open project in {only.label}.")
        if caps.get("headless_project_open") is True and "open_project" not in disabled:
            hints.append("For a closed file use project_switch(open_path=<absolute .cpr path>), or project_create for a new project.")
        if not hints:
            hints.append(f"Check cubase_status and open or activate the intended project in {only.label}.")
        raise BridgeError(f"{only.label} has no active project. " + " ".join(hints), outcome="not_submitted")
    root = root.lower().removeprefix("0x")
    pid, thread = reply.get("pid"), reply.get("thread")
    if (not _HEX.fullmatch(root) or type(pid) is not int or type(thread) is not int
            or pid != only.status.get("pid") or thread != only.status.get("thread", thread)):
        raise BridgeError(f"{only.label} changed during the project read (or reported no usable root). Nothing was "
                          "changed; call cubase_status and retry.", outcome="not_submitted")
    project = Project(pid, thread, root, only.build, frozenset(only.enabled))
    # Direct 16 reads and writes also honor a caller's attached project and
    # batch pin. The 15 census exits at ReadChainOnly before checking them.
    from . import batch_scope
    from .host import _bound_project
    scope = batch_scope.current()
    if (getattr(session, "expected_project_id", None) is not None or
            scope is not None and (not scope.per_call or getattr(scope, "marker_binding", None))):
        project = _bound_project(session, project)
        _batch_identity(scope, project)
    if scope is not None:
        scope._track_project16 = project.id
    return project


def _batch_identity(scope, verified):
    if scope is not None and not scope.per_call:
        # The 16 adapter intentionally does not use the legacy project cache.
        # Preserve identity across a handoff, never reuse the old tree.
        scope.host_pid = verified.pid
        from . import cooperation
        turn = cooperation.current()
        if turn is not None and turn.project_id is None:
            turn.project_id = verified.id


def read_tree(session: MailboxSession, project, only: ReadChainOnly) -> dict:
    if TREE not in only.enabled:
        raise only
    return checked_tree(session.call(f"{TREE}:{project.wire}"), project, only)


def checked_tree(reply, project, only: ReadChainOnly) -> dict:
    nodes = reply.get("nodes") if isinstance(reply, dict) else None
    if (not isinstance(reply, dict) or reply.get("ok") is not True or reply.get("expected_pid") != project.pid
            or str(reply.get("active_root") or "").lower().removeprefix("0x") != project.root
            or reply.get("active_root_unchanged") is not True or reply.get("two_track_snapshots_stable") is not True
            or not isinstance(nodes, list) or reply.get("node_count") != len(nodes)):
        raise _refused(TREE, reply if isinstance(reply, dict) else {}, only,
                       "The project may have changed while it was read; retry, or call cubase_status.")
    return reply


def tree_issues(tree: dict, *, tracks_only=False, arrangement437=False) -> list[str]:
    """Why the tree is not complete, from the reply's own lists (R15-V11 N2: an opaque node in a track list does not
    clear the bridge's own complete flag, so the client checks the opaque and children-unavailable lists itself)."""
    issues = []
    gaps = tree.get("children_unavailable", [])
    classes = tree.get("native_classes", [])
    if not isinstance(gaps, list) or not isinstance(classes, list):
        return ["invalid track traversal evidence"]
    opaque = [c for c in classes if not isinstance(c, dict) or c.get("opaque") is not False]
    if arrangement437:
        opaque = [c for c in opaque if not (isinstance(c,dict) and
                  c.get("opaque") is True and c.get("arranger_section_verified") is True)]
    if tracks_only and gaps and opaque:
        # An unsupported event inside a walked list cannot hide a track.
        # The native walker emits a children_unavailable entry for every
        # opaque track slot. Keep every such gap and every malformed row.
        # This exemption is for the directory only, not an arrangement read.
        def key302(row):
            p = row.get("event_path") if isinstance(row, dict) else None
            return tuple(p) if isinstance(p, list) and p and all(type(i) is int and i >= 0 for i in p) else None
        rows302 = {}
        for n in tree.get("nodes") or []:
            k = key302(n)
            if k:
                rows302[k] = None if k in rows302 else n
        def listed_event(row):
            key = key302(row)
            n = rows302.get(key)
            parent = rows302.get(key[:-1]) if key else None
            return (n and parent and row.get("opaque") is True and n.get("formal_track_compatible") is False
                    and parent.get("formal_track_compatible") is True and parent.get("iterator_observed") is True
                    and parent.get("event_ref") and n.get("parent_event_ref") == parent["event_ref"])
        opaque = [c for c in opaque if not listed_event(c)]
    if opaque:
        issues.append(f"{len(opaque)} unknown or opaque object(s): "
                      + ", ".join(str(c.get("class")) if isinstance(c, dict) else "?" for c in opaque[:4]))
    # host16_tracks_read.inc censusGaps: the tempo, meter, transpose and chord collections are not
    # clip lists. Require both sides of that exception, never just the container.
    excluded = 0
    if gaps:
        owners = {".?AVMTempoTrackNode@Steinberg@@": "MTempoTrackEvent",
                  ".?AVMSignatureTrackNode@Steinberg@@": "MSignatureTrackEvent",
                  ".?AVMTransposeTrackNode@Steinberg@@": "MTransposeTrackEvent",
                  ".?AVMChordTrackNode@Steinberg@@": "MChordTrackEvent"}
        by_path, nodes = {}, {}
        def path(row):
            p = row.get("event_path") if isinstance(row, dict) else None
            return tuple(p) if isinstance(p,list) and p and all(type(i) is int and i >= 0 for i in p) else None
        for row in classes:
            if isinstance(row, dict):
                by_path.setdefault(path(row), []).append(row.get("class"))
        for n in tree.get("nodes") or []:
            nodes.setdefault(path(n), []).append(n)
        seen = set()
        for row in gaps:
            key = path(row)
            row = row if isinstance(row, dict) else {}
            owner = owners.get(str(row.get("container_class")))
            track = nodes[key][0] if key and len(nodes.get(key, ())) == 1 else None
            if (track and key not in seen and owner and by_path.get(key) == [owner]
                    and track.get("formal_track_compatible") is True
                    and track.get("iterator_observed") is not True
                    and (not track.get("native_class_rva")
                         or _SPECIAL_TRACKS16.get(str(track["native_class_rva"]), (None,))[0] == owner)
                    and row.get("reason") == "container_class_not_an_element_list_on_build"):
                excluded += 1
                seen.add(key)
            else:
                issues.append(f"children of the object at path {row.get('event_path')} not listed ({row.get('reason')})")
    flag = tree.get("formal_track_children_traversal_complete")
    if flag is not True and not (flag is False and excluded and excluded == len(gaps)
                                and tree.get("ok") is True and tree.get("active_root_unchanged") is True
                                and tree.get("two_track_snapshots_stable") is True
                                and tree.get("node_count") == len(tree.get("nodes") or [])):
        issues.insert(0, "the bridge reports the track traversal incomplete")
    return issues


def _scope_evidence(tree):
    if tree.get("formal_track_children_traversal_complete") is True or not tree_issues(tree):
        return {}
    return {"formal_track_children_traversal_complete": tree.get("formal_track_children_traversal_complete"),
            "children_unavailable": tree.get("children_unavailable"), "track_tree_scope": "tracks_and_clips"}


def tree_nested(tree: dict) -> bool:
    """A nested (R14-B) tree: the root node (path []) is listed and tracks below a folder are listed."""
    return any(isinstance(n, dict) and n.get("event_path") == [] for n in tree.get("nodes") or [])


# The bound 16 profile, by generic track class. For display only. No subtype
# guesses for devices (bus, FX, Group, VCA), no track creation capability here.
_SPECIAL_TRACKS16 = {
    "4299fd0": ("MMarkerTrackEvent", "marker"),
    "44761a0": ("MTempoTrackEvent", "tempo"),
    "4474210": ("MSignatureTrackEvent", "signature"),
    "45a8eb0": ("MTimeScaleTrack", "ruler"),
    "42280a0": ("MChordTrackEvent", "chord"),
    "42c47a8": ("MPlayRangeTrackEvent", "arranger"),
    "4333a80": ("MSamplerTrackEvent", "sampler"),
    "425e6c0": ("MDrumTrackEvent", "drum"),
    "435f110": ("MTransposeTrackEvent", "transpose"),
    "4362198": ("MVideoTrackEvent", "video"),
}


# Typed 16 owners are MIDI destinations, not VST instrument slots.
_LAYER_MIDI16 = {"native_sampler_track_event": ("MSamplerTrackEvent", "sampler"),
                 "native_drum_track_event": ("MDrumTrackEvent", "drum")}


def _special_kinds16(tree, tracks):
    """Pair formal tracks and non-opaque named native classes in this one snapshot."""
    rows = tree.get("native_classes")
    if not isinstance(rows, list) or not rows:
        return {}

    def path(row):
        raw = row.get("event_path") if isinstance(row, dict) else None
        return tuple(raw) if isinstance(raw, list) and raw and all(type(i) is int and i >= 0 for i in raw) else None

    classes, owners, kinds = {}, {}, {}
    for row in rows:
        key = path(row)
        if key:
            classes[key] = row.get("class") if key not in classes and row.get("opaque") is False else None
    for ref, node in tracks.items():
        key = path(node)
        if key in classes:
            owners[key] = ref if key not in owners else None
    known = dict(_SPECIAL_TRACKS16.values())
    for key, ref in owners.items():
        if not ref:
            continue
        node, name = tracks[ref], classes[key]
        family=node.get("native_class_family")
        if not isinstance(name, str) or name not in known:
            continue
        if family and (not isinstance(family, str) or _LAYER_MIDI16.get(family) != (name, known[name])):
            continue
        rva = node.get("native_class_rva")
        if (rva and _SPECIAL_TRACKS16.get(str(rva)) != (name, known[name])
                or node.get("native_concrete_class") not in (None, "", name)):
            continue
        kinds[ref] = known[name]
    return kinds


def _tracks(tree: dict) -> dict[str, dict]:
    return {n["event_ref"]: n for n in tree["nodes"]
            if isinstance(n, dict) and n.get("formal_track_compatible") is True and isinstance(n.get("event_ref"), str)}


def _name(node: dict) -> str | None:
    name = node.get("name")
    return name if isinstance(name, str) and node.get("name_complete", True) is not False else None


def scoped_id(target: str) -> bool:
    """An ID remains an ID even if a track was named after an earlier session's ID."""
    return isinstance(target, str) and bool(_PART_ID.fullmatch(target.lower()) or _MIXER_ID.fullmatch(target.lower()))


def match_tracks(project, nodes: dict, target: str, *, prefer_exact=True) -> list[str]:
    if scoped_id(target):
        return [r for r in nodes if f"{project.id}.{r}" == target.lower()]
    if not isinstance(target, str) or not target:
        return []
    matches = [r for r, n in nodes.items() if _name(n) and _name(n).casefold() == target.casefold()]
    exact = [r for r in matches if _name(nodes[r]) == target] if prefer_exact else []
    return exact or matches


def _midi_parts(tree: dict, project) -> tuple[dict[str, dict], list[dict]]:
    tracks = _tracks(tree)
    parts = []
    for n in tree["nodes"]:
        identity = n.get("typed_content_identity") if isinstance(n, dict) else None
        if (isinstance(identity, dict) and identity.get("kind") == "midi_part"
                and n.get("native_concrete_class_verified") is True and n.get("native_concrete_class") == "MMidiPartEvent"
                and n.get("parent_event_ref") in tracks and isinstance(n.get("event_ref"), str)
                and _HEX.fullmatch(n["event_ref"])):
            parts.append(n)
    return tracks, parts


def _choices(project, tracks: dict, parts: list[dict]) -> str:
    if not parts:
        return "No MIDI part is listed in the active project's tracks."
    rows = [f"{project.id}.{p['event_ref']}"
            + (f" {_name(p)!r}" if _name(p) else "")
            + f" (track {tracks[p['parent_event_ref']].get('name')!r})" for p in parts[:12]]
    return "MIDI parts: " + "; ".join(rows) + ("; ..." if len(parts) > 12 else "") + "."


def _marked_hint298(frame):
    why = frame.get("error")
    if why in ("no_midi_part_selected", "multiple_midi_parts_selected"):
        return "Select one MIDI Part in the Project or pass its exact Part ID from arrangement_read."
    if why == "marked_project_changed":
        return "The project changed. Request the current Part again."
    return "The event marks are unknown. Use the exact Part ID with scope='part_selection' on a supporting bridge."


def _marked_fields298(entry):
    return dict(selection_scope="part_selection", selection_source=entry["selection_source"],
                selection_part_source=entry["selection_part_source"], active_editor_verified=False)


def _editor_fields476(entry):
    from .host16_score import editor_marks476
    if editor_marks476(entry):
        return dict(selection_source=entry["editor_source"], current_context_index=None,
                    editor_view_verified=False, active_editor_verified=False)
    return {}


def _editor_read_hint(frame: dict) -> str:
    reason = frame.get("error") or frame.get("reason")
    if reason in ("no_midi_part_selected", "multiple_midi_parts_selected"):
        return ("For the Lower Zone select one MIDI Part in the Project and mark events in that Part. "
                "For a read by Part ID use scope='part_selection'.")
    if reason == "no_current_piano_editor_for_active_project":
        return ("The selection is unknown. A Key Editor in the Lower Zone may not be detected. "
                "Use the upper-right arrow to open the Key Editor in a separate window, "
                "make the intended Part active and check its selection. "
                "For a whole-Part read only, supply part=<Part ID> with scope='part'.")
    if reason == "editor_current_piano_view_ambiguous":
        return ("More than one editor binding matched. The selection is unknown. "
                "Keep a single Key Editor for this project with the intended Part active.")
    if reason == "requested_part_not_current_in_key_editor":
        return ("The requested Part does not match the current event selection. "
                "Check the active Key Editor Part or the single selected Project Part for the Lower Zone.")
    if reason in ("editor_project_changed", "editor_context_changed_during_read", "editor_window_list_changed"):
        return "The active project or editor changed. Recheck the project, Part and selection."
    return "Open the Key Editor with the intended MIDI Part active, or use scope='part'."


def read_parts(session: MailboxSession, refs: list[str], only: ReadChainOnly, extra: str = "", *,
               editor_root: str | None = None, marked_root: str | None = None) -> dict:
    """One read_midi_parts request (refs in request order, at most REQUEST_PARTS); the 15 reply shape is checked."""
    _require_reads(only)
    if marked_root is not None:
        if editor_root is not None or len(refs) > 1:
            raise ValueError("Use one MIDI Part and one selection scope.")
        if ((only.status.get("read_chain") or {}).get("midi_features") or {}).get("part_selection_v1") is not True:
            raise BridgeError("This bridge does not read selection marks in a Part. "
                              "Use editor_selection with the current Key Editor.", outcome="not_submitted")
        wire = f"{READ}:marked_root={marked_root}" + (f":part_id={refs[0]}" if refs else "")
    elif editor_root is not None:
        wire = f"{READ}:editor_root={editor_root}" + (f":part_id={refs[0]}" if refs else "")
    else:
        wire = f"{READ}:parts={','.join(refs)}"
    reply = session.call(wire + extra)
    parts = reply.get("parts") if isinstance(reply, dict) else None
    columns = reply.get("columns") if isinstance(reply, dict) else None
    if editor_root is not None or marked_root is not None:
        if not isinstance(parts, list) or len(parts) != 1 or not isinstance(parts[0], dict):
            frame = reply if isinstance(reply, dict) else {}
            hint = _marked_hint298(frame) if marked_root is not None else _editor_read_hint(frame)
            if (editor_root is not None and
                    ((only.status.get("read_chain") or {}).get("midi_features") or {}).get("part_selection_v1") is True
                    and frame.get("error") == "no_current_piano_editor_for_active_project"):
                hint = ("For Lower Zone marks, use scope='part_selection' with the intended part ID or one "
                        "selected MIDI Part in the Project. No floating window is needed. This does not identify the active editor.")
            raise _refused(READ, frame, only, hint)
        if not refs:
            active = parts[0].get("part_id")
            if not isinstance(active, str) or not _HEX.fullmatch(active):
                raise _refused(READ, {}, only, "The selected MIDI Part could not be identified." if marked_root is not None
                               else "The current editor Part could not be identified.")
            refs = [active]
    if (not isinstance(reply, dict) or reply.get("ok") is not True or reply.get("project_touched") is True
            or reply.get("read_only") is False or not isinstance(columns, list) or columns[:len(COLUMNS)] != COLUMNS
            or not isinstance(parts, list) or [p.get("part_id") if isinstance(p, dict) else None for p in parts] != refs):
        raise _refused(READ, reply if isinstance(reply, dict) else {}, only)
    if (reply.get("pid", only.status.get("pid")) != only.status.get("pid")
            or only.status.get("thread") is not None and reply.get("thread", only.status["thread"]) != only.status["thread"]
            or ":details=1" in extra and any(p.get("ok") is True and "event_details" not in p for p in parts)):
        raise BridgeError("The MIDI read did not match the current host or requested detail format.",
                          outcome="not_submitted")
    return reply


def _part_entry(reply: dict, ref: str, only: ReadChainOnly) -> tuple[dict, list[dict], int]:
    entry = next(p for p in reply["parts"] if p.get("part_id") == ref)
    if entry.get("ok") is not True:
        error = str(entry.get("error") or "part not readable")
        hint = (" The part is inside a folder track, which this build does not read yet: read it on Cubase 15."
                if "folder" in error else
                " Unrecognised event. For a Part with lyrics, midi_read_notes(native_score=true) can "
                "inspect the native score rows. Other score types may be unavailable." if "event_class" in error else
                " Call arrangement_read for current part IDs.")
        role = entry.get("blocked_event_role")
        if error == "event_class_without_pinned_tick_layout" and role in (
                "MScoreEvent_non_lyric", "MLineEvent", "NoteHanger", "MChordEvent", "MScaleEvent"):
            hint = f" Unsupported native event in this Part ({role})."
        raise BridgeError(f"{READ}: {error}. {only.label}: nothing was read from this part and nothing was changed."
                          + hint, outcome="not_submitted", request_id=reply.get("id"))
    rows = entry.get("rows")
    origin = (entry.get("origin") or {}).get("tick") if isinstance(entry.get("origin"), dict) else None
    if (not isinstance(rows, list) or entry.get("returned") != len(rows) or type(origin) not in (int, float)
            or any(not isinstance(r, list) or len(r) != len(reply["columns"]) for r in rows)):
        raise _refused(READ, entry, only)
    events = [dict(zip(reply["columns"], r)) for r in rows]
    if "event_details" in entry:
        from .host16_midi_details import merge
        events = merge(entry, events)
    return entry, events, origin


def _note_points485(entry, row, note):
    """Only direct values from this detail row. Never turn omitted rows into zero points."""
    from .host16_part_tools import point_ticks485
    snap=note.get("expression_snapshot")
    data=row.get("direct_expression_rows")
    if (row.get("note_expression") is not True or row.get("event_id")!=note.get("id")
            or not isinstance(snap,dict) or snap.get("complete") is not True
            or not isinstance(data,list) or not data or type(snap.get("points_seen")) is not int
            or len(data)>snap["points_seen"]):
        return
    base=(entry.get("time_base") or {}).get("value")
    seen,streams,points={note["id"]},set(),[]
    for item in data:
        if not isinstance(item,list) or len(item)!=5:
            return
        child,stream,param,pos,value=item
        if (not all(isinstance(i,str) and _HEX.fullmatch(i) and int(i,16) for i in (child,stream))
                or child==stream or child in seen or child in streams or stream in seen
                or type(param) is not int or not 0<=param<=0xffffffff
                or not _num(pos) or not _num(value) or not 0<=value<=1):
            return
        seen.add(child)
        streams.add(stream)
        points.append(dict(note_id=note["id"],point_id=child,stream_id=stream,parameter_id=param,
                           stored_native_position=pos,normalized_value=value,
                           **point_ticks485(note.get("project_start_tick"),pos,entry.get("time_source"),base)))
    note["expression_snapshot"]=dict(snap,value_points=points,formal_time_available=False,
                                     value_points_scope="direct_native_note_changes")


def _tick(value):
    return int(value) if isinstance(value, (int, float)) and float(value).is_integer() else value


def _num(value) -> bool:
    return type(value) in (int, float) and math.isfinite(value)


def _bounds(entry: dict) -> dict | None:
    b = entry.get("bounds") if isinstance(entry.get("bounds"), dict) else {}
    start = (b.get("start") or {}).get("tick") if isinstance(b.get("start"), dict) else None
    end = (b.get("end") or {}).get("tick") if isinstance(b.get("end"), dict) else None
    if type(start) in (int, float) and type(end) in (int, float) and end >= start:
        return {"project_start_tick": _tick(start), "project_end_tick": _tick(end)}
    return None


def tick_argument(value, name: str, only: ReadChainOnly, why: str | None = None):
    """A position argument when no meter map is readable: exact only when it already is a project tick."""
    if value is None:
        return None
    from ..musical_notation import parse_musical_position
    from .music import ProjectTick
    parsed = parse_musical_position(value)
    if isinstance(parsed, ProjectTick):
        return parsed.project_tick
    raise ValueError(f"{only.label}: {name}={value!r} is a bar/beat position, but the meter map is not readable on "
                     f"this host now ({why or 'the bridge cannot read the meter map on this host yet'}), so it "
                     f"cannot be turned into a tick exactly. Give it in project ticks: '{name}': 'tick:<n>' or "
                     f"{{'project_tick': <n>}} (480 per quarter note; every note's project_start_tick and the part "
                     "bounds come back in ticks).")


# ------------------------------------------------------------------------------------------------ time base
def _score_grid(session, project, only, why, *, frame=None):
    """Meter labels only. Lane clocks and exact project seconds come from the lane itself."""
    from .music import ScoreGrid
    grid = None
    if GRID in only.enabled:
        if frame is None:
            frame = session.call(GRID)
        if _ok_reply(frame, project) and _clock_matches(frame, project):
            signatures = ((frame.get("replica") or {}).get("signatures") or {}) if isinstance(frame.get("replica"), dict) else {}
            reason = signatures.get("bars_beats_unavailable_why")
            try:
                grid = ScoreGrid.from_native(frame) if not reason else None
            except ValueError as exc:
                reason = str(exc)
            if grid is None:
                why["bbt"] = f"{GRID}: {reason or 'no qualified meter map'}"
        else:
            why["bbt"] = f"{GRID}: {(frame or {}).get('error') or 'no reply'}"
    else:
        why["bbt"] = only.why_off(GRID)
    return grid


def time_base(session: MailboxSession, project, only: ReadChainOnly, *, frames=None):
    """(ScoreGrid | None, TempoMap | None, {field: why}) from the 16 bridge's meter and tempo reads, parsed by the
    same 15 code. Seconds are used only from a source the bridge names as sound (host cache confirmed, fixed tempo,
    or its own recompute of the host's arithmetic - then from `replica_seconds`, never from a stale cache);
    `tempo_map_cache_mismatch` or any other source means no seconds, with that reason."""
    from ..musical_notation import TempoMap
    why: dict[str, str] = {}
    grid = (_score_grid(session, project, only, why) if frames is None else
            _score_grid(session, project, only, why, frame=frames[0]))
    tempo = None
    if TEMPO in only.enabled:
        frame = session.call(TEMPO) if frames is None else frames[1]
        if _ok_reply(frame, project) and _clock_matches(frame, project):
            info = ((frame.get("replica") or {}).get("tempo") or {}) if isinstance(frame.get("replica"), dict) else {}
            source, reason = info.get("seconds_source"), info.get("seconds_unavailable_why")
            if reason or source not in SECONDS_SOURCES:
                why["seconds"] = f"{TEMPO}: {reason or source or 'the bridge named no seconds source'}"
            else:
                tempo = TempoMap.from_native_nodes(frame, ppq=grid.ppq if grid is not None else 480)
                if tempo is not None and source == "tempo_map_replica_bridge_recomputed" and tempo.fast_path_mode is not True:
                    secs = frame.get("replica_seconds")
                    if isinstance(secs, list) and len(secs) == len(tempo.nodes) and all(_num(s) for s in secs):
                        tempo = _replace(tempo, nodes=tuple(_replace(n, seconds=float(s))
                                                            for n, s in zip(tempo.nodes, secs)))
                    else:
                        tempo = None
                if tempo is None:
                    why["seconds"] = f"{TEMPO}: the tempo nodes are not readable as a tempo map"
        else:
            why["seconds"] = f"{TEMPO}: {(frame or {}).get('error') or 'no reply'}"
    else:
        why["seconds"] = only.why_off(TEMPO)
    for key in ("position", "start_position", "end_position"):
        if "bbt" in why:
            why[key] = why["bbt"]
    if "seconds" in why:
        why["length_seconds"] = why["seconds"]
    if "bbt" in why or "seconds" in why:
        why["at"] = why.get("bbt") or why["seconds"]
    return grid, tempo, why


# ------------------------------------------------------------------------------------------- MIDI parts
SELECTED = "inspect_project_selected_objects"


def selected_part(session: MailboxSession, project, parts: list[dict]) -> dict | None:
    """The one selected MIDI Part, by the reader of 15; None when it is not exactly one."""
    from .host import Part, selected_parts
    chosen = selected_parts(session, [Part(n, project) for n in parts])
    return next(n for n in parts if f"{project.id}.{n['event_ref']}" == chosen[0]) if chosen and len(chosen) == 1 else None


class PartNamesTrack(BridgeError):
    """Name resolution only. Before any host submission, bind the alias to its original track ID."""
    def __init__(self, project, ref, target):
        super().__init__(f"{target!r} is a track, not a MIDI Part. Use track= for this target.",
                         outcome="not_submitted")
        self.track_id = f"{project.id}.{ref}"


def _selection_from_tree(tree, parts):
    """Current Part rows only. None means the older selection read is still needed."""
    # host16_tracks_read.inc emitNode and select16::opInspect observe the same bit.
    # A track flag is NOT a Part flag. A partial list cannot prove uniqueness.
    if not parts or tree_issues(tree, arrangement437=True) or any(type(p.get("part_selected")) is not bool for p in parts):
        return None
    count = sum(1 for n in tree["nodes"] if isinstance(n, dict) and
                (n.get("native_concrete_class") == "MMidiPartEvent"
                 or isinstance(n.get("typed_content_identity"), dict)
                 and n["typed_content_identity"].get("kind") == "midi_part"))
    if count != len(parts) or len({p["event_ref"] for p in parts}) != len(parts):
        return None
    return [p for p in parts if p["part_selected"]]


def _ambiguous_part_name(want, hit, tree, exact):
    # Do not block an explicit ID or a verified selected Part. For a name, the
    # normal exact-case preference stands. Unrelated truncated labels (including
    # those on other track classes) need not interfere with an edit.
    # A tempo or signature value list is not a Part list. Require the same
    # path, owner, container and snapshot evidence as arrangement_read.
    if hit.get("name_truncated") or (tree.get("formal_track_children_traversal_complete") is False
                                     and tree_issues(tree, arrangement437=True)):
        return True
    goal = want if exact else want.casefold()
    for row in tree["nodes"]:
        if row is hit or not isinstance(row, dict):
            continue
        identity = row.get("typed_content_identity")
        if (row.get("native_concrete_class") != "MMidiPartEvent" and
                not (isinstance(identity,dict) and identity.get("kind")=="midi_part")):
            continue
        label = row.get("name")
        if not isinstance(label,str):
            if row.get("name_complete") is False:
                return True
            continue
        value = label if exact else label.casefold()
        if value == goal or (row.get("name_complete") is False or row.get("name_truncated")) and goal.startswith(value):
            return True
    return False


def _target(session: MailboxSession, only: ReadChainOnly, part: str | None, scope: str, *, edit: bool = False):
    """Resolve a selection or name against this request, including during cubase_batch."""
    if scope == "part_selection" and not edit:
        from .batch_scope import fresh_reads
        with fresh_reads():
            if part is None or part == "@selected":
                return observe_project(session, only), None, None, None
            if scoped_id(part):
                project = observe_project(session, only)
                ref = part.lower().removeprefix(project.id + ".")
                if not part.lower().startswith(project.id + ".") or not _HEX.fullmatch(ref):
                    raise BridgeError("The requested MIDI Part ID is not current in this project.", outcome="not_submitted")
                return project, ref, None, None
            return _resolve_target(session, only, part, scope, edit=False)
    if part is not None and scoped_id(part):
        return _resolve_target(session, only, part, scope, edit=edit)
    from .batch_scope import fresh_reads
    with fresh_reads():
        return _resolve_target(session, only, part, scope, edit=edit)


def _resolve_target(session, only, part, scope, *, edit):
    """(project, part ref, part node | None, tree | None)."""
    if scope == "editor_selection":
        features = (only.status.get("read_chain") or {}).get("midi_features") or {}
        if features.get("editor_selection") is not True:
            raise BridgeError(f"{only.label}: the Key Editor selection is not readable on this build yet. Pass "
                              "part=<part ID from arrangement_read> with scope='part'.", outcome="not_submitted")
    project = observe_project(session, only)
    if scope == "editor_selection" and part is None:
        # Resolve inside read_midi_parts. Project-window selection may be unrelated.
        return project, None, None, read_tree(session, project, only)
    if isinstance(part, str) and part.startswith(project.id + "."):
        ref = part[len(project.id) + 1:]
        if _HEX.fullmatch(ref):
            tree = read_tree(session, project, only) if tree_nested_enabled(only) else None
            node = next((n for n in (tree or {}).get("nodes") or [] if n.get("event_ref") == ref), None)
            # A project-qualified event ref already chooses the track, even if an
            # unrelated folder was not listed. An unqualified name still needs the full tree.
            if (edit and tree and node and node.get("formal_track_compatible") is True
                    and sum(1 for n in tree["nodes"] if isinstance(n, dict) and n.get("event_ref") == ref) == 1):
                raise PartNamesTrack(project, ref, part)
            return project, ref, node, tree
    tree = read_tree(session, project, only)
    tracks, parts = _midi_parts(tree, project)
    if part is None:
        observed = _selection_from_tree(tree, parts)
        if observed is not None:
            node = observed[0] if len(observed) == 1 else None
        else:
            node = selected_part(session, project, parts) if SELECTED in only.enabled and parts else None
        if node is not None:
            return project, node["event_ref"], node, tree
        if not edit and len(parts) == 1 and not tree_issues(tree, arrangement437=True):   # retain 16's read-only singleton shortcut
            return project, parts[0]["event_ref"], parts[0], tree
        if observed is not None or SELECTED in only.enabled:
            raise BridgeError("Select exactly one MIDI part in the Project window, or pass a part ID from arrangement_read "
                              f"or part_create. {_choices(project, tracks, parts)}", outcome="not_submitted")
        raise BridgeError(f"{only.label}: the Project-window part selection is not readable on this build yet, so "
                          f"pass part=<part ID or exact part name>. {_choices(project, tracks, parts)}",
                          outcome="not_submitted")
    if scoped_id(part):
        raise BridgeError("This MIDI part ID is stale or belongs to a different project. Call arrangement_read and "
                          f"pass a current part ID. {_choices(project, tracks, parts)}", outcome="not_submitted")
    if edit:
        # The 15 resolver checks a name observed before a handoff before treating it as a track.
        from . import cooperation
        turn = cooperation.current()
        if turn and turn.write and turn.previous and part in turn.previous:
            from .host import Part
            cooperation.verify_part(project, [Part(n, project) for n in parts], part)
    named = [p for p in parts if _name(p) is not None and _name(p).casefold() == part.casefold()]
    exact = [p for p in named if _name(p) == part]
    hits = exact or named
    if len(hits) == 1:
        if (edit or scope == "part_selection") and _ambiguous_part_name(part, hits[0], tree, bool(exact)):
            raise BridgeError(f"The current rows cannot uniquely identify the MIDI Part named {part!r}. "
                              f"Pass the intended part ID. {_choices(project, tracks, hits)}", outcome="not_submitted")
        return project, hits[0]["event_ref"], hits[0], tree
    if hits:
        raise BridgeError(f"{len(hits)} MIDI parts are named {part!r}: pass the part ID. "
                          f"{_choices(project, tracks, hits)}", outcome="not_submitted")
    if edit and not tree_issues(tree, arrangement437=True) and all(_name(p) is not None for p in parts):
        matches = match_tracks(project, tracks, part)
        if len(matches) == 1:
            raise PartNamesTrack(project, matches[0], part)
    names_known = any(_name(p) for p in parts)
    raise BridgeError(f"No MIDI part matching {part!r}"
                      + ("" if names_known else f": part names are not readable on {only.label} yet, so pass a part ID")
                      + f". {_choices(project, tracks, parts)}", outcome="not_submitted")


def scoped_events(session, only, project, ref, node, tree, scope, extra):
    """D156 midi_read_target / selected_editor_events in one 16 event capture, including empty Parts."""
    editor = scope == "editor_selection"
    marked = scope == "part_selection"
    implicit = ref is None
    if marked:
        from .batch_scope import fresh_reads
        with fresh_reads():
            reply = read_parts(session, [] if implicit else [ref], only, extra, marked_root=project.root)
        ref = reply["parts"][0]["part_id"]
    elif editor:
        reply = read_parts(session, [ref] if ref else [], only, extra, editor_root=project.root)
        ref = reply["parts"][0]["part_id"]
    else:
        reply = read_parts(session, [ref], only, extra)
    if "score_project_root" in reply and reply["score_project_root"] != project.root:
        raise BridgeError("The MIDI score read belongs to a different project.", outcome="not_submitted")
    entry, rows, origin = _part_entry(reply, ref, only)
    if marked:
        ids = [r.get("event_id") for r in rows]
        if (entry.get("selection_scope") != scope or entry.get("selection_complete") is not True
                or entry.get("selection_source") != "native_midi_event_selected_bit"
                or entry.get("selection_part_source") != ("single_selected_midi_part" if implicit else "explicit_part")
                or entry.get("selection_root") != project.root or entry.get("selection_part_id") != ref
                or entry.get("selected_event_ids") != ids
                or type(entry.get("event_count")) is not int or entry["event_count"] < len(ids)
                or type(entry.get("returned")) is not int
                or not all(isinstance(item,str) and _HEX.fullmatch(item) for item in ids)
                or len(set(ids)) != len(ids) or reply.get("read_only") is not True):
            raise BridgeError("Selection marks and MIDI rows did not match the same Part. The selection is unknown.",
                              outcome="not_submitted", request_id=reply.get("id"))
    if editor:
        from .host16_score import MARKS476, editor_marks476
        selected = entry.get("selected_event_ids")
        ids = [r["event_id"] for r in rows]
        if (entry.get("selection_scope") != "editor_selection" or entry.get("editor_selection_complete") is not True
                or entry.get("editor_root") != project.root or entry.get("editor_part_id") != ref
                or (entry.get("editor_source") == MARKS476 and not editor_marks476(entry))
                or not isinstance(selected, list) or selected != ids or len(set(ids)) != len(ids)):
            raise BridgeError("Cubase did not verify the editor selection with the MIDI snapshot.",
                              outcome="not_submitted")
        if node is None and tree:
            node = next((n for n in _midi_parts(tree, project)[1] if n["event_ref"] == ref), None)
    return ref, node, reply, entry, rows, origin


def tree_nested_enabled(only: ReadChainOnly) -> bool:
    """Read the tree for a part ID only when the time base is served too (an R15+ bridge, whose tree carries part
    names); the R11 path (no time base) kept its two-request read for a part ID."""
    return TREE in only.enabled and GRID in only.enabled


def midi_read(session: MailboxSession, only: ReadChainOnly, part: str | None, *, scope: str, kind: str,
              controller: int | None = None, start=None, end=None, detail=False, track=None, part_at=None, cc_page=None, note_context=None, native_score=False, note_page=None):
    """The raw (15 midi_read_fast shape) notes or CC of one part, plus the grid / tempo the facade's 15 enrichment
    uses (positions, at, duration_beats), plus {event_id: muted}. Returns (raw, grid, tempo, mutes)."""
    from ..musical_notation import cc_name, ticks_to_beats
    from .midi_read_fast import decode7, host_controller_names, row_controller_name
    from .tick_inputs import bbt3_to_cubase
    from .host16_midi_scope import read_target, scoped
    score_requested = kind == "note" and native_score
    address = (session, only, part, scope, track, part_at)
    project, ref, node, _tree, (grid, tempo, why), target = (
        read_target(*address, native_score=True) if score_requested else read_target(*address))
    if grid is None:   # a bar/beat range needs the meter map: refuse before the read, naming the tick form
        tick_argument(start, "start", only, why.get("bbt"))
        tick_argument(end, "end", only, why.get("bbt"))
    from . import host16_midi_details as details
    extra = details.for_edit(only)
    features = (only.status.get("read_chain") or {}).get("midi_features") or {}
    if score_requested:
        from . import host16_score
        extra += host16_score.options(features, scope)
    elif kind == "note" and features.get("strum") is True:
        # Lyrics belong to the explicit score view only. Strum belongs to
        # the requested notes even when detail/cohort capture is off.
        extra += ":strum=1"
    request_cohort = None
    if detail and kind == "note":
        from . import host16_midi_guard
        if features.get("expression_snapshot_v1") is True and details.available(only):
            extra += ":expression_snapshot=1"
        # The native reader has the same directory already. Use the same
        # protocol boundary as edits, without requiring write permission.
        request_cohort = host16_midi_guard.modern(only)
        if request_cohort:
            extra += ":cohort=1"
    plan310 = None
    if not score_requested and features.get("row_page_v1") is True and details.available(only):
        filters310 = cc_page if kind == "cc" else note_page
        plan310 = details.row_page310(scope, kind, grid, tempo, filters310, controller)
        if plan310:
            extra += ":row_page=" + plan310[0]
    if scope == "part_selection":
        extra += ":kinds=note" if kind == "note" else ":kinds=cc"
    ref, node, reply, entry, rows, origin = scoped(target, session, only, project, ref, node, _tree, scope, extra)
    page310 = details.check_page310(plan310, entry, rows) if plan310 else None
    ppq = reply.get("ppq") if type(reply.get("ppq")) is int and reply.get("ppq") > 0 else 480
    replica = reply.get("time_base_replica") if isinstance(reply.get("time_base_replica"), dict) else {}
    if any(r.get("bbt") is None for r in rows) and "bbt" not in why:
        why["bbt"] = f"{READ}: {(replica.get('signatures') or {}).get('bars_beats_unavailable_why') or 'bbt not served'}"
    if any(r.get("seconds") is None for r in rows) and "seconds" not in why:
        why["seconds"] = f"{READ}: {(replica.get('tempo') or {}).get('seconds_unavailable_why') or 'seconds not served'}"
    events, mutes = [], {}
    # One authority for time: a column the time base refuses (cache mismatch, unanchored meters) is not taken from
    # the row either, so a position never comes from a source the bridge itself calls unsound.
    keep_bbt, keep_seconds = grid is not None, tempo is not None
    cc_names = host_controller_names(entry, reply) if kind == "cc" else {}
    for r in rows:
        if r["kind"] != kind or (controller is not None and r["data1"] != controller):
            continue
        if not (keep_bbt and keep_seconds):
            r = dict(r, bbt=r["bbt"] if keep_bbt else None, seconds=r["seconds"] if keep_seconds else None)
        if kind == "note":
            length = r["length_tick"] or 0
            item = {"id": r["event_id"], "pitch": r["data1"], "velocity": decode7(r["data2_normalized"]),
                    "channel": r["channel"] + 1, "start_tick": _tick(r["tick"] - origin), "duration_ticks": _tick(length),
                    "project_start_tick": _tick(r["tick"]), "project_end_tick": _tick(r["tick"] + length),
                    "bbt": bbt3_to_cubase(r["bbt"]), "seconds": r["seconds"],
                    "duration_beats": ticks_to_beats(length, ppq)}
            if type(r.get("release_byte")) is int and 0 <= r["release_byte"] <= 127:
                item["release_velocity"] = r["release_byte"]
        else:
            item = {"id": r["event_id"], "controller": r["data1"], "value": decode7(r["data2_normalized"]),
                    "channel": r["channel"] + 1, "start_tick": _tick(r["tick"] - origin), "project_tick": _tick(r["tick"]),
                    "bbt": bbt3_to_cubase(r["bbt"]), "seconds": r["seconds"]}
            if name := row_controller_name(r, cc_names):
                item.update(controller_name=name, controller_name_source="host")
            elif name := cc_name(r["data1"]):
                item["controller_name"] = name
        if details.available(only):
            details.enrich(r, item)
            if detail and kind=="note" and "direct_expression_rows" in r:
                _note_points485(entry, r, item)
            if kind == "cc":
                item["muted"] = r["muted"]
        events.append(item)
        mutes[r["event_id"]] = r.get("muted") if type(r.get("muted")) is bool else None
    name = _name(node) if isinstance(node, dict) else None
    raw = {"part_id": f"{project.id}.{ref}", "part_name": name, "complete": True,
           "timing_unit": "part_local_native_tick", "content_origin_tick": _tick(origin), "native_path": READ,
           "host": only.label, "source": "Cubase 16 memory read (read_midi_parts, probe level 0, no host call)"}
    if (bounds := _bounds(entry)) is not None:
        raw["part_bounds"] = bounds | {"content_origin_tick": _tick(origin)}
    names = [k for k in ("position", "start_position", "end_position", "at", "bbt", "seconds") if k in why]
    if name is None:
        names.append("part_name")
    names += [n for n in reply.get("unavailable_on_build") or [] if n == "sysex_rows"]
    if kind == "cc" and (not details.available(only) or any("curve" not in ev for ev in events)):
        names.append("curve_shape")
    raw["unavailable_on_build"] = _unavailable(only, names, why)
    raw["ticks_per_quarter"] = ppq
    details.part_facts(entry, raw, project, node, only=only)
    if scope == "part_selection":
        raw.update(_marked_fields298(entry))
    elif scope == "editor_selection":
        raw["selection_scope"] = scope
        raw.update(_editor_fields476(entry))
    if kind == "note":
        raw.update(notes=events, note_count=len(events))
        if page310:
            raw["_matched_notes310"] = page310["matched"]
        if note_context is None:
            from .host16_midi_turn import remember
            remember(raw, entry, rows, scope=scope)
        else:
            # The public facade filters and paginates after enriching the note
            # data. Defer only its turn observation, without a second read.
            note_context.append((entry,rows))
        if request_cohort is not None:
            raw["shared_copy"] = details.shared_copy(entry, project, ref, requested=request_cohort)
        if native_score:
            raw["native_score"] = host16_score.observe(entry, rows, features, ref, raw["part_id"], scope)
        from .host16_features import note_extras
        if not score_requested or scope in ("editor_selection", "part_selection"):
            # Do not turn an older bridge's lyric count or a missing Strum
            # extension into an unsolicited full-Part read. The Strum hint
            # preserves 'unavailable' rather than claiming a verified zero.
            decorations = {"strum_offsets": entry.get("strum_offsets") or {"rows": [], "evidence": "audit_missing"}}
            note_extras(session, ref, decorations, only, raw)
        else:
            note_extras(session, ref, entry, only, raw)
    else:
        raw.update(controls=events, control_count=len(events))
        from .host16_midi_turn import remember_lanes
        if page310:
            raw.update(page310)
        elif cc_page is not None:
            from . import midi_program
            raw = midi_program.page(raw, "controls", grid, tempo, *cc_page)
        remember_lanes(raw["part_id"], entry, rows, raw["controls"], scope, "cc")
    return raw, grid, tempo, mutes


# ------------------------------------------------------------------------------------------- arrangement
def _audio_rows(session: MailboxSession, project, only: ReadChainOnly) -> tuple[dict[str, dict], dict[str, dict], dict]:
    """({audio event ref: geometry+mute}, {audio part ref: row}, {field: bridge reason}) from inspect_audio_events_all
    (all pages, one capture token)."""
    from .host16_audio import sample
    return sample(session, project, only)


def _raw_geometry(row: dict, prefix: str = "native_") -> dict:
    return {"start": row.get(f"{prefix}start_parent_domain", row.get(f"{prefix}start_raw")),
            "length": row.get(f"{prefix}length_raw"), "offset": row.get(f"{prefix}offset_raw"),
            "unit": "unconverted native value (unit not verified on this host)"}


def has_bounds_only(only):
    chain = only.status.get("read_chain")
    features = chain.get("midi_part_features") if isinstance(chain, dict) else None
    return getattr(only, "reads", False) and isinstance(features, dict) and features.get("bounds_only_v1") is True


def read_bounds_only(session, only, project, refs, paths):
    """Positions from the current directory. Never treat a projection as an empty MIDI Part."""
    if not has_bounds_only(only):
        raise BridgeError("Compact Part reads are not advertised by this bridge.", outcome="not_submitted")
    reply = read_parts(session, refs, only, ":bounds_only=1")
    if not (reply.get("bounds_only") is True and reply.get("read_only") is True
            and reply.get("event_payload_observed") is False and reply.get("host_calls_this_request") == 0
            and reply.get("project_touched") is False and reply.get("pid") == project.pid
            and reply.get("thread") == project.thread and reply.get("active_root") == project.root):
        raise BridgeError(f"The Part bounds read no longer matches {project.id}.",
                          request_id=reply.get("id"), outcome="not_submitted")
    for ref, path, entry in zip(refs, paths, reply["parts"], strict=True):
        if ("rows" in entry or entry.get("ok") is True and
                (not path or entry.get("part_path") != path)):
            raise BridgeError(f"The MIDI Part {project.id}.{ref} no longer matches path {path}.",
                              request_id=reply.get("id"), outcome="not_submitted")
    return reply


def _page_bounds(session, only, refs, tempo, *, optional=False, project=None, nodes=None):
    bounds: dict[str, dict | str] = {}
    for start in range(0, len(refs), REQUEST_PARTS):
        page = refs[start:start + REQUEST_PARTS]
        try:
            if project is not None and nodes is not None and has_bounds_only(only):
                paths = [".".join(map(str, nodes[ref].get("event_path") or [])) for ref in page]
                reply = read_bounds_only(session, only, project, page, paths)
            else:
                # A legacy one-tick filter keeps most rows out of the reply.
                reply = read_parts(session, page, only, ":from=t:0:to=t:1")
        except BridgeError as exc:
            if not optional:
                raise
            bounds.update(dict.fromkeys(refs[start:], str(exc)))
            break
        for entry in reply["parts"]:
            b = _bounds(entry) if entry.get("ok") is True else None
            if isinstance(b, dict):
                seconds = (entry.get("bounds") or {})
                s0 = (seconds.get("start") or {}).get("seconds") if isinstance(seconds.get("start"), dict) else None
                s1 = (seconds.get("end") or {}).get("seconds") if isinstance(seconds.get("end"), dict) else None
                if _num(s0) and _num(s1) and tempo is not None:
                    b |= {"project_start_seconds": s0, "project_end_seconds": s1}
            bounds[entry["part_id"]] = b if b is not None else str(entry.get("error") or "part bounds not readable")
    return bounds


def arrangement_read(session: MailboxSession, only: ReadChainOnly, tracks: list[str] | None, offset: int,
                     limit: int, *, event_ids=None):
    """(page, grid, tempo): the arrangement page in the 15 item shape (the facade adds positions / at exactly as on
    15). MIDI parts of every track (nested), audio events and audio parts when the bridge lists them."""
    project = observe_project(session, only)
    tree = read_tree(session, project, only)
    track_nodes, parts = _midi_parts(tree, project)
    grid, tempo, why = time_base(session, project, only)
    part_refs = {p["event_ref"] for p in parts}
    clips = []
    for n in tree["nodes"]:
        ref = n.get("event_ref") if isinstance(n, dict) else None
        identity = n.get("typed_content_identity") if isinstance(n, dict) else None
        kind = identity.get("kind") if isinstance(identity, dict) else None
        if ref in part_refs:
            clips.append(("midi_part", n))
        elif (kind in ("audio_event", "audio_part") and n.get("parent_event_ref") in track_nodes
              and isinstance(ref, str) and AUDIO in only.enabled):
            clips.append((kind, n))
    if tracks is not None:
        chosen = set()
        for want in tracks:
            hits = match_tracks(project, track_nodes, want)
            if len(hits) != 1:
                labels = {}
                if len(hits) > 1 and tree.get("instrument_stacks"):
                    from .host16_features import stack_roles
                    roles, _ = stack_roles(tree)
                    keys = {"instrument_stack":"parent track_id", "stack_midi":"midi_track_id",
                            "stack_group":"group_track_id", "stack_layer":"layers[].track_id"}
                    for ref in hits:
                        kind = roles.get(ref, {}).get("kind")
                        if kind in keys:
                            labels[ref] = f" [{keys[kind]}]"
                names = ", ".join(f"{n.get('name')!r} ({project.id}.{r}){labels.get(r,'')}" for r, n in track_nodes.items())
                if labels:
                    raise ValueError(f"Track {want!r} matches {len(hits)} tracks. Use the full ID for the intended "
                                     f"role. For a Part use its track_id from project_overview. Tracks: {names}.")
                raise ValueError(f"Track {want!r} matches {len(hits)} tracks. Use a current track ID or an exact "
                                 f"name: {names}.")
            chosen.update(hits)
        clips = [c for c in clips if c[1]["parent_event_ref"] in chosen]
    if event_ids is not None:
        from .arrangement486 import targets
        clips,missing_ids=targets(clips,project,event_ids)
    page = clips[offset:offset + limit]
    # Only an audio-bearing page needs the detailed capture. A single selected
    # track can use the bridge's existing owner filter for events AND Parts.
    # Never turn multi-track selection into a loop of per-track captures.
    need_audio = any(kind in ("audio_event","audio_part") for kind,_ in page)
    audio_events, audio_parts, audio_why = {}, {}, {}
    capture_track = None
    if need_audio:
        from .host import HEX_HANDLE
        flags = (only.status.get("read_chain") or {}).get("audio_features") or {}
        scopes=chosen if tracks is not None else ()
        if event_ids is not None:
            scopes={n["parent_event_ref"] for kind,n in page if kind in ("audio_event","audio_part")}
        if len(scopes)==1 and flags.get("details") is True:
            ref = next(iter(scopes))
            if isinstance(ref,str) and HEX_HANDLE.fullmatch(ref):
                capture_track = ref
        if event_ids is not None or len(page) < len(clips):
            from .host16_audio import sample
            wanted = {node["event_ref"] for kind,node in page if kind == "audio_event"}
            audio_events, audio_parts, audio_why = sample(session, project, only, track=capture_track, _page_refs=wanted)
        elif capture_track is None:
            audio_events, audio_parts, audio_why = _audio_rows(session, project, only)
        else:
            from .host16_audio import sample
            audio_events, audio_parts, audio_why = sample(session, project, only, track=capture_track)
    refs = [n["event_ref"] for kind, n in page if kind == "midi_part"]
    bounds = _page_bounds(session, only, refs, tempo, project=project,
                          nodes={n["event_ref"]: n for kind, n in page if kind == "midi_part"})
    from .host16_audio import clip_times
    clip_source = None if audio_why.get("audio_capture") else clip_times(session, project, only, page, audio_events, track_nodes, arrangement_page=True)
    items = []
    for kind, n in page:
        ref, parent = n["event_ref"], n["parent_event_ref"]
        track = track_nodes[parent]
        item = {"id": f"{project.id}.{ref}", "track_id": f"{project.id}.{parent}",
                "track_name": track.get("name") if isinstance(track.get("name"), str) else None,
                "name": _name(n), "kind": kind}
        selected = n.get("part_selected" if kind=="midi_part" else "clip_selected")
        if type(selected) is bool:
            item["selected"] = selected
        if kind == "midi_part":
            b = bounds.get(ref)
            if isinstance(b, dict):
                item.update(timing_status="verified", **b)
            else:
                item.update(timing_status="unavailable", timing_issue=f"{READ}: {b}")
        else:
            row = (audio_events if kind == "audio_event" else audio_parts).get(ref) or {}
            from .host16_audio import matches, observed
            if row:
                matches(ref,row,n)
            if kind == "audio_part":
                from .host16_audio import part_details
                item.update(part_details(project,row,only))
            else:
                item.update(observed(row))
            if kind == "audio_event" and row.get("_clip_frame"):
                item.pop("timing_issue", None)
                item.pop("seconds_columns", None)
                item.update(row["_clip_frame"])
                item["native_geometry_raw"]["unit"] = "start in native parent domain, length and offset use native_length_offset_unit when available"
        items.append(item)
    issues = list(tree_issues(tree,arrangement437=True))
    if audio_why.get("audio_capture"):
        issues.append(audio_why["audio_capture"])
    if need_audio:
        listed = {n["event_ref"] for n in tree["nodes"] if isinstance(n,dict)
                  and (n.get("typed_content_identity") or {}).get("kind") in ("audio_event","audio_part")
                  and (capture_track is None or n.get("parent_event_ref")==capture_track)
                  and n.get("parent_event_ref") in track_nodes and n.get("event_ref")}
        observed = {ref for rows in (audio_events,audio_parts) for ref,a in rows.items()
                    if a.get("parent_event_ref") in track_nodes}
        if not issues and listed != observed:
            from .host16_audio import invalid
            invalid("audio inventory changed between the track tree and the audio capture")
        if listed != observed:
            issues.append("The track tree does not cover the complete audio capture.")
    complete = not issues
    names = ["start_position", "end_position", "at", "seconds"]
    names = [k for k in names if k in why]
    if any(i["name"] is None for i in items if i["kind"] == "midi_part"):
        names.append("part_names")
    if not tree_nested(tree):
        names.append("folder_children")
    names += [n for n in tree.get("unavailable_on_build") or [] if n in ("folder_children", "audio_events_and_parts")]
    if AUDIO not in only.enabled:
        names.append("audio_events_and_parts")
        why["audio_events_and_parts"] = only.why_off(AUDIO)
    elif any(i["kind"] != "midi_part" and i["timing_status"] != "verified" for i in items):
        names.append("audio_timing")
        why["audio_timing"] = (f"{AUDIO}: unverified audio positions keep native geometry "
                               f"({audio_why.get('project_start_seconds') or 'see timing_issue'})")
    if "folder_children" not in names and not complete and not tree_nested(tree):
        names.append("folder_children")
    more = offset + len(page) < len(clips)
    out = {"project_id": project.id, "host": only.label,
           "source": "Cubase 16 memory read (inspect_project_track_tree + read_midi_parts"
                     + (" + inspect_audio_events_all" if need_audio else "") + ", probe level 0)"
                     + (f" + {clip_source}" if clip_source else ""),
           "inventory_scope": "all_tracks_nested" if tree_nested(tree) else "direct_track_children",
           "track_tree_complete": complete, **_scope_evidence(tree),
           **({} if complete else {"inventory_issue": (
               "; ".join(issues) + ". " if tree_nested(tree) else "") + (
               "MIDI parts inside folder tracks, and audio events, are not listed on "
               f"{only.label} yet; root-track MIDI parts are." if not tree_nested(tree) else
               "Items in those places may be missing from this list.")}),
           "timing_complete": all(i["timing_status"] == "verified" for i in items),
           "total_items": len(clips), "unclassified_item_count": None,
           "next_offset": offset + len(page) if more else None, "items": items,
           "unavailable_on_build": _unavailable(only, names, why)}
    from .host16_features import annotate_stack_items
    if event_ids is not None:
        out.update(requested_event_count=len(event_ids),missing_event_ids=missing_ids,
                   event_order="unique requested IDs, then offset/limit")
        if missing_ids:
            out["event_id_note"]="IDs not found in this track scope. Check project and track, or use audio_event_read for Audio Part children."
    annotate_stack_items(tree, items, out)
    from .host16_stack_filters import annotate as annotate_filters
    annotate_filters(session.call, project, only, tree, out)
    return out, grid, tempo


# ------------------------------------------------------------------------------------------------- mixer

# A single observation scoped to the current request. Do not cache a track->channel
# relation in Studio or a batch. A track can change hands while Studio stays alive.
_JOIN_FAILURES = frozenset(("ambiguous_mixer_device_channel", "ambiguous_Mixer_channel_match",
                            "lane_and_registered_track_channel_disagree", "registered_channel_role_disagrees_with_track_class",
                            "track_lanes_name_two_mixer_channels", "mixer_track_owner_changed",
                            "track_automation_node_not_owned_by_active_root",
                            "track_channel_changed_during_read", "track_list_changed_during_read"))


def _has_map(project, only):
    chain = (getattr(only, "status", None) or {}).get("read_chain") or {}
    return JOIN in getattr(project, "capabilities", ()) and (chain.get("project_features") or {}).get("track_channel_map_v1") is True


def _join_map(session, project, only, tracks=None):
    if not _has_map(project, only):
        return None
    reply = session.call(f"{JOIN}:{project.wire}:all_tracks=1")
    if not isinstance(reply, dict):
        raise _refused(JOIN, {}, only)
    return _checked_map336(reply, project, only, tracks)


def _checked_map336(reply, project, only, tracks=None):
    rows = reply.get("channel_map")
    if not (_ok_reply(reply, project) and reply.get("read_only") is True and reply.get("all_tracks") is True
            and reply.get("join_is_native_identity") is True and reply.get("name_join_used") is False
            and reply.get("two_track_channel_snapshots_stable") is True
            and reply.get("formal_track_tree_unchanged") is True
            and reply.get("expected_pid") == reply.get("pid") == project.pid
            and reply.get("thread") == project.thread and reply.get("active_root") == project.root
            and isinstance(rows, list) and type(reply.get("track_count")) is int
            and reply["track_count"] == len(rows)):
        raise _refused(JOIN, reply, only, "No stable track/channel inventory.")
    by_ref = {}
    epoch = None
    for row in rows:
        if not isinstance(row, dict):
            raise _refused(JOIN, reply, only, "Missing track entry.")
        ref, native = row.get("track_ref"), row.get("channel_track_id")
        issue = row.get("unavailable")
        if (not isinstance(ref, str) or not _HEX.fullmatch(ref) or ref in by_ref
                or (issue is not None and (not isinstance(issue, str) or not issue))):
            raise _refused(JOIN, reply, only, "Invalid track identity.")
        if native is not None:
            if not isinstance(native, str) or not _CHANNEL.fullmatch(native):
                raise _refused(JOIN, reply, only, "Invalid channel identity.")
            prefix = native.split("-", 1)[0]
            if epoch is not None and prefix != epoch:
                raise _refused(JOIN, reply, only, "The mixer epoch changed during the read.")
            epoch = prefix
        if issue is None and (native is None or not isinstance(row.get("channel_kind"), str)
                              or not row["channel_kind"] or row.get("join_proof") not in
                              ("registered_channel_from_track_state", "automation_lane_owner", "session_track_field")):
            raise _refused(JOIN, reply, only, "Missing native identity proof.")
        by_ref[ref] = {"channel_track_id": None if issue else native,
                       "name": _name(row) if row.get("name_complete") is True else None,
                       "kind": row.get("channel_kind"), "verified": row.get("channel_handle_verified") is True,
                       "unavailable": issue, "conflict_id": native if issue else None}
        if "track_mix_path" in row:
            by_ref[ref]["track_mix_path"] = row["track_mix_path"]
    if tracks is not None and set(tracks) != set(by_ref):
        raise _refused(JOIN, reply, only, "The tracks changed since reading the project.")
    return by_ref


def _mapped_ref(mapping, native):
    matches = []
    for ref, row in mapping.items():
        if row["conflict_id"] == native:
            raise BridgeError(f"Track {ref} has conflicting channel evidence ({row['unavailable']}).",
                              outcome="not_submitted")
        if row["channel_track_id"] == native:
            matches.append(ref)
    if len(matches) > 1:
        raise BridgeError(f"The mixer channel belongs to {len(matches)} tracks. Pass the track ID for the intended "
                          "automation lane.", outcome="not_submitted")
    return matches[0] if matches else None


def _stack_channel_text(read, project, ref):
    """Only after a refusal: one more read, and never a second error."""
    from .host16_features import stack_channel_text
    try:
        said = stack_channel_text(read(), project.id, ref)
    except BridgeError:
        return ""
    return said and " " + said


def _tree_of(session, project, only):
    """A read of the track tree for later, or None when this bridge does not offer it."""
    return (lambda: read_tree(session, project, only)) if TREE in getattr(only, "enabled", ()) else None


def _channel_names312(channels, target, complete):
    """Match a current channel label first. A stale scoped ID never names a channel."""
    if scoped_id(target) or not isinstance(target, str) or not target:
        return []
    exact = [row for row in channels if _name(row) == target]
    if exact or not complete:
        return exact
    folded = target.casefold()
    return [row for row in channels if _name(row) and row["name"].casefold() == folded]


def _remember_rename312(receipt):
    """Keep native rename evidence only for later steps of the same batch."""
    from .batch_scope import current
    scope = current()
    if (scope is None or scope.per_call or not isinstance(receipt, dict) or receipt.get("status") != "applied"
            or receipt.get("result_unknown") or not receipt.get("request_id")):
        return receipt
    identity, old, new = (receipt.get(k) for k in ("track_identity", "before_name", "after_name"))
    if (not all(isinstance(v, str) and v for v in (identity, old, new))
            or not _PART_ID.fullmatch(identity) or old == new):
        return receipt
    project = identity.rsplit(".", 1)[0]
    aliases = vars(scope).setdefault("_track_renames312", {})
    for key, prior in aliases.items():
        if prior == (identity, old):
            aliases[key] = (identity, new)
    # A current label shadows history in _channel_tracks312. Keep that
    # history when the label comes back: the new owner may rename it again.
    # None records multiple distinct IDs, even if only one is still alive.
    key = (project, old.casefold())
    if key not in aliases or (aliases[key] and aliases[key][0] == identity):
        aliases[key] = (identity, new)
    else:
        aliases[key] = None
    return receipt


def _channel_tracks312(project, tracks, target, former_names, *, prefer_exact=False):
    refs = match_tracks(project, tracks, target, prefer_exact=prefer_exact)
    if refs or not former_names or scoped_id(target) or not isinstance(target, str) or not target:
        return refs, None
    from .batch_scope import current
    former = getattr(current(), "_track_renames312", {}).get((project.id, target.casefold()))
    if former and former[0].startswith(project.id + "."):
        ref = former[0][len(project.id) + 1:]
        if ref in tracks and _HEX.fullmatch(ref) and _name(tracks[ref]) == former[1]:
            return [ref], former
    return refs, None


def _resolved_former312(target, former, row):
    if former:
        from ..facade import _note_former_name
        _note_former_name(target, former[0], _name(row) or former[1])


def _mapped_channel(mapping, project, target, ids, *, origin=None, tree=None, folded=None, former_names=False):
    refs, former = _channel_tracks312(project, mapping, target, former_names and not folded)
    if not refs and folded in ids:
        return folded
    if len(refs) != 1:
        raise BridgeError(f"{target!r} matches {len(refs)} current tracks. Pass a channel ID from mixer_read.",
                          outcome="not_submitted")
    joined = mapping[refs[0]]
    if joined.get("unavailable"):
        raise BridgeError(f"No confirmed mixer channel for {target!r} ({joined['unavailable']})."
                          + (_stack_channel_text(tree, project, refs[0]) if tree is not None else ""),
                          outcome="not_submitted")
    channel_id = f"{project.id}.{joined['channel_track_id']}"
    if channel_id not in ids:
        raise BridgeError(f"The channel of {target!r} changed after mixer_read.", outcome="not_submitted")
    if folded and folded != channel_id:
        raise BridgeError(f"{target!r} matches a different channel and project track. Pass a channel or track ID.",
                          outcome="not_submitted")
    if origin is not None:
        origin.update(ref=refs[0], binding=joined)
    _resolved_former312(target, former, joined)
    return channel_id


def _join(session: MailboxSession, project, ref: str, *, required_by=None) -> dict | None:
    """The bridge's native track -> channel join (available roles vary by build): {channel_track_id, kind, verified}."""
    if JOIN not in project.capabilities:
        return None
    try:
        reply = session.call(f"{JOIN}:{project.wire}:track_ref={ref}")
    except BridgeError:
        if required_by is not None:
            raise
        return None
    if isinstance(reply, dict) and str(reply.get("error")) in _JOIN_FAILURES:
        raise BridgeError(f"Track {ref}: {reply['error']}. The native owners disagree or changed.",
                          outcome="not_submitted", request_id=reply.get("id"))
    if (_ok_reply(reply, project) and reply.get("read_only") is True and reply.get("join_is_native_identity") is True
            and reply.get("unavailable") is None and reply.get("name_join_used", False) is False
            and isinstance(reply.get("channel_track_id"), str) and _CHANNEL.fullmatch(reply["channel_track_id"])
            and reply.get("canonical_Mixer_match_count", 1) == 1
            and reply.get("expected_pid", project.pid) == project.pid
            and str(reply.get("active_root", project.root)).lower().removeprefix("0x") == project.root
            and reply.get("track_ref", ref) == ref
            and reply.get("channel_serial", int(reply["channel_track_id"].rsplit("-", 1)[1]))
                == int(reply["channel_track_id"].rsplit("-", 1)[1])
            and reply.get("channel_session_epoch", reply["channel_track_id"].split("-")[0])
                == reply["channel_track_id"].split("-")[0]
            and reply.get("two_track_channel_snapshots_stable", True) is True
            and reply.get("formal_track_tree_unchanged", True) is True):
        return {"channel_track_id": reply["channel_track_id"], "kind": reply.get("channel_kind"),
                "verified": reply.get("channel_handle_verified") is True,
                 **({"track_mix_path": reply["track_mix_path"]} if "track_mix_path" in reply else {})}
    if required_by is not None:
        # Most readers optionally enrich a row. The catalog needs this join:
        # a changed project/owner or missing reply isn't a request to retarget.
        body = reply if isinstance(reply, dict) else {}
        if not body.get("error") and not body.get("reason"):
            body = dict(body, reason=body.get("unavailable") or "instrument_mixer_identity_unconfirmed")
        raise _refused(JOIN, body, required_by)
    return None


def track_of_channel(session: MailboxSession, project, tracks: dict, native: str, *, all_kinds=False, only=None) -> str | None:
    """Resolve the channel using the native owner inventory. Older bridges only have the per-track read."""
    mapping = _join_map(session, project, only, tracks)
    if mapping is not None:
        return _mapped_ref(mapping, native)
    for ref, node in tracks.items():
        if all_kinds or any(k in str(node.get("native_class_family")) for k in ("audio", "instrument")):
            joined = _join(session, project, ref)
            if joined is not None and joined["channel_track_id"] == native:
                return ref
    return None


def _directory_controls310(only, *, scoped_send=False):
    """15 controls_wire on a 16 ReadChain. Reuse a full frame already read in this batch."""
    if "inspect_mixer_controls_state" not in getattr(only, "enabled", ()):
        return False
    if scoped_send:
        # P4 returns on, level, pre, current and menu for this exact send
        # in one scoped observation. Legacy adapters need the full census.
        caps = ((getattr(only, "status", None) or {}).get("read_chain") or {}).get("mixer_write") or {}
        if not isinstance(caps, dict) or caps.get("guarded_send_menu_v1") is not True:
            return False
    from .batch_scope import has_cached_read
    return not has_cached_read(MIXER)


def _mixer_frame(session: MailboxSession, project, only: ReadChainOnly, op: str = MIXER, *, send_bindings=False):
    from .mixer import parse_mixer_state
    _require(only, op)
    frame = session.call(op + ":send_bindings=1" if send_bindings and op == MIXER else op)
    if not isinstance(frame, dict) or frame.get("ok") is not True:
        raise _refused(op, frame if isinstance(frame, dict) else {}, only)
    if frame.get("audit") or frame.get("two_walks_identical", True) is not True:
        raise BridgeError("The mixer census changed or was an audit instead of a channel read.", outcome="not_submitted")
    frame = dict(frame)
    frame["active_root"] = str(frame.get("active_root") or "").lower().removeprefix("0x")
    try:
        state = parse_mixer_state(frame, project)
        from .host16_mixer_cells import project_fader_values
        project_fader_values(frame, state["channels"])
    except BridgeError as exc:
        raise BridgeError(f"{exc} ({only.label}, {op}). Nothing was changed.", outcome="not_submitted") from exc
    return frame, state


_MIXER_FIELDS = ("volume_db", "pan_normalized", "mute", "solo", "solo_defeat", "automation_read", "automation_write",
                 "record_enable", "monitor")


def _mixer_unavailable(frame: dict, only: ReadChainOnly, fields=_MIXER_FIELDS, *, channels=None) -> dict[str, str]:
    """Summarize a missing column once. Keep each channel's applicable reason on its own row."""
    rows = frame.get("channels") or []
    if channels is None:
        from .mixer import _channel
        channels = [_channel(row, "") for row in rows]
        from .host16_mixer_cells import project_fader_values
        project_fader_values(frame, channels)
    names = any(isinstance(c.get("name"), str) for c in channels)
    base = frame.get("unavailable_reason") or "not_reported"
    out = {}
    for f in fields:
        if any(c.get(f) is not None for c in channels):
            continue
        reason = next((c.get("reason") or c.get("error") for r in rows
                       for c in (r["controls"] if isinstance(r.get("controls"), list) else [])
                       if isinstance(c, dict) and c.get("field") == f
                       and (c.get("reason") or c.get("error"))), base)
        out[f] = f"{reason}. See MixConsole for values this read did not verify."
    if not names:
        why = next((r.get("name_unavailable_reason") for r in frame.get("channels") or []
                    if isinstance(r, dict) and isinstance(r.get("name_unavailable_reason"), str)), base)
        out["name"] = (f"the channel's user name is a mixer parameter on 16 ({why}); the track name from "
                       f"project_overview / arrangement_read names Audio channels ({only.label}: unavailable_on_build).")
    return out


def mixer_read(session: MailboxSession, only: ReadChainOnly, channel: str | None, fields=None, *, observer=None) -> dict:
    """Read the live census once, then fill only legacy fields with an independent GET."""
    project = observe_project(session, only)
    chain = (getattr(only, "status", {}) or {}).get("read_chain") or {}
    mixer_flags = chain.get("mixer_write") or {}
    census_op = MIXER
    if fields is not None and "sends" not in fields and _directory_controls310(only):
        census_op = "inspect_mixer_controls_state"
        frame, state = _mixer_frame(session, project, only, census_op)
    elif ((fields is None or "sends" in fields) and mixer_flags.get("send_bindings_v1") is True):
        frame, state = _mixer_frame(session, project, only, send_bindings=True)
    else:
        frame, state = _mixer_frame(session, project, only)
    if observer is not None:
        # D156 mixer_read observes the actual full frame before projection. A
        # separate earlier sample could miss the user's intervening movement.
        from . import mixer_temporary
        mixer_temporary.observe(observer, project, state, frame)
    channels = state["channels"]
    if channel is not None:
        complete = state["complete"] and not frame.get("unknown_class_nodes")
        matches = _channel_names312(channels, channel, complete)
        if not scoped_id(channel) and len(matches) > 1:
            raise BridgeError("The channel name is ambiguous. Pass one mixer channel ID.", outcome="not_submitted")
        # Exact then unique folded mixer name, on a complete observation only.
        if len(matches) == 1 and complete:
            channels = matches
        else:
            wanted = resolve_channel(session, project, only, channel, channels, former_names=complete)
            channels = [c for c in channels if c["id"] == wanted]
    missing = _mixer_unavailable(frame, only, channels=channels)
    out = {**state, "channels": channels, "host": only.label,
           "source": f"Cubase 16 memory read ({census_op}, probe level 0, no host call)",
           "unavailable_on_build": _unavailable(only, list(missing), missing)}
    if frame.get("unknown_class_nodes"):
        out["complete"] = False
        out["incomplete_reason"] = f"{frame['unknown_class_nodes']} mixer node(s) of a class this build does not know"
    from . import host16_features as X
    X.fill_values(session, only, project.id, out, fields, channel is not None, frame=frame, project=project)
    if fields is not None:
        out["unavailable_on_build"] = {k: v for k, v in out["unavailable_on_build"].items() if k in fields}
        if "modulators" in fields:
            X.modulators(session, only, out, project.id, project=project)
    return out


def resolve_channel(session, project, only, channel: str, channels: list[dict], *,
                    origin=None, folded=None, former_names=False) -> str:
    """A channel by channel ID, or by an Audio track's ID or exact name through the bridge's native join."""
    ids = {c["id"] for c in channels}
    if channel in ids:
        if sum(c["id"] == channel for c in channels) != 1 or not channel.startswith(project.id + "."):
            raise BridgeError("The channel ID is ambiguous or stale. Refresh mixer_read.", outcome="not_submitted")
        return channel
    if scoped_id(channel) and (_MIXER_ID.fullmatch(channel.lower()) or not channel.lower().startswith(project.id + ".")):
        raise BridgeError("This ID is not a current mixer channel or track. Refresh mixer_read.", outcome="not_submitted")
    mapping = _join_map(session, project, only)
    if mapping is not None:
        return _mapped_channel(mapping, project, channel, ids, origin=origin, tree=_tree_of(session, project, only),
                               folded=folded, former_names=former_names)
    tree = read_tree(session, project, only)
    tracks = _tracks(tree)
    refs, former = _channel_tracks312(project, tracks, channel, former_names and not folded)
    if not refs and folded in ids:
        return folded
    if len(refs) == 1:
        joined = _join(session, project, refs[0])
        if joined is not None and f"{project.id}.{joined['channel_track_id']}" in ids:
            if folded and folded != f"{project.id}.{joined['channel_track_id']}":
                raise BridgeError(f"{channel!r} matches a different channel and project track. Pass a channel or track ID.",
                                  outcome="not_submitted")
            if origin is not None:
                origin.update(ref=refs[0], binding=joined)
            _resolved_former312(channel, former, tracks[refs[0]])
            return f"{project.id}.{joined['channel_track_id']}"
        raise BridgeError(f"{only.label}: the bridge could not resolve a current mixer channel for track "
                          f"{channel!r}. Pass a channel ID from mixer_read." + _stack_channel_text(lambda: tree, project, refs[0]),
                          outcome="not_submitted")
    raise ValueError(f"No mixer channel or track matches {channel!r} ({len(refs)} tracks by that name). Mixer channel "
                     f"names are not readable on {only.label}; pass a channel ID from mixer_read "
                     f"({', '.join(sorted(ids)[:8])}) or an exact Audio track name / ID.")


_PAGING_REASONS = ("more_pages_follow_use_next_cursor", "filtered_or_continuation_page_by_request")
SCOPE_PAGES = 256


def _scopes(session: MailboxSession, project, only: ReadChainOnly) -> tuple[dict[int, list[dict]], list[str]] | None:
    """({channel serial: [{name, slots}]}, why the census is incomplete) from inspect_mixer_scopes (insert / send
    folders and their child counts). R18-E: an R16-N12 bridge pages (cursor / next_cursor); every page is read here,
    so the model gets one census; the bridge's own incomplete reasons (opaque nodes, ...) are kept, the paging ones
    are not (they are resolved by reading the next page)."""
    if SCOPES not in only.enabled:
        return None
    out: dict[int, list[dict]] = {}
    serials, conflicts = {}, set()
    seen: set = set()
    issues: list[str] = []
    cursor = None
    for _ in range(SCOPE_PAGES):
        reply = session.call(SCOPES + (f":cursor={cursor}" if cursor else ""))
        if (not _ok_reply(reply, project) or not isinstance(reply.get("channels"), list)
                or reply.get("active_root",project.root)!=project.root or reply.get("read_only") is False):
            if not out:
                return None
            issues.append(f"page at cursor {cursor} was not readable ({(reply or {}).get('error') or 'no reply'})")
            break
        for i, ch in enumerate(reply["channels"]):
            if not isinstance(ch, dict):
                continue
            index = ch.get("channel_index") if type(ch.get("channel_index")) is int else i
            serial = ch.get("serial")
            if type(serial) is not int or serial <= 0:
                issues.append("missing scope channel serial")
                continue
            if serial in conflicts or serials.setdefault(serial,index) != index:
                issues.append("inconsistent scope channel serial")
                conflicts.add(serial)
                out.pop(serial,None)
                continue
            index = serial
            for s in ch.get("scopes") or []:
                if not isinstance(s, dict) or (index, s.get("index"), s.get("name")) in seen:
                    continue
                seen.add((index, s.get("index"), s.get("name")))
                node = s.get("node") if isinstance(s.get("node"), dict) else {}
                out.setdefault(index, []).append({"name": s.get("name"), "slot_count": node.get("child_count")})
            out.setdefault(index, [])
        issues += [r for r in reply.get("census_incomplete_reasons") or []
                   if isinstance(r, str) and r not in _PAGING_REASONS]
        for node in reply.get("opaque_nodes") or []:
            if isinstance(node, dict):
                issues.append(f"{node.get('parent_path')}[{node.get('index')}] is a node of a class this build does "
                              f"not walk ({node.get('why') or 'opaque'})")
        if reply.get("opaque_nodes_dropped"):
            issues.append(f"{reply['opaque_nodes_dropped']} more opaque node(s) not listed by the bridge")
        nxt = reply.get("next_cursor")
        if not isinstance(nxt, str) or not nxt or nxt == cursor:
            if reply.get("truncated") is True and nxt is None and "next_cursor" not in reply:
                issues.append("the bridge truncated the scope list and serves no paging cursor (older build)")
            break
        cursor = nxt
    else:
        issues.append(f"more than {SCOPE_PAGES} pages; the rest was not read")
    return out, list(dict.fromkeys(issues))


# ---------------------------------------------------------------------------------------------- overview
def _overview_selections(tree, selected, out):
    out["selected_track_ids"] = ([t["id"] for t in out["tracks"] if t["selected"]] if selected is not None else None)
    audio = out["audio_items"]
    # A missing owner, duplicate or unreadable flag is not an empty selection.
    all_audio = [n for n in tree["nodes"] if isinstance(n,dict) and
                 ((n.get("typed_content_identity") or {}).get("kind") in ("audio_event","audio_part")
                  or n.get("native_concrete_class") in ("MAudioEvent","MAudioPartEvent"))]
    known = (out["track_tree_complete"] and len(all_audio)==len(audio)==len({a["id"] for a in audio})
             and all(isinstance(n.get("event_ref"),str) and _HEX.fullmatch(n["event_ref"]) for n in all_audio)
             and all(type(a["selected"]) is bool for a in audio))
    for suffix,kind in (("item",None),("event","audio_event"),("part","audio_part")):
        out[f"selected_audio_{suffix}_ids"] = ([a["id"] for a in audio if a["selected"] and
                                                (kind is None or a["kind"]==kind)] if known else None)
    if not known:
        out["unavailable_on_build"]["audio_selection"]="Incomplete audio traversal or selection flags in the current track tree."


def _brief16(session, only, project, tree, grid, tempo, out):
    from .arrangement import _Clip
    from .overview_summary import brief_projection
    from .mailbox import ModalDialogUp
    from . import host16_audio as audio
    from ..adapters.transport_ops import read_marker_tracks
    pairs=[]
    def add(row,kind,fact):
        pairs.append((_Clip(row["id"].rsplit(".",1)[1],row["track_id"].rsplit(".",1)[1],
                            row["name"],kind,()),fact))
    for row in out.pop("parts"):
        add(row,"midi_part",row)
    items=out.pop("audio_items")
    tracks=_tracks(tree)
    nodes={n["event_ref"]:n for n in tree["nodes"] if isinstance(n,dict) and n.get("event_ref")}
    events,parts={},{}
    # Only brief asks for track spans. Reuse arrangement's scoped page reader.
    if items and AUDIO in only.enabled:
        events,parts,gaps=_audio_rows(session,project,only)
        page=[(item["kind"],nodes[item["id"].rsplit(".",1)[1]]) for item in items]
        for kind,node in page:
            ref=node["event_ref"]
            row=(events if kind=="audio_event" else parts).get(ref)
            if row:
                audio.matches(ref,row,node)
        current = {(kind,n["event_ref"]) for kind,n in page}
        sampled = {("audio_event",ref) for ref in events} | {("audio_part",ref) for ref in parts}
        if current!=sampled or len(current)!=len(page) or gaps.get("audio_capture"):
            out["audio_bounds_issue"]=gaps.get("audio_capture") or "Audio inventory changed during overview."
            events,parts={},{}
        else:
            audio.clip_times(session,project,only,page,events,tracks)
    for row in items:
        ref=row["id"].rsplit(".",1)[1]
        record=(events if row["kind"]=="audio_event" else parts).get(ref,{})
        # Do not promote observed Part times to verified. Only direct rows with
        # qualified project seconds and formal MIDI bounds contribute spans.
        add(row,row["kind"],record.get("_clip_frame") or audio.observed(record))
    out.pop("mixer_buses_and_unlinked_channels",None)
    candidates=sum(1 for n in tree["nodes"] if isinstance(n,dict) and n.get("parent_event_ref") in tracks
                   and n.get("formal_track_compatible") is not True)
    out.update(brief=True,**brief_projection(project,out["tracks"],grid,tempo,[c for c,_ in pairs],pairs,
                                            max(0,candidates-len(pairs))))
    out["marker_tracks"]=None
    if MARKERS not in only.enabled:
        out["markers_error"]=only.why_off(MARKERS)
        return
    try:
        out["marker_tracks"]=read_marker_tracks(session,project)["tracks"]
    except ModalDialogUp:
        raise
    except BridgeError as exc:
        if exc.outcome=="unknown":
            raise
        out["markers_error"]=str(exc)
        return
    for track in out["marker_tracks"]:
        for marker in track["markers"]:
            if _num(marker.get("start_seconds")):
                from ..facade import CubaseStudio
                CubaseStudio._annotate_seconds(marker,marker["start_seconds"],grid,tempo)


def _document_label(project):
    from pathlib import PureWindowsPath
    if isinstance(project, dict) and not project.get("name"):
        doc = project.get("document") or {}
        if doc.get("status") == "saved" and doc.get("path"):
            path = PureWindowsPath(doc["path"])
            if path.is_absolute() and path.suffix.lower() == ".cpr":
                project.update(name=path.stem, name_source="native_document_path")


def _overview_heads222(P, session, project):
    try:
        return P.history(session, project)
    except BridgeError:
        # No optional observation can promote an unavailable or invalid head.
        return None


def _overview_finish222(P, session, project, out, enabled, start):
    if not enabled:
        out["history_observation_unavailable"] = "history_tops_not_served"
        return
    end = _overview_heads222(P, session, project) if start else None
    if not start or not end:
        out["history_observation_unavailable"] = "history_heads_unverified"
        return
    fields = ("undo_entry", "redo_entry", "undo_state", "redo_state", "inhibited_or_active_group")
    if any(start[k] != end[k] for k in fields):
        out["snapshot_consistency"] = "project_history_changed_during_read"
    elif end["inhibited_or_active_group"]:
        out["history_observation_unavailable"] = "inhibited_or_active_group"
    else:
        out["history_observation"] = {k: end[k] for k in ("undo_entry", "redo_entry")}


def _tree_query390(project, paired, brief, features):
    if not paired:
        return None, False
    requested = not brief and features.get("chord_item_identities_v1") is True
    suffix = ":chord_items=1" if requested else ""
    if requested and features.get("arranger_order_v1") is True:
        suffix += ":arranger=1"
    return f"{TREE}:{project.wire}:with_selection=1{suffix}", requested


def _arranger394(tree, project, ref, tracks):
    """Unmatched event references invalidate the chain only, never an unrelated tool."""
    raw = tree.get("arranger_order394")
    def missing(why):
        return {"status":"unavailable","reason":why}
    if not isinstance(raw, dict):
        return missing("missing_arranger_order")
    if raw.get("stable") is not True:
        why = raw.get("reason")
        return missing(why if isinstance(why, str) and why else "arranger_unconfirmed")
    def valid_id(key):
        return isinstance(key, str) and re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", key) is not None
    if not valid_id(ref) or ref not in tracks or ref != raw.get("track_ref"):
        return missing("arranger_track_mismatch")
    sections = raw.get("section_refs")
    if not isinstance(sections, list) or not all(valid_id(s) and s not in tracks for s in sections):
        return missing("arranger_event_unknown")
    scoped = {s:f"{project.id}.{s}" for s in sections}
    if len(scoped) != len(sections):
        return missing("arranger_event_identity_conflict")
    raw_chains = raw.get("chains")
    if not isinstance(raw_chains,list):
        return missing("missing_arranger_chains")
    chains, chain_ids, count, active = [], set(), 0, None
    for chain in raw_chains:
        key = chain.get("ref") if isinstance(chain,dict) else None
        if not valid_id(key) or key in chain_ids or key in scoped or key in tracks:
            return missing("arranger_chain_identity_conflict")
        chain_ids.add(key)
        chain_id = f"{project.id}.order.{key}"
        if type(chain.get("active")) is not bool or not isinstance(chain.get("entries"), list):
            return missing("arranger_chain_incomplete")
        if chain["active"]:
            if active is not None:
                return missing("multiple_active_chains")
            active = chain_id
        entries = []
        unique_items433={}
        for item in chain["entries"]:
            source = item.get("section_ref") if isinstance(item, dict) else None
            if not valid_id(source) or source not in scoped:
                return missing("arranger_entry_unbound")
            whole, fraction = item.get("whole"), item.get("fraction")
            if (type(whole) is not int or not 0 <= whole <= 2147483647 or
                    type(fraction) not in (int,float) or not 0 <= fraction < 1):
                return missing("arranger_entry_repeat_invalid")
            entry = dict(entry=len(entries)+1,section_id=scoped[source],repeats=whole+fraction)
            ref433=item.get("item_ref")
            if valid_id(ref433):
                if ref433 in unique_items433:
                    unique_items433[ref433].pop("entry_id",None)
                else:
                    entry["entry_id"]=f"{chain_id}.item.{ref433}.{source}"
                    unique_items433[ref433]=entry
            entries.append(entry)
        count += len(entries)
        chains.append({"id":chain_id, "active":chain["active"], "entries":entries})
    if type(raw.get("count")) is not int or count != raw["count"]:
        return missing("arranger_entry_count_mismatch")
    return {"status":"order_only", "section_ids":list(scoped.values()), "active_chain_id":active,
            "chains":chains, "entry_count":count, "names_and_ranges_read":False}


def _chord_inventory390(tree, project, ref, tracks):
    """A checked project tree and an independently verified chord track. No music value is inferred."""
    row = tree.get("chord_list390")

    def missing(reason):
        return {"status": "unavailable", "reason": reason, "values_read": False}

    if not isinstance(row, dict) or row.get("values_read") is not False:
        return missing("missing_chord_list")
    if row.get("stable") is not True:
        reason = row.get("reason")
        return missing(reason if isinstance(reason, str) and reason else "unconfirmed_chord_list")
    if (not isinstance(ref, str) or not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", ref)
            or ref not in tracks or row.get("track_ref") != ref):
        return missing("chord_track_mismatch")
    items = row.get("items")
    if not isinstance(items, list) or type(row.get("count")) is not int or row["count"] != len(items):
        return missing("chord_item_count_mismatch")
    result, seen, chords = [], set(), 0
    for item in items:
        key = item.get("event_ref") if isinstance(item, dict) else None
        if (not isinstance(key, str) or not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", key)
                or key in seen or key in tracks):
            return missing("invalid_chord_item_identity")
        cls = item.get("class")
        if cls not in ("MChordEvent", "MScaleEvent"):
            return missing("unknown_chord_item")
        seen.add(key)
        chord = cls == "MChordEvent"
        chords += int(chord)
        result.append({"id": f"{project.id}.{key}", "kind": "chord" if chord else "scale"})
    return {"status": "identities_only", "values_read": False, "items": result,
            "chord_count": chords, "scale_count": len(result) - chords}


def project_overview(session: MailboxSession, only: ReadChainOnly, *, identity_only: bool, include_mixer: bool,
                     include_inserts: bool, brief: bool = False, include_history: bool = False) -> dict:
    """The 15 project_overview shape: project, grid, tempo, tracks (nested, with selection and the native track ->
    channel join), mixer channels, parts, audio items, selection. What 16 does not serve is None and named."""
    from . import host16_project as P
    if identity_only:
        windows = P.window_identity(session, only)
        if windows is not None:
            _document_label(windows.get("project"))
            return windows
    project = observe_project(session, only)
    heads222 = include_history and not identity_only and P.available(only, "history_tops", P.TOPS)
    start222 = _overview_heads222(P, session, project) if heads222 else None
    summary = {"id": project.id, "name": None, "build_id": project.build_id}
    if identity_only:
        if P.available(only, "project_path", P.PATH):
            summary["document"] = P.document(session, project)
            _document_label(summary)
        return {"project": summary, "host": only.label}
    paired = P.features(only).get("project_row_frame_v1") is True and SELECTION in only.enabled and TREE in only.enabled
    tree_query, request_chord_rows = _tree_query390(project, paired, brief, P.features(only))
    tree = checked_tree(session.call(tree_query), project, only) if tree_query else read_tree(session, project, only)
    grid, tempo, why = time_base(session, project, only)
    names = ["project_name", "document", "transport", "selected_part_ids"]
    why.update(project_name=(f"{TREE}: the project name is read by a host call on 16 "
                             f"({_tree_reason(tree, 'project_name')})"),
               document="the document path is read by a host call; not served by this bridge build",
               transport=only.why_off(TRANSPORT) if TRANSPORT not in only.enabled else "transport flags not served",
               selected_part_ids="the part selection is not read by this bridge build (track selection is)")
    selected: set[str] | None = None
    if SELECTION in only.enabled:
        reply = tree if paired else session.call(f"{SELECTION}:{project.wire}")
        if _ok_reply(reply, project) and reply.get("selected_set_complete") is True:
            picks = reply.get("selected_track_refs")
            if (isinstance(picks, list) and all(isinstance(r, str) for r in picks)
                    and len(picks) == len(set(picks)) and set(picks) <= _tracks(tree).keys()
                    and (not paired or (reply.get("track_selection_from_snapshot") is True
                                        and reply.get("formal_track_traversal_complete") is True
                                        and reply.get("unknown_selection_track_refs") == []))):
                selected = set(picks)
            else:
                why["track_selection"] = f"{SELECTION}: selection not bound to this tree"
            if reply.get("unknown_selection_track_refs"):
                selected = None
                why["track_selection"] = f"{SELECTION}: unknown_selection_track_refs reported"
        else:
            why["track_selection"] = f"{SELECTION}: {(reply or {}).get('error') or 'selection incomplete'}"
    else:
        why["track_selection"] = only.why_off(SELECTION)
    if selected is None:
        names.append("track_selection")
    tracks_by_ref = _tracks(tree)
    if brief:
        include_mixer = include_inserts = False
    mstate = frame = None
    scopes = None
    if include_mixer:
        try:
            op = MIXER_OVERVIEW if MIXER_OVERVIEW in only.enabled else MIXER
            frame, mstate = _mixer_frame(session, project, only, op)
        except BridgeError as exc:
            why["mixer"] = str(exc)
            names.append("mixer")
            if include_inserts:
                # Skip a join only when its mixer inputs are definitely unavailable.
                # Leave ambiguous receipts and identity changes on their original path.
                from .host16_context import _same_source
                from .host16_outcomes import uncertain
                raw = getattr(exc, "native_reply", None)
                if (exc.outcome == "not_submitted" and not exc.pending_batch
                        and (not raw or (_same_source(project, raw) and not uncertain(raw)
                            and not any(raw.get(k) for k in ("pending_batch", "receipt_pending", "pending_receipt",
                                                              "active_project_changed", "session_changed"))))):
                    include_inserts = False
                    names.extend(("inserts", "insert_scope_census"))
                    why["inserts"] = why["insert_scope_census"] = "No mixer channel inventory. Slot counts were not read."
        if include_inserts:
            paged = _scopes(session, project, only)
            scopes = paged[0] if paged is not None else None
            if paged is not None and paged[1]:
                names.append("insert_scope_census")
                why["insert_scope_census"] = f"the scope census is incomplete: {'; '.join(paged[1])}"
            names.append("inserts")
            why["inserts"] = ("Overview shows scope counts only, not occupancy. "
                              "Use plugins_read_slots(kind='inserts', channel=<channel_id>) for actual slots and IDs.")
            if scopes is None:
                why["inserts"] += " " + (only.why_off(SCOPES) if SCOPES not in only.enabled else f"{SCOPES}: no usable reply")
            else:
                # Native serialFor never assigns the same serial to two channel objects.
                ids = {int(c["id"].rsplit("-",1)[1]): c["id"] for c in (mstate or {}).get("channels",[])}
                if set(scopes)!=set(ids) or len(ids)!=len((mstate or {}).get("channels",[])):
                    names.append("insert_scope_census")
                    why["insert_scope_census"] = (why.get("insert_scope_census","")+" Mixer and scope channel serials differ.").strip()
                scopes = ({ids[k]:v for k,v in scopes.items() if k in ids}
                          if len(ids)==len((mstate or {}).get("channels",[])) else {})
    mixer_by_id = {ch["id"]: ch for ch in (mstate or {}).get("channels", [])}
    if mstate is not None:
        missing = {k: v for k, v in _mixer_unavailable(frame, only, ("volume_db", "pan_normalized", "mute", "solo"),
                                                        channels=mstate["channels"]).items()
                   if k != "name"}
        if missing:
            names += ["mixer_values"]
            why["mixer_values"] = next(iter(missing.values()))
    tracks_out, linked = [], set()
    special_kinds = _special_kinds16(tree, tracks_by_ref)
    mapping = _join_map(session, project, only, tracks_by_ref) if mstate is not None else None
    from .host16_features import stack_roles
    layers = {r for r, role in stack_roles(tree)[0].items() if role["kind"] == "stack_layer"}
    for ref, node in tracks_by_ref.items():
        kind = node.get("native_class_family")
        entry = {"id": f"{project.id}.{ref}", "name": node.get("name") if isinstance(node.get("name"), str) else None,
                 "kind": special_kinds.get(ref, kind), "selected": (ref in selected) if selected is not None else None}
        if request_chord_rows and special_kinds.get(ref) == "chord":
            entry["chord_inventory"] = _chord_inventory390(tree, project, ref, tracks_by_ref)
        if request_chord_rows and special_kinds.get(ref) == "arranger" and P.features(only).get("arranger_order_v1") is True:
            entry["arranger"] = _arranger394(tree, project, ref, tracks_by_ref)
        parent = node.get("parent_event_ref")
        if parent in tracks_by_ref:
            entry["parent_track_id"] = f"{project.id}.{parent}"
        if "folder_expanded" in node:
            value = node["folder_expanded"]
            entry["folder_expanded"] = value if type(value) is bool else None
            for field in ("folder_view_confirmed","folder_expansion_error"):
                if field in node:
                    entry[field] = node[field]
        if mstate is not None and (mapping is not None or
                isinstance(kind, str) and kind.startswith(("native_audio_track_event", "native_instrument_track_event"))):
            joined = (mapping[ref] if mapping is not None else
                      _join(session, project, ref) if kind.startswith("native_audio_track_event") else None)
            ch_id = f"{project.id}.{joined['channel_track_id']}" if joined else None
            if ch_id in mixer_by_id:
                entry["channel_id"] = ch_id
                ch = mixer_by_id[ch_id]
                entry["mixer"] = {"volume_db": ch["volume_db"], "pan": ch["pan_normalized"], "mute": ch["mute"],
                                  "solo": ch["solo"]}
                if not joined["verified"]:
                    entry["channel_join"] = "native_identity_history_unverified_on_16"
                if scopes is not None and ch_id in scopes:
                    entry["scopes"] = scopes[ch_id]
                linked.add(ch_id)
            elif mapping is not None:
                if joined["unavailable"] != "no_supported_owner" or ref in layers:      # a sampler or drum layer has a channel
                    entry["channel_join"] = joined["unavailable"] or "channel_no_longer_in_mixer"
            else:
                entry["channel_join"] = ("not joined on this build (Instrument / MIDI tracks and folder children)"
                                         if not kind.startswith("native_audio_track_event") or parent in tracks_by_ref
                                         else "not joined")
        tracks_out.append(entry)
    # Native 16 evidence (including null) takes precedence over the older name heuristic.
    if "instrument_stacks" not in tree:
        from .instrument_stack import annotate as _annotate_stacks
        try:
            _annotate_stacks(tracks_out, tracks_by_ref, project.id)
        except Exception:  # noqa: BLE001 - optional on a bridge without 16 stack facts
            pass
    _, parts = _midi_parts(tree, project)
    audio_items, midi_count = [], 0
    for n in tree["nodes"]:
        identity = n.get("typed_content_identity") if isinstance(n, dict) else None
        if ((isinstance(identity, dict) and identity.get("kind") == "midi_part")
                or (isinstance(n, dict) and n.get("native_concrete_class") == "MMidiPartEvent")):
            midi_count += 1
        if (isinstance(identity, dict) and identity.get("kind") in ("audio_event", "audio_part")
                and n.get("parent_event_ref") in tracks_by_ref):
            audio_items.append({"id": f"{project.id}.{n['event_ref']}", "track_id": f"{project.id}.{n['parent_event_ref']}",
                                "name": _name(n), "kind": identity["kind"],
                                "selected": n.get("clip_selected") if type(n.get("clip_selected")) is bool else None})
    extra = []
    for i, ch in enumerate((mstate or {}).get("channels", [])):
        if ch["id"] in linked:
            continue
        row = {"id": ch["id"], "name": ch["name"], "role": ch["role"], "volume_db": ch["volume_db"],
               "pan": ch["pan_normalized"], "mute": ch["mute"], "solo": ch["solo"]}
        if scopes is not None and ch["id"] in scopes:
            row["scopes"] = scopes[ch["id"]]
        extra.append(row)
    issues = tree_issues(tree, arrangement437=True)
    # The same two-pass tree that produced these Part identities also read bit 0
    # for select16::opInspect. Missing/incomplete evidence is never an empty selection.
    selected_ids = None
    parts_known = midi_count == len(parts) == len({p["event_ref"] for p in parts})
    if parts_known and not issues and (parts or SELECTED in only.enabled) and all(type(p.get("part_selected")) is bool for p in parts):
        selected_ids = sorted(f"{project.id}.{p['event_ref']}" for p in parts if p["part_selected"])
        names.remove("selected_part_ids")
        why.pop("selected_part_ids", None)
    elif not parts_known or issues or any("part_selected" in p for p in parts):
        why["selected_part_ids"] = "Incomplete Part traversal or selection flags in the current track tree."
    if issues:
        names.append("track_tree")
        why["track_tree"] = "; ".join(issues)
    if P.available(only, "project_path", P.PATH):
        summary["document"] = P.overview_document313(session, only, project, include_history=include_history)
        _document_label(summary)
        if summary["name"]:
            names.remove("project_name")
            why.pop("project_name", None)
    document = summary.setdefault("document", {"status": "unavailable_on_build", "path": None})
    if document["status"] in ("saved","unsaved"):
        names.remove("document")
        why.pop("document",None)
    elif document.get("why"):
        why["document"] = document["why"]
    from ..facade import CubaseStudio
    from ..facade16 import live_transport
    bounds = _page_bounds(session, only, [p["event_ref"] for p in parts], tempo, optional=True, project=project,
                          nodes={p["event_ref"]: p for p in parts}) if only.reads else {}
    rows = []
    for p in parts:
        ref = p["event_ref"]
        item = {"id": f"{project.id}.{ref}", "name": _name(p), "track_id": f"{project.id}.{p['parent_event_ref']}"}
        b = bounds.get(ref)
        if isinstance(b, dict):
            item.update(timing_status="verified", **b)
        else:
            item.update(timing_status="unavailable", timing_issue=f"{READ}: {b or 'part bounds not readable'}")
        rows.append(item)
    transport = None
    live = live_transport(only)
    if TRANSPORT in only.enabled or live is not None:
        sample = transport_read(session, only, False, live, _context=(project, grid, tempo, dict(why)))
        if isinstance(sample.get("locators_and_punch"), dict):
            transport = {k:v for k,v in sample.items() if k not in ("grid","tempo","host","project_id")}
            names.remove("transport")
            why.pop("transport", None)
        else:
            why["transport"] = sample["unavailable_on_build"].get("position_seconds", why["transport"])
    out = {
        "project": summary,
        "grid": grid.describe() if grid is not None else None,
        "tempo": tempo.describe(grid) if tempo is not None else None,
        "transport": transport,
        "tracks": tracks_out,
        "mixer_buses_and_unlinked_channels": extra,
        "parts": CubaseStudio._enrich_arrangement_items(rows, grid, tempo),
        "part_timing_complete": all(r["timing_status"] == "verified" for r in rows),
        "audio_items": audio_items,
        "selected_part_ids": selected_ids,
        **({} if parts_known else {"midi_part_inventory_complete": False}),
        "middle_c_convention": "C3 = MIDI 60 (Cubase)",
        "host": only.label,
        "source": "Cubase 16 track snapshot and enabled project reads",
        "track_tree_complete": not issues, **_scope_evidence(tree),
    }
    if grid is None:
        names.append("grid")
        why["grid"] = why.get("bbt")
    if tempo is None:
        names.append("tempo")
        why["tempo"] = why.get("seconds")
    out["unavailable_on_build"] = _unavailable(only, names, why)
    from .host16_features import annotate_stacks
    annotate_stacks(tree, tracks_out, out)
    from .host16_stack_filters import annotate as annotate_filters
    annotate_filters(session.call, project, only, tree, out)
    _overview_selections(tree, selected, out)
    if brief:
        _brief16(session, only, project, tree, grid, tempo, out)
    if include_history:
        _overview_finish222(P, session, project, out, heads222, start222)
    return out


def _tree_reason(tree: dict, field: str) -> str:
    return next((c.get("name_unavailable") for c in tree.get("native_classes") or []
                 if isinstance(c, dict) and c.get("event_path") == [] and c.get("name_unavailable")),
                f"{field}_unavailable_on_build")


# --------------------------------------------------------------------------------------------- transport
def _pass_fits(sample, tick, pos):
    """Same seconds, block tolerance and positive wrap count as p0_transport::MeterAnchor::agrees."""
    from math import floor, isfinite
    t0, at, cycle, left, right = sample
    if tick < t0:
        return False
    dt, gap = (tick - t0) / 1000., pos - at
    margin = .30 + .01 * dt
    if abs(gap - dt) <= margin:
        return True
    if (not cycle or right <= left or at > right + margin or at + dt + margin < right
            or not left - margin <= pos <= right + margin):
        return False
    span = right - left
    n = (dt - gap) / span
    return isfinite(n) and n >= .5 and abs(gap + floor(n + .5) * span - dt) <= margin


def remember_transport_edit(turn, project, reply, action, seconds, left, right):
    """A verified edit changed the requested target. It does not own an unrelated seek."""
    from copy import copy
    from .cooperation import _playhead, _loop, _same_loop
    if (not turn.watch or turn.takeover or reply.get("submitted") is not True or reply.get("read_only") is not False
            or reply.get("recovered_from_archive") or reply.get("result_unknown")):
        return
    if any(reply.get(k, project.root) != project.root for k in ("expected_root","active_root")):
        turn.changed_project()
        return
    # Stage the existing 15 scope, sequencing and snapshot checks. Do not
    # publish an anchor until it can be linked to this particular operation.
    prior = turn.running_sample
    staged = copy(turn)
    staged.remember_running(project, dict(reply, playback_anchor=reply.get("after")))
    if staged.running_sample is prior:
        return
    tick, pos, cycle, a, b = staged.running_sample[2]
    before = reply.get("before")
    was = _playhead(before) if isinstance(before, dict) else None
    old_loop = _loop(before) if was else None
    if not was or not old_loop or tick >= 1 << 64:
        return
    def relinquish():
        # This write still happened. A coincidental return to the old position
        # must not allow any later Start or Stop to reclaim another pass.
        turn.takeover = "transport_precondition_changed"
        turn.refresh = True

    if not was[2] or old_loop[0] != cycle:
        return relinquish()
    extra = reply.get("transport_move_samples")
    if "transport_move_samples" in reply:
        if not isinstance(extra, dict):
            return
        t0, tg, tc = (extra.get(k) for k in ("before_ms", "gate_ms", "check_ms"))
        if (not all(type(v) is int for v in (t0,tg,tc)) or not 0 < t0 <= tg <= tick <= tc < 1 << 64):
            return
        gate, check = (_playhead(dict(playing=True, recording=False, position_seconds=extra.get(k)))
                       for k in ("gate_seconds","check_seconds"))
        if not gate or not check:
            return
        gate_pos = gate[0]
        if (not _pass_fits((t0, was[0], *old_loop), tg, gate_pos)
                or not _pass_fits((tick,pos,cycle,a,b), tc, check[0])):
            return relinquish()
    else:
        # P135 has no clock at the preceding read. Its post tick is an
        # upper bound, not the time the preceding read was made.
        t0 = tg = tick
        gate_pos = was[0]
    if prior:
        previous = prior[2]
        if previous[0] > t0:
            return
        if not _same_loop(previous[2:], old_loop):
            return relinquish()
        if not _pass_fits(previous, t0, was[0]):
            if extra is None:
                elapsed = (tick - previous[0]) / 1000.
                gap = was[0] - previous[1]
                # If unknown time in the operation could account for this
                # observation, neither assert a takeover nor renew from it.
                margin = .30 + .01 * elapsed
                _, start, cycling, l0, r0 = previous
                wrap = (cycling and r0 > l0 and start <= r0 + margin and start + elapsed + margin >= r0
                        and l0 - margin <= was[0] <= r0 + margin)
                if gap <= elapsed + margin and (gap >= -margin or wrap):
                    return
            return relinquish()
    if action == "set_locators":
        if (a,b) != (left,right):
            return relinquish()
        if extra is None:
            if not prior:
                # No preceding clock. A long first write tells us too little
                # to diagnose an interruption or time an arbitrary new anchor.
                if not _pass_fits((tick, gate_pos, *old_loop), tick, pos):
                    return
            else:
                tg, gate_pos = previous[:2]
        if not (_pass_fits((tg, gate_pos, *old_loop), tick, pos)
                or _pass_fits((tg, gate_pos, cycle, a, b), tick, pos)):
            return relinquish()
    else:
        # Only this operation intentionally changes position. Time spent
        # waiting inside the setter need not all be post-seek playback.
        elapsed = (tick - (prior[2][0] if extra is None and prior else tg)) / 1000.
        if ((a,b) != old_loop[1:] or pos < seconds - 1e-6 or pos - seconds >= 2.
                or ((extra is not None or prior) and pos - seconds > elapsed + .30 + .01 * elapsed)):
            return relinquish()
    turn.running_sample = staged.running_sample


def remember_transport_sample(project, reply):
    """This getter verifies only the sample, not a write, a read chain or an entire build."""
    if (reply.get("transport_sample_verified") is not True or reply.get("verification_only") is not True
            or reply.get("active_root") != project.root or reply.get("read_only") is not True
            or reply.get("submitted") is not False or reply.get("verified") is not False
            or reply.get("recovered_from_archive") or reply.get("result_unknown")):
        return
    from .cooperation import current
    turn = current()
    if turn is None or not turn.watch:
        return
    # As in 15, remember_running enforces the native ID, clock, project, both
    # flags, loop, and ordering. Do not change the returned verification_only frame.
    sample = dict(reply, verified=reply["transport_sample_verified"], playback_anchor=reply.get("after"))
    turn.remember_running(project, sample)


def _observed_click311(project, reply):
    """Called after _check_scope on this fresh inspect_native_transport_positions response only.

    opTransport binds pid/root on entry and rechecks the root on exit. It
    sets verified=false even on success. Only a running, non-recording
    pass has the additional clock+root token needed for Stop ownership.
    A display bit is not that token and cannot verify any edit.
    """
    row = reply.get("after")
    if (reply.get("ok") is True and reply.get("read_only") is True
            and reply.get("verification_only") is True and reply.get("verified") is False
            and reply.get("readback_observed") is True and reply.get("submitted") is False
            and not reply.get("recovered_from_archive") and not reply.get("result_unknown")
            and not reply.get("receipt_pending") and not reply.get("error")
            and type(reply.get("id")) is int and reply["id"] > 0
            and reply.get("pid") == project.pid and reply.get("thread") == project.thread
            and reply.get("build_id") in (None, project.build_id)
            and isinstance(row, dict) and type(row.get("metronome_enabled")) is bool
            and type(row.get("playing")) is bool and type(row.get("recording")) is bool
            and _num(row.get("position_seconds"))):
        return row["metronome_enabled"]
    return None


def transport_read(session: MailboxSession, only: ReadChainOnly, include_markers: bool, live=None, *, _context=None) -> dict:
    """The 15 transport_read keys. The playhead / play state needs a host call on 16 (inspect_native_transport_
    positions, gated off by default): those are None and named unless the bridge enables that read. The tempo and
    meter come from the memory time base; markers from inspect_marker_tracks."""
    from ..adapters.transport_ops import read_marker_tracks, _position_reply
    if _context is None:
        project = observe_project(session, only)
        grid, tempo, why = time_base(session, project, only)
    else:
        project, grid, tempo, why = _context
    out: dict = {"project_id": project.id, "playing": None, "recording": None, "position_seconds": None}
    names = []
    positions = None
    if TRANSPORT in only.enabled:
        try:
            if project.supports(TRANSPORT):
                reply = session.call(f"{TRANSPORT}:{project.wire}")
                from .host16_ladder import _check_scope
                _check_scope(project, reply, project=True)
                if not isinstance(reply, dict):
                    raise BridgeError("Missing native transport frame.", outcome="not_submitted")
                remember_transport_sample(project, reply)
                positions = _position_reply(reply, project)
                if isinstance(positions, dict) and "metronome_enabled" not in positions:
                    click = _observed_click311(project, reply)
                    if click is not None:
                        positions["metronome_enabled"] = click
        except BridgeError as exc:
            why["playhead"] = f"{TRANSPORT}: {exc}"
    elif live is not None:          # a bridge with levels: the read is raised for the call that asks for it
        try:
            positions = live(session, project)
        except BridgeError as exc:
            why["playhead"] = f"{TRANSPORT}: {exc}"
    else:
        why["playhead"] = only.why_off(TRANSPORT)
    if isinstance(positions, dict) and any(positions.get(k) is not None for k in ("playing", "recording", "position_seconds")):
        out.update(playing=positions.get("playing"), recording=positions.get("recording"),
                   position_seconds=positions.get("position_seconds"))
        # the bridge's own account of how it read the two rolls stays out of the answer; the ticks and a refusal do not
        rolls = positions.pop("rolls", None)
        for roll in rolls if isinstance(rolls, list) else ():
            if _num(roll.get("stored_ticks_480ppq")):
                positions[f"{roll.get('name')}_ticks"] = roll["stored_ticks_480ppq"]
            if roll.get("not_called_why"):
                names.append(f"{roll.get('name')}_seconds")
                why[names[-1]] = str(roll["not_called_why"])
        out["locators_and_punch"] = positions
        # Also covers the already scoped Ladder.read_transport path.
        if type(positions.get("metronome_enabled")) is bool:
            out["metronome_enabled"] = positions["metronome_enabled"]
        if grid is not None and tempo is not None and _num(positions.get("position_seconds")):
            from ..musical_notation import compact_position, format_tick_position
            tick = tempo.seconds_to_tick(positions["position_seconds"])
            pos = format_tick_position(grid, tick)
            out.update(position=pos["formatted"], bar=pos["bar"], beat=pos["beat"], tick=pos["tick"],
                       bpm=tempo.bpm_at_tick(tick))
            if at := compact_position(grid, tempo, seconds=positions["position_seconds"]):
                out["at"] = at
    else:
        why.setdefault("playhead", f"{TRANSPORT}: no verified positions returned")
        names += ["playing", "recording", "position_seconds", "position", "locators_and_punch"]
        for k in ("playing", "recording", "position_seconds", "position", "locators_and_punch"):
            why[k] = why["playhead"]
    if tempo is not None:
        out["tempo"] = tempo.describe(grid)
        if "bpm" not in out and (tempo.fast_path_mode is True or len(tempo.nodes) == 1):
            out["bpm"] = tempo.initial_bpm
    if grid is not None:
        out["grid"] = grid.describe()
    if "bpm" not in out:
        out["bpm"] = None
        names.append("bpm")
        why["bpm"] = ("the tempo at the playhead needs the playhead position; the whole tempo map is under 'tempo'"
                      if tempo is not None else why.get("seconds"))
    if include_markers:
        names.append("markers")
        why["markers"] = ("the numbered marker slots (cycle-marker commands) are not served on this build; the "
                          "marker tracks are under marker_tracks")
        if MARKERS in only.enabled:
            try:
                mt = read_marker_tracks(session, project)
                from ..musical_notation import compact_position
                gaps = set()
                for tr in mt["tracks"]:
                    clock = tr.get("marker_time_base") or {}
                    ticks = clock.get("unit") == "project_ticks_480" and clock.get("domain_type") == 0
                    for mk in tr["markers"]:
                        raw = {k: mk.pop(k) for k in ("native_start_raw", "native_length_raw") if k in mk}
                        if raw:
                            mk["native_position_raw"] = {"start": raw.get("native_start_raw"),
                                                         "length": raw.get("native_length_raw"),
                                                         "unit": "project_ticks_480" if ticks else
                                                                 "unconverted native value (unit not verified on this host)"}
                        seconds = mk.get("start_seconds")
                        if not _num(seconds):
                            gaps.add("marker_start_seconds")
                        if ticks and _num(mk.get("project_tick")) and grid is not None:
                            at = compact_position(grid, tempo, tick=mk["project_tick"], seconds=seconds)
                            if at and "bbt" in at:
                                mk.update(at=at, position=at["bbt"])
                        if "position" not in mk:
                            gaps.add("marker_position")
                out["marker_tracks"] = mt["tracks"]
                if "complete" in mt:
                    out["marker_tracks_complete"] = mt["complete"]
                for missing in sorted(gaps):
                    names.append(missing)
                    why[missing] = (f"{MARKERS}: one or more markers lack a confirmed track time base, "
                                    "meter or tempo map. See marker_time_base and native_position_raw.")
            except BridgeError as exc:
                out["marker_tracks_error"] = str(exc)
        else:
            out["marker_tracks_error"] = only.why_off(MARKERS)
    out["host"] = only.label
    out["unavailable_on_build"] = _unavailable(only, names, why)
    return out


# --------------------------------------------------------------------------------------------- audio event
def is_audio_child_id(event: str) -> bool:
    # Reserve an ID-shaped child reference even if an ordinary event has that name.
    from .host import HEX_HANDLE
    prefix,_,child=event.rpartition(".")
    return bool(_PART_ID.fullmatch(prefix) and HEX_HANDLE.fullmatch(child))


def audio_event_read(session: MailboxSession, only: ReadChainOnly, event: str) -> dict:
    if is_audio_child_id(event):
        from .host16_audio import read_child
        return read_child(session,only,event)
    from .host16_audio_edit import event_detail
    full = event_detail(session, only, event)
    if full is not None:
        return full
    project = observe_project(session, only)
    tree = read_tree(session, project, only)
    ref = event[len(project.id) + 1:] if event.startswith(project.id + ".") else None
    from .host16_audio import direct
    current = direct(session, project, only, tree, ref)
    if current is not None:
        return current
    _require(only, AUDIO)
    events, parts, bridge_why = _audio_rows(session, project, only)
    if ref is None or ref not in events:
        listed = [f"{project.id}.{r}" for r in list(events)[:8]]
        raise BridgeError(f"No audio event {event!r} in the active project of {only.label} (audio event names are "
                          f"not readable on this build: pass an ID). Audio events: {', '.join(listed) or 'none'}.",
                          outcome="not_submitted")
    row = events[ref]
    tracks = _tracks(tree)
    parent = row.get("parent_event_ref")
    listed = {"name": "name", "project_start_seconds": "project_start_seconds",
              "project_end_seconds": "project_end_seconds", "source_path": "source_clip",
              "sample_rate": "source_sample_rate", "fades": "fades"}
    names = ["name", "start_position", "end_position", "project_start_seconds", "project_end_seconds", "source_path",
             "sample_rate", "fades", "clip_gain"]
    why = {f: (f"{AUDIO} lists {src!r} as unavailable_on_build (on 16 it is read by a host call this bridge does not "
               "make); read it on Cubase 15 or in Cubase's Info Line" if src in bridge_why else
               f"{AUDIO} does not serve {src!r} on this build") for f, src in listed.items()}
    from .host16_audio import matches, observed
    node = next((n for n in tree.get("nodes") or [] if isinstance(n,dict) and n.get("event_ref")==ref),None)
    if node:
        matches(ref,row,node)
    facts = observed(row)
    if facts["timing_status"] == "verified":
        names.remove("project_start_seconds")
        names.remove("project_end_seconds")
    why["start_position"] = why["end_position"] = (
        f"{AUDIO} does not confirm bar.beat for this event. See timing_status and native_geometry_raw.")
    if "gain_linear" in facts or "gain_db" in facts:
        names.remove("clip_gain")
    else:
        why["clip_gain"] = f"{AUDIO} did not confirm clip gain on this build"
    if facts["timing_status"] in ("verified","start_only"):
        names = [k for k in names if k != "project_start_seconds"]
    return {"event_id": event, "track_id": f"{project.id}.{parent}" if isinstance(parent, str) else None,
            "track_name": (tracks.get(parent) or {}).get("name"), "name": None,
            "start_position": None, "end_position": None, **facts, "host": only.label,
            "source": f"Cubase 16 memory read ({AUDIO}, probe level 0)",
            "unavailable_on_build": _unavailable(only, names, why)}


# ---------------------------------------------------------------------------------------------- automation
_LANE_KEYS = {"volume", "pan", "mute"}


def automation_clock_consistent(data):
    """Validate optional evidence from a single W2f point list, never from the track tempo."""
    kind = data.get("point_list_domain_type")
    domain, source = data.get("time_domain"), data.get("seconds_source")
    ticks = domain == "stored_project_ticks_480" or source == "time_base_replica_from_stored_ticks"
    linear = domain == "stored_project_seconds" or source == "stored_project_seconds"
    if ticks and linear:
        return False
    if kind is None:
        return True  # Legacy build, no point-list header.
    if type(kind) is not int:
        return False
    period = data.get("point_list_domain_period")
    if kind == 0:
        return not linear and period is None
    return kind > 0 and kind != 0x11 and not ticks and _num(period) and period > 0


def automation_seconds_available(reply, frame=None):
    """Tick qualification and automation seconds are independent on 16.

    A preview/edit frame inherits the top-level time unit unless it narrows it.
    A global tempo map cannot qualify an unobserved lane or track kind.
    """
    seconds = ("project_canonical_seconds", "project_seconds")
    units = []
    for data in (reply, frame):
        if not isinstance(data, dict):
            continue
        if (not automation_clock_consistent(data)
                or data.get("seconds_unavailable_why") or data.get("start_domain_unavailable_why")
                or data.get("time_domain") in ("unconfirmed", "unknown") or data.get("start_domain") in ("unconfirmed", "unknown")
                or data.get("seconds_qualified", True) is not True):
            return False
        if "time_unit" in data:
            units.append(data["time_unit"])
    return bool(units) and all(u in seconds for u in units)


def missing_automation_seconds(reply, frame):
    """Only an older musical frame may need the client's tempo projection."""
    return (automation_seconds_available(reply, frame)
            and all(d.get("time_domain") != "stored_project_seconds" and d.get("seconds_source") != "stored_project_seconds"
                    and not d.get("point_list_domain_type") for d in (reply, frame))
            and any(isinstance(p, dict) and not _num(p.get("context_scalar_time"))
                    and _num(p.get("project_tick")) for p in frame.get("points") or []))


def _automation_scope_matches(reply, project):
    return (reply.get("active_root", project.root) == project.root
            and reply.get("expected_root", project.root) == project.root
            and reply.get("observed_pid", project.pid) == project.pid
            and reply.get("observed_walks_equal", True) is True
            and reply.get("active_project_unchanged", True) is True
            and reply.get("mutation_submitted", False) is False
            and not reply.get("host_writes") and not reply.get("writes_performed"))


def _automation_reply_matches(reply, project):
    return _ok_reply(reply, project) and _automation_scope_matches(reply, project)


def _automation_page(reply, project, offset):
    """Only the lane list uses ok=false for a full, stable page with more rows."""
    if not isinstance(reply, dict) or not isinstance(reply.get("lanes"), list):
        return False
    if reply.get("ok") is True:
        return _automation_reply_matches(reply, project)
    cursor = offset + 64
    return (reply.get("ok") is False and reply.get("truncated") is True
            and reply.get("read_only_project") is True and reply.get("memory_only") is True
            and reply.get("active_project_unchanged") is True and reply.get("complete") is True
            and reply.get("track_list_complete") is True and isinstance(reply.get("tracks"), list)
            and reply.get("cycle") is False and reply.get("query_failed") is False
            and not any(reply.get(k) for k in ("error", "failure", "incomplete_reason", "incomplete_reasons",
                                              "project_touched", "write_attempted", "submitted", "plugin_calls"))
            and reply.get("pid") == project.pid and reply.get("thread") == project.thread
            and reply.get("host_writes") == reply.get("host_calls_this_request") == 0
            and type(reply.get("walks")) is int and reply["walks"] >= 2
            and type(reply.get("walked")) is int and cursor < reply["walked"] <= 2048
            and reply.get("from") == offset and reply.get("next_from") == cursor
            and reply.get("returned") == len(reply["lanes"]) == 64
            and _automation_scope_matches(reply, project))


def _automation_index(track):
    # A root event_path is indices in the same current registry. Always recheck the returned ref too.
    path = track.get("event_path")
    if (track.get("iterator_observed") is True and track.get("native_concrete_class_verified") is True
            and track.get("formal_track_compatible") is True and isinstance(path, list) and len(path) == 1
            and type(path[0]) is int and 0 <= path[0] <= 99999):
        return path[0]
    return None


def automation_ids(track_id, mixer_id=None):
    """Only pass IDs from this call's native joins or verified plug-in binding.
    A scoped track remains a valid channel argument when there is no mixer observation.
    """
    out = {"track_id": track_id, "channel_id": track_id, "channel_id_kind": "track"} if track_id else {}
    if (isinstance(mixer_id, str) and _MIXER_ID.fullmatch(mixer_id)
            and (not track_id or mixer_id.rpartition(".")[0] == track_id.rpartition(".")[0])):
        out.update(channel_id=mixer_id, channel_id_kind="mixer", mixer_channel_id=mixer_id)
    return out


def automation_read(session: MailboxSession, only: ReadChainOnly, target: str, *, channel: str | None,
                    parameter_key: str | None, binding=None, observe_only=False) -> dict:
    """channel_lane / channel_volume: one lane of a root Audio / Folder track (inspect_channel_automation_lane, by the
    16 track ref). channel_keys: the lanes of that track (inspect_mixer_automation_lane_candidates). Points are shown
    only when the bridge serves them (points_complete); every gated member is named with the bridge's reason."""
    from ..musical_notation import format_tick_position
    if target == "plugin_parameter":
        raise BridgeError(f"{only.label}: plug-in automation lanes are listed by key only on this build (plug-in "
                          "parameter IDs are plug-in code, which this bridge does not read: "
                          "plugin_parameters_are_plugin_code). Nothing was sent. Use automation_read(target="
                          "'channel_keys', channel=<track>) to see which lanes exist, or read the values on Cubase 15.",
                          outcome="not_submitted")
    if channel is None:
        raise ValueError(f"target={target!r} requires channel (track ID or exact track name on {only.label}).")
    project = observe_project(session, only)
    prefix = project.id + "."
    scoped = scoped_id(channel)
    if scoped and not channel.lower().startswith(prefix):
        raise ValueError("The track or channel ID belongs to another project. Refresh the ID.")
    native = channel.lower().removeprefix(prefix) if scoped else channel.removeprefix(prefix)
    # The native all_tracks inventory already contains two matching observations of
    # the formal track tree, track names and the joins. Do not fetch the full event
    # tree as well just to reverse a mixer ID. A plain name (including 'e-1') still
    # resolves as a name first. channel_keys needs the event_path and ancestry.
    owners = (_join_map(session, project, only) if target != "channel_keys" and scoped
              and _CHANNEL.fullmatch(native) and _has_map(project, only) else None)
    former = None
    if owners is not None:
        ref = _mapped_ref(owners, native)
        tracks, refs = owners, [ref] if ref else []
        if ref and tracks[ref]["name"] is None:
            # Preserve any partial name from the full track view.
            tracks = _tracks(read_tree(session, project, only))
            if set(tracks) != set(owners):
                raise _refused(JOIN, {}, only, "The tracks changed since reading the channel owners.")
    else:
        tracks = _tracks(read_tree(session, project, only))
        refs, former = _channel_tracks312(project, tracks, channel, True)
    features = (getattr(only, "status", {}).get("read_chain") or {}).get("project_features") or {}
    joined_id = prefix + native if owners is not None else None
    if owners is None and not refs and _CHANNEL.fullmatch(native) and (ref := track_of_channel(
            session, project, tracks, native, only=only, all_kinds=features.get("automation_track_channel_v1") is True)):
        refs = [ref]                    # a channel ID from mixer_read names its track, as on 15
        joined_id = prefix + native
    if len(refs) != 1:
        hint = ""
        if not refs and scoped:
            if _MIXER_ID.fullmatch(channel.lower()):
                hint = " This mixer channel ID has no matching track. Refresh it with mixer_read."
            else:
                hint = " The ID may be stale or refer to another object. Refresh the track ID with project_overview."
        raise ValueError(f"{only.label}: {channel!r} matches {len(refs)} tracks.{hint} "
                         "Pass a current track ID or an exact track name. "
                         + ", ".join(f"{n.get('name')!r} ({project.id}.{r})" for r, n in list(tracks.items())[:12]))
    ref = refs[0]
    _resolved_former312(channel, former, tracks[ref])
    ids = automation_ids(prefix + ref, joined_id)
    if target == "channel_keys":
        _require(only, LANES)
        index = _automation_index(tracks[ref])
        by_ref = features.get("automation_candidate_track_ref_v1") is True
        if by_ref and (not isinstance(ref, str) or not _HEX.fullmatch(ref)):
            raise ValueError("Expected the current native automation track reference.")
        query = f"{LANES}:track_ref={ref}" if by_ref else LANES if index is None else f"{LANES}:track={index}"
        lanes, issues, start = [], [], 0
        seen, bindings, anchors = set(), set(), None
        for _ in range(64):
            reply = session.call(query + (f":from={start}" if start else ""))
            if not _automation_page(reply, project, start):
                raise _refused(LANES, reply if isinstance(reply, dict) else {}, only)
            census = reply.get("tracks") or []
            if by_ref:
                tr = census[0] if isinstance(census, list) and len(census) == 1 else None
                if (not isinstance(tr, dict) or type(tr.get("track_index")) is not int or tr["track_index"] < 0
                        or tr.get("track_ref") != ref or reply.get("coverage") != "track_ref"
                        or reply.get("active_root") != project.root or reply.get("observed_pid") != project.pid
                        or reply.get("observed_walks_equal") is not True or reply.get("active_project_unchanged") is not True
                        or reply.get("pid") != project.pid or reply.get("thread") != project.thread
                        or reply.get("read_only_project") is not True or reply.get("error")
                        or type(reply.get("walks")) is not int or reply["walks"] < 2
                        or reply.get("memory_only") is not True or reply.get("host_writes") != 0
                        or reply.get("host_calls_this_request") != 0 or reply.get("query_failed") is not False
                        or reply.get("cycle") is not False or tr.get("error")
                        or type(tr.get("lanes")) is not int or tr["lanes"] != reply.get("walked")
                        or (reply.get("ok") is True and (reply.get("truncated") is not False
                            or reply.get("next_from") is not None or tr["lanes"] != start + len(reply["lanes"])))):
                    raise _refused(LANES, reply, only, "The returned automation census does not match this track.")
                index = tr["track_index"]  # nested tree indices are not root indices
                if (tr.get("listed") is not True or reply.get("complete") is not True
                        or reply.get("track_list_complete") is not True or reply.get("incomplete_reasons")
                        or reply.get("incomplete_reason")):
                    issues.append(str(reply.get("incomplete_reason") or "incomplete track lane census"))
            if index is not None and not (isinstance(census, list) and len(census) == 1
                    and isinstance(census[0], dict) and census[0].get("track_ref") == ref
                    and census[0].get("track_index") == index
                    and all(isinstance(v, dict) and v.get("track_ref") == ref and v.get("track_index") == index
                            for v in reply["lanes"])):
                raise _refused(LANES, reply, only, "The track moved while reading its lanes. Refresh the track ID.")
            if start or reply.get("truncated") is True:
                summary = [(t.get("track_ref"), t.get("track_index"), t.get("lanes"), t.get("listed"),
                            t.get("skipped"), t.get("error")) for t in census if isinstance(t, dict)]
                current = (reply.get("walked"), summary)
                if (not summary or len(summary) != len(census) or any(t[3] is not True or t[4] or t[5] for t in summary)
                        or len({t[0] for t in summary}) != len(summary)
                        or len([t for t in summary if t[0] == ref]) != 1
                        or type(reply.get("from")) is not int or type(reply.get("returned")) is not int
                        or reply.get("cycle") is not False or reply.get("query_failed") is not False
                        or reply.get("read_only_project") is not True or reply.get("memory_only") is not True
                        or reply.get("active_project_unchanged") is not True
                        or reply.get("host_writes") != 0 or reply.get("host_calls_this_request") != 0
                        or reply.get("error") or reply.get("incomplete_reasons")
                        or type(reply.get("walks")) is not int or reply["walks"] < 2
                        or not 0 < len(reply["lanes"]) <= 64
                        or any(type(t[2]) is not int or t[2] < 0 for t in summary)
                        or sum(t[2] for t in summary) != reply.get("walked")
                        or (anchors is not None and current != anchors)
                        or reply.get("complete") is not True or reply.get("track_list_complete") is not True
                        or (reply.get("ok") is True and (reply.get("truncated") is not False
                            or reply.get("next_from") is not None or start+len(reply["lanes"]) != current[0]))):
                    raise _refused(LANES, reply, only, "The lane census changed during pagination.")
                anchors = current
            if (reply.get("from", start) != start or reply.get("returned", len(reply["lanes"])) != len(reply["lanes"])):
                issues.append("the lane page does not match the requested range")
                break
            for lane in reply["lanes"]:
                if not isinstance(lane, dict):
                    issues.append("the lane page contained an unreadable entry")
                    continue
                if by_ref:
                    # Native lookup identity and the public lane's session ID
                    # have distinct owners. Never count the former twice as proof of the latter.
                    binding = lane.get("session_generic")
                    if not isinstance(binding, str) or not _HEX.fullmatch(binding) or binding in bindings:
                        raise _refused(LANES, reply, only, "A lane binding is missing or duplicated.")
                    bindings.add(binding)
                if by_ref or anchors is not None:
                    token = lane.get("lane")
                    if not isinstance(token, str) or not _HEX.fullmatch(token) or token in seen:
                        raise _refused(LANES, reply, only, "A paged lane is missing or duplicated.")
                    seen.add(token)
                if lane.get("track_ref") == ref:
                    lanes.append({"native_key": lane.get("native_key"), "owner_class": lane.get("owner_class"),
                                  # Only session_generic is the exact read's lane_ref. The lookup token is distinct.
                                  **({"lane_id": lane["session_generic"]} if isinstance(lane.get("session_generic"), str)
                                     and _HEX.fullmatch(lane["session_generic"]) else {}),
                                  **{k: lane[k] for k in ("lane", "owner_field", "time_unit", "points_complete",
                                                          "point_list_domain_type", "point_list_domain_period",
                                                          "known_role", "parameter_key",
                                                          "start_domain", "start_domain_unavailable_why",
                                                          "value_normalisation_unavailable_why", "seconds_unavailable_why",
                                                          "settled_by", "plugin_parameter_id_if_plugin_owner",
                                                          "parameter_ID_mapping_verified") if k in lane},
                                  "points_available": lane.get("points_available") is True,
                                  "stored_point_count": lane.get("stored_point_count"),
                                  **({"points_error": lane["points_error"]} if lane.get("points_error") else {}),
                                  # R16-N12: a listed subset is never complete; how many points the chain holds
                                  **({"points_incomplete_reason": lane["points_incomplete_reason"],
                                      "points_listed": lane.get("points_listed"),
                                      "points_in_chain": lane.get("points_in_chain")}
                                     if lane.get("points_incomplete_reason") else {}),
                                  **({"route": lane["node_route"]} if lane.get("node_route") else {})})
            # R15-V11 N1: `complete` may ignore skipped tracks and delegated MIDI/Instrument nodes; check them here.
            for tr in reply.get("tracks") or []:
                if isinstance(tr, dict) and tr.get("track_ref") == ref and tr.get("skipped"):
                    issues.append(f"this track was skipped by the bridge ({tr.get('skipped')})")
            if reply.get("complete") is False or reply.get("track_list_complete") is False:
                # R16-N12: the census names every reason (incomplete_reasons); only those about this track count
                reasons = [r for r in reply.get("incomplete_reasons") or [] if isinstance(r, str)]
                mine = next((t for t in reply.get("tracks") or [] if isinstance(t, dict) and t.get("track_ref") == ref),
                            None)
                if reasons and mine is not None and not mine.get("skipped") and mine.get("listed") is True:
                    relevant = [r for r in reasons if r.startswith("folder_child") and mine.get("folder_children")]
                    issues += relevant
                else:
                    issues.append(str(reply.get("incomplete_reason") or "the bridge reports the lane walk incomplete"))
            nxt = reply.get("next_from")
            if nxt is None:
                break
            if reply.get("truncated") is not True or type(nxt) is not int or nxt != start + 64:
                issues.append("the lane page cursor is inconsistent")
                break
            start = nxt
        else:
            issues.append("more lane pages remain after the page bound")
        if anchors and len(seen) != anchors[0]:
            issues.append("not all lane identities were observed")
        if anchors and len(lanes) != next(t[2] for t in anchors[1] if t[0] == ref):
            issues.append("the reported track lane count changed")
        if start and observe_project(session, only).id != project.id:
            raise _refused(LANES, reply, only, "The project changed while reading its lanes.")
        if any(lane.get("route") == "track_0x60_delegate_not_evaluated" for lane in lanes):
            issues.append("MIDI / Instrument track lanes are listed without evaluating the host's delegate "
                          "(track_0x60_delegate_not_evaluated): further lanes may exist")
        if not by_ref and tracks[ref].get("parent_event_ref") in tracks:
            issues.append("only root tracks are walked on this build (folder children are not)")
        return {**ids, "channel": f"{project.id}.{ref}", "track_name": tracks[ref].get("name"), "lanes": lanes,
                **({"paged": True, "atomic_snapshot": False} if start else {}),
                "complete": not issues, **({"incomplete_reason": "; ".join(dict.fromkeys(issues))} if issues else {}),
                "host": only.label, "source": f"Cubase 16 memory read ({LANES}, probe level 0)"}
    key = parameter_key if target == "channel_lane" else "volume"
    if key is None:
        raise ValueError("target='channel_lane' requires channel and parameter_key (volume, pan, mute) or send_number.")
    send = re.fullmatch(r"send(0|[1-9][0-9]?)_level", str(key))
    if str(key).startswith("send") and (not send or features.get("automation_send_lane_v1") is not True):
        raise BridgeError(f"{only.label}: this bridge has no confirmed send-level lane owner route "
                          "(send_level_lanes:send_slot_owner_mapping_unavailable_on_build). "
                          "No edit was submitted. Use automation_read(target='channel_keys', channel=...) "
                          "to inspect the native lanes.", outcome="not_submitted")
    _require(only, LANE)
    grid = _score_grid(session, project, only, {})
    if binding and (binding.project_id != project.id or binding.track != ref or f"native_{binding.key}" != key):
        raise BridgeError("The target of this automation read changed. Refresh plugins_read_slots.")
    suffix = binding.suffix if binding else ""
    reply = session.call(f"{LANE}:{project.wire}:track_id={ref}:parameter_key={key}{suffix}")
    if binding:
        proved = binding.verify_lane(reply, observe_only=observe_only)
    if (not _automation_reply_matches(reply, project) or reply.get("track_ref", ref) != ref
            or reply.get("parameter_key", key) != key):
        raise _refused(LANE, reply if isinstance(reply, dict) else {}, only,
                       "Use automation_read(target='channel_keys', channel=...) to inspect this track's native lanes.")
    if send and (reply.get("parameter_key") != key or reply.get("track_ref") != ref
                 or reply.get("formal_native_key") != 0x1001 or type(reply.get("send_slot")) is not int
                 or reply["send_slot"] != int(send[1])
                 or reply.get("parameter_key_resolution") != "native_key_0x1001_with_send_slot_owner"):
        raise _refused(LANE, reply, only, "The send slot or its owner does not match this track.")
    if key == "pan" and features.get("automation_pan_owner_v1") is True and reply.get("lane_present") is True:
        if reply.get("track_ref") != ref or reply.get("parameter_key") != key or not _pan_owner(reply):
            raise _refused(LANE, reply, only, "The panner owner was not confirmed for this track.")
    out = lane_result(reply, project, ref, tracks[ref].get("name"), key, only, grid)
    out.update(ids)
    if "mixer_channel_id" in ids:
        out["unavailable_on_build"].pop("mixer_channel_id", None)
    if key == "pan" or send:
        scope = reply.get("channel_device_scope")
        if scope is not None or features.get("automation_device_scope_v1") is True:
            from .host16_automation_rows import _device202
            try:
                out["channel_device_scope"] = _device202(scope, key)
            except ValueError as exc:
                raise _refused(LANE, reply, only, str(exc)) from exc
    if binding and observe_only:
        out["plugin_owner_confirmed"] = proved
    return out


def _pan_owner(reply):
    if reply.get("formal_native_key") != 0x1069:
        return False
    proof = reply.get("parameter_key_resolution")
    return ((proof == "native_key_0x1069_with_VstCtrlPanner_owner_device"
             and reply.get("owner_device_class") == "VstCtrlPanner") or
            (proof == "native_key_0x1069_with_VstCtrlPanner_owner"
             and reply.get("owner_class") == "VstCtrlPanner"))


def lane_result(reply, project, ref, track_name, key, only, grid) -> dict:
    """The public shape of one exact lane reply that the caller has already matched to its request."""
    from ..musical_notation import format_tick_position
    bridge_why = bridge_unavailable(reply)
    points = None
    seconds_ok = automation_seconds_available(reply)
    if reply.get("points_complete") is True and not isinstance(reply.get("points"), list):
        raise _refused(LANE, reply, only, "The complete point list is missing.")
    # R18-E (R16-N12): a listed subset (points_incomplete_reason) is shown as such, never as the whole lane
    partial = (reply.get("points_complete") is not True and isinstance(reply.get("points_incomplete_reason"), str)
               and isinstance(reply.get("points"), list) and bool(reply["points"]))
    if (reply.get("points_complete") is True or partial) and isinstance(reply.get("points"), list):
        points = []
        for p in reply["points"]:
            if not isinstance(p, dict):
                raise _refused(LANE, reply, only, "The lane contains an unreadable point.")
            row = {k: v for k, v in p.items() if k != "context_scalar_time" or v is not None}
            if seconds_ok and _num(p.get("context_scalar_time")):
                row["project_seconds"] = p["context_scalar_time"]
            elif not seconds_ok:
                row.pop("project_seconds", None)
                if "context_scalar_time" in row:
                    row["unqualified_context_scalar_time"] = row.pop("context_scalar_time")
            tick = p.get("project_tick")
            if (reply.get("start_domain_unavailable_why") or reply.get("time_domain") in ("unknown", "unconfirmed")
                    or not automation_clock_consistent(reply)):
                if "project_tick" in row:
                    row["unqualified_project_tick"] = row.pop("project_tick")
                row.pop("position", None)
            elif grid is not None and _num(tick) and tick >= 0 and not (seconds_ok and _num(row.get("project_seconds"))
                                                                     and not key.startswith("native_")):
                row["position"] = format_tick_position(grid, tick)["formatted"]
            points.append(row)
    names = sorted(set(bridge_why) | ({"points"} if points is None else set()))
    texts = {k: f"{LANE}: {v}" for k, v in bridge_why.items()}
    if points is None:
        texts["points"] = f"{LANE}: {reply.get('points_error') or bridge_why.get('points') or 'points not served'}"
    out = {"channel": f"{project.id}.{ref}", "track_name": track_name, "parameter_key": key,
           "lane_present": reply.get("lane_present"), "lane_id": reply.get("lane_ref"),
           "owner_class": reply.get("owner_class"), "points_complete": reply.get("points_complete") is True,
           "time_unit": reply.get("time_unit"), "value_unit": reply.get("value_unit"), "points": points,
           **({"points_error": reply["points_error"]} if reply.get("points_error") else {}),
           "confirmation": reply.get("confirmation"), "host": only.label,
           "source": f"Cubase 16 memory read ({LANE}, probe level 0)",
           "unavailable_on_build": _unavailable(only, names, texts)}
    from .host16_plugin_lane import decode_points
    out.update(decode_points(reply, points))
    if points is not None and not key.startswith("native_"):
        from ..facade import CubaseStudio
        from ..musical_notation import linear_to_db
        stock = (reply.get("value_unit") == "native_float_value" and "value_normalisation_unavailable_why" in reply
                 and not reply["value_normalisation_unavailable_why"] and
                 ((key == "pan" and _pan_owner(reply)) or (key == "mute" and reply.get("formal_native_key") == 0x403)))
        if stock and points and all(_num(p.get("native_float_value")) and
                (0 <= p["native_float_value"] <= 1 if key == "pan" else p["native_float_value"] in (0, 1)) for p in points):
            out.update(value_unit="pan_normalized" if key == "pan" else "mute_binary",
                       stored_value_unit=reply["value_unit"])
            for p in points:
                p["normalized"] = p["native_float_value"]
        for p in points:
            if _num(p.get("linear_gain")):
                p["db"] = linear_to_db(p["linear_gain"])
            if seconds_ok and _num(p.get("project_seconds")):
                CubaseStudio._annotate_automation_time(p, p["project_seconds"], grid, None)
    if reply.get("frame_scope_v16") is True and out["points_complete"] and isinstance(reply.get("frame"), str) and _HEX.fullmatch(reply["frame"]):
        out.update(frame=reply["frame"], revision=reply["frame"])
    out["seconds_qualified"] = seconds_ok
    for k in ("lane", "formal_native_key", "parameter_key_resolution", "requested_plugin_owner_matched",
              "track_nested", "time_domain", "context_scalar_time_source", "owner_device_class",
              "point_list_domain_type", "point_list_domain_period", "send_slot",
              "seconds_source", "seconds_unavailable_why", "settled_by",
              "start_domain_unavailable_why", "value_normalisation_unavailable_why"):
        if reply.get(k) is not None:
            out[k] = reply[k]
    if partial:
        out["points_incomplete_reason"] = (f"{reply['points_incomplete_reason']}: {len(points)} of "
                                           f"{reply.get('points_in_chain') or 'more'} points listed")
    if points is not None and any(not _num(p.get("project_tick")) for p in points):
        out["unavailable_on_build"].update(_unavailable(only, ["point_positions"], {
            "point_positions": f"{LANE}: the points' time domain is not confirmed on this build "
                               f"({bridge_why.get('project_tick') or 'start_time_domain_unconfirmed'})"}))
    return out
