"""One Cubase 16 Part, existing Note Expression leaves, one native batch."""
from __future__ import annotations

from ..adapters import note_expression_ops as NE
from . import batch_scope, host16_contract as C, host16_outcomes as O, host16_reads as R
from .host16_context import _bound
from .host16_ladder import Ladder
from .host16_part_tools import expression_summary
from .mailbox import BridgeError
from .transaction import TAKE_NOTE, take_applied

OP = "apply_16_note_expression_values"
COLLECTION = "apply_16_note_expression_collection"
INITIALIZE = "apply_16_note_expression_initialize"
FIELDS = "apply_16_note_expression_fields"


def available(only, name, args, kwargs):
    # lane_tools() passes the status but no bound operation set.
    supported = only.enabled or R.enabled_operations(only.status)
    return OP in supported or COLLECTION in supported or INITIALIZE in supported or FIELDS in supported


def _target(session, only, part):
    if R.scoped_id(part):
        # Already unambiguous. The Part read and native write both bind the
        # supplied ID. No arrangement or sibling track inventory is needed.
        project = R.observe_project(session, only)
        ref = part.removeprefix(project.id + ".")
        if ref == part or not R._HEX.fullmatch(ref):
            raise BridgeError("This Part ID is stale or belongs to another project. Use a current Part ID.",
                              outcome="not_submitted")
        return project, ref
    return R._target(session, only, part, "part", edit=True)[:2]


def _specs(edits):
    if not edits:
        raise ValueError("Use edits with at least one existing Note Expression point.")
    from ..facade import AgentNoteExpressionEditInput
    result = []
    for item in edits:
        if isinstance(item, dict):
            item = AgentNoteExpressionEditInput.model_validate(item)
        result.append(item)
    if any(x.position is not None for x in result):
        return FIELDS,result
    return OP,[NE.NoteExpressionValueEditSpec(x.note_id,x.point_id,x.parameter_id,x.normalized) for x in result]


def _observed(reply, changed):
    """Match returned observations by event ID, never by position or request order."""
    rows = reply.get("values")
    if not isinstance(rows, list) or len(rows) != len(changed):
        return None
    observed = {}
    wants = {r.point_id:r for r in changed}
    for value in rows:
        if not isinstance(value, dict):
            return None
        point = value.get("event_id")
        row = wants.get(point) if isinstance(point, str) else None
        measured = value.get("normalized_value")
        if (not row or point in observed or value.get("note_id") != row.note_id
                or type(value.get("parameter_id")) is not int or value["parameter_id"] != row.parameter_id
                or value.get("stream_id",row.stream_id) != row.stream_id
                or not R._num(measured) or not 0 <= measured <= 1 or NE._norm_hex(measured) != row.after_bits):
            return None
        observed[point] = dict(input_index=row.input_index, note_id=row.note_id, point_id=point,
                               event_id=point, parameter_id=row.parameter_id, stream_id=row.stream_id,
                               normalized_value=measured)
    return [observed[r.point_id] for r in changed]


def _result(project, ref, base, changed, reply):
    if not isinstance(reply, dict):
        reply = {}
    rid = reply.get("id")
    known = (type(rid) is int and rid > 0 and _bound(project,reply)
             and reply.get("operation",base["native_path"]) == base["native_path"] and reply.get("part_ref",ref) == ref
             and str(reply.get("project_root",project.root)).lower().removeprefix("0x") == project.root)
    if (known and reply.get("ok") is False and not O.uncertain(reply) and not C.executed(reply)
            and reply.get("submitted") is False and reply.get("nothing_reached_the_history",True) is True):
        return dict(base, status="refused", outcome="not_submitted", submitted=False, changed_count=0,
                    request_id=str(rid), error=reply.get("error") or "No Note Expression values submitted.")
    take = take_applied(reply)
    count = len(changed)
    if base["native_path"] == FIELDS:
        from .host16_expression_fields import observed
        proof = "expression_before_after_match_except_fields"
        rows = observed(reply,changed)
        if rows is None:
            return O.unknown(reply,**base)
        count = sum(r["changed"] for r in rows)
        measured = dict(fields=rows,unchanged_count=base["requested_count"]-count)
        if not count:
            # Equal project positions are known only after the stream time conversion.
            if (known and reply.get("part_ref")==ref and reply.get("ok") is True
                    and reply.get("already_at_target") is True and reply.get("submitted") is False
                    and reply.get("project_touched") is False and reply.get("nothing_reached_the_history") is True
                    and type(reply.get("changed_count")) is int and reply["changed_count"]==0
                    and reply.get(proof,True) is True and not C.executed(reply) and not O.uncertain(reply)
                    and not any(reply.get(k) for k in ("history_ownership","one_host_undo_step","history_entry_is_ours",
                                                       "restored_before_state","fold_entry_registered"))):
                return dict(base,status="no_change",submitted=False,changed_count=0,undo_steps=0,
                            already_at_target=True,request_id=str(rid),**measured)
            return O.unknown(reply,**base)
        if reply.get("already_at_target") is True:
            return O.unknown(reply,**base)
    elif base["native_path"] != OP:
        from .host16_expression_collection import observed
        proof = "expression_before_after_match_except_collection"
        measured = observed(reply,changed)
    else:
        proof = "expression_before_after_match_except_values"
        values = _observed(reply,changed)
        measured = None if values is None else {"values":values}
    if (not known or reply.get("ok") is not True or reply.get("part_ref") != ref
            or reply.get("submitted") is not True or reply.get("effect_verified") is not True
            or reply.get(proof) is not True
            or type(reply.get("changed_count")) is not int or reply["changed_count"] != count
            or measured is None or O.uncertain(reply) or reply.get("rolled_back") or reply.get("restored_before_state")
            or reply.get("executed") is False
            or (isinstance(reply.get("expression_commands"),dict) and
                reply["expression_commands"].get("matched") is False)
            or reply.get("project_touched") is False or reply.get("nothing_reached_the_history") is True and not take
            or not take and not all(reply.get(k) is True for k in
                    ("one_host_undo_step","history_ownership","history_entry_is_ours"))):
        return O.unknown(reply, **base)
    out = dict(base, status="applied", request_id=str(rid), submitted=True, effect_verified=True,
               changed_count=count, **{proof:True}, **measured)
    if take:
        out.update(recording_take=True, undo_bracket=reply["undo_bracket"], verified_by=reply["verified_by"],
                   receipt_kept=False, note=TAKE_NOTE)
    else:
        out.update(undo_steps=1, one_host_undo_step=True, history_ownership=True, history_entry_is_ours=True)
    return out


def _normalize_curves452(curves, kwargs, action):
    if action not in ("initialize", "upsert", "add_points", "add_parameter"):
        raise ValueError(f"curves is not supported with action={action!r}.")
    if kwargs.get("points") or kwargs.get("delete_point_ids") or kwargs.get("edits") or kwargs.get("parameter_id") is not None:
        raise ValueError("Pass curves alone (without top-level parameter_id, points, delete_point_ids, or edits).")
    if not isinstance(curves, list) or not curves:
        raise ValueError("curves must be a non-empty list of {parameter_id, points} entries.")
    from ..facade import AgentNoteExpressionCurveInput, AgentNoteExpressionPointInput
    from ..musical_notation import parse_musical_position
    normalized = []
    seen = set()
    for item in curves:
        c = AgentNoteExpressionCurveInput.model_validate(item) if isinstance(item, dict) else item
        pid = c.parameter_id
        if type(pid) is not int or not 0 <= pid <= 0xffffffff:
            raise ValueError(f"Invalid native parameter_id in curves: {pid!r}.")
        if pid in seen:
            raise ValueError(f"Duplicate parameter_id={pid} in curves.")
        seen.add(pid)
        pts = []
        for p in c.points:
            if p.parameter_id is not None and p.parameter_id != pid:
                raise ValueError(f"Point parameter_id={p.parameter_id} conflicts with curve parameter_id={pid}.")
            # Pre-validate all musical positions before any curve writes to Cubase.
            parse_musical_position(p.position)
            pts.append(AgentNoteExpressionPointInput(parameter_id=pid, position=p.position, normalized=p.normalized))
        normalized.append((pid, pts))
    return normalized


def route(name, studio, only, args, kwargs):
    action = args[0] if args else kwargs.get("action")
    if action not in ("initialize", "add_parameter", "add_points", "delete_points", "edit_points", "upsert"):
        raise ValueError(f"Unsupported Note Expression action: {action!r}.")
    curves_raw = kwargs.get("curves")
    parsed_curves = None
    if curves_raw is not None:
        parsed_curves = _normalize_curves452(curves_raw, kwargs, action)
        note_id = kwargs.get("note_id")
        if not isinstance(note_id, str) or not NE._HANDLE.fullmatch(note_id):
            raise ValueError("Supply a note_id from the target Part.")
        # Check capability before reading host state
        if COLLECTION not in only.enabled and INITIALIZE not in only.enabled:
            raise BridgeError(f"This Cubase 16 bridge does not offer {action} for Note Expression. "
                              "Use Cubase's Note Expression Editor. Nothing was submitted.", outcome="not_submitted")
        with studio.mailbox.session() as session, batch_scope.fresh_reads():
            project, ref = _target(session, only, kwargs.get("part"))
            frame = R.read_parts(session, [ref], only, ":details=1:expression_points=1")
            entry, rows, origin = R._part_entry(frame, ref, only)
            if not _bound(project, frame) or not _bound(project, entry):
                raise BridgeError("The active project changed at the Part read. No Note Expression values submitted.",
                                  outcome="not_submitted")
            census = expression_summary(project, ref, entry, rows, origin)
            if not census["complete"]:
                raise BridgeError(census.get("incomplete_reason") or "Incomplete Note Expression point list.",
                                  outcome="not_submitted")
            row = next((n for n in census["notes"] if n["note_id"] == note_id), None)
            if row is None:
                raise BridgeError("This note_id does not belong to the target Part.", outcome="not_submitted")
            note_is_empty = row.get("point_count") == 0
        pinned_part_id = census["part_id"]
        if note_is_empty:
            flat_points = [pt for _, pts in parsed_curves for pt in pts]
            sub_kw = {**kwargs, "part": pinned_part_id, "curves": None, "parameter_id": None, "points": flat_points}
            res = route(name, studio, only, ("initialize",), sub_kw)
            if isinstance(res, dict) and action != "initialize":
                res.setdefault("requested_action", action)
            return res
        if action == "initialize":
            raise BridgeError("Note Expression points already exist. Use action='upsert', 'add_parameter', or 'add_points'.",
                              outcome="not_submitted")
        curve_results = []
        applied_pids = []
        all_added = []
        total_undo = 0
        any_recording_take = False
        last_part_id = pinned_part_id
        last_project_id = project.id
        for idx, (pid, pts) in enumerate(parsed_curves):
            sub_kw = {**kwargs, "part": pinned_part_id, "curves": None, "parameter_id": pid, "points": pts}
            try:
                res = route(name, studio, only, ("add_points",), sub_kw)
            except (BridgeError, ValueError) as exc:
                if idx == 0 and (isinstance(exc, ValueError) or exc.outcome == "not_submitted"):
                    raise
                rem = [p for p, _ in parsed_curves[idx + 1:]]
                is_unk = isinstance(exc, BridgeError) and exc.outcome == "unknown"
                fail_out = {
                    "status": "incomplete",
                    "outcome": "unknown" if is_unk else "partial",
                    "action": action,
                    "project_id": last_project_id,
                    "part_id": last_part_id,
                    "note_id": note_id,
                    "applied_parameter_ids": applied_pids,
                    "stopped_at_parameter_id": pid,
                    "remaining_parameter_ids": rem,
                    "added_count": len(all_added),
                    "added": all_added,
                    "curve_results": curve_results,
                    "error": str(exc),
                    "do_not_replay": True,
                    "automatic_retry_allowed": False,
                }
                if is_unk:
                    fail_out["result_unknown"] = True
                if isinstance(exc, BridgeError) and exc.request_id is not None:
                    fail_out["request_id"] = str(exc.request_id)
                return fail_out
            curve_results.append(res)
            if isinstance(res, dict) and res.get("status") == "applied" and not res.get("result_unknown"):
                applied_pids.append(pid)
                all_added.extend(res.get("added") or [])
                if res.get("recording_take"):
                    any_recording_take = True
                else:
                    total_undo += int(res.get("undo_steps") or 0)
                last_part_id = res.get("part_id") or last_part_id
                last_project_id = res.get("project_id") or last_project_id
                continue
            rem = [p for p, _ in parsed_curves[idx + 1:]]
            is_unk = isinstance(res, dict) and bool(res.get("result_unknown"))
            fail_out = {
                "status": "incomplete" if applied_pids else (res.get("status") if isinstance(res, dict) else "incomplete"),
                "action": action,
                "project_id": last_project_id,
                "part_id": last_part_id,
                "note_id": note_id,
                "applied_parameter_ids": applied_pids,
                "stopped_at_parameter_id": pid,
                "remaining_parameter_ids": rem,
                "added_count": len(all_added),
                "added": all_added,
                "curve_results": curve_results,
                "error": (res.get("error") if isinstance(res, dict) else None) or f"Failed applying parameter_id={pid}.",
                "do_not_replay": bool(applied_pids or (isinstance(res, dict) and res.get("do_not_replay"))),
                "automatic_retry_allowed": False,
            }
            if is_unk:
                fail_out.update(result_unknown=True, outcome="unknown")
            elif applied_pids:
                fail_out["outcome"] = "partial"
            if isinstance(res, dict) and res.get("request_id") is not None:
                fail_out["request_id"] = str(res["request_id"])
            return fail_out
        done_out = {
            "status": "applied",
            "action": action,
            "project_id": last_project_id,
            "part_id": last_part_id,
            "note_id": note_id,
            "parameter_ids": applied_pids,
            "added_count": len(all_added),
            "added": all_added,
            "curve_results": curve_results,
            "submitted": True,
            "effect_verified": True,
        }
        if any_recording_take:
            done_out.update(recording_take=True, receipt_kept=False, note=TAKE_NOTE)
        else:
            done_out["undo_steps"] = total_undo
        return done_out
    if action == "upsert":
        action = "add_points"
    if action == "edit_points":
        op,specs = _specs(kwargs.get("edits"))
    else:
        op = INITIALIZE if action=="initialize" else COLLECTION
    # With just one writer available, the local note's actual storage
    # decides whether that writer suffices. Do not send a second probe.
    can_add = (action in ("initialize","add_parameter","add_points") and kwargs.get("points") and not kwargs.get("delete_point_ids")
               and (COLLECTION in only.enabled or INITIALIZE in only.enabled))
    if op not in only.enabled and not can_add:
        raise BridgeError(f"This Cubase 16 bridge does not offer {action} for Note Expression. "
                          "Use Cubase's Note Expression Editor. Nothing was submitted.", outcome="not_submitted")
    checkpoint = kwargs.get("checkpoint")
    with studio.mailbox.session() as session, batch_scope.fresh_reads():
        project, ref = _target(session,only,kwargs.get("part"))
        frame = R.read_parts(session,[ref],only,":details=1:expression_points=1")
        entry,rows,origin = R._part_entry(frame,ref,only)
        if not _bound(project,frame) or not _bound(project,entry):
            raise BridgeError("The active project changed at the Part read. No Note Expression values submitted.",
                              outcome="not_submitted")
        census = expression_summary(project,ref,entry,rows,origin)
        if not census["complete"]:
            raise BridgeError(census.get("incomplete_reason") or "Incomplete Note Expression point list.",
                              outcome="not_submitted")
        if op == FIELDS:
            from .host16_expression_fields import plan as fields
            try:
                changed = fields(session,project,only,census,specs)
            except BridgeError as exc:
                raise BridgeError(str(exc),outcome="not_submitted") from exc
            base = dict(project_id=project.id,part_id=census["part_id"],native_path=op,
                        action="edit_points",requested_count=len(specs))
            payload = ";".join(row.wire() for row in changed)
            wire = f"{op}:part={ref}:expected_root={project.root}:fields={payload}"
        elif op != OP:
            from .host16_expression_collection import plan as collect
            try:
                payload, changed = collect(session,project,only,census,kwargs,action)
            except BridgeError as exc:
                raise BridgeError(str(exc),outcome="not_submitted") from exc
            op = INITIALIZE if changed.stream_id is None else COLLECTION
            if op not in only.enabled or (op==INITIALIZE and COLLECTION not in only.enabled):
                needed = "initializing this note with its points" if op==INITIALIZE else "editing its attached stream"
                raise BridgeError(f"This Cubase 16 bridge does not offer {needed}. Nothing was submitted.",
                                  outcome="not_submitted")
            applied_action = ("initialize" if op==INITIALIZE else
                              "add_parameter" if changed.new_parameter else "edit_collection")
            base = dict(project_id=project.id, part_id=census["part_id"], native_path=op,
                        action=applied_action, requested_count=len(changed), note_id=changed.note_id)
            if op == INITIALIZE or changed.empty_stream:
                base["parameter_ids"] = list(dict.fromkeys(p for _,p,_ in changed.add))
                base["storage_before"] = "uninitialized" if op==INITIALIZE else "empty_stream"
            if op != INITIALIZE:
                base["stream_id"] = changed.stream_id
                if len(base.get("parameter_ids",[])) <= 1:
                    base["parameter_id"] = changed.parameter_id
            if (op==INITIALIZE or changed.empty_stream or changed.new_parameter) and applied_action!=action:
                base["requested_action"] = action
            if changed.top_level_override:
                base["parameter_note"] = ("The top-level parameter_id selects this stream. "
                                          "Per-point parameter_id is used only for initialize.")
            prefix = f"part={ref}:expected_root={project.root}:"
            wire = f"{op}:{prefix}note={changed.note_id}" if op==INITIALIZE else f"{op}:{prefix}{payload}"
        else:
            try:
                plan = NE._plan_note_expression_values(census,specs)
            except BridgeError as exc:
                raise BridgeError(str(exc),outcome="not_submitted") from exc
            changed = [r for r in plan if r.before_bits != r.after_bits]
            base = dict(project_id=project.id, part_id=census["part_id"], action="edit_values", native_path=OP,
                        requested_count=len(plan), unchanged_count=len(plan)-len(changed))
            if not changed:
                return dict(base,status="no_change",submitted=False,changed_count=0,undo_steps=0,values=[])
            payload = ";".join(f"{r.note_id},{r.point_id},{r.parameter_id},{r.before_bits},{r.after_bits}" for r in changed)
            wire = f"{OP}:part={ref}:expected_root={project.root}:values={payload}"
        ladder = Ladder(session, only, project)
        ladder.stand_ready(op)
        if op != INITIALIZE:
            try:
                reply = ladder.send(wire,writes=True,checkpoint=checkpoint,allow_raise=False)
            except BridgeError as exc:
                if exc.outcome != "unknown":
                    raise
                return O.unknown({"id":exc.request_id,"error":str(exc)},**base)
            return _result(project,ref,base,changed,reply)
        from . import transaction as txn
        from .host16_expression_first import create
        outer = txn.current()
        # Both operations share W4. No second level read, project census or grant.
        with txn.deferral(label="Note Expression") as scope:
            result = create(ladder,wire,prefix,payload,ref,base,changed,checkpoint)
    # Public tools and batches already own their scope. For direct Studio calls
    # reuse the identical fold after releasing the original mailbox session.
    if outer is None and result.get("status")=="applied":
        fold = studio.fold_scope_history(scope) if len(scope.entries)>=2 else None
        return txn.history_report(result,fold,scope)
    return result
