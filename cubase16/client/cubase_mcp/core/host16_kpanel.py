"""Kontakt controls on Cubase 16. Only session NKS metadata and the attached VST controller.
No editor, input simulation, library-file access, state rewriting, or MIDI learn.
"""
from __future__ import annotations

from contextvars import ContextVar
import math
from . import batch_scope, host16_instrument_values as iv
from .mailbox import BridgeError, ModalDialogUp
from ..kontakt_loader import KONTAKT_CLASS_ID

_guard = ContextVar("kontakt_published_control_intent457", default=None)
_VALUES = ("normalized","display","steps","to","delta","factor")
_ID = ("parameter_id","host_automation_id","id")


def _text(s):
    return " ".join(s.strip().casefold().split()) if isinstance(s,str) else ""


def _id(n):
    return type(n) is int and 0 <= n <= 0xffffffff


def _normal(n):
    return type(n) in (float,int) and 0 <= n <= 1


def _miss(why):
    raise BridgeError(why, outcome="not_submitted")


def _slot_id(n):
    if isinstance(n,str):
        n=n.strip()
        if n.isdecimal():
            n=int(n)
    if (type(n) is int and n>0) or (isinstance(n,str) and n):
        return n
    raise ValueError("Use the Kontakt slot number (1-based), exact name or slot_uid.")


def parse_controls(items, *, write, slot=None):
    from ..facade import AgentPluginParamInput
    if not isinstance(items,list) or not items:
        raise ValueError("Provide one or more Kontakt controls.")
    found=[]
    for i,source in enumerate(items):
        try:
            if _id(source):
                source={"parameter_id":source}
            elif isinstance(source,str):
                token=source.strip()
                if token.lower().startswith("id:") and token[3:].strip().isdecimal():
                    source={"parameter_id":int(token[3:].strip())}
                else:
                    source={"name":source}
            if not isinstance(source,dict):
                raise ValueError("Use a host parameter ID, exact name or {page,name,slot}.")
            d=dict(source)
            row={k:d.pop(k) for k in (*_VALUES,"match","max_error") if k in d and d[k] is not None}
            explicit=[d.pop(k) for k in _ID if k in d]
            labels=[(k,d.pop(k)) for k in ("name","control_name","label","title") if k in d]
            if len(explicit)>1 or len(labels)>1:
                raise ValueError("Specify one ID and/or one control name.")
            num=explicit[0] if explicit else None
            mode,name=labels[0] if labels else ("name",None)
            if labels and not _text(name):
                raise ValueError("Use a non-empty control name.")
            if explicit and not _id(num):
                raise ValueError("Use a VST3 parameter ID in 0..4294967295.")
            if num is None and not name:
                raise ValueError("Name the control or use its host parameter ID.")
            page=d.pop("page",None)
            if page is not None and not _text(page):
                raise ValueError("Use an exact NKS page name.")
            where=_slot_id(d.pop("slot")) if "slot" in d else slot
            if slot is not None and slot!=where:
                raise ValueError("The control slot conflicts with the selected slot.")
            if d:
                raise ValueError("Unexpected fields: "+", ".join(map(str,d)))
            if write:
                if sum(k in row for k in _VALUES)!=1 or any(type(v) is bool or
                      type(v) is float and not math.isfinite(v) for v in row.values()):
                    raise ValueError("Specify one normalized, display, delta, steps, factor or to intent.")
                intent=AgentPluginParamInput.model_validate({"parameter_id":0,**row})
            elif row:
                raise ValueError("Use set_controls for value changes.")
            else:
                intent=None
            selector={k:v for k,v in (("parameter_id",num),(mode,name),("page",page),("slot",where)) if v is not None}
            found.append(dict(index=i,num=num,mode=mode,name=name,page=page,slot=where,selector=selector,intent=intent))
        except (ValueError,TypeError) as exc:
            raise ValueError(f"controls[{i}]: {exc}") from exc
    return found


def _cap(view):
    only=view._only
    return dict(exact_host_ids=iv.enabled(only),host_titles=iv.tables(only),
                static_write=iv.tables(only,write=True),
                plugin_automation=iv.enabled(only,lane=True),
                automation_scope="availability depends on the individual Cubase lane",
                learn_or_create_binding=False,editor_opened=False,input_simulated=False)


def _tags(entry):
    tags=getattr(entry,"_panel_labels457",None)
    if not tags or tags[0] is not entry.nks_parameters:
        tags=(entry.nks_parameters,{},set())
        entry._panel_labels457=tags
    return tags


def invalidate_slots(ledger, slots, *, stale, authoritative):
    """The merged inventory can omit or hide superseded metadata. Invalidate the ORIGINAL assignments."""
    live={s["slot_index"]:s for s in slots}
    for entry in ledger.slots:
        current=live.get(entry.slot_index)
        if stale or authoritative and (current is None or _text(current.get("instrument_name"))!=_text(entry.instrument_name)):
            invalid=_tags(entry)[2]
            invalid.update(n for r in entry.nks_parameters if _id(n:=r.get("host_automation_id")))


def flag_stale(ledger, nks):
    for r in nks:
        entry=ledger.get_slot(r.get("slot_index"))
        if entry and r.get("host_automation_id") in _tags(entry)[2]:
            r.update(stale=True,live_bound=None,writable=None,host_title=None,current_normalized=None,
                     display=None,provenance="file_metadata",binding_note="prior_slot_or_assignment_changed")


def note_labels(ledger, slots, bound, *, stale):
    """Remember only labels observed together in this loaded rack. A changed title invalidates the alias."""
    for s in slots:
        entry=ledger.get_slot(s["slot_index"])
        if entry is None:
            continue
        tags=_tags(entry)
        for meta in s.get("nks_parameters") or ():
            n=meta.get("host_automation_id")
            if not _id(n):
                continue
            row=bound.get(n,{})
            title=row.get("name") or row.get("title")
            if stale or title and tags[1].setdefault(n,title)!=title:
                tags[2].add(n)


def native_panel(view, inst, slots, host, nks, *, authoritative=False, stale=False):
    """Compatibility view. The navigator is a list of known names, not a picture of visible controls."""
    caps=_cap(view)
    source="live_slot_list" if authoritative else "session_ledger"
    headers=[]
    for slot in slots:
        row={k:slot[k] for k in ("slot_uid","slot_index","midi_channel","output","performance_profile","display_order") if k in slot}
        headers.append(dict(row,name=slot.get("instrument_name"),source=source,verified_slot=authoritative))
    labels=[]
    for r in nks:
        hid=r.get("host_automation_id")
        labels.append(dict(r,parameter_id=hid if _id(hid) else None,
           binding="stale" if r.get("stale") else "host_parameter" if _id(hid) and r.get("live_bound") else
                   "unassigned" if not _id(hid) else "not_verified_on_this_page"))
    return dict(status="ok",source="host_automation_and_session_metadata",capabilities=caps,
                headers=headers,navigator=[h["name"] for h in headers if h["name"]],
                navigator_source=source if headers else "unknown",visible_layout_verified=False,
                plugin_id=inst.get("plugin_id"),host_scope="whole Kontakt instance",ledger_stale=stale,
                labels=labels,host_controls=[dict(r,static_writable=bool(r.get("writable") and caps["static_write"]))
                  for r in host.get("bound",[])],unbound_count_on_page=host.get("unbound_placeholder_count",0),
                next_param_offset=host.get("next_offset"),observed_control_count=host.get("scanned",0),
                note="Host text is the current controller display. NKS labels belong to recorded loads. Unpublished controls are unknown.")


def _meta_slots(ledger):
    result=[]
    for slot in ledger.slots:
        tags=getattr(slot,"_panel_labels457",None)
        invalid=tags[2] if tags and tags[0] is slot.nks_parameters else ()
        for nks in slot.nks_parameters:
            key=nks.get("host_automation_id")
            result.append(dict(slot=slot.slot_index,slot_uid=slot.slot_uid,instrument=slot.instrument_name,
                            page=nks.get("page"),label=nks.get("label"),parameter_id=key if _id(key) else None,
                            stale=key in invalid,source="session_nks"))
    return result


def _catalog(view, project, plugin, specs, checkpoint):
    """Unqualified host names need the whole title list, once for all names, without a formatter sweep."""
    from .. import facade16
    names={_text(d["name"]) for d in specs if d["num"] is None and d["name"] and d["mode"]!="label"
           and d["page"] is None and d["slot"] is None}
    if not names:
        return {}
    if not iv.tables(view._only):
        _miss("This bridge cannot enumerate instrument titles. Use a published host ID or an NKS page and label.")
    native=plugin.removeprefix(project+".").partition(".instrument.")[0]
    def read(s):
        if s.project.id!=project:
            _miss("The active project changed during the Kontakt title lookup.")
        s.turn.plugin_id=plugin
        hits={}
        offset=0
        total=None
        while total is None or offset<total:
            if checkpoint:checkpoint()
            data=iv.metadata(s,native,offset,256)
            if (data["instrument_read"].get("class_id")!=KONTAKT_CLASS_ID or data.get("instance_note")
                    or total is not None and total!=data["parameter_count"]):
                _miss("Kontakt or its parameter table changed while reading names.")
            total=data["parameter_count"]
            for row in data["controller"]["parameters"]:
                if _text(row.get("title")) in names and not row.get("hidden"):
                    key=row["id"]
                    if key in hits:
                        _miss(f"Kontakt published duplicate parameter ID {key}.")
                    hits[key]=row["title"]
            offset+=256
        return hits
    return facade16._with_session(view._studio,view._only,"plugin_parameters_read",read)


def _resolve(ledger, meta, titles, spec):
    where=spec["slot"]
    refs=meta
    if where is not None:
        hits=[s for s in ledger.slots if (s.slot_index==where if type(where) is int else
              _text(where) in (_text(s.slot_uid),_text(s.instrument_name)))]
        if len(hits)!=1:
            return [],"ambiguous_slot" if hits else "slot_mapping_unknown",[
                    dict(slot=i.slot_index,slot_uid=i.slot_uid,instrument=i.instrument_name) for i in hits]
        refs=[v for v in refs if v["slot"]==hits[0].slot_index]
    page=spec["page"]
    if page is not None:
        refs=[v for v in refs if _text(v["page"])==_text(page)]
    num=spec["num"]
    name=_text(spec["name"])
    qualified=where is not None or page is not None
    if num is not None:
        refs=[v for v in refs if v["parameter_id"]==num]
        if not qualified:
            return [num],None,refs
    if name and spec["mode"]!="title":
        named=[v for v in refs if _text(v["label"])==name]
    else:
        named=refs if num is not None else []
    if qualified and spec["mode"]!="label":
        # A host title can collide with a different NKS label on this same page or slot.
        # Resolve both through the same ID request unless the caller explicitly asked for a label.
        named=refs
    candidates={v["parameter_id"] for v in named if v["parameter_id"] is not None}
    if not qualified and spec["mode"]!="label":
        candidates.update(n for n,t in titles.items() if _text(t)==name)
    if (candidates and name and num is None and spec["mode"]!="title" and
            any(v["parameter_id"] is None and _text(v["label"])==name for v in named)):
        return [],"ambiguous_name",named+[dict(parameter_id=n,title=t,source="host")
                                         for n,t in titles.items() if n in candidates]
    if not candidates:
        return [],("unbound" if named else "slot_mapping_unknown" if qualified else "name_not_published"),named
    return sorted(candidates),None,named


def _published(view,plugin,ids,checkpoint):
    entries={}
    total=None
    keys=sorted(set(ids))
    for start in range(0,len(keys),200):
        if checkpoint:checkpoint()
        part=keys[start:start+200]
        reply=view.plugin_parameters_read(plugin_id=plugin,query="id:"+",".join(map(str,part)),limit=len(part),offset=0,display=True)
        from ..kontakt_rack import _requires_pause
        if not isinstance(reply,dict):
            _miss("No Kontakt parameter reply.")
        if reply.get("modal_dialog_open") or reply.get("reason")=="modal_dialog_open":
            raise ModalDialogUp(reply.get("request_id",0),reply)
        if reply.get("busy") or _requires_pause({k:v for k,v in reply.items() if k!="parameters"}):
            raise BridgeError(reply.get("error") or "Kontakt parameter read paused.",
                              request_id=reply.get("request_id"),outcome="busy" if reply.get("busy") else "pending")
        if (reply.get("plugin_id")!=plugin or reply.get("class_id")!=KONTAKT_CLASS_ID
                or reply.get("instance_note") or reply.get("read_only") is not True
                or reply.get("query_match")!="exact_parameter_ids_in_request_order"
                or reply.get("error") or reply.get("ok") is False or reply.get("offset")!=0
                or reply.get("next_offset") is not None or not isinstance(reply.get("parameters"),list)
                or type(reply.get("total_plugin_parameters")) is not int
                or total is not None and reply["total_plugin_parameters"]!=total):
            _miss("The controller or Kontakt parameter table changed.")
        total=reply["total_plugin_parameters"]
        returned=[r.get("parameter_id") if isinstance(r,dict) else None for r in reply["parameters"]]
        if not all(_id(i) for i in returned) or returned!=[n for n in part if n in returned]:
            _miss("The Kontakt control IDs changed during lookup.")
        entries.update(zip(returned,reply["parameters"]))
    return entries


def _availability(row,caps):
    from ..kontakt_rack import is_unbound_kontakt_host_param
    if row is None:
        return "not_published"
    if is_unbound_kontakt_host_param(row.get("title")):
        return "unbound"
    if row.get("data") or not _normal(row.get("normalized")):
        return "no_numeric_value"
    if row.get("hidden") or not row.get("can_automate") or row["title"]=="NIKT0008":
        return "not_host_automation"
    if row.get("read_only"):
        return "read_only"
    if not caps["static_write"]:
        return "read_only_bridge"
    return "writable"


def _resolve_live(spec, target, meta, rows, catalog, caps, write):
    nums,problem,choices=target
    out=dict(index=spec["index"],selector=spec["selector"])
    if problem:
        return dict(out,status=problem,candidates=choices)
    name=_text(spec["name"])
    possible=[]
    for n in nums:
        row=rows.get(n)
        refs=[v for v in choices if v.get("parameter_id")==n]
        tag_match=any(_text(r.get("label"))==name for r in refs)
        host_match=row and _text(row.get("title"))==name
        if (not name or spec["mode"]!="title" and tag_match or spec["mode"]!="label" and host_match
                or spec["num"]==n and not row):
            possible.append(n)
    if len(possible)!=1:
        return dict(out,status="ambiguous_name" if possible else "title_not_matched",
                    candidates=[dict(parameter_id=n,title=(rows.get(n) or {}).get("title"),
                               mappings=[v for v in choices if v.get("parameter_id")==n])
                               for n in (possible or nums)])
    n=possible[0]
    row=rows.get(n)
    all_maps=[v for v in meta if v.get("parameter_id")==n]
    matches=[v for v in choices if v.get("parameter_id")==n]
    condition=_availability(row,caps)
    if n in catalog and (row or {}).get("title")!=catalog[n]:
        condition="host_title_changed"
    if (spec["slot"] is not None or spec["page"] or name and spec["mode"]!="title") and any(m["stale"] for m in matches):
        condition="nks_assignment_changed"
    shared=len({v["slot"] for v in all_maps})>1
    if write and shared and spec["slot"] is not None:
        condition="shared_rack_control"
    can_write=condition=="writable"
    available=can_write or not write and condition in ("read_only","read_only_bridge","not_host_automation")
    out.update(parameter_id=n,status="ok" if available else condition,availability=condition,
               static_writable=can_write,scope="whole Kontakt instance",mappings=all_maps,shared_slots=shared)
    if row is not None:
        out["before" if write else "current"]=row
    if condition in ("writable","read_only","read_only_bridge"):
        out["automation"]=dict(target="plugin_parameter",parameter_id=n,
                               route_available=caps["plugin_automation"],lane_verified=False)
    return out


def check_before(s,plugin,cid,packet):
    """Runs on the writer's own validated PP1 packet, before the normal native PP2 CAS."""
    guard=_guard.get()
    if guard is None:
        return
    if getattr(s.turn,"pp_priority",None) is not None:
        if guard.get("turn") is not s.turn or plugin!=guard["plugin"] or cid!=KONTAKT_CLASS_ID:
            return
        if packet.get("instance_note"):
            # _same_instance updates its baseline and reports the change ONCE.
            # A fresh query may now see the replacement without repeating the note.
            guard.setdefault("post_instance_note",packet["instance_note"])
            return
        if type(packet.get("id")) is int:
            observations=guard.setdefault("observed",{})
            for r in packet.get("parameters",()):
                n=r.get("id")
                if n in guard["expected"] and r.get("known") is True:
                    observations[n]=(str(packet["id"]),packet.get("parameter_count"),dict(r))
        return
    if plugin!=guard["plugin"] or cid!=KONTAKT_CLASS_ID or packet.get("instance_note"):
        _miss("The Kontakt controller changed before the edit.")
    guard["turn"]=s.turn
    observed=vars(s.turn).setdefault("_kontakt_titles457",{})
    for r in packet.get("parameters",()):
        n=r.get("id")
        if n in guard["expected"]:
            old=guard["expected"][n]
            if r.get("title")!=old["title"] or r.get("known") is not True:
                _miss(f"The host title of Kontakt parameter {n} changed before the edit.")
            observed[n]=r["title"]
            # Save only actual rows of this write, using the same ID as the
            # existing post_write_read receipt. A plan is never an observation.
            if type(packet.get("id")) is int:
                guard.setdefault("observed",{})[n]=(str(packet["id"]),packet.get("parameter_count"),r)


def verify_preflight(s,plugin,wanted):
    guard=_guard.get()
    if guard is None:
        return
    from .host16_parameter_before import source
    if plugin!=guard["plugin"]:
        _miss("The Kontakt instance no longer matches the requested rack.")
    for n in wanted:
        r=guard["expected"].get(n)
        sample=source(s,n)
        if (not r or not sample or sample[1]!=r["normalized"]
                or getattr(s.turn,"_kontakt_titles457",{}).get(n)!=r["title"]):
            _miss(f"Kontakt parameter {n} changed during the request. Refresh controls.")


def _interruption(exc,out, *, sending=False, after=False):
    unknown=sending and (getattr(exc,"outcome",None) not in ("not_submitted",)
                         and not isinstance(exc,ValueError) or getattr(exc,"pending_batch",None))
    if not after:
        out["written"]=None if unknown else False
    out.update(status="incomplete",error=str(exc),automatic_retry_allowed=False)
    if after or unknown:
        out["do_not_replay"]=True
    if unknown:
        out["result_unknown"]=True
    if getattr(exc,"request_id",None) is not None:
        out["readback_request_id" if after else "request_id"]=str(exc.request_id)
    if getattr(exc,"pending_batch",None):
        out.update(pending_batch=exc.pending_batch,receipt_pending=True)
    if getattr(exc,"host_exited",False):
        out.update(host_exited=True,do_not_replay=True)
    if isinstance(exc,ModalDialogUp):
        out.update(status="busy",busy=True,modal_dialog_open=True,reason="modal_dialog_open",dialog=exc.dialogs,
                   do_not_replay=True)
    elif getattr(exc,"outcome",None)=="busy" or getattr(exc,"host_busy",False):
        out.update(status="busy",busy=True,do_not_replay=True)
    return out


def _already_read(context, answer, wanted):
    from .host16_param_selection import _row
    got={}
    writes=answer.get("native_parameter_receipts") or ()
    if not writes or not all(isinstance(item,dict) and type(item.get("id")) is int for item in writes):
        return got
    end=max(item["id"] for item in writes)
    for item in answer.get("parameters") or ():
        n=item.get("parameter_id")
        post=item.get("post_write_read")
        data=context.get("observed",{}).get(n)
        if (n not in wanted or not post or not data or post.get("request_id")!=data[0] or int(data[0])<=end or
                not item.get("confirmed") or post.get("compared_to_controller") not in ("same_value","same_step")
                or data[2].get("normalized")!=post.get("normalized") or data[2].get("title")!=wanted[n]["title"]):
            continue
        try:
            row=_row(data[2],data[1],True)
        except (KeyError,ValueError,TypeError,BridgeError):
            continue
        if (row.get("display") or "").strip()==(post.get("display") or "").strip():
            got[n]=row
    return got


def _short(result):
    """Keep full details for unsettled outcomes. Selectors and IDs remain usable by batch refs."""
    if result.get("status") not in ("applied","no_change","ok") or result.get("error") or result.get("result_unknown"):
        return result
    fields=("parameter_id","title","units","normalized","display","step_count","plain")
    changes=result.get("apply") or {}
    plan={x["parameter_id"]:x for x in changes.get("parameters",()) if isinstance(x,dict) and "parameter_id" in x}
    for item in result.get("controls",[]):
        for key in ("before","current","after"):
            row=item.get(key)
            if isinstance(row,dict):
                item[key]={k:row[k] for k in fields if k in row}
        pid=item.get("parameter_id")
        if pid in plan:
            item.update({k:plan[pid][k] for k in ("requested","changed","write_attempted","display_status","nearest","note")
                         if k in plan[pid]})
        if item.get("status") in ("unchanged","exact","nearest") and not item.get("confirmed"):
            return result
    if changes:
        # Preserve anomaly evidence and write identity. Only complete successful
        # writes lose the nested wire receipts. receipt=full retains everything.
        result["apply"]={k:v for k,v in changes.items() if k not in
                        ("native_parameter_pages","native_parameter_receipts","parameters","changes")}
        result["apply"]["request_ids"]=[str(r["id"]) for r in changes.get("native_parameter_receipts",())
                                          if isinstance(r,dict) and r.get("id") is not None]
    result["receipt"]="summary"
    return result


def _batch_views(result):
    """Return the reference source and compact view without mutating either input row."""
    if not isinstance(result,dict):
        return result,result
    if isinstance(result.get("results"),list):
        pairs=[_batch_views(r) for r in result["results"]]
        return (dict(result,results=[x[0] for x in pairs]),
                dict(result,results=[x[1] for x in pairs]))
    rows=result.get("controls")
    if not isinstance(rows,list) or not all(isinstance(r,dict) for r in rows):
        return result,result
    view=_short(dict(result,controls=[dict(r) for r in rows]))
    full={**view,**result}
    full["controls"]=[{**brief,**original} for brief,original in zip(view["controls"],rows)]
    if isinstance(result.get("apply"),dict):
        full["apply"]={**view["apply"],**result["apply"]}
    return full,view


def perform(view, project, tinfo, specs, *, write, read_panel=False, read_state=False, checkpoint=None):
    from .. import facade16
    from ..facade import _PLUGIN_ID_RE
    from ..kontakt_loader import ledger_for_instance
    from ..kontakt_rack import _read_kontakt_instance, _requires_pause
    out=dict(track=tinfo["track_name"],track_id=tinfo["track_id"],written=False,
             route="kontakt_host_automation",editor_opened=False)
    if not hasattr(type(view),"_rack_read16"):
        return dict(out,status="unavailable",error="Use published Kontakt controls with the Cubase 16 client.")
    inst=tinfo.get("_instance") or _read_kontakt_instance(view,tinfo["track_id"])
    plugin=inst.get("plugin_id")
    parsed=_PLUGIN_ID_RE.fullmatch(plugin or "")
    if (not inst["is_kontakt"] or inst.get("class_id")!=KONTAKT_CLASS_ID
            or not parsed or parsed["kind"]!="instrument" or parsed["slot"]!="0"
            or not parsed["ch"].startswith(project+".") or inst.get("channel_id")!=parsed["ch"]):
        return dict(out,status="not_kontakt",error="Provide the current Kontakt 8 instrument track.")
    caps=_cap(view)
    out.update(plugin_id=plugin,capabilities=caps)
    if not caps["exact_host_ids"]:
        return dict(out,status="unavailable",error="This bridge does not provide exact instrument parameter reads.")
    if read_state:
        # Reuse the normal explicitly requested, owner-checked state capture.
        # Only that path can distinguish a complete slot table from unknown state.
        from ..kontakt_rack import _inspect_one_track
        state=_inspect_one_track(view,project,dict(tinfo,_rack_read16=True,_instance=inst),
                                 read_state=True,read_panel=False,kind_filter="state_only",checkpoint=checkpoint)
        if state.get("status")!="ok" or _requires_pause(state):
            return {**out,**state,"written":False}
        out.update({k:state[k] for k in ("kontakt_instance","rack_slots","slot_count","slot_count_basis",
                                        "slot_routes","kontakt_outputs","outputs","known_slots") if k in state})
    ledger=ledger_for_instance(view,project,tinfo["track_ref"],plugin)
    meta=_meta_slots(ledger)
    try:
        with batch_scope.fresh_reads():
            catalog=_catalog(view,project,plugin,specs,checkpoint)
            targets=[_resolve(ledger,meta,catalog,d) for d in specs]
            ids={n for keys,_,_ in targets for n in keys}
            live=_published(view,plugin,ids,checkpoint)
    except (ValueError,RuntimeError,OSError) as exc:
        return _interruption(exc,out)
    note_labels(ledger,[dict(slot_index=s.slot_index,nks_parameters=s.nks_parameters) for s in ledger.slots],live,stale=False)
    meta=_meta_slots(ledger)
    targets=[_resolve(ledger,meta,catalog,d) for d in specs]
    picked=[_resolve_live(d,t,meta,live,catalog,caps,write) for d,t in zip(specs,targets)]
    out["controls"]=picked
    if read_panel:
        published={n:r for n,r in live.items() if _availability(r,caps) in ("writable","read_only","read_only_bridge")}
        host=dict(bound=[dict(parameter_id=n,name=r["title"],display=r.get("display"),units=r.get("units"),
                              current_normalized=r["normalized"],writable=_availability(r,caps)=="writable",
                              provenance="host") for n,r in published.items()],scanned=len(live),
                  unbound_placeholder_count=sum(_availability(r,caps)=="unbound" for r in live.values()))
        labels=[dict(slot_index=r["slot"],slot_uid=r["slot_uid"],instrument_name=r["instrument"],
                     page=r["page"],label=r["label"],file_label=r["label"],host_automation_id=n,
                     live_bound=None if r["stale"] else n in published,
                     host_title=None if r["stale"] else published.get(n,{}).get("title"),stale=r["stale"])
                for r in meta if (n:=r["parameter_id"]) in ids]
        panel_slots=out["rack_slots"] if read_state else [s.to_dict() for s in ledger.slots]
        out["panel"]=dict(native_panel(view,inst,panel_slots,host,labels,
                          authoritative=out.get("slot_count_basis")=="live_slot_list",
                          stale=any(r["stale"] for r in labels)),
                          observation="before" if write else "current")
    for row in picked:
        if "automation" in row:
            row["automation"]["plugin_id"]=plugin
    bad=[r["index"] for r in picked if r["status"]!="ok"]
    if bad:
        return dict(out,status="partial" if not write and len(bad)<len(picked) else "incomplete",
                    unresolved=bad,error="See each control's status and candidates. Use the exact host ID or a unique page/slot.")
    if not write:
        return dict(out,status="ok")
    wanted={}
    changes={}
    for d,r in zip(specs,picked):
        n=r["parameter_id"]
        intent=d["intent"].model_copy(update={"parameter_id":n})
        if n in changes and changes[n]!=intent:
            return dict(out,status="incomplete",error=f"Conflicting values target the same rack-wide control {n}.",
                        conflict_index=r["index"])
        changes[n]=intent
        wanted[n]=r["before"]
    context=dict(plugin=plugin,expected=wanted)
    token=_guard.set(context)
    try:
        with batch_scope.fresh_reads():
            answer=facade16.plugin_parameters_set(view._studio,view._only,plugin,list(changes.values()),checkpoint=checkpoint)
    except (ValueError,RuntimeError,OSError) as exc:
        failed=_interruption(exc,out,sending=True)
        turn=context.get("turn")
        if turn is not None and (turn.mutated or turn.uncertain_write or turn.pending_receipt):
            failed.update(result_unknown=True,written=None,do_not_replay=True,automatic_retry_allowed=False,
                          native_parameter_receipts=turn.parameter_receipts)
            if turn.pending_receipt:
                failed.update(receipt_pending=True,pending_receipt=turn.pending_receipt)
        return failed
    finally:
        _guard.reset(token)
    if not isinstance(answer,dict):
        return dict(out,status="incomplete",written=None,result_unknown=True,automatic_retry_allowed=False,
                    do_not_replay=True,error="Missing Kontakt parameter receipt.")
    out["apply"]=answer
    for key in ("request_id","reason","result_unknown","receipt_pending","pending_batch","busy",
                "automatic_retry_allowed","do_not_replay","not_attempted_parameter_ids","refused_parameter_id"):
        if key in answer:
            out[key]=answer[key]
    status=answer.get("status")
    out["written"]=answer.get("written",True if status=="applied" or answer.get("changes") else
                              False if status in ("no_change","refused","not_submitted") else None)
    if status not in ("applied","no_change") or answer.get("error") or _requires_pause(answer):
        out.update(status="refused" if status=="refused" else "incomplete",
                   error=answer.get("error") or answer.get("message") or answer.get("note") or "Review the parameter receipt.")
        if out["written"] is not False or _requires_pause(answer):
            out.update(do_not_replay=True,automatic_retry_allowed=False)
        return out
    if answer.get("plugin_id",plugin)!=plugin:
        return dict(out,status="incomplete",written=None,result_unknown=True,automatic_retry_allowed=False,
                    do_not_replay=True,error="Parameter receipt refers to another rack.")
    note=context.get("post_instance_note") or answer.get("instance_note")
    if note:
        for row in picked:
            row.update(status="unconfirmed",confirmed=False)
        return dict(out,status="incomplete",instance_note=note,readback_matches_receipt=False,
                    reason="instrument_changed",do_not_replay=True,automatic_retry_allowed=False,
                    error="Kontakt's instance changed during the edit. Review the original receipt and refresh the slot.")
    again=_already_read(context,answer,wanted)
    if status=="no_change" and not answer.get("native_parameter_receipts"):
        # Use the writer's same-request PP1 read, not values copied from the request.
        from .host16_param_selection import _row
        for r in answer.get("parameters") or ():
            n=r["parameter_id"]
            data=context.get("observed",{}).get(n)
            if (not data or r.get("verification_scope")!="live_display_before_batch"
                    or data[2].get("normalized")!=r.get("normalized")):
                continue
            try:
                again[n]=_row(data[2],data[1],True)
            except (KeyError,ValueError,TypeError,BridgeError):
                pass
    missing=wanted.keys()-again.keys()
    out["readback_source"]=("controller" if missing else "writer_post_read"
                            if answer.get("native_parameter_receipts") else "current_display")
    try:
        if missing:
            with batch_scope.fresh_reads():
                again.update(_published(view,plugin,missing,checkpoint))
    except (ValueError,RuntimeError,OSError) as exc:
        return _interruption(exc,out,after=True)
    receipts=answer.get("parameters") or []
    by_id={x["parameter_id"]:x for x in receipts if isinstance(x,dict) and _id(x.get("parameter_id"))}
    complete=len(by_id)==len(receipts) and by_id.keys()==wanted.keys()
    for row in picked:
        n=row["parameter_id"]
        seen=again.get(n)
        receipt=by_id.get(n) or {}
        verified=(seen is not None and seen.get("title")==wanted[n]["title"]
                  and receipt.get("confirmed") is True and receipt.get("status") in ("exact","nearest","unchanged")
                  and _normal(seen.get("normalized")) and _normal(receipt.get("normalized"))
                  and abs(seen["normalized"]-receipt["normalized"])<=1e-6)
        text=receipt.get("display_after")
        if receipt.get("verification_scope")=="live_display_before_batch":
            text=receipt.get("before")
        if verified and text:
            from .param_display import write_text
            expected=write_text(text,receipt.get("units") or seen.get("units"))
            observed=write_text(seen.get("display"),seen.get("units"))
            verified=bool(expected) and expected==observed
        row.update(after=seen,status=receipt.get("status") if verified else "unconfirmed",confirmed=verified)
        complete=complete and verified
    if not complete:
        return dict(out,status="incomplete",readback_matches_receipt=False,do_not_replay=True,
                    automatic_retry_allowed=False,error="The fresh controller read differs from the parameter receipt.")
    return dict(out,status=status,readback_matches_receipt=True)
