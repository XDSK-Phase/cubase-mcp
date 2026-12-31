"""Batch position and value changes on existing Cubase 16 Note Expression leaves."""
from __future__ import annotations

from dataclasses import dataclass

from ..adapters import note_expression_ops as NE
from . import host16_reads as R
from .host16_expression_collection import project_ticks
from .mailbox import BridgeError


@dataclass(frozen=True)
class Field:
    value: NE._ExpressionValueRow
    stored_bits: str
    tick: float | None

    def wire(self):
        v = self.value
        token = v.after_bits if v.after_bits != v.before_bits else "-"
        goal = NE._f64_hex(self.tick) if self.tick is not None else "-"
        return (f"{v.note_id},{v.point_id},{v.parameter_id},{v.before_bits},"
                f"{self.stored_bits},{token},{goal}")


def plan(session,project,only,census,items):
    """Use the same note/stream ownership proof even when keeping a point's value."""
    old = {p["event_id"]:p for p in census["points"]}
    specs = []
    for i,item in enumerate(items):
        p = old.get(item.point_id)
        if not p or not R._num(p.get("normalized_value")) or not R._num(p.get("stored_native_position")):
            raise BridgeError(f"edits[{i}] point {item.point_id} has no measured position and value in this Part.")
        target = p["normalized_value"] if item.normalized is None else item.normalized
        specs.append(NE.NoteExpressionValueEditSpec(item.note_id,item.point_id,item.parameter_id,target))
    bound = NE._plan_note_expression_values(census,specs)
    ticks = iter(project_ticks(session,project,only,[item.position for item in items if item.position is not None]))
    fields, seen = [], set()
    for v,item in zip(bound,items):
        tick = next(ticks) if item.position is not None else None
        if tick is None and v.before_bits == v.after_bits:
            continue
        if v.point_id in seen:
            raise ValueError(f"edits[{v.input_index}]: put position and normalized for point {v.point_id} in one row.")
        seen.add(v.point_id)
        fields.append(Field(v,NE._f64_hex(old[v.point_id]["stored_native_position"]),tick))
    return fields


def observed(reply,fields):
    """Return real readings in input order, counting changed points rather than commands."""
    rows = reply.get("fields")
    if not isinstance(rows,list) or len(rows) != len(fields):
        return None
    pending = {field.value.point_id:field for field in fields}
    result = {}
    for item in rows:
        if not isinstance(item,dict):
            return None
        key = item.get("event_id")
        field = pending.pop(key,None) if isinstance(key,str) else None
        if field is None:
            return None
        v = field.value
        pos, value = item.get("stored_native_position"),item.get("normalized_value")
        if (item.get("note_id")!=v.note_id or item.get("stream_id",v.stream_id)!=v.stream_id
                or type(item.get("parameter_id")) is not int or item["parameter_id"]!=v.parameter_id
                or item.get("exact_match",True) is not True
                or not R._num(value) or not 0<=value<=1 or NE._norm_hex(value)!=v.after_bits
                or not R._num(pos)):
            return None
        moved = NE._f64_hex(pos) != field.stored_bits
        change = moved or v.after_bits != v.before_bits
        if item.get("changed",change) is not change:
            return None
        row = dict(input_index=v.input_index,point_id=key,event_id=key,note_id=v.note_id,stream_id=v.stream_id,
                   parameter_id=v.parameter_id,normalized_value=value,stored_native_position=pos,changed=change)
        if field.tick is not None:
            tick = item.get("project_tick_from_stream_mapping")
            goal = item.get("requested_project_tick",field.tick)
            # wc::kTickNoise is the same tolerance as for add_points.
            if not R._num(tick) or abs(tick-field.tick)>1e-3 or not R._num(goal) or goal!=field.tick:
                return None
            row.update(requested_project_tick=goal,project_tick_from_stream_mapping=tick)
        elif moved or item.get("requested_project_tick") is not None:
            return None
        result[key] = row
    return [result[f.value.point_id] for f in fields]
