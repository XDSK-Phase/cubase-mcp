"""cubase_batch: run an ordered list of existing tool calls in one MCP call.

General mechanism only - no domain logic. Every step is dispatched through the server's own call path (argument
validation, aliases, profile/background gates, the per-tool lock, pre-write refusals, verified readback), exactly as
if the model had called the tool itself. What the batch adds:

* refs: a string "${id.path}" in a step's args (or for_each) is replaced by a value from an earlier step's FULL result
  (path = dot-separated keys / list indexes; a for_each step's result is {"items": [...]}). A whole-string ref keeps the
  value's JSON type; a ref inside a longer string is interpolated as text.
* for_each: {"param": [v1, v2, ...]} runs the step once per value (several params are zipped, equal lengths) - the
  "one or many targets" convention for every tool, with one result per target.
* a failure (a raised tool error, or a result whose status is a failure status) skips the later steps that use its
  result (${ref}, directly or through a skipped step); independent steps still run. An explicit
  ${step.items.0.id} can use a completed item even if a sibling failed. stop_on_error=True:
  nothing after the first failure runs, except steps marked always=true (cleanup such as transport stop). Completed
  writes are NOT rolled back; the report lists every completed step with its own result (request/retain IDs
  included) so nothing is hidden.
* fields: optional projection of a step's reported result; status/error/warning keys are always kept and a failed
  call's result is always reported whole.
* plan first: every step is checked before anything runs (tool known and batchable, argument names, references to
  earlier steps only, for_each shapes, call budget, and full argument validation for steps without refs).
"""

from __future__ import annotations

import json
import re
import time
from collections.abc import Awaitable, Callable
from typing import Annotated, Any

from pydantic import BaseModel, BeforeValidator, ConfigDict
from .aci_errors import Receipt, receipt
from .cooperation import paused, unresolved

MAX_STEPS = 512  # pass 2 (owner): not a safety limit; was 64
MAX_CALLS = 2048  # expanded (for_each) calls per batch; pass 2: was 128

# Deploy 29 (blind g2: "save, open and export stayed separate"): project and file tools run inside a batch too; the
# result of each call is in the batch report and a harness sees each one (server.batch_step_after). Excluded: the
# batch itself (no nesting), launching Cubase, and the UI fallbacks, which act on whatever window is up and whose
# result has to be looked at before anything else runs.
NOT_BATCHABLE = frozenset({"cubase_batch", "cubase_launch", "cubase_ui", "cubase_window_capture", "cubase_command"})

FAIL_STATUSES = frozenset({
    "incomplete", "refused", "unconfirmed", "unknown", "failed", "blocked_by_dialog", "timeout", "not_loadable", "not_loaded",
    "unavailable_on_bridge", "not_submitted", "not_found", "exited_early", "not_applied", "not_run",
    "partial", "needs_user", "applied_pending", "restored_pending", "receipt_pending",
})

ALWAYS_KEEP = ("status", "fact", "outcome", "error", "warning", "warnings", "retryable", "clamped", "user_message",
               "channel_id_resolved", "recoverable", "restored_parameter_ids", "collaboration", "restore_token",
               "undo", "do_not_replay", "reconnect", "automation_read_unavailable")

_ID = r"[A-Za-z_][A-Za-z0-9_\-]{0,31}|\d{1,3}"
_INDEX459 = r"\.?\[\s*(-?[0-9]+)\s*\]"
REF_RE = re.compile(r"\$\{(" + _ID + r")((?:\.[A-Za-z0-9_\-]+|" + _INDEX459 + r")*)\}")
_LIKE459 = re.compile(r"\$\{(" + _ID + r")([.\[][^{}]*)(?:\}|$)")


class _CompletedItems460(dict):
    """A sparse list view for explicit indexes of a partially completed for_each."""


def _bad_indices459(text, known, results=None):
    # Restrict errors to expressions pointing at earlier steps. Unrelated
    # templates, pitch labels, prose and ordinary brackets stay literal.
    if known and "$" in text:
        for m in _LIKE459.finditer(text):
            if m[1] not in known or REF_RE.fullmatch(m[0]):
                continue
            path = m[2]
            if ("[" in path or "]" in path or ".." in path or path.endswith(".")
                    or any(p.strip().lstrip("+-").isnumeric() for p in path.split("."))):
                yield m
            elif "." in path[1:]:
                # Plan before values exist. At dispatch, distinguish a bad
                # subscript on a real list from unrelated literal text.
                if results is None or m[1] not in results:
                    yield m
                    continue
                obj = results[m[1]]
                for key in path[1:].split("."):
                    if isinstance(obj, (list, _CompletedItems460)):
                        yield m
                        break
                    if not isinstance(obj, dict) or key not in obj:
                        break
                    obj = obj[key]


def _json_arg(value: Any) -> Any:
    """Accept args given as a JSON string (clients in strict-schema mode cannot send free-form objects)."""
    if isinstance(value, str):
        try:
            return json.loads(value)
        except ValueError:
            return value
    return value


class BatchStep(BaseModel):
    model_config = ConfigDict(extra="forbid")

    # Kept lean (schema budget): id pattern and for_each shapes are checked in plan(), not in the JSON schema.
    tool: str
    args: Annotated[dict[str, Any], BeforeValidator(_json_arg)] = {}
    id: str = ""
    for_each: Annotated[dict[str, Any], BeforeValidator(_json_arg)] = {}
    fields: list[str] = []
    always: bool = False


class BatchInvalid(ValueError):
    def __init__(self, problems: list[str]):
        self.problems = problems
        super().__init__("Nothing was run; the batch has problems: " + " | ".join(problems))


class StepFailed(Exception):
    pass


# ----------------------------------------------------------------------------------------------- refs

def find_refs(value: Any, known=()) -> set[str]:
    if isinstance(value, str):
        return {m[1] for m in REF_RE.finditer(value)} | {m[1] for m in _bad_indices459(value, known)}
    if isinstance(value, dict):
        return set().union(*(find_refs(v, known) for v in value.values())) if value else set()
    if isinstance(value, list):
        return set().union(*(find_refs(v, known) for v in value)) if value else set()
    return set()


def lookup(value: Any, path: str, ref: str) -> Any:
    if "[" in path:
        if isinstance(value, dict) and path in value and not path.startswith("."):
            return value[path]
        path = re.sub(_INDEX459 + r"(?=\.|\[|$)", r".\1", path)
    for part in [p for p in path.split(".") if p]:
        if isinstance(value, dict) and part in value:
            value = value[part]
        elif isinstance(value, list):
            number = part.removeprefix("-")
            if number.isdecimal():
                try:
                    index = int(part)
                except ValueError:
                    pass
                else:
                    if -len(value) <= index < len(value):
                        value = value[index]
                        continue
            raise StepFailed(f"reference {ref} not found at '{part}' (available: list of {len(value)})")
        else:
            keys = sorted(value)[:24] if isinstance(value, dict) else (f"list of {len(value)}" if isinstance(value, list) else type(value).__name__)
            raise StepFailed(f"reference {ref} not found at '{part}' (available: {keys})")
    return value


def resolve(value: Any, results: dict[str, Any], known=()) -> Any:
    if isinstance(value, str):
        whole = REF_RE.fullmatch(value)
        if whole:
            return _deref(whole, results)
        if "${" not in value:
            return value
        if bad := next(_bad_indices459(value, known or results, results), None):
            raise StepFailed(f"invalid list reference {bad[0]}. Use .0 or [0] for the first item.")
        return REF_RE.sub(lambda m: str(_deref(m, results)), value)
    if isinstance(value, dict):
        return {k: resolve(v, results, known) for k, v in value.items()}
    if isinstance(value, list):
        return [resolve(v, results, known) for v in value]
    return value


def _references(value: Any):
    if isinstance(value, str):
        yield from REF_RE.finditer(value)
    elif isinstance(value, (dict, list)):
        for item in value.values() if isinstance(value, dict) else value:
            yield from _references(item)


def _available_items(step, uses, completed):
    """Expose only named successes at their original indexes. Never return a partial list."""
    allowed = uses.intersection(completed)
    seen = set()
    for match in _references([step.args, step.for_each]):
        sid = match[1]
        if sid in allowed:
            # REF_RE already matched the complete expression; require a concrete
            # original item index, never a negative index relative to a partial list.
            index = re.match(r"\.items(?:\.([0-9]+)|\.?\[\s*([0-9]+)\s*\])(?=\.|\[|$)", match[2])
            if index and (index[1] or index[2]) in completed[sid]:
                seen.add(sid)
            else:
                allowed.discard(sid)
    return {sid: {"items": completed[sid]} for sid in allowed & seen}


def _deref(match: re.Match, results: dict[str, Any]) -> Any:
    sid, path = match.group(1), match.group(2)
    if sid not in results:
        raise StepFailed(f"reference {match.group(0)} points to step '{sid}', which did not complete")
    return lookup(results[sid], path, match.group(0))


# ----------------------------------------------------------------------------------------------- results

def failure_of(result: Any) -> str | None:
    """Why a tool result counts as failed (None when it does not)."""
    if not isinstance(result, dict):
        return None
    status = result.get("status")
    # The usual modal handoff still pauses subsequent host calls.
    if (result.get("busy") is True and result.get("reason") == "modal_dialog_open"
            and not (result.get("action") == "close" and status == "applied"
                     and result.get("outcome") == "closed_verified" and result.get("project_closed") is True)):
        return str(result.get("error") or result.get("needs_user") or "Cubase busy (modal_dialog_open).")
    detail = ""
    if "export_diagnosis" in result and result.get("hint"):
        detail = f" {result['hint']}"
    if isinstance(issue := result.get("kontakt_failure"), dict):
        address = ", ".join(f"{k}={issue[k]}" for k in ("track", "slot") if k in issue)
        why = issue.get("reason") or result.get("error")
        location = f" ({address})" if address else ""
        return f"Kontakt {issue.get('path')}{location}: {issue.get('status')}" + (f". {why}" if why else "")
    risk = receipt(result)
    if (isinstance(status, str) and status in FAIL_STATUSES) or risk.hold or risk.partial:
        err = (result.get("error") or result.get("needs_user") or (result.get("failure") if detail else None)
               or (result.get("reason") if status == "refused" else None))
        return f"status={status}" + (f": {err}" if isinstance(err, str) and err else "") + detail
    if result.get("ok") is False:
        return str(result.get("error") or "ok=false") + detail
    return None


# Keep the caller's view separate from the actual result. Code and later steps may still need
# the event at a particular index even when the outer report only needs a count.
MIDI_INSERTS = frozenset({"midi_add_notes", "midi_add_controls", "midi_add_lane_points"})
_EVENT_VALUES = frozenset({"id", "pitch", "channel", "velocity", "note_name", "duration_ticks",
                           "duration_beats", "start", "position", "project_tick", "value", "controller",
                           "kind", "pressure", "program_number", "note_number"})


def _ordinary_event(row):
    """Compact only lossless aliases of a known raw pitch wheel or pressure value."""
    if _EVENT_VALUES.issuperset(row):
        return True
    from .midi_lanes import _midi_normalized
    kind = row.get("kind")
    if kind == "pitch_bend":
        v = row.get("value")
        if (type(v) is not int or not 0 <= v <= 16383
                or row.get("signed_value", v - 8192) != v - 8192):
            return False
        aliases, top = ("normalized", "signed_value"), 16383
    elif kind in ("poly_pressure", "channel_pressure"):
        v = row.get("pressure")
        if type(v) is not int or not 0 <= v <= 127:
            return False
        aliases, top = ("normalized",), 127
    else:
        return False
    return (all(k in _EVENT_VALUES or k in aliases for k in row)
            and ("normalized" not in row or row["normalized"] == _midi_normalized(v, top)))


def _simple_curve16(row):
    """The exact ordinary after-images from host16_midi_details.enrich.
    Unrecognized fields, implied curves and Bezier handles remain per-event."""
    from math import isfinite
    shape = row.get("shape")
    if shape not in ("hold", "linear") or row.get("curve") != {"shape": shape}:
        return None
    tick, channel = row.get("project_tick"), row.get("channel")
    if (not isinstance(row.get("id"), str) or type(channel) is not int or not 1 <= channel <= 16
            or not (type(tick) is int or type(tick) is float and isfinite(tick))):
        return None
    # Only id, channel, project_tick, shape and curve plus the required MIDI payload.
    # The optional write spelling carries exactly the same information as shape.
    # Preserve the entire row for any disagreement, future field or warning.
    size = len(row) - int(row.get("curve_shape") == shape)
    def data(key, top=127):
        n = row.get(key)
        return type(n) is int and 0 <= n <= top
    if size == 7 and data("controller") and data("value"):
        return shape
    kind = row.get("kind")
    if size == 7 and kind == "pitch_bend" and data("value", 16383):
        return shape
    if size == 7 and kind == "channel_pressure" and data("pressure"):
        return shape
    if size == 8 and kind == "poly_pressure" and data("pressure") and data("note_number"):
        return shape
    return None


def _observed307(result):
    verified = result.get("part_verification")
    return (isinstance(verified, dict) and verified.get("all_primary_events") is True
            and verified.get("same_part_binding") is not False and not verified.get("first_difference")
            and not any(result.get(k) for k in ("event_readback", "failed_stage", "release_readback",
                                               "do_not_replay", "result_unknown", "new_event_ids_at_insert")))


def _same_ids307(announced, ordered):
    # Called after the ordered, per-event IDs were checked for uniqueness.
    return (isinstance(announced, list) and len(announced) == len(ordered)
            and all(isinstance(v, str) and v for v in announced)
            and set(announced) == set(ordered))


def _note_echo307(row):
    from math import isfinite
    def number(n):
        return type(n) is int or type(n) is float and isfinite(n)
    tick = row.get("start")
    length = row.get("duration_ticks")
    return (isinstance(row.get("id"), str) and isinstance(tick, dict)
            and len(tick) == 1 and number(tick.get("project_tick"))
            and number(length) and length > 0
            and type(row.get("pitch")) is int and 0 <= row["pitch"] <= 127
            and type(row.get("velocity")) is int and 1 <= row["velocity"] <= 127)


def _release_echo307(row):
    """On 16, _release_result adds the actual byte to a matched, requested note.
    A mismatch is incomplete and carries requested_release_velocity. Never
    classify standalone bytes, CC rows or other details as ordinary notes."""
    return (_note_echo307(row)
            and type(row.get("channel")) is int and 1 <= row["channel"] <= 16
            and type(row.get("release_velocity")) is int and 0 <= row["release_velocity"] <= 127
            and all(key in ("id", "pitch", "velocity", "channel", "start", "duration_ticks",
                            "note_name", "duration_beats", "position", "release_velocity") for key in row))


def _compose_preview307(result, rows, mode):
    """The ordinary compose view already reduced added to 12 notes. Never
    advertise the preview as the total count or native IDs as input order."""
    announced = result.get("new_event_ids")
    n = result.get("added_count")
    if (not _observed307(result) or type(n) is not int or n <= 12 or len(rows) != 12
            or result.get("composed_note_count") != n or not isinstance(announced, list)
            or len(announced) != n or not all(isinstance(e, str) and e for e in announced)):
        return result
    native = set(announced)
    if len(native) != n:
        return result
    for row in rows:
        if (not isinstance(row, dict) or not _note_echo307(row) or row["id"] not in native
                or set(row) != {"id", "pitch", "note_name", "velocity", "start", "duration_ticks"}):
            return result
        native.remove(row["id"])
    out = result.copy()
    out.pop("added")
    if mode == "summary":
        out.pop("new_event_ids")
    return out


def _same_copies308(view):
    """Equal observations, not an inference about unobserved edits in between."""
    if (view.get("native_path") != "apply_16_midi_edit" or not _observed307(view)
            or view["part_verification"].get("same_part_binding") is not True
            or any(view.get(k) is False for k in ("history_ownership", "one_host_undo_step", "stored_ticks_exact"))
            or any(view.get(k) for k in ("event_details", "control_event_details", "handoff_event_ids",
                                         "warning", "warnings", "clamped", "user_message"))
            or any(view["part_verification"].get(k) for k in ("warning", "warnings", "error"))):
        return False
    return _same_stages309(view)


def _same_stages309(view):
    stages = ("shared_copy", "shared_copy_before_submit", "shared_copy_after")
    if any(isinstance(k, str) and k.startswith("shared_") and k not in stages for k in view):
        return False  # Rebinding, extra snapshots and future evidence keep their full context.
    data = view.get("shared_copy")
    part = view.get("part_id")
    if (not isinstance(part, str) or not isinstance(data, dict)
            or not data.keys() <= {"scanned", "data_token", "cohort_size", "is_shared", "semantics",
                                   "cohort_part_ids", "part_ids"}
            or not isinstance(data.get("semantics", ""), str)):
        return False
    project, _, ref = part.rpartition(".")
    if not project:
        return False
    # Dict equality alone would silently equate True with 1.
    for stage in stages:
        snapshot = view.get(stage)
        if (not isinstance(snapshot, dict) or snapshot.get("scanned") is not True
                or type(snapshot.get("cohort_size")) is not int or type(snapshot.get("is_shared")) is not bool
                or snapshot != data):
            return False
    from .host16_midi_guard import BridgeError, cohort
    try:
        return (cohort(view, ref) is not None and
                data.get("part_ids") == [f"{project}.{member}" for member in data["cohort_part_ids"]])
    except BridgeError:
        return False


def _edit_copies309(result):
    """Only the presentation changes. References always use the unprojected result."""
    if not isinstance(result,dict) or result.get("status")!="applied":
        return result
    inner = result.get("planned_edit",result)
    if (not isinstance(inner,dict) or inner.get("status")!="applied" or not inner.get("changed")
            or inner.get("error") or inner.get("outside_part") or inner.get("ok") is False
            or not _same_copies308(inner)):
        return result
    stages = ("shared_copy","shared_copy_before_submit","shared_copy_after")
    # The note adapter promotes all three observations from its one native
    # operation. Only coalesce across these two levels when independently equal.
    if inner is not result and (set(result)!={"status","part_id","operations","planned_edit",*stages}
            or result["operations"]!=["planned_edit"] or result["part_id"]!=inner["part_id"]
            or not _same_stages309(result) or result["shared_copy"]!=inner["shared_copy"]):
        return result
    risk = receipt(inner)
    if risk.hold or risk.partial:
        return result
    view = dict(result, shared_copy_same_at=["before_submit","after"])
    del view["shared_copy_before_submit"],view["shared_copy_after"]
    if inner is not result:
        detail = {k:v for k,v in inner.items() if k not in stages}
        view["planned_edit"] = dict(detail, shared_copy_in_parent=True)
    return view


PARAMETER_TOOLS = frozenset({"plugin_parameters_read", "plugin_parameters_set"})

# Move only repeated metadata, never display/normalized values, names that
# disambiguate a control, or observations about an individual failed read.
_PARAMETER_META = frozenset({
    "default_normalized", "can_automate", "read_only", "hidden", "flags", "flag_names",
    "step_count", "normalized_only", "formatter",
    "range", "step_labels", "options", "normalized_source", "display_status",
})


def _parameter_shared(rows, *, native):
    """Factor repeated facts without confusing 0, False, absent keys or explicit nulls."""
    if len(rows) < 2:
        return {}, rows
    common = set(rows[0]) if native else set(rows[0]).intersection(_PARAMETER_META)
    for row in rows[1:]:
        common.intersection_update(row)
    defaults = {}
    hidden = [set() for _ in rows]
    for key in rows[0]:
        if key not in common:
            continue
        if native and (key in ("id", "param_id", "parameter_id", "request_id", "status", "outcome",
                               "changed", "write_attempted", "ok", "submitted", "confirmed", "step_count",
                               "unit_id", "unit_name", "units",
                               "target_normalized", "before_normalized", "accepted_controller_normalized",
                               "after_controller", "verification_scope") or
                       re.search("warn|fault|reason|error|fail|unknown|pending|undo|receipt|request|link|retry", key, re.I)):
            continue
        # Use the JSON representation, not Python equality. Reconstruct by
        # merging the defaults first and the sparse per-row overrides last.
        enc = [json.dumps(r[key], ensure_ascii=False, allow_nan=False, separators=(",", ":")) for r in rows]
        if native:
            if any(item != enc[0] for item in enc[1:]):
                continue
            winner = enc[0]
        else:
            counts = {}
            for item in enc:
                counts[item] = counts.get(item, 0) + 1
            winner = max(counts, key=counts.get)
            if counts[winner] * 2 <= len(rows):
                continue
        defaults[key] = rows[enc.index(winner)][key]
        for excluded, item in zip(hidden, enc):
            if item == winner:
                excluded.add(key)
    return defaults, [{k:v for k,v in row.items() if k not in omit}
                      for row,omit in zip(rows,hidden)] if defaults else rows


def _parameter_summary456(result, rows, counts, native):
    """One row per requested control. Retain every exceptional read and all undo arguments."""
    if result.get("different_after_write_ids") or any(
            isinstance(r.get("post_write_read"),dict) and
            r["post_write_read"].get("compared_to_controller") in ("value_changed","parameter_metadata_changed") for r in rows):
        return result
    if any(r.get("restored") or r.get("unconfirmed") or r.get("warning") or
           r.get("error") or r.get("state_unknown") or r.get("result_unknown") or
           r.get("receipt_pending") or r.get("shifted_in_batch") for r in rows + native):
        return result
    writes = {r["param_id"]:r for r in native}
    ids = {r["parameter_id"] for r in rows}
    if len(ids) != len(rows) or len(writes) != len(native) or not writes.keys() <= ids:
        return result
    merged = []
    for r in rows:
        a = dict(r)
        item = writes.get(r["parameter_id"])
        if item is None:
            if r.get("status") != "unchanged":
                return result
        else:
            a.setdefault("request_id", str(item["id"]))
            a.setdefault("before_normalized", item.get("before_normalized"))
        after = a.get("post_write_read")
        if (isinstance(after, dict) and after.get("compared_to_controller") == "same_value"
                and after.get("normalized") == a.get("normalized")
                and after.get("display") == a.get("display_after")
                and not after.keys() - {"normalized","step_count","display","units","compared_to_controller","request_id"}):
            a.pop("post_write_read")
            if after.get("units"):
                a["units"] = after["units"]
            if after.get("step_count"):
                a["step_count"] = after["step_count"]
        if a.get("status") == "exact" and "normalized" in a:
            for key in ("after_normalized", "effective_target_normalized"):
                if a.get(key) == a["normalized"]:
                    a.pop(key, None)
        merged.append(a)
    changes = result.get("changes") or ()
    for ch in changes:
        if (not isinstance(ch, dict) or ch.get("parameter_id") not in ids
                or ch.get("confirmed") is not True or ch.get("shifted_in_batch")
                or ch.get("error") or ch.get("result_unknown") or ch.get("warning")):
            return result
    view = {k:v for k,v in result.items() if k not in (
        "native_parameter_receipts", "native_parameter_pages", "parameters", "changes")}
    return dict(view, parameters=merged, parameter_status_counts=counts,
                native_write_requests=len({w["id"] for w in native}))


def parameter_receipt(result, mode, *, writing):
    """Only the visible report is projected. Unknown and incomplete outcomes stay whole."""
    if mode not in ("ids", "summary") or not isinstance(result, dict):
        return result
    try:
        rows = result.get("parameters")
        if (not isinstance(rows, list) or not rows or result.get("error") or result.get("ok") is False
                or result.get("result_unknown") or result.get("do_not_replay")
                or any(k in result for k in ("parameter_table", "parameter_defaults",
                                              "native_parameter_defaults", "parameter_status_counts"))
                or not all(isinstance(row, dict) and type(row.get("parameter_id")) is int for row in rows)):
            return result
        risk = receipt(result)
        if risk.partial or risk.hold:
            return result
        if writing:
            if result.get("status") not in ("applied", "no_change"):
                return result
            counts = {}
            for row in rows:
                status = row.get("status")
                if (status not in ("exact", "unchanged", "nearest") or row.get("confirmed") is not True
                        or row.get("error") or row.get("ok") is False):
                    return result
                counts[status] = counts.get(status, 0) + 1
            native = result.get("native_parameter_receipts")
            if not isinstance(native, list) or not native or not all(
                    isinstance(r, dict) and r.get("ok") is True and type(r.get("id")) is int
                    and type(r.get("param_id")) is int and not r.get("error") and not r.get("plugin_fault")
                    and not r.get("result_unknown") and not r.get("state_unknown") and not r.get("receipt_pending")
                    and not r.get("unconfirmed") for r in native):
                return result
            if mode == "summary":
                return _parameter_summary456(result, rows, counts, native)
            if len(native) < 2:
                return result
            defaults, sparse = _parameter_shared(native, native=True)
            if not defaults:
                return result
            return dict(result, native_parameter_defaults=defaults, native_parameter_receipts=sparse,
                        parameter_status_counts=counts)

        # A read has no synthetic "applied" status. Retain pagination, sources,
        # unit strings, duplicate IDs, all options, and exact readback precision.
        if (result.get("status") not in (None, "ok") or (mode == "ids" and len(rows) < 2)
                or any(r.get("parameter_error") or r.get("error") or r.get("ok") is False
                       or r.get("data") or r.get("confirmed") is False for r in rows)):
            return result
        defaults, sparse = _parameter_shared(rows, native=False) if len(rows) >= 2 else ({}, rows)
        if not defaults and mode == "ids":
            return result
        view = dict(result)
        if defaults:
            view["parameter_defaults"] = defaults
        if mode == "ids":
            view["parameters"] = sparse
        else:
            # A matrix of the fields present in every row; sparse cells remain
            # named. Zero-based row positions keep duplicate IDs distinct.
            keys = set(sparse[0])
            for row in sparse[1:]:
                keys.intersection_update(row)
            ordered = ("parameter_id", "title", "display", "units", "normalized", "plain", "index")
            columns = [k for k in ordered if k in keys] + [k for k in sparse[0] if k in keys and k not in ordered]
            extra = {str(i):{k:v for k,v in row.items() if k not in keys}
                     for i,row in enumerate(sparse) if len(row) != len(keys)}
            table = {"columns": columns, "rows": [[row[k] for k in columns] for row in sparse]}
            if extra:
                table["extra_by_row"] = extra
            del view["parameters"]
            view["parameter_table"] = table
        return view
    except (MemoryError, TypeError, ValueError, OverflowError, RecursionError, KeyError):
        # Reporting can never justify retrying a host call.
        return result


def midi_receipt(result: Any, mode: str) -> Any:
    """Keep full step results intact for references and explicit fields."""
    try:
        view = _midi_rows308(result, mode)
        if view is not result and _same_copies308(view):
            view["shared_copy_same_at"] = ["before_submit", "after"]
            del view["shared_copy_before_submit"], view["shared_copy_after"]
    except (MemoryError, TypeError, LookupError, ValueError, ArithmeticError, AttributeError):
        return result
    return view


def _midi_rows308(result: Any, mode: str) -> Any:
    """Shorten only redundant success echoes. Keep the native request, order and any atypical row."""
    if mode not in ("summary", "ids") or not isinstance(result, dict) or result.get("status") != "applied":
        return result
    if "controls_added" in result:
        # Mixed Cubase 16 additions keep separate, ordered result sets. Project both
        # together or neither. The full step result stays available for later references.
        return _joint_midi_receipt(result, mode)
    rows = result.get("added")
    if not isinstance(rows, list) or result.get("error") or result.get("ok") is False:
        return result
    try:
        risk = receipt(result)
        if risk.hold or risk.partial or result.get("result_unknown"):
            return result
        native307 = result.get("native_path") == "apply_16_midi_edit"
        observed307 = native307 and _observed307(result)
        if native307 and result.get("added_truncated") and "insert_status" not in result:
            return _compose_preview307(result, rows, mode)
        ids = []
        exceptions = []
        # finish_curves certifies only requested indices. A partial count cannot
        # identify which curves were requested. Keep those after-images intact.
        shapes = None
        if (result.get("native_path") == "apply_16_midi_edit" and result.get("insert_status") == "applied"
                and type(result.get("curves_verified")) is int and result["curves_verified"] == len(rows)
                and not result.get("added_truncated") and not result.get("event_readback")
                and not result.get("failed_stage") and not result.get("do_not_replay")
                and "added_curve_shapes" not in result and "controls_added_curve_shapes" not in result):
            shapes = {}
        # With no curve pass, these are actual native shapes, not evidence
        # that a requested curve edit ran. Keep partial curve passes intact.
        elif (observed307 and not result.get("added_truncated")
              and not any(k in result for k in ("curves_verified", "insert_status", "curve_edit", "curve_history",
                                                "added_curve_shapes", "controls_added_curve_shapes"))):
            shapes = {}
        for index, row in enumerate(rows):
            if not isinstance(row, dict) or not isinstance(row.get("id"), (str, int)) or not row["id"]:
                return result
            ids.append(row["id"])
            # Keep mapping/tick deltas, clamping, warnings and all future unrecognised metadata.
            start = row.get("start")
            if not _ordinary_event(row) or (isinstance(start, dict) and set(start) != {"project_tick"}):
                if observed307 and "release_velocity" in row and _release_echo307(row):
                    continue
                if shapes is not None and (shape := _simple_curve16(row)):
                    shapes.setdefault(shape, []).append(index)
                else:
                    exceptions.append({"index": index, "event": row})
        if len(set(ids)) != len(ids):
            return result
        out = {k: v for k, v in result.items() if k != "added"}
        out["added_count"] = len(rows)
        if mode == "ids":
            out["added_ids"] = ids
        elif observed307 and not result.get("added_truncated") and "new_event_ids" in result:
            # The native list follows Part order, added_ids follows input order.
            # In ids mode preserve both contracts. Summary may drop a proven
            # duplicate set only. Do not discard ambiguity or an extra ID.
            if not _same_ids307(result["new_event_ids"], ids):
                return result
            out.pop("new_event_ids")
        if shapes:
            # Preserve exact shape and zero-based input order, even across mixed CC/lane shapes.
            uniform = len(shapes) == 1 and len(next(iter(shapes.values()))) == len(rows)
            out["added_curve_shapes"] = {"all": next(iter(shapes))} if uniform else {"indices": shapes}
        if exceptions:
            out["event_details"] = exceptions
        return out
    except MemoryError:
        return result


def _joint_midi_receipt(result: dict, mode: str) -> dict:
    try:
        notes, cc, announced = result.get("added"), result["controls_added"], result.get("new_event_ids")
        if (not all(isinstance(items, list) and items for items in (notes, cc, announced))
                or len(notes) != result.get("note_rows_requested") or len(cc) != result.get("control_rows_requested")
                or len(cc) != result.get("controls_added_count") or result.get("added_truncated")):
            return result
        main = {k: v for k, v in result.items() if k != "controls_added"}
        # Reuse the single-class anomaly checks. Compact only when all IDs agree.
        a = _midi_rows308(main, "ids")
        b = _midi_rows308({**main, "added": cc}, "ids")
        if "added" in a or "added" in b:
            return result
        ids = a["added_ids"] + b["added_ids"]
        if len(ids) != len(announced) or len(set(ids)) != len(ids) or set(ids) != set(announced):
            return result
        a.pop("new_event_ids")
        if mode == "ids":
            a["controls_added_ids"] = b["added_ids"]
        else:
            a.pop("added_ids")
        if "added_curve_shapes" in b and "added_curve_shapes" not in main:
            a["controls_added_curve_shapes"] = b["added_curve_shapes"]
        if "event_details" in b:
            a["control_event_details"] = b["event_details"]
        return a
    except (MemoryError, TypeError, KeyError):
        return result


def project(result: Any, fields: list[str] | None) -> Any:
    if not fields or not isinstance(result, dict):
        return result
    out: dict[str, Any] = {}
    missing = []
    for f in fields:
        try:
            out[f] = lookup(result, f, f)
        except StepFailed:
            missing.append(f)
    keep = ALWAYS_KEEP
    if "automation_note" in result or "write_channels" in result or result.get("automation_may_be_written") is True:
        keep += ("automation_note", "automation_write_on", "automation_may_be_written", "write_channels", "write_channel_ids")
    if result.get("do_not_replay") is True:
        keep += ("automatic_retry_allowed", "failed_outcome", "request_id", "request_ids", "result_unknown")
    if "native_score_changes" in result:
        keep += ("native_score_changes",)
    if "copy_coverage" in result:
        # This is a compact warning, not a second copy of the event rows.
        keep += ("copy_coverage", "events_verified", "events_unverified", "events_not_copied")
    if "playback_pause" in result or "playback_resume" in result:
        keep += ("playback_pause", "playback_resume", "export_submitted",
                 "stopped_for_export_and_resumed_playback")
    if "export_diagnosis" in result:
        keep += ("export_diagnosis", "hint", "failure", "state", "job_id", "request_id", "render")
    for key in keep:
        if key in result and key not in out:
            out[key] = result[key]
    if missing:
        out["missing_fields"] = missing
    return out


# ----------------------------------------------------------------------------------------------- runner

Validate = Callable[[str, dict[str, Any], bool], tuple[str, dict[str, Any]]]
Call = Callable[[str, dict[str, Any]], Awaitable[Any]]
Guard = Callable[[str, dict[str, Any]], dict[str, Any] | None]
Progress = Callable[[int, int, str], Awaitable[None]]


def _expand(step: BatchStep, for_each: dict[str, list[Any]] | None) -> list[tuple[dict[str, Any], dict[str, Any]]]:
    """[(args for one call, the per-call values)]"""
    if not for_each:
        return [(dict(step.args), {})]
    n = len(next(iter(for_each.values())))
    calls = []
    for j in range(n):
        vary = {k: v[j] for k, v in for_each.items()}
        calls.append(({**step.args, **vary}, vary))
    return calls


def plan(steps: list[BatchStep], validate: Validate, guard: Guard | None = None) -> list[dict[str, Any]]:
    """Check every step before anything runs. Returns the plan; raises BatchInvalid listing every problem."""
    problems: list[str] = []
    out: list[dict[str, Any]] = []
    seen: dict[str, int] = {}
    total = 0
    if len(steps) > MAX_STEPS:
        problems.append(f"at most {MAX_STEPS} steps per batch (got {len(steps)})")
    for i, step in enumerate(steps):
        sid = step.id or str(i)
        label = f"step {i} ({step.tool})"
        if not re.fullmatch(_ID, sid):
            problems.append(f"{label}: id must be a short name like 'load' (letters, digits, _ or -)")
        elif sid.isdigit() and sid != str(i):
            problems.append(f"{label}: a numeric id must equal the step index {i}")
        if sid in seen:
            problems.append(f"{label}: duplicate id '{sid}'")
        refs = find_refs(step.args, seen) | find_refs(step.for_each, seen)
        for ref in sorted(refs):
            if ref not in seen:
                problems.append(f"{label}: ${{{ref}...}} must name an EARLIER step (by id or index)")
        count = 1
        static_each: dict[str, list[Any]] | None = None
        if step.for_each:
            lists = {k: v for k, v in step.for_each.items() if isinstance(v, list)}
            for k, v in step.for_each.items():
                if not isinstance(v, list) and not (isinstance(v, str) and REF_RE.fullmatch(v)):
                    problems.append(f"{label}: for_each['{k}'] must be a list or one whole ${{ref}} to a list")
            lengths = {len(v) for v in lists.values()}
            if len(lengths) > 1:
                problems.append(f"{label}: for_each lists differ in length {sorted(lengths)}")
            if lists and len(lists) == len(step.for_each) and len(lengths) == 1:
                static_each = lists
                count = lengths.pop()
        total += count
        try:
            name, _ = validate(step.tool, {**step.args, **{k: None for k in step.for_each}}, True)
        except ValueError as exc:
            problems.append(f"{label}: {exc}")
            name = step.tool
        else:
            if not refs and (not step.for_each or static_each is not None):
                for args, vary in _expand(step, static_each):
                    try:
                        _, checked = validate(step.tool, args, False)
                        if guard is not None:
                            guard(name, checked)
                    except Exception as exc:  # noqa: BLE001 - every problem is reported, nothing has run
                        where = f" for {vary}" if vary else ""
                        problems.append(f"{label}{where}: {exc}")
                        break
        out.append({"step": i, "id": sid, "tool": name, "calls": count, "refs": sorted(refs), "always": step.always})
        seen[sid] = i
        seen.setdefault(str(i), i)
    if total > MAX_CALLS:
        problems.append(f"the batch expands to {total} calls; at most {MAX_CALLS} per batch")
    if problems:
        raise BatchInvalid(problems)
    return out


def _plannable_run(steps: list[BatchStep], start: int, validate: Validate, guard: Guard | None,
                   plannable: Callable[[str, dict[str, Any]], bool], planned=None) -> list[tuple[tuple[int, int], str, dict[str, Any]]]:
    """d40: the calls of consecutive steps from `start` that can go to Cubase as one set: no refs (nothing waits for
    an earlier result), not `always`, every expanded call plannable. Validation problems end the run (the normal path
    reports them at their step)."""
    out: list[tuple[tuple[int, int], str, dict[str, Any]]] = []
    candidates = getattr(plannable, "tool_names", None)
    for i in range(start, len(steps)):
        if candidates is not None and planned is not None and planned[i]["tool"] not in candidates:
            break
        step = steps[i]
        if (step.always or (planned is not None and planned[i].get("refs"))
                or find_refs(step.args) or find_refs(step.for_each)):
            break
        each = step.for_each or None
        if each is not None and (not all(isinstance(v, list) and v for v in each.values())
                                 or len({len(v) for v in each.values()}) != 1):
            break
        calls = []
        try:
            for j, (args, _) in enumerate(_expand(step, each)):
                name, checked = validate(step.tool, args, False)
                if guard is not None:
                    checked = guard(name, checked) or checked
                if not plannable(name, checked):
                    raise ValueError("not plannable")
                calls.append(((i, j), name, checked))
        except Exception:  # noqa: BLE001 - not part of the set; the step runs normally and reports its own problem
            break
        out += calls
    return out


def plan_unknown(result):
    # The native audio planner can still return individual receipts around a failed transaction.
    return receipt(result).unknown


def plan_not_submitted(result):
    return isinstance(result, dict) and result.get("status") == "not_submitted"


async def dispatch_plan(plan_set, calls):
    """Once handed off, a missing receipt cannot justify submitting any member again."""
    try:
        return await plan_set(calls)
    except MemoryError:
        unresolved()
        message = "MemoryError while receiving a plan. Read back all targets. Do not replay this group."
        return [({"status": "incomplete", "reason": "plan_memory_error", "error": message,
                  "result_unknown": True, "plan_result_unknown": True, "group_size": len(calls)},
                 message, True) for _ in calls]


def continuation(report, project_id=None):
    """A map of original indices only. Never carry a callable or stale resolved values."""
    done, check, unsent = [], [], []
    for entry in report:
        index = entry["step"]
        if entry["status"]=="ok":
            done.append(index)
            continue
        if entry["status"]=="skipped":
            unsent.append({"step":index,"reason":"skipped"})
            continue
        items=entry.get("items") or [entry]
        each="items" in entry
        completed=0
        for j,item in enumerate(items):
            if item.get("status")=="ok":
                completed+=1
                continue
            body=item.get("result")
            if not isinstance(body,dict):
                body={}
            risk=receipt(body)
            row={"step":index}
            if each:row["item"]=j
            for k in ("request_id","receipt_id","retain_request_id","job_id"):
                if body.get(k) is not None:row[k]=str(body[k])
            if not risk.hold and (paused(body) or plan_not_submitted(body) or body.get('outcome')=='not_submitted'):
                unsent.append(dict(row,reason="not_submitted"))
            else:
                check.append(dict(row,reason="unknown" if risk.unknown else "pending" if risk.pending else "failed"))
        if completed:
            done.append({"step":index,"items":[j for j,x in enumerate(items) if x.get("status")=="ok"]})
        if each:
            tail=entry.get("not_run",0)-sum(x.get("status")=="deferred" or plan_not_submitted(x.get("result")) for x in items)
            if tail>0:
                unsent.append(dict(step=index,first_item=len(items),count=tail,reason="unexpanded_tail"))
    out=dict(completed=done,inspect=check,not_sent=unsent,automatic_replay=False)
    if project_id:out["project_id"]=project_id
    return out



def _tail_kind460(tool, expanded, is_write_call):
    """No dependency joins. The existing dispatcher still validates each row."""
    if is_write_call is None or tool in ("audio_export_render","project_copy_paste"):
        return None  # a poll can consume a job, a copy can replace the clipboard
    try:
        modes = {is_write_call(tool, args) for args, _ in expanded}
    except (KeyError, TypeError, ValueError):
        return None
    if modes == {False}:
        return "read"
    # Independent writes require existing pre-dispatch refusal proof and
    # distinct explicit targets in the same project. No alias or selection.
    if modes != {True} or tool != "track_rename":
        return None
    tracks = [str(vary.get("track","")).lower() for _,vary in expanded]
    if (len(set(tracks)) == len(tracks) and len({t.rpartition(".")[0] for t in tracks}) == 1
            and all(re.fullmatch(r"[0-9]+[.][0-9]+[.][0-9a-f]+[.][0-9a-f]+", t) for t in tracks)):
        return "distinct"
    return None


def _independent460(kind, item, body, exception, risk):
    from .cooperation import current
    turn = current()
    if (not kind or risk.hold or risk.partial or (turn and (turn.busy or turn.takeover))
            or item["status"] not in ("ok", "failed")):
        return False
    if exception is not None:
        if kind != "read":
            return False
        # A missing event reaches the SDK as ToolError, possibly wrapping
        # an ordinary lookup error. Do not consume cancellations or timeouts.
        from .mailbox import BridgeError
        seen = set()
        while exception is not None:
            native = getattr(exception, "native_reply", None)
            if isinstance(native, dict) and (receipt(native).hold or any(native.get(k) for k in (
                    "busy", "active_project_changed", "session_changed", "host_exited", "handed_back"))):
                return False
            if (id(exception) in seen or getattr(exception, "outcome", "not_submitted") != "not_submitted"
                    or any(getattr(exception,k,None) for k in ("pending_batch","result_unknown","host_busy","host_exited"))
                    or not (isinstance(exception,(ValueError, FileNotFoundError, BridgeError))
                            or type(exception).__name__ == "ToolError")):
                return False
            seen.add(id(exception))
            exception = exception.__cause__ or exception.__context__
        return True
    if not isinstance(body,dict):
        return item["status"] == "ok"
    state = receipt(body)
    collab = body.get("collaboration")
    if (state.hold or state.partial or (isinstance(collab,dict) and collab.get("pause"))
            or body.get("status") in
            ("unknown","timeout","needs_user","blocked_by_dialog","busy","not_run","unconfirmed","exited_early")
            or body.get("request_outcome") == "unknown" or body.get("receipt_released") is False
            or any(body.get(k) for k in ("busy","host_exited","handed_back","session_changed","active_project_changed",
                                          "deferred_by_user_activity","cancelled","canceled","needs_user",
                                          "state_unknown","execution_unknown","submitted_result_unknown","pending_batch"))):
        return False
    return (item["status"] == "ok" or kind == "read" and not state.no_retry or
            kind == "distinct" and state.nothing_sent)


async def run(
    steps: list[BatchStep],
    *,
    validate: Validate,
    call: Call,
    guard: Guard | None = None,
    progress: Progress | None = None,
    validate_only: bool = False,
    plannable: Callable[[str, dict[str, Any]], bool] | None = None,
    plan_set: Callable[[list[tuple[str, dict[str, Any]]]], Awaitable[list[tuple[Any, str | None, bool]]]] | None = None,
    stop_on_error: bool = False,
    is_write_call: Callable[[str, dict[str, Any]], bool] | None = None,
    midi_report: str = "full",
    parameter_reports: bool = False,
    before_run: Callable[[], Awaitable[None]] | None = None,
) -> dict[str, Any]:
    """Blind d6 (B6): after a failed step, the steps that do not use its result (no ${ref} to it or to a step skipped
    because of it) still run - the batch's independent calls are what the model asked for, and re-sending them cost a
    turn. stop_on_error=True keeps the old rule (everything after the first failure is skipped, except always=true)."""
    planned = plan(steps, validate, guard)
    total = sum(p["calls"] for p in planned)
    if validate_only:
        return {"status": "valid", "steps": planned, "calls_planned": total,
                "note": "Nothing was run. Call again without validate_only to run it."}
    if before_run is not None:
        await before_run()
    t0 = time.monotonic()
    from .transaction import current as current_txn222
    scope222 = current_txn222()
    if scope222 is not None:
        scope222._registered_places447 = {}
        scope222._step_aliases222 = {}  # only for step lists, never script return values
    results: dict[str, Any] = {}  # full results by step id and index, for refs
    report: list[dict[str, Any]] = []
    failed: dict[str, Any] | None = None
    failures: list[dict[str, Any]] = []
    completed_items: dict[str, dict[str, Any]] = {}
    blocked: set[str] = set()  # ids and indexes of steps that failed or were skipped
    calls_run = calls_ok = 0
    pre: dict[tuple[int, int], int] = {}  # positions in the last set sent ahead
    outcomes = []
    risk = Receipt()
    for i, (step, info) in enumerate(zip(steps, planned)):
        entry: dict[str, Any] = {"step": i, "id": info["id"], "tool": info["tool"]}
        report.append(entry)
        # An already submitted plan is independent of the stop-on-error policy for future steps.
        ahead = outcomes[pre[i, 0]] if (i, 0) in pre else None
        sources = results
        uses = blocked.intersection(info["refs"]) if blocked else set()
        if uses and completed_items and (step.always or not stop_on_error):
            available = _available_items(step, uses, completed_items)
            if available:
                sources = {**results, **available}
                uses.difference_update(available)
        if failed is not None and not step.always and not (ahead and ahead[2]):
            uses = sorted(uses)
            if stop_on_error or uses:
                entry["status"] = "skipped"
                entry["skipped_because"] = (f"uses the result of step(s) {uses}" if uses else "stop_on_error=true")
                blocked.update({info["id"], str(i)})
                continue
        try:
            each = None
            if step.for_each:
                each = {k: resolve(v, sources, info["refs"]) for k, v in step.for_each.items()}
                bad = [k for k, v in each.items() if not isinstance(v, list)]
                if bad or len({len(v) for v in each.values()}) != 1:
                    raise StepFailed(f"for_each values must resolve to lists of equal length ({bad or 'lengths differ'})")
                if not next(iter(each.values())):
                    # No call, no use of an implicit target, no resolution of
                    # unused args. A following step may reference the empty list.
                    full = {"items": [], "calls_run": 0, "no_change": True}
                    entry.update(status="ok", **full)
                    results[info["id"]] = results[str(i)] = full
                    continue
                if calls_run + len(next(iter(each.values()))) > MAX_CALLS:
                    raise StepFailed(f"the batch would exceed {MAX_CALLS} calls")
            resolved_args = resolve(step.args, sources, info["refs"])
            resolved_view = {k: v for k, v in resolved_args.items() if find_refs(step.args.get(k))}
            expanded = _expand(step.model_copy(update={"args": resolved_args}), each)
            if plan_set is not None and plannable is not None and failed is None and ahead is None:
                group = _plannable_run(steps, i, validate, guard, plannable, planned)
                if len(group) >= 2:
                    # Allocate the lookup before submitting. Never reconstruct or resend a lost plan.
                    calls = [(n, a) for _, n, a in group]
                    pre = {key: idx for idx, (key, _, _) in enumerate(group)}
                    outcomes = await dispatch_plan(plan_set, calls)
        except (StepFailed, MemoryError) as exc:
            why = str(exc) or type(exc).__name__
            entry.update(status="failed", error=why)
            failures.append({"step": i, "id": info["id"], "tool": info["tool"], "error": why})
            failed = failed or failures[-1]
            blocked.update({info["id"], str(i)})
            continue
        if resolved_view:
            entry["resolved"] = resolved_view
        items: list[dict[str, Any]] = []
        full_items: list[Any] = []
        step_failed = None
        tail_kind460 = None
        for j, (args, vary) in enumerate(expanded):
            item: dict[str, Any] = {"with": vary} if vary else {}
            raised460 = None
            if progress is not None:
                verb = info["tool"]
                if verb == "audio_export_render" and args.get("action") == "mixdown_start":
                    verb += " · synchronous mixdown, observe via mixdown_status"
                try:
                    await progress(calls_run, total, f"step {i} {verb} ({calls_run}/{total} sent)")
                except MemoryError:
                    pass  # advisory only, including for calls sent ahead
            calls_run += 1
            # A 16 compose without CC also takes receipt. Keep the
            # unprojected result for references, just like the mixed insert.
            midi_insert = info["tool"] in MIDI_INSERTS or info["tool"] == "midi_compose"
            parameter_step = parameter_reports and info["tool"] in PARAMETER_TOOLS
            panel_summary = (parameter_reports and info["tool"] == "kontakt_rack"
                             and args.get("controls") is not None and args.get("receipt", "summary") == "summary")
            automation_step = parameter_reports and info["tool"] == "automation_edit" and args.get("receipt") in ("ids","summary")
            compact = args.get("receipt", midi_report) if midi_insert or parameter_step or automation_step else "full"
            try:
                # a call of a set sent ahead that did not run because an earlier call of the set failed: this step
                # does not use that result (else it was skipped above), so it is sent on its own now
                prior = outcomes[pre[i, j]] if (i, j) in pre else None
                if (prior is not None and not prior[2] and failed is not None and not stop_on_error
                        and not paused(prior[0]) and not plan_not_submitted(prior[0])
                        and not receipt(prior[0]).no_retry and not risk.hold):
                    prior = None
                if prior is not None:
                    result, why_pre, ran = prior
                    if not ran:
                        calls_run -= 1
                    if why_pre is not None and failure_of(result) is None:
                        if isinstance(result, dict):
                            result = {**result, "status": "incomplete", "error": why_pre or "Planned call failed"}
                        else:
                            raise StepFailed(why_pre or "Planned call failed")
                else:
                    name, checked = validate(step.tool, args, False)
                    if guard is not None:
                        checked = guard(name, checked) or checked
                    if (midi_insert or parameter_step) and compact in ("ids", "summary"):
                        # Only project the final report. Preserve all row fields for ${id.added.0.id} etc.
                        checked = {k: v for k, v in checked.items() if k != "receipt"}
                    if automation_step:
                        # Preserve affected point rows until the references have been built.
                        checked = {**checked, "receipt": "changes"}
                    if panel_summary:
                        # Preserve the full result for reference resolution and fields.
                        checked = {**checked, "receipt": "full"}
                    start222 = len(scope222.entries) if scope222 is not None else 0
                    if scope222 is not None:
                        scope222._calling447 = (i, j)
                    try:
                        result = await call(name, checked)
                    finally:
                        if scope222 is not None:
                            scope222._calling447 = None
                    if paused(result):
                        calls_run -= 1
            except Exception as exc:  # noqa: BLE001 - ToolError/ValueError text is the model-facing error
                raised460 = exc
                message460 = str(exc) or type(exc).__name__
                step_failed = step_failed or message460
                risk.refused = False
                item.update(status="failed", error=message460)
                full_items.append(None)  # preserve indexes of already submitted later replies
            else:
                why = failure_of(result)
                if why:
                    if is_write_call is None or is_write_call(info["tool"], args):
                        risk.include(receipt(result))
                    else:
                        risk.refused = False
                    item.update(status="deferred" if paused(result) else "failed", error=why, result=result)
                    step_failed = step_failed or why
                else:
                    calls_ok += 1
                    # The fold runs after the last step. Keep only a reference to the
                    # native pass receipt for this projected row; no music data and
                    # nothing private in the response or used to resolve later args.
                    if (step.fields and isinstance(result,dict) and isinstance(result.get("curve_history"),dict)
                            and info["tool"] in ("midi_compose","midi_add_notes","midi_add_controls","midi_add_lane_points")):
                        from .transaction import current as current_txn203
                        scope203=current_txn203()
                        if scope203 is not None:
                            vars(scope203).setdefault("_curve_views203",{})[i,j]=result["curve_history"]
                    if (prior is None and scope222 is not None and scope222.fold_owners
                            and len(scope222.entries) > start222):
                        scope222._step_aliases222[i, j] = tuple(
                            scope222.fold_owners.get(k) for k in scope222.entries[start222:])
                    try:
                        if (info["tool"] == "midi_compose" and not args.get("controls") and
                                (not isinstance(result, dict) or result.get("native_path") != "apply_16_midi_edit")):
                            compact = "full"  # Cubase 15 compose and dry runs have no insert projection.
                        if (not step.fields and midi_report in ("ids","summary")
                                and info["tool"] in ("midi_edit_notes","midi_edit_controls","midi_edit_lane_points")):
                            view = _edit_copies309(result)
                        elif (parameter_reports and info["tool"]=="kontakt_rack" and
                              midi_report in ("ids","summary") and args.get("receipt")!="full" and
                              args.get("action","inspect") in ("inspect","controls") and args.get("controls") is None):
                            from .kontakt_view487 import views
                            original_panel487=result
                            result,view=views(result,args)
                            if step.fields:
                                source487=result if any("label_table" in key for key in step.fields) else original_panel487
                                view=project(source487,step.fields)
                        elif panel_summary:
                            from .host16_kpanel import _batch_views
                            result, view = _batch_views(result)
                            if step.fields:
                                view = project(result, step.fields)
                        elif (automation_step or parameter_step or midi_insert) and compact in ("ids","summary") and isinstance(result,dict):
                            # A visible added_ids / parameter_table must resolve as
                            # well as the full added / parameters it came from.
                            if automation_step:
                                from .automation_views import write_view, compact_points458
                                if "points" in result and (args.get("detail") or result.get("points_scope") != "affected"):
                                    # Keep affected references separate from the entire lane
                                    # even if the second formatting pass fails.
                                    lane_result = result
                                    result = {k:v for k,v in result.items() if k not in ("points","points_ids","points_scope")}
                                    result["points_unavailable"] = True
                                    result = write_view(lane_result, args.get("action"), "changes",
                                                        point_id_arg=args.get("point_id"), point_ids=args.get("point_ids"))
                                view = compact_points458(dict(result), compact)
                            elif parameter_step:
                                view = parameter_receipt(result, compact, writing=info["tool"] == "plugin_parameters_set")
                            else:
                                view = midi_receipt(result, compact)
                            if view is not result:
                                combined = {**view, **result}
                                if (parameter_step and info["tool"] == "plugin_parameters_set"
                                        and compact == "summary" and "native_write_requests" in view):
                                    # The write summary can add per-row units and IDs.
                                    combined["parameters"] = [{**shown, **raw} for shown,raw in
                                                              zip(view["parameters"],result["parameters"],strict=True)]
                                result = combined
                            if step.fields:
                                view = project(result, step.fields)
                        else:
                            view = project(result, step.fields) if step.fields else midi_receipt(result, compact)
                        item.update(status="ok", result=view)
                    except Exception as exc:
                        # Only presentation runs in this block. Preserve the
                        # full, already successful receipt and all reference IDs.
                        item.update(status="ok", result=result, projection_error=type(exc).__name__)
                full_items.append(result)
            items.append(item)
            # Always account for items already submitted. Never resend a plan member.
            if step_failed and not ((i, j + 1) in pre and outcomes[pre[i, j + 1]][2]):
                if stop_on_error or each is None or j + 1 == len(expanded) or (i,j) in pre or (i,j+1) in pre:
                    break
                if tail_kind460 is None:
                    tail_kind460 = _tail_kind460(info["tool"], expanded, is_write_call)
                if not _independent460(tail_kind460, item, full_items[-1], raised460, risk):
                    break
        if each is not None:
            entry["items"] = items
            entry["status"] = "failed" if step_failed else "ok"
            if step_failed:
                held = items[-1]["status"] == "deferred"
                unsent = sum(x["status"] == "deferred" or plan_not_submitted(x.get("result")) for x in items)
                entry["not_run"] = len(next(iter(each.values()))) - len(items) + int(unsent)
                if held:
                    entry.update(status="deferred", resume_at=len(items) - 1)
            full: Any = {"items": full_items}
        else:
            entry.update(items[0])
            full = full_items[0] if full_items else None
        if step_failed:
            if each is not None and entry["status"] == "failed" and not risk.hold:
                done = _CompletedItems460((str(j), full_items[j]) for j, row in enumerate(items) if row["status"] == "ok")
                if done:
                    completed_items[info["id"]] = completed_items[str(i)] = done
            failures.append({"step": i, "id": info["id"], "tool": info["tool"], "error": step_failed})
            failed = failed or failures[-1]
            blocked.update({info["id"], str(i)})
        else:
            results[info["id"]] = full
            results[str(i)] = full
    out: dict[str, Any] = {
        "status": "completed" if failed is None else "incomplete",
        "calls_run": calls_run,
        "calls_ok": calls_ok,
        "elapsed_seconds": round(time.monotonic() - t0, 3),
        "steps": report,
    }
    if failed is not None:
        skipped = [e["step"] for e in report if e.get("status") == "skipped"]
        out.update(
            error=f"step {failed['step']} ({failed['tool']}) failed: {failed['error']}",
            failed_step=failed["step"],
            skipped_steps=skipped,
            note=("Completed steps remain applied. Check the failure and any skipped steps before continuing."
                  if stop_on_error else
                  "Independent steps could run. Keep completed changes and check every failed or skipped step."),
        )
        out["failed_steps"] = [f["step"] for f in failures]
        deferred = [e["step"] for e in report if e.get("status") == "deferred"]
        if deferred:
            if failed["step"] in deferred:
                out["error"] = f"step {failed['step']} ({failed['tool']}) deferred: {failed['error']}"
            out["deferred_steps"] = deferred
            out["note"] = ("Deferred calls were not sent. Prior writes stay. For each list resume at resume_at "
                           "(zero based), after checking the affected targets. Do not repeat completed items.")
        from .cooperation import current
        turn = current()
        out["continuation"] = continuation(report, turn.project_id if turn else None)
        if risk.no_retry:
            note = risk.advice()
            if risk.nothing_sent and any("items" in entry and entry.get("status") not in ("ok", "skipped")
                                         for entry in report):
                note = ("The refused item was not submitted. "
                        + ("Only that item can be sent again. " if risk.resend else "")
                        + "Use step and item indices in continuation.not_sent. "
                          "Keep completed items. Do not repeat the whole for_each or batch.")
            out.update(risk.flags(), note=note)
        if len(failures) > 1:
            out["errors"] = [f"step {f['step']} ({f['tool']}): {f['error']}"[:400] for f in failures]
    return out
