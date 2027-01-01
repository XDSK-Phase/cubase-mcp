"""Plan Note Expression collection edits using observed leaves and project ticks.

The native operation resolves the note stream clock. Its stored positions are
returned as observed and are never relabeled as project ticks or seconds.
"""
from __future__ import annotations

from dataclasses import dataclass

from ..adapters import note_expression_ops as NE
from ..musical_notation import parse_musical_position
from . import host16_reads as R
from .mailbox import BridgeError
from .music import ProjectTick, resolve_tick


@dataclass(frozen=True)
class Collection:
    note_id: str
    stream_id: str | None  # allocated by Cubase on initialize
    parameter_id: int | None
    add: list
    delete: list
    prior: set
    top_level_override: bool = False
    empty_stream: bool = False
    new_parameter: bool = False

    def __len__(self):
        return len(self.add) + len(self.delete)


def project_ticks(session,project,only,positions):
    """Read one score grid only when this call includes bar/beat positions."""
    parsed = [parse_musical_position(value) for value in positions]
    why = {}
    grid = None
    if any(not isinstance(pos,ProjectTick) for pos in parsed):
        grid = R._score_grid(session,project,only,why)
    def convert(pos):
        return (resolve_tick(pos,grid) if grid is not None or isinstance(pos,ProjectTick)
                else R.tick_argument(pos,"position",only,why.get("bbt")))
    return [convert(pos) for pos in parsed]


def _new_points(session, project, only, points, parameter_id, initialize):
    if not points:
        return [], False
    from ..facade import AgentNoteExpressionPointInput
    parsed = []
    override = False
    for point in points:
        if isinstance(point, dict):
            point = AgentNoteExpressionPointInput.model_validate(point)
        pid = point.parameter_id if initialize and point.parameter_id is not None else parameter_id
        if type(pid) is not int or not 0 <= pid <= 0xffffffff:
            raise ValueError(f"points[{len(parsed)}] requires a native parameter_id here or at the top level. "
                             "First curve example on Cubase 16.0.5.174: parameter_id=0 (native storage only).")
        if not initialize and point.parameter_id is not None and point.parameter_id != parameter_id:
            override = True  # As in 15, only initialize selects its parameter per point.
        parsed.append((point.position,pid,point.normalized))
    ticks = project_ticks(session,project,only,[pos for pos,_,_ in parsed])
    # D156 orders initialization rows by time, then by explicit native parameter.
    return sorted(((t,pid,v) for t,(_,pid,v) in zip(ticks,parsed)),key=lambda row:row[:2]), override


def _empty_target(census,row):
    """A complete current capture may report absence, or exactly one empty owned stream."""
    if row["note_expression"] is False:
        return None
    start = row.get("first_point_index")
    if (row.get("observed_point_count") != 1 or type(start) is not int
            or not 0 <= start < len(census["points"])):
        raise BridgeError("An attached Note Expression object has no unique confirmed empty stream.")
    stream = census["points"][start]
    sid = stream.get("event_id")
    if (stream.get("class") != "MidiStreamArticulation" or stream.get("node_kind") != "container"
            or stream.get("note_id") != row["note_id"] or stream.get("parent_point_index") != -1
            or stream.get("complete") is not True or not isinstance(sid,str) or not NE._HANDLE.fullmatch(sid)
            or stream.get("stream_contents_verified",True) is not True
            or stream.get("stream_empty",True) is not True
            or type(stream.get("stream_point_count",0)) is not int or stream.get("stream_point_count",0) != 0):
        raise BridgeError("Cubase did not confirm an empty Note Expression stream on this note.")
    return sid


def empty_payload(note,stream,parameter,body):
    return (f"note_id={note}:stream_id={stream}:parameter={parameter}:witness=-:expected_value=-"
            f":add={body}:delete=-")


def plan(session, project, only, census, kwargs, action):
    note, param = kwargs.get("note_id"), kwargs.get("parameter_id")
    points, deleted = kwargs.get("points"), kwargs.get("delete_point_ids") or []
    initialize, new_param = action == "initialize", action == "add_parameter"
    if not isinstance(note,str) or not NE._HANDLE.fullmatch(note):
        raise ValueError("Supply a note_id from the target Part.")
    row_peek = next((n for n in census["notes"] if n["note_id"] == note), None)
    empty_auto_init = (
        action in ("add_points", "add_parameter")
        and bool(points)
        and not deleted
        and row_peek is not None
        and row_peek.get("point_count") == 0
    )
    if not initialize and not empty_auto_init and (type(param) is not int or not 0 <= param <= 0xffffffff):
        raise ValueError("Supply the top-level native parameter_id. See part_expression.observed_parameter_ids "
                         "or, for an empty note, part_expression.parameter_id_example in note_expression_read.")
    prior = {p["event_id"] for p in census["points"]} | {n["note_id"] for n in census["notes"]}
    if new_param and deleted:
        raise ValueError("add_parameter does not support simultaneous deletes.")
    if initialize and deleted:
        raise ValueError("initialize has no existing points to delete. Use add_points on their stream.")
    if not points and not deleted:
        raise ValueError("Provide points or delete_point_ids for this Note Expression action.")
    if action != "delete_points" and points and not deleted:
        row = row_peek
        if row is None:
            raise BridgeError("This note_id does not belong to the target Part.")
        if row["point_count"] == 0:
            # A note with no expression storage and an attached stream with no
            # leaves are different native targets. No ID from an earlier call.
            stream = _empty_target(census,row)
            inserted, override = _new_points(session,project,only,points,param,initialize or empty_auto_init)
            first_param = inserted[0][1]
            # Same ordering and ceiling as the P273 empty-stream operation.
            # Validate every user row before a new provider could be attached.
            from .host16_writes import MAX_ROWS
            if len(inserted)>MAX_ROWS:
                raise ValueError(f"The host accepts at most {MAX_ROWS} rows in one request.")
            for i,(tick,p,_) in enumerate(inserted):
                if i and inserted[i-1][:2] == (tick,p):
                    raise ValueError(f"Parameter {p} has two points at project tick {tick}.")
            tagged = any(p != first_param for _,p,_ in inserted)
            body = ";".join((f"{p}," if tagged else "")+f"{NE._f64_hex(t)},{NE._norm_hex(v)}"
                            for t,p,v in inserted)
            if stream is None:
                return body, Collection(note,None,first_param,inserted,[],prior,override)
            payload = empty_payload(note,stream,first_param,body)
            return payload, Collection(note,stream,first_param,inserted,[],prior,override,empty_stream=True)
        if initialize:
            raise BridgeError("Note Expression points already exist. Use add_parameter or add_points.")
        if action == "add_points":
            # A different parameter already on this note supplies the witness
            # for the native add_parameter operation, never the user's type.
            start = row["first_point_index"]
            nodes = census["points"][start:start+row["observed_point_count"]]
            new_param = not any(p.get("native_note_expression_parameter_u32")==param for p in nodes)
    # add_parameter uses a measured witness already on the note. The new type
    # is separate on the wire; it must not replace the witness in this lookup.
    candidates = NE._collection_targets(census,note,param,deleted,param if new_param else None,
                                        need_formal_time=False)
    witness,stream = candidates[0]
    witness_param = witness["native_note_expression_parameter_u32"]
    leaves = {p["event_id"]:p for p,_ in candidates}
    inserted, override = _new_points(session,project,only,points,param,False)
    add = ";".join(f"{NE._f64_hex(t)},{NE._norm_hex(v)}" for t,_,v in inserted) or "-"
    delete = ";".join(
        f"{pid},{NE._f64_hex(leaves[pid]['stored_native_position'])},{NE._norm_hex(leaves[pid]['normalized_value'])}"
        for pid in deleted) or "-"
    payload = (f"note_id={note}:stream_id={stream}:parameter={witness_param}:witness={witness['event_id']}"
               f":expected_value={NE._norm_hex(witness['normalized_value'])}:add={add}:delete={delete}")
    if new_param:
        payload += f":new_parameter={param}"
    return payload, Collection(note,stream,param,inserted,deleted,prior,override,new_parameter=new_param)


def observed(reply, plan):
    """The bridge checks placement in stream time. Match deletion IDs and real added values."""
    added, deleted = reply.get("added"), reply.get("deleted")
    if (not isinstance(added,list) or not isinstance(deleted,list)
            or len(added)!=len(plan.add) or len(deleted)!=len(plan.delete)
            or not all(isinstance(pid,str) for pid in deleted)
            or set(deleted)!=set(plan.delete) or len(set(deleted))!=len(deleted)
            or reply.get("note_id",plan.note_id)!=plan.note_id):
        return None
    initialize = plan.stream_id is None
    default_stream = reply.get("stream_id",plan.stream_id)
    if not initialize and (default_stream!=plan.stream_id
            or type(reply.get("parameter_id",plan.parameter_id)) is not int
            or reply.get("parameter_id",plan.parameter_id)!=plan.parameter_id):
        return None
    seen, rows, streams = set(), [], {}
    # The bridge returns added leaves in wire order, matching each requested tick to
    # the real stream clock. Never infer project time from stored_native_position.
    for i,(item,(tick,parameter,target)) in enumerate(zip(added,plan.add)):
        if not isinstance(item,dict):
            return None
        stream = item.get("stream_id",default_stream)
        if (not isinstance(stream,str) or not NE._HANDLE.fullmatch(stream)
                or default_stream is not None and stream!=default_stream
                or initialize and stream in plan.prior):
            return None
        streams[stream] = None
        pid, value = item.get("event_id"), item.get("normalized_value")
        if (not isinstance(pid,str) or not NE._HANDLE.fullmatch(pid) or pid in seen or pid in plan.prior
                or item.get("exact_match",True) is not True
                or type(item.get("request_index",i)) is not int or item.get("request_index",i)!=i
                or item.get("note_id")!=plan.note_id
                or type(item.get("parameter_id")) is not int or item["parameter_id"]!=parameter
                or not R._num(item.get("stored_native_position")) or not R._num(value) or not 0<=value<=1
                or NE._norm_hex(value)!=NE._norm_hex(target)):
            return None
        seen.add(pid)
        row = dict(point_id=pid,event_id=pid,note_id=plan.note_id,parameter_id=parameter,
                   stream_id=stream,normalized_value=value,stored_native_position=item["stored_native_position"])
        if "requested_project_tick" in item:
            if not R._num(item["requested_project_tick"]) or item["requested_project_tick"]!=tick:
                return None
            row["requested_project_tick"] = item["requested_project_tick"]
        if "project_tick_from_stream_mapping" in item:
            mapped = item["project_tick_from_stream_mapping"]
            # wc::kTickNoise in host16_write_core.hpp, shared by the native round trip.
            if not R._num(mapped) or abs(mapped-tick)>1e-3:
                return None
            row["project_tick_from_stream_mapping"] = mapped
        rows.append(row)
    result = dict(added=rows,deleted=deleted,added_count=len(added),deleted_count=len(deleted),
                  time_unit="stored_native_position",formal_time_available=False)
    if initialize:
        if not streams or not seen.isdisjoint(streams):
            return None
        result["stream_ids"] = list(streams)
        if len(streams) == 1:
            result["stream_id"] = next(iter(streams))
    for k in ("delete_order","other_expression_notes_incomplete"):
        if reply.get(k):
            result[k] = reply[k]
    return result
