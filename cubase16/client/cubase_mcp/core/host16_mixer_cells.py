"""Read-only value handling for the Cubase 16 channel census and legacy memory GET.

The census is the primary observation. A missing cell on an old bridge and a
negative observation on a current bridge have different meanings. A separate
GET is never a way to recover an invalid or moving target.
"""
from __future__ import annotations

from typing import NamedTuple

from . import host16_reads as R
from .mailbox import BridgeError
from .mixer import _KEYS, _NATIVE_ID, _volume_db

GET = "set_channel_parameter"
# Only these historical column-wide omissions have an independent memory reader.
_LEGACY = ("awaiting_live_confirmation", "parameter_lookup_not_read_only_on_16")
_DISPLAY = "display_unavailable_on_build"
_SWITCHES = frozenset(_KEYS) - {"volume_db", "pan_normalized"}
_NO_DB = "volume_display_not_returned_by_this_bridge"


class Cell(NamedTuple):
    raw: float | None = None
    text: str | None = None
    why: str | None = None
    legacy: bool = False
    display_reason: str | None = None


def _invalid(why):
    raise BridgeError(f"Cubase 16 mixer read refused ({why}). Nothing was changed.", outcome="not_submitted")


def _in_range(raw, kind):
    if type(raw) not in (float, int):
        return False
    if kind == "send_binding":
        return type(raw) is int and -2**31 <= raw < 2**31
    if kind == "bus":
        # The profile emits a float conversion of the local signed int32 bus token.
        return -1 <= raw <= 0xffffff and int(raw) == raw
    return raw in (0, 1) if kind == "switch" else 0 <= raw <= 1


def _bind(controls, field, key, kind):
    """Bind both sides of the name/key pair. A mismatched or duplicate cell cannot trigger a fallback."""
    if controls is None:
        return Cell(why="not_reported", legacy=True)
    if not isinstance(controls, list):
        return Cell(why="malformed_control_list")
    hits = [c for c in controls if isinstance(c, dict) and (c.get("field") == field or c.get("key") == key)]
    if not hits:
        if any(not isinstance(c, dict) or not isinstance(c.get("field"), str)
               or not isinstance(c.get("key"), str) for c in controls):
            return Cell(why="malformed_control_list")
        return Cell(why="not_reported", legacy=True)
    c = hits[0]
    if len(hits) != 1 or c.get("field") != field or c.get("key") != key:
        return Cell(why="ambiguous_or_mismatched_control")
    raw, error, reason = c.get("raw"), c.get("error"), c.get("reason")
    display_only = c.get("available") is False and error == _DISPLAY and c.get("display_whole") is False
    if c.get("available") is False and not display_only:
        why = str(error or "unavailable") + (f":{reason}" if reason else "")
        old = (error == "unavailable_on_build" and reason in _LEGACY and raw is None
               and c.get("display") is None and c.get("display_whole") is not True)
        return Cell(why=why, legacy=old)
    if not display_only and (c.get("available") is not True or c.get("display_whole") is not True
                             or error is not None or reason is not None):
        return Cell(why=str(error or reason or "unverified_control"))
    if kind == "pre" and display_only and reason != "slot17_formatter_allocates":
        return Cell(why=str(reason or error))
    if display_only and kind not in ("db", "pre"):
        return Cell(why=str(reason or error))
    if kind == "send_binding" and (c.get("raw_source") != "H1_send_id" or c.get("raw_unit") != "native_bus_id_token"):
        return Cell(why="send_binding_source_unverified")
    unit = "native_bus_id_token" if kind in ("bus", "send_binding") else "native_parameter_value_not_display_units"
    if c.get("raw_unit", unit) not in (None, unit):
        return Cell(why="unexpected_control_unit")
    if not _in_range(raw, "switch" if kind == "pre" else kind):
        return Cell(why=str(reason or "invalid_control_value"))
    if kind == "pre" and ("pre_fader" in c and c["pre_fader"] is not bool(raw)):
        return Cell(why="inconsistent_pre_fader")
    if display_only and kind == "db":
        return Cell(raw, why=str(reason or error))
    missing = c.get("display_reason") or c.get("display_unavailable_reason")
    if display_only:
        missing = reason or error
    return Cell(raw, None if missing else field_text(c), display_reason=missing)


def channel_cell(row, field):
    kind = "switch" if field in _SWITCHES else "db" if field == "volume_db" else "pan"
    return _bind(row.get("controls"), field, _KEYS[field], kind)


def _matches(reply, project):
    if project is None:
        return True
    return (R._ok_reply(reply, project)
            and reply.get("expected_pid", project.pid) == project.pid
            and reply.get("build_id", project.build_id) == project.build_id
            and all(str(reply.get(k, project.root)).lower().removeprefix("0x") == project.root
                    for k in ("active_root", "expected_active_root", "project_root"))
            and reply.get("same_project_verified", True) is True)


def _block_reason(frame):
    if not frame:
        return None
    if frame.get("values_profile_ok", True) is not True or frame.get("values_profile_failure"):
        return frame.get("values_profile_failure") or "values_profile_unverified"
    if frame.get("values_walk_log_overflow", False) is not False:
        return "values_walk_log_overflow"
    if frame.get("values_changed_between_walks", 0) != 0 or frame.get("values_two_walks_identical", True) is not True:
        if (frame.get("values_scoped_v1") is True and frame.get("values_profile_ok") is True
                and frame.get("two_walks_identical") is True
                and frame.get("values_two_walks_identical") is False
                and type(frame.get("values_changed_between_walks")) is int
                and frame["values_changed_between_walks"] > 0):
            # Changed cells are individually unavailable, even in a gated
            # column. _bind never enables a fallback on a changed cell.
            return None
        # A gated column can mask a per-cell drift as awaiting_live_confirmation.
        # Keep positively observed, stable neighbours but do not probe a moving snapshot.
        return "value_changed_between_walks"
    return None


class Legacy:
    """At most one GET per requested, independently readable legacy field. No writes or retries."""
    def __init__(self, session, only, project, enabled, *, reader=None):
        self.session, self.only, self.project = session, only, project
        self.enabled, self.reads = enabled, 0
        self.reader = reader

    def read(self, native, key, kind):
        match = _NATIVE_ID.fullmatch(native)
        if match is None:
            _invalid("invalid_channel_identity")
        self.reads += 1
        reply = (self.reader or self.session.call)(f"{GET}:{native}|g|0:{key}")
        if not isinstance(reply, dict):
            _invalid("invalid_parameter_reply")
        if reply.get("ok") is not True:
            why = reply.get("error") or "no_value"
            if why in ("stale_session_track_id", "mixer_field_project_or_channel_unavailable",
                       "read_chain_guarded_read_fault", "active_project_changed", "host_pin_mismatch"):
                _invalid(why)
            return Cell(why=str(why)), {}
        if (not _matches(reply, self.project) or reply.get("track_id", native) != native
                or ("serial" in reply and type(reply["serial"]) is not int)
                or reply.get("serial", int(match[1])) != int(match[1])
                or reply.get("key") != key or reply.get("mode") != "g"
                or reply.get("read_only") is not True or reply.get("host_calls_this_request", 0) != 0
                or reply.get("writes_performed", 0) != 0 or reply.get("error") is not None):
            _invalid("parameter_reply_scope_or_key_changed")
        raw = reply.get("raw")
        if not _in_range(raw, kind):
            return Cell(why="invalid_parameter_value"), {}
        return Cell(float(raw), field_text(reply),
                    display_reason=reply.get("display_unavailable_reason") or reply.get("display_reason")), reply

    def finish(self):
        # Old GET replies do not echo the root. Epoch+serial are checked natively.
        # Recheck the active project once per legacy sequence, never on the census-only path.
        if self.reads and self.project is not None:
            from . import batch_scope
            with batch_scope.fresh_reads():
                p = R.observe_project(self.session, self.only)
            if p.id != self.project.id or p.thread != self.project.thread or p.build_id != self.project.build_id:
                _invalid("active_project_changed")


def db_field(reply: dict, row: dict, key: str) -> str | None:
    """Legacy GET has distinct raw, numeric, display and refusal fields. Preserve the original -oo shape."""
    value, text, why = (reply.get(k) for k in ("volume_db", "volume_db_text", "volume_db_why"))
    row[key] = value if R._num(value) and why is None else None
    if isinstance(text, str):
        row[key + "_text"] = text
    if row[key] is None:
        if isinstance(why, str):
            row[key + "_why"] = why
            if reply.get("volume_db_settled_by"):
                row[key + "_settled_by"] = reply["volume_db_settled_by"]
            return why
        return _NO_DB
    if text is not None and _volume_db({"display": text}, "AudioChannel") != value:
        row[key] = None
        return "inconsistent_native_gain_display"
    return None


def gain_observation(reply, requested, *, unchanged=False):
    """Keep dB at full curve precision separate from the verified text/step of this fader."""
    from .param_intent import quantity, same_quantity
    if unchanged:
        # No setter. Use the preceding GET of this exact control, not the requested number.
        value, text = reply.get("volume_db"), reply.get("volume_db_text")
        why, step = reply.get("volume_db_why"), None
    else:
        value, text = reply.get("accepted_db"), reply.get("observed_display")
        why, step = reply.get("display_unavailable_reason"), reply.get("display_step_db")
        if reply.get("same_parameter_and_project_verified") is not True:
            return {"display_unavailable_reason": "display_scope_unverified"}
    if not isinstance(text, str) or not text.strip():
        # Older replies can have the number without the text. Never manufacture the text.
        out = {"display_unavailable_reason": why or _NO_DB}
        if R._num(value) and why is None:
            out["accepted_db"] = value
        if R._num(step) and step > 0:
            out["display_step_db"] = step
        return out
    shown = _volume_db({"display": text}, "AudioChannel")
    if shown == "negative_infinity" and value is None and why in (None, "minus_infinity"):
        return {"observed_display": text, "accepted_db": None, "display_unavailable_reason": "minus_infinity"}
    if why or not R._num(value) or shown != value:
        return {"display_unavailable_reason": why or "inconsistent_native_gain_display"}
    result = {"accepted_db": value, "observed_display": text}
    if R._num(step) and step > 0:
        result["display_step_db"] = step
    q = quantity(text)
    if q is not None and q.unit in (None, "db") and q.value == value:
        if step is None or R._num(step) and abs(step - q.res) < 1e-12:
            result["display_matches_requested"] = same_quantity(q, requested)
        else:
            result["display_comparison_why"] = "display_step_and_text_disagree"
    return result


def field_text(reply):
    """Only a complete text of the requested switch, pan or pre control is display evidence."""
    if (not isinstance(reply, dict) or reply.get("display_whole") is False
            or reply.get("display_unavailable_reason") or reply.get("display_reason")):
        return None
    text = reply.get("display")
    return text if isinstance(text, str) and text.strip() else None


def _fader_profile(frame):
    """Unit evidence for a bound volume_db/volume cell, independent of the display name."""
    # host16_mixer_values.inc valuesChannel/vcell can publish an available
    # volume_db text only via a profiled VSTVolumeValue and a confirmed dB
    # display. The raw position is never used to calculate dB. Role labels
    # alone cannot qualify a generic channel on legacy bridges.
    return (frame is not None and frame.get("values_source") == "memory_members_16(no_host_lookup)"
            and frame.get("values_profile_ok") is True and not frame.get("values_profile_failure")
            and not frame.get("values_walk_log_overflow"))


def project_fader_values(frame, channels):
    """Complete the shared 15 projection before overview, temporary mix and edit consumers."""
    if not _fader_profile(frame):
        return
    for native, row in zip(frame.get("channels") or (), channels, strict=True):
        if row.get("volume_db") is not None:
            continue
        cell = channel_cell(native, "volume_db")
        if cell.raw is not None and not cell.why and cell.text:
            # Same parser hint as db_field and gain_observation. Preserve the real role.
            row["volume_db"] = _volume_db({"display": cell.text}, "AudioChannel")


def _assign(dst, field, kind, cell, reply, role=None):
    if cell.raw is None:
        dst[field] = None
        return cell.why
    if kind == "db":
        dst["level_normalized" if field == "level_db" else "volume_normalized"] = cell.raw
        if reply is not None:
            return db_field(reply, dst, field)
        dst[field] = _volume_db({"display": cell.text}, role) if not cell.why else None
        if isinstance(cell.text, str):
            dst[field + "_text"] = cell.text
        if dst[field] is None:
            dst[field + "_why"] = cell.why or "unverified_gain_display"
            return dst[field + "_why"]
    elif kind == "switch":
        dst[field] = bool(cell.raw)
    else:
        dst[field] = cell.raw
    return None


def _slot(legacy, native, slot, fallback, *, separate=False, channel_id=None):
    index = slot["slot"]
    prefix, path = f"send{index}_", f"Sends[{index}]:"
    controls = slot.get("controls")
    on = _bind(controls, prefix + "enabled", path + "on", "switch")
    level = _bind(controls, prefix + "level_db", path + "volume", "db")
    pre = _bind(controls, prefix + "pre_post_text", path + "prePost", "pre")
    pan = _bind(controls, prefix + "pan_normalized", path + "panner:panX", "pan")
    row = {"send_number": index + 1, "slot_kind": slot.get("slot_kind"), "destination": None}
    issues = {}
    for field, key, kind, cell in (("enabled", "on", "switch", on), ("level_db", "volume", "db", level),
                                   ("pre_fader", "prePost", "switch", pre), ("pan_normalized", "panner:panX", "pan", pan)):
        reply = None
        # The old, dedicated send read used a fresh prePost GET alongside its level/on.
        # Never override new, scoped send controls or a current refusal with that path.
        old_pre = (separate and field == "pre_fader" and pre.raw is not None and on.legacy and level.legacy
                   and "parameter_lookup_not_read_only_on_16" in (on.why or ""))
        if (fallback and legacy.enabled and (old_pre or cell.legacy and field != "pan_normalized"
                                           and (field != "pre_fader" or separate))):
            cell, reply = legacy.read(native, path + key, kind)
        if why := _assign(row, field, kind, cell, reply, "AudioChannel"):
            issues[field] = why

    # A local bus token is not a routing destination or a display name. Keep it separate.
    candidates = slot.get("identity_candidates")
    if candidates is not None:
        typed = channel_id is not None and slot.get("destination_id_binding_verified") is True
        cell = _bind(candidates, prefix + "identity_outputBus", path + "outputBus", "send_binding" if typed else "bus")
        row["destination_id_binding_verified"] = False
        if cell.raw is None:
            issues["native_bus_id_token"] = cell.why
        else:
            row["native_bus_id_token"] = int(cell.raw)
            if typed:
                row["destination_id_binding_verified"] = True
                row["destination"] = {"id": f"{channel_id}/send/{index + 1}/{cell.raw}",
                                      "native_id": cell.raw, "name": cell.text}
    if issues:
        row["control_issues"] = issues
    return row


def sends(row, legacy, *, fallback=False, number=None, channel_id=None):
    """Use native slot identity, never visible labels or list position. Report counts even on partial captures."""
    source = row.get("sends")
    if not isinstance(source, dict):
        return None
    count = source.get("reported_slot_count")
    count = count if type(count) is int and count >= 0 else None
    out = {"reported_slot_count": count, "slot_count_source": source.get("slot_count_source"),
           "available": source.get("available") is True, "complete": source.get("complete") is True, "slots": []}
    if source.get("error"):
        out["error"] = source["error"]
    if source.get("writes_performed", 0) != 0:
        out.update(error="send_census_not_read_only", complete=False)
    if not out["available"] or out.get("error"):
        return out
    slots = source.get("slots")
    if (not isinstance(slots, list) or count is None or any(not isinstance(slot, dict)
            or type(slot.get("slot")) is not int or not 0 <= slot["slot"] < count for slot in slots)
            or len({slot["slot"] for slot in slots}) != len(slots)
            or len(slots) > count or out["complete"] and len(slots) != count):
        out.update(complete=False, error="invalid_send_slot_census")
        return out
    for slot in slots:
        if number is None or slot["slot"] + 1 == number:
            out["slots"].append(_slot(legacy, row["track_id"], slot, fallback and out["complete"],
                                      separate=number is not None, channel_id=channel_id))
    # The same per-slot omission can otherwise dominate a large response. Preserve all exceptions.
    if len(out["slots"]) > 1:
        shared = dict(out["slots"][0].get("control_issues") or {})
        for slot in out["slots"][1:]:
            issues = slot.get("control_issues") or {}
            shared = {k: v for k, v in shared.items() if issues.get(k) == v}
        if shared:
            out["common_control_issues"] = shared
            for slot in out["slots"]:
                issues = slot.pop("control_issues")
                other = {k: v for k, v in issues.items() if k not in shared}
                if other:
                    slot["control_issues"] = other
    return out


def dedicated_send(s, mixer, ch, number, routing):
    """Used only for a successful old-style scoped route. P4 already provides same-request controls."""
    native = mixer.native(ch)
    row = next((r for r in mixer.frame.get("channels") or [] if r.get("track_id") == native), None)
    if row is None or routing.get("channel_id") != ch or routing.get("send_number") != number:
        _invalid("send_observation_scope_changed")
    blocked = _block_reason(mixer.frame)
    legacy = Legacy(s.real, s.only, s.project, not blocked, reader=s.native)
    observed = sends(row, legacy, fallback=True, number=number)
    if not observed or not observed["slots"]:
        _invalid((observed or {}).get("error") or "send_not_in_live_census")
    legacy.finish()
    item = observed["slots"][0]
    pre = item["pre_fader"]
    fields = ("level_db", "level_normalized", "level_db_text", "level_db_why", "level_db_settled_by", "enabled")
    controls = {k: item[k] for k in fields if k in item}
    controls["pre_fader"] = pre
    controls["pre_post_display"] = None if pre is None else "Pre" if pre else "Post"
    out = {"route_id": f"{ch}/send/{number}", "destination": routing["current"], "controls": controls,
           "current_destination_verified_by_host": False, "menu_may_be_stale": True,
           "control_issues": item.get("control_issues", {}), "legacy_value_reads": legacy.reads}
    if blocked:
        out["legacy_values_unavailable"] = blocked
    if "level_db" in out["control_issues"]:
        out["level_note"] = out["control_issues"]["level_db"]
    if "native_bus_id_token" in item:
        out["native_bus_id_token"] = item["native_bus_id_token"]
    return out


def _detail(cell, unit, reply=None):
    out = {"raw": cell.raw, "raw_unit": unit, "display": cell.text}
    if cell.text is None:
        out["display_unavailable_reason"] = cell.display_reason or cell.why or "native_text_not_returned"
    if reply:
        for key in ("plain", "plain_min", "plain_max"):
            if R._num(reply.get(key)):
                out[key] = reply[key]
        if "plain" in out:
            out["plain_unit"] = None  # no unit in the profiled input-strip GET
        if isinstance(reply.get("user_editing"), bool):
            out["user_editing"] = reply["user_editing"]
    return out


def _pre_fields(fields):
    if not fields:
        return ()
    from .mixer_text import PRE_FIELDS
    if not PRE_FIELDS.intersection(fields):
        return ()
    from .host16_mixer import KEYS, CHANNEL, SWITCHES
    return tuple((attr, code, KEYS[code], "switch" if code in SWITCHES else "normalized")
                 for attr, code in CHANNEL if attr in fields and attr in PRE_FIELDS)


def _project_pre(legacy, native, code, key, unit, blocked):
    if not legacy.enabled:
        return Cell(why=blocked or "input_strip_read_not_advertised"), {}
    cell, reply = legacy.read(native, key, unit)
    if reply and (reply.get("operation", GET) != GET or reply.get("field", code) != code):
        _invalid("input_strip_field_changed")
    return cell, reply


def fill_values(session, only, project_id, state, fields, one_channel, *, frame, project, get_enabled):
    """Project only requested fields. Legacy clients may supply already bound IDs without a raw frame."""
    blocked = _block_reason(frame)
    if blocked:
        state["legacy_values_unavailable"] = blocked
    if frame:
        for k in ("values_profile_ok", "values_changed_between_walks", "values_two_walks_identical",
                  "values_walk_log_overflow", "values_scoped_v1", "solo_frame_cells_changed",
                  "mute_context_cells_changed"):
            if k in frame:
                state[k] = frame[k]
    legacy = Legacy(session, only, project, get_enabled and not blocked)
    sources = {r["track_id"]: r for r in frame["channels"]} if frame is not None else {}
    rows = state["channels"]
    ask = [f for f in _KEYS if fields is None or f in fields]
    profiled_fader = _fader_profile(frame)
    extra = _pre_fields(fields)
    pre_reads = 0
    served, missing = set(), {}
    observed = False
    for row in rows:
        if not row["id"].startswith(project_id + "."):
            _invalid("foreign_channel")
        native = row["id"][len(project_id) + 1:]
        source = sources.get(native)
        if frame is not None and source is None:
            _invalid("missing_channel")
        issues = {}
        for field in ask:
            if source is None and row.get(field) is not None:
                served.add(field)
                continue
            cell = channel_cell(source or {}, field)
            kind = "switch" if field in _SWITCHES else "db" if field == "volume_db" else "pan"
            reply = None
            if cell.legacy and legacy.enabled and field != "solo_defeat":
                role = row.get("role")
                if field in ("record_enable", "monitor") and role not in ("AudioChannel", "Channel"):
                    # Synth/Sampler/Drum controls can be forwarded. Only a positive census cell binds them.
                    cell = Cell(why=cell.why if cell.why != "not_reported" else "record_monitor_binding_unverified")
                elif role != "VCAChannel":
                    cell, reply = legacy.read(native, _KEYS[field], kind)
            unit_role = "AudioChannel" if field == "volume_db" and profiled_fader else row.get("role")
            if why := _assign(row, field, kind, cell, reply, unit_role):
                issues[field] = why
                missing.setdefault(field, why)
            else:
                served.add(field)
            observed |= cell.raw is not None
            # Carry the host text if present. A complete raw switch/pan may
            # still have no display because its formatter is not exposed.
            if fields and kind != "db" and cell.raw is not None:
                unit = "normalized" if kind == "pan" else "switch"
                if cell.display_reason or cell.text:
                    row.setdefault("control_details", {})[field] = _detail(cell, unit)
                else:
                    # Keep compact projected rows for older censuses. Describe
                    # their shared omission once instead of per channel.
                    state.setdefault("control_display_notes", {})[field] = {
                        "raw_unit": unit, "when_text_absent": "native_text_not_returned"}
        for attr, code, key, unit in extra:
            start = legacy.reads
            cell, reply = _project_pre(legacy, native, code, key, unit, blocked)
            pre_reads += legacy.reads - start
            row.setdefault("control_details", {})[attr] = _detail(cell, unit, reply)
            if why := _assign(row, attr, unit, cell, reply):
                issues[attr] = why
                missing.setdefault(attr, why)
            else:
                served.add(attr)
            observed |= cell.raw is not None
        if issues:
            row["control_issues"] = issues
        if source is not None and (fields is None or "sends" in fields):
            bound = frame.get("send_bindings_v1") is True and frame.get("same_project_verified") is True and frame.get("two_walks_identical") is True
            row["sends"] = sends(source, legacy, fallback=one_channel or fields is not None,
                                 channel_id=row["id"] if bound else None)
            if row["sends"] and row["sends"]["slots"]:
                slots = row["sends"]["slots"]
                verified = sum(slot.get("destination_id_binding_verified") is True for slot in slots)
                row["sends"]["destination_status"] = ("bound" if verified and verified == len(slots) and row["sends"]["complete"]
                                                       else "partial" if verified else "unknown")
                if verified:
                    observed = True
                    row["sends"]["menu_may_be_stale"] = True
                    state["send_destination_note"] = (
                        "Each destination ID identifies the current route for this channel and send. A disabled send can still be routed. "
                        "A null destination is unknown. Names come from checked cached items and can be stale. "
                        "For fresh choices use routing_read(target=channel_id, route='send', send_number=n, prepare_choices=true).")
                state.setdefault("send_destination_note", (
                    "destination=null means unknown. complete covers slot enumeration only. "
                    "A disabled send can still be routed. For one slot use routing_read(target=channel_id, "
                    "route='send', send_number=n) for current and send_state.controls together. "
                    "prepare_choices=false skips menu refresh and may lack a current name."))
            if fields is not None and "sends" in fields and row["sends"]:
                observed |= any(any(s.get(k) is not None for k in ("enabled", "level_normalized", "pre_fader"))
                                for s in row["sends"]["slots"])
    legacy.finish()
    if extra:
        state["input_strip_reads"] = {"mode": "read_only", "count": pre_reads, "fields": [x[0] for x in extra],
                                      "plain_unit_provided": False}
    if legacy.reads:
        state["legacy_value_reads"] = legacy.reads
        state["values_note"] = "Some values are separate memory observations, not a single instant."
    state["values_available"] = observed or bool(served)
    unavailable = state.get("unavailable_on_build")
    if isinstance(unavailable, dict):
        for field in served:
            unavailable.pop(field, None)
        for field in missing.keys() - served:
            reason = missing[field]
            prior = unavailable.get(field)
            if prior and (reason in prior or reason.partition(":")[2] and reason.partition(":")[2] in prior):
                continue
            unavailable[field] = R._unavailable(only, [field], {field: reason})[field] if frame is not None else reason
