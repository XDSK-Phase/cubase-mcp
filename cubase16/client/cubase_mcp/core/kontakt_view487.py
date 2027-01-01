"""Fold duplicated host/NKS evidence in a successful 16 panel report, never in source data."""
from __future__ import annotations

_COLUMNS=("source_index","slot_index","page","label","host_automation_id","binding")
_PATH="plugin_parameters_set / automation_edit(target='plugin_parameter')"


def _same(a,b):
    if type(a) is not type(b):return False
    if type(a) is dict:return a.keys()==b.keys() and all(_same(v,b[k]) for k,v in a.items())
    if type(a) is list:return len(a)==len(b) and all(_same(x,y) for x,y in zip(a,b))
    return a==b


def _copies(first,second,added):
    return (type(first) is list and type(second) is list and len(first)==len(second)
            and all(type(a) is dict and type(b) is dict
                    and _same({k:v for k,v in a.items() if k not in added},b)
                    for a,b in zip(first,second)))


def _table(labels,headers,bound,show_empty):
    # Keep every non-placeholder, including labels that may be on another
    # parameter page. Index refers to the original array, never a shifted copy.
    slots={}
    for r in headers:
        key=r.get("slot_index")
        slots[key]=None if key in slots else r
    by_id={}
    for h in bound:
        key=h.get("parameter_id")
        by_id[key]=None if key in by_id else h
    rows,extra,empty=[],{},[]
    for i,r in enumerate(labels):
        hid=r.get("host_automation_id")
        slot=slots.get(r.get("slot_index")) or {}
        common=dict(control_path=_PATH,file_label=r.get("label"),
                    slot_uid=slot.get("slot_uid"),instrument_name=slot.get("name"))
        if type(hid) is int and hid>=0:
            common["parameter_id"]=hid
        else:
            common["parameter_id"]=None
        h=by_id.get(hid)
        if r.get("binding")=="host_parameter" and h and h.get("bound") is True:
            common.update(provenance="host+file_metadata",live_bound=True,host_title=h.get("name"),
                          display=h.get("display"),current_normalized=h.get("current_normalized"),writable=h.get("writable"))
        elif r.get("binding") in ("not_verified_on_this_page","unassigned"):
            common.update(provenance="file_metadata",live_bound=None,host_title=None,display=None,
                          current_normalized=None,writable=None)
        other={k:v for k,v in r.items() if k not in _COLUMNS[1:] and (k not in common or not _same(v,common[k]))}
        if (not show_empty and not other and r.get("binding")=="unassigned" and
                type(hid) is int and hid==-1 and r.get("label")=="<{[autoname]}>" and
                r.get("file_label")==r["label"] and r.get("live_bound") is None):
            empty.append([i,r.get("slot_index"),r.get("page")])
            continue
        if other:extra[str(len(rows))]=other
        rows.append([i,*(r.get(k) for k in _COLUMNS[1:])])
    t=dict(columns=list(_COLUMNS),rows=rows,source_count=len(labels),
           note="source_index points into full panel.labels. host_parameter links to panel.host_controls by parameter_id. Other IDs are not verified bindings.")
    if extra:t["extra_by_row"]=extra
    if empty:t["unassigned_placeholders"]=empty  # original index, slot, page
    return t


def _one(result,args):
    panel=result.get("panel")
    ctrl=result.get("controls")
    if (not isinstance(panel,dict) or panel.get("status")!="ok" or not isinstance(ctrl,dict)
            or panel.get("source")!="host_automation_and_session_metadata" or "label_table" in panel
            or panel.get("ledger_stale") or (result.get("kontakt_instance") or {}).get("ledger_stale")):
        return result,result
    labels,live=panel.get("labels"),panel.get("host_controls")
    host=ctrl.get("host_automation")
    inst=result.get("kontakt_instance") or {}
    if inst.get("parameter_read_error") or (inst.get("plugin_id") and panel.get("plugin_id")!=inst["plugin_id"]):
        return result,result
    for child in (result,panel,ctrl,host,inst,inst.get("state_capture")):
        if isinstance(child,dict) and (child.get("status") in ("partial","incomplete","failed","error") or
                any(child.get(k) for k in ("error","state_unknown","pending_receipt","release_pending","faulted"))):
            return result,result
    if (not isinstance(host,dict) or not _copies(labels,ctrl.get("nks_mapped_controls"),("parameter_id","binding"))
            or not _copies(live,host.get("bound"),("static_writable",)) or not (labels or live)):
        return result,result
    table=_table(labels,panel.get("headers") or (),live,args.get("include_unbound") or args.get("query"))
    # Original rows stay untouched for both old reference paths. Add the new
    # table to the reference source as well, including multi-track/for_each calls.
    full=dict(result,panel=dict(panel,label_table=table))
    displayed=dict(full["panel"])
    del displayed["labels"]
    controls=dict(ctrl)
    del controls["nks_mapped_controls"]
    controls["host_automation"]={k:v for k,v in host.items() if k!="bound"}
    shown=dict(result,panel=displayed,controls=controls)
    from ..kontakt_rack import _CONTROL_METHODS_GUIDE,_PERSISTENCE_LAYERS
    for k,guide in (("control_methods",_CONTROL_METHODS_GUIDE),("persistence_layers",_PERSISTENCE_LAYERS)):
        if _same(shown.get(k),guide):shown.pop(k)
    return full,shown


def views(result,args):
    from ..kontakt_rack import _requires_pause
    if not isinstance(result,dict) or result.get("status")!="ok" or result.get("error") or _requires_pause(result):
        return result,result
    if isinstance(result.get("results"),list):
        pairs=[views(row,args) for row in result["results"]]
        return (dict(result,results=[p[0] for p in pairs]),dict(result,results=[p[1] for p in pairs]))
    return _one(result,args)
