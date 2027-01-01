"""Optional MIDI detail rows, bound to the same Part read and edit token.

The compact rows are the timing source. The sidecar is a separate typed
readback, never a replacement for a missing event or an authorization to edit.
"""
from __future__ import annotations

from math import isfinite
import re

from .mailbox import BridgeError
from . import host16_sysex as SX

KINDS = {"program": "program_change", "pitch_bend": "pitch_bend", "pressure": "channel_pressure",
         "poly_pressure": "poly_pressure", "sysex": "sysex"}


def available(only):
    feat=(only.status.get("read_chain") or {}).get("midi_features") or {}
    return feat.get("details") is True


def for_edit(only):
    return ":details=1" if available(only) else ""


def merge(parts_row, rows):
    """Reject dropped / shifted rows and keep the full native shape, including unavailable values."""
    details = parts_row.get("event_details")
    if not isinstance(details, list) or len(details) != len(rows):
        raise BridgeError("Cubase returned incomplete MIDI event details. Refresh the part.", outcome="not_submitted")
    result, seen = [], set()
    for r, d in zip(rows, details):
        if (not isinstance(d, dict) or not isinstance(d.get("event_id"), str)
                or d["event_id"] in seen or not re.fullmatch("[1-9a-f][0-9a-f]{0,15}", d["event_id"])
                or any(k not in d or d[k] != r.get(k) for k in
                       ("event_id", "kind", "channel", "data1", "muted", "data2_normalized"))
                or type(d.get("tick")) not in (float, int) or not isfinite(d["tick"])
                or type(r.get("tick")) not in (float, int) or not isfinite(r["tick"])
                or abs(d["tick"] - r["tick"]) > 1e-6
                or type(d["muted"]) is not bool or type(d.get("channel")) is not int
                or d["kind"] != "sysex" and not 0 <= d["channel"] <= 15
                or type(d.get("data2")) is not int
                or not 0 <= d["data2"] <= (16383 if d["kind"]=="pitch_bend" else 127)
                or d["kind"]=="note" and (d.get("release_byte") != r.get("release_byte")
                                          or d.get("length_tick") != r.get("length_tick")
                                          or "note_expression" in d and d["note_expression"] is not r.get("note_expression"))):
            raise BridgeError("MIDI event identity or value differs within the part read. Refresh the part.",
                              outcome="not_submitted")
        seen.add(d["event_id"])
        result.append({**r, **d})
    return result


def event_id(value, part_id):
    prefix, dot, short = str(value).lower().rpartition(".")
    if (dot and prefix != part_id.lower()) or not re.fullmatch("[1-9a-f][0-9a-f]{0,15}", short):
        raise BridgeError(f"{value!r} is not an event ID of part {part_id}. Refresh the part.",
                          outcome="not_submitted")
    return short


def enrich(row, item):
    for name in ("release_byte", "release_normalized", "note_expression", "expression_snapshot", "attribute_warning", "curve"):
        if row.get(name) is not None:
            item[name] = row[name]
    if isinstance(row.get("curve"), dict):
        shape = row["curve"]
        item["shape"] = shape.get("shape")
        if all(key in shape for key in "xyw"):
            item["bezier_xyw"] = [shape[k] for k in "xyw"]
        # Keep the full native record, including any reason. Only project writable evidence.
        kind = item["shape"]
        if ((kind in ("linear", "hold") and shape.keys() == {"shape"})
                or (kind == "bezier" and shape.keys() == {"shape", "x", "y", "w"}
                    and all(type(v) in (float, int) and -3.4028234663852886e38 <= v <= 3.4028234663852886e38
                            for v in item["bezier_xyw"]))):
            item["curve_shape"] = kind
        else:
            item["curve_status"] = "no_explicit_store" if shape == {"shape":"implicit"} else "unknown"


def lane(row, origin, grid, tempo):
    """The standard midi_read_lanes shape. Full 14-bit bend, pressure, program and SysEx semantics."""
    from ..musical_notation import midi_to_note_name, compact_position, format_tick_position
    from .host16_reads import _tick
    kind = KINDS[row["kind"]]
    tick = row["tick"]
    item = {"id": row["event_id"], "kind": kind, "start_tick": _tick(tick-origin), "project_tick": _tick(tick),
            "channel": None if kind == "sysex" else row["channel"] + 1, "muted": row["muted"],
            "seconds": row.get("seconds") if tempo is not None else None}
    if grid is not None:
        pos = format_tick_position(grid, tick)
        item.update(position=pos["formatted"], bbt=pos["formatted"], bar=pos["bar"], beat=pos["beat"], tick=pos["tick"])
    if at := compact_position(grid,tempo,tick=tick,seconds=item["seconds"]):
        item["at"] = at
        if item["seconds"] is None:
            item["seconds"] = at.get("seconds")
    if kind == "sysex":
        msg = row.get("sysex_hex")
        count = row.get("sysex_length",row["data1"])
        if (not isinstance(msg,str) or not re.fullmatch("(?:[a-fA-F0-9]{2})+",msg)
                or type(count) is not int or len(msg) != 2*count or row.get("payload_error")):
            item.update(message_hex=None, message_byte_count=count,
                        payload_error=row.get("payload_error") or "sysex_payload_unavailable_or_length_mismatch")
        else:
            item.update(message_hex=msg, message_byte_count=count)
    elif kind == "program_change":
        item.update(program_number=row["data1"])
    else:
        item.update(normalized=row["data2_normalized"])
        if kind == "pitch_bend":
            item.update(value=row["data2"], signed_value=row["data2"]-8192, signed_pitch_bend=row["data2"]-8192)
        else:
            item["pressure"] = row["data2"]
            if kind == "poly_pressure":
                item.update(note_number=row["data1"],note_name=midi_to_note_name(row["data1"]))
    enrich(row, item)
    return item


def row_page310(scope, kind, grid, tempo, filters, controller=None):
    """Native projection only. Unrepresentable wire filters keep the normal full read."""
    if scope != "part" or filters is None or kind is None:
        return
    start, end, channel, offset, limit = filters
    if (type(offset) is not int or not 0 <= offset <= 2147483647 or
            limit is not None and (type(limit) is not int or not 1 <= limit <= 2147483647) or
            channel is not None and (type(channel) is not int or not 1 <= channel <= 16) or
            controller is not None and (type(controller) is not int or not 0 <= controller <= 127)):
        return
    if (not offset and limit is None and channel is None and controller is None and
            start is None and end is None and kind == "note"):
        return
    if kind == "note":
        from .music import resolve_tick
        from ..musical_notation import parse_musical_position
        low, high = (resolve_tick(parse_musical_position(v), grid) if v is not None else None for v in (start,end))
    else:
        from . import midi_program as program
        # Identical to program.selected, including fractional tick boundaries.
        a, b = program.limits(start, end, program.TimeAxis(grid, tempo))
        low, high = (v - 1e-6 if v is not None else None for v in (a,b))
    if any(v is not None and (not isfinite(v) or abs(v)>2**53) for v in (low,high)):
        return
    from .cooperation import current
    proofs = current() is not None
    number = -1 if controller is None else controller
    edges = tuple("*" if v is None else format(v, ".17g") for v in (low,high))
    query = ",".join(map(str,(kind,offset,limit or 0,channel or 0,number,*edges,int(proofs))))
    return query, kind, low, high, channel, controller, offset, limit, proofs


def check_page310(plan, entry, rows):
    """Count the original match set and preserve turn-local, non-public identity evidence."""
    query, kind, low, high, channel, controller, offset, limit, proofs = plan
    page = entry.get("row_page")
    def reject():
        raise BridgeError("The MIDI page does not match the requested Part, range or event identities.",
                          outcome="not_submitted")
    if (not isinstance(page,dict) or page.get("query")!=query or entry.get("selection_scope")
            or type(entry.get("event_count")) is not int or type(page.get("total")) is not int
            or type(page.get("matched")) is not int or not 0 <= page["matched"] <= page["total"] <= entry["event_count"]
            or type(entry.get("returned")) is not int or "event_details" not in entry):
        reject()
    matched = page["matched"]
    visible = max(0, matched-offset)
    if len(rows) != (visible if limit is None else min(visible,limit)):
        reject()
    if channel is None and low is None and high is None and matched != page["total"]:
        reject()
    if kind in ("lanes","sysex") and type(page.get("hidden_payloads_complete")) is not bool:
        reject()
    for r in rows:
        family = r["kind"] in KINDS if kind=="lanes" else r["kind"]==kind
        if (not family or channel is not None and (r["kind"]=="sysex" or r["channel"]+1!=channel)
                or controller is not None and r["data1"]!=controller
                or low is not None and r["tick"]<low or high is not None and r["tick"]>=high):
            reject()
    # These stamps keep hidden duplicates in the identity comparison. Never
    # treat them as selected events or as an independent authorization to edit.
    witnesses = entry.get("row_witnesses")
    if proofs and len(rows)!=entry["event_count"] and entry.get("shared_owner_token"):
        if not isinstance(witnesses,list) or len(witnesses)!=entry["event_count"]:
            reject()
        stamps = {}
        for pair in witnesses:
            if (not isinstance(pair,list) or len(pair)!=2 or not isinstance(pair[0],str)
                    or not re.fullmatch("[1-9a-f][0-9a-f]{0,15}",pair[0]) or pair[0] in stamps
                    or not isinstance(pair[1],str) or not re.fullmatch("[0-9a-f]{16}",pair[1]) or not int(pair[1],16)):
                reject()
            stamps[pair[0]] = pair[1]
        visible_ids = {r["event_id"]: r.get("shared_event_token") for r in rows}
        if ([k for k in stamps if k in visible_ids] != list(visible_ids)
                or any(stamps.get(k) != token for k,token in visible_ids.items())):
            reject()
        entry["_checked_witnesses310"] = stamps
    elif witnesses is not None:
        reject()
    more = offset+len(rows)<matched
    return dict(total=page["total"],matched=matched,returned=len(rows),offset=offset,
                truncated=more,next_offset=offset+len(rows) if more else None)


def read_lanes(studio, only, part=None, *, kind=None, scope="part", track=None, part_at=None,
               start=None, end=None, channel=None, offset=0, limit=None):
    from . import host16_reads as R, midi_program
    from .host16_midi_scope import read_target, scoped
    if kind is not None and kind not in KINDS.values():
        raise ValueError("Unsupported MIDI lane kind.")
    with studio.mailbox.session() as session:
        project, ref, node, _tree, (grid, tempo, why), target = read_target(
            session, only, part, scope, track, part_at)
        extra = ":details=1"
        plan310 = None
        features = (only.status.get("read_chain") or {}).get("midi_features") or {}
        mixed311 = kind is None or kind == "sysex"
        if (features.get("row_page_v1") is True and
                (not mixed311 or features.get("lane_page_v1") is True)):
            family = "lanes" if kind is None else next(k for k,v in KINDS.items() if v == kind)
            plan310 = row_page310(scope, family, grid, tempo, (start,end,channel,offset,limit))
            if plan310:
                extra += ":row_page=" + plan310[0]
        if scope == "part_selection":
            extra += ":kinds=" + ",".join(key for key,value in KINDS.items() if kind is None or kind == value)
        ref, node, _reply, entry, rows, origin = scoped(
            target, session, only, project, ref, node, _tree, scope, extra)
    page310 = check_page310(plan310, entry, rows) if plan310 else None
    deferred = not plan310 and bool(offset or limit is not None or channel is not None or start is not None or end is not None)
    events = []
    for r in rows:
        if r["kind"] not in KINDS or kind is not None and KINDS[r["kind"]] != kind:
            continue
        if deferred and r["kind"] != "sysex":
            events.append({"_row":r, "project_tick":r["tick"], "channel":r["channel"]+1})
        else:
            events.append(lane(r, origin, grid, tempo))
    out = dict(part_id=f"{project.id}.{ref}", part_name=R._name(node) if isinstance(node,dict) else None,
               events=events,event_count=len(events),content_origin_tick=R._tick(origin),
               complete=not any(e.get("payload_error") for e in events), host=only.label,
               timing_unit="part_local_native_tick",native_path=R.READ)
    if page310 and mixed311 and not entry["row_page"]["hidden_payloads_complete"]:
        out["complete"] = False
    if why:
        out["unavailable_why"]=why
    part_facts(entry, out, project, node, only=only)
    if scope == "part_selection":
        out.update(R._marked_fields298(entry))
    elif scope == "editor_selection":
        out["selection_scope"] = scope
        out.update(R._editor_fields476(entry))
    if entry.get("expected_part_reason"):
        out["expected_part_reason"]=entry["expected_part_reason"]
    if bounds := R._bounds(entry):
        out["part_bounds"] = {**bounds, "content_origin_tick": R._tick(origin)}
    from .host16_midi_turn import remember_lanes
    page = ({**out, **page310} if page310 else
            midi_program.page(out, "events", grid, tempo, start, end, channel, offset, limit))
    if deferred:
        page["events"] = [lane(e["_row"], origin, grid, tempo) if "_row" in e else e for e in page["events"]]
    remember_lanes(out["part_id"], entry, rows, page["events"], scope, "lane")
    return page



def part_facts(entry, out, project=None, node=None, *, only=None):
    # Prefer the owner from the same native capture, including marked
    # events without a catalogue. Never fill in an explicitly unknown owner.
    if project is not None:
        owner = entry.get("part_owner_at_read")
        ref = owner.get("track_ref") if isinstance(owner,dict) else None
        if ("part_owner_at_read" not in entry and isinstance(node,dict)
                and node.get("event_ref") == entry.get("part_id")):
            ref = node.get("parent_event_ref")
        if isinstance(ref,str) and re.fullmatch("[1-9a-f][0-9a-f]{0,15}", ref):
            out["track_id"] = f"{project.id}.{ref}"
    if entry.get("expected_part_reason") == "score_events_not_in_the_midi_write_scope":
        # Legacy key below describes the full-content token, not the separate
        # ordinary note/CC/bend edit path. This is not a writable-state claim.
        out["score_scope"] = ("This read omits the full-content edit token because the Part contains score events. Notes, CC and pitch bend use separate edit preflights. "
                              "part_duplicate does not copy score events.")
        counts = entry.get("score_event_counts")
        if (isinstance(counts,dict) and counts.keys() == {"lyric","other"}
                and all(type(v) is int and v >= 0 for v in counts.values()) and any(counts.values())):
            out["part_score_event_counts"] = dict(counts)
    # Never infer a non-shared part from an unscanned or partial cohort.
    for key in ("shared_copy", "expression_scope", "includes_expression_points", "expression_notes_verified",
                "expression_points_observed", "expression_limit", "expected_part_reason"):
        if key in entry:
            out[key] = entry[key]
    # "cohort=1" belongs to the native wire, not the public CC, lane or note
    # arguments. The detail read reports the whole Part even for a one-note page.
    data = out.get("shared_copy")
    if isinstance(data, dict) and data.get("enable") == "cohort=1":
        from .host16_midi_guard import modern
        public = out["shared_copy"] = dict(data)
        del public["enable"]
        if data.get("scanned") is False and not data.get("error"):
            if only is not None and modern(only) and out.get("part_id"):
                public["enable"] = f"midi_read_notes(part='{out['part_id']}', detail=true, limit=1)"
            else:
                public.setdefault("is_shared", None)


def shared_copy(entry, project, ref, *, requested):
    """A cohort belongs to the full Part, even if rows are filtered to editor selection or paged."""
    from .host16_midi_guard import cohort

    data = entry.get("shared_copy")
    reason = "cohort_support_unconfirmed" if not requested else "cohort_not_reported"
    if requested and isinstance(data, dict):
        try:
            observed = cohort(entry, ref)
        except BridgeError:
            reason = "cohort_inconsistent_or_incomplete"
        else:
            if observed is None:
                reason = data["error"]
            elif not data.get("error"):
                # Keep raw refs for existing consumers and supply reusable project-qualified IDs.
                return {**data, "part_ids": [f"{project.id}.{member}" for member in data["cohort_part_ids"]]}
            else:
                reason = "cohort_inconsistent_or_incomplete"
    # The note rows can still be valid. Never return a partial set or infer
    # independence from the track list, an empty selection or an old bridge.
    return {"scanned": False, "is_shared": None, "error": reason}


def _need(edit, name, event):
    if name not in edit.extended:
        raise edit.ladder.refuse(edit.tool, f"{event}: the bridge has not enabled MIDI feature {name}")


def _channel_fields(edit, point, row):
    _need(edit,"ch",point.id)
    if row["kind"] == "sysex":
        raise ValueError("System exclusive messages have no MIDI channel.")
    if type(point.channel) is not int or not 1 <= point.channel <= 16:
        raise ValueError("MIDI channels must be in 1..16.")
    return [] if point.channel == row["channel"] + 1 else [f"ch={point.channel - 1}"]


def _family_fields(edit, point, row):
    from ..musical_notation import parse_pitch
    kind = row["kind"]
    if kind not in KINDS:
        raise ValueError(f"Event {point.id} is a {kind}. Use its corresponding MIDI tool.")
    sysex = kind == "sysex"
    if not sysex:
        _need(edit, "f", point.id)
    args = [] if point.channel is None else _channel_fields(edit,point,row)
    value = point.value
    for field, families in (("signed_pitch_bend", ("pitch_bend",)), ("signed_value", ("pitch_bend",)),
                            ("program_number", ("program",)), ("pressure", ("pressure", "poly_pressure"))):
        supplied = getattr(point, field, None)
        if supplied is None:
            continue
        if kind not in families:
            raise ValueError(f"Event {point.id} is {KINDS[kind]}. {field} does not apply.")
        target = supplied + 8192 if kind == "pitch_bend" else supplied
        if value is not None and value != target:
            raise ValueError(f"Event {point.id}: {field} disagrees with another value.")
        value = target
    message = point.sysex_hex
    alias = getattr(point, "message_hex", None)
    if alias is not None:
        if message is not None and alias.strip().lower() != message.strip().lower():
            raise ValueError(f"Event {point.id}: message_hex disagrees with sysex_hex.")
        message = alias
    if message is not None:
        if not sysex:
            raise ValueError("sysex_hex is only valid on SysEx messages.")
        _need(edit, "s_hex", point.id)
        # D156 lane adapter and 16 wc::framedSysex: keep the byte stream,
        # including interleaved real-time bytes. Do not silently mask the MSB.
        message = message.strip().lower()
        if len(message) > 2 * 65536 or not re.fullmatch("f0(?:[0-9a-f]{2})*f7", message):
            raise ValueError("Provide a complete hexadecimal SysEx message from f0 to f7 (<=65536 bytes).")
        if message != SX.message(row):
            args.append("hex=" + message)
    if value is not None:
        if sysex:
            raise ValueError("Use sysex_hex on SysEx messages.")
        maximum = 16383 if kind == "pitch_bend" else 127
        if type(value) is not int or not 0 <= value <= maximum:
            raise ValueError(f"{kind} requires an integer from 0 to {maximum}.")
        _need(edit, f"f_{'poly' if kind=='poly_pressure' else kind}_value", point.id)
        if value != row["data1" if kind == "program" else "data2"]:
            args.append(f"value={value}")
    if point.note_number is not None:
        if kind != "poly_pressure":
            raise ValueError("note_number applies only to poly_pressure.")
        _need(edit,"f_poly_value",point.id)
        key = parse_pitch(point.note_number)
        if key != row["data1"]:
            args.append(f"key={key}")
    if point.position is not None:
        _need(edit,"s_move" if sysex else "f_move",point.id)
        tick=edit.tick(point.position,"position")
        if tick != row["tick"]:
            from .host16_writes import _wire_tick
            args.append(f"tick={_wire_tick(edit.local(tick,point.id))}")
    if point.curve is not None or point.bezier_xyw is not None:
        if kind not in ("pressure","pitch_bend","poly_pressure"):
            raise ValueError(f"{kind} does not have an automation shape.")
        _need(edit,"curve",point.id)
        _need(edit,"curve_"+kind,point.id)
        from .host16_midi_program import _same_shape
        fields = curve_fields(point)  # Validate even a repeated request.
        # Only a known, exact native shape is unchanged. A missing or
        # implicit curve still goes through the existing guarded edit.
        if not _same_shape(point, row):
            args.extend(fields)
    return args


def curve_fields(point):
    if point.curve not in ("hold","bezier","linear") or (point.curve == "bezier") != (point.bezier_xyw is not None):
        raise ValueError("Supply bezier_xyw exactly when curve='bezier'.")
    args = [f"curve={point.curve}"]
    if point.bezier_xyw is not None:
        if len(point.bezier_xyw) != 3 or not all(isfinite(v) for v in point.bezier_xyw):
            raise ValueError("Bezier x, y and w must be finite.")
        args.extend(f"{key}={value!r}" for key,value in zip("xyw",point.bezier_xyw))
    return args


def missing300(edit, family, fallback):
    """Report existing rows from the preflight only. Never pick a replacement ID."""
    import json
    from .midi_read_fast import decode7
    entry = getattr(edit, "entry", None)
    rows = getattr(edit, "rows", None)
    if (not isinstance(entry, dict) or not isinstance(rows, (list, tuple))
            or type(entry.get("event_count")) is not int or entry["event_count"] != len(rows)
            or entry.get("returned", len(rows)) != len(rows) or entry.get("selection_scope")):
        return fallback
    allowed = {"notes": ("note",), "cc": ("cc",), "lanes": KINDS,
               "channels": ("note", "cc"), "all": ("note", "cc", *KINDS)}[family]
    group = getattr(edit, "cohort", None)
    members = len(group[1]) if group is not None else None
    events = []
    clipped = False
    try:
        for r in rows:
            k = r["kind"]
            if k not in allowed:
                continue
            if len(events) >= 8:
                clipped = True
                break
            item = {"id": r["event_id"], "kind": KINDS.get(k, k), "project_tick": r["tick"]}
            if k != "sysex":
                item["channel"] = r["channel"] + 1
            if k == "note":
                item.update(pitch=r["data1"], velocity=decode7(r["data2_normalized"]),
                            duration_ticks=r["length_tick"])
            elif k == "cc":
                item.update(controller=r["data1"], value=decode7(r["data2_normalized"]))
            elif k == "pitch_bend":
                item.update(value=r["data2"], signed_value=r["data2"] - 8192)
            elif k == "program":
                item["program_number"] = r["data1"]
            elif k in ("pressure", "poly_pressure"):
                item["pressure"] = r["data2"]
                if k == "poly_pressure":
                    item["note_number"] = r["data1"]
            elif k == "sysex":
                item["message_byte_count"] = r.get("sysex_length", r.get("data1"))
            if r.get("muted"):
                item["muted"] = True
            events.append(item)
        observed = json.dumps(dict(part_id=edit.part_id, cohort_size=members, events=events,
                                   truncated=clipped), allow_nan=False, separators=(",", ":"))
    except (BridgeError, KeyError, ValueError, TypeError, OverflowError):
        return fallback  # A diagnostic must never replace the original refusal.
    more = (" " + fallback) if clipped else ""
    return ("No edit submitted. Undo or changing Shared Copies can replace IDs. "
            "No replacement inferred." + more + " Current Part events " + observed)


def _edit_rows(edit, edits, channels):
    events = {r["event_id"]:r for r in edit.rows}
    seen, rows, changed, unchanged = set(), [], [], []
    if len(events) != len(edit.rows):
        raise BridgeError("The MIDI Part has duplicate event IDs.", outcome="not_submitted")
    from .host16_midi_turn import resolve
    indexed = [(point, resolve(edit, point.id)) for point in edits]
    if not channels:
        SX.recover_budget(edit, events, (short for _, short in indexed), after=False)
    for point, short in indexed:
        if short not in events:
            hint = (missing300(edit, "channels", "Refresh midi_read_notes / midi_read_controls.")
                    if channels else missing300(edit, "lanes", "Refresh midi_read_lanes."))
            raise ValueError(f"Missing or repeated event {point.id}. " + hint)
        if short in seen:
            raise ValueError(f"Missing or repeated event {point.id}. Re-read this part.")
        seen.add(short)
        r=events[short]
        if channels:
            if r["kind"] not in ("note","cc"):
                raise ValueError("Use midi_edit_lane_points for events other than notes and CC.")
            if r["channel"] + 1 != point.expected_channel:
                raise BridgeError(f"Event {point.id} no longer has channel {point.expected_channel}. Refresh the part.",
                                  outcome="not_submitted")
            args=_channel_fields(edit, point, r)
            prefix="n=" if r["kind"]=="note" else "c="
        else:
            args=_family_fields(edit,point,r)
            prefix="s=" if r["kind"]=="sysex" else "f="
        if not args:
            unchanged.append(point.id)
            continue
        rows.append(",".join((prefix,short,*args)))
        changed.append(short)
    return rows, changed, unchanged


def edit_events(studio, only, edits, *, part=None, checkpoint=None, channels=False):
    from . import host16_writes as W
    if not edits:
        raise ValueError("Provide at least one MIDI edit.")
    tool="midi_set_event_channels" if channels else "midi_edit_lane_points"
    with studio.mailbox.session() as session, W.batch_scope.fresh_reads():
        edit = W._Edit(session, only, part, tool, event_fields_only=channels)
        rows, changed, unchanged = _edit_rows(edit, edits, channels)
        if not rows:
            return {"status":"no_change","part_id":edit.part_id,"operation_count":0,
                    "changed":[],"batches":[],"unchanged_ids":[W.S.current_id(edit, k) for k in unchanged]}
        result = edit.result(edit.apply(rows,checkpoint), rows)
        changed = [W.S.current_id(edit, i) for i in changed]
        readback = []
        if result["status"] == "applied":
            before={r["event_id"]:r for r in edit.rows}
            if not channels and any(before[key]["kind"] == "sysex" for key in changed):
                readback, unconfirmed = SX.check_batch(edit, before, dict(zip(changed, rows)), result, lane)
                out = W._shape(result, "changed", readback)
                W.S.unchanged(edit, out, unchanged)
                if unconfirmed:
                    out["unconfirmed_events"] = unconfirmed
                return out
            actual={r["event_id"]:r for r in edit.after}
            for short in changed:
                row=actual.get(short)
                if row is None or row.get("kind")!=before[short].get("kind"):
                    result.update(status="incomplete",failed_batch_outcome="applied",do_not_replay=True,
                                  error=f"Event {short} could not be located in the applied readback.")
                    break
                if channels:
                    readback.append(dict(id=short,kind=row["kind"],before_channel=before[short]["channel"]+1,
                                         channel=row["channel"]+1))
                else:
                    item = lane(dict(row,tick=row["tick"]+edit.origin),edit.origin,edit.grid,edit.tempo)
                    readback.append(item)
        out = W._shape(result,"changed",readback)
        W.S.unchanged(edit, out, unchanged)
        return out


def add_available(only, name, args, kwargs):
    features = (only.status.get("read_chain") or {}).get("midi_features") or {}
    return available(only) and features.get("expected_part") is True and "f_insert" in (features.get("extended_rows") or ())


def _lane_point(pt, default_channel):
    """The same choices and messages as the 15 facade (midi_add_lane_points)."""
    from ..musical_notation import parse_musical_position, parse_pitch
    from . import midi_lane_edits as M
    common = {"channel": pt.channel if pt.channel is not None else default_channel, "position": parse_musical_position(pt.position)}
    if pt.kind == "pitch_bend":
        if pt.value is not None and pt.signed_value is not None:
            raise ValueError("Specify either value (0..16383) or signed_value (-8192..8191) for pitch_bend.")
        value = pt.value if pt.value is not None else (pt.signed_value + 8192 if pt.signed_value is not None else None)
        if value is None:
            raise ValueError("pitch_bend requires value (0..16383) or signed_value (-8192..8191).")
        return M._prepare_point(M.PitchBendPoint(kind="pitch_bend", value=value, **common))
    if pt.kind == "program_change":
        if pt.program_number is None:
            raise ValueError("program_change requires program_number (0..127).")
        return M._prepare_point(M.ProgramChangePoint(kind="program_change", program_number=pt.program_number, **common))
    if pt.kind == "channel_pressure":
        if pt.pressure is None:
            raise ValueError("channel_pressure requires pressure (0..127).")
        return M._prepare_point(M.ChannelPressurePoint(kind="channel_pressure", pressure=pt.pressure, **common))
    if pt.note_number is None or pt.pressure is None:
        raise ValueError("poly_pressure requires note_number and pressure (0..127).")
    return M._prepare_point(M.PolyPressurePoint(kind="poly_pressure", note_number=parse_pitch(pt.note_number), pressure=pt.pressure, **common))


def add_lane_points(name, studio, only, args, kwargs):
    return _add_lane_points(studio, only, *args, **kwargs)


def _add_lane_points(studio, only, points, *, part=None, default_channel=1, checkpoint=None,
                     repeat=None, replace=None):
    """Insertions share one operation. Requested curves need verified new identities."""
    from . import host16_midi_program as lanes
    if lanes.needs_plan(points,repeat,replace):
        return lanes.add(studio.mailbox,only,part,points,checkpoint,default_channel,repeat,replace,cc=False)
    from . import host16_writes as W
    from .music import resolve_tick
    if not 1 <= default_channel <= 16:
        raise ValueError("default_channel must be 1..16.")
    prepared = [_lane_point(pt, default_channel) for pt in points]
    if not prepared:
        raise ValueError("Provide at least one MIDI control point.")
    with studio.mailbox.session() as session, W.batch_scope.fresh_reads():
        from .host16_midi_scope import PointGap483
        try:
            edit = W._Edit(session, only, part, "midi_add_lane_points")
        except PointGap483 as gap:
            from .host16_midi_program import fill_points483
            return fill_points483(gap.target, points, default_channel, "midi_add_lane_points", checkpoint, None)
        rows, echo, wanted = [], [], []
        for spec, point in zip(prepared, points):
            f = spec.result_fields
            tick = resolve_tick(spec.position, edit.grid) if edit.grid is not None else edit.tick(point.position, "position")
            local, channel = edit.local(tick, f"{f['kind']} point"), f["channel"] - 1
            kind = next(k for k, v in KINDS.items() if v == f["kind"])
            value = f["program_number"] if kind == "program" else f["value"] if kind == "pitch_bend" else f["pressure"]
            rows.append(f"f+,{kind},{W._wire_tick(local)},{value},{channel}" + (f",{f['note_number']}" if kind == "poly_pressure" else ""))
            echo.append({**f, "project_tick": int(tick) if float(tick).is_integer() else tick})
            match = {"channel": channel, "tick": local, "data1" if kind == "program" else "data2": value}
            if kind == "poly_pressure":
                match["data1"] = f["note_number"]
            wanted.append((kind, match))
        result = edit.result(edit.apply(rows, checkpoint), rows)
        used = set()
        added = []
        ids = edit.new_events(wanted,used) if result["status"] == "applied" else []
        for item, (_, match),eid in zip(echo, wanted,ids):
            item["id"] = eid
            stored, _ = edit.stored_ticks(item["id"], match["tick"])
            added.append(item if stored is None else {**item, "project_tick": stored})
        out = W._check_assigned(W._shape(result, "added", added))
        if getattr(part, "fill_gap", False):
            W._outside(edit, out, [item.get("id") for item in added])
        return out


def edit_defaults315(edits):
    # Take the indices before the edit removes unchanged IDs. A legacy direct
    # caller with no field-presence data does not supply evidence of defaults.
    if not isinstance(edits, (tuple, list)) or not all(hasattr(e, "model_fields_set") for e in edits):
        return []
    from .midi_program import defaults
    return defaults(edits)


def route(name, studio, only, args, kwargs):
    """Each extension also needs a genuine state token before a write. Never infer it from supported reads."""
    if name == "midi_read_lanes":
        return read_lanes(studio, only, *args, **kwargs)
    channels = name == "midi_set_event_channels"
    defaults = [] if channels else edit_defaults315(args[0] if args else kwargs.get("edits"))
    result = edit_events(studio, only, *args, channels=channels, **kwargs)
    if defaults:
        result["bezier_default_indices"] = defaults
    return result

