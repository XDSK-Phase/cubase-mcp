"""Native refusals that the bridge returns before it changes anything in Cubase.

`prewrite_refusals.json` lists, per bridge operation, the error codes that the native handler emits ahead of its
first state-changing call (each with the exact native source line, built by tools/build_prewrite_refusals.py).
A reply may also attest zero submissions. Explicit conflicting evidence overrides both proofs.

`MailboxSession.call` uses `refusal_for` to turn such a reply into `PreWriteRefusal` — a plain tool error that says
nothing was written and what to do instead — when it is the first write of an MCP tool call. Adapters that branch
on particular refusal codes keep the raw reply (`ADAPTER_HANDLED`, `RAW_OPERATIONS`).
"""
from __future__ import annotations

from contextlib import contextmanager
from contextvars import ContextVar
from functools import lru_cache
import json
import math
import re
from pathlib import Path
from typing import Any, Iterator

REGISTRY_PATH = Path(__file__).with_name("prewrite_refusals.json")

# Zero-effect answers that adapters report as "no change", never as errors.
ZERO_EFFECT_CODES = frozenset({"no_change_requested"})

# (operation -> codes) whose raw reply an adapter needs: it retries, falls back or words a better message itself.
ADAPTER_HANDLED: dict[str, frozenset[str]] = {
    "set_transport_playback": frozenset({"transport_precondition_changed",
                                         "transport_active_project_unavailable_or_changed"}),
    # audio_event_ops.explain_audio_edit_refusal words the volume-model refusals (deploy 33: fades are copied natively).
    "duplicate_audio_event": frozenset({"source_audio_duplicate_requires_exact_owned_empty_volume_curve_model", "source_audio_duplicate_volume_curve_owner_unverified"}),
    "split_audio_event": frozenset({"source_audio_split_requires_exact_owned_empty_volume_curve_model", "source_audio_split_volume_curve_owner_unverified"}),
    # d58py: audio_event_ops._extend_audio_event clamps to the reply's extend.max_end_seconds / min_start_seconds.
    "edit_audio_event_geometry": frozenset({"Audio_extend_beyond_clip_bounds"}),
    # track_ops.remove_project_tracks re-previews once on this code.
    "remove_project_tracks": frozenset({"removal_preview_conflict_repreview_required"}),
    # plugin_ops._PARAMETER_NOT_WRITTEN already raises a tailored message (deploy 33: duplicate track names allowed).
    "set_instrument_parameter": frozenset({"instrument_parameter_identity_or_value_unverified"}),
    # Deploy 28 (blind r36c): facade.audio_import converts the WAV to the project rate / 24-bit PCM and imports that copy.
    "import_wav_to_track_headless": frozenset({
        "WAV_sample_rate_differs_from_active_project_and_conversion_not_supported",
        "headless_WAV_sample_conversion_not_supported",
    }),
}

# Operations whose adapter (or the facade) owns every refusal reply.
RAW_OPERATIONS = frozenset({
    # tempo_ops.tempo_refusal_message words every attested tempo refusal.
    "set_tempo", "set_fixed_tempo", "edit_tempo_node", "add_tempo_node", "delete_tempo_node",
    # project lifecycle: the facade cleans up staged files / reports not_submitted on BridgeError outcomes.
    "open_native_project", "activate_native_project", "save_native_project", "save_project_copy",
})
# Settlement of an earlier write (retain/undo/reconcile...) is never the "first write" this module is about.
_SETTLE_PREFIXES = ("retain_", "undo_", "reconcile_", "release_", "acknowledge_", "control_", "redo_")

_GENERIC_HINT = "Re-read the current state (project_overview, or the tool's read action) and adjust the request."


@lru_cache(maxsize=1)
def load_registry() -> dict[str, dict[str, dict[str, str]]]:
    """{operation: {code: {"source": "file:line", "hint": str}}} from prewrite_refusals.json."""
    document = json.loads(REGISTRY_PATH.read_text(encoding="utf-8"))
    operations = document.get("operations") if isinstance(document, dict) else None
    if not isinstance(operations, dict):
        raise ValueError("prewrite_refusals.json has no 'operations' table.")
    for op, codes in operations.items():
        if not isinstance(codes, dict) or not all(
                isinstance(row, dict) and isinstance(row.get("source"), str) and isinstance(row.get("hint"), str)
                for row in codes.values()):
            raise ValueError(f"prewrite_refusals.json entry {op!r} is malformed.")
    return operations


def operation_of(command: str) -> str:
    return command.partition(":")[0]


def partial_effect_possible(reply: dict) -> bool:
    """Older bridges can report zero aggregate submissions after a factory or selection call."""
    return (reply.get("error") == "factory_not_side_effect_free_or_project_changed"
            or (reply.get("error") == "factory_object_interfaces_unavailable"
                and reply.get("detail") == "created_object_class_differs_from_the_kind")
            or any(reply.get(k, False) is not False for k in ("created", "project_touched", "executed"))
            or bool(reply.get("pending_receipt"))
            or (reply.get("host_fault") is not None and reply.get("host_fault") is not False)
            or any(reply.get(k) is True for k in ("submit_called", "Submit_called", "changed",
                                                   "history_ownership", "native_history_owned", "transaction_outcome_unknown"))
            or type(reply.get("selection_mutation_calls", 0)) is not int
            or reply.get("selection_mutation_calls", 0) != 0)


def _conflicts_with_refusal(reply: dict, *, check_items=True) -> bool:
    # Read calls, detached staging, an earlier pending_request_id and the words "no automatic
    # retry" alone say nothing about a write. A confirmed zero requires the current effect to agree.
    if check_items and isinstance(reply.get("items"), list):
        # A transaction or an apply_to_set exchanges one flat row per invocation. Successful reads
        # and clean preflight refusals can coexist. A failed outer envelope cannot erase a setter.
        for row in reply["items"]:
            if isinstance(row, dict) and (_holds_receipt(row) or _conflicts_with_refusal(row, check_items=False)):
                return True
    return (partial_effect_possible(reply)
            or any(reply.get(k, False) is not False for k in (
                "submitted", "mutation_submitted", "write_attempted", "effect_verified", "state_unknown",
                "result_unknown", "submitted_result_unknown", "execution_unknown", "do_not_replay",
                "native_undo_called", "history_command_called", "setter_called", "receipt_pending",
                "execution_attempted", "setter_attempted", "unowned_submission", "unconfirmed"))
            or any(type(reply.get(k, 0)) is not int or reply.get(k, 0) != 0
                   for k in ("submit_count", "setter_calls", "writes_performed", "native_submit_count"))
            or any(reply.get(k) in ("unknown", "result_unknown", "submitted_incomplete", "applied",
                                    "applied_pending", "queued", "unconfirmed")
                   for k in ("outcome", "status", "failed_batch_outcome")))


def attests_not_submitted(reply: dict) -> bool:
    """Explicit zero submissions, without another effect, an unknown outcome or a held receipt."""
    return (isinstance(reply, dict) and reply.get("ok") is False and reply.get("submitted") is False
            and reply.get("submit_count") == 0 and not _holds_receipt(reply) and not _conflicts_with_refusal(reply))


def _holds_receipt(reply: dict) -> bool:
    for key in ("receipt_id", "receipt"):
        value = reply.get(key)
        if (type(value) is int and value > 0) or (isinstance(value, str) and value.strip("0")):
            return True
    return reply.get("receipt_preserved") is True or reply.get("failed_effect_undo_restored_before") is True


NOT_AVAILABLE = "not_available_on_build"


def _not_available(reply: dict) -> bool:
    """R1-C1: the bridge's dispatch-level refusal for an op not enabled on this host build (R1-A §5.2)."""
    return reply.get("ok") is False and reply.get("error") == NOT_AVAILABLE and reply.get("write_attempted") is not True


def _selector_preflight(operation: str, code) -> bool:
    return (operation in ("insert_plugin", "load_instrument", "clear_scoped_plugin_slot", "undo_scoped_plugin_load")
            and code == "plugin_selection_service_not_observed_on_16")


def is_prewrite_refusal(operation: str, reply: dict) -> bool:
    """True when this ok=false reply proves nothing was written: registry code for the op, or self-attested."""
    if (not isinstance(reply, dict) or reply.get("ok") is not False
            or _holds_receipt(reply) or _conflicts_with_refusal(reply)):
        return False
    if _not_available(reply):
        return True
    code = reply.get("error")
    if operation == "edit_channel_automation_points" and code == "channel_automation_invalid_exact_scope_or_point_edit":
        # 16 parseEdits -> autoError, before obtaining a project. Publishing the RPC isn't an edit.
        from .host16_contract import executed, replay_forbidden
        return (reply.get("mutation_submitted") is False and type(reply.get("host_calls_this_request")) is int
                and reply["host_calls_this_request"] == 0 and isinstance(reply.get("detail"), str)
                and bool(reply["detail"]) and not any(reply.get(k) for k in ("pending_batch", "edited",
                    "applied_pending", "receipt_pending", "deferred", "previous_mutation_request_id",
                    "mutation_request_id", "settle_required", "state_unknown"))
                and all(k not in reply or reply[k] == "not_submitted" for k in ("outcome", "status", "state"))
                and not executed(reply) and not replay_forbidden(reply))
    if _selector_preflight(operation, code):
        # host16_plugin_select::change rejects before the first selector call. Publication to the
        # mailbox alone is not a prior mutation. Preserve every real earlier write and ambiguous result.
        from .host16_contract import executed, replay_forbidden
        return (all(reply.get(k) is False for k in ("mutation_submitted", "executed",
                    "effect_verified", "result_unknown", "project_touched"))
                and all(type(reply.get(k)) is int and reply[k] == 0
                        for k in ("setter_calls", "host_calls_this_request"))
                and not any(reply.get(k) for k in ("pending_batch", "edited", "applied_pending", "receipt_pending",
                        "deferred", "previous_mutation_request_id", "mutation_request_id", "settle_required"))
                and all(k not in reply or reply[k] == "not_submitted" for k in ("outcome", "status", "state"))
                and not executed(reply) and not replay_forbidden(reply))
    if operation == "set_transport_playback" and code in ("transport_precondition_changed",
                                                         "transport_active_project_unavailable_or_changed"):
        # transport_quick refuses at dispatch before invoking the command. This
        # native result uses accepted=false instead of a submission count.
        return (reply.get("submitted") is False and reply.get("accepted") is False
                and reply.get("submit_count",0) == 0 and not reply.get("result_unknown")
                and not reply.get("effect_verified") and not reply.get("receipt_pending")
                and not reply.get("write_attempted") and reply.get("outcome") != "unknown")
    if isinstance(code, str) and code in ZERO_EFFECT_CODES:
        return True
    return (isinstance(code, str) and code in load_registry().get(operation, {})) or attests_not_submitted(reply)


# Wording only. Never qualify a refusal from this table: the bridge must already
# have attested zero submissions or match the historical source registry.
_COLOR_HINTS = {
    "qualified_attached_track_and_existing_palette_choice_required":
        "This older bridge combines track type, history and palette errors. It may not recognize FX or "
        "Group tracks. A new ID will not change that. Use a bridge with mixer track colors.",
    "track_color_track_directory_unavailable": "The current track list could not be read.",
    "track_color_track_ref_not_found": "The track was removed or moved to another project. Resolve the track again.",
    "track_color_target_class_unverified": "This bridge cannot verify this track type for color edits. Use Cubase directly.",
    "track_color_event_identity_changed": "The original track identity changed. Check the current target.",
    "track_color_collection_unverified": "The target's color collection could not be identified.",
    "track_color_palette_unavailable": "The current project palette is unavailable.",
    "track_color_palette_index_out_of_range": "Use a listed index from track_organize(action='read_palette').",
    "track_color_history_scope_unverified": "The active project history could not be identified.",
    "track_color_palette_changed_before_submit": "The palette changed. Check the color index in the current palette.",
    "track_color_state_changed_before_submit": "Track state changed during the edit. Inspect the target first.",
    "idle_project_history_required": "Another project edit is in progress. Leave it intact.",
}


def refusal_for(operation: str, reply: dict) -> tuple[str, str] | None:
    """(code, hint) when the reply should surface as PreWriteRefusal; None to hand the raw reply to the adapter."""
    if (isinstance(reply, dict) and _not_available(reply)
            and not _holds_receipt(reply) and not _conflicts_with_refusal(reply)):
        from .host_caps import not_available_text
        return NOT_AVAILABLE, not_available_text(reply)
    if operation in RAW_OPERATIONS or operation.startswith(_SETTLE_PREFIXES):
        return None
    if not is_prewrite_refusal(operation, reply):
        return None
    code = reply.get("error") if isinstance(reply.get("error"), str) and reply.get("error") else "refused"
    if operation == "edit_channel_automation_points" and code == "channel_automation_invalid_exact_scope_or_point_edit":
        return None  # expose native parse detail to the lane adapter
    if _selector_preflight(operation, code):
        return None  # the 16 adapter reports the specific unavailable operation and alternative
    if code in ZERO_EFFECT_CODES or code in ADAPTER_HANDLED.get(operation, ()):
        return None
    if code in ("pending_mutation_before_split", "pending_mutation_before_track_color"):
        kind = reply.get("blocked_by_kind")
        rid = str(reply.get("blocked_by_request_id", ""))
        detail = f" ({kind})" if isinstance(kind, str) and kind.isascii() and kind.isidentifier() else ""
        if rid.isascii() and rid.isdecimal() and 0 < len(rid) <= 20:
            return code, f"An earlier operation{detail} is still pending. Inspect project_history(request_id='{rid}') first."
        return code, f"An earlier operation{detail} is still pending. Check the outstanding receipt first."
    if code in ("split_host_busy", "native_mailbox_thread_and_resolved_pending_mutations_required",
                "canonical_track_color_request_and_idle_host_required"):
        return code, "Check the pending edits and the Cubase window. The host may still be busy."
    if operation == "replace_audio_clip":
        if code == "conflicting_shared_child_replacements":
            return code, "Both Audio Parts share this event. Name it once or use the same WAV for each linked occurrence."
        if code == "conflicting_shared_clip_replacements":
            return code, "Use one WAV per original Pool clip, or scope='events' for separate events with different WAVs."
        if code == "conflicting_audio_event_replacements":
            return code, "The same event ID was assigned different WAVs. Supply one WAV per event ID."
    if operation == "set_project_track_color" and code in _COLOR_HINTS:
        return code, _COLOR_HINTS[code]
    row = load_registry().get(operation, {}).get(code)
    if row is not None:
        return code, row["hint"]
    # Self-attested refusal not (yet) in the registry: reuse the op's hint when one exists.
    hints = [entry["hint"] for entry in load_registry().get(operation, {}).values()]
    return code, (hints[0] if hints and len(set(hints)) == 1 else _GENERIC_HINT)


class PreWriteRefusal(ValueError):
    """Cubase refused a write before changing anything. Surfaces as a normal (non-retryable-as-is) tool error."""

    def __init__(self, operation: str, code: str, hint: str, request_id: int | None, reply: dict[str, Any]):
        self.operation, self.code, self.hint, self.request_id, self.reply = operation, code, hint, request_id, reply
        request = f" (request {request_id})" if request_id is not None else ""
        if (operation in ("move_tracks_to_folder", "reorder_project_tracks")
                and "write_level_name" in reply and "host_verified_on_build" in reply
                and isinstance(reply.get("why"), str) and reply["why"]):
            code = f"{code}: {reply['why']}"        # Cubase 16: which rule of the move it was
        super().__init__(
            f"Nothing was written: Cubase refused {operation}{request} before changing anything ({code}). {hint}")


class _ToolWrites(list):
    """Potential effects only. A refused exchange still guards retries."""
    refused_more = None     # members of the last clean refusal that the model needs
    refused_native = None
    step_wait = None    # {"ms", "still_open"}: requests of this call that waited for Cubase's open modulation step

    def note_step_wait(self, command, reply):
        """still_open: True, False, or None when the bridge could not read it. "shares": what a change made meanwhile may have touched."""
        from .host16_contract import executed
        past = self.step_wait or {"ms": 0, "still_open": False, "shares": None}
        now = reply.get("modulation_step_still_open")
        now = now if type(now) is bool else None
        shares = past["shares"]
        if now is not False and executed(reply):
            shares = "undo" if command.startswith(("undo_mixconsole_step", "redo_mixconsole_step")) else shares or "edit"
        self.step_wait = {"ms": past["ms"] + reply["modulation_step_wait_ms"], "shares": shares,
                          "still_open": True if True in (now, past["still_open"]) else None if None in (now, past["still_open"]) else False}

    def step_wait_note(self):
        """Nothing when no change was made while a step was, or may have been, open."""
        if not self.step_wait or not (shares := self.step_wait["shares"]):
            return None
        return ("A modulation change was still open in Cubase" if self.step_wait["still_open"] else
                "Whether a modulation change was still open in Cubase could not be read") + (
                ", so this may have taken an earlier step. See step." if shares == "undo" else ". This edit may share its Undo step.")


def was_published(writes):
    return bool(writes or getattr(writes, "refused_native", None))


# host_minimal_service.inc request header + host16_write.inc refuseWrite.
# A new payload (e.g. a partial edit, a nested receipt or an unknown result)
# is not this terminal zero-call envelope. Never infer this from the error name.
_REFUSAL16_KEYS = frozenset("""
    id pid thread protocol trial publish_retries publish_retries_of
    modulation_step_wait_ms modulation_step_still_open
    ok error executed submitted host_calls_this_request project_touched
    write_level write_level_name host_verified_on_build stopped_at stop_reason
    live_observation_that_resolves_it recording
""".split())       # recording: host16_reply_members.inc sayRecording, on every write reply while a take runs. It says nothing about the write


# host16_automation_write.inc autoError / laneLevel pre-call shape.
# Never accept cleanup fields, a pending receipt, or a second (possibly
# contradictory) submitted/executed vocabulary in this envelope.
_W8_REFUSAL_KEYS = (_REFUSAL16_KEYS - {"executed", "submitted"}) | {
    "mutation_submitted", "detail", "also"}


# host16_mixer_write.inc mrefuse and mbusy, with what the layer filters add. Derived from the set above, so a new header word counts here too.
_MIXER_REFUSAL_KEYS = (_REFUSAL16_KEYS - {"stopped_at", "stop_reason"}) | frozenset("""
    mutation_submitted setter_calls effect_verified result_unknown mixer_write_level mixer_write_level_name
    why slot field stale gate menu_preparation_called busy_reason counted_as_failure retry yielded_to_user
    how attempted automatic_retry_or_compensation latched
    live_send_slot_count live_insert_slot_count current_raw current_automation_write_raw current_frame track_id
    registry_check strip_menu_check present_uid project_untouched_by_this_request existing_insert_kept rack_observation slot_reads_as
    pending_request_id pending_track_id native_Solo_transition_verified
""".split())       # last three rows, each emitter read: host16_mixer_write.inc performWrite before the setter, and its Solo
#   preflight; host16_plugin_select.inc open(), blocked(), the checks of change() before SetFx, and acknowledge(), which calls nothing
_COUNT = lambda v: type(v) is int and v >= 0
_NUMBER = lambda v: type(v) in (int, float) and math.isfinite(v)
_TEXT = lambda v: isinstance(v, str)
# host16_read_chain.inc emitGateLog: texts and numbers about the entry that did not match. A flag, or a word about a call, is something else.
_GATE = lambda v: isinstance(v, dict) and all(
    isinstance(k, str) and (_TEXT(x) or _NUMBER(x) or
       (x is None and k in ("first_failing_entry", "why", "object", "object_class", "object_address_class")))
    and not re.search("call|submit|execut|attempt|writ|wrot|touch|unknown|pending", k, re.I)
    for k, x in v.items())
# What such a member must look like, wherever it stands. Another type is another reply than the one that was read in the source: no proof.
_MEMBER_TYPES = {"recording": lambda v: type(v) is bool, "mixer_write_level": _COUNT, "slot": _COUNT, "busy_reason": _TEXT, "gate": _GATE, "host_result_meaning": _TEXT,
                 "live_send_slot_count": _COUNT, "live_insert_slot_count": _COUNT, "current_raw": _NUMBER,
                 "current_automation_write_raw": lambda v: v is None or _NUMBER(v),
                 "current_frame": lambda v: _TEXT(v) and re.fullmatch("[0-9a-f]{16}", v) is not None,
                 "track_id": lambda v: _TEXT(v) and re.fullmatch("[0-9a-f]+-[0-9]+", v) is not None, "registry_check": _TEXT,
                 "strip_menu_check": _TEXT, "present_uid": _TEXT, "project_untouched_by_this_request": lambda v: v is True,
                 "existing_insert_kept": lambda v: v is True, "rack_observation": lambda v: isinstance(v, dict), "slot_reads_as": _TEXT,
                 "pending_request_id": lambda v: _COUNT(v) and v > 0, "pending_track_id": _TEXT, "native_Solo_transition_verified": lambda v: v is False}


def _settles_nothing(writes, op):
    """A refused settlement sent nothing, but the earlier write it was meant for is no clearer than before."""
    if op.startswith(("acknowledge_", "reconcile_", "retain_")):
        writes.refused_more = {**(writes.refused_more or {}), "earlier_write_settled": False,
                               "earlier_write_note": "Only this request was refused. It settled nothing: an earlier write that was still open stays open."}


def _typed(reply):
    return all(k not in reply or ok(reply[k]) for k, ok in _MEMBER_TYPES.items())


def _mixer_refusal16(writes, pin, command, request_id, reply):
    """True for a refusal before the first setter call. None (never False) leaves everything else as it was."""
    op = command.partition(":")[0]
    zero = lambda *names: all(type(reply.get(k)) is int and reply[k] == 0 for k in names)
    no = lambda *names: all(reply.get(k) is False for k in names)
    # Two envelopes state it: the refusals before the call, and a fault caught before the setter (attempted=false).
    refused = no("mutation_submitted", "executed", "project_touched") and zero("setter_calls")
    faulted = no("mutation_submitted", "attempted", "submitted", "result_unknown")
    if (not isinstance(writes, _ToolWrites) or "mixer_write_level" not in reply
            or reply.get("ok") is not False or not reply.keys() <= _MIXER_REFUSAL_KEYS
            or not (refused or faulted) or not zero("host_calls_this_request")
            or any(reply.get(k, False) is not False for k in ("executed", "submitted", "attempted", "project_touched", "effect_verified",
                                                              "host_verified_on_build", "result_unknown", "menu_preparation_called"))
            or type(reply.get("setter_calls", 0)) is not int or reply.get("setter_calls", 0) != 0
            or not isinstance(reply.get("error"), str) or not reply["error"].strip()
            or any(k in reply and not isinstance(reply[k], str) for k in ("why", "field", "how"))
            or any(type(reply.get(k, False)) is not bool for k in ("stale", "latched"))
            or is_prewrite_refusal(op, reply)):      # already worded by its own table
        return None
    return _refused16(writes, pin, op, request_id, reply)


# host16_modulators.inc: the refusals of the routing writes (opRefusedWrite: request; opRoutingWrite: refuse, writeBusy, the two answers after
# Cubase's own check, a call that was not made). The check counts as a host call and changes nothing. Older builds print no submit_count.
_MODULATION_REFUSAL_KEYS = (_REFUSAL16_KEYS - {"stopped_at", "stop_reason"}) | frozenset("""
    outcome host_result host_result_meaning routings_token modulation_write_level writes_performed automatic_retry submit_count
    busy_reason counted_as_failure retry yielded_to_user modal_windows
""".split())
_CHANGED_SINCE_READ = frozenset("""
    connection_changed_since_the_read target_was_replaced_since_the_read modulator_was_replaced_or_the_project_changed_since_the_read
    project_changed_during_modulation_add the_stack_or_its_filters_changed_before_the_call stack_filters_changed_during_read
""".split())


# host16_read_chain.inc emitBusy (a write that meets a busy host in its own read), host16_write.inc wbusy, host16_plugin_param.inc:486.
_DEFERRAL_KEYS = (_REFUSAL16_KEYS - {"stopped_at", "stop_reason", "live_observation_that_resolves_it"}) | frozenset("""
    busy_reason counted_as_failure retry yielded_to_user host_calls read_only modal_windows next write_attempted
    plugin_parameter_level plugin_parameter_level_name
""".split())


def _zero(reply, key):
    return type(reply.get(key)) is int and reply[key] == 0


def _stated_refusal16(writes, pin, command, request_id, reply):
    """True only when members of the reply state that nothing was sent. A missing member proves nothing."""
    op = command.partition(":")[0]
    if (not isinstance(writes, _ToolWrites) or reply.get("ok") is not False or not isinstance(reply.get("error"), str)
            or any(reply.get(k, False) is not False for k in ("executed", "submitted", "project_touched", "host_verified_on_build",
                                                              "write_attempted"))):
        return None
    unsent = reply.get("executed") is False and reply.get("submitted") is False
    if op.endswith("_modulation_routing") or op == "set_modulation_routing_active":
        if (unsent and _zero(reply, "writes_performed") and ("submit_count" not in reply or _zero(reply, "submit_count"))
                and reply.get("automatic_retry", False) is False and reply.get("counted_as_failure", False) is False and reply["error"].strip() and reply.keys() <= _MODULATION_REFUSAL_KEYS
                and reply.get("outcome", "not_submitted") in ("refused_by_cubase", "not_submitted")
                and type(reply.get("host_calls_this_request")) is int and reply["host_calls_this_request"] >= 0):
            return _refused16(writes, pin, op, request_id, reply)
    if is_prewrite_refusal(op, reply):      # already worded by its own table
        return None
    # transaction: and apply_to_set: need no exception here. A busy host is answered before their first item;
    # once an item ran, the reply has "items" (bridge-transaction.inc:1458, 1571), and that is not in the closed list.
    if (reply["error"] == "host_busy" and reply.keys() <= _DEFERRAL_KEYS
            and (reply.get("counted_as_failure") is False
                 and (reply.get("read_only") is True and _zero(reply, "host_calls") or unsent and _zero(reply, "host_calls_this_request"))
                 or reply.get("write_attempted") is False and _zero(reply, "host_calls_this_request"))
            and all(k not in reply or _zero(reply, k) for k in ("host_calls", "host_calls_this_request"))):
        return _refused16(writes, pin, op, request_id, reply)
    return None


# One row per emitter that was read in the source: (operations, members the reply must have with exactly this value, further members it may have,
# error codes or None for all). A member outside the row, or a missing one, leaves the older rule in force.
_HEAD16 = frozenset("""
    id pid thread protocol trial publish_retries publish_retries_of modulation_step_wait_ms modulation_step_still_open
    ok error recording host_verified_on_build write_level write_level_name live_observation_that_resolves_it
""".split())
_ROW16 = lambda ops, must, may, codes=None: (frozenset(ops.split()), must, _HEAD16 | must.keys() | frozenset(may.split()), codes and frozenset(codes.split()))
_NO = lambda names: dict.fromkeys(names.split(), False)
_LOADS = "insert_plugin insert_plugin_suppress_editor_window load_instrument load_instrument_suppress_editor_window clear_insert_plugin clear_scoped_plugin_slot undo_scoped_plugin_load"
# host16_mixer_write.inc performWrite, run.interrupted. What changed while Cubase opened the control, and what to read before the edit is made again.
_GESTURE_NEXT = {
    "slot_changed_during_edit_no_retry": "The insert or instrument slot changed while the edit began. The switch was not set. Read the plug-in chain again (plugins_read_slots). Keep the current setting unless this control still needs an edit.",
    "mixer_source_or_control_changed_during_edit_no_retry": "The track, its channel or the control changed while the edit began. The control was not set. Read the channel again (mixer_read). Keep the current setting unless this control still needs an edit.",
    "mixer_send_destination_or_gain_changed_during_edit_no_retry": "The send's destination or level changed while the edit began. The control was not set. Read the sends of the channel again (mixer_read). Keep the current setting unless this control still needs an edit.",
    "mixer_solo_context_changed_during_edit_no_retry": "Another channel's Solo changed while the edit began. The control was not set. Read the channel again (mixer_read). Keep the current setting unless this control still needs an edit.",
    "slot_switch_value_changed_during_edit_no_retry": "The slot switch changed while the edit began. The switch was not set by this request. Read its current state with plugins_read_slots and keep the user's change.",
    "mixer_automation_mode_changed_during_edit_no_retry": "The automation mode changed while the edit began. The control was not set by this request. Read the channel and its automation with mixer_read. Keep the user's Read and Write settings.",
}
_UNSENT16 = (
    # host16_plugin_param.inc prefuse, changedTarget, rejectRead: all before beginEdit. 15 states submit_count=0 for a changed target (plugin-target-guard.hpp:171).
    _ROW16("set_plugin_parameter", {**_NO("write_attempted setter_called project_touched"), "host_calls_this_request": 0}, """
        plugin_parameter_level plugin_parameter_level_name unreadable_parameter_rows same_instance_verified
        plugin_calls slow_calls slow_call_ms_threshold max_call_ms total_call_ms plugin_fault operation param_id outcome host_notification_attempted
        result_unknown automatic_retry_allowed references before_normalized expected_before_checked expected_before_normalized expected_before_matched
        channel_serial slot_index plugin_kind plugin_identifier node_identity_token controller_identity_token controller_source controller_wrapper hosting
        controller_is_plugin_code active_root insert_priority instrument_priority priority_continuation_after_lookup journal_committed channel_epoch
        requested_bits instrument_class_id"""),
    # the same file, opSet: the gate before the controller is asked for
    _ROW16("set_plugin_parameter", {**_NO("write_attempted latched"), "host_calls_this_request": 0}, "gate", "plugin_call_gate_refused"),
    # host16_insert_move.inc forward: refused before the drop. The message object is ours and was given back.
    _ROW16("move_insert_slot_to_empty reorder_insert_slot", {
        **_NO("submitted mutation_submitted effect_verified receipt_released result_unknown project_touched project_saved mixconsole_history_appended "
              "native_history_owned native_mixconsole_undo_called latched"),
        "receipt_id": 0, "mutation_request_id": 0, "submitted_compensation_steps": 0}, """
        operation read_only from_slot to_slot mixconsole_new_entries planned_compensation_steps verified_compensation_steps recovery_kind disposition
        after_instances after_device_ptrs operation_request_id calls_started calls_returned message_destroyed gate host_calls_this_request
        mixer_write_level mixer_write_level_name"""),
    # host16_plugin_select.inc change: the gate, and what the last look before the one changing call found (earlier calls only ask the service)
    _ROW16(_LOADS, _NO("submitted mutation_submitted result_unknown project_touched"), """
        executed changed effect_verified detail calls_started calls_returned service_obtained service_released lookup_result get_result_before
        selected_before get_result selected_after active_root track_id channel_serial section slot_index gate host_calls_this_request latched
        mixer_write_level mixer_write_level_name"""),
    # host16_mixer_write.inc performWrite, run.interrupted: Begin and End were called, the setter was not. An edit left open says result_unknown.
    _ROW16("set_mixer_field_raw set_mixer_volume_db set_channel_parameter set_mixer_solo_transition set_insert_slot_bypass set_insert_slot_power", {
        **_NO("mutation_submitted effect_verified result_unknown retry_allowed"), "setter_calls": 0, "edit_closed": True, "journal_complete": lambda v: type(v) is bool}, """
        host_calls_this_request mixer_write_level mixer_write_level_name""", " ".join(_GESTURE_NEXT)),
    # host16_write.inc, host16_tracks_write.inc, host16_project.inc, host16_audio_import.inc: the call gate, before the one call
    _ROW16("execute_16_command execute_16_track_command save_project_copy save_native_project import_wav_to_track_headless",
           {**_NO("executed project_touched"), "host_calls_this_request": 0, "gate": _GATE}, "submitted"),
    # host16_project.inc transportResult, host16_tracks_write_transport.inc locatorResult: submitted counts every call that can move something
    _ROW16("set_transport_position set_transport_locators", {**_NO("submitted verified project_touched read_only")}, """
        readback_observed effect_verified changed before after native_called eligibility host_calls_this_request gate undo_entry saved"""),
    # the same with verify_only=1, the position proof: opTransportWrite returns before the setter whatever it finds
    _ROW16("set_transport_position", {**_NO("submitted verified effect_verified project_touched"), "read_only": True, "host_calls_this_request": 0,
        "readback_observed": lambda v: type(v) is bool}, "changed before after native_called eligibility gate"),
    _ROW16("apply_16_note_expression_values apply_16_note_expression_collection apply_16_note_expression_initialize apply_16_note_expression_fields apply_16_note_articulations", {**_NO("submitted project_touched"), "nothing_reached_the_history": True}, ""),
    # host16_write.inc opMidiEdit: nothing submitted, and the Part was read again and is the same
    _ROW16("apply_16_midi_edit", {**_NO("submitted project_touched"), "nothing_reached_the_history": True}, """
        failed_row host_result aggregate_released host_calls_this_request gate objects"""),
    # host16_automation_write.inc: only where nothing was queued yet, or the lane was read equal after the queue. A rejected queue stays with the older rule.
    _ROW16("edit_channel_automation_points edit_channel_automation_curve", {
        **_NO("mutation_submitted effect_verified native_history_owned project_touched saved no_op"), "receipt": 0, "aggregate_released": True,
        "nothing_reached_the_history": True}, """
        parameter_key point_id queued_edits native_command_queued independent_readback time_unit stored_value_unit shape_kind shape_xyw before after
        failed_row host_results gate release_report value_unit owner_node owner_controller time_domain seconds_source point_list_domain_type
        point_list_domain_period track_nested owner_device_class host_calls_this_request""",
           "automation_interaction_changed_before_queue automation_gain_law_changed_before_submit automation_submit_scope_or_target_changed "
           "channel_automation_curve_exact_point_or_private_edit_required channel_automation_curve_reversible_original_shape_required"),
    # the same file, autoError without cleanup: the wire, the open receipt, the project, the lane or the point, all before an edit object is made
    _ROW16("edit_channel_automation_points edit_channel_automation_curve", {**_NO("mutation_submitted project_touched"), "host_calls_this_request": 0}, "detail also"),
    # host16_project_export.inc opStart: the questions before go to the export object, not to the project
    _ROW16("start_headless_audio_export", {**_NO("executed submitted project_touched"), "native_called": None}, """
        stock_rate_list_size host_calls_this_request write_level_consumed gate"""),
    # host16_project_rip.inc opStart: the options object is ours and was destroyed
    _ROW16("start_render_in_place", {**_NO("executed submitted project_touched result_unknown"), "native_called": None, "stock_options_destroyed": True}, """
        host_calls_this_request write_level_consumed gate"""),
    # host16_instrument_state.inc refuse. With an open receipt it says receipt_pending, which is not in the row.
    _ROW16("instrument_preset_state", {**_NO("mutation_submitted state_setter_called project_touched"), "host_calls_this_request": 0}, """
        read_only gate plugin_calls slow_calls slow_call_ms_threshold max_call_ms total_call_ms plugin_fault
        plugin_parameter_level plugin_parameter_level_name"""),
)
# How each of the members above must look when it is there.
_ROW_TYPES = {
    **dict.fromkeys("effect_verified readback_observed host_notification_attempted executed submitted result_unknown native_command_queued independent_readback".split(), lambda v: v is False),
    **dict.fromkeys("changed native_called".split(), lambda v: v is None or v is False),
    "plugin_fault": lambda v: v is None, "outcome": lambda v: v == "not_submitted", "references": lambda v: v == {"controller_released": True},
    "host_calls_this_request": _COUNT, "after": lambda v: v is None or isinstance(v, dict),
    "objects": lambda v: isinstance(v, dict) and v.get("balanced") is True,
    "release_report": lambda v: isinstance(v, dict) and v.get("complete") is True}


def _matches_refusal_row(reply, error, must, keys, codes):
    return (reply.keys() <= keys and (codes is None or error in codes)
                and all(k in reply and (want(reply[k]) if callable(want) else type(reply[k]) is type(want) and reply[k] == want) for k, want in must.items())
                and all(k not in reply or k in must or ok(reply[k]) for k, ok in _ROW_TYPES.items()))


# performWrite can complete a Begin/End pair with no setter. Share its exact native
# shape with _unsent_refusal16, including closure, confidence and conflicts.
_GESTURE_ROW, = [row[1:] for row in _UNSENT16 if row[3] == frozenset(_GESTURE_NEXT)]


def gesture_next(reply):
    """Text for this one control only. A fresh gesture is always the caller's decision."""
    if (isinstance(reply, dict) and reply.get("ok") is False and isinstance(reply.get("error"), str)
            and reply.get("host_verified_on_build", False) is False and _typed(reply)
            and _matches_refusal_row(reply, reply["error"], *_GESTURE_ROW)):
        return _GESTURE_NEXT[reply["error"]]
    return None


def gesture_conflict(reply):
    """An old error label cannot override conflicting, partial or future evidence."""
    return (isinstance(reply, dict) and isinstance(reply.get("error"), str)
            and reply["error"] in _GESTURE_NEXT and gesture_next(reply) is None)


def _unsent_refusal16(writes, pin, command, request_id, reply):
    """True for a refusal whose own members state that nothing was sent, by the closed row of its emitter. Never by its words."""
    op = command.partition(":")[0]
    error = reply.get("error") if isinstance(reply, dict) else None
    if (not isinstance(writes, _ToolWrites) or not isinstance(error, str) or not error.strip() or reply.get("ok") is not False
            or reply.get("host_verified_on_build", False) is not False or error.startswith("read_chain_guarded_fault")
            or reply.get("calls_started") != reply.get("calls_returned") or is_prewrite_refusal(op, reply)):
        return None
    for ops, must, keys, codes in _UNSENT16:
        if (op in ops and _matches_refusal_row(reply, error, must, keys, codes)):
            return _refused16(writes, pin, op, request_id, reply)
    return None


def missing_solo_frame16(op, reply):
    # performWrite: if the frame cannot be read, current_frame is printed as 16 zeros.
    # This is a failed observation, never another valid expected_frame.
    if (op == "set_mixer_solo_transition" and reply.get("ok") is False
            and reply.get("current_frame") == "0" * 16
            and reply.get("error") in ("mixer_Solo_full_frame_expected_or_context_changed_no_setter",
                                       "mixer_solo_frame_changed", "mixer_solo_frame_changed_no_setter")
            and reply.get("mutation_submitted") is False and reply.get("executed") is False
            and reply.get("project_touched") is False and type(reply.get("setter_calls")) is int
            and reply["setter_calls"] == 0 and reply.get("attempted", False) is False):
        return ("The current Solo/Mute frame could not be read. This Solo setter was not called. "
                "Read the mixer again and decide from the current state.")


def _refused16(writes, pin, op, request_id, reply):
    """The reply belongs to this request and this Cubase 16: record it as a refusal that sent nothing."""
    bound = getattr(pin, "bound", None)
    version = getattr(bound, "version", None)
    if (not isinstance(version, str) or version.partition(".")[0] != "16"
            or type(reply.get("id")) is not int or reply["id"] != request_id or request_id <= 0
            or type(reply.get("protocol")) is not int or reply["protocol"] != 1
            or reply.get("pid") != getattr(bound, "pid", None) or not _typed(reply)):
        return None
    writes.refused_native = (str(request_id), op, reply["error"]) + ((reply["why"],) if reply.get("why") else ())
    writes.refused_more = {k: reply[k] for k in ("slot", "field", "gate", "stale", "busy_reason", "modal_windows", "how", "latched",
                                                "host_result_meaning", "recording", "live_send_slot_count", "live_insert_slot_count",
                                                "current_raw", "current_frame", "track_id", "registry_check", "strip_menu_check", "present_uid", "existing_insert_kept",
                                                "slot_reads_as", "pending_request_id", "pending_track_id") if k in reply}
    _settles_nothing(writes, op)
    if hint := missing_solo_frame16(op, reply):
        writes.refused_more.pop("how", None)
        writes.refused_more.update(current_frame=None, current_frame_available=False,
                                   retryable=True, automatic_retry_allowed=False, hint=hint)
    elif "current_frame" in reply or "current_raw" in reply and not reply.get("why"):     # why: Write is on, a new read does not help
        writes.refused_more.update(retryable=True, hint="The control, its automation switches or the Solo and Mute state changed after "
                                                        "they were read. Nothing was sent. Read them again and decide from the present state.")
    if reply.get("stale") is True or reply["error"] == "host_busy":      # nothing was written and the next call reads afresh
        writes.refused_more["retryable"] = True
    if reply["error"] in _CHANGED_SINCE_READ:
        writes.refused_more.update(retryable=True, hint="It changed after it was read. No change was submitted for this request. Read the current state and decide whether this item still needs editing.")
    if gesture_next(reply):
        writes.refused_more["hint"] = gesture_next(reply)
    if op == "add_modulation_routing" and reply["error"] == "read_chain_guarded_fault_during_host_check":
        writes.refused_more.update(latched=True, retryable=False, automatic_retry_allowed=False,
                                   hint="No Add was submitted. Stop editing in this Cubase process. Do not repeat the request.")
    elif reply.get("latched") is True:
        writes.refused_more["hint"] = "Nothing was sent. The bridge stopped after a fault and takes no further change until Cubase is restarted."
    return True


# host16_modulators.inc, opRefusedWrite. The closed-row descriptor does
# not occur in a service response. Do not add its fields to the generic
# modulation envelope or let a contradictory descriptor fall through to
# legacy zero-submit accounting. The caller already checked host identity.
_CLOSED_ROUTING16 = frozenset(("set_modulation_routing", "add_modulation_routing",
                               "remove_modulation_routing", "set_modulation_routing_active"))
_CLOSED_ROUTING16_KEYS = frozenset("""
    id pid thread protocol trial publish_retries publish_retries_of recording
    ok executed submitted error op call_code_written route tier reason settling_observation
    submit_count modulation_write_level host_calls_this_request writes_performed
""".split())


def _closed_routing_refusal16(writes, pin, command, request_id, reply):
    op = operation_of(command)
    if op not in _CLOSED_ROUTING16 or not isinstance(reply, dict):
        return None
    version = getattr(getattr(pin, "bound", None), "version", None)
    if not isinstance(version, str) or version.partition(".")[0] != "16":
        return None
    closed = reply.get("error") == "modulation_write_needs_a_recorded_live_observation"
    if not ("call_code_written" in reply or "settling_observation" in reply
            or closed and any(k in reply for k in ("op", "route", "tier", "reason"))):
        return None  # Older plain refusals and ordinary routing replies keep their path.
    if (closed and reply.keys() <= _CLOSED_ROUTING16_KEYS and reply.get("op") == op
            and reply.get("call_code_written") is True and reply.get("ok") is False
            and reply.get("executed") is False and reply.get("submitted") is False
            and all(_zero(reply, k) for k in ("host_calls_this_request", "submit_count", "writes_performed"))
            and type(reply.get("modulation_write_level")) is int and reply["modulation_write_level"] in (0, 1)
            and all(_TEXT(reply.get(k)) and reply[k].strip() for k in ("route", "tier", "reason", "settling_observation"))
            and all(_COUNT(reply.get(k)) and reply[k] > 0 for k in ("pid", "thread"))
            and reply.get("trial", True) is True
            and (("publish_retries" in reply) == ("publish_retries_of" in reply))
            and all(k not in reply or _COUNT(reply[k]) for k in ("publish_retries", "publish_retries_of"))):
        return _refused16(writes, pin, op, request_id, reply) or False
    return False


def note_refusal16(writes, pin, command, request_id, reply):
    """Only after the regular response and host identity checks.
    None keeps legacy handling. False preserves a contradictory publication.
    """
    if isinstance(reply, dict) and reply.get("ok") is False and _conflicts_with_refusal(reply):
        if hasattr(writes, "refused_more"):
            writes.refused_more = None
        return False
    if isinstance(writes, _ToolWrites):
        writes.refused_more = None
        closed = _closed_routing_refusal16(writes, pin, command, request_id, reply)
        if closed is not None:
            return closed
    if (_mixer_refusal16(writes, pin, command, request_id, reply)
            or _stated_refusal16(writes, pin, command, request_id, reply)
            or _unsent_refusal16(writes, pin, command, request_id, reply)):
        return True
    lane = (command.partition(":")[0] == "ensure_channel_automation_lane"
            and "mutation_submitted" in reply)
    if (not isinstance(writes, _ToolWrites) or reply.get("ok") is not False
            or "write_level" not in reply or "write_level_name" not in reply
            or "host_verified_on_build" not in reply or "host_calls_this_request" not in reply
            or (not lane and ("executed" not in reply or "submitted" not in reply))
            or "project_touched" not in reply or command.startswith(("transaction:", "apply_to_set:"))):
        return None
    bound = getattr(pin, "bound", None)
    version = getattr(bound, "version", None)
    if not isinstance(version, str) or version.partition(".")[0] != "16":
        return None
    if lane:
        if (not reply.keys() <= _W8_REFUSAL_KEYS or reply["mutation_submitted"] is not False
                or any(k in reply and not isinstance(reply[k], str) for k in ("detail", "also"))):
            return False
    elif (not reply.keys() <= (_REFUSAL16_KEYS | {"submit_count", "why"}) or reply["executed"] is not False
          or reply["submitted"] is not False
          or type(reply.get("submit_count", 0)) is not int or reply.get("submit_count", 0) != 0
          or ("why" in reply and (type(reply["why"]) is not str or "submit_count" not in reply))):
        return False
    if (reply["project_touched"] is not False or not _typed(reply)
            or reply["host_verified_on_build"] is not False
            or type(reply["host_calls_this_request"]) is not int or reply["host_calls_this_request"] != 0
            or type(reply["write_level"]) is not int or reply["write_level"] < 0
            or not isinstance(reply["write_level_name"], str)
            or type(reply.get("id")) is not int or reply["id"] != request_id or request_id <= 0
            or type(reply.get("protocol")) is not int or reply["protocol"] != 1
            or reply.get("pid") != getattr(bound, "pid", None)
            or not isinstance(reply.get("error"), str) or not reply["error"].strip()):
        return False
    writes.refused_native = (str(request_id), command.partition(":")[0], reply["error"])
    if reply.get("why"):
        writes.refused_native += (reply["why"],)
    _settles_nothing(writes, writes.refused_native[1])
    return True


# Writes made so far in the current MCP tool call (None outside a tool call): a refusal is only reported as
# "nothing was written" when it is the first possibly-effective write of the call.
_TOOL_WRITES: ContextVar[list[str] | None] = ContextVar("cubase_mcp_tool_writes", default=None)


@contextmanager
def tool_call_scope() -> Iterator[list[str]]:
    writes: list[str] = _ToolWrites()
    token = _TOOL_WRITES.set(writes)
    try:
        yield writes
    finally:
        _TOOL_WRITES.reset(token)


def current_tool_writes() -> list[str] | None:
    return _TOOL_WRITES.get()
