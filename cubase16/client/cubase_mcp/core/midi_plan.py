"""Freeze local edit inputs before any MIDI writes. Native values/positions share one batch."""
from __future__ import annotations

from math import isfinite
from . import midi_caps, midi_part_events as mpe
from .mailbox import BridgeError
from .music import resolve_tick
from .midi_read_fast import decode7, unshared_rows, affected


def before_origin(snapshot, tick):
    origin = snapshot.get("content_origin_tick")
    if origin is None:
        origin = (snapshot.get("part_bounds") or {}).get("content_origin_tick")
    if origin is None:
        for row in snapshot.get("controls") or snapshot.get("events") or ():
            if row.get("project_tick") is not None and row.get("start_tick") is not None:
                origin = row["project_tick"] - row["start_tick"]
                break
    return origin is not None and tick < origin


def checked_inputs(edits, grid, parse_position, parse_pitch=None):
    positions, keys = {}, {}
    for i, e in enumerate(edits):
        try:
            if e.position is not None:
                pos = parse_position(e.position)
                tick = resolve_tick(pos, grid)
                if not isfinite(tick):
                    raise ValueError("Non-finite position.")
                positions[i] = (pos, tick)
            if parse_pitch and e.note_number is not None:
                keys[i] = parse_pitch(e.note_number)
            if e.curve == "bezier":
                if not e.bezier_xyw or not all(isfinite(x) for x in e.bezier_xyw):
                    raise ValueError("bezier requires finite bezier_xyw.")
            elif e.bezier_xyw is not None:
                raise ValueError("bezier_xyw requires a bezier curve.")
        except (TypeError, ValueError, OverflowError) as exc:
            raise ValueError(f"edits[{i}] ({e.id}): {exc}") from exc
    return positions, keys


def combined(session, part, edits, positions, keys, before, checkpoint, *, cc):
    if not midi_caps.engine52(part.project) or not positions or not any(
            e.value is not None or getattr(e, "signed_pitch_bend", None) is not None for e in edits):
        return None
    if len(set(e.id for e in edits)) != len(edits) or any(getattr(e, "sysex_hex", None) is not None for e in edits):
        return None
    if any(t < 0 or not float(t).is_integer() for _, t in positions.values()):
        return None  # Preserve the existing sub-tick mapping.
    if cc:
        read = unshared_rows(session, part, ["cc"], allow_shared=True)
        if read is None:
            return None
    rows, changed, moved, values, fields = [], [], [], [], []
    for i, e in enumerate(edits):
        current = before[e.id]
        old_tick = current.get("project_tick")
        if cc:
            actual = read["by_id"].get(e.id)
            if not actual or actual["kind"] != "cc" or (
                    actual["tick"], decode7(actual["data2_normalized"]), actual["data1"], actual["channel"]+1
            ) != (old_tick, current["value"], current["controller"], current["channel"]):
                raise BridgeError(f"edits[{i}] ({e.id}) changed. Refresh midi_read_controls.")
        value = e.value
        if not cc and e.signed_pitch_bend is not None:
            value = e.signed_pitch_bend + 8192
        if value is not None:
            old = current.get("value", current.get("pressure", current.get("program_number")))
            if old is None:
                return None
            if value != old:
                rows.append(mpe.Row("val", event_id=e.id, a=value))
                changed.append({"id":e.id, "value":value})
                values.append(e.id)
        start = len(rows)
        if not cc and e.channel is not None and e.channel != current.get("channel"):
            rows.append(mpe.Row("ch", event_id=e.id, a=e.channel-1))
        if i in positions:
            tick = int(positions[i][1])
            if tick != old_tick:
                rows.append(mpe.Row("move", event_id=e.id, position=f"t:{tick}"))
                moved.append({"id":e.id, "project_tick":tick})
        if i in keys and keys[i] != current.get("note_number"):
            rows.append(mpe.Row("num", event_id=e.id, a=keys[i]))
        if len(rows) != start:
            fields.append(e.id)
    if not rows or len(rows) > midi_caps.ENGINE_ROWS:
        return None
    for row in rows:
        row.wire()
    result = mpe.edit_part_events(session, part, rows, checkpoint)
    # No fallback after dispatch. A missing retain is not permission to replay.
    out = dict(result)
    if cc:
        out.update(affected(part, read))
    out.update(batches=out.pop("requests"), operation_count=len(result["requests"]))
    if out["status"] == "applied":
        out["value_edit"] = {"status":"applied" if values else "no_change", "shared_batch":True,
                             **({"changed":changed} if cc else {"updated_ids":values})}
        changed_set = set(values)
        out["value_edit"]["unchanged_ids"] = [e.id for e in edits
            if (e.value is not None or getattr(e, "signed_pitch_bend", None) is not None) and e.id not in changed_set]
        out["move_edit" if cc else "field_edit"] = {
            "status":"applied" if fields else "no_change", "shared_batch":True,
            **({"moved":moved} if cc else {"updated_ids":fields})}
        field_set = set(fields)
        out["move_edit" if cc else "field_edit"]["unchanged_ids"] = [e.id for i,e in enumerate(edits)
            if (i in positions or i in keys or getattr(e,"channel",None) is not None) and e.id not in field_set]
    return out


def check_lanes(edits, rows):
    for i, e in enumerate(edits):
        prefix = f"edits[{i}] ({e.id}): "
        if e.id not in rows:
            raise BridgeError(prefix+"event missing. Refresh midi_read_lanes.")
        kind = rows[e.id]["kind"]
        if e.signed_pitch_bend is not None and (e.value is not None or kind != "pitch_bend"):
            raise ValueError(prefix+"signed_pitch_bend needs a pitch bend event and no unsigned value.")
        if e.value is not None and kind != "pitch_bend" and e.value > 127:
            raise ValueError(prefix+f"{kind} value must be in 0..127.")
        if e.note_number is not None and kind != "poly_pressure":
            raise ValueError(prefix+"only poly pressure supports note_number.")
        if e.curve is not None and kind not in ("poly_pressure", "pitch_bend", "channel_pressure"):
            raise ValueError(prefix+f"{kind} has no curve.")
        if kind == "sysex" and (e.channel is not None or e.value is not None):
            raise ValueError(prefix+"SysEx has no channel or numeric value.")
        if e.sysex_hex is not None:
            from ..adapters.midi_lane_modify import _SYSEX
            s = e.sysex_hex.strip().lower()
            if kind != "sysex" or len(s) > 1024 or not _SYSEX.fullmatch(s):
                raise ValueError(prefix+"provide an F0…F7 message for a SysEx event.")
