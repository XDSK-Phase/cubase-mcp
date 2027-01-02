"""R18-E: Cubase 16 writes behind the EXISTING write tools (no new tool, no 16-only entry point).

The facade methods the model already calls on Cubase 15 come here when the census meets a read-chain bridge
(core/host._census -> ReadChainOnly) whose status carries a compiled write ladder (status.read_chain.write_ladder).
A bridge without it keeps the R16-C5 refusal unchanged (ReadChainOnly). Each route raises only the rung it needs
(core/host16_ladder.py) and answers in the 15 result shape:

  project_history                         W1  inspect_undo_history          -> {project_id, undo_available, ...}
  undo_edit(project_undo / project_redo)  W2  execute_16_command Edit|Undo  -> ProjectUndoRedoResult
  transport_control(stop, return_to_zero, to_left_locator, to_right_locator)
                                          W2  execute_16_command Transport  -> ExtendedTransportResult
  midi_add_notes / midi_edit_notes / midi_delete_events / midi_add_controls / midi_edit_controls
                                          W3 (one note row) / W4 (CC rows, batches): plan_16_midi_edit +
                                          apply_16_midi_edit -> the 15 edit_midi_part_events shape (batches with
                                          edit_request_id / retain_request_id, status, native_path)
  undo_edit(midi_batch, request_id)       W3  undo_16_midi_edit (the receipt of that request)

Everything else, and every op whose stage / command the bridge's table does not serve, is refused before anything is
sent, with the bridge's reason (from its table), what works on this host, and the alternatives.
"""
from __future__ import annotations

from math import isfinite
from struct import error as _StructError, pack as _pack
from urllib.parse import quote

from . import batch_scope, host16_midi_details as D, host16_outcomes as O, host16_midi_guard as G, host16_follow as S
from .host16_ladder import APPLY, COMMAND, HISTORY, PLAN, Ladder, busy, write_member
from .host16_reads import (ReadChainOnly, _part_entry, _target, observe_project, read_parts, tick_argument, time_base)
from .mailbox import BridgeError, ModalDialogUp

NATIVE_PATH = APPLY
MAX_ROWS = 1 << 20   # as 15: native kRequestItems (bridge-collection-ceiling.hpp:22)
# The existing transport_control actions and the Cubase command each one is (the 15 dispatch table's names); whether a
# command is served on 16 is the bridge's whitelist (inspect_write_ladder.command_whitelist), never this table.
TRANSPORT_COMMANDS = {"stop": ("Transport", "Stop"), "return_to_zero": ("Transport", "Return to Zero"),
                      "to_left_locator": ("Transport", "To Left Locator"),
                      "to_right_locator": ("Transport", "To Right Locator")}
# Request ID -> native receipt identity. Never keep a parallel MIDI history or synthesize a project Undo.
_RECEIPTS: dict[str, dict] = {}


def has_writes(only: ReadChainOnly) -> bool:
    return write_member(only.status) is not None


def _require_writes(only: ReadChainOnly) -> None:
    if not has_writes(only):
        raise only   # no write ladder compiled in this bridge build: the R16-C5 refusal, unchanged


def _history_state(history: dict | None) -> dict:
    h = history if isinstance(history, dict) else {}
    undo = h.get("undo_count") if type(h.get("undo_count")) is int else (1 if h.get("top") else 0)
    redo = h.get("redo_count") if type(h.get("redo_count")) is int else (1 if h.get("redo_top") else 0)
    from .host16_project import _frame202
    return _frame202({"undo_available": undo > 0, "redo_available": redo > 0,
                      "inhibited_or_active_group": bool(h.get("group_open")) or bool(h.get("busy"))}, h)


def _enc(text: str) -> str:
    return quote(text, safe="")


# --------------------------------------------------------------------------------------------- history / undo
def project_history(mailbox, only: ReadChainOnly) -> dict:
    with mailbox.session() as session, batch_scope.fresh_reads():
        project = observe_project(session, only)
        from . import host16_project as P
        if P.available(only,"history_tops",P.TOPS):
            state = P.history(session, project)
        else:
            _require_writes(only)
            ladder = Ladder(session, only, project)
            state = {"project_id": project.id, **_history_state(ladder.read_history())}
            state.update(step_label=(state.get("undo_top") or {}).get("step_label"), step_was_ours=None)
        # Mixer reads belong to their own family and are not part of the project
        # read list on existing 16 builds. An explicit disabled row still wins.
        chain = (getattr(only, "status", {}) or {}).get("read_chain") or {}
        group = chain.get("mixer_write")
        group = group if isinstance(group, dict) else {}
        op = "inspect_mixconsole_history"
        available = op in getattr(only, "enabled", ()) or group.get("compiled") is True
        disabled = any(isinstance(row, dict) and row.get("operation") == op and row.get("enabled") is False
                       for row in chain.get("operations") or ())
        if available and group.get("compiled") is not False and not disabled:
            state["mixconsole_history"] = _mixer_history(session, project)
        state.update(P.modified313(session, only, project))
        return state


def _mixer_history(session, project):
    # Public project_history only. A guard for an edit needs just the project top.
    # As in 15, never ask the command whether Undo is enabled. That would take a step.
    from . import host16_project as P
    empty = {"available": False, "undo_available": None, "redo_available": None}
    try:
        reply = P._read(session, project, "inspect_mixconsole_history")
    except ModalDialogUp:
        raise
    except BridgeError as exc:
        if exc.outcome != "not_submitted":
            raise
        return dict(empty, note=str(exc))
    item = reply.get("mixconsole_history")
    if (not isinstance(item, dict) or item.get("read") is not True or
            reply.get("creates_history") is True or reply.get("host_calls_this_request", 0) != 0):
        return dict(empty, note="MixConsole history unavailable for this project.")
    out = dict(item, **empty)
    if item.get("complete") is True and item.get("no_steps_confirmed") is not False:
        for side in ("undo", "redo"):
            count = item.get(side+"_count")
            if type(count) is int and count >= 0:
                out[side+"_available"] = count > 0
        out["available"] = out["undo_available"] is not None
    return out


def project_undo_redo(mailbox, only: ReadChainOnly, action: str, checkpoint=None, *, registered=None) -> dict:
    _require_writes(only)
    name = "Undo" if action == "undo" else "Redo"
    with mailbox.session() as session, batch_scope.fresh_reads():
        project = observe_project(session, only)
        ladder = Ladder(session, only, project)
        if registered is not None and (name != "Undo" or registered.project_id != project.id):
            raise BridgeError("This edit belongs to a different document or Cubase process. Nothing was undone.",
                              outcome="not_submitted")
        if not ladder.table().serves_command("Edit", name):
            raise ladder.refuse(f"undo_edit(scope='project_{action}') (Edit|{name})",
                                "the bridge's command whitelist does not include it")
        ladder.stand_ready(COMMAND, ("Edit", name))
        history = ladder.read_history()
        before = _history_state(history)
        if before["inhibited_or_active_group"]:
            return {"action": action, "status": "refused", "before": before, "after": before,
                    "error": "Cubase history is currently inhibited or inside an active edit group."}
        if action == "undo" and not before["undo_available"]:
            return {"action": action, "status": "refused", "before": before, "after": before,
                    "error": "Nothing to undo in Cubase project history."}
        if action == "redo" and not before["redo_available"]:
            return {"action": action, "status": "refused", "before": before, "after": before,
                    "error": "Nothing to redo in Cubase project history."}
        target = {}
        if registered is not None:
            target["registered"] = (int(registered.entry,16), int(registered.fold_id or registered.request_id))
        reply = ladder.history_step(name, history, checkpoint=checkpoint, **target)
        from .host16_project import _movement202
        return _movement202(_undo_result(ladder, action, before, reply), reply, action, history)


def undo_registered_step(mailbox, only, request_id, checkpoint=None):
    """Use the existing HistoryIndex, including aliases and folded requests. No fallback to blind Undo."""
    from .history_entries import token
    from .host16_receipts import CONSUMED
    from .midi_undo import _resolve
    import re

    features = ((getattr(only, "status", {}) or {}).get("read_chain") or {}).get("project_features") or {}
    if features.get("registered_history_owner_v1") is not True:
        return None
    key = str(request_id)
    if not re.fullmatch("[1-9][0-9]{0,19}", key) or int(key) >= (1<<64):
        return None
    idx = getattr(mailbox, "history_index", None)
    row = idx.lookup(key) if idx is not None else None
    if row is None and idx is not None and hasattr(idx, "request_info"):
        detail = idx.request_info(key,None)
        if isinstance(detail,dict) and detail.get("fold_request_id")==key:
            from .request_journal import HistoryEntry
            row = HistoryEntry(key,detail["project_id"],detail["entry"],fold_id=key,fold_size=detail.get("folded_entries",1))
    if row is None and not known_receipt(key) and hasattr(mailbox, "request_evidence"):
        row, _ = _resolve(mailbox, key)
    # Dedicated W3/W4 MIDI checks include the after-image. A folded group, however,
    # has exactly one new owner and is no longer the single MIDI step.
    if row is None or not token(row.entry) or (not row.fold_id and known_receipt(key)):
        return None
    if not row.fold_id:
        from . import host16_track_lifecycle as tracks
        from .. import facade16
        original = str(row.request_id)
        dedicated = ("track_removal" if original in tracks._REMOVED else "track_creation" if
                     original in facade16._TRACK_RECEIPTS or (original.isascii() and original.isdecimal() and
                     len(original)<=20 and int(original) in tracks._CREATED) else None)
        if dedicated:
            raise BridgeError(f"Use undo_edit(scope='{dedicated}', request_id='{original}') "
                              "for this native track edit. Nothing was undone.", outcome="not_submitted")
    owner = str(row.fold_id or row.request_id)
    if not re.fullmatch("[1-9][0-9]{0,19}",owner) or int(owner) >= (1<<64):
        raise BridgeError("Invalid native history owner. No command sent.",outcome="not_submitted")
    O.refuse_unknown_id(owner)
    if owner in CONSUMED or key in CONSUMED:
        raise BridgeError("This step was already undone by request ID. Nothing sent.",outcome="not_submitted")
    one = {owner:row}
    with O.claim(one,owner,row):
        if owner in CONSUMED:
            raise BridgeError("This step was already used. Nothing sent.",outcome="not_submitted")
        result = project_undo_redo(mailbox,only,"undo",checkpoint,registered=row)
        if result.get("status")=="applied":
            O.retire(one,owner)
        elif result.get("result_unknown") or result.get("status")=="incomplete":
            O.retire(one,owner,uncertain=True)
        result.update(scope="midi_batch",undo_request_id=result.pop("request_id",None), request_id=key,
                      mutation_request_id=str(row.request_id),owner_request_id=owner,
                      folded=bool(row.fold_id),undo_called=result.get("status")=="applied" or None)
        return result


def _undo_result(ladder: Ladder, action: str, before: dict, reply: dict) -> dict:
    phase = O.phase(reply)
    post = (reply["after"].get("history") if isinstance(reply.get("after"), dict) else None)
    after = _history_state(post) if isinstance(post, dict) and post.get("ok") is not False and (
        "undo_count" in post or "redo_count" in post or "top" in post) else None
    if phase in ("submission_unknown", "executed_unconfirmed"):
        return O.unknown(reply, phase, action=action, before=before, after=after)
    if phase == "no_change":
        return {"action": action, "status": "no_change", "before": before, "after": before,
                "executed": False, "submitted": False, "request_id": str(reply.get("id"))}
    if reply.get("error") == "host_busy":
        raise busy(reply, ladder.only)
    if phase == "not_submitted":
        error = reply.get("error") or reply.get("effect_why") or "not executed"
        if error in ("nothing_to_undo", "nothing_to_redo"):
            return {"action": action, "status": "refused", "before": before, "after": before,
                    "error": f"Nothing to {action} in Cubase project history."}
        if error == "registered_owner_is_not_the_current_project_step":
            raise BridgeError("That request is not the verified top edit. Nothing undone. Keep later edits or explicitly "
                              "undo them before targeting this one.", outcome="not_submitted",request_id=reply.get("id"))
        if error in ("history_changed_since_read_stale_token", "undo_step_label_differs_from_expected_top_label"):
            raise BridgeError(f"Cubase's history changed while this {action} was prepared (someone edited); nothing "
                              "was changed. Inspect the current history before deciding which step to take.",
                              outcome="not_submitted", request_id=reply.get("id"))
        raise BridgeError(f"execute_16_command Edit|{action.title()}: {error}. {ladder.only.label}: nothing was "
                          "changed.", outcome="not_submitted", request_id=reply.get("id"))
    noted = {"note": reply["step_label_note"]} if isinstance(reply.get("step_label_note"), str) else {}
    return {"action": action, "status": "applied", "before": before, "after": after,
            "request_id": str(reply.get("id")), **noted}


# --------------------------------------------------------------------------------------------- transport
def transport_command(mailbox, only: ReadChainOnly, action: str, checkpoint=None) -> dict:
    _require_writes(only)
    with mailbox.session() as session, batch_scope.fresh_reads():
        project = observe_project(session, only)
        ladder = Ladder(session, only, project)
        table = ladder.table()
        served = [a for a, c in TRANSPORT_COMMANDS.items() if table.serves_command(*c)]
        command = TRANSPORT_COMMANDS.get(action)
        if command is None or not table.serves_command(*command):
            extra = (f"transport_control actions served on this host: {', '.join(served)}."
                     if served else "No transport_control action is served on this host.")
            if action == "status":
                extra += " The playhead and transport state are read by transport_read."
            whitelist = ", ".join(f"{c}|{n}" for c, n in table.whitelist) or "empty"
            raise ladder.refuse(f"transport_control(action={action!r})", "the bridge runs only the commands of its "
                                f"whitelist on 16, and this action is not one of them (whitelist: {whitelist})",
                                extra=extra)
        category, name = command
        reply = ladder.execute(category, name, checkpoint=checkpoint)
        phase = O.phase(reply)
        if phase in ("submission_unknown", "executed_unconfirmed"):
            return O.unknown(reply, phase, action=action), None, None
        if phase == "not_submitted":
            raise BridgeError(f"transport_control(action={action!r}) on {only.label}: "
                              f"{reply.get('error') or reply.get('effect_why') or 'not executed'}. Nothing was changed.",
                              outcome="not_submitted", request_id=reply.get("id"))
        out = {"action": action, "status": phase, "request_id": str(reply.get("id"))}
        if phase == "no_change":
            out.update(note="The transport was already at the requested state.", submitted=False, executed=False)
        grid = tempo = None
        try:
            state = ladder.read_transport()
            out.update(playing=state.get("playing"), recording=state.get("recording"),
                       position_seconds=state.get("position_seconds"))
            grid, tempo, _why = time_base(session, project, only)
        except (BridgeError, ValueError) as exc:
            # The verified command receipt stands even when a later annotation read fails.
            out.update(readback_unavailable=str(exc), native_reply=reply, do_not_replay=True)
            return out, grid, tempo
        return out, grid, tempo


# --------------------------------------------------------------------------------------------- MIDI edits
EDIT_UNDONE = "note_edit_undone_exactly"


def _w4_proof(ladder: Ladder):
    """W4 (CC rows, multi-event edits) needs the bridge's proof 'a W3 edit undone to the exact prior state' in the
    current write session. The client never makes that edit on its own (it would be an edit nobody asked for and would
    replace the user's redo step): the proof counts only when the bridge already holds it; otherwise the call is
    refused with what the bridge needs."""
    def run() -> None:
        table = ladder.table(fresh=True)
        steps, stage = table.raw.get("steps"), next(
            (s for s in table.stages.values() if s.get("proof") == EDIT_UNDONE), {})
        if stage.get("proof_held") is True or (isinstance(steps, dict) and steps.get("edit_undone_exactly") is True):
            return
        raise ladder.refuse(
            "this MIDI edit (CC rows, or more than one event in one call)",
            "the bridge first wants one single-note edit of this server undone exactly by its receipt; this client "
            "does not make such an edit on its own",
            extra="Single-note edits (one row of midi_add_notes / midi_edit_notes / midi_delete_events) work now. To "
                  "enable this call, you may make a single-note edit you want and undo it with "
                  "undo_edit(scope='midi_batch', request_id=...), then repeat this call.")
    return run


def _content(rows, origin=None):
    """The part's events as a multiset (kind, channel, data1, data2, part-local tick, length): event IDs are left out,
    because Cubase may give restored events new IDs."""
    from collections import Counter
    out = Counter()
    for r in rows:
        if not isinstance(r, dict):
            continue
        # New native detail and applied rows both include normalized values.
        # Only read_midi_parts reports absolute ticks. Keep the exact bend and
        # payload in the undo comparison, never decode them as a 7-bit CC.
        tick = r["tick"] - origin if origin is not None else r["tick"]
        data2 = r.get("data2") if "data2" in r else _decode(r.get("data2_normalized"))
        shape = r.get("curve") if isinstance(r.get("curve"), dict) else {}
        more = tuple(shape.get(k) for k in ("shape", "x", "y", "w"))
        native = tuple(r.get(k) for k in ("release_byte", "release_normalized", "muted", "note_expression", "sysex_hex"))
        out[(r.get("kind"), r.get("channel"), r.get("data1"), data2, tick, r.get("length_tick"), more, native)] += 1
    return out


def _wire_tick(t) -> str:
    """A local tick of a row: whole, or with decimals and never an exponent."""
    return str(t) if type(t) is int else f"{t:.9f}".rstrip("0").rstrip(".")


def _exact(tick):
    """A tick as it goes into a row: whole when it is whole but for rounding (1e-6, as 15), else with nine decimals."""
    t = float(tick)
    if not isfinite(t):
        return t
    return round(t) if abs(t - round(t)) <= 1e-6 else round(t, 9)


def _wire_rows(rows: list[str]) -> str:
    return ";".join(rows)


def _plan(ladder: Ladder, ref: str, rows: list[str], expected_part: str | None = None, *, expected_target=None) -> dict:
    # Within this edit only: a plan needs W1 and revalidates it inside Cubase.
    # Do not re-raise a dropped scope after a concurrent takeover.
    bound = (G.modern(ladder.only) and ladder.only.status["read_chain"]["midi_features"].get("edit_context_v1") is True)
    if not bound or not ladder.table().held(1):
        ladder.stand_ready(HISTORY)
    token = f":expected_part={expected_part}" if expected_part is not None else ""
    if expected_target:
        token += f":expected_target={expected_target}"
    reply = ladder.send(f"{PLAN}:part={ref}:expected_root={ladder.project.root}{token}:rows={_wire_rows(rows)}", allow_raise=not bound)
    if reply.get("error") == "host_busy":
        raise busy(reply, ladder.only)
    if expected_target and S.refused_before_staging(reply, ladder.project):
        raise S.Stale(reply)
    acquisition = reply.get("acquisition") if isinstance(reply.get("acquisition"), dict) else {}
    if acquisition.get("apply_would_be_refused_with"):
        raise ladder.refuse("this MIDI edit", acquisition["apply_would_be_refused_with"],
                            resolver=acquisition.get("how_to_resolve"))
    if reply.get("ok") is not True or type(reply.get("stage_required")) is not int:
        raise BridgeError(f"{PLAN}: {reply.get('error') or 'refused'}. {ladder.only.label}: nothing was changed "
                          f"(the edit was only planned).{_row_hint(reply.get('error'))}", outcome="not_submitted",
                          request_id=reply.get("id"))
    if not isinstance(reply.get("expected_part"), str) or not isinstance(reply.get("expected_history"), str):
        raise BridgeError(f"{PLAN}: the bridge returned no part / history token; nothing was changed. Retry.",
                          outcome="not_submitted", request_id=reply.get("id"))
    if bound:
        if (not _part_token(reply.get("edit_context")) or int(reply["edit_context"], 16) == 0
                or type(reply.get("edit_grant_current")) is not bool):
            raise BridgeError("Cubase could not bind this plan to the current project. "
                              "No MIDI was submitted.", outcome="not_submitted", request_id=reply.get("id"))
    return reply


def _row_hint(error) -> str:
    error = str(error or "")
    if error == "row_event_not_in_the_part_read":
        return " An event ID is not in this part now: refresh it with midi_read_notes / midi_read_controls."
    return ""


def _part_token(token):
    return isinstance(token, str) and len(token) == 16 and all(c in "0123456789abcdefABCDEF" for c in token)


def _edit_suffix303(only, tool, guarded=None):
    if guarded is None:
        guarded = G.modern(only)
    if (guarded and tool.startswith("midi_") and
            only.status["read_chain"]["midi_features"].get("score_siblings_v1") is True):
        return ":score_siblings=1"
    return ""


def _edit_fields303(only, guarded, tool):
    if not guarded:
        return D.for_edit(only)
    return ":seconds=0:cohort=1:details=1" + _edit_suffix303(only, tool, guarded)


def _score_changes305(reply, out):
    """Optional native counts observed after a verified edit, never inferred from requested rows."""
    actual = reply.get("native_score_changes")
    keys = ("moved", "deleted")
    if (isinstance(actual, dict) and all(type(actual.get(k)) is int and actual[k] >= 0 for k in keys)
            and any(actual[k] for k in keys)):
        out["native_score_changes"] = {k: actual[k] for k in keys}
        rows=reply.get("lyric_event_changes")
        if not isinstance(rows,list) or len(rows)!=actual["moved"]+actual["deleted"]:
            return
        from .host16_score import _id
        def tick(value):
            return type(value) is int or (type(value) is float and isfinite(value))
        seen=set()
        moved=0
        details=[]
        for row in rows:
            if not isinstance(row,list) or len(row)!=3:
                return
            ref,old,new=row
            if not _id(ref) or ref in seen or not tick(old) or (new is not None and not tick(new)):
                return
            seen.add(ref)
            if new is not None:
                moved+=1
            details.append(dict(id=ref, change="moved" if new is not None else "deleted",
                                before_project_tick=old, after_project_tick=new))
        if moved==actual["moved"]:
            out["lyric_event_changes"]=details


def _affected_after458(edit, reply, rows, out, before_ids):
    """Projection for a successful, verified, owner-bound MIDI write only.

    The bridge has already compared the whole Part. The tools consume changed
    and inserted IDs, never the truncated Part as a new baseline. When a
    cooperative turn needs the whole observed identity index, keep the full
    read. Missing details fall back to the old read path, never another write.
    """
    frame = reply["part_after"]
    prefix = frame.get("rows")
    extra = frame.get("edited_rows_after_cap", [])
    fresh = reply.get("new_event_ids")
    # Only callers whose public result needs the written rows, never the full after-image.
    if edit.tool not in ("midi_add_notes", "midi_edit_notes", "midi_delete_events", "midi_add_controls",
                         "midi_edit_controls", "midi_add_lane_points", "midi_edit_lane_points", "midi_set_event_channels"):
        return None
    if (not isinstance(prefix, list)
            or type(frame.get("rows_capped_at")) is not int or frame["rows_capped_at"] != len(prefix)
            or type(frame.get("events")) is not int or frame["events"] <= len(prefix)
            or reply.get("events_after") != frame["events"] or reply.get("events_before") != len(before_ids)
            or not isinstance(extra, list) or not isinstance(fresh, list) or not _part_token(frame.get("token"))):
        return None
    turn = S.turns.coop.current()
    if turn and (getattr(turn, "_note_keys16", None) or getattr(turn, "_lane_keys16", None)):
        members = (out.get("shared_copy_before_submit") or {}).get("part_ids") or ()
        if any(any(S.turns._frames298(turn, mid)) for mid in (edit.part_id, *members)):
            return None
    # Use ID equality, not a pitch, date or row-number match. Native new IDs
    # follow the final event order, including simultaneous notes and CC.
    changed, deleted = [], set()
    for wire in rows:
        op, _, args = wire.partition(",")
        if op in ("n=", "c=", "f="):
            changed.append(args.partition(",")[0])
        elif op == "x":
            deleted.add(args.partition(",")[0])
        elif op not in ("n+", "c+", "f+"):
            return None
    # Legacy add+interpolate checks even those points already at the right
    # shape. Its second request lists only the remaining edits, not all IDs.
    if changed and edit.tool in ("midi_add_controls", "midi_add_lane_points"):
        return None
    if (len(fresh)+len(changed)+len(deleted) != len(rows)
            or reply.get("changed") != len(changed) or reply.get("inserted") != len(fresh)
            or reply.get("deleted") != len(deleted) or frame["events"] != len(before_ids)+len(fresh)-len(deleted)
            or not all(isinstance(k, str) and k and k not in before_ids for k in fresh)
            or not deleted.issubset(before_ids) or not all(k in before_ids and k not in deleted for k in changed)):
        return None
    observed = {}
    for row in (*prefix, *extra):
        key = row.get("event_id") if isinstance(row, dict) else None
        if not isinstance(key, str) or not key or key in observed or key in deleted:
            return None
        observed[key] = row
    keys = changed + fresh
    if (len(set(keys)) != len(keys) or any(k not in observed for k in keys)
            or any(not {"kind", "channel", "tick", "data1", "data2"} <= observed[k].keys() for k in keys)):
        return None
    return [observed[k] for k in keys]


class _Edit:
    """One 16 MIDI edit of one part: target, time base, current rows, then plan -> rungs -> apply."""

    def __init__(self, session, only: ReadChainOnly, part: str | None, tool: str, *, bound=None, event_fields_only=False) -> None:
        self.session, self.only, self.tool = session, only, tool
        self._original_part = part
        target = None
        if bound is None and part is not None and not isinstance(part, str):
            from .host16_midi_scope import Query, Target
            if isinstance(part, Query):
                target = Target(session, only, part, "part", edit=True,
                                score_siblings303=bool(_edit_suffix303(only, tool)))
                bound = target.bound
        if bound is None:
            self.project, self.ref, self.node, _tree = _target(session, only, part, "part", edit=True)
            # _target(edit=True) returns an implicit Part only from a verified selection,
            # either in the two-pass tree or via the legacy selection wire.
        else:
            self.project, self.ref, self.node, self.grid, self.tempo, self.why = bound
        self.ladder = Ladder(session, only, self.project)
        self.ladder.require_edits(tool)
        self.guarded = G.modern(only)
        # No position conversion or bar/second labels for these operations. Resolve
        # the Part normally. The native plan and commit still bind both maps.
        defer_clock = (bound is None and event_fields_only
                       and isinstance(part, str) and part.strip().casefold() not in ("", "@selected")
                       and self.guarded and only.status["read_chain"]["midi_features"].get("edit_context_v1") is True)
        if bound is None and not defer_clock:
            self.grid, self.tempo, self.why = time_base(session, self.project, only)
        self.stage = None
        if self.guarded and only.status["read_chain"]["midi_features"].get("edit_acquisition_confirmed") is not True:
            raise self.ladder.refuse(tool, "edit_object_acquisition_unconfirmed")
        fields = _edit_fields303(only, self.guarded, tool)
        reply = read_parts(session, [self.ref], only, fields)
        self.entry, self.rows, self.origin = _part_entry(reply, self.ref, only)
        self.cohort = G.cohort(self.entry, self.ref) if self.guarded else None
        self.event_fields_only = bool(defer_clock and self.cohort and len(self.cohort[1]) == 1)
        if self.event_fields_only:
            self.grid, self.tempo, self.why = None, None, {}
        elif defer_clock:
            self.grid, self.tempo, self.why = time_base(session, self.project, only)
        if self.guarded and self.entry.get("event_count") != len(self.rows):
            raise BridgeError("The MIDI Part was only partially read. No edit was submitted.", outcome="not_submitted")
        self.ppq = reply.get("ppq") if type(reply.get("ppq")) is int and reply.get("ppq") > 0 else 480
        self.part_id = f"{self.project.id}.{self.ref}"
        self.features = (only.status.get("read_chain") or {}).get("midi_features") or {}
        self.extended = set(self.features.get("extended_rows") or ())
        self.expected_part = self.entry.get("expected_part") if self.features.get("expected_part") is True else None
        if self.features.get("expected_part") is True and not _part_token(self.expected_part):
            raise BridgeError(f"No usable MIDI part token was supplied ({self.entry.get('expected_part_reason') or 'unknown'}). "
                              "Refresh the part before writing.", outcome="not_submitted")
        if target is not None:
            target.verify(self.entry, self)
        S.turns.bind(self)

    def by_id(self, kind: str) -> dict:
        return {r["event_id"]: r for r in self.rows if r.get("kind") == kind}

    def tick(self, value, name: str):
        """A project tick for a position argument (bar/beat needs the meter map; ticks always work)."""
        if name == "position":
            from ..facade import _automation_position, ProjectSeconds
            if isinstance(_automation_position(value), ProjectSeconds):
                from . import midi_program
                return midi_program.tick(value, midi_program.TimeAxis(self.grid, self.tempo))
        from ..musical_notation import parse_musical_position
        from .music import resolve_tick
        if self.grid is None:
            return tick_argument(value, name, self.only, self.why.get("bbt"))
        return resolve_tick(parse_musical_position(value), self.grid)

    def local(self, project_tick, what: str):
        """The tick inside the part; it may lie between two whole ticks."""
        t = _exact(float(project_tick) - float(self.origin))
        if not isfinite(t):
            raise ValueError(f"{what}: {project_tick} is not a tick inside the part on {self.only.label}.")
        if t < 0:
            raise ValueError(f"{what}: project tick {project_tick} is before the part's content start "
                             f"({self.origin}); on {self.only.label} events are written inside the part. Pick a "
                             "position inside the part (see the part bounds in midi_read_notes).")
        return t

    def apply(self, rows: list[str], checkpoint=None) -> dict:
        if not rows:
            raise ValueError("Nothing to change.")
        if len(rows) > MAX_ROWS:
            raise ValueError(f"At most {MAX_ROWS} events change in one call on {self.only.label}; split the call.")
        return S.run(self, rows, checkpoint)

    def _apply_once(self, rows, checkpoint):
        ladder = self.ladder
        target = self._follow_target
        plan = (_plan(ladder, self.ref, rows, self.expected_part, expected_target=target)
                if target else _plan(ladder, self.ref, rows, self.expected_part))
        if not target and self.expected_part is not None and plan["expected_part"] != self.expected_part:
            raise BridgeError("The MIDI part changed during the edit. Refresh it before writing.",
                              request_id=plan.get("id"))
        if self.guarded:
            G.check_plan(self, plan, rows)
        if getattr(self, "creation_history", plan["expected_history"]) != plan["expected_history"]:
            raise BridgeError("Cubase history changed after Part creation. No content was submitted.",
                              outcome="not_submitted")
        stage = plan["stage_required"]
        proofs = {EDIT_UNDONE: _w4_proof(ladder)}
        scoped = self.guarded and self.features.get("edit_context_v1") is True
        current = ladder.table() if scoped else None
        ready = scoped and plan["edit_grant_current"]
        if scoped and (current.held(stage) or getattr(self, "_check_existing_grant", False)) and not ready:
            raise BridgeError("The MIDI grant changed while preparing this edit. No MIDI was submitted.",
                              request_id=plan.get("id"), outcome="not_submitted")
        # The native plan reports this exact stage. Use the per-call table only
        # when it agrees. Apply checks the actual grant again before any setter.
        table = current if ready and current.held(stage) else ladder.table(fresh=True)
        if ready and not table.held(stage):
            raise BridgeError("Cubase released the MIDI grant. No MIDI was submitted.",
                              request_id=plan.get("id"), outcome="not_submitted")
        if table.proof(stage) == EDIT_UNDONE and not table.held(stage):
            proofs[EDIT_UNDONE]()   # refused before any rung is raised or command sent, when the bridge holds no W4 proof
        raised_before = len(ladder.raised)
        ladder.ensure(stage, proofs, _just_read=table)
        # The bound apply rechecks the pre-raise before-image in native code, even on cold access.
        if not scoped and len(ladder.raised) != raised_before:
            # A proof may change authorization, never the user's part or undo history.
            # Do not silently rebase a guarded edit onto a later manual change.
            refreshed = _plan(ladder, self.ref, rows, self.expected_part)
            if any(plan[k] != refreshed[k] for k in ("stage_required", "expected_part", "expected_history")):
                raise BridgeError("The part or Cubase history changed while authorizing the MIDI edit. "
                                  "Refresh the part before writing.", request_id=refreshed.get("id"))
            if self.guarded:
                G.check_plan(self, refreshed, rows)
            plan = refreshed
        self.stage = stage
        self.expected_history = plan["expected_history"]
        self.scope_token = plan["edit_context"] if scoped else None
        # The observed target still determines every event. Only explicit
        # Parts ask Cubase to use the current history head at dispatch.
        direct = plan.get("target_edit_context_v1")
        spec = getattr(self, "_original_part", None)
        name = getattr(spec, "part", spec)
        if (scoped and target and not hasattr(self, "creation_history") and
                isinstance(name, str) and name.strip().casefold() not in ("", "@selected")
                and str(getattr(spec, "track", "")).strip().casefold() != "@selected"
                and _part_token(direct) and int(direct, 16)):
            self.scope_token = direct
        context = f":expected_edit_context={self.scope_token}" if scoped else ""
        owner = f":expected_target={plan['expected_target']}" if target else ""
        command = (f"{APPLY}:part={self.ref}:expected_root={self.project.root}"
                   f":expected_part={plan['expected_part']}{owner}:expected_history={self.expected_history}{context}"
                   f":rows={_wire_rows(rows)}")
        # Once a scoped grant was acquired, a subsequent lower level may be a user takeover.
        reply = (ladder.send(command, writes=True, checkpoint=checkpoint, allow_raise=False) if self.guarded else
                 ladder.call(stage, command, proofs, writes=True, checkpoint=checkpoint))
        if reply.get("error") == "host_busy":
            from .host16_contract import executed
            if not executed(reply):
                raise busy(reply, self.only)
        return reply

    def result(self, reply: dict, rows: list[str]) -> dict:
        """The 15 edit_midi_part_events result: {part_id, status, requests, new_event_ids, rows, native_path}."""
        rid = str(reply.get("id")) if reply.get("id") is not None else None
        out = {"part_id": self.part_id, "status": "applied", "requests": [], "new_event_ids": [], "rows": len(rows),
               "native_path": NATIVE_PATH}
        receipt = reply.get("receipt") if isinstance(reply.get("receipt"), dict) else None
        for fact in ("shared_copy", "delete_order", "part_verification", "one_host_undo_step", "history_ownership",
                     "history_head_changed_before_staging"):
            if fact in reply:
                out[fact] = reply[fact]
        S.report(self, reply, out)
        # Written while Cubase records, as 15: proved by content, inside the take's history group, no entry or receipt of our own.
        from .transaction import TAKE_NOTE, take_applied as in_take
        take = in_take(reply)
        # Even a legacy success must not contradict its own native effect or ownership fields.
        disputed = (reply.get("ok") is True and any(reply.get(key) is False for key in (
            ("submitted", "effect_verified") if take else
            ("submitted", "effect_verified", "history_ownership", "history_entry_is_ours", "one_host_undo_step"))))
        guarded = getattr(self, "guarded", False)
        guard_error = G.check_receipt(self, reply, take=take) if guarded and reply.get("ok") is True else None
        if guard_error:
            disputed = True
        if reply.get("ok") is not True or O.uncertain(reply) or disputed:
            from .host16_contract import executed
            submitted = disputed or executed(reply) or O.uncertain(reply)
            if not submitted:
                if reply.get("error") == "midi_edit_context_changed_after_plan":
                    raise BridgeError("The project, its tempo or its time signatures changed after planning. No MIDI was submitted.",
                                      outcome="not_submitted", request_id=reply.get("id"))
                if reply.get("error") in ("part_changed_since_read_stale_token", "history_changed_since_read_stale_token"):
                    raise BridgeError(f"The part or Cubase's history changed while this edit was prepared (someone "
                                      f"edited); nothing was changed. Read the part again and repeat the call.",
                                      outcome="not_submitted", request_id=reply.get("id"))
                if reply.get("live_observation_that_resolves_it") or str(reply.get("error")).startswith("write_level"):
                    raise self.ladder.refuse(f"{self.tool}", str(reply.get("error")),
                                             resolver=reply.get("live_observation_that_resolves_it"))
            outcome = "not_submitted" if not submitted else "not_applied" if reply.get("cubase_did_not_apply_while_recording") is True else (
                "restored" if reply.get("restored_before_state") is True or reply.get("rolled_back") is True else "unknown")
            out.update(status="refused", request_id=rid, failed_batch_outcome=outcome,
                       error=f"{guard_error or reply.get('error') or reply.get('verification_error') or 'Cubase did not verify the MIDI edit.'}"
                             f"{_row_hint(reply.get('error'))}", rows_not_applied_from=0 if outcome != "unknown" else None)
            if guarded:
                for field in ("submitted","session_changed","state_unknown","restored_before_state","host_calls_this_request",
                              "rollback_submitted","rolled_back","effect_verified","history_entry_is_ours"):
                    if field in reply:
                        out[field] = reply[field]
            if outcome == "unknown" or O.uncertain(reply):
                out.update(result_unknown=True, status="incomplete", failed_batch_outcome="unknown",
                           rows_not_applied_from=None, do_not_replay=True, automatic_retry_allowed=False)
                if receipt:
                    out["pending_receipt"] = receipt
            return out
        after = reply.get("part_after") if isinstance(reply.get("part_after"), dict) else {}
        before_ids = {r["event_id"] for r in self.rows}
        after_rows = after.get("rows") if isinstance(after.get("rows"), list) else []
        if self.features.get("expected_part") is True:
            self.expected_part = after.get("token")
        capped = ("rows_capped_at" in after or len(after_rows) != after.get("events")
                  or any(not isinstance(r, dict) or not r.get("event_id") for r in after_rows))
        if guarded and isinstance(reply.get("shared_copy_after"), dict):
            out.setdefault("shared_copy_after", reply["shared_copy_after"])
            if (told := G.shared_copies_after(self, reply)) is not None:
                out["shared_copies_after_edit"] = told
        if capped and guarded and self.features.get("expected_part") is True and "rows_capped_at" in after:
            affected = _affected_after458(self, reply, rows, out, before_ids)
            if affected is not None:
                after_rows, capped = affected, False
        if capped:   # only if current consumer still needs a full Part or a row was missing
            try:
                with batch_scope.fresh_reads():
                    fresh = read_parts(self.session, [self.ref], self.only, _edit_fields303(self.only, guarded, self.tool))
                _e, rows_now, _o = _part_entry(fresh, self.ref, self.only)
                if _o != self.origin or (self.expected_part and _e.get("expected_part") != self.expected_part
                                        and not S.supplemental(self, after, _e, rows_now, out)):
                    raise BridgeError("The part changed after submission.")
                after_rows = [{**r, "data2": r.get("data2", _decode(r.get("data2_normalized"))),
                               "tick": r["tick"] - self.origin} for r in rows_now]
            except (BridgeError, ModalDialogUp, OSError, KeyError, ValueError, TypeError) as exc:
                after_rows = []
                if getattr(exc, "request_id", None) is not None:
                    out["readback_request_id"] = str(exc.request_id)
                if isinstance(exc, ModalDialogUp):
                    out.update(readback_blocked="modal_dialog_open", modal_windows=exc.dialogs)
                out.update(status="incomplete", request_id=rid, error=f"MIDI edit applied; readback failed: {exc}",
                           failed_batch_outcome="applied", do_not_replay=True)
        if self.features.get("expected_part") is True and not _part_token(self.expected_part):
            out.update(status="incomplete", request_id=rid, error="Applied edit has no verifiable part token.",
                       failed_batch_outcome="applied", do_not_replay=True)
        self.after = [r for r in after_rows if isinstance(r, dict)]
        if out["status"] == "applied" and self.features.get("expected_part") is True:
            mismatch = None
            verified = reply.get("part_verification")
            if (reply.get("state_unknown") is True or not take and (reply.get("history_ownership") is False
                                                                   or reply.get("history_entry_is_ours") is False)
                    or reply.get("effect_verified") is False or reply.get("submitted") is False
                    or isinstance(verified, dict) and (verified.get("all_primary_events") is False
                                                      or verified.get("same_part_binding") is False)):
                mismatch = "Cubase did not confirm the MIDI effect or history ownership."
            if mismatch:
                out.update(status="incomplete", request_id=rid, error=mismatch, failed_batch_outcome="unknown",
                           result_unknown=True, do_not_replay=True)
        self.after = [r for r in self.after if isinstance(r.get("event_id"), str)]
        self._added_index = None
        self._new_ids = {r.get("event_id") for r in self.after} - before_ids
        out["new_event_ids"] = [r["event_id"] for r in self.after if r.get("event_id") not in before_ids]
        if not out["new_event_ids"] and isinstance(reply.get("new_event_ids"), list):   # the bridge's own receipt
            out["new_event_ids"] = [i for i in reply["new_event_ids"] if isinstance(i, str)]
        if isinstance(reply.get("new_event_ids"), list) and reply["new_event_ids"]:
            # Only claim IDs that belong to this request, never preexisting unison notes.
            out["new_event_ids"] = [i for i in reply["new_event_ids"] if isinstance(i, str)]
            self._new_ids = set(out["new_event_ids"]) - before_ids
        if out["status"] == "incomplete":
            out.update(do_not_replay=True, automatic_retry_allowed=False)
            if receipt:
                out["pending_receipt"] = receipt
            # Preserve the host's receipt if a follow-up read alone was lost. Never present a
            # disputed ID as a verified applied result or lose a valid native undo receipt.
            if out.get("failed_batch_outcome") != "applied":
                out["new_event_ids"] = []
                self._new_ids.clear()
        if out.get("status") == "applied":
            _score_changes305(reply, out)
        if type(reply.get("stored_ticks_exact")) is bool:
            out["stored_ticks_exact"] = reply["stored_ticks_exact"]
        out["requests"].append({"edit_request_id": rid, "rows": len(rows), "row_range": [0, len(rows)],
                                "retain_request_id": None if take else rid})
        if take:
            out["requests"][-1]["recording_take"] = True
            out.update({k: reply[k] for k in ("undo_bracket", "verified_by", "receipt_kept") if k in reply},
                       note=TAKE_NOTE)
        if (receipt is not None and rid is not None and
                (out["status"] == "applied" or out.get("failed_batch_outcome") == "applied")):
            from .host16_session import binding_key
            _RECEIPTS[rid] = {"undo": receipt.get("undo"), "serial": receipt.get("serial"),
                              "root": self.project.root, "pid": self.project.pid,
                              "thread": self.project.thread, "build": self.project.build_id,
                              "stage": self.stage if guarded else None, "part": self.ref,
                              "cohort": self.cohort if guarded else None,
                              "binding": binding_key(self.session, self.project),
                              "label": reply.get("label") if isinstance(reply.get("label"), str) else None}
        S.turns.applied(self, out, rows)
        return out

    def stored_ticks(self, event_id, local, length=None):
        """(project tick, length) as stored where the host's rounding moved them by more than 15's 1e-6, else None."""
        row = self._inserted().get(event_id, {}) if event_id else {}

        def moved(key, asked):
            v = row.get(key)
            return v if asked is not None and type(v) in (int, float) and abs(v - asked) > 1e-6 else None
        return None if moved("tick", local) is None else _project_tick(self, row), moved("length_tick", length)

    def _inserted(self):
        # The native receipt owns these IDs. One pass per after-image, including
        # combined note + CC calls. Duplicate and pre-existing IDs are not choices.
        index = getattr(self, "_added_index", None)
        if index is not None and index[0] is self.after and index[1] is self._new_ids:
            return index[2]
        actual = {}
        for row in self.after:
            key = row.get("event_id")
            if key and key in self._new_ids:
                actual[key] = row if key not in actual else None
        actual = {eid: r for eid, r in actual.items() if r is not None}
        self._added_index = (self.after, self._new_ids, actual)
        return actual

    def new_event(self, kind: str, match: dict, used: set) -> str | None:
        return self.new_events([(kind, match)], used)[0]

    def new_events(self, wanted, used):
        """Match one submitted batch, in request order. No lookups in the live project."""
        planned, candidates, releases, curves = {}, {}, {}, {}
        result = [None] * len(wanted)
        if not wanted:
            return result
        def signature(kind, row):
            keys = _INSERT_DATA.get(kind)
            if keys is None:
                return None
            key = (kind, *(row.get(f) for f in keys))
            if any(type(v) not in (int, float) for v in key[1:]):
                return None
            point = (row.get("tick"), row.get("length_tick") if kind == "note" else 0)
            if any(type(v) not in (int, float) or not isfinite(v) for v in point):
                return None
            return key, point

        for i, (kind, row) in enumerate(wanted):
            if pair := signature(kind,row):
                key, point = pair
                planned.setdefault(key, []).append((point, i))
                if kind == "note" and row.get("release_byte") is not None:
                    releases[i] = row["release_byte"]
                elif "_curve_match" in row:
                    curves[i] = row["_curve_match"]
        inserted = self._inserted()
        for eid, row in inserted.items():
            if eid not in used and (pair := signature(row.get("kind"),row)):
                key, point = pair
                if key in planned:
                    candidates.setdefault(key, []).append((point,eid))
        for key, matches in planned.items():
            constraints, identity = releases, None
            if curves and key[0] != "note" and len(matches) > 1:
                from .host16_midi_program import _seen_shape
                constraints, identity = curves, _seen_shape
            for i,eid in _assign_events(matches, candidates.get(key, ()), constraints, inserted, read_identity=identity):
                used.add(eid)
                result[i] = eid
        return result


_INSERT_DATA = {"note": ("channel", "data1", "data2"), "cc": ("channel", "data1", "data2"),
                "program": ("channel", "data1"), "pitch_bend": ("channel", "data2"),
                "pressure": ("channel", "data2"), "poly_pressure": ("channel", "data1", "data2")}


def _assign_events(matches, actual, releases=None, inserted=None, *, read_identity=None):
    """Prefer exact identities, then match within the native tick noise, once per event.

    Normal batches are linear. Sorting only the residual keeps matching stable for
    reverse input and equal-valued envelopes. An alternating path handles rare
    overlapping tolerances with crossing note lengths, without recursion.
    """
    from bisect import bisect_left, bisect_right
    from collections import defaultdict, deque
    if not actual:
        return
    noise = .001
    def near(a,b):
        return abs(a[0]-b[0]) <= noise and abs(a[1]-b[1]) <= noise
    request = dict((i,point) for point,i in matches)
    owner = {}
    # Coincident values can differ only in their release byte or curve.
    # First reserve exact constrained matches. Unspecified values are wildcards.
    if read_identity is None:
        read_identity = _seen_release
    # The residual assignment can swap owners, so enforce this on every edge.
    constrained = releases and any(i in releases for _, i in matches)
    def accepts(i, eid):
        return not constrained or i not in releases or read_identity(inserted.get(eid)) == releases[i]
    if constrained:
        keyed = defaultdict(deque)
        for point, eid in actual:
            keyed[point, read_identity(inserted.get(eid))].append(eid)
        pending = []
        for point, i in matches:
            if i in releases and (bucket := keyed.get((point, releases[i]))):
                owner[bucket.popleft()] = i
            else:
                pending.append((point, i))
        matches = pending
    exact = defaultdict(deque)
    for point,eid in actual:
        if eid not in owner:
            exact[point].append(eid)
    rest = []
    for point,i in matches:
        if exact.get(point) and accepts(i, exact[point][0]):
            owner[exact[point].popleft()] = i
        else:
            rest.append((point,i))
    if rest:
        free = [(pt,eid) for pt,eid in actual if eid not in owner]
        rest.sort(key=lambda x:x[0])
        free.sort(key=lambda x:x[0])
        if len(free)==len(rest) and all(near(a,b) and accepts(i,eid) for (a,i),(b,eid) in zip(rest,free)):
            owner.update((eid,i) for (_,i),(_,eid) in zip(rest,free))
        else:
            rows=sorted(actual,key=lambda x:x[0])
            starts=[row[0][0] for row in rows]
            def try_one(start):
                queue=deque([start])
                prior={start:None}
                visited=set()
                while queue:
                    i=queue.popleft()
                    a=request[i]
                    lo=bisect_left(starts,a[0]-noise)
                    hi=bisect_right(starts,a[0]+noise)
                    for j in range(lo,hi):
                        b,eid=rows[j]
                        if eid in visited or not near(a,b) or not accepts(i,eid):
                            continue
                        visited.add(eid)
                        if eid not in owner:
                            while True:
                                owner[eid]=i
                                if i==start:
                                    return
                                i,eid=prior[i]
                        other=owner[eid]
                        if other not in prior:
                            prior[other]=(i,eid)
                            queue.append(other)
            for _,i in rest:
                if len(owner)==len(rows):
                    break
                try_one(i)
    for eid,i in owner.items():
        yield i,eid


def _seen_release(row):
    value = row.get("release_byte") if isinstance(row, dict) and row.get("kind") == "note" else None
    return value if type(value) is int and 0 <= value <= 127 else None


def _note_release(value, extended):
    if value is None:
        return None
    if type(value) is not int or not 0 <= value <= 127:
        raise ValueError("release_velocity must be a whole MIDI value from 0 through 127.")
    if not isinstance(extended, (tuple, list, set, frozenset)) or "note_rel" not in extended:
        raise BridgeError("This Cubase 16 bridge does not advertise the note_rel row for release_velocity. "
                          "No MIDI was submitted.", outcome="not_submitted")
    return value


def check_note_releases(only, notes):
    """Validate the public inputs before any implicit Part creation on an older bridge."""
    chain = (getattr(only, "status", None) or {}).get("read_chain") or {}
    flags = (chain.get("midi_features") or {}).get("extended_rows") or ()
    for note in notes:
        value = note.get("release_velocity") if isinstance(note, dict) else getattr(note, "release_velocity", None)
        if value is not None:
            _note_release(value, flags)


def _release_result(result, items, requests, actual):
    """Publish the real stored byte. An applied edit with a missing/contradictory after-image is never retried."""
    missing = []
    for i, requested in requests.items():
        item = items[i]
        eid = str(item.get("id") or "").rsplit(".", 1)[-1].lower()
        seen = _seen_release(actual.get(eid))
        if seen is not None:
            item["release_velocity"] = seen
        if seen != requested:
            item["requested_release_velocity"] = requested
            missing.append(i)
    if missing:
        result.update(status="incomplete", failed_batch_outcome="applied", release_readback="incomplete",
                      release_mismatch_rows=missing, do_not_replay=True, automatic_retry_allowed=False,
                      error="Cubase reported the MIDI edit applied. The release byte could not be confirmed for "
                            "every requested note. Read these notes by ID. Do not repeat the edit.")


def _check_assigned(result):
    """A confirmed write can lack an unambiguous row mapping. Never ask to resend it."""
    if result["status"] != "applied":
        return result
    missing = {}
    for key in ("added","controls_added"):
        for i,row in enumerate(result.get(key,())):
            if row.get("id") is None:
                row["event_readback"]="unmatched"
                row["value_basis"]="request"
                if "start" in row:
                    row["requested_start"]=row.pop("start")
                    row["duration_basis"]="request"
                if "project_tick" in row:
                    row["requested_project_tick"]=row.pop("project_tick")
                missing.setdefault(key,[]).append(i)
    if missing:
        # As in 15, a successful host edit stands. It is only the attribution
        # of individual IDs that is incomplete, not a reason to block this batch.
        result.update(event_readback="incomplete", unmatched_rows=missing, do_not_replay=True,
                      automatic_retry_allowed=False,
                      event_readback_note="Cubase applied this edit. Unmatched rows contain request values only. Read the Part for IDs, do not repeat the write.")
    return result


def _decode(value):
    from .midi_read_fast import decode7
    return decode7(value) if isinstance(value, (int, float)) else None


def _shape(res: dict, key: str, rows: list) -> dict:
    from .midi_fast import _shape as shape15
    result = shape15(res, key, rows)
    for field in ("stored_ticks_exact", "do_not_replay", "pending_receipt", "shared_copy", "delete_order",
                  "native_score_changes", "lyric_event_changes",
                  "part_verification", "one_host_undo_step", "history_ownership", "shared_copy_after",
                  "submitted", "session_changed", "state_unknown", "restored_before_state", "host_calls_this_request",
                  "rollback_submitted", "rolled_back", "effect_verified", "history_entry_is_ours",
                  "undo_bracket", "verified_by", "receipt_kept", "note"):
        if field in res:
            result[field] = res[field]
    if res.get("new_event_ids"):
        result["new_event_ids"] = res["new_event_ids"]
    return _hold(result, res)


def _outside(edit, out, ids):
    """Accepted as on 15, but Cubase does not play an event outside the Part. Name it."""
    from .host16_reads import _bounds
    bounds = _bounds(getattr(edit, "entry", None) or {})
    if not bounds or out.get("status") != "applied":
        return out
    lo, hi = bounds["project_start_tick"], bounds["project_end_tick"]
    ticks = {r.get("event_id"): _project_tick(edit, r) for r in edit.after}
    at = {i: ticks.get(str(i).rsplit(".", 1)[-1]) for i in ids if i}
    late = [i for i, t in at.items() if t is not None and t >= hi]
    early = [i for i, t in at.items() if t is not None and t < lo]
    if late or early:
        out["outside_part"] = {"ids": late + early, "part_end": hi, **({"part_start": lo} if early else {}),
                               "note": "Stored, but outside the Part. Cubase does not play them unless the Part is resized."}
    return out


def _hold(result, child):
    """Do not let the shared 15 shape hide a partial or unknown 16 write from cubase_batch."""
    S.carry(result, child)
    if child.get("result_unknown") or child.get("failed_batch_outcome") == "unknown":
        result.update(result_unknown=True, do_not_replay=True, automatic_retry_allowed=False)
    elif child.get("do_not_replay"):
        result.update(do_not_replay=True, automatic_retry_allowed=False)
    return result


def add_notes(mailbox, only: ReadChainOnly, notes, *, part, default_channel: int, default_velocity: int,
              core_notes_fn, repeat_fn=None, checkpoint=None, track=None, controls=None, repeat_until=None) -> tuple[dict, object]:
    """midi_add_notes on 16: the facade's own note parsing (core_notes_fn(grid, tempo) -> [Note]) in project ticks."""
    from .music import resolve_tick
    _require_writes(only)
    with mailbox.session() as session, batch_scope.fresh_reads():
        from .host16_part_tools import TrackTarget
        from .display_resolution import refresh_notes16
        refresh_notes16(session, only, notes, part, repeat_until, controls)
        target = TrackTarget(session, only, track) if track is not None else None
        edit = target if target is not None else _Edit(session, only, part, "midi_add_notes")
        if edit.grid is None:
            for n in notes:
                tick_argument(n.start, "start", only, edit.why.get("bbt"))
                if n.end is not None:
                    tick_argument(n.end, "end", only, edit.why.get("bbt"))
                if n.duration is not None or n.duration_beats is not None:
                    raise ValueError(f"{only.label}: the meter map is not readable on this host now "
                                     f"({edit.why.get('bbt')}), so give note lengths as duration_ticks.")
        core_notes, groups = core_notes_fn(edit.grid, edit.tempo)
        if controls and (not core_notes or not G.modern(only)):
            raise BridgeError("A mixed insert needs notes and a verified Cubase 16 MIDI receipt.",
                              outcome="not_submitted")
        # TrackTarget and _Edit expose the same unmodified grid/only/why.
        ticks = [_Edit.tick(edit, c.position, "position") for c in controls] if controls else []
        if target is not None:
            edit = target.resolve(core_notes, control_ticks=ticks) if controls else target.resolve(core_notes)
            if edit is None:
                from .host16_phrase482 import create_and_insert
                return create_and_insert(target, core_notes, controls, ticks, default_channel, groups, checkpoint)
        return _insert_phrase(edit, core_notes, controls, ticks, default_channel, target, groups, checkpoint)


def _insert_phrase(edit, core_notes, controls, ticks, default_channel, target, groups, checkpoint):
    from .music import resolve_tick
    # The CCs and creation range are already expressed in ticks. Keep their common
    # musical origin for the note positions too. Use current Part rows for the additive edit.
    phrase_grid = target.grid if target is not None else edit.grid
    rows, echo, releases = [], [], {}
    for n in core_notes:
        start = resolve_tick(n.start, phrase_grid) if phrase_grid is not None else n.start.project_tick
        end = (float(start) + float(n.duration_ticks) if n.duration_ticks is not None
               else (resolve_tick(n.end, phrase_grid) if phrase_grid is not None else n.end.project_tick))
        local = edit.local(start, f"note {n.pitch}")
        length = _exact(float(end) - float(start))
        if not isfinite(length) or length <= 0:
            raise ValueError("Every note must end after its start.")
        line = f"n+,{_wire_tick(local)},{_wire_tick(length)},{n.pitch},{n.velocity},{n.channel - 1}"
        release = _note_release(getattr(n, "release_velocity", None), getattr(edit, "extended", ()))
        if release is not None:
            releases[len(echo)] = release
            line += f",rel={release}"
        rows.append(line)
        echo.append({"pitch": n.pitch, "velocity": n.velocity, "channel": n.channel,
                     "start": {"project_tick": int(start) if float(start).is_integer() else start},
                     "duration_ticks": length, "_local": local})
    interpolation = None
    if controls:
        if any(getattr(c,"curve",None) for c in controls):
            from . import host16_midi_program as lanes
            interpolation = [(c,"cc",t,c.channel or default_channel,c.controller,c.value)
                             for c,t in zip(controls,ticks,strict=True)]
            lanes.check_new_rows(edit, interpolation)
        cc_rows, cc_echo = _control_rows(edit, controls, ticks, default_channel)
        if interpolation and lanes._inline_curve(edit):
            for i, (point, *_) in enumerate(interpolation):
                cc_rows[i] += lanes._wire_shape(edit, point, cc_echo[i])
        rows.extend(cc_rows)
    reply = edit.apply(rows, checkpoint)
    res = edit.result(reply, rows)
    added = []
    if res["status"] == "applied":
        used: set = set()
        wanted=[("note", {"data1": e["pitch"], "data2": e["velocity"], "tick": e["_local"],
                           "length_tick": e["duration_ticks"],"channel": e["channel"] - 1}) for e in echo]
        for i, value in releases.items():
            wanted[i][1]["release_byte"] = value
        for e,eid in zip(echo,edit.new_events(wanted,used),strict=True):
            local = e.pop("_local")
            item = {**e, "id": eid}
            tick, length = edit.stored_ticks(eid, local, e["duration_ticks"])
            if tick is not None:
                item["start"] = {"project_tick": tick}
            if length is not None:
                item["duration_ticks"] = length
            added.append(item)
    out = _shape(res, "added", added)
    if controls:
        observed = _added_controls(edit, cc_echo, used) if res["status"] == "applied" else []
        out.update(controls_added=observed, controls_added_count=len(observed),
                   note_rows_requested=len(echo), control_rows_requested=len(controls),
                   controls_use_explicit_positions=True)
    if target is not None:
        out["part_used"] = target.used
    _check_assigned(out)
    if releases and res["status"] == "applied":
        _release_result(out, added, releases, edit._inserted())
    if interpolation and out["status"]=="applied":
        out["insert_status"]="applied"
        lanes.finish_curves(edit,out,reply,interpolation,checkpoint,key="controls_added",inline=lanes._inline_curve(edit))
    _outside(edit, out, [r.get("id") for k in ("added", "controls_added") for r in out.get(k) or ()])
    return out, edit.grid, groups, edit.ppq


def delete_events(mailbox, only: ReadChainOnly, event_ids: list[str], *, part, checkpoint=None) -> dict:
    _require_writes(only)
    if not event_ids:
        raise ValueError("Provide at least one event ID.")
    with mailbox.session() as session, batch_scope.fresh_reads():
        edit = _Edit(session, only, part, "midi_delete_events", event_fields_only=True)
        known = {r["event_id"]: r["kind"] for r in edit.rows}
        rows = []
        for i in event_ids:
            short = S.turns.resolve(edit, i)
            if known.get(short) in D.KINDS:
                D._need(edit, "s_delete" if known[short] == "sysex" else "f_delete", short)
            if short not in known:
                raise BridgeError(f"Event {i} was not found in part {edit.part_id}. " +
                                  D.missing300(edit, "all", "Refresh midi_read_notes / midi_read_controls / midi_read_lanes."),
                                  outcome="not_submitted")
            rows.append(f"x,{short}")
        res = edit.result(edit.apply(rows, checkpoint), rows)
        return _shape(res, "deleted_ids", [S.current_id(edit, i) for i in event_ids] if res["status"] == "applied" else [])


def _note_difference307(out):
    """Report a host observation before any rollback, never a new measurement."""
    if out.get("status") not in ("refused", "incomplete", "failed"):
        return {}
    proof = out.get("part_verification")
    diff = proof.get("first_difference") if isinstance(proof, dict) else None
    if not isinstance(diff, dict) or diff.get("phase") != "after_submit_before_rollback":
        return {}
    field = diff.get("field")
    if not isinstance(field, str) or not field or any(diff.get(k) is None for k in ("event_id", "expected", "actual")):
        return {}
    index = diff.get("request_index")
    subject = "Note" if type(index) is int and index >= 0 else "Other MIDI event"
    unit = diff.get("storage_unit")
    length = {"period": "length (storage periods)", "tick": "duration_ticks"}.get(unit, "length")
    local = {"period": "local time (storage periods)", "tick": "local time (ticks)"}.get(unit, "local time")
    label = {"length": length, "local": local, "release_byte": "release_velocity"}.get(field, field)
    message = (f"{subject} {diff['event_id']} {label} before rollback: expected {diff['expected']}, "
               f"observed {diff['actual']}.")
    state = out.get("failed_batch_outcome")
    if (state == "restored" and out.get("restored_before_state") is True and out.get("rolled_back") is True
            and not (out.get("state_unknown") or out.get("result_unknown") or out.get("do_not_replay"))):
        message += " Cubase restored this edit."
    else:
        message += " See planned_edit for the outcome."
    return {"error": message, "first_difference": diff, "retryable": False,
            **{k: out[k] for k in ("request_id", "failed_batch_outcome") if k in out}}


def _release_edit318(out, submitted, after, rows, requests):
    """The native request index excludes no-op inputs. Do not confuse it with the caller's index."""
    if not submitted:
        return {}
    def request_fields(pos):
        # A same-byte release can accompany a real pitch edit, without a release command.
        value = requests[pos]
        return {"requested_release_velocity": value,
                "release_submitted": f"rel={value}" in rows[pos].split(",")[2:]}
    if after is not None:
        # The existing shared-copy resolver supplies the actual after ID. A duplicate maps to None.
        for pos in submitted:
            item = out["changed"][pos]
            item.update(request_fields(pos))
            key = str(item["id"]).rsplit(".", 1)[-1].lower()
            row = after.get(key)
            if (_seen_release(row) is not None and row.get("event_id") == key == rows[pos].split(",", 2)[1]
                    and item.get("release_velocity") == row["release_byte"]):
                item["release_byte"] = row["release_byte"]
                norm = row.get("release_normalized")
                if type(norm) in (int, float) and isfinite(norm):
                    item["release_normalized"] = norm
        if out.get("release_mismatch_rows"):
            out["release_mismatch_edit_indices"] = [submitted[i] for i in out["release_mismatch_rows"]]
        return {}
    proof = out.get("part_verification")
    diff = proof.get("first_difference") if isinstance(proof, dict) else None
    if not isinstance(diff, dict) or diff.get("phase") != "after_submit_before_rollback":
        return {}
    pos = diff.get("request_index")
    if type(pos) is not int or pos not in submitted:
        return {}
    # host16_follow._refresh can re-key the actual wires in place after a pre-dispatch refusal.
    # Never compare a post-submit observation against the originally requested short ID.
    source, ident = submitted[pos], rows[pos].split(",", 2)[1]
    if ident != diff.get("event_id") or "actual_release_byte" not in diff:
        return {}
    # This can be a secondary release mismatch when pitch or timing was first.
    # Keep the original first_difference, outcome, and unknown-state flags intact.
    observed = {k: diff[k] for k in (
        "phase", "event_id", "request_index", "before_release_byte", "expected_release_byte", "actual_release_byte",
        "before_release_normalized", "expected_release_normalized", "actual_release_normalized") if k in diff}
    observed["edit_index"] = source
    observed.update(request_fields(pos))
    if "request_id" in out:
        observed["request_id"] = out["request_id"]
    return {"release_before_rollback": observed}


def edit_notes(mailbox, only: ReadChainOnly, edits, *, part, parse_pitch, duration_ticks_fn, checkpoint=None) -> dict:
    """midi_edit_notes on 16: one request (one undo step) for pitch / velocity / start / length of existing notes."""
    _require_writes(only)
    from .midi_read_fast import decode7
    with mailbox.session() as session, batch_scope.fresh_reads():
        from .display_resolution import refresh_notes16
        refresh_notes16(session, only, edits, part)
        fields_only = all(e.start is None and e.end is None and e.duration is None
                          and e.duration_ticks is None and e.duration_beats is None for e in edits)
        edit = _Edit(session, only, part, "midi_edit_notes", event_fields_only=fields_only)
        if "mute" not in edit.extended and any(e.muted is not None for e in edits):
            raise edit.ladder.refuse("midi_edit_notes(muted=...)", "note mute is not an edit row of the 16 bridge "
                                     "(rows: pitch, velocity, start, length)",
                                     extra="Edit the other fields without muted=, or mute the notes by hand.")
        notes = edit.by_id("note")
        rows, changed, releases, submitted_release = [], [], {}, {}
        for source_index, e in enumerate(edits):
            short = S.turns.resolve(edit, e.id)
            row = notes.get(short)
            if row is None:
                raise BridgeError(f"Note {e.id} was not found in part {edit.part_id}. " +
                                  D.missing300(edit, "notes", "Refresh midi_read_notes."),
                                  outcome="not_submitted")
            vel_now = decode7(row["data2_normalized"])
            if e.expected_pitch is not None and row["data1"] != e.expected_pitch:
                raise BridgeError(f"Note {e.id} pitch is {row['data1']}, not expected {e.expected_pitch}. Refresh "
                                  "midi_read_notes.", outcome="not_submitted")
            if e.expected_velocity is not None and vel_now != e.expected_velocity:
                raise BridgeError(f"Note {e.id} velocity is {vel_now}, not expected {e.expected_velocity}.",
                                  outcome="not_submitted")
            fields = []
            if e.muted is not None and e.muted != row.get("muted"):
                fields.append(f"mute={int(e.muted)}")
            pitch = parse_pitch(e.pitch) if e.pitch is not None else None
            if pitch is not None and pitch != row["data1"]:
                fields.append(f"pitch={pitch}")
            if e.velocity is not None and e.velocity != vel_now:
                fields.append(f"vel={e.velocity}")
            release = _note_release(getattr(e, "release_velocity", None), edit.extended)
            if release is not None and release != _seen_release(row):
                fields.append(f"rel={release}")
            start_now = row["tick"]
            new_start = edit.tick(e.start, "start") if e.start is not None else None
            eff_start = new_start if new_start is not None else start_now
            new_end = None
            if e.end is not None:
                new_end = edit.tick(e.end, "end")
            elif e.duration is not None or e.duration_beats is not None or e.duration_ticks is not None:
                new_end = float(eff_start) + float(duration_ticks_fn(e, eff_start, edit.grid, edit.tempo))
            if new_start is not None and float(new_start) != float(start_now):
                fields.append(f"tick={_wire_tick(edit.local(new_start, f'note {e.id}'))}")
            if new_end is not None:
                length = _exact(float(new_end) - float(eff_start))
                if not isfinite(length) or length <= 0:
                    raise ValueError(f"Note {e.id} must end after its start.")
                if abs(length - float(row.get("length_tick") or 0)) > 1e-6:
                    fields.append(f"len={_wire_tick(length)}")
            if fields:
                rows.append(f"n=,{short}," + ",".join(fields))
                if release is not None:
                    releases[len(changed)] = release
                    submitted_release[len(changed)] = source_index
                changed.append(e.id)
        if not rows:
            return {"part_id": edit.part_id, "status": "no_change", "operations": []}
        res = edit.result(edit.apply(rows, checkpoint), rows)
        changed = [S.current_id(edit, i) for i in changed]
        out = _shape(res, "changed", [{"id": i} for i in changed] if res["status"] == "applied" else [])
        now = None
        if res["status"] == "applied":
            now = _note_index308(edit.after)
            out["changed"] = [_changed_note308(edit, now, i) for i in changed]
            # Describe the observed rows once, without copying every coordinate.
            # part_verification.rows_tick_unit describes the separate native image.
            if any(c.get("start_tick") is not None for c in out["changed"]):
                out["start_tick_unit"] = "project_tick"
                out["start_tick_note"] = ("changed[].start_tick corresponds to midi_read_notes.notes[].project_start_tick. "
                                          "notes[].start_tick is Part-local.")
            if releases:
                _release_result(out, out["changed"], releases, now)
                res["status"] = out["status"]
        _outside(edit, out, changed)
        return _hold({"part_id": edit.part_id, "status": res["status"], "operations": ["planned_edit"],
                      **({"outside_part": out["outside_part"]} if "outside_part" in out else {}),
                      "planned_edit": out, **_note_difference307(out),
                      **_release_edit318(out, submitted_release, now, rows, releases)}, out)


class TransformEngine:
    """The reads and the one edit request of adapters/midi_transform.py on 16: the whole transform is one request, so
    one undo step (the strum of Cubase 16's own command is a separate feature; here it is moved and resized notes)."""

    def __init__(self, session, only: ReadChainOnly, part: str | None, tool: str, *, event_fields_only=False) -> None:
        self.edit = _Edit(session, only, part, tool, event_fields_only=event_fields_only)

    def note_snapshot(self, _session, _part) -> dict:
        from .midi_read_fast import decode7
        origin = self.edit.origin
        return {"content_origin_tick": origin, "payload": {"events": [
            {"event_id": r["event_id"], "kind": 1, "note_pitch": r["data1"],
             "note_velocity_projection": decode7(r["data2_normalized"]), "channel_zero_based": r["channel"],
             "release_velocity": _seen_release(r),
             "stored_start_native": r["tick"] - origin, "stored_length_native": r["length_tick"] or 0}
            for r in self.edit.rows if r["kind"] == "note"]}}

    def stretch_snapshot(self, session, part) -> tuple[dict, list[tuple[str, float]]]:
        from ..adapters.midi_transform import STRETCH_CONTROLLER_KINDS
        return self.note_snapshot(session, part), [(r["event_id"], float(r["tick"])) for r in self.edit.rows
                                                   if r["kind"] in STRETCH_CONTROLLER_KINDS]

    def planned_note_ticks(self, _session, _part, plans, checkpoint=None, *, moves=(), sub_tick=False) -> dict:
        edit, rows, owners = self.edit, [], []   # exact targets, whatever sub_tick says
        self.time_plan445 = {}  # same 12-note public preview, project ticks

        lengths = {r["event_id"]: r["length_tick"] for r in edit.rows}
        kinds = {r["event_id"]: r["kind"] for r in edit.rows}

        # Check the planner's actual targets. Points outside the selection and stationary
        # anchor points do not require a move opcode merely for sharing this Part.
        from ..adapters.midi_transform import STRETCH_CONTROLLER_KINDS
        moves = tuple(moves)
        if any(kinds.get(eid) not in STRETCH_CONTROLLER_KINDS for eid, _ in moves):
            raise edit.ladder.refuse(edit.tool, "a controller in the planned stretch cannot be located in this Part")
        other = sorted({kinds[eid] for eid, _ in moves} - {"cc"})
        if other and "f_move" not in edit.extended:
            raise edit.ladder.refuse(f"{edit.tool}(include_controllers=true)",
                                     f"the bridge cannot move {', '.join(other)} in the selected range",
                                     extra="No notes or controllers were changed. Omit include_controllers to stretch notes alone.")
        for event_id, tick in moves:
            op = "c=" if kinds[event_id] == "cc" else "f="
            rows.append(f"{op},{event_id},tick={_wire_tick(edit.local(tick, f'controller {event_id}'))}")
            owners.append(("controller", event_id))
        releases = {}
        for i, (event_id, pitch, velocity, start, end, current, *extra) in enumerate(plans):
            if len(extra) > 1:
                raise ValueError("A planned note takes six fields and optional release_velocity.")
            fields = [f"pitch={pitch}"] if pitch is not None else []
            if extra and extra[0] is not None:
                releases[i] = _note_release(extra[0], edit.extended)
                fields.append(f"rel={releases[i]}")
            fields += [f"vel={velocity}"] if velocity is not None else []
            if start is not None:
                fields.append(f"tick={_wire_tick(edit.local(start, f'note {event_id}'))}")
            if end is not None:
                length = _exact(float(end) - float(start if start is not None else current))
                if not isfinite(length) or length <= 0:
                    raise ValueError(f"Note {event_id} must end after its start.")
                if abs(length - float(lengths.get(event_id) or 0)) > 1e-6:
                    fields.append(f"len={_wire_tick(length)}")
            if not fields:
                continue
            if i < 12 and (start is not None or end is not None):
                # The request is useful when Cubase quantized a value or
                # no after row can be paired. Never label it as observed.
                self.time_plan445[event_id] = (start if start is not None else current,
                                                length if end is not None else lengths.get(event_id))
            rows.append(f"n=,{event_id}," + ",".join(fields))
            owners.append(("note", event_id))
        from .midi_fast import _confirmed_counts
        res = edit.result(edit.apply(rows, checkpoint), rows)
        out = _shape(res, "changed", [{"id": S.current_id(edit, p[0])} for p in plans] if res["status"] == "applied" else [])
        out.update(_confirmed_counts(res, owners))
        if releases and res["status"] == "applied":
            _release_result(out, out["changed"], releases, {r["event_id"]: r for r in edit.after})
        self.readback = out  # this TransformEngine belongs to exactly one facade call
        return out


def transform_timing445(engine, out):
    """Use just the verified write response; unavailable rows do not change status."""
    from .host16_reads import _num
    changed = out.get("changed") or []
    if (not changed or out.get("status") != "applied" or
            getattr(engine, "readback", {}).get("status") != "applied"):
        return
    edit = engine.edit
    plans = getattr(engine, "time_plan445", {})
    strum = out.get("action") == "strum"
    if not plans and not strum:
        return
    if getattr(edit, "_new_keys", None):
        plans = {S.current_id(edit, k): v for k, v in plans.items()}
    asked = {item["id"] for item in changed if strum or item["id"] in plans}
    # Only retain the preview. A repeated ID cannot supply reliable timing,
    # even if the second instance is a controller.
    after = {}
    for row in getattr(edit, "after", ()) or ():
        key = row.get("event_id")
        if key in asked:
            after[key] = row if key not in after and row.get("kind") == "note" else None
    for item in changed:
        key = item["id"]
        if key not in asked:
            continue
        row = after.get(key)
        seen = None
        if (row and _num(row.get("tick")) and _num(row.get("length_tick")) and row["length_tick"] >= 0):
            project = _project_tick(edit, row)
            length = row["length_tick"]
            if _num(project) and _num(project + length):
                seen = {"start_tick": row["tick"], "project_start_tick": project,
                        "project_end_tick": project + length, "duration_ticks": length,
                        "velocity": row.get("data2")}
        item["observed"] = seen
        if key not in plans:
            continue  # e.g. a velocity-only strum row
        pos, duration = plans[key]
        if _num(pos) and _num(duration) and _num(pos + duration):
            if (seen is None or seen["project_start_tick"] != pos or seen["duration_ticks"] != duration):
                item["planned"] = {"project_start_tick": pos, "project_end_tick": pos + duration,
                                   "duration_ticks": duration}
        if seen is None:
            item["timing_source"] = "planned_only" if "planned" in item else "unavailable"


def _note_index308(rows):
    # Keys are the native event references. Unresolved rows must not supply a
    # different event's data. This is a projection, never a new edit or veto.
    now = {}
    for row in rows:
        key = row["event_id"].lower()
        now[key] = row if key not in now and row.get("kind") == "note" else None
    return now


def _changed_note308(edit, now, event_id):
    """Use the host's project position and actual tick length, even after quantization."""
    row = now.get(str(event_id).rsplit(".", 1)[-1].lower())
    if not row:
        return {"id": event_id}
    out = {"id": event_id, "pitch": row.get("data1"), "velocity": row.get("data2"),
           "start_tick": _project_tick(edit, row), "channel": _channel(row)}
    length = row.get("length_tick")
    if type(length) in (int, float) and isfinite(length) and length >= 0:
        out["duration_ticks"] = length
    return out


def _project_tick(edit: _Edit, row):
    if not isinstance(row, dict) or type(row.get("tick")) not in (int, float):
        return None
    t = row["tick"] + edit.origin
    return int(t) if float(t).is_integer() else t


def _channel(row):
    return row["channel"] + 1 if isinstance(row, dict) and type(row.get("channel")) is int else None


def _control_rows(edit, controls, ticks, default_channel):
    rows, echo = [], []
    positions = (zip(controls, ticks, strict=True) if ticks is not None else
                 ((c, edit.tick(c.position, "position")) for c in controls))
    for c, tick in positions:
        local = edit.local(tick, f"CC {c.controller}")
        ch = c.channel if c.channel is not None else default_channel
        rows.append(f"c+,{_wire_tick(local)},{c.controller},{c.value},{ch - 1}")
        echo.append({"controller": c.controller, "value": c.value, "channel": ch,
                     "project_tick": int(tick) if float(tick).is_integer() else tick, "_local": local})
    return rows, echo


def _added_controls(edit, echo, used):
    added = []
    # Many CCs can arrive beside the notes in one host after-image. Never scan that image again per event.
    observed = edit._inserted()
    wanted=[("cc", {"data1": e["controller"], "data2": e["value"], "tick": e["_local"],
                    "channel": e["channel"] - 1}) for e in echo]
    for entry, (_, fields) in zip(echo, wanted, strict=True):
        if "_curve_match" in entry:
            fields["_curve_match"] = entry.pop("_curve_match")
    for e,eid in zip(echo, edit.new_events(wanted,used),strict=True):
        e.pop("_local")
        fresh = observed.get(eid, {})
        tick = _project_tick(edit, fresh)
        result = {**e, **({} if tick is None else {"project_tick": tick}), "id": eid}
        D.enrich(fresh, result)
        if not fresh:
            result["event_readback"] = "unmatched"
        added.append(result)
    return added


def add_controls(mailbox, only: ReadChainOnly, controls, *, part, default_channel: int, checkpoint=None) -> dict:
    """midi_add_controls on 16: ControlPoint rows (controller, value, channel 1..16, position) in project ticks."""
    _require_writes(only)
    with mailbox.session() as session, batch_scope.fresh_reads():
        from .host16_midi_scope import PointGap483
        try:
            edit = _Edit(session, only, part, "midi_add_controls")
        except PointGap483 as gap:
            from .host16_midi_program import fill_points483
            return fill_points483(gap.target, controls, default_channel, "midi_add_controls", checkpoint, None)
        rows, echo = _control_rows(edit, controls, None, default_channel)
        res = edit.result(edit.apply(rows, checkpoint), rows)
        added = _added_controls(edit, echo, set()) if res["status"] == "applied" else []
        return _outside(edit, _check_assigned(_shape(res, "added", added)), [r.get("id") for r in added])


def _cc_readback(edit, result, wanted, moves, *, legacy=False):
    """Report the native after-image for both single-property and combined CC edits."""
    if result["status"] != "applied":
        return []
    actual, duplicate = {}, set()
    for event in edit.after:
        if event.get("kind") == "cc" and (eid := event.get("event_id")):
            if eid in actual:
                duplicate.add(eid)
            actual[eid] = event
    previous = edit.by_id("cc")
    moves = {S.current_id(edit, k): t for k, t in moves.items()}
    changed = []
    for short, requested in wanted:
        short = S.current_id(edit, short)
        row = actual.get(short, {})
        tick = _project_tick(edit, row)
        value = row.get("data2")
        if value is None and type(row.get("data2_normalized")) in (float, int) and isfinite(row["data2_normalized"]):
            value = _decode(row["data2_normalized"])
        read = {"id": S.current_id(edit, requested.id), "value": value, "project_tick": tick}
        D.enrich(row, read)
        # Native simple / Bezier curves are read from the after snapshot. Keep the original result keys.
        curve = read.get("shape")
        if legacy and requested.curve is not None:
            read["curve_details"] = read.get("curve")
            read["curve"] = curve
        changed.append(read)
        if requested.bezier_xyw is not None:
            xyw = read.get("bezier_xyw")
            try:
                # C++ stores 3 floats. Decimal JSON may differ in its final digit from the request.
                same_curve = bool(xyw) and _pack("3f", *xyw) == _pack("3f", *requested.bezier_xyw)
            except (_StructError, TypeError, OverflowError, ValueError):
                same_curve = False
        else:
            same_curve = True
        old = previous.get(short, {})
        expected = requested.value if requested.value is not None else _decode(old.get("data2_normalized"))
        if (short in duplicate or type(value) is not int or not 0 <= value <= 127
                or tick is None or not isfinite(tick) or expected is not None and value != expected
                or short not in moves and type(old.get("tick")) in (int, float) and abs(tick - old["tick"]) > .001
                or short in moves and abs(row["tick"] - moves[short]) > .001
                or requested.curve is not None and curve != requested.curve or not same_curve):
            result.update(status="incomplete", error=f"Applied CC {short} could not be verified. Refresh midi_read_controls.",
                          do_not_replay=True, failed_batch_outcome="applied")
    return changed


def _cc_fields(point, current):
    # The public 7-bit value is a projection. A repeated value beside a move
    # or curve edit must not rewrite Cubase's higher precision source value.
    args = []
    if point.value is not None and point.value != _decode(current["data2_normalized"]):
        args.append(f"value={point.value}")
    if point.curve is not None:
        from .host16_midi_program import _same_shape
        curve = D.curve_fields(point)
        if not _same_shape(point, current):
            args.extend(curve)
    return args


def _combined_cc(edit, edits, shorts, moving, unchanged, checkpoint, fields):
    """One plan and one guarded apply, with values and local positions decoded from the actual after frame."""
    moves = {shorts[e.id]: edit.local(t, f"CC point {e.id}") for e, t in moving}
    rows, wanted = [], []
    for e in edits:
        short = shorts[e.id]
        args = fields[e.id]
        if short in moves:
            pos = 1 if args and args[0].startswith("value=") else 0
            args.insert(pos, f"tick={_wire_tick(moves[short])}")
        if args:
            rows.append(",".join(("c=", short, *args)))
            wanted.append((short, e))
    res = edit.result(edit.apply(rows, checkpoint), rows)
    changed = _cc_readback(edit, res, wanted, moves)
    out = _shape(res, "changed", changed)
    S.unchanged(edit, out, unchanged)
    out["combined"] = True
    return _outside(edit, out, [r["id"] for r in changed])


def edit_controls(mailbox, only: ReadChainOnly, edits, *, part, checkpoint=None) -> dict:
    """Use one native request for combined edits when advertised. Earlier bridges retain the two-phase route."""
    _require_writes(only)
    from .midi_read_fast import decode7
    with mailbox.session() as session, batch_scope.fresh_reads():
        # Exact previous tick/value checks consume this Part's own event rows.
        # The pure value reply also uses those ticks, with no map conversion.
        fields_only = bool(edits) and all(e.value is not None and e.position is None
                                          and e.curve is None and e.bezier_xyw is None for e in edits)
        edit = _Edit(session, only, part, "midi_edit_controls", event_fields_only=fields_only)
        if "curve" not in edit.extended and any(e.curve is not None for e in edits):
            raise edit.ladder.refuse("midi_edit_controls(curve=...)", "controller curve shapes are not an edit row "
                                     "of the 16 bridge (rows: value, position)",
                                     extra="Edit value / position without curve=, or set the curve by hand.")
        points = edit.by_id("cc")
        shorts, seen = {}, set()
        for e in edits:
            short = S.turns.resolve(edit, e.id)
            if short in seen:
                raise ValueError(f"Repeated CC point {e.id}. Combine its fields in one edit.")
            seen.add(short)
            row = points.get(short)
            if e.bezier_xyw is not None and e.curve is None:
                raise ValueError("bezier_xyw requires curve='bezier'.")
            if row is None:
                raise BridgeError(f"CC point {e.id} was not found in part {edit.part_id}. " +
                                  D.missing300(edit, "cc", "Refresh midi_read_controls."))
            if e.expected_value is not None and decode7(row["data2_normalized"]) != e.expected_value:
                raise BridgeError(f"CC point {e.id} value is {decode7(row['data2_normalized'])}, not expected "
                                  f"{e.expected_value}.")
            if e.expected_project_tick is not None and row["tick"] != e.expected_project_tick:
                raise BridgeError(f"CC point {e.id} project_tick changed. Refresh midi_read_controls.")
            shorts[e.id] = short
        summary = {"part_id": edit.part_id, "status": "no_change"}
        # Keep all identity and expected-value checks above, including for equal fields.
        fields = {e.id: _cc_fields(e, points[shorts[e.id]]) for e in edits}
        same = [e.id for e in edits if not fields[e.id] and e.position is None]
        if same:
            skip = set(same)
            edits = [e for e in edits if e.id not in skip]
            S.unchanged(edit, summary, same)
        values = [e for e in edits if fields[e.id]]
        moving, unchanged = [], []
        for e in edits:
            if e.position is None:
                continue
            tick = edit.tick(e.position, "position")
            if float(tick) == float(points[shorts[e.id]]["tick"]):
                unchanged.append(e.id)
            else:
                moving.append((e, tick))
        move_rows = [f"c=,{shorts[e.id]},tick={_wire_tick(edit.local(t, f'CC point {e.id}'))}" for e, t in moving]
        if (moving and edit.expected_part and "cc_combined" in edit.extended
                and any(e.value is not None or e.curve is not None for e in edits)):
            # A stationary point with a changed value or curve is not an unchanged point.
            idle = same + [key for key in unchanged if not fields[key]]
            return _combined_cc(edit, edits, shorts, moving, idle, checkpoint, fields)
        if values:
            # An older bridge may need two submissions. Do not submit stage
            # one if a conflict in the second stage is already observable.
            if move_rows and getattr(edit, "_changed_lanes", None):
                S.turns.verify(edit, move_rows)
            rows = [f"c=,{shorts[e.id]}," + ",".join(fields[e.id]) for e in values]
            res = edit.result(edit.apply(rows, checkpoint), rows)
            changed = _cc_readback(edit, res, [(shorts[e.id], e) for e in values], {}, legacy=True)
            summary["value_edit"] = _shape(res, "changed", changed)
            S.carry(summary, res)
            if same:
                S.unchanged(edit, summary, same)
            summary["status"] = res["status"]
            if res["status"] != "applied":
                return _hold(summary, res)
        if moving or unchanged:
            if not moving:
                move = {"part_id": edit.part_id, "moved": [], "unchanged_ids": unchanged, "operation_count": 0,
                        "batches": [], "status": "no_change", "native_path": NATIVE_PATH}
            else:
                rows = move_rows
                try:
                    res = edit.result(edit.apply(rows, checkpoint), rows)
                except (BridgeError, ValueError) as exc:
                    if not values:
                        raise
                    outcome = getattr(exc, "outcome", "not_submitted")
                    summary.update(status="incomplete", do_not_replay=True, move_edit={
                        "status": "incomplete", "error": str(exc), "failed_batch_outcome": outcome,
                        "request_id": getattr(exc, "request_id", None), "result_unknown": outcome == "unknown",
                        "unchanged_ids": unchanged, "moved": []})
                    return _hold(summary, summary["move_edit"])
                positions = {shorts[e.id]: edit.local(t, e.id) for e, t in moving}
                observations = _cc_readback(edit, res, [(shorts[e.id], e) for e, _ in moving], positions)
                moved = [{"id": row["id"], "project_tick": row["project_tick"]} for row in observations]
                move = _shape(res, "moved", moved)
                S.carry(summary, res)
            if same:
                S.unchanged(edit, summary, same)
            S.unchanged(edit, move, unchanged)
            summary["move_edit"] = move
            if move["status"] not in ("applied", "no_change"):
                summary["status"] = "incomplete" if values else move["status"]
                if values:
                    summary.update(do_not_replay=True, automatic_retry_allowed=False)
                return _hold(summary, move)
            if move["status"] == "applied":
                summary["status"] = "applied"
                _outside(edit, summary, [r["id"] for r in move["moved"]])
        return summary


# --------------------------------------------------------------------------------------------- undo by request ID
# A known MIDI batch may be undone only while its own entry is at the top of
# Cubase history. Unknown or consumed IDs never request an unrelated project undo on 16.
NOT_THIS_SESSION = "This MIDI batch was not finalized in the current project session."
NOT_THE_TOP = "This MIDI batch is no longer the current verified Undo entry. Cubase history was left intact."
NOT_EXECUTED = "Cubase did not execute this Undo."
_BRIDGE_NOT_TOP = ("our_entry_is_not_the_history_top(another_edit_came_after)",
                   "part_changed_since_the_edit_stale_receipt", "history_changed_since_read_stale_token")


def known_receipt(request_id) -> bool:
    return str(request_id) in _RECEIPTS


def _same_midi_pin_after_refresh(saved, current, only):
    # cubase_status releases the pin even when the very same host answers.
    # Permit only the same client pin, a later generation and an unchanged
    # process/thread/project/build. The live owner still has to match below.
    from . import host16_project as doc
    return (isinstance(saved, tuple) and len(saved) == 4 and
            type(saved[0]) is int and type(current[0]) is int and saved[0] == current[0] and
            type(saved[1]) is int and type(current[1]) is int and 0 <= saved[1] < current[1] and
            saved[2:] == current[2:] and
            doc.features(only).get("registered_history_owner_v1") is True and
            doc.available(only, "history_tops", doc.TOPS))


def undo_midi_batch(mailbox, only: ReadChainOnly, request_id: str, checkpoint=None) -> dict:
    """Only the native receipt route verifies ownership, the top entry and the exact part after-image.

    A current label and a newly sampled project history token cannot restore a discarded receipt.
    Never convert a failed, missing or uncertain private undo into a new Edit|Undo command.
    """
    _require_writes(only)
    key = str(request_id)
    entry = _RECEIPTS.get(key)
    if not entry:
        O.refuse_unknown_id(key)
        raise BridgeError(NOT_THIS_SESSION)
    with mailbox.session() as session, batch_scope.fresh_reads():
        project = observe_project(session, only)
        from .host16_session import binding_key
        current = binding_key(session, project)
        saved = entry.get("binding")
        refreshed = saved != current
        if ((refreshed and not _same_midi_pin_after_refresh(saved, current, only))
                or (entry["root"], entry["pid"]) != (project.root, project.pid)
                or entry.get("thread", project.thread) != project.thread
                or entry.get("build", project.build_id) != project.build_id):
            raise BridgeError(NOT_THIS_SESSION)
        serial = entry.get("serial")
        wire = f"undo_16_midi_edit:receipt={serial}:expected_root={project.root}"
        if type(serial) is not int or not 0 < serial < 2**63 or entry.get("undo") != wire:
            raise BridgeError("Missing or invalid native MIDI receipt. No command was sent.")
        ladder = Ladder(session, only, project)
        stage = entry.get("stage")
        def require_grant(table):
            if stage in (3, 4) and any(not table.held(n) or table.refused(n) or table.row(n).get("refused") is True
                                      or table.merged_build() and not table.merged(n) for n in {3, stage}):
                raise BridgeError(f"The native MIDI Undo receipt needs its original W{stage} permission. "
                                  "It is no longer held. No command was sent.", outcome="not_submitted")
        # Undo may only spend the grant of the original edit. Never climb after a drop.
        if stage in (3, 4):
            require_grant(ladder.table())
        if refreshed:
            # Replace the label-only read, do not add a second history request.
            # Dedicated entries cannot use generic registered project Undo.
            # opUndoEdit rechecks serial, scope, top, part owners and after-image.
            from .host16_project import history as live_history
            head = live_history(session, project)
            top = head["undo_top"]
            if (head.get("undo_available") is not True or top.get("registered") is not True
                    or top.get("registration") != "dedicated" or top.get("owner_request_id") != key
                    or not entry["label"] or top.get("step_label") != entry["label"]):
                raise BridgeError(NOT_THE_TOP, outcome="not_submitted")
        else:
            history = ladder.read_history(allow_raise=stage not in (3, 4))
            top = history.get("top") if isinstance(history.get("top"), dict) else {}
            if (not entry["label"] or top.get("label") != entry["label"] or history.get("busy") is True
                    or history.get("group_open") is True or top.get("label_truncated") is True):
                raise BridgeError(NOT_THE_TOP)
        table = ladder.table(fresh=True)
        if not table.edit_reachable:
            raise ladder.refuse("undo_edit(scope='midi_batch')", table.edit_refusal or "MIDI receipt undo unavailable")
        if not table.merged_build():
            last = table.raw.get("receipt")
            if not isinstance(last, dict) or type(last.get("serial")) is not int or last["serial"] != serial:
                O.retire(_RECEIPTS, key)
                raise BridgeError("This older Cubase 16 bridge no longer holds this MIDI receipt. No command was sent.")
        require_grant(table)
        if binding_key(session, project) != current:
            raise BridgeError(NOT_THIS_SESSION, outcome="not_submitted")
        with O.claim(_RECEIPTS, key, entry):
            reply = (ladder.send(wire, writes=True, checkpoint=checkpoint, allow_raise=False) if stage in (3, 4)
                     else ladder.run(wire, writes=True, checkpoint=checkpoint))
            if stage in (3, 4) and reply.get("ok") is True:
                conflict = G.undo_conflict(entry, project, reply)
                if conflict:
                    O.retire(_RECEIPTS, key, uncertain=True)
                    return O.unknown({**reply, "error": conflict},
                                     "executed_unconfirmed" if reply.get("edit_undo_executed") is True else "submission_unknown",
                                     mutation_request_id=key, restoration_verified=False)
            phase = O.receipt_outcome(_RECEIPTS, key, reply)
            if phase == "applied":
                done = {"status": "applied", "request_id": str(reply.get("id")),
                        "mutation_request_id": key, "restoration_verified": True}
                # A native Undo can restore the notes even when a normal
                # save has adjusted only the serialized Part length.
                for field in ("restored_content", "restored_exact", "restored_exact_why",
                              "part_token_changed", "history_back_at_previous_entry"):
                    if field in reply:
                        done[field] = reply[field]
                if isinstance(reply.get("shared_copy_after_undo"), dict) and entry.get("part"):
                    done["shared_copy_after_undo"] = D.shared_copy(
                        {"shared_copy":reply["shared_copy_after_undo"]}, project, entry["part"], requested=True)
                if reply.get("expression_children_verified") is False:   # told, not a failure: 15 does not compare them
                    done["expression_children_verified"] = False
                copies = G.shared_copies_after_undo(entry, reply)
                if copies:
                    done["shared_copies_after_undo"] = copies
                if reply.get("after_undo"):
                    done["after_undo"] = reply["after_undo"]
                return done
            if phase != "not_submitted":
                return O.unknown(reply, phase, mutation_request_id=key, restoration_verified=False)
            if reply.get("error") == "host_busy":
                raise busy(reply, only)
            if reply.get("error") in _BRIDGE_NOT_TOP:
                raise BridgeError(NOT_THE_TOP, request_id=reply.get("id"))
            raise BridgeError(str(reply.get("error") or reply.get("why") or NOT_EXECUTED), request_id=reply.get("id"))
