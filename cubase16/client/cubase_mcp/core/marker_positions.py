"""Resolve named project positions once per MCP operation, including batched operations."""
from contextlib import contextmanager
import inspect
from math import isfinite

from pydantic import BaseModel
from ..musical_notation import format_tick_position, tick_literal
from . import batch_scope


# Keep arbitrary synth edits, strings, note labels and file names out of this grammar.
TOOLS = frozenset("""
transport_control tempo_edit markers_edit part_create part_edit part_duplicate project_copy_paste audio_event_edit
midi_read_notes midi_add_notes midi_compose midi_edit_notes midi_transform_notes note_expression_edit
midi_delete_events midi_read_controls midi_add_controls midi_edit_controls
midi_read_lanes midi_add_lane_points midi_edit_lane_points mixer_meters_read
instrument_preset_load automation_read automation_edit midi_file_io audio_import audio_export_render project_view_range
""".split())
FIELDS = frozenset("position positions part_at start end left right play_from until at to from_".split())
CONTAINERS = frozenset("notes controls points edits repeat ramp replace kwargs".split())


def _walk(value, resolve, field=None):
    if isinstance(value, str):
        return resolve(value) if field in FIELDS and value.startswith("marker:") else value
    if isinstance(value, (tuple, list)):
        changed = None
        for i, item in enumerate(value):
            new = _walk(item, resolve, field)
            if new is not item:
                if changed is None:
                    changed = list(value)
                changed[i] = new
        return value if changed is None else (tuple(changed) if isinstance(value, tuple) else changed)
    model = isinstance(value, BaseModel)
    if not model and not isinstance(value, dict):
        return value
    changes = {}
    for key, item in (vars(value) if model else value).items():
        if key in FIELDS or key in CONTAINERS:
            new = _walk(item, resolve, key)
            if new is not item:
                changes[key] = new
    if not changes:
        return value
    return value.model_copy(update=changes) if model else {**value, **changes}


def resolve_position(spec, tracks, grid, tempo):
    """Pure conversion. Keep exact project ticks, independent of display resolution."""
    end = spec.endswith("@end")
    name = spec[7:-4] if end else spec[7:]
    if not name or not name.strip():
        raise ValueError("Use marker:<name> or marker:<cycle name>@end.")
    if grid is None or tempo is None:
        raise ValueError("The current meter and tempo map are required to locate a marker.")
    matches = [(t, m) for t in tracks for m in t["markers"]
               if (m.get("description") or m.get("name") or "").casefold() == name.casefold()]
    if not matches:
        raise ValueError(f"No marker named {name!r} in this project.")
    if len(matches) > 1:
        choices = []
        for track, marker in matches:
            seconds = marker.get("start_seconds")
            if type(seconds) not in (int, float) or not isfinite(seconds):
                choices.append(f"{track.get('name')} #{marker.get('marker_id')} (time not verified)")
                continue
            tick = tempo.seconds_to_tick(seconds)
            position = format_tick_position(grid, tick)["formatted"]
            choices.append(f"{track.get('name')} #{marker.get('marker_id')} at {position} ({tick_literal(tick)})")
        raise ValueError(f"Ambiguous marker {name!r}. Use an explicit position: " + "; ".join(choices))
    track, marker = matches[0]
    seconds = marker.get("end_seconds" if end else "start_seconds")
    if end and (marker.get("type") != "cycle" or seconds is None):
        raise ValueError(f"{name!r} is not a cycle marker with an end.")
    if type(seconds) not in (int, float) or not isfinite(seconds):
        raise ValueError(f"No usable time for {spec!r}.")
    clock = track.get("marker_time_base")
    if isinstance(clock, dict) and clock.get("unit") == "project_ticks_480":
        tick = marker.get("project_end_tick" if end else "project_tick")
        start = marker.get("native_start_raw")
        length = marker.get("native_length_raw") if end else 0
        if (type(clock.get("domain_type")) is not int or clock["domain_type"] != 0
                or clock.get("seconds_served") is not True
                or not all(type(v) in (int, float) and isfinite(v) for v in (tick, start, length))
                or tick != start + length or abs(tempo.tick_to_seconds(tick) - seconds) > 1e-6):
            raise ValueError(f"Marker and project clock disagree for {spec!r}. Read marker tracks again.")
    else:
        tick = tempo.seconds_to_tick(seconds)
    return dict(input=spec, marker=marker.get("id"), track=track.get("track_id"), seconds=seconds,
                project_tick=tick, position=format_tick_position(grid, tick)["formatted"], literal=tick_literal(tick))


@contextmanager
def named_positions(fn, args, kwargs):
    if getattr(fn, "__name__", "") not in TOOLS:
        yield args, kwargs, ()
        return
    bindings = inspect.signature(fn).bind(*args, **kwargs)
    used = {}
    inventory = None

    def convert(spec):
        nonlocal inventory
        if inventory is None:
            from ..adapters.tempo_ops import read_grid_and_tempo
            from ..adapters.transport_ops import read_marker_tracks
            from .host import active_project
            with batch_scope.fresh_reads(), fn.__self__.mailbox.session() as session:
                from . import host16_reads as native16
                try:
                    project = active_project(session)
                except native16.ReadChainOnly as only:
                    project = native16.observe_project(session, only)
                    grid, tempo, _ = native16.time_base(session, project, only)
                else:
                    grid, tempo = read_grid_and_tempo(session, project, scoped=True)
                markers = read_marker_tracks(session, project)
            inventory = markers, grid, tempo
        markers, grid, tempo = inventory
        if spec not in used:
            used[spec] = resolve_position(spec, markers["tracks"], grid, tempo)
        return used[spec]["literal"]

    fields = _walk(bindings.arguments, convert)
    if not used:
        yield args, kwargs, ()
        return
    bindings.arguments.update(fields)
    scope = batch_scope.current()
    prior = getattr(scope, "marker_binding", None)
    scope.marker_binding = inventory
    try:
        yield bindings.args, bindings.kwargs, list(used.values())
    finally:
        scope.marker_binding = prior
