"""Cubase 15 has two independent undo histories.

Query the active MixConsole's history directly. Never call a command-state probe,
which can execute a mixer undo even when invoked as a question.
"""
from __future__ import annotations

import re

from .mailbox import BridgeError
from .prewrite_refusals import PreWriteRefusal

OP = "step_mixconsole_history"
PAIR = {"undo mixconsole step": "undo", "redo mixconsole step": "redo"}


def inspect(session, project):
    if not project.supports(OP):
        return {"available": False, "undo_available": None, "redo_available": None,
                "note": "This bridge has no safe MixConsole command-state reader."}
    reply = session.call(f"inspect_mixconsole_history:{project.wire}", defer=False)
    item = reply.get("mixconsole_history")
    if (reply.get("ok") is not True or reply.get("read_only") is not True or
            not isinstance(item, dict) or not item.get("read")):
        return {"available": False, "undo_available": None, "redo_available": None,
                "note": reply.get("error") or "No MixConsole history observation."}
    return dict(item, available=item.get("undo_available") is not None)


def _hex(value, size=16, empty=False):
    return (isinstance(value, str) and re.fullmatch(r"[0-9a-fA-F]{1,%d}" % size, value)
            and (empty or int(value, 16)))


def _positive_id(value):
    return (type(value) in (int, str) and re.fullmatch("[1-9][0-9]{0,19}", str(value)) and
            int(value) < 2 ** 64)


def _cid(value):
    return isinstance(value, str) and len(value) == 32 and bool(_hex(value, 32))


def _candidate(r, project, rid):
    """Validate the archived SetFx facts, not the old unguarded mixer_step command."""
    if (not isinstance(r, dict) or type(r.get("id")) is not int or r["id"] != int(rid)
            or r.get("protocol") != 1 or (r.get("pid"), r.get("thread")) != (project.pid, project.thread)
            or r.get("ok") is not True or r.get("submitted") is not True or r.get("effect_verified") is not True
            or r.get("result_unknown") is not False or r.get("host_fault")):
        return None
    s = r.get("mixer_candidate")
    if (not isinstance(s, dict) or type(s.get("version")) is not int or s["version"] not in (1, 2)
            or s.get("pid") != project.pid
            or s.get("root") != project.root or s.get("request_id") != str(rid)
            or not _hex(s.get("entry")) or not _hex(s.get("history"))
            or not re.fullmatch("[1-9a-fA-F][0-9a-fA-F]{0,15}-[1-9][0-9]{0,9}", str(s.get("track_id")))
            or not _cid(s.get("expect_cid"))):
        return None
    kind = s.get("kind")
    if s["version"] == 2:
        # A Synth belongs to a particular instrument track. It is never Insert 0.
        if (kind != "replace" or s.get("section") != "Synth" or s.get("slot") is not None
                or not _hex(s.get("track_ref")) or "prior_stamp" not in s):
            return None
        target = f"track_id={s['track_id']}:section=Synth:track_ref={s['track_ref']}"
    elif (s.get("section", "Inserts") != "Inserts" or "track_ref" in s
          or type(s.get("slot")) is not int or not 0 <= s["slot"] < 16):
        return None
    else:
        target = f"track_id={s['track_id']}:section=Inserts:slot={s['slot']}"
    if kind == "replace" and r.get("retain_operation") != f"retain_scoped_plugin_load:{project.wire}:{target}:receipt={rid}":
        return None
    old = r.get("replaced" if kind == "replace" else "before")
    new = r.get("after")
    if (not isinstance(old, dict) or not isinstance(new, dict) or old.get("empty") is not False
            or old.get("class_id") != s["expect_cid"] or not _hex(old.get("instance"))
            or new.get("instance") != s.get("instance")):
        return None
    if kind == "replace":
        if (new.get("empty") is not False or not _hex(s.get("instance"))
                or not _cid(s.get("held_cid")) or s["held_cid"].upper() == s["expect_cid"].upper()
                or s["held_cid"] != new.get("class_id") or r.get("receipt_id") != r["id"]):
            return None
    elif kind == "clear":
        if (r.get("operation") != "clear_scoped_plugin_slot" or r.get("section") != "Inserts"
                or r.get("already_empty") is not False or r.get("removed_class_id") != s["expect_cid"]
                or new.get("empty") is not True or s.get("instance") != "0"
                or new.get("device") != "0" or s.get("held_cid") != ""):
            return None
    else:
        return None
    prior, dispatch = r.get("mixer_prior"), r.get("mixer_after_dispatch")
    if (not isinstance(prior, dict) or not isinstance(dispatch, dict)
            or prior.get("known") is not True or dispatch.get("known") is not True
            or prior.get("pending") is not False or prior.get("tracked") != "0" or prior.get("timed") != "0"
            or prior.get("history") != s["history"] or dispatch.get("history") != s["history"]
            or not _hex(prior.get("cursor")) or dispatch.get("cursor") != prior["cursor"]):
        return None
    rows = dispatch.get("actions")
    if (not isinstance(rows, list) or len(rows) != 2 or not all(isinstance(a, dict) for a in rows)
            or rows[0].get("action") != s["entry"] or rows[0].get("count") not in (0, 1)
            or rows[1].get("action") != "0"):
        return None
    return s


def _sealed(s, raw, guard):
    """Joint14 insertion guards have no commit metadata. New guards must agree with both frames."""
    if "prior_stamp" not in s and "sealed_at" not in guard:
        return s["version"] == 1
    source, initial = guard.get("source"), raw.get("mixer_candidate_source")
    stamps = (s.get("prior_stamp"), guard.get("stamp"), guard.get("prior_stamp"))
    return (guard.get("sealed_at") in ("next_poll", "retain", "early_check")
            and all(type(n) is int and 0 <= n <= 0xffffffff for n in stamps) and stamps[0] == stamps[2]
            and guard.get("prior") == raw["mixer_prior"]["cursor"]
            and _hex(guard.get("cursor")) and guard["cursor"] != guard["prior"]
            and isinstance(source, dict) and isinstance(initial, dict)
            and source.get("count") == 1 and source.get("single") is True and source.get("aligned") is True
            and source.get("head") == initial.get("head")
            and all(_hex(source.get(k)) for k in ("head", "link", "source", "active", "item"))
            and all(initial.get(k) in ("0", source[k]) for k in ("link", "source", "active", "item")))


def _history_advice(item):
    if not isinstance(item, dict) or item.get("read") is not True:
        item = {}
    available = item.get("undo_available")
    out = {"manual_undo_available": available if type(available) is bool else None}
    if item:
        out["mixconsole_history_before"] = item
    if available is True:
        out["manual_undo_hint"] = ("The current MixConsole top may belong to another edit. "
                                   "Only if you want that step, use undo_edit(scope='mixer_undo') without an ID.")
    elif item.get("pending") is True:
        out["manual_undo_hint"] = "Cubase still has pending mixer changes. Check project_history().mixconsole_history."
    return out


def _current_advice(session, project):
    try:
        return _history_advice(inspect(session, project))
    except (BridgeError, OSError):
        return _history_advice(None)


def _prepare(session, project, mailbox, rid):
    """A fresh, standalone native read supplies one token. Never downgrade a failed guard."""
    text = str(rid)
    def failure(why, item=None):
        return {**refused(why), "original_request_id": text, **_history_advice(item)}
    if not _positive_id(rid):
        return failure("Supply the original SetFx request_id. No mixer step was sent.")
    if getattr(mailbox, "expected_project_id", None) not in (None, project.id):
        return failure("The active project changed. No mixer step was sent.")
    try:
        read = session.call(f"inspect_mixconsole_history:{project.wire}:guard_request={text}", defer=False)
        if (read.get("pid"), read.get("thread")) != (project.pid, project.thread):
            return failure("The host changed before the MixConsole check.")
        if read.get("ok") is not True or read.get("read_only") is not True:
            item = None if read.get("host_fault") else inspect(session, project)
            return failure("No conditional MixConsole verification on this bridge or project. "
                           "Check project_history().mixconsole_history.", item)
        item, g = read.get("mixconsole_history"), read.get("insert_guard")
        if (not isinstance(g, dict) or g.get("eligible") is not True or g.get("request_id") != text
                or not _positive_id(g.get("token"))):
            issue = g.get("issue") if isinstance(g, dict) else None
            out = failure(issue or "No current guard for this request.", item)
            if isinstance(g, dict) and isinstance(g.get("source"), dict):
                out["guard_observation"] = {k: g["source"].get(k) for k in ("count", "single", "aligned")}
            return out
        # The standalone SetFx wires are archived even when no MIDI-style journal record exists.
        raw = session.archived_result(int(text))
    except (BridgeError, OSError) as exc:
        return failure(str(exc))
    s = _candidate(raw, project, rid)
    if not s:
        return failure("No matching verified SetFx replacement/removal in this project's native archive.", item)
    if (not isinstance(item, dict) or item.get("read") is not True or item.get("counts_complete") is not True
            or item.get("pending") is not False or item.get("history_busy") is not False
            or item.get("undo_available") is not True or item.get("history") != s["history"]
            or item.get("top_entry") != s["entry"] or item.get("raw_top_entry") != s["entry"]
            or item.get("redo_count") != 0):
        return failure("The current MixConsole top cannot be attributed to this SetFx.", item)
    if not _sealed(s, raw, g):
        return failure("The committed MixConsole entry no longer matches this SetFx.", item)
    target = f"track_ref={s['track_ref']}" if s["version"] == 2 else f"slot={s['slot']}"
    held = f":held_cid={s['held_cid']}" if s["kind"] == "replace" else ""
    wire = (f":match_mixer={s['history']}-{s['entry']}-{s['instance']}:guard_request={text}-{g['token']}{held}"
            f":track_id={s['track_id']}:{target}:expect_cid={s['expect_cid']}")
    return wire, dict(s, sealed_at=g.get("sealed_at"))


def _restored(reply, original, candidate):
    verify = reply.get("slot_verify")
    if (reply.get("guarded_request_id") != str(original) or not isinstance(verify, dict)
            or verify.get("read") is not True or verify.get("verified") is not True):
        return False
    before, after = verify.get("before"), verify.get("after")
    return (isinstance(before, dict) and isinstance(after, dict) and after.get("empty") is False
            and after.get("class_id") == candidate["expect_cid"] and before.get("instance") == candidate["instance"]
            and (before.get("empty") is True if candidate["kind"] == "clear"
                 else before.get("empty") is False and before.get("class_id") == candidate["held_cid"]))


def refused(why):
    return dict(status="refused", error=why, outcome="not_submitted", executed=False,
                automatic_retry_allowed=False)


def step(session, project, mailbox, action, request_id=None, checkpoint=None):
    if action not in ("undo", "redo") or not project.supports(OP):
        return refused("This bridge cannot safely run one MixConsole step. Use the MixConsole History panel.")
    guard = ""
    if request_id is not None:
        if action != "undo":
            return refused("Mixer redo acts on the current redo step and takes no request_id.")
        prepared = _prepare(session, project, mailbox, request_id)
        if isinstance(prepared, dict):
            return prepared
        guard, candidate = prepared
    wire = f"{OP}:{action}:{project.wire}{guard}"
    try:
        r = session.call(wire, writes=True, defer=False, checkpoint=checkpoint)
    except PreWriteRefusal as exc:
        r = exc.reply
    except BridgeError as exc:
        if exc.outcome == "not_submitted":
            return refused(str(exc))
        return dict(status="incomplete", error=str(exc), outcome="unknown", executed=None,
                    request_id=str(exc.request_id) if exc.request_id else None, result_unknown=True,
                    automatic_retry_allowed=False)
    keys = ("executed", "dispatch_count", "same_project", "result_unknown", "effect_unverified", "error",
            "mixconsole_history_before", "mixconsole_history_after", "slot_verify", "step_label")
    out = {k: r[k] for k in keys if k in r}
    out.update(history="mixconsole", action=action, request_id=str(r.get("id")), automatic_retry_allowed=False)
    if request_id is not None:
        out.update(original_request_id=str(request_id), parameter_restore_verified=False)
        if candidate.get("sealed_at"):
            out["sealed_at"] = candidate["sealed_at"]
        if candidate["version"] == 2:
            out.update(section="Synth", track_ref=candidate["track_ref"], automation_restore_verified=False)
    if r.get("write_attempted") is False:
        out.update(status="no_change" if r.get("ok") and r.get("status")=="unchanged" else "refused",
                   outcome="not_submitted", executed=False)
        if guard:
            item = r.get("mixconsole_history_before")
            out.update(_history_advice(item) if item or r.get("host_fault") else _current_advice(session, project))
        return out
    before = r.get("mixconsole_history_before") or {}
    after = r.get("mixconsole_history_after") or {}
    source, dest = ("top_entry","redo_entry") if action == "undo" else ("redo_entry","top_entry")
    token = before.get(source)
    moved = (token and before.get(dest) != token and token == after.get(dest) and token != after.get(source)
             and before.get("history") and before["history"] == after.get("history"))
    if (r.get("ok") is True and r.get("executed") is True and r.get("dispatch_count") == 1 and
            r.get("same_project") is True and moved and not r.get("result_unknown") and not r.get("effect_unverified") and
            (not guard or (token == candidate["entry"] and before.get("history") == candidate["history"]
                           and before.get("raw_top_entry") == token and after.get("raw_redo_entry") == token
                           and _restored(r, request_id, candidate)))):
        out.update(status="applied", step_entry=token)
    else:
        out.update(status="incomplete", result_unknown=bool(r.get("result_unknown"))
                   or not (moved and r.get("same_project") is True))
        if not out.get("error"):
            out["error"] = "The MixConsole step or its target was not observed. Do not repeat it."
    return out
