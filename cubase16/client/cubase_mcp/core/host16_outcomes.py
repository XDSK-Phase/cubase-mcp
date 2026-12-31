"""Cubase 16 command evidence. A submitted call is not the same as an observed effect."""
from __future__ import annotations

from contextlib import contextmanager
from threading import Lock

from . import host16_contract as C
from .host16_receipts import CONSUMED
from .mailbox import BridgeError

# Receipt IDs are scoped to a single request, not to the spelling of a Cubase history item.
# Keep only tombstones. Never retain another copy of a project's MIDI rows for a fallback.
_claimed: set[str] = set()
_uncertain: set[str] = set()
_lock = Lock()


def refuse_unknown_id(request_id):
    if str(request_id) in _uncertain:
        raise BridgeError("That Cubase 16 receipt was already used and its outcome is unknown. "
                          "Inspect the current state. Do not retry or substitute project_undo.", outcome="unknown")


def retire(store: dict, key: str, *, uncertain=False):
    with _lock:
        CONSUMED.add(key)
        if uncertain:
            _uncertain.add(key)
        store.pop(key, None)


@contextmanager
def claim(store: dict, key: str, entry):
    """Exactly one caller may submit an undo for this receipt, even across mailbox wrappers."""
    with _lock:
        if key in _claimed or store.get(key) is not entry or entry is None:
            raise BridgeError("This Cubase 16 undo receipt is no longer available or is in use. Do not replay.",
                              outcome="unknown")
        _claimed.add(key)
    try:
        yield
    except BridgeError as exc:
        if exc.outcome != "not_submitted":
            retire(store, key, uncertain=True)
        raise
    except BaseException as exc:
        # A lost response, interrupted await or decoder failure can follow a submitted command.
        # Retire the private receipt unless the mailbox proves a pre-dispatch refusal.
        from .prewrite_refusals import PreWriteRefusal
        if not isinstance(exc, PreWriteRefusal) or not isinstance(exc.reply, dict) or C.executed(exc.reply):
            retire(store, key, uncertain=True)
        elif str(exc.reply.get("error", "")).startswith(_STALE):
            retire(store, key)
        raise
    finally:
        with _lock:
            _claimed.discard(key)


def uncertain(r: dict) -> bool:
    """Explicit loss of outcome dominates 'ok' and all pre-write retry hints."""
    return (C.partial_effect(r) or r.get("session_changed") is True and (r.get("ok") is True or C.executed(r))
            or any(r.get(k) is True for k in ("result_unknown", "state_unknown", "submitted_result_unknown",
                                           "unconfirmed", "execution_unknown", "do_not_replay"))
            or "executed" in r and r["executed"] in (None, "unknown")
            or r.get("outcome") in ("unknown", "result_unknown", "applied_pending")
            or r.get("status") in ("unknown", "queued", "unconfirmed", "applied_pending")
            or r.get("failed_batch_outcome") in ("unknown", "applied_pending"))


def phase(reply: dict, *, receipt=False) -> str:
    """Native command result, using only evidence from the same request."""
    performed = reply.get("edit_undo_executed" if receipt else "executed")
    if (not receipt and reply.get("ok") is True and reply.get("already_at_target") is True
            and performed is False and not C.executed(reply) and not uncertain(reply)):
        return "no_change"
    proof = (reply.get("history_back_at_previous_entry") is True and reply.get("restored_content") is True
             if receipt else reply.get("effect_observed") is True)
    if performed is True:
        if (proof and reply.get("ok") is True and reply.get("submitted") is not False and not uncertain(reply)
                and (not receipt or reply.get("observed_rows_restored") is not False)):
            return "applied"
        return "executed_unconfirmed"
    if (C.executed(reply) or uncertain(reply) or reply.get("ok") is not False or proof
            or not (performed is False or reply.get("submitted") is False or reply.get("error"))):
        return "submission_unknown"
    return "not_submitted"


def unknown(reply: dict, phase_name=None, **fields) -> dict:
    state = phase_name or ("executed_unconfirmed" if reply.get("executed") is True else "submission_unknown")
    executed = True if state == "executed_unconfirmed" else reply.get("executed")
    submitted = True if (executed is True or reply.get("submitted") is True
                         or reply.get("mutation_submitted") is True) else None
    rid = reply.get("id")
    error = reply.get("error") or reply.get("effect_why") or reply.get("why") or "Native effect unconfirmed"
    details = {key:reply[key] for key in ("session_changed","observed_rows_restored","restored_content",
                                          "history_back_at_previous_entry") if type(reply.get(key)) is bool}
    if reply.get("session_changed") is True:
        error = f"{error}. The user or session changed during the command. Leave the current state in place"
    return {**details, **fields, "status":"incomplete", "outcome":"unknown", "execution_status":state,
            "request_id":str(rid) if rid is not None else None, "submitted":submitted, "executed":executed,
            "result_unknown":True, "do_not_replay":True, "automatic_retry_allowed":False, "native_reply":reply,
            "error":f"{error}. Inspect the current state. Do not replay this operation."}


_STALE = ("no_such_receipt", "part_changed_since_the_edit_stale_receipt",
          "track_tree_changed_since_the_command_stale_receipt", "our_entry_is_not_the_history_top")


def receipt_outcome(store: dict, key: str, reply: dict) -> str:
    state = phase(reply, receipt=True)
    if state != "not_submitted":
        retire(store, key, uncertain=state != "applied")
    elif str(reply.get("error", "")).startswith(_STALE):
        retire(store, key)
    return state
