"""Resolve a name once. The owner/key, controller and editor checks still run on the original 16 route."""
from contextvars import ContextVar
from functools import wraps
from .mailbox import BridgeError

_expected = ContextVar("cubase16_named_automation",default=None)


def _miss(message):
    return BridgeError(message+" Use plugins_read_slots for exact current IDs.",outcome="not_submitted")


def _instance(session, text):
    from ..facade import _PLUGIN_ID_RE
    from . import host16_mixer as M, host16_plugin_reports as P
    from .host16_plugin_lane import features
    prefix, _, key = text.strip().rpartition("/")
    key = key.strip().casefold()
    if not key:
        raise _miss("Specify a plug-in or channel/plug-in.")
    mixer = M.Mixer(session)
    if not mixer.state.get("complete") and not prefix:
        raise _miss("Cannot prove a unique plug-in across an incomplete mixer.")
    ch = mixer.resolve(prefix.strip()) if prefix else None
    role = next((x.get("role") for x in mixer.channels if x["id"]==ch), None)
    by_inst = bool(ch and key in ("inst","instrument"))
    by_slot = bool(ch and key.isdigit())
    rows=[]
    def add(item,channel,kind):
        if item.get("state")=="empty" or item.get("observed_state")=="empty":
            return
        label = str(item.get("name") or "").strip().casefold()
        if not (by_inst or by_slot or label):
            raise _miss("An occupied slot has no verified name.")
        rows.append((item,channel,kind,label))
    if not by_inst:
        ins=M.read_slots(session,ch,mixer=mixer)
        if ins.get("project_id")!=session.project.id or not ins.get("complete") and not by_slot:
            raise _miss("Incomplete insert inventory.")
        for row in ins["channels"]:
            for item in row["slots"]:
                if not by_slot or item.get("slot_index")==int(key):
                    add(item,row["channel_id"],"insert")
    if not by_slot and (by_inst or not ch or role=="Synth"):
        if P.flags(session.only).get("instrument_audit") is True:
            inst=P.instruments(session,ch,mixer=mixer)
        elif features(session.only).get("instrument") is True:
            inst=M.instrument_slots(session,ch)
        else:
            raise _miss("The bridge has no instrument inventory.")
        if inst.get("project_id")!=session.project.id or not inst.get("complete"):
            raise _miss("Incomplete instrument inventory.")
        for item in inst["slots"]:
            add(item,item["channel_id"],"instrument")
    hits=rows if by_slot or by_inst else ([x for x in rows if key==x[3]] or [x for x in rows if key in x[3]])
    if len(hits)!=1:
        raise _miss(f"{text!r} matches {len(hits)} plug-ins. "+", ".join(str(x[0].get("plugin_id")) for x in hits[:8]))
    item,owner,kind,_=hits[0]
    current=item.get("plugin_id")
    parsed=_PLUGIN_ID_RE.fullmatch(current or "")
    if (not parsed or not owner or (ch and ch!=owner) or parsed["ch"]!=owner or not owner.startswith(session.project.id+".")
            or parsed["kind"]!=kind or int(parsed["slot"])!=(0 if kind=="instrument" else item.get("slot_index"))
            or item.get("state") not in ("occupied","loaded") and item.get("observed_state")!="loaded"):
        raise _miss("No confirmed controller for this exact slot.")
    cid=_known(item.get("class_id"))
    other=_known(item.get("plugin_class_id"))
    if cid and other and cid!=other:
        raise _miss("The named plug-in class changed during lookup.")
    return {"id":current,"class_id":cid or other}


def _title(s, plugin, title):
    from ..facade import resolve_parameter_name, _PLUGIN_ID_RE
    from ..adapters.plugin_ops import _published_parameters
    from . import batch_scope
    parsed=_PLUGIN_ID_RE.fullmatch(plugin)
    if not parsed or not parsed["ch"].startswith(s.project.id+"."):
        raise _miss("The plug-in is outside this project.")
    s.turn.plugin_id=plugin
    with batch_scope.fresh_reads():
        table=_published_parameters(s,s.project,plugin,None)
    if not table:
        raise BridgeError("No title table for this controller. Use the numeric parameter_id.",outcome="not_submitted")
    # Same exact-title policy as 15 _automation_parameter: holes elsewhere
    # do not invalidate a unique row. No partial match or duplicate ID.
    pid,label=resolve_parameter_name(title,table,exact_only=True)
    if pid in getattr(table,"data",()):
        from .parameter_data import WHY, noted
        raise BridgeError(f"{label!r} (id {pid}): {(noted(plugin,pid) or {}).get('value_why',WHY)} Nothing was sent.",outcome="not_submitted")
    if pid in getattr(table,"duplicates",()):
        raise BridgeError("Duplicate parameter ID on the current controller.",outcome="not_submitted")
    return dict(parameter_id=pid,title=label)


def _known(value):
    import re
    if isinstance(value,str) and re.fullmatch("[a-fA-F0-9]{32}",value) and value!="0"*32:
        return value.upper()
    return None


def check_class(plugin, packet):
    """Compare only observations of this named instance. Older insert reads can lack the field."""
    expected=_expected.get()
    if expected is None:
        return
    ref,number,label,cid=expected
    if plugin!=ref:
        raise _miss("The named plug-in changed during lookup.")
    info=packet.get("instrument_read")
    ids={v for raw in (cid, packet.get("class_id"),packet.get("plugin_class_id"),
                       packet.get("instrument_class_id"), info.get("class_id") if isinstance(info,dict) else None)
         if (v:=_known(raw))}
    if len(ids)>1:
        exc=_miss("The named plug-in class changed during lookup.")
        exc.controller_class_conflict=True
        raise exc
    if ids and not cid:
        _expected.set((ref,number,label,ids.pop()))


def verify(plugin, pid, title, packet):
    expected=_expected.get()
    if expected is None:
        return
    check_class(plugin,packet)
    _,number,label,_=expected
    if number is not None and (pid!=number or (label is not None and title!=label)):
        raise _miss("The named plug-in or automation parameter changed during lookup.")


def _moved_insert(direct):
    """An existing same-instance redirect. No inventory searches or name guesses."""
    from .. import facade as F
    requested=direct[0]
    current=F._PLUGIN_ID_ALIAS.get(requested,requested)
    if current==requested:
        return requested,None
    dest=F._PLUGIN_ID_RE.fullmatch(current) if isinstance(current,str) else None
    prior=_known((F._PLUGIN_REGISTRY.get(requested) or {}).get("class_id"))
    cid=_known((F._PLUGIN_REGISTRY.get(current) or {}).get("class_id")) if dest else None
    if (not dest or dest["kind"]!="insert"
            or direct["ch"].rpartition(".")[0]!=dest["ch"].rpartition(".")[0]
            or F._identity.instance_conflict(direct["node"],direct["ctrl"],dest["node"],dest["ctrl"],
                                             old_class=prior,new_class=cid)):
        raise _miss("The moved insert no longer matches this instance.")
    return current,cid or prior


def read_moved_insert(session,parsed,parameter_id,read):
    """Keep the existing 16 reader, including the native controller and lane checks."""
    from ..facade import _PLUGIN_ID_RE
    requested=parsed[0]
    current,cid=_moved_insert(parsed)
    if current==requested:
        return read(session,parsed,parameter_id),requested
    if _expected.get() is not None:
        # A second move after a title lookup must not redirect that earlier binding.
        check_class(current,{})
    session.turn.plugin_id=current
    token=_expected.set((current,None,None,cid)) if _expected.get() is None else None
    try:
        lane=read(session,_PLUGIN_ID_RE.fullmatch(current),parameter_id)
        _confirm_move(requested,current)
    finally:
        if token is not None:
            _expected.reset(token)
    return {**lane,"plugin_id_refreshed":{"from":requested,"to":current,"reason":"same insert moved"}},current


def _confirm_move(requested,current):
    from ..facade import _PLUGIN_ID_ALIAS
    if _PLUGIN_ID_ALIAS.get(requested)!=current:
        raise _miss("The insert moved or its ID was reissued during lookup.")


def install(studio):
    from .. import facade16 as H
    def wrap(fn,automation):
        @wraps(fn)
        def named(self,*args,**kw):
            from ..facade import _PLUGIN_ID_RE, _parameter_ref
            if automation and (args[0] if args else kw.get("target"))!="plugin_parameter":
                return fn(self,*args,**kw)
            plugin=kw.get("plugin_id") if automation or not args else args[0]
            if not isinstance(plugin,str) or not plugin:
                return fn(self,*args,**kw)
            pid=_parameter_ref(kw.get("parameter_id")) if automation else None
            direct=_PLUGIN_ID_RE.fullmatch(plugin)
            if direct and not isinstance(pid,str):
                return fn(self,*args,**kw)
            pin=getattr(getattr(self,"mailbox",None),"host_pin",None)
            caps=getattr(pin,"session_caps",lambda:None)()
            if getattr(caps,"major",None)==15:
                return fn(self,*args,**kw)
            only=H._census16(self)
            if only is None:
                return fn(self,*args,**kw)
            note={}; cid=label=None
            moved_from=None
            if direct and direct["kind"]=="insert":
                # A title lookup runs before routed16 follows the moved insert.
                # Use that same verified alias, never a text or slot-name guess.
                current,cid=_moved_insert(direct)
                if current!=plugin:
                    moved_from=plugin
                    plugin=kw["plugin_id"]=current
                    note["plugin_id_refreshed"]={"from":moved_from,"to":plugin,"reason":"same insert moved"}
            if not direct:
                from . import batch_scope
                with batch_scope.fresh_reads():
                    slot=H._with_session(self,only,"plugins_read_slots",lambda s:_instance(s,plugin))
                current,cid=slot["id"],slot.get("class_id")
                note["plugin_id_resolved"]={"requested":plugin,"used":current,"reason":"current Cubase 16 slot"}
                plugin=current
                if not automation and args:
                    args=(plugin,*args[1:])
                else:
                    kw["plugin_id"]=plugin
            token=_expected.set((plugin,None,None,_known(cid)))
            try:
                if isinstance(pid,str):
                    row=H._with_session(self,only,"plugin_parameters_read",lambda s:_title(s,plugin,pid))
                    if moved_from is not None:
                        _confirm_move(moved_from,plugin)
                    note["parameter_names_resolved"]=[dict(row,name=pid)]
                    pid,label=row["parameter_id"],row["title"]
                if automation and type(pid) is int:
                    kw["parameter_id"]=pid
                    _expected.set((plugin,pid,label,_expected.get()[3]))
                result=fn(self,*args,**kw)
            finally:
                _expected.reset(token)
            return {**note,**result} if isinstance(result,dict) else result
        return named
    for method in ("automation_read","automation_edit","plugin_parameters_read","plugin_parameters_set"):
        existing = getattr(studio,method,None)
        if callable(existing) and not getattr(existing,"_host16_named",False):
            reader = wrap(existing,method.startswith("automation_"))
            reader._host16_named = True
            setattr(studio,method,reader)
