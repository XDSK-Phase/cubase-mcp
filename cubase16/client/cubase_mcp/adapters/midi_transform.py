"""Background-safe musical MIDI note transforms (quantize, transpose, scale-snap, legato, humanize, velocity, strum,
stretch). R1-C2: scale_length with an anchor stretches positions and lengths together (Cubase 16 "Stretch Selection",
linear case) and can carry the CC / Pitch Bend / Aftertouch events of the stretched range in the same single
edit_midi_part_events request (one History entry); strum offsets chord notes per Cubase 16's Strum section."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
import math
import random
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from ..core.mailbox import BridgeError, MailboxSession
from ..core.midi_values import read_event_payload
from ..core.music import ScoreGrid, Tick
from ..core.timeline import read_part_timeline
from ..musical_notation import midi_to_note_name
from .midi_note_edit import PlannedNoteChange, edit_notes_planned

if TYPE_CHECKING:
    from ..core.host import Part

TransformKind = Literal[
    "quantize",
    "transpose",
    "velocity_scale",
    "velocity_ramp",
    "humanize",
    "legato",
    "fixed_length",
    "scale_length",
    "strum",
]
# R1-C2: controller kinds a stretch carries with the notes (read_midi_parts kinds; Program Change and SysEx stay put).
STRETCH_CONTROLLER_KINDS = ("cc", "pitch_bend", "pressure", "poly_pressure")

# Grid division in quarter-note beats (quarter = 1.0)
_GRID_BEATS: dict[str, float] = {
    "1/1": 4.0,
    "1/2": 2.0,
    "1/2T": 4.0 / 3.0,
    "1/4": 1.0,
    "1/4T": 2.0 / 3.0,
    "1/8": 0.5,
    "1/8T": 1.0 / 3.0,
    "1/16": 0.25,
    "1/16T": 1.0 / 6.0,
    "1/32": 0.125,
    "1/32T": 1.0 / 12.0,
    "1/64": 0.0625,
}

_ROOT_SEMITONES: dict[str, int] = {
    "c": 0, "b#": 0,
    "c#": 1, "db": 1,
    "d": 2,
    "d#": 3, "eb": 3,
    "e": 4, "fb": 4,
    "f": 5, "e#": 5,
    "f#": 6, "gb": 6,
    "g": 7,
    "g#": 8, "ab": 8,
    "a": 9,
    "a#": 10, "bb": 10,
    "b": 11, "cb": 11,
}

_SCALE_INTERVALS: dict[str, tuple[int, ...]] = {
    "major": (0, 2, 4, 5, 7, 9, 11),
    "ionian": (0, 2, 4, 5, 7, 9, 11),
    "minor": (0, 2, 3, 5, 7, 8, 10),
    "natural_minor": (0, 2, 3, 5, 7, 8, 10),
    "aeolian": (0, 2, 3, 5, 7, 8, 10),
    "harmonic_minor": (0, 2, 3, 5, 7, 8, 11),
    "melodic_minor": (0, 2, 3, 5, 7, 9, 11),
    "dorian": (0, 2, 3, 5, 7, 9, 10),
    "phrygian": (0, 1, 3, 5, 7, 8, 10),
    "lydian": (0, 2, 4, 6, 7, 9, 11),
    "mixolydian": (0, 2, 4, 5, 7, 9, 10),
    "locrian": (0, 1, 3, 5, 6, 8, 10),
    "pentatonic_major": (0, 2, 4, 7, 9),
    "pentatonic_minor": (0, 3, 5, 7, 10),
    "blues": (0, 3, 5, 6, 7, 10),
    "whole_tone": (0, 2, 4, 6, 8, 10),
}


@dataclass(frozen=True)
class NoteTransformParams:
    action: TransformKind
    grid_division: str = "1/16"
    strength: float = 1.0
    swing: float = 0.0
    quantize_ends: bool = False
    semitones: int = 0
    scale: str | None = None
    factor: float = 1.0
    offset: int = 0
    start_velocity: int | None = None
    end_velocity: int | None = None
    timing_ticks: int = 12
    velocity_range: int = 8
    seed: int = 42
    gap_ticks: int = 1
    duration_beats: float | None = None
    # R1-C2 scale_length: None = lengths only (unchanged behaviour); "start" / "end" / a project tick = stretch positions
    # and lengths around that point. include_controllers (anchor defaults to "start") moves CC / PB / AT in the range.
    anchor: str | float | None = None
    include_controllers: bool = False
    # R1-C2 strum (Cubase 16 Key Editor Inspector > Strum > Note Starts): strength (-1..1, sign = direction) reuses
    # `strength`; slope -1..1; position_pct -100..100; max_spread_ticks = Max. Spread; fixed_note_ends keeps ends.
    slope: float = 0.0
    position_pct: float = 100.0
    max_spread_ticks: int = 30
    fixed_note_ends: bool = False
    velocity_slope: int = 0
    pitch_range: list[int] | None = None
    end_strength: float | None = None
    end_slope: float | None = None


def _fold_pitch(pitch, bottom, top, pcs=None):
    # Scale intervals repeat every octave. Snap on an interior octave so
    # e.g. 120 + 12 keeps its pitch class before bringing it into the range.
    if pcs is not None:
        center = 60 + pitch % 12
        pitch += snap_pitch_to_scale(center, pcs) - center
    if pitch > top:
        pitch -= 12 * ((pitch - top + 11) // 12)
    if pitch < bottom:
        pitch += 12 * ((bottom - pitch + 11) // 12)
    return max(bottom, min(top, pitch))


class TransformNotesResult(TypedDict):
    part_id: str
    action: TransformKind
    matched_note_count: int
    changed_count: int | None            # None: the outcome of a request is unknown (R10-C3)
    status: Literal["applied", "no_change", "incomplete", "refused"]
    changed: list[dict]
    batches: list[dict[str, str]]
    error: NotRequired[str]
    anchor_tick: NotRequired[int | float]
    controllers_moved: NotRequired[int | None]
    chords: NotRequired[int]
    request_id: NotRequired[str | None]
    failed_batch_outcome: NotRequired[str]
    result_unknown: NotRequired[bool]
    undo_steps: NotRequired[int | None]
    engine_requests: NotRequired[int]
    remaining: NotRequired[dict | None]
    rounded_to_whole_ticks: NotRequired[int]


def parse_scale(spec: str) -> set[int]:
    """Parse scale names like 'C major', 'A minor', 'F# dorian', 'Bb pentatonic_minor' into pitch classes 0..11."""
    parts = spec.strip().split()
    if len(parts) < 2:
        raise ValueError(f"Scale must be '<Root> <type>' (e.g. 'C major', 'A minor', 'D dorian'), got {spec!r}.")
    root_key = parts[0].lower().replace("♯", "#").replace("♭", "b")
    scale_key = "_".join(p.lower() for p in parts[1:])
    if root_key not in _ROOT_SEMITONES:
        raise ValueError(f"Unknown scale root {parts[0]!r}.")
    if scale_key not in _SCALE_INTERVALS:
        avail = ", ".join(sorted(_SCALE_INTERVALS))
        raise ValueError(f"Unknown scale type {scale_key!r}. Supported: {avail}")
    root = _ROOT_SEMITONES[root_key]
    return {(root + interval) % 12 for interval in _SCALE_INTERVALS[scale_key]}


def snap_pitch_to_scale(pitch: int, pitch_classes: set[int]) -> int:
    """Snap a MIDI pitch 0..127 to the nearest pitch class in the scale (ties round down)."""
    if (pitch % 12) in pitch_classes:
        return pitch
    for dist in range(1, 7):
        if pitch - dist >= 0 and ((pitch - dist) % 12) in pitch_classes:
            return pitch - dist
        if pitch + dist <= 127 and ((pitch + dist) % 12) in pitch_classes:
            return pitch + dist
    return pitch


def _quantize_tick(tick: float, step_ticks: float, strength: float, swing: float) -> float:
    """Quantize a project tick to step_ticks with strength (0..1) and swing (0..1, delays odd grid steps)."""
    idx = round(tick / step_ticks)
    target = idx * step_ticks
    if swing > 0.0 and (idx % 2) != 0:
        # Cubase-style swing: 0.0 = straight (50/50), 0.5 = triplet (67/33), 1.0 = max 75/25 delay
        target += swing * 0.5 * step_ticks
    return tick + (target - tick) * strength


def transform_midi_notes(
    session: MailboxSession,
    part: Part,
    grid: ScoreGrid,
    params: NoteTransformParams,
    *,
    event_ids: list[str] | None = None,
    start_tick: Tick | None = None,
    end_tick: Tick | None = None,
    checkpoint: Callable[[], None] | None = None,
    preview_strum: bool = False,
) -> TransformNotesResult:
    """Compute musical note transforms in Python and apply atomically via edit_midi_notes_batch_native_planned."""
    from ..core.host import map_ticks

    from ..core import midi_fast  # build 52: ONE read_midi_parts (rows + origin) and ONE engine request in ticks
    engine = getattr(session, "transform_engine", None)   # R20-C: the Cubase 16 row edit (core/host16_writes.py)
    midi_fast = engine or midi_fast
    if preview_strum and (params.action != "strum" or engine is None):
        raise ValueError("Only a Cubase 16 strum plan can be previewed here.")
    dual_strum = params.end_strength is not None
    if dual_strum or params.end_slope is not None:
        if not dual_strum or params.action != "strum" or engine is None:
            raise ValueError("Use end_strength and optional end_slope with Cubase 16 action='strum'.")
        for value in (params.end_strength, params.end_slope):
            if value is not None and (type(value) not in (float,int) or not -1 <= value <= 1):
                raise ValueError("end_strength and end_slope must be numeric ratios from -1 to 1.")
    stretch = params.action == "scale_length" and (params.anchor is not None or params.include_controllers)
    controllers: list[tuple[str, float]] = []
    snap = None
    if stretch and params.include_controllers:
        snap, controllers = (engine.stretch_snapshot if engine else _stretch_snapshot)(session, part)   # notes + CC / PB / AT in ONE read
    else:
        snap = midi_fast.note_snapshot(session, part)
    if snap is not None:
        origin = snap["content_origin_tick"]
    else:
        snap = read_event_payload(session, part)
        timeline = read_part_timeline(session.call, part.project, part, snap)
        origin = timeline.content_origin_tick if timeline is not None else 0

    all_notes = [
        row
        for row in snap["payload"]["events"]
        if row.get("kind") == 1 and isinstance(row.get("event_id"), str)
    ]
    id_filter = set(event_ids) if event_ids is not None else None
    targets = []
    for row in all_notes:
        eid = row["event_id"]
        if id_filter is not None and eid not in id_filter:
            continue
        p_start = float(row["stored_start_native"]) + float(origin)
        if start_tick is not None and p_start < float(start_tick):
            continue
        if end_tick is not None and p_start >= float(end_tick):
            continue
        targets.append((row, p_start, float(row["stored_length_native"])))

    targets.sort(key=lambda item: (item[1], item[0]["note_pitch"], item[0]["event_id"]))
    if not targets and not preview_strum:
        return TransformNotesResult(
            part_id=part.id,
            action=params.action,
            matched_note_count=0,
            changed_count=0,
            status="no_change",
            changed=[],
            batches=[],
        )

    # Plan per-note new (pitch, velocity, start_tick, end_tick)
    planned_ticks: list[tuple[str, int | None, int | None, float | None, float | None, float]] = []
    ticks_to_map: set[Tick] = set()
    cc_moves: list[tuple[str, int]] = []
    extra: dict = {}

    if params.action == "quantize":
        beats = _GRID_BEATS.get(params.grid_division.upper())
        if beats is None:
            from ..core.tick_inputs import grid_ticks   # also dotted ('1/8D', '1/8.'), as Cubase's grid list has them
            g = grid_ticks(params.grid_division)
            beats = float(g / 480) if g is not None else None
        if beats is None:
            raise ValueError(f"Unsupported grid_division {params.grid_division!r}. Choose from: {', '.join(_GRID_BEATS)} "
                             "(T = triplet; dotted as '1/8D').")
        if not 0.0 <= params.strength <= 1.0:
            raise ValueError("quantize strength must be in 0.0..1.0 (a negative strength is for strum).")
        if not 0.0 <= params.swing <= 1.0:
            raise ValueError("swing must be in 0.0..1.0.")
        step = beats * grid.ppq
        for row, p_start, dur in targets:
            new_start = max(0.0, _quantize_tick(p_start, step, params.strength, params.swing))
            if params.quantize_ends:
                p_end = p_start + dur
                new_end = _quantize_tick(p_end, step, params.strength, params.swing)
                if new_end <= new_start:
                    new_end = new_start + max(1.0, step * 0.25)
            else:
                new_end = new_start + dur
            start_changed = abs(new_start - p_start) > 1e-6
            dur_changed = abs((new_end - new_start) - dur) > 1e-6
            if not start_changed and not dur_changed:
                continue
            st_key = round(new_start) if abs(new_start - round(new_start)) < 1e-6 else new_start
            en_key = round(new_end) if abs(new_end - round(new_end)) < 1e-6 else new_end
            # Keep full spans for the seconds planner only.
            ticks_to_map.add(st_key)
            if start_changed or dur_changed:
                ticks_to_map.add(en_key)
            planned_ticks.append((
                row["event_id"], None, None,
                st_key if start_changed else None,
                en_key if (start_changed or dur_changed) else None,
                p_start,
            ))

    elif params.action == "transpose":
        if not -127 <= params.semitones <= 127:
            raise ValueError("semitones must be in -127..127.")
        scale_pcs = parse_scale(params.scale) if params.scale else None
        bounds = params.pitch_range
        if bounds is not None and (engine is None or not isinstance(bounds, (tuple, list)) or len(bounds) != 2
                                   or any(type(q) is not int for q in bounds) or not 0 <= bounds[0] <= bounds[1] <= 127):
            raise ValueError("On 16 use pitch_range=[low, high], two MIDI pitches in ascending order (0..127).")
        for row, p_start, _ in targets:
            cur_p = int(row["note_pitch"])
            raw = cur_p + params.semitones
            if bounds is not None:
                new_p = _fold_pitch(raw, bounds[0], bounds[1], scale_pcs)
            else:
                new_p = max(0, min(127, raw))
                if scale_pcs is not None:
                    new_p = snap_pitch_to_scale(new_p, scale_pcs)
            if new_p != cur_p:
                planned_ticks.append((row["event_id"], new_p, None, None, None, p_start))

    elif params.action == "velocity_scale":
        if not math.isfinite(params.factor) or params.factor < 0:
            raise ValueError("factor must be a finite non-negative number.")
        for row, p_start, _ in targets:
            cur_v = int(row["note_velocity_projection"])
            new_v = max(1, min(127, int(round(cur_v * params.factor + params.offset))))
            if new_v != cur_v:
                planned_ticks.append((row["event_id"], None, new_v, None, None, p_start))

    elif params.action == "velocity_ramp":
        if params.start_velocity is None or params.end_velocity is None:
            raise ValueError("velocity_ramp requires start_velocity and end_velocity (1..127).")
        if not (1 <= params.start_velocity <= 127 and 1 <= params.end_velocity <= 127):
            raise ValueError("start_velocity and end_velocity must be 1..127.")
        t_min = targets[0][1]
        t_max = targets[-1][1]
        span = t_max - t_min
        for idx, (row, p_start, _) in enumerate(targets):
            frac = ((p_start - t_min) / span) if span > 1e-6 else (idx / max(1, len(targets) - 1))
            new_v = max(1, min(127, int(round(params.start_velocity + (params.end_velocity - params.start_velocity) * frac))))
            if new_v != int(row["note_velocity_projection"]):
                planned_ticks.append((row["event_id"], None, new_v, None, None, p_start))

    elif params.action == "humanize":
        if not 0 <= params.timing_ticks <= 480:
            raise ValueError("timing_ticks must be in 0..480.")
        if not 0 <= params.velocity_range <= 64:
            raise ValueError("velocity_range must be in 0..64.")
        rng = random.Random(params.seed)
        for row, p_start, dur in targets:
            dt = rng.randint(-params.timing_ticks, params.timing_ticks) if params.timing_ticks > 0 else 0
            dv = rng.randint(-params.velocity_range, params.velocity_range) if params.velocity_range > 0 else 0
            new_start = max(0.0, p_start + dt) if dt != 0 else None
            cur_v = int(row["note_velocity_projection"])
            new_v = max(1, min(127, cur_v + dv)) if dv != 0 else None
            if new_v == cur_v:
                new_v = None
            if new_start is not None and abs(new_start - p_start) <= 1e-6:
                new_start = None
            if new_start is None and new_v is None:
                continue
            if new_start is not None:
                st = round(new_start) if abs(new_start - round(new_start)) < 1e-6 else new_start
                en_val = new_start + dur
                en = round(en_val) if abs(en_val - round(en_val)) < 1e-6 else en_val
                ticks_to_map.add(st)
                ticks_to_map.add(en)
            else:
                st = None
                en = None
            planned_ticks.append((row["event_id"], None, new_v, st, en, p_start))

    elif params.action == "legato":
        blend = params.strength if engine is not None else 1.0
        if not 0.0 <= blend <= 1.0:
            raise ValueError("Use a legato strength from 0 (original) to 1 (reach the requested gap).")
        if engine is None and params.gap_ticks < 0:
            raise ValueError("gap_ticks must be >= 0.")
        # Group simultaneous chord onsets (within 2 ticks) so chord notes extend cleanly to the next chord onset!
        onset_groups: list[float] = []
        for _, p_start, _ in targets:
            if not onset_groups or p_start - onset_groups[-1] > 2.0:
                onset_groups.append(p_start)
        # targets is sorted by project start. The first onset strictly
        # after each note's own two-tick window can only move forward.
        upcoming = iter(onset_groups)
        next_onset = next(upcoming, None)
        for row, p_start, dur in targets:
            while next_onset is not None and next_onset <= p_start + 2.0:
                next_onset = next(upcoming, None)
            if next_onset is None:
                break
            new_dur = max(1.0, (next_onset - p_start) - float(params.gap_ticks))
            # Keep the exact original at zero and the established full-strength path at one.
            if blend < 1.0:
                new_dur = dur + (new_dur - dur) * blend
            if abs(new_dur - dur) <= 1e-6:
                continue
            st_key = round(p_start) if abs(p_start - round(p_start)) < 1e-6 else p_start
            en_val = p_start + new_dur
            en_key = round(en_val) if abs(en_val - round(en_val)) < 1e-6 else en_val
            ticks_to_map.add(st_key)
            ticks_to_map.add(en_key)
            planned_ticks.append((row["event_id"], None, None, None, en_key, st_key))

    elif params.action == "fixed_length":
        if params.duration_beats is None or not math.isfinite(params.duration_beats) or params.duration_beats <= 0:
            raise ValueError("fixed_length requires positive duration_beats.")
        target_dur = params.duration_beats * grid.ppq
        if engine is None:
            target_dur = max(1.0, round(target_dur))
        for row, p_start, dur in targets:
            if abs(target_dur - dur) <= 1e-6:
                continue
            st_key = round(p_start) if abs(p_start - round(p_start)) < 1e-6 else p_start
            en_key = st_key + target_dur
            ticks_to_map.add(st_key)
            ticks_to_map.add(en_key)
            planned_ticks.append((row["event_id"], None, None, None, en_key, st_key))

    elif params.action == "scale_length" and stretch:
        if not math.isfinite(params.factor) or params.factor <= 0:
            raise ValueError("scale_length requires positive factor.")
        if params.factor == 1.0:
            # R10-C3 (CODEX P2): an identity stretch is a no-op; nothing is rounded or sent.
            extra["controllers_moved"] = 0
            return TransformNotesResult(part_id=part.id, action=params.action, matched_note_count=len(targets),
                                        changed_count=0, status="no_change", changed=[], batches=[], **extra)
        anchor, cc_moves = _plan_stretch(params, targets, controllers, start_tick, end_tick, planned_ticks, ticks_to_map)
        extra["anchor_tick"] = int(anchor) if float(anchor).is_integer() else anchor

    elif params.action == "strum":
        strum_meta: dict = {}
        extra["chords"] = _plan_strum(params, grid, targets, planned_ticks, ticks_to_map, summary_out=strum_meta)
        if preview_strum:
            return _preview_strum472(part.id, targets, planned_ticks, strum_meta, extra["chords"], engine.edit)

    elif params.action == "scale_length":
        if not math.isfinite(params.factor) or params.factor <= 0:
            raise ValueError("scale_length requires positive factor.")
        for row, p_start, dur in targets:
            if params.factor == 1.0:
                continue
            new_dur = dur * params.factor
            if engine is None:
                new_dur = max(1.0, round(new_dur))
            if abs(new_dur - dur) <= 1e-6:
                continue
            st_key = round(p_start) if abs(p_start - round(p_start)) < 1e-6 else p_start
            en_key = st_key + new_dur
            ticks_to_map.add(st_key)
            ticks_to_map.add(en_key)
            planned_ticks.append((row["event_id"], None, None, None, en_key, st_key))

    else:
        raise ValueError(f"Unsupported transform action: {params.action!r}.")

    if not planned_ticks and not cc_moves:
        return TransformNotesResult(
            part_id=part.id,
            action=params.action,
            matched_note_count=len(targets),
            changed_count=0,
            status="no_change",
            changed=[],
            batches=[],
            **extra,
        )

    # Both native tick planners can move without resizing. Let the
    # older seconds fallback keep planned_ticks with both endpoints.
    fast_ticks = planned_ticks
    if params.action == "humanize" or (params.action == "quantize" and not params.quantize_ends):
        fast_ticks = [(eid,p,v,st,None,orig) for eid,p,v,st,_en,orig in planned_ticks]
    fast = midi_fast.planned_note_ticks(session, part, fast_ticks, checkpoint, moves=cc_moves, sub_tick=stretch or dual_strum)
    if fast is None and dual_strum:
        raise BridgeError("No 16 timing receipt. This plan cannot be retried through a second path.")
    if fast is None and cc_moves:
        raise BridgeError("The stretch could not be expressed as one MIDI engine edit. Nothing was sent.",
                          outcome="not_submitted")
    if fast is not None:
        applied = fast["status"] == "applied"
        confirmed = fast.get("confirmed")
        # R10-C3 (CODEX P1-3): counts are what the host confirmed; unknown is None, never 0. A verified edit whose
        # receipt is pending is in Cubase (counted) and held (failed_batch_outcome applied_pending).
        notes_done = len(planned_ticks) if applied else (confirmed["notes"] if confirmed else None)
        out_fast: TransformNotesResult = {
            "part_id": part.id, "action": params.action, "matched_note_count": len(targets),
            "changed_count": notes_done, "status": fast["status"],
            "changed": [{"id": eid, **({"pitch": p, "note_name": midi_to_note_name(p)} if p is not None else {}),
                         **({"velocity": v} if v is not None else {})}
                        for eid, p, v, *_ in planned_ticks] if applied else [],
            "batches": fast["batches"], **extra}
        if applied and params.action == "strum" and strum_meta:
            out_fast["strum_summary"] = strum_meta
        if params.include_controllers and stretch:
            out_fast["controllers_moved"] = len(cc_moves) if applied else (confirmed["controllers"] if confirmed else None)
        for key in ("error", "request_id", "failed_batch_outcome", "result_unknown", "rounded_to_whole_ticks",
                    "automatic_retry_allowed", "first_difference", "rolled_back", "restored_before_state"):
            if key in fast:
                out_fast[key] = fast[key]
        if stretch and params.include_controllers:
            # R10-C3 (CODEX P1-4): one Cubase History entry per engine request of up to midi_caps.ENGINE_ROWS rows
            out_fast["undo_steps"] = fast.get("undo_steps")
            out_fast["engine_requests"] = fast.get("engine_requests")
            if not applied:
                out_fast["remaining"] = fast.get("remaining")
        if not applied and (fast.get("undo_steps") or 0) > 0:
            out_fast["written"] = True   # earlier requests are in Cubase: partial, never replay the whole transform
        return out_fast
    mapped = map_ticks(session, part, ticks_to_map) if ticks_to_map else {}
    changes: list[PlannedNoteChange] = []
    for eid, new_p, new_v, new_st, new_en, orig_st in planned_ticks:
        start_sec = mapped[new_st].seconds if new_st is not None else None
        dur_sec: float | None = None
        if new_en is not None:
            eff_st = new_st if new_st is not None else orig_st
            dur_sec = mapped[new_en].seconds - mapped[eff_st].seconds
            if dur_sec <= 0:
                raise BridgeError(f"Transform produced non-positive duration for note {eid}.")
        changes.append(
            PlannedNoteChange(
                event_id=eid,
                pitch=new_p,
                velocity=new_v,
                start_seconds=start_sec,
                duration_seconds=dur_sec,
                start_tick=new_st,
                end_tick=new_en,
            )
        )

    res = edit_notes_planned(session, part, changes, checkpoint)
    enriched = [{**row, "note_name": midi_to_note_name(row["pitch"])} for row in res.get("changed") or []]
    out: TransformNotesResult = {
        "part_id": part.id,
        "action": params.action,
        "matched_note_count": len(targets),
        "changed_count": len(enriched),
        "status": res["status"],
        "changed": enriched,
        "batches": res.get("batches") or [],
        **extra,
    }
    if res.get("status") == "applied" and params.action == "strum" and strum_meta:
        out["strum_summary"] = strum_meta
    if "error" in res:
        out["error"] = res["error"]
    return out


# ---------------- R1-C2: stretch (Cubase 16 Stretch Selection, linear) and strum ----------------

_NO_ENGINE = ("include_controllers needs the bridge's one-request MIDI engine (read_midi_parts + edit_midi_part_events, "
              "build 52 or later), so that notes and controllers move as ONE Cubase History entry; it is not available "
              "for this Part. Nothing was sent. Stretch the notes alone (omit include_controllers), or move the "
              "controllers with midi_edit_controls / midi_edit_lane_points.")


def _stretch_snapshot(session: MailboxSession, part: "Part") -> tuple[dict, list[tuple[str, float]]]:
    """ONE read_midi_parts request: notes (legacy snapshot shape) + every CC / Pitch Bend / Aftertouch row as
    (event id, project tick)."""
    from ..core import midi_caps
    from ..core.midi_read_fast import decode7, read_part
    read = read_part(session, part, ["note", *STRETCH_CONTROLLER_KINDS], seconds=False) \
        if midi_caps.engine52(part.project) else None
    if read is None:
        raise BridgeError(_NO_ENGINE, outcome="not_submitted")
    origin = read["origin"]
    events, controllers = [], []
    for r in read["rows"]:
        if r["kind"] == "note":
            events.append({"event_id": r["event_id"], "kind": 1, "note_pitch": r["data1"],
                           "note_velocity_projection": decode7(r["data2_normalized"]),
                           "channel_zero_based": r["channel"], "stored_start_native": r["tick"] - origin,
                           "stored_length_native": r["length_tick"] or 0})
        elif r["kind"] in STRETCH_CONTROLLER_KINDS and isinstance(r["event_id"], str):
            controllers.append((r["event_id"], float(r["tick"])))
    return {"content_origin_tick": origin, "payload": {"events": events}}, controllers


def _whole(value: float) -> int:
    return int(math.floor(value + 0.5))


def _plan_stretch(params: NoteTransformParams, targets: list, controllers: list[tuple[str, float]],
                  start_tick: Tick | None, end_tick: Tick | None, planned: list, ticks_to_map: set) -> tuple[float, list]:
    """Positions and lengths scale around the anchor: t' = anchor + (t - anchor) * factor (linear; Cubase 16's
    Alt-drag ritardando/accelerando curve is not documented and not modelled). The range is start..end when given
    (end exclusive, like the note filter), else first note start .. last note end (inclusive, so a CC at the last
    note's end, e.g. a release value, moves with it)."""
    lo = float(start_tick) if start_tick is not None else min(p for _, p, _ in targets)
    hi = float(end_tick) if end_tick is not None else max(p + d for _, p, d in targets)
    anchor_spec = params.anchor if params.anchor is not None else "start"
    if anchor_spec == "start":
        anchor = lo
    elif anchor_spec == "end":
        anchor = hi
    elif isinstance(anchor_spec, (int, float)) and math.isfinite(anchor_spec) and anchor_spec >= 0:
        anchor = float(anchor_spec)
    else:
        raise ValueError("anchor is 'start', 'end' or a position such as '5.1.1.0'.")
    f = params.factor

    def mapped(t: float) -> int | float:
        # R10-C3 (CODEX P2): the exact image of t, not rounded to a whole tick (a sub-tick result goes on the wire as
        # seconds); only float noise around a whole tick is snapped.
        exact = anchor + (t - anchor) * f
        new = _whole(exact) if abs(exact - _whole(exact)) < 1e-6 else exact
        if new < 0:
            raise ValueError("This stretch would move events before the project start. Use a later anchor or a "
                             "smaller factor. Nothing was sent.")
        return new

    for row, p_start, dur in targets:
        st = mapped(p_start)
        en = max(st + 1, mapped(p_start + dur))
        if st == p_start and en - st == dur:
            continue
        ticks_to_map.update((st, en))
        planned.append((row["event_id"], None, None, st if st != p_start else None, en, p_start))
    moves = []
    if params.include_controllers:
        for event_id, tick in controllers:
            inside = lo <= tick < hi if end_tick is not None else lo <= tick <= hi
            if inside and (new := mapped(tick)) != tick:
                moves.append((event_id, new))
    return anchor, moves


def _plan_strum(params: NoteTransformParams, grid: ScoreGrid, targets: list, planned: list, ticks_to_map: set, *, summary_out: dict | None = None) -> int:
    """Cubase 16 Strum (Note Starts), computed here: a chord is notes whose starts lie within a 32nd note of the
    chord's first note. strength > 0 delays higher notes (low note first), < 0 delays lower notes; |strength| x
    max_spread_ticks is the gap between adjacent notes, never above max_spread_ticks. slope > 0 accelerates (gaps
    shrink), < 0 decelerates. position_pct 100 keeps the first-sounding note in place, -100 the last (earlier notes
    move earlier), 0 centres the strum on the chord's start. Lengths are kept unless fixed_note_ends. velocity_slope adds 0..N across the
    strum order. Host-identical numbers are not claimed (Cubase's scale is undocumented)."""
    s, slope, pos = params.strength, params.slope, params.position_pct
    if not (math.isfinite(s) and -1.0 <= s <= 1.0):
        raise ValueError("strum strength must be -1..1 (sign = direction: + delays higher notes, - lower notes).")
    if not (math.isfinite(slope) and -1.0 <= slope <= 1.0):
        raise ValueError("slope must be -1..1 (+ accelerates, - decelerates).")
    if not (math.isfinite(pos) and -100.0 <= pos <= 100.0):
        raise ValueError("position_pct must be -100..100.")
    if params.max_spread_ticks < 0:
        raise ValueError("max_spread_ticks must be >= 0.")
    tol = grid.ppq / 8.0   # a 32nd note
    chords: list[list] = []
    for item in targets:   # targets are sorted by start
        if chords and item[1] - chords[-1][0][1] <= tol:
            chords[-1].append(item)
        else:
            chords.append([item])
    if params.end_strength is not None:
        return _plan_strum_edges(params, chords, planned, ticks_to_map, summary_out)
    count = 0
    chord_spreads: list[int] = []
    adjacent_gaps: list[int] = []
    notes_moved = 0
    conflicts: list = []
    q = 2.0 ** (-slope)
    for chord in chords:
        if len(chord) < 2:
            continue
        count += 1
        ref = min(p for _, p, _ in chord)
        order = sorted(chord, key=lambda it: (int(it[0]["note_pitch"]), it[0]["event_id"]), reverse=s < 0)
        n = len(order)
        u = [k / (n - 1) for k in range(n)]
        offsets = [abs(s) * params.max_spread_ticks * (n - 1) * (x ** q) for x in u]
        widest = max((b - a for a, b in zip(offsets, offsets[1:])), default=0.0)
        if widest > params.max_spread_ticks > 0:
            offsets = [o * params.max_spread_ticks / widest for o in offsets]
        shift = -offsets[-1] * (1.0 - pos / 100.0) / 2.0
        chord_starts: list[int] = []
        for k, (row, p_start, dur) in enumerate(order):
            st = _whole(ref + offsets[k] + shift)
            if st < 0:
                raise ValueError("This strum would move notes before the project start. Use position_pct=100. "
                                 "Nothing was sent.")
            if params.fixed_note_ends:
                en = _whole(p_start + dur)
                if st >= en:
                    conflicts.append((row, p_start, en, st, chord, ref, k, offsets, shift))
                    continue
            else:
                en = st + _whole(dur)
            chord_starts.append(st)
            cur_v = int(row["note_velocity_projection"])
            new_v = max(1, min(127, cur_v + _whole(params.velocity_slope * u[k]))) if params.velocity_slope else cur_v
            moved = st != p_start or en - st != dur
            if not moved and new_v == cur_v:
                continue
            if moved:
                ticks_to_map.update((st, en))
                notes_moved += 1
            planned.append((row["event_id"], None, new_v if new_v != cur_v else None,
                            st if moved else None, en if moved else None, p_start))
        if len(chord_starts) >= 2:
            chord_spreads.append(max(chord_starts) - min(chord_starts))
            adjacent_gaps.extend(b - a for a,b in zip(chord_starts, chord_starts[1:]))
    if conflicts:
        # R10-C3 (CODEX P2): with fixed_note_ends a start that reaches the kept end has no valid note left. Never
        # lengthen it silently: refuse before sending and name the notes and the spread that fits.
        m = float(params.max_spread_ticks)
        limits = []
        for row, p_start, end, st, chord, ref, k, offsets, shift in conflicts:
            c = (offsets[k] + shift) / m if m > 0 else 0.0
            if c > 0:
                limits.append(math.floor((end - 1 - ref) / c))
        fit = max(0, min(limits)) if limits else 0
        named = "; ".join(f"{r['event_id']} (pitch {int(r['note_pitch'])}, start {p:g}, fixed end {e}, strum start {s})"
                          for r, p, e, s, *_ in conflicts[:6]) + (" ..." if len(conflicts) > 6 else "")
        raise ValueError(
            f"strum with fixed_note_ends would move {len(conflicts)} note start(s) to or past their fixed end: {named}. "
            f"Nothing was sent. Use max_spread_ticks <= {fit} for these notes, a smaller strength, or "
            "fixed_note_ends=false (lengths kept, ends move).")
    if summary_out is not None:
        summary_out.update(
            chords_strummed=count if notes_moved else 0,
            notes_moved=notes_moved,
            max_spread_ticks_unit="adjacent_note_gap",
            adjacent_gap_limit_ticks=params.max_spread_ticks,
            adjacent_gap_ticks_min=min(adjacent_gaps,default=0),
            adjacent_gap_ticks_max=max(adjacent_gaps,default=0),
            spread_ticks_unit="first_to_last_note",
            spread_ticks_min=min(chord_spreads) if (notes_moved and chord_spreads) else 0,
            spread_ticks_max=max(chord_spreads) if (notes_moved and chord_spreads) else 0,
        )
    return count


def _preview_strum472(part_id, targets, plans, summary, chords, edit):
    """The same timing plan that would be sent for ordinary strum. No native Apply or Reset."""
    notes = {row["event_id"]:(row,start,duration) for row,start,duration in targets}
    planned = []
    for key, _, velocity, start, end, _ in plans:
        row, begin, length = notes[key]
        if start is not None:
            edit.local(start, f"note {key}")
        start = begin if start is None else start
        end = start + length if end is None else end
        if end <= start:
            raise ValueError(f"Note {key} must end after its start.")
        before_v = int(row["note_velocity_projection"])
        planned.append({"id":key, "pitch":int(row["note_pitch"]),
                        "project_start_tick":start, "project_end_tick":end,
                        "duration_ticks":end-start, "velocity":before_v if velocity is None else velocity,
                        "start_delta_ticks":start-begin, "end_delta_ticks":end-(begin+length)})
    return dict(status="preview", preview=True, action="strum", strum_method="note_timing",
                timing_basis="project_ticks", part_id=part_id, matched_note_count=len(targets),
                planned_count=len(planned), planned=planned, chords=chords, strum_summary=summary,
                changed_count=0, changed=[], submitted=False, writes_performed=0, batches=[])


def _strum_fraction(x, bend):
    # Empirical fit to observed geometry. Invert x=t-b*t*(1-t) on [0,1].
    # Rationalise the root near zero. Reflection avoids cancellation at x=1.
    if x == 0 or x == 1 or bend == 0:
        return x
    if bend < 0:
        return 1.0 - _strum_fraction(1.0 - x, -bend)
    t = 2.0*x / (1.0 - bend + math.sqrt((1.0-bend)**2 + 4.0*bend*x))
    return 2.0*t - x


def _strum_edge(n, strength, bend, limit):
    span = abs(strength) * limit * (n-1)
    curve = [span * _strum_fraction(i/(n-1), bend) for i in range(n)]
    # Preserve the existing API's upper bound on a single adjacent gap.
    largest = max(b-a for a,b in zip(curve,curve[1:]))
    if largest > limit:
        curve = [x * limit / largest for x in curve]
    if strength < 0:
        curve.reverse()
    return curve


def _plan_strum_edges(params, chords, planned, ticks_to_map, summary_out):
    """Optional two-edge note timing. Use only the caller's selected musical events."""
    limit = params.max_spread_ticks
    attack, release = params.strength, params.end_strength
    start_spans, end_spans, gaps = [], [], []
    moved = groups = changed = 0
    for chord in chords:
        n = len(chord)
        if n < 2:
            continue
        groups += 1
        order = sorted(chord, key=lambda item:(int(item[0]["note_pitch"]), item[0]["event_id"]))
        on = _strum_edge(n, attack, params.slope, limit)
        off = _strum_edge(n, release, params.end_slope or 0.0, limit)
        lead = chord[0][1] - max(on) * ((100.0-params.position_pct)/200.0)
        tail_span = max(off)
        local = False
        for i,(row, previous, length) in enumerate(order):
            note = row["event_id"]
            start = lead + on[i] if attack and limit else previous
            # An explicit release curve uses original ends as its anchors.
            # Otherwise sustain the duration or keep the original note-off.
            if release and limit:
                end = (previous + length) + (off[i]-tail_span)
            elif params.fixed_note_ends:
                end = previous + length
            else:
                end = start + length
            if not (math.isfinite(start) and math.isfinite(end) and 0 <= start < end):
                raise ValueError(f"Note {note}: invalid strum interval [{start:g},{end:g}). "
                                 "Reduce the spread or change position_pct. Nothing was sent.")
            ordinal = n-1-i if attack < 0 else i
            velocity = int(row["note_velocity_projection"])
            new = max(1,min(127,velocity + _whole(params.velocity_slope * ordinal / (n-1)))) if params.velocity_slope else velocity
            start_moved = start != previous
            resized = abs((end-start)-length) > 1e-6
            if not start_moved and not resized and new == velocity:
                continue
            if start_moved or resized:
                moved += 1
                ticks_to_map.update((start,end))
            local = True
            planned.append((note, None, new if velocity != new else None, start if start_moved else None,
                            end if resized else None, previous))
        changed += int(local)
        start_spans.append(max(on))
        end_spans.append(tail_span)
        gaps.extend(abs(b-a) for a,b in zip(on,on[1:]))
    if summary_out is not None:
        summary_out.update(chords_strummed=changed, notes_moved=moved,
                           timing_model="quadratic_note_timing", timing_origin="current_note_positions",
                           inspector_edited=False, native_offsets_written=False,
                           max_spread_ticks_unit="adjacent_note_gap", adjacent_gap_limit_ticks=limit,
                           adjacent_gap_ticks_min=min(gaps,default=0), adjacent_gap_ticks_max=max(gaps,default=0),
                           spread_ticks_unit="first_to_last_note", spread_ticks_min=min(start_spans,default=0),
                           spread_ticks_max=max(start_spans,default=0),
                           release_offset_span_ticks_max=max(end_spans,default=0))
    return groups
