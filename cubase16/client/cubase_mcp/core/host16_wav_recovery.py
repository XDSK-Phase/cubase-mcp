"""Inspect the native WAV ledger via the existing audio-receipt read.

No control is inferred from a filename or a geometry token. Only an explicitly
selected control may raise the native rung and it is sent at most once.
"""
from __future__ import annotations

from . import host16_audio_edit as A, host16_audio_recovery as R, host16_outcomes as O
from .mailbox import BridgeError

FIELD = "wav_import_observation"
SPEC = A.EDITS[A.IMPORT]
FLAGS = ("submitted", "effect_verified", "undo_attempted", "pool_attachment_attempted",
         "pool_clip_confirmed", "pool_clip_created", "project_audio_copy_created", "pool_read_recorded", "attach_recorded",
         "scope_current", "live_frame_compared", "automatic_replay")


def _ref(v):
    return isinstance(v, str) and A._HANDLE.fullmatch(v) is not None


def observation(session, reply):
    """None means an earlier bridge. Neither busy nor a malformed report means empty."""
    if FIELD not in reply:
        return None
    data = reply[FIELD]
    R._require(type(data) is dict and type(data.get("version")) is int and data["version"] == 1
               and "pending" in data, "Unrecognized WAV receipt observation.")
    state, p = data.get("state"), data["pending"]
    if state == "empty" and p is None:
        return data
    R._require(state == "pending" and type(p) is dict, "The WAV receipt ledger is busy or inconsistent.")
    R._require(reply.get("pending_receipt") is None and reply.get("ok") is True and not reply.get("error")
               and type(reply.get("host_calls_this_request")) is int and reply["host_calls_this_request"] == 0,
               "Conflicting native audio-event and WAV receipt evidence.")
    rid, epoch = p.get("receipt_id"), p.get("scope_epoch")
    R._require(p.get("operation") == A.IMPORT and p.get("request_id_member") == "receipt_id"
               and type(p.get("pid")) is int and p["pid"] == session.project.pid
               and type(rid) is int and 0 < rid < 1 << 64 and "request_id" not in p
               and type(epoch) is str and 1 <= len(epoch) <= 20 and epoch.isascii() and epoch.isdecimal()
               and str(int(epoch)) == epoch and int(epoch) < 1 << 64
               and all(_ref(p.get(k)) for k in ("project_root", "history_ref", "track_ref"))
               and all(k in p and (p[k] is None or _ref(p[k])) for k in ("event_ref", "owned_entry"))
               and all(type(p.get(k)) is bool for k in FLAGS),
               "Missing or foreign WAV receipt identity.")
    R._require(not p["live_frame_compared"] and not p["automatic_replay"]
               and (not p["submitted"] or p["pool_clip_confirmed"] and p["event_ref"])
               and (p["owned_entry"] is None or p["submitted"])
               and (not p["effect_verified"] or p["owned_entry"] is not None)
               and (not p["undo_attempted"] or p["effect_verified"])
               and (not p["pool_clip_created"] or p["pool_attachment_attempted"] and p["pool_clip_confirmed"]),
               "Contradictory WAV receipt flags.")
    return data


def _probe(session, names):
    other, reply = R._inspect(session, names, R.PROBE)
    R._require(other is None, "An audio-event receipt cannot be used for WAV import.")
    return reply.get(FIELD)


def _scope(session, p):
    R._require(p["project_root"] == session.project.root and p["scope_current"],
               "The WAV receipt belongs to another project or scope.")


def _confirm(session, names, initial):
    second = _probe(session, names)
    R._require(second is not None and second["pending"] == initial,
               "The WAV receipt changed during inspection.")
    _scope(session, initial)
    R._check_project(session)


def _key(session, p):
    return A._key(session.project.id, A.IMPORT, str(p["receipt_id"]))


def _adopt(session, p, key, *, save=True):
    old = A._OPEN.get(key) or {}
    anchor = tuple(p[k] for k in ("pid", "project_root", "scope_epoch", "history_ref", "track_ref", "event_ref"))
    binding = R._binding(session)
    R._require(old.get("binding", binding) == binding
               and old.get("wav_anchor", anchor) == anchor and old.get("entry") in (None, p["owned_entry"])
               and (not old.get("verified") or p["effect_verified"]),
               "The original WAV owner or verified state changed.")
    if save and p["undo_attempted"]:
        R._attempted.add(key)
    state = {"binding": binding, "native_slot": True, "wav_anchor": anchor,
             "reconciled_open": old.get("reconciled_open", False) and not p["undo_attempted"],
             "entry": p["owned_entry"], "verified": p["effect_verified"],
             "undo_tried": key in R._attempted or p["undo_attempted"] or old.get("undo_tried", False)}
    if save:
        A._OPEN[key] = state
    return state


def _actions(session, p, held):
    table = session.ladder.table()
    choices = []
    if (p["pool_read_recorded"] and p["attach_recorded"] and table.merged(11)
            and type(table.row(11).get("granted")) is bool and not table.refused(11)):
        if p["effect_verified"] and not p["undo_attempted"] and (not held["undo_tried"] or held["reconciled_open"]):
            choices.append(("keep_the_edit", SPEC.retain))
            if not held["undo_tried"]:
                choices.append(("undo_only_this_edit", SPEC.undo))
        # A reconcile re-reads state and may release a resolved, absent import or an undone event.
        choices.append(("release_if_acknowledged", SPEC.acknowledge))
    eligible = {r.get("operation") for r in table.raw.get("operation_levels") or ()
                if isinstance(r, dict) and r.get("switch") == "set_write_level" and r.get("level") == 11
                and isinstance(r.get("operation"), str) and not r.get("refused")
                and r.get("available_now") is table.held(11) and not r.get("also_needs")}
    return [(name, action) for name, action in choices if action in eligible
            and R._control_served(session, action)]


def offer(session, names, p, result):
    out = {**result, "scope": "wav_import", "includes_wav_import": True, "do_not_replay": True}
    if p["project_root"] != session.project.root or not p["scope_current"]:
        R._check_project(session)
        return {**out, "status": "another_project" if p["project_root"] != session.project.root else "stale_scope",
                "receipt_project_root": p["project_root"], "reason": "Different project or scope. No control offered."}
    key = _key(session, p)
    with R._reserve(key):
        _confirm(session, names, p)
        held = _adopt(session, p, key)
        actions = _actions(session, p, held)
        outcome = ("not_submitted" if not p["submitted"] else "applied"
                   if p["effect_verified"] and (not held["undo_tried"] or held["reconciled_open"]) else "unknown")
        note = ("This WAV receipt describes the original import. Current file, Pool, event and history "
                "are checked by explicit control. Do not import again. ")
        if not actions:
            note += "This bridge does not currently qualify a WAV receipt control."
        elif held["reconciled_open"] and held["undo_tried"]:
            note += "The event is still present after reconciliation. No further undo will be sent."
        elif p["undo_attempted"] or not p["effect_verified"] or held["undo_tried"]:
            note += "Reconcile the receipt to check the outcome. A file or Pool clip can remain."
        else:
            note += "An undo removes only the timeline event. The file and Pool clip remain."
        rid = str(p["receipt_id"])
        row = {"operation": A.IMPORT, "project_id": session.project.id, "receipt_id": rid,
               "owned_entry": p["owned_entry"], "effect_verified_at_submit": p["effect_verified"],
               "edit_outcome": outcome, "blocks_new_edits": True, "native_receipt": p,
               "automatic_replay": False, "live_frame_compared": False, "undo_attempted": p["undo_attempted"],
               "undo_available": None if any(op == SPEC.undo for _, op in actions) else False, "note": note,
               **A._commands(session, session.project.id, rid, actions)}
        return {**out, "status": "receipt_open", "pending_receipt": row}


def _send(session, key, held, op, rid, checkpoint):
    """Never replay, even when a write-level hint arrives after dispatch."""
    undo = op == SPEC.undo
    wire = f"{op}:{session.project.wire}:receipt_id={rid}"
    if undo:
        R._attempted.add(key)
        held["undo_tried"] = True
        held["reconciled_open"] = False
    try:
        r = session.ladder.send(wire, writes=True, checkpoint=checkpoint, allow_raise=False)
    except BridgeError as exc:
        if exc.outcome == "not_submitted":
            if undo:
                R._attempted.discard(key)
                held["undo_tried"] = False
            raise
        r = {"ok": False, "result_unknown": True, "error": str(exc)}
    except ValueError as exc:
        r = getattr(exc, "reply", None)
        if not isinstance(r, dict):
            raise
    if not isinstance(r, dict):
        r = {"error": "Missing WAV response", "result_unknown": True}
    return r


def _judge(session, op, p, r):
    # 'submitted' describes the original import, including in a refusal of a later Undo.
    if (O.uncertain(r) or r.get("session_changed") is True or type(r.get("pid")) is not int
            or r["pid"] != session.project.pid or type(r.get("thread")) is not int
            or r["thread"] != session.project.thread or r.get("automatic_retry") is True
            or r.get("file_deleted") is True):
        return "incomplete"
    named = type(r.get("receipt_id")) is int and r["receipt_id"] == p["receipt_id"]
    keeping = "retain_only" in r
    if keeping and (op != SPEC.retain or r["retain_only"] is not True or not named
                    or r.get("native_undo_called") is not False or r.get("native_undo_claimed") is not False
                    or r.get("timing_source") != "original_import_readback"
                    or r.get("timeline_event_undone") is not False or r.get("history_command_called")
                    or type(r.get("native_history_owned")) is not bool or p["undo_attempted"]
                    or not p["effect_verified"] or not p["submitted"] or not p["pool_clip_confirmed"]
                    or not p.get("owned_entry") or not p.get("event_ref") or r.get("event_ref") != p["event_ref"]):
        return "incomplete"
    if keeping and (r.get("recovery_kind"), r.get("error")) != (
            ("verified_WAV_import_kept", None) if r.get("ok") is True else
            ("WAV_receipt_not_released", "verified_WAV_receipt_or_current_target_not_confirmed")):
        return "incomplete"
    if (r.get("ok") is False and not r.get("receipt_released") and not r.get("timeline_event_undone")
            and not r.get("history_command_called") and not r.get("native_undo_called")
            and not r.get("executed") and not r.get("writes_performed")):
        if (named and r.get("submitted") is p["submitted"] and r.get("effect_verified") is False
                and r.get("automatic_retry") is False and r.get("file_deleted") is False
                and r.get("receipt_released") is False and r.get("timeline_event_undone") is False
                and (keeping or r.get("error") in (
                    "WAV_receipt_not_in_its_original_project_or_history_changed",
                    "owned_WAV_history_current_event_and_exact_Pool_readback_required"))):
            return "refused"
        if (r.get("submitted") is False and r.get("receipt_id") is None and not r.get("pool_attachment_attempted")
                and not r.get("project_audio_copy_created") and not A.C.executed(r) and r.get("error")):
            return "refused"
    if (not named or r.get("ok") is not True or r.get("error") or r.get("file_deleted") is not False
            or r.get("automatic_retry") is not False or r.get("submitted") is not p["submitted"]):
        return "incomplete"
    if (op == SPEC.acknowledge and r.get("recovery_kind") == "no_timeline_event_preserved_observed_pool_state"
            and r.get("receipt_released") is True and r.get("timeline_event_undone") is False
            and not p["undo_attempted"] and r.get("effect_verified") is False):
        return "not_applied"
    if (r.get("effect_verified") is not True or r.get("pool_clip_retained") is not True
            or (not keeping and r.get("native_history_owned") is not True) or not p["submitted"]
            or r.get("event_ref") != p["event_ref"]):
        return "incomplete"
    if r.get("timeline_event_undone") is True and r.get("receipt_released") is True:
        if op == SPEC.undo or op == SPEC.acknowledge and p["undo_attempted"]:
            return "undone"
    if r.get("timeline_event_undone") is False and not p["undo_attempted"]:
        if op == SPEC.retain and r.get("receipt_released") is True:
            return "receipt_released"
        if op == SPEC.acknowledge and r.get("receipt_released") is False:
            return "receipt_open"
    return "incomplete"


def control(session, request, checkpoint=None):
    op, project_id, rid = request
    R._require(session.project.id == project_id, "The pending WAV receipt belongs to a different Cubase project.")
    key = A._key(project_id, A.IMPORT, rid)
    with R._reserve(key):
        old = A._OPEN.get(key)
        R._require(not old or old.get("binding") == R._binding(session), "The selected WAV import host changed.")
        names = R._advertised(session)
        view = _probe(session, names) if A.INSPECTIONS[R.PROBE] in names else None
        if view is None:
            # Old bridges never grant cold discovery. A known native ledger cannot downgrade.
            R._require(old and not old.get("native_slot"), "No verified WAV receipt discovery or session-local handle.")
            return A._legacy_release(session, request, checkpoint)
        p = view["pending"]
        R._require(p is not None and str(p["receipt_id"]) == rid, "The requested WAV import is no longer open.")
        _scope(session, p)
        held = _adopt(session, p, key, save=False)
        R._require(op in {action for _, action in _actions(session, p, held)},
                   "This WAV receipt cannot use that control. Inspect or reconcile it. An unconfirmed undo is not sent again.")
        session.turn.check_write()
        session.ladder.stand_ready(op)
        table = session.ladder.table(fresh=True)
        R._require(table.merged(11) and table.held(11) and R._advertised(session) == names,
                   "The native WAV control level or receipt query changed.")
        _confirm(session, names, p)
        held = _adopt(session, p, key)
        R._require(op in {action for _, action in _actions(session, p, held)},
                   "The WAV receipt control is no longer qualified.")
        with O.claim(A._OPEN, key, held):
            reply = _send(session, key, held, op, rid, checkpoint)
        status = _judge(session, op, p, reply)
        result = {"operation": op, "project_id": project_id, "receipt_id": rid,
                  "native_reply": A._compact(reply), "status": status, "do_not_replay": True}
        if status in ("undone", "receipt_released", "not_applied"):
            O.retire(A._OPEN, key)
            result.update(receipt_released=True, edit_outcome="applied" if status == "receipt_released" else status)
            if status == "not_applied":
                result.update(status="receipt_released", note="No timeline event. A copy or Pool clip can remain.")
            if status == "undone":
                result["note"] = "The timeline event is undone. The file and Pool clip remain."
            return result
        if status == "receipt_open":
            # A reconcile can adopt a previously unconfirmed history entry. Require the same
            # WAV identity and independent proof before suggesting any subsequent control.
            try:
                current = _probe(session, names)
                item = current and current["pending"]
                R._require(item and item["receipt_id"] == p["receipt_id"] and item["effect_verified"]
                           and not item["undo_attempted"], "The verified WAV receipt was not observed again.")
                _scope(session, item)
                R._check_project(session)
                held = _adopt(session, item, key)
                held["reconciled_open"] = True
                result.update(edit_outcome="applied", receipt_still_open=True, inspect_open_receipt=dict(R._LIST),
                              **A._commands(session, project_id, rid, _actions(session, item, held)))
                return result
            except (BridgeError, ValueError):
                status = "incomplete"
        if status == "refused" and op == SPEC.undo:
            R._attempted.discard(key)
            held["undo_tried"] = False
        result.update(status=status, result_unknown=status == "incomplete", receipt_still_open="unknown",
                      inspect_open_receipt=dict(R._LIST),
                      error=reply.get("error") or "The WAV control was not independently verified. Inspect it before deciding.")
        return result
