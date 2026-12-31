"""Load a sound through the plug-in's OWN preset browser (deploy 30, build 28922e2d05f282ab).

The bridge drives the instrument's editor (drive_plugin_editor) with the steps of a per-plug-in browser profile
(core/plugin_browser_profiles.json): open the browser, type the name into its search field, pick the first result.

Proven live (deploy 30, message method, editor parked off-screen, Cubase never took the foreground):
Serum 2 ('808 - Diesel'), Vital ('zZ-Wobble'), Nexus ('[Vintage Synths 3] Mellow Keys'; needs a mouse-move before each
click). Nexus crashed Cubase once when Enter was sent in its search field (real input), so profiles never send Enter.

Verification never trusts a capture or image diff taken while the editor is parked (no repaint off-screen): it is the
plug-in's state (changed vs the capture before) plus, where the plug-in keeps it, the asked name inside that state.
Order: open the editor off-screen -> capture state (receipt + archive) -> geometry -> drive -> wait for the sequence ->
inspect state -> close the editor -> settle keep=1 -> second capture (archive) for the name check -> settle keep=1.
"""

from __future__ import annotations

from collections.abc import Callable
import ctypes
from ctypes import wintypes
from dataclasses import dataclass, field
import json
from pathlib import Path
import time
import uuid

from ..core.host import Project
from ..core.mailbox import BridgeError, MailboxSession, ModalDialogUp
from ..core.ui_lane import external_census
from .plugin_file_drop import _close_wire, _hex, _open_wire, _state_wire, editor_busy, editor_released, editor_unconfirmed, wait_editor
from .sound_ops import capture_blocked

PROFILES_PATH = Path(__file__).resolve().parent.parent / "core" / "plugin_browser_profiles.json"
NO_PROFILE = "no browser profile yet"
_CACHE: dict | None = None


@dataclass(frozen=True)
class BrowserContext:
    """An open off-screen plug-in editor with its preset browser open, reusable for consecutive preset switches."""
    project_id: str
    native_track: str
    track_ref: str
    cid: str
    editor_receipt: int
    client_size: tuple[int, int]
    opened_at: float
    window_handle: str | None = None
    existing_menus: frozenset[str] | None = None
    plugin_id: str | None = None
    # Preserve identity for the normal close path, never for another search.
    close_only: bool = field(default=False, kw_only=True, repr=False, compare=False)


def close_browser_context(session: MailboxSession, project: Project, ctx: BrowserContext) -> bool:
    """Close a previously cached off-screen plug-in editor cleanly."""
    try:
        closed = session.call(_close_wire(project, ctx.native_track, ctx.track_ref, ctx.cid, int(ctx.editor_receipt)), writes=True)
        return _confirm_browser_closed(closed, project.pid, ctx.window_handle, ctx.existing_menus)[0]
    except BridgeError:
        return False


def profile_for_ext(ext: str, profiles: dict | None = None) -> dict | None:
    """Return the single browser profile handling file extension `ext` (e.g. '.serumpreset'), or None."""
    want = (ext or "").casefold()
    if not want:
        return None
    data = profiles or load_profiles()
    for p in data.get("profiles") or []:
        if want in [e.casefold() for e in p.get("file_exts") or []]:
            return p
    return None


def load_profiles(path: Path | None = None) -> dict:
    global _CACHE
    if path is not None:
        return json.loads(Path(path).read_text(encoding="utf-8"))
    if _CACHE is None:
        _CACHE = json.loads(PROFILES_PATH.read_text(encoding="utf-8"))
    return _CACHE


def profile_for(class_id: str | None = None, plugin: str | None = None, profiles: dict | None = None) -> dict | None:
    data = profiles or load_profiles()
    cid = (class_id or "").upper()
    name = (plugin or "").casefold()
    for p in data.get("profiles") or []:
        if cid and cid in [c.upper() for c in p.get("class_ids") or []]:
            return p
        if name and name == str(p.get("plugin") or "").casefold():
            return p
    return None


def why_not_profiled(plugin: str | None, profiles: dict | None = None) -> str:
    data = profiles or load_profiles()
    extra = (data.get("not_profiled") or {}).get(plugin or "")
    return f"{NO_PROFILE} for {plugin or 'this plug-in'}" + (f" ({extra})" if extra else "")


def in_library(profile: dict, path: str) -> bool:
    """Is this file one the plug-in's own browser lists (inside a library folder the profile names)?"""
    low = str(path).casefold()
    if profile.get("file_exts") and not any(low.endswith(e) for e in profile["file_exts"]):
        return False
    return any(m.casefold() in low for m in profile.get("library_markers") or [])


def query_for(profile: dict, name: str) -> str:
    """The words to type for a file's name (Nexus files carry a two-letter category prefix its browser shows as a badge)."""
    import re
    rx = profile.get("query_strip_regex")
    return (re.sub(rx, "", name, count=1) if rx else name).strip()


def _hex16(text: str) -> str:
    return "".join(f"{ord(c):04x}" for c in text)


def steps_wire(profile: dict, client_size: tuple[int, int] | list[int], text: str, *, reuse: bool = False) -> str:
    """The profile's steps as drive_plugin_editor steps in client pixels (max 32 steps, wait <= 5000 each)."""
    cw, ch = int(client_size[0]), int(client_size[1])
    if cw <= 0 or ch <= 0:
        raise ValueError("The editor reported no client size.")
    hover = bool(profile.get("hover"))
    raw_steps = (profile.get("reuse_steps") if reuse else None) or profile.get("steps") or []
    out: list[str] = []
    for step in raw_steps:
        kind = step[0]
        if kind in ("click", "dclick", "rclick"):
            x, y = round(float(step[1]) * cw), round(float(step[2]) * ch)
            if hover:
                out += [f"move@{max(0, x - 8)},{y}", "wait@60", f"move@{x},{y}", "wait@60"]
            out.append(f"{kind}@{x},{y}")
        elif kind == "key":
            out.append(f"key@{step[1]}")
        elif kind == "text":
            out.append(f"text@{_hex16(text)}")
        elif kind == "wait":
            ms = int(step[1])
            while ms > 0:
                out.append(f"wait@{min(ms, 5000)}")
                ms -= 5000
        else:
            raise ValueError(f"Unknown profile step {kind!r}.")
    if len(out) > 32:
        raise ValueError(f"The profile has {len(out)} steps; the bridge takes at most 32.")
    waits = sum(int(x.split("@", 1)[1]) for x in out if x.startswith("wait@"))
    if waits > 15000:
        raise ValueError(f"The profile waits {waits} ms in total; the bridge takes at most 15000.")
    return ";".join(out)


def name_in_state(folder: Path, name: str) -> bool | None:
    """Does the archived plug-in state name this preset? None when nothing was archived."""
    files = [f for f in Path(folder).rglob("*.bin") if f.is_file()] if Path(folder).is_dir() else []
    if not files or not name.strip():
        return None
    needles = {name.encode("utf-8"), name.encode("utf-16-le")}
    low = name.casefold().encode("utf-8")
    for f in files:
        data = f.read_bytes()
        if any(n in data for n in needles) or low in data.lower():
            return True
    return False


def cubase_is_foreground(pid: int | None) -> bool | None:
    """Is a window of Cubase (pid) the foreground window right now? None when it cannot be read."""
    if not pid:
        return None
    try:
        user32 = ctypes.windll.user32
        hwnd = user32.GetForegroundWindow()
        owner = ctypes.c_ulong(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        return int(owner.value) == int(pid)
    except (AttributeError, OSError):
        return None


def _wait_sequence(session: MailboxSession, seq: int, timeout_s: float, checkpoint, *, poll_s: float = 0.15) -> dict:
    t0, res = time.monotonic(), {}
    while time.monotonic() - t0 < timeout_s:
        if checkpoint is not None:
            checkpoint()
        time.sleep(poll_s)
        res = session.call(f"inspect_plugin_editor_input:sequence={seq}")
        if res.get("state") in ("finished", "aborted"):
            return res
    return res | {"last_state": res.get("state"), "state": "timeout"}


def _menu_handles(windows: list[dict]) -> frozenset[str]:
    return frozenset(w["handle"] for w in windows if w.get("class") == "#32768" and w.get("handle"))


class _GuiThreadInfo(ctypes.Structure):
    _fields_ = [("size", wintypes.DWORD), ("flags", wintypes.DWORD), ("active", wintypes.HWND),
                ("focus", wintypes.HWND), ("capture", wintypes.HWND), ("menu_owner", wintypes.HWND),
                ("move_size", wintypes.HWND), ("caret", wintypes.HWND), ("caret_rect", wintypes.RECT)]


def _post_category_menu_escape(pid: int, editor: str, menu: str) -> bool:
    """Dismiss only the new native menu on the parked editor's GUI thread. No focus change."""
    user = ctypes.WinDLL("user32", use_last_error=True)
    editor_hwnd, menu_hwnd = (wintypes.HWND(int(h, 16)) for h in (editor, menu))
    editor_pid, menu_pid = wintypes.DWORD(), wintypes.DWORD()
    editor_thread = user.GetWindowThreadProcessId(editor_hwnd, ctypes.byref(editor_pid))
    menu_thread = user.GetWindowThreadProcessId(menu_hwnd, ctypes.byref(menu_pid))
    menu_class = ctypes.create_unicode_buffer(32)
    user.GetClassNameW(menu_hwnd, menu_class, len(menu_class))
    if not editor_thread or menu_thread != editor_thread or editor_pid.value != pid or menu_pid.value != pid:
        return False
    if menu_class.value != "#32768":
        return False
    info = _GuiThreadInfo(size=ctypes.sizeof(_GuiThreadInfo))
    if not user.GetGUIThreadInfo(editor_thread, ctypes.byref(info)):
        return False
    if info.active != editor_hwnd.value or not info.flags & 0x4:  # GUI_INMENUMODE
        return False

    # A native menu loop can stop the mailbox's timer. Posted keys reach the exact
    # menu without activating the off-screen editor or moving the real cursor.
    user.PostMessageW.argtypes = (wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)
    key_down = user.PostMessageW(menu_hwnd, 0x0100, 0x1B, 0x00010001)
    key_up = user.PostMessageW(menu_hwnd, 0x0101, 0x1B, 0xC0010001)
    return bool(key_down and key_up)


def _confirm_browser_closed(closed: dict, pid: int, editor: str | None,
                            existing_menus: frozenset[str] | None) -> tuple[bool, bool]:
    acknowledged = closed.get("ok") is True and (closed.get("after") or {}).get("editor_open") is not True
    if not acknowledged or not editor or existing_menus is None:
        return acknowledged, False
    deadline = time.monotonic() + 1.0
    posted = False
    while time.monotonic() < deadline:
        windows = external_census(pid)
        if all(w["handle"] != editor for w in windows):
            return True, posted
        menus = _menu_handles(windows) - existing_menus
        if len(menus) == 1 and not posted:
            posted = _post_category_menu_escape(pid, editor, next(iter(menus)))
        time.sleep(0.05)
    return False, False


def _ui_evidence(out, stage, reply):
    row = {key: reply[key] for key in ("foreground_changed","foreground_restored","cursor_restored",
           "active_window_restored") if type(reply.get(key)) is bool}
    if reply.get("id") is not None:
        row["request_id"]=str(reply["id"])
    out.setdefault("ui_evidence", {})[stage]=row
    if row.get("foreground_changed"):
        out["took_foreground"]=True


def _release_capture(session, project, track_ref, receipt, out, *, name=False):
    """Only the same capture can be retired. A name check has its own receipt."""
    key = "name_capture" if name else "state_capture"
    out[f"{key}_receipt"] = str(receipt)
    try:
        r = session.call(_state_wire("settle", project, track_ref, receipt=receipt, keep=1), writes=True)
        ok = (r.get("ok") is True and not r.get("error") and not r.get("result_unknown")
              and r.get("receipt_pending") is not True and r.get("receipt_settled") is not False
              and r.get("settled_receipt_id", receipt) == receipt)
        why, rid = r.get("error"), r.get("id")
    except (BridgeError, ModalDialogUp, OSError, ValueError) as exc:
        ok, why, rid = False, str(exc), getattr(exc, "request_id", None)
    out[f"{key}_released"] = ok
    if rid is not None:
        out[f"{key}_release_request_id"] = str(rid)
    if not ok:
        out.update(status="incomplete", receipt_released=False, receipt_id=str(receipt),
                   outcome="unknown", result_unknown=True, do_not_replay=True, automatic_retry_allowed=False,
                   error=why or "The preset-state capture release could not be confirmed. Do not repeat the load.")
    elif not name:
        out["receipt_released"] = True


def _yield_editor(out: dict, res: dict, seq: int, editor: int) -> None:
    """A desktop handoff ends this attempt. A retired handle never proves a window closed."""
    rid = res.get("released_editor_receipt")
    exact = (type(seq) is int and seq > 0 and type(res.get("input_sequence")) is int
             and res["input_sequence"] == seq and type(editor) is int and editor > 0
             and type(res.get("editor_receipt")) is int and res["editor_receipt"] == editor
             and res.get("method") == "input" and res.get("state") == "aborted"
             and res.get("ok") is True and not res.get("result_unknown"))
    released = exact and type(rid) is int and rid == editor
    unsent = (exact and res.get("physical_input_sent") is False and res.get("pointer_input_sent") is False
              and (released or type(rid) is int and rid == 0))
    out.update(status="incomplete", reason="editor_input_user_takeover", user_takeover=True,
               handoff_reason=res.get("handoff_reason"), input_source_confirmed=False,
               input_sequence=seq, request_id=out["drive_request_id"],
               editor_closed=False, editor_receipt_released=released, busy=True, do_not_replay=True,
               automatic_retry_allowed=False, written=False if unsent else None, result_unknown=not unsent,
               outcome="not_submitted" if unsent else "unknown",
               error=("Desktop input changed. No preset input was sent. The editor was left untouched." if unsent else
                      "Editor input yielded to desktop activity. The preset result is unknown. Do not replay."))
    if unsent:
        out["file_submitted"] = False
    if released:
        out["released_editor_receipt"] = rid
    else:
        out.update(editor_receipt=editor, editor_cleanup_pending=True)


def _wait_for_editor(session, opened: dict, editor, checkpoint) -> dict:
    """The open response describes a slot. The poll describes a window, with no after field."""
    if opened.get("result_unknown") or opened.get("execution_unknown"):
        return dict(opened, ok=False, result_unknown=True)
    if "window_control" in opened or callable(getattr(session, "bound_project16", None)):
        observed = wait_editor(session, opened, checkpoint)
        # Legacy 16 inspections can carry a changed receipt without the
        # uncertainty flag. Neither drive nor close the now-unproven editor.
        if (observed.get("error") == "editor_receipt_changed_during_open"
                or observed.get("result_unknown") or observed.get("execution_unknown")):
            return dict(observed, ok=False, result_unknown=True)
        return observed
    if opened.get("ok") is True:
        return opened
    late = {"no_new_visible_window_yet_call_inspect_plugin_editor", "editor_window_not_identified"}
    if not editor or opened.get("error") not in late or opened.get("result_unknown"):
        return opened
    deadline = time.monotonic() + 5.0
    while time.monotonic() < deadline:
        if checkpoint is not None:
            checkpoint()
        time.sleep(0.25)
        observed = session.call(f"inspect_plugin_editor:editor_receipt={editor}")
        if str(observed.get("editor_receipt", editor)) != str(editor):
            return dict(observed, ok=False, error="plugin_editor_receipt_changed", result_unknown=True)
        if observed.get("result_unknown") or observed.get("execution_unknown"):
            return dict(observed, ok=False, result_unknown=True)
        handle = (observed.get("window") or {}).get("handle")
        if observed.get("ok") is True and handle not in (None, "", 0, "0"):
            return observed
        if observed.get("error") not in (*late, None, ""):
            return observed
        opened = dict(observed, ok=False, error="editor_window_not_identified")
    return opened


def load_by_browser(
    session: MailboxSession,
    project: Project,
    *,
    native_track: str,
    track_ref: str,
    cid: str,
    query: str,
    profile: dict,
    archive_root: Path,
    foreground: str = "auto",
    cubase_pid: int | None = None,
    checkpoint: Callable[[], None] | None = None,
    timeout_s: float = 60.0,
    capture_window: Callable[[str], bytes] | None = None,
    reuse_context: BrowserContext | None = None,
    keep_open: bool = False,
    plugin_id: str | None = None,
) -> dict:
    """Type `query` into the plug-in's browser and load the first result. Never sends Enter."""
    t_total0 = time.monotonic()
    method = str(profile.get("method") or "message")
    out: dict = {"route": "plugin_browser", "plugin": profile.get("plugin"), "query": query, "method": method,
                 "status": "failed", "took_foreground": False, "browser_reused": False}
    if method == "input":
        fg = cubase_is_foreground(cubase_pid)
        if foreground == "refuse" or (foreground == "auto" and fg is not True):
            out.update(status="not_loaded", written=False, foreground_refused=True,
                       error=(f"Nothing was changed: {profile.get('plugin')}'s browser needs real mouse/keyboard input, which "
                              "takes the foreground and moves the cursor for a few seconds"
                              + (" and Cubase is not the foreground app" if fg is False else "")
                              + ". Call again with foreground='allow' when that is acceptable."))
            return out
    text = query.strip()
    if not text:
        raise ValueError("The plug-in browser route needs the preset name to search for.")

    can_reuse = (
        reuse_context is not None
        and not getattr(reuse_context, "close_only", False)
        and reuse_context.project_id == project.id
        and reuse_context.track_ref == track_ref
        and reuse_context.cid.upper() == cid.upper()
        # Review 2026-12-17: a parked browser is reused only for a KNOWN instance - a non-empty plugin_id read for
        # this load that equals the one the browser was opened on. When the identity could not be read (parameter
        # page unavailable) two different instances would both key as "unknown": that load runs one-shot instead
        # (opens its own editor, closes it), at no extra request for the normal path.
        and bool(plugin_id) and reuse_context.plugin_id == plugin_id
        and bool(profile.get("reuse_steps"))
    )
    editor = reuse_context.editor_receipt if can_reuse else None
    size: list[int] | tuple[int, int] = reuse_context.client_size if can_reuse else [0, 0]
    window_handle = reuse_context.window_handle if can_reuse else None
    existing_menus = reuse_context.existing_menus if can_reuse else None
    reused = False

    if can_reuse:
        # Confirm the cached editor receipt is still open before reusing; if gone, open fresh below.
        try:
            chk = session.call(f"inspect_plugin_editor:editor_receipt={editor}")
            if chk.get("error") == "editor_owner_changed_before_inspect":
                out.update(status="incomplete", reason="editor_owner_changed", outcome="changed_or_unavailable",
                           written=False, file_submitted=False, do_not_replay=True, automatic_retry_allowed=False,
                           request_id=str(chk.get("id")), native_error=chk["error"], editor_receipt=editor,
                           error="The cached editor no longer belongs to the selected instance. No input was sent.")
                return out
            if (chk.get("result_unknown") or chk.get("editor_receipt", editor) != editor):
                out.update(status="incomplete", outcome="changed_or_unavailable", file_submitted=False,
                           do_not_replay=True, automatic_retry_allowed=False, request_id=str(chk.get("id")),
                           error="Could not confirm the cached editor receipt. No input was sent.")
                return out
            if editor_unconfirmed(out, chk):
                out["editor_receipt"] = editor
                return out
            is_open = (
                chk.get("ok") is True
                and (
                    chk.get("editor_receipt") == editor
                    or chk.get("editor_open") is True
                    or (chk.get("after") or {}).get("editor_open") is True
                )
            )
            if is_open:
                reused = True
                out["browser_reused"] = True
                out["editor_parked_offscreen"] = True
            else:
                editor = None
        except BridgeError:
            editor = None

    if not reused:
        if cubase_pid and profile.get("dismiss_category_menu"):
            existing_menus = _menu_handles(external_census(cubase_pid))
        opened = session.call(_open_wire(project, native_track, track_ref, cid), writes=True, checkpoint=checkpoint)
        _ui_evidence(out, "open", opened)
        out["open_request_id"] = str(opened.get("id"))
        if opened.get("blocking_editor"):
            out["blocking_editor"] = opened["blocking_editor"]
        if editor_busy(out, opened):
            return out
        out["editor_parked_offscreen"] = opened.get("parked_offscreen")
        editor = opened.get("editor_receipt")
        try:
            opened = _wait_for_editor(session, opened, editor, checkpoint)
        except BaseException as exc:
            # The opening itself succeeded, but a checkpoint or a polling read failed.
            # Release only the receipt we opened. Never replay the open.
            if editor and getattr(exc, "outcome", None) != "unknown":
                try:
                    session.call(_close_wire(project, native_track, track_ref, cid, int(editor)), writes=True)
                except (RuntimeError, OSError, ValueError):
                    pass
            raise
        out["editor_parked_offscreen"] = opened.get("parked_offscreen")
        inspected = opened.get("inspect_request_id")
        if inspected is None and opened.get("id") is not None and str(opened["id"]) != out["open_request_id"]:
            inspected = opened["id"]
        if inspected is not None:
            _ui_evidence(out, "inspect_editor", dict(opened, id=inspected))
            if opened.get("ok") is True:
                out["editor_ready_request_id"] = str(inspected)
        if opened.get("ok") is not True or not editor:
            no_window = editor_unconfirmed(out, opened)
            if opened.get("result_unknown") is True:
                out.update(result_unknown=True, outcome="unknown", do_not_replay=True, automatic_retry_allowed=False,
                           request_id=out["open_request_id"], editor_receipt=editor)
            elif editor:
                try:
                    closed_err = session.call(_close_wire(project, native_track, track_ref, cid, int(editor)), writes=True)
                    _ui_evidence(out,"close_after_error",closed_err)
                    out["editor_closed"] = closed_err.get("ok") is True and (closed_err.get("after") or {}).get("editor_open") is not True
                    if release := editor_released(closed_err, int(editor)):
                        out.update(release)
                except BridgeError:
                    out["editor_closed"] = False
            if no_window:
                return out
            prefix = "Result unknown: " if out.get("result_unknown") else "Nothing was changed: "
            out["error"] = f"{prefix}the plug-in editor did not open ({opened.get('error') or 'no receipt'})."
            return out
        window_handle = (opened.get("window") or {}).get("handle")

    receipt = 0
    sent_input = False
    leave_editor = False
    keep_ctx: BrowserContext | None = None
    try:
        if not reused:
            open_settle_s = float(profile.get("open_settle_s", 1.5))
            if open_settle_s > 0:
                time.sleep(open_settle_s)  # live: some plug-ins write editor state into their own state when the editor opens
        run = (Path(archive_root) / f"browser-{uuid.uuid4().hex[:12]}").resolve()
        (run / "before").mkdir(parents=True, exist_ok=True)
        cap = session.call(_state_wire("capture", project, track_ref, archive_hex=_hex(run / "before")), writes=True)
        if capture_blocked(out, cap):
            return out
        receipt = cap["receipt_id"] if cap.get("ok") is True else 0
        out["state_receipt"] = receipt or None
        if not reused:
            geo = session.call(f"drive_plugin_editor:editor_receipt={editor}:method=message:settle=0:capture=-:steps=wait@1",
                               writes=True)
            size = geo.get("client_size") or [0, 0]
            if (geo.get("result_unknown") or geo.get("editor_receipt", editor) != editor or
                    geo.get("queued") and not geo.get("input_sequence")):
                out.update(status="incomplete", outcome="unknown", result_unknown=True, request_id=str(geo.get("id")),
                           error="Could not confirm editor setup. No preset input was sent.", file_submitted=False,
                           do_not_replay=True, automatic_retry_allowed=False)
                return out
            if geo.get("error") == "editor_owner_changed_before_input":
                out.update(status="incomplete", reason="editor_owner_changed", outcome="not_submitted",
                           written=False, file_submitted=False, do_not_replay=True, automatic_retry_allowed=False,
                           request_id=str(geo.get("id")), native_error=geo["error"],
                           error="The editor instance changed during setup. No preset input was sent.")
                return out
            if geo.get("input_sequence"):
                ready = _wait_sequence(session, int(geo["input_sequence"]), 5.0, checkpoint, poll_s=0.05)
                if ready.get("state") != "finished":
                    out.update(status="incomplete", outcome="unknown", result_unknown=True, request_id=str(geo.get("id")),
                               error=ready.get("abort_reason") or "Editor setup did not finish.", file_submitted=False,
                               do_not_replay=True, automatic_retry_allowed=False)
                    return out
        wire_steps = steps_wire(profile, size, text, reuse=reused)
        verify = profile.get("verify") or {}
        if verify.get("file_activity"):
            # Deploy 31: record which files the plug-in opens during the load (read only, removed at editor close).
            started = session.call(f"observe_plugin_file_activity:editor_receipt={editor}:action=start"
                                   f":duration_ms=60000:threads=any")
            out["file_activity_started"] = started.get("ok") is True
        drive_settle_ms = int(profile.get("drive_settle_ms", 800))
        # Physical input may already have been accepted even if its reply is
        # interrupted or incomplete. Do not dismiss or reposition that editor.
        # A definite refusal before dispatch retains the usual cleanup.
        try:
            drive = session.call(f"drive_plugin_editor:editor_receipt={editor}:method={method}:settle={drive_settle_ms}:capture=-"
                                 f":steps={wire_steps}", writes=True, checkpoint=checkpoint)
        except (BridgeError, OSError) as exc:
            if method != "input" or getattr(exc, "outcome", None) == "not_submitted":
                raise
            leave_editor = True
            out.update(status="incomplete", outcome="unknown", result_unknown=True, written=None,
                       reason="physical_input_acceptance_not_confirmed", error=str(exc),
                       do_not_replay=True, automatic_retry_allowed=False)
            if getattr(exc,"request_id",None) is not None:
                out["request_id"] = out["drive_request_id"] = str(exc.request_id)
            return out
        out["drive_request_id"] = str(drive.get("id"))
        seq = drive.get("input_sequence")
        if method == "input" and drive.get("cursor_restore_policy"):
            out["cursor_restore_policy"] = drive["cursor_restore_policy"]
        if method == "input" and drive.get("user_takeover") is True:
            leave_editor = True
            _yield_editor(out, drive, seq, editor)
            return out
        bad_physical_reply = method == "input" and (
            drive.get("queued") is True and (type(seq) is not int or seq < 1)
            or drive.get("ok") is True and (type(seq) is not int or seq < 1
                or drive.get("method", method) != method or drive.get("queued") is False
                or drive.get("cursor_restore_policy") == "leave_current_position"
                and (type(drive.get("editor_receipt")) is not int or drive.get("queued") is not True)))
        if (bad_physical_reply or drive.get("result_unknown") is True or drive.get("editor_receipt", editor) != editor
                or (drive.get("ok") is not True or not seq)
                and (drive.get("submitted") is True or drive.get("queued") is True)):
            if method == "input":
                leave_editor = True
                out.update(written=None, reason="physical_input_acceptance_not_confirmed")
                if type(seq) is int and seq > 0:
                    out["input_sequence"] = seq
            out.update(status="incomplete", outcome="unknown", result_unknown=True, request_id=out["drive_request_id"],
                       error=drive.get("error") or "Editor input outcome unknown. Do not replay.",
                       do_not_replay=True, automatic_retry_allowed=False)
            return out
        if drive.get("error") == "editor_owner_changed_before_input":
            out.update(status="incomplete", reason="editor_owner_changed", outcome="not_submitted",
                       written=False, file_submitted=False, do_not_replay=True, automatic_retry_allowed=False,
                       request_id=out["drive_request_id"], native_error=drive["error"],
                       error="The editor instance changed. No preset input was sent.")
            return out
        if drive.get("ok") is not True or not seq:
            out["error"] = f"Nothing was changed: Cubase refused the editor input ({drive.get('error') or 'not queued'})."
            return out
        sent_input = True
        # If the new physical driver is still running when the read fails, closing its
        # desktop editor is unsafe. An exact terminal result restores ordinary cleanup.
        leave_editor = method == "input" and drive.get("cursor_restore_policy") == "leave_current_position"
        res = _wait_sequence(session, int(seq), timeout_s, checkpoint, poll_s=0.15)
        out["input"] = {k: res.get(k) for k in ("state", "abort_reason", "foreground_changed", "foreground_restored",
                                                "cursor_restored", "active_window_restored", "elapsed_ms",
                                                "cursor_restore_policy", "focus_restore_policy", "physical_input_sent",
                                                "pointer_input_sent", "cursor_moved_by_someone_else",
                                                "editor_activation_observed", "user_takeover", "handoff_reason", "input_source_confirmed",
                                                "released_editor_receipt", "steps_done", "steps_total") if k in res}
        previously_active = bool(out.get("took_foreground"))
        _ui_evidence(out, "input", res)
        if method == "input":
            out["took_foreground"] = previously_active or res.get("editor_activation_observed", True) is True
            if res.get("user_takeover") is True or res.get("abort_reason") == "editor_input_user_takeover":
                leave_editor = True
                _yield_editor(out, res, seq, editor)
                return out
            if (leave_editor
                    and (res.get("state") not in ("finished", "aborted")
                         or type(res.get("input_sequence")) is not int or res["input_sequence"] != seq
                         or type(res.get("editor_receipt")) is not int or res["editor_receipt"] != editor
                         or res.get("method") != method or res.get("ok") is not True or res.get("result_unknown"))):
                out.update(status="incomplete", outcome="unknown", result_unknown=True, written=None,
                           reason="physical_input_end_not_confirmed", input_sequence=seq,
                           error="The physical input sequence could not be confirmed. The editor was left untouched.",
                           request_id=out["drive_request_id"], editor_receipt=editor, editor_cleanup_pending=True,
                           do_not_replay=True, automatic_retry_allowed=False)
                return out
            leave_editor = False
        if res.get("abort_reason") == "editor_owner_changed_during_input":
            out.update(status="incomplete", outcome="unknown", result_unknown=True, written=None,
                       reason="editor_owner_changed", error=res["abort_reason"], input_sequence=seq,
                       request_id=out["drive_request_id"], do_not_replay=True, automatic_retry_allowed=False)
            return out
        if res.get("state") == "timeout":
            out.update(status="incomplete", outcome="unknown", result_unknown=True, request_id=out["drive_request_id"],
                       error="Editor input did not finish in time. Do not replay.", input_sequence=seq,
                       do_not_replay=True, automatic_retry_allowed=False)
            return out
        if receipt:
            before_sha = cap.get("original_component_sha256")
            ins = session.call(_state_wire("inspect", project, track_ref, receipt=receipt))
            settle_s = float(verify.get("settle_state_s") or 0)
            poll_step = 0.25 if settle_s <= 3.0 else 1.0
            max_polls = max(2, int(settle_s / poll_step) + 1) if settle_s > 0 else 0
            t_end = time.monotonic() + settle_s
            polls = 0
            while settle_s and polls < max_polls and time.monotonic() < t_end:
                # A large instrument keeps loading after the input ends: wait until two non-empty reads agree.
                # If state has not moved away from `before_sha` yet, allow up to 3 polls before stopping so
                # tighter post-click waits never declare a still-loading preset unchanged.
                if checkpoint is not None:
                    checkpoint()
                time.sleep(poll_step)
                polls += 1
                again = session.call(_state_wire("inspect", project, track_ref, receipt=receipt))
                sha_a, sha_b = again.get("fresh_component_sha256"), ins.get("fresh_component_sha256")
                same = bool(sha_a) and sha_a == sha_b
                ins = again
                if same and (sha_a != before_sha or polls >= 3):
                    break
            before = (before_sha, cap.get("original_component_bytes"))
            after = (ins.get("fresh_component_sha256"), ins.get("fresh_component_bytes"))
            out["state_changed"] = after != before if before[0] and after[0] and ins.get("ok") is True else None
            out["state_bytes"] = [before[1], after[1]]
        else:
            out["state_changed"] = None
        if out.get("state_changed") is None:
            failed = ins if receipt else cap
            out.update(status="incomplete", outcome="unknown", result_unknown=True, request_id=out["drive_request_id"],
                       error=failed.get("error") or "Editor input was sent but the preset state was unavailable.",
                       do_not_replay=True, automatic_retry_allowed=False)
            return out
        if out.get("file_activity_started"):
            seen = session.call("observe_plugin_file_activity:action=read")
            out["files_opened"] = opened_files(seen, profile.get("file_exts") or [])
        if (keep_open and bool(plugin_id) and out.get("state_changed") is True and bool(profile.get("reuse_steps"))
                and not res_aborted(out) and not out.get("error")):
            keep_ctx = BrowserContext(
                project_id=project.id, native_track=native_track, track_ref=track_ref, cid=cid.upper(),
                editor_receipt=int(editor), client_size=(int(size[0]), int(size[1])), opened_at=time.monotonic(),
                window_handle=window_handle, existing_menus=existing_menus, plugin_id=plugin_id,
            )
    except (BridgeError, OSError, ValueError) as exc:
        if not sent_input:
            raise
        # A refusal to *inspect* does not mean the preceding input was refused.
        out.update(status="incomplete", result_unknown=True, outcome="unknown", do_not_replay=True,
                   automatic_retry_allowed=False, request_id=out["drive_request_id"], error=str(exc))
        if getattr(exc, "request_id", None) is not None:
            out["check_request_id"] = str(exc.request_id)
        return out
    finally:
        if leave_editor:
            # No close, reuse, menu dismissal or restoration on a user's window. Only the
            # matching read-only state capture below can be retired, always with keep=1.
            out["editor_closed"] = False
            if not out.get("editor_receipt_released"):
                out.update(editor_receipt=editor, editor_cleanup_pending=True)
        elif keep_ctx is not None:
            out["editor_closed"] = False
            out["browser_kept_open"] = True
            out["_browser_context"] = keep_ctx
        else:
            try:
                closed = session.call(_close_wire(project, native_track, track_ref, cid, int(editor)), writes=True)
                if (closed.get("ok") is not True and closed.get("submitted") is False
                        and not closed.get("result_unknown") and "sequence" in str(closed.get("error") or "")):
                    time.sleep(2.0)  # an input sequence still running blocks the close; it ends within its own wait steps
                    closed = session.call(_close_wire(project, native_track, track_ref, cid, int(editor)), writes=True)
                _ui_evidence(out,"close",closed)
                if closed.get("result_unknown"):
                    closed = {**closed, "ok": False}
                if release := editor_released(closed, int(editor)):
                    out.update(release)
                    dismissed = False
                else:
                    out["editor_closed"], dismissed = _confirm_browser_closed(closed, cubase_pid or 0, window_handle, existing_menus)
                if dismissed:
                    out["category_menu_dismissed"] = True
                if not out["editor_closed"]:
                    out["close_error"] = closed.get("error") or "Editor closure not confirmed."
            except (BridgeError, ModalDialogUp, OSError, ValueError) as exc:
                out.update(editor_closed=False, close_error=str(exc))
                if getattr(exc, "request_id", None) is not None:
                    out["close_request_id"] = str(exc.request_id)
            if not out.get("editor_closed") and not out.get("editor_receipt_released"):
                out.update(status="incomplete", editor_receipt=editor, result_unknown=True, outcome="unknown",
                           do_not_replay=True, automatic_retry_allowed=False,
                           error=out.get("error") or out["close_error"])
        if receipt:
            _release_capture(session, project, track_ref, receipt, out)
    if out.get("receipt_released") is False or out.get("result_unknown") or out.get("busy"):
        return out
    if res_aborted(out):
        reason = out["input"].get("abort_reason") or out["input"].get("state")
        if (out.get("state_changed") and "modal_dialog" in str(reason) and out.get("editor_closed")
                and str(profile.get("plugin") or "").casefold().startswith("kontakt") and out.get("files_opened")):
            # Kontakt shows a progress window while it loads; the remaining waits were skipped, nothing else.
            out["input_note"] = f"The input ended at the plug-in's own loading window ({reason})."
        else:
            out.update(status="incomplete", written=out.get("state_changed") is True,
                       outcome="changed_after_load" if out.get("state_changed") else "unconfirmed_after_apply",
                       do_not_replay=True, automatic_retry_allowed=False, request_id=out["drive_request_id"],
                       error=f"The editor input stopped early ({reason}).")
            return out
    named = None
    if profile.get("verify", {}).get("name_in_state") and out.get("state_changed"):
        cap2_rid = 0
        try:
            (run / "after").mkdir(parents=True, exist_ok=True)
            cap2 = session.call(_state_wire("capture", project, track_ref, archive_hex=_hex(run / "after")), writes=True)
            if capture_blocked(out, cap2, after_input=True):
                return out
            if cap2.get("ok") is True:
                cap2_rid = cap2["receipt_id"]
                named = name_in_state(run / "after", text)
        except (BridgeError, OSError, ValueError) as exc:
            out["name_check_error"] = str(exc)
            if getattr(exc, "outcome", None) == "unknown":
                out.update(status="incomplete", result_unknown=True, do_not_replay=True, automatic_retry_allowed=False,
                           outcome="unknown", error=str(exc), name_capture_request_id=str(exc.request_id))
                return out
        finally:
            if cap2_rid:
                _release_capture(session, project, track_ref, cap2_rid, out, name=True)
        if out.get("receipt_released") is False:
            out["name_in_state"] = named
            return out
    out["name_in_state"] = named
    if out.get("files_opened") is not None and out.get("state_changed"):
        stems = [Path(f).stem for f in out["files_opened"]]
        out["loaded_file"] = next((f for f in out["files_opened"] if _compact(text) in _compact(Path(f).stem)),
                                  out["files_opened"][0] if out["files_opened"] else None)
        named = any(_compact(text) in _compact(stem) for stem in stems) if stems else None
    region = (profile.get("verify") or {}).get("name_on_screen")
    if region and out.get("state_changed") and capture_window is not None:
        # Deploy 31: Nexus keeps its browser search in its state, so a state change alone is no proof; the preset
        # name field of a freshly opened editor is (a parked editor's later frames can be stale).
        shown = _name_on_screen(session, project, native_track, track_ref, cid, region, capture_window, run)
        for phase, values in shown.pop("ui_evidence",{}).items():
            _ui_evidence(out,phase,values)
            if "request_id" in values:
                out["ui_evidence"][phase]["request_id"]=values["request_id"]
        out["name_on_screen"] = shown
        if shown.get("result_unknown") or shown.get("busy") or shown.get("editor_closed") is False:
            out.update(status="incomplete", written=True, result_unknown=bool(shown.get("result_unknown")),
                       outcome="unknown" if shown.get("result_unknown") else "changed_after_load",
                       busy=bool(shown.get("busy")), do_not_replay=True, automatic_retry_allowed=False,
                       request_id=out["drive_request_id"], preset_identity_confirmed=False,
                       error=shown.get("error") or "Name check interrupted after the preset state changed.")
            return out
        if shown.get("text") is not None:
            named = shown["matches"] = _compact(text) in _compact(shown["text"])
    # A browser name can match more than one library entry. Keep D156's
    # status and expose exactly what this run established about the target.
    out["browser_match"] = {
        "requested_name_observed": named if out.get("state_changed") else None,
        "basis": ("opened_file" if out.get("loaded_file") else "window_text" if out.get("name_on_screen")
                  else "state_bytes" if out.get("name_in_state") is not None else "state_change_only"
                  if out.get("state_changed") else "no_state_change"),
        "file_bytes_verified": False,
    }
    out.update(requested_name_observed=out["browser_match"]["requested_name_observed"],
               file_bytes_verified=False, preset_identity_confirmed=False,
               verification_scope=out["browser_match"]["basis"])
    if named is None and out.get("state_changed") and not profile.get("verify", {}).get("name_in_state"):
        out["name_check"] = (profile.get("verify") or {}).get("why") or "the plug-in does not expose the preset name"
    if out.get("state_changed"):
        out.update(status="loaded" if named is not False else "loaded_other", written=True)
        if named is False and out.get("loaded_file"):
            out["note"] = (f"{profile.get('plugin')} opened {Path(out['loaded_file']).name}, not {text!r}: the first "
                           "result was another preset. Search with the exact preset name.")
        elif named is False and out.get("name_on_screen"):
            shown = " ".join(str(out["name_on_screen"].get("text") or "").split())
            out["note"] = (f"{profile.get('plugin')} now shows {shown!r}, not {text!r}: the search did not load that "
                           "preset (its state changed, which can be just the browser's search text). Search with the "
                           "exact preset name.")
        elif named is False:
            out["note"] = (f"The plug-in loaded a sound, but its state does not name {text!r}: the first search result "
                           "was another preset. Search with the exact preset name.")
    if out.get("state_changed") and out.get("files_opened") == []:
        # Only the plug-in's own UI state (e.g. the search text) changed: no instrument file was opened.
        out.update(status="not_loaded", written=True, note=None,
                   error=f"Nothing was loaded: {profile.get('plugin')} opened no {'/'.join(profile.get('file_exts') or [])} "
                         f"file for {text!r} (only its browser state changed). Search with another part of the name.")
    elif out.get("state_changed") is False:
        out.update(status="not_loaded", written=False,
                   error=out.get("error") or (f"Nothing changed: {profile.get('plugin')}'s browser found no preset for "
                                              f"{text!r} (or it is already loaded)."))
    out["elapsed_ms"] = round((time.monotonic() - t_total0) * 1000.0, 1)
    return out


def opened_files(reply: dict, exts: list[str]) -> list[str]:
    """Files with one of `exts` that the plug-in opened successfully (observe_plugin_file_activity action=read)."""
    want = tuple(e.casefold() for e in exts)
    out: list[str] = []
    for entry in reply.get("entries") or []:
        if not isinstance(entry, dict):
            continue
        path = str(entry.get("path") or "")
        if entry.get("ok") is True and path.casefold().endswith(want) and path not in out:
            out.append(path)
    return out


def _compact(text: str) -> str:
    return "".join(c for c in (text or "").casefold() if c.isalnum())


def _name_on_screen(session: MailboxSession, project: Project, native_track: str, track_ref: str, cid: str,
                    region: list[float], capture_window: Callable[[str], bytes], run: Path) -> dict:
    """Reopen the editor parked, capture it once, OCR the profile's preset-name region, close it again."""
    from .win_ocr import ocr_image
    shown: dict = {"text": None}
    try:
        opened = session.call(_open_wire(project, native_track, track_ref, cid), writes=True)
    except (BridgeError, ModalDialogUp, OSError, ValueError) as exc:
        return dict(shown, error=str(exc), result_unknown=getattr(exc, "outcome", "unknown") == "unknown",
                    busy=isinstance(exc, ModalDialogUp), request_id=str(getattr(exc, "request_id", "") or ""))
    _ui_evidence(shown,"ocr_open",opened)
    if editor_busy(shown, opened):
        shown.update(request_id=str(opened.get("id")), error="Name check paused. The editor was left untouched.")
        return shown
    if opened.get("result_unknown"):
        return dict(shown, result_unknown=True, error="Could not verify the editor open for the name check.")
    editor = opened.get("editor_receipt")
    if not editor or opened.get("result_unknown") is True:
        shown["error"] = f"editor did not reopen ({opened.get('error')})"
        return shown
    try:
        opened = wait_editor(session, opened)
        handle = (opened.get("window") or {}).get("handle")
        if opened.get("ok") is not True or not handle:
            shown["error"] = f"editor did not reopen ({opened.get('error') or 'no window'})"
            return shown
        time.sleep(1.5)
        png = run / "name-check.png"
        png.write_bytes(capture_window(str(handle)))
        text = ocr_image(png, lang="en-US", region=tuple(region))
        shown["text"] = text.strip() if isinstance(text, str) else None
        if text is None:
            shown["error"] = "OCR unavailable"
    except (BridgeError, ValueError, OSError) as exc:
        shown["error"] = str(exc)
    finally:
        try:
            closed = session.call(_close_wire(project, native_track, track_ref, cid, int(editor)), writes=True)
            _ui_evidence(shown,"ocr_close",closed)
            shown["editor_closed"] = (closed.get("ok") is True and not closed.get("result_unknown")
                                      and (closed.get("after") or {}).get("editor_open") is not True)
            if release := editor_released(closed, int(editor)):
                shown.update(release)
            elif not shown["editor_closed"]:
                shown.update(result_unknown=True, error=closed.get("error") or "Editor close not confirmed.")
        except (BridgeError, ModalDialogUp, OSError, ValueError) as exc:
            shown.update(editor_closed=False, result_unknown=True, error=str(exc),
                         close_request_id=str(getattr(exc, "request_id", "") or ""))
    return shown


def res_aborted(out: dict) -> bool:
    return (out.get("input") or {}).get("state") in ("aborted", "timeout")
