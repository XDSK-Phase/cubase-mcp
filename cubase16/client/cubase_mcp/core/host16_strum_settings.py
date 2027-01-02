"""One model read or immediate native Strum gesture. Never select notes or issue Apply here."""
from __future__ import annotations

from . import host16_contract as C, host16_outcomes as O, host16_reads as R
from .host16_ladder import _check_scope
from .host16_midi_details import event_id
from .host16_score import _id
from .mailbox import BridgeError
from .prewrite_refusals import PreWriteRefusal

READ = "inspect_strum_strength"
EDIT = "edit_strum_strength"
KEYS = ("start_strength_pct", "end_strength_pct")
CONTOUR = ('start_slope_pct', 'end_slope_pct', 'target_position_pct')
SOURCE = "native_strum_model"


# Native list numbers paired with the observed .174 panel. No inference from menu order.
SPREAD_VALUES = {'1/64': 0, '1/32': 1, '1/16': 2, '1/8': 3, '1/4': 4}
SPREAD_LABELS = {v:k for k,v in SPREAD_VALUES.items()}
SECTION_SWITCHES = ("start_enabled","end_enabled")
PANEL_FIELDS = CONTOUR + ("keep_end","max_spread") + SECTION_SWITCHES


def _valid(value):
    # Reject bool, NaN, infinity and synthetic string/display representations.
    return type(value) in (float, int) and -100 <= value <= 100


def _target(s, project, part, event_ids):
    ref = None
    prefix = project.id + "."
    if part is not None:
        if not isinstance(part, str) or not part.strip():
            raise ValueError("Use a current MIDI Part ID or unique Part name, or omit part.")
        if R.scoped_id(part):
            if not part.lower().startswith(prefix):
                raise ValueError("This Part belongs to another project.")
            ref = part.lower()[len(prefix):]
        else:
            # @selected is the Project-window Part, distinct from the editor.
            # edit=True excludes the single-unselected-Part read shortcut. The
            # bridge must still bind the very same Part at the point of use.
            if part == "@selected":
                owner, ref, _, _ = R._target(s.real, s.only, None, "part", edit=True)
            else:
                owner, ref, _, _ = R._target(s.real, s.only, part, "part_selection")
            if owner.id != project.id:
                raise ValueError("The project changed while resolving the Part.")
        if not _id(ref):
            raise ValueError("The requested Part could not be identified.")
    if event_ids is None:
        return ref, None
    if not isinstance(event_ids, list):
        raise ValueError("Use the complete list of selected note IDs or omit event_ids.")
    ids = []
    for item in event_ids:
        if not isinstance(item, str):
            raise ValueError("Each event ID must be a string.")
        owner, dot, _ = item.lower().rpartition(".")
        if dot:
            # A full note ID can qualify the Part without a second tree read.
            if not owner.startswith(prefix) or not _id(owner[len(prefix):]):
                raise ValueError("This note is not in the current project.")
            if ref is None:
                ref = owner[len(prefix):]
        ids.append(event_id(item, prefix + (ref or "")))
    if len(ids) != len(set(ids)):
        raise ValueError("Each selected note must occur once in event_ids.")
    return ref, ids


def _wire(project, ref, ids, requested, extra=()):
    op = EDIT if requested else READ
    selection = "current" if ids is None else (",".join(ids) or "none")
    wire = f"{op}:{project.wire}:part={ref or 'current'}:events={selection}"
    if requested:
        a, b = (repr(requested[k]) if k in requested else "keep" for k in KEYS)
        wire += f":start={a}:end={b}"
    if any(k!="max_spread" for k in extra):
        for k in CONTOUR:
            value = repr(requested[k]) if k in requested else "read" if k in extra else "keep"
            wire += f":{k.removesuffix('_pct')}={value}"
    switches = any(k in extra for k in SECTION_SWITCHES)
    if switches or "keep_end" in extra:
        fields = ("keep_end",) + (SECTION_SWITCHES if switches else ())
        for key in fields:
            if key in requested:
                flag = "on" if requested[key] else "off"
            else:
                flag = "read" if key in extra else "keep"
            wire += f":{key}={flag}"
    if "max_spread" in extra:
        token = SPREAD_VALUES[requested["max_spread"]] if "max_spread" in requested else "read"
        wire += f":max_spread={token}"
    return wire


def _verify(r, project, ref, expected, requested, out, extra=()):
    keys = KEYS + extra
    write = bool(requested)
    _check_scope(project, r, sent=write, project=True)
    if (r.get("ok") is not True or r.get("error") or O.uncertain(r)
            or r.get("session_changed") or r.get("active_project_changed")
            or r.get("selection_changed") or r.get("part_changed")
            or r.get("operation") != (EDIT if write else READ)
            or r.get("project_root") != project.root
            or any(r.get(key) is True for key in ("display_only", "screen_only", "coordinates_only", "request_echo"))
            or r.get("model_read_back", True) is not True
            or type(r.get("id")) is not int or not 0 < r["id"] < 2**64
            or r.get("selection_verified") is not True or r.get("settings_source") != SOURCE):
        raise ValueError(r.get("error") or "No verified Strum model, project or editor selection in the receipt.")
    part, ids = r.get("part_id"), r.get("selected_note_ids")
    if (not _id(part) or (ref is not None and ref != part)
            or not isinstance(ids, list) or not all(_id(k) for k in ids)
            or type(r.get("selected_count")) is not int or r["selected_count"] != len(ids)
            or len(ids) != len(set(ids)) or expected is not None and set(ids) != set(expected)):
        raise ValueError("The returned Part or complete note selection does not match.")
    # Short IDs are Part-local. The editor can also apply the same gesture to
    # notes in other Parts. Keep those native rows intact, in their original order.
    others = r.get("other_selected_parts", [])
    if not isinstance(others, list):
        raise ValueError("Invalid additional Strum selection.")
    by_part = {part: ids}
    for row in others:
        if not isinstance(row, dict):
            raise ValueError("Invalid additional Strum Part.")
        owner, notes = row.get("part_id"), row.get("selected_note_ids")
        if (not _id(owner) or owner in by_part or not isinstance(notes, list) or not notes
                or not all(_id(k) for k in notes) or len(notes) != len(set(notes))):
            raise ValueError("Incomplete or duplicate Strum Part or note selection.")
        by_part[owner] = notes
    count = sum(len(notes) for notes in by_part.values())
    if "selected_count_total" in r and (type(r["selected_count_total"]) is not int or r["selected_count_total"] != count):
        raise ValueError("The total Strum note count does not match the returned selection.")
    if write and others and (ref is not None or expected is not None):
        # The host normally refuses this before submitting. A success here would
        # contradict the requested scope. Never recast that as a safe refusal.
        raise ValueError("A Part-qualified Strum write reported additional selected Parts.")
    before, after = r.get("before"), r.get("after")
    for values in (before, after):
        if not isinstance(values, dict) or not all(
                (type(values.get(k)) is int and -(2**31)<=values[k]<2**31 if k=="max_spread" else
                 type(values.get(k)) is bool if k=="keep_end" or k in SECTION_SWITCHES else _valid(values.get(k))) for k in keys):
            raise ValueError("The requested native Strum controls must be available before and after.")
    changed = [k for k in keys if before[k] != after[k]]
    if (type(r.get("submitted")) is not bool or r.get("changed") is not bool(changed)
            or changed and not r["submitted"] or not write and C.executed(r)
            or r.get("outcome") in ("not_submitted", "refused", "failed")
            or r.get("status") in ("incomplete", "refused", "failed")
            or r.get("read_only", not write) is not (not write)):
        raise ValueError("The native submission and observed panel values disagree.")
    out.update(part_id=f"{project.id}.{part}", event_ids=ids, selected_note_ids=ids,
               selected_count=len(ids), selection_verified=True, settings_source=SOURCE,
               before={k: before[k] for k in keys}, after={k: after[k] for k in keys},
               changed=bool(changed), changed_fields=changed, settings_read_back=True,
               submitted=r["submitted"], **{k: after[k] for k in keys})
    if "max_spread" in keys:
        for side,raw in (("before",before),("after",after)):
            index=raw["max_spread"]
            out[side]["max_spread_index"]=index
            out[side]["max_spread"]=SPREAD_LABELS.get(index)
        out.update(max_spread=out["after"]["max_spread"],max_spread_index=after["max_spread"],
                   max_spread_choices=list(SPREAD_VALUES),max_spread_label_known=after["max_spread"] in SPREAD_LABELS)
    if "max_spread" in requested:
        out["max_spread_note"] = (
            "The bridge selects the spread before any requested strength or slope changes. "
            "A spread change alone does not reapply timing to existing notes.")
    # Optional host UI facts only. No new turn, capability, or write prerequisite.
    for key in SECTION_SWITCHES:
        # A named switch and the corresponding strength's availability are separate observations.
        if type(r.get(key)) is bool:
            out[key] = r[key]
        else:
            out.pop(key, None)
    different = [key for key in SECTION_SWITCHES if key in keys and key in out and out[key] is not after[key]]
    if different:
        out["section_availability_differs"] = different
    disabled = [side for side in ("start", "end") if out.get(side + "_enabled") is False]
    if disabled:
        out["section_note"] = (
            "Disabled Strum section(s): " + ", ".join(disabled) +
            ". Strength readback is a panel setting and does not confirm note timing changes. "
            "For direct timing edits use action='strum'. For releases alone set strength=0 and end_strength (-1..1).")
    out["selected_count_total"] = count
    if "other_selected_parts" in r:
        out["other_selected_parts"] = others
    if others:
        out["qualified_note_ids"] = [f"{project.id}.{owner}.{note}"
                                     for owner, notes in by_part.items() for note in notes]
        out["selection_note"] = (
            "event_ids, selected_note_ids and selected_count cover the current Part only. "
            "qualified_note_ids and selected_count_total include the other selected Parts. "
            "Omit part and event_ids to adjust the current selection across Parts.")
    # Report native evidence. Do not manufacture a transaction or claim ownership of a gesture.
    if write and isinstance(r.get("strum_history"), dict):
        out["strum_history"] = r["strum_history"]
    if any(k not in requested for k in changed):
        raise ValueError("An unrequested Strum control changed.")
    if write:
        if "max_spread" in requested and out["max_spread"] != requested["max_spread"]:
            raise ValueError("The native maximum spread did not match the requested label.")
        exact = all(out["after"][k] == v for k, v in requested.items())
        for key in SECTION_SWITCHES:
            if key in requested and after[key] is not requested[key]:
                raise ValueError(f"The native {key} switch did not match the requested state.")
        if "keep_end" in requested and after["keep_end"] is not requested["keep_end"]:
            raise ValueError("The native keepEnd switch did not match the requested state.")
        if ("target_verified" in r and r["target_verified"] is not True) or (
                not exact and r.get("target_verified") is not True):
            raise ValueError("Native controls were read back but the requested target was not confirmed.")
        out.update(target_verified=True, exact_match=exact)
    out["status"] = ("applied" if changed else "unchanged") if write else "read"


def _execute(s, part, event_ids, requested, checkpoint, extra=()):
    project = s.project
    ref, ids = _target(s, project, part, event_ids)
    wire = _wire(project, ref, ids, requested, extra)
    write = bool(requested)
    out = dict(action="native_strum_settings", scope="editor_selection", requested=requested,
               read_only=not write, settings_read_back=False, automatic_retry_allowed=False)
    reply = {}
    try:
        received = s.native(wire, writes=write, checkpoint=checkpoint)
        if not isinstance(received, dict):
            raise ValueError("No native Strum receipt.")
        reply = received
        if reply.get("id") is not None:
            out["request_id"] = str(reply["id"])
        _verify(reply, project, ref, ids, requested, out, extra)
        return out
    except (BridgeError, ValueError, OSError, TypeError, AttributeError, KeyError) as exc:
        if isinstance(exc, PreWriteRefusal) and isinstance(exc.reply, dict):
            reply = exc.reply
        rid = reply.get("id") or getattr(exc, "request_id", None)
        if rid is not None:
            out["request_id"] = str(rid)
        refused = (getattr(exc, "outcome", None) == "not_submitted"
                   or isinstance(exc, PreWriteRefusal)
                   or (reply.get("ok") is False and reply.get("submitted") is False
                       and reply.get("outcome") == "not_submitted"))
        if refused and not C.executed(reply) and not O.uncertain(reply) and not reply.get("session_changed"):
            reason = reply.get("error") or str(exc)
            if reason == "no_current_piano_editor_for_active_project":
                out["hint"] = ("Open the selected Parts in the separate Key Editor window and select the notes. "
                               "In the Lower Zone use the diagonal arrow to open that window. "
                               "For timed note edits without the panel, action='strum' is available.")
            return dict(out, submitted=False, status="refused", outcome="not_submitted", error=reason)
        if not write:
            return dict(out, status="incomplete", error=str(exc))
        # Once a setter may have run, never recover with Apply, another setter or Undo.
        # Preserve native readings, including a mismatch, separate from requested values.
        s.turn.hold(EDIT, {**reply, "id": rid, "error": str(exc), "result_unknown": True})
        return out


def run(studio, only, *, part, event_ids, start_strength_pct, end_strength_pct, checkpoint,
        start_slope_pct=None, end_slope_pct=None, target_position_pct=None, max_spread=None, strum_fields=None, keep_end=None, start_enabled=None, end_enabled=None):
    from ..facade16 import _with_session
    values = (start_strength_pct, end_strength_pct, start_slope_pct, end_slope_pct, target_position_pct)
    requested = {k: v for k, v in zip(KEYS + CONTOUR, values) if v is not None}
    if keep_end is not None:
        if type(keep_end) is not bool:
            raise ValueError("keep_end must be true or false.")
        requested["keep_end"]=keep_end
    if max_spread is not None:
        if not isinstance(max_spread,str) or max_spread.strip() not in SPREAD_VALUES:
            raise ValueError("Use a native max_spread label from "+", ".join(SPREAD_VALUES)+".")
        requested["max_spread"]=max_spread.strip()
    for key,value in zip(SECTION_SWITCHES,(start_enabled,end_enabled)):
        if value is not None:
            if type(value) is not bool:
                raise ValueError(f"{key} must be true or false.")
            requested[key] = value
    if strum_fields is not None and (not isinstance(strum_fields, list)
            or any(k not in KEYS + PANEL_FIELDS for k in strum_fields)):
        raise ValueError("Use strum_fields with names from " + ", ".join(KEYS + PANEL_FIELDS))
    extra = tuple(k for k in PANEL_FIELDS if k in requested or k in (strum_fields or ()))
    if extra and ((only.status.get("read_chain") or {}).get("midi_features") or {}).get("native_strum_contour_v1") is not True:
        raise BridgeError("This bridge has not reported native Strum slopes and target position. "
                          "No settings were submitted.", outcome="not_submitted")
    if "keep_end" in extra and ((only.status.get("read_chain") or {}).get("midi_features") or {}).get("native_strum_keep_end_v1") is not True:
        raise BridgeError("This bridge has not reported native Strum keepEnd. No settings were submitted.",
                          outcome="not_submitted")
    if "max_spread" in extra and ((only.status.get("read_chain") or {}).get("midi_features") or {}).get("native_strum_spread_v1") is not True:
        raise BridgeError("This bridge has not reported native Strum maximum spread. No settings were submitted.",
                          outcome="not_submitted")
    if any(k in extra for k in SECTION_SWITCHES):
        features = (only.status.get("read_chain") or {}).get("midi_features") or {}
        if features.get("native_strum_enables_v1") is not True:
            raise BridgeError("This bridge has not reported native Strum section switches. No settings were submitted.",
                              outcome="not_submitted")
    if not all(_valid(v) for k,v in requested.items() if k in KEYS + CONTOUR):
        raise ValueError("Strum strengths are percentages from -100 to 100.")
    receipt = _with_session(studio, only, "midi_transform_notes",
                         lambda s: _execute(s, part, event_ids, requested, checkpoint, extra))
    features = (only.status.get("read_chain") or {}).get("midi_features") or {}
    if (features.get("native_strum_enables_v1") is True and receipt.get("section_note")
            and receipt.get("status") in ("read","unchanged","applied")):
        # A deliberate off switch is a valid target. Do not steer the model to
        # re-enable it, apply twice, or substitute another kind of note edit.
        inactive = [k for k in SECTION_SWITCHES if receipt.get(k) is False]
        if receipt.get("section_availability_differs"):
            receipt["section_note"] = "Switch and control availability differ. See after for the switch values."
        else:
            options = [k+"=true" for k in inactive if requested.get(k) is not False]
            if options:
                receipt["section_note"] = ("Inactive controls can retain their values. To enable an inactive section "
                                           "use " + " or ".join(options) + ". No extra Apply is needed.")
            else:
                receipt.pop("section_note",None)
    return receipt
