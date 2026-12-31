"""Cubase 16 track chord following. One scoped native setter per distinct existing track."""
from __future__ import annotations

from . import host16_followers as H, host16_outcomes as O, host16_versions as V
from .batch_result import batch_status
from .host16_context import _bound
from .host16_contract import executed
from .mailbox import BridgeError, ModalDialogUp
from .prewrite_refusals import PreWriteRefusal

OP = "set_track_chord_follower"


def _choice(key, value, labels):
    if type(value) is int and 0 <= value < len(labels):
        return value
    if isinstance(value, str):
        name = "_".join(value.casefold().replace("&", " and ").replace("-", " ").split())
        if name in labels:
            return labels.index(name)
        if value.strip() in tuple(map(str, range(len(labels)))):
            return int(value)
    raise ValueError(f"set_follow {key} must be 0..{len(labels)-1} or one of {', '.join(labels)}.")


def _accept(s, ref, item, reply, mode, voice):
    """Return whether a later, different track may be sent. Never repeat a setter."""
    p = s.project
    if not isinstance(reply, dict):
        reply = {"error":"Missing chord follow receipt."}
    if reply.get("id") is not None:
        item["request_id"] = str(reply["id"])
    bound = (_bound(p,reply) and reply.get("expected_pid")==p.pid and reply.get("active_root")==p.root
             and reply.get("operation")==OP and reply.get("track_ref")==ref
             and reply.get("track_kind")==item["track_kind"] and reply.get("same_project_verified", True) is True)
    result = H._classify(reply.get("chord_follower")) if bound else None
    if result is not None:
        item.update(result)
    if bound:
        if H._classify(reply.get("before")) is not None:
            item["before"] = reply["before"]
        if type(reply.get("restarted")) is bool:
            item["restarted"] = reply["restarted"]
    if (reply.get("ok") is False and reply.get("submitted") is False and not executed(reply)
            and not O.uncertain(reply) and not reply.get("restarted") and not reply.get("writes_performed")):
        error = reply.get("error") or "Chord following was not submitted for this track."
        item.update(status="refused", outcome="not_submitted", submitted=False, error=error)
        # An item-specific refusal does not invalidate the other targets of this request.
        return (bound and reply.get("reply_complete",True) is True
                and not reply.get("session_changed") and not reply.get("active_project_changed")
                and error not in ("unknown_operation","not_available_on_build","host_busy","project_changed"))
    no_change = reply.get("already_at_target") is True
    submitted = reply.get("submitted")
    if (reply.get("ok") is True and result and not O.uncertain(reply)
            and not reply.get("host_fault") and not reply.get("active_project_changed")
            and reply.get("reply_complete",True) is True
            and type(reply.get("id")) is int and reply["id"]>0
            and (submitted is True and not no_change or submitted is False and no_change
                 and not any(reply.get(k) for k in ("restarted","setter_called","setter_calls","writes_performed")))):
        # Mode determines relevance. Keep the exact stored values even when the individual
        # voice is dormant. An uninitialized parameter is still distinct from explicit off.
        mode_match = item["stored_mode"] == mode or (mode==0 and item["state"]=="off")
        stored = item["stored_voice"]
        voice_match = None if voice is None or stored is None else stored==voice
        match = mode_match and (mode!=6 or voice is None or voice_match is True)
        item.update(submitted=submitted, already_at_target=no_change, follow_setting_matched=match,
                    requested_values_matched=mode_match and (voice is None or voice_match))
        if voice is None:
            old_voice = item.get("before",{}).get("voice")
            item["voice_preserved"] = stored==old_voice if stored is not None and old_voice is not None else None
        else:
            item.update(voice_observed=stored is not None, voice_value_matched=voice_match)
            if match and voice_match is not True:
                item["voice_note"] = ("This mode does not use the individual voice. "
                                      + ("No voice was exposed." if stored is None else "The stored voice differs."))
        if match:
            item["status"] = "no_change" if no_change else "applied"
            if submitted:
                s.turn.mutated = True
            return True
        if submitted:
            s.turn.mutated = True
            item.update(status="incomplete",outcome="not_observed",automatic_retry_allowed=False,
                        error="Cubase returned a different follow setting. See stored_mode and stored_voice.")
            if mode and item["state"]=="off" and item["track_kind"]=="midi":
                item["note"]="An empty MIDI track can remain off. This call did not check for notes."
            return True
    item.update(status="incomplete", outcome="unknown", do_not_replay=True,
                error=reply.get("error") or "The native chord following change was not confirmed.")
    if type(submitted) is bool:
        item["submitted"] = submitted
    s.turn.hold(OP,reply)
    return False


def write(studio, s, *, mode, voice=None, track=None, tracks=None, scope=None, project_id=None, checkpoint=None):
    mode = _choice("mode", mode, H.MODES)
    voice = None if voice is None else _choice("voice", voice, H.VOICES)
    p,scope,refs,items,pending = H._resolve(studio,s,OP,track,tracks,scope,project_id,checkpoint)
    for item in items:
        if item["state"]=="not_applicable":
            item["error"] = f"{item['native_class']} has no chord follower in this track directory."
        if "error" in item:
            item.update(status="refused", outcome="not_submitted", submitted=False)
    suffix = f":mode={mode}" + ("" if voice is None else f":voice={voice}")
    if pending:
        s.turn.check_write()
        s.ladder.ensure(12)
    proceed, busy = True, {}
    for ref,wire,item in pending:
        if not proceed:
            item.update(status="not_run", submitted=False, error="Stopped after a previous track.")
            continue
        s.turn.check_write()
        try:
            reply = s.real.call(wire+suffix, writes=True, checkpoint=checkpoint, defer=False)
        except PreWriteRefusal as exc:
            reply = exc.reply
        except (BridgeError, ModalDialogUp) as exc:
            if exc.outcome=="not_submitted" and not exc.pending_batch:
                item.update(status="refused", outcome="not_submitted", submitted=False, error=str(exc))
                if exc.request_id is not None:
                    item["request_id"] = str(exc.request_id)
                if isinstance(exc, ModalDialogUp):
                    busy = dict(busy=True, reason="modal_dialog_open", dialogs=exc.names, error=str(exc),
                                request_id=str(exc.request_id), request_outcome="not_submitted")
                proceed = False
                continue
            reply = dict(id=exc.request_id, error=str(exc), result_unknown=True)
        proceed = _accept(s,ref,item,reply,mode,voice)
    out = batch_status(items, action="set_follow", project_id=p.id, scope=scope,
                       track_ids=V._ids(p,refs), read_only=False, mode=mode, voice=voice, **busy)
    out["tracks"] = out.pop("results")
    if out["applied"] or s.turn.uncertain_write is not None:
        out["follow_history_note"] = (
            "Cubase can change existing MIDI notes. Undo can restore the notes without resetting the track setting.")
    if len(items)==1 and "request_id" in items[0]:
        out["request_id"] = items[0]["request_id"]
    if out["status"] in ("incomplete","refused"):
        out.setdefault("error",next(row["error"] for row in items if row.get("error")))
        if any(i.get("submitted") is True for i in items):
            out.update(status="incomplete",outcome="partially_applied" if out["applied"] else "not_confirmed",
                       submitted=True,automatic_retry_allowed=False)
        elif s.turn.uncertain_write is None:
            out.update(outcome="not_submitted", submitted=False)
        if busy:
            out["deferred_by_user_activity"] = not out["applied"]
    return out
