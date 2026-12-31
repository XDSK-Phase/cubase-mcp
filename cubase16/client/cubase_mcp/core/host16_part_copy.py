"""Internal half of part_duplicate, after an independently verified Part creation.

The native Part creator is not approved yet. Only source inspection can be
dispatched publicly. Never infer a destination from a selection or silence.
"""
from __future__ import annotations

from collections import Counter, defaultdict
from math import isfinite

from . import batch_scope, host16_reads as R, host16_writes as W
from .part_duplicate import Music, _matches
from .host16_midi_guard import cohort
from .host16_session import binding_key
from .mailbox import BridgeError
from .recovery import exact_tick


def _ref(project, part_id):
    if (not isinstance(part_id, str) or not part_id.startswith(project.id + ".")
            or not R._HEX.fullmatch(part_id[len(project.id) + 1:])):
        raise ValueError("A current full Part ID in this project is required.")
    return part_id[len(project.id) + 1:]


def _get(session, only, refs, *, source_only=False):
    reply = R.read_parts(session, refs, only, ":seconds=0:cohort=1:details=1")
    result = []
    for ref in refs:
        entry, rows, origin = R._part_entry(reply, ref, only)
        bounds = R._bounds(entry)
        evidence = cohort(entry, ref)
        data, ids = evidence if evidence else (None, ())
        if (entry.get("event_count") != len(rows) or not W._part_token(entry.get("expected_part"))
                or not bounds or not all(R._num(x) for x in (*bounds.values(), origin))
                or reply.get("ppq") != 480 or bounds["project_end_tick"] <= bounds["project_start_tick"]
                or not source_only and evidence is None):
            raise ValueError(f"Part {ref}: incomplete content, bounds, PPQ or Shared Copies observation.")
        result.append((entry["expected_part"], data, len(ids), bounds, rows, origin, tuple(sorted(ids))))
    return result


def _project(bounds, rows, include_controls):
    music = Music(bounds["project_start_tick"], bounds["project_end_tick"], [], [])
    selected, omitted = {"note": [], "cc": []}, Counter()
    for row in rows:
        kind = row["kind"]
        if kind != "note" and not (include_controls and kind == "cc"):
            omitted[kind] += 1
            continue
        ident = row["event_id"]
        fields = (row["data1"], row["data2"], row["channel"] + 1, row["tick"])
        if (type(fields[0]) is not int or not 0 <= fields[0] <= 127
                or type(fields[1]) is not int or not 0 <= fields[1] <= 127
                or type(row["muted"]) is not bool or not R._num(row["tick"])):
            raise ValueError(f"Event {ident}: invalid MIDI key, value, controller, mute or tick.")
        if kind == "note":
            release = row.get("release_byte")
            if (type(release) is not int or not 0 <= release <= 127 or not fields[1]
                    or not R._num(row.get("length_tick")) or row["length_tick"] < 1
                    or not float(row["length_tick"]).is_integer()):
                raise ValueError(f"Note {ident}: invalid release, velocity or whole-tick length.")
            music.notes.append((*fields, row["length_tick"]))
            if row.get("note_expression"):
                omitted["note_expression_owners"] += 1
        else:
            music.controls.append(fields)
            if (row.get("curve") or {}).get("shape") != "implicit":
                omitted["cc_curve_owners_or_unknown"] += 1
        selected[kind].append(row)
    return music, selected, dict(omitted)


def _wire(music, selected, extended, local):
    commands = []
    for kind, items in (("note", music.notes), ("cc", music.controls)):
        for row, (number, value, channel, tick, *length) in zip(selected[kind], items):
            where = f"{kind} event {row['event_id']}"
            offset = local(tick, where)
            if kind == "note":
                if "note_rel" not in extended:
                    raise ValueError(f"{where}: insert release byte is not approved on this bridge.")
                line = f"n+,{offset},{int(length[0])},{number},{value},{channel-1},rel={row['release_byte']}"
            else:
                line = f"c+,{offset},{number},{value},{channel-1}"
            if row["muted"]:
                if "insert_mute" not in extended:
                    raise ValueError(f"{where}: insert mute is not approved on this bridge.")
                line += ",mute=1"
            commands.append(line)
    if len(commands) > W.MAX_ROWS:
        raise ValueError(f"One mixed MIDI edit accepts at most {W.MAX_ROWS} events on this bridge.")
    return commands


def _extra(music, selected):
    """Preserve multiplicity, note releases, mute and coincident CC order."""
    notes = Counter((item, row["release_byte"], row["muted"])
                    for row, item in zip(selected["note"], music.notes))
    cc = defaultdict(list)
    for row, (number, value, channel, tick) in zip(selected["cc"], music.controls):
        cc[tick, number, channel].append((value, row["muted"]))
    return notes, cc


def capture(session, only, source_part_id, *, include_controls=True):
    """Read before creation. Reject unrepresentable source events before a new Part can be created."""
    if type(include_controls) is not bool:
        raise ValueError("include_controls must be boolean.")
    features = (only.status.get("read_chain") or {}).get("midi_features") or {}
    if features.get("details") is not True or features.get("expected_part") is not True:
        raise ValueError("The bridge must expose event details and content tokens.")
    with batch_scope.fresh_reads():
        project, ref, node, tree = R._target(session, only, source_part_id, "part")
        direct = source_part_id == f"{project.id}.{ref}"
        if not direct and (not tree or R.tree_issues(tree, arrangement437=True)):
            raise ValueError("Part names are incomplete in this project. Use the current full Part ID.")
        if not direct and sum(1 for n in R._midi_parts(tree,project)[1]
                              if R._name(n) and R._name(n).casefold()==str(source_part_id).casefold())>1:
            raise ValueError("Several MIDI Parts match the requested name. Use the current full Part ID.")
        if source_part_id is None:
            raise ValueError("Cubase 16 cannot verify the current Part selection. Pass the explicit source Part.")
        source_part_id = f"{project.id}.{ref}"
        (token, data, count, bounds, rows, _, members), = _get(session, only, [ref], source_only=True)
    music, selected, omitted = _project(bounds, rows, include_controls)

    def relative(tick, label):
        t = tick - music.start
        if t < 0 or not isfinite(t) or not float(t).is_integer():
            raise ValueError(f"{label}: project tick {tick} cannot use this Part's whole-tick insertion grid.")
        return int(t)

    _wire(music, selected, set(features.get("extended_rows") or ()), relative)
    return {"source_part_id": source_part_id, "source_token": token, "data_token": data,
            "source_binding": binding_key(session, project), "shared_set_known":data is not None,
            "source_cohort_size": count if data else None, "source_cohort_ids": members,
            "include_controls": include_controls, "notes_requested": len(music.notes),
            "controls_requested": len(music.controls), "duration_ticks": music.end - music.start,
            "omitted_by_scope": omitted}


def unavailable(studio, only, source_part=None, start=None, *, target_track=None, name=None,
                include_controls=True, allow_overlap=True, repeat=None, checkpoint=None):
    """The source can be inspected, but no build-t service creates a Part. Never dispatch a write."""
    result = {"status":"incomplete", "outcome":"not_submitted", "failed_batch_outcome":"not_submitted",
              "submitted":False, "new_part_id":None, "notes_copied":0, "controls_copied":0,
              "source_part_id":None, "source_checked":False, "create_available":False,
              "failed_stage":"part_create", "automatic_retry_allowed":False,
              "error":"create_midi_part is not available on this bridge. No Part or MIDI content was created."}
    if source_part is None:
        result.update(failed_stage="source",error="Pass source_part. This bridge does not read the current MIDI Part selection.")
        return result
    if checkpoint:
        checkpoint()
    try:
        with studio.mailbox.session() as session:
            source = capture(session, only, source_part, include_controls=include_controls)
    except (ValueError, BridgeError) as exc:
        result.update(failed_stage="source", source_error=str(exc))
        return result
    for key in ("source_part_id","include_controls","notes_requested","controls_requested",
                "duration_ticks","omitted_by_scope","shared_set_known","source_cohort_size"):
        result[key] = source[key]
    result.update(source_checked=True, target_checked=False)
    return result


def populate(session, only, source, created, *, target_track_id, start_tick, checkpoint=None):
    """Consume a *confirmed* creation receipt. This function never creates, deletes, retries or rolls back."""
    part_id = created.get("part_id")
    result = {"status": "incomplete", "new_part_id": part_id, "source_part_id": source["source_part_id"],
              "notes_requested": source["notes_requested"], "controls_requested": source["controls_requested"],
              "notes_copied": 0, "controls_copied": 0, "omitted_by_scope": source["omitted_by_scope"],
              "copy_scope": "notes_and_cc7" if source["include_controls"] else "notes",
              "create_request_id": created.get("request_id"), "automatic_retry_allowed": False}
    stage, outcome = "part_create", "not_submitted"
    try:
        if (created.get("result_unknown") is True or created.get("state_unknown") is True
                or created.get("do_not_replay") is True or created.get("session_changed") is True):
            outcome = "unknown"
            raise ValueError("The previous Part creation is uncertain or the session changed. Do not replay.")
        if (created.get("status") != "applied" or not W._part_token(created.get("expected_part"))
                or not W._part_token(created.get("history_token"))
                or not str(created.get("request_id") or "").isdecimal()
                or created.get("track_id")!=target_track_id or not source.get("shared_set_known")
                or any(created.get(k) is not True for k in ("submitted", "history_ownership", "effect_verified"))):
            raise ValueError("Missing verified native Part creation, ownership, history or empty content token.")
        stage = "destination"
        with batch_scope.fresh_reads():
            W._require_writes(only)
            if not isinstance(part_id, str) or not R._PART_ID.fullmatch(part_id):
                raise ValueError("The creation receipt did not identify the new Part.")
            edit = W._Edit(session, only, part_id, "part_duplicate")
            if (binding_key(session,edit.project)!=source.get("source_binding")
                    or created.get("project_id")!=edit.project.id or not edit.guarded):
                raise ValueError("The host, project or scoped MIDI guard changed after the source observation.")
            edit.creation_history = created["history_token"]
            first = _ref(edit.project, source["source_part_id"])
            last = _ref(edit.project, part_id)
            if first == last or edit.part_id != part_id or edit.ref != last:
                raise ValueError("The destination must be a distinct, current MIDI Part.")
            if edit.rows or edit.expected_part != created["expected_part"]:
                raise ValueError("Destination Part changed after creation.")
            node = edit.node
            if node is None:
                tree = R.read_tree(session, edit.project, only)
                _, candidates = R._midi_parts(tree, edit.project)
                node, = (n for n in candidates if n.get("event_ref") == last)
            if (node.get("event_ref") != last or node.get("native_concrete_class_verified") is not True
                    or node.get("native_concrete_class") != "MMidiPartEvent"
                    or node.get("parent_event_ref") != _ref(edit.project, target_track_id)):
                raise ValueError("Destination Part is no longer on the specified track.")
            refs = [first, last]
            stage = "before_copy"
            before, target = _get(session, only, refs)
            if (before[:3] != (source["source_token"], source["data_token"], source["source_cohort_size"])
                    or before[6] != source.get("source_cohort_ids")):
                raise ValueError("Source Part changed before copying.")
            if (target[0] != edit.expected_part or target[1] == before[1] or target[2] != 1
                    or target[4] or target[5] != edit.origin):
                raise ValueError("Destination changed or is a Shared Copy.")
            music, selected, omitted = _project(before[3], before[4], source["include_controls"])
            if (len(music.notes) != result["notes_requested"] or len(music.controls) != result["controls_requested"]
                    or omitted != source["omitted_by_scope"]):
                raise ValueError("The source scope changed before copying.")
            if not R._num(start_tick):
                raise ValueError("A finite project start tick is required.")
            shifted = music.at(start_tick)
            if (not exact_tick(target[3]["project_start_tick"], shifted.start)
                    or not exact_tick(target[3]["project_end_tick"], shifted.end)):
                raise ValueError("The new Part bounds no longer match the requested duplicate.")
            commands = _wire(shifted, selected, edit.extended, edit.local)
            if commands:
                stage, outcome = "mixed_edit", "unknown"
                reply = edit.apply(commands, checkpoint)
                result["edit_request_id"] = reply.get("id")
                batch = edit.result(reply, commands)
                result["mixed_edit"] = batch
                if batch.get("status") != "applied":
                    outcome = batch.get("failed_batch_outcome", "unknown")
                    raise ValueError(batch.get("error") or "The mixed MIDI edit was not confirmed.")
                outcome = "applied"
                new_ids = batch["new_event_ids"]
                if len(new_ids) != len(commands) or len(set(new_ids)) != len(commands):
                    raise ValueError("The native edit did not identify every new event.")
            else:
                new_ids = []
            stage = "independent_readback"
            again, actual = _get(session, only, refs)
            if (again != before or actual[0] != edit.expected_part or actual[1:4] != target[1:4]
                    or actual[5:] != target[5:]):
                raise ValueError("A Part or its ownership changed during the copy.")
            if len(actual[4])!=len(new_ids) or {r["event_id"] for r in actual[4]} != set(new_ids):
                raise ValueError("Fresh Part content differs from the event IDs confirmed by Cubase.")
            readback, details, ignored = _project(actual[3], actual[4], True)
            if any(k != "cc_curve_owners_or_unknown" for k in ignored):
                raise ValueError("The destination contains unexpected events or expression owners.")
            if (not _matches(readback.notes, shifted.notes) or not _matches(readback.controls, shifted.controls)
                    or _extra(readback, details) != _extra(shifted, selected)):
                raise ValueError("Copied notes, CC values, placement, mute, release or coincident CC order differ.")
            result.update(status="applied", notes_copied=len(readback.notes), controls_copied=len(readback.controls),
                          content_verified=True, expected_part=actual[0])
    except Exception as exc:
        if stage == "mixed_edit" and getattr(exc, "outcome", None) == "not_submitted":
            outcome = "not_submitted"
        result.update(failed_stage=stage, error=str(exc), content_verified=False,
                      failed_batch_outcome=outcome, do_not_replay=True)
        if outcome == "unknown":
            result["result_unknown"] = True
        if getattr(exc, "request_id", None) is not None:
            result["edit_request_id"] = exc.request_id
    return result
