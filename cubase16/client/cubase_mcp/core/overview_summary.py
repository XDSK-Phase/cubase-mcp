"""Small overview projection, assembled from this invocation's inventory and batched bounds."""
from collections import Counter, defaultdict
from . import arrangement
from .mailbox import BridgeError, ModalDialogUp
from ..musical_notation import format_tick_position


def brief_tracks(session, project, nodes, tracks, grid, tempo):
    clips, unclassified = arrangement._clip_inventory(nodes, project, None)
    pairs = [(clip, {}) for clip in clips]
    for kind in ("midi_part", "audio_event", "audio_part"):
        group = [pair for pair in pairs if pair[0].kind == kind]
        if not group:
            continue
        try:
            if kind == "midi_part":
                arrangement._populate_midi(session, project, group)
            elif kind == "audio_part":
                # One native snapshot only on capable hosts. A part's children are
                # internal to the part, not additional timeline events.
                arrangement._populate_audio_parts(session, project, group)
            else:
                # A brief read must not devolve into one native context read per event.
                arrangement._read_audio(session, project, group, len(nodes), targeted_fallback=False)
        except ModalDialogUp:
            raise
        except BridgeError as exc:
            if exc.outcome == "unknown":
                raise
            # The unverified rows below remain explicitly untimed.
    return brief_projection(project, tracks, grid, tempo, clips, pairs, unclassified)


def brief_projection(project, tracks, grid, tempo, clips, pairs, unclassified):
    """The two hosts provide the same qualified rows from different batch readers."""
    data = defaultdict(list)
    for clip, row in pairs:
        data[f"{project.id}.{clip.track_ref}"].append((clip, row))
    visible = []
    for track in tracks:
        items = data.get(track["id"], [])
        if not items and not track.get("selected"):
            continue
        summary = {k: track[k] for k in ("id", "name", "kind", "selected", "parent_track_id") if k in track}
        summary["contents"] = dict(Counter(clip.kind for clip, _ in items))
        bounds = []
        for _, row in items:
            if row.get("timing_status") != "verified":
                continue
            a, b = row.get("project_start_seconds"), row.get("project_end_seconds")
            if (a is None or b is None) and tempo is not None and "project_start_tick" in row:
                a, b = (tempo.tick_to_seconds(row[key]) for key in ("project_start_tick", "project_end_tick"))
            if a is not None and b is not None:
                bounds.append((a, b))
        if len(bounds) != len(items):
            summary["unverified_bounds"] = len(items) - len(bounds)
        if bounds:
            a, b = min(x[0] for x in bounds), max(x[1] for x in bounds)
            span = {"start_seconds": a, "end_seconds": b, "complete": len(bounds) == len(items)}
            if grid is not None and tempo is not None:
                for key, value in (("start", a), ("end", b)):
                    span[key] = format_tick_position(grid, tempo.seconds_to_tick(value))["formatted"]
            summary["range"] = span
        visible.append(summary)
    return {"tracks": visible, "counts": {"tracks": len(tracks), "unclassified": unclassified,
            **{kind: sum(clip.kind == kind for clip in clips) for kind in ("midi_part", "audio_event", "audio_part")}}}
