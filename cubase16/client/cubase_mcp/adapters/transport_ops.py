"""Extended transport, markers (legacy slots + f994+ native Marker Tracks CRUD), history, Undo/Redo, and MIDI routing."""

from __future__ import annotations

from collections.abc import Callable
from math import isfinite
import re
from time import monotonic, sleep
from typing import TYPE_CHECKING, Any, Literal, NotRequired, TypedDict
from urllib.parse import quote

from ..core import transaction as txn
from ..core.history_entries import describe_top, token
from ..core.mailbox import BridgeError, MailboxSession
from ..core.prewrite_refusals import PreWriteRefusal, is_prewrite_refusal
from ..core.transport import TransportResult, _read as read_native_transport, transport as core_transport

if TYPE_CHECKING:
    from ..core.host import Project

ExtendedTransportAction = Literal[
    "status",
    "play",
    "stop",
    "return_to_zero",
    "step_bar_forward",
    "step_bar_back",
    "goto_end",
    "to_left_locator",
    "to_right_locator",
    "locate_next_marker",
    "locate_prev_marker",
    "locate_marker",
    "toggle_cycle",
    "toggle_metronome",
]
DirectTransportAction = Literal["set_position", "set_locators"]
MarkerType = Literal["position", "cycle"]

_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_INSPECT_TRANSPORT_POSITIONS = "inspect_native_transport_positions"
_MARKER_SETTLE_TOLERANCE = 1e-6
_GUARD_UNKNOWN = "invalid_scoped_playback_request"  # a bridge that lacks a guarded selector: nothing written
_MARKER_CRUD_OPS = ("inspect_marker_tracks", "create_marker", "edit_marker", "delete_marker", "retain_marker_edit", "undo_marker_edit")

# Verified non-modal Transport commands allowed by command_dispatch.inc.
_DISPATCH_TRANSPORT: dict[str, tuple[str, str, bool]] = {
    # action -> (category, command, expects_cursor_move)
    "step_bar_forward": ("Transport", "Step Bar", True),
    "step_bar_back": ("Transport", "Step Back Bar", True),
    "goto_end": ("Transport", "Goto End", True),
    "to_left_locator": ("Transport", "To Left Locator", True),
    "to_right_locator": ("Transport", "To Right Locator", True),
    "locate_next_marker": ("Transport", "Locate Next Marker", True),
    "locate_prev_marker": ("Transport", "Locate Previous Marker", True),
    "toggle_cycle": ("Transport", "Cycle", False),
    "toggle_metronome": ("Transport", "Metronome On", False),
}


class ExtendedTransportResult(TypedDict):
    action: str
    status: Literal["observed", "unchanged", "applied", "queued", "unconfirmed"]
    playing: bool
    recording: bool
    position_seconds: float
    position: NotRequired[str | None]
    bar: NotRequired[int | None]
    beat: NotRequired[int | None]
    tick: NotRequired[int | float | None]
    bpm: NotRequired[float | None]
    marker_slot: NotRequired[int]
    target_seconds: NotRequired[float]
    position_before_seconds: NotRequired[float]
    position_before_request_id: NotRequired[str]
    position_readback_request_id: NotRequired[str]
    request_id: NotRequired[str]
    note: NotRequired[str]
    project_id: NotRequired[str]
    cycle_enabled: NotRequired[bool]
    cycle_before: NotRequired[bool]
    cycle_before_request_id: NotRequired[str]
    cycle_readback_request_id: NotRequired[str]
    metronome_enabled: NotRequired[bool]
    metronome_before: NotRequired[bool]
    metronome_before_request_id: NotRequired[str]
    metronome_readback_request_id: NotRequired[str]
    flag_observation: NotRequired[dict]


class ProjectHistoryState(TypedDict):
    undo_available: bool
    redo_available: bool
    inhibited_or_active_group: bool
    undo_top: NotRequired[dict]
    redo_top: NotRequired[dict]
    step_label: NotRequired[str | None]
    step_was_ours: NotRequired[bool | None]


class ProjectUndoRedoResult(TypedDict):
    action: Literal["undo", "redo"]
    status: Literal["applied", "queued", "refused", "unconfirmed"]
    before: ProjectHistoryState
    after: ProjectHistoryState
    request_id: NotRequired[str]
    error: NotRequired[str]
    step_label: NotRequired[str | None]
    step_was_ours: NotRequired[bool | None]
    step_entry: NotRequired[str | None]
    note: NotRequired[str]
    automatic_retry_allowed: NotRequired[bool]


def supports_marker_tracks_crud(project: Project) -> bool:
    return all(project.supports(op) for op in _MARKER_CRUD_OPS)


def _dispatch_command(
    session: MailboxSession,
    category: str,
    command: str,
    checkpoint: Callable[[], None] | None = None,
) -> dict:
    wire = f"dispatch_command:{quote(category, safe='')}|{quote(command, safe='')}"
    reply = session.call(wire, writes=True, checkpoint=checkpoint)
    if reply.get("ok") is not True or reply.get("queued") is not True:
        raise BridgeError(
            reply.get("error") or f"Cubase refused command {category}|{command}.",
            request_id=reply.get("id"),
        )
    return reply


# Both public 1.3 releases read roll times into the punch fields. Match
# exact build IDs only. New frames identify the actual reader themselves.
_LEGACY_ROLL_READERS = ("186d9d44222d88f8", "580fc50bdfcf5aca", "ef3463de75536e95")
_PUNCH_NATIVE = "native_punch_in_out"
_PUNCH_REFUSALS = {
    "unlinked_punch_points_cannot_be_preserved":
        "The bridge could not ensure independent Punch points would stay put. No locator edit was sent.",
    "linked_punch_seconds_outside_native_bounds":
        "The linked Punch points cannot take the requested locator times. No locator edit was sent.",
}


def _position_snapshot(row, project):
    if not isinstance(row, dict):
        return row
    out = dict(row)
    build = getattr(project, "build_id", None)
    if build in _LEGACY_ROLL_READERS:
        out.update(punch_reader="legacy_pre_post_roll",
                   punch_warning="This older bridge reports pre/post-roll in the Punch fields. Check Punch in Cubase.")
    elif build == "971ac8701910c2fe":
        out.setdefault("punch_reader", _PUNCH_NATIVE)
    elif "punch_reader" not in out and ("punch_in_seconds" in out or "punch_out_seconds" in out):
        out["punch_warning"] = "Unidentified reader. Some older bridges report pre/post-roll here. Check Punch in Cubase."
    return out


def _locator_receipt(result):
    """Compare only the native observations of this command. Never change links, Punch or rolls."""
    before, after = result.get("before"), result.get("after")
    observed = result.get("punch_points")
    result["punch_points"] = "unverified"
    code = result.get("error")
    if result.get("status") == "refused" and isinstance(code, str) and code in _PUNCH_REFUSALS:
        result.update(punch_points="not_submitted", outcome="not_submitted", automatic_retry_allowed=False,
                      hint=_PUNCH_REFUSALS[code] + " Check transport_read().locators_and_punch.")
        return result
    # 16 can report the intermediate Punch move and an in-command restoration.
    # A 15-style comparison of the endpoints alone loses that information.
    # A missing link flag is not an observation. An explicit False means only that
    # the link state is unreadable. The host may still have read both Punch positions.
    link_read = result.get("punch_link_state_read")
    if (type(link_read) is bool and
            observed in ("restored", "not_restored", "unchanged", "unknown", "followed_the_locators")):
        result.update(punch_points=observed, punch_points_source="native_locator_receipt")
        if not link_read:
            result["punch_link_status"] = "unknown"
        if observed == "not_restored" and result["status"] in ("applied", "unchanged"):
            result.update(status="unconfirmed", effect_verified=False, automatic_retry_allowed=False,
                          error=code or "punch_points_moved_not_restored")
        return result
    if not all(isinstance(s, dict) and s.get("punch_reader") == _PUNCH_NATIVE
               and type(s.get("punch_linked_to_cycle")) is bool
               and all(type(s.get(k)) in (int, float) and isfinite(s[k]) for k in (
                   "punch_in_seconds", "punch_out_seconds", "left_seconds", "right_seconds"))
               for s in (before, after)):
        return result
    linked = before["punch_linked_to_cycle"]
    old = before["punch_in_seconds"], before["punch_out_seconds"]
    observed = after["punch_in_seconds"], after["punch_out_seconds"]
    follows = observed == (after["left_seconds"], after["right_seconds"])
    if linked != after["punch_linked_to_cycle"]:
        state = "link_changed"
    elif observed == old and (not linked or follows or result["status"] == "unchanged"):
        state = "unchanged"
    elif linked and follows:
        state = "followed_locators"
    else:
        state = "unexpected_change"
    if state in ("link_changed", "unexpected_change"):
        result.update(status="unconfirmed", effect_verified=False, automatic_retry_allowed=False,
                      error=result.get("error") or "locator_punch_readback_conflict",
                      hint="Punch or its link differs from the expected state. Check the actual points in before and after.")
    result["punch_points"] = state
    return result


def read_native_transport_positions(session: MailboxSession, project: Project, *,
                                     frame: dict | None = None) -> dict[str, Any] | None:
    """Read scoped positions and any available transport flags."""
    if not project.supports(_INSPECT_TRANSPORT_POSITIONS):
        return None
    if frame is not None:
        try:
            after, _ = _qualify_transport_snapshot(frame, project)
        except BridgeError:
            pass  # Missing or mismatched optional batch data: use the scoped standalone reader.
        else:
            if "metronome_enabled" not in after or type(after["metronome_enabled"]) is bool:
                return _position_snapshot(after, project)
    reply = session.call(f"{_INSPECT_TRANSPORT_POSITIONS}:{project.wire}")
    return _position_reply(reply, project)


def _position_reply(reply, project):
    if reply.get("ok") is not True or not isinstance(reply.get("after"), dict):
        return None
    after = dict(reply["after"])
    if "metronome_enabled" in after:
        try:
            _qualify_transport_snapshot(reply, project, require_flag="metronome_enabled")
        except BridgeError:
            after.pop("metronome_enabled")
    return _position_snapshot(after, project)


def _qualify_transport_snapshot(
    reply: dict, project: Project, *, require_flag: str | None = None, submitted: bool = False,
) -> tuple[dict, str]:
    after = reply.get("after")
    request_id = reply.get("id")
    if (reply.get("ok") is not True or reply.get("read_only") is not (not submitted)
            or reply.get("verified") is not True or reply.get("readback_observed") is not True
            or reply.get("submitted") is not submitted or reply.get("pid") != project.pid
            or reply.get("thread") != project.thread or reply.get("build_id") not in (None, project.build_id)
            or any(key in reply and reply[key] != project.root for key in ("expected_root", "active_root"))
            or type(request_id) is not int or request_id <= 0 or not isinstance(after, dict)
            or any(type(after.get(key)) is not bool for key in ("playing", "recording"))
            or (require_flag is not None and type(after.get(require_flag)) is not bool)
            or type(after.get("position_seconds")) not in (int, float)
            or not isfinite(after["position_seconds"])):
        raise BridgeError(reply.get("error") or "Cubase could not verify transport state on the intended project.",
                          request_id=request_id)
    if reply.get("transport_tick_ms") is not None:
        from ..core import cooperation
        if turn := cooperation.current():
            turn.remember_running(project, reply)
    return after, str(request_id)


def _read_scoped_transport_snapshot(
    session: MailboxSession, project: Project, *, require_flag: str | None = None,
) -> tuple[dict, str]:
    return _qualify_transport_snapshot(
        session.call(f"{_INSPECT_TRANSPORT_POSITIONS}:{project.wire}"), project, require_flag=require_flag,
    )


def _toggle_scoped_transport_flag(
    session: MailboxSession, project: Project, flag: Literal["cycle", "metronome"],
    checkpoint: Callable[[], None] | None,
) -> ExtendedTransportResult:
    action = f"toggle_{flag}"
    field = f"{flag}_enabled"
    category, command, _ = _DISPATCH_TRANSPORT[action]
    before, before_id = _read_scoped_transport_snapshot(session, project, require_flag=field if flag == "cycle" else None)
    enabled = before.get(field)
    if enabled is not None and type(enabled) is not bool:
        raise BridgeError(f"Cubase did not return a valid {flag} flag.", request_id=int(before_id))
    reply = _dispatch_command(session, category, command, checkpoint)
    result: ExtendedTransportResult = {
        "action": action, "status": "queued" if enabled is None else "unconfirmed", "project_id": project.id,
        "request_id": str(reply["id"]), "playing": before["playing"], "recording": before["recording"],
        "position_seconds": before["position_seconds"],
    }
    if enabled is None:
        result["note"] = f"Cubase queued {command}. The active bridge did not report a qualified {flag} state."
        sleep(0.08)
        try:
            after, _ = _read_scoped_transport_snapshot(session, project)
        except BridgeError:
            return result
        result.update(playing=after["playing"], recording=after["recording"], position_seconds=after["position_seconds"])
        return result
    result.update({
        f"{flag}_before": enabled, f"{flag}_before_request_id": before_id,
        "note": (f"Cubase queued {command}. A flip on the original project was not confirmed. "
                 f"Read {flag} state before submitting another toggle."),
    })

    # The native command is queued. Poll the original project's native snapshot
    # only. A read or ownership failure ends verification of this dispatch.
    deadline = monotonic() + 0.6
    for attempt in range(6):
        try:
            after, after_id = _read_scoped_transport_snapshot(session, project, require_flag=field)
        except BridgeError:
            break
        if after_id in (before_id, result["request_id"]):
            break
        result.update({
            "playing": after["playing"], "recording": after["recording"], "position_seconds": after["position_seconds"],
            f"{flag}_readback_request_id": after_id,
        })
        result["flag_observation"] = {"flag": field, "value": after[field], "changed": after[field] is not enabled,
                                      "request_id": after_id}
        if after[field] is not enabled:
            result.update({"status": "applied", field: after[field]})
            result.pop("note")
            return result
        if attempt == 5 or monotonic() >= deadline:
            break
        sleep(0.06)
    if "flag_observation" in result:
        result.update(automatic_retry_allowed=False,
                      note=f"Cubase queued {command}. Last observation on the original project: {field}={enabled}. "
                           "The command may still be pending. Read current state before another toggle.")
    return result


def _marker_slot_position(session: MailboxSession, project: Project, marker_slot: int) -> float | None:
    if not project.supports("inspect_marker_tracks"):
        return None
    tracks = read_marker_tracks(session, project)["tracks"]
    if len(tracks) != 1:
        return None
    matches = [marker for marker in tracks[0]["markers"]
               if marker.get("type") == "position" and marker.get("marker_id") == marker_slot]
    if len(matches) != 1:
        return None
    seconds = matches[0].get("start_seconds")
    return float(seconds) if type(seconds) in (int, float) and isfinite(seconds) else None


def _confirm_marker_position(
    session: MailboxSession, project: Project, marker_slot: int,
    before: dict, before_id: str, reply: dict,
) -> ExtendedTransportResult:
    position = before["position_seconds"]
    result: ExtendedTransportResult = {
        "action": "locate_marker", "status": "unconfirmed", "project_id": project.id,
        "marker_slot": marker_slot, "request_id": str(reply["id"]),
        "playing": before["playing"], "recording": before["recording"], "position_seconds": position,
        "position_before_seconds": position, "position_before_request_id": before_id,
        "note": ("Cubase could not confirm the marker location on the intended project. "
                 "Read the current transport before dispatching again."),
    }
    outcome = reply.get("outcome")
    verification = reply.get("verify")
    if (reply.get("pid") != project.pid or reply.get("thread") != project.thread
            or reply.get("build_id") not in (None, project.build_id) or reply.get("slot") != marker_slot
            or reply.get("category") != "Transport" or reply.get("commands_executed") is not True
            or reply.get("dispatched") is not True or outcome not in ("landed", "unchanged_at_target")
            or not isinstance(verification, dict) or verification.get("read_back_ok") is not True
            or verification.get("settled") is not True):
        return result

    # The native marker probe can finish before its queued command moves the cursor.
    # Read only the original project's transport and never dispatch again during verification.
    deadline = monotonic() + 0.6
    try:
        for attempt in range(6):
            after, after_id = _read_scoped_transport_snapshot(session, project)
            result.update(playing=after["playing"], recording=after["recording"],
                          position_seconds=after["position_seconds"], position_readback_request_id=after_id)
            if before["playing"] or after["playing"] or after["recording"]:
                return result
            if abs(after["position_seconds"] - position) > _MARKER_SETTLE_TOLERANCE:
                result["status"] = "applied"
                result.pop("note")
                return result
            if attempt == 5 or monotonic() >= deadline:
                break
            sleep(0.06)
        if outcome == "unchanged_at_target":
            target = _marker_slot_position(session, project, marker_slot)
            if (target is not None and abs(target - position) <= _MARKER_SETTLE_TOLERANCE
                    and abs(target - after["position_seconds"]) <= _MARKER_SETTLE_TOLERANCE):
                result["status"] = "unchanged"
                result.pop("note")
    except BridgeError:
        pass
    return result


def set_transport_seconds(
    session: MailboxSession,
    project: Project,
    action: DirectTransportAction,
    *,
    seconds: float | None = None,
    left_seconds: float | None = None,
    right_seconds: float | None = None,
    checkpoint: Callable[[], None] | None = None,
    stopped_at: float | None = None,
) -> dict:
    if action == "set_position":
        if seconds is None or not isfinite(seconds) or left_seconds is not None or right_seconds is not None:
            raise ValueError("set_position requires just one finite seconds value.")
        operation, fields = "set_transport_position", f"seconds={seconds:.17g}"
    else:
        if (
            seconds is not None
            or left_seconds is None
            or right_seconds is None
            or not isfinite(left_seconds)
            or not isfinite(right_seconds)
            or left_seconds > right_seconds
        ):
            raise ValueError("set_locators requires finite seconds with left_seconds <= right_seconds.")
        operation, fields = "set_transport_locators", f"left_seconds={left_seconds:.17g}:right_seconds={right_seconds:.17g}"
    # Round 5. Inside a batch whose last trusted native reading was "stopped at
    # X", let the bridge compare X itself right before its write. The explicit
    # stopped_at of the Stop -> Move -> Resume fallback is unchanged.
    from ..core import cooperation
    turn = cooperation.current()
    if (action == "set_locators" and stopped_at is None and hasattr(type(session), "bound_project16")
            and getattr(type(checkpoint), "preflight_range_locators16", False) is True
            and turn is not None and (not turn.takeover or turn.transport_taken)):
        # Only the 16 range selector supplies this preflight. It compares the
        # exact locator & punch snapshot, not the playhead. Leave the shared
        # Turn intact for all later operations, especially transport controls.
        turn = None
    if turn is not None and turn.takeover:
        return {**turn.hand_back("transport_control", turn.takeover), "action": action, "project_id": project.id}
    if stopped_at is None:
        supports = getattr(project, "supports", None)
        if turn is not None:
            stopped_at = turn.stopped_guard()
            if stopped_at is not None and not (callable(supports) and supports("set_transport_playback")):
                return {**turn.hand_back("transport_control", "native_guard_unsupported"),
                        "action": action, "project_id": project.id}
        if stopped_at is None:
            turn = None
    if stopped_at is not None:
        guard = "position_if_stopped" if action == "set_position" else "locators_if_stopped"
        operation = f"set_transport_playback:{guard}={stopped_at:.17g}"
    command = f"{operation}:{project.wire}:{fields}"

    def taken(before, text):
        """Reason if the native refusal shows the user's transport, else None."""
        if isinstance(before, dict):
            if before.get("recording") is True:
                return "recording_started_during_batch"
            if before.get("playing") is True:
                return "playback_changed_during_batch"
            if type(before.get("position_seconds")) in (int, float) and before["position_seconds"] != stopped_at:
                return "playhead_moved_while_stopped"
        for code in ("transport_changed_after_stop", "transport_active_project_unavailable_or_changed",
                     "transport_local_owner_or_state_changed", "transport_precondition_changed"):
            if code in text:
                return code
        return None

    try:
        reply = session.call(command, writes=True, checkpoint=checkpoint)
    except PreWriteRefusal as error:
        if (action != "set_locators" or error.code not in _PUNCH_REFUSALS
                or error.reply.get("ok") is not False or error.reply.get("error") != error.code
                or error.reply.get("submitted") is not False or error.reply.get("result_unknown")
                or error.reply.get("host_fault")):
            raise
        reply = dict(error.reply, id=error.request_id)
    except BridgeError as error:
        if turn is not None and error.outcome == "not_submitted":
            if _GUARD_UNKNOWN in str(error):
                return {**turn.hand_back("transport_control","native_guard_unsupported"), "action":action,
                        "project_id":project.id, "guard_request_id":str(error.request_id)}
            if reason := taken(None, str(error)):
                return {**turn.hand_back("transport_control", reason), "action": action, "project_id": project.id,
                        "guard_request_id": str(error.request_id) if error.request_id is not None else None}
        return {
            "action": action,
            "project_id": project.id,
            "status": "unconfirmed" if error.outcome == "unknown" else "refused",
            **({"result_unknown":True,"automatic_retry_allowed":False} if error.outcome=="unknown" else {}),
            "request_id": str(error.request_id) if error.request_id is not None else None,
            "error": str(error),
        }
    if turn is not None and reply.get("ok") is not True and reply.get("submitted") is False:
        if reply.get("error") == _GUARD_UNKNOWN:
            return {**turn.hand_back("transport_control","native_guard_unsupported"), "action":action,
                    "project_id":project.id, "guard_request_id":str(reply.get("id"))}
        # Refused before the write. If the refusal shows the user's transport,
        # this is a handover, not a reason to stop, move and resume.
        if reason := taken(reply.get("before"), str(reply.get("error") or "")):
            return {**turn.hand_back("transport_control", reason), "action": action, "project_id": project.id,
                    "guard_request_id": str(reply.get("id")), "before": reply.get("before")}
    verified = reply.get("ok") is True and reply.get("effect_verified") is True
    if verified and reply.get("transport_tick_ms") is not None:
        if active_turn := cooperation.current():
            if hasattr(type(session), "bound_project16"):
                from ..core.host16_reads import remember_transport_edit
                remember_transport_edit(active_turn, project, reply, action, seconds, left_seconds, right_seconds)
            else:
                active_turn.remember_running(project, reply)
    submitted = reply.get("submitted") is True
    status = ("applied" if submitted else "unchanged") if verified else ("unconfirmed" if submitted else "refused")
    result = {
        "action": action,
        "project_id": project.id,
        "request_id": str(reply["id"]) if reply.get("id") is not None else None,
        "status": status,
        "effect_verified": verified,
        **({"result_unknown":True,"automatic_retry_allowed":False} if submitted and not verified else {}),
        "before": _position_snapshot(reply.get("before"), project),
        "after": _position_snapshot(reply.get("after"), project),
        "error": reply.get("error"),
        # 16: what became of the punch points when the locators were set
        **{key: reply[key] for key in ("punch_points", "punch_points_note", "punch_link_state_read",
                          "punch_restore_calls", "punch_points_after_locator_write") if key in reply},
    }
    return _locator_receipt(result) if action == "set_locators" else result


def restore_view_locators(session, project, change, checkpoint=None):
    """Restore the temporary zoom range only while our own locator snapshot is still current."""
    from ..core import batch_scope
    def leave(reason):
        return dict(status="not_submitted", error=reason, automatic_retry_allowed=False)
    if change.get("project_id") != project.id:
        return leave("project_changed_during_zoom")
    prior, sent = change.get("before"), change.get("after")
    if not isinstance(prior, dict) or not isinstance(sent, dict):
        return leave("zoom_locator_readback_unavailable")
    left, right = prior.get("left_seconds"), prior.get("right_seconds")
    if not all(type(v) in (int, float) and isfinite(v) for v in (left, right)) or left > right:
        return leave("prior_locator_range_unavailable")
    if not project.supports(_INSPECT_TRANSPORT_POSITIONS):
        return leave("locator_readback_unavailable")
    with batch_scope.fresh_reads():
        frame = session.call(f"{_INSPECT_TRANSPORT_POSITIONS}:{project.wire}", defer=False)
        now, _ = _qualify_transport_snapshot(frame, project)
    keys = ("left_seconds", "right_seconds", "punch_in_seconds", "punch_out_seconds",
            "punch_linked_to_cycle", "playing", "recording", "cycle_enabled")
    if (now["recording"] or not now["playing"] and now["position_seconds"] != sent.get("position_seconds")
            or any(sent.get(key) is None or now.get(key) != sent[key] for key in keys)):
        return leave("locator_or_transport_changed_during_zoom")
    result = set_transport_seconds(session, project, "set_locators", left_seconds=left, right_seconds=right,
                                   checkpoint=checkpoint)
    after = result.get("after")
    if result.get("status") in ("applied", "unchanged") and (not isinstance(after, dict)
            or after.get("left_seconds") != left or after.get("right_seconds") != right):
        result.update(status="unconfirmed", error="restore_locator_readback_mismatch",
                      effect_verified=False, automatic_retry_allowed=False)
    return result


def _inspect_expected_stop(session, project, expected, target, checkpoint=None):
    """A read-only snapshot, scoped like the conditional playback writer."""
    from ..core import batch_scope
    with batch_scope.fresh_reads():
        frame = session.call(f"inspect_transport_playback:{target}:{project.wire}",
                             checkpoint=checkpoint, defer=False)
    state, rid = _qualify_transport_snapshot(frame, project)
    if (frame.get("active_root") != project.root or frame.get("target") != target
            or frame.get("recovered_from_archive") or state.get("position_unit") != "seconds"):
        raise BridgeError("No current playback observation for this project.", request_id=int(rid))
    if state["recording"]:
        reason = "recording_started_during_batch"
    elif state["playing"]:
        reason = "playback_changed_during_batch"
    elif expected is not None and state["position_seconds"] != expected:
        reason = "transport_changed_after_stop"
    else:
        reason = None
    return frame, state, reason


def scoped_playback(
    session: MailboxSession, project: Project, action: Literal["play", "stop"],
    checkpoint: Callable[[], None] | None = None, *,
    pause_for_move: bool = False, resume_at: float | None = None,
    meter_anchor: tuple[int, float, bool, float, float] | None = None,
) -> tuple[ExtendedTransportResult, dict | None]:
    """The native UI handler owns the final predicate and dispatch. Never send a second command."""
    from ..core import batch_scope
    from ..core.mailbox import _note_transport

    args = f"{action}:{project.wire}"
    from ..core import cooperation
    turn = cooperation.current()
    on16 = hasattr(type(session), "bound_project16")
    if (on16 and turn and turn.watch and (turn.transport_taken or turn.takeover == "active_project_changed")
            and action == "stop" and meter_anchor is None):
        return {**turn.hand_back("transport_control", turn.takeover), "action": action, "project_id": project.id}, None
    was_rolling = turn.running_sample if on16 and turn and turn.watch and action == "play" else None
    # The native predicate is checked again at dispatch after command lookup.
    # A batch which saw non-recording playback must not end a new recording.
    protected_stop = (action == "stop" and turn is not None and turn.recording is False
                      and turn.playing is True)
    if (action == "stop" and not pause_for_move and turn is not None and turn.watch
            and turn.recording is False and turn.playing is False):
        # A repeated Stop after a stopped snapshot must not end new playback
        # (or disarm a recording that started while we were waiting).
        before_id = turn.state_id
        try:
            frame, state, reason = _inspect_expected_stop(session, project, turn.stopped_guard(), "stop", checkpoint)
            if frame["id"] <= before_id:
                raise BridgeError("The playback observation predates the stopped sample.", request_id=frame["id"])
        except BridgeError:
            turn.takeover = turn.takeover or "stop_observation_unavailable"
            turn.refresh = True
            raise
        if reason or turn.takeover:
            return {**turn.hand_back("transport_control",turn.takeover or reason), "action":"stop",
                    "project_id":project.id, "guard_request_id":str(frame["id"])}, None
        turn.stopped_sample = (project.id, state["position_seconds"], frame["id"])
        return dict(action="stop",status="unchanged",recording=False,playing=False,
                    position_seconds=state["position_seconds"]), frame.get("time_grid")
    # A batch may have no transport read between a long edit and Stop.
    # Use the native sample from its last Play or observation, in the same
    # command as Stop. A direct user-requested Stop remains unconditional.
    guarded_pause = pause_for_move and meter_anchor is None and hasattr(type(session), "bound_project16")
    rolling = turn.running_sample if protected_stop and (not pause_for_move or guarded_pause) and meter_anchor is None else None
    if rolling is not None:
        if rolling[0] != project.id:
            turn.changed_project()
            return {**turn.hand_back("transport_control", turn.takeover), "action": action, "project_id": project.id}, None
        meter_anchor = rolling[2]
    if meter_anchor is not None:
        tick, at, cycle, left, right = meter_anchor
        if (action != "stop" or type(tick) is not int or tick <= 0 or type(cycle) is not bool
                or not all(isfinite(x) for x in (at, left, right))):
            raise BridgeError("Invalid audition transport observation. No command sent.")
        selector = f"stop_after_sample={tick},{at:.17g},{int(cycle)},{left:.17g},{right:.17g}"
    elif pause_for_move or protected_stop:
        selector = "stop_for_move"
    elif resume_at is not None:
        selector = f"play_after_move={resume_at:.17g}"
    else:
        selector = action
        # Round 5. A batch that last trusted "stopped at X" starts playback only
        # if the bridge still finds exactly that, checked at its dispatch.
        # A direct Play, or one without such a reading, stays a plain Play.
        guard = turn.stopped_guard() if action == "play" and turn is not None else None
        if guard is not None:
            selector = f"play_after_move={guard:.17g}"
    started = monotonic()

    def send(name: str) -> dict:
        return session.call(f"set_transport_playback:{name}:{project.wire}", writes=True, defer=False,
                            checkpoint=checkpoint)

    # Never downgrade an unsupported guarded command to an unguarded write.
    conditional = selector == "stop_for_move" or selector.startswith(("play_after_move=", "stop_after_sample="))
    handoff = (turn is not None and conditional and resume_at is None
               and (not pause_for_move or (guarded_pause and rolling is not None))
               and (rolling is not None or meter_anchor is None))

    def rejected(frame):
        return (handoff and frame.get("error") == "transport_precondition_changed"
                and is_prewrite_refusal("set_transport_playback", frame))

    def returned(rid):
        return {**turn.hand_back("transport_control", "transport_precondition_changed"),
                "action": action, "project_id": project.id,
                **({"guard_request_id": str(rolling[1])} if rolling else {}),
                **({"request_id": str(rid)} if rid is not None else {})}, None

    try:
        first = send(selector)
    except PreWriteRefusal as error:
        if rejected(error.reply):
            return returned(error.request_id)
        raise
    except BridgeError as error:
        if rolling and error.outcome == "not_submitted" and "transport_precondition_changed" in str(error):
            return returned(error.request_id)
        if turn is not None and conditional and error.outcome == "not_submitted":
            for reason in (_GUARD_UNKNOWN, "transport_precondition_changed", "transport_active_project_unavailable_or_changed"):
                if reason in str(error):
                    turn.takeover = turn.takeover or ("native_guard_unsupported" if reason == _GUARD_UNKNOWN else reason)
                    turn.refresh = True
                    break
        raise
    if (turn is not None and first.get("error") == "transport_active_project_unavailable_or_changed"
            and is_prewrite_refusal("set_transport_playback", first)):
        # The dispatch did not find the document. Drop the old time anchor
        # without retrying against whichever project is now current.
        turn.changed_project()
        return {**turn.hand_back("transport_control", turn.takeover), "action": action, "project_id": project.id,
                **({"request_id": str(first["id"])} if first.get("id") is not None else {})}, None
    if rejected(first):
        return returned(first.get("id"))
    if (turn is not None and conditional
            and first.get("submitted") is False and first.get("error")==_GUARD_UNKNOWN):
        turn.takeover = turn.takeover or "native_guard_unsupported"
        turn.refresh = True
    request_id = first.get("id")
    sent = first.get("submitted")
    if first.get("ok") is not True:
        if turn is not None and first.get("submitted") is False and first.get("error") in (
                "transport_precondition_changed","transport_active_project_unavailable_or_changed"):
            turn.takeover = turn.takeover or first["error"]
            turn.refresh = True
        refused = (not first.get("result_unknown") and first.get("outcome") != "unknown"
                   and not first.get("receipt_pending") and not first.get("receipt_id")
                   and not first.get("submit_count") and not first.get("effect_verified")
                   and sent is not True and first.get("accepted") is not True and
                   (sent is False or (first.get("write_attempted") is False
                    and (first.get("executed") is False or (first.get("mutation_submitted") is False
                         and first.get("refusal_stage") == "not_submitted")))))
        raise BridgeError(first.get("error") or "Cubase did not confirm the transport command.",
                          outcome="not_submitted" if refused else "unknown", request_id=request_id)

    def verify_scope(reply: dict) -> None:
        if (reply.get("active_root") != project.root or reply.get("target") != action
                or reply.get("pid") != project.pid or reply.get("thread") != project.thread
                or reply.get("build_id") not in (None, project.build_id)):
            raise BridgeError(reply.get("error") or "Playback no longer matches the requested project.")

    def observe(reply: dict, write: bool = False) -> tuple[dict, bool]:
        verify_scope(reply)
        state, _ = _qualify_transport_snapshot(reply, project, submitted=write)
        if state.get("position_unit") != "seconds":
            raise BridgeError("Cubase did not report a position in seconds.")
        # The generic write header describes Record before dispatch. The
        # verified nested state describes the transport after Stop.
        _note_transport(state)
        reached = state["playing"] if action == "play" else not state["playing"] and not state["recording"]
        return state, reached

    try:
        verify_scope(first)
        completed = first.get("completed")
        if (type(request_id) is not int or request_id <= 0 or type(sent) is not bool
                or first.get("accepted") is not sent or first.get("same_project") is not True
                or first.get("read_only") is not (not sent)
                or type(completed) is not bool or first.get("requires_status_poll") is not (not completed)
                or (not sent and not completed)):
            raise BridgeError("Inconsistent playback dispatch evidence.")
        frame = first
        if first.get("readback_observed") is True:
            state, reached = observe(first, write=sent)
            if completed != reached:
                raise BridgeError("Playback confirmation and observed state disagree.")
        elif (completed or first.get("readback_observed") is not False
              or first.get("verified") is not False or first.get("after") is not None):
            raise BridgeError("Missing playback evidence.")
        if not completed:
            # Account for time already spent in the command and each exchange.
            # A missing initial snapshot gets an immediate independent read.
            deadline = monotonic() + .9
            periods = (.042, .048, .054, .062, .075, .100, .140, .185)
            delay = .040 - (monotonic() - started) if first["readback_observed"] else 0.
            for attempt in range(len(periods) + 1):
                if delay > 0:
                    sleep(delay)
                if checkpoint is not None:
                    checkpoint()
                started = monotonic()
                with batch_scope.fresh_reads():
                    frame = session.call(f"inspect_transport_playback:{args}", defer=False)
                state, completed = observe(frame)
                if completed or attempt == len(periods):
                    break
                now = monotonic()
                delay = max(.008, periods[attempt] - (now - started))
                if now + delay >= deadline:
                    break
    except BridgeError as exc:
        raise BridgeError(f"Cubase playback could not be confirmed. {exc}",
                          outcome="unknown" if sent is not False else "not_submitted",
                          request_id=request_id) from exc

    out: ExtendedTransportResult = {
        "action": action, "status": ("applied" if completed else "unconfirmed") if sent else "unchanged",
        "playing": state["playing"], "recording": state["recording"],
        "position_seconds": float(state["position_seconds"]),
    }
    if sent:
        out["request_id"] = str(request_id)
    if not completed:
        out.update(result_unknown=True,automatic_retry_allowed=False)
        out["note"] = "Cubase accepted the command. The original transport transition could not be verified."
    if (was_rolling and was_rolling[0] == project.id and sent and completed and resume_at is None
            and not turn.takeover and not state["recording"]):
        turn.running_sample = was_rolling
        turn.takeover = "playback_changed_during_batch"
        turn.refresh = True
    if (completed and action == "stop" and not pause_for_move and turn is not None
            and turn.watch and not turn.takeover):
        turn.stopped_sample = (project.id, state["position_seconds"], frame["id"])
    grid = frame.get("time_grid")
    return out, grid if isinstance(grid, dict) and grid.get("ok") is True else None


def playback_move_fallback(
    session: MailboxSession, project: Project, action: DirectTransportAction, original: dict,
    targets: dict, checkpoint: Callable[[], None] | None,
) -> dict:
    """A refused in-play move may be retried once, only while we still own the stop."""
    from ..core import cooperation
    turn = cooperation.current()

    def handed_back() -> str | None:
        return turn.takeover if turn is not None else None

    # Round 5. Stop -> Move -> Resume is three host commands. None of them is
    # sent once this batch has returned control. Sent ones are reported as sent.
    if original.get("deferred_by_user_activity") is True or handed_back():
        return original
    # A Punch-preservation or bounds refusal has nothing to do with playback.
    # Stopping cannot remedy it and could strand the user's transport stopped.
    if action == "set_locators" and (original.get("automatic_retry_allowed") is False
                                     or original.get("error") in _PUNCH_REFUSALS):
        return original
    before = original.get("before")
    if isinstance(before, dict) and (before.get("playing") is not True or before.get("recording") is not False):
        return original
    if not isinstance(before, dict) and original.get("error") != "transport_not_stopped":
        return original

    def failure(exc: BridgeError) -> dict:
        return {"status": exc.outcome, "error": str(exc),
                "request_id": None if exc.request_id is None else str(exc.request_id)}

    try:
        pause, _ = scoped_playback(session, project, "stop", checkpoint, pause_for_move=True)
    except BridgeError as exc:
        uncertain = exc.outcome == "unknown"
        return {**original, "playback_pause": failure(exc), "not_sent":["move","resume"],
                **({"result_unknown":True,"unknown_request_id":failure(exc)["request_id"],
                    "automatic_retry_allowed":False} if uncertain else {}),
                "status": "unconfirmed" if uncertain else original["status"]}
    if cooperation.paused(pause) and hasattr(type(session), "bound_project16"):
        return {**pause, "action": action, "playback_pause": pause, "not_sent": ["move", "resume"]}
    if pause["status"] != "applied" or pause["playing"] or pause["recording"]:
        return {**original, "status": "unconfirmed", "playback_pause": pause,
                "not_sent":["move","resume"], "automatic_retry_allowed":False,
                **({"result_unknown":True,"unknown_request_id":pause.get("request_id")} if pause.get("result_unknown") else {})}
    if reason := handed_back():
        # Our Stop took effect and stays. The move and the resume were never sent.
        return {**original, "playback_pause": pause, "stopped_to_move_and_resumed_playback": False,
                "status":"partial","automatic_retry_allowed":False,
                "handed_back": reason, "not_sent": ["move", "resume"]}
    moved = set_transport_seconds(session, project, action, checkpoint=checkpoint,
                                  stopped_at=pause["position_seconds"], **targets)
    if moved.get("deferred_by_user_activity") is True:
        # Stop already took effect. Only the guarded position write was refused.
        return dict(status="partial",action=action,project_id=project.id,playback_pause=pause,move=moved,
                    stopped_to_move_and_resumed_playback=False,handed_back=handed_back(),
                    automatic_retry_allowed=False,not_sent=["move","resume"])
    moved.update(playback_pause=pause, stopped_to_move_and_resumed_playback=False)
    # No speculative restart after a failed/unknown move or a manual transport takeover.
    after = moved.get("after")
    if (moved.get("status") not in ("applied", "unchanged") or not isinstance(after, dict)
            or after.get("playing") is not False or after.get("recording") is not False
            or type(after.get("position_seconds")) not in (int, float) or not isfinite(after["position_seconds"])):
        moved.update(not_sent=["resume"], automatic_retry_allowed=False)
        return moved
    if reason := handed_back():
        moved.update(handed_back=reason, not_sent=["resume"], automatic_retry_allowed=False)
        return moved
    try:
        resumed, _ = scoped_playback(session, project, "play", checkpoint, resume_at=after["position_seconds"])
    except BridgeError as exc:
        moved["playback_resume"] = failure(exc)
        moved["automatic_retry_allowed"] = False
        if exc.outcome == "unknown":
            moved.update(result_unknown=True, unknown_request_id=moved["playback_resume"]["request_id"])
        elif exc.outcome == "not_submitted":
            moved.update(not_sent=["resume"])
        if handed_back():
            moved["handed_back"] = handed_back()
    else:
        moved["playback_resume"] = resumed
        if resumed.get("result_unknown"):
            moved.update(result_unknown=True,unknown_request_id=resumed.get("request_id"),automatic_retry_allowed=False)
        moved["stopped_to_move_and_resumed_playback"] = (
            resumed["status"] == "applied" and resumed["playing"] and not resumed["recording"])
    return moved


def _located(action, project, snapshot, rid, target):
    if (not snapshot["playing"] and not snapshot["recording"]
            and abs(snapshot["position_seconds"] - target) <= _MARKER_SETTLE_TOLERANCE):
        return {"action": action, "project_id": project.id, "status": "unchanged",
                "position_before_request_id": rid, "position_readback_request_id": rid,
                "position_seconds": snapshot["position_seconds"], "target_seconds": target,
                "playing": False, "recording": False}
    return None


def _locator_command(session, project, action, cat, cmd, checkpoint):
    before, rid = _read_scoped_transport_snapshot(session, project)
    key = "left_seconds" if action == "to_left_locator" else "right_seconds"
    target = before.get(key)
    if type(target) not in (float, int) or not isfinite(target):
        return None
    if (unchanged := _located(action, project, before, rid, target)) is not None:
        return unchanged
    # The stock command follows the actual locator, even if edited between
    # observation and dispatch. Don't equate normal playback motion with a jump.
    start = monotonic()
    reply = _dispatch_command(session, cat, cmd, checkpoint)
    out = {"action": action, "project_id": project.id, "request_id": str(reply["id"]),
           "position_before_seconds": before["position_seconds"], "position_before_request_id": rid,
           "target_seconds": target, "status": "queued"}
    try:
        from ..core import batch_scope
        for _ in range(12):
            with batch_scope.fresh_reads():
                after, aid = _read_scoped_transport_snapshot(session, project)
            out.update(position_readback_request_id=aid, **{k:after[k] for k in ("position_seconds","playing","recording")})
            if abs(after.get(key, target) - target) > _MARKER_SETTLE_TOLERANCE:
                out.update(status="unconfirmed", note="The locator moved during dispatch. Check the cursor before another jump.")
                break
            dt = monotonic()-start
            pos = after["position_seconds"]
            if after["playing"] or before["playing"]:
                # Readback may be slightly past the target. Only certify a
                # discontinuity; an already approaching playhead is ambiguous.
                if (after["playing"] and before["playing"] and
                    target - 0.025 <= pos <= target + dt + 0.025 and
                    (pos < before["position_seconds"] - 0.025 or
                     pos > before["position_seconds"] + dt + 0.025)):
                    out["status"] = "applied"
                    break
                if not after["playing"] or not before["playing"] or dt >= .18:
                    break
            elif abs(pos-target) <= _MARKER_SETTLE_TOLERANCE:
                out["status"] = "applied"
                break
            if dt >= .6:
                break
            sleep(.04)
    except BridgeError as exc:
        out.update(status="unconfirmed", note=str(exc))
    if out["status"] != "applied":
        out.update(automatic_retry_allowed=False)
    return out


def extended_transport(
    session: MailboxSession,
    action: ExtendedTransportAction,
    *,
    marker_slot: int | None = None,
    checkpoint: Callable[[], None] | None = None,
    expected_root: str | None = None,
    project: Project | None = None,
) -> ExtendedTransportResult:
    """Execute core or extended Transport actions and read back the live transport state."""
    if action in ("toggle_cycle", "toggle_metronome") and project is not None and project.supports(_INSPECT_TRANSPORT_POSITIONS):
        flag = "cycle" if action == "toggle_cycle" else "metronome"
        if expected_root is not None and project.root != expected_root:
            raise BridgeError(f"The {flag} transport scope differs from the intended project.")
        return _toggle_scoped_transport_flag(session, project, flag, checkpoint)
    if action in ("status", "play", "stop", "return_to_zero"):
        core: TransportResult = core_transport(session, action, checkpoint, expected_root=expected_root)
        out: ExtendedTransportResult = {
            "action": core["action"],
            "status": core["status"],
            "playing": core["playing"],
            "recording": core["recording"],
            "position_seconds": core["position_seconds"],
        }
        if "request_id" in core:
            out["request_id"] = core["request_id"]
        if "reason" in core:
            out["note"] = core["reason"]
        return out

    if action == "locate_marker":
        if type(marker_slot) is not int or not 1 <= marker_slot <= 9:
            raise ValueError("action='locate_marker' requires marker_slot from 1 to 9.")
        if project is not None and project.supports(_INSPECT_TRANSPORT_POSITIONS):
            if expected_root is not None and project.root != expected_root:
                raise BridgeError("The marker transport scope differs from the intended project.")
            baseline = _read_scoped_transport_snapshot(session, project)
        else:
            baseline = None
        # If this is an unambiguous, stopped transport, the native position
        # operation includes the project and stopped-cursor guards. The active
        # marker track / playing semantics otherwise belong to Cubase's command.
        if baseline is not None and project is not None and not (baseline[0]["playing"] or baseline[0]["recording"]):
            try:
                target = _marker_slot_position(session, project, marker_slot)
            except BridgeError:
                target = None
            if target is not None and target >= 0:
                before, rid = baseline
                unchanged = _located(action, project, before, rid, target)
                if unchanged is not None:
                    return dict(unchanged, marker_slot=marker_slot)
                if project.supports("set_transport_playback"):
                    from ..core import cooperation
                    # In a cooperative batch use the turn's own anchor. It may
                    # predate this read and must not be silently reset.
                    turn = cooperation.current()
                    moved = set_transport_seconds(session, project, "set_position", seconds=target,
                                                  checkpoint=checkpoint,
                                                  stopped_at=before["position_seconds"] if turn is None else None)
                    observed = moved.get("after") or {}
                    return {**moved, "action": action, "marker_slot": marker_slot,
                            "position_before_seconds": before["position_seconds"],
                            "position_before_request_id": rid, "target_seconds": target,
                            **{key: observed[key] for key in ("playing", "recording", "position_seconds") if key in observed}}
        reply = session.call(f"marker_locate:slot={marker_slot}", writes=True, checkpoint=checkpoint)
        if reply.get("ok") is not True:
            raise BridgeError(reply.get("error") or f"Could not locate marker slot {marker_slot}.", request_id=reply.get("id"))
        if baseline is not None and project is not None:
            before, before_id = baseline
            return _confirm_marker_position(session, project, marker_slot, before, before_id, reply)
        state = read_native_transport(session)
        outcome = reply.get("outcome")
        status: Literal["applied", "unchanged", "unconfirmed"] = (
            "applied" if outcome == "landed" else "unchanged" if outcome == "unchanged_at_target" else "unconfirmed"
        )
        res: ExtendedTransportResult = {
            "action": action,
            "status": status,
            "playing": state["playing"],
            "recording": state["recording"],
            "position_seconds": state["position_seconds"],
            "marker_slot": marker_slot,
            "request_id": str(reply["id"]),
        }
        if outcome not in ("landed", "unchanged_at_target"):
            res["note"] = f"Marker slot {marker_slot} outcome: {outcome}."
        return res

    if action not in _DISPATCH_TRANSPORT:
        raise ValueError(f"Unsupported transport action: {action!r}.")

    cat, cmd, expects_move = _DISPATCH_TRANSPORT[action]
    if action in ("to_left_locator", "to_right_locator") and project is not None and project.supports(_INSPECT_TRANSPORT_POSITIONS):
        if expected_root is not None and project.root != expected_root:
            raise BridgeError("The locator transport scope differs from the intended project.")
        observed = _locator_command(session, project, action, cat, cmd, checkpoint)
        if observed is not None:
            return observed
    before = read_native_transport(session)
    reply = _dispatch_command(session, cat, cmd, checkpoint)
    after = before
    if expects_move:
        deadline = monotonic() + 0.6
        while monotonic() < deadline:
            sleep(0.05)
            after = read_native_transport(session)
            if abs(after["position_seconds"] - before["position_seconds"]) > 1e-6:
                break
        status_out: Literal["applied", "queued", "unchanged"] = (
            "applied" if abs(after["position_seconds"] - before["position_seconds"]) > 1e-6 else "queued"
        )
    else:
        sleep(0.08)
        after = read_native_transport(session)
        status_out = "queued"
    res = {
        "action": action,
        "status": status_out,
        "playing": after["playing"],
        "recording": after["recording"],
        "position_seconds": after["position_seconds"],
        "request_id": str(reply["id"]),
    }
    if not expects_move:
        res["note"] = f"Dispatched {cat}|{cmd}. This command has no qualified native toggle readback on the active bridge."
    return res


def read_markers(session: MailboxSession) -> dict:
    """Read enabled marker slots (1..9) and cycle marker command availability."""
    markers = session.call("inspect_markers")
    if markers.get("ok") is not True:
        raise BridgeError(markers.get("error") or "Cubase could not inspect markers.", request_id=markers.get("id"))
    cycle = session.call("inspect_cycle_markers")
    slots = [
        {"slot": p["slot"], "command": p["command"], "enabled": bool(p.get("enabled"))}
        for p in markers.get("probes") or []
        if isinstance(p, dict) and p.get("kind") == "slot"
    ]
    return {
        "position_seconds": markers.get("position_seconds"),
        "marker_slots": slots,
        "enabled_slot_count": sum(1 for s in slots if s["enabled"]),
        "cycle_markers_enabled_commands": cycle.get("members_enabled") if cycle.get("ok") is True else None,
    }


def read_marker_tracks(session: MailboxSession, project: Project) -> dict[str, Any]:
    """Read native Marker Tracks and all position/cycle markers with exact refs and seconds (f994+)."""
    reply = session.call(f"inspect_marker_tracks:{project.wire}")
    tracks = reply.get("tracks")
    if reply.get("ok") is not True or not isinstance(tracks, list):
        raise BridgeError(
            reply.get("error") or "Cubase could not inspect native marker tracks.",
            request_id=reply.get("id"),
        )
    formatted_tracks: list[dict[str, Any]] = []
    for tr in tracks:
        if not isinstance(tr, dict):
            continue
        tref = tr.get("track_ref")
        t_entry: dict[str, Any] = {
            "track_ref": tref,
            "track_id": f"{project.id}.{tref}" if isinstance(tref, str) else None,
            "name": tr.get("name"),
            "markers": [],
        }
        if isinstance(tr.get("marker_time_base"), dict):
            t_entry["marker_time_base"] = dict(tr["marker_time_base"])
        for mk in tr.get("markers") or []:
            if not isinstance(mk, dict):
                continue
            m_entry = dict(mk)
            eref = mk.get("event_ref")
            if isinstance(eref, str):
                m_entry["id"] = f"{project.id}.{eref}"
            t_entry["markers"].append(m_entry)
        formatted_tracks.append(t_entry)
    result = {"project_id": project.id, "tracks": formatted_tracks}
    if any("marker_time_base" in t for t in formatted_tracks):
        result.update({k: reply[k] for k in ("complete", "incomplete_reasons", "seconds_columns") if k in reply})
    return result


def _encode_marker_desc(description: str) -> str:
    if description == "":
        return "-"
    raw = description.encode("utf-8")
    if b"\x00" in raw:
        raise ValueError("Marker description must not contain NUL bytes.")
    return raw.hex()


def mutate_marker(
    session: MailboxSession,
    project: Project,
    action: Literal["create", "edit", "delete"],
    track_ref: str,
    *,
    event_ref: str | None = None,
    marker_type: MarkerType | None = None,
    start_seconds: float | None = None,
    end_seconds: float | None = None,
    description: str | None = None,
    checkpoint: Callable[[], None] | None = None,
    start_tick: float | None = None,
    end_tick: float | None = None,
) -> dict[str, Any]:
    """Create, edit, or delete a position/cycle marker on a Marker Track and settle its receipt (f994+).

    start_tick / end_tick (project ticks, preferred) are sent natively as start/end_project_native: Cubase maps
    the musical position itself, with no seconds round trip in Python. Seconds are the fallback."""
    op_map = {"create": "create_marker", "edit": "edit_marker", "delete": "delete_marker"}
    native_op = op_map[action]
    if not (project.supports(native_op) and project.supports("retain_marker_edit") and project.supports("undo_marker_edit")):
        raise BridgeError(f"The loaded Cubase bridge does not advertise {native_op} (requires f994+).")
    if not _HANDLE.fullmatch(track_ref):
        raise ValueError(f"Invalid marker track_ref: {track_ref!r}.")

    parts = [f"{native_op}:{project.wire}", f"track_ref={track_ref}"]

    def _endpoint(name: str, seconds: float | None, tick: float | None) -> None:
        if tick is not None:
            if not isfinite(tick) or tick < 0:
                raise ValueError(f"{name} must be a finite project tick >= 0.")
            parts.append(f"{name}_project_native={float(tick):.17g}")
        elif seconds is not None:
            if not isfinite(seconds) or seconds < 0:
                raise ValueError(f"{name}_seconds must be finite and >= 0.")
            parts.append(f"{name}_seconds={float(seconds):.17g}")

    if (start_tick is not None or end_tick is not None) and action != "delete":
        if action == "create":
            if marker_type not in ("position", "cycle"):
                raise ValueError("action='create' requires marker_type='position' or 'cycle'.")
            if start_tick is None and start_seconds is None:
                raise ValueError("action='create' requires a start position.")
            parts.append(f"type={marker_type}")
            if marker_type == "cycle":
                if end_tick is None and end_seconds is None:
                    raise ValueError("Nothing was written: a cycle marker is a range, so it needs end as well as start "
                                     "(e.g. start='1:1', end='3:1' for two bars of 4/4). For a single point use "
                                     "marker_type='position' (no end).")
                if start_tick is not None and end_tick is not None and end_tick <= start_tick:
                    raise ValueError("Nothing was written: a cycle marker needs end after start (e.g. start='1:1', "
                                     "end='3:1').")
            elif end_tick is not None or end_seconds is not None:
                raise ValueError("Position markers must not specify an end.")
        else:
            if not event_ref or not _HANDLE.fullmatch(event_ref):
                raise ValueError("action='edit' requires a valid marker event_ref.")
            parts.append(f"event_ref={event_ref}")
        _endpoint("start", start_seconds, start_tick)
        _endpoint("end", end_seconds, end_tick)
        if description is not None:
            parts.append(f"description_utf8_hex={_encode_marker_desc(description)}")
    elif action == "create":
        if marker_type not in ("position", "cycle"):
            raise ValueError("action='create' requires marker_type='position' or 'cycle'.")
        if start_seconds is None or not isfinite(start_seconds) or start_seconds < 0:
            raise ValueError("action='create' requires finite non-negative start_seconds.")
        parts.append(f"type={marker_type}")
        parts.append(f"start_seconds={float(start_seconds):.17g}")
        if marker_type == "cycle":
            if end_seconds is None or not isfinite(end_seconds) or end_seconds <= start_seconds:
                raise ValueError("Cycle markers require end_seconds > start_seconds.")
            parts.append(f"end_seconds={float(end_seconds):.17g}")
        elif end_seconds is not None:
            raise ValueError("Position markers must not specify end_seconds.")
        if description is not None:
            parts.append(f"description_utf8_hex={_encode_marker_desc(description)}")
    elif action == "edit":
        if not event_ref or not _HANDLE.fullmatch(event_ref):
            raise ValueError("action='edit' requires a valid marker event_ref.")
        if start_seconds is None and end_seconds is None and description is None:
            raise ValueError("action='edit' requires at least one of start_seconds, end_seconds, or description.")
        parts.append(f"event_ref={event_ref}")
        if start_seconds is not None:
            if not isfinite(start_seconds) or start_seconds < 0:
                raise ValueError("start_seconds must be finite and >= 0.")
            parts.append(f"start_seconds={float(start_seconds):.17g}")
        if end_seconds is not None:
            if not isfinite(end_seconds) or end_seconds < 0:
                raise ValueError("end_seconds must be finite and >= 0.")
            parts.append(f"end_seconds={float(end_seconds):.17g}")
        if description is not None:
            parts.append(f"description_utf8_hex={_encode_marker_desc(description)}")
    else:
        if not event_ref or not _HANDLE.fullmatch(event_ref):
            raise ValueError("action='delete' requires a valid marker event_ref.")
        parts.append(f"event_ref={event_ref}")

    wire = ":".join(parts)
    result: dict[str, Any] = {
        "project_id": project.id,
        "action": action,
        "track_id": f"{project.id}.{track_ref}",
        "status": "incomplete",
    }
    try:
        reply, pre = txn.write_with_retain(session, wire, lambda f: f"retain_marker_edit:{project.wire}:mutation_request_id={f('mutation_request_id')}", checkpoint)
    except BridgeError as exc:
        result.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
        return result

    req_id = reply["id"]
    result["request_id"] = str(req_id)
    if reply.get("ok") is True and reply.get("submitted") is False and reply.get("changed") is False:
        result["status"] = "no_change"
        return result

    # NOTE: p0_marker_edit emits mutation_request_id as integer %llu!
    mut_id = reply.get("mutation_request_id")
    if txn.take_reply(reply):
        out_ref = reply.get("event_ref")
        matches = (str(mut_id) == str(req_id) and req_id is not None
                   and reply.get("undo_available") is False and reply.get("independent_readback") is True
                   and isinstance(out_ref, str) and _HANDLE.fullmatch(out_ref) is not None
                   and (action == "create" or out_ref == event_ref))
        if txn.settle_take(reply, result, matches=matches, defer_success=True) == "applied":
            result.update(status="applied", outcome="applied", undo_steps=0,
                          recording_note="Cubase read back this marker edit during the take. No separate undo entry.",
                          event_ref=out_ref, marker_id=reply.get("marker_id"), id=f"{project.id}.{out_ref}")
        return result
    if (
        reply.get("ok") is not True
        or reply.get("submitted") is not True
        or reply.get("effect_verified") is not True
        or str(mut_id) != str(req_id)
    ):
        if reply.get("submitted") is True and reply.get("undo_available") is True and mut_id:
            try:
                txn.undo_unless(session, reply, pre, f"undo_marker_edit:{project.wire}:mutation_request_id={mut_id}")
            except BridgeError:
                pass
        result["error"] = reply.get("error") or f"Cubase did not verify marker {action!r}."
        return result

    try:
        kept = txn.retain_now(session, pre, f"retain_marker_edit:{project.wire}:mutation_request_id={mut_id}")
    except BridgeError as exc:
        result.update(
            retain_request_id=str(exc.request_id) if exc.request_id is not None else None,
            error=f"Marker {action} succeeded (request {req_id}), but retain failed: {exc}",
        )
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        result["error"] = kept.get("error") or "Marker edit succeeded, but receipt was not released."
        return result
    eref_out = reply.get("event_ref")
    result.update(
        event_ref=eref_out,
        marker_id=reply.get("marker_id"),
        id=f"{project.id}.{eref_out}" if isinstance(eref_out, str) and _HANDLE.fullmatch(eref_out) else None,
        status="applied",
    )
    return result


def read_project_history(session: MailboxSession, *, details=False) -> ProjectHistoryState:
    """Read unfiltered project undo/redo presence."""
    if details and (tops := _history_tops(session)) is not None:
        undo, redo = describe_top(session, tops, "undo"), describe_top(session, tops, "redo")
        return ProjectHistoryState(
            undo_available=bool(undo["entry"]), redo_available=bool(redo["entry"]),
            inhibited_or_active_group=bool(tops.get("inhibited_or_active_group")), undo_top=undo, redo_top=redo,
            step_label=undo.get("step_label"), step_was_ours=undo.get("is_ours"),
        )
    reply = session.call("inspect_project_history")
    if reply.get("ok") is not True:
        raise BridgeError(reply.get("error") or "Cubase could not read project history.", request_id=reply.get("id"))
    return ProjectHistoryState(
        undo_available=bool(reply.get("undo_entry_present")),
        redo_available=bool(reply.get("redo_entry_present")),
        inhibited_or_active_group=bool(reply.get("inhibited_or_active_group")),
    )


def _history_tops(session: MailboxSession) -> dict | None:
    """Undo/redo top tokens (inspect_project_history_tops), or None when the bridge cannot read them."""
    if "inspect_project_history_tops" not in set(getattr(session, "capabilities", None) or ()):
        return None
    try:
        reply = session.call("inspect_project_history_tops")
    except BridgeError:
        return None
    if reply.get("ok") is not True:
        return None
    return reply


def dispatch_project_undo_redo(
    session: MailboxSession,
    action: Literal["undo", "redo"],
    checkpoint: Callable[[], None] | None = None,
    *, project=None, expected_entry=None, owner=None,
) -> ProjectUndoRedoResult:
    """Trigger Cubase's native Edit|Undo or Edit|Redo command explicitly."""
    if action not in ("undo", "redo"):
        raise ValueError("action must be 'undo' or 'redo'.")
    if project is not None and project.supports("step_project_history"):
        from ..core.history_entries import step_project_history
        return step_project_history(session, project, action, checkpoint, expected=expected_entry, owner=owner)
    before = read_project_history(session)
    if before["inhibited_or_active_group"]:
        return ProjectUndoRedoResult(
            action=action,
            status="refused",
            before=before,
            after=before,
            error="Cubase history is currently inhibited or inside an active edit group.",
        )
    if action == "undo" and not before["undo_available"]:
        return ProjectUndoRedoResult(
            action=action,
            status="refused",
            before=before,
            after=before,
            error="Nothing to undo in Cubase project history.",
        )
    if action == "redo" and not before["redo_available"]:
        return ProjectUndoRedoResult(
            action=action,
            status="refused",
            before=before,
            after=before,
            error="Nothing to redo in Cubase project history.",
        )
    cmd = "Undo" if action == "undo" else "Redo"
    tops = _history_tops(session)
    if expected_entry and (not tops or token(tops.get(action + "_entry")) != expected_entry):
        return ProjectUndoRedoResult(action=action, status="refused", before=before, after=before,
                                     error="History moved since this edit. No history command was sent.")
    step = describe_top(session, tops, action) if tops else {}
    other = "redo_entry" if action == "undo" else "undo_entry"
    source = action + "_entry"
    legacy = "inspect_project_history_tops" not in (getattr(session, "capabilities", None) or ())
    changed_elsewhere = False
    reply = _dispatch_command(session, "Edit", cmd, checkpoint)
    # d40 live: Edit|Undo is queued to Cubase's UI thread and can land after 0.12 s; poll (up to ~2 s) until the
    # history tops (or, without that op, the presence flags) move, instead of reporting "queued" at once.
    deadline = monotonic() + 2.0
    sleep(0.06)
    while True:
        after = read_project_history(session)
        now = _history_tops(session)
        if legacy:
            moved = after != before
        elif tops and now:
            same_project = now.get("root") == tops.get("root")
            wanted = token(tops.get(source))
            moved = bool(same_project and wanted and token(now.get(other)) == wanted
                         and token(now.get(source)) != wanted and token(tops.get(other)) != wanted)
            if not moved and (not same_project or any(tops.get(k) != now.get(k) for k in (source, other))):
                changed_elsewhere = True
        else:
            moved = False
        if moved or monotonic() >= deadline:
            break
        sleep(0.06)
    result = ProjectUndoRedoResult(
        action=action,
        status="applied" if moved else "queued",
        before=before,
        after=after,
        request_id=str(reply["id"]),
        step_label=step.get("step_label"),
        step_was_ours=step.get("is_ours"),
        step_entry=step.get("entry"),
    )
    if not moved:
        result["automatic_retry_allowed"] = False
        result["note"] = ("History changed differently. " if changed_elsewhere else "") + (
            "The expected transition is unconfirmed. Check project_history before another command.")
    return result


def read_midi_track_routing(session: MailboxSession, project: Project, track_ref: str) -> dict:
    """Read MIDI input and output routing connections of an ordinary MIDI track."""
    reply = session.call(f"inspect_midi_track_routing:{project.wire}:track_ref={track_ref}")
    if reply.get("ok") is not True:
        raise BridgeError(
            reply.get("error") or "Cubase could not read MIDI track routing (only ordinary MIDI tracks are supported).",
            request_id=reply.get("id"),
        )
    return {
        "track_id": f"{project.id}.{track_ref}",
        "track_name": reply.get("track_name"),
        "midi_input": reply.get("MIDI_input_routing"),
        "midi_output": reply.get("MIDI_output_routing"),
    }
