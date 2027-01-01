"""Resize, slip, stretch, split, selection and .mid files of MIDI parts on Cubase 16 (part_edit, parts_batch_move, project_select, midi_file_io): the Cubase 15 tool code, on the 16 session.

The bridge says in read_chain.project_features which of them it serves. Without that word the call keeps today's refusal."""
from __future__ import annotations

RESIZE, SLIP, STRETCH, SPLIT = "part_resize", "part_slip", "part_stretch", "part_split"
SELECT = "part_select"
_EDITS = {"resize_left": RESIZE, "resize_right": RESIZE, "resize_right_normal": "part_resize_right_normal_v1",
          "slip": SLIP, "stretch_left": STRETCH, "stretch_right": STRETCH,
          "split": SPLIT}
MOVE_WIRE, DELETE_WIRE, PARTS_PER_WIRE = 3500, 1200, 512   # characters the bridge takes after the operation name; targets it can hold


def _path(text):
    return tuple(int(x) for x in text.split("."))


def groups(session, items, size, head, limit, text=str, order=None):
    """The groups of one batch tool call. Cubase 15: `size` each, in the caller's order. Cubase 16: as many as one wire
    holds, because one wire is one Undo entry; `order` puts first what does not shift the path of a Part still to come."""
    if type(session).__name__ != "Session16":
        return [items[i:i + size] for i in range(0, len(items), size)]
    out, used = [], 0
    for item in sorted(items, key=order[0], reverse=order[1]) if order else items:
        length = len(text(item)) + 1
        if not out or used + length > limit or len(out[-1]) >= PARTS_PER_WIRE:
            out.append([])
            used = len(head)
        out[-1].append(item)
        used += length
    return out


def move_order(mode, delta):
    """A Part that moves right passes only Parts that lie after it: the last one goes first (and the reverse to the left)."""
    return (lambda entry: float(entry.rsplit(",", 1)[1]), delta > 0) if mode == "move" else None


DELETE_ORDER = (lambda part: _path(part.path), True)   # the last path first: the paths before it stay


def as_asked(rows, refs):
    """The targets of all groups in the order of the call."""
    at = {ref: i for i, ref in enumerate(refs)}
    return sorted(rows, key=lambda row: at.get(row.get("part_id") if isinstance(row, dict) else None, len(at)))


def _argument(name, position, args, kwargs, default=None):
    return args[position] if len(args) > position else kwargs.get(name, default)


_FILES = {"export_part": "smf_export", "export_tracks": "smf_export", "import_into_part": "smf_import"}


def clip_selection(only):
    flags = ((getattr(only,"status",None) or {}).get("read_chain") or {}).get("project_features") or {}
    return flags.get("clip_select_v1") is True and flags.get(SELECT) is True


def available(only, name, args, kwargs):
    if name == "part_edit" and _argument("action", 1, args, kwargs) in _SHARED318:
        return True  # Return a specific refusal before selection on bridges without this operation.
    if name == "project_select" and any(kwargs.get(k) is not None for k in ("parts","audio_events","audio_parts")):
        return True  # report the actual missing clip capability even on an old bridge
    if name == "midi_file_io":
        files = ((getattr(only, "status", None) or {}).get("read_chain") or {}).get("midi_part_features") or {}
        return files.get(_FILES.get(_argument("action", 0, args, kwargs))) is True
    need = (SELECT if name == "project_select" and kwargs.get("tracks") is None else   # tracks: another operation, lane tracks
            _EDITS.get(_argument("action", 1, args, kwargs)) if name == "part_edit" else
            SLIP if _argument("mode", 1, args, kwargs, "move") == "slip" else None)
    chain = (getattr(only, "status", None) or {}).get("read_chain")
    features = chain.get("project_features") if isinstance(chain, dict) else None
    return need is not None and isinstance(features, dict) and features.get(need) is True


def route(name, studio, only, args, kwargs):
    from ..facade16 import _plain, _run
    if name == "part_edit" and _argument("action", 1, args, kwargs) in _SHARED318:
        from .mailbox import BridgeError
        flags = ((only.status.get("read_chain") or {}).get("project_features") or {})
        if flags.get("part_shared_copy_v1") is not True:
            raise BridgeError("not_available_on_build: no native Shared Copy / Real Copy operation on this bridge. "
                              "No selection or edit was sent.", outcome="not_submitted")
        return _run(studio, only, name, lambda view: _shared318(view, *args, **kwargs), parts_only=True)
    if name == "project_select":
        from .mailbox import BridgeError
        flags = ((getattr(only,"status",None) or {}).get("read_chain") or {}).get("project_features") or {}
        audio = kwargs.get("audio_events") is not None or kwargs.get("audio_parts") is not None
        if not audio and kwargs.get("parts") is not None and kwargs.get("add") is True and clip_selection(only):
            kwargs = dict(kwargs, audio_events=[])  # union of all selected object kinds on an audio-capable bridge
        if audio and not clip_selection(only):
            raise BridgeError("not_available_on_build: This Cubase 16 bridge does not serve track-level Audio Event / Audio Part selection "
                              "(set_project_clip_selection). Nothing was changed. Select the clips in the Project window.", outcome="not_submitted")
        if kwargs.get("parts") is not None and flags.get(SELECT) is not True:
            raise BridgeError("not_available_on_build: This Cubase 16 bridge does not serve MIDI Part selection "
                              "(set_project_midi_part_selection). Nothing was changed. Select in Cubase 16. Cubase 15 uses a separate project session.", outcome="not_submitted")
        if kwargs.get("tracks") is not None and flags.get("track_select_v1") is not True:
            raise BridgeError("not_available_on_build: Cubase 16 cannot combine track and clip selection on this bridge. Nothing was changed. Use the local Project window. Cubase 15 uses a separate project session.",
                              outcome="not_submitted")
    return _run(studio, only, name, lambda view: _plain(getattr(view, name))(view, *args, **kwargs),
                parts_only=name == "project_select" and kwargs.get("tracks") is None)


def split_conflict(part, policy, seconds, reply):
    """Validate the submitted cut, not the exact requested tick: Cubase may quantize the boundary."""
    import math
    import re
    from .host16_context import _bound
    from .host16_outcomes import uncertain

    if not _bound(part.project, reply) or reply.get("source_Part_id", part.ref) != part.ref:
        return "source_Part_id_or_project"
    rid = str(reply.get("id"))
    if not re.fullmatch(r"[1-9][0-9]{0,19}", rid) or str(reply.get("mutation_request_id")) != rid:
        return "mutation_request_id"
    if reply.get("crossing_note_policy") != policy or reply.get("requested_position_seconds") != seconds:
        return "split_request"
    if (uncertain(reply) or reply.get("unowned_submission") is True or reply.get("error")
            or not all(reply.get(k) is True for k in (
                "submitted", "ok", "effect_verified", "native_history_owned", "receipt_preserved"))):
        return "split_ownership_or_effect"
    cut, after = reply.get("accepted_position_seconds"), reply.get("after")
    if (type(cut) not in (float, int) or not math.isfinite(cut)
            or not isinstance(after, dict) or after.get("source_removed") is not True):
        return "after.source_removed_or_position"
    seen = {part.ref}
    for side, edge in (("left", "end_seconds"), ("right", "start_seconds")):
        ref, row = reply.get(side + "_Part_id"), after.get(side)
        if (not isinstance(ref, str) or not re.fullmatch("[1-9a-f][0-9a-f]{0,15}", ref) or ref in seen
                or not isinstance(row, dict) or row.get("part_id") != ref):
            return side + "_Part_id"
        seen.add(ref)
        value = row.get(edge)
        # Same tolerance as wr::closeSeconds() for a half's edge vs. the accepted cut.
        if (type(value) not in (int, float) or not math.isfinite(value)
                or abs(value - cut) > 1e-9 * max(1., abs(cut))):
            return "after." + side + "." + edge
    return None


def export_result(session, part, path, reply):
    """A file can already exist when post-rename verification fails. Never replay that publication."""
    from .host16_context import _bound
    from .host16_outcomes import uncertain, unknown
    if (not any(reply.get(k) is True for k in ("ok", "effect_verified", "file_published", "stage_cleanup_failed"))
            and not uncertain(reply)):
        return None  # Ordinary pre-publication refusal: use the established error on both hosts.
    after = reply.get("after")
    rid = reply.get("id")
    parent = part.node.get("parent_event_ref")
    fields = {k: reply[k] for k in (
        "file_published", "stage_cleanup_failed", "write_level_consumed", "project_edited",
        "families", "stored_flags_not_encoded", "track_kind", "content_in_project_ticks",
        "track_timebase_verified", "expression_length_domains", "time_source", "host_verified_on_build",
    ) if k in reply}
    fields.update(part_id=part.id, dest_path=path, after=after)
    conflict = None
    if (not _bound(part.project, reply) or reply.get("project_id", part.project.id) != part.project.id
            or str(reply.get("project_root", part.project.root)).lower().removeprefix("0x") != part.project.root):
        conflict = "project"
    elif reply.get("stage_cleanup_failed") is True:
        conflict = "stage_cleanup_failed"
    elif reply.get("part_id") not in (part.ref, part.id):
        conflict = "part_id"
    elif parent and "track_ref" in reply and reply["track_ref"] != parent:
        conflict = "track_ref"
    elif type(rid) not in (int, str) or not str(rid):
        conflict = "id"
    elif reply.get("project_edited") is True or reply.get("project_touched") is True:
        conflict = "project_edited"
    elif (uncertain(reply) or reply.get("ok") is not True or reply.get("effect_verified") is not True
          or reply.get("file_published") is not True or reply.get("error")):
        conflict = "publication"
    elif not isinstance(after, dict) or after.get("file_verified") is not True:
        conflict = "after.file_verified"
    elif ("format" in after and (type(after["format"]) is not int or after["format"] != 0)
          or "ppqn" in after and (type(after["ppqn"]) is not int or after["ppqn"] != 480)):
        conflict = "after.format_or_ppqn"
    if conflict is None:
        flags = fields.get("stored_flags_not_encoded")
        if isinstance(flags, dict) and any(flags.get(key) for key in ("note_expression","note_attributes","score_events")):
            fields["performance_note"] = ("Keep the CPR for Cubase articulations, per-note expression and notation. "
                                          "score_events counts standalone rows only. See stored_flags_not_encoded.")
        if isinstance(flags, dict) and flags.get("curve_owners"):
            fields["curve_warning"] = (
                "SMF keeps event values, not Cubase interpolation. Linear/Bezier segments can return as hold. "
                "curve_owners includes hold points. Check curve_shape in midi_read_controls or midi_read_lanes.")
        return dict(fields, request_id=str(rid), status="applied")
    op = "export_midi_file_headless"
    session.turn.hold(op, reply)
    return unknown(reply, uncertain_operation=op, receipt_conflict=conflict, **fields)


def stretch_control(only):
    features = ((getattr(only, "status", None) or {}).get("read_chain") or {}).get("project_features") or {}
    return features.get("part_stretch_control_v1") is True


def stretch_conflict(part, side, seconds, reply):
    from .host16_context import _bound
    from .host16_outcomes import uncertain
    import math
    import re
    if "expected_root" not in reply or not _bound(part.project, reply) or reply.get("part_id") != part.ref:
        return "part_or_project"
    rid = str(reply.get("id"))
    if not re.fullmatch(r"[1-9][0-9]{0,19}", rid) or str(reply.get("mutation_request_id")) != rid:
        return "mutation_request_id"
    if reply.get("requested_boundary_seconds") != seconds or reply.get("side") != side:
        return "stretch_request"
    if (uncertain(reply) or reply.get("error") or reply.get("unowned_submission") is True
            or reply.get("undo_available") is False or not all(reply.get(k) is True for k in (
            "submitted", "ok", "effect_verified", "after_complete", "history_grew_by_one", "receipt_preserved"))):
        return "stretch_ownership_or_effect"
    accepted = reply.get("accepted_boundary_seconds")
    before, after = reply.get("before"), reply.get("after")
    if not isinstance(before, dict) or not isinstance(after, dict):
        return "stretch_readback"
    # The 16 reader verifies the actual boundary, not equality with the request.
    # Same tolerance and fixed opposite edge as geom16::readBack.
    for edge in ("start_seconds", "end_seconds"):
        got = after.get(edge)
        want = accepted if (side == "left") == (edge == "start_seconds") else before.get(edge)
        if (not all(type(x) in (int, float) and math.isfinite(x) for x in (got, want))
                or abs(got - want) > 1e-9 * max(1., abs(want))):
            return "after." + edge
    return None


def accepted(reply):
    """The one target of a reply names its accepted edge; the tool code reads it at the top."""
    targets = reply.get("targets")
    if isinstance(targets, list) and len(targets) == 1 and isinstance(targets[0], dict):
        for key in ("accepted_start_seconds", "accepted_boundary_project_seconds"):
            if targets[0].get(key) is not None:
                reply.setdefault("accepted_boundary_seconds", targets[0][key])
    return reply


# Native Project commands. Unlike part_duplicate this never re-inserts MIDI payloads.
_SHARED318 = {
    "duplicate_shared": ("duplicate_shared_midi_part", "Edit|Duplicate as Shared Copy"),
    "to_real_copy": ("make_midi_part_independent", "Edit|To Real Copy"),
}


def _shared_result318(session, project, part, action, selection, reply):
    from .host16_context import _bound
    from .host16_outcomes import uncertain, unknown
    from .host16_contract import executed
    from .host import HEX_HANDLE

    op, command = _SHARED318[action]
    row = dict(reply)
    rid = reply.get("id") if reply.get("id") is not None else reply.get("request_id")
    if rid is not None:
        row["request_id"] = str(rid)
    row.update(action=action, project_id=project.id, source_part_id=part.id,
               selection_before_command=selection, result_part_id=None)
    def full(ref):
        return project.id + "." + ref if (isinstance(ref, str) and HEX_HANDLE.fullmatch(ref)
                                           and int(ref, 16) != 0) else None

    for phase in ("before", "after"):
        key = phase + "_cohort"
        refs = reply.get(key + "_refs")
        ids = [full(ref) for ref in refs] if isinstance(refs, list) else None
        row[key + "_part_ids"] = ids if ids is not None and all(ids) and len(ids) == len(set(ids)) else None
    state = reply.get("outcome")
    count = reply.get("submit_count")
    flags = ("submitted", "write_attempted", "dispatch_attempted")
    silent = all(k not in reply or reply[k] is False for k in flags)
    calls = reply.get("host_calls_this_request")
    refused = reply.get("submitted") is False or (type(calls) is int and calls == 0)
    # A normal scope/ladder refusal can precede the native copy handler and have no copy fields.
    if (state in (None, "not_submitted") and reply.get("ok") is False and silent and refused
            and (state == "not_submitted" or reply.get("error"))
            and ("submit_count" not in reply or (type(count) is int and count == 0))
            and not executed(reply) and not uncertain(reply) and reply.get("result_part_ref") is None
            and reply.get("native_result") is None):
        row.update(outcome="not_submitted", submitted=False)
        row.update(status="incomplete", command_submitted=False, automatic_retry_allowed=False)
        if selection.get("status") == "applied":
            row["do_not_replay"] = True
        return row
    ref = reply.get("result_part_ref")
    observed = full(ref)
    before, after = row["before_cohort_part_ids"], row["after_cohort_part_ids"]
    related = False
    if before and after and part.id in before and observed in after:
        if action == "duplicate_shared":
            # Both positive identities suffice even when unrelated Part data was unreadable.
            related = state == "applied" and observed not in before and set(before).issubset(after)
        elif reply.get("after_cohort_complete") is True and after == [observed]:
            if state == "no_change":
                related = (part.id == observed and before == [part.id]
                           and reply.get("before_cohort_complete") is True)
            else:
                related = len(before) >= 2 and (part.id == observed or observed not in before)
    # Use the native receipt; no new selection read, content scan or compensating command.
    if (not uncertain(reply) and reply.get("ok") is True and not reply.get("error") and _bound(project, reply)
            and related and reply.get("effect_verified") is True and type(count) is int
            and reply.get("source_part_ref") == part.ref and reply.get("command") == command
            and ((state == "applied" and count == 1 and all(reply.get(k) is True for k in flags))
                 or (state == "no_change" and count == 0 and all(reply.get(k) is False for k in flags)
                     and reply.get("native_result") is None))):
        row.update(status=state, command_submitted=state == "applied", result_part_id=observed)
        if observed:
            row["part_id"] = observed
            if action == "duplicate_shared" and state == "applied":
                row["new_part_id"] = observed
        return row
    evidence = {**reply, "id": rid}
    row.update(ok=False, effect_verified=False, result_part_ref=None)
    session.turn.hold(op, evidence)
    return {**row, **unknown(evidence, uncertain_operation=op)}


def _shared318(view, part=None, action=None, position=None, *, crossing_note_policy=None, checkpoint=None):
    from .batch_scope import fresh_reads
    from .host import active_project, checked, midi_parts, selected_clips, track_rows_wire
    from .host16_context import _bound
    from .mailbox import BridgeError
    from .prewrite_refusals import PreWriteRefusal
    from ..adapters.track_ops import resolve_audio_events, select_project_clips

    if position is not None or crossing_note_policy is not None:
        raise ValueError("Omit position and crossing_note_policy. This native command uses the current Part.")
    op, _ = _SHARED318[action]
    with view.mailbox.session() as session:
        with fresh_reads():
            project = active_project(session)
            rows = checked(session, track_rows_wire(project, "all"))
            if not _bound(project, rows):
                raise BridgeError("Active project changed before the MIDI Part command.", outcome="not_submitted")
            parts = midi_parts(rows, project)
            implicit = part is None or part == "@selected"
            if implicit:
                if type(session).__name__ == "Session16" and session.has_range_tool_active():
                    session.prepare_clip_read449(op, checkpoint, clear_range=True)
                # No audio token is accepted as part of this command. selected_clips marks
                # unrecognized selected objects as unknown rather than treating them as absent.
                picked, other = selected_clips(session, parts, {}, project)
                if not picked or len(picked) != 1 or other != []:
                    raise BridgeError("Select one MIDI Part only, or specify its ID. No command was sent.",
                                      outcome="not_submitted")
                part = picked[0]
            target = view._resolve_part(session, project, parts, part)
            if implicit:
                selection = dict(status="no_change", selected_part_ids=picked, selected_audio_item_ids=[],
                                 exact_selection=True, selection_complete=True, selection_source="project_objects")
            else:
                events, _ = resolve_audio_events(project, rows, [], [])
                selection = select_project_clips(session, project, parts, [target], events, [], hwnd="0",
                                                 add=False, checkpoint=checkpoint)
        if (selection.get("status") not in ("applied", "no_change") or selection.get("result_unknown")
                or selection.get("selection_complete") is not True or selection.get("exact_selection") is not True
                or selection.get("selected_part_ids") != [target.id] or selection.get("selected_audio_item_ids") != []):
            # A group can expand even a successful selection. Leave it where Cubase put it.
            lost = bool(selection.get("result_unknown"))
            return dict(status="incomplete", action=action, project_id=project.id, source_part_id=target.id,
                        result_part_id=None, selection_before_command=selection, command_submitted=False,
                        request_id=selection.get("request_id"), outcome="unknown" if lost else "not_submitted",
                        result_unknown=lost, do_not_replay=True, automatic_retry_allowed=False,
                        error=selection.get("error") or "The selection includes other objects. No Part command was sent.")
        wire = f"{op}:{project.wire}:hwnd=0:expected_selected={target.ref}:parts={target.path},{target.ref}"
        try:
            reply = session.native(wire, writes=True, checkpoint=checkpoint)
        except PreWriteRefusal as exc:
            reply = dict(exc.reply) if isinstance(exc.reply, dict) else {}
            reply.setdefault("ok", False)
            reply.setdefault("error", str(exc))
            reply.setdefault("id", getattr(exc, "request_id", None))
            if not exc.reply:
                reply.update(submitted=False, outcome="not_submitted")
        except BridgeError as exc:
            if exc.outcome == "not_submitted":
                reply = dict(ok=False, id=exc.request_id, error=str(exc), submitted=False, outcome="not_submitted")
            else:
                reply = dict(ok=False, id=exc.request_id, error=str(exc), result_unknown=True, outcome="result_unknown")
        return _shared_result318(session, project, target, action, selection, reply)
