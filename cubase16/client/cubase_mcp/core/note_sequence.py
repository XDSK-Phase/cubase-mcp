"""Compute timing edits for exactly the rows supplied by one Part's caller.

The caller resolves the desired notes, either explicit IDs or existing selection,
and sends nonempty edits through midi_edit_notes. No editor, session, or clock
access here. These are absolute project ticks, not Part-local start_tick values.
"""
from decimal import Decimal, localcontext
from math import isfinite


ACTIONS = ("nudge", "nudge_start", "nudge_end", "reverse_onsets")


def _tick(value, label):
    if type(value) not in (int, float) or (isinstance(value, float) and not isfinite(value)):
        raise ValueError(f"{label} must be a finite tick number.")
    return Decimal(str(value))


def _number(value):
    # Preserve fractional user values. Rounding to Cubase storage units is the
    # existing writer's job. Integral positions stay integers in the payload.
    if value == value.to_integral_value():
        return int(value)
    number = float(value)
    if not isfinite(number):
        raise ValueError("The resulting project tick is outside the numeric range.")
    return number


def _bounds(first, last, end):
    if first is None:
        return None
    return {"project_start_tick": _number(first), "last_start_tick": _number(last),
            "project_end_tick": _number(end)}


def plan(action, rows, *, shift_ticks=0):
    """Return minimal ID edits. A positive delta is later in project time.

    nudge moves the entire event. nudge_start keeps the exclusive end fixed.
    nudge_end moves only that end. reverse_onsets mirrors note-on positions
    around the midpoint of the first and last attacks and preserves durations.
    No musical data is modified, clipped, sorted by pitch, or re-created.
    """
    if action not in ACTIONS:
        raise ValueError("Use " + ", ".join(ACTIONS) + ".")
    delta = _tick(shift_ticks, "shift_ticks")
    if action == "reverse_onsets" and delta:
        raise ValueError("reverse_onsets uses the first and last onsets. Use nudge for a shift.")

    targets = {}
    for i, row in enumerate(rows):
        if not isinstance(row, dict) or not isinstance(row.get("id"), str) or not row["id"]:
            raise ValueError(f"rows[{i}] needs a note id.")
        key = row["id"]
        start = _tick(row.get("project_start_tick"), f"Note {key} project_start_tick")
        length = _tick(row.get("duration_ticks"), f"Note {key} duration_ticks")
        if length <= 0:
            raise ValueError(f"Note {key} must have a positive duration.")
        if targets.setdefault(key, (start, length)) != (start, length):
            raise ValueError(f"Conflicting timing for note {key} in the supplied Part.")

    edits = []
    before = after = None
    if targets:
        # Use the decimal values from the MIDI readback in the arithmetic so
        # fractional onsets don't acquire spurious changes (0.1 + 0.3 - 0.2).
        with localcontext() as context:
            context.prec = 40
            lo = min(t for t, _ in targets.values())
            hi = max(t for t, _ in targets.values())
            before = _bounds(lo, hi, max(t + d for t, d in targets.values()))
            first = last = tail = None
            for key, (t, d) in targets.items():
                at, duration = t, d
                if action == "reverse_onsets":
                    at = lo + (hi - t)
                elif action == "nudge":
                    at = t + delta
                elif action == "nudge_start":
                    at, duration = t + delta, d - delta
                else:
                    duration = d + delta
                if duration <= 0:
                    raise ValueError(f"Note {key} must end after its start. "
                                     f"{action} with shift_ticks={shift_ticks} would leave {duration} ticks.")
                first = at if first is None else min(first, at)
                last = at if last is None else max(last, at)
                tail = at + duration if tail is None else max(tail, at + duration)
                item = {"id": key}
                if at != t:
                    item["start"] = {"project_tick": _number(at)}
                if duration != d:
                    item["duration_ticks"] = _number(duration)
                if len(item) > 1:
                    edits.append(item)
            after = _bounds(first, last, tail)
    return {"action": action, "timing_basis": "project_ticks", "shift_ticks": shift_ticks,
            "matched_note_count": len(targets), "changed_count": len(edits),
            "unchanged_count": len(targets) - len(edits), "before": before,
            "after": after, "edits": edits}
