"""Read-only Cubase 16 Part decorations, explicit evidence from the same event walk."""
from __future__ import annotations

import math
import re

LYRIC_COLUMNS = ["event_id", "tick", "text", "syllable_type", "duration_ppq", "truncated", "muted"]
STRUM_COLUMNS = ["event_id", "start_offset_tick", "length_offset_tick"]
AUDIT = "audit_unconfirmed_on_live_host"
LYRIC_SOURCE = "MScoreEvent_type_0x3e_ScLyricAttrib_memory"


def options(features, scope):
    # Even with an editor selection the event chain may contain score events.
    # The native reader must recognise them, but never attributes text to selected notes.
    return "".join(":" + key + ("=1" if features.get(key) is True else "=audit")
                   for key in ("lyrics", "strum") if key != "lyrics" or
                   scope not in ("editor_selection", "part_selection") or features.get(key) is not True)


def _num(v):
    return type(v) in (int, float) and math.isfinite(v)


def _id(value):
    return isinstance(value, str) and re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", value)


def _state(packet, family, features):
    mark = packet.get("evidence")
    if mark is None and features.get(family) is True:
        return "served"
    if mark == AUDIT:
        return AUDIT
    raise ValueError("missing_or_unrecognised_evidence")


def _rows(packet, columns):
    if not isinstance(packet, dict) or packet.get("columns") != columns:
        raise ValueError("missing_or_unknown_columns")
    rows = packet.get("rows")
    if not isinstance(rows, list):
        raise ValueError("missing_rows")
    ids = set()
    for row in rows:
        if (not isinstance(row, list) or len(row) != len(columns) or
                not _id(row[0]) or row[0] in ids):
            raise ValueError("malformed_or_duplicate_event")
        ids.add(row[0])
    return rows


_PARTIAL_SOURCE301 = "MScoreEvent_type_0x3e_partial"


def _carrier_evidence301(packet):
    """Optional diagnostics only. Keep them separate from validated lyric text."""
    rows = packet.get("carrier_evidence")
    if not isinstance(rows, list):
        return {}
    out = []
    for item in rows:
        if not isinstance(item, dict):
            continue
        tag, role = item.get("carrier"), item.get("registered_role")
        name, how = item.get("class_name"), item.get("identity")
        if (tag not in ("CmArray", "CmAttribCollection", "CmOrderedArray", "ScLyricAttrib", "unrecognized_ScAr")
                or how not in ("registered", "observed", "registration_mismatch", "unavailable")
                or (role is not None and (not isinstance(role, str) or not re.fullmatch(r"[A-Za-z_0-9]{1,64}", role)))
                or (name is not None and (not isinstance(name, str) or
                        not re.fullmatch(r"\.\?A[A-Za-z0-9_?$@.]{1,124}", name)))
                or (role is not None) != (how == "registered")
                or (name is None) != (how == "unavailable")):
            continue
        out.append(dict(carrier=tag, class_name=name, identity=how, registered_role=role))
    if not out:
        return {}
    summary = {"carrier_evidence": out}
    if packet.get("carrier_evidence_truncated") is True:
        summary["carrier_evidence_truncated"] = True
    return summary


def _lyrics(entry, events, features, scope):
    if scope in ("editor_selection", "part_selection"):
        return {"state": "part_only"}
    p = entry.get("lyrics")
    if "lyrics" not in entry:
        # P191 omits the object for a Part without lyric events. No positive
        # count or read flag in that packet: do not turn omission into a claim.
        return {"state": "no_rows_reported"}
    partial = isinstance(p, dict) and p.get("source") == _PARTIAL_SOURCE301
    rows = _rows(p, LYRIC_COLUMNS + ["unavailable_reason"] if partial else LYRIC_COLUMNS)
    state = _state(p, "lyrics", features)
    if ((not partial and p.get("source") != LYRIC_SOURCE) or p.get("returned") is not True or
            type(p.get("count")) is not int or p["count"] < len(rows) or
            ("returned_count" in p and (type(p["returned_count"]) is not int or
                                        p["returned_count"] != len(rows))) or
            (p["count"] != len(rows) and (p.get("range_filtered") is not True or
                                         "returned_count" not in p))):
        raise ValueError("source_or_count_mismatch")
    result = []
    for row in rows:
        ref, tick, text, kind, duration, truncated, muted = row[:7]
        if partial and row[7] is not None:
            if (row[7] != "score_attribute_container_not_a_CmArray" or ref in events
                    or not _num(tick) or type(muted) is not bool
                    or any(x is not None for x in (text, kind, duration, truncated))):
                raise ValueError("unbound_or_invalid_lyric")
            result.append(dict(id=ref, project_tick=tick, muted=muted, text=None, syllable_type=None,
                               duration_ppq=None, truncated=None, unavailable_reason=row[7]))
            continue
        if (ref in events or not _num(tick) or not isinstance(text, str) or
                type(kind) is not int or type(duration) is not int or
                type(truncated) is not bool or type(muted) is not bool):
            raise ValueError("unbound_or_invalid_lyric")
        result.append(dict(id=ref, project_tick=tick, text=text, syllable_type=kind,
                           duration_ppq=duration, truncated=truncated, muted=muted))
    return dict(state=state, source=p["source"], rows=result,
                part_count=p["count"], returned_count=len(result),
                complete_text=all(r["truncated"] is False for r in result),
                **(_carrier_evidence301(p) if state == AUDIT and result else {}))


def _strum(entry, events, features, scope):
    p = entry.get("strum_offsets")
    rows = _rows(p, STRUM_COLUMNS)
    state = _state(p, "strum", features)
    failed = p.get("unreadable")
    if not isinstance(failed, list):
        raise ValueError("unknown_unreadable_notes")
    bad = set()
    for item in failed:
        ref = item.get("event_id") if isinstance(item, dict) else None
        if (not _id(ref) or events.get(ref) != "note" or ref in bad or
                not isinstance(item.get("reason"), str)):
            raise ValueError("invalid_unreadable_note")
        bad.add(ref)
    masks = p.get("stored_components")
    if "stored_components" in p and (not isinstance(masks, dict) or
            set(masks) != {r[0] for r in rows}):
        raise ValueError("component_identity_mismatch")
    res = []
    for ref, start, length in rows:
        if events.get(ref) != "note" or ref in bad or not _num(start) or not _num(length):
            raise ValueError("unbound_or_invalid_strum")
        item = dict(id=ref, start_offset_tick=start, length_offset_tick=length)
        if masks is not None:
            mask = masks[ref]
            if (type(mask) is not int or mask not in (1, 2, 3) or
                    start and not (mask & 1) or length and not (mask & 2)):
                raise ValueError("invalid_component_mask")
            item["stored"] = [k for bit,k in ((1,"STSt"), (2,"STLe")) if mask & bit]
        res.append(item)
    return dict(state=state, rows=res, unreadable=failed, source="STSt/STLe",
                time_source=entry.get("time_source"),
                component_presence="reported" if masks is not None else "unknown")


# Included only in core/host16_score.py for explicit, whole-Part score requests.
_SCORE_ROLES402 = ("ScPlayingTechniqueAttrib", "ScJazzArticulationAttrib",
                   "ScNoteAttrib", "ScLyricAttrib", "other")


def _associate433(packet, rows, *, owner="note", field="articulations"):
    """The two parts of the same reply must agree on owner, ordinal and exact class."""
    if not isinstance(packet, dict) or packet.get("source") != "USlotVisuals.matches":
        return {}
    if "unavailable_reason" in packet:
        issue = packet["unavailable_reason"]
        return {"articulation_issue": issue if isinstance(issue, str) and issue else "unavailable"}
    ordinal, name, hits = packet.get("pool_ordinal"), packet.get("map_name"), packet.get("rows")
    invalid = {"articulation_issue": "inconsistent_note_articulation_data"}
    if type(ordinal) is not int or ordinal < 1 or not isinstance(name, str) or not name or not isinstance(hits,list):
        return invalid
    expected = {(r["id"], i): tag for r in rows if r.get("owner") == owner
                for i,tag in enumerate(r.get("attribute_types",()),1)
                if tag in ("ScCoordAttrib","ScTextAttrib")}
    resolved = {}
    for hit in hits:
        if not isinstance(hit,dict):
            return invalid
        ref, index, state = hit.get("event_id"),hit.get("member_ordinal"),hit.get("state")
        if not _id(ref) or type(index) is not int or state not in ("mapped","unmapped","unavailable"):
            return invalid
        key = ref,index
        if key in resolved or key not in expected or expected[key]!=hit.get("attribute_type"):
            return invalid
        match = {"state":state}
        if state=="mapped":
            which,title=hit.get("map_ordinal"),hit.get("name")
            if type(which) is not int or which<1 or title is not None and not isinstance(title,str):
                return invalid
            match.update(map_ordinal=which, name=title)
        elif hit.get("map_ordinal") is not None or hit.get("name") is not None:
            return invalid
        resolved[key]=match
    if resolved.keys()!=expected.keys():
        return invalid
    grouped={}
    for (ref,index),match in resolved.items():
        grouped.setdefault(ref,[]).append({"member_ordinal":index,**match})
    for row in rows:
        if row["id"] in grouped:
            row[field]=grouped[row["id"]]
    return {"track_map":name,"pool_ordinal":ordinal,"articulation_source":"USlotVisuals.matches"}


def _attachment_state435(rows, association):
    # P433 live 008-014. The host returns the empty collection after removal.
    # Verify the observed shape, never a particular user-editable slot name.
    if not rows or "articulation_issue" in association:
        return AUDIT
    for row in rows:
        if row.get("carrier") != "CmAttribCollection":
            return AUDIT
        tags = row.get("attribute_types")
        if row.get("owner") == "note":
            if tags == []:
                continue
            hits = row.get("articulations", ())
            tag, source = "ScCoordAttrib", "articulation_source"
        elif row.get("owner") == "score_event" and row.get("score_type_raw") == 3:
            # P438/009. One matched text direction, never a lyric or a note symbol.
            hits = row.get("direction_matches", ())
            tag, source = "ScTextAttrib", "direction_source"
        else:
            return AUDIT
        if (tags != [tag] or association.get(source) != "USlotVisuals.matches"
                or len(hits) != 1 or hits[0]["member_ordinal"] != 1 or hits[0]["state"] != "mapped"
                or not (hits[0].get("name") or "").strip()):
            return AUDIT
    return "served"


def _attachments402(entry, events, ids, lyrics):
    packet = entry["score_attachments"]
    if not isinstance(packet, dict) or packet.get("source") != "ScAr_v1":
        raise ValueError("unrecognised_score_attachments")
    if "unavailable_reason" in packet:
        reason = packet["unavailable_reason"]
        if not isinstance(reason, str) or not reason or "rows" in packet:
            raise ValueError("invalid_score_attachments_status")
        return {"state": "unavailable", "reason": reason}
    if not isinstance(packet.get("rows"), list):
        raise ValueError("missing_score_attachment_rows")
    notes = {r["event_id"]: r for r in events if r.get("kind") == "note"}
    used = {r["id"] for r in lyrics.get("rows", ())}
    rows, count = [], 0
    for raw in packet["rows"]:
        if not isinstance(raw, list) or len(raw) != 7:
            raise ValueError("malformed_score_attachment")
        key, tick, mute, ty, tags, reason, carrier = raw
        if not _id(key) or key in used or not _num(tick) or type(mute) is not bool:
            raise ValueError("invalid_score_owner")
        used.add(key)
        row = dict(id=key, project_tick=tick, muted=mute)
        if ty is None:
            parent = notes.get(key)
            if (parent is None or parent.get("muted") is not mute or
                    not _num(parent.get("tick")) or parent["tick"] != tick):
                raise ValueError("unbound_score_note")
            row["owner"] = "note"
        else:
            if key in ids or type(ty) is not int or not (0 <= ty <= 255) or ty == 0x3e:
                raise ValueError("invalid_independent_score_event")
            count += 1
            row.update(owner="score_event", score_type_raw=ty)
        if reason is not None:
            if tags is not None or carrier is not None or not isinstance(reason, str) or not reason:
                raise ValueError("invalid_score_read_failure")
            row["unavailable_reason"] = reason
        elif not isinstance(tags, list) or any(tag not in _SCORE_ROLES402 for tag in tags):
            raise ValueError("unrecognised_score_attribute")
        elif (carrier not in ("absent", "CmArray", "CmAttribCollection", "direct") or
              carrier == "absent" and (tags or ty is None) or
              carrier == "direct" and (len(tags) != 1 or tags[0] == "other")):
            raise ValueError("invalid_score_carrier")
        else:
            row["attribute_types"] = tags
            row["carrier"] = carrier
        rows.append(row)
    # Optional member details are attached to an already verified owner and slot.
    symbols=packet.get("symbol_members")
    if isinstance(symbols,list) and symbols:
        by_id={row["id"]:row for row in rows}
        observed430={}
        for item in symbols:
            if not isinstance(item,list) or len(item)!=3:
                continue
            owner,index,label=item
            if (not _id(owner) or type(index) is not int or
                    label not in ("ScCoordAttrib","ScTextAttrib")):
                continue
            owner_row=by_id.get(owner)
            if not owner_row or owner_row.get("carrier") not in ("CmArray","CmAttribCollection"):
                continue
            current=owner_row.get("attribute_types") or []
            if 0<=index<len(current) and current[index]=="other":
                slot=(owner,index)
                if slot in observed430 and observed430[slot]!=label:
                    observed430[slot]=None
                else:
                    observed430[slot]=label
        for (owner,index),label in observed430.items():
            if label is None:
                continue
            owner_row=by_id[owner]
            updated=list(owner_row["attribute_types"])
            updated[index]=label
            owner_row["attribute_types"]=updated
    if "non_lyric_events_in_part" in entry:
        total = entry["non_lyric_events_in_part"]
        if type(total) is not int or total != count:
            raise ValueError("incomplete_non_lyric_score_events")
    association=_associate433(entry.get("note_articulations"),rows)
    meaning=("Note attributes matched by the current track map. Independent directions not inferred."
             if association.get("articulation_source") else
             "Stored score attribute types only. Expression Map slots and directions not inferred.")
    if "direction_articulations" in entry:
        directions = _associate433(entry["direction_articulations"], rows,
                                   owner="score_event", field="direction_matches")
        if directions.get("articulation_source"):
            association.update(track_map=directions["track_map"], pool_ordinal=directions["pool_ordinal"],
                               direction_source=directions["articulation_source"])
            meaning="Matched note attributes and independent score directions are reported separately."
        else:
            association["direction_issue"]=directions.get("articulation_issue") or "direction_not_observed"
    state = _attachment_state435(rows, association)
    return dict(state=state,source="ScAr_v1",rows=rows,meaning=meaning,**association)


def _page402(score, notes, start, end):
    obj = score.get("attachments")
    if not obj or "rows" not in obj:
        return
    visible = {n["id"] for n in notes}
    obj["rows"] = [row for row in obj["rows"]
                   if (row["id"] in visible if row["owner"] == "note" else
                       (start is None or row["project_tick"] >= start) and
                       (end is None or row["project_tick"] < end))]


MARKS476 = "single_selected_part_native_midi_event_marks"


def editor_marks476(entry):
    """The native event selection is known. No view, binding or recipient was proven."""
    return (entry.get("editor_source") == MARKS476 and entry.get("current_context_index", False) is None
            and entry.get("editor_view_verified") is False)


def observe(entry, events, features, ref, part_id, scope):
    """Public audit rows are kept apart from the normal, confirmed note properties."""
    out = {"part_id": part_id, "scope": scope}
    if entry.get("part_id") != ref or entry.get("ok") is not True:
        return {**out, "error": "wrong_or_incomplete_part"}
    ids = {}
    for row in events:
        key = row.get("event_id")
        if not _id(key) or key in ids:
            return {**out, "error": "ambiguous_event_identity"}
        ids[key] = row.get("kind")
    # Event marks alone do not identify an active editor or command recipient.
    # Do not place Part-level lyric events on selected notes.
    if scope == "editor_selection":
        context = entry.get("current_context_index")
        marked = editor_marks476(entry)
        viewer = (entry.get("editor_source") == "current_PKeyEditViewer_part_and_native_selected_bit"
                  and type(context) is int and context >= 0)
        if (entry.get("selection_scope") == scope and entry.get("editor_selection_complete") is True
                and entry.get("editor_part_id") == ref and part_id.endswith("." + ref)
                and part_id.split(".")[-2] == entry.get("editor_root")
                and entry.get("selected_event_ids") == list(ids)
                and (viewer or marked)):
            out["editor_context"] = dict(source=entry["editor_source"], current_context_index=context,
                                         part_id=part_id, selected_event_count=len(ids),
                                         selected_note_count=sum(k == "note" for k in ids.values()))
            token = entry.get("editor_binding_stamp")
            count = entry.get("editor_context_count")
            if marked:
                out["editor_context"].update(editor_view_verified=False, command_recipient_verified=False)
            elif (isinstance(token, str) and re.fullmatch(r"[0-9a-f]{16}", token)
                    and type(count) is int and count > context
                    and entry.get("editor_context_class") == "MEditContext"
                    and _id(entry.get("editor_context_vtable_rva"))):
                out["editor_context"].update(context_class="MEditContext", context_count=count,
                                             binding_stamp=token, command_recipient_verified=False)
    extra302 = entry.get("non_lyric_events_in_part")
    if (scope == "part" and type(extra302) is int and extra302 > 0
            and entry.get("expected_part") is None
            and entry.get("expected_part_reason") == "score_events_not_in_the_midi_write_scope"):
        out["non_lyric_events_in_part"] = extra302
    for name, parse in (("lyrics", _lyrics), ("strum", _strum)):
        try:
            out[name] = parse(entry, ids, features, scope)
        except ValueError as exc:
            out[name] = {"state": "unavailable", "reason": str(exc)}
    if scope == "part" and "score_attachments" in entry:
        try:
            # P439/010: older hosts with three lyrics already returned a
            # positive total and other=0. Never fill a missing count by default.
            counts441=entry.get("score_event_counts")
            if (isinstance(counts441,dict) and counts441.keys()=={"lyric","other"}
                    and all(type(v) is int and v>=0 for v in counts441.values()) and any(counts441.values())
                    and entry.get("expected_part_reason")=="score_events_not_in_the_midi_write_scope"):
                if "non_lyric_events_in_part" not in entry:
                    entry={**entry,"non_lyric_events_in_part":counts441["other"]}
                elif entry["non_lyric_events_in_part"]!=counts441["other"]:
                    raise ValueError("inconsistent_score_event_counts")
            out["attachments"] = _attachments402(entry, events, ids, out["lyrics"])
            if (out["attachments"].get("source")=="ScAr_v1"
                    and entry.get("non_lyric_events_in_part")==0):
                out["non_lyric_events_in_part"]=0
        except (ValueError, OverflowError) as exc:
            out["attachments"] = {"state": "unavailable", "reason": str(exc)}
    return out


def _observed474(offsets, page):
    """Measurements on this page only. Never infer a chord, slider or playback order."""
    if (offsets.get("state") != "served" or offsets.get("time_source") != "stored_native_ticks"
            or offsets.get("component_presence") != "reported" or offsets.get("unreadable") != []
            or not offsets.get("rows") or not page):
        return
    rows = {r["id"]:r for r in offsets["rows"]}
    if len(rows) != len(offsets["rows"]) or any(not r.get("stored") for r in rows.values()):
        return
    counts = {key:sum(key in r["stored"] for r in rows.values()) for key in ("STSt","STLe")}
    report = {"scope":"returned_notes", "note_count":len(page), "stored_key_counts":counts}
    offsets["observed"] = report
    for boundary in ("start","end"):
        if boundary == "end" and any(n.get("note_expression") is not False for n in page.values()):
            continue
        shift = boundary + "_offset_tick"
        current = "project_" + boundary + "_tick"
        base = "unstrummed_" + current
        if any(not _num(r.get(shift)) for r in rows.values()):
            continue
        stats = {"earlier":sum(r[shift] < 0 for r in rows.values()),
                 "later":sum(r[shift] > 0 for r in rows.values())}
        report[boundary] = stats
        # A missing row with a complete mask means no stored offsets. Use the
        # note's own position as its baseline. Never synthesize an attribute.
        origin = None
        times = []
        for key, note in page.items():
            tick = note.get(current)
            initial = rows[key].get(base) if key in rows else tick
            if not _num(tick) or not _num(initial) or (origin is not None and initial != origin):
                break
            origin = initial
            times.append((tick,key))
        else:
            if len(times) < 2:
                continue
            times.sort()
            span = times[-1][0] - times[0][0]
            if not _num(span):
                continue
            stats.update(common_base_tick=origin, span_ticks=span)
            if not span:
                continue
            gaps = [y[0] - x[0] for x, y in zip(times,times[1:])]
            stats.update(min_gap_ticks=min(gaps), max_gap_ticks=max(gaps))
            if gaps[0] > 0:
                stats["earliest_id"] = times[0][1]
            if gaps[-1] > 0:
                stats["latest_id"] = times[-1][1]


def page(score, notes, start, end, grid):
    """Time range applies to Part lyrics. Offset/limit page only the notes."""
    if "error" in score:
        return
    counted_empty440 = score.get("non_lyric_events_in_part") == 0
    if start is not None or end is not None:
        score.pop("non_lyric_events_in_part", None)
    _page402(score, notes, start, end)
    # Only visible note owners. Independent score events at the same tick do not qualify.
    attachments430=score.get("attachments") or {}
    if attachments430.get("direction_source")=="USlotVisuals.matches":
        score["directions"]=[
            dict(id=row["id"],project_tick=row["project_tick"],muted=row["muted"],
                 member_ordinal=member["member_ordinal"],map_ordinal=member["map_ordinal"],
                 name=member["name"])
            for row in attachments430.get("rows",()) if row.get("owner")=="score_event"
            for member in row.get("direction_matches",()) if member["state"]=="mapped"]
    if score.get("scope")=="part":
        owners440=[r for r in attachments430.get("rows",()) if r.get("owner")=="score_event"]
        if attachments430.get("source")!="ScAr_v1" or attachments430.get("direction_issue"):
            state440="unavailable" if attachments430 else "not_reported"
        elif owners440:
            complete440=all(
                row.get("attribute_types") and
                len(row["attribute_types"])==len(row.get("direction_matches",())) and
                all(hit.get("state")=="mapped" for hit in row["direction_matches"])
                for row in owners440)
            state440="complete" if complete440 else ("partial" if score.get("directions") else "unresolved")
        elif counted_empty440 or attachments430.get("direction_source")=="USlotVisuals.matches":
            state440="complete"
            score["directions"]=[]
        else:
            state440="not_reported"
        # An unresolved score symbol is not evidence of an empty direction list.
        if state440!="complete" and not score.get("directions"):
            score.pop("directions",None)
        score["directions_status"]=state440
    if attachments430.get("source")=="ScAr_v1":
        visible430={note["id"]:note for note in notes}
        for row in attachments430.get("rows",()):
            if row.get("owner")!="note" or row.get("carrier") not in ("CmArray","CmAttribCollection"):
                continue
            note=visible430.get(row["id"])
            if note is None:
                continue
            marks=[dict(member_ordinal=i,attribute_type=tag)
                   for i,tag in enumerate(row.get("attribute_types",()),1)
                   if tag in ("ScCoordAttrib","ScTextAttrib")]
            if marks:
                by_slot433={v["member_ordinal"]:v for v in row.get("articulations",())}
                for mark in marks:
                    hit=by_slot433.get(mark["member_ordinal"])
                    if hit is not None:
                        mark["articulation"]=dict(hit)
                        del mark["articulation"]["member_ordinal"]
                note["score_symbols"]=marks
    lyrics = score["lyrics"]
    if "rows" in lyrics:
        lyrics["rows"] = [r for r in lyrics["rows"] if
                          (start is None or r["project_tick"] >= start) and
                          (end is None or r["project_tick"] < end)]
        if len(lyrics["rows"]) != lyrics["returned_count"]:
            # Part-wide diagnostics are not ascribed to a smaller time selection.
            lyrics.pop("carrier_evidence", None)
            lyrics.pop("carrier_evidence_truncated", None)
        if (lyrics["source"] == _PARTIAL_SOURCE301
                and not any(r.get("unavailable_reason") for r in lyrics["rows"])):
            lyrics["source"] = LYRIC_SOURCE
        lyrics["returned_count"] = len(lyrics["rows"])
        lyrics["complete_text"] = all(r["truncated"] is False for r in lyrics["rows"])
        if grid is not None:
            from ..musical_notation import format_tick_position
            for r in lyrics["rows"]:
                r["position"] = format_tick_position(grid, r["project_tick"])["formatted"]
    offsets = score["strum"]
    if "rows" in offsets:
        page_ids = {r["id"]: r for r in notes}
        offsets["rows"] = [r for r in offsets["rows"] if r["id"] in page_ids]
        offsets["unreadable"] = [r for r in offsets["unreadable"] if r["event_id"] in page_ids]
        offsets.setdefault("settings_read_back", False)  # Offsets alone do not reveal panel settings.
        # Project ticks minus raw STSt / STLe only for tick-based content.
        # A note with expression can carry its own length domain.
        if offsets.get("time_source") == "stored_native_ticks":
            for row in offsets["rows"]:
                note = page_ids[row["id"]]
                if _num(note.get("project_start_tick")):
                    row["unstrummed_project_start_tick"] = note["project_start_tick"] - row["start_offset_tick"]
                if note.get("note_expression") is False and _num(note.get("duration_ticks")):
                    row["unstrummed_duration_ticks"] = note["duration_ticks"] - row["length_offset_tick"]
                    # STLe modifies the duration, not the project's note-off position.
                    # Do not fold an unconfirmed family or a different length domain into it.
                    if offsets.get("state") == "served":
                        delta = row["start_offset_tick"] + row["length_offset_tick"]
                        if _num(delta):
                            row["end_offset_tick"] = delta
                            offsets["end_offset_source"] = "STSt + STLe"
                            if _num(note.get("project_end_tick")):
                                base_end = note["project_end_tick"] - delta
                                if _num(base_end):
                                    row["unstrummed_project_end_tick"] = base_end
        offsets.pop("observed", None)
        if len(page_ids) == len(notes):
            _observed474(offsets, page_ids)
