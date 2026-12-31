"""Observe one published open. Neither a command queue nor evidence that Cubase opened a document."""
from __future__ import annotations

from contextlib import suppress
from dataclasses import asdict, dataclass
import json
import os
from pathlib import Path
import re
from tempfile import NamedTemporaryFile
from time import time_ns

from .mailbox import _read_reply, _reply_identity, strict_loads


_NOTE = "client-open-observation.json"
_WIRE = re.compile(rb"([1-9]\d{0,19}) open_native_project:expected_pid=([1-9]\d{0,9}):"
                   rb"expected_active_root=(?:none|[0-9a-fA-F]+):path_hex=([a-fA-F0-9]+):activation=activate\r?\n?")
_LIMIT = 262144  # well above the encoded Win32 path limit; never copy an unrelated large edit


@dataclass(frozen=True)
class Opening:
    request_id: int
    pid: int
    thread: int | None
    path: str
    submitted_ns: int

    def host(self, reply: dict) -> bool:
        identity = _reply_identity(reply)
        return bool(identity and identity.pid == self.pid and
                    (self.thread is None or identity.thread == self.thread))

    def elapsed(self):
        ns = time_ns() - self.submitted_ns
        return round(ns / 1e9, 3) if ns >= 0 else None

    def fields(self):
        return {"request_id": str(self.request_id), "path": self.path, "pid": self.pid,
                "elapsed_seconds": self.elapsed()}

    def matches(self, ui):
        return (isinstance(ui, dict) and self.host(ui) and ui.get("lane") == "ui" and ui.get("ok") is True
                and str(ui.get("main_lane_last_request")) == str(self.request_id))


def _wire(payload, submitted_ns, host):
    m = _WIRE.fullmatch(payload)
    if not m:
        return None
    path = bytes.fromhex(m[3].decode("ascii")).decode("utf-8")
    pid = int(m[2])
    if not _path_ok(path) or (host and host.pid != pid):
        return None
    return Opening(int(m[1]), pid, host.thread if host else None, path, submitted_ns)


def _path_ok(path):
    return (isinstance(path, str) and "\0" not in path and path.lower().endswith(".cpr")
            and Path(path).is_absolute())


def remember(root: Path, payload: bytes, submitted_ns: int, host, ui=None) -> None:
    """Snapshot the issuer's real UI evidence or remember a timeout. Never store a replayable command."""
    staged = None
    try:
        job = _wire(payload, submitted_ns, host)
        if not job or not job.thread:
            return
        with NamedTemporaryFile(dir=root, suffix=".tmp", mode="w", encoding="utf-8", delete=False) as tmp:
            staged = Path(tmp.name)
            data = asdict(job)
            if job.matches(ui):
                keys = ("protocol", "lane", "id", "ok", "pid", "thread", "main_lane_last_request",
                        "main_lane_busy", "main_lane_busy_ms")
                data["ui_status"] = {key: ui.get(key) for key in keys}
            json.dump(data, tmp, ensure_ascii=False)
        os.replace(staged, root / _NOTE)
    except (OSError, ValueError, TypeError, MemoryError):
        pass  # diagnostic storage cannot change the original outcome
    finally:
        if staged:
            with suppress(OSError):
                staged.unlink(missing_ok=True)


def _json(path: Path, *, fresh=False):
    try:
        with path.open("rb") as f:
            if fresh and not 0 <= time_ns() - os.fstat(f.fileno()).st_mtime_ns <= 2_000_000_000:
                return {}
            raw = f.read(_LIMIT + 1)
        if len(raw) <= _LIMIT:
            data = strict_loads(raw.decode("utf-8"))
            if isinstance(data, dict):
                return data
    except (OSError, ValueError, MemoryError, RecursionError):
        pass
    return {}


def cached_status(root: Path, job: Opening) -> dict:
    """When the original client owns the mailbox, never race its UI watcher."""
    ui = _json(root / "bridge-ui-response.json", fresh=True)
    if not job.matches(ui):
        ui = _json(root / _NOTE, fresh=True).get("ui_status")
    return ui if job.matches(ui) else {}


def _published(root: Path) -> Opening | None:
    try:
        with (root / "bridge-request.txt").open("rb") as f:
            head = f.read(96)
            if b" open_native_project:" not in head:
                return None
            submitted_ns = os.fstat(f.fileno()).st_mtime_ns
            payload = head + f.read(_LIMIT + 1 - len(head))
        if len(payload) <= _LIMIT:
            prev = _json(root / "bridge-response.json")
            return _wire(payload, submitted_ns, _reply_identity(prev))
    except FileNotFoundError:
        raw = _json(root / _NOTE)
        if (_path_ok(raw.get("path")) and all(type(raw.get(k)) is int and 0 < raw[k] < 10**20
                for k in ("pid", "thread", "request_id", "submitted_ns"))):
            return Opening(raw["request_id"], raw["pid"], raw["thread"], raw["path"], raw["submitted_ns"])
    return None


def latest(root: Path) -> tuple[Opening | None, dict]:
    """Under the mailbox lock capture a late reply before the next main read replaces it."""
    try:
        job = _published(root)
        if job is None:
            return None, {}
        response = root / "bridge-response.json"
        reply = _json(response)
        if not reply:
            reply = _read_reply(response, identity_only=True)
        if _reply_identity(reply) and (not job.host(reply)
                or type(reply.get("id")) is int and reply["id"] > job.request_id):
            return None, {}
        if reply.get("id") != job.request_id and job.thread:
            reply = _json(root / "bridge-results" / f"p{job.pid}-t{job.thread}-r{job.request_id}.json")
        if job.host(reply) and reply.get("id") == job.request_id:
            return job, reply
        return job, {}
    except (OSError, ValueError, MemoryError):
        return None, {}


def settle(root: Path) -> None:
    # A verified newer main reply retired the timed-out request, inside the same client lock.
    with suppress(OSError):
        path = root / _NOTE
        if path.is_file():
            path.unlink(missing_ok=True)


def pending(root: Path) -> Opening | None:
    """An exact response, a later response or a different host retires the observation."""
    job, reply = latest(root)
    return job if not reply else None


def observation(root: Path, job: Opening, ui: dict, windows: list[dict], *, sample: str) -> dict:
    """A matching live handler proves execution, never percent-complete or ownership of a dialog."""
    from ..adapters import ui_ops, load_progress
    modals = ui_ops._lifecycle_windows(windows, ignore_progress=True)
    blocker = ui_ops._window_summary(modals[0]) if modals else None
    progress = [w.get("title") for w in windows if w.get("visible") and load_progress.is_progress(w, opening=True)]
    exact = job.matches(ui)
    live = exact and ui.get("main_lane_busy") is True
    state = "question" if blocker else "opening" if live else "unconfirmed"
    hint = ("Leave the dialog to the user. " if blocker else
            "Cubase was executing this open. " if live else "The published open has no confirmed result. ")
    hint += "Check cubase_status for the active document path. Do not repeat the open."
    facts = {**job.fields(), "state": state, "sample": sample if exact else "published_request",
             **({"main_lane_busy_ms": ui.get("main_lane_busy_ms")} if live else {}),
             **({"visible_progress_titles": progress} if progress else {})}
    return {"connected": False, "cubase_pid": job.pid, "mailbox": str(root), "active_project": None,
            "request_id": str(job.request_id), "last_mailbox_request_id": str(job.request_id),
            "status": "busy", "busy": True, "result_unknown": True, "automatic_retry_allowed": False,
            "reason": "modal_dialog_open" if blocker else "project_open_in_progress" if live else "project_open_unconfirmed",
            "project_open": facts, "actionable_hint": hint,
            **({"stopped_on": blocker, "blocking_dialog_detail": [blocker]} if blocker else {}),
            **({"ui_lane": ui} if exact else {})}
