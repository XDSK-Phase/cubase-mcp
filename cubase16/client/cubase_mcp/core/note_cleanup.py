"""Pure MIDI data plans, not Cubase editor commands.

Pass only the named notes, in caller order, from a single Part. Omitted notes
are neither boundary candidates nor edit targets. No view selection is used.
"""
from decimal import Decimal
from math import isfinite


ACTIONS = ("delete_doubles", "trim_overlaps_same_pitch", "trim_overlaps_by_onset")


def _ticks(x, field):
    if type(x) is not int and not (type(x) is float and isfinite(x)):
        raise ValueError(f"{field} must be a finite tick value")
    # Compare the supplied decimal ticks, not snapped BBT or a rounded integer.
    return Decimal(str(x))


def _number(t):
    return int(t) if t == t.to_integral_value() else float(t)


def _double_fields(row):
    missing = []
    for field in ("velocity", "release_velocity"):
        value = row.get(field)
        if type(value) is not int or not 0 <= value <= 127:
            missing.append(field)
    if type(row.get("muted")) is not bool:
        missing.append("muted")
    # A true flag proves presence only. Two such flags do not prove equality.
    if row.get("note_expression") is not False:
        missing.append("note_expression")
    for field in ("velocity_normalized", "release_normalized"):
        value = row.get(field)
        if value is not None and (type(value) not in (int, float) or not 0 <= value <= 1):
            missing.append(field)
    if row.get("attribute_warning"):
        missing.append("attribute_warning")
    if "shared_event_token" in row and not row["shared_event_token"]:
        missing.append("native_attributes")
    return missing


def _doubles(bucket, delete, conflicts):
    if len(bucket) < 2:
        return
    optional = ("velocity_normalized", "release_normalized")
    fields = ("duration_ticks", "velocity", "release_velocity", "muted", "note_expression")
    # Retain any distinct host precision within a seven-bit collision. An
    # absent value must not bridge two differing original values indirectly.
    raw_fields = []
    for k in optional:
        observed = {r[k] for r, _, _ in bucket if type(r.get(k)) in (int, float)}
        if len(observed) > 1:
            raw_fields.append(k)
    if any("shared_event_token" in r for r, *_ in bucket):
        raw_fields.append("shared_event_token")
    first = {}
    unknown = set()
    kept = []
    for row, _start, _duration in bucket:
        missing = _double_fields(row)
        if missing:
            unknown.update(missing)
        else:
            values = tuple(row.get(k) for k in (*fields, *raw_fields))
            if values in first:
                delete[row["id"]] = first[values]
                continue
            first[values] = row["id"]
        kept.append(row)
    if len(kept) > 1:
        differing = [k for k in (*fields, *optional, 'shared_event_token') if k in unknown or any(
            r.get(k) != kept[0].get(k) for r in kept[1:])]
        differing=sorted(set(differing)|unknown)
        conflicts.append(dict(ids=[r["id"] for r in kept], reason="different_or_unverified_notes",
                              fields=differing))


def _trim(bucket, gap, lengths, conflicts):
    # Reverse-time groups give every note of a chord the same next onset.
    following = current = None
    for row, start, duration in sorted(bucket, key=lambda item: item[1], reverse=True):
        if current != start:
            following, current = current, start
        if following is None:
            continue
        interval = following - start
        if duration <= interval:
            continue
        length = interval - gap
        if length <= 0:
            conflicts.append(dict(ids=[row["id"]], reason="gap_leaves_no_positive_duration",
                                  next_start_tick=_number(following)))
            continue
        value = _number(length)
        if 0 < value < row["duration_ticks"]:
            lengths[row["id"]] = value
        else:
            conflicts.append(dict(ids=[row["id"]], reason="duration_not_representable"))


def plan(action, rows, *, gap_ticks=0):
    """Return proposed IDs or duration edits for one explicit Part subset.

    delete_doubles retains the first occurrence of each verified identical
    payload at an exact channel, pitch and onset. For trim actions only notes
    already extending past a later onset are shortened. A positive gap leaves
    a rest before that onset. A gap consuming the note is reported, not clamped.
    """
    if action not in ACTIONS:
        raise ValueError(f"Unknown MIDI cleanup action: {action!r}")
    gap = _ticks(gap_ticks, "gap_ticks")
    if gap < 0:
        raise ValueError("gap_ticks must be nonnegative")
    if not isinstance(rows, list):
        raise ValueError("rows must be a list of the targeted notes")
    seen = set()
    buckets = {}
    part = None
    for i, row in enumerate(rows):
        if not isinstance(row, dict):
            raise ValueError(f"rows[{i}] must be a note")
        note = row.get("id")
        if not isinstance(note, str) or not note.strip() or note.casefold() in seen:
            raise ValueError(f"rows[{i}] needs a unique note ID")
        seen.add(note.casefold())
        if row.get("part_id") is not None:
            if part is not None and row["part_id"] != part:
                raise ValueError("Use one Part per plan")
            part = row["part_id"]
        pitch, channel = row.get("pitch"), row.get("channel")
        if type(pitch) is not int or not 0 <= pitch <= 127 or type(channel) is not int or not 1 <= channel <= 16:
            raise ValueError(f"rows[{i}] needs pitch 0..127 and channel 1..16")
        start = _ticks(row.get("project_start_tick"), f"rows[{i}].project_start_tick")
        duration = _ticks(row.get("duration_ticks"), f"rows[{i}].duration_ticks")
        if duration <= 0:
            raise ValueError(f"rows[{i}].duration_ticks must be positive")
        key = (channel,) if action == "trim_overlaps_by_onset" else (channel, pitch)
        if action == "delete_doubles":
            key += (start,)
        buckets.setdefault(key, []).append((row, start, duration))

    delete, lengths, conflicts = {}, {}, []
    for bucket in buckets.values():
        if action == "delete_doubles":
            _doubles(bucket, delete, conflicts)
        else:
            _trim(bucket, gap, lengths, conflicts)
    ids = [r["id"] for r in rows if r["id"] in delete]
    edits = [dict(id=r["id"], duration_ticks=lengths[r["id"]]) for r in rows if r["id"] in lengths]
    return dict(action=action, method="direct_note_plan", delete_ids=ids, edits=edits,
                conflicts=conflicts,
                summary=dict(target_count=len(rows), delete_count=len(ids), edit_count=len(edits),
                             conflict_count=len(conflicts), unchanged_count=len(rows)-len(ids)-len(edits)))
