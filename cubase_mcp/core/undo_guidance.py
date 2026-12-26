"""Small, passive undo receipts. No host call or edit is made here."""
from __future__ import annotations

from math import isfinite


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
            change = {"undo": {"tool": "undo_edit", "scope": "midi_batch", "request_id": str(ids[-1])}}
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
    return {**out, "undo": {"reason": "no_verified_inverse"}}
