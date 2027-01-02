"""Read Key Editor Length panel state and edit the pure legato_mode preference without modifying notes."""
from __future__ import annotations

from . import host16_contract as C, host16_outcomes as O
from .host16_ladder import _check_scope
from .host16_strum_settings import _target
from .host16_score import _id
from .mailbox import BridgeError
from .prewrite_refusals import PreWriteRefusal

ACTION = "native_length_settings"
READ, EDIT = "inspect_length_settings", "edit_length_settings"
READONLY_FIELDS = ("legato_sliding", "overlap")


def _values(raw):
    if (not isinstance(raw, dict) or type(raw.get("legato_mode")) is not bool
            or type(raw.get("legato_sliding")) is not int
            or type(raw.get("overlap")) is not int):
        raise ValueError("Missing native length setting.")
    return dict(
        legato_mode=raw["legato_mode"],
        legato_sliding=raw["legato_sliding"],
        overlap=raw["overlap"],
    )


def _verify(r, project, ref, asked, out):
    writing = bool(asked)
    _check_scope(project, r, sent=writing, project=True)
    if (r.get("ok") is not True or r.get("error") or O.uncertain(r)
            or r.get("operation") != (EDIT if writing else READ)
            or r.get("project_root") != project.root or r.get("read_only") is not (not writing)
            or r.get("settings_source") != "native_length_model"
            or type(r.get("id")) is not int or not 0 < r["id"] < 2**64
            or any(r.get(k) for k in ("part_changed", "session_changed", "active_project_changed",
                                      "display_only", "coordinates_only", "screen_only", "request_echo"))):
        raise ValueError(r.get("error") or "No verified native length settings for this editor.")
    owner = r.get("part_id")
    if not _id(owner) or (ref is not None and owner != ref):
        raise ValueError("The editor Part did not match.")
    before, after = _values(r.get("before")), _values(r.get("after"))
    changed = [k for k in ("legato_mode", "legato_sliding", "overlap") if before[k] != after[k]]
    if (type(r.get("submitted")) is not bool or r.get("changed") is not bool(changed)
            or changed and not r["submitted"] or not writing and (r["submitted"] or C.executed(r))
            or r.get("outcome") in ("not_submitted", "failed", "refused")
            or r.get("status") in ("incomplete", "failed", "refused")):
        raise ValueError("The native length settings receipt is inconsistent.")
    out.update(before=before, after=after, part_id=project.id + "." + owner,
               changed=bool(changed), changed_fields=changed,
               readonly_fields=list(READONLY_FIELDS),
               settings_source=r["settings_source"], settings_read_back=True,
               submitted=r["submitted"], **after)
    if "history_unchanged" in r:
        out["history_unchanged"] = r["history_unchanged"]
    if writing:
        if any(k not in asked for k in changed) or after["legato_mode"] != asked["legato_mode"] or r.get("target_verified") is not True:
            raise ValueError("The native length settings do not match the requested legato_mode.")
        out.update(target_verified=True, exact_match=True)
    out["status"] = ("applied" if changed else "unchanged") if writing else "read"


def _execute(s, part, asked, checkpoint):
    project = s.project
    ref, _ = _target(s, project, part, None)
    wire = f"{EDIT if asked else READ}:{project.wire}:part={ref or 'current'}:events=current"
    if asked:
        wire += ":legato_mode=" + ("on" if asked["legato_mode"] else "off")
    out = dict(action=ACTION, scope="editor_settings", requested=asked, read_only=not asked,
               settings_read_back=False, automatic_retry_allowed=False, length_executed=False)
    reply = {}
    try:
        incoming = s.native(wire, writes=bool(asked), checkpoint=checkpoint)
        if not isinstance(incoming, dict):
            raise ValueError("No native length settings receipt.")
        reply = incoming
        if reply.get("id") is not None:
            out["request_id"] = str(reply["id"])
        _verify(reply, project, ref, asked, out)
        return out
    except (BridgeError, ValueError, OSError, TypeError, AttributeError, KeyError) as exc:
        if isinstance(exc, PreWriteRefusal) and isinstance(exc.reply, dict):
            reply = exc.reply
        rid = reply.get("id") or getattr(exc, "request_id", None)
        if rid is not None:
            out["request_id"] = str(rid)
        refused = (getattr(exc, "outcome", None) == "not_submitted" or isinstance(exc, PreWriteRefusal)
                   or (reply.get("ok") is False and reply.get("submitted") is False and reply.get("outcome") == "not_submitted"))
        if refused and not C.executed(reply) and not O.uncertain(reply) and not reply.get("session_changed"):
            return dict(out, status="refused", outcome="not_submitted", submitted=False, error=reply.get("error") or str(exc))
        if not asked:
            return dict(out, status="incomplete", error=str(exc))
        s.turn.hold(EDIT, {**reply, "id": rid, "error": str(exc), "result_unknown": True})
        return out


def run(studio, only, *, part, checkpoint, legato_mode=None):
    from ..facade16 import _with_session
    features = ((only.status.get("read_chain") or {}).get("midi_features") or {}) if only is not None else {}
    if features.get("native_length_settings_v1") is not True:
        raise BridgeError("This bridge has not reported Key Editor length preferences. Nothing was submitted.",
                          outcome="not_submitted")
    asked = {}
    if legato_mode is not None:
        if type(legato_mode) is not bool:
            raise ValueError("legato_mode must be true or false.")
        asked["legato_mode"] = legato_mode
    return _with_session(studio, only, "midi_transform_notes", lambda s: _execute(s, part, asked, checkpoint))
