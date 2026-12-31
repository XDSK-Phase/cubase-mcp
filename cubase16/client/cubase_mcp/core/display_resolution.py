"""Cubase MIDI Display Resolution is per host. A temporary read failure never changes project ticks."""
from __future__ import annotations
import time
from typing import Any
from . import tick_inputs

OP = "inspect_midi_display_resolution"
REFRESH_S = 120.0
FAILED_HOLD_S = 300.0
_CACHE: dict[tuple, tuple[int | None, float, float]] = {}


def refresh(session: Any, project: Any) -> int | None:
    """Return this process's last good ticks per sixteenth. Back off only the host that timed out."""
    key = (getattr(project, "pid", None), getattr(project, "thread", None), getattr(project, "build_id", None))
    now = time.monotonic()
    supports = getattr(project, "supports", None)
    if not callable(supports) or supports(OP) is not True:
        tick_inputs.set_display_resolution(tick_inputs.TICKS_PER_16TH, read=False)
        return None
    value, until, hold = _CACHE.get(key, (None, 0., 0.))
    if now >= until:
        timed_out = False
        candidate = None
        try:
            reply = session.call(OP, defer=False)
            if isinstance(reply, dict) and reply.get("ok") is True:
                inner = reply.get("display_resolution")
                candidate = (inner if isinstance(inner, dict) and inner.get("ok") is True
                             else reply).get("ticks_per_sixteenth")
        except Exception as exc:
            # A host modal must reach the caller, not turn into a fabricated 120-tick target.
            from .mailbox import ModalDialogUp
            if isinstance(exc, ModalDialogUp):
                raise
            text = str(exc).casefold()
            timed_out = isinstance(exc, TimeoutError) or any(x in text for x in ("timeout", "timed out", "did not answer"))
        done = time.monotonic()
        if type(candidate) is int and 60 <= candidate <= 1000:
            value, delay, hold = candidate, REFRESH_S, 0.
        elif timed_out or done - now >= 5:
            hold = min(3600., max(FAILED_HOLD_S, hold * 2))
            delay = hold
        else:
            delay, hold = 5., 0.
        if len(_CACHE) >= 16 and key not in _CACHE:
            _CACHE.pop(next(iter(_CACHE)))
        _CACHE[key] = value, done + delay, hold
    tick_inputs.set_display_resolution(value or tick_inputs.TICKS_PER_16TH, read=value is not None)
    return value


def refresh_for_notes(session: Any, project: Any, items: Any, *anchors: Any) -> None:
    """Direct Studio calls and a first edit may have no preceding position read."""
    needs = tick_inputs.uses_display_ticks
    if (any(needs(anchor) for anchor in anchors)
            or any(needs(item.start) or needs(item.end) for item in items)):
        # refresh() also restores the original 120-tick default when the new
        # host cannot report its own display setting. Never inherit the last one's.
        refresh(session, project)


def scope16(only: Any) -> Any:
    """The 16 display preference is process-wide. Use one cache for reads and writes."""
    from types import SimpleNamespace
    status = getattr(only, "status", None) or {}
    pid = status.get("pid")
    thread = status.get("thread")
    build = status.get("build_id")
    supported = getattr(only, "enabled", ()) if type(pid) is int and pid > 0 else ()
    return SimpleNamespace(pid=pid if type(pid) is int else None,
                           thread=thread if type(thread) is int else None,
                           build_id=("16", build if isinstance(build, str) else None),
                           supports=supported.__contains__)


def refresh_notes16(session: Any, only: Any, items: Any, part: Any, until=None, controls=None) -> None:
    """Run before target resolution. An absolute tick or a zero fourth field needs no preference read."""
    needs = tick_inputs.uses_display_ticks
    if (needs(getattr(part, "at", None)) or needs(until)
            or any(needs(getattr(item, "start", None)) or needs(getattr(item, "end", None)) for item in items)
            or any(needs(getattr(point, "position", None)) for point in controls or ())):
        refresh(session, scope16(only))
