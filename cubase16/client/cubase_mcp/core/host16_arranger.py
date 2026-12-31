"""Existing arranger sections in Cubase 16. Track and event IDs match project_overview."""
from __future__ import annotations
import math
from .host16_chords import _ref
from .host16_context import _bound
from .host16_contract import executed
from . import host16_outcomes as O
from .mailbox import BridgeError
from ..musical_notation import parse_position
from .music import ProjectSeconds, resolve_tick

READ = "inspect_arranger_sections"
WRITE = "edit_arranger_sections"


def _id(p, raw, key):
    prefix = p.id + "."
    if not (isinstance(raw, str) and raw.startswith(prefix) and _ref(raw[len(prefix):])):
        raise ValueError(f"{key} must be an ID from this project's arranger sections or track.")
    return raw[len(prefix):]


def _arranger_track(s,p,track):
    if track is None:
        return None
    from . import host16_reads as R
    if R.scoped_id(track):
        return _id(p,track,"track")
    tree=s.tree()
    owners=R._tracks(tree)
    kinds=R._special_kinds16(tree,owners)
    choices=R.match_tracks(p,{r:t for r,t in owners.items() if kinds.get(r)=="arranger"},track)
    if len(choices)!=1:
        raise ValueError(f"{len(choices)} Arranger tracks match {track!r}. Use a unique name or the track ID.")
    return choices[0]


def _inputs(p, action, marker, start, end, description):
    if action not in ("read","edit","delete"):
        raise ValueError("Use read, create, edit or delete for arranger sections.")
    if action=="read":
        if any(x is not None for x in (marker,start,end,description)):
            raise ValueError("Read with marker_type='arranger' and no section edits.")
        return {},{}
    if isinstance(marker,list):
        if not marker or any(x is not None for x in (start,end,description)):
            raise ValueError("Use a nonempty marker list with the changes inside each row.")
        data=marker
    else:
        data=[marker if action=="delete" else {"id":marker,"start":start,"end":end,"name":description}]
    if action=="delete" and any(x is not None for x in (start,end,description)):
        raise ValueError("Delete by section ID only.")
    out,names={},{}
    for i,row in enumerate(data):
        try:
            if action=="delete":
                ref=_id(p,row,"section")
                coords=()
            else:
                if (not isinstance(row,dict) or not row.keys()<={"id","start","end","name","description"}
                        or "name" in row and "description" in row):
                    raise ValueError("Use {id,start?,end?,name?}.")
                ref=_id(p,row.get("id"),"section")
                coords=tuple(parse_position(row[k],allow_seconds=True) if row.get(k) is not None else None
                             for k in ("start","end"))
                name=row.get("name",row.get("description"))
                if name is None and all(x is None for x in coords):
                    raise ValueError("Give a name, start, end or a combination.")
                if name is not None:
                    if not isinstance(name,str) or "\0" in name or len(name.encode("utf-16-le"))>510:
                        raise ValueError("Use a section name without NUL, up to 255 UTF-16 units.")
                    names[ref]=(name,name.encode("utf-8").hex() or "-")
            if ref in out:
                raise ValueError("Combine edits of this section into one row.")
            out[ref]=coords
        except ValueError as exc:
            raise ValueError(f"marker[{i}]: {exc}") from None
    return out,names


def _seconds(s, rows):
    clock = None
    def coord(pos):
        nonlocal clock
        if pos is None:
            return None
        if isinstance(pos, ProjectSeconds):
            result = pos.project_seconds
        else:
            if clock is None:
                clock = s.time_base()
            grid, tempo, why = clock
            if tempo is None:
                raise ValueError(why.get("seconds") or "Use project seconds without a tempo map.")
            result = tempo.tick_to_seconds(resolve_tick(pos, grid))
        if not math.isfinite(result):
            raise ValueError("Use a finite position.")
        return result
    result = {}
    for i, (ref, pair) in enumerate(rows.items()):
        try:
            values = tuple(map(coord, pair))
            if values and None not in values and values[1] <= values[0]:
                raise ValueError("End must follow start.")
            result[ref] = values
        except (ValueError, ArithmeticError) as e:
            raise ValueError(f"marker[{i}]: {e}") from None
    return result


def _finite(*values):
    try:
        return all(type(x) in (int,float) and math.isfinite(x) for x in values)
    except OverflowError:
        return False


def _effects(p, action, raw, wanted, final, names):
    """Receipts describe observed effects. One native queue may have many unequal rows."""
    prior=raw.get("before")
    if not isinstance(prior,list) or len(prior)!=len(wanted):
        return None
    changed=attempted=missed=0
    results=[]
    for (key,pair), old in zip(wanted.items(),prior,strict=True):
        if not isinstance(old,dict) or old.get("event_ref")!=key:
            return None
        row=final.get(key)
        item=dict(id=f"{p.id}.{key}")
        if action=="delete":
            attempted+=1
            if row is None:
                changed+=1
                item.update(status="applied",removed=True)
            else:
                missed+=1
                item.update(status="not_observed",removed=False,after=row)
        else:
            if row is None:
                return None
            a,n=old.get("start_seconds"),old.get("length_seconds")
            if not _finite(a,n):
                return None
            start,end=pair
            next_start=a if start is None else start
            move=start is not None and start!=a
            resize=end is not None and end!=next_start+n and end-next_start!=n
            if old.get("move") is not move or old.get("resize") is not resize:
                return None
            affected=[]
            missing=[]
            if move:
                (affected if row["start_seconds"]!=a else missing).append("start")
            if resize:
                if row["length_seconds"]!=n:
                    affected.append("length")
                elif row["end_seconds"]!=end:
                    missing.append("length")
            rename=False
            if key in names:
                if "name" not in old or old["name"] is not None and not isinstance(old["name"],str):
                    return None
                desired=names[key][0]
                rename=old["name"]!=desired
                if old.get("rename") is not rename:
                    return None
                actual=row.get("name")
                confirmed=actual==desired
                item.update(requested_name=desired, observed_name_matches=confirmed if actual is not None else None)
                if rename:
                    if actual is not None and (actual!=old["name"] if old["name"] is not None else confirmed):
                        affected.append("name")
                    if not confirmed:
                        missing.append("name")
            attempted+=int(move or resize or rename)
            changed+=int(bool(affected))
            missed+=int(bool(missing))
            state=("partial" if affected else "not_observed") if missing else "applied" if affected else "unchanged"
            item.update(status=state,before=dict(start_seconds=a,length_seconds=n),after=row,
                        observed_fields=affected,unobserved_fields=missing)
            if key in names:
                item["before"]["name"]=old["name"]
        results.append(item)
    for key,n in (("attempted_count",attempted),("changed_count",changed),("incomplete_count",missed)):
        if type(raw.get(key)) is not int or raw[key]!=n:
            return None
    if raw.get("submitted") is not (attempted>0) or raw.get("ok") is not (missed==0):
        return None
    return dict(results=results,changed_count=changed,attempted_count=attempted,
                incomplete_count=missed,already_at_target_count=len(wanted)-attempted)


def _view(p, packet, target, *, measured_edit=False):
    if not isinstance(packet,dict):
        return None
    partial = (measured_edit and packet.get("ok") is False and packet.get("submitted") is True
               and packet.get("error") == "arranger_requested_change_not_observed")
    if ((packet.get("ok") is not True and not partial) or O.uncertain(packet)
            or packet.get("expected_pid") != p.pid or packet.get("active_root") != p.root
            or not _bound(p,packet) or packet.get("independent_readback") is not True
            or packet.get("host_fault") or packet.get("reply_complete",True) is not True):
        return None
    ref = packet.get("track_ref")
    rows = packet.get("sections")
    if "track_ref" not in packet or not isinstance(rows,list) or (target is not None and target!=ref):
        return None
    if ref is None and rows or ref is not None and not _ref(ref):
        return None
    output = {}
    for row in rows:
        if not isinstance(row,dict):
            return None
        key = row.get("event_ref")
        if not _ref(key) or key in output or key==ref:
            return None
        a, b, length = row.get("start_seconds"), row.get("end_seconds"), row.get("length_seconds")
        if not _finite(a,b,length):
            return None
        output[key] = dict(id=f"{p.id}.{key}", start_seconds=a, end_seconds=b, length_seconds=length, name=row.get("name"))
        if row.get("name_issue"):
            output[key]["name_issue"]=row["name_issue"]
    return dict(track_id=f"{p.id}.{ref}" if ref else None, sections=list(output.values()),
                event_ids=[r["id"] for r in output.values()], time_unit="project_seconds"), output


def _creation_rows(marker,start,end,description):
    if marker is None:
        data=[{"start":start,"end":end,"name":description}]
    elif isinstance(marker,list) and marker and all(x is None for x in (start,end,description)):
        data=marker
    else:
        raise ValueError("Create with start, end and optional description or a list of section ranges.")
    rows,names={},{}
    for i,row in enumerate(data):
        try:
            if (not isinstance(row,dict) or not row.keys()<={"start","end","name","description"}
                    or "name" in row and "description" in row):
                raise ValueError("Use {start,end,name?} for an arranger section.")
            if row.get("start") is None or row.get("end") is None:
                raise ValueError("Both start and end are required.")
            rows[i]=tuple(parse_position(row[k],allow_seconds=True) for k in ("start","end"))
            name=row.get("name",row.get("description"))
            if name is not None and (not isinstance(name,str) or "\0" in name):
                raise ValueError("Supply a section name without NUL.")
            names[i]=(name, "_" if name is None else name.encode("utf-8").hex() or "-")
        except ValueError as exc:
            raise ValueError(f"marker[{i}]: {exc}") from None
    return rows,names


def _created(p,raw,wanted,names,final):
    rows=raw.get("added")
    count=len(wanted)
    if (not isinstance(rows,list) or len(rows)!=count or raw.get("submitted") is not True
            or type(raw.get("incomplete_count")) is not int
            or type(raw.get("attempted_count")) is not int or type(raw.get("changed_count")) is not int
            or raw["attempted_count"]!=count or raw["changed_count"]!=count):
        return None
    out,seen=[],set()
    invalid=0
    for i,row in enumerate(rows):
        ref=row.get("event_ref") if isinstance(row,dict) else None
        if not _ref(ref) or ref in seen or ref not in final:
            return None
        seen.add(ref)
        current=final[ref]
        a,b=wanted[i]
        observed=current.get("name")
        actual=(current["start_seconds"],current["end_seconds"])
        name=names[i][0]
        valid=current["length_seconds"]>0 and actual[1]>actual[0]
        invalid+=int(not valid)
        out.append(dict(id=current["id"],status="applied" if valid else "invalid_range",after=current,
                        requested=dict(start_seconds=a,end_seconds=b,name=name),
                        observed_range_matches=actual==(a,b),
                        observed_name_matches=observed==name if observed is not None and name is not None else None))
    if raw["incomplete_count"]!=invalid or raw.get("ok") is not (invalid==0):
        return None
    return dict(results=out,added_ids=[r["id"] for r in out],changed_count=count,attempted_count=count,
                incomplete_count=invalid,already_at_target_count=0)

def handle(s, action, *, track=None, marker=None, marker_type=None, start=None, end=None,
           description=None, checkpoint=None):
    p = s.project
    target = _arranger_track(s,p,track)
    if action=="create":
        rows,names = _creation_rows(marker,start,end,description)
    else:
        rows,names = _inputs(p,action,marker,start,end,description)
    common = dict(action=action,project_id=p.id,marker_type="arranger")
    if action=="read" or target is None:
        s.ladder.ensure(5)
        answer=s.real.call(f"{READ}:{p.wire}",writes=False,checkpoint=checkpoint,defer=False)
        view=_view(p,answer,target)
        if not view:
            reason=answer.get("error") if isinstance(answer,dict) else None
            raise BridgeError(reason or "No confirmed arranger section read.")
        if action=="read":
            return dict(common,**view[0],status="ok",read_only=True,request_id=str(answer.get("id")))
        target=answer.get("track_ref")
        if not target:
            raise ValueError("Create an arranger track with tracks_create(kind='arranger') first.")
        if action!="create" and not rows.keys() <= view[1].keys():
            raise ValueError("An arranger section does not belong to the current track.")
    wanted=_seconds(s,rows)
    def val(x):
        return "-" if x is None else format(x,".17g")
    if action=="create":
        args="add="+";".join(f"{val(a)},{val(b)},{names[i][1]}" for i,(a,b) in wanted.items())
    elif action=="delete":
        args="remove="+";".join(rows)
    else:
        args="geometry="+";".join(f"{k},{val(a)},{val(b)}"+(","+names[k][1] if k in names else "")
                                  for k,(a,b) in wanted.items())
    s.turn.check_write()
    s.ladder.ensure(12)
    try:
        raw=s.real.call(f"{WRITE}:{p.wire}:track_ref={target}:{args}",writes=True,
                        checkpoint=checkpoint,defer=False)
    except BridgeError as exc:
        if exc.outcome!="not_submitted":
            s.turn.mutated=True
        raise
    if not isinstance(raw,dict):
        raw={"error":"Arranger receipt missing."}
    common.update(track_id=f"{p.id}.{target}",request_id=str(raw["id"]) if raw.get("id") is not None else None)
    if (raw.get("ok") is False and raw.get("submitted") is False
            and not executed(raw) and not O.uncertain(raw)):
        return dict(common,status="incomplete",outcome="not_submitted",submitted=False,
                    failed_index=raw.get("failed_index"),error=raw.get("error") or "No changes submitted.")
    submitted=raw.get("submitted")
    view=_view(p,raw,target,measured_edit=True)
    if submitted is not False:
        s.turn.mutated=True
    if action=="create":
        summary=_created(p,raw,wanted,names,view[1]) if view else None
    else:
        summary=_effects(p,action,raw,wanted,view[1],names) if view else None
    if not summary:
        s.turn.hold(WRITE,raw)
        return dict(common,status="incomplete",result_unknown=True,automatic_retry_allowed=False,do_not_replay=True,
                    error=raw.get("error") or "Arranger edit could not be confirmed.",native_reply=raw)
    common.update(view[0])
    common.update(summary)
    common.update(status="applied" if summary["changed_count"] else "unchanged",submitted=submitted,
                  history_ownership=raw.get("history_ownership") is True)
    if action!="create":
        common["requested_ids"]=[f"{p.id}.{k}" for k in rows]
    if summary["incomplete_count"]:
        common.update(status="incomplete",outcome="partially_applied" if summary["changed_count"] else "not_observed",
                      automatic_retry_allowed=False,do_not_replay=True,result_unknown=False,
                      error="Some requested section changes were not observed. See results for actual section values.")
    if submitted and common["history_ownership"]:
        common["undo"]={"tool":"undo_edit","args":{"scope":"project_undo"}}
    if action=="edit":
        differences=[]
        for k,pair in wanted.items():
            if k in names and view[1][k].get("name")!=names[k][0]:
                differences.append(dict(id=view[1][k]["id"],field="name",requested=names[k][0],observed=view[1][k].get("name")))
            for name,requested in zip(("start_seconds","end_seconds"),pair,strict=True):
                observed=view[1][k][name]
                if requested is not None and observed!=requested:
                    differences.append(dict(id=view[1][k]["id"],field=name,requested=requested,observed=observed))
        if differences:
            common["observed_differences"]=differences
    return common
