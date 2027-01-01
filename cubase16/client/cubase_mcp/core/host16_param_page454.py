"""Short, same-instance pages of ordinary PP2 gestures. Private to Cubase 16.

No new host op. A page carries the *existing* PP2 request per row, including
the optional previous value, the real controller identity and the Read guard.
The existing native transaction is asked to stop on the first refusal, with
per-item undo, no rollback, and a cooperative time budget between items.
"""
from __future__ import annotations

from . import host16_batch as B, host16_batch_proof as proof, host16_contract as C
from . import host16_instrument_values as iv, parameter_data, transaction
from .mailbox import BridgeError, ModalDialogUp, MODAL_REFUSAL
from .prewrite_refusals import _conflicts_with_refusal, _holds_receipt

_LIMIT = 4
_BUDGET = 24
_BUDGET_STOP = "transaction_time_budget_exceeded_item_not_run"
_REFRESH = (iv._REFRESH, iv._INSERT_REFRESH)
_OP = "set_plugin_parameter"


def _prepare(s, project, identifier, group, one):
    t = s.turn
    ctx = getattr(t, "pp_priority", None)
    # Keep the original immediate path when a lane lookup, a history
    # transition or a different write family could alter the next guard.
    if (not ctx or getattr(t, "_slow_parameter_page454", False)
            or ctx.get("checked") or ctx.get("history") is not None or ctx.get("owner_anchor_pending")
            or t.tool != "plugin_parameters_set" or t.plugin_id != identifier
            or t.volume_values or t.uncertain_write or t.pending_receipt or s._sending
            or s._queue is not None and s._queue.pending or s.project is not project
            or getattr(t, "sampler_read325", None) or "transaction" not in project.capabilities
            or not B.serves(s.only, "transaction") or not callable(getattr(s.real, "_after_item", None))):
        return
    chain = s.only.status.get("read_chain") or {}
    flags = chain.get("plugin_features") or {}
    # Cold PP2 is opened by the first ordinary setter. No extra ladder query,
    # no transaction retry to negotiate a grant.
    ready = (chain.get("plugin_parameters") or {}).get("plugin_parameter_level") == 2
    if not ready and not (t.parameter_receipts and t.parameter_receipts[-1].get("ok") is True
                          and t.parameter_receipts[-1].get("plugin_parameter_level") == 2):
        return
    if (flags.get("data_parameter_guard_v1") is not True or flags.get("expected_before_f64") is not True
            or any(w.parameter_id not in ctx["remaining"] or parameter_data.noted(identifier, w.parameter_id)
                   for w in group)):
        return
    from ..facade import _PLUGIN_ID_RE
    parsed = _PLUGIN_ID_RE.fullmatch(identifier)
    if not parsed or parsed["kind"] not in ("instrument", "insert"):
        return
    insert = parsed["kind"] == "insert"
    if flags.get(parsed["kind"] + "_static_priority_v1") is not True:
        return
    if insert and ctx.get("insert_id") != identifier:
        return
    pairs = []
    for item in group:
        original = one(item)
        try:
            # Same translator as Session16.call. _wire_of captures before
            # any native write. Do not add parameters to general CARRIED.
            wire = B._wire_of(s, original)
        except (BridgeError, ValueError):
            return
        if (not wire.startswith(_OP + ":") or ":expected_read=0:" not in wire
                or (not wire.endswith(":insert_priority=1") if insert
                    else ":expected_read=0:instrument_static=" not in wire)):
            return
        pairs.append((original, wire))
    return pairs


def _check(s, packet, wires, encoded):
    # The outer mailbox supplies pid/thread and the monotone request id.
    # runItem16 adds only the sub-id. Verify each against transactionSubId
    # before pairing a result with a value, including pre-setter refusals.
    issue = proof.contradiction("transaction", wires, packet, s.project, B._HISTORY, B.disputed_lane, encoded)
    if issue:
        return issue
    rid = packet.get("id")
    rows = packet["items"]
    if (type(rid) is not int or not 0 < rid < 2**63 or packet.get("pid") != s.project.pid
            or packet.get("thread") != s.project.thread or packet.get("state") not in ("committed", "per_item")
            or packet.get("undo_mode") != "per_item" or packet.get("undo_requested") != "per_item"
            or packet.get("on_error") != "keep" or packet.get("rolled_back") is not False
            or packet.get("failed_at") not in (None, len(rows))
            or any(packet.get(k) for k in ("keep_overridden", "history_drift", "item_receipts_left",
                        "pending_receipt", "active_project_changed", "project_history_rolled_back",
                        "outside_receipts_parked", "rollback_error", "rollback_remaining_entries"))):
        return "unexpected scope, stop point, undo or receipt state"
    for k, row in enumerate(rows, 1):
        if row.get("error") == _BUDGET_STOP:
            if (k == len(rows) and row.get("executed") is False
                    and row == {"ok": False, "executed": False, "error": _BUDGET_STOP}
                    and packet.get("error") == _BUDGET_STOP):
                continue
            return "uncorroborated budget marker"
        sub = ((rid + k * 0x9E3779B97F4A7C15) & 0x7FFFFFFFFFFFFFFF) or 1
        if type(row.get("id")) is not int or row["id"] != sub:
            return "parameter subrequest mismatch"
        if row["ok"]:
            scope = row.get("insert_priority" if wires[k-1].endswith(":insert_priority=1") else "instrument_priority")
            if (not isinstance(scope, dict) or scope.get("checked_on") is not False
                    or scope.get("owner_refresh_required") is not False or scope.get("prior_history") is not None
                    or row.get("write_attempted") is True and scope.get("read_at_gate") is not False):
                return "missing or inconsistent parameter Read check"
        if any(row.get(k) for k in ("deferred_pending", "pending_receipt", "receipt_pending",
                                     "active_project_changed", "restored", "rolled_back")):
            return "unexpected parameter receipt or changed project"


def _interrupted_before_set(packet, row, position):
    # _after_item recognises a dialog even when contradictory execution
    # evidence is present. Only the *last*, provably clean row can place
    # this parameter on the unsubmitted list.
    return (row.get("ok") is False and row.get("write_attempted") is False
            and position == packet.get("failed_at") == len(packet["items"])
            and not C.executed(row) and not proof.unknown(row)
            and not _conflicts_with_refusal(row) and not _holds_receipt(row)
            and all(type(row.get(k, 0)) is int and row.get(k, 0) == 0
                    for k in ("host_calls_this_request", "host_calls"))
            and all(k not in row for k in ("handler_results", "controller_set_result",
                                            "after_controller", "accepted_controller_normalized", "items"))
            and all(row.get(k, False) is False for k in (
                "host_notification_attempted", "edit_closed", "controller_sync_verified", "project_saved")))


def _decode(s, original, wire, row, checkpoint):
    # Re-enter the standalone validator with exactly one observed result.
    # The only possible following setter is guarded_static's already existing
    # continuation after a verified ZERO-submission Read transition.
    native = s.native
    first = True
    def supplied(actual):
        nonlocal first
        if first:
            first = False
            if actual != wire:
                raise BridgeError("Parameter guard changed during validation.", outcome="unknown")
            return row
        events = getattr(s.turn, "priority_refresh", ())
        if (row.get("error") not in _REFRESH or not events or not events[-1].get("continued")
                or events[-1].get("unsubmitted_receipt") is not row
                or actual.partition(":expected_read=")[0].split(":expected_before_f64=")[0]
                    != wire.partition(":expected_read=")[0].split(":expected_before_f64=")[0]):
            raise BridgeError("Unexpected second parameter write.", outcome="unknown")
        return native(actual, writes=True, checkpoint=checkpoint)
    answer = B._translated(s, original, supplied)
    if first:
        raise BridgeError("Parameter observation could not be matched.", outcome="unknown")
    return answer


def consume(s, project, plugin_id, remaining, offset, checkpoint, result, one, apply, missing):
    """Return 0 for usual individual execution, n for n consumed rows, None to stop."""
    group = remaining[offset:offset+_LIMIT]
    pairs = _prepare(s, project, plugin_id, group, one)
    if not pairs:
        return 0
    wires = [wire for _, wire in pairs]
    command = transaction.encode_transaction(wires, undo="per_item", on_error="keep", budget_ms=_BUDGET)
    s.turn.check_write()
    s._coordinate_frame = s._part_selection_frame = None
    s.ladder.stand_ready(_OP)
    note = {"parameter_ids": [item.parameter_id for item in group], "budget_ms": _BUDGET}
    vars(s.turn).setdefault("parameter_pages454", []).append(note)
    rid = None
    packet = None
    registered = 0
    def lost(error, done=0):
        why = "Unverified Cubase 16 parameter page. Do not replay. " + str(error)
        note.update(error=why, confirmed_prefix=done)
        if isinstance(packet, dict):
            note["unverified_items"] = (packet.get("items") or [])[done:] if isinstance(packet.get("items"), list) else []
        s.turn.hold(_OP, {"id": rid, "error": why, "result_unknown": True})
        if done >= registered:
            s.real._after_item(wires[done], True, {"id": rid, "result_unknown": True})
        missing(result, remaining[offset+done:], len(group)-done,
                BridgeError(why, request_id=rid, outcome="unknown"))
    try:
        # Native, not the 15 client-side generic translator. A parameter
        # transaction makes no Undo request and never negotiates a retry.
        packet = s.native(command, writes=True, checkpoint=checkpoint)
    except (BridgeError, ModalDialogUp, ValueError) as ex:
        rid = getattr(ex, "request_id", None)
        note["request_id"] = str(rid) if rid is not None else None
        if (isinstance(ex, (BridgeError, ModalDialogUp)) and ex.outcome == "not_submitted"
                and not ex.pending_batch):
            note["submitted"] = False
            if not offset:
                raise
            missing(result, remaining[offset:], 0, ex)
            return None
        return lost(ex)
    rid = packet.get("id") if isinstance(packet, dict) else None
    note["request_id"] = str(rid) if rid is not None else None
    try:
        issue = _check(s, packet, wires, command)
    except (KeyError, ValueError, AttributeError, IndexError, TypeError, ArithmeticError) as ex:
        return lost(ex)
    if issue or s.turn.uncertain_write:
        return lost(issue or "uncertain native response")
    rows = packet["items"]
    note.update(items_us=packet.get("items_us"), failed_at=packet.get("failed_at"))
    ordered = []
    try:
        for ix, (item, (original, wire), raw) in enumerate(zip(group, pairs, rows)):
            if raw.get("error") == _BUDGET_STOP:
                # The sentinel has no native item id. Nothing after the
                # validated prefix was submitted. The caller checks for
                # cancellation again before the next page or singleton.
                # No failed write. Unsent rows belong to the next page.
                note.pop("failed_at", None)
                note["parameter_ids"] = note["parameter_ids"][:ix]
                note["budget_stop_before"] = item.parameter_id
                if ix < 2:  # a second page would cost as much as individual calls
                    s.turn._slow_parameter_page454 = True
                return ix
            row = {**{k: packet[k] for k in ("pid","thread","protocol") if k in packet},
                   **raw, "id": rid, "transaction_item_id": raw["id"], "transaction_index": ix+1}
            if C.executed(raw):
                s.turn.mutated = True
            error = s.real._after_item(wire, True, raw)
            registered = ix + 1
            if isinstance(error, ModalDialogUp) or raw.get("error") == MODAL_REFUSAL:
                if (raw.get("error") != MODAL_REFUSAL or not isinstance(error, ModalDialogUp)
                        or not _interrupted_before_set(packet, raw, ix+1)):
                    return lost("contradictory modal response", ix)
                note.update(yielded_to_user=True, modal_dialog_open=True)
                missing(result, remaining[offset+ix:], 0, error)
                return None
            if raw.get("error") == "host_busy":
                if not _interrupted_before_set(packet, raw, ix+1):
                    return lost("contradictory busy response", ix)
                note.update(yielded_to_user=True, busy_reason=raw.get("busy_reason"))
                result.update(busy=True, yielded_to_user=True, automatic_retry_allowed=False)
                missing(result, remaining[offset+ix:], 0,
                        BridgeError(raw.get("busy_reason") or "host_busy", request_id=rid))
                return None
            ordered.append(row)
            s.turn._checked_parameter_order454 = ordered
            try:
                answer = _decode(s, original, wire, row, checkpoint)
                if not raw["ok"] and not C.executed(raw) and answer.get("ok") is False:
                    note["refused_parameter_id"] = item.parameter_id
                    if raw.get("error") in ("plugin_target_instance_changed", "plugin_target_project_changed"):
                        result.update(target_changed=True, retryable=False, automatic_retry_allowed=False)
                _, stop = apply(item, answer)
            except (BridgeError, ValueError, ModalDialogUp, AttributeError, KeyError, TypeError) as ex:
                if (not raw["ok"] and not C.executed(raw) and raw.get("error") not in _REFRESH
                        and not s.turn.uncertain_write and (isinstance(ex, ValueError)
                        or isinstance(ex, (BridgeError, ModalDialogUp)) and ex.outcome == "not_submitted")):
                    note["refused_parameter_id"] = item.parameter_id
                    result.update(status="incomplete", error=str(ex), refused_parameter_id=item.parameter_id,
                                  not_attempted_parameter_ids=[w.parameter_id for w in remaining[offset+ix+1:]],
                                  automatic_retry_allowed=False)
                    return None
                return lost(ex, ix)
            if stop or s.turn.uncertain_write or answer.get("result_unknown"):
                if ix+1 < len(rows):
                    return lost("stop before the last returned row", ix)
                if note.get("refused_parameter_id") == item.parameter_id and not s.turn.uncertain_write:
                    result.setdefault("refused_parameter_id", item.parameter_id)
                result.setdefault("not_attempted_parameter_ids", [w.parameter_id for w in remaining[offset+ix+1:]])
                result.update(automatic_retry_allowed=False)
                return None
        return len(rows)
    finally:
        vars(s.turn).pop("_checked_parameter_order454", None)
