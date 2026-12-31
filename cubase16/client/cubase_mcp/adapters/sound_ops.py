"""Save an Instrument track's current sound as a .vstpreset snapshot (deploy 27, proven live on Retrologue and Serum 2).

capture (instrument_preset_state, durable archive of the full component+controller state) -> settle keep=1 (no state
setter is called: the current state is the captured one) -> archive frame -> standard .vstpreset. Loading the file
back uses the existing load_instrument_preset (capture -> apply_dirty -> inspect -> settle).
"""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
import uuid

from ..core.host import Project
from ..core.mailbox import BridgeError, MailboxSession
from ..core.state_snapshot import first_archive_file, snapshot_to_vstpreset

CAPTURE_REFUSALS = {
    "stable_full_restorable_state_and_formal_processor_FUID_required":
        "this instrument's state cannot be captured",
    "stopped_transport_required_for_initial_Instrument_state_diagnostic": "the transport is running; stop it first",
    "only_exact_same_target_original_Instrument_load_and_preset_receipts_allowed":
        "another Cubase operation on this instrument is still pending",
    "exact_original_pending_Instrument_state_receipt_required":
        "another instrument-state operation is still pending in Cubase",
}


_CAPTURE_CONFLICTS = {
    "exact_original_pending_Instrument_state_receipt_required",
    "only_exact_same_target_original_Instrument_load_and_preset_receipts_allowed",
}


def pending(reply: dict) -> bool:
    """A competing capture, including older bridges which supplied only the error code."""
    error = str(reply.get("error") or "")
    if error in _CAPTURE_CONFLICTS or "receipt_pending" in error:
        return True
    rid = reply.get("receipt_id")
    own = reply.get("ok") is True and type(rid) is int and rid > 0
    return not own and (reply.get("receipt_pending") is True or bool(reply.get("pending_receipt"))
                        or type(rid) is int and rid > 0)


def capture_unknown(reply: dict) -> bool:
    """Capture alone cannot call a state setter. Never settle a contradictory or unowned id."""
    if (any(reply.get(k) is True for k in ("result_unknown", "state_unknown", "execution_unknown",
            "submitted_result_unknown", "unconfirmed", "state_setter_called", "mutation_submitted"))
            or reply.get("outcome") in ("unknown", "result_unknown", "applied_pending", "submitted_incomplete")
            or reply.get("status") in ("unknown", "unconfirmed", "queued", "applied_pending")
            or reply.get("do_not_replay") is True and not pending(reply)):
        return True
    rid = reply.get("receipt_id")
    if reply.get("ok") is True:
        return (type(rid) is not int or rid <= 0 or bool(reply.get("error"))
                or reply.get("receipt_pending") is False or reply.get("receipt_created") is False
                or reply.get("receipt_settled") is True or reply.get("action", "capture") != "capture")
    # A bare pending bit with no cause could be this attempt. Keep it unresolved.
    return (reply.get("receipt_created") is True or pending(reply) and not reply.get("error"))


def capture_blocked(out: dict, reply: dict, *, after_input: bool = False) -> bool:
    """Report contention or uncertainty before assigning a local receipt for cleanup."""
    unknown, conflict = capture_unknown(reply), pending(reply)
    if (not unknown and not conflict and reply.get("error") == "instrument_owner_changed_before_capture"
            and reply.get("ok") is False and not reply.get("submitted")):
        out.update(status="incomplete", reason="instrument_owner_changed",
                   outcome="changed_after_load" if after_input else "not_submitted", written=after_input,
                   request_id=str(reply.get("id")), native_error=reply["error"],
                   do_not_replay=True, automatic_retry_allowed=False,
                   error="The instrument instance changed before state capture.")
        if reply.get("client_refusal"):
            out.pop("native_error", None)
            out.update(request_id=None, client_error=reply["error"], error=reply["detail"])
        if after_input:
            out.update(name_capture_request_id=out["request_id"], preset_identity_confirmed=False)
        else:
            out.update(file_submitted=False)
        return True
    if not (unknown or conflict):
        return False
    error = reply.get("error") or "instrument_state_capture_unconfirmed"
    out.update(status="incomplete" if unknown or after_input else "busy",
               outcome="unknown" if unknown else "changed_after_load" if after_input else "not_submitted",
               do_not_replay=True, automatic_retry_allowed=False, native_error=error,
               error=CAPTURE_REFUSALS.get(error, error), reason="capture_unconfirmed" if unknown else "instrument_state_busy")
    if conflict:
        out.update(busy=True, receipt_pending=True)
    if unknown:
        out["result_unknown"] = True
    if after_input:
        out.update(written=True, name_capture_request_id=str(reply.get("id")), preset_identity_confirmed=False)
    else:
        out.update(request_id=str(reply.get("id")), file_submitted=False, written=False)
    return True


def _hex(path: Path) -> str:
    return "".join(f"{ord(c):04x}" for c in str(path))


def _wire(action: str, project: Project, track_ref: str, receipt: int = 0, archive_hex: str = "-", keep: int = 0) -> str:
    return (f"instrument_preset_state:action={action}:{project.wire}:track_ref={track_ref}:receipt={receipt}"
            f":path_hex=-:file_sha256=-:archive_hex={archive_hex}:keep={keep}")


def capture_instrument_snapshot(
    session: MailboxSession,
    project: Project,
    track_ref: str,
    archive_root: Path,
    out_file: Path,
    *,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    """Write the instrument's current state to `out_file` (.vstpreset). Never changes the instrument."""
    run = (Path(archive_root) / f"snapshot-{uuid.uuid4().hex[:12]}").resolve()
    run.mkdir(parents=True, exist_ok=True)
    out: dict = {"status": "incomplete", "track_ref": track_ref}
    cap = session.call(_wire("capture", project, track_ref, archive_hex=_hex(run)), writes=True, checkpoint=checkpoint)
    out["capture_request_id"] = str(cap.get("id"))
    if capture_blocked(out, cap):
        return out
    receipt = cap.get("receipt_id")
    if cap.get("ok") is not True or type(receipt) is not int or receipt <= 0:
        code = cap.get("error") or "capture_refused"
        out.update(status="refused", error=f"Nothing was changed: {CAPTURE_REFUSALS.get(code, code)}.", native_error=code)
        return out
    try:
        settled = session.call(_wire("settle", project, track_ref, receipt=receipt, keep=1), writes=True)
    except BridgeError as exc:
        out.update(error=f"State captured (receipt {receipt}) but releasing it failed: {exc}", receipt_id=receipt)
        return out
    if settled.get("ok") is not True or settled.get("receipt_settled") is not True or settled.get("component_setState_calls"):
        out.update(error=settled.get("error") or "Cubase did not release the snapshot receipt.", receipt_id=receipt)
        return out
    snap = snapshot_to_vstpreset(first_archive_file(run, receipt), out_file)
    if snap["component_sha256"] != cap.get("original_component_sha256"):
        Path(snap["path"]).unlink(missing_ok=True)
        out.update(error="The archived state does not match the state Cubase reported; no snapshot kept.")
        return out
    out.update(status="saved", snapshot=snap, plugin_class_id=snap["class_id"], instrument_changed=False)
    # Build 28: component-only plug-ins (no controller state) and plug-ins whose state differs on every read are
    # captured too; say so, because loading such a snapshot back is verified differently (or not possible).
    state = {k: cap[k] for k in ("controller_state", "state_unstable") if k in cap}
    if state:
        out["plugin_state"] = state
    return out
