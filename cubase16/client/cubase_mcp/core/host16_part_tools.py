"""Cubase 16 translations for the existing MIDI tools. All mutation stays in host16_writes."""
from __future__ import annotations

from math import isfinite

from . import host16_reads as R
from .mailbox import BridgeError


def _reject(reason: str):
    raise BridgeError(reason + " Nothing was submitted. Use part=<current MIDI Part ID> from arrangement_read.",
                      outcome="not_submitted")


def _catalog(session, only, project, track):
    """Resolve the user target, never the first track of several with a matching name."""
    tree = R.read_tree(session, project, only)
    if track is None:
        raise ValueError("track= requires a track ID or name.")
    return _scoped_catalog(tree, project, track, typed=False)


def _local_parts444(tree, project, track, tracks, parts):
    # No fallback for an unresolved name or selection. All IDs must refer
    # to this frame. Only the direct list is needed for position matching.
    if not R.scoped_id(track):
        return False
    current=R.match_tracks(project, tracks, track)
    if len(current)!=1:
        return False
    ref=current[0]
    owner=tracks[ref]
    path=owner.get("event_path")
    # R.read_tree already verified project, stability and row count.
    if (owner.get("iterator_observed") is not True
            or owner.get("native_concrete_class_verified") is not True
            or owner.get("native_class_family") not in
                ("native_midi_track_event","native_instrument_track_event",*R._LAYER_MIDI16)
            or not isinstance(path,list) or not path or not all(type(i) is int and i>=0 for i in path)):
        return False
    for key in ("children_unavailable","native_classes"):
        rows=tree.get(key,[])
        if not isinstance(rows,list):
            return False
        for row in rows:
            p=row.get("event_path") if isinstance(row,dict) else None
            if not isinstance(p,list) or not all(type(i) is int and i>=0 for i in p):
                return False
            if (p[:len(path)]==path or path[:len(p)]==p) and (
                    key=="children_unavailable" or row.get("opaque") is not False):
                return False
    members={id(row) for row in parts if row["parent_event_ref"]==ref}
    index=0
    for row in tree["nodes"]:
        p=row.get("event_path") if isinstance(row,dict) else None
        if not isinstance(p,list) or (p==path and row is not owner):
            return False
        if row.get("parent_event_ref")==ref or (len(p)>len(path) and p[:len(path)]==path):
            if id(row) not in members or p!=path+[index]:
                return False
            index+=1
    return index==len(members)


def _scoped_catalog(tree, project, track, *, typed=True, allow_empty=False):
    tracks, parts = R._midi_parts(tree, project)
    if R.tree_issues(tree, arrangement437=True) and not _local_parts444(tree, project, track, tracks, parts):
        # host16_tracks_read.inc marks the whole tree incomplete when a tempo
        # or signature container is skipped. Neither can contain a MIDI Part.
        holes = tree.get("children_unavailable")
        if (not isinstance(holes, list) or not holes
                or not all(isinstance(r, dict) and r.get("container_class") in
                           (".?AVMTempoTrackNode@Steinberg@@", ".?AVMSignatureTrackNode@Steinberg@@")
                           for r in holes)
                or any(isinstance(r, dict) and r.get("opaque") for r in tree.get("native_classes") or [])):
            _reject("The Cubase 16 track list is incomplete.")
    ref = None
    if track is not None:
        if not isinstance(track, str) or not track.strip():
            raise ValueError("track= requires a track ID or name.")
        if typed:
            owners = {p["parent_event_ref"] for p in parts}
            tracks = {k:n for k,n in tracks.items() if k in owners or n.get("native_class_family") in
                  (None, "", "native_midi_track_event", "native_instrument_track_event", *R._LAYER_MIDI16)}
        ids = R.match_tracks(project, tracks, track)
        if len(ids) != 1:
            _reject(f"Track {track!r} matches {len(ids)} tracks in the current project.")
        ref = ids[0]
        if sum(isinstance(n, dict) and n.get("event_ref") == ref for n in tree["nodes"]) != 1:
            _reject("The selected MIDI track does not have a unique current identity.")
    selected = [p for p in parts if ref is None or p["parent_event_ref"] == ref]
    for p in selected:
        identity = p["typed_content_identity"]
        if (identity.get("parent_event_ref", p["parent_event_ref"]) != p["parent_event_ref"]
                or identity.get("generic_event_id", p["event_ref"]) != p["event_ref"]):
            _reject("MIDI Part and track identities disagree.")
    refs = [p["event_ref"] for p in selected]
    if not refs and not allow_empty:
        _reject((f"Track {track!r}" if track is not None else "This project") +
                " has no readable MIDI Part. This route does not create parts.")
    identities = set(refs)
    if len(identities) != len(refs) or sum(p["event_ref"] in identities for p in parts) != len(refs):
        _reject("Cubase returned conflicting MIDI Part identities.")
    return ref, {p["event_ref"]: p for p in selected}


def _span(notes, grid):
    from .music import resolve_tick
    def tick(t):
        return float(resolve_tick(t, grid) if grid is not None else t.project_tick)
    if not notes:
        raise ValueError("Provide at least one note.")
    lo, hi = float("inf"), -float("inf")
    for n in notes:
        start = tick(n.start)
        end = start + float(n.duration_ticks) if n.duration_ticks is not None else tick(n.end)
        if not (isfinite(start) and isfinite(end) and end > start):
            raise ValueError("Every note needs finite positions and a positive duration.")
        lo, hi = min(lo, start), max(hi, end)
    return lo, hi


def _fits(row, lo, hi):
    bounds = R._bounds(row) if row.get("ok") is True else None
    if not bounds or any(not isfinite(value) for value in bounds.values()):
        _reject(f"Could not verify the time range of Part {row.get('part_id')}.")
    return bounds["project_start_tick"] <= lo and hi <= bounds["project_end_tick"]


def _bind_projected309(session, only, projection, suffix):
    """Bind this Part to the existing edit protocol without losing observed timing changes."""
    ref = projection["part_id"]
    entry = R.read_parts(session, [ref], only, ":from=t:0:to=t:1" + suffix)["parts"][0]
    # Both paths use the same native clock. Compare exact ticks, not BBT or
    # seconds. The independent _Edit read still checks tokens and shared copies.
    def timing(row):
        return (R._bounds(row), (row.get("origin") or {}).get("tick"),
                (row.get("time_base") or {}).get("value"))
    if entry.get("ok") is True and timing(entry) != timing(projection):
        _reject("The selected MIDI Part's position, length, origin or time base changed during the read.")
    return entry


def _covering(session, only, refs, lo, hi, project, *, candidates=None, bind=True, allow_miss=False):
    # Find a unique whole-phrase match before loading any event payload.
    compact = (candidates is not None and R.has_bounds_only(only) and
               all(candidates[k].get("event_path") for k in refs))
    from .host16_writes import _edit_suffix303
    suffix = _edit_suffix303(only, "midi_add_notes")
    matches = []
    # One native directory per page. 256 bounds IDs fit in 4.4 kB even at 16 hex digits.
    # Limit linear lookups and deep-path replies per call, never the total candidates.
    page_size = 256 if compact else R.REQUEST_PARTS
    for pos in range(0, len(refs), page_size):
        group = refs[pos:pos + page_size]
        if compact:
            paths = [".".join(map(str, candidates[k]["event_path"])) for k in group]
            page = R.read_bounds_only(session, only, project, group, paths)
        else:
            page = R.read_parts(session, group, only, ":from=t:0:to=t:1" + suffix)
        if allow_miss and [p.get("part_id") for p in page["parts"]] != group:
            _reject("Incomplete or changed MIDI Part bounds.")
        matches.extend(p for p in page["parts"] if _fits(p, lo, hi))
    if not matches and allow_miss:
        return None
    if not matches:
        _reject("No existing MIDI Part covers the entire phrase. No Part was created.")
    if len(matches) > 1:
        _reject("Several MIDI Parts contain the entire phrase (" +
                ", ".join(f"{project.id}.{p['part_id']}, ticks {b['project_start_tick']}..{b['project_end_tick']}"
                          for p in matches[:12] for b in (R._bounds(p),)) + "). Name one with part=.")
    if compact and bind:
        # Only this first, token-bearing read can be compared to _Edit.
        entry = _bind_projected309(session, only, matches[0], suffix)
        if not _fits(entry, lo, hi):
            _reject("The covering MIDI Part no longer contains the whole phrase.")
        return entry
    return matches[0]


class TrackTarget:
    """A unique covering Part, or a verified miss handled by host16_phrase482."""

    def __init__(self, session, only, track):
        features = (only.status.get("read_chain") or {}).get("midi_features") or {}
        if features.get("expected_part") is not True:
            _reject("This bridge does not bind the MIDI target to the original Part read.")
        self.session, self.only, self.track = session, only, track
        self.project = R.observe_project(session, only)
        from . import host16_part_create
        self.can_create = host16_part_create.available(only, "midi_add_notes", (), {})
        if self.can_create:
            tree = R.read_tree(session, self.project, only)
            self.owner, self.parts = _scoped_catalog(tree, self.project, track, allow_empty=True)
            self.track_label = R._name(R._tracks(tree)[self.owner]) or track
        else:
            self.owner, self.parts = _catalog(session, only, self.project, track)
        self.grid, self.tempo, self.why = R.time_base(session, self.project, only)

    def resolve(self, notes, *, control_ticks=()):
        from .host16_writes import _Edit, _part_token
        lo, hi = _span(notes, self.grid)
        # An explicit joint request must fit a single existing Part as a whole.
        for tick in control_ticks:
            if not isfinite(tick):
                raise ValueError("CC positions must be finite.")
            # CC at the exclusive Part end would be stored but not played.
            from math import nextafter
            lo, hi = min(lo, tick), max(hi, nextafter(float(tick), float("inf")))
        refs = list(self.parts)
        initial = None
        if len(refs) == 1:
            ref = refs[0]
        else:
            first = _covering(self.session, self.only, refs, lo, hi, self.project, candidates=self.parts,
                              allow_miss=self.can_create)
            if first is None:
                return None
            ref, initial = first["part_id"], first.get("expected_part")
            if not _part_token(initial):
                _reject("The covering MIDI Part has no verified target token.")
        part_id = f"{self.project.id}.{ref}"
        edit = _Edit(self.session, self.only, part_id, "midi_add_notes",
                     bound=(self.project, ref, self.parts[ref], self.grid, self.tempo, self.why))
        if not _fits(edit.entry, lo, hi):
            if self.can_create and len(refs)==1:
                return None
            if control_ticks:
                _reject("The existing MIDI Part does not contain all notes and CC positions. No Part was created.")
            _reject("The existing MIDI Part does not contain all notes. No Part was created.")
        from .host16_follow import token, _valid
        owner_key = token(edit)
        if initial is not None and initial != edit.expected_part:
            portable = first.get("shared_content_token")
            if not (owner_key and (owner_key == first.get("expected_target")
                                  or _valid(portable) and portable == edit.entry.get("shared_content_token"))):
                _reject("The covering MIDI Part changed during the read.")
            edit._follow_seen = True
        # Detect a manual move between the track tree and the first Part frame.
        # Later changes to the target owner are covered by the native expected_part.
        owner, live = _catalog(self.session, self.only, self.project, self.track)
        if owner != self.owner or ref not in live:
            _reject("The target Part or track changed while resolving the phrase.")
        if live.keys() != self.parts.keys():
            # Adding a shared copy elsewhere on this track is fine. Only
            # ambiguity about the Part containing the notes changes the intent.
            if not owner_key:
                _reject("Track or Part membership changed while resolving the phrase.")
            final = _covering(self.session, self.only, list(live), lo, hi, self.project, candidates=live, bind=False)
            if final["part_id"] != ref:
                _reject("A different Part now covers the requested phrase.")
        self.used = {"part_id": part_id, "track_id": f"{self.project.id}.{owner}",
                     "created": False, "name": R._name(live[ref]),
                     "why": f"track {self.track!r}: its existing MIDI Part covers the full phrase"}
        return edit


def _count(value):
    return type(value) is int and value >= 0


def expression_summary(project, ref, entry, rows, origin, *, editor=False, detail=False):
    """D156 census fields when observed. Older bridges only supply counts."""
    if detail:
        from .midi_read_fast import decode7
    notes = []
    seen, verified, total = 0, 0, 0
    # event_count covers the full Part, returned covers this projection.
    # The editor path already proved ordered selected IDs and the active Part.
    if (not _count(entry.get("event_count")) or entry["event_count"] < len(rows)
            or not editor and entry["event_count"] != len(rows)):
        raise BridgeError("Incomplete MIDI Part read. Note Expression coverage is unknown.")
    for row in rows:
        if row["kind"] != "note":
            continue
        flag = row.get("note_expression")
        snap = row.get("expression_snapshot")
        if type(flag) is not bool or (not flag and snap is not None):
            raise BridgeError("Conflicting Note Expression ownership in the MIDI Part read.")
        note = dict(id=row["event_id"], note_id=row["event_id"], pitch=row["data1"], channel=row["channel"]+1,
                    project_start_tick=R._tick(row["tick"]), start_tick=R._tick(row["tick"]-origin),
                    duration_ticks=row["length_tick"], muted=row["muted"], note_expression=flag,
                    point_count=0 if not flag else None)
        if detail:
            # Reuse the same row and 7-bit projection as midi_read_notes. Do
            # not substitute velocity for a missing release or a stored NE value.
            raw = row.get("data2_normalized")
            release = row.get("release_byte")
            valid = R._num(raw) and 0 <= raw <= 1
            note.update(velocity=decode7(raw) if valid else None, velocity_normalized=raw if valid else None,
                        release_velocity=release if type(release) is int and 0 <= release <= 127 else None)
            # Preserve the same-frame raw value. A host 7-bit value does not uniquely imply it.
            if R._num(row.get("release_normalized")):
                note["release_normalized"] = row["release_normalized"]
                if not 0 <= row["release_normalized"] <= 1:
                    note["release_normalized_out_of_range"] = True
        notes.append(note)
        if not flag:
            continue
        seen += 1
        if snap is None:  # Older bridge: no proof of points underneath the owner.
            continue
        if (not isinstance(snap, dict) or type(snap.get("complete")) is not bool
                or not _count(snap.get("nodes_seen")) or not _count(snap.get("points_seen"))
                or snap["points_seen"] > snap["nodes_seen"] or (snap["complete"] and snap.get("why"))):
            raise BridgeError("Malformed Note Expression snapshot. No point counts were inferred.")
        note["expression_snapshot"] = snap
        if snap["complete"]:
            verified += 1
            total += snap["points_seen"]
            note["point_count"] = snap["points_seen"]
    for key, value in (("note_expression_notes", seen), ("expression_notes_verified", verified),
                       ("expression_points_observed", total)):
        if key in entry and (not _count(entry[key]) or value != entry[key]):
            raise BridgeError(f"Conflicting {key} in the MIDI Part. Refresh note_expression_read.")
    if not seen and (entry.get("expression_scope") not in (None, "none")
                     or entry.get("includes_expression_points") is True or entry.get("expression_limit")):
        raise BridgeError("Conflicting expression ownership. Point counts are unknown.")
    counted = seen == verified
    if seen and (not all(k in entry for k in ("expression_notes_verified","expression_points_observed"))
                 or entry.get("includes_expression_points") is not True
                 or entry.get("expression_scope") != "all_recognized_children" or entry.get("expression_limit")):
        counted = False
    nodes = sum((n.get("expression_snapshot") or {}).get("nodes_seen", 0) for n in notes)
    empty = counted and nodes == 0
    info = dict(part_id=f"{project.id}.{ref}", note_count=len(notes), notes=notes, expression_note_count=seen,
                point_count=total if counted else None, verified_point_count=total,
                value_point_count=total if counted else None, node_count=nodes if counted else None,
                container_count=nodes-total if counted else None, point_count_includes_containers=False,
                formal_time_available=False, semantic_mapping_complete=False,
                counts_complete=counted, points=[], point_values_available=False,
                complete=empty, native_path=R.READ, read_only=True)
    for k in ("expression_scope", "expression_limit", "expression_notes_verified","expression_points_observed"):
        if k in entry:
            info[k] = entry[k]
    if not empty:
        info["incomplete_reason"] = ("The bridge reports counts but does not expose individual point IDs, times or values."
                                      if counted else "Some Note Expression children could not be verified. Total unknown.")
    if "expression_points_complete" in entry:
        info["part_time_source"] = entry.get("time_source")
        info["part_time_base"] = (entry.get("time_base") or {}).get("value")
        _point_values(info, entry)
        _expression_owners(info)
    return info


def point_ticks485(start, offset, source, base):
    """Direct MNoteChange child in an observed musical-tick stream only.
    This is a projection, not the runtime stream converter used by edits.
    """
    if source != "stored_native_ticks" or base != "musical" or not R._num(start) or not R._num(offset):
        return {}
    position = start + offset
    if not R._num(position):
        return {}
    return dict(note_relative_tick=offset, note_relative_tick_source="inferred_from_stored_native_position",
                project_tick=R._tick(position), project_tick_source="derived_note_start_plus_stream_offset")


def _expression_owners(info):
    """Expose stable row identity for the current capture, not a VST3 SDK type inference."""
    if info.get("complete") is not True or info.get("point_values_available") is not True:
        return
    # Keep the native event IDs and parent indices available. Do not modify the
    # captured packet in place; a batched consumer may still inspect the original.
    points = [dict(p) for p in info["points"]]
    note_start = {n["id"]: n.get("project_start_tick") for n in info.get("notes") or () if isinstance(n, dict) and "id" in n}
    direct = 0
    observed_ids = {}
    value_points = []
    for i, p in enumerate(points):
        ix = p["parent_point_index"]
        parent = points[ix] if 0 <= ix < i else None
        p["parent_event_id"] = parent["event_id"] if parent is not None else None
        if p["node_kind"] == "container":
            continue
        p["point_id"] = p["event_id"]
        timing = {}
        if parent is not None and parent["class"] == "MidiStreamArticulation" and parent["note_id"] == p["note_id"]:
            p["stream_id"] = parent["event_id"]
            raw = p.get("native_note_expression_parameter_u32")
            if (p["class"] == "MNoteChangeEvent" and parent["parent_point_index"] == -1
                    and type(raw) is int and 0 <= raw <= 0xffffffff):
                p["parameter_id"] = raw
                timing = point_ticks485(note_start.get(p["note_id"]), p.get("stored_native_position"),
                                        info.get("part_time_source"), info.get("part_time_base"))
                p.update(timing)
                direct += 1
                observed_ids[raw] = None
        vp = {
            **timing, "point_id": p["point_id"],
            "note_id": p["note_id"],
            "parameter_id": p.get("parameter_id", p.get("native_note_expression_parameter_u32")),
            "normalized_value": p.get("normalized_value"),
            "stored_native_position": p.get("stored_native_position"),
            "stream_id": p.get("stream_id"),
        }
        if p["note_id"] in note_start and note_start[p["note_id"]] is not None:
            vp["note_start_tick"] = note_start[p["note_id"]]
        value_points.append(vp)
    info.update(points=points, value_points=value_points, direct_native_change_count=direct,
                observed_parameter_ids=list(observed_ids),
                value_point_summary={
                    "value_point_count": len(value_points),
                    "container_count": info.get("container_count"),
                    "observed_parameter_ids": list(observed_ids),
                    "time_note": ("stored_native_position is the captured native value. On direct musical-tick "
                                  "curves note_relative_tick and project_tick are derived. No formal stream "
                                  "time was read. Use {'project_tick': ...} to edit."),
                })


def _point_values(info, entry):
    """Read the D156 native event tree. A stream is a node, not a value or a timestamp."""
    if entry.get("expression_points_complete") is not True:
        info.update(complete=False, incomplete_reason=entry.get("expression_points_error")
                    or info.get("incomplete_reason") or "The native point rows were incomplete.")
        return
    points = entry.get("expression_points")
    if not info["counts_complete"] or not isinstance(points, list):
        raise BridgeError("Cubase did not verify the Note Expression graph with this Part.")
    index, seen = 0, {note["id"] for note in info["notes"]}
    if len(seen) != len(info["notes"]):
        raise BridgeError("Duplicate Note Expression owner in the current Part.")
    outside = []
    for note in info["notes"]:
        snap = note.get("expression_snapshot") or {}
        size = snap.get("nodes_seen", 0)
        first, values = index, 0
        for _ in range(size):
            row = points[index] if index < len(points) else None
            if not isinstance(row, dict):
                raise BridgeError("A Note Expression node is missing.")
            parent, ident = row.get("parent_point_index"), row.get("event_id")
            kind = row.get("class")
            stream = kind == "MidiStreamArticulation"
            if (kind not in ("MParamEvent", "MNoteChangeEvent", "MMidiController", "MidiStreamArticulation")
                    or row.get("node_kind") != ("container" if stream else "value_event")
                    or row.get("complete") is not True or type(row.get("index")) is not int or row["index"] != index
                    or row.get("note_id") != note["id"] or type(parent) is not int
                    or (parent != -1 and (not first <= parent < index or points[parent]["class"] == "MParamEvent"))
                    or not isinstance(ident, str) or not R._HEX.fullmatch(ident) or ident in seen):
                raise BridgeError("The Note Expression node identity or owner differs from its note.")
            seen.add(ident)
            pos, value = row.get("stored_native_position"), row.get("normalized_value")
            if stream:
                if pos is not None or value is not None:
                    raise BridgeError("An expression stream was reported as a value point.")
            else:
                if not R._num(pos) or not R._num(value):
                    raise BridgeError("An expression value or its stored position is missing.")
                if not 0 <= value <= 1:
                    outside.append(ident)
                values += 1
            index += 1
        if values != note["point_count"]:
            raise BridgeError("The Note Expression value count differs from the same note's snapshot.")
        note.update(first_point_index=first, observed_point_count=size, complete=True,
                    value_point_count=values, container_count=size-values, all_NE_empty=None,
                    contents_census_complete=True, confirmed_contents_empty=not note["note_expression"])
    if index != len(points):
        raise BridgeError("Unexpected Note Expression nodes outside this Part's note graph.")
    # D156 counts structural streams in point_count. Retain the separate count
    # of measured values from the 16 timing witness.
    info.update(points=points, point_count=index, value_point_count=info["verified_point_count"],
                node_count=index, container_count=index-info["verified_point_count"], point_count_includes_containers=True,
                point_values_available=True, complete=True, semantic_mapping_complete=False,
                time_unit="stored_native_position", formal_time_available=False,
                parameter_mapping="native_controller_word_is_not_assigned_a_VST3_type_ID",
                scope="note_owned_storage", read_only=True)
    info.pop("incomplete_reason", None)
    if outside:
        # Preserve observed payloads for diagnosis. A finite number outside
        # the normalized domain is not a verified 15 expression value.
        info.update(complete=False, out_of_range_event_ids=outside,
                    incomplete_reason="Stored expression values outside the normalized range 0..1.")


_NE_TYPES = "inspect_instrument_note_expression_types"


def _instrument_expression_types(s, channel, bus_index, midi_channel):
    """One ordinary instrument. Same VST3 primary-controller instance on every PP1 page."""
    from . import host16_plugin_reports as reports, host16_presets as pp
    from .host16_instrument_values import slot_instance
    from .host16_insert_identity import _matches, _token, _uint
    from .host16_mixer import Mixer

    p = s.project
    mixer = Mixer(s)
    ch = mixer.resolve(channel)
    native = mixer.native(ch)
    reply = reports._report(s, reports.INVENTORY, ":"+native.rpartition("-")[2], "instrument_audit")
    slots = reply.get("channels")
    if (not isinstance(slots, list) or len(slots) != 1 or not _matches(reply, channels_reported=1)
            or reports._channel(s, slots[0], native, None) != "loaded" or not slot_instance(slots[0])):
        raise pp._bad("expected a loaded ordinary instrument in the target channel", reply.get("id"))
    slot = slots[0]
    node, ctrl = slot["node_identity_token"], slot["controller_identity_token"]
    plugin_id = f"{ch}.instrument.0.{node}.{ctrl}"
    base = dict(channel_id=ch, plugin_id=plugin_id, class_id=slot["class_id"],
                bus_index=bus_index, channel=midi_channel, read_only=True,
                bus_channel_is_explicit_query_not_inferred_route=True,
                native_storage_type_join_proven=False, current_note_value_observed=False)
    descriptors, seen, identity, total = [], set(), None, None
    while True:
        first = len(descriptors)
        page = pp._bound_read(s, _NE_TYPES, native, "Instrument", 0, "instrument", node, ctrl,
                              options=f":bus_index={bus_index}:channel={midi_channel-1}:offset={first}:limit=16")
        binding = page.get("instrument_read")
        if (not _matches(binding, slot_member=True, binding_unchanged=True, class_id=slot["class_id"],
                         observation_only=False, writes_enabled=False, assignment_verified=False,
                         curve_normalization_verified=False) or not _token(binding.get("slot_identity_token"))
                or binding["slot_identity_token"] in (node, ctrl)
                or ("slot_identity_token" in slot and slot["slot_identity_token"] != binding["slot_identity_token"])
                or not _matches(page, bus_index=bus_index, channel=midi_channel-1, offset=first, limit=16,
                                target_unchanged=True, project_root_unchanged=True, lane_created=False,
                                history_mutation_requested=False, bus_channel_is_explicit_query_not_inferred_route=True,
                                native_storage_type_join_proven=False, current_note_value_observed=False, error=None)
                or any(page.get(k) for k in ("submitted", "result_unknown", "executed", "faulted", "setter_calls"))):
            raise pp._bad("the instrument, bus, channel or request changed", page.get("id"))
        live = binding.get("instance_tokens")
        if (not isinstance(live, dict) or not _token(live.get("controller_wrapper"))
                or any(k not in live or live[k] is not None and not _token(live[k])
                       for k in ("component_wrapper", "component"))
                or (identity is not None and identity != binding)):
            raise pp._bad("instrument objects changed between SDK pages", page.get("id"))
        identity = binding
        if (not first and _matches(page, supported=False, has_more=False, complete_catalog=False, type_count=None,
                                   SDK_callback_count=0, two_descriptor_passes_identical=False, types=[],
                                   catalog_error="official_INoteExpressionController_unsupported")
                and type(page.get("SDK_QI_result")) is int and page["SDK_QI_result"] in (1, -2147467263, -2147467262)):
            return dict(base, supported=False, type_count=None, types=[], complete=False,
                        SDK_QI_result=page["SDK_QI_result"], reason=page["catalog_error"])
        count, rows = page.get("type_count"), page.get("types")
        if (not _uint(count, 4096, first) or (total is not None and count != total) or not isinstance(rows, list)
                or len(rows) != min(count-first, 16)
                or not _matches(page, supported=True, SDK_QI_result=0, two_descriptor_passes_identical=True,
                                SDK_callback_count=2+2*len(rows), has_more=first+len(rows)<count,
                                complete_catalog=first==0 and len(rows)==count)):
            raise pp._bad("incomplete or changing Note Expression descriptor page", page.get("id"))
        total = count
        for row in rows:
            if (not _matches(row, sdk_index=len(descriptors)) or not _uint(row.get("sdk_type_id"), 0xfffffffe)
                    or row["sdk_type_id"] in seen or not _uint(row.get("step_count"), 0x7fffffff)
                    or not all(type(row.get(k)) is str for k in ("title","short_title","units","type_id_category"))
                    or not all(R._num(row.get(k)) for k in
                               ("minimum_normalized","default_normalized","maximum_normalized"))
                    or not 0 <= row["minimum_normalized"] <= row["default_normalized"] <= row["maximum_normalized"] <= 1
                    or type(row.get("unit_id")) is not int or type(row.get("flags_raw")) is not int
                    or not _matches(row, is_bipolar=bool(row["flags_raw"] & 1), is_one_shot=bool(row["flags_raw"] & 2),
                                    is_absolute=bool(row["flags_raw"] & 4),
                                    associated_parameter_id_valid=bool(row["flags_raw"] & 8))
                    or (not _uint(row.get("associated_parameter_id")) if row["associated_parameter_id_valid"]
                        else not _matches(row, associated_parameter_id=None))):
                raise pp._bad("invalid or duplicate Note Expression type", page.get("id"))
            seen.add(row["sdk_type_id"])
            descriptors.append(row)
        if not page["has_more"]:
            return dict(base, supported=True, type_count=total, types=descriptors, complete=True,
                        verification_scope="two_identical_descriptor_passes_per_page")


def _expression_editor206(session, only, part, features, points, *, resolution=None):
    if features.get("editor_selection") is not True:
        raise BridgeError("The Key Editor selection is unavailable on this bridge. "
                          "Use scope='part' for a full Part.", outcome="not_submitted")
    if part is None or R.scoped_id(part):
        # Neither a public Part ID nor the active editor needs a tree lookup.
        project = R.observe_project(session, only)
        ref = None
        if part is not None:
            prefix = project.id + "."
            if not part.lower().startswith(prefix) or not R._HEX.fullmatch(part.lower()[len(prefix):]):
                raise BridgeError("The requested Part ID does not belong to this project.", outcome="not_submitted")
            ref = part.lower()[len(prefix):]
    else:
        project, ref, node, tree = R._target(session, only, part, "editor_selection")
        if resolution is not None:
            resolution.update(node=node, tree=tree)
    flags = ":details=1:kinds=note" + (":expression_points=1" if points else "")
    ref, _, _, entry, rows, origin = R.scoped_events(
        session, only, project, ref, None, None, "editor_selection", flags)
    viewer = (entry.get("editor_source") == "current_PKeyEditViewer_part_and_native_selected_bit"
              and _count(entry.get("current_context_index")))
    if (not (viewer or R._editor_fields476(entry)) or not _count(entry.get("returned"))
            or any(r["kind"] != "note" for r in rows)):
        raise BridgeError("The selected expression parents do not match the current Key Editor snapshot.",
                          outcome="not_submitted")
    return project, ref, entry, rows, origin


def _expression_slice229(info, requested):
    """Rebase the existing native note/stream tree without changing the captured rows."""
    from .host16_midi_details import event_id
    if isinstance(requested, str):
        requested = [requested]
    if not isinstance(requested, (list, tuple)) or any(not isinstance(x, str) for x in requested):
        raise ValueError("note_ids takes one note ID or a list of note IDs.")
    wanted = dict.fromkeys(event_id(x, info["part_id"]) for x in requested)
    notes, points = [], []
    for source in info["notes"]:
        if source["note_id"] not in wanted:
            continue
        note = dict(source)
        notes.append(note)
        if "observed_point_count" not in source:
            continue  # old bridge or incomplete graph: preserve uncertainty
        start = source["first_point_index"]
        first = len(points)
        note["first_point_index"] = first
        for pos in range(start, start + source["observed_point_count"]):
            row = info["points"][pos]
            parent = row["parent_point_index"]
            points.append(dict(row, source_index=pos, index=len(points),
                               parent_point_index=-1 if parent == -1 else first + parent - start))
    found = {n["note_id"] for n in notes}
    missing = [k for k in wanted if k not in found]
    affected = sum(n["note_expression"] for n in notes)
    verified = sum(n["note_expression"] and n["point_count"] is not None for n in notes)
    measured = sum(n["point_count"] or 0 for n in notes)
    nodes = sum((n.get("expression_snapshot") or {}).get("nodes_seen", 0) for n in notes)
    counted = info["counts_complete"]
    result = dict(info, requested_note_ids=list(wanted), missing_note_ids=missing,
                  source_note_count=info["note_count"], source_complete=info["complete"],
                  notes=notes, points=points, note_count=len(notes), expression_note_count=affected,
                  point_count=(nodes if info["point_count_includes_containers"] else measured) if counted else None,
                  verified_point_count=measured, value_point_count=measured if counted else None,
                  node_count=nodes if counted else None, container_count=nodes-measured if counted else None)
    if "expression_scope" in result:
        result.update(expression_scope="none" if not affected else "all_recognized_children" if counted and affected == verified
                      else "partial" if verified else "owner_identity_only",
                      includes_expression_points=bool(counted and affected and affected == verified),
                      expression_notes_verified=verified, expression_points_observed=measured)
    if "out_of_range_event_ids" in result:
        bad = set(result["out_of_range_event_ids"])
        result["out_of_range_event_ids"] = [p["event_id"] for p in points if p["event_id"] in bad]
    _expression_owners(result)
    if missing:
        result["complete"] = False
        result.setdefault("incomplete_reason", "Some requested notes are absent from this Part or editor selection.")
    return result


def _expression_resolution229(project, ref, node, tree, *, owner_info=None):
    """Only identify the track at Part resolution. No inference from the catalog channel."""
    if not node or not tree or node.get("event_ref") != ref:
        return None
    tracks, parts = R._midi_parts(tree, project)
    if node not in parts:
        return None
    owner = node["parent_event_ref"]
    source = node["typed_content_identity"]
    if (owner == ref or owner not in tracks or not R._HEX.fullmatch(owner)
            or source.get("parent_event_ref", owner) != owner or source.get("generic_event_id", ref) != ref):
        return None
    if any(sum(isinstance(n, dict) and n.get("event_ref") == key for n in tree["nodes"]) != 1
           for key in (owner, ref)):
        return None
    if owner_info is not None:
        owner_info.update(track=owner, kind=tracks[owner].get("native_class_family"))
    return project.id + "." + owner


def _part_instrument240(session, project, owner_info, only):
    # Omission is useful when the Part lives directly on a VSTi track. A MIDI
    # track could have multiple destinations, sends or a Stack. Never guess one.
    ref = owner_info.get("track")
    if not ref or owner_info.get("kind") != "native_instrument_track_event":
        raise ValueError("For a MIDI track, shared Stack part or unknown owner, specify channel=<instrument "
                         "track or mixer channel> for the separate VST3 catalog. Part contents were read.")
    joined = R._join(session, project, ref, required_by=only)
    if not joined:
        raise ValueError("No direct mixer channel was resolved for this instrument track. Pass channel explicitly.")
    # The native join belongs to this request. The catalog lookup checks the
    # current channel and plugin identities and never infers a MIDI bus or route.
    return project.id + "." + joined["channel_track_id"]


def note_expression_read(studio, only, *, part=None, channel=None, include_catalog=False, bus_index=0, midi_channel=1,
                         scope="part", note_ids=None, detail=False):
    if scope not in ("part","editor_selection","part_selection"):
        raise ValueError("Use scope='part', 'editor_selection' or 'part_selection'.")
    owner_catalog = include_catalog and channel is None
    if include_catalog:
        if not owner_catalog and not channel:
            raise ValueError("Use a channel ID or name, or omit channel for a Part directly on an instrument track.")
        if type(bus_index) is not int or not 0 <= bus_index <= 63:
            raise ValueError("bus_index must be 0..63.")
        if type(midi_channel) is not int or not 1 <= midi_channel <= 16:
            raise ValueError("MIDI channel must be 1..16.")
    from .batch_scope import fresh_reads
    with studio.mailbox.session() as session, fresh_reads():
        project = None
        out = {"host": only.label}
        editor = scope == "editor_selection"
        owner_info = {}
        marked = scope == "part_selection"
        if editor or marked or part is not None or note_ids is not None or not include_catalog or owner_catalog:
            node = tree = None
            features = (only.status.get("read_chain") or {}).get("midi_features") or {}
            points = features.get("expression_points") is True
            if editor:
                resolution = {} if owner_catalog else None
                project, ref, entry, rows, origin = _expression_editor206(
                    session, only, part, features, points, resolution=resolution)
                if resolution:
                    node, tree = resolution["node"], resolution["tree"]
            elif marked:
                project, ref, node, tree = R._target(session, only, part, scope)
                flags = ":details=1:kinds=note" + (":expression_points=1" if points else "")
                ref, node, _, entry, rows, origin = R.scoped_events(session, only, project, ref, node, tree, scope, flags)
                if any(r["kind"] != "note" for r in rows):
                    raise BridgeError("Expected marked note parents from one MIDI Part.", outcome="not_submitted")
            else:
                project, ref, node, tree = R._target(session, only, part, "part")
                reply = R.read_parts(session, [ref], only, ":details=1" + (":expression_points=1" if points else ""))
                entry, rows, origin = R._part_entry(reply, ref, only)
            result = expression_summary(project, ref, entry, rows, origin, editor=editor or marked, detail=detail)
            if marked:
                result.update(R._marked_fields298(entry), part_event_count=entry["event_count"],
                              selected_note_ids=list(entry["selected_event_ids"]), selected_note_count=len(rows))
            elif editor:
                # Keep the existing point storage scope, counts and raw positions.
                result.update(selection_scope=scope, part_event_count=entry["event_count"],
                              selected_note_ids=list(entry["selected_event_ids"]), selected_note_count=len(rows),
                              current_context_index=entry["current_context_index"],
                              selection_source=entry["editor_source"])
                result.update(R._editor_fields476(entry))
            if points and "expression_points_complete" not in entry:
                result.update(complete=False, incomplete_reason="The requested native expression rows were absent.")
            if note_ids is not None:
                result = _expression_slice229(result, note_ids)
            if detail or note_ids is not None or owner_catalog:
                result["track_id_at_part_resolution"] = None if editor else _expression_resolution229(
                    project, ref, node, tree, owner_info=owner_info)
                if editor and owner_catalog and tree is not None:
                    _expression_resolution229(project, ref, node, tree, owner_info=owner_info)
            # A Part can move after name/selection resolution. Use the owner
            # paired with the notes when available, including the Key Editor.
            # Preserve both observations; neither implies a VST3 bus assignment.
            if (owner_catalog or detail or note_ids is not None) and "part_owner_at_read" in entry:
                att = entry["part_owner_at_read"]
                owner_info.clear()
                result["track_id_at_part_read"] = None
                if (isinstance(att,dict) and isinstance(att.get("track_ref"),str)
                        and R._HEX.fullmatch(att["track_ref"]) and int(att["track_ref"],16) != 0
                        and int(att["track_ref"],16) != int(ref,16)
                        and isinstance(att.get("native_class_family"),str)):
                    owner_info.update(track=att["track_ref"], kind=att["native_class_family"])
                    result["track_id_at_part_read"] = project.id + "." + owner_info["track"]
            if result.get("complete") and result.get("value_point_count") == 0:
                result["observed_parameter_ids"] = []
                result["parameter_id_example"] = dict(
                    parameter_id=0, tested_on="Cubase 16.0.5.174", scope="native_storage_only",
                    usage=("Choose a note_id." if result["note_count"] else "Create or select a MIDI note first.")
                          + " Use note_expression_edit(action='upsert', curves=[{parameter_id:0, points:[{position, normalized}]}, ...]) "
                            "to initialize one or multiple parameter curves in one call. Plugin meaning is unverified.")
            if result.get("complete"):
                by_param: dict[int, int] = {}
                for pt in result.get("points") or ():
                    if isinstance(pt, dict) and pt.get("node_kind", "value") != "container":
                        pid = pt.get("parameter_id")
                        if type(pid) is int:
                            by_param[pid] = by_param.get(pid, 0) + 1
                result["curve_summary"] = {
                    "parameter_ids": sorted(by_param),
                    "point_count_by_parameter": {str(k): by_param[k] for k in sorted(by_param)},
                    "expression_note_count": result.get("expression_note_count", 0),
                    "time_unit_note": (
                        "project_tick, when present, is derived from the note's project_start_tick "
                        "and stored_native_position. Other stream clocks retain native values only."
                    ),
                }
            out.update(project_id=project.id, part_expression=result)
            if not result["complete"]:
                out["status"] = "incomplete"
        if include_catalog:
            from .host16_session import Session16, Turn
            flags = (only.status.get("read_chain") or {}).get("plugin_features") or {}
            try:
                if flags.get("instrument_expression_catalog_v1") is not True:
                    raise BridgeError("Instrument Note Expression types are not exposed on this bridge. "
                                      "Use part= to inspect available per-note coverage.", outcome="not_submitted")
                s = Session16(session, only, Turn("note_expression_read", project_id=project.id if project else None))
                if owner_catalog:
                    # Direct scoped IDs and the Key Editor fast path can omit the
                    # tree entirely. Only the new catalog request needs that join.
                    if "part_owner_at_read" in entry and not owner_info:
                        raise BridgeError("The current Part owner could not be confirmed while reading its notes. "
                                          "Part contents were read; no instrument was inferred.", outcome="not_submitted")
                    if "part_owner_at_read" not in entry and tree is None:
                        snapshot = R.read_tree(session, project, only)
                        part_row = next((n for n in snapshot["nodes"] if isinstance(n,dict) and n.get("event_ref")==ref), None)
                        _expression_resolution229(project, ref, part_row, snapshot, owner_info=owner_info)
                    channel = _part_instrument240(session, project, owner_info, only)
                catalog = _instrument_expression_types(s, channel, bus_index, midi_channel)
                if owner_catalog:
                    catalog.update(channel_source="part_instrument_track",
                                   owner_observation="part_read" if "part_owner_at_read" in entry else "track_tree",
                                   source_track_id=project.id + "." + owner_info["track"])
                out.update(project_id=s.project.id, instrument_catalog=catalog)
                if not catalog["supported"]:
                    out.update(status="incomplete", instrument_catalog_unavailable=catalog["reason"], error=catalog["reason"])
            except (BridgeError, ValueError) as exc:
                if project is None:
                    raise
                out.update(status="incomplete", instrument_catalog=None, instrument_catalog_unavailable=str(exc), error=str(exc))
                if getattr(exc, "request_id", None) is not None:
                    out["catalog_request_id"] = exc.request_id
    return out
