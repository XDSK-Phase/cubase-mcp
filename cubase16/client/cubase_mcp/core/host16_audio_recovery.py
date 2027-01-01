"""Read the one native Cubase 16 audio EVENT receipt. No storage across processes.

The native slot identifies the action. A client-side handle alone is never authority
on a bridge advertising these reads. A lost outcome never starts another edit.
Newer bridges append a separate WAV ledger. Never use an audio event as an import receipt.
"""
from __future__ import annotations

from contextlib import contextmanager
from threading import Lock

from . import host16_audio_edit as A, host16_outcomes as O, host16_reads as R
from .mailbox import BridgeError

PROBE = "edit_audio_event_geometry"
_MISMATCH = "matching_Audio_receipt_kind_required_no_control"
_LIST = {"tool": "cubase_command", "action": "list", "category": "MCP Receipt"}
_lock = Lock()
_active: set[str] = set()
_attempted: set[str] = set()  # only exceptional outcomes; client lifetime, independent of _OPEN


def _require(ok, reason):
    if not ok:
        raise BridgeError(f"{reason} No receipt action was sent. Do not repeat the original edit.",
                          outcome="not_submitted")


def _binding(session):
    from .host16_session import binding_key
    return binding_key(session, session.project)


def _same_receipt_binding(old, binding):
    """Status re-attachment advances the generation even on the same live host.

    Only a native receipt is re-identifiable. The subsequent typed inspection
    still matches PID, active root, operation, request and owned entry (or the
    WAV anchor). A legacy local handle always requires its original generation.
    """
    if not old:
        return True
    previous = old.get("binding")
    if previous == binding:
        return True
    if old.get("native_slot") is not True:
        return False
    if not (isinstance(previous,tuple) and isinstance(binding,tuple)
            and len(previous)==len(binding)==4):
        return False
    return (previous[0] == binding[0] and previous[2:] == binding[2:]
            and type(binding[0]) is int and type(binding[1]) is int
            and type(previous[1]) is int and binding[1] > previous[1]
            and bool(binding[2]) and bool(binding[3]))


def _check_project(session):
    # Do not rely on Session16's per-turn cached root after a registry read or a level change.
    current = R.observe_project(session.real, session.only)
    _require(current.id == session.project.id and current.build_id == session.project.build_id,
             "Cubase changed projects or builds while inspecting the receipt.")


def _advertised(session):
    table = session.ladder.table().raw
    names = set(A.INSPECTIONS.values())
    listed = [r for r in table.get("operation_levels") or () if isinstance(r, dict) and r.get("operation") in names]
    seen = {r["operation"] for r in listed}
    if not seen:
        # An old build may support the old, session-local handles. Refused or malformed
        # discovery rows are never permission to fall back to those on a newer build.
        _require(not any(isinstance(r, dict) and r.get("operation") in names for r in table.get("refused_operations") or ())
                 and not names.intersection(session.only.enabled), "Native receipt inspection was not qualified.")
        return set()
    _require(len(listed) == len(seen) and all(
        "switch" in r and r["switch"] is None and type(r.get("level")) is int and r["level"] == 0
        and not r.get("refused") and r.get("available_now") is True for r in listed)
        and not any(isinstance(r, dict) and r.get("operation") in seen for r in table.get("refused_operations") or ()),
        "Native receipt inspection is unavailable on this build.")
    return seen


def _identity(session, item):
    _require(isinstance(item, dict), "Missing native receipt.")
    op, rid, entry = item.get("operation"), item.get("request_id"), item.get("owned_entry")
    root = item.get("project_root")
    _require(isinstance(op, str) and op in A.INSPECTIONS and type(rid) is int and 0 < rid < 1 << 64
             and type(item.get("pid")) is int and item["pid"] == session.project.pid
             and isinstance(root, str) and A._HANDLE.fullmatch(root)
             and "owned_entry" in item and (entry is None or isinstance(entry, str) and A._HANDLE.fullmatch(entry)),
             "Malformed or foreign native receipt.")
    spec = A.EDITS[op]
    _require((item.get("request_id_member"), item.get("retain_operation"),
              item.get("undo_operation"), item.get("acknowledge_operation"))
             == (spec.request_field, spec.retain, spec.undo, spec.acknowledge),
             "The receipt operation and its control names do not match.")
    return op, str(rid), entry, root


def _control_served(session, action):
    # A contradictory refused_operations entry must not be hidden by a stale or partial level row.
    table = session.ladder.table().raw
    rows = [r for r in table.get("operation_levels") or ()
            if isinstance(r, dict) and r.get("operation") == action]
    return (len(rows) == 1 and not rows[0].get("refused") and type(rows[0].get("level")) is int
            and not any(isinstance(r, dict) and r.get("operation") == action
                        for r in table.get("refused_operations") or ()))


def _inspect(session, names, op, identity=None):
    verb = A.INSPECTIONS[op]
    _require(verb in names, "This build does not advertise the matching receipt query.")
    wire = verb
    if identity:
        _, rid, entry, _ = identity
        wire += ":" + session.project.wire + (f":expected_entry={entry}" if entry else "") + f":expected_request_id={rid}"
    reply = session.ladder.send(wire, allow_raise=False)
    # Geometry discovery reports another kind as a typed refusal with the OLD receipt.
    # Exclude only that observation from current-call effect detection. The complete
    # original row still has to pass _identity and the exact typed inspection below.
    evidence = reply
    if (isinstance(reply, dict) and isinstance(reply.get("pending_receipt"), dict)
            and (reply.get("ok") is True or (op == PROBE and identity is None
                 and reply.get("ok") is False and reply.get("error") == _MISMATCH))):
        evidence = {k: v for k, v in reply.items() if k != "pending_receipt"}
        _require(not A.C.executed(evidence) and evidence.get("session_changed") is not True,
                 "The bridge did not confirm a read-only receipt response.")
    _require(isinstance(reply, dict) and not O.uncertain(evidence) and reply.get("read_only") is True
             and reply.get("submitted") is False and type(reply.get("native_mutation_calls")) is int
             and reply["native_mutation_calls"] == 0 and "pending_receipt" in reply
             and type(reply.get("pid")) is int and reply["pid"] == session.project.pid
             and type(reply.get("thread")) is int and reply["thread"] == session.project.thread
             and not any(reply.get(k) for k in ("history_command_called", "executed", "project_touched", "saved")),
             "The bridge did not confirm a read-only receipt response.")
    if "wav_import_observation" in reply:
        from . import host16_wav_recovery as wav
        wav.observation(session, reply)
    p = reply["pending_receipt"]
    if p is None:
        _require(identity is None and op == PROBE and reply.get("ok") is True and not reply.get("error"),
                 "The named receipt is no longer open.")
        return None, reply
    ident = _identity(session, p)
    if ident[0] != op:
        # The empty slot and the query without a requested kind use Geometry in 15.
        # A different open kind is intentionally reported beside a typed refusal.
        _require(identity is None and op == PROBE and reply.get("ok") is False and reply.get("error") == _MISMATCH,
                 "An unrelated receipt is now open.")
    else:
        _require(reply.get("ok") is True and not reply.get("error"), "The native receipt could not be verified.")
    if identity:
        _require(ident == identity, "The native receipt changed during inspection.")
    return ident, reply


def _evidence(reply, ident):
    p = reply["pending_receipt"]
    for k in ("effect_verified", "undone", "undo_attempted", "blocks_new_edits", "retain_available",
              "acknowledge_available"):
        _require(type(p.get(k)) is bool, "Incomplete native receipt state.")
    _, _, entry, _ = ident
    owned, done, tried = entry is not None, p["undone"], p["undo_attempted"]
    avail = p.get("undo_available")
    _require("undo_available" in p and (avail is None or type(avail) is bool)
             and (not done or tried) and (not (p["effect_verified"] or tried) or owned)
             and p["blocks_new_edits"] is not done
             and p["retain_available"] == (done or owned and not tried)
             and p["acknowledge_available"] == (not done and (not p["effect_verified"] or tried))
             and (avail is False or owned and not tried)
             and reply.get("owned_entry") == (entry or "0")
             and reply.get("retain_available") is p["retain_available"]
             and "undo_available" in reply and reply["undo_available"] is avail
             and "whole_frame_matches" in reply and reply["whole_frame_matches"] is avail
             and reply.get("applied") is (owned and not done)
             and reply.get("unowned") is (not owned)
             and reply.get("automatic_replay") is False
             and (bool(reply.get("whole_frame_not_compared")) == (avail is None)),
             "Contradictory native receipt or ownership flags.")
    return p


def _read(session, names, wanted, held):
    """Locate by kind and native ID, then bind the full identity, including the entry."""
    op, rid = wanted
    if held and held.get("entry") is not None:
        ident = (op, rid, held["entry"], session.project.root)
    else:
        ident, _ = _inspect(session, names, op)
        _require(ident is not None and ident[:2] == wanted, "Cubase has no matching native audio receipt.")
    _require(ident[3] == session.project.root, "The receipt is from another Cubase project.")
    _, reply = _inspect(session, names, ident[0], ident)
    _check_project(session)
    _evidence(reply, ident)
    return ident, reply


@contextmanager
def _reserve(key):
    with _lock:
        _require(key not in _active, "Another caller is inspecting or settling this audio receipt.")
        _active.add(key)
    try:
        yield
    finally:
        with _lock:
            _active.discard(key)


def remember(session, key, entry, native):
    binding = _binding(session)
    with _lock:
        # A delayed original reply cannot replace a more recent observation or an in-flight control.
        if key not in _active and key not in A._OPEN:
            A._OPEN[key] = {"entry": entry, "binding": binding, "native_slot": native}


def _adopt(session, key, ident, p):
    old = A._OPEN.get(key) or {}
    _require(old.get("entry") in (None, ident[2]), "An earlier observation named a different history entry.")
    _require(not old.get("undone") or p["undone"], "A previously undone receipt changed identity.")
    if p["undo_attempted"]:
        _attempted.add(key)
    state = {"binding": _binding(session), "entry": ident[2], "native_slot": True, "undone": p["undone"],
             "undo_tried": key in _attempted or p["undo_attempted"] or old.get("undo_tried", False)}
    A._OPEN[key] = state
    return state


def _can_undo(held, p, reply):
    # A level-0 query may know the owner but not yet have permission to call getters.
    # The explicit undo re-checks at the required level before it is dispatched.
    return not held.get("undo_tried") and (p["undo_available"] is True or
            p["undo_available"] is None and reply.get("whole_frame_not_compared") == "write_level_2_required")


def inspect(session):
    names = _advertised(session)
    result = {"project_id": session.project.id, "read_only": True, "submitted": False,
              "scope": "audio_event", "includes_wav_import": False, "pending_receipt": None}
    if not names or A.INSPECTIONS[PROBE] not in names:
        return {**result, "status": "unavailable", "reason": "No native audio-event receipt discovery on this build."}
    ident, probe = _inspect(session, names, PROBE)
    if "wav_import_observation" in probe:
        from . import host16_wav_recovery as wav
        result.update(scope="audio_event_and_wav_import", includes_wav_import=True)
        if probe[wav.FIELD]["pending"] is not None:
            return wav.offer(session, names, probe[wav.FIELD]["pending"], result)
    if ident is None or ident[3] != session.project.root:
        _check_project(session)
        if ident is None:
            return {**result, "status": "no_open_audio_receipt"}
        return {**result, "status": "another_project", "receipt_project_root": ident[3],
                "reason": "An audio-event receipt belongs to another project. No controls offered.", "do_not_replay": True}
    op, rid, entry, _ = ident
    key = A._key(session.project.id, op, rid)
    with _reserve(key):
        _, reply = _inspect(session, names, op, ident)
        _check_project(session)
        p = _evidence(reply, ident)
        state = _adopt(session, key, ident, p)
        e, choices = A.EDITS[op], []
        if p["retain_available"]:
            choices.append(("keep_the_edit" if not p["undone"] else "release_after_undo", e.retain))
        if _can_undo(state, p, reply):
            choices.append(("undo_only_this_edit", e.undo))
        if p["acknowledge_available"]:
            choices.append(("release_if_acknowledged", e.acknowledge))
        outcome = ("undone" if p["undone"] else "unknown" if state["undo_tried"] or
                   not p["effect_verified"] else "applied")
        row = {"operation": op, "project_id": session.project.id, "mutation_request_id": rid, "owned_entry": entry,
               "edit_outcome": outcome, "effect_verified_at_submit": p["effect_verified"],
               "host_verified_on_build": reply.get("host_verified_on_build"), "automatic_replay": False,
               "whole_frame_matches": reply["whole_frame_matches"], "whole_frame_not_compared": reply.get("whole_frame_not_compared"),
               "blocks_new_edits": p["blocks_new_edits"], "undo_attempted": p["undo_attempted"],
               "undo_available": False if state["undo_tried"] else p["undo_available"], "native_receipt": p,
               "note": "The receipt describes the submitted edit. Current state is reported separately. No edit was replayed.",
               **A._commands(session, session.project.id, rid,
                             [(name, action) for name, action in choices if _control_served(session, action)])}
        return {**result, "status": "receipt_open", "pending_receipt": row, "do_not_replay": True}



def _send_one(session, wire, key, kind, checkpoint):
    """One explicit control. No level retries after dispatch. Lost undo replies poison only the undo."""
    undo = kind == "undo"
    if undo:
        _attempted.add(key)
    try:
        r = session.ladder.send(wire, writes=True, checkpoint=checkpoint, allow_raise=False)
    except BridgeError as exc:
        if exc.outcome == "not_submitted":
            if undo:
                _attempted.discard(key)
            raise
        r = {"id": exc.request_id, "ok": False, "error": str(exc), "result_unknown": True}
    except ValueError as exc:
        r = getattr(exc, "reply", None)
        if not isinstance(r, dict):
            raise
    if not isinstance(r, dict):
        return {"error": "Unreadable control reply", "result_unknown": True}, "incomplete"
    scoped = (type(r.get("pid")) is int and r["pid"] == session.project.pid
              and type(r.get("thread")) is int and r["thread"] == session.project.thread)
    if not scoped or O.uncertain(r):
        return r, "incomplete"
    if r.get("ok") is False and not A.C.executed(r) and (
            r.get("history_command_called") is False or
            r.get("submitted") is False and r.get("history_command_called") is not True):
        if undo:
            _attempted.discard(key)
        return r, "refused"
    if r.get("ok") is True and not r.get("error") and r.get("saved") is False:
        if undo:
            if (r.get("history_command_called") is True and r.get("history_back_at_previous_entry") is True
                    and r.get("native_result") is True and r.get("whole_frame_restored") is True
                    and r.get("receipt_preserved") is True and r.get("automatic_replay") is False):
                return r, "undone"
        elif (r.get("receipt_released") is True and r.get("history_command_called") is False
              and r.get("no_automatic_undo") is True and type(r.get("host_calls_this_request")) is int
              and r["host_calls_this_request"] == 0 and not A.C.executed({**r, "receipt_released": False})):
            return r, "receipt_released"
    return r, "incomplete"


def _cleanup(session, names, key, ident, out):
    """Only the positive native undo proof permits returning that same, now undone, receipt."""
    op, rid, entry, _ = ident
    try:
        _, r = _inspect(session, names, op, ident)
        _check_project(session)
        p = _evidence(r, ident)
        if not p["undone"] or not p["retain_available"]:
            out["receipt_error"] = "The native receipt did not confirm the same completed undo."
            return
        retain = A.EDITS[op].retain
        if _control_served(session, retain):
            kept, status = _send_one(session, f"{retain}:{session.project.wire}:expected_entry={entry}:expected_request_id={rid}",
                                     key, "retain", None)
            out["release_reply"] = A._compact(kept)
            if status == "receipt_released" and kept.get("after_undo") is True:
                out["receipt_released"] = True
                O.retire(A._OPEN, key)
                return
        out["receipt_error"] = "The completed undo is verified. Receipt release is not confirmed."
    except (ValueError, BridgeError) as exc:
        out["receipt_error"] = f"Undo verified. No release confirmed: {exc}"


def control(session, request, checkpoint=None):
    action, project_id, rid = request
    kind = A.ACTIONS[action]
    op = {"retain": A.RETAINS, "undo": A.UNDOS, "acknowledge": A.ACKS}[kind][action]
    if op == A.IMPORT:
        from . import host16_wav_recovery as wav
        return wav.control(session, request, checkpoint)
    _require(session.project.id == project_id, "The pending receipt belongs to a different Cubase project.")
    key = A._key(project_id, op, rid)
    with _reserve(key):
        old = A._OPEN.get(key)
        if old:
            _require(_same_receipt_binding(old, _binding(session)),
                     "The selected Cubase host changed. Inspect its open receipt first.")
        names = _advertised(session)
        if not names:
            _require(old and not old.get("native_slot"), "No session-local receipt on this older build.")
            return A._legacy_release(session, request, checkpoint)
        _require(_control_served(session, action), "This bridge does not serve the selected control.")
        ident, reply = _read(session, names, (op, rid), old)
        p = reply["pending_receipt"]
        held = _adopt(session, key, ident, p)
        if kind == "undo":
            _require(_can_undo(held, p, reply), "Another edit, a previous undo or an unreadable frame prevents undo.")
            # Raise only for an explicit matched undo. Re-attest after the level changes.
            session.ladder.stand_ready(action)
            _, reply = _inspect(session, names, op, ident)
            _check_project(session)
            p = _evidence(reply, ident)
            held = _adopt(session, key, ident, p)
            _require(p["undo_available"] is True and not held["undo_tried"], "Undo is not available for this frame.")
        elif kind == "retain":
            _require(p["retain_available"], "This receipt cannot be retained.")
        else:
            _require(p["acknowledge_available"], "This receipt cannot be acknowledged.")
        entry = f":expected_entry={ident[2]}" if kind != "acknowledge" else ""
        wire = f"{action}:{session.project.wire}{entry}:expected_request_id={rid}"
        with O.claim(A._OPEN, key, held):
            r, status = _send_one(session, wire, key, kind, checkpoint)
        out = {"operation": action, "project_id": project_id, "mutation_request_id": rid,
               "native_reply": A._compact(r), "status": status}
        if status == "undone":
            held.update(undone=True, undo_tried=True)
            out.update(receipt_released=False, edit_outcome="undone")
            _cleanup(session, names, key, ident, out)
            if not out["receipt_released"]:
                out.update(inspect_open_receipt=dict(_LIST), do_not_replay=True)
        elif status == "receipt_released":
            O.retire(A._OPEN, key)
            out.update(receipt_released=True, edit_outcome="undone" if p["undone"] else
                       "unknown" if kind == "acknowledge" or held["undo_tried"] or not p["effect_verified"] else "applied")
        else:
            if status == "incomplete" and kind == "undo":
                held["undo_tried"] = True
            preserved = status == "refused" and r.get("receipt_preserved") is True and r.get("receipt_released") is False
            out.update(result_unknown=status == "incomplete", receipt_still_open=True if preserved else "unknown",
                       inspect_open_receipt=dict(_LIST), do_not_replay=True,
                       error=r.get("error") or "The receipt action was not confirmed. Inspect before deciding.")
        return out
