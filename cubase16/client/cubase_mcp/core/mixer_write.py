"""Apply and independently observe scoped Cubase mixer control changes."""

from collections.abc import Callable
from dataclasses import dataclass
from math import isfinite
import re
import struct
from typing import Annotated, Literal, NotRequired, TYPE_CHECKING, TypedDict

from pydantic import BaseModel, ConfigDict, Field

from . import transaction as txn
from .mailbox import BridgeError, MailboxSession
from .mixer import MixerChannel, parse_mixer_state, controls_wire

if TYPE_CHECKING:
    from .host import Project


class _Edit(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, allow_inf_nan=False)
    channel_id: str = Field(description="Current channel ID from mixer_state.")


class MixerVolumeEdit(_Edit):
    field: Literal["volume_db"]
    expected: float | Literal["negative_infinity"]
    value: Annotated[float, Field(ge=-60, le=6, description="Desired fader level in dB.")]


class MixerPanEdit(_Edit):
    field: Literal["pan_normalized"]
    expected: Annotated[float, Field(ge=0, le=1)]
    value: Annotated[float, Field(ge=0, le=1, description="Normalized panner X. Center is 0.5.")]


class MixerMuteEdit(_Edit):
    field: Literal["mute"]
    expected: bool
    value: bool


class _GuardedMute(MixerMuteEdit):
    """The context is bound by the client to the original census, never supplied by the caller."""
    solo_context: str = Field(pattern=r"^[0-9a-f]{16}$")


class _RawFaderRestore(MixerVolumeEdit):
    value: float | Literal["negative_infinity"]
    raw_value: float = Field(ge=0, le=1)


class MixerSoloEdit(_Edit):
    field: Literal["solo"]
    expected: bool
    value: bool
    linked_effects: Literal["mute", "mute_and_solo"] = Field(description="Peer switches Cubase may change as part of this Solo transition.")


MixerEdit = Annotated[MixerVolumeEdit | MixerPanEdit | MixerMuteEdit | MixerSoloEdit, Field(discriminator="field")]
MixerValue = bool | float | Literal["negative_infinity"]


class MixerField(TypedDict):
    channel_id: str
    field: str


class LinkedChange(MixerField):
    before: bool
    after: bool


class AppliedMixerEdit(MixerField):
    before: MixerValue
    after: MixerValue
    request_id: str
    linked_changes: list[LinkedChange]
    requested_db: NotRequired[float]


class MixerEditResult(TypedDict):
    status: Literal["applied", "no_change", "incomplete"]
    changed: list[AppliedMixerEdit]
    unchanged: list[MixerField]
    failed_edit_index: NotRequired[int]
    failed_outcome: NotRequired[Literal["not_submitted", "unknown", "restored"]]
    error: NotRequired[str]
    request_id: NotRequired[str | None]
    observed_value: NotRequired[MixerValue | None]
    failed_edit: NotRequired[dict]
    solo_guard: NotRequired[dict]
    automatic_retry_allowed: NotRequired[bool]
    not_attempted: NotRequired[list[MixerField]]
    unexpected_changes: NotRequired[list[dict]]
    collaboration: NotRequired[dict]
    changed_channel_set: NotRequired[dict]


_VOLUME_NOT_SENT = frozenset({
    "volume_intent_not_available", "volume_intent_request_changed", "volume_intent_context_changed",
    "volume_intent_transport_unavailable", "mixer_volume_write_ahead_not_durable",
    "mixer_volume_expected_raw_or_display_changed",
})


def _volume_not_sent(reply: dict, project: "Project") -> bool:
    """Only the matching bridge can attest a refusal before the native setter."""
    reason = reply.get("error")
    if (not isinstance(reason, str) or reason not in _VOLUME_NOT_SENT
            or reply.get("ok") is not False or reply.get("mutation_submitted") is True
            or reply.get("pid") != project.pid or reply.get("thread") != project.thread
            or txn.outcome_unknown(reply) or reply.get("result_unknown")
            or reply.get("executed") is True):
        return False
    if reason in ("volume_intent_context_changed", "volume_intent_transport_unavailable"):
        from . import cooperation
        turn = cooperation.current()
        if turn is not None:
            turn.takeover = turn.takeover or reason
            turn.refresh = True
    return True


_PREWRITE_ERRORS = {
    "mixer_field_stopped_transport_required", "mixer_field_session_changed", "mixer_field_active_project_changed",
    "mixer_field_project_or_channel_unavailable", "mixer_field_parameter_unavailable", "mixer_volume_session_changed",
    "mixer_volume_active_project_changed", "mixer_volume_project_or_channel_unavailable", "mixer_volume_parameter_unavailable",
    "journal_unavailable",
}


@dataclass
class _Frame:
    raw: dict
    channels: dict[str, MixerChannel]
    native_rows: dict[str, dict]


def _frame(session: MailboxSession, project: "Project", raw: dict | None = None) -> _Frame:
    """The complete mixer frame; `raw` reuses an inspect_mixer_channel_state reply the caller just read (performance:
    every native read blocks Cubase's UI thread, so the same frame is not read twice in a row)."""
    if raw is None:
        raw = session.call(controls_wire(project))
    state = parse_mixer_state(raw, project)
    if not state["complete"]:
        raise BridgeError("Cubase did not return the complete mixer channel list.")
    return _Frame(raw, {r["id"]: r for r in state["channels"]},
                  {f"{project.id}.{r['track_id']}": r for r in raw["channels"]})


def _f32(value: float) -> float:
    return struct.unpack("f", struct.pack("f", value))[0]


def _finite(value: object) -> bool:
    return type(value) in (float, int) and isfinite(value)


def _same_raw(actual: object, expected: float) -> bool:
    return _finite(actual) and abs(actual) <= 3.4028235e38 and _f32(actual) == _f32(expected)


def _cell_raw(frame: _Frame, edit: MixerEdit) -> float:
    row = frame.native_rows[edit.channel_id]
    return next(c["raw"] for c in row["controls"] if c["field"] == edit.field)


def _matches(value: MixerValue | None, expected: MixerValue, field: str) -> bool:
    if field == "pan_normalized":
        return _same_raw(value, expected)
    return value == expected


def _prepare(frame: _Frame, edit: MixerEdit, project: "Project") -> str | None:
    channel = frame.channels.get(edit.channel_id)
    if channel is None or channel[edit.field] is None:
        raise BridgeError("This mixer channel or control is unavailable. Refresh mixer_state.")
    if not _matches(channel[edit.field], edit.expected, edit.field):
        raise BridgeError("The mixer control no longer matches its expected value. Refresh mixer_state.")
    if isinstance(edit, _RawFaderRestore):
        if _same_raw(_cell_raw(frame, edit), edit.raw_value):
            return None
    elif _matches(channel[edit.field], edit.value, edit.field):
        return None
    # Owner rule (pass 2): Cubase lets a person move a control while Write is on; so does this (no refusal).
    native_id = frame.native_rows[edit.channel_id]["track_id"]
    target = f"expected_pid={project.pid}:expected_active_root={project.root}:track_id={native_id}"
    raw = _f32(_cell_raw(frame, edit))
    if isinstance(edit, _RawFaderRestore):
        if frame.raw.get("native_fader_raw_cas") is not True:
            raise BridgeError("The bridge does not support exact fader restoration.")
        return (f"set_mixer_field_raw:{target}:field=volume_raw:send_slot=0:"
                f"expected_raw={raw!r}:value={_f32(edit.raw_value)!r}")
    if edit.field == "volume_db":
        return f"set_mixer_volume_db:{target}:expected_raw={raw!r}:db={edit.value!r}"
    if edit.field == "solo":
        token = frame.raw.get("native_solo_frame_token")
        if (frame.raw.get("native_solo_frame_complete") is not True or not isinstance(token, str)
                or not re.fullmatch(r"[0-9a-f]{1,16}", token) or not int(token, 16)):
            raise BridgeError("Cubase could not verify the current Solo and linked-channel switches.")
        # The old mute-only spelling always failed on a real transition.
        # Keep the input as a native Solo alias and return every actual link.
        policy = "allow_native_linked_solo_and_mute_changes"
        return (f"set_mixer_solo_transition:{target}:expected_frame={token}:expected_raw={raw!r}:"
                f"value={float(edit.value)!r}:effect_policy={policy}")
    field = "pan" if edit.field == "pan_normalized" else "mute"
    guard = ""
    if isinstance(edit, _GuardedMute):
        if frame.raw.get("native_mute_solo_context") != edit.solo_context:
            raise BridgeError("The Solo context changed before a temporary Mute.")
        guard = f":expected_solo={edit.solo_context}"
    return f"set_mixer_field_raw:{target}:field={field}:send_slot=0:expected_raw={raw!r}:value={_f32(edit.value)!r}{guard}"


def _volume_display_matches(reply: dict, requested: float, observed: object) -> bool:
    accepted = reply.get("accepted_db")
    if not _finite(accepted) or not _finite(observed) or abs(accepted - observed) > 1e-13:
        return False
    if "display_step_db" not in reply:
        # Legacy hosts used a fixed tolerance. Their two readings must still agree.
        return abs(accepted - requested) <= .011
    step = reply["display_step_db"]
    if not _finite(step) or not 0 < step <= 1:
        return False
    from math import log10
    if abs(log10(step) - round(log10(step))) > 1e-12:
        return False
    return abs(accepted - requested) <= step / 2 + 1e-13


def _fader_evidence(edit: MixerEdit, reply: dict | None, before: _Frame, project: "Project") -> dict:
    """Keep the attempted value separate from a later read of the restored fader."""
    if (edit.field != "volume_db" or not reply or reply.get("pid") != project.pid
            or reply.get("thread") != project.thread or reply.get("key") != "volume"
            or reply.get("track_id") != before.native_rows[edit.channel_id]["track_id"]
            or reply.get("same_parameter_and_project_verified") is not True):
        return {}
    return {k: reply[k] for k in ("observed_db_before_restore", "display_step_db", "observed_display",
                                  "final_display", "rolled_back") if k in reply}


def _reads_as_requested(edit: MixerEdit, observed: MixerValue | None, reply: dict | None) -> bool:
    """Explain a partial result without upgrading a failed identity or transaction check."""
    if observed is None:
        return False
    if isinstance(edit, _RawFaderRestore):
        return (observed == edit.value and reply is not None and _same_raw(reply.get("after_raw"), edit.raw_value))
    if edit.field == "volume_db" and reply is not None and reply.get("requested_db") == edit.value:
        return _volume_display_matches(reply, edit.value, observed)
    return _matches(observed, edit.value, edit.field)


def _accepted(reply: dict, edit: MixerEdit, before: _Frame, after: _Frame) -> bool:
    if reply.get("ok") is not True or not _same_raw(reply.get("after_raw"), _cell_raw(after, edit)):
        return False
    observed = after.channels[edit.channel_id][edit.field]
    if isinstance(edit, _GuardedMute) and reply.get("verified_solo_context") != edit.solo_context:
        return False
    if edit.field == "volume_db" and not isinstance(edit, _RawFaderRestore):
        return (reply.get("track_id") == before.native_rows[edit.channel_id]["track_id"] and reply.get("key") == "volume"
                and reply.get("same_parameter_and_project_verified") is True and reply.get("rolled_back") is False
                and _same_raw(reply.get("before_raw"), _cell_raw(before, edit))
                and reply.get("requested_db") == edit.value and _volume_display_matches(reply, edit.value, observed))
    if (reply.get("native_compare_and_set") is not True or reply.get("mutation_submitted") is not True
            or type(reply.get("setter_calls")) is not int or reply["setter_calls"] != 1
            or reply.get("journal_complete") is not True or not _matches(observed, edit.value, edit.field)):
        return False
    if edit.field == "solo":
        return reply.get("native_callback_complete_frame_guard") is True and reply.get("native_Solo_transition_verified") is True
    requested = edit.raw_value if isinstance(edit, _RawFaderRestore) else edit.value
    return (reply.get("same_parameter_and_project_verified") is True and _same_raw(reply.get("requested_raw"), requested)
            and _same_raw(reply.get("after_raw"), requested)
            and _same_raw(reply.get("before_raw"), _cell_raw(before, edit)))


_AUTOMATED_FIELDS = ("volume_db", "pan_normalized", "mute")


def _solo_values313(frame):
    if frame.get("values_scoped_v1") is not True:
        return frame.get("values_two_walks_identical") is True
    # The two native Solo frames and the matching tokens are still required.
    # A send, an unrelated fader, or a pan is not in a Solo token.
    return (frame.get("solo_frame_cells_changed") is False
            and frame.get("mute_context_cells_changed") is False
            and frame.get("two_walks_identical") is True
            and frame.get("values_profile_ok") is True and not frame.get("values_profile_failure")
            and frame.get("values_walk_log_overflow", False) is False)


def _solo_frames16(reply, before, after, edit) -> bool:
    """The native Solo tokens cover channel IDs, Solo, defeat and mute, not gain.
    Require both native frames and independent censuses. Never infer who moved a fader.
    """
    if (reply.get("operation") != "set_mixer_solo_transition" or reply.get("effect_verified") is not True
            or reply.get("result_unknown") is not False or reply.get("error") is not None
            or reply.get("effect_policy") != "allow_native_linked_solo_and_mute_changes"
            or not _same_raw(reply.get("before_raw"), edit.expected)
            or not _same_raw(reply.get("requested_raw"), edit.value)
            or reply.get("frame_before") == reply.get("frame_after")):
        return False
    keys = {"solo": "solo", "mute": "mute", "solo_defeat": "soloDefeat", "automation_write": "writeEnable"}
    hidden = {"before": {}, "after": {}}
    for phase, frame in (("before", before), ("after", after)):
        snap = reply.get(phase + "_frame")
        token = frame.raw.get("native_solo_frame_token")
        if (frame.raw.get("native_solo_frame_complete") is not True
                or not _solo_values313(frame.raw)
                or not isinstance(token, str) or not re.fullmatch(r"[0-9a-f]{16}", token) or not int(token, 16)
                or not isinstance(snap, dict) or snap.get("complete") is not True
                or token != reply.get("frame_" + phase) or token != snap.get("frame_token")
                or not isinstance(snap.get("channels"), list) or len(snap["channels"]) != len(frame.channels)):
            return False
        pending = {row["track_id"]: frame.channels[cid] for cid, row in frame.native_rows.items()}
        for native in snap["channels"]:
            if not isinstance(native, dict) or not isinstance(native.get("track_id"), str):
                return False
            row = pending.pop(native["track_id"], None)
            if row is None or not isinstance(native.get("controls"), list):
                return False
            missing = set(keys)
            for cell in native["controls"]:
                name = cell.get("field") if isinstance(cell, dict) else None
                if not isinstance(name, str) or name not in missing or cell.get("key") != keys[name]:
                    return False
                missing.remove(name)
                if row[name] is None:
                    # The 16 census has no VCA parameter profile. Its native Solo
                    # callback can still bind switches omitted in the public row.
                    # They must be binary and identical in both token-bound frames.
                    if (row["role"] == "VCAChannel" and cell.get("available") is True
                            and _finite(cell.get("raw")) and cell["raw"] in (0, 1)):
                        hidden[phase][row["id"], name] = cell["raw"]
                    elif cell.get("available") is not False or cell.get("raw") is not None:
                        return False
                elif cell.get("available") is not True or not _same_raw(cell.get("raw"), row[name]):
                    return False
            if missing:
                return False
    return hidden["before"] == hidden["after"]


def _changing_cell313(frame, cid, field):
    """One intentionally withheld cell. Never turn a missing value into an inferred reading."""
    channel = frame.native_rows.get(cid)
    if not channel or frame.raw.get("values_scoped_v1") is not True:
        return False
    return any(cell.get("field") == field and cell.get("reason") == "value_changed_between_walks"
               and cell.get("available") is False and cell.get("raw") is None
               for cell in channel.get("controls", ()))


def _solo_gain_changes16(edit, before, after, observed, expected, reply):
    """Any fader may move during Solo. Only the verified switch set is ours."""
    gains = []
    for cid, row in before.channels.items():
        later = after.channels[cid]
        if row["role"] != later["role"]:
            return None
        # Public dB is rounded. Report a raw change too, even within one display step.
        a, b = row["volume_db"], later["volume_db"]
        if a is None and b is None:
            continue
        def raw(frame):
            return next((c.get("raw") for c in frame.native_rows[cid]["controls"] if c.get("field") == "volume_db"), None)
        old, new = raw(before), raw(after)
        if a == b and old == new:
            continue
        if (all(f.raw.get("values_scoped_v1") is True for f in (before, after))
                and any(v is None for v in (a, b))
                and all((_changing_cell313(f, cid, "volume_db") if v is None else
                         (_finite(v) or v == "negative_infinity") and _finite(r) and 0 <= r <= 1)
                        for f, v, r in ((before, a, old), (after, b, new)))):
            # _solo_frames16 still has to prove the two switch sets. A moving
            # fader belongs to neither set, and never to our inverse.
            gains.append({"channel_id": cid, "field": "volume_db", "before": a, "after": b,
                          "before_raw": old, "after_raw": new, "reason": "value_changed_between_walks"})
            continue
        if (not all(_finite(v) or v == "negative_infinity" for v in (a, b))
                or not all(_finite(v) and 0 <= v <= 1 for v in (old, new)) or _same_raw(old, new)):
            return None
        gains.append({"channel_id": cid, "field": "volume_db", "before": a, "after": b,
                      "before_raw": old, "after_raw": new})
    remaining = {k: v for k, v in observed.items() if k[1] != "volume_db"}
    # Solo does not own the other controls. Preserve independent user changes
    # as observations, never as linked changes which would later be undone.
    if all(f.raw.get("values_scoped_v1") is True for f in (before, after)):
        for k, (old, new) in list(remaining.items()):
            if k[1] in ("pan_normalized", "automation_read", "monitor", "record_enable"):
                gains.append({"channel_id": k[0], "field": k[1], "before": old, "after": new})
                del remaining[k]
    if not gains or expected != remaining or not _solo_frames16(reply, before, after, edit):
        return None
    return gains


def _linked(edit: MixerEdit, project: "Project", reply: dict, before: _Frame, after: _Frame, *, gain_changes16=None) -> list[LinkedChange] | None:
    if before.channels.keys() != after.channels.keys():
        return None
    observed = {}
    for channel_id, row in before.channels.items():
        for field in row:
            if (channel_id, field) == (edit.channel_id, edit.field) or field in ("id", "name", "role"):
                continue
            current = after.channels[channel_id][field]
            if row[field] != current:
                observed[channel_id, field] = (row[field], current)
    expected = {}
    if edit.field == "solo":
        effects = reply.get("linked_channel_changes")
        if not isinstance(effects, list):
            return None
        for effect in effects:
            if not isinstance(effect, dict):
                return None
            field = effect.get("field")
            target = (f"{project.id}.{effect.get('track_id')}", field)
            if field not in ("mute", "solo") or target in expected:
                return None
            cells = [effect.get(key) for key in ("before", "after")]
            if not all(isinstance(c, dict) and c.get("available") is True and c.get("field") == field
                       and c.get("key") == field and _finite(c.get("raw")) and c["raw"] in (0, 1) for c in cells):
                return None
            expected[target] = tuple(bool(c["raw"]) for c in cells)
    if gain_changes16 is not None and edit.field == "solo":
        # Keep the full native linked set, including every mute on Read-enabled channels.
        # Use the original observation before D156's automation exceptions.
        gains = _solo_gain_changes16(edit, before, after, observed, expected, reply)
        if gains:
            gain_changes16.extend(gains)
            outside = {(change["channel_id"], change["field"]) for change in gains}
            observed = {k: v for k, v in observed.items() if k not in outside}
        elif any(field == "volume_db" for cid, field in observed):
            return None
    # Blind r26: during playback, channels with automation Read on follow their lanes, so their volume/pan/mute move
    # between the before and after reads. Those cells are not effects of this edit (unless declared as one above).
    floating = {cid for cid in before.channels
                if before.channels[cid].get("automation_read") is True or after.channels[cid].get("automation_read") is True}
    # Blind r27: the edited channel's OTHER automated controls float too (e.g. its pan lane while its volume is set).
    observed = {key: value for key, value in observed.items()
                if key in expected or not (key[0] in floating and key[1] in _AUTOMATED_FIELDS)}
    if expected != observed:
        return None
    return [LinkedChange(channel_id=channel_id, field=field, before=old, after=new)
            for (channel_id, field), (old, new) in expected.items()]


def _unexpected_changes(edited: set[tuple[str, str]], before: _Frame, after: _Frame) -> dict | None:
    """Cells that changed between two complete frames other than the edited ones (None: the channel set changed).
    Same rule as _linked: automated volume/pan/mute of Read-on channels float during playback."""
    if before.channels.keys() != after.channels.keys():
        return None
    floating = {cid for cid in before.channels
                if before.channels[cid].get("automation_read") is True or after.channels[cid].get("automation_read") is True}
    observed = {}
    for channel_id, row in before.channels.items():
        for field in row:
            if (channel_id, field) in edited or field in ("id", "name", "role"):
                continue
            current = after.channels[channel_id][field]
            if row[field] != current and not (channel_id in floating and field in _AUTOMATED_FIELDS):
                observed[channel_id, field] = (row[field], current)
    return observed


def _outside(result: MixerEditResult, before: _Frame, after: _Frame, edited: set[tuple[str, str]], *,
             confirmed: bool = False) -> bool:
    """A concurrent change is not a failed target. Retain every independently verified write."""
    unexpected = _unexpected_changes(edited, before, after)
    if unexpected is None:
        result["changed_channel_set"] = {"removed": sorted(before.channels.keys() - after.channels.keys()),
                                         "added": sorted(after.channels.keys() - before.channels.keys())}
    elif unexpected:
        result["unexpected_changes"] = [
            {"channel_id": cid, "field": field, "before": old, "after": new}
            for (cid, field), (old, new) in unexpected.items()]
    else:
        return False
    result["collaboration"] = {"pause": True, "reasons": ["mixer_context_changed"]}
    # An independent read has already confirmed every requested change.
    # A different cell moving is relevant to subsequent exports, not evidence
    # of an unknown write. A disappearance or a change in any requested
    # no-op cell is a different case. Solo has its own native linked set.
    if (confirmed and unexpected is not None and edited
            and not any((f["channel_id"], f["field"]) in unexpected for f in result["unchanged"])
            and all(before.channels[cid].get("role") == after.channels[cid].get("role") for cid, _ in edited)):
        result["status"] = "applied"
        return True
    result.update(status="incomplete", failed_outcome="unknown",
                  error="The mixer changed outside the effects Cubase could verify.")
    return True


def _solo_preflight(before: _Frame, reply: dict) -> dict | None:
    """Only compare witnesses from this exact read and refusal. A mismatch never authorizes a retry."""
    detail = reply.get("solo_guard")
    if (not isinstance(detail, dict) or reply.get("mutation_submitted") is not False
            or reply.get("setter_calls") != 0):
        return None
    out = {"failed": detail.get("failed"), "setter_calls": 0,
           "inspect_complete": before.raw.get("native_solo_frame_complete"),
           "inspect_frame": before.raw.get("native_solo_frame_token"),
           "expected_frame": detail.get("expected_frame"), "observed_frame": detail.get("observed_frame"),
           "first_complete": detail.get("first_complete"), "second_complete": detail.get("second_complete")}
    prior, first, second = (before.raw.get("native_solo_probe"), detail.get("first"), detail.get("second"))
    for key, old, new in (("inspect_to_preflight", prior, first), ("within_preflight", first, second)):
        if isinstance(old,dict) and isinstance(new,dict):
            out[key] = [k for k in ("count","channels","names","parameter_bindings","availability","switches","display")
                        if k in old and k in new and old[k] != new[k]]
    out["channel_counts"] = [frame.get("count") for frame in (prior,first,second) if isinstance(frame, dict)]
    return out


def refusal_text(reply: dict, code: object) -> str:
    """Cubase 16 names the reason in `why`. In words, before the raw code."""
    text = {"automation_write_is_on_for_this_channel": "Automation Write is on for this channel",
            "automation_write_is_on": "Automation Write is on for a channel of the Solo group"}.get(reply.get("why"))
    return f"{text} ({reply['why']}). {code}" if text else str(code)


def _sent_refused(reply: dict, project: "Project") -> str | None:
    reason = str(reply.get("error", ""))
    if reason.startswith("mixer_Solo_") and (reply.get("setter_calls") not in (None, 0)
            or txn.outcome_unknown(reply) or reply.get("result_unknown") or reply.get("executed") is True):
        return None
    if reason in _VOLUME_NOT_SENT:
        return reason if _volume_not_sent(reply, project) else None
    owner_matches = reply.get("pid") == project.pid and reply.get("thread") == project.thread
    if (owner_matches and reply.get("ok") is False and reply.get("mutation_submitted") is not True
            and (reply.get("mutation_submitted") is False or reason.endswith("_no_setter") or reason in _PREWRITE_ERRORS)):
        return reason
    return None


def _queued_ok(reply: dict, index: int, project: "Project", sent: list, row: tuple) -> bool:
    if _sent_refused(reply, project) is not None:
        return False
    sent.append(row)
    return True


def _edit_mixer_batched(session: MailboxSession, project: "Project", edits: list[MixerEdit], before: _Frame,
                        checkpoint: Callable[[], None] | None, result: MixerEditResult,
                        observe: Callable[[_Frame], None] | None) -> MixerEditResult:
    """Several volume/pan/mute edits: send them one by one (each a native compare-and-set that verifies its own
    parameter), then confirm ALL of them with ONE independent complete mixer read instead of one read per edit.
    The check is as strict as the per-edit path: every edited cell must read back as requested with the reply's
    before/after raw values. Report unrelated changes separately from confirmed writes."""
    sent: list[tuple[int, MixerEdit, dict, MixerValue]] = []
    stop: tuple[int, BridgeError, object] | None = None
    # Pass 3: with transactions every write (each after the previous one: a refusal stops the rest, as one by one)
    # and the confirming mixer read travel in ONE exchange; without them this is the same loop as before.
    queued: list[tuple[int, MixerEdit, dict, MixerValue]] = []
    previous = None
    for index, edit in enumerate(edits):
        try:
            operation = _prepare(before, edit, project)
        except BridgeError as exc:
            stop = (index, exc, None)
            break
        if operation is None:
            result["unchanged"].append(MixerField(channel_id=edit.channel_id, field=edit.field))
            continue
        value = before.channels[edit.channel_id][edit.field]
        try:
            previous = txn.queued_write(session, operation, checkpoint, after=previous, keep=True)
        except BridgeError as exc:
            stop = (index, exc, exc.request_id)
            break
        queued.append((index, edit, previous, value))
        if not isinstance(previous, txn.LazyReply):  # no transactions: decide on this reply now, as before
            if not _queued_ok(previous, index, project, sent, (index, edit, previous, value)):
                stop = (index, BridgeError("Cubase refused the mixer change before setting the control: "
                                           f"{refusal_text(previous, _sent_refused(previous, project))}."), previous.get("id"))
                break
    raw_after = None
    if queued and isinstance(queued[0][2], txn.LazyReply):
        raw_after = session.call(controls_wire(project))  # queued behind the writes: same exchange
        for index, edit, reply, value in queued:
            try:
                if reply.get("deferred_not_run") is True:
                    break  # an earlier change was refused: this one was never sent
                if not _queued_ok(reply, index, project, sent, (index, edit, reply, value)):
                    raise BridgeError(f"Cubase refused the mixer change before setting the control: "
                                      f"{refusal_text(reply, _sent_refused(reply, project))}.")
            except BridgeError as exc:
                stop = (index, exc, reply.get("id") if isinstance(reply, dict) else None)
                break
    after = ((_frame(session, project, raw_after) if raw_after is not None else _frame(session, project))
             if sent or stop else before)
    if observe is not None:
        observe(after)
    failure: tuple[int, MixerEdit, BridgeError, object, MixerValue | None] | None = None
    for index, edit, reply, value in sent:
        target = after.channels.get(edit.channel_id, {}).get(edit.field)
        owner_matches = reply.get("pid") == project.pid and reply.get("thread") == project.thread
        if owner_matches and target is not None and _accepted(reply, edit, before, after):
            result["changed"].append(AppliedMixerEdit(channel_id=edit.channel_id, field=edit.field, before=value,
                                                     after=target, request_id=str(reply["id"]), linked_changes=[],
                                                     **({"requested_db": edit.value} if edit.field == "volume_db" and target != edit.value else {})))
            result["status"] = "applied"
        elif failure is None:
            restored = (owner_matches and edit.field == "volume_db" and reply.get("rolled_back") is True
                        and reply.get("same_parameter_and_project_verified") is True and target == value
                        and reply.get("track_id") == before.native_rows[edit.channel_id]["track_id"] and reply.get("key") == "volume"
                        and _same_raw(reply.get("before_raw"), _cell_raw(before, edit))
                        and _same_raw(_cell_raw(after, edit), _cell_raw(before, edit)))
            failure = (index, edit, BridgeError("The independent mixer read did not confirm the requested change.",
                                                outcome="restored" if restored else "unknown"), reply["id"], target)
    if sent or stop:
        _outside(result, before, after, {(e.channel_id, e.field) for _, e, _, _ in sent},
                 confirmed=failure is None and stop is None and len(result["changed"]) == len(sent))
    if failure is None and stop is not None:
        index, exc, request_id = stop
        stopped = edits[index]
        failure = (index, stopped, exc, request_id, after.channels.get(stopped.channel_id, {}).get(stopped.field))
    if failure is None:
        return result
    index, edit, exc, request_id, observed = failure
    failed_reply = next((r for i, _, r, _ in sent if i == index), None)
    result.update(status="incomplete", failed_edit_index=index, error=str(exc), failed_outcome=exc.outcome,
                  request_id=str(request_id or exc.request_id) if request_id or exc.request_id else None)
    result["failed_edit"] = {"channel_id": edit.channel_id, "field": edit.field, "requested": edit.value,
                             "observed": observed,
                             **_fader_evidence(edit, failed_reply, before, project),
                             "reads_back_as_requested": _reads_as_requested(edit, observed, failed_reply)}
    last = stop[0] if stop is not None else len(edits) - 1
    result["not_attempted"] = [MixerField(channel_id=e.channel_id, field=e.field) for e in edits[last + 1:]]
    return result


def edit_mixer(session: MailboxSession, project: "Project", edits: list[MixerEdit],
               checkpoint: Callable[[], None] | None = None, *, before_raw: dict | None = None, temporary_solo16=False,
               observe: Callable[[_Frame], None] | None = None) -> MixerEditResult:
    if not edits or len({(edit.channel_id, edit.field) for edit in edits}) != len(edits):
        raise ValueError("Provide one edit per channel and field and at least one edit.")
    result: MixerEditResult = {"status": "no_change", "changed": [], "unchanged": []}
    before = _frame(session, project, before_raw) if before_raw is not None else _frame(session, project)
    for edit in edits:
        _prepare(before, edit, project)
    if len(edits) > 1 and all(edit.field != "solo" for edit in edits):
        return _edit_mixer_batched(session, project, edits, before, checkpoint, result, observe)
    for index, edit in enumerate(edits):
        request_id = None
        reply = None
        awaiting_readback = False
        try:
            operation = _prepare(before, edit, project)
            value = before.channels[edit.channel_id][edit.field]
            if operation is None:
                result["unchanged"].append(MixerField(channel_id=edit.channel_id, field=edit.field))
                continue
            reply = session.call(operation, writes=True, checkpoint=checkpoint)
            request_id = reply["id"]
            reason = str(reply.get("error", ""))
            owner_matches = reply.get("pid") == project.pid and reply.get("thread") == project.thread
            if _sent_refused(reply, project) is not None:
                if edit.field == "solo" and reason == "mixer_Solo_full_frame_expected_or_context_changed_no_setter":
                    result["automatic_retry_allowed"] = False
                    if (guard := _solo_preflight(before, reply)) is not None:
                        result["solo_guard"] = guard
                if reason in _VOLUME_NOT_SENT:
                    result["automatic_retry_allowed"] = False
                raise BridgeError(f"Cubase refused the mixer change before setting the control: {refusal_text(reply, reason)}.")
            awaiting_readback = True
            after = _frame(session, project)
            if observe is not None:
                observe(after)
            target = after.channels.get(edit.channel_id, {}).get(edit.field)
            result["observed_value"] = target
            if not owner_matches or target is None or not _accepted(reply, edit, before, after):
                _outside(result, before, after, {(edit.channel_id, edit.field)})
                restored = (owner_matches and edit.field == "volume_db" and reply.get("rolled_back") is True
                            and reply.get("same_parameter_and_project_verified") is True and target == value
                            and reply.get("track_id") == before.native_rows[edit.channel_id]["track_id"] and reply.get("key") == "volume"
                            and _same_raw(reply.get("before_raw"), _cell_raw(before, edit))
                            and _same_raw(_cell_raw(after, edit), _cell_raw(before, edit)))
                raise BridgeError("The independent mixer read did not confirm the requested change.",
                                  outcome="restored" if restored else "unknown")
            drift = [] if temporary_solo16 and len(edits) == 1 and edit.field == "solo" else None
            links = _linked(edit, project, reply, before, after, gain_changes16=drift)
            if links is not None and drift:
                result.update(other_mixer_changes=drift, automatic_retry_allowed=False,
                              solo_context={"verified": "native_switch_frames_and_independent_censuses",
                                            "gains_owned": False,
                                            "note": "Solo owns only its reported switch links. Other observed controls are not restored."})
            if links is None:
                if _outside(result, before, after, {(edit.channel_id, edit.field)},
                            confirmed=edit.field != "solo" and index + 1 == len(edits)) and edit.field != "solo":
                    result["changed"].append(AppliedMixerEdit(
                        channel_id=edit.channel_id, field=edit.field, before=value, after=target,
                        request_id=str(request_id), linked_changes=[],
                        **({"requested_db": edit.value} if edit.field == "volume_db" and target != edit.value else {})))
                    result.pop("observed_value")
                    if index + 1 < len(edits):
                        result["not_attempted"] = [MixerField(channel_id=e.channel_id, field=e.field)
                                                   for e in edits[index + 1:]]
                    return result
                raise BridgeError("The mixer changed outside the effects Cubase could verify.", outcome="unknown")
            result["changed"].append(AppliedMixerEdit(channel_id=edit.channel_id, field=edit.field, before=value,
                                                     after=target, request_id=str(request_id), linked_changes=links,
                                                     **({"requested_db": edit.value} if edit.field == "volume_db" and target != edit.value else {})))
            result.pop("observed_value")
            result["status"] = "applied"
            before = after
        except BridgeError as exc:
            outcome = "unknown" if awaiting_readback and exc.outcome == "not_submitted" else exc.outcome
            result.update(status="incomplete", failed_edit_index=index, error=str(exc),
                          failed_outcome=outcome, request_id=str(request_id or exc.request_id) if request_id or exc.request_id else None)
            # Say exactly what is in effect: the earlier edits in 'changed', whether the failed one reads back at its
            # requested value, and the edits that were never sent.
            observed = result.get("observed_value")
            result["failed_edit"] = {"channel_id": edit.channel_id, "field": edit.field, "requested": edit.value,
                                     "observed": observed,
                                     **_fader_evidence(edit, reply, before, project),
                                     "reads_back_as_requested": _reads_as_requested(edit, observed, reply)}
            result["not_attempted"] = [MixerField(channel_id=e.channel_id, field=e.field) for e in edits[index + 1:]]
            return result
    return result
