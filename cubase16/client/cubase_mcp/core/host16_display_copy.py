"""Formatter for explicit edits and detailed point reads, never for catalog browsing or audio.
Read one bound VST3 state, evaluate only in a short-lived copy and keep Cubase's
ordinary write, expected-value check and post-write read as the authority.
"""
from __future__ import annotations
import base64
from contextlib import contextmanager
from dataclasses import replace
import json
import math
import os
from pathlib import Path
import queue
import struct
import subprocess
import sys
import tempfile
import threading

from . import param_intent as PI
from .mailbox import BridgeError

class Unavailable(ValueError):
    pass

def _normal(x):
    return type(x) in (int,float) and 0 <= x <= 1

def _wire(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]

def _module(cid):
    # The client only ever opens the class of the current live slot, from
    # Cubase's own scan. A caller cannot provide a DLL or a worker command.
    from .plugins import _catalog_index
    _, classes, paths, blocked, _ = _catalog_index(None)
    modules = classes.get(cid, {})
    if cid in blocked or len(modules) != 1 or next(iter(modules)) in paths:
        raise Unavailable("No unique active module for this VST3 class in the Cubase scan.")
    variants = next(iter(modules.values()))
    files = {Path(v[0]) for v in variants}
    if len(files) != 1:
        raise Unavailable("The scanned module path is ambiguous.")
    path = files.pop()
    if not path.is_absolute() or path.drive.startswith("\\") or path.suffix.lower() != ".vst3":
        raise Unavailable("No local VST3 file for this class.")
    return str(path)

def _snapshot(session, plugin_id, ids):
    from . import host16_presets as P
    if ".insert." not in plugin_id and ".instrument." not in plugin_id:
        raise Unavailable("This slot is not a separate VST3 module.")
    status = getattr(getattr(session, "only", None), "status", None)
    if not isinstance(status, dict) or not P.enabled(session.only, P.SNAPSHOT):
        raise Unavailable("No instance state reader on this connection.")
    flags = (status.get("read_chain") or {}).get("plugin_features") or {}
    if ".instrument." in plugin_id and flags.get("instrument_display_copy_v1") is True:
        snap = P._display_copy(session,plugin_id)
        chunks = P.files.validate_snapshot(snap, requested=False, display_copy=True)
    else:
        snap = P._read(session, P.SNAPSHOT, plugin_id, payload=True)
        chunks = P.files.validate_snapshot(snap, requested=True)
    cid = snap["class_id"].upper()
    if not chunks.get("Comp"):
        raise Unavailable("The live instance did not supply a stable component snapshot.")
    return dict(module=_module(cid), class_id=cid, ids=list(ids),
                component=base64.b64encode(chunks["Comp"]).decode("ascii"),
                controller=base64.b64encode(chunks.get("Cont") or b"").decode("ascii"))

@contextmanager
def _worker():
    # One-way lifetime: an EOF or an unknown reply retires this copy. A
    # worker failure never asks the host to retry, move a knob or press a key.
    if sys.platform != "win32" or not sys.executable:
        raise Unavailable("An isolated Windows VST3 host is not available.")
    path = Path(__file__).with_name("vst3_display_worker.py").resolve(strict=True)
    env = {k:v for k,v in os.environ.items()
           if k.upper() in {"SYSTEMROOT","WINDIR","PATHEXT","PROGRAMDATA","COMSPEC",
                            "USERPROFILE","ALLUSERSPROFILE","APPDATA","LOCALAPPDATA","COMMONPROGRAMFILES",
                            "COMMONPROGRAMFILES(X86)","COMMONPROGRAMW6432","PROGRAMFILES",
                            "PROGRAMFILES(X86)","PROGRAMW6432","PUBLIC","SYSTEMDRIVE","HOMEDRIVE",
                            "HOMEPATH","PROCESSOR_ARCHITECTURE","NUMBER_OF_PROCESSORS","USERNAME"}}
    with tempfile.TemporaryDirectory(prefix="MCP-knob-", ignore_cleanup_errors=True) as wd:
        env.update(TEMP=wd, TMP=wd, PATH=str(Path(os.environ["SYSTEMROOT"])/"System32"),
                   OPENBLAS_NUM_THREADS="1", OMP_NUM_THREADS="1")
        with subprocess.Popen([sys.executable, "-I", "-B", "-X","utf8", str(path)], cwd=wd,
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=env,
                creationflags=subprocess.CREATE_NO_WINDOW | subprocess.IDLE_PRIORITY_CLASS) as child:
            # Move pipe I/O off the caller so a plug-in hung before reading a
            # large state cannot block even the first write. No DAW timeout.
            requests, responses = queue.Queue(), queue.Queue()
            def exchange():
                try:
                    while (message := requests.get()) is not None:
                        child.stdin.write(message)
                        child.stdin.flush()
                        line = child.stdout.readline()
                        if not line:
                            break
                        responses.put(line)
                except (OSError, ValueError):
                    pass
                finally:
                    responses.put(None)
                    try:
                        child.stdin.close()
                    except OSError:
                        pass
            t=threading.Thread(target=exchange, name="vst3-copy-io", daemon=True)
            t.start()
            done=False
            def ask(data):
                nonlocal done
                if done:
                    raise Unavailable("The isolated copy has ended.")
                done=True
                requests.put(json.dumps(data,ensure_ascii=True,allow_nan=False,separators=(",",":")).encode()+b"\n")
                try:
                    line=responses.get(timeout=45)
                except queue.Empty as e:
                    raise Unavailable("The isolated VST3 copy stopped responding.") from e
                if not line:
                    raise Unavailable("The isolated VST3 copy exited without a reply.")
                value=json.loads(line)
                if not isinstance(value,dict) or value.get("ok") is not True or not isinstance(value.get("rows"),list):
                    raise Unavailable("The isolated copy did not supply a usable controller reply.")
                done=False
                return value
            try:
                yield ask
            finally:
                requests.put(None)
                try:
                    child.wait(timeout=1 if done else 5)
                except subprocess.TimeoutExpired:
                    # Only the throwaway worker created above, never Cubase.
                    child.terminate()
                    child.wait()
                t.join(2)

def _matches(live, clone, *, kontakt=False):
    if not isinstance(clone, dict):
        return False
    for key in ("id","step_count","title","unit_id","units"):
        if live.get(key) is not None and clone.get(key)!=live[key]:
            return False
    a,b=live.get("normalized"),clone.get("normalized")
    if not (_normal(a) and _normal(b)):
        return False
    if _wire(a)!=_wire(b) and abs(a-b)>1e-7:
        # On a Kontakt snapshot change its host automation position can still
        # belong to the previous sound. Only match a bound instrument with a
        # complete, identical nonempty display and identical parameter metadata.
        if (not kontakt or not (live.get("display") or "").strip()
                or any(live.get(key) is None for key in ("id","title","unit_id","step_count","units"))):
            return False
    return not live.get("display") or str(live["display"]).strip()==str(clone.get("display","")).strip()

class Samples:
    """Wire precision, mapping keyed by stimulus, limited to this request."""
    def __init__(self,ask,pid,steps):
        self.ask,self.pid,self.steps=ask,pid,steps
        self.cache={}

    def __call__(self,values):
        coords=[_wire(x) for x in values]
        fresh=list(dict.fromkeys(x for x in coords if x not in self.cache))
        for i in range(0,len(fresh),256):
            group=fresh[i:i+256]
            reply=self.ask({"id":self.pid,"values":group})
            rows=reply["rows"]
            if reply.get("id")!=self.pid or reply.get("restored") is not True or len(rows)!=len(group):
                raise Unavailable("The offline controller did not confirm this sample sequence.")
            for x,row in zip(group,rows):
                if not isinstance(row,dict) or row.get("requested_normalized")!=x:
                    raise Unavailable("The offline controller returned mismatched coordinates.")
                y,d=row.get("normalized"),row.get("display")
                if not _normal(y) or not isinstance(d,str):
                    raise Unavailable("The offline controller did not report the achieved value.")
                if self.steps and math.floor(x*self.steps+.5) != math.floor(y*self.steps+.5):
                    raise Unavailable("The offline controller selected a different step.")
                # For a quantising controller the requested coordinate still
                # produces this actual text. Keep the observed value alongside
                # the stimulus, never report it as Cubase's resulting value.
                self.cache[x]=(y,d if d.strip() and row.get("display_result")==0 else "")
        return [(x,self.cache[x][1]) for x in coords if self.cache[x][1]]

    def steady(self,plan):
        # Some controllers snap or remap the input. Keep only a stable wire
        # coordinate for this text, including each automation point. No DAW probe.
        x=_wire(plan.normalized)
        if x not in self.cache:
            self([x])
        y,label=self.cache[x]
        if not label:
            return _unresolved("The selected setting had no reproducible display.")
        y=_wire(y)
        if y!=x:
            self([y])
            z,text=self.cache[y]
            if _wire(z)!=y or text!=label:
                return _unresolved("The plug-in did not hold the requested setting in the copy.")
        return replace(plan,normalized=y,via="isolated_vst3_display")

    def labels(self):
        got = self([k/self.steps for k in range(self.steps+1)])
        if len(got)!=self.steps+1 or len({d for _,d in got})<2:
            return []  # response was complete and restored, labels are unusable only for this ID
        return [d for _,d in got]

def _shown(row):
    return PI.with_units(row.get("display"),row.get("units"))

def _plans(sample,row,items,automation):
    text=_shown(row)
    units=row.get("units")
    # Keep the SDK's existing compact-enumeration path. Some controllers
    # advertise INT_MAX steps for fine scales. Search those by value on the
    # same sparse grid as continuous knobs, never allocate the entire table.
    labels=sample.labels() if 0 < sample.steps <= 4096 else None
    if labels==[]:
        return {k:_unresolved("The plug-in did not distinguish its step labels in the copy.") for k in items}
    results={}
    unresolved={}
    for key,it in items.items():
        it=PI.bind_shorthand(it,row,labels)
        if automation and it.mode!="display":
            raise ValueError(f"An absolute display or option is needed for {key!r}.")
        target=PI.target_of(it,None if automation else text,units)
        if isinstance(target,PI.Refusal):
            results[key]=target
        elif labels:
            results[key]=PI.resolve_stepped(it,labels,row["normalized"],target,text,units)
        else:
            unresolved[key]=(it,target)
    if unresolved:
        results.update(PI.resolve_points(unresolved,sample,units,text))
    return results

def _unresolved(why):
    return PI.Refusal("formatter_current_only: "+why+" Use a known normalized value (0..1) or read the current display.")

def _kontakt_coordinate(sample, plan, live, clone, intent):
    # A snapshot can leave the host coordinate at zero while Kontakt and
    # the detached controller both display On. Sending that zero for Off
    # would be elided as unchanged. Only use another position when the
    # detached controller demonstrates *exactly* the same requested label.
    # No exploratory value is ever sent to Cubase.
    if (not isinstance(plan,PI.Plan) or sample.steps or plan.nearest_ok
            or plan.expect[0]=="normalized"):
        return plan
    old,actual=live.get("normalized"),clone.get("normalized")
    if not (_normal(old) and _normal(actual)) or abs(old-plan.normalized)>=1e-7 or abs(old-actual)<1e-7:
        return plan
    observed=sample.cache.get(_wire(plan.normalized), (None, ""))[1].strip()
    if not observed or observed==str(live.get("display") or "").strip():
        return plan
    if PI.verify(plan,PI.with_units(observed,live.get("units")),plan.normalized,intent).get("status")!="exact":
        return plan
    # One adjacent sample on either side in the private formatter. Do
    # not move a discrete step, change an explicit coordinate, or accept
    # a position whose quantized value falls back onto the stale one.
    values=[x for d in (1/4096,-1/4096) if 0<=(x:=_wire(plan.normalized+d))<=1]
    for x,shown in sample(values):
        if shown.strip()!=observed or abs(old-x)<1e-7:
            continue
        candidate=sample.steady(replace(plan,normalized=x))
        if isinstance(candidate,PI.Plan) and abs(old-candidate.normalized)>=1e-7:
            return candidate
    return plan


def _resolve(session,plugin_id,rows,requests,automation=False):
    # One bounded snapshot and one private plug-in instance per request. No
    # cache lives across edits; some displays depend on other knobs or presets.
    result={}
    try:
        message=_snapshot(session,plugin_id,requests)
        with _worker() as ask:
            first=ask(message)
            if first.get("class_id")!=message["class_id"]:
                raise Unavailable("The offline processor class did not match the bound slot.")
            clones={x["id"]:x for x in first["rows"]}
            if set(clones)!=set(requests) or len(first["rows"])!=len(requests):
                raise Unavailable("The copy could not identify the requested parameter IDs.")
            for pid,items in requests.items():
                row=rows[pid]
                from ..kontakt_loader import KONTAKT_CLASS_ID
                is_kontakt=message["class_id"]==KONTAKT_CLASS_ID and ".instrument." in plugin_id
                if not _matches(row,clones[pid],kontakt=is_kontakt):
                    result[pid]={k:_unresolved("The live and offline controller did not match.") for k in items}
                    continue
                sample=Samples(ask,pid,int(row.get("step_count") or 0))
                matching_row=dict(row,normalized=clones[pid]["normalized"]) if is_kontakt else row
                plans=_plans(sample,matching_row,items,automation)
                for key,plan in plans.items():
                    if isinstance(plan,PI.Plan):
                        plans[key]=sample.steady(plan)
                        if is_kontakt and not automation:
                            plans[key]=_kontakt_coordinate(sample,plans[key],row,clones[pid],items[key])
                        if automation and isinstance(plans[key], PI.Plan):
                            point = plans[key]
                            plans[key] = replace(point, display=sample.cache.get(point.normalized, (None, None))[1])
                    elif plan.reason=="formatter_current_only":
                        plans[key]=_unresolved("The offline instance did not supply distinct labels.")
                result[pid]=plans
    except (ValueError, OSError, KeyError, TypeError, subprocess.SubprocessError, BridgeError) as exc:
        # Snapshot is a pure read. Uncertain writes can only occur later, in
        # Cubase's existing writer. Never re-issue a failed/unknown write.
        why=str(exc) if isinstance(exc,Unavailable) else "No matching independent formatter for this instance."
        for pid,items in requests.items():
            if pid not in result:
                result[pid]={key:_unresolved(why) for key in items}
    return result

def resolve_parameters(session,plugin_id,rows,intents):
    result=_resolve(session,plugin_id,rows,{p:{p:it} for p,it in intents.items()})
    return {p:b[p] for p,b in result.items()}

def resolve_points(session,plugin_id,pid,row,names, *, observe=None):
    plans=_resolve(session,plugin_id,{pid:row},{pid:{k:PI.parse_shorthand(str(k)) for k in names}},True)[pid]
    out={}
    for k,plan in plans.items():
        if isinstance(plan,PI.Refusal) or plan.nearest_ok:
            reason=plan.reason if isinstance(plan,PI.Refusal) else f"closest display {plan.display!r}"
            raise ValueError(f"Automation point value {k!r}: {reason}")
        out[k]=plan.normalized
    if observe:
        observe(plans)
    return out

def annotate_points297(session, plugin_id, pid, page):
    """On explicit detail only, label the visible page from one private instance.
    Never copy the current knob or requested text onto other points. Never change
    the host lane, its revision, or even the normalized values in the response.
    """
    if (page.get("point_display_status") != "current_only" or
            page.get("plugin_owner_confirmed") is False or not isinstance(plugin_id,str)
            or page.get("plugin_id") != plugin_id or type(pid) is not int or page.get("parameter_id") != pid
            or page.get("value_unit")!="SDK_normalized" or not isinstance(page.get("points"),list)):
        return
    from .automation_views import visible_points
    from .mailbox import ModalDialogUp
    meta = page.get("current_controller_value")
    if not isinstance(meta,dict) or not _normal(meta.get("normalized")) or any(
            k not in meta for k in ("title","units","step_count","unit_id")):
        return
    rows=[p for p in visible_points(page) if _normal(p.get("normalized"))
          and "stored_value_out_of_range" not in p and not (p.get("display") or "").strip()]
    if not rows:
        return
    result=[]
    try:
        message=_snapshot(session,plugin_id,[pid])
        with _worker() as ask:
            first=ask(message)
            clones=first["rows"]
            from ..kontakt_loader import KONTAKT_CLASS_ID
            kontakt=message["class_id"]==KONTAKT_CLASS_ID and ".instrument." in plugin_id
            if (first.get("class_id")!=message["class_id"] or len(clones)!=1
                    or not _matches(dict(meta,id=pid),clones[0],kontakt=kontakt)):
                raise Unavailable("Current controller and isolated VST3 state differ.")
            samples=Samples(ask,pid,meta["step_count"])
            samples(list(dict.fromkeys(p["normalized"] for p in rows)))
            for p in rows:
                v=p["normalized"]
                x=_wire(v)
                y,display=samples.cache[x]
                # A copy may acknowledge the sample but keep its original knob.
                # Only label a continuous coordinate actually reached, or a step
                # already verified by Samples. Preserve the native lane either way.
                if not display or (not meta["step_count"] and abs(y-x)>1e-7):
                    continue
                item={"display":display,"display_source":"isolated_vst3_controller"}
                if y!=v:
                    item["formatted_normalized"]=y
                if meta["step_count"]:
                    item["option"]=display
                result.append((p,item))
    except ModalDialogUp:
        page["point_display_note"]="Previously read points retained. A dialog appeared before the optional display snapshot and was left untouched."
        return
    except (ValueError, OSError, KeyError, TypeError, AttributeError, IndexError, subprocess.SubprocessError, BridgeError):
        page["point_display_note"]="This instance could not be formatted independently. The stored values are unchanged."
        return
    for p,item in result:
        p.update(item)
    if result:
        page["point_display_status"]=("isolated_vst3" if len(result)==len(rows) else "partial")
        page["point_display_note"]="Formatted in a local copy of this instance. Other automation during playback can change the sound."
