"""The menu of the project window on Cubase 16 (lane ui). The bridge serves the menu operations of 15, so the 15 code runs as it is;
only the project census and the way to find the project window differ: 15 asks for its window class, 16 goes by the title, the rule of
15 for a close (ui_ops.project_window)."""
from __future__ import annotations

import copy
from contextlib import contextmanager
from pathlib import PureWindowsPath

from .mailbox import BridgeError


class _Session:
    def __init__(self, real, only):
        self.real, self.only = real, only
        self.before_invoke = None

    def __getattr__(self, name):
        return getattr(self.real, name)

    def call(self, command, *args, **kwargs):
        if command.startswith("invoke_host_menu_path:") and self.before_invoke is not None:
            try:
                self.before_invoke()
            except (BridgeError, OSError) as exc:
                # Only the pre-dispatch observations can have failed here.
                raise BridgeError(f"{exc} The setup command was not sent.", outcome="not_submitted") from exc
        return self.real.call(command, *args, **kwargs)

    def bound_project16(self):      # core.host.active_project asks the session type for this name
        from .host16_reads import observe_project
        return observe_project(self.real, self.only)


class _Mailbox:
    def __init__(self, real, only):
        self.real, self.only = real, only

    def __getattr__(self, name):
        return getattr(self.real, name)

    @contextmanager
    def session(self, *args, **kwargs):
        with self.real.session(*args, **kwargs) as session:
            yield _Session(session, self.only)


def _title_stem(row):
    # A dirty marker may be outside the caption or adjacent to the saved name.
    title = str(row.get("title") or "").strip().strip("*").strip()
    return title.partition(" - ")[2].strip().strip("*").strip().casefold()


def _owner(studio, session, project):
    from .host16_project import window_identity
    frame = window_identity(session.real, session.only)
    info = (frame or {}).get("project") or {}
    windows = (frame or {}).get("project_windows") or {}
    if frame is not None and (info.get("id") != project.id or windows.get("active_project_id") != project.id):
        raise BridgeError("The active project changed before opening Expression Map Setup.")
    path = (info.get("document") or {}).get("path")
    # P43 does not bind native UWindow tokens to HWND. Use the 15 project-window rule
    # with this PID/thread and registry observation. Never use focus as a tie breaker.
    reply = studio._ui_lane().call("ui_windows")
    if (reply.get("ok") is not True or reply.get("truncated") is not False
            or (reply.get("pid"), reply.get("thread")) != (project.pid,project.thread)
            or not isinstance(reply.get("windows"), list)):
        raise BridgeError("The Cubase window list changed or is incomplete.")
    candidates = [w for w in reply["windows"] if isinstance(w,dict) and w.get("visible") is True
                  and str(w.get("title","")).lstrip("* ").startswith("Cubase")
                  and str(w.get("class","")).startswith("SteinbergWindowClass")
                  and w.get("thread",project.thread)==project.thread and w.get("ui_thread",True) is True]
    name = PureWindowsPath(path).stem.casefold() if path else None
    hits = [w for w in candidates if name and _title_stem(w) in (name, name+".cpr")]
    if not hits and len(candidates)==1 and (frame is None or windows.get("project_count")==1):
        # One unnamed project, legacy bridge, or a visibly abbreviated caption.
        label = _title_stem(candidates[0])
        title = str(candidates[0].get("title") or "")
        cropped = (label.endswith(("…","...")) or candidates[0].get("title_truncated") is True
                   or len(title.encode("utf-16-le","surrogatepass")) >= 2*511)  # host16_ui_lane.inc row
        if not name or not label or (cropped and name.startswith(label.removesuffix("…").removesuffix("...").rstrip())):
            hits = candidates
    if len(hits) != 1 or not hits[0].get("handle"):
        raise BridgeError("Cubase could not identify one menu window for the active project.")
    return hits[0]["handle"], windows.get("scope_epoch")


def view(studio):
    """`studio` itself on every other host."""
    from .host16_project import expected_16
    if not expected_16(studio):
        return studio
    from ..facade16 import _census16
    only = _census16(studio)
    if only is None:
        raise BridgeError("Could not verify the bound Cubase 16 host. Nothing was sent.", outcome="not_submitted")
    out = copy.copy(studio)
    out.mailbox = _Mailbox(studio.mailbox, only)

    def owner(session, project):
        handle, epoch = _owner(studio, session, project)
        if epoch is not None:
            # A checkpoint between menu inspection and posting may yield the UI.
            def verify():
                if _owner(studio, session, project) != (handle, epoch):
                    raise BridgeError("The active project or its menu window changed during setup.")
            session.before_invoke = verify
        return handle
    out.menu_owner = owner
    return out
