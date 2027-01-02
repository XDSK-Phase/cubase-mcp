"""Background Part transforms. No editor selection, focus transfer, logical editor or implicit undo."""
from . import host16_writes as W
from .midi_read_fast import decode7
from . import note_cleanup, note_sequence, note_trim

CLEANUP = ("delete_identical_notes", "trim_overlaps_same_pitch", "trim_overlaps_by_onset")
SHIFT = ("nudge", "nudge_start", "nudge_end")
TRIM=("trim_start","trim_end")
ACTIONS = CLEANUP + SHIFT + TRIM + ("reverse_onsets","quantize_lengths")


def targets(edit, requested, start, end):
    ids = None if requested is None else {W.S.turns.resolve(edit, item) for item in requested}
    low = None if start is None else edit.tick(start, "start")
    high = None if end is None else edit.tick(end, "end")
    values = []
    for row in edit.rows:
        if row["kind"] != "note" or ids is not None and row["event_id"] not in ids:
            continue
        tick = row["tick"]
        if low is not None and tick < low or high is not None and tick >= high:
            continue
        values.append(dict(id=row["event_id"], project_start_tick=tick, duration_ticks=row["length_tick"],
                           channel=row["channel"] + 1, pitch=row["data1"], velocity=decode7(row["data2_normalized"]),
                           velocity_normalized=row["data2_normalized"], release_velocity=W._seen_release(row),
                           release_normalized=row.get("release_normalized"), muted=row.get("muted"),
                           note_expression=row.get("note_expression"), attribute_warning=row.get("attribute_warning"),
                           **({"shared_event_token":row["shared_event_token"]} if "shared_event_token" in row else {})))
    found={v["id"] for v in values}
    ignored=sorted(ids - found) if ids is not None else []
    return values, ignored


def _lengths(notes, grid_division, strength):
    from .tick_inputs import grid_ticks
    step = grid_ticks(grid_division)
    if not step or step <= 0:
        raise ValueError("Use a grid_division like 1/16, 1/8T or 1/8D.")
    if type(strength) not in (int, float) or not 0 <= strength <= 1:
        raise ValueError("Length quantization strength must be in 0..1.")
    edits = []
    for row in notes:
        src = row["duration_ticks"]
        # Positive nearest multiple. Exact half-grid ties go to the longer note.
        count = max(1, int(src / float(step) + .5))
        duration = src + (float(step * count) - src) * strength
        if abs(duration - src) > 1e-6:
            edits.append(dict(id=row["id"], duration_ticks=duration))
    return dict(edits=edits, timing_basis="duration", grid_ticks=float(step))


def execute(engine, action, *, event_ids=None, start=None, end=None, shift_ticks=None, gap_ticks=0,
            grid_division="1/16", strength=1,
            preview=False, checkpoint=None, anchor=None, cut_line=None):
    edit = engine.edit
    notes, ignored = targets(edit, event_ids, start, end)
    if action in SHIFT and shift_ticks is None:
        raise ValueError("Pass shift_ticks (negative for earlier, positive for later).")
    if action not in SHIFT and shift_ticks is not None:
        raise ValueError("Use shift_ticks with nudge, nudge_start or nudge_end.")
    if action not in TRIM and (anchor is not None or cut_line is not None):
        raise ValueError("Cut positions are for trim_start or trim_end.")
    cut=line=None
    if action in TRIM:
        if (anchor is None)==(cut_line is None):
            raise ValueError("Specify either anchor or the two endpoints of cut_line.")
        if anchor is not None:
            cut=edit.tick(anchor,"anchor")
        else:
            if (not isinstance(cut_line,list) or len(cut_line)!=2 or
                not all(isinstance(v,dict) and set(v)=={"pitch","position"} for v in cut_line)):
                raise ValueError("cut_line takes two {pitch,position} objects.")
            line=[(v["pitch"],edit.tick(v["position"],"cut_line")) for v in cut_line]
    common = dict(part_id=edit.part_id, action=action, matched_note_count=len(notes),
                  target_scope="part_events", preview=preview, changed_count=0)
    if ignored:
        common["not_in_note_range"] = ignored
    if not notes:
        return dict(common, status="preview" if preview else "no_change", submitted=False,
                    edits=[], delete_ids=[], planned_count=0)
    if action in TRIM:
        spec=note_trim.plan(action,notes,cut_tick=cut,line=line)
    elif action == "quantize_lengths":
        spec=_lengths(notes,grid_division,strength)
        common.update(grid_ticks=spec["grid_ticks"],strength=strength)
    elif action in CLEANUP:
        spec=note_cleanup.plan("delete_doubles" if action=="delete_identical_notes" else action,
                               notes, gap_ticks=gap_ticks if action.startswith("trim_") else 0)
    else:
        spec=note_sequence.plan(action, notes, shift_ticks=shift_ticks if shift_ticks is not None else 0)
    changes, deleted = spec["edits"], spec.get("delete_ids", [])
    # Match TransformEngine's handling of sub-microtick duration noise. Never
    # count an edit whose only payload would be dropped by the native encoder.
    by_id={r["id"]:r for r in notes}
    if changes:
        def effective(change):
            if "start" in change:
                return True
            src=by_id[change["id"]]
            tick=src["project_start_tick"]
            length=W._exact(float(tick+change["duration_ticks"])-float(tick))
            return abs(length-src["duration_ticks"])>1e-6
        changes=[e for e in changes if effective(e)]
    common.update(planned_count=len(changes)+len(deleted))
    if spec.get("conflicts"):
        common["conflicts"]=spec["conflicts"]
    for k in ("timing_basis","before","after","shift_ticks"):
        if k in spec:
            common["plan_"+k]=spec[k]
    if preview or not (changes or deleted):
        return dict(common, status="preview" if preview else "no_change", submitted=False,
                    edits=changes, delete_ids=deleted)
    # Use the same resolved Part, notes and original edit context as the plan.
    # Never refresh and target a different selection, or retry a partial write.
    if deleted:
        rows=["x,"+k for k in deleted]
        raw=edit.result(edit.apply(rows, checkpoint), rows)
        result=W._shape(raw, "deleted_ids", [W.S.current_id(edit,k) for k in deleted] if raw["status"]=="applied" else [])
        common.update(deleted_count=len(result["deleted_ids"]), changed_count=len(result["deleted_ids"]))
    else:
        plans=[]
        for row in changes:
            key=row["id"]
            current=by_id[key]["project_start_tick"]
            tick=row["start"]["project_tick"] if "start" in row else None
            finish=None
            if "duration_ticks" in row:
                finish=(current if tick is None else tick)+row["duration_ticks"]
            plans.append((key,None,None,tick,finish,current))
        result=engine.planned_note_ticks(None,None,plans,checkpoint=checkpoint,sub_tick=True)
        common["changed_count"]=len(result.get("changed") or ())
        W.transform_timing445(engine,result)
        W._outside(edit,result,[x['id'] for x in result.get("changed") or ()])
    if (result.get("result_unknown") or result.get("state_unknown") or
            result.get("failed_batch_outcome") in ("unknown","applied") or
            (result.get("submitted") and result.get("status")=="incomplete")):
        common["changed_count"]=None
        if deleted:common["deleted_count"]=None
    result.update(common)
    return result
