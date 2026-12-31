"""MediaBay creation jobs. A queued command, even with a nonzero result, is never a load receipt."""
from asyncio import CancelledError
import re
import time

from ..core.mailbox import BridgeError, ModalDialogUp


def _hex(value):
    if not isinstance(value, str) or not re.fullmatch("[0-9a-fA-F]{1,16}", value) or int(value, 16) == 0:
        raise ValueError("A live MediaBay handle and exact Medium are required.")
    return value.lower()


def _job(reply, action, pid, job_id=None):
    rid, actual = reply.get("id"), reply.get("job_id")
    state, attempted = reply.get("state"), reply.get("dispatch_attempted")
    uncertain = reply.get("result_unknown") is True
    issued = attempted is True or reply.get("mutation_submitted") is True or reply.get("submitted") is True
    if reply.get("ok") is not True:
        possible = job_id is not None or uncertain or issued
        raise BridgeError(reply.get("error") or "No MediaBay command acknowledgment.",
                          request_id=rid, outcome="unknown" if possible else "not_submitted")
    # Both hosts key a new job by the request that enqueued it. A later
    # inspection has its own request ID and must name the original job.
    expected = rid if job_id is None else job_id
    if (type(actual) is not int or actual <= 0 or expected is not None and str(actual) != str(expected)
            or reply.get("pid") is not None and str(reply["pid"]) != str(pid)
            or reply.get("action") != action or state not in ("queued", "running", "returned", "not_submitted")
            or uncertain or attempted is not None and type(attempted) is not bool
            or attempted is True and state == "queued" or issued and state == "not_submitted"
            or attempted is False and state == "returned"
            or reply.get("native_result") is not None and (type(reply["native_result"]) is not int or state != "returned")):
        raise BridgeError("MediaBay job identity or result unavailable.", outcome="unknown",
                          request_id=reply.get("id"))
    result = {k: reply.get(k) for k in ("action", "state", "command", "dispatch_attempted",
                                       "native_result", "native_command_state_before", "error")}
    # The job reports dispatch, never the loaded tracks. Only the shared
    # inventory/readback path may report structure_verified.
    result.update(job_id=f"{pid}.{action}.{actual}", request_id=str(actual), automatic_retry_allowed=False,
                  effect_verified=False)
    if job_id is not None and rid is not None:
        result["inspection_request_id"] = str(rid)
    if state == "not_submitted":
        result["status"] = "not_submitted"
    elif result["error"]:
        result.update(status="incomplete", result_unknown=True)
    return result


def inspect_job(session, job_id):
    # The ticket carries the original process. Do not touch project/transport/registry
    # while Cubase is pumping messages inside a modal plug-in initializer.
    match = re.fullmatch(r"([1-9][0-9]{0,9})\.(open|create)\.([1-9][0-9]{0,19})", str(job_id))
    if not match:
        raise ValueError("Use the complete job_id from the MediaBay receipt.")
    pid, action, rid = match.groups()
    return _job(session.call(f"inspect_track_preset_job:expected_pid={pid}:job_id={rid}",
                             defer=False), action, int(pid), int(rid))


def run_command(session, project, action, *, timeout, checkpoint=None, selection=None, remember=None):
    if action not in ("open", "create"):
        raise ValueError("Unknown MediaBay command.")
    command = f"track_preset_native:action={action}:{project.wire}"
    if action == "create":
        if not selection or selection.get("status") != "selected":
            raise ValueError("Select one verified .trackpreset first.")
        path = selection["path"]
        if selection.get("project_view"):
            command += f":project_view={_hex(selection['project_view'])}"
        command += (f":hwnd={_hex(selection['hwnd'])}:expected_medium={_hex(selection['medium'])}"
                    f":expected_path_utf16le={path.encode('utf-16-le').hex()}")
    try:
        reply = session.call(command, writes=True, defer=False, checkpoint=checkpoint)
        job = _job(reply, action, project.pid)
    except BridgeError as exc:
        if exc.outcome != "unknown" or not exc.request_id:
            raise
        job = dict(state="unknown", error=str(exc), request_id=str(exc.request_id),
                   job_id=f"{project.pid}.{action}.{exc.request_id}", automatic_retry_allowed=False)
    if remember:
        remember(job["job_id"])
    deadline = time.monotonic() + timeout
    delay = .04
    while job["state"] in ("queued", "running"):
        try:
            if checkpoint:
                checkpoint()
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                job["error"] = "Still pending. Check job_id before another load."
                break
            time.sleep(min(delay, remaining))
            delay = min(.4, delay * 1.5)
            job = inspect_job(session, job["job_id"])
        except (BridgeError, ModalDialogUp, InterruptedError) as exc:
            job.update(error=str(exc), state="unknown")
            if isinstance(exc, ModalDialogUp):
                job.update(busy=True, reason="modal_dialog_open")
            break
        except CancelledError as exc:
            exc.add_note(f"MediaBay job {job['job_id']} may still be running. Inspect before resubmitting.")
            raise
    return job
