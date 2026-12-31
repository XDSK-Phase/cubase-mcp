"""Track Expression Map observations in the current project, independent of preset files."""
from . import host16_versions as V, host16_followers as H, host16_outcomes as O, transaction
from .host16_context import _bound
from .mailbox import BridgeError

OP = "inspect_midi_track_routing"
KINDS = {"MMidiTrackEvent":"midi", "MInstrumentTrackEvent":"instrument"}


def _observed(p, ref, kind, raw):
    if not (isinstance(raw,dict) and raw.get("ok") is True and _bound(p,raw)
            and raw.get("operation")==OP and raw.get("expected_pid")==p.pid
            and raw.get("active_root")==p.root and raw.get("same_project_verified") is True
            and raw.get("track_ref")==ref and raw.get("track_kind")==kind
            and raw.get("read_only") is True and raw.get("observation_only") is True
            and raw.get("project_touched") is False and raw.get("writes_performed")==0
            and raw.get("host_calls_this_request")==0 and not raw.get("host_fault")
            and raw.get("reply_complete", True) is True and not O.uncertain(raw)):
        return None
    data = raw.get("expression_map")
    if not (isinstance(data,dict) and data.get("two_snapshots_equal") is True
            and data.get("map_catalog_observation_only") is True):
        return None
    link, relation = data.get("link"), data.get("project_pool_relation")
    name, ordinal = data.get("observed_name"), data.get("pool_ordinal")
    pool, arts = data.get("project_maps"), data.get("articulations")
    direct = link=="typed_track_map_name" and isinstance(name,str) and bool(name)
    matched = direct and relation=="same_object_once" and type(ordinal) is int and ordinal>0
    if matched and pool is not None:
        matched = (isinstance(pool,list) and ordinal<=len(pool)
                   and isinstance(pool[ordinal-1],dict) and pool[ordinal-1].get("pool_ordinal")==ordinal
                   and pool[ordinal-1].get("name")==name)
    # Neither a null device nor a missing pool confirms a successful unassignment.
    absent = link in ("device_link_null_unverified", "map_link_null_unverified")
    out = dict(link=link, project_pool_relation=relation, track_map=name if direct else None,
               pool_ordinal=ordinal if matched else None, project_maps=pool, same_pool_object=matched,
               articulations=arts if matched and isinstance(arts,list) else None,
               state="observed" if matched else "no_map_observed" if absent else
                     "name_only" if direct else "unavailable")
    for key in ("pool_issue","articulation_issue"):
        if data.get(key):
            out[key]=data[key]
    if out["state"]=="unavailable":
        out["error"]=link or "The track map could not be read."
    return out


def read(studio, s, *, track=None, tracks=None, scope=None, project_id=None, checkpoint=None):
    p = s.project
    if project_id is not None and p.id!=project_id:
        raise ValueError("The active project differs from project_id.")
    directory = V._directory(s,checkpoint)
    frame,nodes,_ = directory
    if scope=="all":
        if track is not None or tracks is not None:
            raise ValueError("Use scope='all' without track or tracks.")
        if frame.get("formal_track_traversal_complete") is not True:
            raise BridgeError("Cubase could not identify all project tracks.")
        refs=[ref for ref,n in nodes.items() if n.get("native_concrete_class") in KINDS]
    else:
        refs=V._targets(studio,p,directory,track,tracks,scope)
        selected=track=="@selected" or tracks in ("@selected",["@selected"],("@selected",))
        scope="selection" if selected or (track is None and tracks is None) else "tracks"
    rows,pending=[],[]
    for ref in refs:
        node=nodes[ref]
        cls=node.get("native_concrete_class")
        kind=KINDS.get(cls) if isinstance(cls,str) else None
        row=dict(track_id=f"{p.id}.{ref}",track_name=node.get("name"),track_kind=kind,
                 state="unavailable",track_map=None,articulations=None)
        rows.append(row)
        if not isinstance(cls,str) or node.get("native_concrete_class_verified") is False:
            row["error"]="Track type unavailable."
            continue
        if kind is None:
            row.update(state="not_applicable",native_class=cls)
            continue
        try:
            chain=V._path(ref,directory)
        except ValueError as exc:
            row["error"]=str(exc)
            continue
        tail=":parents="+".".join(chain[:-1]) if len(chain)>1 else ""
        pending.append((ref,f"{OP}:{p.wire}:track_ref={ref}:expression_map=2{tail}",row))
    # A map can carry many text labels. Use bounded pages in the existing read batch.
    limit=min(transaction.MAX_ITEMS,16) if transaction.READ_BATCH and "read_batch" in s.only.enabled else 1
    stop=None
    for start in range(0,len(pending),limit):
        if stop:
            for _,_,row in pending[start:]:
                row["error"]=stop
            break
        page=pending[start:start+limit]
        wires=[wire for _,wire,_ in page]
        cmd=wires[0] if len(page)==1 else transaction.encode_read_batch(wires)
        pkt=s.real.call(cmd,writes=False,checkpoint=checkpoint,defer=False)
        items=[pkt] if len(page)==1 else H._packet(pkt,p,len(page))
        if items is None:
            for _,_,row in pending[start:]:
                row["error"]=(pkt.get("error") if isinstance(pkt,dict) else None) or "Incomplete map read batch."
            break
        for (ref,_,row),raw in zip(page,items,strict=True):
            observed=_observed(p,ref,row["track_kind"],raw)
            if isinstance(raw,dict) and type(raw.get("id")) is int:
                row["request_id"]=str(raw["id"])
            if observed is None:
                reason=raw.get("error") if isinstance(raw,dict) else None
                row["error"]=reason or "Track map unavailable on this connection."
                if (not _bound(p,raw) or raw.get("host_fault") or O.uncertain(raw)
                        or reason in ("not_available_on_build","unknown_operation","host_busy","project_changed")):
                    stop=row["error"]
            else:
                row.update(observed)
    missing=[r["track_id"] for r in rows if r["state"]=="unavailable"]
    # Keep one shared list only when the snapshots agree. Never merge conflicting ordinals.
    observed=[r for r in rows if "project_maps" in r]
    common=observed[0]["project_maps"] if observed else None
    agree=bool(observed) and all(r["project_maps"]==common for r in observed)
    if agree:
        for r in observed:
            del r["project_maps"]
    return dict(action="read_track",project_id=p.id,scope=scope,read_only=True,
                status="partial" if missing else "ok",track_ids=V._ids(p,refs),tracks=rows,
                unavailable_track_ids=missing,project_maps=common if agree else None,
                project_maps_differ=bool(observed and not agree),assignment_observation_only=True,
                articulation_layout_validated_on_build=False)


# Appended to host16_track_maps.py inside a private candidate.
def read_project(s, *, project_id=None, pool_ordinal=None, checkpoint=None):
    """Current pool membership and, optionally, one map's visual list. No track selection."""
    from .host16_p4 import _checked
    p=s.project
    if project_id is not None and p.id!=project_id:
        raise ValueError("The active project differs from project_id.")
    if pool_ordinal is not None and (type(pool_ordinal) is not int or not 1<=pool_ordinal<=0xffffffff):
        raise ValueError("pool_ordinal must be a positive 1-based order in the current pool.")
    wire=f"{OP}:{p.wire}:map_pool=1"
    if pool_ordinal is not None:
        wire+=f":ordinal={pool_ordinal}"
    reply=_checked(s,s.real.call(wire,writes=False,checkpoint=checkpoint,defer=False),OP)
    data=reply.get("map_pool")
    if (not isinstance(data,dict) or not _bound(p,reply) or O.uncertain(reply)
            or data.get("two_snapshots_equal") is not True
            or data.get("map_catalog_observation_only") is not True):
        raise BridgeError("No project map observation for the current project.")
    maps=data.get("project_maps")
    if maps is not None and (not isinstance(maps,list) or any(
            not isinstance(row,dict) or type(row.get("pool_ordinal")) is not int
            or row["pool_ordinal"]!=index or not isinstance(row.get("name"),str) or not row["name"]
            for index,row in enumerate(maps,1))):
        raise BridgeError("Incomplete project map name list.")
    result=dict(action="read_project",read_only=True,project_id=p.id,project_maps=maps,
                pool_state=data.get("pool_state"),status="ok" if maps is not None else "partial")
    if reply.get("id") is not None:
        result["request_id"]=str(reply["id"])
    if maps is None:
        result["pool_issue"]=data.get("pool_issue") or "pool_not_observed"
    if pool_ordinal is not None:
        result["requested_pool_ordinal"]=pool_ordinal
        index=data.get("pool_ordinal")
        if index is not None:
            if type(index) is not int or index!=pool_ordinal or not maps or index>len(maps):
                raise BridgeError("The articulation list belongs to a different map.")
            result.update(maps[index-1])
        arts=data.get("articulations")
        if index and isinstance(arts,list):
            result["articulations"]=arts
            result["articulation_layout_validated_on_build"]=data.get("articulation_layout_validated_on_build") is True
        else:
            result.update(status="partial",articulations=None,
                          articulation_issue=data.get("articulation_issue") or "articulation_list_not_observed")
    return result


def _direction_sections439(session,project,only,directions):
    from .host16_expression_collection import project_ticks
    from math import isfinite
    import re
    jobs,positions,seen=[],[],set()
    for i,item in enumerate(directions):
        if not isinstance(item,dict) or set(item) not in (
                {"id","position"},{"id","project_tick"},{"id","delete"},
                {"articulation","position"},{"articulation","project_tick"}):
            raise ValueError(f"directions[{i}] needs articulation or id with position/project_tick, or id with delete=true.")
        marker=""
        if "articulation" in item:
            key="0"
            value=item["articulation"]
            if type(value) is int and 1<=value<=0xffffffff:
                marker="i"+str(value)
            elif isinstance(value,str) and value.strip() and "\x00" not in value:
                marker="n"+value.encode("utf-8").hex()
            else:
                raise ValueError(f"directions[{i}].articulation must be the current map name or its one-based ordinal.")
        else:
            key=item["id"]
            if not isinstance(key,str) or not re.fullmatch("[0-9a-fA-F]{1,16}",key) or int(key,16)<=32:
                raise ValueError(f"directions[{i}].id must come from native_score.directions.")
            key=format(int(key,16),"x")
            if key in seen:
                raise ValueError(f"directions[{i}] repeats an event in the same edit.")
            seen.add(key)
        if "delete" in item:
            if item["delete"] is not True:
                raise ValueError(f"directions[{i}].delete requires true.")
            jobs.append((key,False,marker))
        else:
            if "project_tick" in item:
                tick=item["project_tick"]
                if type(tick) not in (float,int) or not isfinite(tick):
                    raise ValueError(f"directions[{i}].project_tick needs a finite tick value.")
                positions.append({"project_tick":tick})
            else:
                positions.append(item["position"])
            jobs.append((key,True,marker))
    ticks=iter(project_ticks(session,project,only,positions))
    rows=[]
    for key,keep,marker in jobs:
        tick=format(next(ticks),".9f").rstrip("0").rstrip(".") if keep else None
        selector="a"+tick+"/"+marker if marker else "t"+tick if keep else "d0"
        rows.append((key,keep,selector))
    return rows


def _new_result441(item,selector):
    import re
    if not isinstance(item,dict):
        return False
    marker=selector.split("/",1)[1]
    ref=item.get("direction_id")
    ordinal=item.get("map_ordinal")
    return (isinstance(ref,str) and re.fullmatch("[1-9a-f][0-9a-f]{0,15}",ref) and int(ref,16)>32
            and item.get("before") is False and item.get("changed") is True and item.get("enabled") is True
            and type(ordinal) is int and ordinal>=1 and (marker[0]!="i" or ordinal==int(marker[1:])))


def _direction_result439(item):
    from math import isfinite
    tick=item.get("project_tick")
    before=item.get("before_project_tick")
    valid_before=type(before) in (int,float) and isfinite(before) if item["before"] else before is None
    return (valid_before and type(item.get("changed")) is bool and
            (type(tick) in (int,float) and isfinite(tick) if item["enabled"]
             else tick is None and item["changed"]))


def edit_notes433(studio,only,*,part,notes,project_id,checkpoint,directions=None):
    """Apply one group of on-note expression-map attribute changes on the same MIDI Part."""
    import re
    from .host16_expression_values import _target
    from .host16_ladder import Ladder
    from . import batch_scope
    from .transaction import take_applied, TAKE_NOTE
    op="apply_16_note_articulations"
    if op not in only.enabled:
        raise BridgeError("This bridge does not support writing note articulations.",outcome="not_submitted")
    if directions is not None:
        if not isinstance(part,str) or not part or not isinstance(directions,list) or not directions:
            raise ValueError("Use part and directions with an articulation to add or a direction id to move or delete.")
        notes=[]
    elif not isinstance(part,str) or not part or not isinstance(notes,list) or not notes:
        raise ValueError("Use part and notes=[{note_id,articulation,enabled?}]. Read individual notes with native_score=true, detail=true.")
    sections=[]
    for i,item in enumerate(notes):
        if not isinstance(item,dict) or set(item)-{"note_id","articulation","enabled"}:
            raise ValueError(f"notes[{i}] requires note_id, articulation and optional enabled.")
        ref=item.get("note_id")
        if not isinstance(ref,str) or not re.fullmatch("[0-9a-fA-F]{1,16}",ref) or int(ref,16)<=32:
            raise ValueError(f"notes[{i}].note_id must be the id from midi_read_notes in this Part.")
        value=item.get("articulation")
        if type(value) is int and value>=1:
            token="i"+str(value)
        elif isinstance(value,str) and value.strip() and "\x00" not in value:
            token="n"+value.encode("utf-8").hex()
        else:
            raise ValueError(f"notes[{i}].articulation must be a name or 1-based map_ordinal from read_track.")
        enabled=item.get("enabled",True)
        if type(enabled) is not bool:
            raise ValueError(f"notes[{i}].enabled must be true or false.")
        sections.append((format(int(ref,16),"x"),enabled,token))
    with studio.mailbox.session() as real, batch_scope.fresh_reads():
        project,p=_target(real,only,part)
        if project_id is not None and project_id!=project.id:
            raise ValueError("project_id differs from the active project.")
        base=dict(action="edit_notes",project_id=project.id,part_id=f"{project.id}.{p}",requested_count=len(sections),native_path=op)
        if directions is not None:
            sections=_direction_sections439(real,project,only,directions)
            base.update(action="edit_directions",requested_count=len(sections))
        body=";".join(f"{n},{int(b)},{k}" for n,b,k in sections)
        ladder=Ladder(real,only,project)
        ladder.stand_ready(op)
        try:
            reply=ladder.send(f"{op}:part={p}:expected_root={project.root}:symbols={body}",
                              writes=True,checkpoint=checkpoint,allow_raise=False)
        except BridgeError as exc:
            if exc.outcome!="unknown":raise
            return O.unknown({"id":exc.request_id,"error":str(exc)},**base)
    reply=reply if isinstance(reply,dict) else {}
    rid=reply.get("id")
    if (type(rid) is not int or rid<=0 or not _bound(project,reply) or
        reply.get("operation",op)!=op or reply.get("part_ref",p)!=p or
        str(reply.get("project_root",project.root)).lower().removeprefix("0x")!=project.root):
        return O.unknown(reply,**base)
    failed=reply.get("failed_index")
    if type(failed) is int and 0<=failed<len(sections):
        base["failed_index"]=failed
    if reply.get("ok") is False and reply.get("submitted") is False and not O.uncertain(reply):
        return dict(base,status="refused",outcome="not_submitted",submitted=False,changed_count=0,request_id=str(rid),
                    error=reply.get("error") or "No articulation changes submitted.")
    items=reply.get("articulation_results")
    if reply.get("ok") is not True or O.uncertain(reply) or not isinstance(items,list) or len(items)!=len(sections):
        return O.unknown(reply,**base)
    id_field="direction_id" if directions is not None else "note_id"
    for actual,(note,wanted,selector) in zip(items,sections,strict=True):
        if directions is not None and selector.startswith("a"):
            if not _new_result441(actual,selector):
                return O.unknown(reply,**base)
            continue
        if (not isinstance(actual,dict) or actual.get(id_field)!=note or actual.get("enabled") is not wanted or
            type(actual.get("before")) is not bool or type(actual.get("map_ordinal")) is not int or
            (selector[0]=="i" and int(selector[1:])!=actual["map_ordinal"])):
            return O.unknown(reply,**base)
    if directions is not None:
        if (len({it["direction_id"] for it in items})!=len(items) or not all(_direction_result439(it) for it in items)):
            return O.unknown(reply,**base)
        count=sum(it["changed"] for it in items)
    else:
        count=sum(it["before"]!=it["enabled"] for it in items)
    sent=reply.get("submitted")
    if reply.get("effect_verified") is not True or type(sent) is not bool:
        return O.unknown(reply,**base)
    if (count and not sent) or (directions is None and sent!=bool(count)):
        return O.unknown(reply,**base)
    result=dict(base,request_id=str(rid),status="applied" if count else "no_change",submitted=sent,
                changed_count=count,unchanged_count=len(items)-count,map=reply.get("map"),
                pool_ordinal=reply.get("pool_ordinal"),notes=items,effect_verified=True)
    if directions is not None:
        result["directions"]=result.pop("notes")
        for item,(_,keep,selector) in zip(result["directions"],sections,strict=True):
            if keep:
                want=float(selector[1:].split("/",1)[0])
                item["requested_project_tick"]=want
                if item["project_tick"]!=want:
                    item["tick_delta"]=item["project_tick"]-want
    if not sent:
        result["undo_steps"]=0
    elif take_applied(reply):
        result.update(recording_take=True, undo_bracket=reply["undo_bracket"],verified_by=reply["verified_by"],note=TAKE_NOTE)
    else:
        owned=reply.get("history_ownership") is True
        result.update(history_ownership=owned,history_entry_is_ours=owned,one_host_undo_step=reply.get("one_host_undo_step") is True)
        if owned: result["undo_steps"]=1
    return result
