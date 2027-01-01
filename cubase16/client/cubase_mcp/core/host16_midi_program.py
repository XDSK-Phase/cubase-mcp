"""RC8 controller plans on 16. The current Part, one aggregate and the
existing native guard/receipt code own the edit. Never synthesize a lane."""
from __future__ import annotations

from struct import pack, error as StructError
from types import SimpleNamespace

from . import host16_midi_details as D, host16_writes as W, midi_program as P
from .mailbox import BridgeError, ModalDialogUp


def _axis(edit):
    return P.TimeAxis(edit.grid,edit.tempo)


def _data(edit):
    # Retain the native objects on edit. Only project the shape name into
    # the RC8 thinning view. "implicit" and unavailable remain protected.
    if edit.entry.get("event_count") != len(edit.rows) or not edit.expected_part:
        raise BridgeError("Cubase did not return a complete, bound MIDI Part. No CC edit was sent.",
                          outcome="not_submitted")
    rows=[]
    seen=set()
    for event in edit.rows:
        eid=event["event_id"]
        if eid in seen:
            raise BridgeError("MIDI Part contained duplicate event identities.",outcome="not_submitted")
        seen.add(eid)
        if event["kind"]=="cc" and isinstance(event.get("curve"),dict):
            event={**event,"curve":event["curve"].get("shape")}
        rows.append(event)
    return {"rows":rows,"origin":edit.origin}


def _shape(result,key,items):
    out=W._shape(result,key,items)
    if result.get("undo_bracket") is not None and result.get("note"):
        out.update(recording_note=result["note"],undo_steps=0)
    elif result.get("one_host_undo_step") is True and result["status"]=="applied":
        out["undo_steps"]=1
    if result["status"]!="applied":
        out["automatic_retry_allowed"]=False
    scope=out.get("shared_copy_before_submit") or out.get("shared_copy") or {}
    if scope.get("is_shared") and scope.get("part_ids"):
        out["affected_part_ids"]=scope["part_ids"]
    return out


def _disputed(result,why):
    result.update(status="incomplete",error=why,failed_batch_outcome="applied",
                  do_not_replay=True,automatic_retry_allowed=False)


def _removed(edit,result,deleted):
    actual=[W.S.current_id(edit,eid) for eid in deleted]
    if actual and result["status"]=="applied" and set(actual).intersection(row["event_id"] for row in edit.after):
        _disputed(result,"A deleted MIDI point appeared in the after-image. Read the Part, do not repeat the write.")
    return actual


def range_edit(mailbox,only,part,checkpoint,*,controller,channel,start,end,scale=None,delta=None,thin=None,delete=False):
    W._require_writes(only)
    tool="midi_delete_events" if delete else "midi_edit_controls"
    with mailbox.session() as session,W.batch_scope.fresh_reads():
        edit=W._Edit(session,only,part,tool)
        kw=dict(controller=controller,channel=channel,scale=scale,delta=delta,thin=thin,delete=delete)
        from .host16_midi_scope import Query
        explicit = (bool(part.part) or (part.track is not None and part.at is not None)
                    if isinstance(part, Query) else bool(part))
        a,b=P.range_limits(_axis(edit),start=start,end=end,explicit_part=explicit,**kw)
        planned,removed,changed,clipped,protected,matched=P.range_rows(_data(edit),a,b,**kw)
        if not planned:
            out=dict(status="no_change",part_id=edit.part_id,undo_steps=0,operation_count=0,batches=[],
                     native_path=W.NATIVE_PATH)
        else:
            commands=[]
            wanted=[]
            for row in planned:
                if row.kind=="del":
                    commands.append("x,"+row.event_id)
                elif row.kind=="val":
                    commands.append(f"c=,{row.event_id},value={row.a}")
                    wanted.append((row.event_id,SimpleNamespace(id=row.event_id,value=row.a,curve=None,bezier_xyw=None)))
                else:
                    raise ValueError(f"Unknown CC operation {row.kind}. No MIDI was sent.")
            result=edit.result(edit.apply(commands,checkpoint),commands)
            removed=_removed(edit,result,removed)
            clipped=[W.S.current_id(edit,eid) for eid in clipped]
            changed=W._cc_readback(edit,result,wanted,{})
            out=_shape(result,"changed",changed)
        return P.range_report(out,removed,changed,clipped,protected,matched,a,b,thin)


def needs_plan(points,repeat,replace):
    if repeat is not None or replace is not None:
        return True
    from ..facade import _automation_position, ProjectSeconds
    return any(getattr(p,"ramp",None) or getattr(p,"curve",None) or isinstance(_automation_position(p.position),ProjectSeconds) for p in points)


def _inline_curve(edit):
    return "insert_curve_v1" in getattr(edit, "extended", ())


def _wire_shape(edit, point, fields):
    # The match constraint is local, never serialized in a tool result.
    if not getattr(point, "curve", None) or not _inline_curve(edit):
        return ""
    args = D.curve_fields(point)
    try:
        controls = pack("3f", *point.bezier_xyw) if point.curve == "bezier" else None
    except (OverflowError, StructError) as exc:
        raise ValueError("Bezier coordinates must fit the native float format.") from exc
    fields["_curve_match"] = (point.curve, controls)
    return "," + ",".join(args)


def _seen_shape(row):
    curve = (row or {}).get("curve")
    if not isinstance(curve, dict):
        return None
    kind = curve.get("shape")
    if kind in ("hold", "linear"):
        return (kind, None)
    if kind == "bezier":
        try:
            return (kind, pack("3f", *(curve[k] for k in "xyw")))
        except (KeyError, TypeError, ValueError, OverflowError, StructError):
            return None
    return None


def check_new_rows(edit,plan):
    # Newly inserted events do not have user-addressable IDs until apply.
    # With identical payloads and different shapes the receipt's ID set
    # alone cannot prove which one should receive which shape.
    shapes={}
    for i,(p,k,t,ch,a,b) in enumerate(plan):
        if k!="cc":
            D._need(edit,"f_insert",k)
        if _inline_curve(edit):
            # The new event is identified by its own curve during the
            # insertion. The legacy second pass needs an unambiguous ID.
            if p.curve is not None and k not in ("cc","pitch_bend","pressure","poly_pressure"):
                raise ValueError("Only CC, pitch bend and pressure events have a curve.")
            continue
        if p.curve is not None:
            D._need(edit,"curve",k)
            if k!="cc":
                D._need(edit,"curve_"+k,k)
            D.curve_fields(p)
            if not edit.expected_part:
                raise BridgeError("Cubase did not return the Part identity needed to bind new curves.",
                                  outcome="not_submitted")
        key=k,ch,a,b,edit.local(t,f"points[{i}]")
        signature=(p.curve,p.bezier_xyw)
        if shapes.setdefault(key,signature)!=signature:
            raise ValueError(f"points[{i}] has the same time, channel and value as another point but a different "
                             "curve. This bridge cannot identify them separately after insertion.")


def _insert(edit,plan):
    rows,wanted,echo=[],[],[]
    for i,(p,k,t,ch,a,b) in enumerate(plan):
        local=edit.local(t,f"points[{i}]")
        when=W._wire_tick(local)
        channel=ch-1
        match={"tick":local,"channel":channel}
        if k=="cc":
            rows.append(f"c+,{when},{a},{b},{channel}")
            match.update(data1=a,data2=b)
        else:
            value=b if k=="poly_pressure" else a
            key=f",{a}" if k=="poly_pressure" else ""
            rows.append(f"f+,{k},{when},{value},{channel}{key}")
            match["data1" if k=="program" else "data2"]=value
            if key:
                match["data1"]=a
        rows[-1] += _wire_shape(edit, p, match)
        wanted.append((k,match))
        echo.append(P.insertion_summary(p,k,t,ch,a,b))
    return rows,wanted,echo


def _actual(edit,wanted,echo):
    actual=edit._inserted()
    ids=edit.new_events(wanted,set())
    for entry,eid in zip(echo,ids,strict=True):
        entry["id"]=eid
        row=actual.get(eid)
        if row:
            entry["project_tick"]=W._project_tick(edit,row)
            D.enrich(row,entry)
    return echo


def _same_shape(p,row):
    shape=row.get("curve") if row else None
    if not isinstance(shape,dict) or shape.get("shape")!=p.curve:
        return False
    if p.curve!="bezier":
        return True
    try:
        return pack("3f",*(shape[key] for key in "xyw"))==pack("3f",*p.bezier_xyw)
    except (KeyError,TypeError,ValueError,OverflowError,StructError):
        return False


def _refresh_ids(out,edit):
    # A permitted shared split can renew every ID, including co-inserted
    # notes. The native second pass must not return expired targets.
    remap=getattr(edit,"_new_keys",{})
    unresolved=getattr(edit,"_unmapped",())
    if not remap and not unresolved:
        return
    for group in ("added","controls_added"):
        for item in out.get(group,()):
            old=item.get("id")
            if old in remap:
                item["id_at_insert"]=old
                item["id"]=remap[old]
            elif old in unresolved:
                item.update(id_at_insert=old,id=None,event_readback="ambiguous_after_shared_change")
                out.update(event_readback="incomplete",do_not_replay=True,automatic_retry_allowed=False)
    if out.get("new_event_ids"):
        out["new_event_ids_at_insert"]=out["new_event_ids"]
        out["new_event_ids"]=[remap.get(x,x) for x in out["new_event_ids"] if x not in unresolved]


def _curve_pass202(result, phase):
    # A request ID alone does not establish that this bridge retained a receipt.
    batches=result.get("batches") or ()
    entry=batches[0] if len(batches)==1 else {}
    rid=entry.get("edit_request_id") or result.get("request_id")
    take=entry.get("recording_take") is True
    steps=0 if take else 1 if result.get("one_host_undo_step") is True else None
    row={"phase":phase,"request_id":rid,"status":result["status"],"native_steps":steps}
    if take:
        row["recording_take"]=True
    elif rid and rid==entry.get("retain_request_id") and W.known_receipt(rid):
        receipt=W._RECEIPTS.get(rid) or {}
        serial=receipt.get("serial")
        if (type(serial) is int and 0<serial<2**63 and receipt.get("label") and
                receipt.get("undo")==f'undo_16_midi_edit:receipt={serial}:expected_root={receipt.get("root")}'):
            row["retain_request_id"]=rid
    return row


def _curve_history202(out,first):
    rows=[first]
    second=out.get("curve_edit")
    if second:
        rows.append(_curve_pass202(second,"curve"))
    elif out.get("failed_stage"):
        rows.append({"phase":"curve","request_id":out.get("curve_request_id"),
                     "status":"not_submitted" if out.get("curve_request_not_submitted") else "unknown",
                     "native_steps":0 if out.get("curve_request_not_submitted") else None})
    if out.get("curve_request_not_submitted"):
        rows[-1].update(status="not_submitted",native_steps=0)
    known=(not out.get("result_unknown") and all(p["native_steps"] is not None for p in rows))
    steps=sum(p["native_steps"] for p in rows) if known else None
    if known:
        out.update(undo_steps=steps,one_host_undo_step=steps==1)
    else:
        out.pop("undo_steps",None)
        out.pop("one_host_undo_step",None)
    history=out["curve_history"]={"passes":rows,"native_steps_before_fold":steps}
    if any(p.get("recording_take") for p in rows):
        history.update(grouping="recording_take",note="No private step for an edit inside the take.")
    elif steps is None:
        history.update(grouping="unknown",note="History count not verified. Do not repeat an edit.")
    else:
        history["grouping"]="separate" if steps>1 else "single"
        ids=[p.get("retain_request_id") for p in reversed(rows) if p["native_steps"]]
        if out.get("status")=="applied" and ids and all(ids) and len(set(ids))==steps:
            history.update(scope="midi_batch",undo_order_if_current=ids)
            if steps>1:
                history["note"]="Curve first, then insertion only if still wanted and still the current owned step."
        elif out.get("failed_stage"):
            history["note"]="The insertion was applied. Check its state and current history before undo. Do not replay."


def finish_curves(edit,out,reply,plan,checkpoint,*,key="added",inline=False):
    added=out[key]
    wanted=[i for i,(p,*_) in enumerate(plan) if p.curve]
    if not wanted:
        return
    first=_curve_pass202(out,"insert")
    if inline:
        # No second write on a disputed or incomplete read. The native
        # insertion receipt already accounts for the requested shapes.
        initial = edit._inserted()
        disputed = []
        for i in wanted:
            item = added[i]
            row = initial.get(item.get("id"))
            if not _same_shape(plan[i][0], row):
                item["curve_readback"] = "mismatch" if row else "unavailable"
                disputed.append(i)
        out["curves_verified"] = len(wanted) - len(disputed)
        if disputed:
            _disputed(out, "The MIDI insertion was applied. Read the affected events before editing again.")
            out["curve_mismatch_rows"] = disputed
        _curve_history202(out, first)
        return
    second=None
    phase="identify_insertions"
    try:
        initial=edit._inserted()
        needed=[]
        seen={}
        for i,(p,k,t,ch,a,b) in enumerate(plan):
            item=added[i]
            row=initial.get(item["id"])
            if not row:
                raise BridgeError("Cannot verify the new event IDs for the curve pass.",outcome="not_submitted")
            key=k,ch,a,b,row.get("tick")
            value=p.curve,p.bezier_xyw
            if seen.setdefault(key,value)!=value:
                raise BridgeError("New point identities overlap after rounding.",outcome="not_submitted")
            if p.curve and not _same_shape(p,row):
                needed.append(i)
        if not needed:
            out["curves_verified"]=len(wanted)
            return
        phase="curve_binding"
        # On a legacy bridge c+ and f+ have no curve field. Only a new, still-bound
        # after-image can authorize c=/f= on the new IDs. The existing
        # native plan checks per-event owner and undo eligibility too.
        next_edit=W._Edit(edit.session,edit.only,edit.part_id,edit.tool)
        current_target=W.S.token(next_edit)
        if (next_edit.part_id!=edit.part_id or edit.origin!=next_edit.origin
                or edit.grid!=next_edit.grid or edit.tempo!=next_edit.tempo
                or not next_edit.expected_part or (next_edit.expected_part!=edit.expected_part
                    and not (current_target and current_target==(reply.get("part_after") or {}).get("expected_target")))):
            raise BridgeError("The inserted Part changed before the curve pass.",outcome="not_submitted")
        present={r["event_id"]:r for r in next_edit.rows}
        commands=[]
        for i in needed:
            p,k=plan[i][:2]
            eid=added[i]["id"]
            before=initial[eid]
            now=present.get(eid)
            if (not now or now.get("kind")!=k or
                any(now.get(f)!=before.get(f) for f in ("channel","data1","data2")) or
                abs(now["tick"]-(edit.origin+before["tick"]))>.001):
                raise BridgeError("A new point changed before the curve pass.",outcome="not_submitted")
            args=D.curve_fields(p)
            commands.append(",".join(("c=" if k=="cc" else "f=",eid,*args)))
        # A granted operation may have been taken over by the user.
        # Do not reacquire a grant between insertion and interpolation.
        next_edit.stage=edit.stage
        next_edit._check_existing_grant=True
        phase="curve_edit"
        result=next_edit.result(next_edit.apply(commands,checkpoint),commands)
        actual={r["event_id"]:r for r in next_edit.after} if result["status"]=="applied" else {}
        changed=[]
        if result["status"]=="applied":
            _refresh_ids(out,next_edit)
            for i in wanted:
                item=added[i]
                eid=item["id"]
                row=actual.get(eid)
                for field in ("curve","shape","bezier_xyw","curve_shape","curve_status"):
                    item.pop(field,None)
                if row:
                    D.enrich(row,item)
                if not _same_shape(plan[i][0],row):
                    item["curve_readback"]="mismatch" if row else "unavailable"
                    _disputed(result,"The CC or lane interpolation could not be verified after editing.")
                elif i in needed:
                    changed.append({"id":eid,"curve":item["shape"],
                                    **{key:item[key] for key in ("curve_shape","bezier_xyw","curve_status") if key in item}})
        second=_shape(result,"changed",changed)
        out.update(curve_edit=second,operation_count=out["operation_count"]+second["operation_count"])
        out["batches"]+=second.get("batches",[])
        if "recording_note" in second:
            out["recording_note"]=second["recording_note"]
        if out.get("affected_part_ids"):
            out["affected_part_ids_at_insert"]=out.pop("affected_part_ids")
        W._hold(out,second)
        if second.get("affected_part_ids"):
            out["affected_part_ids"]=second["affected_part_ids"]
        if second["status"]!="applied":
            raise BridgeError(second.get("error") or "Cubase could not verify the curve pass.",
                              outcome=second.get("failed_batch_outcome","unknown"))
        out["curves_verified"]=len(wanted)
    except Exception as exc:
        # The insertion/replace receipt stands, including when a checkpoint
        # stops a second native call. A failed follow-up must never replay it.
        outcome=getattr(exc,"outcome",None)
        out.update(status="incomplete",failed_stage=phase,error=str(exc),do_not_replay=True,
                   automatic_retry_allowed=False)
        if isinstance(exc,ModalDialogUp):
            out["modal_windows"]=exc.dialogs
        if phase!="curve_edit" or outcome=="not_submitted":
            out["curve_request_not_submitted"]=True
        elif second is None and outcome in (None,"unknown"):
            out.update(result_unknown=True,failed_batch_outcome="unknown")
            out.pop("undo_steps",None)
        if second:
            for name in ("failed_batch_outcome","result_unknown","pending_receipt"):
                if name in second:
                    out[name]=second[name]
        if getattr(exc,"request_id",None) is not None:
            out["curve_request_id"]=str(exc.request_id)
    finally:
        _curve_history202(out,first)


def add(mailbox,only,part,points,checkpoint,default_channel,repeat,replace,*,cc):
    W._require_writes(only)
    if not 1<=default_channel<=16:
        raise ValueError("default_channel must be 1..16.")
    tool="midi_add_controls" if cc else "midi_add_lane_points"
    with mailbox.session() as session,W.batch_scope.fresh_reads():
        from .host16_midi_scope import PointGap483
        try:
            edit=W._Edit(session,only,part,tool)
        except PointGap483 as gap:
            return fill_points483(gap.target, points, default_channel, tool, checkpoint, repeat)
        plan=P.add_plan(points,_axis(edit),default_channel,repeat,capacity=W.MAX_ROWS)
        return _apply_plan483(edit,plan,checkpoint,cc=cc,replace=replace)


def fill_points483(target,points,default_channel,tool,checkpoint,repeat):
    from .host16_phrase482 import create_and_insert
    from . import host16_reads as R
    plan=P.add_plan(points,_axis(target),default_channel,repeat,capacity=W.MAX_ROWS)
    ticks=[row[2] for row in plan]
    target.track_label=R._name(R._tracks(target.tree)[target.owner]) or target.query.track
    return create_and_insert(target,(),None,ticks,default_channel,None,checkpoint,
                             point_plan=plan, tool=tool)[0]


def _apply_plan483(edit,plan,checkpoint,*,cc,replace=None):
    axis=_axis(edit)
    pairs,replace=P.replacement_targets(plan,replace)
    check_new_rows(edit,plan)
    rows,deleted=P.replacement_rows(_data(edit) if replace else {},pairs,axis,replace)
    if not cc and deleted:
        D._need(edit,"f_delete","replace")
    inserts,wanted,echo=_insert(edit,plan)
    commands=["x,"+row.event_id for row in rows]+inserts
    reply=edit.apply(commands,checkpoint)
    result=edit.result(reply,commands)
    deleted=_removed(edit,result,deleted)
    if result["status"]!="applied":
        return _shape(result,"added",[])
    out=W._check_assigned(_shape(result,"added",_actual(edit,wanted,echo)))
    out.update(deleted_ids=deleted,inserted_count=len(plan),insert_status="applied",
               bezier_default_indices=P.defaults([p for p,*_ in plan]))
    W._outside(edit,out,[r.get("id") for r in out["added"]])
    ids=(out.get("outside_part") or {}).get("ids") or ()
    rows=[r for r in out["added"] if r.get("id") in ids]
    finish_curves(edit,out,reply,plan,checkpoint,inline=_inline_curve(edit))
    if ids:                                 # the curve pass may renew the IDs
        out["outside_part"]["ids"]=[r["id"] for r in rows]
    return out
