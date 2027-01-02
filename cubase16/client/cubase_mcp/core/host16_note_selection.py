"""Project selection of MIDI notes in the Key Editor, independent of timing transforms and clip selection."""
from __future__ import annotations

from . import host16_reads as R, host16_contract as C, host16_outcomes as O
from .host16_ladder import _check_scope
from .host16_midi_details import event_id
from .host16_score import _id
from .mailbox import BridgeError
from .prewrite_refusals import PreWriteRefusal

OP = "set_midi_note_selection"
ACTIONS = ("replace", "add", "remove", "toggle", "clear", "all", "invert")
WHOLE_PART_ACTIONS = ("clear", "all", "invert")


def validate(note_ids, add, *other_selectors, note_action=None):
    if any(x is not None for x in other_selectors):
        raise ValueError("Use a separate project_select step for tracks, clips or a time range.")
    if type(add) is not bool:
        raise ValueError("add must be true or false.")
    if note_action is not None:
        if not isinstance(note_action, str) or note_action not in ACTIONS:
            raise ValueError(f"note_action must be one of {', '.join(ACTIONS)}.")
        if add and note_action != "add":
            raise ValueError("Do not combine add=True with a different note_action.")
        action = note_action
    else:
        action = "add" if add else "replace"
    if action in WHOLE_PART_ACTIONS:
        if note_ids not in (None, []):
            raise ValueError(f"note_action='{action}' operates on the whole Part and takes no note_ids.")
        return [], action
    if note_ids is None:
        raise ValueError("Supply note_ids to select notes (or note_action='all'|'clear'|'invert'). "
                         "For a read use midi_read_notes(scope='editor_selection').")
    if isinstance(note_ids, str):
        note_ids = [note_ids]
    if not isinstance(note_ids, list) or any(not isinstance(i, str) or not i for i in note_ids):
        raise ValueError("Use note IDs from midi_read_notes, or [] to clear the note selection.")
    return note_ids, action


def _resolve(s, project, part, ids):
    prefix = project.id + "."
    ref = None
    if part is not None:
        if not isinstance(part, str) or not part.strip():
            raise ValueError("Provide a Part ID or unique name, or omit part for the current editor.")
        if R.scoped_id(part):
            if not part.lower().startswith(prefix):
                raise ValueError("The Part belongs to another project.")
            ref = part.lower()[len(prefix):]
        else:
            if part == "@selected":
                owner, ref, _, _ = R._target(s.real, s.only, None, "part", edit=True)
            else:
                owner, ref, _, _ = R._target(s.real, s.only, part, "part_selection")
            if owner.id != project.id:
                raise ValueError("The project changed while resolving the Part.")
        if not _id(ref):
            raise ValueError("The requested Part could not be identified.")
    names = {}
    for value in ids:
        owner, dot, _ = value.lower().rpartition(".")
        if dot:
            if not owner.startswith(prefix) or not _id(owner[len(prefix):]):
                raise ValueError("A note ID is outside this project.")
            ref = ref or owner[len(prefix):]
            if owner != prefix + ref:
                raise ValueError("Use one project_select step per MIDI Part.")
        names[event_id(value, prefix + (ref or ""))] = None
    return ref, list(names)


def _verified_list(value):
    return isinstance(value, list) and all(_id(i) for i in value) and len(value) == len(set(value))


def _verify(r, project, ref, requested, action, out):
    _check_scope(project, r, sent=True, project=True)
    actual = r.get("part_id")
    before = r.get("before_note_ids")
    selected = r.get("selected_note_ids")
    if (r.get("operation") != OP or r.get("project_root") != project.root or not _id(actual)
            or ref is not None and ref != actual or not _verified_list(selected)
            or type(r.get("id")) is not int or not 0 < r["id"] < 2**64
            or r.get("selection_verified") is not True or type(r.get("selected_count")) is not int
            or r["selected_count"] != len(selected) or r.get("active_project_changed")
            or r.get("part_changed") or r.get("session_changed")):
        raise ValueError(r.get("error") or "Cubase did not verify the selected notes for this Part.")
    part_id = f"{project.id}.{actual}"
    out.update(project_id=project.id, part_id=part_id, note_ids=selected, selected_note_ids=selected,
               selected_count=len(selected), qualified_note_ids=[f"{part_id}.{i}" for i in selected])
    if not _verified_list(before):
        raise ValueError("The original note selection was not reported.")
    out.update(before_note_ids=before)
    old, now = set(before), set(selected)
    req_set = set(requested)
    if action == "replace":
        match = now == req_set
    elif action == "add":
        match = now == old.union(req_set)
    elif action == "remove":
        match = now == old.difference(req_set)
    elif action == "toggle":
        match = now == old.symmetric_difference(req_set)
    elif action == "clear":
        match = not now
    elif action == "all":
        match = old.issubset(now)
    elif action == "invert":
        match = old.isdisjoint(now)
    else:
        match = False
    if (r.get("ok") is not True or r.get("error") or O.uncertain(r)
            or r.get("status") in ("incomplete", "failed", "refused")
            or r.get("outcome") in ("not_submitted", "failed", "refused")
            or type(r.get("submitted")) is not bool or r.get("changed") is not (old != now)
            or old != now and not r["submitted"] or not match
            or "action" in r and r["action"] != action
            or "add" in r and r["add"] is not (action == "add")
            or r.get("effect_verified") is False):
        raise ValueError(r.get("error") or "The native note selection differs from the requested selection.")
    for key in ("history_unchanged", "project_touched", "selection_source", "editor_view_verified",
                "active_editor_verified", "native_Submit_called", "native_Undo_called"):
        if key in r:
            out[key] = r[key]
    out.update(status="applied" if r["changed"] else "unchanged", changed=r["changed"],
               submitted=r["submitted"], selection_verified=True)


def _execute(s, part, ids, action, project_id, checkpoint):
    p = s.project
    if project_id is not None and (not isinstance(project_id, str) or project_id.lower() != p.id):
        raise BridgeError("The requested project is not active. No note selection was sent.", outcome="not_submitted")
    ref, requested = _resolve(s, p, part, ids)
    suffix = f":add={int(action == 'add')}" if action in ("replace", "add") else f":action={action}"
    wire = f"{OP}:{p.wire}:part={ref or 'current'}:events={','.join(requested) or 'none'}{suffix}"
    out = dict(target="midi_notes", note_action=action, add=(action == "add"),
               requested_note_ids=requested, automatic_retry_allowed=False)
    reply = {}
    try:
        answer = s.native(wire, writes=True, checkpoint=checkpoint)
        if not isinstance(answer, dict):
            raise ValueError("Missing note selection receipt.")
        reply = answer
        if reply.get("id") is not None:
            out["request_id"] = str(reply["id"])
        _verify(reply, p, ref, requested, action, out)
    except (BridgeError, ValueError, OSError, TypeError, AttributeError, KeyError) as exc:
        if isinstance(exc, PreWriteRefusal) and isinstance(exc.reply, dict):
            reply = exc.reply
        rid = reply.get("id") or getattr(exc, "request_id", None)
        if rid is not None:
            out["request_id"] = str(rid)
        refused = (getattr(exc, "outcome", None) == "not_submitted" or isinstance(exc, PreWriteRefusal)
                   or (reply.get("ok") is False and reply.get("submitted") is False
                       and reply.get("outcome") == "not_submitted"))
        if refused and not C.executed(reply) and not O.uncertain(reply) and not reply.get("session_changed"):
            return dict(out, status="refused", submitted=False, outcome="not_submitted",
                        error=reply.get("error") or str(exc))
        s.turn.hold(OP, {**reply, "id": rid, "result_unknown": True, "error": str(exc)})
    return out


def run(studio, *, part=None, note_ids=None, note_action=None, project_id=None, add=False, checkpoint=None,
        tracks=None, parts=None, audio_events=None, audio_parts=None, time_range=None, range_action=None):
    from ..facade16 import _census16, _with_session
    ids, action = validate(note_ids, add, tracks, parts, audio_events, audio_parts, time_range, range_action,
                           note_action=note_action)
    only = _census16(studio)
    chain = only.status.get("read_chain") if only is not None else None
    features = chain.get("midi_features") if isinstance(chain, dict) else None
    if not isinstance(features, dict) or features.get("note_selection_v1") is not True:
        raise BridgeError("The current bridge has not reported native note selection. No selection was sent.",
                          outcome="not_submitted")
    return _with_session(studio, only, "project_select",
                         lambda s: _execute(s, part, ids, action, project_id, checkpoint))
