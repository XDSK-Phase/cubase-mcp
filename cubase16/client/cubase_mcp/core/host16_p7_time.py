"""P7: compare a 15-style tempo or meter request with Cubase 16's scoped time-base observations.
No event creation, state write, command proof, transport movement, retention or undo here.
"""
from __future__ import annotations

import math
import struct

from . import batch_scope
from .host16_reads import GRID, TEMPO, SECONDS_SOURCES
from .mailbox import BridgeError
from .music import Position, ProjectSeconds, ScoreGrid, resolve_tick
from ..musical_notation import parse_position


def _f32(value):
    return struct.unpack("<f", struct.pack("<f", value))[0]


def _bits(value):
    return struct.pack(">f", value).hex()


def _finite(value):
    return type(value) in (float, int) and math.isfinite(value)


def _reply(s, op, checkpoint):
    project = s.project
    if op not in s.only.enabled:
        raise BridgeError(f"{op} is unavailable on this bridge. No change submitted.")
    with batch_scope.fresh_reads():
        frame = s.real.call(op, checkpoint=checkpoint, defer=False)
    if not isinstance(frame, dict) or frame.get("ok") is not True:
        why = frame.get("error") if isinstance(frame, dict) else "no reply"
        raise BridgeError(f"{op} could not observe this time base ({why}). No change submitted.")
    scope = frame.get("timebase_scope")
    if (not isinstance(scope, dict) or type(scope.get("pid")) is not int or scope["pid"] != project.pid
            or not isinstance(scope.get("root"), str)
            or scope["root"].lower().lstrip("0") != project.root.lower().removeprefix("0x").lstrip("0")
            or not isinstance(scope.get("scope_epoch"), str) or not scope["scope_epoch"].isdecimal()
            or scope.get("registry_stable") is not True or scope.get("write_authorized") is not False
            or frame.get("pid", project.pid) != project.pid or frame.get("thread", project.thread) != project.thread
            or frame.get("read_only") is not True or frame.get("memory_only") is not True
            or frame.get("host_calls_this_request") != 0 or frame.get("host_writes") != 0
            or frame.get("history_command_submitted", False) is not False
            or frame.get("profile_gate") != "host16_timebase_profile:passed"):
        raise BridgeError(f"{op} returned an incomplete, older or different project scope. No change submitted.")
    return frame


def _grid(frame):
    info = (frame.get("replica") or {}).get("signatures") or {}
    owner = (frame.get("time_signature") or {}).get("owner_path")
    if (not isinstance(owner, dict) or owner.get("ok") is not True or owner.get("list_pins_matched") is not True
            or type(owner.get("snapshots")) is not int or owner["snapshots"] < 2
            or not owner.get("signature_owner") or not owner.get("signature_event_collection")
            or frame.get("grid_reported") is not True or info.get("bars_beats_unavailable_why")
            or info.get("read") is not True or info.get("anchored") is not True):
        raise BridgeError("The meter map could not be observed completely.")
    grid = ScoreGrid.from_native(frame)
    if grid.ppq != 480 or len(grid.meters) != info.get("event_count"):
        raise BridgeError("Inconsistent time-grid resolution or meter event count.")
    return grid


def _map(frame):
    raw = frame.get("nodes")
    rows = raw.get("nodes") if isinstance(raw, dict) else None
    owner = frame.get("owner_path")
    fixed = frame.get("fast_path_mode")
    scalar = frame.get("fast_path_bpm")
    info = (frame.get("replica") or {}).get("tempo") or {}
    if (not isinstance(rows, list) or not rows or raw.get("complete") is not True
            or frame.get("complete") is not True or frame.get("node_count") != len(rows)
            or raw.get("count") != len(rows) or not isinstance(owner, dict)
            or owner.get("ok") is not True or owner.get("snapshots_equal") is not True
            or type(owner.get("snapshots")) is not int or owner["snapshots"] < 2
            or not owner.get("owner") or not owner.get("collection") or type(fixed) is not bool
            or info.get("mode") != ("fixed_tempo" if fixed else "tempo_track")
            or info.get("read") is not True or info.get("node_count") != len(rows)
            or not _finite(scalar) or (fixed and scalar <= 0)):
        raise BridgeError("The tempo map, owner, mode or scalar is incomplete.")
    seen = set()
    previous = 0
    for i, row in enumerate(rows):
        if not isinstance(row, dict):
            raise BridgeError("Invalid tempo node.")
        tick, spb = row.get("position_native_coordinate"), row.get("seconds_per_beat_raw")
        if (not _finite(tick) or tick < previous or (not i and tick != 0)
                or row.get("index") != i or row.get("payload_valid") is not True or not _finite(spb)
                or spb <= 0 or _bits(spb) != row.get("spb_bits_hex") or _f32(spb) != spb
                or not isinstance(row.get("primary"), str) or not row.get("primary") or row["primary"] in seen
                or type(row.get("curve_type_raw")) is not int
                or (i and row["curve_type_raw"] not in (0, 1))):
            raise BridgeError(f"Tempo node {i} is incomplete or inconsistent.")
        previous = tick
        seen.add(row["primary"])
    secs = frame.get("replica_seconds")
    src = info.get("seconds_source")
    if (src not in SECONDS_SOURCES or info.get("seconds_unavailable_why")
            or fixed != (src == "tempo_map_replica_fixed_tempo")
            or not isinstance(secs, list) or len(secs) != len(rows) or not all(map(_finite, secs))
            or secs[0] != 0 or any(a > b for a, b in zip(secs, secs[1:]))):
        secs = None
    elif fixed:
        spb = _f32(60.0 / _f32(scalar))
        if any(spb * row["position_native_coordinate"] / 480 != sec for row, sec in zip(rows, secs)):
            secs = None
    elif src == "tempo_map_replica_host_cache_confirmed":
        if info.get("host_cache_valid") is not True or any(
                row.get("cached_seconds_raw") != sec for row, sec in zip(rows, secs)):
            secs = None
    return rows, secs, src, fixed, _f32(scalar)


def _result(action, s, frames, target, requested, before, reason, *, changed_fields=None, **facts):
    equal = reason is None
    return {"project_id": s.project.id, "action": action, "status": "no_change" if equal else "incomplete",
            "outcome": "not_submitted", "submitted": False, "submit_count": 0, "no_op": equal,
            "read_only": True, "write_available": False, "observed_equal": equal,
            "target": target, "requested": requested, "before": before, "after": before if equal else None,
            "change_required": bool(changed_fields) if changed_fields is not None else None,
            "changed_fields_requested": changed_fields, "error": reason,
            "timebase_scope": frames[-1]["timebase_scope"],
            "observation_request_ids": [str(f["id"]) for f in frames if "id" in f], **facts}


def tempo(s, action, *, project_id=None, bpm=None, position=None, curve_type=None, checkpoint=None):
    """Reuse the 15 target rules. Existing nodes match their exact stored coordinate, including seconds."""
    if action not in ("set_tempo", "set_fixed_tempo", "edit_node", "add_node", "delete_node"):
        raise ValueError("Unsupported tempo action.")
    if project_id is not None and s.project.id != project_id:
        raise BridgeError("The active project changed before tempo setup.")
    if bpm is not None and (not _finite(bpm) or not 6 <= bpm <= 60000):
        raise ValueError("bpm must be a finite number in [6, 60000].")
    if curve_type not in (None, "jump", "ramp"):
        raise ValueError("curve_type must be 'jump' or 'ramp'.")
    whole = action.startswith("set_")
    if (whole or action == "add_node") and bpm is None:
        raise ValueError(f"{action} requires bpm.")
    if action == "edit_node" and bpm is None and curve_type is None:
        raise ValueError("edit_node requires bpm and/or curve_type.")
    if action == "delete_node" and (bpm is not None or curve_type is not None):
        raise ValueError("delete_node does not accept bpm or curve_type.")
    if not whole and position is None:
        raise ValueError(f"{action} needs a musical position, project tick or project seconds.")
    parsed = parse_position(position, allow_seconds=True) if position is not None else None
    frames = []
    grid = None
    if not whole and isinstance(parsed, Position):
        frames.append(_reply(s, GRID, checkpoint))
        grid = _grid(frames[0])
    frame = _reply(s, TEMPO, checkpoint)
    if frames and (frames[0]["timebase_scope"] != frame["timebase_scope"] or frames[0].get("nodes") != frame.get("nodes")
                   or frames[0].get("fast_path_mode") is not frame.get("fast_path_mode")
                   or not _finite(frames[0].get("fast_path_bpm")) or not _finite(frame.get("fast_path_bpm"))
                   or _bits(frames[0]["fast_path_bpm"]) != _bits(frame["fast_path_bpm"])):
        raise BridgeError("The active project or tempo map changed during the musical position read.")
    frames.append(frame)
    rows, secs, source, fixed, scalar = _map(frame)
    target = {"mode": "fixed" if fixed else "track", "node_count": len(rows), "fixed_bpm": scalar,
              "seconds_source": source if secs is not None else None}
    requested = {}
    if bpm is not None:
        requested.update(bpm=bpm, bpm_f32=_f32(bpm))
    if not whole and (curve_type is not None or action == "add_node"):
        requested["curve_type"] = curve_type or "jump"
    if whole and (curve_type is not None or position is not None):
        target["ignored_by_set_action"] = [k for k, v in (("position", position), ("curve_type", curve_type)) if v is not None]

    def answer(reason, before=None, changes=None):
        return _result(action, s, frames, target, requested, before, reason, changed_fields=changes)

    if whole:
        if fixed:
            target["kind"] = "fixed_tempo"
            diff = [] if scalar == requested["bpm_f32"] else ["bpm"]
            return answer("fixed_tempo_history_write_not_qualified_on_16" if diff else None, {"bpm": scalar}, diff)
        if action == "set_fixed_tempo":
            return answer("fixed_tempo_mode_required")
        if len(rows) != 1:
            return answer("multiple_tempo_nodes_use_edit_tempo_node_with_position")
        hits = [0]
    else:
        if isinstance(parsed, ProjectSeconds):
            value = parsed.project_seconds
            target["requested_seconds"] = value
            if secs is None:
                return answer("tempo_node_seconds_unavailable_or_unconfirmed")
            points = secs
        else:
            value = resolve_tick(parsed, grid)
            target["requested_tick"] = value
            points = [r["position_native_coordinate"] for r in rows]
        if not _finite(value) or value < 0:
            raise ValueError("Position must be nonnegative and finite.")
        hits = [i for i, point in enumerate(points) if point == value]
        if action in ("add_node", "delete_node") and any(
                a["position_native_coordinate"] >= b["position_native_coordinate"] for a, b in zip(rows, rows[1:])):
            return answer("strictly_ordered_complete_native_tempo_map_required")
        if action == "add_node":
            target.update(kind="new_tempo_node", insert_index=sum(pt < value for pt in points))
            if value <= points[0]:
                return answer("insert_tempo_node_after_initial_anchor")
            # Do not invent exact ticks from a seconds request inside a curved segment.
            if hits or ("requested_tick" in target and any(abs(pt-value) < .0001 for pt in points)):
                return answer("tempo_node_already_exists_at_requested_position")
            return answer("tempo_membership_write_not_qualified_on_16", None, ["add_node"])
        if len(hits) != 1:
            return answer("unique_existing_tempo_node_required")
    i = hits[0]
    row = rows[i]
    target.update(kind="tempo_node", index=i, project_tick=row["position_native_coordinate"],
                  project_seconds=secs[i] if secs is not None else None, active=not fixed)
    before = {**row, "curve_type": {0: "jump", 1: "ramp"}.get(row["curve_type_raw"]),
              "bpm": _f32(60.0 / row["seconds_per_beat_raw"])}
    if action == "delete_node":
        return answer("initial_tempo_node_must_be_preserved" if i == 0 else "tempo_membership_write_not_qualified_on_16",
                      before, ["delete_node"] if i else None)
    changes = []
    if bpm is not None:
        requested["spb_bits_hex"] = _bits(60.0 / requested["bpm_f32"])
        if requested["spb_bits_hex"] != row["spb_bits_hex"]:
            changes.append("bpm")
    if requested.get("curve_type", before["curve_type"]) != before["curve_type"]:
        changes.append("curve_type")
    if "bpm" in changes and _bits(60.0 / before["bpm"]) != row["spb_bits_hex"]:
        return answer("current_tempo_bpm_does_not_roundtrip_for_exact_native_undo", before, changes)
    return answer("tempo_node_edit_context_not_qualified_on_16" if changes else None, before, changes)


def signature(s, action, bar, *, numerator=None, denominator=None, checkpoint=None):
    if action not in ("add", "edit", "delete"):
        raise ValueError("Unsupported time signature action.")
    if type(bar) is not int or bar < 1:
        raise ValueError("bar must be a positive 1-based integer.")
    if action in ("add", "delete") and bar == 1:
        raise ValueError(f"Cannot {action} the initial bar 1 time signature. Use edit instead.")
    if action != "delete":
        if type(numerator) is not int or not 1 <= numerator <= 64:
            raise ValueError("numerator must be an integer in 1..64.")
        if type(denominator) is not int or denominator not in (1, 2, 4, 8, 16, 32, 64, 128):
            raise ValueError("denominator must be a power of two from 1 to 128.")
    frame = _reply(s, GRID, checkpoint)
    grid = _grid(frame)
    rows = frame["time_signature"]["events"]
    index = next((i for i, m in enumerate(grid.meters) if m.bar_index == bar-1), None)
    before = rows[index] if index is not None else None
    requested = {} if action == "delete" else {"numerator": numerator, "denominator": denominator}
    effective = "edit" if action == "add" and before else action
    active = next(m for m in reversed(grid.meters) if m.bar_index <= bar-1)
    target = {"bar": bar, "bar_index": bar-1, "event_index": index, "effective_action": effective,
              "active_meter": {"from_bar": active.bar_index+1, "numerator": active.beats, "denominator": active.beat_unit},
              "custom_click_known": False, "all_additive_components_known": False}
    changes = None
    reason = "time_signature_write_not_qualified_on_16"
    if not before and effective != "add":
        reason = "unique_existing_time_signature_event_required"
    elif effective == "edit":
        changes = [k for k, v in requested.items() if before[k] != v]
        if not changes:
            reason = None
    else:
        changes = [effective]
    if changes and before and before.get("sub_numerator_1_raw"):
        reason = "ordinary_meter_target_required_custom_click_or_additive_meter_present"
    return _result(action, s, [frame], target, requested, before, reason, changed_fields=changes, bar=bar)

