"""Background-safe MIDI Part geometry edits (move, resize, slip, stretch) and deletion."""

from __future__ import annotations

from collections.abc import Callable
import math
import re
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from ..core import part_bounds, transaction as txn
from ..core.mailbox import BridgeError, MailboxSession, ModalDialogUp

if TYPE_CHECKING:
    from ..core.host import Part, Project

PartEditAction = Literal["move", "resize_left", "resize_right", "resize_right_normal", "slip", "stretch_left", "stretch_right", "split"]
_TOKEN16 = re.compile(r"[0-9a-f]{16}")
_DELETE_BATCH = 8
_DELTA_BATCH = 8
from ..core import host16_part_geometry as wires16  # noqa: E402
_DYNAMIC_PARTS = "inspect_midi_part_batch_limits"


def _groups(entries, prefix, dynamic, *, delete=False):
    """Budget complete ASCII rows (including separators), keeping legacy bridge limits."""
    budget = ((64 << 20)-1 if dynamic else 1200 if delete else 3500)-len(prefix.encode("ascii"))
    if delete and not dynamic:
        budget=min(1023,budget)
    max_items=(1<<20 if delete else 65536) if dynamic else (8 if delete else 65536)
    group,used=[],0
    for entry in entries:
        text=f"{entry.ref}@{entry.path}" if delete else entry
        n=len(text.encode("ascii"))
        if n>budget:
            raise ValueError("This Part path exceeds the active bridge's wire capacity.")
        if group and (used+n+1>budget or len(group)>=max_items):
            yield group
            group,used=[],0
        used+=n+bool(group)
        group.append(entry)
    if group:
        yield group
_SETTLED = object()  # a chunk that was verified and kept before the next one was sent
_SLIP_RETAIN = "retain_midi_part_slip_delta"
_SLIP_UNDO = "undo_midi_part_slip_delta"


class PartEditResult(TypedDict):
    part_id: str
    action: PartEditAction
    requested_seconds: float
    accepted_seconds: float | None
    position_role: NotRequired[str]
    sizing: NotRequired[Literal["normal", "moves_contents"]]
    stored_child_timing_unchanged: NotRequired[bool]
    before: NotRequired[dict]
    after: NotRequired[dict | None]
    content_origin_delta_seconds: NotRequired[float]
    status: Literal["applied", "incomplete", "no_change"]
    left_part_id: NotRequired[str | None]
    right_part_id: NotRequired[str | None]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]


class PartsBatchDeltaResult(TypedDict):
    project_id: str
    mode: Literal["move", "slip"]
    delta_seconds: float | None
    delta_beats: NotRequired[float]
    targets: list[dict]
    status: Literal["applied", "incomplete"]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]


class DeletePartsResult(TypedDict):
    project_id: str
    deleted_part_ids: list[str]
    operation_count: int
    status: Literal["applied", "incomplete"]
    request_id: NotRequired[str | None]
    retain_request_id: NotRequired[str | None]
    error: NotRequired[str]


def _read_part_bounds_seconds(session: MailboxSession, part: Part) -> tuple[float, float]:
    """Read current Part start and end in canonical project seconds."""
    reply = session.call(
        f"inspect_midi_part_endpoint_frames:{part.project.wire}:part_paths={part.path}:scope=part_bounds"
    )
    rows = reply.get("parts") or []
    if reply.get("ok") is not True or len(rows) != 1 or not isinstance(rows[0], dict):
        raise BridgeError("Cubase could not verify current MIDI part bounds before editing.", request_id=reply.get("id"))
    row = rows[0]
    start = ((row.get("Part_start") or {}).get("native_inverse_scalar") or {}).get("value")
    end = ((row.get("Part_end") or {}).get("native_inverse_scalar") or {}).get("value")
    if type(start) not in (int, float) or type(end) not in (int, float) or not (0 <= start < end):
        raise BridgeError("Cubase did not report valid project second bounds for this MIDI part.", request_id=reply.get("id"))
    return float(start), float(end)


def _right_conflict(part, action, reply):
    """Conflicting positive claims in a 16 receipt, never missing optional fields."""
    normal = action == "resize_right_normal"
    role = "right_edge_content_stays" if normal else "right_edge_content_follows"
    if reply.get("semantic_action") not in (None, "size_rn" if normal else "size_r"):
        return "semantic_action"
    if reply.get("position_role") not in (None, role):
        return "position_role"
    rows = reply.get("targets")
    if isinstance(rows, list) and any(isinstance(row, dict) and
            row.get("part_id") not in (None, part.id, part.ref) for row in rows):
        return "part_id"
    return None


def _right_observation(part, reply, result):
    """Report the bridge's actual edges and origins. No extra read and no replay."""
    if isinstance(reply.get("position_role"), str):
        result["position_role"] = reply["position_role"]
    accepted = reply.get("accepted_boundary_seconds")
    if accepted is None:
        accepted = reply.get("accepted_boundary_project_seconds")
    rows = reply.get("targets")
    if not (isinstance(rows, list) and len(rows) == 1 and isinstance(rows[0], dict)
            and rows[0].get("part_id") in (part.id, part.ref)):
        return accepted
    row = rows[0]
    before, after = row.get("before"), row.get("after")
    if isinstance(before, dict):
        result["before"] = dict(before)
    if "after" in row:
        result["after"] = dict(after) if isinstance(after, dict) else None
    if isinstance(before, dict) and isinstance(after, dict):
        a, b = before.get("content_origin_seconds"), after.get("content_origin_seconds")
        if all(type(v) in (int, float) and math.isfinite(v) for v in (a, b)):
            result["content_origin_delta_seconds"] = b - a
    return accepted if accepted is not None else row.get("accepted_boundary_project_seconds")


def _length_recovery311(session, reply, pre, result, undo_cmd, retain_cmd):
    """15 normal length only. Undo owns and verifies the exact before snapshot."""
    result.update(automatic_retry_allowed=False, outcome="unknown", result_unknown=True)
    if reply.get("effect_verified") is True:
        result["effect_verified"] = True
        return
    if (reply.get("history_ownership") is not True or reply.get("undo_available") is not True
            or reply.get("unowned_submission") is True or isinstance(pre, txn.LazyReply) and pre.pending):
        return
    try:
        if txn.retained(pre) or txn.outcome_unknown(pre) or txn.rolled_back(pre):
            return
        undo = session.call(undo_cmd, writes=True)
        restored = (undo.get("ok") is True and undo.get("native_undo_verified") is True
                    and undo.get("restored_before_snapshot") is True and not txn.outcome_unknown(undo)
                    and undo.get("result_unknown") is not True)
        result.update(restored_before_state=restored, result_unknown=not restored,
                      outcome="restored" if restored else "unknown")
        if not restored:
            result["recovery_error"] = undo.get("error") or "Native undo unconfirmed."
        elif undo.get("redo_available") is True:
            # The recovery-only undo clears its own receipt. Only a remaining
            # redo receipt may need the 15 length release.
            released = session.call(retain_cmd, writes=True)
            if released.get("receipt_released") is not True:
                result.update(receipt_pending=True, recovery_error=released.get("error") or "Receipt pending.")
    except BridgeError as exc:
        result["recovery_error"] = str(exc)
        if result.get("restored_before_state"):
            result["receipt_pending"] = True


def edit_midi_part(
    session: MailboxSession,
    part: Part,
    action: PartEditAction,
    target_seconds: float,
    checkpoint: Callable[[], None] | None = None,
) -> PartEditResult:
    """Move, resize, slip, or time-stretch an existing MIDI Part and retain the native receipt."""
    # Session16 uses its absolute geometry edit for slip. The signed quantity is the
    # content origin, not a project edge. Modern 15 uses its scoped delta route instead.
    if action == "slip" and getattr(type(session), "part_content16", False) is True:
        if not math.isfinite(target_seconds) or abs(target_seconds) > 1_000_000:
            raise ValueError("Content origin must be finite and within +/-1,000,000 project seconds.")
    elif not math.isfinite(target_seconds) or not 0 <= target_seconds <= 1_000_000:
        raise ValueError("Target position must be finite and within 0..1,000,000 project seconds.")

    result: PartEditResult = {
        "part_id": part.id,
        "action": action,
        "requested_seconds": target_seconds,
        "accepted_seconds": None,
        "status": "incomplete",
    }

    right = action in ("resize_right", "resize_right_normal")
    right16 = right and getattr(type(session), "part_content16", False) is True
    if right:
        result["sizing"] = "normal" if action == "resize_right_normal" else "moves_contents"
    if action in ("stretch_left", "stretch_right"):
        side = "left" if action == "stretch_left" else "right"
        wire = (
            f"stretch_midi_part_content:{part.project.wire}:{part.selector()}"
            f":side={side}:boundary={target_seconds:.17g}"
        )
        retain_cmd = "retain_midi_part_stretch_content"
        undo_cmd = "undo_midi_part_stretch_content"
    elif action == "resize_right_normal" and not right16:
        # 15 takes an absolute end through the length operation. 16 keeps
        # size_rn and its geometry receipt. Never substitute following size_r.
        wire = (
            f"edit_midi_part_content:{part.project.wire}:action=resize_part_right:"
            f"{part.selector()}:end={target_seconds:.17g}:boundary_policy=allow_outside"
        )
        retain_cmd = "retain_midi_part_length"
        undo_cmd = "undo_midi_part_length"
    elif action == "resize_left":
        before_start, before_end = _read_part_bounds_seconds(session, part)
        if target_seconds >= before_end:
            raise ValueError("New left boundary must be strictly earlier than the Part's current end.")
        if target_seconds == before_start:
            result.update(accepted_seconds=before_start, status="applied")
            return result
        wire = (
            f"size_midi_parts_moves_contents:{part.project.wire}:parts="
            f"{part.path},{part.ref},normal_left,{target_seconds:.17g},{before_start:.17g},{before_end:.17g}"
        )
        retain_cmd = "retain_midi_part_geometry"
        undo_cmd = "undo_midi_part_geometry"
    else:
        native_action = {"move": "move", "slip": "slip", "resize_right": "size_r", "resize_right_normal": "size_rn"}[action]
        wire = (
            f"edit_midi_part_geometry:{part.project.wire}:action={native_action}"
            f":{part.selector()}:start={target_seconds:.17g}"
        )
        retain_cmd = "retain_midi_part_geometry"
        undo_cmd = "undo_midi_part_geometry"

    try:
        scoped_stretch = (action in ("stretch_left", "stretch_right")
                           and getattr(type(session), "part_content16", False) is True
                           and wires16.stretch_control(session.only))
        if scoped_stretch:
            # The receipt is for the actual child timing edit. Only a verified
            # first reply can name its control. Never prequeue a bare retain.
            reply, pre = session.call(wire, writes=True, checkpoint=checkpoint, defer=False), None
        else:
            reply, pre = txn.write_with_retain(session, wire, lambda f: retain_cmd, checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        if right and (exc.outcome != "not_submitted" or exc.pending_batch):
            result.update(outcome=exc.outcome, result_unknown=True, automatic_retry_allowed=False, do_not_replay=True)
            if exc.pending_batch:
                result["pending_batch"] = exc.pending_batch
        return result

    if scoped_stretch and any(reply.get(k) is True for k in ("submitted", "ok", "effect_verified")):
        for key in ("child_order_rejoined_by_id", "stretch_check"):
            if key in reply:
                result[key] = reply[key]
        conflict = wires16.stretch_conflict(part, side, target_seconds, reply)
        if conflict:
            session.turn.hold("stretch_midi_part_content", reply)
            result.update(receipt_conflict=conflict, receipt_preserved=reply.get("receipt_preserved"))
            return result
        retain_cmd += f":{part.project.wire}:mutation_request_id={reply['id']}"
        result.update({key:reply[key] for key in (
            "side", "before", "after", "child_count", "queued_command_count", "mapping_delta_seconds",
            "history_grew_by_one", "child_offset_or_factor_commands_not_read_back") if key in reply})
    request_id = str(reply["id"]) if reply.get("id") is not None else None
    result["request_id"] = request_id
    if right and (txn.outcome_unknown(reply) or txn.rolled_back(reply)):
        unknown = txn.outcome_unknown(reply)
        result.update(outcome="unknown" if unknown else "restored", result_unknown=unknown,
                      automatic_retry_allowed=False, error=reply.get("error") or
                      ("Part edit outcome unknown." if unknown else "Part edit transaction was rolled back."))
        return result
    if action in ("stretch_left", "stretch_right"):
        for key in ("stretch_check", "stretch_us", "queued_child_timing_changed"):
            if key in reply:
                result[key] = reply[key]
    if action in ("resize_right", "resize_right_normal"):
        accepted = _right_observation(part, reply, result)
    else:
        accepted = next((reply[k] for k in ("accepted_boundary_seconds", "accepted_boundary_project_seconds",
                                             "canonical_position_seconds") if reply.get(k) is not None), None)
    if type(accepted) in (int, float) and math.isfinite(accepted):
        result["accepted_seconds"] = float(accepted)

    normal = action == "resize_right_normal"
    if (reply.get("submitted") is not True and (reply.get("error") == "no_change_requested"
            or normal and reply.get("error") == "no_native_length_change_requested")):
        observed = reply.get("current_end_seconds")
        if normal and type(observed) in (float, int) and math.isfinite(observed):
            result["accepted_seconds"] = float(observed)
        # Blind d2-b31: the Part already has that boundary (e.g. resize_right to its current end). Nothing to do.
        result.update(status="no_change", note=f"The Part already has that {action} position; nothing was changed.")  # type: ignore[typeddict-unknown-key]
        return result
    conflict = _right_conflict(part, action, reply) if right16 and reply.get("submitted") is True else None
    if conflict:
        result.update(receipt_conflict=conflict, do_not_replay=True, automatic_retry_allowed=False)
        if conflict == "part_id":
            result["accepted_seconds"] = None
    if right:
        disputed = reply.get("result_unknown") is True
        if right16:
            from ..core.host16_outcomes import uncertain
            disputed = uncertain(reply)
        if disputed:
            result.update(outcome="unknown", result_unknown=True, do_not_replay=True, automatic_retry_allowed=False,
                          error=reply.get("error") or "The final Part state is unknown. Inspect the current Part.")
            return result
        if reply.get("ok") is True and reply.get("effect_verified") is True and reply.get("submitted") is True and not conflict:
            if normal:
                # 16's geometry engine compares the stored music as well as
                # the accepted boundary and content origin in its fresh read.
                unchanged = reply.get("stored_child_timing_unchanged")
                if unchanged is True or (right16 and unchanged is None and reply.get("semantic_action") == "size_rn"
                        and reply.get("native_child_coordinate_policy") == "preserve"
                        and reply.get("independent_fresh_readback") is True and reply.get("complete_after_graph") is True):
                    result["stored_child_timing_unchanged"] = True
            elif not right16 and isinstance(seen := reply.get("boundary_observations"), dict):
                a, b = seen.get("before_content_origin_seconds"), seen.get("after_content_origin_seconds")
                if all(type(x) in (float, int) and math.isfinite(x) for x in (a, b)):
                    result["content_origin_delta_seconds"] = b - a
    if txn.settle_take(reply, result, matches=not conflict):
        return result
    if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True:
        if right16 and reply.get("submitted") is True:
            # Session16 keeps unverified geometry for explicit review. No
            # bare Undo/retain may consume it, even when history grew.
            result.update(outcome="unknown", result_unknown=True, do_not_replay=True, automatic_retry_allowed=False)
        elif normal and reply.get("submitted") is True:
            _length_recovery311(session, reply, pre, result, undo_cmd, retain_cmd)
        elif reply.get("submitted") is True and reply.get("undo_available") is True and not (
                txn.rolled_back(reply) or txn.retained(pre) or txn.outcome_unknown(reply)):
            try:
                session.call(undo_cmd, writes=True)
                session.call(retain_cmd, writes=True)
            except BridgeError:
                pass
        result["error"] = reply.get("error") or f"Cubase did not verify the MIDI part {action} edit."
        if normal and not right16 and reply.get("error") == "normal_right_length_and_boundary_policy_required":
            result["error"] = "This bridge lacks absolute-end normal sizing. Update the bridge to keep note and CC positions."
        return result

    try:
        # Reading a queued retain may dispatch it or raise. Keep this in
        # the normal retain phase, after no-op, take and rejection returns.
        if right and (txn.outcome_unknown(pre) or txn.rolled_back(pre)):
            unknown = txn.outcome_unknown(pre)
            result.pop("stored_child_timing_unchanged", None)
            result.update(outcome="unknown" if unknown else "restored", result_unknown=unknown,
                          automatic_retry_allowed=False, accepted_seconds=None, error=txn.settled_text(pre))
            return result
        kept = txn.retain_now(session, pre, retain_cmd)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"MIDI part {action} succeeded (request {request_id}), but receipt finalization failed: {exc}",
        )
        if conflict:
            result.update(receipt_pending=True, outcome="unknown", result_unknown=True)
        else:
            _pending_geometry(result,reply)
        return result
    result["retain_request_id"] = str(kept["id"]) if kept.get("id") is not None else None
    if scoped_stretch and (kept.get("retained_state") == "undone" or kept.get("unowned_submission") is True):
        result.update(error="The retained state does not match this stretch. Inspect the current Part.",
                      receipt_conflict="retained_state", do_not_replay=True, automatic_retry_allowed=False)
        if kept.get("receipt_released") is not True:
            session.turn.hold("stretch_midi_part_content", kept)
        return result
    if right16 and (conflict or kept.get("retained_state") == "undone" or kept.get("unowned_submission") is True):
        # Contradictory evidence cannot support even a provisional applied claim.
        result.pop("stored_child_timing_unchanged", None)
        result.update(receipt_conflict=conflict or "retained_state", do_not_replay=True, automatic_retry_allowed=False,
                      outcome="unknown", result_unknown=True,
                      error="Cubase returned conflicting evidence for the right edge. Inspect this Part before editing again.")
        if kept.get("receipt_released") is not True:
            result["receipt_pending"] = True
            if kept.get("error"):
                result["retain_error"] = kept["error"]
        return result
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "MIDI part edit succeeded, but receipt was not released."
        _pending_geometry(result,reply,kept)
        return result
    result["status"] = "applied"
    return result


def delete_midi_parts(
    session: MailboxSession,
    project: Project,
    parts: list[Part],
    *,
    include_contents: bool = False,
    checkpoint: Callable[[], None] | None = None,
) -> DeletePartsResult:
    """Preview, delete, and retain deletion of 1..N MIDI parts in native batches sized by the bridge wire."""
    if not parts:
        raise ValueError("Provide at least one MIDI part to delete.")
    if len({p.ref for p in parts}) != len(parts):
        raise ValueError("Each MIDI part may appear at most once in a delete request.")

    policy = "include_contents" if include_contents else "empty_only"
    result: DeletePartsResult = {
        "project_id": project.id,
        "deleted_part_ids": [],
        "operation_count": 0,
        "status": "applied",
    }

    if type(session).__name__ == "Session16":
        groups = wires16.groups(session, parts, _DELETE_BATCH, f"{project.wire}:content_policy={policy}:targets=",
                                wires16.DELETE_WIRE, lambda p: f"{p.ref}@{p.path}", wires16.DELETE_ORDER)
    else:
        prefix = f"preview_delete_midi_parts:{project.wire}:content_policy={policy}:targets="
        groups = _groups(parts, prefix, project.supports(_DYNAMIC_PARTS), delete=True)
    for group in groups:
        if checkpoint is not None:
            checkpoint()
        targets_wire = ";".join(f"{p.ref}@{p.path}" for p in group)
        preview = session.call(
            f"preview_delete_midi_parts:{project.wire}:content_policy={policy}:targets={targets_wire}"
        )
        plan_token = preview.get("plan_token")
        if preview.get("ok") is not True or not isinstance(plan_token, str) or not _TOKEN16.fullmatch(plan_token):
            err = preview.get("error") or "Cubase refused the MIDI part deletion preflight."
            if err == "nonempty_Part_requires_explicit_include_contents":
                err = (
                    "One or more target MIDI parts contain events. "
                    "Pass include_contents=true to confirm deleting non-empty parts."
                )
            result.update(status="incomplete", request_id=str(preview.get("id")), error=err)
            return result

        retain_of = lambda rid: f"control_deleted_midi_parts:{project.wire}:receipt_id={rid}:action=retain"  # noqa: E731
        try:
            # Pass 4: delete + its receipt retain in one transaction when the bridge has transactions.
            reply, pre = txn.write_with_retain(
                session, f"delete_midi_parts:{project.wire}:expected_plan={plan_token}",
                lambda f: retain_of(f("receipt_id")), checkpoint)
        except BridgeError as exc:
            result.update(
                status="incomplete",
                request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=str(exc),
            )
            return result

        request_id = str(reply["id"])
        receipt_id = reply.get("receipt_id")
        settled = txn.settled_text(reply)
        if settled:
            result.update(status="incomplete", request_id=request_id, error=settled,
                          result_unknown=txn.outcome_unknown(reply))
            return result
        if (
            reply.get("ok") is not True
            or reply.get("Submit_called") is not True
            or reply.get("effect_verified") is not True
            or not isinstance(receipt_id, str)
            or not _TOKEN16.fullmatch(receipt_id)
        ):
            if (reply.get("Submit_called") is True and isinstance(receipt_id, str) and _TOKEN16.fullmatch(receipt_id)
                    and not txn.retained(pre)):
                try:
                    session.call(
                        f"control_deleted_midi_parts:{project.wire}:receipt_id={receipt_id}:action=undo",
                        writes=True,
                    )
                except BridgeError:
                    pass
            result.update(
                status="incomplete",
                request_id=request_id,
                error=reply.get("error") or "Cubase did not verify deletion of the requested MIDI parts.",
            )
            return result

        try:
            kept = txn.retain_now(session, pre, retain_of(receipt_id))
        except BridgeError as exc:
            result.update(
                status="incomplete",
                request_id=request_id,
                retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
                error=f"MIDI parts deleted (request {request_id}), but receipt finalization failed: {exc}",
            )
            return result

        if kept.get("ok") is not True or kept.get("receipt_released") is not True:
            result.update(
                status="incomplete",
                request_id=request_id,
                retain_request_id=str(kept.get("id")),
                error=kept.get("error") or "MIDI parts deleted, but receipt was not released.",
            )
            return result

        result["deleted_part_ids"].extend(p.id for p in group)
        result["operation_count"] += 1
        result["request_id"] = request_id
        result["retain_request_id"] = str(kept.get("id") or request_id)

    return result


CrossingNotePolicy = Literal["split", "keep_left"]


def split_midi_part(
    session: MailboxSession,
    part: Part,
    hwnd: str | None,
    position_seconds: float,
    checkpoint: Callable[[], None] | None = None,
    *,
    crossing_note_policy: CrossingNotePolicy | None = None,
) -> PartEditResult:
    """Split a MIDI Part at a project second position and retain the split receipt.

    When `crossing_note_policy` ('split' or 'keep_left') is specified on a 1c8a+ bridge
    (advertising `reconcile_midi_part_split`), runs background-safely via p0_split::edit
    without requiring Project window focus (hwnd optional) and settles with scoped
    `retain_midi_part_split:...mutation_request_id=...`.
    """
    if not math.isfinite(position_seconds) or not 0 <= position_seconds <= 1_000_000:
        raise ValueError("Split position must be finite and within 0..1,000,000 project seconds.")
    if crossing_note_policy is not None:
        if crossing_note_policy not in ("split", "keep_left"):
            raise ValueError("crossing_note_policy must be 'split' or 'keep_left'.")
    elif not hwnd:
        raise ValueError("Legacy split_midi_part without crossing_note_policy requires a Project window hwnd.")
    result: PartEditResult = {
        "part_id": part.id,
        "action": "split",
        "requested_seconds": position_seconds,
        "accepted_seconds": None,
        "status": "incomplete",
    }
    hwnd_seg = f":hwnd={hwnd}" if hwnd else ""
    wire = (
        f"split_midi_part:{part.project.wire}{hwnd_seg}:{part.selector()}"
        f":position={position_seconds:.17g}"
    )
    if crossing_note_policy is not None:
        wire += f":crossing_note_policy={crossing_note_policy}"
    scoped_retain = crossing_note_policy is not None
    try:
        # Pass 4: split + its receipt retain in one transaction when the bridge has transactions.
        reply, pre = txn.write_with_retain(session, wire, lambda f: (
            f"retain_midi_part_split:{part.project.wire}:mutation_request_id={f('mutation_request_id')}"
            if scoped_retain else "retain_midi_part_split"), checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result
    on16 = getattr(type(session), "part_content16", False) is True and scoped_retain
    if on16 and reply.get("receipt_preserved") is True and reply.get("submitted") is not True:
        # A changed native context during preparation can retain a recovery record even before Submit.
        # Only report the owner. No Undo or Retain against an ambiguous state.
        session.turn.hold("split_midi_part", reply)
        result.update(request_id=str(reply["id"]), receipt_preserved=True, receipt_pending=True,
                      error=reply.get("error") or "A split receipt remains. Inspect this request before continuing.",
                      automatic_retry_allowed=False, do_not_replay=True)
        return result
    if on16 and not txn.settled_text(reply) and any(reply.get(k) is True for k in (
            "submitted", "ok", "effect_verified", "unowned_submission")):
        conflict = wires16.split_conflict(part, crossing_note_policy, position_seconds, reply)
        if conflict:
            # An unrelated mutation id can name somebody else's receipt. Do not send either control.
            session.turn.hold("split_midi_part", reply)
            result.update(receipt_conflict=conflict, receipt_preserved=reply.get("receipt_preserved"))
            return result
    req_id = str(reply["id"])
    result["request_id"] = req_id
    settled = txn.settled_text(reply)
    if settled:
        result.update(error=settled, result_unknown=txn.outcome_unknown(reply))
        return result
    acc = reply.get("accepted_position_seconds")
    if type(acc) in (int, float) and math.isfinite(acc):
        result["accepted_seconds"] = float(acc)

    scoped = crossing_note_policy is not None
    mut_id = reply.get("mutation_request_id")
    retain_cmd = (
        f"retain_midi_part_split:{part.project.wire}:mutation_request_id={mut_id}"
        if scoped and mut_id
        else "retain_midi_part_split"
    )
    undo_cmd = (
        f"undo_midi_part_split:{part.project.wire}:mutation_request_id={mut_id}"
        if scoped and mut_id
        else "undo_midi_part_split"
    )

    if (
        reply.get("ok") is not True
        or reply.get("submitted") is not True
        or reply.get("effect_verified") is not True
        or (scoped and str(mut_id) != req_id)
    ):
        if reply.get("submitted") is True and reply.get("undo_available") is True and not txn.retained(pre):
            try:
                session.call(undo_cmd, writes=True)
                session.call(retain_cmd, writes=True)
            except BridgeError:
                pass
        result["error"] = reply.get("error") or "Cubase did not verify splitting the MIDI part."
        return result
    if on16:
        # Verified effect remains relevant even if the user changes history before retain.
        result.update(edit_outcome="applied", effect_verified=True, do_not_replay=True, automatic_retry_allowed=False,
                      left_part_id=f"{part.project.id}.{reply['left_Part_id']}",
                      right_part_id=f"{part.project.id}.{reply['right_Part_id']}",
                      crossing_note_policy=reply["crossing_note_policy"], after=reply["after"])
    try:
        kept = txn.retain_now(session, pre, retain_cmd)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"MIDI part split succeeded (request {req_id}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept.get("id") or req_id)
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "MIDI part split succeeded, but receipt was not released."
        return result
    if on16:
        result.pop("do_not_replay")
        result.pop("automatic_retry_allowed")
    left_ref = reply.get("left_Part_id")
    right_ref = reply.get("right_Part_id")
    result.update(
        left_part_id=f"{part.project.id}.{left_ref}" if isinstance(left_ref, str) else None,
        right_part_id=f"{part.project.id}.{right_ref}" if isinstance(right_ref, str) else None,
        status="applied",
    )
    return result


def _part_beat_seconds454(mode, before, native_tick, beat_shift):
    beats, ppq, tempo = beat_shift
    tick = (float(native_tick) if type(native_tick) in (int, float) and math.isfinite(native_tick)
            else tempo.seconds_to_tick(before))
    end = tick + beats * ppq
    if not math.isfinite(end):
        raise ValueError("The requested beat position must be finite.")
    a, b = tempo.tick_to_seconds(tick), tempo.tick_to_seconds(end)
    delta = b - a
    if end == 0 and b == 0:
        delta = -before  # preserve the exact project-zero target
    elif getattr(tempo, "nodes", ()):
        from bisect import bisect_right
        # Avoid converting an identical fixed shift into many distinct wire
        # values when subtracting two distant absolute project times. A ramp
        # or a crossed breakpoint still uses the measured endpoint difference.
        index = bisect_right(tempo.nodes, min(tick, end), key=lambda n: n.tick)
        candidate = beats * tempo.nodes[max(index - 1, 0)].spb
        error = 2 * (math.ulp(a) + math.ulp(b))
        low = -1_000_000 if mode == "slip" else 0
        if (math.isfinite(candidate) and abs(candidate - delta) <= error
                and low <= before + candidate <= 1_000_000):
            delta = candidate
    if not math.isfinite(delta) or delta == 0 or abs(delta) > 1_000_000:
        raise ValueError("The native Part delta must be finite, non-zero, and within +/-1,000,000 seconds.")
    target = before + delta
    if not (-1_000_000 if mode == "slip" else 0) <= target <= 1_000_000:
        raise ValueError(f"The requested {mode} target is outside Cubase's project time range.")
    return delta


def _part_beat_groups454(session, project, mode, rows):
    # Row = (original wire entry, canonical before, seconds delta).
    # Break ties by path, not input order. A move can invalidate a later
    # path, so work from the far end toward the near end, like move_order.
    if mode == "move":
        rows.sort(key=lambda r: (r[1], wires16._path(r[0].split(",", 1)[0]), r[0]), reverse=rows[0][2] > 0)
    else:
        rows.sort(key=lambda r: (r[2], r[0]))
    status = getattr(getattr(session, "only", None), "status", None) or {}
    features = (status.get("read_chain") or {}).get("project_features") or {}
    varying = any(d != rows[0][2] for _, _, d in rows)
    vector = varying and features.get("part_delta_rows_v1") is True
    chunks, heads = [], []

    def emit(field, entries):
        head = f"{project.wire}:delta_seconds={field}:parts="
        for batch in wires16.groups(session, entries, _DELTA_BATCH, head, wires16.MOVE_WIRE):
            chunks.append(batch)
            heads.append(head)

    if vector:
        emit("per_part", [f"{entry},{d:.17g}" for entry, _, d in rows])
    else:
        # Old bridges can represent only one delta per wire. Keep path-safe
        # order even if the same tempo recurs on opposite sides of a ramp.
        from itertools import groupby
        for delta, run in groupby(rows, key=lambda r: r[2]):
            emit(f"{delta:.17g}", [r[0] for r in run])
    asked = {entry.split(",")[1]: d for entry, _, d in rows}
    return chunks, heads, asked, (None if varying else rows[0][2])


def batch_delta_midi_parts(
    session: MailboxSession,
    project: Project,
    parts: list[Part],
    mode: Literal["move", "slip"],
    delta_seconds: float | None,
    checkpoint: Callable[[], None] | None = None,
    *, absolute_seconds: float | None = None, current_bounds: list[dict] | None = None,
    beat_shift=None,
) -> PartsBatchDeltaResult:
    """Move or slip by a delta or one absolute target. Read the origin once and bind the CAS to that read."""
    if not parts:
        raise ValueError(f"Provide at least one MIDI part for batch {mode}.")
    if len({p.ref for p in parts}) != len(parts):
        raise ValueError("Each MIDI part may appear at most once.")
    if absolute_seconds is not None:
        if len(parts)!=1 or not math.isfinite(absolute_seconds) or (mode=="move" and absolute_seconds<0):
            raise ValueError("Expected a single Part and a finite absolute target.")
    elif beat_shift is not None:
        if not math.isfinite(beat_shift[0]) or beat_shift[0] == 0:
            raise ValueError("delta_beats must be finite and non-zero.")
    elif delta_seconds is None or not math.isfinite(delta_seconds) or delta_seconds == 0.0 or abs(delta_seconds) > 1_000_000:
        raise ValueError("delta_seconds must be finite, non-zero, and within +/-1,000,000.")

    scoped_slip = mode == "slip" and project.supports(_SLIP_RETAIN) and project.supports(_SLIP_UNDO)
    # Carry the same row into both delta_beats conversion and the CAS. A
    # stale ID/path, or an observed origin change, is never replanned here.
    compact = project.supports(part_bounds.OP)
    if compact:
        reads = (current_bounds if current_bounds is not None
                 else part_bounds.complete_bounds(session, project, parts))
    else:
        reads = [session.call(f"inspect_midi_part_endpoint_frames:{project.wire}:part_paths={p.path}:scope=part_bounds")
                 for p in parts]
    part_entries: list[str] = []
    beat_rows = []
    for p, ep in zip(parts, reads, strict=True):
        if compact:
            if ep.get("id") != p.ref or ep.get("path") != p.path:
                raise BridgeError(f"Mismatched current MIDI Part {p.id}.")
            val = ep["start"] if mode == "move" else ep["origin"]
        else:
            rows = ep.get("parts") or []
            if ep.get("ok") is not True or len(rows) != 1 or not isinstance(rows[0], dict):
                raise BridgeError(f"Could not read current bounds for MIDI part {p.id}.")
            row = rows[0]
            if row.get("part_id") != p.ref or row.get("part_path") != p.path:
                raise BridgeError(f"Cubase returned bounds for a different MIDI part than {p.id}.")
            if mode == "move":
                val = ((row.get("Part_start") or {}).get("native_inverse_scalar") or {}).get("value")
            else:
                val = (row.get("formal_content_origin_scalar") or {}).get("value")
        if type(val) not in (int, float) or not math.isfinite(val):
            raise BridgeError(f"Cubase did not return canonical {mode} origin seconds for part {p.id}.")
        if absolute_seconds is not None:
            delta_seconds=absolute_seconds-val
            if delta_seconds==0:
                return {"status":"no_change","project_id":project.id,"mode":mode,"delta_seconds":0,
                        "accepted_seconds":val,"targets":[],"undo_steps":0}
            if abs(delta_seconds)>1_000_000:
                raise ValueError("The native Part delta must be within +/-1,000,000 seconds.")
        if beat_shift is not None:
            tick = ep.get("start_tick" if mode == "move" else "origin_tick") if compact else (
                row.get("Part_start" if mode == "move" else "formal_content_origin_scalar") or {}).get("project_tick")
            delta_seconds = _part_beat_seconds454(mode, val, tick, beat_shift)
            beat_rows.append((f"{p.path},{p.ref},{float(val):.17g}", val, delta_seconds))
        if mode == "slip" and not scoped_slip and (val < 0 or val + delta_seconds < 0):
            raise BridgeError("The active Cubase bridge does not support a negative MIDI content origin.")
        # Strict canonical %.17g format required by C++ parser!
        part_entries.append(f"{p.path},{p.ref},{float(val):.17g}")

    op = "move_midi_parts_by_delta" if mode == "move" else "slip_midi_parts_by_delta"
    result: PartsBatchDeltaResult = {
        "project_id": project.id,
        "mode": mode,
        "delta_seconds": delta_seconds,
        "targets": [],
        "status": "incomplete",
    }
    out: dict = result  # type: ignore[assignment]
    if beat_shift is not None:
        chunks, beat_heads, wanted, common = _part_beat_groups454(session, project, mode, beat_rows)
        out.update(delta_beats=beat_shift[0], delta_seconds=common)
    elif type(session).__name__ == "Session16":
        chunks = wires16.groups(session, part_entries, _DELTA_BATCH, f"{project.wire}:delta_seconds={float(delta_seconds):.17g}:parts=",
                                wires16.MOVE_WIRE, order=wires16.move_order(mode, delta_seconds))
    else:
        chunks = list(_groups(part_entries, f"{op}:{project.wire}:delta_seconds={float(delta_seconds):.17g}:parts=",
                              project.supports(_DYNAMIC_PARTS)))

    def build(field: Callable[[str], str]) -> str:
        if scoped_slip:
            return f"{_SLIP_RETAIN}:{project.wire}:mutation_request_id={field('mutation_request_id')}"
        return "retain_midi_part_geometry"

    # In a Session16 these operations are immediate, even inside cubase_batch.
    # Record each confirmation before anything can overwrite its _targets.
    # The 15 transaction path still owns its own dependency chain and settlement.
    from ..core.prewrite_refusals import PreWriteRefusal
    split16 = len(chunks) > 1 and type(session).__name__ == "Session16"
    immediate16: list[dict] = []
    confirmed16: list[dict] = []
    count16 = 0
    sent: list[tuple] = []
    prev = None
    for index, chunk in enumerate(chunks):
        head = beat_heads[index] if beat_shift is not None else f"{project.wire}:delta_seconds={float(delta_seconds):.17g}:parts="
        wire = f"{op}:{head}{';'.join(chunk)}"
        try:
            reply = txn.queued_write(session, wire, checkpoint, after=prev)
            pre = txn.pre_retain(session, reply, build)
        except (BridgeError, PreWriteRefusal) as exc:
            if isinstance(exc, PreWriteRefusal) and not split16:
                raise
            out.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
            if split16:
                if isinstance(exc, PreWriteRefusal):
                    out.update(error=f"Cubase refused {mode} chunk {len(immediate16)+1} ({exc.code}). {exc.hint}",
                               submitted=False)
                elif getattr(exc,"outcome",None)=="not_submitted":
                    out.update(submitted=False)
                else:
                    out.update(result_unknown=True,do_not_replay=True,automatic_retry_allowed=False)
                immediate16.append(dict(request_id=out["request_id"],requested=len(chunk),confirmed=0))
            break
        prev = reply
        if beat_shift is not None and not split16 and pre is None:
            from ..core.host16_outcomes import uncertain
            if uncertain(reply):
                out.update(request_id=str(reply.get("id")), result_unknown=True, do_not_replay=True,
                           automatic_retry_allowed=False, error=reply.get("error") or
                           "Cubase did not confirm the submitted Part changes. Do not replay.")
                break
        if split16 and pre is None:
            # No queued transaction: the previous wire has really run. A late
            # rejection belongs only to this chunk, never to the earlier ones.
            step: dict = {}
            from ..core.host16_outcomes import uncertain
            try:
                if uncertain(reply):
                    step.update(request_id=str(reply.get("id")), result_unknown=True, do_not_replay=True,
                                automatic_retry_allowed=False, error=reply.get("error") or
                                "Cubase did not confirm the submitted Part changes. Do not replay.")
                    settled16 = False
                else:
                    settled16 = _settle_delta(session, project, reply, None, mode, scoped_slip, step)
            except PreWriteRefusal as exc:
                step.update(error=f"Retain of {mode} chunk {len(immediate16)+1} refused ({exc.code}). {exc.hint}",
                            request_id=str(reply.get("id")),retain_request_id=str(exc.request_id))
                _pending_geometry(step,reply,exc.reply)
                settled16 = False
            targets16 = step.pop("_targets", [])
            stayed16 = settled16 or step.get("applied") is True and step.get("receipt_pending") is True
            if stayed16:
                count16 += len(chunk)
                confirmed16.extend(targets16 if settled16 else step.get("submitted_targets") or [])
            immediate16.append(dict(requested=len(chunk), confirmed=len(chunk) if stayed16 else 0,
                                    **{k:step[k] for k in ("request_id","retain_request_id","receipt_pending",
                                                            "recording_note","outcome") if k in step}))
            if not settled16:
                out.update(step)
                if reply.get("submitted") is False:
                    out["submitted"] = False
                break
            for key in ("request_id","retain_request_id","recording_note","undo_steps"):
                if key in step:
                    out.setdefault(key,step[key])
            continue
        sent.append((reply, pre, len(chunk)))
        if pre is None:  # the write already ran (no transaction): settle before the next chunk
            if not _settle_delta(session, project, reply, None, mode, scoped_slip, out):
                sent.pop()  # already settled, never repeat a failed finalization
                break
            sent[-1] = (reply, _SETTLED, len(chunk))
    done = count16
    targets: list = confirmed16
    for reply, pre, n in sent:
        if pre is not _SETTLED and not _settle_delta(session, project, reply, pre, mode, scoped_slip, out):
            break
        if "error" in out:
            break
        done += n
        targets += out.pop("_targets", [])
    out.pop("_targets", None)
    if len(chunks) > 1:
        out.update(chunks=len(chunks), parts_moved=done)
        if immediate16:
            out.update(chunk_receipts=immediate16)
            if "error" in out:
                if "submitted" in out:
                    out["failed_chunk_submitted"]=out.pop("submitted")
                out.update(failed_chunk=len(immediate16), targets=wires16.as_asked(targets,[p.ref for p in parts]),
                           parts_not_sent=sum(map(len,chunks[len(immediate16):])))
                if "retain_request_id" not in immediate16[-1]:
                    out.pop("retain_request_id",None)
                if out.get("result_unknown"):
                    out["failed_chunk_outcome"]="unknown"
                elif out.get("failed_chunk_submitted") is False:
                    out["failed_chunk_outcome"]="not_submitted"
                if done:
                    if out.get("outcome") in (None,"not_applied","not_submitted"):
                        out.update(outcome="partially_applied")
                    out.update(do_not_replay=True,automatic_retry_allowed=False,retryable=False)
                    out["error"] += f" {done} of {len(parts)} Parts confirmed. Do not replay the entire batch."
            elif all(row.get("outcome")=="applied" for row in immediate16):
                out["outcome"]="applied"
        elif "error" in out and done:
            out["error"] += f" {done} of {len(parts)} parts were already moved and stay."
    if "error" not in out and done == len(parts):
        out.update(targets=wires16.as_asked(targets, [p.ref for p in parts]) if type(session).__name__ == "Session16" else targets,
                   status="applied")
        if absolute_seconds is not None and len(targets)==1:
            key="accepted_content_origin_seconds" if mode=="slip" else "accepted_start_seconds"
            if type(targets[0].get(key)) in (float,int):
                out["accepted_seconds"]=targets[0][key]
    if beat_shift is not None:
        for target in out.get("targets") or ():
            if isinstance(target, dict) and target.get("part_id") in wanted:
                target["requested_delta_seconds"] = wanted[target["part_id"]]
    return result


def _pending_geometry(out: dict, reply: dict, kept=None) -> None:
    """A verified submission and an unconfirmed receipt are separate facts.
    Legacy bridges can still request a retain during the take."""
    if reply.get("submitted") is True and reply.get("effect_verified") is True and not txn.rolled_back(reply):
        out.update(outcome="applied_pending", applied=True, receipt_pending=True,
                   automatic_retry_allowed=False, retryable=False)
        if isinstance(kept,dict) and kept.get("error"):
            out["retain_error"]=kept["error"]
        if reply.get("targets"):
            out["submitted_targets"]=reply["targets"]


def _settle_delta(session: MailboxSession, project: Project, reply, pre, mode: str, scoped_slip: bool, out: dict) -> bool:
    """Verify one chunk's write and keep it (its retain ran in the same transaction, or is sent now)."""
    try:
        txn.force(reply)
    except BridgeError as exc:
        out.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return False
    req_id = str(reply.get("id"))
    out.setdefault("request_id", req_id)
    take = txn.settle_take(reply, out, matches=(not scoped_slip or pre is not None
                                                or reply.get("mutation_request_id") == req_id))
    if take:
        if take == "applied":
            out["_targets"] = reply.get("targets") or []
            out["status"] = "incomplete"  # the whole request is applied only after its last chunk
        return take == "applied"
    retain_cmd, undo_cmd = "retain_midi_part_geometry", "undo_midi_part_geometry"
    if scoped_slip and reply.get("submitted") is True:
        control = f"{project.wire}:mutation_request_id={reply.get('mutation_request_id') or req_id}"
        retain_cmd, undo_cmd = f"{_SLIP_RETAIN}:{control}", f"{_SLIP_UNDO}:{control}"
        if pre is None and reply.get("mutation_request_id") != req_id:
            out["error"] = "Cubase did not bind the submitted slip to the original request."
            return False
    if txn.outcome_unknown(reply):
        out["error"] = txn.unknown_text(reply)
        return False
    if txn.rolled_back(reply):
        out["error"] = (reply.get("error") or f"Cubase refused batch MIDI part {mode}") + \
            " The tool call was rolled back as one transaction: no part moved."
        return False
    if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True:
        if reply.get("submitted") is True and reply.get("undo_available") is True and not txn.retained(pre):
            try:
                undone = session.call(undo_cmd, writes=True)
                if undone.get("ok") is True and undone.get("receipt_preserved") is True:
                    session.call(retain_cmd, writes=True)
            except BridgeError:
                pass
        out["error"] = reply.get("error") or f"Cubase did not verify batch MIDI part {mode}."
        return False
    try:
        kept = txn.retain_now(session, pre, retain_cmd)
    except BridgeError as exc:
        out.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Batch {mode} succeeded (request {req_id}), but retain failed: {exc}",
        )
        _pending_geometry(out,reply)
        return False
    if kept.get("id") is not None:
        out.setdefault("retain_request_id", str(kept["id"]))
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        out["error"] = kept.get("error") or "Batch part edit succeeded, but receipt was not released."
        _pending_geometry(out,reply,kept)
        return False
    out["_targets"] = reply.get("targets") or []
    return True


# ---------------------------------------------------------------------------
# f994+ Native MIDI Part Glue and Headless Single-Part SMF Export / Import
# ---------------------------------------------------------------------------

def supports_midi_part_glue(project: Project) -> bool:
    return all(project.supports(op) for op in ("glue_midi_parts", "retain_midi_parts_glue", "undo_midi_parts_glue"))


def supports_smf_headless_io(project: Project) -> bool:
    return all(
        project.supports(op)
        for op in (
            "export_midi_file_headless",
            "import_midi_file_headless",
            "retain_midi_file_import",
            "undo_midi_file_import",
        )
    )


GLUE_MAX_PER_EXCHANGE = 64


def glue_midi_parts(
    session: MailboxSession,
    project: Project,
    parts: list[Part],
    hwnd: str,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Glue 2..64 selected same-track MIDI parts together (build 32: 64 per exchange) and retain the receipt."""
    if not 2 <= len(parts) <= GLUE_MAX_PER_EXCHANGE:
        raise ValueError(f"Provide 2..{GLUE_MAX_PER_EXCHANGE} unique same-track MIDI parts per native glue.")
    if len({p.ref for p in parts}) != len(parts):
        raise ValueError("Each MIDI part may appear at most once in a glue request.")

    targets_wire = ";".join(f"{p.path}@{p.ref}" for p in parts)
    wire = f"glue_midi_parts:{project.wire}:hwnd={hwnd}:targets={targets_wire}"
    result: dict = {
        "project_id": project.id,
        "source_part_ids": [p.id for p in parts],
        "merged_part_id": None,
        "status": "incomplete",
    }
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    req_id = str(reply["id"])
    result["request_id"] = req_id
    if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True:
        if reply.get("submitted") is True and reply.get("undo_available") is True:
            try:
                session.call("undo_midi_parts_glue", writes=True)
                session.call("retain_midi_parts_glue", writes=True)
            except BridgeError:
                pass
        result["error"] = reply.get("error") or "Cubase did not verify gluing the MIDI parts."
        return result

    try:
        kept = session.call("retain_midi_parts_glue", writes=True)
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"MIDI parts glued (request {req_id}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "MIDI parts glued, but receipt was not released."
        return result

    merged_ref = reply.get("merged_Part_id")
    result.update(
        merged_part_id=f"{project.id}.{merged_ref}" if isinstance(merged_ref, str) else None,
        preserved_stored_event_count=reply.get("preserved_stored_event_count"),
        status="applied",
    )
    return result


def _validate_smf_path_hex(path_str: str) -> str:
    clean = path_str.strip()
    if not clean:
        raise ValueError("SMF file path must be non-empty.")
    lower = clean.lower()
    if not (lower.endswith(".mid") or lower.endswith(".midi")):
        raise ValueError("SMF file path must end with .mid or .midi.")
    raw = clean.encode("utf-8")
    if b"\x00" in raw:
        raise ValueError("SMF file path must not contain NUL bytes.")
    return raw.hex()


def _private_smf_destination16(path):
    from ..core.host16_contract import sandbox_path
    configured = sandbox_path()
    if not configured:
        return
    from pathlib import Path
    root = Path(configured)
    target = Path(path)
    if not (root.is_absolute() and root.is_dir() and target.is_absolute()
            and target.parent.resolve().is_relative_to(root.resolve())):
        raise ValueError("The MIDI export destination is outside the configured Cubase 16 sandbox "
                         "or its folder is unavailable. No file was written.")


def export_midi_part_smf(
    session: MailboxSession,
    part: Part,
    dest_path: str,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Headlessly export one MIDI Part's stored events to a new Type 0 480-PPQN .mid file (f994+; refuses overwrite)."""
    on16 = getattr(type(session), "part_content16", False) is True
    # A 16 file root can be bound without a trial stamp. Both its scoped
    # writer and the ordinary decoder accept this separator. Keep the original
    # reply spelling, including the old trial client's normalized echo.
    wire_path = dest_path.replace("/", "\\") if on16 else dest_path
    if on16 and (getattr(getattr(session, "only", None), "status", None) or {}).get("trial") is True:
        dest_path = wire_path
    dest_hex = _validate_smf_path_hex(wire_path)
    if on16:
        _private_smf_destination16(dest_path.strip())
    wire = (
        f"export_midi_file_headless:{part.project.wire}:{part.selector()}"
        f":dest_path_utf8_hex={dest_hex}"
    )
    reply = session.call(wire, writes=True, checkpoint=checkpoint)
    if on16:
        report = wires16.export_result(session, part, dest_path, reply)
        if report is not None:
            return report
    if reply.get("ok") is not True or reply.get("effect_verified") is not True or reply.get("file_published") is not True:
        err = reply.get("error")
        pre_write = False
        if on16 and isinstance(reply, dict):
            from ..core import host16_contract as _c16, host16_outcomes as _o16
            pre_write = (
                reply.get("ok") is False
                and reply.get("submitted") is False
                and reply.get("project_touched") is False
                and reply.get("conversion_fault") is not True
                and reply.get("write_level_consumed") is not True
                and reply.get("file_published") is not True
                and reply.get("effect_verified") is not True
                and reply.get("stage_cleanup_failed") is not True
                and not _o16.uncertain(reply)
                and not _c16.executed(reply)
            )
        raise BridgeError(
            err if err else "Cubase could not export the MIDI Part to SMF.",
            outcome="not_submitted" if pre_write else None,
            request_id=reply.get("id"),
        )
    return {
        "part_id": part.id,
        "dest_path": dest_path,
        "request_id": str(reply["id"]),
        "status": "applied",
        "after": reply.get("after"),
    }


def _smf_conflict(reply, part, track, ids):
    # 15 exports a flat import receipt, 16 also includes the underlying edit.
    # Missing optional fields on a previous bridge do not amount to a contradiction.
    rid = reply.get("id")
    if type(rid) not in (int, str) or not str(rid) or str(reply.get("mutation_request_id")) != str(rid):
        return "mutation_request_id"
    if ("part_id" in reply and reply["part_id"] not in (part.ref, part.id)):
        return "part_id"
    if "source_track" in reply and (type(reply["source_track"]) is not int or reply["source_track"] != track):
        return "source_track"
    if ids is not None and (not isinstance(ids, list) or not ids or
                            not all(isinstance(x, str) and x for x in ids) or len(set(ids)) != len(ids)):
        return "after.new_event_ids"
    edit = reply.get("edit", {})
    if not isinstance(edit, dict):
        return "edit"
    for row in (reply, edit):
        for key in ("ok", "submitted", "effect_verified", "independent_fresh_readback"):
            if key in row and row[key] is not True:
                return key
        for key in ("state_unknown", "result_unknown", "restored_by_owned_undo", "rolled_back",
                    "take_effect_unknown", "cubase_did_not_apply_while_recording"):
            if row.get(key) is True:
                return key
    if "new_event_ids" in edit and edit["new_event_ids"] != ids:
        return "edit.new_event_ids"
    # A 16 SMF import only inserts. Both lists come from the same native vector,
    # so agreeing IDs alone cannot detect a common truncation. Compare the two
    # independent Part counts when present. Older flat 15 replies omit them.
    if "events_before" in edit and "events_after" in edit:
        before, after = edit["events_before"], edit["events_after"]
        if (type(before) is not int or type(after) is not int or before < 0 or not isinstance(ids, list)
                or after - before != len(ids)):
            return "edit.event_count_delta"
    # Some replies include counts from both the import vector and the
    # independent Part frames. Even the delta itself can have been clipped.
    # A missing optional observation on an older bridge is not evidence of failure.
    if isinstance(ids, list):
        for field in ("rows", "inserted"):
            if field in edit and (type(edit[field]) is not int or edit[field] != len(ids)):
                return "edit." + field
        for when in ("before", "after"):
            frame = edit.get("part_" + when)
            count = "events_" + when
            if isinstance(frame, dict) and "events" in frame and (
                    type(frame["events"]) is not int or frame["events"] < 0
                    or count in edit and frame["events"] != edit[count]):
                return "edit.part_" + when + ".events"
    proof = edit.get("part_verification")
    if isinstance(proof, dict):
        for key in ("all_primary_events", "same_part_binding"):
            if proof.get(key) is False:
                return "edit.part_verification." + key
    if "receipt" in edit:
        ticket = edit["receipt"]
        if ticket is not None:
            if (not isinstance(ticket, dict) or type(ticket.get("serial")) is not int or
                    ticket["serial"] <= 0 or ticket["serial"] != reply.get("receipt_id")):
                return "edit.receipt.serial"
        elif reply.get("receipt_id"):
            return "edit.receipt"
    if "history_ownership" in edit and edit["history_ownership"] is not reply.get("history_ownership"):
        return "edit.history_ownership"
    if "part_id" in edit and edit["part_id"] not in (part.ref, part.id):
        return "edit.part_id"
    return None


def _smf_hold(result, receipt_id, *, pending=None, unknown=False):
    result.update(do_not_replay=True, automatic_retry_allowed=False)
    if type(receipt_id) is int and receipt_id > 0:
        result["receipt_id"] = receipt_id
        result["receipt_pending"] = pending
    if unknown:
        result.update(outcome="unknown", result_unknown=True)
    else:
        result.update(outcome="applied", effect_verified=True)


def import_smf_into_part(
    session: MailboxSession,
    part: Part,
    source_path: str,
    project_tick: int,
    *,
    source_track: int = 0,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Headlessly import one PPQN SMF track into an existing unshared MIDI Part at project_tick and retain (f994+)."""
    if type(source_track) is not int or source_track < 0:
        raise ValueError("source_track must be a non-negative integer (0-based MTrk index).")
    if type(project_tick) is not int or not 0 <= project_tick < (1 << 53):
        raise ValueError("project_tick must be a non-negative integer < 2^53.")
    src_hex = _validate_smf_path_hex(source_path)

    wire = (
        f"import_midi_file_headless:{part.project.wire}:{part.selector()}"
        f":source_track={source_track}:project_tick={project_tick}:source_path_utf8_hex={src_hex}"
    )
    result: dict = {
        "part_id": part.id,
        "source_path": source_path,
        "source_track": source_track,
        "project_tick": project_tick,
        "status": "incomplete",
    }
    try:
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    req_id = reply.get("id")
    result["request_id"] = None if req_id is None else str(req_id)
    mut_id = reply.get("mutation_request_id")
    rec_id = reply.get("receipt_id")
    after = reply.get("after")
    ids = after.get("new_event_ids") if isinstance(after, dict) else None
    if reply.get("ok") is True:
        mismatch = _smf_conflict(reply, part, source_track, ids)
        if not mismatch:
            for name in ("ignored_lyric_event_count", "ignored_text_event_count"):
                if type(reply.get(name)) is int and 0 <= reply[name]:
                    result[name] = reply[name]
        if mismatch:
            _smf_hold(result, rec_id, unknown=True)
            result.update(error=f"Conflicting SMF import receipt ({mismatch}). Inspect the Part before changing it.",
                          receipt_conflict=mismatch, observed={k: reply[k] for k in
                            ("part_id", "source_track", "mutation_request_id", "submitted", "state_unknown",
                             "effect_verified", "history_ownership", "restored_by_owned_undo") if k in reply})
            if isinstance(ids, list):
                result["observed"]["new_event_ids"] = ids
            edit = reply.get("edit")
            if isinstance(edit, dict):
                seen = result["observed"]
                seen.update({k: reply[k] for k in ("receipt_id", "source_ppqn", "source_sha256", "recording",
                            "independent_fresh_readback", "project_touched", "undo_bracket") if k in reply})
                seen.update({k: edit[k] for k in ("events_before", "events_after", "rows", "inserted",
                                                       "part_verification") if k in edit})
                for when in ("before", "after"):
                    frame = edit.get("part_" + when)
                    if isinstance(frame, dict) and "events" in frame:
                        seen["part_" + when + "_events"] = frame["events"]
                if isinstance(edit.get("receipt"), dict):
                    seen["edit_receipt_serial"] = edit["receipt"].get("serial")
                seen["received_id_count"] = len(ids) if isinstance(ids, list) else None
                # Preserve both observations if only one list was clipped. Avoid duplicating
                # a large vector when the two lists agree but the independent delta conflicts.
                if isinstance(edit.get("new_event_ids"), list) and edit["new_event_ids"] != ids:
                    seen["edit_new_event_ids"] = edit["new_event_ids"]
                result["error"] += " Do not replay this import."
            return result
    if txn.take_reply(reply):
        if txn.settle_take(reply, result, matches=(
                str(mut_id) == str(req_id) and reply.get("independent_fresh_readback") is True
                and not reply.get("restored_by_owned_undo") and isinstance(ids, list) and bool(ids))):
            if result["status"] == "applied":
                result.update(source_ppqn=reply.get("source_ppqn"), source_sha256=reply.get("source_sha256"),
                              ignored_meta_event_count=reply.get("ignored_meta_event_count"), new_event_ids=ids)
            return result
    if (reply.get("recording") is True and reply.get("submitted") is True
            and reply.get("history_ownership") is False):
        # R11 omitted the take proof and event IDs even if the import succeeded.
        result.update(outcome="unknown", result_unknown=True, undo_steps=0, do_not_replay=True,
                      automatic_retry_allowed=False, error="SMF import submitted during recording. The bridge did not prove the result. "
                            "Read the Part before attempting another import.")
        return result
    if (
        reply.get("ok") is not True
        or reply.get("submitted") is not True
        or reply.get("effect_verified") is not True
        or reply.get("history_ownership") is not True
        or str(mut_id) != str(req_id)
        or type(rec_id) is not int
        or rec_id <= 0
    ):
        err = reply.get("error")
        result["error"] = err if err else "Cubase did not verify headless SMF import."
        result["restored_by_owned_undo"] = bool(reply.get("restored_by_owned_undo"))
        if (reply.get("state_unknown") is True or reply.get("result_unknown") is True
                or reply.get("submitted") is True and not result["restored_by_owned_undo"]):
            _smf_hold(result, rec_id, unknown=True)
        return result

    result.update(source_ppqn=reply.get("source_ppqn"), source_sha256=reply.get("source_sha256"),
                  ignored_meta_event_count=reply.get("ignored_meta_event_count"), new_event_ids=ids or [])
    try:
        kept = session.call(
            f"retain_midi_file_import:{part.project.wire}:mutation_request_id={mut_id}:receipt_id={rec_id}",
            writes=True,
        )
    except (BridgeError, ModalDialogUp, OSError) as exc:
        _smf_hold(result, rec_id, pending=getattr(exc, "outcome", None) == "not_submitted" or None)
        rid = getattr(exc, "request_id", None)
        result.update(retain_request_id=str(rid) if rid is not None else None,
                      error=f"SMF imported (request {req_id}), but release failed: {exc}")
        if isinstance(exc, ModalDialogUp):
            result.update(retain_blocked="modal_dialog_open", modal_windows=exc.dialogs)
        return result
    result["retain_request_id"] = str(kept["id"]) if kept.get("id") is not None else None
    if (kept.get("ok") is not True or kept.get("owned_receipt_released") is not True
            or kept.get("retained_effect_verified") is False or kept.get("history_undo_executed") is True):
        disputed = kept.get("history_undo_executed") is True or kept.get("retained_effect_verified") is False
        _smf_hold(result, rec_id, pending=True if kept.get("owned_receipt_released") is False else None,
                  unknown=disputed)
        result["error"] = kept.get("error") or "The effect and release of the SMF import receipt could not both be confirmed."
        return result
    result["status"] = "applied"
    return result
