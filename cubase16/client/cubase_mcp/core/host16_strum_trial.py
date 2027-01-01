"""Native Strum on the current Key Editor selection. Never run after a slider gesture."""
from __future__ import annotations

import math
import re

from . import batch_scope, host16_reads as R, host16_score as score, host16_timecmd as timer
from .mailbox import BridgeError


ACTIONS = {"native_strum_reset": "Reset Strum", "native_strum_apply": "Apply Strum"}


def _snapshot(s, part=None):
    project, scope = s.project, "editor_selection"
    ref = None
    if part is not None:
        if not isinstance(part, str) or not part:
            raise ValueError("Only a current Part ID or unique name can qualify the existing Key Editor selection.")
        if part.startswith(project.id + ".") and score._id(part[len(project.id)+1:]):
            ref = part[len(project.id)+1:]
        else:
            owner, ref, _, _ = R._target(s.real, s.only, part, scope)
            if owner.id != project.id or not ref:
                raise ValueError("The requested Part is not in the same project.")
    features = s.only.status["read_chain"]["midi_features"]
    # This binding is part of the ordinary editor Strum observation.
    # Older bridges emitted it only alongside the lyric audit projection.
    flags = (":strum=1" if features.get("strum_binding_v1") is True and features.get("strum") is True
             else score.options(features, scope))
    ref, _, reply, entry, events, origin = R.scoped_events(
        s.real, s.only, project, ref, None, None, scope, flags)
    part_id = f"{project.id}.{ref}"
    current = features.get("strum_editor_v1") is True
    marks = R._editor_fields476(entry)
    if marks and not current:
        raise ValueError("Native Strum needs a current editor selection token for Part marks.")
    stamp = entry.get("strum_editor_selection" if current else "strum_trial_selection")
    if current and entry.get("strum_trial_selection", stamp) != stamp:
        raise ValueError("The Key Editor returned conflicting selection tokens.")
    if not stamp and entry.get("expected_part_reason") == "score_events_not_in_the_midi_write_scope":
        raise ValueError("The Part contains score events outside the MIDI write scope. "
                         "Inspect the whole Part with midi_read_notes(native_score=true).")
    if not stamp and type(entry.get("editor_context_count")) is int and entry["editor_context_count"] > 1:
        raise ValueError("The Key Editor currently contains multiple Part contexts. "
                         "Cubase did not identify one complete native Strum selection.")
    observed = score.observe(entry, events, features, ref, part_id, scope).get("strum", {})
    if (reply.get("score_project_root") != project.root or
            not score._id(ref) or observed.get("state") != "served" or observed.get("unreadable") or
            not isinstance(stamp, str) or not re.fullmatch("[0-9a-f]{16}", stamp) or not int(stamp,16)):
        raise ValueError("Native Strum needs selected notes from one Part and a native selection token. "
                         "Selecting the Part alone does not select its notes.")
    offsets = {row["id"]: row for row in observed["rows"]}
    notes, other = {}, {}
    for row in events:
        eid = row["event_id"]
        if row["kind"] != "note":
            other[eid] = row
            continue
        if not all(R._num(row.get(k)) for k in ("tick","length_tick","data2_normalized")):
            raise ValueError("Incomplete timing or velocity in the selected notes.")
        note = {k: row.get(k) for k in ("tick","length_tick","channel","data1","data2_normalized",
                                         "release_byte","muted","note_expression")}
        note["strum"] = offsets.get(eid)
        notes[eid] = note
    if not notes:
        raise ValueError("Select notes in the current Key Editor Part.")
    if marks:
        # Source must still match after dispatch. Never synthesize a window binding.
        return ref, stamp, notes, (part_id, origin, None, None, other, marks)
    return ref, stamp, notes, (part_id, origin, entry.get("current_context_index"),
                              entry.get("editor_binding_stamp"), other)


def _timing(note):
    offset = note["strum"] or {}
    return (note["tick"] - offset.get("start_offset_tick", 0),
            note["length_tick"] - offset.get("length_offset_tick", 0))


def _review(out, why):
    return dict(out, status="incomplete", outcome="unknown", result_unknown=True, effect_verified=False,
                strum_effect="unknown", error=why)


def _compare(out, before, after, reset):
    _, _, a, origin = before
    _, _, b, destination = after
    if origin != destination or a.keys() != b.keys():
        return _review(out, "The editor Part, selected events or another selected lane changed.")
    if isinstance(origin[3],str) and re.fullmatch(r"[0-9a-f]{16}",origin[3]):
        out["editor_context"] = dict(binding_stamp=origin[3], current_context_index=origin[2],
                                     same_binding_observed=True)
    changed = [k for k in a if a[k] != b[k]]
    out.update(changed=[dict(id=k, before=a[k], observed=b[k],
                             start_delta_ticks=b[k]["tick"]-a[k]["tick"],
                             length_delta_ticks=b[k]["length_tick"]-a[k]["length_tick"],
                             end_delta_ticks=math.fsum((b[k]["tick"]-a[k]["tick"],
                                                        b[k]["length_tick"]-a[k]["length_tick"])))
                        for k in changed], changed_count=len(changed),
               selected_note_count=len(b), unchanged_note_count=len(b)-len(changed),
               timing_basis="project_ticks", strum_method="native_editor")
    if not changed:
        return dict(out, status="unchanged", outcome="no_observed_change", effect_verified=False,
                    strum_effect="unchanged", cleared_offset_count=0,
                    note="Cubase executed the command. No change was measured on the selected notes. "
                         "The Strum panel settings were not read. Check the start and end strengths in "
                         "the Key Editor. Moving a slider acts immediately. Do not repeat the command.")
    for k in changed:
        if (any(a[k][field] != b[k][field] for field in a[k] if field not in ("tick","length_tick","strum"))
                or not all(math.isclose(x, y, rel_tol=0., abs_tol=1e-7) for x,y in zip(_timing(a[k]),_timing(b[k])))):
            return _review(out, "Changes outside the measured Strum timing. Inspect the observations.")
    # Apply can remove every existing STSt/STLe record. The already
    # checked base times prove the restoration, not the panel settings.
    # Never accept bare movement, or a partial disappearance as a full clear.
    cleared = [k for k in changed if a[k]["strum"] is not None and b[k]["strum"] is None]
    empty = all(n["strum"] is None for n in b.values())
    full_clear = empty and len(cleared) == len(changed)
    updated = any(b[k]["strum"] and a[k]["strum"] != b[k]["strum"] for k in changed)
    if (reset and not empty) or (not reset and not (updated or full_clear)):
        return _review(out, "The selected notes do not establish the requested native Strum change.")
    return dict(out, status="applied", outcome="applied", effect_verified=True,
                strum_effect="cleared_offsets" if full_clear else "updated_offsets", cleared_offset_count=len(cleared),
                verified_by="selected_note_ids_start_length_and_STSt_STLe", settings_read_back=False)


def _belongs(record, ref, current):
    return (isinstance(record,dict) and record.get("strum_editor_v1" if current else "strum_trial") is True and
            record.get("strum_part") == ref and record.get("effect_verified") is False)


def _perform204(s, action, *, part, event_ids, checkpoint, queue204):
    name = ACTIONS[action]
    out = dict(action=action, command=name, scope="editor_selection", settings_read_back=False, effect_verified=False,
               do_not_replay=True, automatic_retry_allowed=False)
    features = (s.only.status.get("read_chain") or {}).get("midi_features") or {}
    functions = timer._timer_features(s.only.status)
    current = features.get("strum_editor_v1") is True
    if (("strum_editor_v1" in features and not current) or features.get("editor_selection") is not True or
            features.get("strum") is not True or functions.get("command_dispatch_v1") is not True or
            functions.get("command_dispatch_project_v1") is not True):
        return dict(out, status="refused", outcome="not_submitted", submitted=False,
                    error="Native Strum commands require the editor-bound Cubase 16 command path. "
                          "Use midi_read_notes(native_score=true) to inspect existing offsets.")
    with batch_scope.fresh_reads():
        before = _snapshot(s, part)
    ref, stamp, notes, evidence = before
    if len(evidence) > 5:
        out.update(evidence[5])
    if event_ids is not None:
        from .host16_midi_details import event_id as checked_event_id
        event_ids=[checked_event_id(i,f"{s.project.id}.{ref}") for i in event_ids]
    if event_ids is not None and (len(event_ids) != len(notes) or set(event_ids) != notes.keys()):
        raise ValueError("event_ids must match the notes already selected in the Key Editor. No notes were selected or changed.")
    root = s.project.root
    out.update(part_id=f"{s.project.id}.{ref}", selected_note_ids=list(notes))
    encoded = "MIDI|" + name.replace(" ", "%20")
    suffix = "strum_editor" if current else "strum_trial"
    wire = f"dispatch_command:{encoded}:expected_root={root}:{suffix}={ref},{stamp}"
    try:
        queued = s.native(wire, writes=True, checkpoint=checkpoint)
        if isinstance(queued, dict):
            queue204.update(queued)
        out["request_id"] = str(queued.get("id") or "") or None
        if (queued.get("queued") is False and queued.get("ok") is False and
                queued.get("dispatch_attempted") is False and queued.get("outcome") == "not_submitted" and
                not queued.get("result_unknown")):
            return dict(out, status="refused", queued=False, submitted=False, outcome="not_submitted",
                        dispatch_attempted=False, error=queued.get("error"))
        if (not _belongs(queued, ref, current) or queued.get("ok") is not True or
                queued.get("queued") is not True or queued.get("result_unknown")):
            return _review(out, "Missing or mismatched Strum queue receipt.")
        ack = timer._timer_receipt(s, queued, root, encoded)
        out.update(ack)
        job = ack.get("command_dispatch_job")
        if not _belongs(job, ref, current):
            return _review(out, ack.get("error") or "Could not bind the command to the editor Part.")
        if ack.get("outcome") == "not_submitted":
            return dict(out, submitted=False)
        if (ack.get("dispatch_attempted") is not True or job.get("state") != "returned" or
                type(job.get("native_result")) is not int):
            return _review(out, ack.get("error") or "Command did not return a matching result.")
        if job["native_result"] != 0:
            if out.get("editor_view_verified") is False:
                out["hint"] = ("Check the selected notes first. In the Lower Zone the left Editor Inspector > Strum "
                               "acts immediately. Do not send Apply again.")
            return _review(out, "Cubase returned a non-zero native result. Do not repeat the command.")
        out.update(command_executed=True)
        with batch_scope.fresh_reads():
            after = _snapshot(s, out["part_id"])
        return _compare(out, before, after, action=="native_strum_reset")
    except (BridgeError, OSError, TimeoutError, ValueError, KeyError, TypeError, AttributeError) as exc:
        if "request_id" not in out and getattr(exc,"outcome",None) == "not_submitted":
            return dict(out, status="refused", outcome="not_submitted", submitted=False, error=str(exc))
        out.setdefault("request_id",getattr(exc,"request_id",None))
        return _review(out, str(exc))


def _register204(s, queue, out, txn, scope):
    """Index only the native head owned by this completed Strum command.
    The original selection proof governs the action. The timer identity governs
    ownership. The independent note read governs the musical effect.
    """
    job = out.get("command_dispatch_job")
    raw = job.get("strum_history") if isinstance(job, dict) else None
    if (out.get("result_unknown") or out.get("status") not in ("applied","unchanged") or
            out.get("command_executed") is not True or not isinstance(raw,dict)
            or job.get("strum_history_v1") is not True):
        out["strum_history"] = {"state":"unavailable"}
        return False
    state = raw.get("state")
    a, b = raw.get("before_entry"), raw.get("after_entry")
    key = queue.get("id")
    p = s.project
    if (state not in ("registered","changed_unattributed","same_head")
            or not all(x == "0" or score._id(x) for x in (a,b))
            or type(key) is not int or not 0 < key < 2**64
            or type(queue.get("pid")) is not int or queue["pid"] != p.pid
            or type(queue.get("thread")) is not int or queue["thread"] != p.thread
            or queue.get("project_root") != p.root or queue.get("result_unknown")
            or queue.get("fold_entry_registered") or queue.get("fold_entry")
            or (state == "registered" and (a == b or b == "0" or raw.get("owner_request_id") != str(key)))
            or (state != "registered" and "owner_request_id" in raw)
            or (state == "same_head" and a != b)):
        out["strum_history"] = {"state":"unavailable"}
        return False
    out["strum_history"] = {"state":state, "before_entry":a, "after_entry":b}
    if state != "registered":
        return False
    out["strum_history"]["owner_request_id"] = str(key)
    out.update(history_ownership=True, one_host_undo_step=True)
    if timer._timer_features(s.only.status).get("registered_history_owner_v1") is not True:
        return False
    index = getattr(s.real,"history_index",None)
    if index is None or getattr(s.real,"history_project_id",p.id) not in (None,p.id):
        return False
    # Same queue ID as the actual editor command. The status poll's own ID is
    # read-only and must never be used for ownership or by the journal.
    record = dict(ok=True, id=key, pid=queue["pid"], thread=queue["thread"], expected_root=p.root,
                  fold_entry_registered=True, fold_owners_v1=True, fold_entry=b)
    index.observe(p.id,record,scope)
    txn.note_history("dispatch_command",True,record)
    if scope is None or out["status"] == "unchanged":
        out["undo"] = {"tool":"undo_edit","scope":"midi_batch","request_id":str(key)}
        out["undo_note"] = "Targets this command's current registered history step. In a folded batch use the batch undo."
    return True


def execute(s, action, *, part, event_ids, checkpoint):
    from . import transaction as txn
    scope = txn.current()
    queue = {}
    settled = False
    try:
        out = _perform204(s, action, part=part, event_ids=event_ids, checkpoint=checkpoint, queue204=queue)
        if out.get("editor_view_verified") is False and out.get("outcome") == "not_submitted":
            out["hint"] = ("In the Lower Zone use the left Editor Inspector > Strum. "
                           "Adjustments act immediately on selected notes. Do not send Apply again.")
        if queue.get("strum_history_v1") is True and queue.get("queued") is True:
            if out.get("outcome") == "not_submitted" and out.get("dispatch_attempted") is False:
                settled = True
            else:
                settled = _register204(s, queue, out, txn, scope)
        return out
    finally:
        if (not settled and scope is not None and queue.get("strum_history_v1") is True
                and queue.get("queued") is True):
            txn._split(scope,"unconfirmed editor Strum history",None)


def run(studio, only, action, part, event_ids, start, end, anchor, checkpoint, params):
    from inspect import signature
    from ..facade import CubaseStudio
    from ..facade16 import _with_session
    defaults = signature(CubaseStudio.midi_transform_notes).parameters
    if (any(v is not None for v in (start,end,anchor)) or
            any(k not in defaults or defaults[k].default != value for k,value in params.items())):
        raise ValueError("Native Strum uses the existing Key Editor selection and host settings. "
                         "For a calculated timing change use action='strum'.")
    return _with_session(studio, only, "midi_transform_notes",
                         lambda s: execute(s, action, part=part, event_ids=event_ids, checkpoint=checkpoint))
