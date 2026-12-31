"""Release of a kept receipt of a MIDI Part move, resize or slip on Cubase 16.

The edits themselves run the Cubase 15 tool code (facade.part_edit, facade.parts_batch_move). They need no window in
front, no stopped transport and no observation first, as on 15."""
from __future__ import annotations

from . import host16_observation as O
from .mailbox import BridgeError

KEEP = "retain_midi_part_geometry"
ACK = "acknowledge_unverified_midi_part_geometry"
CONTROLS = (KEEP, ACK)
EDITS = ("move_midi_parts_by_delta", "edit_midi_part_geometry", "size_midi_parts_moves_contents")   # they share this receipt
_ERRORS = (BridgeError, ValueError, KeyError, TypeError, AttributeError, OverflowError, OSError)


def _release_row(table):
    rows = [r for r in table.raw.get("operation_levels", ()) if r.get("operation") == KEEP]
    O.need(len(rows) == 1, "missing geometry receipt controls")
    O.exact(rows[0], switch=None, level=0, available_now=True, refused=None)


def _send(session, wire, checkpoint):
    session.turn.check_write()
    try:
        return session.ladder.send(wire, writes=True, checkpoint=checkpoint, allow_raise=False)
    except ValueError as exc:
        if isinstance(getattr(exc, "reply", None), dict):
            return exc.reply
        raise


def release(session, request, checkpoint):
    op, project_id, rid = request
    p = session.project
    if p.id != project_id:
        raise BridgeError("The MIDI Part receipt belongs to another Cubase project.", outcome="not_submitted")
    _release_row(session.ladder.table())
    unknown = op == ACK
    wire = f"{KEEP}:{p.wire}:mutation_request_id={rid}" + (":acknowledge_unknown_effect=1" if unknown else "")
    data = _send(session, wire, checkpoint)
    try:
        O.envelope(data, p)
        O.exact(data, ok=True, mutation_request_id=int(rid), receipt_released=True,
                unknown_effect_acknowledged=unknown, current_effect_verified=False, saved=False,
                project_content_changed=False, history_command_called=False, host_calls_this_request=0)
        ok = not any(data.get(k) for k in ("submitted", "project_touched", "native_undo_called", "result_unknown"))
    except _ERRORS:
        ok = False
    return dict(status="receipt_released" if ok else "incomplete", receipt_release_confirmed=ok,
                operation=op, project_id=p.id, mutation_request_id=rid, current_effect_verified=False,
                edit_outcome="unknown" if unknown else "not_reverified", result_unknown=unknown,
                do_not_replay=True, native_reply=data)
