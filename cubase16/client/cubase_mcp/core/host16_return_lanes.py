"""Instrument return envelopes on 16. Only the original class's scoped owner may be used.

The original instrument state and its replacement are handled by host16_swap.
An envelope may already be there when the original instrument is back. Never
replace it, even if different. Do not follow a plugin_id alias across this read.
"""
from __future__ import annotations

from ..adapters import synth_return_lanes as common
from . import batch_scope, host16_instrument_lane as lanes
from .host16_session import FIRST_PLUGIN_KEY, Turn
from .mailbox import BridgeError, ModalDialogUp


class _Reader:
    """Use the same project and SDK ladder. Leave the outer action's turn unchanged."""

    def __init__(self, session, pid):
        self.session, self.turn = session, Turn("automation_read", plugin_id=pid)

    def __getattr__(self, name):
        return getattr(self.session, name)


def _read(session, pid, key):
    from ..facade import _PLUGIN_ID_RE
    parsed = _PLUGIN_ID_RE.fullmatch(pid or "")
    if not parsed or parsed["kind"] != "instrument":
        raise ValueError("Expected an explicit instrument instance.")
    if not parsed["ch"].startswith(session.project.id + "."):
        raise RuntimeError("The active project changed before reading the instrument automation.")
    answer = lanes.read(_Reader(session, pid), parsed, key, for_return=True)
    if answer is None:
        raise ValueError("The instrument automation reader is not available on this build.")
    return answer


def _frame(raw, base, row, key, eligible):
    """Keep only what is required to encode or compare a 15-format return envelope."""
    from .host16_plugin_curve import _encoded
    points = base["points"]
    ids = [p.get("point_id") for p in points]
    if (not lanes._token(raw.get("lane_ref")) or raw.get("points_error")
            or raw.get("points_incomplete_reason") or len(set(ids)) != len(points)
            or not all(map(lanes._token, ids))):
        raise ValueError("Incomplete lane or ambiguous point identity.")
    if points and (not base["seconds_qualified"] or base["value_unit"] != "SDK_normalized"
                   or (base.get("value_codec") or {}).get("served") is not True):
        raise ValueError("Cannot reconstruct the lane without project seconds and the SDK value codec.")
    for p in points:
        if not all(lanes.R._num(p.get(k)) for k in ("context_scalar_time", "native_raw_value", "normalized")):
            raise ValueError("A point is missing its native time or value.")
        p.update(editable=p.get("generic_property_store_token") == "0"
                 and p.get("generic_property_contents_verified", True) is True,
                 shape_parameters=p.get("shape_xyw"))
        if row["step_count"]:
            # Stored steps can be fractional on old lanes. A new native insertion snaps;
            # do not advertise a reproducible point if that would change the heard value.
            _, played = _encoded(p["normalized"], row["step_count"])
            if abs(played - p["normalized"]) > 1.2e-7:  # common._same, incl. binary32 roundoff
                raise ValueError("This stored value would snap to a different step during restore.")
        elif not 0 <= p["native_raw_value"] <= 1:
            p["stored_value_out_of_range"] = p["native_raw_value"]
    out = dict(parameter_id=key, lane_exists=True, points=points, revision=raw["frame"],
               track_ref=raw["track_ref"], lane_ref=raw["lane_ref"], writer_eligible=eligible,
               current_controller_value=row)
    if row["step_count"]:
        out["steps"] = row["step_count"] + 1
    return out


def _read_error(exc):
    # A real handoff, modal window or uncertain command is not an unsupported lane.
    if (isinstance(exc, ModalDialogUp) or getattr(exc, "outcome", None) == "unknown"
            or getattr(exc, "busy", False) or getattr(exc, "receipt_pending", False)
            or getattr(exc, "pending_batch", None) or "busy" in str(exc).casefold()
            or "instance changed or incomplete SDK read or controller identity" in str(exc)
            or any(reason in str(exc) for reason in lanes._CHANGED)):
        raise exc
    return str(exc)


def _groups(entries):
    # Alias no controller data across phases. Bound temporary native frames,
    # not the number of saved lanes or points in a single envelope.
    batch, n = [], 0
    for entry in entries:
        size = entry["point_count"] or 0
        if batch and (len(batch) == 256 or n + size > 4096):
            yield batch
            batch, n = [], 0
        batch.append(entry)
        n += size
    if batch:
        yield batch


def _capture_page(s, parsed, entries, info, out, checkpoint):
    from . import param_display
    pid = s.turn.plugin_id
    _, form = lanes._forms(s, True)
    pending = []
    for entry in entries:
        n, key = entry["point_count"], entry["parameter_id"]
        if n == 0:
            continue
        item = dict(parameter_id=key, title=entry["title"], count=n)
        if checkpoint:
            checkpoint()
        try:
            if n is None or not entry["writer_eligible"]:
                raise ValueError("No complete, writable source lane.")
            raw, present = lanes._lookup(s, parsed, FIRST_PLUGIN_KEY + key)
            if (not present or raw["lane_ref"] != entry["lane_ref"] or raw["track_ref"] != info["track_ref"]):
                raise RuntimeError("The source automation changed during capture. No instrument was replaced.")
            pending.append((item, raw))
        except (ValueError, KeyError, TypeError, BridgeError) as exc:
            out["skipped"].append(dict(item, reason=_read_error(exc)))
    if not pending:
        return
    if checkpoint:
        checkpoint()
    # Verify the exact same instance *after* all point walks. The older
    # instrument_lane=1 operation accepts a single parameter only.
    ids = ",".join(str(item["parameter_id"]) for item, _ in pending)
    try:
        sdk = lanes._controller(s, f"{param_display._head(s.project, pid)}:ids={ids}", form)
    except (ValueError, KeyError, TypeError, BridgeError) as exc:
        why = _read_error(exc)
        out["skipped"].extend(dict(item, reason=why) for item, _ in pending)
        return
    if sdk["parameter_count"] != info["parameter_count"]:
        raise RuntimeError("The controller changed during automation capture. No instrument was replaced.")
    for (item, raw), meta in zip(pending, sdk["parameters"], strict=True):
        key = item["parameter_id"]
        try:
            lane = lanes._confirmed(s, pid, key, FIRST_PLUGIN_KEY + key, raw, True,
                                    {**sdk, "parameters": [meta]}, form, for_return=True)
            if len(lane["points"]) != item["count"] or lane["current_controller_value"]["title"] != item["title"]:
                raise RuntimeError("The source automation changed during capture. No instrument was replaced.")
            if not lane["writer_eligible"]:
                raise ValueError("The controller no longer exposes a writable parameter.")
            points = common._points(lane)
            for point in points:
                common._input(point)
            out["lanes"].append(dict(item, points=points))
        except (ValueError, KeyError, TypeError, BridgeError) as exc:
            out["skipped"].append(dict(item, reason=_read_error(exc)))


def capture(session16, pid, checkpoint):
    """Store only reproducible published parameter lanes. No assignment or R/W write."""
    out = dict(lanes=[], skipped=[], uncheckable=0)
    if checkpoint:
        checkpoint()
    with batch_scope.fresh_reads():
        try:
            info = _read(session16, pid, None)
        except (ValueError, BridgeError, KeyError, TypeError) as exc:
            out.update(uncheckable=1, inventory_error=_read_error(exc))
            return out
        out["uncheckable"] = info["lanes_not_checkable"]
        if info.get("uncovered_tracks"):
            out["uncovered_tracks"] = info["uncovered_tracks"]
        from ..facade import _PLUGIN_ID_RE
        s, parsed = _Reader(session16, pid), _PLUGIN_ID_RE.fullmatch(pid)
        entries = info["automated_parameters"]
        _, single = lanes._forms(s, True)
        for group in (([q] for q in entries) if single else _groups(entries)):
            _capture_page(s, parsed, group, info, out, checkpoint)
    return out


def _points(item):
    """Translate saved seconds and SDK values to the same public points as an explicit edit."""
    from ..facade import AgentAutomationPointInput
    points = []
    steps = item["points"][0].get("steps")
    for p in item["points"]:
        if p.get("steps") != steps:
            raise ValueError("Inconsistent step counts on one automation lane.")
        v = common._input(p)
        points.append(AgentAutomationPointInput(project_seconds=p["project_seconds"], normalized=v.normalized,
                                                curve_shape=v.curve_shape, bezier_xyw=v.bezier_xyw))
    return points


def _write(studio, pid, key, action, row, checkpoint, **kw):
    from . import host16_automation_rows as rows
    from .host16_plugin_lane import features
    flags = features(studio._only)
    if (not rows.available(studio._only, "automation_edit", (), {})
            or flags.get("instrument") is not True or flags.get("lane_identity") is not True
            or flags.get("parameter_route_confirmed") is False):
        return dict(error="The scoped instrument automation writer is not available on this build.")
    row["last_action"] = action
    result = studio.automation_edit("plugin_parameter", action, plugin_id=pid, parameter_id=key,
                                    checkpoint=checkpoint, step_mode="native", **kw)
    if not isinstance(result, dict):
        return dict(error="No automation receipt. Do not replay.", result_unknown=True)
    ids = row.setdefault("request_ids", [])
    for reply in [result, *(result.get("batches") or [])]:
        if isinstance(reply, dict):
            rid = reply.get("insert_request_id") or reply.get("request_id")
            if rid is not None and str(rid) not in ids:
                ids.append(str(rid))
    done = ("created", "already_present") if action == "ensure_lane" else ("applied",)
    expected = lanes._matches(result, plugin_id=pid, parameter_id=key)
    if (result.get("status") not in done or not expected or result.get("outcome") in
            ("unknown", "not_submitted", "partially_applied", "applied_pending", "rolled_back")
            or any(result.get(k) for k in ("result_unknown", "receipt_pending", "busy", "error", "uncertain_operation"))):
        detail = dict(result)
        if not expected and result.get("status") in done:
            detail.update(result_unknown=True, error="The automation receipt does not identify this parameter.")
        if detail.get("outcome") == "unknown":
            detail["result_unknown"] = True
        detail["error"] = detail.get("error") or "Automation change not confirmed."
        return detail
    if action == "ensure_lane":
        row["lane_creation"] = result["status"]
    return None


def _restore_one(studio, pid, item, row, checkpoint):
    key = item["parameter_id"]
    wanted, steps = item["points"], item["points"][0].get("steps")

    def read():
        if checkpoint:
            checkpoint()
        return studio._on_session(lambda s: _read(s, pid, key))

    def matches(lane):
        meta = lane["current_controller_value"]
        if item["title"] and meta["title"] != item["title"]:
            row.update(status="different_parameter", observed_title=meta["title"])
            return False
        if steps != (meta["step_count"] + 1 if meta["step_count"] else None):
            row.update(status="incompatible_lane", observed_step_count=meta["step_count"])
            return False
        return True

    lane = read()
    if not matches(lane):
        return
    if not lane["lane_exists"]:
        # A missing lane has no revision. Ensure only the lane, then check for a
        # concurrent edit before asking to insert anything. Never use blind auto-create.
        failure = _write(studio, pid, key, "ensure_lane", row, checkpoint)
        if failure:
            return failure
        lane = read()
        if not lane["lane_exists"]:
            return dict(error="The newly ensured lane was not found.")
        if not matches(lane):
            return
    initial = bool(lane["points"])
    if not initial:
        if not lane["writer_eligible"]:
            row.update(status="incompatible_lane")
            return
        before = lane
        failure = _write(studio, pid, key, "add_points", row, checkpoint,
                         points=_points(item), expected_revision=before["revision"])
        if failure:
            return failure
        lane = read()
        if (not lane["lane_exists"] or lane["lane_ref"] != before["lane_ref"]
                or lane["track_ref"] != before["track_ref"] or not matches(lane)):
            return dict(error="The lane identity changed during automation restore.")
    row.update(actual_count=len(lane["points"]), revision=lane["revision"])
    try:
        same = common._same(wanted, common._points(lane))
    except (ValueError, KeyError, TypeError) as exc:
        same = False
        row.update(reason=str(exc))
    if initial:
        row.update(status="already_present" if same else "existing_points_preserved")
    elif same:
        row.update(status="restored")
    else:
        return dict(error="Automation readback differs. No second write was sent.")


def restore(studio16, pid, snapshot, checkpoint, result):
    """Keep the sound result. No per-point calls, retries, destructive replacement or R/W changes."""
    report = result["automation_return"] = common.summary(snapshot)
    result["automation_restore_verified"] = False
    for name in ("inventory_error", "uncovered_tracks"):
        if snapshot.get(name):
            report[name] = snapshot[name]
    observations = report["observations"] = [
        dict(parameter_id=item["parameter_id"], title=item["title"], expected_count=item["count"],
             status="not_attempted") for item in snapshot["lanes"]]
    row = {}
    try:
        with batch_scope.fresh_reads():
            for item, row in zip(snapshot["lanes"], observations, strict=True):
                failure = _restore_one(studio16, pid, item, row, checkpoint)
                if failure:
                    common._failed(result, row, failure)
                    return
        if snapshot["skipped"] or any(row["status"] not in ("restored", "already_present") for row in observations):
            common._failed(result, {}, dict(error="Check automation_return for the retained or unsupported lanes."))
        else:
            result["automation_restore_verified"] = not snapshot["uncheckable"]
    except (RuntimeError, ValueError, OSError, KeyError, TypeError) as exc:
        detail = dict(error=str(exc))
        if getattr(exc, "outcome", None) == "unknown":
            detail["result_unknown"] = True
        if isinstance(exc, ModalDialogUp) or getattr(exc, "busy", False):
            detail["busy"] = True
        if getattr(exc, "request_id", None) is not None:
            detail["request_id"] = str(exc.request_id)
        common._failed(result, row, detail)
