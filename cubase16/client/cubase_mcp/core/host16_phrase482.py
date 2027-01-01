"""Only called when a track has no verified Part covering these notes and CCs.
Create the Part using the existing native tool, then use the regular single MIDI edit.
"""
from __future__ import annotations

from math import nextafter
from types import SimpleNamespace

from . import host16_reads as R
from .mailbox import BridgeError
from .music import Position, ProjectTick


def bounds(target, notes, ticks):
    """A note ending on a barline occupies the previous bar. A CC on it starts the next."""
    from ..facade import CubaseStudio
    from .host16_part_tools import _span
    grid = target.grid
    if grid is None:
        raise BridgeError("No Part spans this phrase and Cubase did not return the meter map for a new Part.",
                          outcome="not_submitted")
    lo, end = _span(notes, grid) if notes else (min(ticks), max(ticks))
    first = min(lo, min(ticks)) if ticks else lo
    last = nextafter(end, float("-inf"))
    if ticks:
        last = max(last, max(ticks))
    a = CubaseStudio._bar_of_tick(grid, first)
    b = CubaseStudio._bar_of_tick(grid, last)
    return a, b, grid.tick(Position(bar=a)), grid.tick(Position(bar=b+1))


def _preflight(target, notes, controls, ticks, channel, start, point_plan, tool):
    from . import host16_writes as W, host16_midi_program as curves
    only = target.only
    features = only.status["read_chain"]["midi_features"]
    W.check_note_releases(only, notes)
    if len(notes) + len(point_plan or controls or ()) > W.MAX_ROWS:
        raise ValueError(f"At most {W.MAX_ROWS} MIDI events can change in one request.")
    ladder = W.Ladder(target.session, only, target.project)
    ladder.require_edits(tool)
    if W.G.modern(only) and features.get("edit_acquisition_confirmed") is not True:
        raise ladder.refuse(tool, "edit_object_acquisition_unconfirmed")
    if point_plan or controls and any(getattr(c, "curve", None) for c in controls):
        # No prospective Part ID or token is fabricated. The actual edit rechecks ownability.
        probe = SimpleNamespace(extended=set(features.get("extended_rows") or ()),
                                expected_part=features.get("expected_part") is True, only=only,
                                ladder=ladder, tool=tool,
                                local=lambda t, _label: W._exact(float(t)-float(start)))
        if point_plan:
            curves.check_new_rows(probe, point_plan)
            curves._insert(probe, point_plan)
            return
        plan = [(c, "cc", t, c.channel or channel, c.controller, c.value)
                for c,t in zip(controls, ticks, strict=True)]
        curves.check_new_rows(probe, plan)
        for point in controls:
            curves._wire_shape(probe, point, {})


def create_and_insert(target, notes, controls, ticks, channel, groups, checkpoint, *, point_plan=None, tool="midi_add_notes"):
    from . import host16_writes as W
    from .host16_part_tools import _scoped_catalog, _fits, _span
    from .host16_part_fill import _ComposeTracks
    from .host16_session import Session16, Turn
    from .part_create import create_midi_part
    a, b, start, end = bounds(target, notes, ticks)
    _preflight(target, notes, controls, ticks, channel, start, point_plan, tool)
    track_id = f"{target.project.id}.{target.owner}"
    turn = Turn("part_create" if point_plan else tool, project_id=target.project.id)
    s = Session16(target.session, target.only, turn)
    project = s.project
    # The creator resolves this qualified track ID against its own current
    # snapshot and preview. Do not reselect by name or compare unrelated Parts.
    lo, hi = _span(notes, target.grid) if notes else (min(ticks), max(ticks))
    if ticks:
        lo, hi = min(lo, min(ticks)), max(hi, nextafter(float(max(ticks)), float("inf")))
    name = (target.track_label + " Part").strip()
    if len(name.encode("utf-16-le")) > 510:
        name = name.encode("utf-16-le")[:510].decode("utf-16-le", "ignore")
    if checkpoint is not None:
        checkpoint()
    steps = _ComposeTracks()
    steps.turn, steps.track_id, steps.stage = turn, track_id, "part_create"
    try:
        made = create_midi_part(s, project, track_id, name, ProjectTick(project_tick=start),
                               ProjectTick(project_tick=end), True, checkpoint)
        steps.part(made)
        part_id = made.get("part_id")
        if (made.get("status") != "applied" or not part_id or
                made.get("outcome") in ("unknown","applied_pending") or made.get("result_unknown") or
                turn.uncertain_write is not None or turn.pending_receipt is not None):
            steps.stage = "part_create"
            return steps.finish({"error":made.get("error") or "Part creation not confirmed. No events sent."}), target.grid, groups, target.grid.ppq
        target.used = {"created":True, "track_id":track_id, "part_id":part_id,
                       "name":name, "bars":f"{a}..{b}"}
        # Only the returned qualified ID may be written. Never resolve the name again.
        steps.stage = tool
        edit = W._Edit(target.session, target.only, part_id, tool)
        node = edit.node
        if node is None:
            _, actual = _scoped_catalog(R.read_tree(target.session, project, target.only), project, track_id)
            node = actual.get(edit.ref)
        if (edit.project.id != project.id or edit.part_id != part_id or not node or
                node.get("parent_event_ref") != target.owner or not _fits(edit.entry, lo, hi)):
            raise BridgeError("The new Part no longer matches its track or time span. No events sent.",
                              outcome="not_submitted")
        if checkpoint is not None:
            checkpoint()
        if point_plan:
            from .host16_midi_program import _apply_plan483
            out = _apply_plan483(edit, point_plan, checkpoint, cc=tool=="midi_add_controls")
            out["part_used"] = target.used
            grid, ppq = target.grid, target.grid.ppq
        else:
            out, grid, groups, ppq = W._insert_phrase(edit, notes, controls, ticks, channel, target, groups, checkpoint)
        if out.get("status") != "applied":
            steps.finish(out)
        return out, grid, groups, ppq
    except (BridgeError, ValueError, KeyError, TypeError, AttributeError, IndexError) as exc:
        # A created Part is a real, separate host step. Never replay, Undo, or conceal it.
        failure = steps.finish({}, exc)
        if getattr(target, "used",None):
            failure["part_used"] = target.used
        return failure, target.grid, groups, target.grid.ppq
