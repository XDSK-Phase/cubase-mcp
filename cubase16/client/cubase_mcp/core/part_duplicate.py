"""One source observation, one mixed edit where supported, then an independent destination read."""
from __future__ import annotations

from collections import Counter, defaultdict
from dataclasses import dataclass, field, replace
from math import isfinite

from . import midi_caps, midi_fast, midi_part_events as events, midi_read_fast
from .control_insert import ControlPoint
from .host import Part, active_project, choose_part, current_midi_parts
from .mailbox import BridgeError
from .midi_lane_edits import ChannelPressurePoint, PitchBendPoint, PolyPressurePoint, ProgramChangePoint
from .midi_lanes import _midi_normalized
from .midi_values import read_event_payload
from .music import Note, ProjectTick, Tick
from .recovery import exact_tick
from .timeline import read_part_timeline


@dataclass
class Music:
    start: Tick
    end: Tick
    # pitch/number, velocity/value, one-based channel, absolute tick, and length for notes.
    notes: list[tuple[int, int, int, Tick, Tick]]
    controls: list[tuple[int, int, int, Tick]]

    # (family, poly key or -1), integer value, one-based channel, absolute tick.
    lanes: list[tuple[tuple[str, int], int, int, Tick]] = field(default_factory=list)
    # Matching by row index across *different* Parts would be wrong. Join by payload before editing a mute.
    note_meta: list[tuple[str, int | None, bool]] = field(default_factory=list)
    missing: Counter = field(default_factory=Counter)
    unverified: Counter = field(default_factory=Counter)
    # Key by input row (CC and family rows are emitted separately). Never map
    # from event iteration order on the destination, which Cubase can sort.
    curves: dict = field(default_factory=dict)

    # Linear sources carry the measured seconds of every absolute edge.
    # This map is absent on the ordinary tick-domain path.
    linear_edges: dict[Tick, float] = field(default_factory=dict)
    # Max difference between requested offsets and the time Cubase mapped
    # to the destination. This is informational, not a readback tolerance.
    clock_delta_seconds: float = 0.0

    def at(self, tick: Tick, *, session=None, project=None) -> Music:
        if self.linear_edges:
            return _linear_at(self,tick,session,project)
        # Preserve the event's offset from the visible left edge, even for a slipped source.
        def move(t):
            return tick + (t - self.start)
        return replace(self, start=tick, end=move(self.end),
                       notes=[(p, v, ch, move(t), length) for p, v, ch, t, length in self.notes],
                       controls=[(c, v, ch, move(t)) for c, v, ch, t in self.controls],
                       lanes=[(k, v, ch, move(t)) for k, v, ch, t in self.lanes])

    def issues(self):
        return {k: dict(c) for k, c in (("events_not_copied", self.missing), ("events_unverified", self.unverified)) if c}

    def validate_source(self):
        """R11 midi-tick-core.hpp:241 rejects a negative local insert. Test BEFORE translation/creation."""
        for kind, entries in (("note", self.notes), ("cc", self.controls), ("lane", self.lanes)):
            for r in entries:
                if r[3] < self.start:
                    return {"error": "stored_tick_before_part_origin: the event precedes the visible Part start. "
                                     "This copy path cannot carry the hidden left edge. No Part created.",
                            "event_kind": r[0][0] if kind == "lane" else kind, "source_tick": r[3],
                            "source_part_start": self.start}
        if self.missing and not (self.notes or self.controls or self.lanes):
            return {"error": "No requested event can be represented by the destination writer. No Part created."}
        return None

    def validate_wire(self):
        # Reuse the real insert schemas. No upper clip at the right Part edge.
        for p, v, ch, t, length in self.notes:
            Note(pitch=p, velocity=v, channel=ch, start=ProjectTick(project_tick=t), duration_ticks=length)
        for c, v, ch, t in self.controls:
            ControlPoint(controller=c, value=v, channel=ch, position=ProjectTick(project_tick=t))
        for r in self.lanes:
            _lane_input(*r)
        if self.linear_edges:
            for row in _seconds_rows(self):
                row.wire()


def _lane_input(kind, value, channel, tick):
    name, key = kind
    pos = ProjectTick(project_tick=tick)
    if name == "program":
        return ProgramChangePoint(kind="program_change", channel=channel, position=pos, program_number=value)
    if name == "pressure":
        return ChannelPressurePoint(kind="channel_pressure", channel=channel, position=pos, pressure=value)
    if name == "pitch_bend":
        return PitchBendPoint(kind=name, channel=channel, position=pos, value=value)
    return PolyPressurePoint(kind="poly_pressure", channel=channel, position=pos, note_number=key, pressure=value)


def _lane(result, kind, data1, normalized, channel0, tick):
    if kind not in ("program", "pressure", "pitch_bend", "poly_pressure"):
        result.missing[kind] += 1
        return
    if kind == "program":
        value = data1
    else:
        n = _coordinate(normalized)
        top = 16383 if kind == "pitch_bend" else 127
        # Invert R11 midi-tick-core.hpp:151-152. Upper and lower halves use different denominators.
        value = (round(n * 16384 if n <= .5 else (n - .5) * 16382 + 8192)
                 if kind == "pitch_bend" else midi_read_fast.decode7(n))
        if not 0 <= value <= top or _midi_normalized(value, top) != n:
            result.missing[kind + "_noncanonical_value"] += 1
            return
        result.unverified[kind + "_curve_shape"] += 1
    result.lanes.append(((kind, data1 if kind == "poly_pressure" else -1), value, channel0 + 1, _coordinate(tick)))


def _clear_shape_gap(music,kind):
    key=kind+"_curve_shape"
    music.unverified[key]-=1
    if not music.unverified[key]:
        del music.unverified[key]


def _copy_shapes(session,target,music,mixed,checkpoint):
    from . import midi_program
    order=mixed.get("input_order_event_ids") if mixed else None
    if (not order or len(order)!=len(music.notes)+len(music.controls)+len(music.lanes)
            or not midi_program.supports(target) or not mixed.get("lane_revision")):
        return {"status":"unavailable","reason":"No verified mapping from insertion rows to attached events."}
    # A fresh destination read avoids issuing no-op curve commands and proves that
    # a hand edit has not intervened since the insertion.
    data=midi_program.fresh(session,target,sorted({v[0] for v in music.curves.values()}),scope=False)
    if midi_program.guard(data,target)!=mixed["lane_revision"]:
        raise BridgeError("Destination MIDI lanes changed after insert. No curve commands sent.")
    live={r["event_id"]:r for r in data["rows"]}
    rows=[]
    for (group,i),(kind,curve,xyw) in music.curves.items():
        eid=order[len(music.notes)+(len(music.controls) if group=="lane" else 0)+i]
        r=live.get(eid)
        if not r or r["kind"]!=kind:
            raise BridgeError("The destination controller identity changed after insertion.")
        if r.get("curve")!=curve or (curve=="bezier" and r.get("bezier_xyw")!=xyw):
            rows.append(events.Row("curve",event_id=eid,family=kind,curve=curve,xyw=xyw))
    return midi_program.submit(session,target,rows,checkpoint,data)


def _coordinate(value) -> Tick:
    if type(value) not in (int, float) or not isfinite(value):
        raise BridgeError("Cubase could not verify a MIDI event's position or duration. No event was skipped.")
    return value


def _edges(data, *, include_sysex=False):
    bounds = data.get("bounds") or {}
    result = {}
    def add(tick, seconds):
        t, s = _coordinate(tick), _coordinate(seconds)
        if result.setdefault(t, s) != s and abs(result[t]-s)>1e-9:
            raise BridgeError("Conflicting seconds for one MIDI endpoint.")
    for k in ("start", "end"):
        item = bounds.get(k) or {}
        add(item.get("tick"), item.get("seconds"))
    for row in data["rows"]:
        if (row["kind"] not in ("note", "cc", "pressure", "poly_pressure", "program", "pitch_bend")
                and not (include_sysex and row["kind"] == "sysex")):
            continue
        add(row["tick"], row["seconds"])
        if row["kind"] == "note":
            add(row["tick"] + _coordinate(row["length_tick"]), row["seconds"] + _coordinate(row["length_seconds"]))
    return result


def _linear_at(music, tick, session, project):
    from .project_time import map_project_ticks, map_automation_seconds
    if (session is None or not midi_caps.engine52(project)
            or (music.lanes and not midi_caps.engine53(project))):
        raise BridgeError("A linear Part copy requires the verified project clock and mixed MIDI editor.")
    start, = map_project_ticks(session, project, (tick,))
    # Preserve offsets from the *visible* source boundary, not the content origin.
    seconds = {t: start + (s - music.linear_edges[music.start]) for t,s in music.linear_edges.items()}
    if any(not isfinite(s) or s<0 for s in seconds.values()):
        raise BridgeError("An event has no representable destination in project seconds.")
    # The same active-project coordinate protocol as automation, no curve writes.
    mapped = map_automation_seconds(session, project, list(seconds.values()))
    # The inverse is a projection. E.g. at 90 BPM a 4 s offset maps back
    # to 4.000000119 s. The host has already certified the inverse tick
    # and its forward value in map_automation_seconds. Use those very
    # endpoints for both the write and the independent readback, never
    # prefer exact float equality with the *requested* time over Cubase.
    if any(s not in mapped for s in seconds.values()):
        raise BridgeError("Cubase did not confirm both edges of the linear copy. No Part created.")
    ordered = [mapped[s] for s in sorted(set(seconds.values()))]
    if (any(not isfinite(t) or not isfinite(s) or t < 0 or s < 0 for t,s in ordered)
            or any(t >= u or s >= v for (t,s),(u,v) in zip(ordered,ordered[1:]))):
        raise BridgeError("Cubase combined or reordered MIDI endpoints. No Part created.")
    # Normal inverse projection noise costs no extra call. For a larger residual,
    # ask the same project to bracket it rather than imposing a time or BPM limit.
    check = sorted({s for s in seconds.values() if abs(mapped[s][1] - s) > 1e-6})
    if check:
        neighbors = [(max(0, mapped[s][0]-1), mapped[s][0], mapped[s][0]+1) for s in check]
        projections = map_project_ticks(session, project, [t for triple in neighbors for t in triple])
        for i, requested in enumerate(check):
            left, observed, right = projections[3*i:3*i+3]
            if (observed != mapped[requested][1] or not left <= requested < right
                    or abs(requested-observed) > min(abs(requested-left), abs(requested-right))):
                raise BridgeError("The current project clock did not confirm the nearest MIDI time. No Part created.")
    at = {t:mapped[s][0] for t,s in seconds.items()}
    delta = max(abs(mapped[s][1]-s) for s in seconds.values())
    seconds = {t:mapped[s][1] for t,s in seconds.items()}
    if not exact_tick(at[music.start],tick) or at[music.end]<=tick:
        raise BridgeError("The project timeline changed while planning this copy. No Part created.")
    at[music.start]=tick
    edges = sorted(at)
    if (any(at[x] >= at[y] for x,y in zip(edges, edges[1:]))
            or any(at[t+d] <= at[t] for _,_,_,t,d in music.notes)):
        raise BridgeError("The projected Part start collapsed or reversed an event. No Part created.")
    out=replace(music, start=tick, end=at[music.end], clock_delta_seconds=delta, linear_edges={at[t]:s for t,s in seconds.items()},
                notes=[(p,v,ch,at[t],at[t+d]-at[t]) for p,v,ch,t,d in music.notes],
                controls=[(c,v,ch,at[t]) for c,v,ch,t in music.controls],
                lanes=[(k,v,ch,at[t]) for k,v,ch,t in music.lanes])
    if len(out.linear_edges)!=len(seconds):
        raise BridgeError("Cubase combined distinct MIDI endpoints while translating this Part. No Part created.")
    # Preserve the actual projected end if start + (end - start) incurred an ulp.
    for (_,_,_,t,d), (_,_,_,u,l) in zip(music.notes,out.notes,strict=True):
        out.linear_edges[u+l]=seconds[t+d]
    return out


def _seconds_rows(music):
    sec=music.linear_edges
    def position(t):
        return f"s:{sec[t]:.17g}"
    for i, (p,v,ch,t,length) in enumerate(music.notes):
        yield events.Row("ins_note",position=position(t),length=f"s:{sec[t+length]-sec[t]:.17g}",
                         a=p,b=v,channel0=ch-1,release=music.note_meta[i][1] if music.note_meta and music.note_meta[i][1]!=64 else None)
    for c,v,ch,t in music.controls:
        yield events.Row("ins_cc",position=position(t),a=c,b=v,channel0=ch-1)
    for (kind,key),v,ch,t in music.lanes:
        poly=kind=="poly_pressure"
        yield events.Row("ins_"+kind,position=position(t),a=key if poly else v,b=v if poly else None,channel0=ch-1)


def _check_seconds(music, observed):
    # A separate destination read. Existing _matches checks multiplicity and
    # payload, this also catches an intervening tempo change at any endpoint.
    def edges(value):
        yield value.linear_edges[value.start]
        yield value.linear_edges[value.end]
        for group in (value.notes,value.controls,value.lanes):
            for row in sorted(group):
                yield value.linear_edges[row[3]]
                if len(row)==5:
                    yield value.linear_edges[row[3]+row[4]]
    if not observed.linear_edges or any(abs(x-y)>1e-8 for x,y in zip(edges(music),edges(observed),strict=True)):
        raise BridgeError("The copied Part's absolute seconds changed. Read the destination before editing it again.")


def _destination_stamp(session, target, music):
    read = midi_read_fast.read_part(session,target,None,cohort=True)
    if not read or read["rows"] or not read.get("lane_revision"):
        raise BridgeError("The new Part is no longer verified empty. No events added.")
    shared=read.get("shared_copy") or {}
    if shared.get("scanned") is not True or shared.get("is_shared") is not False or shared.get("cohort_part_ids")!=[target.ref]:
        raise BridgeError("Cannot verify a unique destination. No events added.")
    bounds=read.get("bounds") or {}
    for key,tick in (("start",music.start),("end",music.end)):
        actual=bounds.get(key) or {}
        if not exact_tick(actual.get("tick"),tick) or abs(_coordinate(actual.get("seconds"))-music.linear_edges[tick])>1e-8:
            raise BridgeError("The new Part's bounds have changed. No events added.")
    if bounds.get("start_equals_origin") is not True:
        raise BridgeError("The new Part was slipped. No events added.")
    return read["lane_revision"]


def read_music(session, part: Part, include_controls: bool, *, verify_seconds=False) -> Music:
    """Capture notes and controllers before creating anything. The content origin can differ from Part start."""
    if getattr(session, "part_content16", False):
        from .host16_part_fill import read_music as read16
        return read16(session, part, include_controls, verify_seconds=verify_seconds)
    # Explicit sysex filters can be refused by a bridge that still lists SysEx in a full census.
    kinds = None if include_controls else ["note"]
    read = midi_read_fast.read_part(session, part, kinds, seconds=verify_seconds)
    if read and (read.get("parent_time_kind")==1 or read.get("child_time_kind")==1):
        parent, child = read.get("parent_time_kind"), read.get("child_time_kind")
        if parent not in (0,1) or child not in (0,1):
            raise BridgeError(f"Unverified Part time base (parent={parent}, child={child}). "
                              "The linear copy cannot identify all endpoints.")
        if parent!=child:
            raise BridgeError(f"Mixed Part time domains (parent={parent}, child={child}) "
                              "have no verified translation policy.")
        if not verify_seconds:
            # Ordinary musical Parts retain the single, seconds-free read.
            current = midi_read_fast.read_part(session, part, kinds, seconds=True)
            if not current or current.get("parent_time_kind")!=1 or current.get("child_time_kind")!=1:
                raise BridgeError("The source time base changed during copy planning. No Part created.")
            read, verify_seconds = current, True
    bounds = midi_read_fast._base(part, read).get("part_bounds") if read else None
    if verify_seconds and not bounds:
        raise BridgeError("Missing native time bounds for the linear copy.")
    if bounds:
        result = Music(bounds["project_start_tick"], bounds["project_end_tick"], [], [])
        if verify_seconds:
            result.linear_edges=_edges(read)
        for row in read["rows"]:
            kind = row["kind"]
            if kind != "note" and not include_controls:
                continue
            if row.get("muted") and kind != "note":
                result.missing[kind + "_mute"] += 1
            if kind not in ("note", "cc"):
                before=len(result.lanes)
                _lane(result, kind, row["data1"], row["data2_normalized"], row["channel"], row["tick"])
                if kind!="program" and len(result.lanes)>before and row.get("curve"):
                    result.curves["lane",before]=(kind,row["curve"],row.get("bezier_xyw"))
                    _clear_shape_gap(result,kind)
                continue
            fields = (row["data1"], midi_read_fast.decode7(row["data2_normalized"]),
                      row["channel"] + 1, _coordinate(row["tick"]))
            if kind == "note":
                result.notes.append((*fields, _coordinate(row["length_tick"])))
                release = row.get("release_byte")
                if type(release) is not int or not 0 <= release <= 127:
                    result.unverified["release_velocity"] += 1
                    release = None
                result.note_meta.append((row["event_id"], release, bool(row.get("muted"))))
                if row.get("note_expression"):
                    result.missing["note_expression"] += 1
            else:
                result.controls.append(fields)
                if row.get("curve"):
                    result.curves["cc",len(result.controls)-1]=(kind,row["curve"],row.get("bezier_xyw"))
                else:
                    result.unverified["cc_curve_shape"] += 1
        return result

    # Older bridges supply both event types in the same family snapshot.
    reply = read_event_payload(session, part)
    timeline = read_part_timeline(session.call, part.project, part, reply)
    if timeline is None:
        raise BridgeError("Could not read exact musical bounds of the MIDI Part.")
    result = Music(timeline.project_start_tick, timeline.project_end_tick, [], [])
    for row in reply["payload"]["events"]:
        if row.get("kind") != 1 and not include_controls:
            continue
        if row.get("kind") not in (1, 2):
            kind = {3: "program", 4: "pressure", 5: "pitch_bend", 6: "poly_pressure", 7: "sysex"}.get(row.get("kind"), "other")
            if kind in ("sysex", "other") or row.get("channel_zero_based") is None or (
                    kind != "program" and row.get("typed_normalized") is None):
                result.missing[kind] += 1
                continue
            _lane(result, kind, row.get("typed_word"), row.get("typed_normalized"), row["channel_zero_based"],
                  _coordinate(timeline.content_origin_tick) + _coordinate(row.get("stored_start_native")))
            continue
        tick = _coordinate(timeline.content_origin_tick) + _coordinate(row.get("stored_start_native"))
        ch = row["channel_zero_based"] + 1
        if row["kind"] == 1:
            result.unverified["note_release_mute_expression"] += 1
            result.notes.append((row["note_pitch"], row["note_velocity_projection"], ch, tick,
                                 _coordinate(row.get("stored_length_native"))))
        else:
            if (row.get("CC_shape") or {}).get("kind") in (1, 2):
                result.missing["cc_curve_shape"] += 1
            else:
                result.unverified["cc_curve_shape"] += 1
            result.controls.append((row["CC_number"], row["CC_value_integer_projection"], ch, tick))
    if (reply.get("note_count") != len(result.notes)
            or (include_controls and reply.get("cc_count") != len(result.controls))):
        raise BridgeError("Cubase did not return all notes and controllers for this MIDI Part.")
    return result


def _mixed(session, target: Part, music: Music, checkpoint, *, proof=None) -> dict | None:
    if getattr(session, "part_content16", False):
        from .host16_part_fill import mixed
        return mixed(session, target, music, checkpoint, proof=proof)
    if music.linear_edges:
        stamp=_destination_stamp(session,target,music)
        rows=list(_seconds_rows(music))
        if not rows:
            return None
        return events.edit_part_events(session,target,rows,checkpoint,lane_revision=stamp,chain_inserts=True)
    if (not events.available(target.project) or not (music.notes or music.controls or music.lanes)
            or (music.lanes and not midi_caps.engine53(target.project))):
        return None
    rows = []
    for i, (pitch, velocity, channel, tick, length) in enumerate(music.notes):
        if midi_fast._tick(tick) is None or midi_fast._tick(length) is None:
            return None  # preserve fractional note timing via the existing exact-seconds writer
        rows.append(events.Row("ins_note", position=f"t:{int(tick)}", length=events.tick_length(length),
                               a=pitch, b=velocity, channel0=channel - 1,
                               release=music.note_meta[i][1] if music.note_meta and music.note_meta[i][1] != 64 else None))
    roundtrips = {}
    ticks = [c[3] for group in (music.controls, music.lanes) for c in group]
    positions = midi_fast.control_positions(session, target, ticks, roundtrips=roundtrips)
    if positions is None:
        return None
    rows.extend(events.Row("ins_cc", position=positions[t], a=cc, b=value, channel0=ch - 1)
                for cc, value, ch, t in music.controls)
    for (kind, key), value, ch, tick in music.lanes:
        rows.append(events.Row("ins_" + kind, position=positions[tick], channel0=ch - 1,
                               a=key if kind == "poly_pressure" else value,
                               b=value if kind == "poly_pressure" else None))
    return {**events.edit_part_events(session, target, rows, checkpoint), "cc_roundtrips": roundtrips}


def _failed(result: dict, stage: str, receipt: dict) -> dict:
    # A Part may already exist even when the edit itself was refused or rolled back.
    keys = ("request_id", "failed_batch_outcome", "pending_batch", "result_unknown", "receipt_id",
            "pending_receipt", "receipt_pending", "do_not_replay", "requests", "submitted", "session_changed")
    outcome = receipt.get("failed_batch_outcome") or receipt.get("outcome")
    return {**result, **{k: receipt[k] for k in keys if k in receipt},
            "status": "incomplete", "failed_stage": stage, "stage_status": receipt.get("status"),
            "events_verified": False, "automatic_retry_allowed": False,
            "error": receipt.get("error") or f"Cubase did not confirm all requested {stage}.",
            **({"stage_outcome": outcome} if outcome else {}),
            **({"result_unknown": True} if outcome == "unknown" else {})}


def _matches(actual: list, planned: list) -> bool:
    # Keep multiplicity, including coincident pedal events. Bridge ordering can change during insertion.
    return len(actual) == len(planned) and all(
        a[:3] == b[:3] and all(exact_tick(x, y) for x, y in zip(a[3:], b[3:]))
        for a, b in zip(sorted(actual), sorted(planned)))


def _notes_with_meta(music: Music, mute: bool):
    for note, (_, release, muted) in zip(music.notes, music.note_meta, strict=True):
        # Include the release and optional mute in the exact identity, even for coincident duplicates.
        yield ((note[0], release if release is not None else -1, muted if mute else False), *note[1:])


def _mute_ids(planned: Music, observed: Music, new_ids: set[str]) -> list[str] | None:
    available = defaultdict(list)
    for note, (ident, release, muted) in zip(observed.notes, observed.note_meta, strict=True):
        if ident not in new_ids or muted:
            return None
        available[note, release].append(ident)
    ids = []
    for note, (_, release, mute) in zip(planned.notes, planned.note_meta, strict=True):
        if not available[note, release]:
            return None
        ident = available[note, release].pop()
        if mute:
            ids.append(ident)
    return ids


def populate(studio, created: dict, receipt: dict, music: Music, include_controls: bool, checkpoint) -> dict:
    part_id = created.get("part_id") or (created.get("part") or {}).get("id")
    result = dict(receipt, new_part_id=part_id, notes_copied=0, controls_copied=0,
                  notes_requested=len(music.notes), controls_requested=len(music.controls),
                  lane_events_requested=len(music.lanes), lane_events_copied=0, **music.issues())
    if any(k.endswith("_curve_shape") for k in music.unverified):
        result["curve_note"] = "Some source curves lack explicit verified interpolation. See events_unverified."
    if created.get("status") != "applied" or not isinstance(part_id, str):
        return _failed(result, "part_create", created)
    stage = "destination"
    try:
        with studio.mailbox.session() as session:
            _, parts = current_midi_parts(session)
            target = choose_part(session, parts, part_id)
            if f"{target.project.id}.{target.node['parent_event_ref']}" != receipt["target_track_id"]:
                raise BridgeError("The new MIDI Part is no longer on its target track.")
            stage = "mixed_edit"
            if getattr(session, "part_content16", False):
                mixed = _mixed(session, target, music, checkpoint, proof=(created, receipt))
            else:
                mixed = _mixed(session, target, music, checkpoint)
        roundtrips = {}
        new_ids = set()
        if mixed is not None:
            roundtrips = mixed.get("cc_roundtrips", {})
            new_ids.update(mixed["new_event_ids"])
            n = len(mixed["new_event_ids"])
            result.update(notes_copied=min(n, len(music.notes)),
                          controls_copied=min(len(music.controls), max(0, n - len(music.notes))),
                          lane_events_copied=max(0, n - len(music.notes) - len(music.controls)))
            if hasattr(music, "insert_flags"):
                for field16 in ("curve_edit", "curve_readback_only", "curve_request_id", "curve_request_not_submitted",
                                "modal_windows"):
                    if field16 in mixed:
                        result[field16] = mixed[field16]
                if mixed.get("failed_stage") == "controller_curves":
                    return _failed(result, "controller_curves", mixed)
            if mixed["status"] != "applied" or n != len(music.notes) + len(music.controls) + len(music.lanes):
                return _failed(result, stage, mixed)
        else:
            if music.notes:
                stage = "notes"
                notes = [Note(pitch=p, velocity=v, channel=ch, start=ProjectTick(project_tick=t),
                              duration_ticks=length) for p, v, ch, t, length in music.notes]
                added = studio.core.add_midi_notes(notes, part_id, checkpoint)
                result["notes_copied"] = len(added.get("added") or [])
                new_ids.update(str(p["id"]).rsplit(".", 1)[-1] for p in added.get("added", []) if p.get("id"))
                if added.get("status") != "applied" or result["notes_copied"] != len(notes):
                    return _failed(result, stage, added)
            if music.controls:
                stage = "controls"
                points = [ControlPoint(controller=c, value=v, channel=ch, position=ProjectTick(project_tick=t))
                          for c, v, ch, t in music.controls]
                added = studio.core.add_midi_controls(points, part_id, checkpoint)
                result["controls_copied"] = len(added.get("added") or [])
                if added.get("status") != "applied" or result["controls_copied"] != len(points):
                    return _failed(result, stage, added)
                roundtrips = {p["requested_project_tick"]: p["mapped_project_tick"] for p in added["added"]
                              if "mapped_project_tick" in p and "requested_project_tick" in p}
            if music.lanes:
                stage = "lane_events"
                added = studio.core.add_midi_lane_points([_lane_input(*r) for r in music.lanes], part_id, checkpoint)
                result["lane_events_copied"] = len(added.get("added") or [])
                if added.get("status") != "applied" or result["lane_events_copied"] != len(music.lanes):
                    return _failed(result, stage, added)
        if music.curves and not hasattr(music, "insert_flags"):
            stage="controller_curves"
            with studio.mailbox.session() as session:
                if active_project(session).id!=target.project.id:
                    raise BridgeError("Project changed before applying destination MIDI curves.")
                shapes=_copy_shapes(session,target,music,mixed,checkpoint)
            result["curve_edit"]=shapes
            if shapes["status"]=="unavailable":
                result.setdefault("events_unverified",{})["controller_curve_identity"]=len(music.curves)
            elif shapes["status"] not in ("applied","no_change"):
                result.setdefault("events_not_copied",{})["controller_curves"]=len(music.curves)
                return _failed(result,stage,shapes)
            else:
                result["curves_verified"]=len(music.curves)
        stage = "readback"
        with studio.mailbox.session() as session:
            if active_project(session).id != target.project.id:
                raise BridgeError("The active project changed before reading the copied Part.")
            observed = (read_music(session, target, include_controls, verify_seconds=True)
                        if music.linear_edges else read_music(session, target, include_controls))
        if hasattr(music, "insert_flags"):
            result["destination_counts_read"] = True
        result.update(notes_copied=len(observed.notes), controls_copied=len(observed.controls),
                      lane_events_copied=len(observed.lanes))
        mapped = [(c, v, ch, roundtrips.get(t, t)) for c, v, ch, t in music.controls]
        lanes = [(k, v, ch, roundtrips.get(t, t)) for k, v, ch, t in music.lanes]
        if hasattr(music, "insert_flags"):
            from .host16_part_events import copied_flags_match, compare_destination
            if problem := compare_destination(result, music, observed, mixed):
                return _failed(result, stage, {"error": problem, "do_not_replay": True})
            if not copied_flags_match(music, observed, roundtrips):
                return _failed(result, stage, {"error": "The independent MIDI read differs in event identity, time, mute or release. "
                                             "Check the new Part, without repeating the copy.", "do_not_replay": True})
        if not (_matches(observed.notes, music.notes) and _matches(observed.controls, mapped)
                and _matches(observed.lanes, lanes) and exact_tick(observed.start, music.start)
                and exact_tick(observed.end, music.end)):
            return _failed(result, stage, {"error": "The destination Part differs in bounds, count, value, channel or timing. "
                                                   "Read the destination Part before editing it again."})
        if music.linear_edges:
            _check_seconds(music,observed)
            result.update(copy_time_basis="source_offsets_in_seconds", absolute_seconds_verified=True,
                          max_clock_projection_delta_seconds=music.clock_delta_seconds)
        if unexpected := observed.missing - music.missing:
            return _failed({**result, "unexpected_destination_content": dict(unexpected)}, stage,
                           {"error": "The destination has extra unsupported content or flags. No further edit attempted."})
        if music.note_meta:
            mute_count = sum(m for _, _, m in music.note_meta)
            if not observed.note_meta:
                result.setdefault("events_unverified", {})["note_release_mute"] = len(music.notes)
            elif not _matches(list(_notes_with_meta(observed, False)), list(_notes_with_meta(music, False))):
                result.setdefault("events_not_copied", {})["release_velocity"] = "readback_mismatch"
                if mute_count:
                    result["events_not_copied"]["note_mute"] = mute_count
            elif mute_count:
                ids = _mute_ids(music, observed, new_ids)
                if not ids or not target.project.supports("edit_midi_part_content"):
                    result.setdefault("events_not_copied", {})["note_mute"] = mute_count
                else:
                    from ..adapters.midi_note_edit import set_note_mutes
                    stage = "note_mute"
                    with studio.mailbox.session() as session:
                        if active_project(session).id != target.project.id:
                            raise BridgeError("The active project changed before muting copied notes.")
                        changed = set_note_mutes(session, target, ids, "mute", checkpoint)
                        if changed.get("status") not in ("applied", "no_change"):
                            return _failed(result, stage, changed)
                        checked = read_music(session, target, False)
                        if not checked.note_meta or not _matches(list(_notes_with_meta(checked, True)),
                                                                 list(_notes_with_meta(music, True))):
                            return _failed(result, stage, {"error": "Copied note mute flags differ on readback."})
                    result["notes_muted"] = mute_count
            elif any(m for _, _, m in observed.note_meta):
                return _failed(result, stage, {"error": "The destination contains an unexpected muted note."})
        if music.lanes:
            result["lane_counts"] = dict(Counter(kind for (kind, _), _, _, _ in observed.lanes))
            if any(t in roundtrips for _, _, _, t in music.lanes):
                result["lane_tick_adjustments"] = [{"kind": k[0], "requested_project_tick": t,
                                                    "mapped_project_tick": roundtrips[t]}
                                                   for k, _, _, t in music.lanes if t in roundtrips]
        if music.controls:
            if roundtrips:
                result["control_tick_adjustments"] = [
                    {"controller": c, "value": v, "channel": ch, "requested_project_tick": t,
                     "mapped_project_tick": roundtrips[t], "project_tick": actual[3], "tick_delta": actual[3] - t}
                    for (c, v, ch, t), actual in zip(sorted(music.controls), sorted(observed.controls))
                    if t in roundtrips]
                result["control_mapping_source"] = (mixed or {}).get("cc_mapping_source", "inspect_midi_native_coordinates.returned_native_absolute")
            deviation = max(abs(a[3] - b[3]) for a, b in zip(sorted(observed.controls), sorted(music.controls)))
            if deviation:
                result["max_control_tick_error"] = deviation
        result["event_values_and_times_verified"] = True
        if result.get("events_not_copied"):
            return _failed(result, "coverage", {"error": "The new Part exists but some content was not transferred. "
                                                       "See events_not_copied. Do not duplicate it again."})
        return {**result, "status": "applied", "events_verified": not result.get("events_unverified")}
    except (BridgeError, ValueError, OSError) as exc:
        detail = {"error": str(exc), "outcome": getattr(exc, "outcome", "unknown" if isinstance(exc, OSError) else None)}
        if getattr(exc, "request_id", None) is not None:
            detail["request_id"] = str(exc.request_id)
        if getattr(exc, "pending_batch", None) is not None:
            detail["pending_batch"] = exc.pending_batch
        return _failed(result, stage, detail)
