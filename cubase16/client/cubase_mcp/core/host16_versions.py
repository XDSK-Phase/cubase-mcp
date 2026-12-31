"""16 TrackVersions and Duplicate Tracks, exposed as separate track_organize actions.

Read the native track directory without Part/event payloads. Resolve once, observe current
versions in batches, then submit a single W2 command for exactly those tracks. Selection
changes use the existing native compare-and-set helpers, never a transport/UI fallback.
"""
from __future__ import annotations

import re

from .mailbox import BridgeError, ModalDialogUp
from . import host16_outcomes as O

OPS = {"new_version":("new","New Version"), "duplicate_version":("duplicate","Duplicate Version"),
       "previous_version":("previous","Previous Version"), "next_version":("next","Next Version")}
WRITES = (*OPS,"duplicate_tracks")
ACTIONS = ("read_versions",*WRITES)
READ = "inspect_track_versions"
WRITE = "edit_track_versions"
COPY = "duplicate_selected_tracks"
_REF = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_TRACK_ID = re.compile(r"[1-9][0-9]*\.[1-9][0-9]*\.[0-9a-f]+\.[0-9a-f]+")
_KINDS = {"MMidiTrackEvent":"midi","MInstrumentTrackEvent":"instrument","MAudioTrackEvent":"audio"}


def _ref(value):
    return isinstance(value,str) and _REF.fullmatch(value) is not None


def _refs(values):
    return isinstance(values,list) and all(_ref(v) for v in values) and len(set(values))==len(values)


def _ids(project, refs):
    return [f"{project.id}.{r}" for r in refs]


def _directory(s, checkpoint):
    """One scoped row read. In view=tracks, node_count includes events omitted from tree."""
    from .host16_context import _bound
    from .host16_reads import SELECTION
    p = s.project
    row = s.real.call(f"{SELECTION}:{p.wire}:view=tracks", writes=False, checkpoint=checkpoint, defer=False)
    if (not isinstance(row,dict) or not _bound(p,row) or row.get("read_only") is not True
            or row.get("expected_pid") != p.pid or row.get("active_root") != p.root
            or row.get("active_root_unchanged") is not True or row.get("two_track_snapshots_stable") is not True
            or row.get("row_view") != "tracks" or O.uncertain(row)
            or not (row.get("ok") is True or row.get("error")=="some_track_selection_unknown")):
        raise BridgeError("Cubase did not return a stable track directory for this project.")
    tree, count = row.get("tree"),row.get("track_count")
    if (not isinstance(tree,list) or type(count) is not int or len(tree)!=count+1
            or not all(isinstance(n,dict) and _ref(n.get("event_ref")) for n in tree)
            or not tree or tree[0].get("event_path")!=[]
            or len({n["event_ref"] for n in tree})!=len(tree)):
        raise BridgeError("Incomplete Cubase track directory.")
    nodes = {n["event_ref"]:n for n in tree[1:] if n.get("formal_track_compatible") is True}
    selected = row.get("selected_track_refs")
    complete = (row.get("ok") is True and row.get("formal_track_traversal_complete") is True
                and row.get("selected_set_complete") is True and row.get("unknown_selection_track_refs")==[]
                and _refs(selected) and set(selected)<=nodes.keys())
    return row, nodes, selected if complete else None


def _targets(studio, project, directory, track, tracks, scope):
    row, nodes, selected = directory
    if track is not None and tracks is not None:
        raise ValueError("Use track or tracks, not both.")
    if scope not in (None,"tracks","selection","all"):
        raise ValueError("Use scope='selection', 'tracks' or 'all'.")
    if tracks=="@selected":
        tracks=["@selected"]
    if tracks is not None and (not isinstance(tracks,(list,tuple)) or not tracks):
        raise ValueError("Use a nonempty list of tracks, or omit it for the selection.")
    targets = [track] if track is not None else list(tracks or ())
    if targets==["@selected"]:
        targets=[]
        if scope in ("tracks","all"):
            raise ValueError("@selected cannot also mean explicit tracks or all.")
    if targets:
        if scope not in (None,"tracks") or "@selected" in targets:
            raise ValueError("Use one explicit target list or the selection.")
        refs = {}
        prefix = project.id+"."
        for item in targets:
            if not isinstance(item,str) or not item or (_TRACK_ID.fullmatch(item) and not item.startswith(prefix)):
                raise ValueError("Use track names or IDs in the active project.")
            if item.startswith(prefix) and item[len(prefix):] in nodes:
                key = item[len(prefix):]
            else:
                key = studio._resolve_track_id(project,row,item).removeprefix(prefix)
            if key not in nodes:
                raise ValueError(f"Track not present: {item!r}.")
            refs[key]=None
        return list(refs)
    if scope=="tracks":
        raise ValueError("scope='tracks' requires track or tracks.")
    if scope=="all":
        if row.get("formal_track_traversal_complete") is not True:
            raise BridgeError("Cubase did not identify all project tracks.")
        return [r for r,n in nodes.items() if n.get("native_concrete_class") in _KINDS]
    if selected is None:
        raise BridgeError("Cubase could not identify the track selection.")
    return list(selected)


def _path(ref, directory):
    row, nodes, _ = directory
    root = row["tree"][0]["event_ref"]
    chain = []
    while ref!=root:
        if ref not in nodes or ref in chain or len(chain)>=64:
            raise ValueError("Track parent chain is unconfirmed.")
        chain.append(ref)
        ref = nodes[ref].get("parent_event_ref")
    return chain[::-1]


def _versions(data):
    if not isinstance(data,dict) or data.get("two_snapshots_equal") is not True:
        return False
    if not {"count","active_index","versions"} <= data.keys():
        return False
    state, n, k, values = (data.get(i) for i in ("state","count","active_index","versions"))
    if state=="attribute_absent":
        return n is k is values is None
    if type(n) is not int or not 0<=n<=4096 or not isinstance(values,list) or len(values)!=n:
        return False
    if state=="active_list_match":
        if not (type(k) is int and 1<=k<=n):
            return False
    elif k is not None or state!=("active_unverified" if n else "empty_collection"):
        return False
    return all(isinstance(v,dict) and type(v.get("index")) is int and v["index"]==i
               and type(v.get("id")) is int and "active" in v
               and v["active"] is (None if k is None else k==i) for i,v in enumerate(values,1))


def _expected(data, action):
    """The native commit checks count, active index and active ID together."""
    if data["state"]=="attribute_absent" and action in ("new_version","duplicate_version"):
        return "0,0,0"
    if data["state"]!="active_list_match":
        raise ValueError(f"Cannot {action}: current version is {data['state']}.")
    n,k = data["count"],data["active_index"]
    if (action=="next_version" and k==n) or (action=="previous_version" and k==1):
        raise ValueError(f"No adjacent version for {action} ({k} of {n}).")
    value = data["versions"][k-1]["id"]
    if not 0<=value<=0x7fffffff:
        raise ValueError("The current version ID cannot be sent to this bridge.")
    return f"{n},{k},{value}"


def _pages(s, wires, checkpoint):
    from . import transaction as txn
    from .host16_context import _bound
    p = s.project
    chunk = txn.MAX_ITEMS if txn.READ_BATCH and "read_batch" in s.only.enabled else 1
    for start in range(0,len(wires),chunk):
        page = wires[start:start+chunk]
        if len(page)==1:
            yield s.real.call(page[0],writes=False,checkpoint=checkpoint,defer=False)
            continue
        packet = s.real.call(txn.encode_read_batch(page),writes=False,checkpoint=checkpoint,defer=False)
        rows = packet.get("items") if isinstance(packet,dict) else None
        if (not isinstance(rows,list) or len(rows)!=len(page) or packet.get("read_batch") is not True
                or packet.get("read_only") is not True or packet.get("host_fault")
                or packet.get("pid")!=p.pid or packet.get("thread")!=p.thread or not _bound(p,packet)
                or type(packet.get("id")) is not int or packet.get("count")!=len(page)
                or any(not isinstance(r,dict) or r.get("id")!=packet["id"] for r in rows)):
            raise BridgeError("The version batch did not return a complete project-bound frame.")
        yield from rows


def _inspect(s, paths, checkpoint):
    from .host16_context import _bound
    project = s.project
    wires = [f"{READ}:{project.wire}:track_ref={path[-1]}" +
             (":parents="+".".join(path[:-1]) if len(path)>1 else "") for path in paths]
    result = []
    for path,reply in zip(paths,_pages(s,wires,checkpoint),strict=True):
        ref = path[-1]
        row = {"track_id":f"{project.id}.{ref}"}
        if isinstance(reply,dict) and reply.get("id") is not None:
            row["request_id"]=str(reply["id"])
        if (not isinstance(reply,dict) or reply.get("ok") is not True or not _bound(project,reply)
                or reply.get("operation")!=READ or reply.get("same_project_verified") is not True
                or reply.get("expected_pid")!=project.pid or reply.get("active_root")!=project.root
                or reply.get("read_only") is not True or reply.get("track_ref")!=ref
                or reply.get("track_kind") not in _KINDS.values() or O.uncertain(reply)
                or not _versions(reply.get("track_versions"))):
            why = reply.get("error") if isinstance(reply,dict) else None
            row.update(status="unavailable",error=why or "Track or version list not confirmed.")
        else:
            row.update(track_kind=reply["track_kind"],track_versions=reply["track_versions"])
        result.append(row)
    return result


def _version_result(p, action, refs, frame, before):
    raw = frame.get("tracks")
    if (frame.get("category")!="TrackVersions" or frame.get("name")!=OPS[action][1]
            or frame.get("outcome")!="version_change_observed"
            or not isinstance(raw,list) or len(raw)!=len(refs)):
        return None
    rows = []
    for ref, old, item in zip(refs,before,raw):
        if (not isinstance(item,dict) or item.get("track_ref")!=ref or item.get("change_observed") is not True
                or not _versions(item.get("before")) or not _versions(item.get("after"))):
            return None
        a,b = item["before"],item["after"]
        pre = old["track_versions"]
        if (b["state"]!="active_list_match" or a["state"]!=pre["state"]
                or (a["count"],a["active_index"])!=(pre["count"],pre["active_index"])):
            return None
        if a["active_index"] is not None:
            k=a["active_index"]-1
            if pre["versions"][k]["id"]!=a["versions"][k]["id"]:
                return None
        if action in ("new_version","duplicate_version"):
            if b["count"]!=(a["count"] or 1)+1:
                return None
        elif (a["active_index"] is None or b["count"]!=a["count"]
                or b["active_index"]!=a["active_index"]+(1 if action=="next_version" else -1)):
            return None
        rows.append({"track_id":f"{p.id}.{ref}", "track_kind":old["track_kind"],
                     "change_observed":True,"before":a,"after":b})
    return {"tracks":rows,"track_ids":_ids(p,refs)}


def _copied(p, refs, frame, nodes):
    raw = frame.get("tracks")
    sources = frame.get("source_track_refs")
    if (frame.get("category")!="Project" or frame.get("name")!="Duplicate Tracks"
            or frame.get("outcome")!="tracks_duplicated" or frame.get("track_delta_observed") is not True
            or frame.get("expected_pid")!=p.pid or frame.get("active_root")!=p.root
            or not _refs(sources) or set(sources)!=set(refs)
            or not isinstance(raw,list) or len(raw)!=len(refs)):
        return None
    # Preserve the native source association. Neither order nor similar names establish identity.
    rows, new, mapped, allowed = [], set(), set(), set(refs)
    for item in raw:
        if not isinstance(item,dict):
            return None
        key, parent, source = (item.get(k) for k in ("track_ref","parent_ref","source_track_ref"))
        if (not _ref(key) or key in nodes or key in new or item.get("track_kind") not in _KINDS.values()
                or parent is not None and (not _ref(parent) or parent not in nodes)
                or source is not None and (not _ref(source) or source not in allowed or source in mapped)):
            return None
        new.add(key)
        if source is not None:
            mapped.add(source)
        full = f"{p.id}.{key}"
        rows.append({"id":full,"track_id":full,"name":item.get("name"),"track_kind":item["track_kind"],
                     "source_track_id":f"{p.id}.{source}" if source else None,
                     "parent_track_id":f"{p.id}.{parent}" if parent else None,
                     "selected_after_command":item.get("selected")})
    result = {"tracks":rows,"track_ids":[r["track_id"] for r in rows], "source_track_ids":_ids(p,refs),
              "source_map_complete":frame.get("source_map_complete") is True and mapped==set(refs),
              "track_delta_observed":True}
    if _refs(frame.get("selected_track_refs")):
        result["selected_after_command"] = _ids(p,frame["selected_track_refs"])
    if type(frame.get("native_result")) is int:
        result["native_result"] = frame["native_result"]
    return result


def _receipt(s, action, refs, frame, directory, before):
    from .host16_context import _bound
    from .host16_contract import executed
    p = s.project
    op = COPY if action=="duplicate_tracks" else WRITE
    output = {"action":action,"project_id":p.id,"requested_track_ids":_ids(p,refs)}
    if not isinstance(frame,dict):
        frame = {"error":"Missing native track command receipt."}
    if frame.get("id") is not None:
        output["request_id"]=str(frame["id"])
    if (frame.get("ok") is False and not O.uncertain(frame) and not executed(frame)
            and (frame.get("submitted") is False or frame.get("executed") is False
                 or frame.get("project_touched") is False or frame.get("error")=="host_busy")):
        return dict(output, status="incomplete", outcome="not_submitted", submitted=False,
                    error=frame.get("error") or "Track command not submitted.")
    s.turn.mutated=True
    if (frame.get("ok") is True and frame.get("submitted") is True and frame.get("executed") is True
            and not O.uncertain(frame) and _bound(p,frame) and frame.get("operation",op)==op
            and frame.get("one_host_undo_step") is True and frame.get("history_ownership") is True):
        result = (_copied(p,refs,frame,directory[1]) if op==COPY else _version_result(p,action,refs,frame,before))
        if result is not None:
            return dict(output, **result, status="applied", outcome=frame["outcome"], submitted=True,
                        executed=True, content_verified=False, one_host_undo_step=True, history_ownership=True,
                        undo_note="One native project step. undo_edit(scope='project_undo') undoes the latest step.")
    # No automatic undo, follow-up selection, or second attempt on a missing or partial reply.
    public = {k:v for k,v in frame.items() if k not in ("undo","expected_history","history_token")}
    s.turn.hold(op,public)
    return dict(output,status="incomplete",result_unknown=True,do_not_replay=True)


def _selection_notes(frame):
    # No synthetic monitor/arming changes. Pass through side effects when observed.
    return {key:value for key,value in frame.items() if key.startswith(
            ("side_effect","record_","monitor","automation_","auto_arm","arm_","linked_"))}


def _restore(s, lane, directory, targets, out, receipt, selected):
    from .host16_track_view import _give_back
    _, nodes, before = directory
    p=s.project
    notes = {"changed_for_command":True,"restored":False,"setup":selected}
    out["track_selection"]=notes
    if out.get("result_unknown") or s.turn.uncertain_write is not None:
        notes["reason"]="The command outcome is unknown. No further selection was sent."
        return
    try:
        created = set()
        current = None
        if out.get("status")=="applied" and out["action"]=="duplicate_tracks":
            created = {key.removeprefix(p.id+".") for key in out["track_ids"]}
            if _refs(receipt.get("selected_track_refs")):
                current=receipt["selected_track_refs"]
        if current is None:
            current=_directory(s,None)[2]
        lane.last={}
        restored=_give_back(lane,p,current,before,targets,set(nodes),True,created)
        notes.update(restored)
        if lane.last:
            notes.update(_selection_notes(lane.last))
            if lane.last.get("id") is not None:
                notes["restore_request_id"]=str(lane.last["id"])
        if restored.get("restored"):
            notes["selected_track_ids"]=_ids(p,before)
        if restored.get("result_unknown"):
            out.update(result_unknown=True,do_not_replay=True,automatic_retry_allowed=False,
                       command_status=out["status"],status="incomplete")
    except (BridgeError,ValueError,ModalDialogUp) as exc:
        notes["reason"]=str(exc)
        if getattr(exc,"outcome",None)=="unknown":
            out.update(result_unknown=True,do_not_replay=True,automatic_retry_allowed=False,
                       command_status=out["status"],status="incomplete")


def _run(studio, s, lane, action, *, track=None, tracks=None, scope=None, checkpoint=None, **other):
    from .host16_track_view import _select_refs
    from .host16_project import features
    from .prewrite_refusals import PreWriteRefusal
    invalid = [k for k,v in other.items() if v is not None]
    if invalid:
        raise ValueError(f"{action} takes track, tracks or scope. Unexpected: {', '.join(invalid)}.")
    flags = features(s.only)
    copy = action=="duplicate_tracks"
    reading = action=="read_versions"
    needed = (("duplicate_tracks_v1",) if copy else ("track_versions_read_v1",)
              if reading else ("track_versions_read_v1","track_versions_edit_v1"))
    if any(flags.get(k) is not True for k in needed):
        raise BridgeError(f"{action} is not available on this Cubase 16 bridge. No selection or edit sent.")
    p = s.project
    directory = _directory(s,checkpoint)
    _,nodes,selected = directory
    refs = _targets(studio,p,directory,track,tracks,scope)
    if not reading and (not refs or selected is None):
        raise ValueError("Choose a track or a selection. Cubase must expose its current selection for this command.")
    paths = [] if copy else [_path(r,directory) for r in refs]
    observed = [] if copy else _inspect(s,paths,checkpoint)
    missing = [r for r in observed if r.get("status")=="unavailable"]
    if reading or missing:
        out = {"action":action,"project_id":p.id,"track_ids":_ids(p,refs),"tracks":observed,
               "status":"ok" if not missing else "partial" if reading else "incomplete",
               "read_only":True}
        if not reading:
            out.update(submitted=False,outcome="not_submitted",error="A target version could not be read.")
        return out
    if copy:
        if any(nodes[r].get("native_concrete_class") not in _KINDS for r in refs):
            raise ValueError("Duplicate Tracks requires MIDI, audio or instrument tracks.")
        body=":tracks="+",".join(refs)
    else:
        args=[]
        for path,row in zip(paths,observed):
            try:
                witness=_expected(row["track_versions"],action)
            except ValueError as exc:
                raise ValueError(f"{row['track_id']}: {exc}") from None
            args.append(".".join(path)+"@"+witness)
        body=f":action={OPS[action][0]}:tracks="+";".join(args)

    temporary = set(selected)!=set(refs)
    if temporary and flags.get("track_select_v1") is not True:
        raise BridgeError("This bridge needs the target tracks already selected. No selection or edit sent.")
    s.turn.check_write()
    s.ladder.ensure(2)
    token=s.ladder.read_history().get("history_token")
    if not isinstance(token,str) or not re.fullmatch(r"[0-9a-fA-F]{1,16}",token) or not int(token,16):
        raise BridgeError("Current project history is unavailable. No tracks changed.")
    op = COPY if copy else WRITE
    wire=f"{op}:{p.wire}:expected_history={token.lower().zfill(16)}{body}"
    picked=None
    if temporary:
        s.turn.layout_selection=True
        picked=_select_refs(lane,p,directory[0],refs,checkpoint)
        picked.update(_selection_notes(lane.last))
        if (picked["status"] not in ("applied","no_change") or picked.get("result_unknown")
                or set(picked.get("selected_track_ids") or [])!=set(_ids(p,refs))):
            out={"action":action,"project_id":p.id,"status":"incomplete","submitted":False,
                 "outcome":"not_submitted","track_selection":picked,
                 "error":picked.get("error") or "Cubase selected a different group. No track command sent."}
            if picked.get("result_unknown"):
                out.update(result_unknown=True,do_not_replay=True,automatic_retry_allowed=False)
            return out
    reply = {}
    try:
        reply=s.real.call(wire,writes=True,checkpoint=checkpoint,defer=False)
        out=_receipt(s,action,refs,reply,directory,observed)
    except PreWriteRefusal as exc:
        out={"action":action,"project_id":p.id,"status":"incomplete","submitted":False,
             "outcome":"not_submitted","error":str(exc),"request_id":str(exc.request_id)}
    except BridgeError as exc:
        if exc.outcome=="not_submitted":
            out={"action":action,"project_id":p.id,"status":"incomplete","submitted":False,
                 "outcome":"not_submitted","error":str(exc)}
        elif exc.outcome=="unknown":
            s.turn.hold(op,{"id":exc.request_id,"error":str(exc),"result_unknown":True})
            out={"action":action,"project_id":p.id,"status":"incomplete","result_unknown":True,
                 "requested_track_ids":_ids(p,refs),"do_not_replay":True,"error":str(exc)}
        else:
            raise
    if temporary:
        _restore(s,lane,directory,refs,out,reply,picked)
    return out


def organize(studio, only, action, **kw):
    from .host16_track_lifecycle import _session
    return _session(studio,only,f"track_organize({action})",lambda s,lane:_run(studio,s,lane,action,**kw))
