"""Passive, opt-in correlation of MCP calls, native writes and the receipt returned to the caller.

Excluded by construction: arguments, command payloads, labels, names of projects,
tracks and files, audio, notes, parameter values and error messages. Not a recovery log.
"""
from __future__ import annotations

from contextvars import ContextVar
from functools import wraps
import json
import os
from pathlib import Path
import re
import time

from .aci_errors import _GROUP_RECEIPTS, _SINGLE_RECEIPTS

DIRECTORY = os.environ.get("CUBASE_MCP_TRACE_DIR", "")
_CALL = ContextVar("cubase_mcp_receipt_trace", default=None)
_STARTED = str(time.time_ns())
_MAX_EVENTS = 4096
_MAX_BYTES = 8 * 1024 * 1024
_ID = re.compile(r"[1-9][0-9]{0,19}\Z")
_TAG = re.compile(r"[a-zA-Z][a-zA-Z0-9_]{0,95}\Z")
# Only IDs reported as part of this operation. Do not follow expected IDs
# from caller input, unrelated mailbox watermarks, or generic object IDs.
_IDS = tuple("""request_id mutation_request_id retain_request_id insert_request_id edit_request_id
owner_request_id undo_request_id fold_request_id failed_request_id original_request_id applied_request_id
unknown_request_id blocked_by_request_id replacement_request_id restore_request_id read_enable_request_id
post_read_request_id submit_request_id creation_request_id settle_request_id geometry_request_id
audio_properties_request_id audio_fades_request_id audio_duplicate_request_id audio_crossfade_request_id
audio_delete_request_id audio_split_request_id open_request_id close_request_id drive_request_id load_request_id
drop_request_id reconcile_request_id stop_request_id play_request_id locate_request_id acknowledge_request_id
transaction_request_id accept_request_id placement_request_id cleanup_request_id copy_request_id delete_request_id
release_request_id rename_request_id render_request_id unresolved_request_id ui_request_id transport_request_id
keep_request_id power_on_request_id take_request_id lane_request_id recovered_drop_request_id
menu_request_id preview_request_id inspect_request_id capture_request_id
position_before_request_id position_readback_request_id cycle_before_request_id cycle_readback_request_id
metronome_before_request_id metronome_readback_request_id resume_request_id guard_request_id
blocked_request_id alias_request_id alias_restore_request_id""".split())
_ID_LISTS = ("batch_requests", "request_ids", "retain_request_ids", "retain_attempt_request_ids")
_RESULT_ROWS = ("batches", "changes", "changed", "parameters", "events", "steps", "results", "items",
                "result", "tracks_created", "save_after_setup", "job", "restored_internal_outputs",
                "audio_selection", "track_selection", "part_selection", "extended_changes",
                "window_view", "locator_restore", "ui_evidence", "open", "input", "close",
                "class_load", "preset_load", "previous_snapshot", "offline_measurement", "curves_applied", "mute_edits",
                "save", "verified_poll", "lane_created", "routing_refresh", "menus", "flag_observation",
                "automation_return", "observations", "output", "prompts", "planned_edit",
                "master_loudness", "channel_meters",
                "playback_pause", "playback_resume", "value_edit", "time_edit", "curve_edit", "undo", "audition", "automation_read_write")
_RESULT_ROWS = tuple(dict.fromkeys((*_RESULT_ROWS, *_SINGLE_RECEIPTS, *_GROUP_RECEIPTS)))
_FIELDS = ("ok", "submitted", "mutation_submitted", "written", "changed", "effect_verified",
           "independent_readback", "retained", "retain_kept", "receipt_pending", "receipt_released",
           "result_unknown", "plan_result_unknown", "automatic_retry_allowed", "retryable",
           "native_undo", "automation_restore_verified", "state_bytes_restored", "has_error",
           "fold_submit_witness", "fold_history_only", "state_unknown", "read_enabled_by_this_call", "lane_auto_created",
           "recording", "recording_in_progress", "in_take", "folded", "fold_entry_registered",
           "undo_called", "undo_steps", "pre_fold_undo_steps", "redo_steps_left_by_rollback",
           "undo_entries", "entries_listed", "entries_before", "entries_after", "calls_run", "calls_ok")


def decimal(value):
    if type(value) in (int, str) and (s := str(value)) and _ID.fullmatch(s) and int(s) < 2**64:
        return s
    return None


def _tag(value):
    return value if isinstance(value, str) and _TAG.fullmatch(value) else None


def summary(row):
    """Only select receipt metadata, never descend into payload/result data."""
    if not isinstance(row, dict):
        return {}
    result = {key: row[key] for key in _FIELDS if key in row and type(row[key]) in (bool, int, type(None))}
    for key in ("status", "state", "outcome", "failed_outcome", "failed_batch_outcome", "retain_outcome"):
        if value := _tag(row.get(key)):
            result[key] = value
    for key in _IDS:
        if rid := decimal(row.get(key)):
            result[key] = rid
    if isinstance(commands := row.get("expression_commands"),dict):
        result["expression_commands"] = {k:commands[k] for k in (
            "preflight","factory_calls","remove_calls","add_calls","count","matched",
            "get_calls","set_calls","observed","flags","field","list_policy",
            "move_calls","observation_only","factory_result","macro_refs","set_flags","insert_flags","unchanged","transferred","time_calls","changed_rows","commands_checked","nodes","queued","released")
            if k in commands and type(commands[k]) in (bool,int)}
        if isinstance(lifecycle := row.get("objects"),dict):
            result["objects"] = {k:lifecycle[k] for k in ("aggregate_obtained","aggregate_released",
                "context_obtained","context_released","events_obtained","events_added_host_owned",
                "events_released","unreleasable","balanced") if k in lifecycle and type(lifecycle[k]) in (bool,int)}
        if type(row.get("aggregate_released")) is bool:
            result["aggregate_released"] = row["aggregate_released"]
    if row.get("recording_undo"):
        result["recording_undo"] = True
    if row.get("history_save_boundary"):
        result["history_save_boundary"] = True
    if row.get("error"):
        result["has_error"] = True
    if isinstance(audition := row.get("audition"), dict):
        result["audition"] = {key: v for key in ("locate_request_id", "play_request_id", "stop_request_id", "resume_request_id")
                              if (v := decimal(audition.get(key)))}
        result["audition"].update((key, audition[key]) for key in ("started_here", "stopped", "stopped_here")
                                  if type(audition.get(key)) is bool)
    if isinstance(undo := row.get("undo"), dict):
        detail = {k: value for k in ("tool", "scope", "reason") if (value := _tag(undo.get(k)))}
        if rid := decimal(undo.get("request_id")):
            detail["request_id"] = rid
        # Older clients put a step count only in this English prose.
        if (match := re.search(r"\b([0-9]{1,9}) step\(s\)", str(undo.get("note") or "")[:250])):
            detail["stated_steps"] = int(match.group(1))
        elif type(undo.get("stated_steps")) is int:
            detail["stated_steps"] = undo["stated_steps"]
        if detail:
            result["undo"] = detail
    if isinstance(fold := row.get("history_fold"), dict):
        result["history_fold"] = {k: fold[k] for k in ("entries", "entries_listed", "ok", "folded", "undo_steps")
                                  if k in fold and type(fold[k]) in (bool, int, type(None))}
    # A batch may only return the write ID on a changed event, send or step.
    # Keep the IDs, never the request bodies. The budget is for diagnostics only.
    children = {}
    switched_read = set()
    seen = 0
    for path, item in result_rows(row):
        seen += 1
        if seen > _MAX_EVENTS:
            result["ids_truncated"] = True
            break
        if item.get("read_enabled_by_this_call") is True and (rid := decimal(item.get("read_enable_request_id"))):
            switched_read.add(rid)
        if path and path not in ("undo", "audition"):
            for key, raw in item.items():
                if key in _ID_SET and (ref := decimal(raw)):
                    children[ref] = None
        for key in _ID_LISTS:
            if isinstance(refs := item.get(key), list):
                if len(refs) > _MAX_EVENTS:
                    result["ids_truncated"] = True
                for value in refs[:_MAX_EVENTS]:
                    if ref := decimal(value):
                        children[ref] = None
        if len(children) > _MAX_EVENTS:
            result["ids_truncated"] = True
            break
    if switched_read:
        result["separate_read_enables"] = len(switched_read)
    elif type(row.get("separate_read_enables")) is int and 0 < row["separate_read_enables"] <= _MAX_EVENTS:
        result["separate_read_enables"] = row["separate_read_enables"]
    if children:
        result["batch_requests"] = list(children)[:_MAX_EVENTS]
    if row.get("ids_truncated") is True:
        result["ids_truncated"] = True
    return result


_ID_SET = frozenset(_IDS)


def result_rows(row, path="", depth=0):
    """Walk only explicit result envelopes, including partial batch outputs."""
    if not isinstance(row, dict):
        return
    yield path, row
    if depth >= 6:
        return
    for key in _RESULT_ROWS:
        child = row.get(key)
        where = f"{path}.{key}" if path else key
        if isinstance(child, list):
            for i, item in enumerate(child[:_MAX_EVENTS + 1]):
                if isinstance(item, dict):
                    yield from result_rows(item, f"{where}[{i}]", depth + 1)
        elif isinstance(child, dict):
            yield from result_rows(child, where, depth + 1)


def _append(trace, event):
    if len(trace["events"]) < _MAX_EVENTS:
        trace["events"].append(event)
    else:
        trace["omitted_events"] = 1 + trace.get("omitted_events", 0)


def native(request_id, command, published, verified, outcome=None):
    """Run after the exchange. No extra requests, no publication or response changes."""
    try:
        if (trace := _CALL.get()) is not None:
            event = {"kind": "native", "request_id": decimal(request_id),
                     "op": _tag(command.partition(":")[0]), "published": bool(published),
                     "verified_reply": isinstance(verified, dict), "receipt": summary(verified)}
            if _tag(outcome):
                event["exchange_outcome"] = outcome
            _append(trace, event)
    except Exception:
        pass  # Diagnostic failures must never alter a write.


def _flush(trace):
    # Only rotate files made by this interpreter. The operator chooses a private trace directory.
    root = Path(DIRECTORY)
    if not root.is_absolute():
        return
    root.mkdir(parents=True, exist_ok=True)
    log = root / f"receipt-{os.getpid()}-{_STARTED}.jsonl"
    payload = (json.dumps(trace, separators=(",", ":"), ensure_ascii=True) + "\n").encode("ascii")
    if log.exists() and log.stat().st_size + len(payload) > _MAX_BYTES:
        log.replace(log.with_suffix(".prev.jsonl"))
    with log.open("ab") as out:
        out.write(payload)


def capture(fn):
    """The disabled path is the original dispatcher, without a wrapper."""
    if not DIRECTORY:
        return fn

    @wraps(fn)
    async def wrapped(self, name, arguments, context=None):
        try:
            trace = _CALL.get()
            owner = trace is None
            if owner:
                trace = {"schema": 1, "started_ns": str(time.time_ns()), "events": []}
                token = _CALL.set(trace)
        except Exception:
            return await fn(self, name, arguments, context)
        answer = None
        try:
            answer = await fn(self, name, arguments, context)
            return answer
        finally:
            try:
                tool = _tag(name) if self._tool_manager.get_tool(name) is not None else None
                detail = {"kind": "tool", "tool": tool, "failed": answer is None or bool(getattr(answer, "is_error", False)),
                          "receipt": summary(getattr(answer, "structured_content", None))}
                if owner:
                    trace["result"] = detail
                    if trace["events"] or detail["failed"] or "undo" in detail["receipt"]:
                        _flush(trace)
                else:
                    _append(trace, detail)
            except Exception:
                pass
            finally:
                if owner:
                    _CALL.reset(token)
    return wrapped
