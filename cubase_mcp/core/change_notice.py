"""Passive hints from existing observations only. Never poll, block or replay a call."""
from __future__ import annotations
from collections import OrderedDict
from hashlib import blake2s

_READ = {"midi_read_notes":"notes", "midi_read_controls":"controls", "midi_read_lanes":"events"}
_KEYS = ("id", "kind", "controller", "channel", "pitch", "velocity", "project_start_tick",
         "project_end_tick", "project_tick", "start_tick", "duration_ticks", "value", "pressure", "note_number", "program_number",
         "shape", "curve", "bezier_xyw", "release_velocity", "message_hex", "muted")
_SCOPE = ("scope", "controller", "channel", "kind", "start", "end", "include_mute", "offset", "limit")


def note(out, reason, **context):
    if not isinstance(out, dict) or out.get("change_notice"):
        return out
    return dict(out, change_notice={"observation":reason, **context, "source":"unattributed",
                "coverage":"Observed data only. Mixer and plugin window changes are not tracked."})


class Observations:
    def __init__(self):
        self.seen = OrderedDict()
        self.cc = {}

    def remember(self, key, value):
        old = self.seen.get(key)
        self.seen[key] = value
        self.seen.move_to_end(key)
        if len(self.seen) > 64:
            self.seen.popitem(last=False)
        return old is not None and old != value

    @staticmethod
    def entry(value):
        if value is None:
            return None
        text = str(value).lower().removeprefix("0x").lstrip("0")
        return text or None

    def observe(self, name, args, out, wrote, committed=None):
        if not isinstance(out, dict) or out.get("result_unknown") or out.get("status") in ("incomplete","refused"):
            if wrote:
                self.seen.clear()
                self.cc.clear()
            return out
        part = out.get("part_id")
        if name == "fold_scope_history" and committed:
            project, entry = committed
            self.remember(("project_history", project), (self.entry(entry), None))
            return out
        if wrote or name in ("undo_edit", "project_create", "project_switch", "project_close", "project_open"):
            self.seen.clear()
            self.cc.clear()
            if committed and name != "undo_edit" and not out.get("recording_in_progress"):
                project, entry = committed
                self.remember(("project_history", project), (self.entry(entry), None))
            # The original pre-edit snapshot is no longer comparable. Only retain exact integer
            # values that the engine has just confirmed. Do not infer untouched event values.
            if part and out.get("status") == "applied" and name in ("midi_edit_controls", "midi_add_controls"):
                rows = out.get("added") or (out.get("value_edit") or {}).get("changed") or []
                for item in rows[:256]:
                    if isinstance(item,dict) and item.get("id") and isinstance(item.get("value"),int):
                        self.cc[(part, item["id"])] = item["value"]
            return out
        if name in ("project_history", "project_overview"):
            project = out.get("project_id") or (out.get("project") or {}).get("id")
            observed = out.get("history_observation") or {}
            if name == "project_history":
                if not all("entry" in (out.get(k) or {}) for k in ("undo_top", "redo_top")):
                    return out  # legacy availability alone is not a comparable observation
                observed = {k+"_entry": out[k+"_top"]["entry"] for k in ("undo", "redo")}
            if project and not out.get("inhibited_or_active_group") and {"undo_entry","redo_entry"} <= observed.keys():
                tops = tuple(self.entry(observed[k]) for k in ("undo_entry","redo_entry"))
                if self.remember(("project_history", project), tops):
                    # Do not re-report this change on the subsequent content read.
                    self.cc.clear()
                    self.seen = OrderedDict((k,v) for k,v in self.seen.items() if k[0]=="project_history")
                    return note(out, "Project history changed outside this session's observed writes.",
                                project_id=project)
            return out
        if name not in _READ or not part or out.get("complete") is not True or args.get("scope")=="editor_selection":
            return out
        rows = out.get(_READ[name])
        if not isinstance(rows,list):
            return out
        scope = tuple(str(args.get(k)) for k in _SCOPE)
        key = (name,part,scope)
        fingerprint = blake2s(digest_size=16)
        touched = []
        for row in rows:
            if not isinstance(row,dict):
                return out
            fingerprint.update(repr(tuple(row.get(k) for k in _KEYS)).encode("utf-8"))
            if self.cc and name=="midi_read_controls":
                value = self.cc.pop((part,row.get("id")),None)
                if value is not None and value != row.get("value"):
                    touched.append(row.get("id"))
        if self.remember(key,fingerprint.digest()) or touched:
            context = dict(part_id=part,part_name=out.get("part_name"),family=_READ[name])
            if out.get("track_id") or out.get("track_name"):
                context.update(track_id=out.get("track_id"), track_name=out.get("track_name"))
            self.seen.pop(("project_history", str(part).rsplit(".",1)[0]), None)
            if touched:
                context.update(changed_ids=touched[:16],changed_count=len(touched))
            return note(out, "MIDI content changed outside this session's observed writes.", **context)
        return out


def observe(fn, args, result, wrote, *, committed=None):
    studio = getattr(fn,"__self__",None)
    if studio is None or not hasattr(studio,"__dict__"):
        return result
    try:
        watch = vars(studio).get("_external_observations")
        if watch is None:
            watch = vars(studio)["_external_observations"] = Observations()
        return watch.observe(fn.__name__,args,result,wrote,committed)
    except (AttributeError, KeyError, TypeError, ValueError, MemoryError):
        # Hints are optional. Never turn a completed edit into a failed request.
        vars(studio).pop("_external_observations",None)
        return result
