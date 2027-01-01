"""Project discovery and availability for 16. Read evidence never authorizes a UI or save operation."""
from __future__ import annotations

from pathlib import PureWindowsPath
import re

from .mailbox import BridgeError
from . import host16_reads as R

PATH = "inspect_native_project_path"
TOPS = "inspect_project_history_tops"


def features(only):
    f = (only.status.get("read_chain") or {}).get("project_features")
    return f if isinstance(f,dict) else {}


def available(only, feature, operation):
    f = features(only)
    return f[feature] is True if feature in f else operation in only.enabled


def _refusal(message, reply=None):
    return BridgeError(f"Cubase 16: {message}. Nothing was submitted.", outcome="not_submitted",
                       request_id=(reply or {}).get("id"))


def expected_16(studio):
    # Use this server's bound process / requested profile. Never use another server's process-wide default.
    pin = studio._host_pin()
    if pin is None:
        return False
    caps = pin.session_caps()
    if caps is not None:
        return caps.major == 16
    wanted = getattr(studio.mailbox, "requested_host", None)
    if isinstance(wanted, str) and wanted:
        return wanted.split(".")[0] == "16"
    # An unbound auto-selection has not published a wire yet. Do not assume 15 if a 16 is present.
    from .host_identity import enumerate_hosts
    return any(str(getattr(h, "file_version", "")).split(".")[0] == "16" for h in enumerate_hosts())


def require_before_side_effects(studio, operation):
    """Avoid staging files, probing the UI or settling receipts before a 16 operation is actually served."""
    if not expected_16(studio):
        return
    from .batch_scope import fresh_reads
    with studio.mailbox.session() as session, fresh_reads():
        raw = session.call("status")
        if not isinstance(raw, dict) or raw.get("ok") is not True:
            raise _refusal("the selected host did not answer its status check")
        only = R.read_chain_only(raw)
        if only is None:
            # A full bridge can serve native operations directly (e.g. 15). Do not require read-chain flags.
            if isinstance(raw.get("diagnostic_operations"),list) or R.GATE in R.enabled_operations(raw):
                return
            raise _refusal("the selected bridge did not provide an operation table")
        if available(only, operation, operation):
            return only
        why = {
            "open_native_project": "open or create the project in Cubase, then call project_overview",
            "activate_native_project": "activate the intended open project in Cubase, then refresh project_overview",
            "ui_lane": "use Cubase to close the project or quit; no UI command was sent",
        }
        raise _refusal(f"not_available_on_build: {operation} is unavailable, {why.get(operation, 'check cubase_status')}")




def _switch_proof222(report, switched, target, expected):
    """Only include facts delivered with the one request. No new host read or replay."""
    if report.get("_unreceived222"):
        outcome=report.get("outcome")
        switched.update(outcome=outcome or "unknown", changed=False if outcome=="not_submitted" else None,
                        do_not_replay=True)
        return
    keys=("activation_called","native_returned","native_call_count","identity_effect_verified",
          "transition_pending","pending_receipt_count","pending_receipts","pending_inventory_overflow",
          "owner_return_allowed","pending_receipts_preserved","open_project_set_preserved",
          "target_project_root","expected_active_project_root","notification_returned",
          "notification_result","references_released","message_destroyed","held_reference_count",
          "cleanup_complete","activation_outcome","reason","reference_release_count",
          "references_acquired","final_registry_checked","project_context_lookups_confirmed",
          "project_context_references_unreleased","unconfirmed_acquisitions","host_calls_this_request",
          "window_focus_required","window_focus_requested","window_focus_observed")
    proof={k:report[k] for k in keys if k in report}
    before,after=report.get("before"),report.get("after")
    def active(view):
        if isinstance(view,dict) and view.get("available") is True:
            return view.get("active_project_root")
    def matches(value, wanted):
        # 15 native emitter uses unprefixed hex and "0" for a null root.
        if value is None and wanted is None:
            return True
        if not isinstance(value,str):
            return False
        try:
            return int(value,16)==(int(wanted,16) if wanted else 0)
        except ValueError:
            return False
    if active(before) is not None:
        proof["observed_before"]=active(before)
    if active(after) is not None:
        proof["observed_after"]=active(after)
    if proof:
        switched["activation"]=proof
    wrong_request=(("target_project_root" in report and not matches(report["target_project_root"],target)) or
                   ("expected_active_project_root" in report and not matches(report["expected_active_project_root"],expected)))
    count=report.get("native_call_count")
    called=report.get("activation_called")
    def agrees(view, wanted):
        return (isinstance(view,dict) and view.get("available") is True and
                "active_project_root" in view and matches(active(view),wanted))
    def pending_conflict():
        if "pending_receipt_count" not in report:
            return False
        n=report["pending_receipt_count"]
        items=report.get("pending_receipts")
        return type(n) is not int or n<0 or ("pending_receipts" in report and
                                               (not isinstance(items,list) or len(items)!=n))
    def cleanup_conflict():
        if report.get("cleanup_complete") is False or report.get("references_released") is False:
            return True
        for key in ("held_reference_count","unconfirmed_acquisitions","project_context_references_unreleased"):
            if key in report and (type(report[key]) is not int or report[key]!=0):
                return True
        if "references_acquired" in report and "reference_release_count" in report:
            n,r=report["references_acquired"],report["reference_release_count"]
            if type(n) is not int or type(r) is not int or n<0 or n!=r:
                return True
        # A same-project no-op has no message. Older senders may omit the field.
        return target!=expected and "message_destroyed" in report and report["message_destroyed"] is not True
    if switched["status"]=="incomplete":
        never=(called is False and ("native_call_count" not in report or (type(count) is int and count==0))
               and report.get("native_returned") is None and report.get("notification_returned") is not True
               and report.get("notification_result") is None and not wrong_request
               and (target==expected or report.get("identity_effect_verified") is not True))
        if never:
            switched.update(changed=False,outcome="not_submitted")
        else:
            # A returned false/late response can accompany a real transition.
            # Report the observed effect separately, never infer "unchanged".
            known=(not wrong_request and called is True and report.get("identity_effect_verified") is True
                   and ("before" not in report or agrees(before,expected)) and agrees(after,target)
                   and ("native_call_count" not in report or (type(count) is int and count==1)))
            switched.update(changed=target!=expected if known else None, outcome="unknown")
        switched["do_not_replay"]=True
    elif (wrong_request or pending_conflict() or cleanup_conflict() or
          ("changed" in report and report["changed"] is not (target!=expected)) or
          ("activation_outcome" in report and
           report["activation_outcome"]!=("applied" if target!=expected else "no_change")) or
          report.get("final_registry_checked") is False or
          ("before" in report and not agrees(before,expected)) or
          ("after" in report and not agrees(after,target)) or
          report.get("identity_effect_verified") is False or report.get("open_project_set_preserved") is False or
          report.get("transition_pending") is True or report.get("pending_receipts_preserved") is False or
          report.get("pending_inventory_overflow") is True or
          ("native_call_count" in report and (type(report["native_call_count"]) is not int or
             report["native_call_count"]!=int(target!=expected))) or
          ("activation_called" in report and report["activation_called"] is not (target!=expected)) or
          (target!=expected and
            (("native_returned" in report and report["native_returned"] is not True) or
             ("notification_returned" in report and report["notification_returned"] is not True) or
             ("notification_result" in report and (type(report["notification_result"]) is not int or
              report["notification_result"]!=1)))) or
          (target==expected and report.get("native_returned") is not None)):
        switched.update(status="incomplete",changed=None,outcome="unknown",do_not_replay=True,
                        error="Cubase returned conflicting activation evidence. Read cubase_status before editing.")


def switch_existing(studio, only, target_root, checkpoint, *, _close_port=None):
    """16 registry + 15 single-shot activation and result protocol. No UI or file-open fallback."""
    from types import SimpleNamespace
    from . import host16_lifecycle as life
    from .batch_scope import fresh_reads
    from .host import _bound_project, Project
    from .host_identity import no_adopt
    from ..adapters.track_ops import activate_project

    pid,thread=only.status.get("pid"),only.status.get("thread")
    if type(pid) is not int or pid<=0 or type(thread) is not int or thread<=0:
        raise _refusal("the active Cubase process was not identified")
    if not isinstance(target_root,str) or not target_root:
        raise ValueError("Provide exactly one of target_root (open project token) or open_path (absolute .cpr path).")
    by_path=target_root.lower().endswith(".cpr") or "\\" in target_root or "/" in target_root
    source=None
    from contextlib import nullcontext
    lane = studio.mailbox.session() if _close_port is None else nullcontext(_close_port.session)
    with no_adopt(), lane as session, fresh_reads():
        if by_path:
            # Do not resolve an old global pointer cache or open the file again.
            import ntpath
            path=ntpath.abspath(ntpath.expanduser(target_root))
            wire=f"inspect_project_windows:expected_pid={pid}:switch_path_hex={path.encode('utf-8').hex()}"
            reply=session.call(wire)
            try:
                seen=life.Snapshot.registry(pid,thread,reply)
                if (reply.get("switch_path_lookup_verified") is not True or
                        type(reply.get("switch_path_match_count")) is not int or reply["switch_path_match_count"]!=1):
                    raise _refusal("no unique open document could be verified at this path. "
                                   "Use its root from cubase_status.open_projects",reply)
                target=life._hex(reply.get("switch_path_root"))
            except life.Refusal as exc:
                raise _refusal(f"the open path could not be confirmed ({exc.why}). "
                               "Use its root from cubase_status.open_projects") from exc
            active,roots=seen.active,seen.roots
            source={"path":target_root,"root":target}
        else:
            try:
                target=life._target(SimpleNamespace(pid=pid,thread=thread),target_root)
            except life.Refusal as exc:
                raise _refusal(f"invalid project handle ({exc.why}). Use cubase_status.open_projects") from exc
            reply=session.call(R.ACTIVATION)
            if not (isinstance(reply,dict) and reply.get("ok") is True and reply.get("read_only") is True and
                    reply.get("source")=="project_registry_memory" and type(reply.get("pid")) is int and
                    reply["pid"]==pid and type(reply.get("thread")) is int and reply["thread"]==thread and
                    "active_project_root" in reply and isinstance(reply.get("open_projects"),list)):
                raise _refusal("the native registry could not be confirmed")
            def root(value):
                if not isinstance(value,str):
                    raise _refusal("unidentified project root",reply)
                try:
                    return life._hex(value.lower().removeprefix("0x"))
                except life.Refusal as exc:
                    raise _refusal("invalid project root",reply) from exc
            observed=reply["active_project_root"]
            active=None if observed in (None,"0","0x0") else root(observed)
            roots=set()
            for row in reply["open_projects"]:
                if not isinstance(row,dict):
                    raise _refusal("invalid project registry row",reply)
                key=root(row.get("project_root_token"))
                if key in roots or row.get("active") is not (key==active):
                    raise _refusal("the active project or registry membership is inconsistent",reply)
                roots.add(key)
            if active is not None and active not in roots:
                raise _refusal("the active project is outside the open registry",reply)
        if target not in roots:
            raise _refusal("the requested project is no longer open. Refresh cubase_status",reply)
        def project(key):
            return Project(pid,thread,key,only.build,frozenset(only.enabled))
        if _close_port is not None:
            original, previous = _close_port.reviewed.scope[:2]
            if by_path or active != previous or roots != set(original):
                raise life.Refusal("active_project_changed_before_activation")
            _bound_project(session,project(target))
        if active:
            _bound_project(session,project(active))
        elif _close_port is None and getattr(session,"expected_project_id",None) is not None:
            raise _refusal("the attached project is no longer active",reply)
        try:
            report={}
            if _close_port is not None:
                _close_port.activation_started = True
            switched=dict(activate_project(session,pid,target,active,checkpoint,_activation_report=report))
            _switch_proof222(report,switched,target,active)
            if _close_port is not None and switched.get("status") == "applied":
                # Keep the native proof as received. An explicit negative or unknown
                # regarding this request makes it unsafe to post the subsequent close.
                from .host16_outcomes import uncertain
                conflicts = {k: report[k] for k in ("executed", "submitted") if report.get(k) is False}
                if conflicts or uncertain(report):
                    conflicts.update({k: v for k, v in report.items() if uncertain({"ok":True, k:v})})
                    switched.update(status="incomplete", outcome="unknown", changed=None, do_not_replay=True,
                                    activation_conflicts=conflicts or {"partial_effect":True},
                                    error="Conflicting activation receipt. No close was sent.")
        finally:
            # Even a lost receipt may follow a completed activation. Never replay the request.
            studio._forget_project()
        if source:
            switched["target_root_from_path"]=source
        if switched.get("status") in ("applied","no_change"):
            if switched.get("changed") is not (target!=active):
                return {**switched,"status":"incomplete","outcome":"unknown","changed":None,
                        "error":"The activation result disagreed with the expected transition. "
                                "Read cubase_status before further edits.","do_not_replay":True}
            switched["project_id"]=project(target).id
            if _close_port is None and available(only,"project_path",PATH):
                try:
                    doc=document(session,project(target))
                    if doc.get("status")=="saved" and doc.get("path"):
                        switched["path"]=doc["path"]
                except BridgeError:
                    pass  # Same as 15. A missing path does not invalidate an independently verified activation.
        else:
            switched["do_not_replay"]=True
        return switched


def _read(session, project, op, *, device_terms313=False):
    from .batch_scope import fresh_reads
    with fresh_reads():
        # No promotion or fallback to a second project when a scoped observation is rejected.
        suffix313 = ":terms=1" if device_terms313 and op == "inspect_project_windows" else ""
        reply = session.call(f"{op}:{project.wire}{suffix313}")
    if not isinstance(reply, dict) or reply.get("ok") is not True:
        raise _refusal(f"{op} did not verify the active project ({(reply or {}).get('error') if isinstance(reply,dict) else 'no reply'})")
    fields = ("active_root", "project_root", "expected_root", "root")
    roots = [str(reply[key]).lower().removeprefix("0x") for key in fields if key in reply]
    if (reply.get("pid") != project.pid or reply.get("thread") != project.thread or not roots
            or any(value != project.root for value in roots)
            or reply.get("read_only") is not True or reply.get("project_touched") is True):
        raise _refusal(f"{op} host, project or read evidence changed", reply)
    return reply


def document(session, project):
    return _document(_read(session, project, PATH))


def _document(reply):
    state, path = reply.get("path_state"), reply.get("path")
    if (reply.get("native_path_verified") is not True or state not in ("saved","unsaved")
            or state == "unsaved" and path is not None
            or state == "saved" and not (isinstance(path,str) and path and PureWindowsPath(path).is_absolute())):
        return {"status":"unavailable_on_build", "path":None,
                "why":reply.get("why") or reply.get("unavailable_reason") or "native_project_path_unverified"}
    return {"status":state, "path":path}


def _window313(session, only, project, *, terms=False):
    # PID-only discovery skips the complete predicate. Use the existing read-only
    # registry request for this specific active root, never a close/prepare call.
    from . import host16_lifecycle as life
    if features(only).get("project_windows") is not True or life.OBSERVE not in only.enabled:
        return None, "unsupported"
    try:
        ask = terms and features(only).get("project_window_terms_v1") is True
        reply = _read(session, project, life.OBSERVE, device_terms313=ask)
        seen = life.Snapshot.registry(project.pid, project.thread, reply)
    except life.Refusal as exc:
        return None, exc.why
    except BridgeError as exc:
        # Do not submit a fallback while a request still has an unknown outcome.
        if getattr(exc, "pending_batch", False) or getattr(exc, "outcome", None) == "unknown":
            raise
        return None, "window_read_unavailable"
    if seen.active != project.root or reply.get("recovered_from_archive") or reply.get("result_unknown"):
        return None, "active_window_unverified"
    return reply, None


def _changed313(frame):
    reply, why = frame
    row = reply or {}
    changed = row.get("modified")
    reason = why or row.get("modified_reason")
    if type(changed) is not bool or reason:
        return {"modified": None, "modified_source": reason or "unavailable",
                "modified_reason": reason or "unavailable"}
    # Native emits no first changed term when all checked terms are clear.
    out = {"modified": changed, "modified_source": row.get("modified_source") or "inspect_project_windows"}
    for key in ("modified_devices", "modified_devices_more", "modified_note"):
        if row.get(key):
            out[key] = row[key]
    return out


def modified313(session, only, project):
    return _changed313(_window313(session, only, project, terms=True))


def overview_document313(session, only, project, *, include_history=False):
    frame = _window313(session, only, project, terms=include_history)
    reply = frame[0]
    doc = _document(reply) if reply else None
    if not doc or doc["status"] == "unavailable_on_build":
        # Keep the old path read if the window profile is unavailable. Never
        # splice a modification observation across two path snapshots.
        doc = document(session, project)
        if reply:
            frame = (None, "window_document_unverified")
    if doc["status"] in ("saved", "unsaved"):
        doc.update(path_state=doc["status"], status_basis="file_path")
    doc.update(_changed313(frame))
    if doc.get("modified") is None:
        doc["modified_hint"] = ("The path does not establish whether changes are pending. "
                                "project_history() can inspect additional terms on the active project.")
    return doc


def window_identity(session, only):
    """One registry observation. Never infer a path for a background project or a close permission."""
    from . import batch_scope, host16_lifecycle as life
    from .host import Project, _bound_project
    if features(only).get("project_windows") is not True or life.OBSERVE not in only.enabled:
        return None
    pid, thread = only.status.get("pid"), only.status.get("thread")
    if type(pid) is not int or pid <= 0 or type(thread) is not int or thread <= 0:
        raise _refusal("project window identity is unavailable")
    with batch_scope.fresh_reads():
        reply = session.call(f"{life.OBSERVE}:expected_pid={pid}")
    try:
        seen = life.Snapshot.registry(pid, thread, reply)
    except life.Refusal as exc:
        r = reply if isinstance(reply,dict) else {}
        raise _refusal(f"{life.OBSERVE} failed ({r.get('error') or exc.why})", r) from exc
    project = None
    hub = None
    if seen.active:
        active = Project(pid, thread, seen.active, only.build, frozenset(only.enabled))
        active = _bound_project(session, active)
        R._batch_identity(batch_scope.current(), active)
        project = {"id":active.id, "name":None, "build_id":only.build, "document":_document(reply)}
    else:
        scope = batch_scope.current()
        if getattr(session, "expected_project_id", None) is not None or getattr(scope, "resume_project_id", None):
            raise _refusal("the attached project is no longer active", reply)
        if seen.path is not None or reply.get("path_state") != "no_active_project":
            raise _refusal("inconsistent inactive project path", reply)
        if not seen.roots:
            try:
                seen.empty()
            except life.Refusal:
                pass  # An empty registry alone does not confirm the Hub.
            else:
                if (reply.get("ui_idle") is True and not reply.get("busy_reason") and
                        type(reply.get("visible_windows")) is int and reply["visible_windows"] > 0 and
                        reply.get("disabled_windows") == 0 and reply.get("untyped_windows") == 0):
                    hub = True
    # This PID-only read does not acquire transport or history. Null is not a stopped or saved state.
    open_ids = [f"{pid}.{thread}.{r}" for r in seen.roots]
    active_id = project["id"] if project else None
    out = {"project": project, "project_id": active_id, "host": only.label,
           "project_open": bool(seen.roots), "open_project_count": len(seen.roots),
           "at_hub": False if seen.roots else hub,
           "project_windows": {"source": life.OBSERVE, "read_only": True, "scope_epoch": seen.epoch,
             "project_count": len(seen.roots), "open_project_ids": open_ids,
             "active_project_id": active_id,
             "window_snapshot_verified": reply.get("window_snapshot_verified") is True,
             "window_issue": reply.get("window_issue"), "ui_idle": reply.get("ui_idle"),
             "busy_reason": reply.get("busy_reason")}}
    if project is None and open_ids:
        out["hint"] = ("Open project(s) remain inactive. Call project_switch(target_root=...) "
                       "with one of project_windows.open_project_ids before editing.")
    return out


def status_handles(raw,activation,out):
    """Expose project_overview-compatible handles from the same registry sample, without attaching or writing."""
    pid,thread=raw.get("pid"),raw.get("thread")
    if (any(type(x) is not int or x<=0 for x in (pid,thread)) or not isinstance(activation,dict)
        or activation.get("ok") is not True or activation.get("read_only") is not True
        or activation.get("source")!="project_registry_memory" or activation.get("pid")!=pid
        or activation.get("thread")!=thread or not isinstance(activation.get("open_projects"),list)):
        return
    rows=out.get("open_projects")
    origin=activation["open_projects"]
    if not isinstance(rows,list) or len(origin)!=len(rows):
        return
    norm=lambda r: r.lower().removeprefix("0x") if isinstance(r,str) else ""
    root=norm(activation.get("active_project_root"))
    ids=[]
    for raw_row,row in zip(origin,rows):
        key=norm(row.get("root"))
        if (not re.fullmatch("[1-9a-f][0-9a-f]{0,15}",key) or key in ids
            or not isinstance(raw_row,dict) or norm(raw_row.get("project_root_token"))!=key
            or raw_row.get("active") is not (key==root) or row.get("active") is not (key==root)):
            return
        ids.append(key)
    if (root in ids) is not out.get("active_project") or (root not in ("","0") and root not in ids):
        return
    for row,key in zip(rows,ids):
        row["project_id"]=f"{pid}.{thread}.{key}"
        if key==root:
            out["project_id"]=row["project_id"]


def status_document(session, raw, activation, out):
    from .host import Project
    only = R.read_chain_only(raw)
    if only is None or not available(only,"project_path",PATH) or not isinstance(activation,dict):
        return
    root = str(activation.get("active_project_root") or "").lower().removeprefix("0x")
    if (activation.get("ok") is not True or not re.fullmatch("[1-9a-f][0-9a-f]{0,15}",root)
            or type(raw.get("pid")) is not int or type(raw.get("thread")) is not int
            or activation.get("pid") != raw["pid"] or activation.get("thread") != raw["thread"]):
        return
    doc = document(session, Project(raw["pid"],raw["thread"],root))
    out["document_status"], out["document_path"] = doc["status"], doc["path"]
    out["document_status_basis"] = "file_path"
    out["document_has_path"] = bool(doc["path"]) if doc["status"] in ("saved","unsaved") else None
    out["modified"] = None
    out["modified_hint"] = "Path only. Check project_overview().project.document.modified or project_history().modified. Null means unknown."
    for row in out.get("open_projects") or ():
        if row.get("active") and row.get("project_id") == out.get("project_id") and row.get("project_id"):
            row["path"] = doc["path"]
            row["name"] = PureWindowsPath(doc["path"]).stem if doc.get("path") else None
    if doc.get("why"):
        out["document_why"] = doc["why"]


def _owner202(value):
    if type(value) not in (str, int):
        return None
    if isinstance(value, int):
        return str(value) if 0 < value < 1 << 64 else None
    return value if re.fullmatch(r"[1-9][0-9]{0,19}", value) and int(value) < 1 << 64 else None


def _top202(entry, label, registered=None, owner=None, use=None):
    from .history_entries import describe_top
    # On 16 an omitted owner is unknown. Never attribute a recycled address
    # from a journal row, other session or a matching display label.
    owner = _owner202(owner) if registered is True else None
    top = describe_top(None, {"undo_entry": entry, "undo_registered": owner is not None,
                              "undo_label": label if isinstance(label, str) and label else None,
                              "undo_owner_request_id": owner}, "undo")
    # W1/W2 snapshots may carry only a label. An omitted or unverified
    # owner is not an explicit negative for a current, identified head.
    if not top["registered"] and (registered is not False or not top["entry"]):
        top["registered"] = None
        top["registration_observed"] = False
    if top["registered"] and use in ("registered", "consumed", "dedicated"):
        top["registration"] = use
    return top


def _heads202(out, reply):
    for side, state in (("undo", 1), ("redo", 2)):
        valid = reply.get(side+"_state") == state and reply["inhibited_or_active_group"] is False
        registered = reply.get(side+"_registered") if valid else None
        top = _top202(reply[side+"_entry"], reply.get(side+"_label"), registered,
                      reply.get(side+"_owner_request_id"), reply.get(side+"_registration"))
        out[side+"_top"] = top
        out.setdefault(side+"_available", bool(top["entry"]))
        if top["registered"]:
            out[side+"_registered"] = True
            out[side+"_owner_request_id"] = top["owner_request_id"]
            if "registration" in top:
                out[side+"_registration"] = top["registration"]
    return dict(out, step_label=out["undo_top"]["step_label"], step_was_ours=out["undo_top"]["is_ours"])


def _frame202(out, frame):
    # The W1 history and W2 before/after packets carry labels even on older hosts.
    if not isinstance(frame, dict):
        return out
    for side, field in (("undo", "top"), ("redo", "redo_top")):
        row = frame.get(field)
        if not isinstance(row, dict):
            continue
        label = row.get("label") if (row.get("label_read") is not False and
                                    row.get("label_truncated") is not True) else None
        out[side+"_top"] = _top202(None, label)
    return out


def _movement202(result, reply, action, original):
    # Passive description of one command. A delayed count delta does not identify
    # the entry, and cannot turn a hand edit into a step registered by the bridge.
    if result.get("status") != "applied":
        return result
    raw = reply.get("before") or {}
    snapshot = raw.get("history") if isinstance(raw, dict) else None
    same = not (isinstance(snapshot, dict) and isinstance(original, dict)
                and snapshot.get("history_token") is not None and original.get("history_token") is not None
                and snapshot["history_token"] != original["history_token"])
    command = reply.get("command")
    matches = command is None or (isinstance(command, dict) and command.get("category") == "Edit"
                                 and command.get("name") == action.title())
    observed = (matches and reply.get("executed") is True and reply.get("effect_observed") is True
                and reply.get("observed_after_the_reply") is not True and same)
    past = result.get("before") or {}
    now = result.get("after") or {}
    if same and matches and isinstance(snapshot, dict):
        _frame202(past, snapshot)
    step = past.get(action+"_top") or {}
    raw_owned = reply.get("step_was_ours")
    if observed and type(raw_owned) is bool:
        result["native_step_was_ours"] = raw_owned
    if observed and type(reply.get("mixconsole_history_moved")) is bool:
        result["mixconsole_history_moved"] = reply["mixconsole_history_moved"]
    if observed:
        item = _top202(reply.get("step_entry"), step.get("step_label"), True,
                       reply.get("step_owner_request_id"), reply.get("step_registration"))
        if raw_owned is True:
            item["is_ours"] = True
        past[action+"_top"] = item
        # step_entry is emitted only after native confirmMove compared both
        # nodes, entries and labels. A label match alone never identifies a step.
        # The prior registration mode cannot confer undo eligibility on another side.
        other = ("redo" if action == "undo" else "undo")+"_top"
        if other in now and item["entry"] and now[other].get("step_label") == item["step_label"]:
            now[other] = {k:v for k,v in item.items() if k != "registration"}
    else:
        item = _top202(None, None)
    result.update(step_entry=item["entry"], step_label=item["step_label"],
                  step_was_ours=item["is_ours"], owner_request_id=item.get("owner_request_id"),
                  step_called=reply.get("executed"), via="execute_16_command")
    return result


def history(session, project):
    reply = _read(session, project, TOPS)
    flags = ("undo_available","redo_available","inhibited_or_active_group")
    for side in ("undo","redo"):
        value, state = reply.get(side+"_entry"), reply.get(side+"_state")
        if (not isinstance(value,str) or re.fullmatch(r"[0-9a-fA-F]{1,16}", value) is None
                or type(state) is not int or state not in (-1,0,1,2)
                or (int(value,16) == 0) != (state == -1)):
            raise _refusal("history head identity is incomplete",reply)
    if type(reply.get(flags[2])) is not bool or any(k in reply and type(reply[k]) is not bool for k in flags):
        raise _refusal("history observation is incomplete",reply)
    out = {"project_id":project.id, "source":TOPS,
           **{k:reply[k] for k in (*flags, "undo_entry","redo_entry","undo_state","redo_state") if k in reply}}
    return _heads202(out, reply)
