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


class LaneMissing(ValueError):
    """Cubase confirmed that this control has no automation lane yet."""


def lane_name(session, key):
    """What the caller asked for. A plug-in lane travels under a stand-in key on 16."""
    binding = getattr(getattr(session, "turn", None), "lane_binding", None)
    return f"plug-in parameter {binding.parameter_id}" if binding is not None else key


@dataclass
class _Create:
    lo: float
    hi: float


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
    if (not insertions and len(ids) == len(rows)
            and not any(r.get("protected") and r["t"] in (lo,hi) for r in rows)):   # such an edge point stays, as before
        return [r["pid"] for r in rows], []  # The whole lane is cleared: no curve is left whose edges need keeping.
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


def _kept_edges(rows, lo, hi, deleted, gain):
    """The points boundary='preserve' left on an edge of the range, with their values."""
    from ..musical_notation import linear_to_db
    gone, kept = set(deleted), []
    for r in rows:
        if r["t"] in (lo,hi) and r["pid"] not in gone:
            v = r["v"]
            unit = ({"linear_gain":v,"db":None if v is None else linear_to_db(v) if v > 0 else "negative_infinity"}
                    if gain else {"normalized":v})
            kept.append({"point_id":r["pid"],"project_seconds":r["t"],**unit})
    return {"kept_edge_points":kept,"kept_edge_note":"These points lie exactly on an edge of the range. They keep their "
            "value, and the curve runs on from it. boundary='points_only' removes them too, a new point at that position "
            "sets another value."} if kept else {}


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


def _before_zero(selected, moved, unit):
    early = [(r,x) for r,x in zip(selected,moved,strict=True) if x<0]
    if early:
        r,x = early[0]
        raise ValueError(f"A shifted point would precede project time zero: point {r['pid']} at {r['t']:g} s would land at "
                         f"{x:g} {unit}{f', {len(early)} points in all' if len(early)>1 else ''}. Nothing was changed. "
                         "Start the range after it or shift less.")


def _shift_plan(studio,session,project,rows,lo,hi,ids,shift_seconds,shift_ticks,*,key,delta,scale):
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
        _before_zero(selected,ticks,"tick")
        times = map_project_ticks(session,project,tuple(ticks))
    else:
        times = [r["t"]+shift_seconds for r in selected]
        _before_zero(selected,times,"seconds")
    if delta is None and scale is None:
        return [Change(3,p["pid"],sec) for p,sec in zip(selected,times,strict=True) if sec!=p["t"]], {}
    from ..facade import _offset_terms446, _offset_values446
    if key == "mute":
        raise ValueError("Mute is on/off. Use shift alone or edit_points with 0/1 and a position.")
    mult, add = _offset_terms446(delta, scale)
    gain = key not in ("pan", "plugin_parameter")
    chosen = [(p["pid"], p["t"], p["v"]) for p in selected]
    if any(v is None for _, _, v in chosen):
        raise ValueError("A selected point has no readable value for a relative change.")
    values, summary = _offset_values446(studio, session, chosen, gain, mult, add)
    # Use pre-move membership once. A zero-gain point can still move.
    # No shape operations: original IDs, shape and Bezier handles travel together.
    changes = []
    for p, sec in zip(selected, times, strict=True):
        pid = p["pid"]
        value = values.get(pid)
        if value == p["v"]:
            value = None
        if sec != p["t"]:
            changes.append(Change(4 if value is not None else 3, pid, sec, value))
        elif value is not None:
            changes.append(Change(2, pid, value=value))
    summary.update({"shift_ticks":shift_ticks} if shift_ticks is not None else {"shift_seconds":shift_seconds})
    return changes, summary


def _thin_plan(session, rows, lo, hi, ids, tolerance, shift, gain, discrete):
    """Points of the range that may go, and the moves of the others. Tolerance in dB for volume and sends, else normalized."""
    from .midi_program import thin_indices
    from ..musical_notation import linear_to_db
    if type(tolerance) not in (int,float) or not isfinite(tolerance) or tolerance < 0:
        raise ValueError("thin must be a non-negative maximum error (dB for volume and sends, else normalized).")
    ids = set(ids or ())
    if ids and not ids <= {r["pid"] for r in rows}:
        raise ValueError("Unknown point_id for this lane.")
    picked = [i for i,r in enumerate(rows) if (not ids or r["pid"] in ids) and lo<=r["t"]<=hi]
    if not picked:
        raise ValueError("No automation points in the requested range.")
    if any(rows[i]["v"] is None for i in picked):
        raise ValueError("The value of a point in this range is unknown. Nothing was thinned.")
    metric = getattr(type(session), "lane_gain_db", None) if gain else None
    def db(v): return metric(v) if metric else linear_to_db(max(v,1e-6))
    def distance(i,g):
        seen, estimated = table[i]["shown"], db(g)
        # Two silent values coincide; silence and a finite gain never do.
        return 0.0 if metric and seen == estimated else abs(seen - estimated)
    chosen, span = set(picked), rows[picked[0]:picked[-1]+1]
    table = [dict(project_tick=r["t"],value=r["native"] if gain else r["v"] or 0.,shown=db(r["v"] or 0.) if gain else r["v"] or 0.,
                  controller=-1,curve="hold" if discrete or r["shape"]=="step" else r["shape"],
                  keep=picked[0]+i not in chosen or bool(r["protected"])) for i,r in enumerate(span)]
    def off(pairs):
        found = []
        for k in range(0,len(pairs),16):
            part = pairs[k:k+16]
            found += [distance(i,g) for (i,_),g in zip(part,
                      ch._convert_channel_automation_gains(session,"native_to_linear",tuple(v for _,v in part)),strict=True)]
        return found
    gone = {span[i]["pid"] for i in thin_indices(table,tolerance,off if gain else None)}
    return ([Change(5,pid) for pid in (r["pid"] for r in span) if pid in gone]+[e for e in shift if e.pid not in gone],
            dict(points_in_range=len(picked),thinned_count=len(gone),kept_count=len(picked)-len(gone),
                 thin_tolerance=tolerance,thin_unit="db" if gain else "normalized"))


def _hard_edges(studio, rows, lo, hi, key, convert, delta, scale, gain, *, adjust=None):
    """new = old * scale + delta inside the range only: at each edge the old and the new value stand at the same position."""
    from ..musical_notation import linear_to_db, db_to_linear
    for name,v in (("delta",delta),("scale",scale)):
        if v is not None and (type(v) not in (int,float) or not isfinite(v)):
            raise ValueError(f"{name} must be a finite number.")
    if not rows:
        raise ValueError("No automation points on this lane.")
    if not lo < hi:
        raise ValueError("boundary='hard_edges' needs an end after position.")
    mult, add = float(1. if scale is None else scale), float(0. if delta is None else delta)
    clamped = []
    def new(v, name):
        if v is None:
            raise ValueError("The value of a point in this range is unknown. Nothing was changed.")
        if gain and v <= 0:
            return v
        if adjust is not None:
            result, hit = adjust(v, mult, add, studio._OFFSET_MAX_DB)
            if hit:
                clamped.append(name)
            return result
        if gain and v <= 1e-6:  # linear_to_db and db_to_linear call this silence
            return v
        want = (linear_to_db(v) if gain else v)*mult+add
        top = min(want,studio._OFFSET_MAX_DB) if gain else min(1.,max(0.,want))
        if top != want: clamped.append(name)
        return db_to_linear(top) if gain else top
    inner = [r for r in rows if lo < r["t"] < hi]
    changes = [Change(2,r["pid"],value=new(r["v"],r["pid"])) for r in inner]
    changes = [e for e,r in zip(changes,inner,strict=True) if e.value != r["v"]]
    for edge,side in ((lo,"left"),(hi,"right")):
        here = [r for r in rows if r["t"]==edge]
        try:
            if side=="left" and here and here[-1]["shape"] not in ("linear",None):
                raise ValueError
            old = _edge(rows,edge,key,convert,side)
        except ValueError:
            raise ValueError(f"boundary='hard_edges' cannot split the curved segment at the {side} edge ({edge:g} s). "
                             "Put that edge on a straight segment, or leave boundary out: the curve then ramps to the "
                             "neighbouring points. Nothing was changed.") from None
        # A jump may stand here already: the point on the far side of the edge stays, the one on the near side is changed.
        inside = here[-1 if side=="left" else 0]["v"] if here else old
        if old is None:
            raise ValueError("The value of a point on an edge of this range is unknown. Nothing was changed.")
        pair = [(old,"outside"),(new(inside,side+"_edge"),"inside")]
        changes += [Change(5,r["pid"]) for r in here]
        changes += [Change(1,sec=edge,value=v,guard=f"{side}_{where}") for v,where in (pair if side=="left" else pair[::-1])]
    return changes, dict(points_in_range=len(inner),clamped_point_ids=clamped,clamped_count=len(clamped),
                         formula=f"new = old * {mult:g} + {add:g}",unit="db" if gain else "normalized",
                         range={"start_seconds":lo,"end_seconds":hi,"boundary":"hard_edges"})


def _without_lane(session, project, action, points, lo, hi, expected_revision, name, token):
    """No lane: a range holds nothing to remove. New points are checked here, the plain add then creates the lane."""
    from .. import facade as f
    if expected_revision is not None:
        raise a.AutomationRevisionChanged(None)
    if action not in ("add_points","delete_points"):
        raise ValueError(f"No automation lane for {name} yet. Use add_points first.")
    if action=="delete_points" and points:
        raise ValueError("Use add_points with replace=true to supply new points.")
    if not points:
        return dict(status="no_change",operation_count=0,undo_steps=0,lane_present=False,**token,
                    note=f"No automation lane for {name}, so there was nothing to clear.")
    if any(p.position is None or p.offset is not None for p in points):
        raise ValueError("Each replacement point needs a project position.")
    times = ch.map_musical_positions_to_seconds(session,project,[f._automation_write_position(p.position) for p in points])
    if any(not lo<=t<=hi for t in times):
        raise ValueError("Replacement points require a value inside position..end.")
    return _Create(lo,hi)


def execute(studio,target,action,**kw):
    out = _execute(studio,target,action,**kw)
    if not isinstance(out,_Create):
        return out
    rng = dict(start_seconds=out.lo,end_seconds=out.hi,inclusive=True,boundary=kw["boundary"])
    out = studio.automation_edit(target,"add_points",channel=kw["channel"],parameter_key=kw["key"],
              plugin_id=kw["plugin_id"],parameter_id=kw["parameter_id"],points=kw["points"],
              step_mode=kw["step_mode"],checkpoint=kw["checkpoint"])
    if out.get("status")=="applied":
        out.update(replacement_range=rng,deleted_point_ids=[])
        made = out.get("lane_created")
        if not (out.get("lane_auto_created") or isinstance(made,dict) and made.get("status")=="created"):
            out["replacement_note"] = "The lane appeared during this call. The points were added, points already in it were not removed."
    return out


def _execute(studio,target,action,*,channel,key,plugin_id,parameter_id,edits,points,point_ids,
            position,end,boundary,shift_seconds,shift_ticks,expected_revision,checkpoint,step_mode,
            thin=None,delta=None,scale=None):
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
        stepped_alias = False
        if plugin:
            try:
                lane = a._read_plugin_lane(session,a._plugin_scope(project,plugin_id,parameter_id))
            except (f.PreWriteRefusal,BridgeError) as exc:
                if not studio._plugin_lane_missing(session,project,plugin_id,parameter_id,exc):
                    raise
                return _without_lane(session,project,action,points,lo,hi,expected_revision,
                                     f"plug-in parameter {parameter_id}",dict(plugin_id=plugin_id,parameter_id=parameter_id))
            lane.check_revision(expected_revision)
            token = {"revision":lane.revision,"plugin_id":plugin_id,"parameter_id":parameter_id}
            rows = [dict(t=p.time,tick=p.project_tick,pid=p.id,v=p.linear_gain,native=p.native,shape=p.curve_shape,
                         protected=p.property_store!="0") for p in lane.points]
            initial = [a._public_plugin_point(p) for p in lane.points]
        else:
            channel = studio._resolve_channel_id(session,project,channel)
            try:
                preview = studio._stable_channel_preview(session,project,channel,key,gain)
            except LaneMissing:
                return _without_lane(session,project,action,points,lo,hi,expected_revision,
                                     lane_name(session,key),dict(channel_id=channel,parameter_key=key))
            snap = preview["snapshot"]
            ch.check_channel_revision(session,project,channel,key,snap,expected_revision)
            info = ch.lane_from_preview(channel,key,preview)
            token = {"frame":snap["frame"],"revision":info.get("revision"),"channel_id":channel,"parameter_key":key}
            initial, frame = info["points"],snap
            qualifier = getattr(session, "discrete_plugin_lane", None)
            stepped_alias = key == "pan" and callable(qualifier) and qualifier(key, preview) is True

            def current_value(p):
                if stepped_alias:
                    # Unknown legacy indices are not proof of a no-op. No
                    # validation of unrelated scalars is needed to shape a point.
                    return ch.channel_normalized_value(p) if p.get("step_index") is not None else None
                return p.get("linear_gain") if gain else p["native_float_value"]

            axis = None
            if (initial and (ranged or action == "offset_points")
                    and preview.get("time_unit") in ("stored_native_ticks", "stored_native_time")):
                resolve = getattr(type(session), "lane_plan_times", None)
                if resolve is not None:
                    relative = (thin is not None and shift_seconds is None and shift_ticks is None
                                and position is None and end is None)
                    axis = resolve(session, preview, relative_only=relative,
                                   needs_add=boundary == "hard_edges" or (action == "add_points" and bool(points)))
            rows = [dict(t=p["context_scalar_time"] if axis is None else axis[p["point_id"]],
                         tick=p.get("project_tick"),pid=p["point_id"],
                         v=current_value(p), native=p["native_float_value"],
                         shape=p.get("curve_shape"),protected=p.get("generic_property_store_token") not in ("0",None))
                    for p in initial]
        by_id = {p["pid"]:p for p in rows}
        kept = {}
        discrete = stepped_alias or key=="mute" or plugin and lane.codec is not None
        extra = {}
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
            if boundary=="preserve":
                kept = _kept_edges(rows,lo,hi,deleted,gain)
        elif action=="offset_points" and boundary=="hard_edges":
            if discrete:
                raise ValueError("boundary='hard_edges' is for continuous lanes. A stepped lane already changes at its points.")
            changes,extra = _hard_edges(studio,rows,lo,hi,key,
                lambda raw: ch._convert_channel_automation_gains(session,"native_to_linear",(raw,))[0] if gain else raw,
                delta,scale,gain,adjust=getattr(type(session), "offset_lane_gain", None) if gain else None)
        elif action=="offset_points":
            changes = []
            if shift_seconds is not None or shift_ticks is not None:
                changes,extra = _shift_plan(studio,session,project,rows,lo,hi,point_ids,shift_seconds,shift_ticks,
                                            key=key,delta=delta,scale=scale)
                if not changes:
                    token.update(extra)
            if thin is not None:
                changes,extra = _thin_plan(session,rows,lo,hi,point_ids,thin,changes,gain,discrete)
                if not changes:
                    token = {**token,**extra}
        else:
            options = _options(studio,session,project,plugin_id,parameter_id,edits) if plugin else {}
            changes = _existing_plan(studio,session,project,edits,key,by_id,options)
        if not changes:
            return dict(status="no_change",operation_count=0,undo_steps=0,**token,**kept)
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
            out,lane,added = _write_plugin(session,lane,writes,checkpoint,ranged or boundary=='hard_edges')
        else:
            out,frame,added = _write_channel(session,project,channel,key,preview,writes,checkpoint,ranged or boundary=='hard_edges')
        f._step_receipt(out,emulation)
        if out["status"]=="incomplete":return out
        out.update(extra)
        out["changed_point_ids"] = [op.pid for op in changes if op.pid and op.code!=5]
        out["deleted_point_ids"] = [op.pid for op in writes if op.code==5]
        out.update(kept)
        if ranged:
            out.update(replacement_range={"start_seconds":lo,"end_seconds":hi,"inclusive":True,"boundary":boundary})
            if out["status"]=="applied" and out["deleted_point_ids"] and out.get("points")==[]:
                out["replacement_range"]["boundary"] = "points_only"    # no edge value was kept
                out.update(lane_emptied=True, lane_note="The lane has no points left, so no curve plays outside this range "
                           "either. Read the control for its current value.")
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
