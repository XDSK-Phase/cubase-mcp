"""Read and edit Key Editor Scale Assistant preferences without quantizing or mutating notes."""
from __future__ import annotations

from . import host16_contract as C, host16_outcomes as O
from .host16_ladder import _check_scope
from .host16_strum_settings import _target
from .host16_transpose_settings import KEY_NAMES, parse_key_note
from .host16_score import _id
from .mailbox import BridgeError
from .prewrite_refusals import PreWriteRefusal

ACTION = "native_scale_settings"
READ, EDIT = "inspect_scale_settings", "edit_scale_settings"
WRITABLE_FIELDS = (
    "root_key",
    "scale_number",
    "show_scale_guides",
    "snap_pitch_editing",
    "snap_live_input",
    "use_chord_track",
    "chord_track_mode",
)
BOOL_FIELDS = ("show_scale_guides", "snap_pitch_editing", "snap_live_input", "use_chord_track")
ALL_FIELDS = WRITABLE_FIELDS + ("active",)


def _values(raw):
    if (not isinstance(raw, dict)
            or type(raw.get("root_key")) is not int or not 0 <= raw["root_key"] <= 11
            or type(raw.get("scale_number")) is not int or not 0 <= raw["scale_number"] <= 4096
            or type(raw.get("scale_count")) is not int or not 1 <= raw["scale_count"] <= 4097
            or type(raw.get("chord_track_mode")) is not int or not 0 <= raw["chord_track_mode"] <= 2
            or any(type(raw.get(k)) is not bool for k in (*BOOL_FIELDS, "active"))):
        raise ValueError("Missing native Scale Assistant setting.")
    return dict(
        root_key=raw["root_key"],
        root_key_name=KEY_NAMES[raw["root_key"]],
        scale_number=raw["scale_number"],
        scale_count=raw["scale_count"],
        show_scale_guides=raw["show_scale_guides"],
        snap_pitch_editing=raw["snap_pitch_editing"],
        snap_live_input=raw["snap_live_input"],
        use_chord_track=raw["use_chord_track"],
        chord_track_mode=raw["chord_track_mode"],
        active=raw["active"],
    )


def _verify(r, project, ref, asked, out):
    writing = bool(asked)
    _check_scope(project, r, sent=writing, project=True)
    if (r.get("ok") is not True or r.get("error") or O.uncertain(r)
            or r.get("operation") != (EDIT if writing else READ)
            or r.get("project_root") != project.root or r.get("read_only") is not (not writing)
            or r.get("settings_source") != "native_scale_model"
            or type(r.get("id")) is not int or not 0 < r["id"] < 2**64
            or any(r.get(k) for k in ("part_changed", "session_changed", "active_project_changed",
                                      "display_only", "coordinates_only", "screen_only", "request_echo"))):
        raise ValueError(r.get("error") or "No verified native Scale Assistant settings for this editor.")
    owner = r.get("part_id")
    if not _id(owner) or (ref is not None and owner != ref):
        raise ValueError("The editor Part did not match.")
    before, after = _values(r.get("before")), _values(r.get("after"))
    changed = [k for k in ALL_FIELDS if before[k] != after[k]]
    if (type(r.get("submitted")) is not bool or r.get("changed") is not bool(changed)
            or changed and not r["submitted"] or not writing and (r["submitted"] or C.executed(r))
            or r.get("outcome") in ("not_submitted", "failed", "refused")
            or r.get("status") in ("incomplete", "failed", "refused")):
        raise ValueError("The native Scale Assistant receipt is inconsistent.")
    out.update(before=before, after=after, part_id=project.id + "." + owner,
               changed=bool(changed), changed_fields=changed,
               settings_source=r["settings_source"], settings_read_back=True,
               submitted=r["submitted"], **after)
    if "history_unchanged" in r:
        out["history_unchanged"] = r["history_unchanged"]
    if writing:
        allowed_extra = {"active"}
        if "use_chord_track" in asked:
            allowed_extra.update(("root_key", "scale_number"))
        wrong = [k for k, v in asked.items() if after[k] != v]
        if any(k not in asked and k not in allowed_extra for k in changed):
            raise ValueError("A Scale Assistant preference changed outside the request.")
        if wrong or r.get("target_verified") is not True:
            raise ValueError("The native Scale Assistant settings do not match the requested preferences.")
        out.update(target_verified=True, exact_match=True)
    out["status"] = ("applied" if changed else "unchanged") if writing else "read"


def _execute(s, part, asked, checkpoint):
    project = s.project
    ref, _ = _target(s, project, part, None)
    wire = f"{EDIT if asked else READ}:{project.wire}:part={ref or 'current'}:events=current"
    if asked:
        for key in WRITABLE_FIELDS:
            if key not in asked:
                word = "keep"
            elif key in BOOL_FIELDS:
                word = "on" if asked[key] else "off"
            else:
                word = str(asked[key])
            wire += f":{key}={word}"
    out = dict(action=ACTION, scope="editor_settings", requested=asked, read_only=not asked,
               settings_read_back=False, automatic_retry_allowed=False, notes_mutated=False)
    reply = {}
    try:
        incoming = s.native(wire, writes=bool(asked), checkpoint=checkpoint)
        if not isinstance(incoming, dict):
            raise ValueError("No native Scale Assistant receipt.")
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


def run(studio, only, *, part, checkpoint, root_key=None, scale_number=None,
        show_scale_guides=None, snap_pitch_editing=None, snap_live_input=None,
        use_chord_track=None, chord_track_mode=None):
    from ..facade16 import _with_session
    features = ((only.status.get("read_chain") or {}).get("midi_features") or {}) if only is not None else {}
    if features.get("native_scale_settings_v1") is not True:
        raise BridgeError("This bridge has not reported Key Editor Scale Assistant preferences. Nothing was submitted.",
                          outcome="not_submitted")
    asked = {}
    if root_key is not None:
        asked["root_key"] = parse_key_note(root_key, "root_key")
    if scale_number is not None:
        if type(scale_number) is not int or not 0 <= scale_number <= 4096:
            raise ValueError("scale_number must be a non-negative scale index.")
        asked["scale_number"] = scale_number
    for key, val in (
        ("show_scale_guides", show_scale_guides),
        ("snap_pitch_editing", snap_pitch_editing),
        ("snap_live_input", snap_live_input),
        ("use_chord_track", use_chord_track),
    ):
        if val is not None:
            if type(val) is not bool:
                raise ValueError(f"{key} must be true or false.")
            asked[key] = val
    if chord_track_mode is not None:
        if type(chord_track_mode) is not int or not 0 <= chord_track_mode <= 2:
            raise ValueError("chord_track_mode must be 0, 1, or 2.")
        asked["chord_track_mode"] = chord_track_mode
    return _with_session(studio, only, "midi_transform_notes", lambda s: _execute(s, part, asked, checkpoint))
