"""Publish an SMF 1 from the bridge's project-timed Type 0 Parts. No track state is changed."""
from pathlib import Path
from tempfile import TemporaryDirectory
from . import part_ops, smf_exchange_ops as smf
from .tempo_ops import read_grid_and_tempo
from ..core.host import HEX_HANDLE, midi_parts, project_reads, track_rows_wire


def _checked_parts(rows, project, requested, by_id):
    """Use just the supplied directory frame. A gap on another track is not a gap here."""
    def path(row):
        key = row.get("event_path")
        if isinstance(key, list) and key and all(type(i) is int and i >= 0 for i in key):
            return tuple(key)

    selected = {n["event_ref"]: n for n in requested}
    by_path = {key: ref for ref, n in selected.items() if (key := path(n))}

    def incomplete(ref, reason):
        raise ValueError(f"Cannot export {project.id}.{ref}: {reason}. No combined file published.")

    for gap in rows.get("children_unavailable") or ():
        if isinstance(gap, dict):
            ref = gap.get("event_ref")
            if ref not in selected:
                ref = by_path.get(path(gap))
            if ref in selected:
                incomplete(ref, "the selected track's children were not listed")

    # midi_parts omits rows without a usable ID or path. That is useful for
    # picking a single Part but would silently turn a partial export into success.
    candidates, seen, places = [], set(), set()
    for n in rows["tree"]:
        identity = n.get("typed_content_identity")
        if not isinstance(identity, dict):
            identity = {}
        if (identity.get("kind") != "midi_part" and n.get("native_class_family") != "midi_part"
                and n.get("native_concrete_class") != "MMidiPartEvent"):
            continue
        owner = n.get("parent_event_ref")
        key = path(n)
        if owner not in selected:
            # Attribute a missing owner only to report an omission, never to export it.
            witness = identity.get("parent_event_ref")
            if witness not in selected and key and f"{project.id}.{owner}" not in by_id:
                witness = by_path.get(key[:-1])
            if witness in selected:
                incomplete(witness, "a MIDI Part's owner is missing or conflicting")
            continue
        ref = n.get("event_ref")
        if (not key or identity.get("kind") != "midi_part" or not isinstance(ref, str)
                or not HEX_HANDLE.fullmatch(ref) or identity.get("generic_event_id", ref) != ref
                or identity.get("parent_event_ref", owner) != owner):
            incomplete(owner, "a MIDI Part has incomplete or conflicting identity or path")
        if ref in seen or (owner, key) in places:
            incomplete(owner, "the directory repeated a MIDI Part ID or path")
        seen.add(ref)
        places.add((owner, key))
        candidates.append(n)
    return midi_parts({"tree":candidates}, project)


def _group(owner, project, rows, names):
    if not names:
        raise ValueError("export_tracks expects tracks=[track name or ID, ...].")
    by_id = {project.id + "." + n["event_ref"]: n for n in rows["tree"]
             if n.get("formal_track_compatible") is True and n.get("event_ref")}
    targets = [(name, owner._resolve_track_id(project, rows, name)) for name in names]
    parts = {}
    for p in _checked_parts(rows, project, (by_id[tid] for _, tid in targets), by_id):
        parts.setdefault(p.node["parent_event_ref"], []).append(p)
    groups = []
    for name, tid in targets:
        node = by_id[tid]
        items = parts.get(node["event_ref"], [])
        if not items and not (node.get("native_class_family") or "").startswith(
                ("native_midi_track_event", "native_instrument_track_event",
                 "native_sampler_track_event", "native_drum_track_event")):
            raise ValueError(f"{name!r} has no MIDI Parts and was not identified as a MIDI destination.")
        groups.append((tid,node.get("name") or tid,items))
    if len(groups) > 65534:
        raise ValueError("A Type 1 file can hold 65534 tracks plus the conductor.")
    return groups


def _tempos(tempo, meta, events):
    # SMF has step tempos only. Split a curved span on the existing Cubase time
    # map until the midpoint is within 0.25ms or the span is one MIDI tick.
    anchors = sorted({0, *(max(0, round(n.tick)) for n in tempo.nodes)})
    result = {}
    splits = 0

    def span(a, b, start, end):
        nonlocal splits
        mid = (a + b) // 2
        if a < mid < b:
            actual = tempo.tick_to_seconds(mid)
            linear = start + (end - start) * (mid - a) / (b - a)
            if abs(actual - linear) > .00025:
                splits += 1
                span(a, mid, start, actual)
                span(mid, b, actual, end)
                return
        result[a] = round((end - start) * 1e6 * tempo.ppq / (b - a))

    for a, b in zip(anchors, anchors[1:]):
        span(a, b, tempo.tick_to_seconds(a), tempo.tick_to_seconds(b))
    result[anchors[-1]] = round(tempo.nodes[-1].spb * 1e6)
    for tick, value in result.items():
        if not 1 <= value <= 0xffffff:
            raise ValueError("The project's tempo does not fit the SMF 24-bit microsecond field.")
        events.append((tick, meta("set_tempo", tempo=value)))
    return dict(tempo_events=len(result), tempo_subdivisions=splits,
                tempo_encoding="integer SMF ticks, piecewise constant tempo, microseconds per quarter")


def _conductor(mido, grid, tempo):
    events = []
    info = dict(tempo_events=0, meter_events=0, unavailable=[])
    if grid:
        for m in grid.meters:
            events.append((m.native_tick, mido.MetaMessage("time_signature", numerator=m.beats, denominator=m.beat_unit)))
        info["meter_events"] = len(grid.meters)
    else:
        info["unavailable"].append("time_signature")
    if tempo and tempo.nodes:
        info.update(_tempos(tempo, mido.MetaMessage, events))
    else:
        info["unavailable"].append("tempo")
    conductor, previous = mido.MidiTrack(), 0
    for tick, msg in sorted(events, key=lambda e:e[0]):
        conductor.append(msg.copy(time=tick-previous))
        previous = tick
    conductor.append(mido.MetaMessage("end_of_track"))
    return conductor, info


def _read_part(path):
    unit, _ = smf._read_smf(path)
    if unit.type != 0 or unit.ticks_per_beat != 480:
        raise ValueError("Native Part did not return Type 0 at 480 PPQ.")
    if any(msg.type in smf.GLOBAL_META_TYPES for msg in unit.tracks[0]):
        raise ValueError("Unexpected conductor messages inside a native Part. No combined file published.")
    return unit.tracks[0]


def _named_track(mido, name, parts):
    # Mido reads and writes raw Latin1 for all text, including any existing bytes.
    # Encode the one new track name as UTF-8, preserving all other text bytes.
    out = mido.MidiTrack([mido.MetaMessage("track_name", name=name.encode("utf8").decode("latin1"))])
    if not parts:
        out.append(mido.MetaMessage("end_of_track"))
        return out
    carry = 0
    # The host tree is not necessarily chronological. For adjoining Parts the
    # old key-off must precede the next attack on that key at the same tick.
    def first_event(track):
        t = 0
        for msg in track:
            t += msg.time
            if not msg.is_meta:
                return t
        return t
    for msg in mido.merge_tracks(sorted(parts, key=first_event)):
        if msg.type == "track_name":
            carry += msg.time
        else:
            out.append(msg.copy(time=msg.time+carry))
            carry = 0
    return out


def export_tracks(owner, session, project, names, file_path, checkpoint):
    clean = file_path.strip()
    part_ops._validate_smf_path_hex(clean)
    if getattr(type(session), "part_content16", False) is True:
        part_ops._private_smf_destination16(clean)
    dest = Path(clean)
    if dest.exists():
        raise FileExistsError(f"Choose a new .mid file, {dest} already exists.")
    mido = smf._require_mido()
    rows, grid_frame = project_reads(session, project, track_rows_wire(project, "midi"), "inspect_time_grid")
    groups = _group(owner, project, rows, names)
    grid, tempo = read_grid_and_tempo(session, project, time_grid_frame=grid_frame)
    if any(item is not None and item.ppq != 480 for item in (grid, tempo)):
        raise ValueError("Project timing and native SMF export use different PPQ.")
    out = mido.MidiFile(type=1, ticks_per_beat=480)
    conductor, timing = _conductor(mido, grid, tempo)
    out.tracks.append(conductor)
    track_reports = []
    warnings445 = {}
    # A private sibling directory stays within the same host sandbox. No
    # intermediate name is user-specified, and no existing file is replaced.
    with TemporaryDirectory(prefix="smf-", dir=dest.parent) as workspace:
        emitted = {}
        for tid, name, parts in groups:
            if tid in emitted:
                track, report = emitted[tid]
                out.tracks.append(track)
                track_reports.append(dict(report, index=len(track_reports)+1, copied_from_index=report["index"]))
                continue
            reports, tracks = [], []
            for part in parts:
                if checkpoint:
                    checkpoint()
                temp_path = Path(workspace)/f"{len(track_reports)}-{len(reports)}.mid"
                result = part_ops.export_midi_part_smf(session, part, str(temp_path), checkpoint)
                if result.get("status") != "applied":
                    return {**result, "failed_part":part.id, "target_path":str(dest),
                            "final_file_published":False, "automatic_retry_allowed":False}
                tracks.append(_read_part(temp_path))
                if result.get("curve_warning"):
                    warnings445["curve_warning"] = result["curve_warning"]
                part_report={k:result[k] for k in ("part_id","request_id","stored_flags_not_encoded","families") if k in result}
                observed = result.get("after") or {}
                for field in ("rounded_tick_count", "max_tick_rounding_error"):
                    if field in observed:
                        part_report[field] = observed[field]
                reports.append(part_report)
            track = _named_track(mido, name, tracks)
            out.tracks.append(track)
            track_reports.append(dict(track_id=tid, name=name, index=len(track_reports)+1,
                                      parts=reports, events=len(track)-2))
            emitted[tid] = track, track_reports[-1]
    # Summarize what each track actually received. Do not count an absent flag as zero.
    entries = [p for report in track_reports for p in report["parts"]]
    def known_sum(values):
        return sum(values) if values and all(type(v) is int for v in values) else None
    flags = {k:known_sum([(p.get("stored_flags_not_encoded") or {}).get(k) for p in entries])
             for k in ("score_events", "note_attributes", "note_expression", "curve_owners", "muted")}
    errors = [p.get("max_tick_rounding_error") for p in entries]
    losses = dict(flags, rounded_tick_count=known_sum([p.get("rounded_tick_count") for p in entries]),
                  max_tick_rounding_error=max(errors) if errors and all(type(e) in (int,float) for e in errors) else None,
                  meaning="Standalone score events and notes with attached attributes are separate. "
                          "Cubase articulations, per-note expression, curve shapes and mute flags stay in the CPR. "
                          "Curve owners include hold. Null means unobserved. Rounded ticks use the file PPQ.")
    blob = smf._encode_smf(out)
    if checkpoint:
        checkpoint()
    written = smf._save_new(dest, blob)
    return dict(status="applied", project_id=project.id, dest_path=written["path"],
                format=1, ppqn=480, output=written, conductor=timing, tracks=track_reports,
                source="Native stored Part events, sequential snapshots from project zero. No playback processing.",
                track_name_encoding="utf-8", project_edited=False, smf_transfer=losses, **warnings445)
