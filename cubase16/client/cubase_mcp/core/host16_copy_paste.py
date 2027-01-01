"""Unified project-internal native Copy / Paste / Duplicate / Shared Copy / To Real Copy / Duplicate Tracks on Cubase 16.

Routes ALL project copy/paste/duplicate operations through ONE native bridge engine
(`native_copy_paste_events`, `native_to_real_copy`, `native_clipboard_*`) without touching
the Project Window, clip/track selection, Select Tool, OS clipboard, or UI menu commands.
"""
from __future__ import annotations

import math
import re
from typing import Any

from .mailbox import BridgeError
from .prewrite_refusals import PreWriteRefusal

OP_COPY_PASTE = "native_copy_paste_events"
OP_REAL_COPY = "native_to_real_copy"
OP_CB_COPY = "native_clipboard_copy"
OP_CB_INSPECT = "native_clipboard_inspect"
OP_CB_CLEAR = "native_clipboard_clear"
OP_CB_PASTE = "native_clipboard_paste"

_HEX_REF = re.compile(r"^[0-9a-fA-F]{1,16}$")

_TRACK_KINDS = {
    "MMidiTrackEvent": "midi",
    "MAudioTrackEvent": "audio",
    "MInstrumentTrackEvent": "instrument",
    "MFolderTrack": "folder",
    "MMarkerTrackEvent": "marker",
    "MDrumTrackEvent": "drum",
    "MSamplerTrackEvent": "sampler",
}

_MIDI_PART_TRACK_CLASSES = frozenset({
    "MMidiTrackEvent",
    "MInstrumentTrackEvent",
    "MDrumTrackEvent",
    "MSamplerTrackEvent",
})
_AUDIO_TRACK_CLASSES = frozenset({"MAudioTrackEvent"})


def _project_features(only) -> dict:
    chain = (getattr(only, "status", None) or {}).get("read_chain")
    if isinstance(chain, dict) and isinstance(chain.get("project_features"), dict):
        return chain["project_features"]
    return {}


def has_native_copy_paste(only) -> bool:
    if only is None:
        return False
    flags = _project_features(only)
    if flags.get("native_copy_paste_v1") is True:
        return True
    return OP_COPY_PASTE in (getattr(only, "enabled", None) or ())


def has_native_duplicate_tracks(only) -> bool:
    if only is None:
        return False
    flags = _project_features(only)
    if flags.get("native_duplicate_tracks_v1") is True:
        return True
    return False


def _arg(name: str, pos: int, args: tuple, kwargs: dict, default=None):
    return args[pos] if len(args) > pos else kwargs.get(name, default)


def available(only, name: str, args: tuple, kwargs: dict) -> bool:
    if not has_native_copy_paste(only):
        return False
    if name == "project_copy_paste":
        return True
    if name == "part_duplicate":
        # Preserve legacy Python note-filtering path ONLY when caller explicitly strips CCs (include_controls=False).
        include_controls = kwargs.get("include_controls", True)
        return include_controls is not False
    if name == "part_edit":
        action = _arg("action", 1, args, kwargs)
        return action in ("duplicate_shared", "to_real_copy")
    if name == "track_organize":
        action = _arg("action", 0, args, kwargs)
        return action == "duplicate_tracks" and has_native_duplicate_tracks(only)
    if name == "audio_event_edit":
        action = _arg("action", 1, args, kwargs)
        return action == "duplicate" and kwargs.get("target_track") is not None
    return False


def route(name: str, studio, only, args: tuple, kwargs: dict):
    from .. import facade16 as F16

    if name == "part_duplicate":
        return F16._with_session(
            studio, only, name,
            lambda s: _part_duplicate_native(studio, s, *args, **kwargs),
        )
    if name == "part_edit":
        return F16._with_session(
            studio, only, name,
            lambda s: _part_edit_native(studio, s, *args, **kwargs),
        )
    if name == "track_organize":
        return F16._with_session(
            studio, only, name,
            lambda s: _duplicate_tracks_native(studio, s, *args, **kwargs),
        )
    if name == "audio_event_edit":
        return F16._with_session(
            studio, only, name,
            lambda s: _audio_event_duplicate_cross_track(studio, s, *args, **kwargs),
        )
    if name == "project_copy_paste":
        return F16._with_session(
            studio, only, name,
            lambda s: _project_copy_paste_native(studio, s, *args, **kwargs),
        )
    raise BridgeError(f"Unexpected native copy/paste route: {name}", outcome="not_submitted")


# ── Shared resolution & wire helpers ──

def _strip_ref(project, value: str) -> str | None:
    if not isinstance(value, str):
        return None
    s = value.strip()
    if s.startswith(project.id + "."):
        s = s[len(project.id) + 1:]
    if _HEX_REF.fullmatch(s) and int(s, 16) != 0:
        return s.lower()
    return None


def _full_id(project, ref: str | None) -> str | None:
    if not isinstance(ref, str) or not _HEX_REF.fullmatch(ref) or int(ref, 16) == 0:
        return None
    return f"{project.id}.{ref.lower()}"


def _encode_name_hex(name: str | None) -> str:
    if not name:
        return ""
    raw = str(name).encode("utf-8")
    if len(raw) > 512:
        raise ValueError("Part/object name exceeds 512 UTF-8 bytes.")
    return raw.hex()


def _format_sec(val: float) -> str:
    if not isinstance(val, (int, float)) or not math.isfinite(float(val)) or float(val) < 0.0:
        raise ValueError(f"Timeline position must be finite non-negative seconds, got {val!r}.")
    return f"{float(val):.12g}"


def _read_tree_nodes(session, project) -> list[dict]:
    from .host import checked, track_rows_wire
    from .host16_context import _bound

    rows = checked(session, track_rows_wire(project, "all"))
    if not _bound(project, rows):
        raise BridgeError("Active project changed while reading project tree.", outcome="not_submitted")
    return rows.get("nodes") or []


def _index_nodes(project, nodes: list[dict]):
    tracks: dict[str, dict] = {}
    parts: dict[str, dict] = {}
    audio_events: dict[str, dict] = {}
    markers: dict[str, dict] = {}
    for n in nodes:
        ref = str(n.get("event_ref") or "").lower()
        if not ref or not _HEX_REF.fullmatch(ref):
            continue
        cls = n.get("native_concrete_class") or ""
        kind = n.get("kind") or ""
        if cls in _TRACK_KINDS or kind == "track" or cls.endswith("TrackEvent") or cls == "MFolderTrack":
            tracks[ref] = n
        elif cls in ("MMidiPartEvent", "MAudioPartEvent"):
            parts[ref] = n
        elif cls == "MAudioEvent":
            audio_events[ref] = n
        elif cls in ("MMarkerEvent", "MRangeMarkerEvent"):
            markers[ref] = n
    return tracks, parts, audio_events, markers


def _resolve_track_ref(project, tracks: dict[str, dict], spec: str, allowed_classes: set[str] | frozenset[str] | None = None) -> tuple[str, dict]:
    ref = _strip_ref(project, spec)
    if ref and ref in tracks:
        node = tracks[ref]
        if allowed_classes and (node.get("native_concrete_class") or "") not in allowed_classes:
            raise ValueError(
                f"Track {project.id}.{ref} ({node.get('native_concrete_class')}) is not compatible with this copy target."
            )
        return ref, node
    # Name lookup
    target_lower = spec.strip().casefold()
    hits = [
        (r, n) for r, n in tracks.items()
        if (n.get("name") or "").strip().casefold() == target_lower
        and (not allowed_classes or (n.get("native_concrete_class") or "") in allowed_classes)
    ]
    if len(hits) == 1:
        return hits[0]
    if len(hits) > 1:
        raise ValueError(f"Track name {spec!r} matches {len(hits)} tracks; pass an exact track ID.")
    raise ValueError(f"Track {spec!r} not found in the active project.")


def _resolve_part_node(session, project, nodes: list[dict], parts: dict[str, dict], spec: str | None) -> tuple[str, dict]:
    if spec is None or spec == "@selected":
        from .host import midi_parts, selected_clips
        def selected_clip(n):
            flag = "part_selected" if n.get("native_concrete_class") == "MMidiPartEvent" else "clip_selected"
            return n.get(flag, n.get("selected")) is True

        selected_parts = [r for r, n in parts.items() if selected_clip(n)]
        other_selected = [
            n for n in nodes
            if selected_clip(n)
            and (n.get("kind") or "") != "track"
            and (n.get("native_concrete_class") or "") not in _TRACK_KINDS
            and not (n.get("native_concrete_class") or "").endswith("TrackEvent")
            and (n.get("native_concrete_class") or "") != "MFolderTrack"
            and (n.get("native_concrete_class") or "") not in ("MMidiPartEvent", "MAudioPartEvent")
        ]
        if len(selected_parts) == 1 and not other_selected:
            r = selected_parts[0]
            return r, parts[r]
        if len(selected_parts) > 1 or (selected_parts and other_selected):
            raise BridgeError("Select exactly one MIDI or Audio Part (no other clips selected), or specify its ID.", outcome="not_submitted")
        sel_rows = {"nodes": nodes, "expected_pid": project.pid, "active_root": project.root}
        mp = midi_parts(sel_rows, project)
        picked, other = selected_clips(session, mp, {}, project)
        if picked and len(picked) == 1 and other == []:
            r = _strip_ref(project, picked[0])
            if r and r in parts:
                return r, parts[r]
        raise BridgeError("Select exactly one MIDI or Audio Part, or specify its ID.", outcome="not_submitted")

    ref = _strip_ref(project, spec)
    if ref and ref in parts:
        return ref, parts[ref]
    target_lower = spec.strip().casefold()
    hits = [(r, n) for r, n in parts.items() if (n.get("name") or "").strip().casefold() == target_lower]
    if len(hits) == 1:
        return hits[0]
    if len(hits) > 1:
        raise ValueError(f"Part name {spec!r} matches {len(hits)} parts; pass an exact part ID.")
    raise ValueError(f"Part {spec!r} not found in the active project.")


def _read_axis(session, project):
    from .repeat import TimeAxis
    from ..facade import read_grid_and_tempo

    grid, tempo = read_grid_and_tempo(session, project)
    return grid, tempo, TimeAxis(grid, tempo)


def _spec_to_seconds(spec: Any, session, project, grid=None, tempo=None, axis=None) -> tuple[float, Any, Any, Any]:
    """Convert any PositionSpec / ProjectPositionSpec / float seconds to exact project seconds."""
    if isinstance(spec, (int, float)) and not isinstance(spec, bool):
        val = float(spec)
        if not math.isfinite(val) or val < 0.0:
            raise ValueError(f"Position must be finite non-negative seconds, got {spec!r}.")
        return val, grid, tempo, axis

    if isinstance(spec, str):
        s = spec.strip()
        m = re.fullmatch(r"([+]?(?:\d+(?:\.\d*)?|\.\d+))\s*s(?:ec(?:ond)?s?)?", s, re.I)
        if m:
            return float(m.group(1)), grid, tempo, axis
    if isinstance(spec, dict) and set(spec.keys()) == {"seconds"}:
        val = float(spec["seconds"])
        if not math.isfinite(val) or val < 0.0:
            raise ValueError(f"Position seconds must be finite non-negative, got {spec!r}.")
        return val, grid, tempo, axis

    if grid is None or tempo is None or axis is None:
        grid, tempo, axis = _read_axis(session, project)
    from ..facade import parse_position
    from ..musical_notation import ProjectSeconds
    from .music import resolve_tick

    parsed = parse_position(spec, allow_seconds=True)
    if isinstance(parsed, ProjectSeconds):
        sec = float(parsed.project_seconds)
    else:
        tick = resolve_tick(parsed, grid)
        if tempo is None:
            raise BridgeError("Tempo map unavailable to convert musical position to project seconds.", outcome="not_submitted")
        sec = float(tempo.tick_to_seconds(float(tick)))
    if not math.isfinite(sec) or sec < 0.0:
        raise ValueError(f"Resolved position {spec!r} -> invalid seconds {sec!r}.")
    return sec, grid, tempo, axis


def _send_native(session, project, wire: str, *, writes: bool, level: int = 11, checkpoint=None) -> dict:
    from . import host16_outcomes as O
    from .host16_contract import executed

    op = wire.partition(":")[0]
    if writes:
        session.turn.check_write()
    if level > 0:
        session.ladder.ensure(level)
    try:
        reply = session.ladder.send(wire, writes=writes, checkpoint=checkpoint, allow_raise=False)
    except PreWriteRefusal as exc:
        reply = dict(exc.reply) if isinstance(exc.reply, dict) else {}
        reply.setdefault("ok", False)
        reply.setdefault("error", str(exc))
        reply.setdefault("id", getattr(exc, "request_id", None))
        if not exc.reply:
            reply.update(submitted=False, outcome="not_submitted")
    except BridgeError as exc:
        if exc.outcome == "not_submitted":
            reply = {"ok": False, "id": exc.request_id, "error": str(exc), "submitted": False, "outcome": "not_submitted"}
        else:
            if writes:
                session.turn.hold(op, {"id": exc.request_id, "error": str(exc), "result_unknown": True})
            raise
    if writes and (reply.get("submitted") is True or executed(reply)):
        session.turn.mutated = True
    if writes and O.uncertain(reply):
        session.turn.hold(op, reply)
    return reply


def _not_submitted_reply(reply: dict) -> bool:
    from . import host16_outcomes as O
    from .host16_contract import executed

    return (
        reply.get("ok") is False
        and reply.get("submitted") is False
        and not executed(reply)
        and not O.uncertain(reply)
    )


def _measure_items_native(session, project, item_pairs: list[tuple[str, str]], checkpoint=None) -> dict:
    """Read exact native start/end/anchor/offset seconds via peek=1 without modifying the project clipboard."""
    segs = [f"src={sr},part={pr},sec=keep" for sr, pr in item_pairs]
    wire = f"{OP_CB_COPY}:{project.wire}:mode=0:peek=1:items={';'.join(segs)}"
    return _send_native(session, project, wire, writes=False, level=11, checkpoint=checkpoint)


# ── 1. Native part_duplicate (MIDI Parts AND Audio Parts, ONE Undo step!) ──

def _part_duplicate_native(
    studio,
    session,
    source_part: str | None = None,
    start: Any = None,
    *,
    target_track: str | None = None,
    name: str | None = None,
    include_controls: bool = True,
    allow_overlap: bool = True,
    repeat: Any = None,
    checkpoint=None,
) -> dict:
    from .batch_scope import fresh_reads
    from .host import active_project
    from .repeat import Repeat, parse_length, placements, placements_seconds

    if include_controls is False:
        raise ValueError("Internal routing invariant: include_controls=False should use legacy path.")
    if isinstance(repeat, dict):
        repeat = Repeat.model_validate(repeat)

    with fresh_reads():
        project = active_project(session)
        nodes = _read_tree_nodes(session, project)
        tracks, parts, _, _ = _index_nodes(project, nodes)
        src_ref, src_node = _resolve_part_node(session, project, nodes, parts, source_part)
        src_cls = src_node.get("native_concrete_class") or ""
        is_midi = src_cls == "MMidiPartEvent"
        allowed_dst = _MIDI_PART_TRACK_CLASSES if is_midi else _AUDIO_TRACK_CLASSES
        src_track_ref = str(src_node.get("parent_event_ref") or "").lower()
        if target_track is not None:
            dst_track_ref, _ = _resolve_track_ref(project, tracks, target_track, allowed_dst)
        else:
            dst_track_ref = src_track_ref

        # Build list of target seconds (or "after" if neither start nor repeat given)
        grid = tempo = axis = None
        target_secs: list[float | str] = []
        many_requested = repeat is not None or isinstance(start, list)
        ignored_repeat = isinstance(start, list) and repeat is not None
        if ignored_repeat:
            repeat = None

        if repeat is not None:
            grid, tempo, axis = _read_axis(session, project)
            if start is None:
                # Start one step after source start (works for BOTH MIDI Parts and Audio Parts!)
                cap = _measure_items_native(session, project, [(src_ref, "0")], checkpoint=checkpoint)
                cb_items = cap.get("items") or []
                if cap.get("ok") is not True or not cb_items or cb_items[0].get("start_seconds") is None:
                    raise BridgeError(
                        cap.get("error") or "Could not measure source Part start for repeat placement.",
                        outcome="not_submitted",
                    )
                first_sec = float(cb_items[0]["start_seconds"])
                first_tick = float(tempo.seconds_to_tick(first_sec))
                skip_first = True
            else:
                first_spec = start
                first_sec, grid, tempo, axis = _spec_to_seconds(first_spec, session, project, grid, tempo, axis)
                first_tick = float(tempo.seconds_to_tick(first_sec))
                skip_first = False
            step = parse_length(repeat.every)
            until_tick = None
            if repeat.until is not None:
                usec, grid, tempo, axis = _spec_to_seconds(repeat.until, session, project, grid, tempo, axis)
                until_tick = float(tempo.seconds_to_tick(usec))
            if step.unit == "s":
                first_s = float(tempo.tick_to_seconds(first_tick))
                until_s = float(tempo.tick_to_seconds(until_tick)) if until_tick is not None else None
                target_secs = list(placements_seconds(first_s, step.amount, count=repeat.count, until=until_s, skip_first=skip_first))
            else:
                ticks = placements(axis, first_tick, repeat.every, count=repeat.count, until=until_tick, skip_first=skip_first)
                target_secs = [float(tempo.tick_to_seconds(t)) for t in ticks]
        elif isinstance(start, list):
            if not start:
                raise ValueError("start list must not be empty.")
            for sp in start:
                sec, grid, tempo, axis = _spec_to_seconds(sp, session, project, grid, tempo, axis)
                target_secs.append(sec)
        elif start is not None:
            sec, grid, tempo, axis = _spec_to_seconds(start, session, project, grid, tempo, axis)
            target_secs = [sec]
        else:
            target_secs = ["after"]

        # Optional overlap pre-check when allow_overlap=False (works for BOTH MIDI Parts and Audio Parts, including start=None / "after"!)
        if not allow_overlap:
            dst_parts = [
                (r, n) for r, n in parts.items()
                if str(n.get("parent_event_ref") or "").lower() == dst_track_ref
                and n.get("native_concrete_class") == src_cls
            ]
            measure_refs = [src_ref] + [r for r, _ in dst_parts if r != src_ref]
            cap = _measure_items_native(session, project, [(r, "0") for r in measure_refs], checkpoint=checkpoint)
            measured = cap.get("items") or []
            if cap.get("ok") is not True or len(measured) != len(measure_refs):
                raise BridgeError(
                    cap.get("error") or "Could not verify destination track Part bounds for allow_overlap=false. Nothing created.",
                    outcome="not_submitted",
                )
            src_s0 = float(measured[0]["start_seconds"])
            src_s1 = float(measured[0]["end_seconds"])
            src_len_s = max(0.0, src_s1 - src_s0)
            resolved_target_secs = [src_s1 if ts == "after" else float(ts) for ts in target_secs]
            existing_spans = []
            for idx_e, r in enumerate(measure_refs):
                if r == src_ref and dst_track_ref != src_track_ref:
                    continue
                ea = float(measured[idx_e]["start_seconds"])
                eb_s = float(measured[idx_e]["end_seconds"])
                existing_spans.append((ea, eb_s, r))
            for ts in resolved_target_secs:
                for ea, eb_s, er in existing_spans:
                    if ts < eb_s - 1e-6 and ts + src_len_s > ea + 1e-6:
                        return {
                            "status": "refused",
                            "outcome": "not_submitted",
                            "submitted": False,
                            "source_part_id": f"{project.id}.{src_ref}",
                            "target_track_id": f"{project.id}.{dst_track_ref}",
                            "error": f"Overlap detected with existing Part {project.id}.{er} and allow_overlap=false. Nothing created.",
                        }
            # Pairwise overlap check across multiple requested placements
            ordered_ts = sorted(resolved_target_secs)
            for i in range(len(ordered_ts) - 1):
                if ordered_ts[i + 1] < ordered_ts[i] + src_len_s - 1e-6:
                    return {
                        "status": "refused",
                        "outcome": "not_submitted",
                        "submitted": False,
                        "source_part_id": f"{project.id}.{src_ref}",
                        "target_track_id": f"{project.id}.{dst_track_ref}",
                        "error": "Requested copy placements overlap each other and allow_overlap=false. Nothing created.",
                    }

        name_hex = _encode_name_hex(name)
        item_segs = []
        for ts in target_secs:
            sec_str = ts if isinstance(ts, str) else _format_sec(ts)
            seg = f"src={src_ref},dst={dst_track_ref},sec={sec_str}"
            if name_hex:
                seg += f",name={name_hex}"
            item_segs.append(seg)
        wire = f"{OP_COPY_PASTE}:{project.wire}:mode=0:items={';'.join(item_segs)}"

    reply = _send_native(session, project, wire, writes=True, level=11, checkpoint=checkpoint)
    if _not_submitted_reply(reply):
        return {
            "status": "incomplete",
            "outcome": "not_submitted",
            "submitted": False,
            "source_part_id": f"{project.id}.{src_ref}",
            "target_track_id": f"{project.id}.{dst_track_ref}",
            "error": reply.get("error") or "Native part copy was not submitted.",
            "detail": reply.get("detail"),
            "request_id": str(reply["id"]) if reply.get("id") is not None else None,
        }
    if reply.get("ok") is not True or reply.get("effect_verified") is not True:
        return {
            "status": "incomplete",
            "outcome": reply.get("outcome") or "unknown",
            "submitted": reply.get("submitted"),
            "effect_verified": False,
            "result_unknown": bool(reply.get("result_unknown", True)),
            "do_not_replay": True,
            "automatic_retry_allowed": False,
            "source_part_id": f"{project.id}.{src_ref}",
            "target_track_id": f"{project.id}.{dst_track_ref}",
            "error": reply.get("error") or "Native part copy could not be verified.",
            "request_id": str(reply["id"]) if reply.get("id") is not None else None,
        }

    created = reply.get("created") or []
    copies_out = []
    for c in created:
        cid = _full_id(project, c.get("ref"))
        row = {
            "part_id": cid,
            "new_part_id": cid,
            "kind": c.get("kind"),
            "target_track_id": f"{project.id}.{dst_track_ref}",
            "start_seconds": c.get("start_seconds"),
            "end_seconds": c.get("end_seconds"),
            "shared_with_source": False,
        }
        if grid is not None and tempo is not None and c.get("start_seconds") is not None:
            from ..musical_notation import format_tick_position
            row["start_position"] = format_tick_position(grid, tempo.seconds_to_tick(float(c["start_seconds"])))["formatted"]
            if c.get("end_seconds") is not None:
                row["end_position"] = format_tick_position(grid, tempo.seconds_to_tick(float(c["end_seconds"])))["formatted"]
        copies_out.append(row)

    base = {
        "ok": True,
        "status": "applied",
        "outcome": "applied",
        "submitted": True,
        "effect_verified": True,
        "native_project_internal": True,
        "method": "native_clone",
        "one_host_undo_step": bool(reply.get("one_host_undo_step")),
        "history_ownership": bool(reply.get("history_ownership")),
        "project_id": project.id,
        "source_part_id": f"{project.id}.{src_ref}",
        "target_track_id": f"{project.id}.{dst_track_ref}",
        "part_kind": "midi_part" if is_midi else "audio_part",
        "request_id": str(reply["id"]) if reply.get("id") is not None else None,
    }
    if ignored_repeat:
        base["note"] = "repeat was ignored: the start list names every copy."
    if many_requested or len(copies_out) != 1:
        base.update(
            count=len(copies_out),
            copies=copies_out,
            part_ids=[x["part_id"] for x in copies_out],
        )
        if copies_out:
            base["part_id"] = copies_out[0]["part_id"]
            base["new_part_id"] = copies_out[0]["part_id"]
    else:
        one = copies_out[0]
        base.update(
            part_id=one["part_id"],
            new_part_id=one["part_id"],
            start_seconds=one.get("start_seconds"),
            end_seconds=one.get("end_seconds"),
        )
        if "start_position" in one:
            base["start_position"] = one["start_position"]
        if "end_position" in one:
            base["end_position"] = one["end_position"]
    return base


# ── 2. Native part_edit(action="duplicate_shared" | "to_real_copy") — ZERO UI / ZERO selection! ──

def _part_edit_native(
    studio,
    session,
    part: str | None = None,
    action: str | None = None,
    position: Any = None,
    *,
    crossing_note_policy: str | None = None,
    target_track: str | None = None,
    checkpoint=None,
) -> dict:
    from .batch_scope import fresh_reads
    from .host import active_project

    if crossing_note_policy is not None:
        raise ValueError("crossing_note_policy is only valid for action='split'.")
    if action == "to_real_copy" and position is not None:
        raise ValueError("Omit position for action='to_real_copy'.")

    with fresh_reads():
        project = active_project(session)
        nodes = _read_tree_nodes(session, project)
        tracks, parts, _, _ = _index_nodes(project, nodes)
        src_ref, src_node = _resolve_part_node(session, project, nodes, parts, part)
        src_cls = src_node.get("native_concrete_class") or ""
        is_midi = src_cls == "MMidiPartEvent"
        src_id = f"{project.id}.{src_ref}"

        if action == "duplicate_shared":
            allowed_dst = _MIDI_PART_TRACK_CLASSES if is_midi else _AUDIO_TRACK_CLASSES
            src_track_ref = str(src_node.get("parent_event_ref") or "").lower()
            if target_track is not None:
                dst_track_ref, _ = _resolve_track_ref(project, tracks, target_track, allowed_dst)
            else:
                dst_track_ref = src_track_ref
            if position is not None:
                sec, _, _, _ = _spec_to_seconds(position, session, project)
                sec_str = _format_sec(sec)
            else:
                sec_str = "after"
            wire = f"{OP_COPY_PASTE}:{project.wire}:mode=2:items=src={src_ref},dst={dst_track_ref},sec={sec_str}"
        else:
            wire = f"{OP_REAL_COPY}:{project.wire}:parts={src_ref}"

    reply = _send_native(session, project, wire, writes=True, level=11, checkpoint=checkpoint)
    rid = str(reply["id"]) if reply.get("id") is not None else None

    if _not_submitted_reply(reply):
        return {
            "ok": False,
            "status": "incomplete",
            "outcome": "not_submitted",
            "submitted": False,
            "command_submitted": False,
            "action": action,
            "project_id": project.id,
            "source_part_id": src_id,
            "result_part_id": None,
            "native_project_internal": True,
            "error": reply.get("error") or "Native operation not submitted.",
            "detail": reply.get("detail"),
            "request_id": rid,
        }

    if reply.get("ok") is not True or reply.get("effect_verified") is not True:
        return {
            "ok": False,
            "status": "incomplete",
            "outcome": reply.get("outcome") or "unknown",
            "submitted": reply.get("submitted"),
            "effect_verified": False,
            "result_unknown": bool(reply.get("result_unknown", True)),
            "do_not_replay": True,
            "automatic_retry_allowed": False,
            "action": action,
            "project_id": project.id,
            "source_part_id": src_id,
            "result_part_id": None,
            "native_project_internal": True,
            "error": reply.get("error") or "Native operation could not be verified.",
            "request_id": rid,
        }

    if action == "duplicate_shared":
        row = (reply.get("created") or [{}])[0]
        new_id = _full_id(project, row.get("ref"))
        before_ids = [_full_id(project, r) for r in (row.get("before_cohort_refs") or [])]
        after_ids = [_full_id(project, r) for r in (row.get("after_cohort_refs") or [])]
        return {
            "ok": True,
            "status": "applied",
            "outcome": "applied",
            "submitted": True,
            "command_submitted": True,
            "effect_verified": True,
            "native_project_internal": True,
            "action": "duplicate_shared",
            "project_id": project.id,
            "source_part_id": src_id,
            "result_part_id": new_id,
            "part_id": new_id,
            "new_part_id": new_id,
            "start_seconds": row.get("start_seconds"),
            "end_seconds": row.get("end_seconds"),
            "shared_with_source": bool(row.get("shared_with_source", True)),
            "before_cohort_part_ids": [x for x in before_ids if x],
            "after_cohort_part_ids": [x for x in after_ids if x],
            "one_host_undo_step": bool(reply.get("one_host_undo_step")),
            "history_ownership": bool(reply.get("history_ownership")),
            "request_id": rid,
        }

    # action == "to_real_copy"
    state = reply.get("outcome") or "applied"
    row = (reply.get("parts") or [{}])[0]
    before_ids = [_full_id(project, r) for r in (row.get("before_cohort_refs") or [])]
    after_ids = [_full_id(project, r) for r in (row.get("after_cohort_refs") or [])]
    return {
        "ok": True,
        "status": state,
        "outcome": state,
        "submitted": state == "applied",
        "command_submitted": state == "applied",
        "effect_verified": True,
        "native_project_internal": True,
        "action": "to_real_copy",
        "project_id": project.id,
        "source_part_id": src_id,
        "result_part_id": src_id,
        "part_id": src_id,
        "before_cohort_part_ids": [x for x in before_ids if x],
        "after_cohort_part_ids": [x for x in after_ids if x],
        "one_host_undo_step": bool(reply.get("one_host_undo_step")),
        "history_ownership": bool(reply.get("history_ownership")),
        "request_id": rid,
    }


# ── 3. Native track_organize(action="duplicate_tracks") — ZERO selection / ZERO Project|Duplicate Tracks! ──

def _duplicate_tracks_native(
    studio,
    session,
    action: str = "duplicate_tracks",
    *,
    track: str | None = None,
    tracks: list[str] | None = None,
    scope: str | None = None,
    target_folder: str | None = None,
    checkpoint=None,
    **other,
) -> dict:
    from .batch_scope import fresh_reads
    from .host import active_project

    invalid = [k for k, v in other.items() if v is not None]
    if invalid:
        raise ValueError(f"duplicate_tracks takes track, tracks, scope or target_folder. Unexpected: {', '.join(invalid)}.")

    with fresh_reads():
        project = active_project(session)
        nodes = _read_tree_nodes(session, project)
        track_map, _, _, _ = _index_nodes(project, nodes)

        if scope is not None and scope not in ("selection", "selected", "tracks"):
            raise ValueError(f"duplicate_tracks does not accept scope={scope!r}. Use track, tracks, or scope='selection'.")

        raw_list = list(tracks) if tracks else []
        if track is not None:
            raw_list = [track, *raw_list]
        sel_tokens = [x for x in raw_list if isinstance(x, str) and x.strip().casefold() == "@selected"]
        if sel_tokens and len(sel_tokens) != len(raw_list):
            raise ValueError("Do not mix '@selected' with explicit track IDs or names in duplicate_tracks.")
        use_selection = (
            scope in ("selection", "selected")
            or (not raw_list)
            or bool(sel_tokens)
        )
        if scope in ("selection", "selected") and raw_list and not sel_tokens:
            raise ValueError("Omit track/tracks when using scope='selection'.")

        refs: list[str] = []
        if use_selection:
            refs = [r for r, n in track_map.items() if n.get("selected") is True]
            if not refs:
                raise ValueError("Choose track, tracks, or select tracks in Cubase.")
        else:
            seen = set()
            for spec in raw_list:
                r, _ = _resolve_track_ref(project, track_map, spec, set(_TRACK_KINDS.keys()))
                if r not in seen:
                    seen.add(r)
                    refs.append(r)

        for r in refs:
            cls = track_map[r].get("native_concrete_class") or ""
            if cls not in _TRACK_KINDS:
                raise ValueError(f"Track {project.id}.{r} ({cls}) does not support native duplication.")

        dst_ref = "0"
        if target_folder is not None:
            dst_ref, _ = _resolve_track_ref(project, track_map, target_folder, {"MFolderTrack"})

        segs = [f"src={r},dst={dst_ref},sec=keep" for r in refs]
        wire = f"{OP_COPY_PASTE}:{project.wire}:mode=0:items={';'.join(segs)}"

    reply = _send_native(session, project, wire, writes=True, level=12, checkpoint=checkpoint)
    rid = str(reply["id"]) if reply.get("id") is not None else None
    req_ids = [f"{project.id}.{r}" for r in refs]

    if _not_submitted_reply(reply):
        return {
            "action": "duplicate_tracks",
            "project_id": project.id,
            "requested_track_ids": req_ids,
            "status": "incomplete",
            "outcome": "not_submitted",
            "submitted": False,
            "native_project_internal": True,
            "error": reply.get("error") or "Native track duplication was not submitted.",
            "request_id": rid,
        }
    if reply.get("ok") is not True or reply.get("effect_verified") is not True:
        return {
            "action": "duplicate_tracks",
            "project_id": project.id,
            "requested_track_ids": req_ids,
            "status": "incomplete",
            "outcome": reply.get("outcome") or "unknown",
            "submitted": reply.get("submitted"),
            "effect_verified": False,
            "result_unknown": bool(reply.get("result_unknown", True)),
            "do_not_replay": True,
            "automatic_retry_allowed": False,
            "native_project_internal": True,
            "error": reply.get("error") or "Native track duplication could not be verified.",
            "request_id": rid,
        }

    # Read back names of newly created tracks
    detail_error = None
    try:
        with fresh_reads():
            after_nodes = _read_tree_nodes(session, project)
            after_tracks, _, _, _ = _index_nodes(project, after_nodes)
    except BridgeError as exc:
        after_tracks = {}
        detail_error = str(exc)

    rows_out = []
    for c in reply.get("created") or []:
        new_ref = str(c.get("ref") or "").lower()
        src_ref = str(c.get("source_ref") or "").lower()
        tnode = after_tracks.get(new_ref) or {}
        cls = tnode.get("native_concrete_class") or ""
        parent_ref = str(tnode.get("parent_event_ref") or "").lower()
        full_new = f"{project.id}.{new_ref}"
        rows_out.append({
            "id": full_new,
            "track_id": full_new,
            "name": tnode.get("name"),
            "track_kind": _TRACK_KINDS.get(cls, str(c.get("kind") or "track").removesuffix("_track")),
            "source_track_id": f"{project.id}.{src_ref}" if src_ref else None,
            "parent_track_id": f"{project.id}.{parent_ref}" if parent_ref and parent_ref in after_tracks else None,
        })

    return {
        "ok": True,
        "action": "duplicate_tracks",
        "project_id": project.id,
        "status": "applied",
        "outcome": "tracks_duplicated",
        "submitted": True,
        "executed": True,
        "effect_verified": True,
        "native_project_internal": True,
        "requested_track_ids": req_ids,
        "source_track_ids": req_ids,
        "track_ids": [r["track_id"] for r in rows_out],
        "tracks": rows_out,
        "source_map_complete": (len(rows_out) == len(refs) and
                                {r["source_track_id"] for r in rows_out} == set(req_ids)),
        "track_delta_observed": len(rows_out) == len(refs) and all(
            r.get("ref") in after_tracks and r.get("ref") not in track_map
            for r in reply.get("created") or []),
        **({"track_detail_error": detail_error, "do_not_replay": True} if detail_error else {}),
        "one_host_undo_step": bool(reply.get("one_host_undo_step")),
        "history_ownership": bool(reply.get("history_ownership")),
        "request_id": rid,
    }


# ── 4. Cross-track audio_event_edit(action="duplicate", target_track=...) ──

def _checked_copy_peek(cap, expected):
    items = cap.get("items") or []
    refs = [(str(it.get("ref")).lower(), str(it.get("part_ref") or "0").lower()) for it in items]
    if (cap.get("ok") is not True or not items or refs != expected
            or cap.get("anchor_seconds") is None or any(
                it.get(k) is None for it in items for k in ("start_seconds", "end_seconds", "offset_seconds"))):
        raise BridgeError(cap.get("error") or "Could not measure the full source group. Nothing written.",
                          outcome="not_submitted")
    return items


def _audio_event_duplicate_cross_track(
    studio,
    session,
    event: str | list[str],
    action: str = "duplicate",
    position: Any = None,
    *,
    target_track: str | None = None,
    repeat: Any = None,
    checkpoint=None,
    **other,
) -> dict:
    from .batch_scope import fresh_reads
    from .host import active_project
    from .repeat import Repeat, parse_length, placements, placements_seconds

    invalid = [k for k, v in other.items() if v is not None]
    if invalid:
        raise ValueError(
            f"audio_event_edit(action='duplicate', target_track=...) does not accept: {', '.join(invalid)}."
        )
    if isinstance(repeat, dict):
        repeat = Repeat.model_validate(repeat)
    ev_list = [event] if isinstance(event, str) else list(event)
    if not ev_list:
        raise ValueError("Provide at least one audio event ID to duplicate.")

    with fresh_reads():
        project = active_project(session)
        nodes = _read_tree_nodes(session, project)
        tracks, _, audio_events, _ = _index_nodes(project, nodes)
        dst_ref, _ = _resolve_track_ref(project, tracks, target_track, _AUDIO_TRACK_CLASSES)
        if event == "@selected":
            ev_list = [r for r, n in audio_events.items() if n.get("clip_selected") is True]
            if not ev_list:
                raise ValueError("Choose audio events or pass explicit event IDs.")
        src_refs = []
        name_nodes = None
        for sp in ev_list:
            r = _strip_ref(project, sp)
            if (r not in audio_events and isinstance(sp, str) and sp and sp != "@selected"
                    and not sp.startswith(project.id + ".")):
                if name_nodes is None:
                    name_nodes = [dict(n) for n in audio_events.values()]
                session.audio.fill_display_names(sp, name_nodes, checkpoint)
                r = studio._match_audio_event(project, sp, name_nodes)[1]
            if not r or r not in audio_events:
                raise ValueError(f"Audio event {sp!r} not found in the active project.")
            src_refs.append(r)

        grid = tempo = axis = None
        target_secs: list[float | str] = []
        per_source = None
        placement_note = None
        if (len(src_refs) > 1 and (position is not None or repeat is not None)
                or repeat is not None and (position is None or isinstance(position, list))):
            from ..musical_notation import ProjectSeconds
            sources = [(r, "0") for r in src_refs]
            cap = _measure_items_native(session, project, sources, checkpoint=checkpoint)
            measured = _checked_copy_peek(cap, sources)
            members = [(None, r, None, float(m["start_seconds"])) for r, m in zip(src_refs, measured)]
            first = min(m[3] for m in members)
            grid, tempo, axis = _read_axis(session, project)
            positions = None
            if position is not None:
                specs = position if isinstance(position, list) else [position]
                positions = [ProjectSeconds(project_seconds=_spec_to_seconds(
                    p, session, project, grid, tempo, axis)[0]) for p in specs]
            anchors = studio._group_anchor_seconds(session, project, grid, tempo, first, positions, repeat)
            # Same existing same-track rule in facade16_audio._duplicate_group.
            if repeat is None and isinstance(position, list) and len(anchors) == len(members) >= 3:
                low = min(anchors)
                if all(abs((a - low) - (m - first)) <= 0.025
                       for a, m in zip(sorted(anchors), sorted(m[3] for m in members))):
                    anchors = [low]
                    placement_note = "Positions matched the source offsets. Copied the group once to its first anchor."
            per_source = studio._group_member_seconds(session, project, tempo, first, anchors, members, repeat)
        elif repeat is not None:
            first_spec = position[0] if isinstance(position, list) else position
            first_s, grid, tempo, axis = _spec_to_seconds(first_spec, session, project, grid, tempo, axis)
            step = parse_length(repeat.every)
            until_s = None
            if repeat.until is not None:
                until_s, grid, tempo, axis = _spec_to_seconds(repeat.until, session, project, grid, tempo, axis)
            if step.unit == "s":
                target_secs = list(placements_seconds(first_s, step.amount, count=repeat.count, until=until_s))
            else:
                if grid is None or tempo is None:
                    grid, tempo, axis = _read_axis(session, project)
                first_t = float(tempo.seconds_to_tick(first_s))
                until_t = float(tempo.seconds_to_tick(until_s)) if until_s is not None else None
                target_secs = [float(tempo.tick_to_seconds(t)) for t in placements(axis, first_t, repeat.every, count=repeat.count, until=until_t)]
        elif isinstance(position, list):
            for p in position:
                s, grid, tempo, axis = _spec_to_seconds(p, session, project, grid, tempo, axis)
                target_secs.append(s)
        elif position is not None:
            s, grid, tempo, axis = _spec_to_seconds(position, session, project, grid, tempo, axis)
            target_secs = [s]
        else:
            target_secs = ["keep"]

        segs = []
        for index, sr in enumerate(src_refs):
            for ts in (per_source[index] if per_source is not None else target_secs):
                sec_str = ts if isinstance(ts, str) else _format_sec(ts)
                segs.append(f"src={sr},dst={dst_ref},sec={sec_str}")
        wire = f"{OP_COPY_PASTE}:{project.wire}:mode=0:items={';'.join(segs)}"

    reply = _send_native(session, project, wire, writes=True, level=11, checkpoint=checkpoint)
    rid = str(reply["id"]) if reply.get("id") is not None else None
    if _not_submitted_reply(reply):
        return {
            "ok": False,
            "status": "incomplete",
            "outcome": "not_submitted",
            "submitted": False,
            "action": "duplicate",
            "project_id": project.id,
            "target_track_id": f"{project.id}.{dst_ref}",
            "native_project_internal": True,
            "error": reply.get("error") or "Cross-track audio event duplicate was not submitted.",
            "detail": reply.get("detail"),
            "request_id": rid,
        }
    if reply.get("ok") is not True or reply.get("effect_verified") is not True:
        return {
            "ok": False,
            "status": "incomplete",
            "outcome": reply.get("outcome") or "unknown",
            "submitted": reply.get("submitted"),
            "effect_verified": False,
            "result_unknown": bool(reply.get("result_unknown", True)),
            "do_not_replay": True,
            "automatic_retry_allowed": False,
            "action": "duplicate",
            "project_id": project.id,
            "target_track_id": f"{project.id}.{dst_ref}",
            "native_project_internal": True,
            "error": reply.get("error") or "Cross-track audio event duplicate could not be verified.",
            "request_id": rid,
        }
    created = reply.get("created") or []
    copies = [
        {
            "source_event_id": _full_id(project, c.get("source_ref")),
            "event_id": _full_id(project, c.get("ref")),
            "target_track_id": f"{project.id}.{dst_ref}",
            "start_seconds": c.get("start_seconds"),
            "end_seconds": c.get("end_seconds"),
        }
        for c in created
    ]
    return {
        "ok": True,
        "status": "applied",
        "action": "duplicate",
        "outcome": "applied",
        "submitted": True,
        "effect_verified": True,
        **({"note": placement_note} if placement_note else {}),
        "native_project_internal": True,
        "project_id": project.id,
        "target_track_id": f"{project.id}.{dst_ref}",
        "new_event_id": copies[0]["event_id"] if copies else None,
        "new_event_ids": [c["event_id"] for c in copies],
        "copies": copies,
        "one_host_undo_step": bool(reply.get("one_host_undo_step")),
        "history_ownership": bool(reply.get("history_ownership")),
        "request_id": str(reply["id"]) if reply.get("id") is not None else None,
    }


# ── 5. Unified MCP Tool: project_copy_paste (ALL project object types + in-project clipboard!) ──

def _parse_item_ref(project, spec: str, default_part_ref: str | None) -> tuple[str, str]:
    """Return (src_ref, part_ref_or_'0'). Supports '<pid>.<partRef>:<childRef>' or '<pid>.<ref>' or '<ref>'."""
    s = spec.strip()
    if ":" in s:
        left, right = s.split(":", 1)
        pr = _strip_ref(project, left)
        cr = _strip_ref(project, right)
        if pr and cr:
            return cr, pr
    r = _strip_ref(project, s)
    if not r:
        raise ValueError(f"Expected a valid project object ID, got {spec!r}.")
    return r, (default_part_ref or "0")


def _project_copy_paste_native(
    studio,
    session,
    action: str,
    items: str | list[str] | None = None,
    position: Any = None,
    *,
    target_track: str | None = None,
    target_part: str | None = None,
    source_part: str | None = None,
    shared: bool = False,
    count: int = 1,
    name: str | None = None,
    repeat: Any = None,
    checkpoint=None,
) -> dict:
    from .batch_scope import fresh_reads
    from .host import active_project
    from .repeat import Repeat, parse_length, placements, placements_seconds

    if isinstance(repeat, dict):
        repeat = Repeat.model_validate(repeat)
    if count < 1 or count > 64:
        raise ValueError("count must be between 1 and 64.")

    with fresh_reads():
        project = active_project(session)

    if action == "clipboard":
        reply = _send_native(session, project, f"{OP_CB_INSPECT}:{project.wire}", writes=False, level=0, checkpoint=checkpoint)
        return _format_clipboard_reply(project, reply)

    if action == "clear_clipboard":
        reply = _send_native(session, project, f"{OP_CB_CLEAR}", writes=False, level=0, checkpoint=checkpoint)
        return {
            "ok": bool(reply.get("ok")),
            "action": "clear_clipboard",
            "status": "ok" if reply.get("ok") and reply.get("cleared") else "incomplete",
            "cleared": reply.get("ok") is True and reply.get("cleared") is True,
            "has_items": reply.get("has_items"),
            "item_count": reply.get("item_count"),
            "error": reply.get("error"),
            "native_project_internal": True,
        }

    if action == "paste":
        dst_ref = "0"
        with fresh_reads():
            if target_part is not None:
                nodes = _read_tree_nodes(session, project)
                _, parts, _, _ = _index_nodes(project, nodes)
                dst_ref, _ = _resolve_part_node(session, project, nodes, parts, target_part)
            elif target_track is not None:
                nodes = _read_tree_nodes(session, project)
                tracks, _, _, _ = _index_nodes(project, nodes)
                dst_ref, _ = _resolve_track_ref(project, tracks, target_track)
            if position is None:
                sec_str = "after"
            elif isinstance(position, str) and position.strip().lower() in ("origin", "keep", "in_place"):
                sec_str = "keep"
            elif isinstance(position, str) and position.strip().lower() == "after":
                sec_str = "after"
            else:
                sec, _, _, _ = _spec_to_seconds(position, session, project)
                sec_str = _format_sec(sec)
        mode = 2 if shared else 0
        # Inspect clipboard to check whether any item is a track (needs W12)
        cb_info = _send_native(session, project, f"{OP_CB_INSPECT}:{project.wire}", writes=False, level=0, checkpoint=checkpoint)
        need_w12 = any(bool(it.get("is_track")) for it in (cb_info.get("items") or []))
        wire = f"{OP_CB_PASTE}:{project.wire}:mode={mode}:sec={sec_str}:dst={dst_ref}:count={count}"
        reply = _send_native(session, project, wire, writes=True, level=12 if need_w12 else 11, checkpoint=checkpoint)
        return _format_copy_paste_reply(project, "paste", reply)

    # Actions requiring items: copy, duplicate, duplicate_shared, to_real_copy
    raw_items = [items] if isinstance(items, str) else list(items or [])
    if not raw_items:
        raise ValueError(f"action={action!r} requires items (one or more object IDs).")

    with fresh_reads():
        nodes = _read_tree_nodes(session, project)
        tracks, parts, _, _ = _index_nodes(project, nodes)
        src_part_ref = None
        if source_part is not None:
            src_part_ref, _ = _resolve_part_node(session, project, nodes, parts, source_part)

        parsed_items: list[tuple[str, str]] = []
        for sp in raw_items:
            # Allow track/part name lookup too when spec isn't a raw ID
            if _strip_ref(project, sp) or ":" in sp:
                parsed_items.append(_parse_item_ref(project, sp, src_part_ref))
            else:
                # Try part name, then track name
                low = sp.strip().casefold()
                p_hits = [r for r, n in parts.items() if (n.get("name") or "").strip().casefold() == low]
                t_hits = [r for r, n in tracks.items() if (n.get("name") or "").strip().casefold() == low]
                if len(p_hits) == 1 and not t_hits:
                    parsed_items.append((p_hits[0], "0"))
                elif len(t_hits) == 1 and not p_hits:
                    parsed_items.append((t_hits[0], "0"))
                else:
                    raise ValueError(f"Object {sp!r} could not be uniquely resolved; pass its exact project ID.")

        if action == "copy":
            segs = [f"src={sr},part={pr},sec=keep" for sr, pr in parsed_items]
            wire = f"{OP_CB_COPY}:{project.wire}:mode=0:items={';'.join(segs)}"
            reply = _send_native(session, project, wire, writes=False, level=11, checkpoint=checkpoint)
            return _format_clipboard_reply(project, reply, action="copy")

        if action == "to_real_copy":
            if any(pr != "0" for _, pr in parsed_items):
                raise ValueError("action='to_real_copy' applies to MIDI or Audio Parts, not child events.")
            wire = f"{OP_REAL_COPY}:{project.wire}:parts={','.join(sr for sr, _ in parsed_items)}"
            reply = _send_native(session, project, wire, writes=True, level=11, checkpoint=checkpoint)
            return _format_real_copy_reply(project, reply)

        if action not in ("duplicate", "duplicate_shared"):
            raise ValueError(f"Unsupported project_copy_paste action {action!r}.")

        mode = 2 if (action == "duplicate_shared" or shared) else 0
        dst_ref = "0"
        if target_part is not None:
            dst_ref, _ = _resolve_part_node(session, project, nodes, parts, target_part)
        elif target_track is not None:
            dst_ref, _ = _resolve_track_ref(project, tracks, target_track)

        any_track = any(sr in tracks and pr == "0" for sr, pr in parsed_items)
        any_non_track = any(not (sr in tracks and pr == "0") for sr, pr in parsed_items)
        if any_track and any_non_track and (position is not None or repeat is not None):
            raise ValueError("Do not mix tracks and timeline objects when specifying position or repeat.")
        name_hex = _encode_name_hex(name)
        keep_pos = isinstance(position, str) and position.strip().lower() in ("origin", "keep", "in_place")
        after_pos = isinstance(position, str) and position.strip().lower() == "after"

        # Use peek=1 span/offset measurement (WITHOUT mutating the user's project clipboard!) for:
        #   - multi-item non-track duplicates with position, count>1, or repeat
        #   - single-item non-track duplicates with count>1 (unless keep/origin) or repeat with position=None
        if not any_track and not keep_pos and (
            len(parsed_items) > 1 or count > 1 or (repeat is not None and (position is None or after_pos))
        ):
            cap = _measure_items_native(session, project, parsed_items, checkpoint=checkpoint)
            if cap.get("ok") is not True:
                return _format_copy_paste_reply(project, action, cap)
            cb_items = _checked_copy_peek(cap, parsed_items)
            anchor = float(cap["anchor_seconds"])
            span = max((float(it.get("end_seconds") or 0.0) - anchor for it in cb_items), default=0.0)
            grid = tempo = axis = None
            base_secs: list[float] = []
            if repeat is not None:
                first_spec = (position[0] if isinstance(position, list) else position) if (position is not None and not after_pos) else None
                first_s = anchor if first_spec is None else _spec_to_seconds(first_spec, session, project, grid, tempo, axis)[0]
                skip = first_spec is None
                step = parse_length(repeat.every)
                until_s = _spec_to_seconds(repeat.until, session, project, grid, tempo, axis)[0] if repeat.until is not None else None
                if step.unit == "s":
                    base_secs = list(placements_seconds(first_s, step.amount, count=repeat.count, until=until_s, skip_first=skip))
                else:
                    grid, tempo, axis = _read_axis(session, project)
                    ft = float(tempo.seconds_to_tick(first_s))
                    ut = float(tempo.seconds_to_tick(until_s)) if until_s is not None else None
                    base_secs = [float(tempo.tick_to_seconds(t)) for t in placements(axis, ft, repeat.every, count=repeat.count, until=ut, skip_first=skip)]
            elif isinstance(position, list):
                for p in position:
                    s, grid, tempo, axis = _spec_to_seconds(p, session, project, grid, tempo, axis)
                    base_secs.append(s)
            elif position is not None and not after_pos:
                s, grid, tempo, axis = _spec_to_seconds(position, session, project, grid, tempo, axis)
                base_secs = [s + k * span for k in range(count)]
            else:
                base_secs = [anchor + span * (k + 1) for k in range(count)]
            segs = []
            for bs in base_secs:
                for it in cb_items:
                    sr = str(it["ref"]).lower()
                    pr = str(it.get("part_ref") or "0").lower()
                    sec_v = bs + float(it.get("offset_seconds") or 0.0)
                    seg = f"src={sr},dst={dst_ref},part={pr},sec={_format_sec(sec_v)}"
                    if name_hex:
                        seg += f",name={name_hex}"
                    segs.append(seg)
            wire = f"{OP_COPY_PASTE}:{project.wire}:mode={mode}:items={';'.join(segs)}"
        else:
            # Single item or tracks or simple placement
            grid = tempo = axis = None
            sec_specs: list[str] = []
            if any_track:
                sec_specs = ["keep"] * count
            elif repeat is not None:
                if position is None:
                    raise ValueError("Provide position when using repeat in project_copy_paste.")
                first_spec = position[0] if isinstance(position, list) else position
                first_s, grid, tempo, axis = _spec_to_seconds(first_spec, session, project, grid, tempo, axis)
                step = parse_length(repeat.every)
                until_s = _spec_to_seconds(repeat.until, session, project, grid, tempo, axis)[0] if repeat.until is not None else None
                if step.unit == "s":
                    sec_specs = [_format_sec(x) for x in placements_seconds(first_s, step.amount, count=repeat.count, until=until_s)]
                else:
                    if grid is None or tempo is None:
                        grid, tempo, axis = _read_axis(session, project)
                    ft = float(tempo.seconds_to_tick(first_s))
                    ut = float(tempo.seconds_to_tick(until_s)) if until_s is not None else None
                    sec_specs = [_format_sec(float(tempo.tick_to_seconds(t))) for t in placements(axis, ft, repeat.every, count=repeat.count, until=ut)]
            elif isinstance(position, list):
                for p in position:
                    s, grid, tempo, axis = _spec_to_seconds(p, session, project, grid, tempo, axis)
                    sec_specs.append(_format_sec(s))
            elif position is not None:
                if isinstance(position, str) and position.strip().lower() in ("origin", "keep", "in_place"):
                    sec_specs = ["keep"] * count
                elif isinstance(position, str) and position.strip().lower() == "after":
                    sec_specs = ["after"] * count
                else:
                    s, grid, tempo, axis = _spec_to_seconds(position, session, project, grid, tempo, axis)
                    sec_specs = [_format_sec(s)] * count
            else:
                sec_specs = ["after"] * count

            segs = []
            for sr, pr in parsed_items:
                for sec_str in sec_specs:
                    seg = f"src={sr},dst={dst_ref},part={pr},sec={sec_str}"
                    if name_hex:
                        seg += f",name={name_hex}"
                    segs.append(seg)
            wire = f"{OP_COPY_PASTE}:{project.wire}:mode={mode}:items={';'.join(segs)}"

    reply = _send_native(session, project, wire, writes=True, level=12 if any_track else 11, checkpoint=checkpoint)
    return _format_copy_paste_reply(project, action, reply)


def _format_clipboard_reply(project, reply: dict, *, action: str = "clipboard") -> dict:
    items_out = []
    for it in reply.get("items") or []:
        cid = _full_id(project, it.get("ref"))
        pr = str(it.get("part_ref") or "0").lower()
        if pr and pr != "0":
            cid = f"{project.id}.{pr}:{str(it.get('ref')).lower()}"
        items_out.append({
            "id": cid,
            "parent_id": _full_id(project, it.get("parent_ref")),
            "kind": it.get("kind"),
            "is_track": bool(it.get("is_track")),
            "start_seconds": it.get("start_seconds"),
            "end_seconds": it.get("end_seconds"),
            "offset_seconds": it.get("offset_seconds"),
        })
    return {
        "ok": bool(reply.get("ok")),
        "status": "ok" if reply.get("ok") else "incomplete",
        "action": action,
        "project_id": project.id,
        "native_project_internal": True,
        "has_items": bool(reply.get("has_items")),
        "item_count": len(items_out),
        "anchor_seconds": reply.get("anchor_seconds"),
        "items": items_out,
        "error": reply.get("error"),
        "request_id": str(reply["id"]) if reply.get("id") is not None else None,
    }


def _format_copy_paste_reply(project, action: str, reply: dict) -> dict:
    rid = str(reply["id"]) if reply.get("id") is not None else None
    if _not_submitted_reply(reply):
        return {
            "ok": False,
            "status": "incomplete",
            "outcome": "not_submitted",
            "submitted": False,
            "action": action,
            "project_id": project.id,
            "native_project_internal": True,
            "error": reply.get("error") or "Operation was not submitted.",
            "detail": reply.get("detail"),
            "request_id": rid,
        }
    if reply.get("ok") is not True or reply.get("effect_verified") is not True:
        return {
            "ok": False,
            "status": "incomplete",
            "outcome": reply.get("outcome") or "unknown",
            "submitted": reply.get("submitted"),
            "effect_verified": False,
            "result_unknown": bool(reply.get("result_unknown", True)),
            "do_not_replay": True,
            "automatic_retry_allowed": False,
            "action": action,
            "project_id": project.id,
            "native_project_internal": True,
            "error": reply.get("error") or "Native copy/paste could not be verified.",
            "request_id": rid,
        }
    created_out = []
    for c in reply.get("created") or []:
        cid = _full_id(project, c.get("ref"))
        sid = _full_id(project, c.get("source_ref"))
        parent = _full_id(project, c.get("part_ref"))
        if not parent and c.get("kind") in ("midi_note", "midi_cc", "midi_event"):
            parent = _full_id(project, c.get("target_parent_ref"))
        source_parent = _full_id(project, c.get("source_part_ref"))
        row = {
            "id": f"{parent}:{c['ref'].lower()}" if parent and cid else cid,
            "source_id": f"{source_parent}:{c['source_ref'].lower()}" if source_parent and sid else sid,
            "target_parent_id": _full_id(project, c.get("target_parent_ref")),
            "kind": c.get("kind"),
        }
        if c.get("start_seconds") is not None:
            row["start_seconds"] = c["start_seconds"]
            row["end_seconds"] = c.get("end_seconds")
        if parent and cid:
            row.update(part_id=parent, event_id=c["ref"].lower())
        if c.get("marker_id") is not None:
            row["marker_id"] = c["marker_id"]
        if "shared_with_source" in c:
            row["shared_with_source"] = bool(c["shared_with_source"])
            row["before_cohort_part_ids"] = [x for x in (_full_id(project, r) for r in (c.get("before_cohort_refs") or [])) if x]
            row["after_cohort_part_ids"] = [x for x in (_full_id(project, r) for r in (c.get("after_cohort_refs") or [])) if x]
        created_out.append(row)
    return {
        "ok": True,
        "status": "applied",
        "outcome": "applied",
        "submitted": True,
        "effect_verified": True,
        "native_project_internal": True,
        "action": action,
        "shared": bool(reply.get("shared")),
        "project_id": project.id,
        "count": len(created_out),
        "created_ids": [x["id"] for x in created_out],
        "created": created_out,
        "one_host_undo_step": bool(reply.get("one_host_undo_step")),
        "history_ownership": bool(reply.get("history_ownership")),
        "request_id": rid,
    }


def _format_real_copy_reply(project, reply: dict) -> dict:
    rid = str(reply["id"]) if reply.get("id") is not None else None
    if _not_submitted_reply(reply):
        return {
            "ok": False,
            "status": "incomplete",
            "outcome": "not_submitted",
            "submitted": False,
            "action": "to_real_copy",
            "project_id": project.id,
            "native_project_internal": True,
            "error": reply.get("error") or "to_real_copy was not submitted.",
            "detail": reply.get("detail"),
            "request_id": rid,
        }
    if reply.get("ok") is not True or reply.get("effect_verified") is not True:
        return {
            "ok": False,
            "status": "incomplete",
            "outcome": reply.get("outcome") or "unknown",
            "submitted": reply.get("submitted"),
            "effect_verified": False,
            "result_unknown": bool(reply.get("result_unknown", True)),
            "do_not_replay": True,
            "automatic_retry_allowed": False,
            "action": "to_real_copy",
            "project_id": project.id,
            "native_project_internal": True,
            "error": reply.get("error") or "Native to_real_copy could not be verified.",
            "request_id": rid,
        }
    state = reply.get("outcome") or "applied"
    parts_out = []
    for p in reply.get("parts") or []:
        parts_out.append({
            "part_id": _full_id(project, p.get("part_ref")),
            "kind": p.get("kind"),
            "converted": bool(p.get("converted")),
            "owner_count_before": p.get("owner_count_before"),
            "before_cohort_part_ids": [x for x in (_full_id(project, r) for r in (p.get("before_cohort_refs") or [])) if x],
            "after_cohort_part_ids": [x for x in (_full_id(project, r) for r in (p.get("after_cohort_refs") or [])) if x],
        })
    return {
        "ok": True,
        "status": state,
        "outcome": state,
        "submitted": state == "applied",
        "effect_verified": True,
        "native_project_internal": True,
        "action": "to_real_copy",
        "project_id": project.id,
        "parts": parts_out,
        "one_host_undo_step": bool(reply.get("one_host_undo_step")),
        "history_ownership": bool(reply.get("history_ownership")),
        "request_id": rid,
    }
