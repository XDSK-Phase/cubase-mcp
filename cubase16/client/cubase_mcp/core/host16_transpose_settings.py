"""Read and edit the current Key Editor transpose preferences without transforming any notes."""
from __future__ import annotations

from . import host16_contract as C, host16_outcomes as O
from .host16_ladder import _check_scope
from .host16_strum_settings import _target
from .host16_score import _id
from .mailbox import BridgeError
from .prewrite_refusals import PreWriteRefusal

ACTION = "native_transpose_settings"
READ, EDIT = "inspect_transpose_settings", "edit_transpose_settings"
CORE_FIELDS = ("semitones", "use_range", "use_scale_correction")
RANGE_FIELDS = ("top_note", "bottom_note")
SCALE_FIELDS = ("key_note", "scale_number", "old_ref_key_note", "old_scale_number")
EXTENDED_FIELDS = RANGE_FIELDS + SCALE_FIELDS
FIELDS = CORE_FIELDS + EXTENDED_FIELDS

KEY_NAMES = ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")
_KEY_LOOKUP = {
    "c": 0, "b#": 0, "c#": 1, "db": 1, "d": 2, "d#": 3, "eb": 3,
    "e": 4, "fb": 4, "f": 5, "e#": 5, "f#": 6, "gb": 6, "g": 7,
    "g#": 8, "ab": 8, "a": 9, "a#": 10, "bb": 10, "b": 11, "cb": 11,
}


def parse_key_note(value, field_name):
    if type(value) is int:
        if 0 <= value <= 11:
            return value
        raise ValueError(f"{field_name} must be an integer 0..11 or pitch class C..B.")
    if isinstance(value, str):
        key = _KEY_LOOKUP.get(value.strip().lower())
        if key is not None:
            return key
    raise ValueError(f"{field_name} must be an integer 0..11 or pitch class C..B.")


def _values(raw):
    if (not isinstance(raw, dict) or type(raw.get("amount")) is not int
            or not -(2**31) <= raw["amount"] < 2**31
            or any(type(raw.get(k)) is not bool for k in CORE_FIELDS[1:])):
        raise ValueError("Missing native transpose setting.")
    out = dict(amount=raw["amount"], semitones=raw["amount"],
               use_range=raw["use_range"], use_scale_correction=raw["use_scale_correction"])
    has_ext = any(k in raw for k in EXTENDED_FIELDS)
    if has_ext:
        for k in RANGE_FIELDS:
            v = raw.get(k)
            if type(v) is not int or not 0 <= v <= 127:
                raise ValueError(f"Invalid native transpose {k}.")
            out[k] = v
        for k in ("key_note", "old_ref_key_note"):
            v = raw.get(k)
            if type(v) is not int or not 0 <= v <= 11:
                raise ValueError(f"Invalid native transpose {k}.")
            out[k] = v
            out[f"{k}_name"] = KEY_NAMES[v]
        for k in ("scale_number", "old_scale_number"):
            v = raw.get(k)
            if type(v) is not int or not 0 <= v <= 4096:
                raise ValueError(f"Invalid native transpose {k}.")
            out[k] = v
        if "scale_count" in raw:
            sc = raw["scale_count"]
            if type(sc) is not int or not 1 <= sc <= 4097:
                raise ValueError("Invalid native transpose scale_count.")
            out["scale_count"] = sc
    return out


def _verify(r, project, ref, asked, out):
    writing = bool(asked)
    _check_scope(project, r, sent=writing, project=True)
    if (r.get("ok") is not True or r.get("error") or O.uncertain(r)
            or r.get("operation") != (EDIT if writing else READ)
            or r.get("project_root") != project.root or r.get("read_only") is not (not writing)
            or r.get("settings_source") != "native_transpose_model"
            or type(r.get("id")) is not int or not 0 < r["id"] < 2**64
            or r.get("model_read_back", True) is not True
            or any(r.get(k) for k in ("part_changed", "session_changed", "active_project_changed",
                                      "display_only", "coordinates_only", "screen_only", "request_echo"))):
        raise ValueError(r.get("error") or "No verified native transpose settings for this editor.")
    owner = r.get("part_id")
    if not _id(owner) or (ref is not None and owner != ref):
        raise ValueError("The editor Part did not match.")
    before, after = _values(r.get("before")), _values(r.get("after"))
    present = tuple(k for k in FIELDS if k in before and k in after)
    if any(k not in present for k in asked):
        raise ValueError("The bridge did not report back every requested transpose setting.")
    changed = [k for k in present if before[k] != after[k]]
    if (type(r.get("submitted")) is not bool or r.get("changed") is not bool(changed)
            or changed and not r["submitted"] or not writing and (r["submitted"] or C.executed(r))
            or r.get("outcome") in ("not_submitted", "failed", "refused")
            or r.get("status") in ("incomplete", "failed", "refused")):
        raise ValueError("The native transpose receipt is inconsistent.")
    out.update(before=before, after=after, part_id=project.id + "." + owner,
               changed=bool(changed), changed_fields=changed,
               settings_source=r["settings_source"], settings_read_back=True, submitted=r["submitted"], **after)
    if "history_unchanged" in r:
        out["history_unchanged"] = r["history_unchanged"]
    if "range_clamped_field" in r:
        out["range_clamped_field"] = r["range_clamped_field"]
    if writing:
        clamped = r.get("range_clamped_field")
        allowed_extra = set()
        if (clamped == "bottom_note" and "top_note" in asked and "bottom_note" not in asked
                and asked["top_note"] < before.get("bottom_note", 0)
                and after.get("bottom_note") == after.get("top_note")):
            allowed_extra.add("bottom_note")
        elif (clamped == "top_note" and "bottom_note" in asked and "top_note" not in asked
                and asked["bottom_note"] > before.get("top_note", 127)
                and after.get("top_note") == after.get("bottom_note")):
            allowed_extra.add("top_note")
        wrong = [k for k, v in asked.items() if after[k] != v]
        if any(k not in asked and k not in allowed_extra for k in changed):
            raise ValueError("A transpose preference changed outside the request.")
        if (wrong == ["semitones"] and r.get("amount_adjusted") is True
                and r.get("target_verified") is False and r["submitted"]):
            observed = after["semitones"] != before["semitones"]
            out.update(status="adjusted", amount_adjusted=True, target_verified=False, exact_match=False,
                       amount_change_observed=observed, observed_semitones=after["semitones"],
                       amount_note=(f"Observed {after['semitones']} semitones after requesting {asked['semitones']}."
                                    if observed else
                                    f"No semitone change was observed. The value stayed at {after['semitones']}. "
                                    "The reason is unknown."))
            return
        if wrong or r.get("target_verified") is not True or r.get("amount_adjusted"):
            raise ValueError("The native transpose settings do not match the specified preferences.")
        out.update(target_verified=True, exact_match=True)
    out["status"] = ("applied" if changed else "unchanged") if writing else "read"


def _execute(s, part, asked, writable, checkpoint):
    project = s.project
    ref, _ = _target(s, project, part, None)
    wire = f"{EDIT if asked else READ}:{project.wire}:part={ref or 'current'}:events=current"
    if asked:
        wire += ":amount=" + str(asked.get("semitones", "keep"))
        for key in CORE_FIELDS[1:]:
            word = "keep" if key not in asked else "on" if asked[key] else "off"
            wire += f":{key}={word}"
        if any(k in asked for k in EXTENDED_FIELDS):
            for key in EXTENDED_FIELDS:
                val = "keep" if key not in asked else str(asked[key])
                wire += f":{key}={val}"
    out = dict(action=ACTION, scope="editor_settings", requested=asked, amount_writable=writable,
               read_only=not asked, settings_read_back=False, automatic_retry_allowed=False, transpose_executed=False)
    reply = {}
    try:
        incoming = s.native(wire, writes=bool(asked), checkpoint=checkpoint)
        if not isinstance(incoming, dict):
            raise ValueError("No native transpose receipt.")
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


def run(studio, only, *, part, semitones, checkpoint, use_range=None, use_scale_correction=None,
        top_note=None, bottom_note=None, key_note=None, scale_number=None,
        old_ref_key_note=None, old_scale_number=None):
    from ..facade16 import _with_session
    features = ((only.status.get("read_chain") or {}).get("midi_features") or {}) if only is not None else {}
    if features.get("native_transpose_settings_v1") is not True:
        raise BridgeError("This bridge has not reported Key Editor transpose preferences. Nothing was submitted.",
                          outcome="not_submitted")
    writable = features.get("native_transpose_amount_write_v1") is True
    range_ok = features.get("native_transpose_range_v1") is True
    scale_ok = features.get("native_transpose_scale_v1") is True
    asked = {}
    if semitones is not None:
        if type(semitones) is not int or not -(2**31) <= semitones < 2**31:
            raise ValueError("semitones must fit a signed 32-bit native integer.")
        if not writable:
            raise BridgeError("The semitone setting is read-only on this bridge. No settings were submitted.",
                              outcome="not_submitted")
        asked["semitones"] = semitones
    for key, val in (("use_range", use_range), ("use_scale_correction", use_scale_correction)):
        if val is not None:
            if type(val) is not bool:
                raise ValueError("Use an integer for semitones and booleans for the two switches.")
            asked[key] = val
    for key, val in (("top_note", top_note), ("bottom_note", bottom_note)):
        if val is not None:
            if not range_ok:
                raise BridgeError("This bridge has not reported transpose pitch-range settings. Nothing was submitted.",
                                  outcome="not_submitted")
            if type(val) is not int or not 0 <= val <= 127:
                raise ValueError(f"{key} must be an integer 0..127.")
            asked[key] = val
    if "top_note" in asked and "bottom_note" in asked and asked["bottom_note"] > asked["top_note"]:
        raise ValueError("bottom_note cannot exceed top_note.")
    for key, val in (("key_note", key_note), ("old_ref_key_note", old_ref_key_note)):
        if val is not None:
            if not scale_ok:
                raise BridgeError("This bridge has not reported transpose key/scale settings. Nothing was submitted.",
                                  outcome="not_submitted")
            asked[key] = parse_key_note(val, key)
    for key, val in (("scale_number", scale_number), ("old_scale_number", old_scale_number)):
        if val is not None:
            if not scale_ok:
                raise BridgeError("This bridge has not reported transpose key/scale settings. Nothing was submitted.",
                                  outcome="not_submitted")
            if type(val) is not int or not 0 <= val <= 4096:
                raise ValueError(f"{key} must be a non-negative scale index.")
            asked[key] = val
    return _with_session(studio, only, "midi_transform_notes", lambda s: _execute(s, part, asked, writable, checkpoint))
