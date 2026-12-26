"""Version-bound automation moves and range replacement. Use existing APX/PPX edit aggregates."""
from __future__ import annotations
from dataclasses import dataclass, replace
from math import isfinite
from struct import pack

from . import automation as a
from .automation_edits import AutomationValueEdit, value_edits
from .automation_views import point_id
from .mailbox import BridgeError
from ..adapters import automation_ops as ch
from . import inline_curves


@dataclass
class Change:
    code: int                       # APX/PPX action, zero means shape only
    pid: str | None = None
    sec: float | None = None
    value: float | None = None
    shape: str | None = None
    xyw: tuple | None = None
    guard: str | None = None


def _verify_plugin_mixed(before, after, edits, codec, added, *, inline=False):
    """Match every untouched row and all edits by actual identity. Native adds sort last on a tie."""
    by_id = {e.pid: e for e in edits if e.pid}
    old_ids = {p.id for p in before}
    if not by_id.keys() <= old_ids:
        return False
    wanted = []
    for p in before:
        op = by_id.get(p.id)
        if op and op.code == 5:
            continue
        wanted.append((op.sec if op and op.sec is not None else p.time, p, op))
    wanted.extend((e.sec, None, e) for e in edits if e.code == 1)
    if len(wanted) != len(after) or len({p.id for p in after}) != len(after):
        return False
    found = {}
    for (sec, prev, op), got in zip(sorted(wanted, key=lambda item:item[0]), after, strict=True):
        if got.time != sec and not a._adjacent_seconds(sec, got.time):
            return False
        if op and op.value is not None:
            native = a._plugin_native_value(op.value, codec)
            step = a.plugin_step(op.value, codec[0]) if codec else None
            # PPX emits a binary32 with %.9g. The parsed decimal and the
            # promoted float need not compare equal as Python doubles.
            if pack(">f",got.native) != pack(">f",native) or got.step_index != step:
                return False
        shaped = inline and op and op.shape
        if shaped and not inline_curves.matches(a._public_plugin_point(got), op.shape, op.xyw):
            return False
        if prev is None:
            if got.id in old_ids or got.property_store != "0":
                return False
            found[id(op)] = got.id
        else:
            expected = replace(prev, time=got.time if op and op.sec is not None else prev.time,
                               native=got.native if op and op.value is not None else prev.native)
            if shaped:
                expected = replace(expected, shape=got.shape, shape_vtable=got.shape_vtable,
                                   interpolator_vtable=got.interpolator_vtable, xyw=got.xyw, curve_shape=got.curve_shape)
            if got.stored_payload() != expected.stored_payload() or got.curve_shape != expected.curve_shape:
                return False
    added.update(found)
    return True


def _write_plugin(session, lane, changes, checkpoint, atomic):
    p = lane.scope.project
    inline = inline_curves.mixed(p)
    def row(e):
        body = a._plugin_row(e.code, e.pid or "0", e.sec or 0., e.value or 0., lane.codec, lane.write_unit)
        return body + (inline_curves.suffix(e.shape, e.xyw) if inline else "")
    groups = a.wire_groups(changes, row, len(a._plugin_command(lane, ())), a.points_cap(p), a.point_wire_bytes(p))
    if atomic and len(groups) > 1:
        raise ValueError("This bridge cannot replace that range in one native edit. No points were removed.")
    result = dict(status="applied", plugin_id=lane.scope.plugin_id, parameter_id=lane.scope.parameter_id,
                  lane_id=lane.id, revision=lane.revision, operation_count=0, undo_steps=0, batches=[])
    added = {}
    for batch in groups:
        wire = {i:row(op) for i,op in enumerate(batch)}
        def matches(before, after):
            return _verify_plugin_mixed(before, after, batch, lane.codec, added, inline=inline)
        state, observed = a._set_plugin_values_batch(session, lane, tuple(wire), wire, {}, checkpoint,
                                                     verify_mixed=matches)
        result["batches"].append(state)
        if state.get("outcome") != "applied" or observed is None:
            result.update(status="incomplete", failed_batch_outcome=state.get("outcome"),
                          result_unknown=state.get("outcome") == "unknown", error=state.get("error"))
            if observed is not None:
                result["revision"] = observed.revision
            return result, None, {}
        result["operation_count"] += 1
        if state.get("recording_note"):
            result["recording_note"] = state["recording_note"]
        else:
            result["undo_steps"] += 1
        lane = observed
        result["revision"] = lane.revision
    result["points"] = [a._public_plugin_point(p) for p in lane.points]
    return result, lane, added


def _write_channel(session, project, channel, key, preview, changes, checkpoint, atomic):
    names = [None, "add", "set_value", "move", "move_and_set", "delete", "curve"]
    inline = inline_curves.mixed(project)
    gain = key not in ("pan","mute")
    ops = [ch.ChannelAutoPointOp(action=names[e.code], point_id=e.pid, seconds=e.sec,
                               linear_gain=e.value if gain else None, normalized=None if gain else e.value,
                               inline_curve=inline_curves.suffix(e.shape, e.xyw) if inline else "") for e in changes]
    frame = {}
    result = ch.mutate_channel_automation_points(session, project, channel, key, ops, first_preview=preview,
                    expected_revision=preview["snapshot"]["frame"], checkpoint=checkpoint, observed_frame=frame,
                    require_single_packet=atomic)
    insertions = [e for e in changes if e.code == 1]
    added = result.get("added",[])
    ids = {id(op):point_id(pt) for op,pt in zip(insertions,added)} if len(insertions)==len(added) else {}
    return result, frame, ids


def _shapes(session, project, channel, key, lane, frame, plan, out, checkpoint):
    curves = out["curves_applied"] = []
    for i,(op,pid) in enumerate(plan):
        if not pid:
            out.update(status="incomplete", error="Inserted point ID unavailable. No shape was applied by proximity.")
            return
        try:
            if lane is not None:
                state, lane = a._set_plugin_curve(session,lane,pid,op.shape,op.xyw,checkpoint,chained=i+1<len(plan))
            else:
                if not frame or not frame.get("frame"):
                    out.update(status="incomplete", error="No confirmed frame for the next curve.")
                    return
                prior, frame = frame, {}
                state = ch.edit_channel_automation_curve(session,project,channel,key,pid,op.shape,bezier_xyw=op.xyw,
                      expected_frame=prior["frame"],prior_frame=prior,observed_frame=frame,checkpoint=checkpoint)
        except (BridgeError, OSError) as exc:
            out.update(status="incomplete", error=str(exc), failed_point_id=pid)
            return
        curves.append(state)
        if state.get("status") not in ("applied","no_change"):
            out.update(status="incomplete", error=state.get("error"), failed_point_id=pid,
                       failed_outcome=state.get("outcome"))
            return
        if state.get("status") == "applied":
            out["operation_count"] += 1
            if state.get("recording_note"):
                out["recording_note"] = state["recording_note"]
            elif "undo_steps" in out:
                out["undo_steps"] += 1
        for k in ("frame","revision"):
            if k in state:
                out[k] = state[k]
            elif k in out:
                out.pop(k)
        if lane is not None:
            out["points"] = [a._public_plugin_point(p) for p in lane.points]
        elif frame:
            fresh = ch.final_channel_curve_rows(out.get("points",[]),frame["points"])
            if fresh is None:
                out.update(status="incomplete", error="The retained point identities or values changed.")
                return
            out["points"] = fresh


def _edge(rows, s, key, convert, side):
    """Sample the native linear interpolation domain, not dB or linear gain."""
    left = next((p for p in reversed(rows) if p["t"] < s), None)
    right = next((p for p in rows if p["t"] > s), None)
    exact = [p for p in rows if p["t"] == s]
    if exact:
        row = exact[0] if side == "left" else exact[-1]
        if side == "right" and right and row["shape"] not in ("linear",None):
            raise ValueError("Cannot replace the outgoing shaped boundary atomically. Keep its ID or use boundary='points_only'.")
        return row["v"]
    if left is None or right is None:
        return (left or right)["v"]
    if left["shape"] != "linear" or key == "mute":
        raise ValueError("This boundary intersects a non-linear, discrete or unobserved segment. "
                         "Keep its anchor or use boundary='points_only' to edit IDs without splitting the curve.")
    fraction = (s-left["t"])/(right["t"]-left["t"])
    native = left["native"] + fraction*(right["native"]-left["native"])
    return convert(native)


def _boundaries(rows, lo, hi, insertions, key, convert, preserve):
    """Return deletion IDs and guards. Leave existing exact edge anchors untouched when possible."""
    if not rows:
        return [], insertions
    ids = {r["pid"] for r in rows if lo <= r["t"] <= hi}
    if not preserve or not (ids or insertions):
        return [r["pid"] for r in rows if r["pid"] in ids],insertions
    guards = {}
    for edge, side in ((lo,"left"),(hi,"right")):
        exact = [r for r in rows if r["t"] == edge]
        explicit = [e for e in insertions if e.sec == edge]
        if exact and not explicit:
            for r in exact:
                ids.discard(r["pid"])
            continue
        value = _edge(rows,edge,key,convert,side)
        if explicit:
            request = explicit[0] if side=="left" else explicit[-1]
            if request.value == value and (side=="left" or request.shape in (None,"linear","ramp")):
                continue
        guards[side] = Change(1,sec=edge,value=value,guard=side)
    return ([r["pid"] for r in rows if r["pid"] in ids],
            ([guards["left"]] if "left" in guards else []) + insertions
            + ([guards["right"]] if "right" in guards else []))


def _options(studio, session, project, pid, param, source):
    options = list(dict.fromkeys(p.option for p in source if p.option is not None))
    return studio._option_values(session,project,pid,param,options) if options else {}


def _value(studio, item, kind, options):
    raw = item.model_dump(include={"normalized","linear_gain","db","option"})
    if not any(v is not None for v in raw.values()):
        return None
    item = AutomationValueEdit(point_id="1", **raw)
    v = value_edits([item],kind,studio._resolve_volume_gain,ch.validate_channel_automation_normalized)["1"]
    return options[v] if isinstance(v,str) else v


def _existing_plan(studio, session, project, edits, key, by_id, options):
    from ..facade import _automation_write_position
    ids = [item.point_id for item in edits]
    if len(set(ids)) != len(ids):
        raise ValueError("Combine all changes for each point_id in one edit row.")
    missing = [pid for pid in ids if pid not in by_id]
    if missing:
        raise ValueError(f"Unknown automation point IDs: {missing}.")
    resolved = [item.resolved_position() for item in edits]
    times = iter(ch.map_musical_positions_to_seconds(session,project,
                  [_automation_write_position(x) for x in resolved if x is not None]))
    out = []
    for item,position in zip(edits,resolved,strict=True):
        sec = next(times) if position is not None else None
        value = _value(studio,item,key,options)
        p = by_id[item.point_id]
        if value is None and sec is None and not item.curve_shape:
            raise ValueError(f"Point {item.point_id} needs a value, position or curve_shape.")
        if sec == p["t"]: sec = None
        if value == p["v"]: value = None
        code = 4 if value is not None and sec is not None else 3 if sec is not None else 2 if value is not None else 0
        if code or item.curve_shape:
            out.append(Change(code,item.point_id,sec,value,item.curve_shape,item.bezier_xyw))
    return out


def _shift_plan(studio,session,project,rows,lo,hi,ids,shift_seconds,shift_ticks):
    if shift_seconds is not None and shift_ticks is not None:
        raise ValueError("Choose shift_seconds or shift_ticks, not both.")
    ids=set(ids or ())
    if ids and not ids <= {r["pid"] for r in rows}:
        raise ValueError("Unknown point_id for this lane.")
    selected = [r for r in rows if (not ids or r["pid"] in ids) and lo<=r["t"]<=hi]
    if shift_ticks is not None:
        if any(r["tick"] is None for r in selected):
            from ..facade import read_grid_and_tempo
            _,tempo=read_grid_and_tempo(session,project)
            if not tempo:
                raise BridgeError("Musical shift requires the project tempo map.")
        from .project_time import map_project_ticks
        ticks = [(r["tick"] if r["tick"] is not None else tempo.seconds_to_tick(r["t"]))+shift_ticks for r in selected]
        if any(t<0 for t in ticks):
            raise ValueError("A shifted point would precede project time zero.")
        times = map_project_ticks(session,project,tuple(ticks))
    else:
        times = [r["t"]+shift_seconds for r in selected]
    return [Change(3,p["pid"],sec) for p,sec in zip(selected,times,strict=True) if sec!=p["t"]]


def execute(studio,target,action,*,channel,key,plugin_id,parameter_id,edits,points,point_ids,
            position,end,boundary,shift_seconds,shift_ticks,expected_revision,checkpoint,step_mode):
    from .. import facade as f
    plugin = target=="plugin_parameter"
    key = "plugin_parameter" if plugin else "volume" if target=="channel_volume" else key
    gain = key not in ("pan","mute","plugin_parameter")
    if plugin and (not plugin_id or parameter_id is None):
        raise ValueError("Specify plugin_id and parameter_id.")
    if not plugin and (not channel or not key):
        raise ValueError("Specify channel and parameter_key.")
    ranged = action in ("add_points","delete_points")
    if ranged and action=="add_points" and points is None:
        raise ValueError("Supply points explicitly. Use points=[] to clear the range.")
    if ranged and (position is None or end is None):
        raise ValueError("A closed replacement range needs position and end.")
    with f._batch_scope.fresh_reads(), studio.mailbox.session() as session:
        project = f.active_project(session)
        if checkpoint: checkpoint()
        bounds = iter(ch.map_musical_positions_to_seconds(session,project,
                     [f._automation_write_position(p) for p in (position,end) if p is not None]))
        lo = next(bounds) if position is not None else 0.
        hi = next(bounds) if end is not None else float("inf")
        if hi < lo:
            raise ValueError("Range end precedes its start.")
        lane,preview,frame = None,None,None
        if plugin:
            lane = a._read_plugin_lane(session,a._plugin_scope(project,plugin_id,parameter_id))
            lane.check_revision(expected_revision)
            token = {"revision":lane.revision,"plugin_id":plugin_id,"parameter_id":parameter_id}
            rows = [dict(t=p.time,tick=p.project_tick,pid=p.id,v=p.linear_gain,native=p.native,shape=p.curve_shape,
                         protected=p.property_store!="0") for p in lane.points]
            initial = [a._public_plugin_point(p) for p in lane.points]
        else:
            channel = studio._resolve_channel_id(session,project,channel)
            preview = studio._stable_channel_preview(session,project,channel,key,gain)
            snap = preview["snapshot"]
            ch.check_channel_revision(session,project,channel,key,snap,expected_revision)
            info = ch.lane_from_preview(channel,key,preview)
            token = {"frame":snap["frame"],"revision":info.get("revision"),"channel_id":channel,"parameter_key":key}
            initial, frame = info["points"],snap
            rows = [dict(t=p["context_scalar_time"],tick=p.get("project_tick"),pid=p["point_id"],
                         v=p.get("linear_gain") if gain else p["native_float_value"], native=p["native_float_value"],
                         shape=p.get("curve_shape"),protected=p.get("generic_property_store_token") not in ("0",None))
                    for p in initial]
        by_id = {p["pid"]:p for p in rows}
        discrete = key=="mute" or plugin and lane.codec is not None
        if ranged:
            if action=="delete_points" and points:
                raise ValueError("Use add_points with replace=true to supply new points.")
            items = list(points or [])
            if any(p.position is None or p.offset is not None for p in items):
                raise ValueError("Each replacement point needs a project position.")
            options = _options(studio,session,project,plugin_id,parameter_id,items) if plugin else {}
            times = ch.map_musical_positions_to_seconds(session,project,[f._automation_write_position(p.position) for p in items])
            ins = [Change(1,sec=t,value=_value(studio,p,key,options),shape=p.curve_shape,xyw=p.bezier_xyw)
                   for p,t in zip(items,times,strict=True)]
            if any(e.value is None or not lo<=e.sec<=hi for e in ins):
                raise ValueError("Replacement points require a value inside position..end.")
            def convert(raw):
                if discrete:
                    raise ValueError("Use boundary='points_only' for an interior cut on a discrete lane.")
                return ch._convert_channel_automation_gains(session,"native_to_linear",(raw,))[0] if gain else raw
            deleted,ins = _boundaries(rows,lo,hi,ins,key,convert,boundary=="preserve")
            changes = [Change(5,pid) for pid in deleted]+ins
        elif action=="offset_points":
            changes = _shift_plan(studio,session,project,rows,lo,hi,point_ids,shift_seconds,shift_ticks)
        else:
            options = _options(studio,session,project,plugin_id,parameter_id,edits) if plugin else {}
            changes = _existing_plan(studio,session,project,edits,key,by_id,options)
        if not changes:
            return dict(status="no_change",operation_count=0,undo_steps=0,**token)
        protected = [e.pid for e in changes if e.pid and by_id[e.pid]["protected"]]
        if protected:
            raise ValueError(f"Cannot rewrite additional automation attributes on {protected}.")
        for op in changes:
            if op.shape is not None or op.xyw is not None:
                a.validate_automation_curve(op.shape,op.xyw)
            if op.sec is not None and (not isfinite(op.sec) or not 0<=op.sec<=1_000_000):
                raise ValueError("One of the resulting point positions is outside the native automation time range.")
        emulation = None
        steps = [e for e in changes if e.shape in ("step","hold")]
        if steps and not discrete and step_mode=="persistent":
            touched = {e.pid:e for e in changes if e.pid}
            def when(e): return e.sec if e.sec is not None else by_id[e.pid]["t"]
            final = [p["t"] for p in rows if p["pid"] not in touched]+[when(e) for e in changes if e.code!=5]
            holds,emulation = f._step_support(session,project,final,[when(e) for e in steps],[])
            for e in steps:
                if e.pid and by_id[e.pid]["shape"] not in ("linear","step"):
                    raise ValueError("Cannot flatten an existing shaped segment in one edit. Use step_mode='native'.")
                e.shape = None
                if when(e) in holds:
                    v = e.value if e.value is not None else by_id[e.pid]["v"]
                    changes.append(Change(1,sec=holds[when(e)],value=v,guard="hold"))
        if any(e.shape for e in changes):
            if plugin: a._require_plugin_curve_scope(lane)
            elif not ch.supports_channel_automation_curve_edit(project):
                raise BridgeError("This bridge does not provide native channel curve edits.")
        inline = inline_curves.mixed(project)
        if inline:
            prior = {point_id(p):p for p in initial}
            for e in changes:
                if e.shape and e.pid and inline_curves.matches(prior.get(e.pid,{}), e.shape, e.xyw):
                    e.shape,e.xyw = None,None
                if not e.code and e.shape:
                    e.code = 6
            changes = [e for e in changes if e.code]
        writes = [e for e in changes if e.code]
        if not writes:
            out = dict(status="applied",operation_count=0,undo_steps=0,points=initial,**token)
            added = {}
        elif plugin:
            out,lane,added = _write_plugin(session,lane,writes,checkpoint,ranged)
        else:
            out,frame,added = _write_channel(session,project,channel,key,preview,writes,checkpoint,ranged)
        f._step_receipt(out,emulation)
        if out["status"]=="incomplete":return out
        out["changed_point_ids"] = [op.pid for op in changes if op.pid and op.code!=5]
        out["deleted_point_ids"] = [op.pid for op in writes if op.code==5]
        if ranged:
            out.update(replacement_range={"start_seconds":lo,"end_seconds":hi,"inclusive":True,"boundary":boundary})
        out["support_points"] = [{"point_id":added.get(id(op)),"role":op.guard,"project_seconds":op.sec}
                                 for op in writes if op.guard]
        actual = {point_id(p):p for p in out.get("points",[])}
        shapes = [(op,op.pid or added.get(id(op))) for op in changes if op.shape]
        if inline and shapes:
            inline_curves.annotate(out, [(op.shape,op.xyw,pid) for op,pid in shapes],
                                   actual, source="inline_mixed_readback")
            shapes = []
        # Skip only confirmed identical linear shapes. Native curve requests otherwise retain their own undo semantics.
        shapes = [(op,pid) for op,pid in shapes if op.shape not in ("linear","ramp")
                  or actual.get(pid,{}).get("curve_shape")!="linear"]
        if shapes:
            out["curve_history_note"] = "Additional native curve edits can produce separate Undo steps."
            _shapes(session,project,channel,key,lane,frame,shapes,out,checkpoint)
        actual = {point_id(p):p for p in out.get("points",[])}
        if added:
            out["added"] = [actual[added[id(e)]] for e in writes if id(e) in added and added[id(e)] in actual]
        if out["status"]=="applied" and not out["operation_count"]:
            out["status"]="no_change"
        if out.get("status")=="applied" and action!="delete_points" and any(e.code!=5 for e in changes):
            if plugin:
                out["automation_read_write"]=studio._plugin_automation_rw(session,project,plugin_id,enable_read=True,checkpoint=checkpoint)
            else:
                out["automation_read_write"]=studio._channel_automation_rw(session,project,channel,enable_read=True,checkpoint=checkpoint)
                ch.refresh_channel_frame(session,project,channel,key,out)
        return out
