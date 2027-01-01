"""Track Expression Map observations in the current project, independent of preset files."""
from . import host16_versions as V, host16_followers as H, host16_outcomes as O, transaction
from .host16_context import _bound
from .mailbox import BridgeError

OP = "inspect_midi_track_routing"
ASSIGN_OP = "assign_track_expression_map"
IMPORT_OP = "import_expression_map_file"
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


def _not_submitted_reply(reply):
    if reply.get("ok") is not False or O.uncertain(reply):
        return False
    if reply.get("submitted") is False:
        return True
    return (reply.get("submitted") is None and reply.get("executed") is False
            and reply.get("project_touched") is False and reply.get("host_calls_this_request") == 0)


def _resolve_pool_choice(pool_maps, *, pool_ordinal=None, map=None, unassign=False):
    if type(unassign) is not bool:
        raise ValueError("unassign must be true or false.")
    if unassign:
        if pool_ordinal is not None or map is not None:
            raise ValueError("Do not combine unassign=true with map or pool_ordinal.")
        return 0, None
    if pool_ordinal is None and map is None:
        raise ValueError("Supply map (project pool name), pool_ordinal (1-based), or unassign=true.")
    if not isinstance(pool_maps, list) or not pool_maps:
        raise ValueError("The active project Expression Map pool is empty. Import a .expressionmap into the project first.")
    if pool_ordinal is not None:
        if type(pool_ordinal) is not int or not 1 <= pool_ordinal <= len(pool_maps):
            raise ValueError(f"pool_ordinal must be between 1 and {len(pool_maps)} for the active project pool.")
        chosen = pool_maps[pool_ordinal - 1]
        if map is not None:
            if not isinstance(map, str) or not map.strip() or "\x00" in map:
                raise ValueError("map must be a non-empty Expression Map name.")
            if chosen["name"] != map and chosen["name"].strip().casefold() != map.strip().casefold():
                raise ValueError(f"pool_ordinal={pool_ordinal} refers to {chosen['name']!r}, not {map!r}.")
        return chosen["pool_ordinal"], chosen["name"]
    if not isinstance(map, str) or not map.strip() or "\x00" in map:
        raise ValueError("map must be a non-empty Expression Map name.")
    exact = [row for row in pool_maps if row["name"] == map]
    if len(exact) == 1:
        return exact[0]["pool_ordinal"], exact[0]["name"]
    if len(exact) > 1:
        raise ValueError(f"Ambiguous expression map name {map!r} ({len(exact)} exact matches in pool). Pass pool_ordinal.")
    ci = [row for row in pool_maps if row["name"].strip().casefold() == map.strip().casefold()]
    if len(ci) == 1:
        return ci[0]["pool_ordinal"], ci[0]["name"]
    if len(ci) > 1:
        raise ValueError(f"Ambiguous expression map name {map!r} ({len(ci)} case-insensitive matches in pool). Pass pool_ordinal.")
    names = [row["name"] for row in pool_maps]
    raise ValueError(f"Expression map {map!r} is not in the active project pool. Available maps: {names}.")


def assign(studio, s, *, track=None, tracks=None, scope=None, pool_ordinal=None, map=None,
           unassign=False, project_id=None, checkpoint=None):
    """Assign a verified project-pool Expression Map (or unassign) on MIDI / Instrument tracks."""
    from . import batch_scope
    from .host16_ladder import Ladder
    if ASSIGN_OP not in s.only.enabled:
        raise BridgeError("This bridge does not support assigning Expression Maps to tracks.", outcome="not_submitted")
    if type(unassign) is not bool:
        raise ValueError("unassign must be true or false.")
    if unassign and (pool_ordinal is not None or map is not None):
        raise ValueError("Do not combine unassign=true with map or pool_ordinal.")
    if not unassign and pool_ordinal is None and map is None:
        raise ValueError("Supply map (project pool name), pool_ordinal (1-based), or unassign=true.")
    p = s.project
    if project_id is not None and p.id != project_id:
        raise ValueError("The active project differs from project_id.")
    with batch_scope.fresh_reads():
        directory = V._directory(s, checkpoint)
        frame, nodes, _ = directory
        if scope == "all":
            if track is not None or tracks is not None:
                raise ValueError("Use scope='all' without track or tracks.")
            if frame.get("formal_track_traversal_complete") is not True:
                raise BridgeError("Cubase could not identify all project tracks.", outcome="not_submitted")
            refs = [ref for ref, n in nodes.items() if n.get("native_concrete_class") in KINDS]
        else:
            refs = V._targets(studio, p, directory, track, tracks, scope)
            selected = track == "@selected" or tracks in ("@selected", ["@selected"], ("@selected",))
            scope = "selection" if selected or (track is None and tracks is None) else "tracks"
        if not refs:
            raise ValueError("No target tracks selected or specified for Expression Map assignment.")
        targets = []
        for ref in refs:
            node = nodes[ref]
            cls = node.get("native_concrete_class")
            kind = KINDS.get(cls) if isinstance(cls, str) else None
            if not isinstance(cls, str) or node.get("native_concrete_class_verified") is False or kind is None:
                raise ValueError(
                    f"Track {p.id}.{ref} ({node.get('name')!r}, class={cls!r}) is not a MIDI or Instrument track. "
                    "No Expression Map assignment was submitted."
                )
            chain = V._path(ref, directory)
            targets.append((ref, node.get("name"), kind, chain))
        if not unassign:
            pool_obs = read_project(s, project_id=project_id, checkpoint=checkpoint)
            if pool_obs.get("project_maps") is None:
                raise BridgeError(
                    f"Project Expression Map pool unavailable ({pool_obs.get('pool_issue')}). No assignment was submitted.",
                    outcome="not_submitted",
                )
            target_ordinal, target_name = _resolve_pool_choice(
                pool_obs["project_maps"], pool_ordinal=pool_ordinal, map=map, unassign=False
            )
            expected_hex = target_name.encode("utf-8").hex()
        else:
            target_ordinal, target_name, expected_hex = 0, None, None

    ladder = Ladder(s.real, s.only, p)
    ladder.stand_ready(ASSIGN_OP)

    from .mailbox import ModalDialogUp
    from .prewrite_refusals import PreWriteRefusal
    results = []
    any_submitted = False
    unknown_stopped = False
    busy_stopped = False
    stop_reason = None
    stop_dialogs = None
    stop_error = None
    for idx, (ref, name, kind, chain) in enumerate(targets):
        if checkpoint:
            checkpoint()
        tid = f"{p.id}.{ref}"
        tail = ":parents=" + ".".join(chain[:-1]) if len(chain) > 1 else ""
        exp = f":expected_map_hex={expected_hex}" if expected_hex else ""
        wire = f"{ASSIGN_OP}:{p.wire}:track_ref={ref}{tail}:pool_ordinal={target_ordinal}{exp}"
        try:
            reply = ladder.send(wire, writes=True, checkpoint=checkpoint, allow_raise=False)
        except (BridgeError, ModalDialogUp, PreWriteRefusal) as exc:
            is_modal = isinstance(exc, ModalDialogUp)
            exc_reply = getattr(exc, "reply", None) if isinstance(exc, PreWriteRefusal) else None
            outcome = "not_submitted" if is_modal else getattr(exc, "outcome", None)
            if isinstance(exc, PreWriteRefusal):
                from . import host16_contract as C
                raw_exc = exc_reply if isinstance(exc_reply, dict) else {}
                outcome = "unknown" if (C.executed(raw_exc) or O.uncertain(raw_exc)) else "not_submitted"
            if outcome == "unknown":
                raw = {"id": getattr(exc, "request_id", None), "error": str(exc)}
                s.turn.hold(ASSIGN_OP, raw)
                results.append(dict(track_id=tid, track_name=name, track_kind=kind, status="unknown",
                                    outcome="unknown", result_unknown=True, automatic_retry_allowed=False,
                                    do_not_replay=True,
                                    request_id=str(exc.request_id) if getattr(exc, "request_id", None) else None,
                                    error=str(exc)))
                unknown_stopped = True
                stop_error = str(exc)
            else:
                exc_busy = (is_modal or getattr(exc, "busy", False) is True
                            or (isinstance(exc_reply, dict) and bool(exc_reply.get("busy") or exc_reply.get("busy_reason"))))
                if not results and not exc_busy and not isinstance(exc, PreWriteRefusal):
                    raise
                stop_error = str(exc)
                row_err = dict(track_id=tid, track_name=name, track_kind=kind,
                               status="busy" if exc_busy else "not_submitted",
                               outcome="not_submitted", submitted=False, changed=False,
                               request_id=str(exc.request_id) if getattr(exc, "request_id", None) else None,
                               error=stop_error)
                if is_modal:
                    busy_stopped = True
                    stop_reason = "modal_dialog_open"
                    stop_dialogs = exc.names
                    row_err.update(busy=True, reason="modal_dialog_open", dialogs=exc.names)
                elif exc_busy:
                    busy_stopped = True
                    stop_reason = (getattr(exc, "reason", None)
                                   or (exc_reply.get("busy_reason") if isinstance(exc_reply, dict) else None)
                                   or "host_busy")
                    row_err.update(busy=True, reason=stop_reason)
                results.append(row_err)
            for r_ref, r_name, r_kind, _ in targets[idx + 1:]:
                results.append(dict(track_id=f"{p.id}.{r_ref}", track_name=r_name, track_kind=r_kind, status="not_run"))
            break
        reply = reply if isinstance(reply, dict) else {}
        rid = reply.get("id")
        valid_scope = (type(rid) is int and rid > 0 and _bound(p, reply)
                       and reply.get("operation", ASSIGN_OP) == ASSIGN_OP
                       and reply.get("track_ref", ref) == ref
                       and str(reply.get("active_root", p.root)).lower().removeprefix("0x") == p.root)
        if valid_scope and _not_submitted_reply(reply):
            stop_error = reply.get("error") or "Expression Map assignment refused before submission."
            is_busy = bool(reply.get("busy") or reply.get("busy_reason"))
            row_ns = dict(track_id=tid, track_name=name, track_kind=kind,
                          status="busy" if is_busy else "not_submitted",
                          outcome="not_submitted", submitted=False, changed=False, request_id=str(rid),
                          error=stop_error)
            if is_busy:
                busy_stopped = True
                stop_reason = reply.get("busy_reason") or stop_error
                row_ns.update(busy=True, reason=stop_reason)
            results.append(row_ns)
            for r_ref, r_name, r_kind, _ in targets[idx + 1:]:
                results.append(dict(track_id=f"{p.id}.{r_ref}", track_name=r_name, track_kind=r_kind, status="not_run"))
            break
        if (not valid_scope or reply.get("ok") is not True or reply.get("effect_verified") is not True
                or O.uncertain(reply)):
            s.turn.hold(ASSIGN_OP, reply)
            stop_error = reply.get("error") or "Expression Map assignment outcome unconfirmed. Do not replay."
            results.append(dict(track_id=tid, track_name=name, track_kind=kind, status="unknown",
                                outcome="unknown", result_unknown=True, automatic_retry_allowed=False,
                                do_not_replay=True, request_id=str(rid) if type(rid) is int and rid > 0 else None,
                                error=stop_error, before=reply.get("before"), after=reply.get("after")))
            unknown_stopped = True
            for r_ref, r_name, r_kind, _ in targets[idx + 1:]:
                results.append(dict(track_id=f"{p.id}.{r_ref}", track_name=r_name, track_kind=r_kind, status="not_run"))
            break
        submitted = reply.get("submitted") is True
        changed = reply.get("changed") is True
        if submitted:
            any_submitted = True
            s.turn.mutated = True
        hist_obs = reply.get("history_observed") is True
        raw_one = reply.get("one_host_undo_step")
        raw_hc = reply.get("history_changed")
        one_step = raw_one if hist_obs and type(raw_one) is bool else None
        hist_changed = raw_hc if hist_obs and type(raw_hc) is bool else None
        row_undo = 0 if not submitted else ((1 if one_step else 0) if one_step is not None else None)
        results.append(dict(
            track_id=tid,
            track_name=name,
            track_kind=reply.get("track_kind") or kind,
            request_id=str(rid),
            status="applied" if changed else "no_change",
            submitted=submitted,
            changed=changed,
            already_at_target=reply.get("already_at_target") is True,
            effect_verified=True,
            before=reply.get("before"),
            after=reply.get("after"),
            one_host_undo_step=one_step,
            history_changed=hist_changed,
            history_observed=hist_obs,
            undo_steps=row_undo,
        ))

    changed_count = sum(1 for r in results if r["status"] == "applied")
    unchanged_count = sum(1 for r in results if r["status"] == "no_change")
    all_ok = all(r["status"] in ("applied", "no_change") for r in results)
    submitted_rows = [r for r in results if r.get("submitted") is True]
    if unknown_stopped:
        hist_obs_top = False
        one_step_top = None
        hist_changed_top = None
        undo_top = None
    elif not submitted_rows:
        hist_obs_top = bool(results) and all_ok and all(r.get("history_observed") is True for r in results)
        one_step_top = False
        hist_changed_top = False
        undo_top = 0
    else:
        hist_obs_top = all(r.get("history_observed") is True and r.get("undo_steps") is not None for r in submitted_rows)
        one_step_top = (any(r.get("one_host_undo_step") is True for r in submitted_rows)
                        if hist_obs_top else (True if any(r.get("one_host_undo_step") is True for r in submitted_rows) else None))
        hist_changed_top = (any(r.get("history_changed") is True for r in submitted_rows)
                            if hist_obs_top else (True if any(r.get("history_changed") is True for r in submitted_rows) else None))
        undo_top = sum(r["undo_steps"] for r in submitted_rows) if hist_obs_top else None
    if all_ok:
        status = "applied" if changed_count else "no_change"
    elif not any_submitted and not unknown_stopped:
        status = "busy" if busy_stopped else "not_submitted"
    else:
        status = "incomplete"
    out = dict(
        action="assign",
        project_id=p.id,
        scope=scope,
        unassign=unassign,
        target_pool_ordinal=None if unassign else target_ordinal,
        target_map_name=target_name,
        native_path=ASSIGN_OP,
        track_ids=V._ids(p, refs),
        status=status,
        changed_count=changed_count,
        unchanged_count=unchanged_count,
        effect_verified=all_ok,
        results=results,
        history_observed=hist_obs_top,
        one_host_undo_step=one_step_top,
        history_changed=hist_changed_top,
        undo_steps=undo_top,
        automatic_retry_allowed=False,
    )
    if unknown_stopped:
        out["history_note"] = "Project undo history effect is unknown because an assignment outcome was unconfirmed. Do not replay."
    elif any_submitted and hist_obs_top and one_step_top is False and hist_changed_top is False:
        out["history_note"] = (
            "Cubase's native MMidiTrack::setExpressionMap assignment does not add a project undo history step."
        )
    elif any_submitted and not hist_obs_top:
        out["history_note"] = "Project undo history could not be observed for one or more tracks; undo_steps is unknown."
    if busy_stopped:
        out.update(busy=True, reason=stop_reason)
        if stop_dialogs is not None:
            out["dialogs"] = stop_dialogs
    if stop_error:
        out["error"] = stop_error
    if unknown_stopped:
        out.update(outcome="unknown", result_unknown=True, do_not_replay=True)
    elif status in ("not_submitted", "busy"):
        out["outcome"] = "not_submitted"
    return out


def import_project(studio, s, *, file_path, project_id=None, checkpoint=None):
    """Import a local .expressionmap file into the active project's Expression Map pool."""
    from pathlib import Path
    from .host16_ladder import Ladder
    if IMPORT_OP not in s.only.enabled:
        raise BridgeError("This bridge does not support importing Expression Maps into the project.", outcome="not_submitted")
    if not isinstance(file_path, str) or not file_path.strip() or "\x00" in file_path:
        raise ValueError("Supply an existing local .expressionmap file_path.")
    resolved = Path(file_path).expanduser().resolve()
    if resolved.suffix.casefold() != ".expressionmap" or not resolved.is_file():
        raise ValueError(f"Supply an existing .expressionmap file. Got {str(resolved)!r}.")
    p = s.project
    if project_id is not None and p.id != project_id:
        raise ValueError("The active project differs from project_id.")
    from collections import Counter
    before_names: Counter = Counter()
    pre_pool_observed = False
    pre_pool_count: int | None = None
    try:
        pre_pool = read_project(s, project_id=project_id, checkpoint=checkpoint)
        pool_rows = pre_pool.get("project_maps")
        if isinstance(pool_rows, list):
            for row in pool_rows:
                if isinstance(row, dict) and isinstance(row.get("name"), str):
                    before_names[row["name"]] += 1
            pre_pool_observed = True
            pre_pool_count = len(pool_rows)
        elif pre_pool.get("pool_state") in ("empty", "absent", "empty_pool_observed", "pool_attribute_not_observed"):
            pre_pool_observed = True
            pre_pool_count = 0
    except BridgeError:
        pass
    ladder = Ladder(s.real, s.only, p)
    ladder.stand_ready(IMPORT_OP)
    path_hex = str(resolved).encode("utf-8").hex()
    base = dict(action="import_project", project_id=p.id, file_path=str(resolved), native_path=IMPORT_OP)
    try:
        reply = ladder.send(f"{IMPORT_OP}:{p.wire}:path_hex={path_hex}",
                            writes=True, checkpoint=checkpoint, allow_raise=False)
    except BridgeError as exc:
        if exc.outcome != "unknown":
            raise
        raw = {"id": exc.request_id, "error": str(exc)}
        s.turn.hold(IMPORT_OP, raw)
        return O.unknown(raw, **base)
    reply = reply if isinstance(reply, dict) else {}
    rid = reply.get("id")
    valid_scope = (type(rid) is int and rid > 0 and _bound(p, reply)
                   and reply.get("operation", IMPORT_OP) == IMPORT_OP
                   and str(reply.get("active_root", p.root)).lower().removeprefix("0x") == p.root)
    if valid_scope and _not_submitted_reply(reply):
        return dict(base, status="refused", outcome="not_submitted", submitted=False, request_id=str(rid),
                    error=reply.get("error") or "Expression Map import refused before submission.",
                    automatic_retry_allowed=False)
    maps = reply.get("project_maps")
    before = reply.get("pool_count_before")
    after = reply.get("pool_count_after")
    if (not valid_scope or reply.get("ok") is not True or reply.get("submitted") is not True
            or O.uncertain(reply) or not isinstance(maps, list)
            or type(before) is not int or type(after) is not int or after <= before or len(maps) != after):
        s.turn.hold(IMPORT_OP, reply)
        return O.unknown(reply, **base)
    s.turn.mutated = True
    added = None
    added_note = None
    if before == 0:
        added = list(maps)
    elif pre_pool_observed and pre_pool_count == before and sum(before_names.values()) == before:
        remaining = Counter(before_names)
        added = []
        for row in maps:
            nm = row.get("name") if isinstance(row, dict) else None
            if isinstance(nm, str) and remaining[nm] > 0:
                remaining[nm] -= 1
            else:
                added.append(row)
    else:
        added_note = (
            "Pre-import pool snapshot was unavailable or differed from native pool_count_before; "
            "compare project_maps directly rather than assuming all entries are new."
        )
    out = dict(
        base,
        status="applied",
        submitted=True,
        request_id=str(rid),
        pool_count_before=before,
        pool_count_after=after,
        added_maps=added,
        project_maps=maps,
        automatic_retry_allowed=False,
    )
    if added_note:
        out["added_maps_note"] = added_note
    # Best-effort read-only summary ONLY when the newly imported entry is uniquely identified
    # (never guess maps[-1] when pre-import diff was unavailable or multiple maps were added),
    # and never pass checkpoint after s.turn.mutated=True so cancellation cannot discard the applied receipt.
    if isinstance(added, list) and len(added) == 1 and isinstance(added[0], dict):
        new_ord = added[0].get("pool_ordinal")
        if type(new_ord) is int and new_ord >= 1:
            try:
                live_map = read_project(s, project_id=project_id, pool_ordinal=new_ord, checkpoint=None)
                arts = live_map.get("articulations")
                if isinstance(arts, list):
                    out["imported_pool_ordinal"] = new_ord
                    out["imported_articulations"] = arts
                    out["imported_articulation_count"] = len(arts)
                    if not arts:
                        out["imported_articulations_note"] = (
                            "Imported Expression Map has 0 live articulations in the project pool."
                        )
            except Exception:
                pass
    try:
        from .expression_map import Map as _ExprMapFile
        parsed_file = _ExprMapFile(resolved.read_bytes())
        out["file_sound_slots"] = [
            {"index": slot.info.get("index"), "name": slot.info.get("name"), "slot_id": slot.info.get("slot_id")}
            for slot in parsed_file.slots
        ]
    except Exception:
        pass
    return out
