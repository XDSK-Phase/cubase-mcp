"""Read the stock Mixdown's opt-in, read-only process-scoped observation."""

from __future__ import annotations

import ctypes
from contextlib import contextmanager
from ctypes import wintypes
import re
from secrets import token_hex
from struct import Struct
from threading import Lock
from weakref import WeakKeyDictionary


TOKEN_PATTERN = r"[0-9a-f]{32}"
PROJECT_ID_PATTERN = r"[1-9][0-9]{0,9}\.[1-9][0-9]{0,9}\.[1-9a-f][0-9a-f]{0,15}"
SNAPSHOT = Struct("<8sIIIIQQQQ")
PHASES = {1: "pending", 2: "vendor_call_active", 3: "verifying", 4: "finished"}
FILE_MAP_READ = 0x0004
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
SYNCHRONIZE = 0x00100000
WAIT_TIMEOUT = 0x00000102

# The normal service serializes writes. Keep only this Studio's outstanding
# identities here, never a mailbox session, user project or cached phase.
_watch_lock = Lock()
_watching = WeakKeyDictionary()


@contextmanager
def observing_export(studio, project_id: str, status_token: str | None):
    token = validate_token(status_token) if status_token is not None else token_hex(16)
    key = object()
    with _watch_lock:
        _watching.setdefault(studio, {})[key] = (project_id, token)
    try:
        yield token
    finally:
        with _watch_lock:
            _watching[studio].pop(key, None)


def _stop_api():
    api = ctypes.WinDLL("kernel32", use_last_error=True)
    for name, args, ret in (
        ("CreateEventW", (ctypes.c_void_p, wintypes.BOOL, wintypes.BOOL, wintypes.LPCWSTR), wintypes.HANDLE),
        ("OpenEventW", (wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR), wintypes.HANDLE),
        ("SetEvent", (wintypes.HANDLE,), wintypes.BOOL),
        ("WaitForSingleObject", (wintypes.HANDLE, wintypes.DWORD), wintypes.DWORD),
        ("CloseHandle", (wintypes.HANDLE,), wintypes.BOOL),
    ):
        fn = getattr(api, name)
        fn.argtypes, fn.restype = args, ret
    return api


def _stop_name(project_id, token, request):
    return f"Local\\CubaseMCP.StemRemainder.v1.{project_id}.{token}.{request}"


def _remainder_event(project_id, token, request, *, signal):
    """Only the producer creates the event. An observer cannot create one."""
    try:
        api = _stop_api()
        event = api.OpenEventW(0x0002 if signal else SYNCHRONIZE, False, _stop_name(project_id, token, request))
        if not event:
            return False
        try:
            return bool(api.SetEvent(event)) if signal else api.WaitForSingleObject(event, 0) == WAIT_TIMEOUT
        finally:
            api.CloseHandle(event)
    except (OSError, AttributeError):
        return False


class _Remainder:
    def __init__(self, project_id, token):
        self.project_id, self.token = project_id, token
        self.api = self.event = None
        self.requested = False

    def offer(self, request, command):
        if f":status_token={self.token}:" not in command:
            return
        # The existing ladder can raise a level on a proven preflight
        # refusal. It owns that decision. Follow the actual request ID.
        if self.event:
            self.finish()
        if self.requested:
            return
        try:
            self.api = _stop_api()
            name = _stop_name(self.project_id, self.token, request)
            ctypes.set_last_error(0)
            handle = self.api.CreateEventW(None, True, False, name)
            if handle and ctypes.get_last_error() == 183:  # do not adopt an existing object
                self.api.CloseHandle(handle)
            else:
                self.event = handle
        except (OSError, AttributeError):
            pass  # observation unavailable, leave native export alone

    def finish(self):
        if self.event:
            try:
                self.requested = self.api.WaitForSingleObject(self.event, 0) == 0
            finally:
                self.api.CloseHandle(self.event)
                self.event = None


@contextmanager
def remaining_window(session, project_id, token, enabled):
    """The event exists only while a non-final file is in the local writer."""
    window = _Remainder(project_id, token)
    if not enabled:
        yield window
        return
    prior = getattr(session, "_stem_remainder", None)
    session._stem_remainder = window
    try:
        yield window
    finally:
        session._stem_remainder = prior
        window.finish()


def studio_observation(studio, project_id: str | None, status_token: str | None, *,
                       job_id=None, stop_after_request_id=None) -> dict:
    """Observe the read-only host mapping. Only an explicit stop can signal a client event."""
    stopping = stop_after_request_id is not None
    supplied = project_id is not None and status_token is not None
    if stopping and (type(job_id) is not int or job_id <= 0 or
                     not isinstance(stop_after_request_id, str) or
                     re.fullmatch(r"[1-9][0-9]{0,19}", stop_after_request_id) is None):
        raise ValueError("Pass stop_remaining_args from mixdown_status, including the current job and request IDs.")
    if stopping and (project_id is None) != (status_token is None):
        raise ValueError("For a scoped stop pass both project_id and status_token from this export.")
    missed = {"status": "unknown", "busy": None, "in_flight_cancel_supported": False,
              "ok": False, "cancel_applied": False, "remaining_stop_signaled": False,
              "job_id": job_id, "error": "no_matching_live_stem_remainder",
              "next": "No stop sent. Check the original batch reply. Never replay an uncertain export."}
    from ..core.mailbox import BridgeError

    expected = getattr(studio.mailbox, "expected_project_id", None)
    if project_id is not None and expected is not None and expected != project_id:
        raise BridgeError("The export observation must use the attached project's exact ID.")
    if project_id is None or status_token is None:
        with _watch_lock:
            candidates = [(pid, tok) for pid, tok in _watching.get(studio, {}).values()
                          if project_id in (None, pid) and expected in (None, pid) and status_token in (None, tok)]
        if len(candidates) != 1:
            if stopping:
                return missed
            return {"status": "unknown", "busy": None, "in_flight_cancel_supported": False,
                    "failure": "no_unique_active_export_in_this_session", "ambiguous": len(candidates) > 1,
                    "next": "Use the exact project_id and status_token or mixdown_poll with the returned job_id."}
        project_id, status_token = candidates[0]
    observed = observe_mixdown_status(project_id, status_token)
    request = observed.get("request_id")
    if job_id is not None and (type(job_id) is not int or job_id <= 0 or
            (job_id != observed.get("job_id") and str(job_id) != request)):
        if stopping:
            return missed
        return {"project_id": project_id, "job_id": job_id, "status": "unknown", "busy": None,
                "in_flight_cancel_supported": False, "failure": "no_matching_live_export_job",
                "next": "Check the original job result. Do not restart the export."}
    live = (observed.get("project_id") == project_id and observed.get("busy") is True
            and type(observed.get("job_id")) is int and observed["job_id"] > 0 and request)
    if stopping:
        if not live or job_id != observed["job_id"] or request != stop_after_request_id:
            return missed
        if not _remainder_event(project_id, status_token, request, signal=True):
            return missed
        return {**observed, "ok": True, "remaining_stop_signaled": True,
                "cancel_applied": False, "stop_scope": "unstarted_channels_in_this_call",
                "next": "Stop requested for later files only. Check the original batch for stopped_between_files and not_attempted. The current file can finish."}
    if live and _remainder_event(project_id, status_token, request, signal=False):
        args = {"action": "mixdown_cancel", "job_id": observed["job_id"], "stop_after_request_id": request}
        if supplied:
            args.update(project_id=project_id, status_token=status_token)
        observed = {**observed, "stop_remaining_args": args}
    return observed


def validate_token(value: str) -> str:
    if not isinstance(value, str) or re.fullmatch(TOKEN_PATTERN, value) is None:
        raise ValueError("status_token must contain exactly 32 lowercase hexadecimal characters.")
    return value


def _project_identity(project_id: str) -> tuple[int, int, int]:
    if not isinstance(project_id, str) or re.fullmatch(PROJECT_ID_PATTERN, project_id) is None:
        raise ValueError("Provide the exact project ID from project_overview.")
    pid, thread, root = project_id.split(".")
    if int(pid) > 0xFFFFFFFF or int(thread) > 0xFFFFFFFF:
        raise ValueError("Project PID or bridge thread is out of range.")
    return int(pid), int(thread), int(root, 16)


def _windows() -> ctypes.WinDLL:
    api = ctypes.WinDLL("kernel32", use_last_error=True)
    signatures = {
        "OpenFileMappingW": (wintypes.HANDLE, (wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR)),
        "MapViewOfFile": (ctypes.c_void_p, (wintypes.HANDLE, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.c_size_t)),
        "UnmapViewOfFile": (wintypes.BOOL, (ctypes.c_void_p,)),
        "OpenProcess": (wintypes.HANDLE, (wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)),
        "WaitForSingleObject": (wintypes.DWORD, (wintypes.HANDLE, wintypes.DWORD)),
        "GetProcessTimes": (wintypes.BOOL, (wintypes.HANDLE,) + (ctypes.POINTER(wintypes.FILETIME),) * 4),
        "CloseHandle": (wintypes.BOOL, (wintypes.HANDLE,)),
    }
    for name, (result, args) in signatures.items():
        function = getattr(api, name)
        function.restype = result
        function.argtypes = args
    return api


def _decode(data: bytes, identity: tuple[int, int, int]) -> tuple[int, int, int, int] | None:
    signature, version, phase, pid, thread, project, request, job, created = SNAPSHOT.unpack(data)
    if (signature != b"CMCPMIX1" or version != 1 or phase not in PHASES
            or (pid, thread, project) != identity or not request or not job or not created):
        return None
    return phase, request, job, created


def _process_created(api: ctypes.WinDLL, handle: int) -> int | None:
    if api.WaitForSingleObject(handle, 0) != WAIT_TIMEOUT:
        return None
    timestamp, exited, kernel, user = (wintypes.FILETIME() for _ in range(4))
    if api.GetProcessTimes(handle, ctypes.byref(timestamp), ctypes.byref(exited), ctypes.byref(kernel), ctypes.byref(user)):
        return (timestamp.dwHighDateTime << 32) | timestamp.dwLowDateTime
    return None


def observe_mixdown_status(project_id: str, status_token: str) -> dict:
    token = validate_token(status_token)
    identity = _project_identity(project_id)
    pid, _, _ = identity
    unknown = {
        "project_id": project_id,
        "status": "unknown",
        "busy": None,
        "in_flight_cancel_supported": False,
        "failure": "no_matching_live_export_observation",
        "next": "This observes a running export only. For a completed job use its original reply or mixdown_poll with its job_id. Do not start a new export.",
    }
    api = _windows()
    process = api.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, False, pid)
    if not process:
        return unknown
    try:
        mapping = api.OpenFileMappingW(FILE_MAP_READ, False, f"Local\\CubaseMCP.Mixdown.v1.{pid}.{token}")
        if not mapping:
            return unknown
        try:
            view = api.MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, SNAPSHOT.size)
            if not view:
                return unknown
            try:
                first = _decode(ctypes.string_at(view, SNAPSHOT.size), identity)
                if first is None or _process_created(api, process) != first[3]:
                    return unknown
                second = _decode(ctypes.string_at(view, SNAPSHOT.size), identity)
                if (second is None or second[1:] != first[1:] or second[0] < first[0]
                        or api.WaitForSingleObject(process, 0) != WAIT_TIMEOUT):
                    return unknown
            finally:
                api.UnmapViewOfFile(view)
        finally:
            api.CloseHandle(mapping)
    finally:
        api.CloseHandle(process)
    phase, request, job, _ = second
    from time import time_ns
    now_ns = time_ns()
    age = round((now_ns - request) / 1e9, 3) if 10**18 <= request <= now_ns else None
    return {
        "progress": {"basis": "phase_only", "phase": PHASES[phase],
                     "approx_request_age_seconds": age, "percent": None, "eta_seconds": None},
        "project_id": project_id,
        "status": PHASES[phase],
        "busy": phase < 4,
        "job_id": job,
        "request_id": str(request),
        "in_flight_cancel_supported": False,
        "observation": "native_export_owned_process_mapping",
    }
