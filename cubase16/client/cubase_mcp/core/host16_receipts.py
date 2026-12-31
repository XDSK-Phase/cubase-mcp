"""Cubase 16. Keep a submitted, unverified edit visible until explicitly acknowledged.

Acknowledge only releases the bridge ledger entry. It neither changes the
project nor verifies, retries, keeps, reverses or synthesizes an edit.
"""
from __future__ import annotations

import re

from .mailbox import BridgeError

CATEGORY = "MCP Receipt"
# Keep only consumed IDs here. A consumed 16 receipt must never be converted
# to an unscoped Edit|Undo by the 15 fallback after an explicit host switch.
CONSUMED: set[str] = set()
_SLIP = "slip_midi_parts_by_delta"
_ACK = {
    _SLIP: "acknowledge_unverified_midi_part_slip_delta",
    "rename_track_by_ref": "acknowledge_unverified_track_rename_by_ref",
    **dict.fromkeys(("move_midi_parts_by_delta", "edit_midi_part_geometry", "size_midi_parts_moves_contents"),
                    "acknowledge_unverified_midi_part_geometry"),
    **dict.fromkeys(("create_marker", "edit_marker", "delete_marker"), "acknowledge_unverified_marker_edit"),
    **dict.fromkeys(("set_tempo", "set_fixed_tempo", "edit_tempo_node", "add_tempo_node", "delete_tempo_node"), "acknowledge_unverified_tempo_edit"),
    **dict.fromkeys(("add_time_signature_event", "edit_time_signature_event", "delete_time_signature_event"), "acknowledge_unverified_time_signature_edit"),
    **dict.fromkeys(("move_tracks_to_folder", "reorder_project_tracks"), "acknowledge_unverified_project_track_move"),
    "set_project_track_color": "acknowledge_unverified_track_color_edit",
}
_REQUEST = re.compile(r"([a-z_]+) ([1-9][0-9]*\.[1-9][0-9]*\.[0-9a-f]{1,16}) ([1-9][0-9]{0,19})")


def pending(project, operation, reply):
    """Derive the explicit action from a scoped, submitted, unverified native reply only."""
    # An owned, readable delta uses the ordinary retain/undo path, including recoverable
    # mismatches. Only a native unresolved receipt can call Control::Acknowledge.
    if operation == _SLIP and (reply.get("receipt_preserved") is not True
                               or reply.get("result_unknown") is not True):
        return None
    if (operation not in _ACK or reply.get("submitted") is not True
            or (operation != _SLIP and reply.get("effect_verified") is True)
            or any(reply.get(k) is True for k in ("receipt_released", "rolled_back", "restored", "restored_before"))):
        return None
    rid = str(reply.get("mutation_request_id"))
    data = {"operation": operation, "project_id": project.id, "native_reply": reply}
    if (reply.get("pid") == project.pid and reply.get("thread") == project.thread
            and reply.get("expected_root", project.root) == project.root and str(reply.get("id")) == rid
            and re.fullmatch(r"[1-9][0-9]{0,19}", rid) and int(rid) < 2 ** 64):
        if operation == _SLIP:
            ack = f"{_ACK[operation]}:{project.wire}:mutation_request_id={rid}:acknowledge_unknown_effect=1"
            if reply.get("release_if_acknowledged") != ack:
                return data
        data["mutation_request_id"] = rid
        data["release_if_acknowledged"] = {
            "tool": "cubase_command", "action": "run", "category": CATEGORY,
            "command": f"{_ACK[operation]} {project.id} {rid}"}
    return data


def conflicting_edit(operation, reply):
    """Same-command ownership as pending(). Never treat a finish request as a setter."""
    if operation not in _ACK or operation == _SLIP or reply.get("submitted") is not True:
        return False
    # A finish command may name an earlier edit. Only the original setter
    # claims its own ID, even when it reports an attempted rollback.
    original = reply.get("id")
    claimed = reply.get("mutation_request_id")
    return original is not None and claimed is not None and str(claimed) != str(original)


def unsettled(receipt, result):
    out = dict(result) if isinstance(result, dict) else {"original_result": result}
    if receipt.get("earlier_edit") is True:  # audio: this call wrote nothing, an edit made before it holds the receipt
        out.update(status="refused", edit_outcome="not_submitted", pending_receipt=receipt, receipt_note=receipt["note"])
        return out
    if receipt.get("edit_outcome") in ("applied", "not_submitted"):      # audio: the edit is known, its receipt is open
        out.update(status="incomplete", edit_outcome=receipt["edit_outcome"], do_not_replay=True,
                   pending_receipt=receipt, receipt_note=receipt["note"])
        return out
    out.update(status="incomplete", edit_outcome="unknown", result_unknown=True, do_not_replay=True,
               pending_receipt=receipt,
               receipt_note=receipt.get("note") or "Cubase received the edit. Inspect the actual state before deciding. "
                            "Explicit acknowledgment only releases the pending receipt. It does not undo or retry.")
    return out


def parse(action, category, command, allow_unverified=False, answer=None, window=None):
    m = _REQUEST.fullmatch(command) if isinstance(command, str) else None
    from .host16_audio_edit import ACTIONS
    from .host16_part_move import CONTROLS
    if (action != "run" or category != CATEGORY or not m or (m[1] not in _ACK.values() and m[1] not in ACTIONS and m[1] not in CONTROLS)
            or allow_unverified is not False or answer is not None or window is not None or int(m[3]) >= 2 ** 64):
        raise ValueError("Use the exact explicit acknowledgment returned in pending_receipt.release_if_acknowledged.")
    return m.groups()


def release(session, request, checkpoint=None):
    operation, project_id, rid = request
    from . import host16_audio_edit as audio
    from . import host16_part_move as part_move
    if operation in part_move.CONTROLS:
        return part_move.release(session, request, checkpoint)
    if operation in audio.ACTIONS:
        return audio.release(session, request, checkpoint)
    project = session.project
    if project.id != project_id:
        raise BridgeError("The pending receipt belongs to a different Cubase project. Nothing was released.",
                          outcome="not_submitted")
    table = session.ladder.table().raw
    rows = [row for row in table.get("operation_levels") or ()
            if isinstance(row, dict) and row.get("operation") == operation]
    if (table.get("pid") != project.pid or table.get("thread") != project.thread
            or len(rows) != 1 or rows[0].get("switch") is not None or rows[0].get("level") != 0
            or rows[0].get("available_now") is not True):
        raise BridgeError("This Cubase 16 bridge did not advertise scoped receipt release. Nothing was released.",
                          outcome="not_submitted")
    wire = f"{operation}:{project.wire}:mutation_request_id={rid}:acknowledge_unknown_effect=1"
    try:
        reply = session.real.call(wire, writes=True, checkpoint=checkpoint)
    except ValueError as exc:
        reply = getattr(exc, "reply", None)
        if not isinstance(reply, dict):
            raise
    released = (isinstance(reply, dict) and reply.get("ok") is True
                and reply.get("pid") == project.pid and reply.get("thread") == project.thread
                and reply.get("receipt_released") is True and reply.get("unknown_effect_acknowledged") is True
                and str(reply.get("mutation_request_id", rid)) == rid
                and all(key not in reply or str(reply[key]).removeprefix("0x") == project.root
                        for key in ("expected_root", "active_root", "active_project_root", "project_root"))
                and not reply.get("error") and reply.get("host_calls_this_request") == 0
                and all(reply.get(key, False) is False for key in
                        ("native_undo_called", "project_content_changed", "history_command_called", "submitted",
                         "saved", "project_touched", "receipt_preserved")))
    return {"status": "receipt_released" if released else "incomplete",
            "receipt_release_confirmed": released, "operation": operation, "project_id": project.id,
            "mutation_request_id": rid, "edit_outcome": "unknown", "result_unknown": True,
            "do_not_replay": True, "native_reply": reply}
