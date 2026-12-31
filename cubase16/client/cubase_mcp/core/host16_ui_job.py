"""Tie a deferred UI command to the one job this client queued, including any answer.
The currently displayed modal alone does not establish which request opened it.
"""
from __future__ import annotations

from .mailbox import BridgeError


def _number(value):
    if type(value) is int:
        return value if value > 0 else 0
    if type(value) is str and value.isascii() and value.isdigit() and len(value) <= 20:
        return int(value)
    return 0


def root_for(before):
    project = (before or {}).get("project_id")
    fields = project.split(".") if isinstance(project, str) else []
    if len(fields) == 3 and all(_number(tok) for tok in fields[:2]):
        raw = fields[2].lower().removeprefix("0x")
        if 0 < len(raw) <= 16 and all(c in "0123456789abcdef" for c in raw) and int(raw, 16):
            return raw.lstrip("0")
    return None


def _scope(record):
    root, epoch = record.get("project_root"), record.get("scope_epoch")
    if ("project_root" in record and (root is None or isinstance(root, str)
            and root_for({"project_id": "1.1." + root}) == root)
            and type(epoch) is int and epoch >= 0):
        return (root, epoch)
    return None


def owner(queued, category, command, *, scoped=False, expected=None):
    # Don't pass request IDs through floating point; real IDs are wider than 53 bits.
    identity = ()
    if scoped or "scope_epoch" in queued or "project_root" in queued:
        identity = _scope(queued)
        if not identity or expected is not None and identity[0] != expected:
            return None
    return (_number(queued.get("id")), category, command, *identity) if (
        queued.get("ok") is True and queued.get("queued") is True
        and queued.get("category") == category and queued.get("command") == command
        and _number(queued.get("id"))) else None


def issue(key, state):
    if (not key or not isinstance(state, dict) or
            (_number(state.get("request")), state.get("category"), state.get("command")) != key[:3]
            or len(key) > 3 and _scope(state) != key[3:]):
        return "The UI job changed or its owner was unavailable."
    if state.get("state") not in ("queued", "running", "returned") or state.get("error"):
        return str(state.get("error") or "Cubase did not accept the UI job.")
    if len(key) > 3 and state.get("state") in ("running", "returned") and state.get("dispatch_attempted") is not True:
        return "The command has not been dispatched on its project."
    if state.get("state") == "returned" and (type(state.get("result")) is not int or state["result"] != 0):
        return "The command did not return success in Cubase."
    return None


def failure(key, state, reason, *, answered=None):
    # A queue receipt proves submission only. Even a busy or replaced UI job
    # does not make a previous queue request safe to repeat.
    out = dict(status="incomplete", outcome="unknown", effect_verified=False, result_unknown=True,
               automatic_retry_allowed=False, do_not_replay=True, error=reason, deferred_command=state)
    if key:
        out.update(request_id=str(key[0]), category=key[1], command=key[2])
        if (len(key) > 3 and isinstance(state, dict) and state.get("state") == "refused"
                and state.get("outcome") == "not_submitted" and state.get("dispatch_attempted") is False
                and (_number(state.get("request")), state.get("category"), state.get("command")) == key[:3]
                and _scope(state) == key[3:] and not answered):
            out.update(status="refused", outcome="not_submitted", result_unknown=False, dispatch_attempted=False)
    elif isinstance(state, dict) and _number(state.get("id")):
        out["request_id"] = str(_number(state["id"]))
    if answered:
        out["dialogs_answered"] = answered
    return out


def observe(lane):
    try:
        reply = lane.call("ui_status")
    except (BridgeError, OSError, TimeoutError) as exc:
        return {"observation_error": str(exc)}
    return reply.get("deferred_command") or {} if isinstance(reply, dict) and reply.get("ok") is True else {}


def add(lane, key, state, row, declared):
    """Allow native confirmation only on the exact job's new, attributable Add Track modal."""
    if (issue(key, state) or state["state"] != "running" or key[1] != "AddTrack"
            or row.get("rule") != "add_track" or declared not in (None, "add")
            or not row.get("handle") or row["handle"] != state.get("add_track_dialog")):
        return None
    handle = row["handle"]
    if not isinstance(handle, str) or len(handle) > 16 or any(c not in "0123456789abcdefABCDEF" for c in handle):
        return None
    try:
        reply = lane.call(f"ui_input:{handle}:command_add:{key[0]}:key:13:0:enable=1")
    except (BridgeError, OSError, TimeoutError) as exc:
        return {"status": "unknown", "dialog": handle, "error": str(exc)}
    if (reply.get("ok") is not True or reply.get("posted") is not True
            or _number(reply.get("command_request")) != key[0]):
        return dict(status="unknown", dialog=handle,
                    error=reply.get("error") or "The scoped Add Track key was not confirmed.")
    return dict(status="posted", dialog=handle, request_id=str(key[0]), pressed="add")


def track_state(overview):
    tracks = overview.get("tracks") or []
    project = overview.get("project")
    nested = project.get("id") if isinstance(project, dict) else None
    pid = overview.get("project_id")
    if pid and nested and pid != nested:
        pid = None
    else:
        pid = pid or nested
    return {"project_id": pid,
            "tracks": sorted((t.get("name") or "", t.get("kind") or "") for t in tracks),
            "identities": sorted((t.get("track_id") or t.get("id") or "", t.get("kind") or "") for t in tracks)}


def _added_tracks(command, before, after):
    """Report only new IDs of the requested type, never a track selected by its name."""
    if not before.get("project_id") or before.get("project_id") != after.get("project_id"):
        return []
    left, right = before.get("identities", ()), after.get("identities", ())
    if any(not item[0] for item in (*left, *right)):
        return []
    previous = {k for k, _ in left}
    if len(previous) != len(left) or len({k for k, _ in right}) != len(right):
        return []
    expected = {"VCA Fader": "vca", "Signature": "signature", "Ruler": "ruler",
                "Arranger": "arranger", "Chord": "chord", "Marker": "marker",
                "Tempo": "tempo", "Sampler": "sampler", "Drum": "drum"}.get(command)
    if not expected:
        return []
    forms = {expected, "native_" + expected + "_track", "native_" + expected + "_track_event"}
    return [(ref, expected) for ref, kind in right if ref not in previous and str(kind).casefold() in forms]


def add_track_details(result, tracks):
    if result.get("category") != "AddTrack" or result.get("effect_verified") is not True:
        return
    added = dict(_added_tracks(result.get("command"), result.get("before") or {}, result.get("after") or {}))
    if added:
        result["tracks"] = [{"track_id": ref, "name": row.get("name"), "kind": added[ref]} for row in tracks
                            if (ref := row.get("track_id") or row.get("id")) in added]
        result["tracks_source"] = "new_matching_ids_in_same_project_snapshots"


def observed(category, command, before, after, changed):
    if before is None or after is None:
        return None
    if category == "Transport":
        if before.get("project_id") != after.get("project_id") or not before.get("project_id"):
            return None
        if command == "Record":
            old, new = before.get("recording"), after.get("recording")
            return old != new if type(old) is bool and type(new) is bool else None
        if command in ("Start", "Stop"):
            old, new = before.get("playing"), after.get("playing")
            if type(old) is not bool or type(new) is not bool:
                return None
            if command == "Stop" and after.get("recording") is not False:
                return None
            if command == "Stop" and before.get("recording") is True and new is False:
                return True
            return old != new and new is (command == "Start")
        if command == "Metronome On":
            old, new = before.get("metronome_enabled"), after.get("metronome_enabled")
            return old != new if type(old) is bool and type(new) is bool else None
        if command in ("To Left Locator", "To Right Locator", "Return to Zero"):
            loc = {"To Left Locator": "left_seconds", "To Right Locator": "right_seconds"}.get(command)
            goal = (before.get("locators_and_punch") or {}).get(loc) if loc else 0.0
            if (loc and (after.get("locators_and_punch") or {}).get(loc) != goal
                    or before.get("playing") is not False or after.get("playing") is not False):
                return None
            old, new = before.get("position_seconds"), after.get("position_seconds")
            if all(type(val) in (int, float) for val in (old, new, goal)):
                return abs(new - goal) <= 1e-6 and abs(old - goal) > 1e-6
        return None
    if not changed or category != "AddTrack":
        return changed
    return True if _added_tracks(command, before, after) else None


def pending(waiting, window, category, command, current):
    key = waiting.get("job16")
    # An explicit standalone answer still uses the original single matching dialog route.
    if not key:
        return None
    if ((window is not None and window != waiting.get("dialog"))
            or (category is not None and category != key[1]) or (command is not None and command != key[2])):
        return failure(key, current, "That answer does not name the pending command window.")
    reason = issue(key, current)
    if not reason and key[1] == "AddTrack" and current.get("add_track_dialog") not in (None, waiting.get("dialog")):
        return failure(key, current, "Cubase identified a different Add Track dialog. No answer was sent.")
    if reason or current.get("state") != "running":
        return failure(key, current, reason or "The command is no longer running.")
    return None
