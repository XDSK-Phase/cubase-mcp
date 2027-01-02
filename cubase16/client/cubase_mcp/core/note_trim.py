"""Trim selected note intervals at a project tick or a segment in pitch and time."""
from fractions import Fraction
from math import isfinite


def _tick(x):
    if type(x) not in (int, float) or (type(x) is float and not isfinite(x)):
        raise ValueError("Use finite numeric project ticks.")
    return Fraction(str(x))


def _pitch(x):
    if type(x) is not int or not 0 <= x <= 127:
        raise ValueError("Use MIDI pitches from 0 to 127.")
    return x


def _number(x):
    return x.numerator if x.denominator == 1 else float(x)


def _bounds(intervals):
    if not intervals:
        return None
    return {"project_start_tick": _number(min(t for t, _ in intervals)),
            "last_start_tick": _number(max(t for t, _ in intervals)),
            "project_end_tick": _number(max(u for _, u in intervals))}


def plan(action, rows, *, cut_tick=None, line=None):
    if action not in ("trim_start", "trim_end"):
        raise ValueError("Use trim_start or trim_end.")
    if (cut_tick is None) == (line is None):
        raise ValueError("Supply either cut_tick or line.")
    if line is None:
        cut = _tick(cut_tick)
    else:
        if not isinstance(line, (list, tuple)) or len(line) != 2 or any(
                not isinstance(p, (list, tuple)) or len(p) != 2 for p in line):
            raise ValueError("line needs two [pitch, project_tick] pairs.")
        (p0, t0), (p1, t1) = line
        if _pitch(p0) == _pitch(p1):
            raise ValueError("Use distinct endpoint pitches, or use cut_tick.")
        base = _tick(t0)
        slope = (_tick(t1) - base) / (p1 - p0)
        lo, hi = sorted((p0, p1))

    seen, edits, before, after = {}, [], [], []
    for i, row in enumerate(rows):
        if not isinstance(row, dict) or not isinstance(row.get("id"), str) or not row["id"]:
            raise ValueError(f"rows[{i}] needs a note id.")
        key = row["id"]
        t, d = _tick(row.get("project_start_tick")), _tick(row.get("duration_ticks"))
        if d <= 0:
            raise ValueError(f"Note {key} must have a positive duration.")
        pitch = _pitch(row.get("pitch")) if line is not None else None
        if key in seen:
            if seen[key] != (t, d, pitch):
                raise ValueError(f"Conflicting source rows for note {key}.")
            continue
        seen[key] = t, d, pitch
        end = t + d
        before.append((t, end))
        if line is not None:
            cut = base + (pitch - p0) * slope if lo <= pitch <= hi else None
        if cut is not None and t < cut < end:
            change = {"id": key}
            if action == "trim_start":
                t = cut
                change["start"] = {"project_tick": _number(t)}
            else:
                end = cut
            change["duration_ticks"] = _number(end - t)
            edits.append(change)
        after.append((t, end))
    return {"action": action, "timing_basis": "project_ticks",
            "cut_tick": cut_tick, "line": line, "matched_note_count": len(before),
            "changed_count": len(edits), "unchanged_count": len(before) - len(edits),
            "before": _bounds(before), "after": _bounds(after), "edits": edits}
