"""part_duplicate, midi_compose and midi_add_notes(track=...) on Cubase 16 when a new MIDI Part is needed.

The Cubase 15 tool code runs on the 16 session: it resolves the track, creates the Part (part_create) and writes the content.
Part copies use the common Music model and one 16 edit for notes, CC, program, pressure, bend and SysEx."""
from __future__ import annotations

from contextlib import nullcontext
from types import SimpleNamespace

from . import host16_part_create as create
from . import host16_reads as R
from . import host16_writes as W


def available(only, name, args, kwargs):
    if not create.available(only, name, args, kwargs) or not W.has_writes(only):
        return False
    return True


def _inside(session):
    """The mailbox of a caller that already holds the session (sessions do not nest)."""
    return SimpleNamespace(session=lambda: nullcontext(session.real))


def write(session, part_id, notes, controls=(), checkpoint=None):
    """Notes and CCs in one edit, one History entry. The notes are ready to write, so the writer has no input of its own to check."""
    if notes:
        return W.add_notes(_inside(session), session.only, (), part=part_id, default_channel=1, default_velocity=100,
                           core_notes_fn=lambda grid, tempo: (notes, None), controls=list(controls) or None,
                           checkpoint=checkpoint)[0]
    return W.add_controls(_inside(session), session.only, list(controls), part=part_id, default_channel=1, checkpoint=checkpoint)


# Music.missing is a Counter. Count the affected Part internally, never
# assume a number or subtype of score events from the MIDI-only frame.
_SCORE_PART304 = "parts_with_score_events"
_SCORE_UNKNOWN304 = "present_count_unknown"


def _record_score304(music, entry):
    if entry.get("expected_part_reason") != "score_events_not_in_the_midi_write_scope":
        return
    counts = entry.get("score_event_counts")
    if (isinstance(counts, dict) and counts.keys() == {"lyric", "other"}
            and all(type(n) is int and n >= 0 for n in counts.values()) and any(counts.values())):
        for kind, count in counts.items():
            if count:
                music.missing[f"score_{kind}_events"] = count
    else:
        music.missing[_SCORE_PART304] = 1  # Older readers only prove presence.


def _score_receipt304(out, rows, stopped, missed, affected):
    # Only the internal Counter sees the number of Parts. Never publish
    # it as an event count, including on an independently read destination.
    for row in rows:
        for key in ("events_not_copied", "unexpected_destination_content"):
            table = row.get(key)
            if table and _SCORE_PART304 in table:
                table.pop(_SCORE_PART304)
                table["score_events"] = _SCORE_UNKNOWN304
    if not any(missed.get(k) for k in (_SCORE_PART304, "score_lyric_events", "score_other_events")):
        return
    # batch.project retains copy_coverage and the omission table even with
    # fields=["status"]. A stopped copy may exist despite zero complete copies.
    coverage = out.setdefault("copy_coverage", {"state":"incomplete", "copy_indices":affected})
    item = stopped or out
    if item.get("failed_stage") in ("source", "coverage"):
        note = "Score events were not copied."
        if note not in (out.get("error") or ""):
            out["error"] = note + " " + (out.get("error") or "")
        if item.get("new_part_id") and item.get("event_values_and_times_verified") is True:
            coverage["copied_midi"] = {k:item[k] for k in (
                "new_part_id", "notes_copied", "controls_copied", "lane_events_copied") if k in item}


def read_music(session, part, include_controls, *, verify_seconds=False):
    """core.part_duplicate.read_music on 16. What 15 refuses in its edit, after the creation, is said here, before it."""
    from .mailbox import BridgeError
    from .midi_read_fast import decode7
    from .part_duplicate import Music
    from .host16_midi_details import available
    if "lanes" in Music.__dataclass_fields__ and available(session.only):
        from .host16_part_events import read
        return read(session, part, include_controls, verify_seconds=verify_seconds)
    entry, rows, _ = R._part_entry(R.read_parts(session.real, [part.ref], session.only), part.ref, session.only)
    bounds = R._bounds(entry)
    if bounds is None:
        raise BridgeError("Could not read exact musical bounds of the MIDI Part.", outcome="not_submitted")
    out = Music(bounds["project_start_tick"], bounds["project_end_tick"], [], [])
    coverage = hasattr(out, "missing")
    if coverage:
        _record_score304(out, entry)
    for r in rows:
        if r["kind"] != "note" and not (include_controls and r["kind"] == "cc"):
            if coverage and include_controls:
                out.missing[r["kind"]] += 1
            continue
        if coverage:   # D156+ client talking to an older bridge without detail rows
            if r.get("muted"):
                out.missing[r["kind"] + "_mute"] += 1
            if r.get("note_expression"):
                out.missing["note_expression"] += 1
            out.unverified["release_velocity" if r["kind"] == "note" else "cc_curve_shape"] += 1
        if round(r["tick"] - out.start, 9) < 0:     # 15: midi-tick-core.hpp:241, an insert never lands before the Part start
            raise BridgeError(f"{r['kind']} {r['data1']} at project tick {r['tick']} lies before the Part's start "
                              f"({out.start}), where Cubase takes no new event. Nothing was created.", outcome="not_submitted")
        row = (r["data1"], decode7(r["data2_normalized"]), r["channel"] + 1, r["tick"])
        if r["kind"] == "note":
            out.notes.append((*row, r["length_tick"]))
        else:
            out.controls.append(row)
    if len(out.notes) + len(out.controls) > W.MAX_ROWS:     # 15: bridge-collection-ceiling.hpp:22, kRequestItems
        raise BridgeError(f"The Part has {len(out.notes) + len(out.controls)} events to copy and one Cubase 16 edit takes "
                          f"{W.MAX_ROWS}. Nothing was created.", outcome="not_submitted")
    return out


def track_bounds(session, project, track_id, requested=None, *, rows=None):
    """core.arrangement.track_midi_bounds on 16: name and bounds of every MIDI Part of the track."""
    compact = hasattr(R, "has_bounds_only") and R.has_bounds_only(session.only)
    # Repeated copies hand us the destination snapshot read immediately above
    # this lookup. Reject contradictory frames; never rebase onto another tree.
    if (compact and requested and isinstance(rows, dict) and rows.get("row_view") in (None, "midi")
            and isinstance(rows.get("nodes"), list) and "node_count" in rows):
        tree = R.checked_tree(rows, project, session.only)
    else:
        tree = R.read_tree(session.real, project, session.only)
    parts = [p for p in R._midi_parts(tree, project)[1]
             if f"{project.id}.{p['parent_event_ref']}" == track_id
             and (requested is None or f"{project.id}.{p['event_ref']}" in requested)]
    for at in range(0, len(parts), R.REQUEST_PARTS):
        group = parts[at:at + R.REQUEST_PARTS]
        refs = [p["event_ref"] for p in group]
        if compact:
            paths = [".".join(map(str, p.get("event_path") or [])) for p in group]
            read = R.read_bounds_only(session.real, session.only, project, refs, paths)
        else:
            read = R.read_parts(session.real, refs, session.only, ":from=t:0:to=t:1")
        for part, entry in zip(group, read["parts"]):
            yield {"id": f"{project.id}.{part['event_ref']}", "track_id": track_id, "name": R._name(part), "kind": "midi_part",
                   **(R._bounds(entry) or {} if entry.get("ok") is True else {})}


def _stored(session, target, music):
    """The stored tick of each CC that was asked for between two ticks: Cubase rounds it to 1/1000 tick (15: cc_roundtrips)."""
    from .recovery import exact_tick
    between = {t for *_, t in music.controls if not float(t).is_integer()}
    if not between:
        return {}
    now, found = {}, {}
    for *key, t in read_music(session, target, True).controls:
        now.setdefault(tuple(key), []).append(t)
    for *key, t in music.controls:
        near = min(now.get(tuple(key), ()), key=lambda x: abs(x - t), default=t) if t in between else t
        if not exact_tick(near, t) and abs(near - t) <= 0.00050000001:     # 15: host.py:750
            found[t] = near
    return found


def mixed(session, target, music, checkpoint, *, proof=None):
    """core.part_duplicate._mixed on 16."""
    from .control_insert import ControlPoint
    from .music import Note, ProjectTick
    if hasattr(music, "insert_flags"):
        from .host16_part_events import write_copy
        return write_copy(session, target, music, checkpoint, proof=proof)
    if not (music.notes or music.controls):
        return None
    out = write(session, target.id,
                [Note(pitch=p, velocity=v, channel=ch, start=ProjectTick(project_tick=t), duration_ticks=length)
                 for p, v, ch, t, length in music.notes],
                [ControlPoint(controller=c, value=v, channel=ch, position=ProjectTick(project_tick=t))
                 for c, v, ch, t in music.controls], checkpoint)
    return {**out, "new_event_ids": out.get("new_event_ids") or [], "cc_mapping_source": "read_midi_parts.stored_tick",
            "cc_roundtrips": _stored(session, target, music) if out["status"] == "applied" else {}}


class _Core:
    """`studio.core` of the view: its Part read and its note write are the 16 ones."""

    def __init__(self, view, only, controls=None, channel=1):
        self._view, self._only, self._inner = view, only, view.core
        self._controls, self._channel, self.mixed_notes = controls, channel, None

    def __getattr__(self, name):
        return getattr(self._inner, name)

    def read_midi_notes(self, part_id, scope="part"):
        with self._view.mailbox.session() as session:
            ref = part_id.rpartition(".")[2]
            entry, _, _ = R._part_entry(R.read_parts(session.real, [ref], session.only), ref, session.only)
            return {"part_bounds": R._bounds(entry) or {}}

    def add_midi_notes_resolved(self, session, part, grid, notes, checkpoint=None):
        return write(session, part.id, notes, checkpoint=checkpoint)

    def add_midi_notes(self, notes, part_id, checkpoint=None):
        with self._view.mailbox.session() as session:
            out = W.add_notes(_inside(session), self._only, notes, part=part_id, default_channel=self._channel,
                              default_velocity=100, core_notes_fn=lambda grid, tempo: (notes, None),
                              checkpoint=checkpoint, controls=self._controls)[0]
        if self._controls and out["status"] == "applied":
            self.mixed_notes = out["added"]
        return out


class _ComposeTracks:
    """Evidence for the current compose call only. Each applied step belongs to Cubase's own History."""

    def __init__(self):
        self.stage = None
        self.created = self.colour = self.part_result = None
        self.created_frame = {}
        self.track_id = self.created_id = None
        self.turn = None

    def create(self, session, rows, name, checkpoint):
        from . import host16_track_lifecycle as tracks
        from .mailbox import BridgeError
        from .track_create import TrackSpec

        self.turn, self.stage = session.turn, "tracks_create"
        if R.scoped_id(name) or name.startswith(f"{session.project.id}."):
            raise BridgeError("The given track ID is missing or is not a MIDI or instrument track.")
        if rows.get("formal_track_traversal_complete") is not True:
            raise BridgeError("Cubase could not verify that the MIDI track is missing.")
        specs = [TrackSpec(kind="midi", name=name)]
        if not tracks.available(session.only, "tracks_create", (specs,), {}):
            raise BridgeError("This Cubase 16 bridge does not advertise track_create_v1. "
                              "Pass an existing MIDI or instrument track.")
        self.created = tracks._create_all(session, tracks._Lane(session), tracks._project(session),
                                          specs, checkpoint, created_frame=self.created_frame)
        if self.created["status"] != "applied":
            rid = self.created.get("failed_request_id")
            raise BridgeError(self.created["error"], outcome=self.created.get("outcome", "unknown"),
                              request_id=int(rid) if rid and rid.isdecimal() else None)
        self.stage = "created_track_readback"
        track = self.created["tracks"][0]
        ref = track["id"].removeprefix(f"{session.project.id}.")
        if (track.get("native_kind") != "native_midi_track_event"
                or any(n.get("event_ref") == ref for n in rows.get("tree", ()))):
            raise BridgeError("Cubase reported creation but did not identify a new MIDI track in the project tree.")
        self.created_id = track["id"]
        return self.created_id

    def prepare(self, session, rows, track_id, target, index, checkpoint):
        from . import host16_track_lifecycle as tracks
        from .mailbox import BridgeError
        from .part_create import _target

        if R.scoped_id(target) and target.lower() != track_id:
            raise BridgeError("A track name cannot substitute for a missing track ID.")
        self.turn, self.track_id = session.turn, track_id
        supported = tracks.available(session.only, "track_organize", ("set_color",), {})
        if self.created_id or (index is not None and supported):
            # Reuse the same identity, role and path check as Part creation before touching colour.
            _, ref, _ = _target(session.project, self.created_frame if self.created_id else rows, track_id, session=session)
        if index is not None:
            self.stage = "track_color"
            if supported:
                self._set_colour(session, ref, index, checkpoint)
            else:
                self.colour = {"status": "not_applied", "requested_color_index": index,
                               "error": "This Cubase 16 bridge does not advertise track_color_v1."}
        self.stage = "part_create"
        return self.colour

    def _set_colour(self, session, ref, index, checkpoint):
        from . import host16_track_lifecycle as tracks
        from .mailbox import BridgeError

        lane = tracks._Lane(session)
        palette = tracks.available(session.only, "track_organize", ("read_palette",), {})
        try:
            out = tracks._colour_ref(session, lane, ref, index, checkpoint, palette_hint=False)
        except ValueError as exc:
            out = {"error": str(exc)}
            if getattr(exc, "request_id", None) is not None:
                out["request_id"] = str(exc.request_id)
        self.colour = out
        # A known refusal is optional as on 15. An unresolved submission or retain is not.
        self.turn.check_write()
        if (out.get("retain_request_id") and lane.last.get("mutation_request_id") is not None
                and str(lane.last["mutation_request_id"]) != out.get("request_id")):
            out.update(status="incomplete", result_unknown=True,
                       error="The colour retain reply belongs to a different request.")
        if out.get("status") in ("applied", "no_change"):
            return
        out["requested_color_index"] = index
        if not lane.last and out.get("status") == "incomplete":
            # The 15 adapter returns BridgeError as a dict. No colour reply means an
            # interrupted dispatch (e.g. user handoff), not an optional palette refusal.
            raise BridgeError(out.get("error") or "The colour operation was interrupted.")
        if (out.get("result_unknown") or out.get("do_not_replay") or out.get("outcome") == "unknown"
                or (not lane.undone and (out.get("retain_request_id") is not None
                    or (lane.last.get("submitted") is True and out.get("outcome") != "not_applied")))):
            out.update(status="incomplete", do_not_replay=True, result_unknown=True)
            raise BridgeError(out.get("error") or "The track colour edit is unresolved.", outcome="unknown")
        out["status"] = "not_applied"
        if palette:
            from ..adapters.track_ops import read_track_color_palette
            try:
                out["palette"] = read_track_color_palette(lane, session.project)["choices"][:64]
            except (BridgeError, ValueError, KeyError, TypeError, AttributeError):
                pass

    def part(self, result):
        self.part_result = result
        if result.get("status") == "applied" and result.get("part_id"):
            self.stage = "midi_add_notes"

    def finish(self, out, exc=None):
        """Keep evidence even when the next stage failed before dispatch or its readback is unavailable."""
        if self.stage is None:
            if exc is not None:
                raise exc
            return out
        if self.created is not None:
            out["track_creation"] = self.created
        if self.created_id:
            out["created_track_id"] = self.created_id
        if self.colour is not None:
            out["track_color"] = self.colour
        if out.get("status") == "applied" and exc is None:
            return out
        if self.part_result is not None:
            out["part_creation"] = self.part_result
            if self.part_result.get("part_id"):
                out["created_part_id"] = self.part_result["part_id"]
        current = {"tracks_create": self.created, "track_color": self.colour,
                   "part_create": self.part_result}.get(self.stage) or out
        why = current.get("outcome") or getattr(exc, "outcome", None)
        if self.stage == "created_track_readback":
            out["track_identity_confirmed"] = False
            why = None
        pending = why == "applied_pending"
        unknown = (why == "unknown" or current.get("result_unknown")
                   or self.turn.uncertain_write is not None or self.turn.pending_receipt is not None)
        committed = ((self.created or {}).get("status") == "applied"
                     or (self.colour or {}).get("status") == "applied" or out.get("created_part_id"))
        partial = committed or self.turn.mutated or pending
        if not unknown and not partial and exc is not None and not self.colour:
            raise exc
        out.update(status="incomplete", failed_stage=self.stage)
        if "part_note" in out:
            out["part_note"] = "The requested Part name resolved to a track. Composition did not complete."
        if committed:
            out["written"] = True    # an earlier stage took effect even when the last stage was not submitted
        if self.track_id:
            out["track_id"] = self.track_id
        if exc is not None:
            out["error"] = f"{self.stage}: {exc}"
            if getattr(exc, "request_id", None) is not None:
                out["failed_request_id"] = str(exc.request_id)
            elif current.get("failed_request_id") or current.get("request_id"):
                out["failed_request_id"] = current.get("failed_request_id") or current["request_id"]
        if unknown or partial:
            out.update(do_not_replay=True, automatic_retry_allowed=False)
            if why:
                out["failed_outcome"] = why
            if unknown:
                out.update(result_unknown=True, outcome="unknown")
            elif pending:
                out.update(outcome="applied_pending", receipt_pending=True)
            elif out.get("outcome") == "not_submitted":
                out.pop("outcome")   # applies to the failed stage only
        return out


def _score_only305(omissions):
    return (bool(omissions) and set(omissions) <= {"score_lyric_events", "score_other_events"}
            and all(type(v) is int and v > 0 for v in omissions.values()))


def _score_row305(row):
    # A later failure still has to disclose the source exclusions. An earlier
    # or unrelated incomplete result must never be promoted to success.
    excluded = row.pop("_score_omissions305", None)
    if excluded:
        row.setdefault("events_not_copied", {}).update(excluded)
    if not (excluded or row.get("copy_scope") == "midi"):
        return False
    if (row.get("status", "applied") != "applied" or row.get("failed_stage")
            or row.get("event_values_and_times_verified") is not True
            or not _score_only305(row.get("events_not_copied"))):
        return False
    row.update(copy_scope="midi", events_verified=False)
    return True


def _copy_result16(out):
    """Distinguish applied-but-unverified content from an actual omission.

    Retain 15's status for an unreported interpolation. Batch projections must
    keep that evidence. The creation can have succeeded before filling failed.
    """
    from collections import Counter
    from .aci_errors import receipt

    if not isinstance(out, dict):
        return out
    many = isinstance(out.get("copies"), list)
    stopped = out.get("stopped_at") if many else None
    rows = out["copies"] if many else [out]
    if isinstance(stopped, dict):
        # stopped_at is not a generic receipt envelope. Carry only this write's
        # unresolved evidence, never promote its 'not_submitted' to the series.
        out.update(receipt(stopped).flags())
        for key in ("request_id", "receipt_id", "pending_receipt", "pending_batch", "session_changed"):
            if key in stopped:
                out.setdefault(key, stopped[key])
        rows = [*rows, stopped]

    uncertain = Counter()
    missed = Counter()
    affected = []
    midi_only = []
    uncovered = False
    for index, row in enumerate(rows, 1):
        if _score_row305(row):
            midi_only.append(index)
        elif row.get("events_not_copied"):
            uncovered = True
        gaps = row.get("events_unverified") or {}
        if gaps or row.get("events_not_copied") or row.get("events_verified") is False:
            affected.append(index)
            uncertain.update(gaps)
            omissions = row.get("events_not_copied") or {}
            if omissions.get("score_events") == _SCORE_UNKNOWN304:  # already projected nested receipt
                omissions = dict(omissions)
                del omissions["score_events"]
                omissions[_SCORE_PART304] = 1
            missed.update(omissions)
    if many:
        if uncertain:
            out["events_unverified"] = dict(uncertain)
        if missed:
            out["events_not_copied"] = dict(missed)
        out["events_verified"] = bool(rows) and out.get("status") == "applied" and all(
            x.get("events_verified") is True for x in rows)

    if out.get("status") == "applied" and missed and uncovered:
        # Match part_duplicate.populate's existing coverage failure even if
        # a composite result inconsistently labels a known omission applied.
        out.update(status="incomplete", failed_stage="coverage", events_verified=False,
                   error="A copied Part exists but not all requested content was transferred. "
                         "See events_not_copied. Do not repeat the copy.")
    if out.get("status") == "applied" and midi_only:
        coverage = {"state":"unverified" if uncertain else "midi_only", "scope":"midi",
                    "copy_indices":affected, "score_copy_indices":midi_only, "midi_verified":not uncertain}
        if not many:
            coverage["copied_midi"] = {k:out[k] for k in (
                "new_part_id", "notes_copied", "controls_copied", "lane_events_copied") if k in out}
        out.update(copy_scope="midi", events_verified=False, copy_coverage=coverage, do_not_replay=True, retryable=False)
        out["warning"] = ("MIDI copied. Score events were not copied. See events_not_copied."
                          + (" See events_unverified for unchecked MIDI details." if uncertain else ""))
    elif out.get("status") == "applied" and affected:
        # Values and timings can be verified even when no explicit shape
        # exists. Keep downstream reads/edits and batch references usable.
        out.update(events_verified=False, copy_coverage={"state":"unverified", "copy_indices":affected})
        out.setdefault("warning", "Applied MIDI copy. Some event details could not be verified. "
                       "See events_unverified. Do not repeat the copy.")
    elif out.get("status") != "applied":
        created = (bool(out["copies"]) or bool((stopped or {}).get("new_part_id"))) if many else bool(out.get("new_part_id"))
        if created:
            out.update(do_not_replay=True, retryable=False)
            out["copy_coverage"] = {"state":"incomplete", "copy_indices":affected}
            # Only a stage after an applied creation proves that this
            # Part was made. The user may since have changed or removed it.
            ids = [c["part_id"] for c in out.get("copies", ()) if c.get("part_id")]
            item = stopped if many else out
            coverage = out["copy_coverage"]
            if (item and item.get("new_part_id") and item.get("failed_stage")
                    and item["failed_stage"] not in ("part_create", "source")):
                ids.append(item["new_part_id"])
                counts = None
                if item.get("destination_counts_read"):
                    counts = {key:item.get(key + "_copied") for key in ("notes", "controls", "lane_events")}
                coverage.update(unfinished_part_id=ids[-1], destination_counts=counts,
                                inspect={"tool":"midi_read_notes", "part":ids[-1]})
            if ids:
                coverage.update(created_part_ids=ids, created_part_count=len(ids))
    _score_receipt304(out, [*rows, out] if many else rows, stopped, missed, affected)
    return out


def route(name, studio, only, args, kwargs):
    from .. import facade16 as F
    from .mailbox import BridgeError
    own = {"midi_add_notes": F.midi_add_notes, "midi_compose": F.midi_compose}.get(name)
    part = kwargs.get("part")
    if name == "midi_add_notes":
        # An explicit note-off byte cannot be dropped after making a Part.
        W.check_note_releases(only, args[0] if args else kwargs.get("notes") or ())
    if name == "midi_add_notes" and (part is not None or kwargs.get("track") is None):
        # Only a typed resolution miss from the original snapshot can expand part=<track>.
        # No generic failure (especially an unknown write) may trigger another attempt.
        try:
            return own(studio, only, *args, **kwargs)
        except R.PartNamesTrack as exc:
            if part is None or not exc.track_id:
                raise
            kwargs = dict(kwargs, part=None, track=exc.track_id)
    # phrase482: resolve the full span once, including explicit CCs and repeated notes.
    if name == "midi_add_notes" and (W.G.modern(only) or kwargs.get("controls")):
        return own(studio, only, *args, **kwargs)
    # midi_compose already has the D156 track/Part disambiguation before any write.
    kwargs = dict(kwargs)
    controls = kwargs.pop("controls", None)

    class View(F._View):
        _compose_tracks16 = _ComposeTracks() if name == "midi_compose" else None
        _copy_fields16 = ("control_tick_adjustments", "lane_tick_adjustments", "max_control_tick_error",
                          "control_mapping_source", "copy_time_basis", "absolute_seconds_verified",
                          "max_clock_projection_delta_seconds", "_score_omissions305") if name == "part_duplicate" else ()

    def call(view):
        view.core = _Core(view, only, controls, kwargs.get("channel", 1))
        method = view._midi_compose_inner if name == "midi_compose" else getattr(view, name)
        steps = View._compose_tracks16
        if steps is None:
            out = F._plain(method)(view, *args, **kwargs)
        else:
            try:
                result = F._plain(method)(view, *args, **kwargs)
            except (BridgeError, ValueError, KeyError, TypeError, AttributeError, IndexError) as exc:
                return steps.finish({}, exc)
            out = steps.finish(result)
        if view.core.mixed_notes is not None:
            from ..facade import midi_to_note_name as note_name
            out.update(added=[{**n, "note_name": note_name(n["pitch"])} for n in view.core.mixed_notes], added_truncated=False)
        return _copy_result16(out) if name == "part_duplicate" else out
    return F._run(studio, only, name, call, View)
