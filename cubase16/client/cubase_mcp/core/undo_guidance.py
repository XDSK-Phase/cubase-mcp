"""Small, passive undo receipts. No host call or edit is made here."""
from __future__ import annotations

from math import isfinite
import re


def label(name, args, kwargs) -> str:
    """Labels are also ownership tokens. Never truncate the native suffix."""
    action = {"midi_add_notes": "Add notes", "midi_add_controls": "Add CC",
              "midi_edit_controls": "Edit CC", "automation_edit": "Automation",
              "midi_edit_lane_points": "Edit MIDI lane", "tracks_create": "Create tracks",
              "track_organize": "Organize tracks", "part_create": "Create MIDI Part",
              "midi_edit_notes": "Edit notes", "tracks_delete": "Remove tracks",
              "midi_add_lane_points": "Add MIDI lane"}.get(name, name.replace("_", " ").capitalize())
    target = kwargs.get("channel") or kwargs.get("track") or kwargs.get("part")
    detail = kwargs.get("parameter_key") or kwargs.get("parameter_id")
    words = [str(v) for v in (target, detail) if isinstance(v, (str, int)) and str(v)]
    if kwargs.get("send_number"):
        words.append(f"send {kwargs['send_number']}")
    if words:
        action += ": " + " / ".join(words)[:85]
    for key in ("points", "notes", "controls", "edits", "names", "events"):
        values = kwargs.get(key)
        if isinstance(values, (tuple, list)):
            action += f" ({len(values)} {key})"
            break
    else:
        if args and isinstance(args[0], (tuple, list)):
            action += f" ({len(args[0])} items)"
    # Old native guards compare the label as ASCII only. Leave non-ASCII names
    # out on that wire; the UI still has the action, parameter and quantity.
    text = "".join(c for c in action if c.isascii() and c.isprintable() and c not in ('"', chr(92))).strip(" :/")
    return "MCP " + text[:144]


def _real(value):
    return type(value) in (float, int) and isfinite(value)


def _reverse(name, out):
    if name == "mixer_edit":
        if out.get("temporary") and out.get("restore_token") not in ("no_change", None):
            return {"tool": name, "restore_token": out["restore_token"]}
        edits = {}
        for row in out.get("changed") or ():
            channel, key, was = row.get("channel_id"), row.get("field"), row.get("before")
            if not channel or row.get("linked_changes"):
                return None
            if key == "pan_normalized":
                key = "pan"
            if key in ("mute", "solo") and type(was) is bool:
                pass
            elif key == "volume_db" and _real(was) and -60 <= was <= 6:
                pass
            elif key == "pan" and _real(was) and 0 <= was <= 1:
                pass
            else:
                return None
            edits.setdefault(channel, {"channel": channel}).setdefault(key, was)
        if edits and not any(row.get("status") == "applied" for row in out.get("extended_changes") or ()):
            return {"tool": name, "edits": list(reversed(edits.values()))}
    elif name == "mixer_send_edit" and out.get("channel_id") and out.get("send_number"):
        before, after = out.get("before") or {}, out.get("observed") or {}
        fields = {}
        for key in ("enabled", "level_db"):
            if key in before and key in after and before[key] != after[key]:
                was = before[key]
                if not (type(was) is bool if key == "enabled" else _real(was)):
                    return None
                fields[key] = was
        for field, key in (("pre_fader_edit", "pre_fader"), ("pan_edit", "pan")):
            row = out.get(field) or {}
            if row.get("status") == "applied":
                was = (row.get("before") or {}).get("raw")
                if not _real(was) or not 0 <= was <= 1 or key == "pre_fader" and was not in (0, 1):
                    return None
                fields[key] = bool(was) if key == "pre_fader" else was
        if fields:
            return {"tool": name, "channel": out["channel_id"], "send_number": out["send_number"], **fields}
    elif name == "plugin_parameters_set" and out.get("plugin_id"):
        params = {}
        by_display = "changes" not in out
        for row in out.get("parameters" if by_display else "changes") or ():
            if by_display and row.get("status") not in ("exact", "nearest"):
                return None
            if row.get("shifted_in_batch") or row.get("confirmed") is False:
                return None
            if row.get("changed") is False:
                continue
            param, was = row.get("parameter_id"), row.get("before_normalized")
            if (type(param) is not int or not _real(was) or not 0 <= was <= 1 or
                    row.get("confirmed") is not True or row.get("changed") is not True):
                return None
            params.setdefault(param, {"parameter_id": param, "normalized": was})
        if params:
            return {"tool": name, "plugin_id": out["plugin_id"], "parameters": list(reversed(params.values()))}
    elif name == "plugin_slot_control" and out.get("channel_id"):
        order = out.get("restore_order")
        if (isinstance(order, dict) and order.get("action") == "restore_order"
                and order.get("channel") == out["channel_id"]
                and order.get("expected_instances") and order["expected_instances"] == out.get("after_instances")
                and order.get("original_instances") and order["original_instances"] == out.get("before_instances")):
            return {"tool": name, **order}
        for field, action, key in (("before_slot_power_on", "set_power", "power"),
                                   ("before_bypassed", "set_bypass", "bypassed")):
            if type(out.get(field)) is bool:
                return {"tool": name, "channel": out["channel_id"], "section": out.get("section", "Inserts"),
                        "slot_index": out.get("slot_index", 0), "action": action, key: out[field]}
    return None


def _step_undos(out):
    """The ways back that the calls of a batch returned themselves, the last call first: ready edits, or a named call with its
    arguments. A mere reason is none. undo_edit goes by Cubase's own history, which the batch receipt describes itself."""
    rows = []
    for step in out.get("steps") or ():
        if not isinstance(step, dict):
            continue
        for n, item in enumerate(step.get("items") or (step,)):
            result = item.get("result") if isinstance(item, dict) else None
            back = result.get("undo") if isinstance(result, dict) else None
            if isinstance(back, dict) and (back.get("edits") or back.get("not_covered") or back.get("tool") not in (None, "undo_edit") and len(back) > 1):
                rows.append({"step": step.get("step"), **({"item": n} if step.get("items") else {}), "tool": step.get("tool"), **back})
    return rows[::-1]


_TRACK_BACK309 = {("tracks_create","track_creation"), ("tracks_delete","track_removal"),
                  ("cubase_command","track_creation")}


def _split_track309(out, owners):
    """Take the exact earlier child receipt only for a single matching registered owner."""
    found = {}
    seen = set()
    ambiguous = set()
    for ids in owners.values():
        for request_id in ids or ():
            key = str(request_id)
            if key in seen:
                ambiguous.add(key)
            seen.add(key)
    for step in out.get("steps") or ():
        if not isinstance(step,dict):
            continue
        for n,item in enumerate(step.get("items") or (step,)):
            place = (step.get("step"),n)
            ids = owners.get(place) or ()
            if len(ids)!=1 or str(ids[0]) in ambiguous or not isinstance(item,dict) or item.get("status")!="ok":
                continue
            result = item.get("result")
            back = result.get("undo") if isinstance(result,dict) else None
            group = result.get("history_fold") if isinstance(result,dict) else None
            if (isinstance(back,dict) and back.get("tool")=="undo_edit"
                    and (step.get("tool"),back.get("scope")) in _TRACK_BACK309
                    and str(back.get("request_id"))==str(ids[0])
                    and not (isinstance(group,dict) and group.get("folded"))):
                found[place] = {"scope":back["scope"], **({"item":n} if step.get("items") else {})}
    return found


def _split_steps(out, scope):
    """Registered project edits that a later call of the batch cut off from the final Undo step, the last first."""
    ids = getattr(scope, "split_requests", None) or ()
    if getattr(scope, "in_take", False) or any(isinstance(s, dict) and s.get("tool") in ("undo_edit", "project_undo_redo") for s in out.get("steps") or ()):
        return []                                 # Cubase's history was moved in between: which of them is still there is not known
    owners = getattr(scope, "_step_aliases222", None) or {}
    at = {str(i): place for place, own in owners.items() for i in own or ()}
    dedicated = _split_track309(out, owners) if ids and owners else {}
    expanded = {s.get("step") for s in out.get("steps") or () if isinstance(s, dict) and s.get("items")}
    rows = []
    for request_id in ids:
        place = getattr(scope, "_registered_places447", {}).get(str(request_id)) or at.get(str(request_id))
        where = {"step": place[0]} if place else {}
        if place and place[0] in expanded:
            where["item"] = place[1]
        rows.insert(0, {**where, **_registered_hint222(request_id), **dedicated.get(place,{})})
    return rows


# Their edits stand in no project Undo step.
_OUTSIDE = frozenset(("mixer_edit", "mixer_send_edit", "plugin_parameters_set", "plugin_slot_control", "plugin_load", "plugin_remove", "sidechain_connect"))
_NOTHING_DONE = (None, "no_change", "already_empty", "not_submitted", "refused", "failed")
_DONE = ("applied", "created", "loaded", "removed", "cleared", "incomplete", "partially_applied")


def _without_row(out, scope, rows):
    """Steps that changed something, or may have, are in no project step and gave no ready way back: "2 (plugin_load)"."""
    named = {(r.get("step"), r.get("item")) for r in rows}
    project = getattr(scope, "_step_aliases222", None) or {}
    registered = getattr(scope, "entries", None) or getattr(scope, "split_requests", None)      # then the project steps are spoken of already
    found = []
    for step in out.get("steps") or ():
        if not isinstance(step, dict):
            continue
        for n, item in enumerate(step.get("items") or (step,)):
            result = item.get("result") if isinstance(item, dict) else None
            if not isinstance(result, dict) or project.get((step.get("step"), n)):
                continue
            back = result.get("undo")
            if (step.get("step"), n if step.get("items") else None) in named or isinstance(back, dict) and back.get("scope") == "midi_batch":
                continue
            if item.get("status") == "ok":
                wrote = result.get("status") not in _NOTHING_DONE if step.get("tool") in _OUTSIDE else not registered and result.get("status") in _DONE
            else:           # a step that failed: only when its own receipt says that something was sent
                wrote = (result.get("outcome") in ("partially_applied", "unknown", "applied_pending")
                         or any(result.get(k) for k in ("written", "submitted", "executed", "result_unknown")))
            if wrote:
                found.append(f"{step.get('step')} ({step['tool']})")
    return list(dict.fromkeys(found))


# host16_stack_filters._unlisted, which runs before batch_steps
_UNLISTED = re.compile(r" ?Not in this list: ((?:, )?step \d+ \([^()]*\))+\. What such a step changed has its own receipt\.")


def _still_unlisted(note, listed):
    """That sentence without the steps that undo.steps names now; it goes when none is left."""
    def rest(found):
        names = [n for n in re.findall(r"step \d+ \([^()]*\)", found[0]) if int(n.split()[1]) not in listed]
        return f" Not in this list: {', '.join(names)}. What such a step changed has its own receipt." if names else ""
    return _UNLISTED.sub(rest, note).strip() if isinstance(note, str) else note


def _not_named_yet(steps, note):
    """Avoid naming a missing step twice in a single receipt."""
    if not isinstance(note, str):
        return steps
    listed = {label for segment in _UNLISTED.finditer(note)
              for label in re.findall(r"step \d+ \([^()]*\)", segment[0])}
    return [step for step in steps if f"step {step}" not in listed]


def _synth_return311(out):
    """Point at existing job receipts, never add a snapshot to native Undo steps."""
    def unsettled(data):
        return any(data.get(k) for k in ("busy", "result_unknown", "receipt_pending", "pending_batch",
                                          "error", "applied_pending", "plan_result_unknown", "unresolved_request_id"))
    if out.get("status") != "completed" or unsettled(out):
        return out
    for step in out.get("steps") or ():
        if not isinstance(step, dict) or step.get("tool") != "synth_patch" or unsettled(step):
            continue
        for item in step.get("items") or (step,):
            if not isinstance(item, dict) or item.get("status") != "ok" or unsettled(item):
                continue
            result = item.get("result")
            if not isinstance(result, dict) or result.get("status") != "ok" or unsettled(result):
                continue
            for row in result.get("results") or ():
                if not isinstance(row, dict) or row.get("status") != "applied" or unsettled(row):
                    continue
                if isinstance(row.get("native"), dict) and unsettled(row["native"]):
                    continue
                back = row.get("restore_previous")
                if (not isinstance(back, dict) or back.get("tool") != "synth_patch" or back.get("native_undo") is not False
                        or back.get("separate_edit") is not True or not isinstance(back.get("args"), dict)):
                    continue
                job = back["args"].get("jobs")
                if not (isinstance(job, dict) and job.get("action") == "restore"
                        and job.get("source") and job.get("track") and job.get("plugin_id") and job.get("revision")):
                    continue
                note = ("For the instrument sound, use restore_previous.tool with restore_previous.args "
                        "in the matching synth_patch result. This separate edit can replace later changes.")
                if note in str(out.get("undo_note")):
                    return out
                out = {**out, "undo_note": " ".join(filter(None, (out.get("undo_note"), note)))}
                if out.get("undo") == {"reason": "no_verified_inverse"}:
                    out["undo"] = {"reason": "snapshot_return_available"}
                return out
    return out


def batch_steps(out, scope):
    """The last word on a batch: undo.steps names every way back that is not the final project step. Also when the batch stopped midway."""
    if not isinstance(out, dict) or not out.get("steps"):
        return out
    undo = out.get("undo")
    if undo is not None and not isinstance(undo, dict):
        return out
    out = _synth_return311(out)
    undo = {k: v for k, v in (undo or {}).items() if k != "reason"}
    there = [*(undo.get("steps") or ()), *((out.get("layer_filters_undo") or {}).get("steps") or ())]
    bare = lambda row: {k: v for k, v in row.items() if k not in ("step", "item")}
    known = [bare(row) for row in there]
    own = [row for row in _step_undos(out) if bare(row) not in known]
    cut = [row for row in _split_steps(out, scope) if bare(row) not in known]
    if not own and not cut:
        lost = [s.get("step") for s in out["steps"] if isinstance(s, dict) for r in (s.get("items") or (s,))
                if isinstance(r, dict) and isinstance(r.get("result"), dict) and r["result"].get("reconnect")]
        if lost and "steps" not in undo:
            return {**out, "undo_note": " ".join(filter(None, (out.get("undo_note"), f"The connections of the modulator that step {lost[-1]} removed or replaced are in that step's reconnect.")))}
        if (undo.get("tool") or there) and (bare_steps := _not_named_yet(_without_row(out, scope, there), out.get("undo_note"))):      # it would look like the way back of the whole batch
            words = f"Not in undo.steps, no ready way back: step {', '.join(bare_steps)}, see the result there." if there else f"undo does not take back step {', '.join(bare_steps)}: see the result there."
            return out if words in str(out.get("undo_note")) else {**out, "undo_note": " ".join(filter(None, (out.get("undo_note"), words)))}
        return out
    rows = [*(undo.get("steps") or ()), *own, *cut]
    rows = [r for _, r in sorted(enumerate(rows), key=lambda x: (-x[1]["step"] if type(x[1].get("step")) is int else 1, x[0]))]
    earlier = _still_unlisted(out.get("undo_note"), {r.get("step") for r in rows})
    note = ("undo.steps lists options newest first. Call the named tool with its input fields only. Exclude tool, step, item and not_covered. For undo_edit pass only scope and request_id."
            + (" undo_edit works only while its step is the latest in the project history." if cut else "")
            + (" The other undo beside it is the final project step." if undo.get("tool") else
               " The project edits of this batch are not named: read project_history for them." if getattr(scope, "entries", None) else "")
            + (f" Not in undo.steps, no ready way back: step {', '.join(gone)}, see the result there." if (gone := _not_named_yet(_without_row(out, scope, rows), earlier)) else ""))
    return {**out, "undo": {**undo, "steps": rows}, "undo_note": " ".join(filter(None, (earlier, note)))}


def _registered_hint222(request_id):
    return {"tool": "undo_edit", "scope": "midi_batch", "request_id": str(request_id)}


def _batch_fold222(out, scope, index, turn):
    """Explain a confirmed joint native edit. This is post-processing only, never submission."""
    group = out.get("history_fold")
    if not (isinstance(group, dict) and group.get("ok") is True and group.get("folded") is True
            and scope.fold_owners and out.get("steps")):
        return out
    key = group.get("resulting_entry")
    if not key or scope.entries != [key]:
        return out
    ids = scope.entry_txns.get(key) or ()
    covered = set(ids)
    # _scoped_batch may have converted an initially successful report to
    # incomplete after describe() ran. Invalidate only our own earlier hint.
    hint = out.get("undo")
    if (out.get("status") == "incomplete" and isinstance(hint, dict)
            and hint.get("tool") == "undo_edit" and hint.get("scope") == "midi_batch"
            and hint.get("request_id") in covered):
        out = dict(out)
        out.pop("undo")
        out.pop("undo_note", None)
    aliases = getattr(scope, "_step_aliases222", {})
    labels, seen = [], set()

    # Even if later evidence prevents naming an inverse, a Stack that did join a
    # native fold can no longer be undone on its own. Respect fields projections.
    for step in out["steps"]:
        i = step["step"]
        for j, item in enumerate(step.get("items") or (step,)):
            result = item.get("result")
            if item.get("status") != "ok" or not isinstance(result, dict):
                continue
            owned = covered.intersection(aliases.get((i, j), ()))
            if not owned:
                continue
            if step.get("tool") == "track_organize" and str(result.get("undo_note", "")).startswith("One Cubase undo step"):
                item["result"] = dict(result, undo_note="This edit shares the batch's native step. It has no separate Undo.")
            if owned - seen:
                labels.append(f"{i}[{j}]" if "items" in step else str(i))
                seen.update(owned)

    if (out.get("status") != "incomplete" or not out.get("error") or not out.get("failed_steps")
            or "undo" in out or not ids or index is None or turn.busy or turn.takeover
            or turn.unknown or turn.receipt_pending or turn.review_write
            or any(out.get(k) for k in ("nothing_ran", "busy", "recording_in_progress", "pending_batch",
                                        "result_unknown", "plan_result_unknown", "receipt_pending",
                                        "applied_pending", "deferred_steps", "history_warning"))
            or scope.in_take or scope.unfoldable or not scope.separate_steps_known or scope.separate_steps
            or scope.saved_between_edits or scope.redo_steps_left_by_rollback
            or type(group.get("undo_steps")) is not int or group["undo_steps"] != 1 or out.get("undo_steps") != 1):
        return out

    # This is the batch engine's own map, not tool text. A skipped call is
    # unsent. An exception or unresolved writer goes to inspect and blocks a hint.
    follow = out.get("continuation") or {}
    if (follow.get("automatic_replay") is not False or follow.get("inspect") != []
            or not follow.get("completed") or not follow.get("not_sent")):
        return out
    from .aci_errors import receipt
    failed = []
    for step in out["steps"]:
        for item in step.get("items") or (step,):
            if item.get("status") in ("ok", "skipped"):
                continue
            r = item.get("result")
            if (item.get("status") != "failed" or not isinstance(r, dict)
                    or any(r.get(k) not in (None, "not_submitted") for k in (
                        "outcome", "request_outcome", "failed_outcome", "failed_batch_outcome", "stage_outcome"))
                    or not (r.get("outcome") == "not_submitted" or r.get("status") == "not_submitted")
                    or any(r.get(k) for k in ("written", "submitted", "write_attempted", "executed", "applied",
                                              "pending_batch", "pending_receipt", "result_unknown", "plan_result_unknown"))
                    or r.get("status") in ("applied", "partial", "unknown", "pending", "timeout")
                    or r.get("applied_pending") or str(r.get("request_id", "")) in covered):
                return out
            risk = receipt(r)
            if risk.hold or risk.partial:
                return out
            if step["step"] not in failed:
                failed.append(step["step"])
    if failed != out["failed_steps"]:
        return out

    owner = scope.fold_owners.get(key)
    n = group.get("entries_listed")
    if not (type(n) is int and n >= 2 and n == group.get("entries") and len(covered) >= n
            and owner and owner.isascii() and owner.isdecimal() and 0 < int(owner) < 2**64
            and owner not in covered):
        return out
    project = index.local_fold_project(ids, key, owner, n)
    if not project or follow.get("project_id") not in (None, project):
        return out

    # The last registered mutation aliases this fold exactly as in a successful
    # batch. undo_edit still rechecks the current project, owner and history head.
    what = ("completed steps " + ", ".join(labels) if seen == covered
            else "the completed edits registered in history_fold")
    return {**out, "undo": _registered_hint222(ids[-1]), "automatic_retry_allowed": False, "retryable": False,
            "undo_note": f"One Cubase Undo takes back {what} together if this group is still current. "
                         "Only the folded project edits are covered. Do not replay completed calls."}


def describe(name, out, scope, writes=False):
    """Keep the existing flattened undo shape. Only name a registered step, never current Edit|Undo."""
    if not isinstance(out, dict) or "undo" in out or not writes or name in ("undo_edit", "fold_scope_history"):
        return out
    if any(out.get(key) for key in ("result_unknown", "receipt_pending", "error", "applied_pending",
                                    "plan_result_unknown", "pending_batch")):
        return out
    if name == "plugin_load" and out.get("status") == "applied":
        back = out.get("restore_previous")
        if (isinstance(back, dict) and back.get("tool") == "instrument_preset_load"
                and back.get("separate_edit") is True and isinstance(back.get("args"), dict)
                and back["args"].get("action") == "restore_snapshot" and back["args"].get("track")
                and back["args"].get("preset_path")):
            return {**out, "undo": {"reason": "snapshot_return_available"},
                    "undo_note": "Use restore_previous.tool with restore_previous.args for the captured state. "
                                 "This is a separate edit. External files are not included."}
    if name == "instrument_preset_load" and out.get("route") == "instrument_snapshot_return":
        # A final project step can refer only to replayed automation. Undoing just that
        # step would leave the new instrument installed without its automation.
        return {**out, "undo": {"reason": "separate_snapshot_edit"},
                "undo_note": "The snapshot return is a separate edit. No single native step reverses it."}
    if name in ("plugin_load", "plugin_remove"):
        # Surface an existing *conditional* action, never an unqualified Undo.
        ctx = out.get("mixer_history_context")
        if isinstance(ctx, dict):
            recipe = ctx.get("guarded_undo")
            args = recipe.get("args") if isinstance(recipe, dict) else None
            rid = str(out.get("request_id", ""))
            if ((name, out.get("status"), ctx.get("action")) in (
                    ("plugin_load", "applied", "replace"), ("plugin_remove", "cleared", "remove"))
                    and rid.isdecimal() and int(rid) > 0 and str(ctx.get("request_id")) == rid
                    and isinstance(args, dict) and recipe.get("tool") == "undo_edit"
                    and recipe.get("requires_current_native_step") is True
                    and str(args.get("request_id")) == rid and args.get("scope") == "mixer_undo"):
                return {**out, "undo": {"tool": "undo_edit", "scope": "mixer_undo", "request_id": rid},
                        "undo_note": "Conditional on the same slot and current MixConsole step. No parameter backup."}
    if out.get("status") not in ("applied", "created", "completed", "saved", "saved_copy", "loaded", "removed"):
        return out
    if name == "tracks_create" and out.get("request_id") and out.get("can_undo") is True:
        return {**out, "undo": {"tool": "undo_edit", "scope": "track_creation", "request_id": str(out["request_id"])}}
    if name in ("plugin_slot_control", "plugin_parameters_set", "mixer_edit", "mixer_send_edit"):
        inverse = _reverse(name, out)
        if inverse:
            return {**out, "undo": inverse,
                    "undo_note": "Writes back the captured settings as a separate edit. "
                                 "Later changes to these settings can be overwritten."}
    if scope is None:
        return out  # the outer batch attaches the native undo, once
    if scope.entries:
        ids = scope.entry_txns.get(scope.entries[-1]) or ()
        if ids:
            hint = _registered_hint222(ids[-1])
            # Preserve a dedicated, more informative receipt for one native track step,
            # even when surrounded by reads. Only a real fold has a different owner.
            group = out.get("history_fold")
            if len(ids)==1 and not (isinstance(group,dict) and group.get("folded")):
                for step in reversed(out.get("steps") or ()):
                    if not isinstance(step,dict) or step.get("status")!="ok":
                        continue
                    item = step.get("result")
                    specific = item.get("undo") if isinstance(item,dict) else None
                    if (isinstance(specific,dict) and specific.get("tool")=="undo_edit" and
                        (step.get("tool"),specific.get("scope")) in _TRACK_BACK309 and str(specific.get("request_id"))==str(ids[-1])):
                        hint = {"tool":"undo_edit","scope":specific["scope"],"request_id":str(ids[-1])}
                        break
            change = {"undo": hint}
            steps = len(scope.entries) + scope.separate_steps if scope.separate_steps_known else None
            if "undo_steps" not in out:
                change["undo_steps"] = steps
            notes = []
            if steps != 1 or scope.unfoldable or scope.in_take:
                notes.append("Targets the final registered project step only.")
            if out.get("lane_auto_created") or out.get("lane_created"):
                notes.append("Lane creation was separate.")
            if (out.get("automation_read_write") or {}).get("read_enabled_by_this_call"):
                notes.append("Read was switched on separately.")
            if notes:
                change["undo_note"] = " ".join(notes)
            return {**out, **change}
    if scope and scope.in_take:
        return {**out, "undo": {"reason": "recording_take"}}
    if name == "automation_edit" and (pair := getattr(scope, "before_auto_read", None)):
        rw = out.get("automation_read_write") or {}
        last = (out.get("batches") or [None])[-1]
        ids = {str(out.get("request_id")), str(out.get("retain_request_id"))}
        if (isinstance(last, dict) and last.get("insert_request_id") is not None
                and str(last["insert_request_id"]) == str(last.get("retain_request_id"))):
            ids.add(str(last["insert_request_id"]))
        if (rw.get("read_enabled_by_this_call") is True and str(rw.get("read_enable_request_id")) == pair[1]
                and pair[0] in ids):
            # This is a conditional, by-ID native undo. It checks the actual
            # current project/history at use and never falls back to Undo.
            return {**out, "undo": {"tool": "undo_edit", "scope": "midi_batch", "request_id": pair[0]},
                    "undo_note": "Targets the final registered automation step. Read was switched on separately."
                    + (" Lane creation was separate." if out.get("lane_auto_created") or out.get("lane_created") else "")}
    # A skipped registration does not disable Cubase's own History.
    # This is guidance only. Never infer ownership from the timeline or
    # manufacture a by-ID inverse from a successful write receipt.
    fold = out.get("history_fold")
    if (isinstance(fold, dict) and fold.get("skipped") and not out.get("undo_note")
            and (name == "audio_event_edit" or (name == "cubase_batch" and any(
                isinstance(step, dict) and step.get("tool") == "audio_event_edit"
                and isinstance(step.get("result"), dict) and step["result"].get("status") == "applied"
                for step in out.get("steps") or ())))):
        return {**out, "undo": {"reason": "no_verified_inverse"},
                "undo_note": "No confirmed undo by request ID. Cubase History may still contain the audio edit. "
                             "Read project_history before choosing a step. The latest edit may belong to someone else."}
    return {**out, "undo": {"reason": "no_verified_inverse"}}
