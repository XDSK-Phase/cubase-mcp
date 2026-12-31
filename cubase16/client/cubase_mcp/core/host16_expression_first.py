"""Attach one real empty stream, then submit its prevalidated points once."""
from __future__ import annotations

from asyncio import CancelledError
from dataclasses import replace

from ..adapters import note_expression_ops as NE
from . import cooperation as coop, host16_contract as C, host16_outcomes as O, transaction as txn
from .host16_context import _bound
from .host16_expression_collection import empty_payload
from .host16_expression_values import COLLECTION, INITIALIZE, _result
from .mailbox import BridgeError, ModalDialogUp
from .prewrite_refusals import PreWriteRefusal


def _created(project, ref, plan, reply):
    provider, stream = reply.get("provider_id"), reply.get("stream_id")
    # Missing diagnostic fields on an older writer are fine. A contradictory
    # observation or failed queue is not evidence of a real new provider.
    commands=reply.get("expression_commands")
    if (reply.get("executed") is False or
            ("changed_count" in reply and
             (type(reply["changed_count"]) is not int or reply["changed_count"] != 1)) or
            provider in (ref,project.root) or stream in (ref,project.root) or
            isinstance(commands,dict) and (commands.get("observation_only") is True or
                 commands.get("matched") is False or commands.get("queued") is False)):
        return False
    if (not all(isinstance(v,str) and NE._HANDLE.fullmatch(v) and v not in plan.prior
                for v in (provider,stream)) or provider == stream):
        return False
    return (type(reply.get("id")) is int and reply["id"] > 0 and _bound(project,reply)
            and reply.get("operation",INITIALIZE)==INITIALIZE and reply.get("part_ref")==ref
            and str(reply.get("project_root",project.root)).lower().removeprefix("0x")==project.root
            and reply.get("note_id")==plan.note_id
            and all(reply.get(k) is True for k in ("ok","submitted","project_touched","effect_verified",
                      "stream_empty","expression_before_after_match_except_collection"))
            and not O.uncertain(reply) and not reply.get("rolled_back") and not reply.get("restored_before_state")
            and (txn.take_applied(reply) or
                 (reply.get("nothing_reached_the_history") is not True and all(reply.get(k) is True
                  for k in ("one_host_undo_step","history_ownership","history_entry_is_ours")))))


def create(ladder, wire, prefix, payload, ref, base, changed, checkpoint):
    project = ladder.project
    try:
        first = ladder.send(wire,writes=True,checkpoint=checkpoint,allow_raise=False)
    except BridgeError as exc:
        if exc.outcome != "unknown":
            raise
        txn.handoff()
        return O.unknown({"id":exc.request_id,"error":str(exc)},**base,failed_stage="initialize")
    if not isinstance(first,dict):
        first = {}
    if not _created(project,ref,changed,first):
        if first.get("ok") is False and not C.executed(first) and not O.uncertain(first):
            outcome = _result(project,ref,base,changed,first)
            if outcome["status"] == "refused":
                return dict(outcome,failed_stage="initialize")
        txn.handoff()
        return O.unknown(first,**base,failed_stage="initialize")

    sid, provider = first["stream_id"], first["provider_id"]
    init_id, first_take = str(first["id"]), txn.take_applied(first)
    mark = dict(storage_created=True,storage_request_id=init_id,provider_id=provider,
                stream_id=sid,storage_was_empty=True,points_native_path=COLLECTION)
    turn = coop.current()

    def interrupted(why, rid=None, *, unknown=False, native=None, busy=False):
        txn.handoff()
        ids = [init_id] if rid is None or str(rid)==init_id else [init_id,str(rid)]
        state = "Point submission is unconfirmed" if unknown else "Points were not submitted"
        out = dict(base, **mark, status="incomplete" if unknown else "partial",
                   request_id=ids[-1],request_ids=ids,failed_stage="add_points",
                   outcome="partially_applied",failed_outcome="unknown" if unknown else "not_submitted",
                   written=True,submitted=True,project_touched=True,changed_count=None if unknown else 0,
                   result_unknown=unknown,do_not_replay=True,automatic_retry_allowed=False,
                   undo_steps=None if unknown else int(not first_take),
                   error=f"Cubase created the expression stream. {state}. {why} Inspect this note before continuing.")
        if first_take:
            out.update(recording_take=True,recording_undo=txn.TAKE_NOTE)
        if native is not None:
            out["native_reply"] = native
        if busy:
            out["busy"] = True
        return out

    timing = first.get("timing")
    if ((turn is not None and turn.busy) or first.get("pending_receipt") or first.get("receipt_pending")
            or first.get("gesture_active") or (isinstance(timing,dict) and timing.get("gesture_active"))):
        return interrupted("The session was handed back after stream creation.",busy=True)

    # No second project/part read. The collection operation checks owner, stream and emptiness again.
    target = replace(changed,stream_id=sid,empty_stream=True,prior=changed.prior | {sid,provider})
    rows = empty_payload(changed.note_id,sid,changed.parameter_id,payload)
    paused = False

    def before_publish(*args, **kwargs):
        nonlocal paused
        try:
            return checkpoint(*args,**kwargs)
        except (Exception,CancelledError):
            paused = True
            raise

    try:
        second = ladder.send(f"{COLLECTION}:{prefix}{rows}",writes=True,
                             checkpoint=before_publish if checkpoint is not None else None,allow_raise=False)
    except (Exception,CancelledError) as exc:
        rid = getattr(exc,"request_id",None)
        if isinstance(exc,ModalDialogUp):
            if turn is not None:
                turn.modal_handoff()
            return dict(interrupted(str(exc),rid,busy=True),reason="modal_dialog_open")
        if isinstance(exc,PreWriteRefusal):
            raw = exc.reply if isinstance(exc.reply,dict) else {}
            return interrupted(f"{exc.code}. {exc.hint}",rid,native=raw,unknown=C.executed(raw) or O.uncertain(raw))
        clean = paused or (isinstance(exc,BridgeError) and exc.outcome=="not_submitted")
        return interrupted(str(exc) or "Interrupted.",rid,unknown=not clean,busy=paused)
    if not isinstance(second,dict):
        second = {}
    if (second.get("id")==first["id"] or second.get("provider_id",provider)!=provider
            or second.get("pending_receipt") or second.get("receipt_pending")):
        return interrupted("The second receipt was not confirmed.",second.get("id"),unknown=True,native=second)
    points = _result(project,ref,dict(base,native_path=COLLECTION,stream_id=sid),target,second)
    if points["status"] != "applied":
        return interrupted(points["error"],points.get("request_id"),unknown=points["status"]!="refused",native=second)
    if second.get("stream_id")!=sid and not all(item.get("stream_id")==sid for item in second["added"]):
        return interrupted("Cubase did not report which stream received all first points.",
                           second.get("id"),unknown=True,native=second)
    # Report each commit until the regular Studio / MCP scope tells us whether Cubase folded them.
    points.pop("one_host_undo_step",None)
    points.update(mark,native_path=INITIALIZE,project_touched=True,stream_ids=[sid],
                  request_ids=[init_id,points["request_id"]],native_submit_count=2,
                  undo_steps=int(not first_take)+int(not txn.take_applied(second)))
    if first_take:
        points.update(recording_take=True,recording_undo=txn.TAKE_NOTE)
    return points
