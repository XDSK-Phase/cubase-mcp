"""Opt-in instrument returns. Restore only published VST lanes on the same sound.

A VST3 preset does not include Cubase's track envelope points. Keep seconds,
normalized values and curve shape on the private return manifest, separately.
A new or non-matching populated lane is never cleared.
"""
from __future__ import annotations

from math import isclose

from ..core import automation as a, batch_scope
from ..core.host import active_project


def _points(lane):
    data = []
    for p in lane["points"]:
        if not p.get("editable") or "stored_value_out_of_range" in p:
            raise ValueError("Point carries extra data or an out-of-range value.")
        shape = p.get("curve_shape")
        if shape is None and "steps" not in lane:
            raise ValueError("Cannot reconstruct an unrecognized automation shape.")
        item = dict(project_seconds=p["project_seconds"], normalized=p["normalized"],
                    curve_shape=shape)
        if shape == "bezier":
            item["bezier_xyw"] = list(p["shape_parameters"])
        if "steps" in lane:
            item["steps"] = lane["steps"]
        data.append(item)
    return data


def _input(p):
    return a.PluginAutomationPointInsert(
        position=a.ProjectSeconds(project_seconds=p["project_seconds"]), normalized=p["normalized"],
        curve_shape=None if p.get("steps") else p.get("curve_shape"),
        bezier_xyw=tuple(p["bezier_xyw"]) if "bezier_xyw" in p else None)


def capture(session, project, pid, checkpoint):
    info = a.read_plugin_automation_lanes(session, project, pid, checkpoint=checkpoint)
    rows, skipped = [], []
    for entry in info["automated_parameters"]:
        n = entry["point_count"]
        if n == 0:
            continue
        key = entry["parameter_id"]
        row = dict(parameter_id=key, title=entry["title"], count=n)
        try:
            if n is None or not entry["writer_eligible"]:
                raise ValueError("No complete, writable source lane.")
            lane = a.read_plugin_automation_points(session, project, pid, key)
            if n != len(lane["points"]):
                raise RuntimeError("The source automation changed before capture. No instrument was replaced.")
            data = _points(lane)
            for p in data:
                _input(p)
            rows.append(dict(row, points=data))
        except ValueError as exc:
            skipped.append(dict(row, reason=str(exc)))
    return dict(lanes=rows, uncheckable=info["lanes_not_checkable"], skipped=skipped)


def summary(snapshot):
    return dict(lanes=len(snapshot["lanes"]), points=sum(i["count"] for i in snapshot["lanes"]),
                skipped=snapshot["skipped"], uncheckable=snapshot["uncheckable"])


def validate(snapshot):
    seen = set()
    for item in snapshot["lanes"]:
        key = item["parameter_id"]
        if (type(key) is not int or key in seen or not item["points"]
                or len(item["points"]) != item["count"]):
            raise ValueError("Invalid instrument return automation snapshot.")
        seen.add(key)
        for p in item["points"]:
            _input(p)


def _same(want, actual):
    if len(want) != len(actual):
        return False
    for w, v in zip(want, actual):
        if w.keys() != v.keys():
            return False
        if any(w.get(k) != v.get(k) for k in ("curve_shape", "steps")):
            return False
        if (not isclose(w["project_seconds"], v["project_seconds"], rel_tol=0, abs_tol=1e-8)
                or not isclose(w["normalized"], v["normalized"], rel_tol=0, abs_tol=1.2e-7)):
            return False
        if "bezier_xyw" in w and any(abs(x-y) > 1.2e-7 for x, y in zip(w["bezier_xyw"], v["bezier_xyw"], strict=True)):
            return False
    return True


def _failed(result, row, detail):
    row.update(status="incomplete", error=detail.get("error", "Automation change not confirmed."))
    for name in ("request_id", "result_unknown", "receipt_id", "receipt_pending", "busy"):
        if detail.get(name) is not None:
            row[name] = detail[name]
            result[name] = detail[name]
    result.update(status="incomplete", failed_stage="automation", automatic_retry_allowed=False,
                  error="Instrument preset applied, automation not fully restored. " + row["error"])


def restore(studio, pid, snapshot, checkpoint, result):
    report = result["automation_return"] = summary(snapshot)
    report["observations"] = outcomes = []
    if not snapshot["lanes"]:
        if snapshot["skipped"]:
            _failed(result, {}, {"error": "Original automation includes unsupported lanes."})
        return
    current = {}
    try:
        with batch_scope.fresh_reads(), studio.mailbox.session() as session:
            project = active_project(session)
            if not pid.startswith(project.id + "."):
                raise ValueError("Active project changed.")
            info = a.read_plugin_automation_lanes(session, project, pid, checkpoint=checkpoint)
            existing = {i["parameter_id"]: i for i in info["automated_parameters"]}
            for item in snapshot["lanes"]:
                key, title = item["parameter_id"], item["title"]
                current = dict(parameter_id=key, title=title, expected_count=item["count"])
                outcomes.append(current)
                if checkpoint:
                    checkpoint()
                entry = existing.get(key)
                if entry is None:
                    created = a.ensure_plugin_automation_lane(session, project, pid, key, checkpoint=checkpoint)
                    if created["status"] not in ("created", "already_present"):
                        _failed(result, current, created)
                        return
                elif title and entry["title"] != title:
                    current.update(status="different_parameter")
                    continue
                lane = a.read_plugin_automation_points(session, project, pid, key)
                if not lane["points"]:
                    if not lane["editable"] or item["points"][0].get("steps") != lane.get("steps"):
                        current.update(status="incompatible_lane")
                        continue
                    requested = [_input(p) for p in item["points"]]
                    write = a.add_plugin_automation_points(session, project, pid, key, lane["revision"],
                                                         requested, checkpoint=checkpoint)
                    current["request_ids"] = [b["insert_request_id"] for b in write.get("batches", [])]
                    if write["status"] != "applied" or write.get("result_unknown") or write.get("receipt_pending"):
                        _failed(result, current, write)
                        return
                    lane = a.read_plugin_automation_points(session, project, pid, key)
                    status = "restored"
                else:
                    status = "already_present"
                observed = _points(lane)
                current.update(actual_count=len(observed), revision=lane["revision"],
                               status=status if _same(item["points"], observed) else
                               "existing_points_preserved" if status == "already_present" else "readback_differs")
        result["automation_restore_verified"] = (not snapshot["skipped"] and not snapshot["uncheckable"]
            and all(o["status"] in ("restored", "already_present") for o in outcomes))
        if snapshot["skipped"] or any(o["status"] not in ("restored", "already_present") for o in outcomes):
            _failed(result, {}, {"error": "Check automation_return for the retained or unsupported lanes."})
    except (RuntimeError, ValueError, OSError, KeyError) as exc:
        detail = dict(error=str(exc), result_unknown=getattr(exc, "outcome", None) == "unknown")
        if getattr(exc, "request_id", None):
            detail["request_id"] = str(exc.request_id)
        _failed(result, current, detail)
