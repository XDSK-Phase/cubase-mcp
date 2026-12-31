"""R20-C: every assumption about the Cubase 16 bridge's write interface, in ONE place.

Nothing here maps an operation to a rung number: which level an operation needs is the bridge's own answer
(`..._level_<n>_required`), what a level needs is the bridge's own table (inspect_write_ladder.stages[]: base_level,
proof, proof_held, refused) and what a raise still lacks is the raise's own refusal. A renumbered ladder, a rung that
becomes available at load, or a proof the bridge no longer asks for needs no change in this client.
"""
from __future__ import annotations

import re

# ------------------------------------------------------------------------------------------------ levels
NEED = re.compile(r"\b(mixer_write_level|modulation_write_level|plugin_parameter_level|write_level)_(\d{1,2})_required")
# What a raise still lacks, read from the bridge's own words (error of a refused raise, `how`, `requires`).
NEED_READ = re.compile(r"read(?:_probe)?[ _]level[ _]3")
NEED_WRITE = re.compile(r"(?<!mixer_)(?<!modulation_)write[ _]level[ _](?:>= )?(\d{1,2})")
NEED_HISTORY = "inspect_undo_history"
NEED_POSITION = re.compile(r"set_transport_position_must_be_verified")
NEED_SAVE_COPY = re.compile(r"save_project_copy_must_be_verified")
SAVE_COPY_FIRST = ("Make a copy first: project_save(mode='headless_save_copy', target_path=<a new .cpr inside the sandbox "
                   "folder>), then repeat this call.")
NEED_SANDBOX = re.compile(r"sandbox_(?:hex|root)_required")
STALE_APPROVAL = re.compile(r"^run_inspect_|report_only_approval_expired|nonce_(?:expired|stale)")
# proof names of the bridge's table; a table without names (before the merged build) uses these for its four rungs
LEGACY_PROOFS = {1: "transport_read", 2: "history_read", 3: "command_verified", 4: "note_edit_undone_exactly"}
# A proof this client never makes on its own (it would be an edit or a move nobody asked for): what the model can do.
PROOF_STEPS = {
    "note_edit_undone_exactly": "a single-note MIDI edit undone by its receipt (midi_add_notes with one note, then "
                                "undo_edit(scope='midi_batch', request_id=...))",
    "w4_edit_undone_exactly": "a MIDI edit of several events undone by its receipt (then undo_edit(scope='midi_batch', "
                              "request_id=...))",
    "automation_preview_passed": "a passed preview of the same automation edit",
    "automation_edit_undone_by_receipt": "a one-point automation edit undone by its receipt",
    "track_rename_undone_exactly": "a track rename undone exactly",
    "arrangement_edit_undone_exactly": "a marker or MIDI part edit undone exactly",
}
# The ones a tool call can earn. The others are steps of the bridge's own trial (no tool call makes them).
EARNED_BY_TOOLS = frozenset({"note_edit_undone_exactly", "w4_edit_undone_exactly"})
SANDBOX_ENV = "CUBASE_MCP_16_SANDBOX"
# Side ladders of the bridge (their own level, on top of the read / write ladders).
SIDES = {
    "mixer_write_level": {"ladder": "inspect_mixer_write_ladder", "report": "inspect_mixer_write_targets",
                          "raise": "set_mixer_write_level", "status": "mixer_write",
                          "approved": "next_mixer_write_level_approved", "what": "mixer write level"},
    "plugin_parameter_level": {"ladder": "inspect_plugin_parameter_ladder",
                               "report": "inspect_plugin_parameter_targets",
                               "raise": "set_plugin_parameter_level", "status": "plugin_parameters",
                               "approved": "next_plugin_parameter_level_approved", "what": "plug-in parameter level"},
    "modulation_write_level": {"ladder": "inspect_modulation_write_targets", "report": "inspect_modulation_write_targets",
                               "raise": "set_modulation_write_level", "status": "modulation_write",
                               "approved": "approval_granted", "what": "modulation write level"},
}
# The existing tools a write stage of the bridge serves, by the operation names its own table lists (never by number).
STAGE_TOOLS = (
    ("inspect_undo_history", ("project_history",)),
    ("execute_16_command AddTrack|Chord", ("cubase_command(AddTrack|Chord)",)),
    ("execute_16_command", ("undo_edit", "transport_control")),
    ("CC rows, batches", ("midi_add_notes", "midi_edit_notes", "midi_transform_notes", "midi_compose(part=...)",
                          "midi_delete_events",
                          "midi_add_controls", "midi_edit_controls")),
    ("apply_16_midi_edit", ("midi_add_notes", "midi_edit_notes", "midi_delete_events")),
    ("set_transport_position", ("transport_control",)),
    ("set_transport_locators", ("transport_control",)),
    ("edit_channel_automation_points", ("automation_edit",)),
    ("ensure_channel_automation_lane", ("automation_edit",)),
    ("rename_track_by_ref", ("track_rename",)),
    ("markers", ("markers_edit", "part_edit(move)", "parts_batch_move", "parts_delete")),
    ("track reorder", ("track_organize(reorder / move_to_folder)",)),
    ("render_in_place", ("audio_export_render",)),
    ("save_project_copy", ("project_save",)),
    ("save_native_project", ("project_save",)),
    ("export", ("audio_export_render",)),
)


CLOSED = "this bridge build does not offer it"
# Operations that the bridge serves without listing them as enabled: the feature that says so.
_OPEN_BY = {"glue_midi_parts": ("project_features", "part_glue_v1"), "create_midi_part": ("project_features", "part_create"), "insert_plugin": ("plugin_lifecycle", "load"),
            "load_instrument": ("plugin_lifecycle", "load")}


def feature(only, family: str, name: str) -> bool:
    found = ((getattr(only, "status", None) or {}).get("read_chain") or {}).get(family)
    return isinstance(found, dict) and found.get(name) is True


def serves(only, op: str | None) -> bool:
    return op in only.enabled or op in _OPEN_BY and feature(only, *_OPEN_BY[op])


def reason_of(only, tool: str) -> tuple[str, str]:
    """(why, what works instead) for a tool that no Cubase 16 route answered. A tool without a row here has a lane route, and
    its lane found the feature closed in this build."""
    if tool not in NO_ROUTE:
        return CLOSED, ""
    op, reason, instead = NO_ROUTE[tool]
    from .host16_lane_routes import _ROUTES
    if serves(only, op):
        reason = CLOSED if tool in _ROUTES else f"the bridge serves {op}, but this client has no Cubase 16 route for it yet"
    elif op:
        reason = f"{op}: {reason}"
    return reason, instead


def lane_tools(status: dict) -> list[str]:
    """The tools whose lane route is open in this build whatever the arguments are."""
    from importlib import import_module
    from types import SimpleNamespace
    from . import host16_lane_routes as routes
    only, out = SimpleNamespace(status=status, enabled=frozenset()), []
    for tool, lanes in routes._ROUTES.items():
        for path, test, _ in lanes:
            try:
                served = getattr(import_module("." + path, __package__.rsplit(".", 1)[0]), test)(only, tool, (), {})
            except Exception:  # noqa: BLE001 - this lane decides by the arguments; the text of a refusal must never fail
                served = False
            if served:
                out.append(tool)
                break
    return out


def edits_text(status: dict) -> str:
    """For the refusal of a tool that has no 16 route: the edits this client sends to a bridge with levels."""
    chain = status.get("read_chain") if isinstance(status.get("read_chain"), dict) else {}
    if (chain.get("write_ladder") or {}).get("compiled") is not True:
        return ""
    names = dict.fromkeys(t for _, tools in STAGE_TOOLS for t in tools)
    names.update((t, None) for side, tools in SIDE_TOOLS.items()
                 if (chain.get(SIDES[side]["status"]) or {}).get("compiled") is True for t in tools)
    if (chain.get(SIDES["mixer_write_level"]["status"]) or {}).get("routing_assign_open") is True:
        names["routing_set"] = None
    names.update(dict.fromkeys(lane_tools(status)))
    return f"Edits this client sends to it (each says so if this build cannot do it yet): {', '.join(names)}."


SIDE_TOOLS = {"mixer_write_level": ("mixer_edit", "mixer_send_edit", "plugin_slot_control(set_power / set_bypass)"),
              "plugin_parameter_level": ("plugin_parameters_set",),
              "modulation_write_level": ("mixer_edit(modulation)",)}

# ------------------------------------------------------------------------------------------------ refusals
# A state the caller read has moved on: the caller's own retry or message, never "not served".
STALE_STATE = re.compile(r"changed_no_setter|changed_since_read|_frame_changed|expected_value")
# Error codes that say "not on this build / host", as opposed to a stale token, an unchanged value or a busy host.
UNSERVED = re.compile(r"not_wired|not_available_on_build|unconfirmed|not_served|not_high_on_16|not_pinned|_on_16\b|"
                      r"unmapped|not_mapped|not_decoded|medium|awaiting_live|links_missing|not_merged|_needs_|"
                      r"blocked_only|unavailable_on_build", re.I)


# Tools without a Cubase 16 route: (the native operation they need or None, the reason, what does the job on 16).
# The reasons are the refusal codes of the merged build (results/r19-integrate2/records/ops/op-status.json).
_AUDIO = ("Audio events are readable on 16 (arrangement_read, audio_event_read); this edit is done by hand there.")
_LOAD = "Power, bypass and parameters of loaded plug-ins do work: plugin_slot_control, plugin_parameters_set."
_PINS = "the bridge has no operation for it on 16 yet (pins_not_verified_for_this_build)"
NO_ROUTE = {
    "tracks_delete": ("remove_project_tracks", "served only when the running bridge reports it as open",
                      "A Chord track this server added: undo_edit(scope='track_creation'). MIDI parts: parts_delete."),
    "part_create": ("create_midi_part", "detached_part_route_not_high_on_16",
                    "Notes go into an existing part (arrangement_read lists them; midi_add_notes part=...)."),
    "part_duplicate": ("create_midi_part", "detached_part_route_not_high_on_16",
                       "Copy the notes into an existing part: midi_read_notes, then midi_add_notes(part=...)."),
    "parts_glue": ("glue_midi_parts", "native_part_glue_not_served_on_16",
                   "Use Cubase's Glue tool on the selected Parts. Copying notes would omit controllers and other events."),
    "audio_event_edit": ("edit_audio_event_geometry", "audio_state_token_not_producible_on_16", _AUDIO),
    "audio_events_delete": ("delete_audio_events", "audio_state_token_not_producible_on_16", _AUDIO),
    "audio_import": ("import_wav_to_track_headless", "import_not_wired_on_16(edit_aggregate_acquisition_merged_but_awaits_its_live_records)", "Drag the file into the project by hand."),
    "plugin_load": ("insert_plugin", "plugin_load_links_missing",
                    "Load it by hand, then use it from here. " + _LOAD),
    "plugin_remove": ("clear_insert_plugin", "plugin_clear_links_missing",
                      "Switch it off instead: plugin_slot_control(action='set_power', power=false) or set_bypass."),
    "instrument_preset_load": ("load_instrument", "instrument_load_links_missing", _LOAD),
    "track_preset": ("load_instrument", "instrument_load_links_missing",
                     "Searching and previewing preset files does work: track_preset(action='search')."),
    "synth_patch": ("set_instrument_parameter", "instrument_slot_node_not_mapped",
                    "Jobs on patch files do work: give source and output, no track. " + _LOAD),
    "kontakt_rack": ("drop_file_on_plugin_editor", "needs_a_bridge_with_the_write_ladder", _LOAD),
    "project_select": ("set_project_track_selection", "served only when the running bridge reports it as open",
                       "Tools take track and part IDs or names; no selection is needed for them."),
    "sidechain_connect": (None, _PINS, "A send level or volume automation can duck instead: "
                                                      "mixer_send_edit, automation_edit."),
    "channel_strip_read": (None, _PINS, "mixer_read and plugins_read_slots do work."),
    "channel_strip_edit": (None, _PINS, "mixer_edit and plugin_parameters_set do work."),
    "midi_set_event_channels": (None, "the 16 MIDI edit has no channel member for existing events",
                                "Delete the notes and add them with the channel: midi_delete_events, midi_add_notes."),
    "midi_read_lanes": (None, _PINS, "CC data: midi_read_controls."),
    "midi_add_lane_points": (None, _PINS, "CC data: midi_add_controls."),
    "midi_edit_lane_points": (None, _PINS, "CC data: midi_edit_controls."),
    "note_expression_read": (None, _PINS, "Notes and CC data: midi_read_notes, midi_read_controls."),
    "note_expression_edit": ("apply_16_note_expression_values", CLOSED,
                                     "Edit the note in Cubase’s Note Expression Editor. Read the result with "
                                     "note_expression_read(scope='editor_selection', detail=true) or pass part with optional note_ids."),
    "midi_routing_set": (None, _PINS, "Set it by hand in the track's Inspector."),
    "midi_file_io": ("import_midi_file_headless", "midi_file_import_and_export_are_closed_in_this_bridge_build",
                     "Notes can be read and written part by part: midi_read_notes, midi_add_notes(part=...)."),
    "project_view_range": (None, _PINS, "It changes the view only; no edit needs it."),
}


# What still works next to a refusal the bridge names, where its own words do not say it.
HINTS = (
    (re.compile(r"not_yet_opened_on_this_build"), "Do this step by hand in Cubase 16."),
    (re.compile(r"folder_rename_unconfirmed"), "Rename the folder or Stack by hand in Cubase 16."),
    (re.compile(r"needs_the_host_delete_command"), "Delete the folder or Stack by hand in Cubase 16."),
    (re.compile(r"detached_automation_point"), "Existing points can still be changed, moved, shaped and deleted "
                                               "(automation_edit edit_point / edit_points / offset_points / set_curve / "
                                               "delete_points); only new points are refused."),
    (re.compile(r"plugin_lane_create"), "Show the parameter's lane once in Cubase (the track's automation lane list); "
                                        "automation_edit then works on it."),
)


def brief(text: str, room: int = 150) -> str:
    """The bridge's named reason without the reverse-engineering detail it may carry in parentheses."""
    if len(text) <= room:
        return text
    head = text.partition("(")[0].rstrip(" :;,")
    return head if 0 < len(head) <= room else text[:room].rsplit(" ", 1)[0] + " ..."


def hint_of(cause: str) -> str:
    return next((text for rx, text in HINTS if rx.search(cause)), "")


def replay_forbidden(row) -> bool:
    return isinstance(row, dict) and (row.get("do_not_replay") is True or any(
        row.get(k) is False for k in ("automatic_retry_allowed", "retry_automatically", "retry_allowed")))


def need_of(reply) -> tuple[str, int] | None:
    """(ladder, level) when this reply says only 'raise me first', else None. A reply that also names a reason why the
    level can never be raised on this build carries the level under `also`, not `error`: that is a refusal."""
    if (not isinstance(reply, dict) or reply.get("ok") is True or executed(reply)
            or reply.get("session_changed") is True
            or replay_forbidden(reply)):
        return None
    m = NEED.search(str(reply.get("error") or ""))
    return (m[1], int(m[2])) if m else None


def partial_effect(reply: dict) -> bool:
    # Failed factory/selection requests on older builds did not always say result_unknown.
    # Do not downgrade a definite ordinary refusal or reinterpret a successful operation.
    if reply.get("ok") is not False or reply.get("submitted") is not False:
        return False
    from .prewrite_refusals import partial_effect_possible
    return partial_effect_possible(reply)


def executed(reply: dict) -> bool:
    if partial_effect(reply):
        return True
    # "level required" is retryable only before a submission. A pending or unknown
    # result, including a late failure in the native receipt, must not be replayed.
    return ("executed" in reply and reply["executed"] in (None, "unknown")
        or any(reply.get(k) is True for k in (
        "executed", "submitted", "mutation_submitted", "write_attempted", "Submit_called", "submit_called",
        "changed", "setter_called", "result_unknown", "effect_verified", "history_command_called",
        "receipt_released", "restored", "rolled_back", "host_notification_attempted",
        "state_unknown", "rollback_submitted", "write_started", "do_not_replay", "file_published",
        "setter_attempted", "processor_update_attempted", "writes_performed", "applied_pending",
        "edit_undo_executed", "native_undo_called", "native_redo_called", "effect_observed", "native_command_queued",
        "execution_unknown", "submitted_result_unknown", "unconfirmed", "project_touched"))
        or bool(reply.get("submit_count")) or bool(reply.get("setter_calls"))
        or bool(reply.get("receipt")) or bool(reply.get("pending_receipt"))
        or reply.get("failed_batch_outcome") in ("unknown", "applied", "applied_pending")
        or reply.get("outcome") in ("unknown", "result_unknown", "applied_pending",
                                    "submitted_incomplete", "submitted_pending_independent_read")
        or reply.get("status") in ("unknown", "applied", "applied_pending", "unconfirmed", "queued"))


MOVE_REFUSED = "known_track_subtrees_and_valid_insertion_point_required"


def cause_of(reply: dict) -> str | None:
    """The bridge's own reason when a reply is a named refusal of something this build / host does not serve."""
    if not isinstance(reply, dict) or reply.get("ok") is True or executed(reply):
        return None
    error, reason = str(reply.get("error") or ""), reply.get("reason")
    if error in ("operation_not_wired_on_16", "not_wired_on_16", "not_available_on_build",
                 "command_not_in_write_whitelist"):
        return f"{error}: {reason}" if isinstance(reason, str) and reason else error
    if STALE_STATE.search(error):
        return None
    if reply.get("live_observation_that_resolves_it") or reply.get("also") or UNSERVED.search(error):
        if error == MOVE_REFUSED and isinstance(reply.get("why"), str) and reply["why"]:
            return reply["why"]         # the code is the same for every refused move, why names the rule
        return error or "refused by the bridge"
    return None


def resolver_of(reply: dict) -> str | None:
    text = reply.get("live_observation_that_resolves_it")
    if isinstance(text, str) and text.startswith("the live step named in why"):
        return None                     # why itself is in the text
    return text if isinstance(text, str) and text else None


# ------------------------------------------------------------------------------------------------ capabilities
# 15 operation names the 16 session answers (natively with the 15 grammar, or translated by core/host16_session.py).
# The facades ask project.supports(<name>) before they use a route; a name here is a route that exists on 16. What
# the bridge build does not serve is answered by the bridge itself, by name.
NATIVE_15_GRAMMAR = frozenset({
    # reads
    "inspect_native_project_activation", "inspect_project_track_tree", "read_midi_parts", "inspect_time_grid",
    "inspect_tempo_map", "inspect_project_track_row_selection", "inspect_marker_tracks", "inspect_mixer_channel_state",
    "inspect_mixer_scopes", "inspect_project_track_mixer_identity", "inspect_channel_automation_lane",
    "inspect_native_transport_positions", "inspect_insert_slot_controls", "inspect_mixer_routing_destinations",
    "inspect_transport_playback", "inspect_audio_events_all",
    # automation
    "preview_channel_automation_points", "edit_channel_automation_points", "undo_channel_automation_points",
    "redo_channel_automation_points", "retain_channel_automation_points", "reconcile_channel_automation_points",
    "edit_channel_automation_curve", "undo_channel_automation_curve", "retain_channel_automation_curve",
    "reconcile_channel_automation_curve", "ensure_channel_automation_lane", "undo_channel_automation_lane",
    "retain_channel_automation_lane", "reconcile_channel_automation_lane",
    # tracks and arrangement
    "preview_create_midi_part", "create_midi_part", "control_created_midi_part", "inspect_created_midi_part_receipt",
    "rename_track_by_ref", "retain_track_rename_by_ref", "undo_track_rename_by_ref", "create_marker", "edit_marker",
    "delete_marker", "retain_marker_edit", "undo_marker_edit", "preview_delete_midi_parts", "delete_midi_parts",
    "control_deleted_midi_parts", "move_midi_parts_by_delta", "edit_midi_part_geometry", "retain_midi_part_geometry",
    "undo_midi_part_geometry", "size_midi_parts_moves_contents", "stretch_midi_part_content",
    "retain_midi_part_stretch_content", "undo_midi_part_stretch_content", "slip_midi_parts_by_delta", "retain_midi_part_slip_delta",
    "undo_midi_part_slip_delta",
    "split_midi_part", "retain_midi_part_split", "undo_midi_part_split", "reconcile_midi_part_split",
    "set_project_midi_part_selection", "inspect_project_selected_objects", "import_midi_file_headless",
    "retain_midi_file_import", "undo_midi_file_import", "reconcile_midi_file_import", "reorder_project_tracks", "move_tracks_to_folder", "retain_project_track_move",
    "undo_project_track_move", "set_transport_locators",
    # mixer and plug-ins
    "set_plugin_parameter", "set_mixer_field_raw", "set_mixer_solo_transition", "set_mixer_volume_db",
    "set_insert_slot_bypass", "set_insert_slot_power", "set_channel_parameter", "undo_mixconsole_step",
    "redo_mixconsole_step", "inspect_mixconsole_history",
    # transport and project
    "set_transport_position", "transport_stop", "transport_return_to_zero", "transport_play", "set_transport_playback",
    "transport_phrase_begin", "start_headless_audio_export", "poll_headless_audio_export",
    "cancel_headless_audio_export", "inspect_headless_audio_export_signal_path", "start_render_in_place",
    "undo_render_in_place", "retain_render_in_place", "reconcile_render_in_place", "save_project_copy", "save_native_project",
})
# Wire extensions of those operations the 16 bridge takes too.
EXTENSIONS_16 = frozenset({"plugin_target_identity_v1"})


def native_documents(features) -> bool:
    """The original native document protocol, independent of the reply stamp."""
    return isinstance(features, dict) and all(features.get(k) is True for k in (
        "native_documents_v1", "open_compare_v1", "open_origin_v1", "close_snapshot_v1", "drawn_close_id_v1"))


def close_parent_only(project, only) -> bool:
    """Only a native document Close may have pinned this directory for W5 alone."""
    if (not isinstance(project, dict) or project.get("smf_file_scope") != "document_parent"
            or project.get("w5_document_parent_v1") is not True or not isinstance(project.get("sandbox_root"), str)
            or not project["sandbox_root"] or sandbox_path() is not None):
        return False
    status = getattr(only, "status", None)
    chain = status.get("read_chain") if isinstance(status, dict) else None
    return isinstance(chain, dict) and native_documents(chain.get("project_features"))


def sandbox_path() -> str | None:
    """The one folder the operator lets the bridge write files into (save copies, exports, renders)."""
    import os
    return os.environ.get(SANDBOX_ENV, "").strip() or None
