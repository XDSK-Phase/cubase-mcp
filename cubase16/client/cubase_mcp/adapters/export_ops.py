"""Headless Audio Mixdown (IAudioExport) & Render in Place (EmbeddedRenderService) adapters (Ticket 4, f95e+ bridge).

Wraps:
- `start_headless_audio_export` / `poll_headless_audio_export` / `cancel_headless_audio_export`
- `start_render_in_place` / `retain_render_in_place` / `undo_render_in_place` / `reconcile_render_in_place`
"""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass, replace
import json
import math
import os
from pathlib import Path
import re
from time import monotonic
from typing import TYPE_CHECKING, Any, Literal

from ..core.mailbox import BridgeError, MailboxSession
from .export_guard import ExportGuard, signal_report, signal_unavailable
from .mixdown_status import observe_mixdown_status, validate_token

# Reply budget for one mixdown start: below the 30 s a blind-test runner gives one bridge exchange, leaving room for
# the reads and the per-channel routing pre-check before it. A longer render comes back as status 'running' and is finished through mixdown_poll.
EXPORT_REPLY_BUDGET_SECONDS = 15.0

if TYPE_CHECKING:
    from ..core.host import Project

ExportBitDepth = Literal["16", "24", "32", "32f", "64f"] | Literal[16, 24, 32]  # build 33: 32 = 32-bit integer PCM, 64f = 64-bit float
RenderInPlaceType = Literal["dry", "channel_settings", "complete_signal_path", "complete_signal_path_master_fx"]

_HEX_REF = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_KIND_RE = re.compile(r"[A-Za-z0-9_-]{1,63}")
_UNVERIFIED_CANCEL = "native_export_returned_stock_cancel_flag_without_verified_stop"


def _mixdown_terminal(reply: dict) -> tuple[str | None, str | None]:
    state = reply.get("state")
    if state == "canceled" and reply.get("render_cancel_observed") is not True:
        return "failed", _UNVERIFIED_CANCEL
    return state, reply.get("failure") or reply.get("error")


def _export_diagnosis(reply: dict, state: str | None, failure: str | None) -> dict:
    """D83 emits no input provenance. A stock flag conflates cancellation with ordinary failure."""
    if state == "completed" and reply.get("stock_cancel_flag_with_complete_file") is True:
        return {"stock_cancel_flag_note": "Export completed with a complete file. The raw internal flag alone does not indicate a canceled render."}
    if state not in ("failed", "canceled", None) or reply.get("terminal") is False:
        return {}
    if state is None and reply.get("ok") is True:
        return {}
    observed = reply.get("render_cancel_observed") is True
    flagged = (reply.get("audio_export_was_canceled") is True or reply.get("stock_cancel_flag_reported") is True
               or failure == _UNVERIFIED_CANCEL or type(reply.get("native_result")) is int and reply["native_result"] == 0)
    if observed:
        kind, evidence = "stop_observed", "confirmed"
        hint = "The host observed a render stop. Its source is unknown. Check any partial output before retrying."
    elif failure == "no_product_file_at_target":
        kind, evidence = "target_missing_at_finish", "ambiguous_flag" if flagged else "unconfirmed"
        hint = ("No target file was detected at export finish. Manual cancellation (Esc or Cancel) is possible "
                "but unconfirmed. Check whether the export was interrupted and verify the destination and write access.")
        if isinstance(reply.get("product_now"), dict) and reply["product_now"].get("exists") is True:
            hint += " A file now exists there. Verify its identity and contents before using it."
    elif failure == "product_file_does_not_match_requested_format":
        kind, evidence = "invalid_product", "unconfirmed"
        hint = "A file was detected but did not pass the requested WAV checks. Inspect it before retrying."
    elif failure == "native_export_refused_arguments":
        kind, evidence = "arguments_refused", "unconfirmed"
        hint = "The renderer refused the export arguments. Check the target, range and format."
    elif flagged and (not failure or failure == _UNVERIFIED_CANCEL):
        kind, evidence = "ambiguous_render_failure", "ambiguous_flag"
        hint = ("The native cancel flag can also mean an ordinary render failure. Manual cancellation "
                "(Esc or Cancel) is possible but unconfirmed. Check the output before retrying.")
    else:
        return {}
    return {"hint": hint, "export_diagnosis": {"kind": kind, "cancel_evidence": evidence,
                                             "cancel_source": "unknown"}}


def export_failure_context(out: dict) -> dict:
    """Keep the export cause and identifiers when another operation performed the print."""
    render = {k: out.get(k) for k in ("status", "job_id", "request_id", "failure")}
    extra = ("state", "error", "native_result", "audio_export_was_canceled", "render_cancel_observed")
    render.update({k: out[k] for k in extra if k in out})
    return {"render": render,
            **{k: out[k] for k in ("hint", "export_diagnosis") if k in out}}


def supports_headless_audio_export(project: Project) -> bool:
    return all(
        project.supports(op)
        for op in ("start_headless_audio_export", "poll_headless_audio_export", "cancel_headless_audio_export")
    )


def supports_render_in_place(project: Project) -> bool:
    return all(
        project.supports(op)
        for op in ("start_render_in_place", "retain_render_in_place", "undo_render_in_place", "reconcile_render_in_place")
    )


def _plain_seconds(value: float, *, allow_zero: bool = True) -> str:
    if type(value) not in (int, float) or not math.isfinite(float(value)):
        raise ValueError("Seconds value must be finite.")
    v = float(value)
    if (allow_zero and v < 0.0) or (not allow_zero and v <= 0.0) or v > 86400.0 * 24:
        raise ValueError(f"Seconds value out of valid range: {value!r}.")
    text = f"{v:.9f}".rstrip("0").rstrip(".")
    return text if text else "0"


def _validate_abs_dir(directory: str) -> str:
    if not isinstance(directory, str) or not directory.strip():
        raise ValueError("Provide an existing absolute directory path.")
    cleaned = directory.strip().replace("/", "\\")
    p = Path(cleaned)
    if not p.is_absolute() or any(part in (".", "..") for part in p.parts):
        raise ValueError("Provide a normalized absolute directory path.")
    return cleaned


def _submit_mixdown(session, wire, checkpoint):
    """The short budget is for the synchronous start request, not its preparation."""
    if getattr(type(session), "_budget_at_mixdown_dispatch", False) is True:
        return session.call(wire, writes=True, checkpoint=checkpoint)
    previous_timeout = getattr(session, "timeout", None)
    if previous_timeout is not None:
        session.timeout = EXPORT_REPLY_BUDGET_SECONDS
    try:
        return session.call(wire, writes=True, checkpoint=checkpoint)
    finally:
        if previous_timeout is not None:
            session.timeout = previous_timeout


def _exited_export(request_id, target, error):
    return {"status": "incomplete", "ok": False, "host_exited": True, "reason": "host_exited",
            "outcome": "unknown", "result_unknown": True, "request_id": str(request_id),
            "target_path": target, "do_not_replay": True, "automatic_retry_allowed": False,
            "retryable": False, "error": error,
            "next": "The process exited. Inspect any existing WAV separately. Do not repeat this export."}


def start_audio_export_headless(
    session: MailboxSession,
    project: Project,
    directory: str,
    file_stem: str,
    sample_rate: int,
    bit_depth: ExportBitDepth,
    channel_serial: int,
    expected_channel_kind: str,
    start_seconds: float,
    length_seconds: float,
    checkpoint: Callable[[], None] | None = None,
    *,
    status_token: str | None = None,
    signal_path: str | None = None,
    expect_sound: bool | None = None,
    guard: ExportGuard | None = None,
) -> dict[str, Any]:
    """Run synchronous stock IAudioExport mixdown for one explicit VSTChannel with independent RIFF/SHA verification.

    signal_path (deploy 21 bridges): wet | dry | complete | complete_master_fx sets the stock export job's signal path
    (job+0xb4), which the stock headless entry otherwise leaves at its direct-route default (Group/FX paths missing)."""
    dir_clean = _validate_abs_dir(directory)
    stem_clean = file_stem.strip()
    if stem_clean.lower().endswith(".wav"):
        stem_clean = stem_clean[:-4]
    if not stem_clean or any(ch in stem_clean for ch in ("\\", "/", ":", "*", "?", '"', "<", ">", "|")):
        raise ValueError(f"Invalid file_stem: {file_stem!r}.")
    if type(sample_rate) is not int or not 8000 <= sample_rate <= 768000:
        raise ValueError("sample_rate must be an integer 8000..768000.")
    if type(bit_depth) is int and bit_depth in (16, 24, 32):
        bit_depth = str(bit_depth)
    if bit_depth not in ("16", "24", "32", "32f", "64f"):
        raise ValueError("bit_depth must be '16', '24', '32' (integer), '32f' or '64f' (float).")
    if type(channel_serial) is not int or channel_serial <= 0:
        raise ValueError("channel_serial must be a positive integer.")
    if not isinstance(expected_channel_kind, str) or _KIND_RE.fullmatch(expected_channel_kind) is None:
        raise ValueError(f"Invalid expected_channel_kind: {expected_channel_kind!r}.")

    wire = (
        f"start_headless_audio_export:{project.wire}"
        f":directory_hex={dir_clean.encode('utf-8').hex()}"
        f":file_stem_hex={stem_clean.encode('utf-8').hex()}"
        f":sample_rate={sample_rate}"
        f":bit_depth={bit_depth}"
        f":channel_serial={channel_serial}"
        f":expected_channel_kind={expected_channel_kind}"
        f":start_seconds={_plain_seconds(start_seconds, allow_zero=True)}"
        f":length_seconds={_plain_seconds(length_seconds, allow_zero=False)}"
        f":overwrite=refuse"
    )
    # Every start carries a status token: the stock run is synchronous on the bridge thread, so a long or stalled
    # render can only be observed through the export-owned process mapping (mixdown_status) until it returns.
    token = validate_token(status_token) if status_token is not None else os.urandom(16).hex()
    wire += f":status_token={token}:status_thread={project.thread}"
    if signal_path is not None:
        if signal_path not in ("wet", "dry", "complete", "complete_master_fx"):
            raise ValueError(f"Unsupported signal_path: {signal_path!r}.")
        wire += f":signal_path={signal_path}"
    try:
        reply = _submit_mixdown(session, wire, checkpoint)
    except ValueError as exc:  # PreWriteRefusal
        if bit_depth == "64f" and "literal_absolute_directory_and_file_stem_required" in str(exc):
            # Live d33 C6: build 33's wire accepts 64f but its destination check (linearFormat) knows 16/24/32 only.
            raise ValueError("Nothing was written: this Cubase bridge build accepts bit_depth='64f' on the request but "
                             "cannot set up a 64-bit float WAV yet. Use bit_depth='32f' (32-bit float) or '32' "
                             "(32-bit integer).") from exc
        raise
    except BridgeError as exc:
        if exc.outcome != "unknown" or not exc.request_id:
            raise
        if getattr(exc, "host_exited", False):
            return _exited_export(exc.request_id, str(Path(dir_clean) / f"{stem_clean}.wav"), str(exc))
        # No reply within the budget: the export is still running on Cubase's thread (or ended in a stock message
        # box). Hand back a pollable job instead of an unknown outcome; nothing is repeated.
        pending = PendingExport(int(exc.request_id), project.id, project.pid, project.thread, token,
                                str(Path(dir_clean) / f"{stem_clean}.wav"), monotonic(), expect_sound, guard)
        observed = _observe(pending)
        if type(observed.get("job_id")) is int:
            pending = replace(pending, native_job=observed["job_id"])
        PENDING_EXPORTS[pending.request_id] = pending
        return {
            "status": "running",
            "ok": None,
            "terminal": False,
            "job_id": pending.request_id,
            "request_id": str(pending.request_id),
            "target_path": pending.target_path,
            "observation": observed,
            "observation_args": {"project_id": project.id, "status_token": token},
            "collaboration": {"pause": True, "reasons": ["export_pending"]},
            "execution": "synchronous_on_bridge_thread",
            "next": f"Poll with audio_export_render(action='mixdown_poll', job_id={pending.request_id}) until terminal; "
                    "do not start another export or edit meanwhile (Cubase is busy rendering).",
        }
    return _start_result(reply)


def _bridge_times(reply: dict) -> dict[str, Any]:
    # The bridge's longest timer interval is not a measurement of user input latency.
    return {key: reply[key] for key in ("main_thread_us", "ui_max_stall_us", "ui_pumped_ticks") if key in reply}


def _start_result(reply: dict) -> dict[str, Any]:
    state, failure = _mixdown_terminal(reply)
    return {
        "status": state or ("completed" if reply.get("ok") is True else "failed"),
        "ok": reply.get("ok") is True and state != "failed",
        "job_id": reply.get("job_id"),
        **_export_diagnosis(reply, state, failure),
        "target_path": reply.get("target_path"),
        "audio_export_was_canceled": reply.get("audio_export_was_canceled") is True,
        "native_result": reply.get("native_result"),
        **{k: reply[k] for k in ("stock_cancel_flag_with_complete_file", "frame_delta_at_finish")
           if k in reply},
        "render_cancel_observed": reply.get("render_cancel_observed") is True,
        "execution": reply.get("execution"),
        "running_state_observable": reply.get("running_state_observable") is True,
        "in_flight_cancel_supported": bool(reply.get("in_flight_cancel_supported")),
        "expected_frames": reply.get("expected_frames"),
        "elapsed_ms": reply.get("elapsed_ms"),
        **_bridge_times(reply),
        "product_at_finish": reply.get("product_at_finish"),
        "channel_serial": reply.get("channel_serial"),
        "channel_kind": reply.get("channel_kind"),
        "active_project_unchanged": bool(reply.get("active_project_unchanged")),
        "failure": failure,
        "request_id": str(reply["id"]),
        **({"signal_path": reply["signal_path"]} if isinstance(reply.get("signal_path"), dict) else {}),
    }


@dataclass(frozen=True)
class PendingExport:
    request_id: int
    project_id: str
    pid: int
    thread: int
    status_token: str
    target_path: str
    started: float
    expect_sound: bool | None = None
    guard: ExportGuard | None = None
    native_job: int | None = None      # the bridge's own job number, when its observation named it


# Export starts that did not reply within the budget, by start request id (process-local; the archive is the truth).
PENDING_EXPORTS: dict[int, PendingExport] = {}
PENDING_JOB_MIN = 10**15  # native job ids are small counters; request ids are nanosecond timestamps


def _observe(pending: PendingExport) -> dict:
    try:
        return observe_mixdown_status(pending.project_id, pending.status_token)
    except MemoryError:
        return {"status": "unknown", "failure": "insufficient_memory"}
    except (OSError, ValueError) as exc:
        return {"status": "unknown", "failure": f"observation_unavailable: {exc}"}


_LOOKED: dict[int, int] = {}       # export start -> file time of the response file that was already read for it


def _response_time(root: Path) -> int | None:
    """File time of the response file from the directory listing. It opens nothing: while any reader holds the file,
    the bridge cannot replace it, and a bridge without 15's kept reply then loses the reply for good."""
    try:
        with os.scandir(root) as entries:
            return next((e.stat().st_mtime_ns for e in entries if e.name == "bridge-response.json"), None)
    except OSError:
        return None


def _archived_start_reply(mailbox_root: Path, pending: PendingExport) -> dict:
    root = Path(mailbox_root)
    places = [root / "bridge-results" / f"p{pending.pid}-t{pending.thread}-r{pending.request_id}.json"]      # as 15
    # A bridge without the reply archive (Cubase 16) leaves the late reply in the response file until the next request.
    # A request id is the time it was sent, in ns, and the bridge writes nothing until the export returns: a file older
    # than that is an earlier reply, and opening it could cost the export's own. Each newer file is read once.
    written = _response_time(root)
    if written is not None and written > pending.request_id and _LOOKED.get(pending.request_id) != written:
        places.append(root / "bridge-response.json")
    for path in places:
        try:
            reply = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue                    # not readable right now: look again at the next poll
        if path.name == "bridge-response.json":
            _LOOKED[pending.request_id] = written
        if (isinstance(reply, dict) and reply.get("id") == pending.request_id and reply.get("pid") == pending.pid
                and reply.get("thread") == pending.thread and reply.get("protocol") == 1
                and reply.get("interim") is not True):
            return reply
    return {}


def poll_pending_export(mailbox_root: Path, request_id: int,
                        *, observe_dialogs: Callable[[int], list[str]] | None = None,
                        expect_sound: bool | None = None) -> dict[str, Any]:
    """Poll an export start that is still running on Cubase's bridge thread, without entering the busy bridge.

    Terminal truth is the start request's own archived native reply. While it is missing, the export-owned status
    mapping says whether the stock render is still active. Report a visible dialog without answering it.
    A single OK button does not establish the dialog's origin or meaning."""
    pending = PENDING_EXPORTS.get(request_id)
    if pending is None:
        raise ValueError(f"No running export with job_id {request_id} in this server session; "
                         "use cubase_status / project_history to check Cubase.")
    waited = round(monotonic() - pending.started, 1)
    try:
        reply = _archived_start_reply(mailbox_root, pending)
        if not reply:
            from ..core.host_identity import confirmed_exit
            if confirmed_exit(pending.pid):
                _LOOKED.pop(request_id, None)
                reply = _archived_start_reply(mailbox_root, pending)
                if not reply:
                    out = _exited_export(request_id, pending.target_path,
                                         "Cubase exited without a final export receipt.")
                    out.update(terminal=True, start_request_job_id=request_id, seconds_since_start=waited)
                    PENDING_EXPORTS.pop(request_id, None)
                    _LOOKED.pop(request_id, None)
                    return out
        if reply:
            out = _start_result(reply)
            out.update(terminal=True, job_id=reply.get("job_id"), start_request_job_id=request_id,
                       seconds_since_start=waited, export_message_acknowledged=None)
        else:
            dialogs = observe_dialogs(request_id) if observe_dialogs is not None else []
            observed = _observe(pending)
    except MemoryError:
        # Keep the same start request and guard until we can return its native receipt.
        reply, dialogs = {}, []
        observed = {"status": "unknown", "failure": "insufficient_memory"}
    if not reply:
        phase = observed.get("status")
        status = "running" if observed.get("busy") and phase != "verifying" else \
            "finishing" if phase in ("verifying", "finished") else "unknown"
        hint = ("Poll this same job when memory is available. Do not start another export."
                if observed.get("failure") == "insufficient_memory" else
                "Poll again in a few seconds. Cubase answers nothing else until this export returns.")
        if status == "unknown" and pending.native_job is not None:
            hint += (f" If this stays unknown, another request has replaced the export's reply: poll job_id={pending.native_job}, "
                     "the bridge's own number of this export, and compare target_path.")
        return {"status": status, "terminal": False, "job_id": request_id,
                "observation": observed, "seconds_since_start": waited, "target_path": pending.target_path,
                "observation_args": {"project_id": pending.project_id, "status_token": pending.status_token},
                "collaboration": {"pause": True, "reasons": ["export_pending"]},
                "export_message_acknowledged": None,
                **({"busy": True, "reason": "modal_dialog_open", "dialogs": dialogs,
                    "next": "Leave the dialog to the user. Poll this same job after they finish. Do not start another export."}
                   if dialogs else {"next": hint})}
    path = out.get("signal_path")
    if isinstance(path, dict) and path.get("requested") and path.get("applied") is not True:
        out["incomplete_signal_path"] = True
        out["warning"] = (f"Cubase did not confirm the complete signal path ({path.get('error')}); "
                          "Group/FX paths may be missing from the file.")
    if out["status"] == "completed":
        try:
            signal_report(out, pending.expect_sound if expect_sound is None else expect_sound,
                          expected_path=pending.target_path)
        except MemoryError:
            signal_unavailable(out)
    PENDING_EXPORTS.pop(request_id, None)
    _LOOKED.pop(request_id, None)
    return out


def poll_audio_export_headless(session: MailboxSession, project: Project, job_id: int) -> dict[str, Any]:
    """Independently re-verify a Ticket 4 audio export's WAV product (RIFF structure, frames, SHA-256)."""
    if type(job_id) is not int or job_id <= 0:
        raise ValueError("job_id must be a positive integer.")
    reply = session.call(f"poll_headless_audio_export:expected_pid={project.pid}:job_id={job_id}")
    if (("job_id" in reply and (type(reply["job_id"]) is not int or reply["job_id"] != job_id)) or
            ("project_root" in reply and reply["project_root"] != getattr(project, "root", None))):
        return {"ok": False, "terminal": None, "status": "unknown", "job_id": job_id,
                "request_id": str(reply["id"]), "error": "mixdown_job_or_project_mismatch",
                "next": "Check the original project and job ID. Do not replay the export."}
    state, failure = _mixdown_terminal(reply)
    return {
        "ok": bool(reply.get("ok")),
        "terminal": bool(reply.get("terminal")),
        # Query success and render outcome are independent on the native poll path.
        **({"status": "failed"} if reply.get("terminal") is True and state in ("failed", "canceled") else {}),
        "job_id": reply.get("job_id", job_id),
        "state": state,
        **_export_diagnosis(reply, state, failure),
        **({"failure": reply["failure"]} if reply.get("failure") else {}),
        "native_result": reply.get("native_result"),
        **{k: reply[k] for k in ("stock_cancel_flag_with_complete_file", "frame_delta_at_finish")
           if k in reply},
        "audio_export_was_canceled": reply.get("audio_export_was_canceled") is True,
        "render_cancel_observed": reply.get("render_cancel_observed") is True,
        "target_path": reply.get("target_path"),
        "product_at_finish": reply.get("product_at_finish"),
        "product_now": reply.get("product_now"),
        "product_unchanged_since_finish": reply.get("product_unchanged_since_finish"),
        **_bridge_times(reply),
        **{k: reply[k] for k in ("elapsed_ms", "expected_frames", "execution", "sample_rate",
                                  "start_seconds", "length_seconds") if k in reply},
        "frame_delta_vs_expected": reply.get("frame_delta_vs_expected"),
        "verification": reply.get("verification"),
        "error": reply.get("error") or failure,
        "request_id": str(reply["id"]),
    }


def cancel_audio_export_headless(session: MailboxSession, project: Project, job_id: int) -> dict[str, Any]:
    """Query/report truthful cancel status for a Ticket 4 synchronous audio export (never deletes files)."""
    if type(job_id) is not int or job_id <= 0:
        raise ValueError("job_id must be a positive integer.")
    reply = session.call(f"cancel_headless_audio_export:expected_pid={project.pid}:job_id={job_id}")
    if (reply.get("job_id") != job_id or type(reply.get("job_id")) is not int
            or reply.get("project_root") != project.root):
        return {"ok": False, "job_id": job_id, "project_id": project.id, "cancel_applied": False,
                "status": "unknown", "observation_only": True, "in_flight_cancel_supported": False,
                "error": (reply.get("error") if "job_id" not in reply else None) or "mixdown_job_or_project_mismatch",
                "request_id": str(reply["id"])}
    state, failure = _mixdown_terminal(reply)
    canceled = reply.get("render_cancel_observed") is True
    terminal = (reply.get("error") == "job_already_terminal_synchronous_run_no_in_flight_cancel"
                and reply.get("execution") == "synchronous_on_bridge_thread"
                and reply.get("cancel_applied") is False and reply.get("ok") is False
                and "terminal" not in reply and state in ("completed", "failed"))
    return {
        **({"terminal": True} if terminal else {}),
        "ok": reply.get("ok") is True and canceled and reply.get("cancel_applied") is True,
        "project_id": project.id,
        "observation_only": True,
        **{k: reply[k] for k in ("target_path", "product_at_finish", "product_now", "terminal", "execution",
                                  "product_unchanged_since_finish", "expected_frames", "frame_delta_vs_expected")
           if k in reply},
        "job_id": reply.get("job_id", job_id),
        "cancel_applied": reply.get("ok") is True and reply.get("cancel_applied") is True and canceled,
        "in_flight_cancel_supported": bool(reply.get("in_flight_cancel_supported")),
        "stock_cancel_observed": canceled,
        "stock_cancel_flag_reported": reply.get("stock_cancel_flag_reported") is True
        or reply.get("audio_export_was_canceled") is True,
        "native_result": reply.get("native_result"),
        **{k: reply[k] for k in ("stock_cancel_flag_with_complete_file", "frame_delta_at_finish")
           if k in reply},
        "leftover_file_present": reply.get("leftover_file_present"),
        "cleanup_performed": bool(reply.get("cleanup_performed")),
        "state": state,
        **_export_diagnosis(reply, state, failure),
        **({"failure": reply["failure"]} if reply.get("failure") else {}),
        "error": reply.get("error") or failure,
        "request_id": str(reply["id"]),
    }


def _render_track_id(project, ref):
    pid = getattr(project, "id", None)
    if pid and isinstance(ref, str) and _HEX_REF.fullmatch(ref):
        return f"{pid}.{ref}"
    return None


def _render_tracks(project, rows):
    products = []
    for row in rows or ():
        if isinstance(row, dict):
            full = _render_track_id(project, row.get("track_ref"))
            if full:
                row = {**row, "track_id": full}
        products.append(row)
    return products


def run_render_in_place(
    session: MailboxSession,
    project: Project,
    source_track_ref: str,
    output_dir: str,
    *,
    render_type: RenderInPlaceType = "dry",
    mute_source_events: bool = True,
    auto_retain: bool = True,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Render an explicit Audio track in place as 32-bit float WAV and optionally retain it."""
    if not isinstance(source_track_ref, str) or _HEX_REF.fullmatch(source_track_ref) is None:
        raise ValueError(f"Invalid source_track_ref: {source_track_ref!r}.")
    if render_type not in ("dry", "channel_settings", "complete_signal_path", "complete_signal_path_master_fx"):
        raise ValueError(f"Unsupported render_type: {render_type!r}.")
    dir_clean = _validate_abs_dir(output_dir)

    wire = (
        f"start_render_in_place:{project.wire}"
        f":source_track_ref={source_track_ref}"
        f":render_type={render_type}"
        f":events=separate:sample_format=32f"
        f":mute_source_events={1 if mute_source_events else 0}"
        f":output_dir_hex={dir_clean.encode('utf-8').hex()}"
        f":range=full_source"
    )
    reply = session.call(wire, writes=True, checkpoint=checkpoint)
    receipt = reply.get("receipt") or 0
    out: dict[str, Any] = {
        "status": "incomplete",
        "request_id": str(reply["id"]),
        "receipt": receipt,
        "render_type": render_type,
        "source_track_ref": source_track_ref,
        "source_track_id": _render_track_id(project, source_track_ref),
        "mute_source_events_requested": mute_source_events,
        "source_event_mute_read_back": reply.get("source_event_mute_read_back"),
        "product_event_and_pool_clip_read_back": reply.get("product_event_and_pool_clip_read_back"),
        "history_label": reply.get("history_label"),
        "native_called": reply.get("native_called"),
        "native_returned": reply.get("native_returned"),
        "source_event_count": reply.get("source_event_count"),
        "reimport_results_enabled": reply.get("reimport_results_enabled"),
        "native_output_directory_verified": reply.get("native_output_directory_verified"),
        "product_tracks": _render_tracks(project, reply.get("product_tracks")),
        "product_files": reply.get("product_files") or [],
        "source_track_present": reply.get("source_track_present"),
        "dialog_path_used": reply.get("dialog_path_used"),
        "error": reply.get("error"),
    }
    if (reply.get("track_tree_why") or reply.get("tree_read") is False
            or reply.get("error") == "project_track_tree_unreadable_after_render"):
        out["unverified_track_tree"] = {k: reply[k] for k in ("source_track_present", "track_tree_why")
                                         if k in reply}
        out["source_track_present"] = None
    if isinstance(reply.get("failure_recovery"), dict):
        out["failure_recovery"] = reply["failure_recovery"]
    if reply.get("ok") is not True or not receipt:
        return out
    # Optional follow-up only. Cubase may mute individual events differently.
    ids = [out["source_track_id"]] + [r.get("track_id") for r in out["product_tracks"] if isinstance(r, dict)]
    if all(ids) and len(ids) == 1 + len(out["product_tracks"]):
        out["arrangement_read_args"] = {"tracks": ids}
    if not auto_retain:
        out["status"] = "rendered_pending_receipt"
        return out
    kept = session.call(f"retain_render_in_place:{project.wire}:receipt={receipt}", writes=True)
    out["retain_request_id"] = str(kept["id"])
    if kept.get("ok") is not True or kept.get("result_retained") is not True:
        out["error"] = kept.get("error") or "Render in Place succeeded, but receipt retain failed."
        return out
    out["status"] = "rendered"
    if kept.get("retained_undo_v1") is True:
        out["receipt_pending"] = False
        if (kept.get("receipt") == receipt and reply.get("fold_entry_registered") is True
                and reply.get("history_entry") and reply.get("fold_entry") == reply["history_entry"]):
            out["undo"] = {"action": "render_in_place_undo", "receipt": receipt}
            out["undo_note"] = ("Use audio_export_render for the latest render while its own step is on top. "
                                "Undo removes the rendered tracks. WAV files and Pool clips remain.")
        else:
            out["undo_note"] = "No separately registered render step confirmed. Do not issue a general Undo."
    return out


def undo_render_in_place_native(
    session: MailboxSession,
    project: Project,
    receipt: int,
    checkpoint: Callable[[], None] | None = None,
) -> dict[str, Any]:
    """Undo the identified Render in Place step only. WAV files and Pool clips remain."""
    if type(receipt) is not int or receipt <= 0:
        raise ValueError("receipt must be a positive integer.")
    reply = session.call(f"undo_render_in_place:{project.wire}:receipt={receipt}", writes=True, checkpoint=checkpoint)
    ok = reply.get("ok") is True and reply.get("track_event_undo_verified") is True
    # On an unsuccessful 16 tree read, source=false and remaining=0 can
    # be placeholders (or pre-undo counts). Keep raw fields for diagnosis.
    uncertain_tree = (reply.get("tree_read") is False or
                      (not ok and reply.get("source_track_present") is False
                       and reply.get("tree_read") is not True))
    return {
        "status": "undone" if ok else "incomplete",
        "request_id": str(reply["id"]),
        "receipt": receipt,
        "own_entry_moved_to_redo": reply.get("own_entry_moved_to_redo"),
        "receipt_released": reply.get("receipt_released"),
        "product_tracks_remaining": None if uncertain_tree else reply.get("product_tracks_remaining"),
        "source_track_present": None if uncertain_tree else reply.get("source_track_present"),
        **({"unverified_track_tree": {k: reply[k] for k in ("source_track_present", "product_tracks_remaining")
                                      if k in reply}} if uncertain_tree else {}),
        "source_event_mute_read_back": reply.get("source_event_mute_read_back"),
        "disk_and_pool_rolled_back": reply.get("disk_and_pool_rolled_back"),
        **{k: reply[k] for k in ("native_undo_called", "native_undo_returned", "track_event_undo_verified",
                                 "undo_submitted", "result_unknown", "do_not_replay") if k in reply},
        "product_files": reply.get("product_files") or [],
        "error": reply.get("error"),
    }
