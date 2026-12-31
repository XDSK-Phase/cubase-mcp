"""Range and curve edits over the same native MIDI row protocol as notes.

A range is half-open in project time. Only the explicit destination pairs
are replaced. Existing attached curves share the row transaction. New
curves are applied to proven inserted identities, never to a guessed index.
"""
from __future__ import annotations

from collections import defaultdict
from math import isfinite, floor
from . import midi_caps, midi_part_events as mpe, midi_read_fast as fast
from .mailbox import BridgeError, ModalDialogUp
from .repeat import TimeAxis, placements
from .music import ProjectTick

CAP = "inspect_midi_curve_rows"
FAMILIES = {"cc":"cc", "pitch_bend":"pitch_bend", "channel_pressure":"pressure",
            "poly_pressure":"poly_pressure", "program_change":"program"}


def supports(part):
    return getattr(part.project, "supports", lambda k: False)(CAP) is True


def tick(value, axis):
    from ..facade import _automation_position, _automation_tick
    n = _automation_tick(_automation_position(value), axis)
    if not isfinite(n) or n < 0:
        raise ValueError("Specify a non-negative project position.")
    return round(n) if abs(n - round(n)) < 1e-7 else n


def limits(start, end, axis):
    a = tick(start, axis) if start is not None else None
    b = tick(end, axis) if end is not None else None
    if a is not None and b is not None and b <= a:
        raise ValueError("end must be after start. Ranges include start and exclude end.")
    return a, b


def selected(rows, a, b, channel):
    for row in rows:
        if channel is not None and row.get("channel") != channel:
            continue
        if a is not None or b is not None:
            t = row.get("project_tick")
            if type(t) not in (int,float) or not isfinite(t):
                raise BridgeError("Cubase did not verify the project's MIDI event positions.")
            if (a is not None and t < a - 1e-6) or (b is not None and t >= b - 1e-6):
                continue
        yield row


def page(raw, key, grid, tempo, start=None, end=None, channel=None, offset=0, limit=None):
    if offset < 0 or (limit is not None and limit < 1):
        raise ValueError("Use offset >= 0 and a positive limit.")
    a, b = limits(start,end,TimeAxis(grid,tempo))
    rows = raw[key]
    matched = list(selected(rows,a,b,channel))
    chunk = matched[offset:None if limit is None else offset+limit]
    more = len(matched) > offset + len(chunk)
    return {**raw, key:chunk, "matched":len(matched), "total":len(rows), "returned":len(chunk), "offset":offset,
            "truncated":more, "next_offset":offset+len(chunk) if more else None,
            ("control_count" if key=="controls" else "event_count"):len(chunk)}


# Bank select, data entry, RPN/NRPN and channel mode: every message counts, even a repeated value.
MESSAGES = frozenset((0,6,32,38,*range(96,102),*range(120,128)))


def _held(rows, tolerance):
    """Stepped points whose removal moves the held value by at most the tolerance: until the next kept point the last one holds."""
    drop, last, n = set(), 0, len(rows)
    for i in range(1,n):
        a, b = rows[last], rows[i]
        exact = i==n-1 or b["controller"] in range(64,70)       # the final value and pedals: only a repeat goes
        if (a.get("curve",a.get("shape"))=="hold" and b.get("curve",b.get("shape"))=="hold"
                and b["controller"] not in MESSAGES and not b.get("keep")
                and rows[i-1]["project_tick"]<b["project_tick"]
                and (i==n-1 or b["project_tick"]<rows[i+1]["project_tick"])
                and abs(b.get("shown",b["value"])-a.get("shown",a["value"])) <= (0 if exact else tolerance+1e-10)):
            drop.add(i)
        else:
            last = i
    return drop


def thin_indices(rows, tolerance, error=None):
    """Indices left out. Stepped points follow the held value, linear ones a piecewise-linear simplification that preserves
    extrema and plateaus. error([(index, interpolated value)]) measures in another unit than the interpolated one."""
    if not isfinite(tolerance) or tolerance < 0:
        raise ValueError("thin must be a non-negative maximum error in CC units.")
    # range_rows groups by controller and channel. Both the held pass and the
    # later straight-line pass must leave stateful MIDI messages intact.
    if rows and rows[0]["controller"] in MESSAGES:
        return set()
    held = _held(rows, tolerance)
    if held:
        left = [i for i in range(len(rows)) if i not in held]
        return held | {left[i] for i in thin_indices([rows[i] for i in left], tolerance,
                       error and (lambda pairs: error([(left[i],v) for i,v in pairs])))}
    n = len(rows)
    if n < 3:
        return set()
    t, v = zip(*[(r["project_tick"],r["value"]) for r in rows])
    keep = {0,n-1}
    for i in range(1,n-1):
        if (v[i]-v[i-1])*(v[i+1]-v[i]) <= 0 and not (v[i-1]==v[i]==v[i+1]):
            keep.add(i)
    keep.update(i for i,r in enumerate(rows) if r.get("keep"))
    for i in range(n-1):
        if t[i]>=t[i+1]:
            keep.update((i,i+1))
        # Nonlinear/stepped and unreported shapes: only remove identical
        # constant runs on known hold segments. Unknown shape stays intact.
        shape = rows[i].get("curve",rows[i].get("shape"))
        if shape!="linear" and not (shape=="hold" and v[i]==v[i+1]):
            keep.update((i,i+1))
        if shape=="hold" or rows[i]["controller"] in range(64,70):
            if v[i]!=v[i+1]:
                keep.update((i,i+1))
    ordered = sorted(keep)
    todo = list(zip(ordered,ordered[1:]))
    while todo:
        spans,todo,guess = [s for s in todo if s[1]>s[0]+1],[],[]
        for left,right in spans:
            slope=(v[right]-v[left])/(t[right]-t[left])
            guess.extend((i,v[left]+(t[i]-t[left])*slope) for i in range(left+1,right))
        if not guess:
            break
        off=iter(error(guess) if error else [abs(v[i]-g) for i,g in guess])
        for left,right in spans:
            worst,hit=max((next(off),i) for i in range(left+1,right))
            if worst>tolerance+1e-10:
                keep.add(hit)
                todo.extend(((left,hit),(hit,right)))
    return set(range(n))-keep


def fresh(session, part, kinds=None, *, scope=True):
    data = fast.read_part(session,part,kinds or ["cc"],cohort=scope,seconds=False)
    if data is None:
        raise BridgeError("This bridge did not return the complete controller rows needed for the edit.")
    return data


def guard(data, part):
    if supports(part) and not data.get("lane_revision"):
        raise BridgeError("The current bridge omitted the lane revision. Read the MIDI Part again.")
    return data.get("lane_revision") if supports(part) else None


def submit(session, part, rows, checkpoint, data=None):
    if not rows:
        return {"part_id":part.id,"status":"no_change","undo_steps":0,"operation_count":0,"batches":[]}
    for row in rows:
        row.wire()
    if not midi_caps.engine52(part.project) or len(rows)>midi_caps.ENGINE_ROWS:
        raise ValueError("This mixed edit needs a single native MIDI row batch. No requests were sent.")
    stamp=guard(data,part) if data else None
    result=mpe.edit_part_events(session,part,rows,checkpoint,lane_revision=stamp)
    result["batches"]=result.pop("requests")
    result["operation_count"]=len(result["batches"])
    if result["status"]!="applied":
        result["automatic_retry_allowed"]=False
    if data and (shared:=data.get("shared_copy")) and shared.get("is_shared"):
        result["shared_copy"]=shared
        result["affected_part_ids"]=[part.project.id+"."+p for p in shared.get("cohort_part_ids",())]
    return result


def cc_rows(data):
    return [{"id":r["event_id"],"controller":r["data1"],"project_tick":r["tick"],
             "value":fast.decode7(r["data2_normalized"]),"channel":r["channel"]+1,
             **{k:r[k] for k in ("curve","bezier_xyw","curve_status") if k in r}}
            for r in data["rows"] if r["kind"]=="cc"]


def range_limits(axis,*,controller,channel,start,end,scale=None,delta=None,thin=None,delete=False,explicit_part=False):
    if controller is not None and (type(controller)!=int or not 0<=controller<=127):
        raise ValueError("controller must be 0..127.")
    if channel is not None and (type(channel)!=int or not 1<=channel<=16):
        raise ValueError("channel must be 1..16.")
    if (delete or not explicit_part) and all(x is None for x in (controller,channel,start,end)):
        raise ValueError("Name a controller, channel or time range for this CC operation.")
    if not delete and all(x is None for x in (scale,delta,thin)):
        raise ValueError("Set scale, delta or thin for the CC range.")
    if not all(x is None or isfinite(x) for x in (scale,delta,thin)) or (thin is not None and thin<0):
        raise ValueError("Scale and delta must be finite and thin must be non-negative.")
    return limits(start,end,axis)


def range_rows(data,a,b,*,controller,channel,scale=None,delta=None,thin=None,delete=False):
    groups=defaultdict(list)
    for r in selected(cc_rows(data),a,b,channel):
        if controller is None or r["controller"]==controller:
            groups[r["controller"],r["channel"]].append(r)
    rows,removed,changed,clipped,protected=[],[],[],[],0
    for group in groups.values():
        group.sort(key=lambda r:r["project_tick"])
        for r in group:
            r["before"]=r["value"]
            n=r["value"]*(1 if scale is None else scale)+(delta or 0)
            if not isfinite(n):
                raise ValueError("Non-finite MIDI value after scale and delta.")
            if not 0<=n<=127:
                clipped.append(r["id"])
            r["value"]=max(0,min(127,floor(n+.5)))
        drop=thin_indices(group,thin) if thin is not None else set()
        for i,r in enumerate(group):
            if delete or i in drop:
                rows.append(mpe.Row("del",r["id"]))
                removed.append(r["id"])
            elif r["value"]!=r["before"]:
                rows.append(mpe.Row("val",r["id"],a=r["value"]))
                changed.append({"id":r["id"],"value":r["value"]})
            if thin is not None and r.get("curve") not in ("linear","hold"):
                protected+=1
    return rows,removed,changed,clipped,protected,sum(map(len,groups.values()))


def range_report(out,removed,changed,clipped,protected,matched,a,b,thin):
    applied=out["status"]=="applied"
    out.update(matched=matched,clipped_count=len(clipped),clipped_ids=clipped,
               deleted_ids=removed if applied else [],changed=changed if applied else [],
               protected_shape_count=protected, range_ticks=[a,b])
    if protected:
        out["thin_note"]="Kept points with nonlinear or unavailable interpolation and their segment endpoints."
    if thin is not None:
        out["thin_tolerance"]=thin
        gone=len(removed) if applied or not removed else None      # an unfinished edit does not claim a count
        out.update(thinned_count=gone,kept_count=None if gone is None else matched-gone)
    return out


def range_edit(session,part,axis,checkpoint,*,controller,channel,start,end,scale=None,delta=None,thin=None,delete=False,explicit_part=False):
    a,b=range_limits(axis,controller=controller,channel=channel,start=start,end=end,
                     scale=scale,delta=delta,thin=thin,delete=delete,explicit_part=explicit_part)
    data=fresh(session,part)
    rows,*summary=range_rows(data,a,b,controller=controller,channel=channel,
                             scale=scale,delta=delta,thin=thin,delete=delete)
    out=submit(session,part,rows,checkpoint,data)
    return range_report(out,*summary,a,b,thin)


def _ramp_rows(point, family, start, channel, a, b, axis, index, capacity):
    """Keep the original event encoding and the project's own position conversions."""
    from math import cos, expm1, log1p, pi
    from .repeat import parse_length
    ramp = point.ramp
    path = f"points[{index}].ramp"
    if family == "program":
        raise ValueError(f"{path}: Program Change is discrete. Supply individual program_number points.")
    terminal = tick(ramp.end, axis) - 1
    if terminal <= start:
        raise ValueError(f"{path}: allow two distinct ticks for the start and end-1, or send one point.")
    step = parse_length(ramp.every)
    if not isfinite(step.amount) or step.amount <= 0:
        raise ValueError(f"{path}.every must advance time.")
    bend = family == "pitch_bend"
    signed = bend and point.signed_value is not None
    low, high = (-8192, 8191) if signed else (0, 16383 if bend else 127)
    if not low <= ramp.to <= high:
        raise ValueError(f"{path}.to must be {low}..{high} in the start value's units.")
    end_value = ramp.to + (8192 if signed else 0)
    pair = family in ("cc", "poly_pressure")
    first = b if pair else a

    def row(t, value):
        return point, family, t, channel, a if pair else value, value if pair else None

    def fraction(x):
        if ramp.shape == "sine":
            return 0.5 - 0.5 * cos(pi * x)
        if ramp.shape == "exponential":
            return expm1(3 * x) / expm1(3)
        if ramp.shape == "logarithmic":
            return log1p(expm1(3) * x) / 3
        return x

    seconds = step.unit == "s"
    if seconds:
        if axis.tempo is None:
            raise ValueError(f"{path}: seconds require the project's tempo map.")
        elapsed = axis.tempo.tick_to_seconds(terminal) - axis.tempo.tick_to_seconds(start)
    else:
        elapsed = terminal - start
    if not isfinite(elapsed) or elapsed <= 0:
        raise ValueError(f"{path}: the time base did not resolve to an increasing interval.")
    yield row(start, first)
    previous = start
    n = 1
    while True:
        if n >= capacity:
            raise ValueError(f"{path} exceeds the native MIDI batch size. Split the span or increase every.")
        current = axis.shift(start, step, n)
        if not isfinite(current) or current <= previous:
            raise ValueError(f"{path}.every does not advance on this time base.")
        if current >= terminal - 1e-7:
            break
        t = round(current) if abs(current-round(current)) < 1e-7 else current
        progress = (n * step.amount if seconds else t - start) / elapsed
        value = first + (end_value - first) * fraction(max(0.0, min(1.0, progress)))
        yield row(t, floor(value + 0.5))
        previous = t
        n += 1
    yield row(terminal, end_value)


def add_plan(points,axis,default_channel,repeat,*,capacity=midi_caps.ENGINE_ROWS):
    from ..facade import parse_pitch, AutomationRepeat
    if not points:
        raise ValueError("Specify at least one controller point.")
    base=[]
    for i,p in enumerate(points):
        family=FAMILIES[getattr(p,"kind","cc")]
        ch=p.channel or default_channel
        pos=tick(p.position,axis)
        if family=="cc":
            a,b=p.controller,p.value
        elif family=="pitch_bend":
            if (p.value is None)==(p.signed_value is None):
                raise ValueError(f"points[{i}] specify value or signed_value for pitch bend.")
            a,b=(p.value if p.value is not None else p.signed_value+8192),None
        elif family=="program":
            a,b=p.program_number,None
        elif family=="pressure":
            a,b=p.pressure,None
        else:
            a,b=(parse_pitch(p.note_number) if p.note_number is not None else None),p.pressure
        if a is None or (family=="poly_pressure" and b is None):
            raise ValueError(f"points[{i}] missing required {family} fields.")
        if getattr(p, "ramp", None) is not None:
            base.extend(_ramp_rows(p,family,pos,ch,a,b,axis,i,capacity-len(base)))
        else:
            base.append((p,family,pos,ch,a,b))
    anchor=min(c[2] for c in base)
    groups=[anchor]
    if repeat:
        repeat=AutomationRepeat.model_validate(repeat) if isinstance(repeat,dict) else repeat
        until=tick(repeat.until,axis) if repeat.until is not None else None
        groups=placements(axis,anchor,repeat.every,repeat.count,until)
    if len(base)*len(groups) > capacity and any(getattr(p,"ramp",None) is not None for p in points):
        raise ValueError(f"The expanded ramps exceed the native {capacity}-row batch. Split the span or increase every.")
    result=[(p,k,t+(g-anchor),c,a,b) for g in groups for p,k,t,c,a,b in base]
    if not result:
        raise ValueError("No group starts before repeat.until.")
    return result


def _id_key(k,ch,a):
    return k,ch,(a if k in ("cc","poly_pressure") else None)


def _wire_time(t,axis):
    if t<0 or not isfinite(t):
        raise ValueError("Invalid MIDI position.")
    if float(t).is_integer():
        return f"t:{int(t)}"
    if not axis.tempo:
        raise ValueError("Sub-tick MIDI positions require the project's tempo map.")
    return f"s:{axis.tempo.tick_to_seconds(t):.17g}"


def _curve_row(p,eid,k):
    return mpe.Row("curve",event_id=eid,family=k,curve=p.curve,xyw=p.bezier_xyw)


def defaults(points):
    return [i for i,p in enumerate(points) if p.curve=="bezier" and "bezier_xyw" not in p.model_fields_set]


def replacement_targets(plan,replace):
    if isinstance(replace,dict):
        from ..facade import MidiReplaceRange
        replace=MidiReplaceRange.model_validate(replace)
    pairs={_id_key(k,ch,a) for p,k,t,ch,a,b in plan}
    return pairs,replace


def replacement_rows(data,pairs,axis,replace):
    rows,deleted=[],[]
    if replace is not None:
        lo,hi=limits(replace.start,replace.end,axis)
        for r in selected((dict(r,project_tick=r["tick"]) for r in data["rows"]),lo,hi,None):
            if _id_key(r["kind"],r["channel"]+1,r["data1"]) in pairs:
                rows.append(mpe.Row("del",r["event_id"]))
                deleted.append(r["event_id"])
    return rows,deleted


def insertion_summary(p,k,t,ch,a,b):
    item={"project_tick":t,"channel":ch}
    if k=="cc":
        item.update(controller=a,value=b)
    else:
        item.update(kind=p.kind, **({"note_number":a,"pressure":b} if k=="poly_pressure" else
                    {"program_number":a} if k=="program" else {"pressure":a} if k=="pressure" else {"value":a}))
    return item


def add(session,part,plan,axis,replace,checkpoint):
    if not midi_caps.engine53(part.project) and any(k!="cc" for _,k,*_ in plan):
        raise ValueError("This bridge lacks mixed lane insertion.")
    pairs,replace=replacement_targets(plan,replace)
    data=fresh(session,part,sorted({key[0] for key in pairs}))
    rows,deleted=replacement_rows(data,pairs,axis,replace)
    inserted=[]
    for i,(p,k,t,ch,a,b) in enumerate(plan):
        if t < data["origin"]-1e-6:
            raise ValueError(f"points[{i}] falls before the stored Part origin.")
        if p.curve:
            _curve_row(p,"1",k).wire()
        rows.append(mpe.Row("ins_"+k,position=_wire_time(t,axis),a=a,b=b,channel0=ch-1))
        inserted.append(insertion_summary(p,k,t,ch,a,b))
    out=submit(session,part,rows,checkpoint,data)
    out["added"]=[]
    if out["status"]!="applied":
        return out
    out["deleted_ids"]=deleted
    out["inserted_count"]=len(plan)
    wanted=[i for i,c in enumerate(plan) if c[0].curve]
    out["bezier_default_indices"]=defaults([c[0] for c in plan])
    out["insert_status"]="applied"
    try:
        ids=out.get("input_order_event_ids")
        current=None
        if len(ids or [])!=len(plan):
            # Legacy IDs are in host time order. Require a unique match, including
            # time and MIDI channel, never zip those IDs with the request.
            current=fresh(session,part,sorted({key[0] for key in pairs}),scope=False)
            ids=match_inserted(current["rows"],out["new_event_ids"],plan)
        out["added"]=[dict(item,id=eid) for item,eid in zip(inserted,ids)]
        # Added rows now own the proven IDs. Don't send the same list twice more.
        out.pop("new_event_ids",None)
        out.pop("input_order_event_ids",None)
        if not wanted:
            return out
        if supports(part):
            stamp=out.get("lane_revision")
            if not stamp or (current and current.get("lane_revision")!=stamp):
                raise BridgeError("The inserted lanes changed. Read them before setting shapes.")
            shapes=submit(session,part,[_curve_row(plan[i][0],ids[i],plan[i][1]) for i in wanted],
                          checkpoint,{"lane_revision":stamp})
            out.update(curve_edit=shapes,operation_count=out["operation_count"]+shapes["operation_count"],
                       undo_steps=out.get("undo_steps",0)+shapes.get("undo_steps",0))
            out["batches"]+=shapes.get("batches",[])
            if shapes.get("lane_revision"):
                out["lane_revision"]=shapes["lane_revision"]
            for name in ("recording_note","result_unknown","failed_batch_outcome"):
                if name in shapes:
                    out[name]=shapes[name]
            if shapes["status"]!="applied":
                raise BridgeError(shapes.get("error") or "Cubase did not verify curve shapes.")
        else:
            from ..adapters.midi_cc_curve import edit_curve_shape
            out["curve_edits"]=[]
            for i in wanted:
                p,k=plan[i][:2]
                result=edit_curve_shape(session,part,ids[i],p.curve,family={"pitch_bend":"pitch_bend14",
                            "pressure":"channel_pressure"}.get(k,k),bezier_xyw=p.bezier_xyw,checkpoint=checkpoint)
                out["curve_edits"].append(result)
                out["operation_count"]+=1
                out["undo_steps"]+=result.get("undo_steps",int(result["status"]=="applied"))
                if result["status"]!="applied":
                    raise BridgeError(result.get("error") or "Curve edit failed.")
        out["curves_verified"]=len(wanted)
        for i in wanted:
            p=plan[i][0]
            out["added"][i]["curve"]=p.curve
            if p.bezier_xyw:
                out["added"][i]["bezier_xyw"]=list(p.bezier_xyw)
    except (BridgeError,ModalDialogUp,ValueError,OSError) as exc:
        if isinstance(exc,ModalDialogUp):
            out["modal_windows"]=exc.dialogs
            out["curve_request_not_submitted"]=True
        out.update(status="incomplete",failed_stage="curve_edit" if wanted else "identify_insertions",
                   error=str(exc), automatic_retry_allowed=False)
        if getattr(exc,"outcome",None)=="unknown":
            out["result_unknown"]=True
    return out


def match_inserted(rows,new_ids,plan):
    candidates=defaultdict(list)
    targets=set(new_ids)
    for r in rows:
        if r["event_id"] in targets:
            candidates[_id_key(r["kind"],r["channel"]+1,r["data1"])].append(r)
    used=set()
    result=[]
    for p,k,t,ch,a,b in plan:
        def match(r):
            if abs(r["tick"]-t)>1e-6 or r["event_id"] in used:
                return False
            if k=="program":
                return r["data1"]==a
            if k=="pitch_bend":
                y=r["data2_normalized"]
                return round(y*16384 if y<=.5 else 8192+(y-.5)*16382)==a
            return fast.decode7(r["data2_normalized"])==(b if b is not None else a)
        hits=[r["event_id"] for r in candidates[_id_key(k,ch,a)] if match(r)]
        if len(hits)!=1:
            raise BridgeError("Cannot uniquely match the new MIDI events. Insertions kept. Read back IDs before editing.")
        used.add(hits[0])
        result.append(hits[0])
    return result


def existing(session,part,edits,axis,checkpoint,*,cc):
    """Plan all supported fields from one census, send one bounded request."""
    from . import midi_plan
    from ..facade import parse_pitch
    if not supports(part) or any(getattr(e,"sysex_hex",None) is not None for e in edits):
        return None
    data=fresh(session,part,["cc"] if cc else ["pitch_bend","pressure","poly_pressure","program"])
    lookup={r["event_id"]:r for r in data["rows"]}
    if not cc:
        aliases={v:k for k,v in FAMILIES.items()}
        if any(e.id not in lookup for e in edits):
            return None  # possibly a SysEx row, needs the full family snapshot
        midi_plan.check_lanes(edits,{eid:{"kind":aliases[r["kind"]]} for eid,r in lookup.items()})
    rows,values,moved,fields,curves=[],[],[],[],[]
    for i,e in enumerate(edits):
        pre=lookup.get(e.id)
        prefix=f"edits[{i}] ({e.id})"
        if not pre or (cc and pre["kind"]!="cc"):
            raise BridgeError(f"{prefix} is no longer present in this Part.")
        k=pre["kind"]
        n=pre["data2_normalized"]
        old=(pre["data1"] if k=="program" else
             round(n*16384 if n<=.5 else 8192+(n-.5)*16382) if k=="pitch_bend" else fast.decode7(n))
        if cc:
            if e.expected_value is not None and old!=e.expected_value:
                raise BridgeError(f"{prefix} changed value to {old}. Refresh midi_read_controls.")
            if e.expected_project_tick is not None and pre["tick"]!=e.expected_project_tick:
                raise BridgeError(f"{prefix} moved. Refresh midi_read_controls.")
        value=e.value if cc or e.signed_pitch_bend is None else e.signed_pitch_bend+8192
        if value is not None and old!=value:
            rows.append(mpe.Row("val",e.id,a=value))
            values.append({"id":e.id,"value":value})
        if e.position is not None:
            t=tick(e.position,axis)
            if t<data["origin"]-1e-6:
                raise ValueError(f"{prefix} starts before the stored Part origin.")
            if abs(t-pre["tick"])>1e-6:
                rows.append(mpe.Row("move",e.id,position=_wire_time(t,axis)))
                moved.append({"id":e.id,"project_tick":t})
                fields.append(e.id)
        if not cc:
            if e.channel is not None and e.channel-1!=pre["channel"]:
                rows.append(mpe.Row("ch",e.id,a=e.channel-1))
                fields.append(e.id)
            if e.note_number is not None and (note:=parse_pitch(e.note_number))!=pre["data1"]:
                rows.append(mpe.Row("num",e.id,a=note))
                fields.append(e.id)
        if e.curve is not None:
            same=pre.get("curve")==e.curve and (e.curve!="bezier" or (
                len(pre.get("bezier_xyw",()))==3 and all(abs(a-b)<1e-8 for a,b in zip(pre["bezier_xyw"],e.bezier_xyw))))
            if not same:
                rows.append(_curve_row(e,e.id,k))
            curves.append({"event_id":e.id,"before_curve":pre.get("curve"),"after_curve":e.curve,
                           "status":"no_change" if same else "applied","shared_batch":True})
    out=submit(session,part,rows,checkpoint,data)
    out["bezier_default_indices"]=defaults(edits)
    if out["status"] in ("applied","no_change"):
        if curves:
            out["curve_edits"]=curves
        if cc:
            out["value_edit"]={"shared_batch":True,"status":"applied" if values else "no_change","changed":values}
            out["move_edit"]={"shared_batch":True,"status":"applied" if moved else "no_change","moved":moved}
        else:
            out["value_edit"]={"shared_batch":True,"status":"applied" if values else "no_change","updated_ids":[r["id"] for r in values]}
            out["field_edit"]={"shared_batch":True,"status":"applied" if fields else "no_change","updated_ids":list(dict.fromkeys(fields))}
    return out
