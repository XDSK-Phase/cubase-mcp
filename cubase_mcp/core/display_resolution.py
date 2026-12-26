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
