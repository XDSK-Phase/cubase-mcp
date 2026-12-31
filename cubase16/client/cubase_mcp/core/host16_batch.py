"""Several operations of one tool call in one exchange on Cubase 16 (row 328): read_batch, transaction, apply_to_set.

The wire and the replies are those of Cubase 15 (core/transaction.py). Two things are added here. The write ladder: every level the items need,
and level 2 for the Undo a rollback may take, is raised before the exchange, and a transaction that was taken back only because a level was
missing is sent again once per level (nothing of it stayed). And the operations 16 answers from other reads (host16_session._TRANSLATE): a read
batch that contains one is answered item by item, in the same reply shape. In a transaction the operations of CARRIED travel as the native write
their translation sends, and their replies are put into the form of 15 afterwards; any other one is refused before anything is sent.
"""
from __future__ import annotations

import copy

from . import batch_scope, host16_contract as C, host16_outcomes as O, transaction as txn
from . import host16_batch_proof as proof
from .mailbox import BridgeError

READS, OPS = "read_batch", frozenset({"read_batch", "transaction", "apply_to_set"})
COMMAND = "execute_16_command"
STANDS = ("committed", "committed_no_project_history", "per_item", *txn._TAKE_STATES)
# The translation of these is one native write; reads around it are allowed. Not here: a parameter value (its receipt is checked against the
# call that sent it), a new automation lane (may be taken back at once), the edits of an audio tool (AudioLane keeps their state).
CARRIED = frozenset({"edit_channel_automation_points", "retain_channel_automation_points", "edit_midi_part_geometry",
                     "edit_channel_automation_curve", "retain_channel_automation_curve", "retain_channel_automation_lane",
                     "size_midi_parts_moves_contents", "set_insert_slot_bypass", "set_insert_slot_power"})
POINTS = frozenset({"edit_channel_automation_points", "edit_channel_automation_curve"})
LANES = POINTS | {"ensure_channel_automation_lane"}
_HISTORY = {
    "edit_channel_automation_points": "existing_automation_points_including_undone_or_unowned",
    "edit_channel_automation_curve": "existing_automation_points_including_undone_or_unowned",
    "rename_track_by_ref": "track_rename_by_ref_including_unknown",
    "set_project_track_color": "project_track_color_including_unknown",
}


def disputed_lane(op, reply):
    """16 emits a zero receipt on a verified take. Zero alone says nothing (host16_automation_write::emitTake)."""
    if op not in LANES or reply.get("rolled_back") is True or not (
            reply.get("mutation_submitted") is True or reply.get("submitted") is True):
        return False
    if op in POINTS and reply.get("undo_bracket") == "unavailable_while_recording":
        if (reply.get("take_effect_unknown") is True or reply.get("effect_unknown_no_receipt") is True
                or reply.get("receipt_kept") is not False or reply.get("recording") is not True
                or reply.get("native_history_owned") is True or reply.get("receipt") not in (None, 0)
                or reply.get("verified_by") != "content_read_back" or reply.get("independent_readback") is False):
            return True
        if reply.get("cubase_did_not_apply_while_recording") is True:
            return reply.get("ok") is not False or reply.get("effect_verified") is not False
        return not txn.take_applied(reply) or reply.get("effect_verified") is not True
    return (reply.get("ok") is not True or reply.get("effect_verified") is not True or
            op in POINTS and (reply.get("native_history_owned") is not True or
                              type(reply.get("receipt")) is not int or reply["receipt"] <= 0))


class _Queue16(txn.TransactionQueue):
    def _resolve_tokens(self, item, position):
        # A held retain can cross a queue boundary on a transaction_v1
        # bridge without retain_v1. It may not address a zero receipt.
        if item.retain and any(proof.unchanged(dict(dict.items(self._resolved[d])))
                               for d in item.deps if d in self._resolved):
            return None
        return super()._resolve_tokens(item, position)

    def _write_with_retain_flag(self, item, op, retain):
        super()._write_with_retain_flag(item, op, retain)
        # A3 returns receipt=0, not null, on a verified no-op. 15's token resolver accepts zero
        # and would otherwise issue retain_channel_automation_points:...:receipt=0 on the next pass.
        if retain.lazy.pending and op.partition(":")[0] in POINTS:
            fields = dict(dict.items(item.lazy))
            if proof.unchanged(fields):
                self._not_run(retain, "no_receipt_for_unchanged_automation")


def deferral_queue(session, command, writes, record, defer):
    """MailboxSession._deferral_queue for the translated grammar. Never defer a separate journal/gesture owner."""
    # read_batch has its own ordinary operation table. The exact registry,
    # translation, cache, gesture and active deferral-scope checks below still apply.
    op = command.partition(":")[0]
    read_alone = (not writes and "transaction" not in session.capabilities and txn.READ_BATCH and serves(session.only, READS)
                  and (op in C.NATIVE_15_GRAMMAR or op in session.only.enabled)
                  and not (session._queue is not None and session._queue.pending_writes))
    if (defer is False or record is not None or not read_alone and "transaction" not in session.capabilities
            or not txn.enabled() or txn.current() is None or not txn.deferrable(command)
            or session.turn.volume_values or session.turn.tool in _audio_tools()):
        return None
    name = command.partition(":")[0]
    features = (session.only.status.get("read_chain") or {}).get("project_features") or {}
    # A Rows gesture owns its preview, lane and receipt. Only an explicitly paired write can piggyback
    # its retain. Never combine another request with a gesture or borrow the legacy observed-volume path.
    # Old D156 queues send a second retain for receipt 0 during a take. Their ordinary two-call path remains valid.
    pair_capable = features.get("retain_v1") is True and hasattr(txn, "take_reply")
    # A curve has the same receipt family and native retire-on-write handler as
    # a point row (host16_reply_members.inc). Only the Rows adapter queues its
    # own isolated write + retain. Never add it to the shared LIVE_WRITES set.
    curve_pair = (session.turn.volume_gesture is not None and name == "edit_channel_automation_curve"
                  and getattr(type(session), "paired_curves", False))
    if session.turn.volume_gesture is not None and not (
            writes and pair_capable and txn.RETAIN_ON_WRITE
            and (curve_pair or name == "edit_channel_automation_points" and getattr(type(session), "paired_points", False))):
        return None
    if writes:
        if defer is not True or name not in _HISTORY or not (
                txn.writes_deferrable(False) if curve_pair else txn.write_deferrable(command, False)):
            return None  # leave other families on their existing, immediate path
    elif (not _native(session, name) or not txn.read_batchable(command)
          or (session._queue is None or not session._queue.pending_writes) and batch_scope.has_cached_read(command)):
        return None
    if session._queue is None:
        def send(wire, mutation):
            session._sending = True
            try:
                out = session._dispatch(wire, writes=mutation)
                if mutation:
                    _checked_envelope(session, wire, out)
                    if out.get("transaction") is True and out.get("state") == "committed_no_project_history":
                        return _queue_projection(out)
                return out
            finally:
                session._sending = False

        def after(wire, mutation, body):
            if body.pop("_historyless16", False):
                body["transaction_state"] = "committed_no_project_history"
            # The real mailbox already did this for plain ops. It only saw the envelope for nested items.
            callback = getattr(session.real, "_after_item", None)
            if callback and ("transaction_request_id" in body or "read_batch_request_id" in body):
                return callback(wire, mutation, body)

        session._queue = _Queue16(send, after, txn.current())
        session._queue.read_batch = serves(session.only, READS)
        session._queue.retain_on_write = pair_capable
    return session._queue


def _queue_projection(out):
    """The 15 queue knows only committed, rollback and take settlement.
    Preserve the literal 16 state in the actual result returned to the caller.
    """
    rows = out["items"]
    writes = [r for r in rows if r.get("read_only") is not True]
    if not writes or not all(txn.take_applied(r) or proof.unchanged(r) for r in writes):
        return out
    take = any(txn.take_applied(r) for r in writes)
    mode = "applied_unbracketed_while_recording" if take else "committed"
    return dict(out, state=mode, items=[dict(row, _historyless16=True) for row in rows])


def _checked_envelope(session, wire, out):
    """The old 15 queue resends an unrecognised packet as plain writes. 16 has no such legacy bridge."""
    def stop(reason):
        detail = {**out, "error": reason, "result_unknown": True}
        session.turn.hold(wire.partition(":")[0], detail)
        raise BridgeError(f"{reason}. Inspect the current state. Do not replay.", outcome="unknown", request_id=out.get("id"))

    name = wire.partition(":")[0]
    if session.turn.uncertain_write is not None:
        # A resolved lazy reply must not say "applied" when a translated item failed its owner/effect check.
        stop("Cubase 16 could not verify the submitted edit")
    if name != "transaction":
        if wire.endswith(":retain=1") and out.get("retained") and (
                out["retained"] != [_HISTORY.get(name)] or out.get("retain_requested") is not True
                or out.get("retain_kept") or out.get("no_op") is True or out.get("ok") is not True):
            stop("The retained receipt does not belong to this edit")
        return
    if out.get("transaction") is not True and out.get("write_attempted") is False and not C.executed(out):
        raise BridgeError(str(out.get("error") or "Transaction refused before submission"),
                          outcome="not_submitted", request_id=out.get("id"))
    rows = out.get("items")
    commands = items_of(wire) or []
    if (out.get("transaction") is not True or not isinstance(rows, list) or not rows
            or type(out.get("count")) is not int or type(out.get("run")) is not int
            or out.get("count") != len(commands) or out.get("run") != len(rows) or len(rows) > len(commands)
            or not isinstance(out.get("state"), str)
            or (out.get("state") == "rolled_back") != (out.get("rolled_back") is True)
            or (len(rows) < len(commands) and out.get("failed_at") != len(rows))
            or any(not isinstance(row, dict) or type(row.get("ok")) is not bool for row in rows)
            or type(out.get("ok_count")) is not int or out["ok_count"] != sum(r["ok"] for r in rows)
            or out.get("ok") is True and (len(rows) != len(commands) or out["ok_count"] != len(rows))):
        stop("Incomplete or contradictory Cubase 16 transaction reply")
    if out.get("state") != "committed" or out.get("host_fault") is not None:
        return
    retired = out.get("receipts") or {}
    if txn.receipts_settled(out):
        kinds = [kind for key in ("retired", "retired_between_items") if isinstance(retired.get(key), list)
                 for kind in retired[key]]
        for command, row in zip(commands, rows):
            op = command.partition(":")[0]
            if op in _HISTORY and row.get("ok") is True and row.get("receipt") and _HISTORY[op] not in kinds:
                stop("A different receipt kind was retired by the transaction")


class _Wire(BaseException):
    """The native write a translation was about to send. No BridgeError: no translation may take it for an answer."""


def _translated(session, command: str, answer):
    """Run the translation of one operation; `answer` stands for its native write, reads go to Cubase."""
    from .host16_session import _TRANSLATE
    op, _, rest = command.partition(":")
    native = session.native
    override = "native" in vars(session)

    def stand_in(wire, *, writes=False, checkpoint=None):
        return answer(wire) if writes else native(wire, checkpoint=checkpoint)
    session.native = stand_in
    try:
        return _TRANSLATE[op](session, op, rest, command, True, None)
    finally:
        if override:
            session.native = native
        else:
            del session.native


def _wire_of(session, command: str) -> str:
    def capture(wire):
        raise _Wire(wire)
    try:
        _translated(session, command, capture)
    except _Wire as found:
        return found.args[0]
    raise BridgeError(f"{command.partition(':')[0]} did not name one native write. Nothing was sent.", outcome="not_submitted")


def _reply_of(session, command: str, row: dict) -> dict:
    left = [row]

    def replay(wire):
        if not left:
            raise BridgeError("A second write is not possible inside a transaction.", outcome="not_submitted")
        return copy.deepcopy(left.pop())
    try:
        return dict(_translated(session, command, replay))
    except BridgeError as exc:           # the write stands, its check did not pass: said, never sent again
        return {**row, "ok": False, "unconfirmed": True, "error": str(exc)}


def items_of(command: str) -> list[str] | None:
    """The operations of a batch in order (a template counts once); None: not a well-formed batch, the bridge words the refusal."""
    fields = dict(part.partition("=")[::2] for part in command.split(":")[1:])
    text = fields.get("template" if command.startswith("apply_to_set:") else "items")
    try:
        return [bytes.fromhex(x).decode("ascii") for x in text.split(",")] if text else None
    except ValueError:
        return None


def serves(only, op: str) -> bool:
    if op == READS:
        return op in (getattr(only, "enabled", None) or ())
    return ((only.status.get("read_chain") or {}).get("project_features") or {}).get("transaction_v1") is True


def _native(session, op: str) -> bool:
    from .host16_session import _TRANSLATE, AUDIO_OPS, AUDIO_TOOLS, TREE
    if op in _TRANSLATE or (session.turn.tool in AUDIO_TOOLS and (op == TREE or op in AUDIO_OPS)):
        return False
    return (op in C.NATIVE_15_GRAMMAR or op in session.only.enabled
                                     or op.startswith(("plan_16_", "apply_16_", "inspect_", "read_")))


def _one_by_one(session, commands: list[str]) -> dict:
    replies = []
    for command in commands:
        try:
            replies.append(dict(session.call(command)))
        except BridgeError as exc:
            if getattr(exc, "host_exited", False):
                raise
            replies.append({"ok": False, "error": str(exc)})
    good = sum(r.get("ok") is True for r in replies)
    named = next((r for r in replies if "id" in r), {})
    return {**{k: named[k] for k in ("id", "pid", "thread", "protocol") if k in named}, "ok": good == len(replies),
            "read_only": True, "read_batch": True, "count": len(replies), "run": len(replies), "ok_count": good,
            "host_fault": False, "answered_one_by_one": True, "items": replies,
            "error": None if good == len(replies) else "some_reads_failed_see_items"}


def _audio_tools():
    from .host16_session import AUDIO_TOOLS
    return AUDIO_TOOLS


def _wants_level(reply: dict) -> bool:
    return C.need_of(reply) is not None or bool(C.NEED_READ.search(str(reply.get("error") or "")))


def _missing_level(reply: dict):
    """The level the failed item asked for, when the transaction was taken back completely."""
    items, at = reply.get("items"), reply.get("failed_at")
    if (proof.rollback_remains(reply) or C.replay_forbidden(reply) or type(at) is not int
            or reply.get("host_fault") is not None or O.uncertain(reply)
            or reply.get("rollback_remaining_entries") or reply.get("rollback_error")
            or not isinstance(items, list) or not 1 <= at == len(items)
            or type(reply.get("run")) is not int or reply["run"] != at
            or type(reply.get("count")) is not int or reply["count"] < at
            or any(not isinstance(item, dict) or C.replay_forbidden(item) or O.uncertain(item) or item.get("executed") == "unknown"
                   or item.get("take_effect_unknown") is True for item in items)):
        return None
    return C.need_of(items[at - 1])


def _refused_take(reply, names):
    """15's unbracketable take may have a definite negative result, not an unknown effect."""
    if (reply.get("state") != "rollback_unavailable_history_not_bracketable"
            or reply.get("undo_bracket") != "unavailable_while_recording"
            or reply.get("items_effect_unknown_while_recording") or reply.get("items_left_applied_while_recording")
            or not isinstance(reply.get("items"), list) or len(reply["items"]) > len(names)):
        return False
    refused = False
    for name, row in zip(names, reply["items"]):
        if not isinstance(row, dict) or O.uncertain(row):
            return False
        if row.get("read_only") is True and name not in _HISTORY:
            continue
        if (row.get("ok") is not False or disputed_lane(name, row)
                or not (row.get("cubase_did_not_apply_while_recording") is True
                        or row.get("error") == "cubase_did_not_apply_the_rename_while_recording")):
            return False
        refused = True
    return refused


def call(session, command: str, *, writes: bool = False, checkpoint=None) -> dict:
    op = command.partition(":")[0]
    ladder, commands = session.ladder, items_of(command)
    if op == "transaction" and not writes and commands and serves(session.only, READS):
        # reads the shared helper sends as a transaction because the list of 15 does not name them (transaction.read_items): they are reads here too
        reply = call(session, f"{READS}:items=" + command.partition("items=")[2].partition(":")[0])
        if reply.get(READS) is not True and not any("${" in c for c in commands):
            reply = _one_by_one(session, commands)
        return {**reply, op: True} if reply.get(READS) is True else reply
    if not serves(session.only, op):
        raise session.refused(op, ladder.refuse(op, f"{op} is not open on this bridge build"), writes)
    if commands is None:
        return session.native(command, writes=writes, checkpoint=checkpoint)
    names = [c.partition(":")[0] for c in commands]
    other = [n for n in names if not _native(session, n)]
    if op == READS and other and not any("${" in c for c in commands):
        return _one_by_one(session, commands)
    carried = {}
    if op == "transaction" and session.turn.volume_gesture is None and session.turn.tool not in _audio_tools():
        carried = {k: commands[k] for k, n in enumerate(names) if n in CARRIED}
        other = [n for n in other if n not in CARRIED]
    if other:
        raise session.refused(op, ladder.refuse(op, f"{other[0]} is answered by the client on Cubase 16 and cannot ride inside {op}"), writes)
    wires = commands
    if carried:
        wires = [_wire_of(session, c) if k in carried else c for k, c in enumerate(commands)]
        old = command.partition("items=")[2].partition(":")[0]
        command = command.replace(f"items={old}", "items=" + ",".join(w.encode("ascii").hex() for w in wires), 1)
        names = [w.partition(":")[0] for w in wires]
    for name in dict.fromkeys(names):
        if name in POINTS and hasattr(ladder, "proofs"):
            wire = wires[names.index(name)]
            # The bridge previews the actual track + owner, never the hex-encoded transaction.
            ladder.proofs["automation_preview_passed"] = lambda wire=wire: session._preview_proof(wire)
        ladder.stand_ready(name)
    if op == READS:
        reply = session.native(command, checkpoint=checkpoint)
        rows = reply.get("items")
        if reply.get(READS) is True and isinstance(rows, list) and not any("${" in c for c in commands):
            for k, row in enumerate(rows):          # a read that only asked for a level: again on its own, the ladder raises it
                if isinstance(row, dict) and row.get("ok") is not True and _wants_level(row):
                    rows[k] = _one_by_one(session, commands[k:k + 1])["items"][0]
            good = sum(isinstance(r, dict) and r.get("ok") is True for r in rows)
            if good != reply.get("ok_count"):
                done = good == len(commands)
                reply.update(ok=done, ok_count=good, error=None if done else reply.get("error"))
        return reply
    ladder.stand_ready(COMMAND, ("Edit", "Undo"))
    submitted = proof.expanded(command, wires)
    names = [wire.partition(":")[0] for wire in submitted]
    seen = set()
    while True:
        reply = session.native(command, writes=True, checkpoint=checkpoint)
        # Only a definite pre-dispatch rejection is safe without an envelope.
        if (reply.get(op) is not True and reply.get("write_attempted") is False
                and not C.executed(reply) and not proof.unknown(reply)
                and not any(key in reply for key in ("items", "state", "run", "failed_at", "receipts"))):
            return reply
        issue = proof.contradiction(op, submitted, reply, getattr(session, "_project", None),
                                    _HISTORY, disputed_lane, command)
        if issue:
            disputed = dict(reply, ok=False, status="incomplete", result_unknown=True, unconfirmed=True,
                            do_not_replay=True, automatic_retry_allowed=False, transaction_error=issue,
                            error=reply.get("error") or issue)
            session.turn.hold(op, disputed)
            return disputed
        need = _missing_level(reply)
        if need is None or need in seen:
            break
        seen.add(need)
        ladder.ensure(need[1]) if need[0] == "write_level" else ladder.ensure_side(need[0], need[1], "", None)
    state, rows = reply.get("state"), reply.get("items")
    if reply.get(op) is True and state in STANDS and reply.get("host_fault") is None and isinstance(rows, list):
        for k, (name, item) in enumerate(zip(names, rows)):
            if not isinstance(item, dict):
                continue
            # runItem16 writes a distinct subrequest id, but only the outer reply carries pid/thread.
            # Explicit contradictory inner evidence must survive; never substitute an expected owner.
            if k in carried and item.get("ok") is True:
                body = {**{key: reply[key] for key in ("pid", "thread", "protocol") if key in reply}, **item}
                rows[k] = item = _reply_of(session, carried[k], body)
            if O.uncertain(item) or item.get("executed") == "unknown" or disputed_lane(name, item):
                reply.update(ok=False, unconfirmed=True,
                             error=reply.get("error") or item.get("error") or "transaction_item_unconfirmed")
                session.turn.hold(op, reply)
                if session.turn.uncertain_write is not None:
                    session.turn.uncertain_write[1].setdefault("transaction_request_id", reply.get("id"))
    if reply.get(op) is True:
        if reply.get("host_fault") is not None or O.uncertain(reply) or (
                state not in STANDS and not (state == "rolled_back" and reply.get("rolled_back") is True)
                and not _refused_take(reply, names)):
            session.turn.hold(op, reply)
        elif state != "rolled_back" and reply.get("ok_count"):
            session.turn.mutated = True
    return reply
