"""R20-C: MixConsole edits, sends, routing and insert slots on Cubase 16, in the 15 result shapes.

The 15 tool code verifies a mixer write against complete channel frames; the 16 bridge reads one field at a time from
memory and verifies each write itself (compare-and-set, readback, journal). So these cores read exactly the fields the
call touches and send one native write per requested change, in the order asked. `s` is a host16_session.Session16.
"""
from __future__ import annotations

import re
import struct

from . import host16_reads as R, host16_outcomes as O, host16_contract as C
from .lenient import clamp_level
from .mailbox import BridgeError

FIELD = "set_mixer_field_raw"
GET = "set_channel_parameter"
VOLUME = "set_mixer_volume_db"
SOLO = "set_mixer_solo_transition"
ROUTES = "inspect_mixer_routing_destinations"
PREPARE = "prepare_mixer_routing_destinations"
ASSIGN = "assign_mixer_routing_destination"
SWITCHES = frozenset({"mute", "solo", "recordEnable", "monitor", "readEnable", "writeEnable", "send_on", "send_pre",
                      "phaseInvert", "preLowCutOn", "preHighCutOn"})
# mode-g key of each writable field ({slot} is 0-based)
KEYS = {"mute": "mute", "solo": "solo", "pan": "panner:panX", "volume_raw": "volume", "recordEnable": "recordEnable",
        "monitor": "monitor", "readEnable": "readEnable", "writeEnable": "writeEnable",
        "preGain": "inputGain", "phaseInvert": "inputPhase", "preLowCut": "lowCutFreq", "preHighCut": "highCutFreq",
        "preLowCutOn": "lowCutOn", "preHighCutOn": "highCutOn",
        "send_on": "Sends[{slot}]:on", "send_pre": "Sends[{slot}]:prePost", "send_volume": "Sends[{slot}]:volume",
        "send_pan": "Sends[{slot}]:panner:panX"}
# mixer_edit argument -> native field, in the order 15 applies them
CHANNEL = (("record_enable", "recordEnable"), ("monitor", "monitor"), ("automation_read", "readEnable"),
           ("automation_write", "writeEnable"), ("phase_invert", "phaseInvert"), ("pre_gain", "preGain"),
           ("pre_low_cut", "preLowCut"), ("pre_high_cut", "preHighCut"), ("pre_low_cut_on", "preLowCutOn"),
           ("pre_high_cut_on", "preHighCutOn"))


def refusal_text(reply, code) -> str:
    from .mixer_write import refusal_text as text
    return text(reply, code)


def _f32(value: float) -> float:
    return struct.unpack("<f", struct.pack("<f", float(value)))[0]


def _text(value: float) -> str:
    return str(int(value)) if float(value).is_integer() else repr(_f32(value))


def _switch(raw) -> bool | None:
    return None if raw is None else bool(raw)


UNDO_NOTE = ("Every changed control is its own Cubase edit. The project's Undo does not contain it, and a MixConsole undo step is not "
             "verified. To go back, set the previous value again.")


def _track_source(s, ref, binding, *, slot_control=False):
    """One origin per target. The same channel can be addressed through distinct tracks."""
    enabled = ((getattr(s.only, "status", None) or {}).get("read_chain") or {}).get("mixer_write") or {}
    if slot_control:
        # Pre-slot bridges also emit track_mix_path for faders. That alone
        # does not mean the native switch parser accepts a source suffix.
        if enabled.get("slot_track_scope_v1") is not True:
            return ref, ""
    elif enabled.get("track_mix_scope_v1") is not True and "track_mix_path" not in binding:
        return ref, ""  # legacy: a fresh explicit join just before each setter
    path = binding.get("track_mix_path")
    parts = path.split(".") if isinstance(path, str) else []
    if (not parts or parts[-1] != ref or len(parts) != len(set(parts))
            or not all(R._HEX.fullmatch(part) for part in parts)):
        raise BridgeError("The mixer track path is missing or contradictory. Refresh the track/channel inventory.",
                          outcome="not_submitted")
    return ref, f":source_track={s.project.root}/{path}"


def _source_report(project_id, source):
    if source[1]:
        return {"source_track_id": f"{project_id}.{source[0]}", "source_check": "native"}
    # The old per-track JOIN and the setter remain two mailbox exchanges.
    return {"source_track_id": f"{project_id}.{source[0]}", "source_check": "legacy_join",
            "source_check_atomic": False}


# inspect_channel_automation_lane's read-only controlError, not a failed
# exchange. Only the following 16 build gaps have a static-control fallback.
# In particular a missing track, unresolved instance or changed frame is not
# a capability declaration. A named plug-in owner never takes this route.
def _stock_lane_gap204(lane, key=None):
    if (not isinstance(lane, dict) or lane.get("ok") is not False
            or lane.get("read_only_project") is not True or lane.get("mutation_submitted") is not False
            or lane.get("project_touched") is not False):
        return False
    # Match the actual native failure envelope, including optional provenance.
    # A simultaneous busy/unknown/crash/scope payload cannot qualify.
    if lane.keys() - {"ok", "error", "read_only_project", "mutation_submitted", "project_touched",
                      "id", "pid", "thread", "protocol", "trial", "publish_retries", "publish_retries_of",
                      "modulation_step_wait_ms", "modulation_step_still_open",
                      "expected_pid", "active_root", "active_project_root", "expected_root", "project_root",
                      "track_ref", "parameter_key"}:
        return False
    code = lane.get("error")
    if key is not None and key not in ("volume", "pan", "mute") and not re.fullmatch(r"send[0-9]+_level", key):
        return False
    if code == "pan_lane_needs_lane_owner_device_unconfirmed_on_build":
        return key is None or key == "pan"
    if code == "send_level_lane_owner_mapping_unavailable_on_build":
        return key is None or key.startswith("send")
    return code in ("track_class_without_pinned_automation_node",
                    "track_kind_not_walked_at_root_in_this_build(audit=1_shows_it)",
                    "automation_node_route_never_compared_live_for_this_track_kind",
                    "owner_track_inside_a_folder_unconfirmed_on_build")


def _priority_identity204(lane, project, ref, key):
    from .host16_ladder import _check_scope
    if not isinstance(lane, dict):
        raise BridgeError("No automation readback. No mixer setter was sent.", outcome="not_submitted")
    _check_scope(project, lane, project=True)
    send = re.fullmatch(r"send([0-9]+)_level", key)
    native = 0x1001 if send else {"pan": 0x1069, "volume": 0x401, "mute": 0x403}.get(key)
    slot = lane.get("send_slot")
    if (not R._automation_scope_matches(lane, project)
            or lane.get("track_ref", ref) != ref or lane.get("parameter_key", key) != key
            or (native is not None and "formal_native_key" in lane and lane["formal_native_key"] != native)
            or (send and "send_slot" in lane and (type(slot) is not int or slot != int(send[1])))
            or (send and lane.get("parameter_key_resolution", "native_key_0x1001_with_send_slot_owner")
                != "native_key_0x1001_with_send_slot_owner")
            or ("expected_pid" in lane and lane["expected_pid"] != project.pid)
            or lane.get("read_only_project") is False or lane.get("read_only") is False
            or C.executed(lane) or O.uncertain(lane) or lane.get("session_changed")
            or lane.get("host_fault") or lane.get("plugin_fault") or lane.get("busy")
            or lane.get("same_instance_verified") is False or lane.get("ok") is True and lane.get("error")):
        why = lane.get("error") or "automation scope or host state changed"
        raise BridgeError(f"Cannot confirm the automation lane for {key}: {why}. No mixer setter was sent.",
                          outcome="not_submitted", request_id=lane.get("id"))


def _report_gap204(mixer, out):
    gaps = getattr(mixer, "_priority_gaps204", None)
    if gaps and isinstance(gaps, list) and isinstance(out, dict):
        out["automation_read_unavailable"] = list(gaps)


def _add_gap(mixer, shown, channel_id, key, reason, number=None):
    if not isinstance(getattr(mixer, "_priority_gaps204", None), list):
        mixer._priority_gaps204 = []
    mixer._priority_gaps204.append({"channel": shown, "channel_id": channel_id, "parameter_key": key,
                                    "reason": reason, "request_id": str(number) if number else None})


def _name_gaps(mixer, exc):
    """The same error, with the lanes that could not be checked before it."""
    gaps = getattr(mixer, "_priority_gaps204", None)
    if gaps and isinstance(gaps, list):
        exc.args = (f"{exc} Automation not checked: " + "; ".join(f"{g['parameter_key']} of {g['channel']} ({g['reason']})" for g in gaps) + ".",
                    *exc.args[1:])
    return exc


def _directory310(s, *, scoped_send=False):
    if R._directory_controls310(s.only, scoped_send=scoped_send):
        return Mixer(s, controls_only=True)
    return Mixer(s)


class Mixer:
    """The channels of the active project for one call."""

    def __init__(self, s, *, controls_only=None, send_bindings=False) -> None:
        self.s, self.project = s, s.project
        # Plug-in scope, insert digest and mixdown targets use the full channel order,
        # active controls and identity, but no send slots. The additional
        # owner, controller and slot checks remain on their original calls.
        if controls_only is None and getattr(getattr(s, "turn", None), "tool", None) in (
                "plugin_load", "plugin_remove", "plugin_slot_control", "plugins_read_slots",
                "plugin_parameters_read", "plugin_parameters_set", "instrument_preset_load",
                "automation_read", "automation_edit",
                "channel_strip_read", "channel_strip_edit",
                "audio_export_render(mixdown_start)"):
            controls_only = R._directory_controls310(s.only)
        if controls_only:
            self.frame, self.state = R._mixer_frame(s.real, s.project, s.only, "inspect_mixer_controls_state")
        elif send_bindings:
            self.frame, self.state = R._mixer_frame(s.real, s.project, s.only, send_bindings=True)
        else:
            self.frame, self.state = R._mixer_frame(s.real, s.project, s.only)
        self.channels = self.state["channels"]
        self._refs: dict = {}
        self._owners = None

    def _inventory(self):
        if self._owners is None and R._has_map(self.project, self.s.only):
            self._owners = R._join_map(self.s.real, self.project, self.s.only)
        return self._owners

    def resolve(self, target: str, *, origin=None) -> str:
        complete = getattr(self, "state", {}).get("complete") and not getattr(self, "frame", {}).get("unknown_class_nodes")
        folded = None
        if not R.scoped_id(target):
            named = R._channel_names312(self.channels, target, complete)
            if len(named) > 1:
                raise BridgeError(f"{len(named)} mixer channels are named {target!r}. Pass one channel ID "
                                  "from mixer_read.", outcome="not_submitted")
            if len(named) == 1:
                # Some setters (plug-in load, Channel Strip) do not pass origin.
                # Preserve their existing track lookup too. A folded mixer name
                # must not silently redirect a request previously bound to a track.
                if named[0]["name"] != target:
                    folded = named[0]["id"]
                else:
                    target = named[0]["id"]
        ids = {ch["id"] for ch in self.channels}
        if target not in ids and not (R.scoped_id(target) and
                (R._MIXER_ID.fullmatch(target.lower()) or not target.lower().startswith(self.project.id + "."))):
            owners = self._inventory()
            if owners is not None:
                return R._mapped_channel(owners, self.project, target, ids, origin=origin,
                                         tree=R._tree_of(self.s.real, self.project, self.s.only),
                                         folded=folded, former_names=complete)
        return R.resolve_channel(self.s.real, self.project, self.s.only, target, self.channels,
                                 origin=origin, folded=folded, former_names=complete)

    def _source(self, ref, binding):
        return _track_source(self.s, ref, binding)

    def resolve_edit(self, target, *, slot_control=False):
        origin = {}
        channel = self.resolve(target, origin=origin)
        if slot_control and origin:
            return channel, _track_source(self.s, **origin, slot_control=True)
        return channel, self._source(**origin) if origin else None

    def _legacy_join(self, channel_id, source):
        if source and not source[1]:
            from .batch_scope import fresh_reads
            with fresh_reads():
                actual = R._join(self.s.real, self.project, source[0])
            if actual is None or actual["channel_track_id"] != self.native(channel_id):
                raise BridgeError("The original track no longer maps to the requested mixer channel. No setter sent.",
                                  outcome="not_submitted")

    def _control(self, command, channel_id, source, *, writes=False, checkpoint=None):
        if source is None:
            return (self.s.native(command, writes=True, checkpoint=checkpoint) if writes
                    else self.s.native(command))
        ref, suffix = source
        if not suffix:
            if not writes:
                return self.s.native(command)
            # Cold W1 preparation may take several requests. Verify only after
            # preparation and never nest a join inside a staged mailbox write.
            from .host16_ladder import MixerPreflight
            return self.s.native(command, writes=True, checkpoint=MixerPreflight(
                checkpoint, lambda: self._legacy_join(channel_id, source)))
        reply = (self.s.native(command + suffix, writes=True, checkpoint=checkpoint) if writes
                 else self.s.native(command + suffix))
        if not isinstance(reply, dict):
            reply = {"ok": False, "error": "No scoped mixer reply.", "result_unknown": writes}
        if reply.get("ok") is not True and not (writes and C.executed(reply)):
            return reply
        if (reply.get("source_track_ref") == ref and reply.get("source_track_verified") is True
                and reply.get("track_id", self.native(channel_id)) == self.native(channel_id)
                and reply.get("pid", self.project.pid) == self.project.pid
                and reply.get("active_root", self.project.root) == self.project.root):
            return reply
        if not writes:
            raise BridgeError("The mixer track read did not confirm its source. No setter sent.",
                              outcome="not_submitted", request_id=reply.get("id"))
        # An acknowledgment was lost or contradicts the source. The host may
        # already have changed the old channel. Preserve all raw observations.
        reply = {**reply, "ok": False, "result_unknown": True, "do_not_replay": True,
                 "error": reply.get("error") or "The mixer write did not confirm its original track. Do not replay."}
        turn = getattr(self.s, "turn", None)
        if hasattr(turn, "hold") and getattr(turn, "uncertain_write", None) is None:
            turn.hold(command.partition(":")[0], reply)
        return reply

    def native(self, channel_id: str) -> str:
        if not channel_id.startswith(self.project.id + ".") or not any(c["id"] == channel_id for c in self.channels):
            raise BridgeError(f"Channel {channel_id!r} is not in the current project. Refresh mixer_read.",
                              outcome="not_submitted")
        return channel_id[len(self.project.id) + 1:]

    def track_ref(self, channel_id: str) -> str | None:
        """The project track of a channel, by the bridge's own track -> channel join."""
        native = self.native(channel_id)
        if native not in self._refs:
            owners = self._inventory()
            if owners is not None:
                self._refs[native] = R._mapped_ref(owners, native)
                return self._refs[native]
            self._refs[native] = None
            from .host16_automation_rows import any_track
            named = next((c.get("name") for c in self.channels if c["id"] == channel_id), None)
            every = any_track(self.s.only)
            # the name only decides which track is asked first; the bridge's native join decides
            for ref, node in sorted(R._tracks(self.s.tree()).items(), key=lambda x: every and x[1].get("name") != named):
                if every or "audio" in str(node.get("native_class_family")) or "instrument" in str(node.get("native_class_family")):
                    joined = R._join(self.s.real, self.project, ref)
                    if joined is not None:
                        self._refs[joined["channel_track_id"]] = ref
                    if every and self._refs[native] is not None:
                        break
        return self._refs.get(native)

    # ---- one field
    def get(self, channel_id: str, field: str, slot: int = 0, *, source=None) -> dict:
        key = KEYS[field].format(slot=slot)
        native = self.native(channel_id)
        reply = self._control(f"{GET}:{native}|g|0:{key}", channel_id, source)
        if reply.get("ok") is True and (reply.get("key", key) != key or reply.get("mode", "g") != "g"
                or reply.get("track_id", native) != native or reply.get("active_root", self.project.root) != self.project.root
                or reply.get("pid", self.project.pid) != self.project.pid or reply.get("read_only") is False):
            raise BridgeError(f"{key} of {channel_id}: mixer project, channel or control changed. Refresh mixer_read.",
                              outcome="not_submitted", request_id=reply.get("id"))
        if reply.get("ok") is not True or not R._num(reply.get("raw")):
            raise BridgeError(f"{key} of {channel_id}: {reply.get('error') or 'no value'} ({self.s.only.label}). "
                              "Nothing was written.", outcome="not_submitted", request_id=reply.get("id"))
        return reply

    def raw(self, channel_id: str, field: str, slot: int = 0) -> float:
        return float(self.get(channel_id, field, slot)["raw"])

    def value(self, field: str, raw: float):
        return bool(raw) if field in SWITCHES else raw

    def scope(self, channel_id: str, active: bool = False) -> str:
        return (f"expected_pid={self.project.pid}:{'expected_active_root' if active else 'expected_root'}="
                f"{self.project.root}:track_id={self.native(channel_id)}")

    def _send_control(self, command, ch, source, checkpoint, slot, send_scope):
        """The send and the destination have independent identities."""
        if send_scope is None:
            return self._control(command, ch, source, writes=True, checkpoint=checkpoint)
        dest, level = send_scope
        if type(dest) is not int or not -(1 << 31) <= dest < (1 << 31):
            raise BridgeError("Invalid destination of the send.", outcome="not_submitted")
        if level is not None and (type(level) not in (int, float) or not 0 <= level <= 1):
            raise BridgeError("Invalid last observed send level.", outcome="not_submitted")
        caps = ((getattr(self.s.only, "status", None) or {}).get("read_chain") or {}).get("mixer_write") or {}
        if caps.get("send_destination_scope_v1") is not True:
            # Backwards compatibility. This is a fresh observation before the
            # request is staged, not a claim that an old bridge checked in-call.
            from .host16_ladder import MixerPreflight
            def check_send():
                menu = _routing(self.s, self, ch, "send", slot + 1)
                current = (menu.get("current") or {}).get("native_id")
                if type(current) is not int or current != dest:
                    raise BridgeError("The send destination changed before the edit.", outcome="not_submitted")
                if level is not None:
                    cells = send_read(self.s, ch, slot + 1, mixer=self, ch=ch, routing=menu)["controls"]
                    gain = cells.get("level_normalized")
                    if type(gain) not in (int, float) or not 0 <= gain <= 1 or _f32(gain) != _f32(level):
                        raise BridgeError("The send level changed before activation.", outcome="not_submitted")
            return self._control(command, ch, source, writes=True,
                                 checkpoint=MixerPreflight(checkpoint, check_send))
        command += f":send_destination={dest}"
        if level is not None:
            command += f":send_level={_text(level)}"
        result = self._control(command, ch, source, writes=True, checkpoint=checkpoint)
        if not isinstance(result, dict):
            result = {}
        if result.get("ok") is False and not C.executed(result):
            return result
        echoed = result.get("send_expected_level")
        if (result.get("send_destination_verified") is True
                and type(result.get("send_destination")) is int and result["send_destination"] == dest
                and (level is None or type(echoed) in (float, int) and 0 <= echoed <= 1
                     and _f32(echoed) == _f32(level))):
            return result
        return {**result, "ok": False, "result_unknown": True, "automatic_retry_allowed": False,
                "error": "The reply did not verify the original send destination and control."}
    def set(self, channel_id: str, field: str, value, *, slot: int = 0, checkpoint=None, source=None,
            expected_raw=None, expected_solo=None, send_scope=None, refuse_change=None) -> dict:
        """One compare-and-set. {status: applied | no_change | incomplete, before, after, request_id, error}."""
        target = _f32(1.0 if value is True else 0.0 if value is False else value)
        from .host16_mixer_cells import field_text
        cell = self.get(channel_id, field, slot, source=source)
        if moved := _moved(cell, field, expected_raw, target):
            return moved
        before = float(cell["raw"])
        out = {"status": "no_change", "before": self.value(field, before), "after": self.value(field, before),
               "before_raw": before, "after_raw": before, "requested_raw": target,
               "raw_unit": "switch" if field in SWITCHES else "normalized"}
        if field_text(cell) is not None:
            out["display_before"] = field_text(cell)
        if _f32(before) == target:
            self._legacy_join(channel_id, source)
            if "display_before" in out:
                out["display_after"] = out["display_before"]
            else:
                out["display_unavailable_reason"] = (cell.get("display_unavailable_reason")
                                                     or cell.get("display_reason") or "native_text_not_returned")
            return out
        if refuse_change is not None:
            return refuse_change
        extra = f":expected_solo={expected_solo}" if field == "mute" and expected_solo else ""
        if field == "writeEnable":
            extra = f":expected_read={int(bool(self.raw(channel_id, 'readEnable')))}"
        reply = self._send_control(f"{FIELD}:{self.scope(channel_id)}:field={field}:send_slot={slot}:expected_raw={_text(before)}"
                              f":value={_text(target)}{extra}", channel_id, source, checkpoint, slot, send_scope)
        out.update(_gesture_evidence(reply))
        input_miss = self._input_miss446(field, before, target, reply)
        if not input_miss:
            if disputed := self._disputed_control(FIELD, reply):
                return {**out, **disputed}
        key = KEYS[field].format(slot=slot)
        native = self.native(channel_id)
        if ((reply.get("ok") is True or reply.get("mutation_submitted") is True)
                and (reply.get("operation", FIELD) != FIELD or reply.get("key", key) != key
                     or reply.get("field", field) != field or reply.get("track_id", native) != native
                     or reply.get("active_root", self.project.root) != self.project.root
                     or reply.get("pid", self.project.pid) != self.project.pid
                     or field.startswith("send_") and reply.get("send_slot", slot) != slot)):
            return {**out, "request_id": str(reply.get("id")), "status": "incomplete", "after": None,
                    "after_raw": None, "result_unknown": True, "outcome": "unknown", "do_not_replay": True,
                    "error": "Mixer readback refers to a different target. Check the control before another edit."}
        if moved := _submit_change(reply, field, expected_raw, target):
            return moved
        result = self._settle(out, reply, lambda side: self.value(field, float(side["raw"])), input_miss=input_miss)
        # Preserve the exact observation even when the requested effect was
        # not confirmed. This is not "after" for restores or dependent edits.
        if (result.get("result_unknown") and reply.get("result_unknown") is True
                and reply.get("error") == "mixer_field_raw_not_verified_preserve_receipt"
                and reply.get("field") == field and reply.get("key") == key
                and reply.get("source_track_verified") is not False
                and (not source or not source[1] or (reply.get("source_track_verified") is True
                     and reply.get("source_track_ref") == source[0]))
                and (not source or reply.get("source_track_ref", source[0]) == source[0])
                and ("requested_raw" not in reply or (R._num(reply["requested_raw"])
                     and 0 <= reply["requested_raw"] <= 1 and _f32(reply["requested_raw"]) == target))
                and reply.get("mutation_submitted") is True and reply.get("journal_complete") is True
                and reply.get("same_parameter_and_project_verified") is True
                and not reply.get("session_changed") and not reply.get("scope_changed")):
            post = reply.get("after")
            raw = reply.get("after_raw")
            side = post.get("raw") if isinstance(post, dict) else None
            if (R._num(raw) and R._num(side) and 0 <= raw <= 1 and 0 <= side <= 1
                    and _f32(raw) == _f32(side)
                    and (field not in SWITCHES or raw == side and raw in (0, 1))):
                result.update(observed_raw=raw, native_observation=self.value(field, raw),
                              observation_source="same_parameter_after_setter")
                if field in ("recordEnable", "monitor") and target == 1 and raw == 0:
                    result["observation_note"] = ("Cubase still reported Off. Check the channel input with "
                                                  "routing_read(route='input'). No routing change was made.")
        if field == "mute" and result["status"] == "applied":
            if expected_solo and reply.get("verified_solo_context", expected_solo) != expected_solo:
                return {**result, "status": "incomplete", "outcome": "unknown", "result_unknown": True,
                        "do_not_replay": True, "error": "Mute readback reports another Solo context. Do not replay."}
            if _token(reply.get("solo_frame")):
                result["solo_frame"] = reply["solo_frame"]
        text = (None if reply.get("display_reason") or reply.get("display_unavailable_reason")
                else field_text(reply.get("after")))
        if result["status"] == "applied" and text is not None and result.get("after") is not None:
            result["display_after"] = text
        elif result["status"] == "no_change" and "display_before" in out:
            result["display_after"] = out["display_before"]
        else:
            result["display_unavailable_reason"] = (reply.get("display_unavailable_reason") or
                                                     reply.get("display_reason") or "native_text_not_returned")
        return result

    @staticmethod
    def _input_miss446(field, before, target, reply):
        # Require the bridge's terminal verdict and its actual observations.
        # A matching number alone never settles an old or disputed request.
        if (field not in ("recordEnable", "monitor") or reply.get("input_switch_observed_unchanged") is not True
                or reply.get("outcome") != "not_applied" or reply.get("error") != "input_switch_unchanged_after_setter"
                or O.uncertain(reply) or reply.get("scope_changed") or reply.get("pending_receipt")
                or reply.get("source_track_verified") is False
                or not all(reply.get(k) for k in ("field", "key", "pid", "active_root", "track_id", "id"))
                or reply.get("setter_calls") != 1
                or any(reply.get(k) is not True for k in ("mutation_submitted", "edit_closed",
                       "same_parameter_and_project_verified", "journal_complete"))
                or any(reply.get(k) is not False for k in ("ok", "effect_verified", "result_unknown", "receipt_pending",
                       "automatic_retry_allowed", "automatic_rollback"))
                or (before, target) not in ((0, 1), (1, 0))):
            return False
        for side in ("before", "after"):
            cell = reply.get(side)
            if not isinstance(cell, dict) or not all(R._num(v) and v == before
                                                     for v in (reply.get(side + "_raw"), cell.get("raw"))):
                return False
        return R._num(reply.get("requested_raw")) and reply["requested_raw"] == target

    def _disputed_control(self, operation, reply):
        if reply.get("ok") is True or O.uncertain(reply) or not C.executed(reply):
            return None
        turn = getattr(self.s, "turn", None)
        if hasattr(turn, "hold"):
            turn.hold(operation, reply)
        return O.unknown(reply, after=None, after_raw=None)

    @staticmethod
    def _settle(out: dict, reply: dict, read, *, input_miss=False) -> dict:
        out["request_id"] = str(reply.get("id"))
        from .prewrite_refusals import gesture_conflict
        if O.uncertain(reply) or gesture_conflict(reply):
            out.update(status="incomplete", after=None, after_raw=None, outcome="unknown",
                       result_unknown=True, do_not_replay=True, automatic_retry_allowed=False,
                       error=reply.get("error") or "The mixer result is unknown. Do not replay.")
            return out
        from .prewrite_refusals import gesture_next
        if todo := gesture_next(reply):     # opened and closed, nothing set: not again by itself, but no reason to hold what follows
            out.update(status="incomplete", after=None, after_raw=None, submitted=False, outcome="not_submitted",
                       error=f"{reply['error']}. {todo}")
            return out
        if C.replay_forbidden(reply) and reply.get("ok") is not True:
            out.update(do_not_replay=True, automatic_retry_allowed=False)
        if (reply.get("ok") is False and reply.get("error") == "no_change_requested"
                and not reply.get("mutation_submitted") and not reply.get("result_unknown")):
            return {**out, "status": "no_change"}
        after = reply.get("after")
        nested = after.get("raw") if isinstance(after, dict) else None
        raw = reply.get("after_raw", nested)
        valid = R._num(raw) and 0 <= raw <= 1 and (out.get("raw_unit") != "switch" or raw in (0, 1))
        conflict = nested is not None and (not valid or not R._num(nested) or
                                            not 0 <= nested <= 1 or _f32(raw) != _f32(nested))
        out["after_raw"] = raw if valid and not conflict else None
        out["after"] = read({"raw": raw}) if out["after_raw"] is not None else None
        verified = reply.get("ok") is True and reply.get("effect_verified") is True
        # Match host16_mixer_write.inc closeEnough and out.accepted. Keep
        # both raw numbers even for a harmless normalized round-trip.
        requested = out["requested_raw"]
        limit = 0 if out["raw_unit"] == "switch" else _f32(1e-6)
        mismatch = valid and not conflict and abs(_f32(_f32(raw) - requested)) > limit
        if mismatch:
            out["raw_matches_request"] = False
        echoed = reply.get("requested_raw", requested)
        bad_request = not R._num(echoed) or not 0 <= echoed <= 1 or _f32(echoed) != requested
        if input_miss and mismatch and not conflict and not bad_request and raw == out["before_raw"]:
            out.update(status="incomplete", outcome="not_applied", submitted=True, result_unknown=False,
                       receipt_pending=False, do_not_replay=True, automatic_retry_allowed=False, retryable=False,
                       native_error=reply["error"], observed_raw=raw, native_observation=out["after"],
                       observation_source="same_parameter_after_setter", reads_back_as_requested=False,
                       error="Cubase left the input switch " + ("On" if raw else "Off") + " after the gesture.")
            if requested == 1:
                out["observation_note"] = ("Check the channel input with routing_read(route='input'). "
                                           "No routing change was made.")
            return out
        if (reply.get("result_unknown") or conflict or verified and
                (not valid or mismatch or bad_request or reply.get("same_parameter_and_project_verified") is False
                 or reply.get("journal_complete") is False or reply.get("mutation_submitted") is False)):
            out.update(status="incomplete", result_unknown=True, outcome="unknown", do_not_replay=True,
                       submitted=reply.get("mutation_submitted") is True,
                       error=reply.get("error") or "The mixer readback could not be confirmed. Do not repeat the edit.")
        elif verified:
            out["status"] = "applied"
        else:
            out.update(status="incomplete", error=refusal_text(reply, reply.get("error") or "Cubase did not verify this mixer write."),
                       submitted=reply.get("mutation_submitted") is True)
        return out

    def volume(self, channel_id: str, db: float, *, slot: int | None = None, checkpoint=None, source=None,
               expected_raw=None, send_scope=None, refuse_change=None, frame_raw=None) -> dict:
        """Fader or send level in dB. The bridge puts it on Cubase's own fader curve and reports the dB it reads."""
        from .host16_mixer_cells import gain_observation
        field = "volume_raw" if slot is None else "send_volume"
        key = KEYS[field].format(slot=slot or 0)
        cell = self.get(channel_id, field, slot or 0, source=source)
        sampled = (frame_raw is not None and expected_raw is None and slot is None and send_scope is None
                   and refuse_change is None and _sampled_fader(self.s))
        initial = expected_raw if expected_raw is not None else frame_raw
        moved = _moved(cell, "volume_db", initial, db)
        if moved and not sampled:
            if slot is None:
                try:
                    context = _fader_context(self, channel_id)
                except Exception:
                    # Diagnostics cannot invalidate the original refusal or undo an applied prefix.
                    context = None
                if context:
                    moved["volume_modulation"] = context
                    moved["error"] += (" A later read found active volume modulation. The two readings may include "
                                       "modulation and do not establish the base level or who changed it. "
                                       "Do not replay this batch. For a static trim, use the channel's base fader in Cubase.")
            return moved
        before = float(cell["raw"])
        # A moving display crossing the target isn't a confirmed no-op.
        if not moved and 0 <= before <= 1 and (same := _unchanged_level(cell, db)) is not None:
            self._legacy_join(channel_id, source)
            return {"status": "no_change", "before_raw": before, "after_raw": before,
                    "before": same["accepted_db"], "after": same["accepted_db"], "requested_db": db,
                    "setter_calls": 0, "submitted": False, **same}
        if refuse_change is not None:
            return refuse_change
        native = self.native(channel_id)
        witness = f"frame_raw={_text(frame_raw)},{_text(before)}" if sampled else f"expected_raw={_text(before)}"
        reply = self._send_control(f"{VOLUME}:{self.scope(channel_id, True)}:{witness}:db={db:.9g}"
                              + (f":send_slot={slot}" if slot is not None else ""),
                              channel_id, source, checkpoint, slot, send_scope)
        out = {"status": "no_change", "before_raw": before, "request_id": str(reply.get("id")), "requested_db": db}
        out.update(_gesture_evidence(reply))
        if disputed := self._disputed_control(VOLUME, reply):
            return {**out, **disputed}
        from .prewrite_refusals import gesture_conflict
        uncertain = O.uncertain(reply) or bool(reply.get("result_unknown")) or gesture_conflict(reply)
        # R20 has native effect_verified + db_after only. Its legacy control fields
        # are not a same-parameter display receipt. W2f adds a scoped echo.
        legacy = not any(k in reply for k in ("same_parameter_and_project_verified", "track_id", "accepted_db",
                                               "display_step_db", "observed_display"))
        controls = (reply.get("field", field) == field and reply.get("key", key) == key
                    and reply.get("send_slot", slot or 0) == (slot or 0))
        scoped = (reply.get("operation", VOLUME) == VOLUME and reply.get("track_id", native) == native
                  and reply.get("active_root", self.project.root) == self.project.root
                  and reply.get("pid", self.project.pid) == self.project.pid
                  and reply.get("same_parameter_and_project_verified", True) is True
                  and (controls or legacy))
        if not uncertain and scoped and controls and (change := _submit_change(reply, "volume_db", initial, db)):
            return change
        if (sampled and moved and not uncertain and scoped and controls
                and reply.get("error") == "mixer_field_expected_value_identity_or_context_changed_no_setter"
                and reply.get("mutation_submitted") is False and reply.get("setter_calls") == 0):
            return {**moved, "request_id": str(reply.get("id")), "native_error": reply["error"]}
        if (not uncertain and scoped and controls and reply.get("ok") is False and reply.get("error") == "no_change_requested"
                and not reply.get("mutation_submitted") and not reply.get("result_unknown")):
            observed = gain_observation(cell, db, unchanged=True)
            return {**out, **observed, "after": observed.get("accepted_db"), "after_raw": before}
        if not scoped:
            if sampled and reply.get("mutation_submitted") is True:
                out.update(submitted=True, setter_calls=reply.get("setter_calls"), automatic_retry_allowed=False)
            return {**out, "status": "incomplete", "outcome": "unknown", "result_unknown": True,
                    "do_not_replay": True, "error": "The fader or project changed. Read the mixer before any further edit."}
        if sampled and (reply.get("volume_modulation") is not None or (moved and reply.get("ok") is True)):
            return _motion_receipt(reply, out, frame_raw, before, db, uncertain or not controls)
        out.update(after=reply.get("db_after"), after_raw=reply.get("after_raw"))
        for k in ("db_target_on_curve", "requested_raw", "same_parameter_and_project_verified", "rolled_back"):
            if k in reply:
                out[k] = reply[k]
        if reply.get("ok") is True and reply.get("effect_verified") is True and not uncertain:
            out["status"] = "applied"
            from .host16_mixer_cells import db_field
            from .mixer_write import _same_raw
            if (not controls or not 0 <= before <= 1
                    or not _same_raw(reply.get("before_raw", before), before)):
                out.update(before=None, before_why="fader_before_scope_mismatch")
            elif why := db_field(cell, out, "before"):
                out["before_why"] = why
            if legacy and not controls:
                out.update(display_unavailable_reason="legacy_control_echo_conflict",
                           display_scope_verified=False)
            else:
                out.update(gain_observation(reply, db))
            if out.get("after") is None:
                out["after"] = out.get("accepted_db")
        else:
            out.update(status="incomplete", error=refusal_text(reply, reply.get("error") or "Cubase did not verify this level."),
                       submitted=reply.get("mutation_submitted") is True)
            from .prewrite_refusals import gesture_next
            if uncertain:
                out.update(result_unknown=True, do_not_replay=True, automatic_retry_allowed=False, outcome="unknown")
            elif todo := gesture_next(reply):
                out.update(outcome="not_submitted", error=f"{reply['error']}. {todo}")
        return out

    def solo(self, channel_id: str, on: bool, policy: str, *, checkpoint=None, source=None,
             expected_raw=None, expected_frame=None) -> dict:
        """A known frame is binding. Only legacy callers without a frame may obtain it from a no-setter refusal."""
        if source or expected_raw is not None:
            cell = self.get(channel_id, "solo", source=source)
            if moved := _moved(cell, "solo", expected_raw, int(on)):
                return moved
            before = float(cell["raw"])
        else:
            before = self.raw(channel_id, "solo")
        out = {"status": "no_change", "before": bool(before), "after": bool(before),
               "before_raw": before, "after_raw": before, "requested_raw": int(on), "raw_unit": "switch"}
        if bool(before) is on:
            self._legacy_join(channel_id, source)
            return out
        # P56 can supply the actual switch frame in the same initial read as the
        # channel controls. Only old bridges without it need a no-setter probe.
        frame = expected_frame or "0" * 15 + "1"
        for _ in range(1 if expected_frame else 2):
            reply = self._control(f"{SOLO}:{self.scope(channel_id, True)}:expected_frame={frame}:expected_raw={_text(before)}"
                                  f":value={int(on)}:effect_policy={policy}", channel_id, source, writes=True, checkpoint=checkpoint)
            new = _token(reply.get("current_frame"))
            if (expected_frame or not new or reply.get("ok") is not False or C.executed(reply)
                    or C.replay_forbidden(reply) or reply.get("session_changed") is True or reply.get("error") not in (
                        "mixer_Solo_full_frame_expected_or_context_changed_no_setter",
                        "mixer_solo_frame_changed", "mixer_solo_frame_changed_no_setter")):
                break
            frame = new
        if moved := _submit_change(reply, "solo", expected_raw, int(on)):
            return moved
        out.update(_gesture_evidence(reply))
        if disputed := self._disputed_control(SOLO, reply):
            return {**out, **disputed}
        out = self._settle(out, reply, lambda side: bool(side["raw"]))
        if out["status"] == "incomplete" and not C.executed(reply) and not out.get("result_unknown"):
            from .prewrite_refusals import missing_solo_frame16
            if hint := missing_solo_frame16(SOLO, reply):
                out.update(error=hint, current_frame=None, current_frame_available=False,
                           native_error=reply["error"], automatic_retry_allowed=False, setter_calls=0)
        if out["status"] == "applied" and (
                reply.get("operation", SOLO) != SOLO or reply.get("effect_policy", policy) != policy
                or "track_id" in reply and f"{self.project.id}.{reply['track_id']}" != channel_id
                or "active_root" in reply and reply["active_root"] != self.project.root
                or "pid" in reply and reply["pid"] != self.project.pid
                or "before_raw" in reply and reply["before_raw"] != before
                or expected_frame and reply.get("frame_before", frame) != frame
                or "frame_after" in reply and reply.get("solo_frame", reply["frame_after"]) != reply["frame_after"]):
            out.update(status="incomplete", result_unknown=True, outcome="unknown", do_not_replay=True,
                       error="Solo readback does not match the requested control or frame. Do not replay.")
        if out.get("automation_write_on") is True and out["status"] == "applied":
            out["write_channel_ids"] = _solo_write_ids(reply, self.project.id)
        links, verified = _solo_links(reply, self.project.id, policy)
        out["linked_changes"] = links
        if reply.get("linked_channel_changes") and not links:
            out["linked_changes_incomplete"] = True
        if links:
            out["linked_changes_verified"] = (verified and out["status"] == "applied"
                                                 and reply.get("frame_before", frame) == frame)
        if out["status"] == "applied":
            after = _token(reply.get("solo_frame")) or _token(reply.get("frame_after"))
            if after:
                out["solo_frame"] = after
            if _token(reply.get("solo_context")):
                out["solo_context"] = reply["solo_context"]
        return out

    # ---- a control driven by its automation curve (15 rule: nothing is written, the curve has priority)
    def curve(self, channel_id: str, key: str, shown: str, *, binding=None, source=None) -> dict | None:
        # A many-to-one channel has no unique inverse. A resolved track already
        # supplies its owner, also checked on the control read and at submission.
        ref = source[0] if source else self.track_ref(channel_id)
        if source and self._owners is not None:
            native = self.native(channel_id)
            if (self._owners.get(ref, {}).get("channel_track_id") != native
                    or any(row.get("conflict_id") == native for row in self._owners.values())):
                raise BridgeError("Conflicting channel evidence for the requested automation lane. Refresh the track list "
                                  "(project_overview), then pass the track ID as channel.", outcome="not_submitted")
        if ref is None:
            _add_gap(self, shown, channel_id, key, "no project track is known for this channel")
            return None
        if binding is not None and (binding.track != ref or binding.project_id != self.project.id):
            raise BridgeError("Plug-in owner changed while checking active automation.", outcome="not_submitted")
        suffix = binding.suffix if binding is not None else ""
        lane = None
        try:
            lane = self.s.native(f"inspect_channel_automation_lane:{self.project.wire}:track_id={ref}:parameter_key={key}{suffix}")
            _priority_identity204(lane, self.project, ref, key)
            if binding is None and (lane.get("ok") is not True or type(lane.get("lane_present")) is not bool):
                raise BridgeError(lane.get("error") or "incomplete lane", outcome="not_submitted", request_id=lane.get("id"))
        except BridgeError as exc:
            if binding is not None:
                raise
            # 15 facade._automation_read_conflicts: whatever the reason, an unreadable lane is left to the write's own
            # scope checks and read-back. The reply names it.
            reason = lane.get("error") if isinstance(lane, dict) else None
            _add_gap(self, shown, channel_id, key, reason or R.gap_reason(exc),
                     getattr(exc, "request_id", None) or (lane.get("id") if isinstance(lane, dict) else None))
            return None
        if binding is not None:
            if binding.scoped and lane.get("error") == "no_lane_for_current_plugin_instance_and_parameter":
                if (lane.get("ok") is not False or not binding._scope_matches(lane)
                        or lane.get("requested_plugin_owner_matched") is False):
                    raise BridgeError("The missing lane does not match this plug-in instance.",
                                      outcome="not_submitted", request_id=lane.get("id"))
                return None
            binding.verify_lane(lane)
        if (lane.get("ok") is not True or lane.get("track_ref", ref) != ref or lane.get("parameter_key", key) != key
                or type(lane.get("lane_present")) is not bool):
            raise BridgeError(f"Could not verify automation read for {key} ({lane.get('error') or 'incomplete lane'}). "
                              "Refresh automation_read before changing the static control.", outcome="not_submitted", request_id=lane.get("id"))
        points = lane.get("points") if isinstance(lane.get("points"), list) else []
        count = lane.get("stored_point_count") or lane.get("points_in_chain") or len(points)
        if lane.get("lane_present") is not True:
            return None
        if not count:
            if lane.get("points_complete") is not False:
                return None
            count = None
        return {"channel": shown, "parameter_key": key, "point_count": count, "value_at_cursor": None}


def _steps(item) -> list[tuple[str, str, object]]:
    """The changes one edit asks for, in the order Cubase 15's tool applies them."""
    out = []
    for attr, field in (("volume_db", "volume_db"), ("pan", "pan"), ("mute", "mute"), ("solo", "solo")):
        if getattr(item, attr) is not None:
            out.append((attr, field, getattr(item, attr)))
    late = [(attr, field, getattr(item, attr)) for attr, field in CHANNEL if getattr(item, attr) is not None]
    return out + late


REPORTED = {"volume_db": "volume_db", "pan": "pan_normalized", "mute": "mute", "solo": "solo"}


def _token(token):
    return token if isinstance(token, str) and re.fullmatch(r"[0-9a-f]{1,16}", token) and int(token, 16) else None


def _solo_links(reply, project_id, policy):
    """Keep legacy observations. Only use complete, distinct and bound switch pairs as new expectations."""
    links, seen = [], set()
    effects = reply.get("linked_channel_changes") or []
    verified = (reply.get("native_Solo_transition_verified") is True
                and reply.get("native_callback_complete_frame_guard") is True
                and reply.get("effect_policy", policy) == policy)
    for e in effects if isinstance(effects, list) else ():
        field = e.get("field") if isinstance(e, dict) else None
        if (field not in ("mute", "solo") or not isinstance(e.get("track_id"), str)
                or not all(isinstance(e.get(k), dict) and R._num(e[k].get("raw"))
                           and e[k]["raw"] in (0, 1) for k in ("before", "after"))):
            verified = False
            continue
        pair = e["track_id"], field
        a, b = e["before"], e["after"]
        if (pair in seen or a["raw"] == b["raw"] or a.get("parameter_identity") != b.get("parameter_identity")
                or field == "solo" and policy == "allow_native_linked_mute_changes"
                or not all(s.get("available") is True and s.get("field") == s.get("key") == field for s in (a, b))):
            verified = False
        seen.add(pair)
        links.append({"channel_id": f"{project_id}.{e['track_id']}", "field": field,
                      "before": bool(a["raw"]), "after": bool(b["raw"])})
    return links, verified


def _first_values(mixer, core) -> dict:
    """D156 core fields use the frame which resolved this call, not a new baseline after each write."""
    from .host16_mixer_cells import channel_cell
    if not core:
        return {}
    frame = getattr(mixer, "frame", None)
    rows = {f"{mixer.project.id}.{r['track_id']}": r for r in (frame or {}).get("channels", ())}
    channels = {r["id"]: r for r in mixer.channels}
    expected = {}
    for _, ch, _, field, _, _, source in core:
        name = REPORTED[field]
        cell = channel_cell(rows.get(ch, {}), name)
        raw = cell.raw
        if raw is None and cell.legacy and field != "volume_db":
            # Some clients have only the parsed state. Never convert displayed dB to a fader position.
            value = channels[ch].get(name)
            if (field in SWITCHES and type(value) is bool) or (field == "pan" and R._num(value) and 0 <= value <= 1):
                raw = float(value)
        if raw is None and frame is not None:
            if not cell.legacy:
                raise BridgeError(f"Unreliable first observation of {name} on {ch} ({cell.why}). No setter sent.",
                                  outcome="not_submitted")
            if len(core) > 1:
                # Old builds without this column still expose a scoped raw read. Sample it before the prefix.
                key = "volume_raw" if field == "volume_db" else field
                raw = mixer.get(ch, key, source=source)["raw"]
                if not 0 <= raw <= 1 or field in SWITCHES and raw not in (0, 1):
                    raise BridgeError(f"Invalid first observation of {name} on {ch}. No setter sent.",
                                      outcome="not_submitted")
        if raw is not None:
            expected[ch, field] = raw
    return expected


def _sampled_fader(s):
    chain = (getattr(getattr(s, "only", None), "status", None) or {}).get("read_chain") or {}
    return (chain.get("mixer_write") or {}).get("absolute_modulated_fader_v1") is True


def _motion_receipt(reply, result, frame, cell, db, uncertain):
    """An instant reading, a final reading and the later UI display are three different observations."""
    from .host16_mixer_cells import gain_observation
    from .host16_modulation import CHANNEL
    from .mixer_write import _same_raw
    link = reply.get("volume_modulation")
    motion = link if isinstance(link, dict) else {}
    target = reply.get("requested_raw")
    final = reply.get("after_raw")
    def matches(value):
        if not all(R._num(x) and 0 <= x <= 1 for x in (value, target)):
            return None
        return abs(_f32(_f32(value) - _f32(target))) <= _f32(1e-6)
    phase = motion.get("verified_at")
    final_match = matches(final)
    before_set = motion.get("before_set_raw")
    already = matches(before_set)
    # The resulting modulation can move away from the absolute setting as soon as
    # Cubase finishes the gesture. Never synthesize a base value or an inverse.
    result.update(before=None, before_why="modulated_fader_base_not_observed",
                  before_raw=reply.get("before_raw"), after=reply.get("db_after"), after_raw=final,
                  requested_raw=target, volume_modulation=link, reads_back_as_requested=final_match,
                  submitted=reply.get("mutation_submitted") is True, setter_calls=reply.get("setter_calls"))
    for key in ("same_parameter_and_project_verified", "db_target_on_curve", "rolled_back"):
        if key in reply:
            result[key] = reply[key]
    actual = gain_observation(reply, db)
    if "accepted_db" in actual:
        actual["display_db"] = actual.pop("accepted_db")
    result.update(actual)
    if (not uncertain and frame is not None and motion.get("observed") == "at_submit"
            and motion.get("base_value_observed") is False and motion.get("cause_confirmed") is False
            and motion.get("target_parameter_tag") == CHANNEL["volume"][2]
            and motion.get("source_device_id") and motion.get("target_device_id")
            and R._num(motion.get("depth")) and motion["depth"] != 0
            and reply.get("requested_db") == float(f"{db:.9g}")
            and _same_raw(motion.get("frame_raw"), frame) and _same_raw(motion.get("cell_raw"), cell)
            and result["submitted"] and type(reply.get("setter_calls")) is int and reply["setter_calls"] == 1
            and reply.get("ok") is True and reply.get("effect_verified") is True
            and reply.get("same_parameter_and_project_verified") is True and reply.get("journal_complete") is True
            and final_match is not None and already is not None
            and reply.get("rolled_back") is not True
            and all(reply.get(key) is not False for key in ("executed", "submitted", "write_attempted"))
            and (phase == "after_end" and final_match
                 or phase == "before_end" and not final_match and matches(motion.get("immediate_raw")))):
        # A setter can run at the exact point where a moving fader already
        # matches. Preserve the actual submission, not a fictitious transition.
        result.update(status="no_change" if already else "applied",
                      already_at_target_before_set=already,
                      live_value_changed=not _same_raw(final, before_set))
        if already:
            result["automatic_retry_allowed"] = False
    else:
        result.update(status="incomplete", outcome="unknown", result_unknown=True, do_not_replay=True,
                      automatic_retry_allowed=False, error=reply.get("error") or
                      "The absolute fader setting could not be confirmed. The observations are live samples. Do not repeat it.")
    return result


def _fader_context(mixer, ch, *, for_print=False):
    """One fresh routing observation for a dry print, or after a refused frame -> GET check.
    A published route is not proof of the cause, the base level or ownership of the edit.
    """
    from . import host16_features as X, host16_modulation as M
    s = mixer.s
    chain = (getattr(getattr(s, "only", None), "status", None) or {}).get("read_chain") or {}
    turn = getattr(s, "turn", None)
    if ((chain.get("plugin_features") or {}).get("modulation_read_v1") is not True
            or getattr(turn, "uncertain_write", None) is not None
            or getattr(turn, "pending_receipt", None) is not None):
        return
    native = mixer.native(ch)
    store = M._edit_store(s)
    if (store.get("audit") or store.get("read_only") is not True
            or not X._confirmed(store, "slot_plugin_node")):
        return
    links = X._route_index(store, s.project.id, set())
    if not links:
        return
    section, _, tag = M.CHANNEL["volume"]
    if for_print and not any(row["active"] is True and row["target"].get("channel_id") == ch
               and row["target"].get("section") == section and row["target"].get("parameter_tag") == tag
               and R._num(row["depth"]) and 0 < abs(row["depth"]) <= 1
               for group in links.values() for row in group):
        return
    target = M._device(store, "volume", lambda p: p.get("track_id") == native and p.get("section") == section)
    active = []
    for src, rows in links.items():
        for row in rows:
            dest, source, depth = row["target"], row["source"], row["depth"]
            if (row["active"] is not True or not R._num(depth) or not 0 < abs(depth) <= 1
                    or dest.get("channel_id") != ch or dest.get("section") != section
                    or dest.get("device_id") != target or dest.get("parameter_tag") != tag
                    or dest.get("parameter") != "volume"):
                continue
            slot, owner = source.get("slot"), source.get("channel_id")
            if (source.get("section") != "modulator" or not owner or type(slot) is not int
                    or type(source.get("parameter_tag")) is not int or not 0 <= slot < 16):
                continue
            if M._device(store, "modulator", lambda p: p.get("section") == "modulator" and p.get("slot") == slot
                         and p.get("track_id") == owner.removeprefix(s.project.id + ".")) != src:
                continue
            active.append({"source": source, "depth": depth})
    if active:
        return {"observed": "after_refusal", "read_request_id": store.get("id"), "active_routes": active,
                "target_device_id": target, "target_parameter_tag": tag, "base_value_observed": False,
                "cause_confirmed": False}


def _moved(cell, field, expected, requested):
    """Compare as native float32, before no-change detection. The native CAS still guards the submit gap."""
    if expected is None:
        return None
    from .mixer_write import _same_raw
    actual = cell["raw"]
    switch = field in SWITCHES
    same = actual == expected if switch else _same_raw(actual, expected)
    if same:
        return None
    out = {"status": "incomplete", "outcome": "not_submitted", "submitted": False,
           "expected_raw": expected, "observed_raw": actual, "before_raw": expected, "after_raw": actual,
           "raw_unit": "switch" if switch else "normalized",
           "error": f"The {REPORTED.get(field, field)} control changed after the mixer was read. "
                    "This control was not written. Earlier changes were left in place."}
    if cell.get("id") is not None:
        out["request_id"] = str(cell["id"])
    if field == "volume_db":
        from .host16_mixer_cells import db_field
        why = db_field(cell, out, "after")
        if why:
            out["display_unavailable_reason"] = why
        out["reads_back_as_requested"] = out["after"] == requested
    else:
        out.update(requested_raw=requested, after=bool(actual) if switch else actual,
                   reads_back_as_requested=actual == requested if switch else _same_raw(actual, requested))
    return out


def _submit_change(reply, field, expected, requested):
    """An edit may land after GET. Retain the CAS refusal's current_raw without claiming a setter."""
    actual = reply.get("current_raw")
    if (expected is None or reply.get("ok") is not False or C.executed(reply)
            or not R._num(actual) or not 0 <= actual <= 1 or field in SWITCHES and actual not in (0, 1)):
        return None
    moved = _moved({"id": reply.get("id"), "raw": actual}, field, expected, requested)
    if moved:
        moved.update(_gesture_evidence(reply))
    if moved and reply.get("error"):
        moved["error"] = f"{reply['error']}. {moved['error']}"
    return moved


def _write_gesture(s) -> bool:
    """Does the bridge set a control while Write is on, as core15v200 does?"""
    chain = (getattr(getattr(s, "only", None), "status", None) or {}).get("read_chain") or {}
    return (chain.get("mixer_write") or {}).get("write_on_gesture_v1") is True


def _write_on(mixer, ch) -> bool:
    try:
        return mixer.raw(ch, "writeEnable") == 1
    except BridgeError:
        return False


def _gesture_evidence(reply):
    """A native gesture flag is evidence of risk, not of recorded points."""
    facts = {k: True for k in ("automation_write_on", "automation_may_be_written") if reply.get(k) is True}
    if reply.get("ok") is not True and C.replay_forbidden(reply):
        from .prewrite_refusals import gesture_next
        facts["automatic_retry_allowed"] = False
        if gesture_next(reply):
            facts["setter_not_called"] = True
        else:
            facts["do_not_replay"] = True
        if reply.get("receipt_pending") is True:
            facts["receipt_pending"] = True
        if type(reply.get("edit_closed")) is bool:
            facts["edit_closed"] = reply["edit_closed"]
        if type(reply.get("setter_calls")) is int and reply["setter_calls"] >= 0:
            facts["setter_calls"] = reply["setter_calls"]
    return facts


def _solo_write_ids(reply, project_id):
    """Solo can affect peers. A group warning alone never identifies the Solo target as Write-enabled."""
    frame = reply.get("before_frame")
    if (not isinstance(frame, dict) or frame.get("complete") is not True
            or not isinstance(frame.get("channels"), list)):
        return []
    ids = []
    for row in frame["channels"]:
        if (not isinstance(row, dict) or not isinstance(row.get("track_id"), str)
                or not isinstance(row.get("controls"), list)):
            continue
        if any(isinstance(c, dict) and c.get("field") == "automation_write" and c.get("key") == "writeEnable"
               and c.get("available") is True and R._num(c.get("raw")) and c["raw"] == 1
               for c in row["controls"]):
            ids.append(f"{project_id}.{row['track_id']}")
    return ids


def _collect_write(out, res, observed, ch, field):
    for key in ("automation_write_on", "automation_may_be_written"):
        if res.get(key) is True:
            out[key] = True
    if res.get("automation_write_on") is True and (res.get("status") == "applied"
            or res.get("submitted") is True and res.get("already_at_target_before_set") is True):
        observed.update(res.get("write_channel_ids", ()) if field == "solo" else (ch,))


def _report_write_on(mixer, out, scope, observed=()):
    """Report both the initial mixer snapshot and the bridge's observations for this call."""
    channels = [c for c in mixer.channels if (scope is None or c["id"] in scope)
                and (c.get("automation_write") is True or c["id"] in observed)]
    if channels:
        out.update(automation_write_on=True, write_channels=[c.get("name") or c["id"] for c in channels],
                   write_channel_ids=[c["id"] for c in channels])
    if out.get("automation_write_on") is not True and out.get("automation_may_be_written") is not True:
        return
    out["automation_note"] = ("Cubase Write was observed during this call. A gesture can add automation. "
                              "Reversing a fader does not erase recorded points.")
    if "undo" in out:
        out["undo"] = ("Setting the previous value again does not remove automation points this edit may have recorded. "
                       "Check the lane and Cubase history. No undo step was verified.")


def write_on_answer(s, channels, wanted, *, how="mixer_edit(automation_write=false) for that channel") -> dict | None:
    """wanted: (channel ID, field) of the values that would change. The Write state is the one of the mixer frame of this call.
    Not stricter than the bridge: it refuses exactly these writes (host16_mixer_write.inc automationGuard and the Solo loop),
    but only when it reaches them, after earlier edits of the call were written. The caller leaves out what is already set."""
    if _write_gesture(s):
        return None
    on = {c["id"]: c.get("name") or c["id"] for c in channels if c.get("automation_write") is True}
    wanted = [w for w in wanted if w[1] != "writeEnable"]
    direct = {ch for ch, _ in wanted if ch in on}
    names = [n for ch, n in on.items() if ch in direct or any(field == "solo" for _, field in wanted)]
    if not names:
        return None
    code = "automation_write_is_on_for_this_channel" if direct else "automation_write_is_on"
    why = "no control of such a channel" if direct else "no Solo while any channel has Write on"
    return {"status": "refused", "written": False, "outcome": "not_submitted", "reason": code, "write_channels": names,
            "message": f"None of this was written: Automation Write is on for {', '.join(map(str, names))} ({code}), and the bridge changes "
                       f"{why}. Switch Write off with {how}, or in Cubase by hand, then send it again."
                       + (" To record the move as automation, draw points with automation_edit instead." if any(
                           ch in on and field in ("volume_db", "pan", "pan_normalized", "mute", "send_volume", "send_pan", "send_on") for ch, field in wanted) else "")}


def _unchanged_level(cell, requested):
    """15 compares displayed dB, not fader positions or a +/- display tolerance."""
    from .mixer_write import _matches
    value = cell.get("volume_db")
    if not (R._num(value) and _matches(value, requested, "volume_db")):
        return None
    from .host16_mixer_cells import gain_observation
    observed = gain_observation(cell, requested, unchanged=True)
    return observed if observed.get("accepted_db") is not None else None


def _same_now(row, attr, field, value) -> bool:
    """The frame shows that this edit asks for the present value: the setter path answers no_change and sends nothing."""
    now = row.get(REPORTED.get(field, attr))
    if field == "volume_db":
        from .mixer_write import _matches
        return R._num(now) and _matches(now, value, field)
    if now is None:
        return False
    if field in SWITCHES:
        return bool(now) == bool(value)
    return R._num(now) and R._num(value) and _f32(now) == _f32(value)


def _reads_as(mixer, step) -> bool:
    """The control itself shows the value asked for, as Mixer.set compares it. Unreadable: not known, so no."""
    _, ch, _, field, value, _, source = step
    if field == "writeEnable":
        return False
    try:
        if field == "volume_db":
            return _unchanged_level(mixer.get(ch, "volume_raw", source=source), value) is not None
        return _f32(mixer.get(ch, field, source=source)["raw"]) == _f32(1.0 if value is True else 0.0 if value is False else value)
    except (BridgeError, TypeError, ValueError):
        return False


def _partial_failure(exc) -> dict:
    """Keep the identity and disposition of the failing item after earlier controls were applied."""
    failure = {"status": "incomplete", "error": str(exc), "outcome": getattr(exc, "outcome", None) or "not_submitted"}
    if getattr(exc, "request_id", None) is not None:
        failure["request_id"] = str(exc.request_id)
    if failure["outcome"] == "unknown":
        failure.update(result_unknown=True, do_not_replay=True)
    return failure


def _distinct_level_displays(row):
    """db_after is a curve value. A dB edit compares the previous and current *displays*."""
    old, new = row.get("before"), row.get("accepted_db")
    return R._num(old) and R._num(new) and new != old


def channel_undo(out):
    """Offer 15's explicit edits only for the ordinary channel call after its Turn settled."""
    if (not isinstance(out, dict) or out.get("status") != "applied"
            or not isinstance(out.get("undo"), str) or not out.get("changed")
            or out.get("temporary") or out.get("restore_token") or out.get("modulation")
            or out.get("do_not_replay") or out.get("interrupted") or out.get("modal_dialog_open")):
        return out
    from .undo_guidance import describe
    if any(row.get("linked_changes_incomplete") or
           row.get("field") in ("mute", "solo") and row.get("before_raw", row.get("before")) not in (0, 1)
           for row in out["changed"]):
        return out
    if any(row.get("field") == "volume_db" and not _distinct_level_displays(row) for row in out["changed"]):
        # A recipe for only the other controls would be incomplete too.
        return {**out, "undo": {"reason": "no_verified_inverse"},
                "undo_note": ("The fader moved without a confirmed change of displayed dB. "
                              "See before_raw and after_raw in changed."
                              + (" " + out["automation_note"] if out.get("automation_note") else ""))}
    result = describe("mixer_edit", {k: v for k, v in out.items() if k != "undo"}, None, writes=True)
    if not result.get("undo"):
        return out
    if any("volume_db" in edit for edit in result["undo"].get("edits", ())):
        result["undo_note"] += " Fader dB uses the captured display precision. Exact raw position and a single native undo step remain unverified."
    if out.get("automation_write_on") or out.get("automation_may_be_written"):
        result["undo_note"] += " " + out["undo"]
    return result


def mixer_edit(s, edits, priority_answer, checkpoint=None, *, mixer=None) -> dict:
    """mixer_edit's channel edits: one native write per requested control, stop at the first one not verified."""
    if not edits:
        raise ValueError("Provide at least one mixer channel edit.")
    mixer = mixer or _directory310(s)
    plan, clamps, conflicts, read_on, hz, targets = [], [], [], {}, {}, {}
    # With Write on Cubase decides whether the gesture is recorded (core15v200 facade.mixer_edit). A bridge without this
    # flag changes no control of such a channel: then a curve is answered here, before any write of the call.
    gesture = _write_gesture(s)
    for index, item in enumerate(edits):
        ch, source = mixer.resolve_edit(item.channel)
        for attr, field, value in _steps(item):
            if field in REPORTED:
                key = (ch, field)
                if key in targets:
                    raise ValueError(f"Provide one edit per channel and field. Edits {targets[key]} and {index} "
                                     f"both address {ch} {REPORTED[field]}. Nothing was written.")
                targets[key] = index
            if field == "volume_db":
                value, clamp = clamp_level(value, "volume_db")
                if clamp:
                    clamps.append({"channel": item.channel, **clamp})
            if field in ("preLowCut", "preHighCut"):
                from ..adapters.mixer_cas_ops import parse_pre_filter_value
                value, hz[field, index] = parse_pre_filter_value(value, field)[:2]
            if field in ("volume_db", "pan", "mute"):
                if ch not in read_on:
                    read_on[ch] = bool(mixer.raw(ch, "readEnable")) and not (gesture and _write_on(mixer, ch))
                if read_on[ch]:
                    hit = mixer.curve(ch, {"volume_db": "volume"}.get(field, field), item.channel,
                                      **({"source": source} if source else {}))
                    if hit is not None:
                        conflicts.append(hit)
            plan.append((index, ch, attr, field, value, item, source))
    if conflicts:
        answer = priority_answer(conflicts)
        _report_gap204(mixer, answer)
        return answer
    core, late = [p for p in plan if p[3] in REPORTED], [p for p in plan if p[3] not in REPORTED]
    rows = {c["id"]: c for c in mixer.channels}
    first = []
    if not _write_gesture(s):
        # Write switched off by this very call goes first, then the bridge takes the other controls.
        first = [p for p in late if p[3] == "writeEnable" and not p[4] and rows.get(p[1], {}).get("automation_write") is True]
        # Write switched on by this very call goes last: 15 sends it before the later controls, and this bridge would then refuse those.
        late = sorted((p for p in late if p not in first), key=lambda p: p[3] == "writeEnable" and bool(p[4]))
        off = {p[1] for p in first}
        def answer(same):
            return write_on_answer(s, [c for c in mixer.channels if c["id"] not in off],
                                   [(p[1], p[3]) for p in core + late if not _same_now(rows.get(p[1], {}), *p[2:5]) and not same(p)],
                                   how="automation_write=false for that channel in this same call (it is written first)")
        blocked = answer(lambda p: False)
        if blocked is not None:         # before refusing: the controls that the frame does not show are read once
            blocked = answer(lambda p: (p[3] not in REPORTED or p[3] == "volume_db") and rows.get(p[1], {}).get("automation_write") is True and _reads_as(mixer, p))
        if blocked is not None:
            _report_gap204(mixer, blocked)
            return blocked
    # Preflight extended/late controls BEFORE mutating any earlier core control (e.g. pan/volume),
    # so an unavailable parameter on one channel never leaves a multi-edit batch half-applied.
    # For recordEnable/monitor on channels whose setter is forwarded/absent (e.g. VstInstrumentChannel),
    # verify frame stability + exact cell + track-to-channel join before accepting no_change.
    from .host16_mixer_cells import _block_reason, channel_cell
    raw_by_track = {
        r["track_id"]: r
        for r in ((getattr(mixer, "frame", None) or {}).get("channels") or ())
        if isinstance(r, dict) and isinstance(r.get("track_id"), str)
    }
    frame_stable = _block_reason(getattr(mixer, "frame", None)) is None
    verified_noop_late: dict[tuple[str, str], bool] = {}
    for _, ch_p, attr_p, field_p, value_p, _, source_p in first + late:
        try:
            mixer.get(ch_p, field_p, source=source_p)
        except BridgeError as exc:
            if "mixer_field_parameter_unavailable" in str(exc) and field_p in ("recordEnable", "monitor"):
                raw_row = raw_by_track.get(mixer.native(ch_p)) if frame_stable else None
                cell = channel_cell(raw_row, attr_p) if raw_row is not None else None
                verified_val = bool(cell.raw) if (cell is not None and cell.why is None and cell.raw in (0, 1)) else None
                if verified_val is not None and verified_val == bool(value_p):
                    if source_p:
                        if source_p[1]:
                            from .batch_scope import fresh_reads
                            with fresh_reads():
                                actual = R._join(mixer.s.real, mixer.project, source_p[0])
                            if actual is None or actual["channel_track_id"] != mixer.native(ch_p):
                                raise _name_gaps(mixer, BridgeError(
                                    "The original track no longer maps to the requested mixer channel. Nothing was written.",
                                    outcome="not_submitted",
                                )) from None
                        else:
                            mixer._legacy_join(ch_p, source_p)
                    verified_noop_late[(ch_p, field_p)] = verified_val
                    continue
                role = rows.get(ch_p, {}).get("role") or "this channel"
                raise _name_gaps(mixer, BridgeError(
                    f"{attr_p} cannot be changed on {ch_p} ({role}): native setter unavailable "
                    f"(current observed state: {verified_val!r}). Nothing was written.",
                    outcome="not_submitted",
                    request_id=exc.request_id,
                )) from None
            raise _name_gaps(mixer, exc) from None
    changed, unchanged, extended = [], [], []
    out = {"status": "no_change", "changed": changed, "unchanged": unchanged}
    _report_gap204(mixer, out)
    observed_write = set()
    ordered = first + core + late
    expected = _first_values(mixer, core)
    print_pin = None
    if len(core) == 1 and core[0][3] == "volume_db":
        from .host16_export import _print_control
        pin = _print_control.get()
        if pin and pin[:2] == (core[0][1], "volume_db"):
            print_pin = pin[:2]
            if pin[2] is not None:
                expected[print_pin] = pin[2]    # explicit compare on prepare and restore
            if len(pin) == 4 and pin[3] in ("print_prepare", "print_restore"):
                chain = (getattr(getattr(s, "only", None), "status", None) or {}).get("read_chain") or {}
                if (chain.get("plugin_features") or {}).get("modulation_read_v1") is True:
                    active = _fader_context(mixer, print_pin[0], for_print=True)
                    if active and active.get("base_value_observed") is False:
                        return {"status": "not_submitted", "submitted": False, "outcome": "not_submitted",
                                "print_level_preserved": True, "volume_modulation": {**active, "observed": pin[3]},
                                "error": "Active volume modulation hides the base fader. No level sent."}
    initial = getattr(mixer, "frame", None) or {}
    frame = context = None
    if initial.get("native_solo_frame_complete") is True and any(p[3] == "solo" for p in core):
        frame = _token(initial.get("native_solo_frame_token"))
        context = _token(initial.get("native_mute_solo_context"))
        if not frame:
            raise BridgeError("The initial Solo frame has an invalid token. No setter sent.", outcome="not_submitted")
    for n, (index, ch, attr, field, value, item, source) in enumerate(ordered):
        scope = {"source": source} if source else {}
        if (ch, field) in expected:
            scope["expected_raw"] = expected.pop((ch, field))
        if field == "solo" and frame:
            scope["expected_frame"] = frame
        if field == "mute" and context:
            scope["expected_solo"] = context.zfill(16)
        try:
            if checkpoint is not None:
                checkpoint()
            if field == "volume_db":
                # Only mixer_edit's own frame is a sample. Explicit caller CAS,
                # sends, temporary mixes and restores keep their original wire.
                if (ch, field) != print_pin and "expected_raw" in scope and _sampled_fader(s):
                    scope["frame_raw"] = scope.pop("expected_raw")
                res = mixer.volume(ch, value, checkpoint=checkpoint, **scope)
            elif field == "solo":
                # As in mixer_write.py, both spellings request native solo.
                # A host cannot preview its links. Return all observed changes.
                res = mixer.solo(ch, value, "allow_native_linked_solo_and_mute_changes",
                                 checkpoint=checkpoint, **scope)
            elif (ch, field) in verified_noop_late:
                cur = verified_noop_late[(ch, field)]
                raw_v = 1.0 if cur else 0.0
                res = {
                    "status": "no_change", "before": cur, "after": cur,
                    "before_raw": raw_v, "after_raw": raw_v, "requested_raw": raw_v,
                    "raw_unit": "switch", "source": "mixer_frame_verified_noop",
                }
            else:
                res = mixer.set(ch, field, value, checkpoint=checkpoint, **scope)
        except (BridgeError, ValueError) as exc:
            if not (changed or extended or out.get("submitted")):
                raise _name_gaps(mixer, exc)      # nothing was written by this call: the refusal is the answer
            res = _partial_failure(exc)
        _collect_write(out, res, observed_write, ch, field)
        if hz.get((field, index)) is not None:
            from ..adapters.mixer_cas_ops import _report_filter_hz
            evidence = {"after": {"display": res.get("display_after")}}
            _report_filter_hz(evidence, hz[field, index], value)
            evidence.pop("after")
            res.update(evidence)
            if res["hz_confirmed"] is not True:
                res["frequency_note"] = "Only the actual control display can confirm Hz. See observed_hz and normalized_used."
        row = {"channel_id": ch, "field": REPORTED.get(field, field)}
        if source:
            row.update(_source_report(mixer.project.id, source))
        if res["status"] == "incomplete":
            out.update(status="incomplete", failed_edit_index=index, error=res["error"], request_id=res.get("request_id"),
                       failed_outcome=res.get("outcome") or ("unknown" if res.get("submitted") else "not_submitted"),
                       failed_edit={**row, "requested": value, "observed": res.get("native_observation", res.get("after")),
                                    "reads_back_as_requested": res.get("reads_back_as_requested", False),
                                    **{k: res[k] for k in ("before_raw", "after_raw", "requested_raw", "raw_unit",
                                                          "expected_raw", "observed_raw", "submitted",
                                                          "native_error", "current_frame", "current_frame_available",
                                                          "edit_closed", "setter_calls", "automation_write_on", "automation_may_be_written",
                                                          "display_before", "display_unavailable_reason", "requested_hz",
                                                          "observed_hz", "hz_confirmed", "volume_modulation",
                                                          "observation_source", "observation_note") if k in res}},
                       not_attempted=[{"channel_id": p[1], "field": REPORTED.get(p[3], p[3])} for p in ordered[n + 1:]])
            if res.get("result_unknown"):
                out.update(result_unknown=True, do_not_replay=True, outcome="unknown")
            if res.get("do_not_replay") or res.get("automatic_retry_allowed") is False:
                out.update(do_not_replay=True, automatic_retry_allowed=False)
            if res.get("receipt_pending") is True:
                out["receipt_pending"] = True

            if (res.get("outcome") == "not_applied" and res.get("result_unknown") is False
                    and res.get("receipt_pending") is False and res.get("native_error") == "input_switch_unchanged_after_setter"):
                done = bool(changed) or any(e.get("status") == "applied" for e in extended)
                out.update(outcome="partially_applied" if done else "not_applied",
                           submitted=True, result_unknown=False, retryable=False, receipt_pending=False)
                if done:
                    out["error"] += " Earlier changes remain. Do not replay the batch."
            if res.get("setter_not_called") is True and out.get("failed_outcome") == "not_submitted":
                done = bool(changed) or any(e.get("status") == "applied" for e in extended)
                out.update(outcome="partially_applied" if done else "not_submitted",
                           failed_setter_not_called=True, retryable=False)
                if done:
                    out["error"] += " Earlier changes remain. Do not replay the batch."
            if changed or out.get("submitted") or any(e.get("status") == "applied" for e in extended) or res.get("submitted"):
                out["do_not_replay"] = True
                if out["error"].endswith("Nothing was written."):
                    out["error"] = out["error"].removesuffix("Nothing was written.") + (
                        "This control was not written. Earlier changes were left in place.")
            if "expected_raw" in res:
                out.update(observed_value=res.get("after"), automatic_retry_allowed=False)
            break
        if res["status"] == "no_change":
            if res.get("submitted") is True and res.get("already_at_target_before_set") is True:
                out.update(submitted=True, automatic_retry_allowed=False)
            if field in REPORTED:
                row.update({k: v for k, v in res.items() if k != "status"})
            (unchanged if field in REPORTED else extended).append(row if field in REPORTED else {**row, **res})
            continue
        out["status"] = "applied"
        if field in ("mute", "solo"):
            frame = res.get("solo_frame", frame)
        if field == "solo":
            context = res.get("solo_context", context)
            if res.get("linked_changes_verified"):
                for link in res["linked_changes"]:
                    target = link["channel_id"], link["field"]
                    if expected.get(target) == int(link["before"]):
                        expected[target] = int(link["after"])
        body = {**row, **{k: v for k, v in res.items() if k != "status"}}
        if field == "volume_db":
            body["requested_db"] = value
        (changed if field in REPORTED else extended).append(body if field in REPORTED else {**body, "status": "applied"})
    if clamps:
        out["clamped"] = clamps
    if first or late:
        out["extended_changes"] = extended
    if changed or any(e.get("status") == "applied" for e in extended):
        out["undo"] = UNDO_NOTE
    if gesture or out.get("automation_write_on") or out.get("automation_may_be_written"):
        _report_write_on(mixer, out, None if any(p[3] == "solo" for p in plan) else {p[1] for p in plan}, observed_write)
    if any(row.get("volume_modulation") for row in changed):
        out.update(undo={"reason": "no_verified_inverse"},
                   undo_note=("The fader readings include modulation. Check Cubase MixConsole history. No undo step was verified."
                              + (" " + out["automation_note"] if out.get("automation_note") else "")))
    return out


# ------------------------------------------------------------------------------------------------ sends
def _slot(number) -> int:
    if type(number) is not int or number < 1:
        raise ValueError("send_number counts from 1, as in MixConsole.")
    return number - 1


def _menu(s, mixer: Mixer, ch: str, route: str, slot: int) -> dict:
    p = s.project
    return s.native(f"{ROUTES}:expected_pid={p.pid}:expected_active_root={p.root}:track_id={mixer.native(ch)}"
                    f":route={route}:slot={slot}")


def _routing(s, mixer: Mixer, ch: str, route: str, number: int | None) -> dict:
    slot = _slot(number) if route == "send" else 0
    reply = _menu(s, mixer, ch, route, slot)
    if reply.get("ok") is True and reply.get("source") != "memory_cached_menu(no Prepare, no host call)":
        from .host16_p4 import menu
        return menu(s, mixer, ch, route, number, reply)
    if reply.get("ok") is not True:
        raise BridgeError(f"{ROUTES}: {reply.get('error') or 'no reply'} ({s.only.label}). Nothing was changed.",
                          outcome="not_submitted", request_id=reply.get("id"))
    if route == "send":
        if (not R._ok_reply(reply, s.project) or reply.get("read_only") is not True
                or reply.get("operation") != ROUTES or reply.get("track_id", mixer.native(ch)) != mixer.native(ch)
                or reply.get("expected_pid", s.project.pid) != s.project.pid
                or str(reply.get("active_root", s.project.root)).lower().removeprefix("0x") != s.project.root
                or reply.get("route") != route or type(reply.get("slot")) is not int or reply["slot"] != slot
                or reply.get("vt_ok") is not True or reply.get("owner_matches_channel_or_send") is not True
                or reply.get("host_calls_this_request", 0) != 0 or reply.get("writes_performed", 0) != 0):
            raise BridgeError("Legacy send menu no longer belongs to this channel and slot.", outcome="not_submitted")
    route_id = f"{ch}/{route}" + (f"/{number}" if route == "send" else "")
    groups: dict[str, str] = {}
    choices = []
    for item in reply.get("items") or []:
        path = str(item.get("option_path") or "")
        if item.get("kind") == "submenu":
            groups[path] = str(item.get("title") or "")
        elif item.get("kind") == "item" and type(item.get("id")) is int and item.get("enabled") is True:
            parts = path.split(".")
            choices.append({"id": f"{route_id}/{item['id']}", "destination_id": item["id"], "name": item.get("title"),
                            "groups": [groups[g] for g in (".".join(parts[:i]) for i in range(1, len(parts))) if g in groups]})
    current = reply.get("current_id")
    title = next((c["name"] for c in choices if c["destination_id"] == current), None)
    if route == "send" and (type(current) is not int or reply.get("truncated") is not False
                            or reply.get("current_in_cache") is not True or reply.get("id_mode") is not True
                            or sum(it.get("kind") == "item" and it.get("id") == current
                                   for it in reply.get("items") or []) != 1):
        title = None
    return {"channel_id": ch, "route_id": route_id, "route": route, "send_number": number,
            "current": {"id": f"{route_id}/{current}", "name": title} if type(current) is int else None,
            "menu": "incomplete" if reply.get("truncated") else "complete" if choices else "unprepared",
            "choices": choices, "menu_prepared": False,
            "menu_note": "The menu Cubase last built (it may be older than the newest channels); this bridge never "
                         "rebuilds it.", "host": s.only.label}


def routing_flags(only) -> dict:
    """What this bridge serves beyond reading: {"assign": bool, "prepare": bool}. Older bridges say nothing: neither."""
    state = (only.status.get("read_chain") or {}).get("mixer_write")
    state = state if isinstance(state, dict) else {}
    return {k: state.get(f"routing_{k}_open") is True for k in ("assign", "prepare")}


def _route_source(s, ref, binding):
    # The fader and slot suffixes were released ahead of routing. Don't
    # infer a routing capability from the presence of the same tree path.
    caps = (((getattr(s.only, "status", None) or {}).get("read_chain") or {}).get("mixer_write") or {})
    if caps.get("routing_track_scope_v1") is not True:
        return ref, ""
    source = _track_source(s, ref, binding)
    if not source[1]:
        raise BridgeError("Missing track path for a scoped routing operation.", outcome="not_submitted")
    return source


def _route_target(mixer, target):
    origin = {}
    channel = mixer.resolve(target, origin=origin)
    return channel, _route_source(mixer.s, **origin) if origin else None


def _route_submit(s, mixer, ch, command, checkpoint, source, peer=None):
    linked = [(ch, source)]
    suffix = source[1] if source else ""
    if peer:
        bus, other = peer
        linked.append((bus, other))
        if other[1]:
            suffix += f":bus_channel={mixer.native(bus)}:bus_track=" + other[1].split("=", 1)[1]
    legacy = [(cid, ref) for cid, ref in linked if ref and not ref[1]]
    if legacy:
        from .host16_ladder import MixerPreflight
        def still_linked():
            for cid, ref in legacy:
                mixer._legacy_join(cid, ref)
        checkpoint = MixerPreflight(checkpoint, still_linked)
    reply = s.native(command + suffix, writes=True, checkpoint=checkpoint)
    if not suffix or (isinstance(reply, dict) and reply.get("ok") is not True and not C.executed(reply)
                      and not reply.get("menu_preparation_called")):
        return reply
    # Follow-up observations, including another successful request on the
    # same channel, can never fill in a missing assignment acknowledgement.
    if (isinstance(reply, dict) and reply.get("track_id") == mixer.native(ch)
            and reply.get("active_root") == s.project.root and reply.get("pid", s.project.pid) == s.project.pid
            and (not source or not source[1] or
                 (reply.get("source_track_ref") == source[0] and reply.get("source_track_verified") is True))
            and (not peer or not peer[1][1] or
                 (reply.get("bus_track_ref") == peer[1][0] and reply.get("bus_track_verified") is True
                  and reply.get("bus_channel_id") == mixer.native(peer[0])))):
        return reply
    raise BridgeError("A routed operation did not confirm the requested owner. Do not repeat the assignment.",
                      outcome="unknown", request_id=reply.get("id") if isinstance(reply, dict) else None)


def _guarded_send_bridge(s):
    chain = (getattr(s.only, "status", None) or {}).get("read_chain") or {}
    return (chain.get("mixer_write") or {}).get("guarded_send_menu_v1") is True


def _deferred_send(state, reason):
    state.update(refresh_deferred=reason, menu_prepared=False, menu_may_be_stale=True,
                 menu_note="The occupied send was left on its current ID. Choices come only from this slot’s cached menu.")
    if state["menu"] == "complete":
        state["menu"] = "incomplete"
    if "enumeration_complete" in state:
        state["enumeration_complete"] = False
    return state


def _prepare(s, mixer: Mixer, ch: str, route: str, number: int | None, checkpoint=None, *, source=None) -> dict:
    """Let Cubase rebuild this one menu. The bridge reads that the route itself stayed as it was."""
    p, slot = s.project, _slot(number) if route == "send" else 0
    wire = (f"{PREPARE}:expected_pid={p.pid}:expected_active_root={p.root}:track_id={mixer.native(ch)}"
            f":route={route}:slot={slot}")
    reply = _route_submit(s, mixer, ch, wire, checkpoint, source)
    deferred = False
    if route == "send" and reply.get("ok") is True and (_guarded_send_bridge(s) or "guarded_send_menu_v1" in reply):
        from .host16_p4 import _guarded_send
        deferred = _guarded_send(reply, mixer.native(ch), slot)
    if (reply.get("ok") is True and reply.get("track_id") == mixer.native(ch) and reply.get("route") == route
            and reply.get("slot") == slot and (reply.get("menu_preparation_called") is True or deferred)
            and reply.get("same_route_owner_verified") is not False
            and reply.get("controlled_project_state_unchanged") is True and reply.get("routing_setter_called") is False
            and reply.get("project_writes") == 0):
        return reply
    called = (reply.get("menu_preparation_called") is True or reply.get("send_witness_called") is True
              or reply.get("result_unknown") is True or C.executed(reply))
    raise BridgeError(f"Cubase could not verify this routing menu: {reply.get('error') or 'postconditions changed'}.",
                      outcome="unknown" if called else "not_submitted", request_id=reply.get("id"))


def _prepared_routing(s, mixer: Mixer, ch: str, route: str, number: int | None, prepare: bool, checkpoint=None, *, source=None, assigning=False) -> dict:
    """The route with a fresh menu where the bridge can build one, else with the menu Cubase built last (as on 15)."""
    why = held = None
    if prepare and route == "send" and not _guarded_send_bridge(s):
        # Mirrors 15's legacy policy. Never prepare an occupied legacy send.
        passive = _routing(s, mixer, ch, route, number)
        if (passive.get("current") or {}).get("native_id") != 0:
            return _deferred_send(passive, "legacy_occupied_send")
    if prepare:
        try:
            held = _prepare(s, mixer, ch, route, number, checkpoint, source=source)
        except (BridgeError, ValueError) as exc:
            if assigning or getattr(exc, "outcome", "not_submitted") != "not_submitted":
                raise
            why = str(exc)
    if held and held.get("operation") == PREPARE and "parameters" in held:
        from .host16_p4 import menu
        try:
            out = menu(s, mixer, ch, route, number, held, prepared=True)
        except BridgeError as exc:
            if route == "send" and held.get("guarded_send_menu_v1") is True and (
                    held.get("menu_preparation_called") is True or held.get("send_witness_called") is True):
                raise BridgeError("Cubase did not confirm this send-menu refresh. No assignment followed. Inspect the send.",
                                  outcome="unknown", request_id=held.get("id")) from exc
            raise
    else:
        out = _routing(s, mixer, ch, route, number)
    if assigning and held:
        current = (out.get("current") or {}).get("native_id")
        if (held.get("same_route_owner_verified", held.get("same_project_and_history_verified")) is False
                or any(k in held and (type(held[k]) is not int or held[k] != current)
                       for k in ("current_id", "current_id_before"))
                or "expected_tree" in held and held["expected_tree"] != out.get("option_tree_token")):
            raise BridgeError("Cubase changed the routing or its menu during preparation. No assignment was sent.",
                              outcome="not_submitted", request_id=held.get("id"))
    if out.get("refresh_deferred"):
        return _deferred_send(out, out["refresh_deferred"])
    if prepare and why is None:
        out.update(menu_prepared=True, menu_may_be_stale=False,
                   menu_note="Cubase rebuilt this menu for this call; the route itself did not change.")
    elif why is not None:
        out["preparation_error"] = why
    return out


def routing_read(s, target: str, route: str, number: int | None, *, prepare: bool = False, checkpoint=None) -> dict:
    mixer = _directory310(s, scoped_send=route == "send")
    ch, source = _route_target(mixer, target) if prepare else (mixer.resolve(target), None)
    if route == "send" and number is None:
        number = 1
    out = _prepared_routing(s, mixer, ch, route, number, prepare, checkpoint, source=source)
    if route == "send" and "send_state" not in out:
        out["send_state"] = send_read(s, target, number, mixer=mixer, ch=ch, routing=out)
    return _routing_readout(s.only, out)


def _routing_readout(only, state: dict) -> dict:
    """A setter may be available with an old menu. A checkmark never overrides the current ID."""
    flags = routing_flags(only)
    state.update(assignment_available=flags["assign"], menu_preparation_available=flags["prepare"],
                 snapshot_is_write_authorization=False)
    # Only the verified P4 menu carries raw ID, role and checkmark witnesses.
    if state.get("source") != "memory_cached_menu":
        return state
    if state.get("route") == "send":
        state["send_destination_note"] = (
            "Use current.native_id and check current_name_status and menu_may_be_stale for the label. "
            "A null name means unknown. Neither no_bus_flag nor send_state.controls.enabled "
            "determines whether the send has a destination.")
    current = state.get("current") or {}
    tag = current.get("native_id")
    if current.get("name") is not None and state.get("current_in_cache") is True:
        state["current_name_status"] = "checked_menu_id"
        return state
    safe_menu = (type(tag) is int and state.get("cache_available") is True and state.get("truncated") is False and
                 state.get("id_mode") is True and state.get("role_matches_class") is True)
    status = "menu_unavailable" if not state.get("cache_available") else "menu_incomplete"
    if safe_menu:
        hits = state.get("current_tag_hits")
        if hits == 0:
            status = "current_id_missing"
        elif hits != 1:
            status = "current_id_ambiguous"
        else:
            # Candidate from the *same* slot and observation, never a cached
            # label saved across requests. Preserve current.name and all flags.
            choices = [item for item in state["choices"] if item["native_id"] == tag]
            if len(choices) == 1 and choices[0].get("name"):
                if state.get("current_in_cache") is False:
                    status = "menu_checkmark_out_of_sync"
                    state["current_name_candidate"] = choices[0]["name"]
                    state["current_name_candidate_source"] = "unique_selectable_menu_id"
            else:
                status = "name_or_selectability_unknown"
    state["current_name_status"] = status
    return state


def _assigned_label458(row):
    """The verified after-menu belongs to this exact setter, never a cached preflight."""
    if row.get("binding_and_cache_stable") is not True:
        return None, False
    name = row.get("current_display")
    if row.get("current_matched_in_cache") is True and isinstance(name, str) and name:
        return name, False
    # The integer may settle before the menu checkmark. Take a unique enabled
    # label from this frame by ID just like the independent routing reader.
    options = row.get("options")
    if (row.get("native_ID_mode") is True and row.get("cache_truncated") is False
            and isinstance(options, list)):
        hits = [item.get("display_name") for item in options
                if isinstance(item, dict) and item.get("kind") == "item"
                and item.get("selectable") is True and type(item.get("native_id")) is int
                and item["native_id"] == row["native_current_id"]]
        if len(hits) == 1 and isinstance(hits[0], str) and hits[0]:
            return hits[0], True
    return None, False


def routing_set(s, channel: str, route: str, destination: str, number: int | None, match, *, prepare: bool,
                checkpoint=None, native_owners=None, expected_bus_id=None, expected_current=None,
                preset_bus_check=None) -> dict:
    """One assignment against the menu just read. Reuse its observed route when available."""
    if route not in ("input", "output", "send"):
        raise BridgeError("Use input, output or send for the mixer route.", outcome="not_submitted")
    if (route == "send") is (number is None):
        raise BridgeError("Give send_number with route='send'." if number is None else "Only send routes have a send number.",
                          outcome="not_submitted")
    mixer = _directory310(s, scoped_send=route == "send")
    ch, source = _route_target(mixer, channel)
    peer = None
    if native_owners:
        owner, peer = native_owners
        if owner:
            if ch != owner[0] or source and owner[1] != source:
                raise BridgeError("The routing source has changed.", outcome="not_submitted")
            source = owner[1]
    if preset_bus_check is not None and not preset_bus_check(mixer, peer):
        raise BridgeError("The preset destination or its matching mixer channels changed or could not be confirmed. "
                          "No assignment was sent for this output.", outcome="not_submitted")
    state = _prepared_routing(s, mixer, ch, route, number, prepare, checkpoint, source=source, assigning=True)
    current = state.get("current")
    if current is None or type(current.get("native_id")) is not int:
        raise BridgeError("Cubase did not report a current destination for this route.", outcome="not_submitted")
    rid, now = state["route_id"], current["native_id"]
    if expected_current is not None and now != expected_current:
        raise BridgeError("The send destination changed. No assignment was sent.", outcome="not_submitted")
    if expected_bus_id is not None and f"{rid}/outputBus/{now}" != expected_bus_id:
        raise BridgeError("The original preset output changed. No assignment was sent.", outcome="not_submitted")
    offered = [{**c, "destination_id": f"{rid}/{c['native_id']}", "name": c["name"] or "", "groups": [g or "" for g in c["groups"]]}
               for c in state["choices"]]
    try:
        choice_id = match(offered, destination)
    except ValueError as exc:
        if state["menu"] == "complete" and state["menu_prepared"]:
            raise
        raise ValueError(f"{exc} This is the menu Cubase built last, and it can be older than a new Group or FX channel. "
                         "Open this routing menu once in Cubase, then retry. Nothing was changed.") from exc
    choice = next(c for c in offered if c["id"] == choice_id)
    target = choice["native_id"]
    if not all(type(i) is int and -2**31 <= i < 2**31 for i in (now, target)):
        raise BridgeError("An exact integer bus ID is required. No assignment was sent.", outcome="not_submitted")
    before = {"id": current["id"], "name": current.get("name") or next((c["name"] for c in offered if c["native_id"] == now), None)}
    out = {"project_id": s.project.id, "channel_id": ch,
           "status": "no_change", "route_id": rid, "before": before, "current": before, "request_id": None, "error": None,
           "menu_prepared": state["menu_prepared"], "menu_request_id": state.get("menu_request_id"), "choice_id": choice_id}
    for key in ("refresh_deferred", "witness_send_number", "witness_channel_id", "send_witness_checks"):
        if key in state:
            out[key] = state[key]
    if source:
        out.update(source_track_id=f"{s.project.id}.{source[0]}", source_check="observed")
    if peer:
        out.update(bus_owner_track_id=f"{s.project.id}.{peer[1][0]}", bus_owner_check="observed")
    if target == now:
        out["current_native_id"] = now
        return out
    if state.get("truncated") is not False:
        raise BridgeError("Cubase did not return an untruncated routing menu. Nothing was changed.",
                          outcome="not_submitted")
    # A sibling with the full current list can disprove a stale slot cache.
    # It never supplies a new choice, and this evidence is not a native undo claim.
    missing_original = state.get("refresh_deferred") == "original_destination_not_offered"
    out["original_destination_restorable"] = not missing_original and sum(c["native_id"] == now for c in offered) == 1
    p, slot = s.project, state["slot"]
    try:
        wire = (f"{ASSIGN}:expected_pid={p.pid}:expected_active_root={p.root}:track_id={mixer.native(ch)}:route={route}"
                f":slot={slot}:expected_id={now}:target_id={target}:expected_tree={state['option_tree_token']}"
                f":option_path={choice['option_path']}")
        reply = _route_submit(s, mixer, ch, wire, checkpoint, source, peer)
    except BridgeError as exc:
        if exc.outcome != "unknown":
            raise
        reply = {"id": exc.request_id, "error": str(exc)}
    else:
        if reply.get("ok") is not True and not C.executed(reply):
            out.update(status="not_submitted", current=None, request_id=str(reply.get("id")), error=str(reply.get("error")))
            return out
    for flag in ("same_route_owner_verified", "owner_history_unchanged"):
        if type(reply.get(flag)) is bool:
            out[flag] = reply[flag]
    if "history_busy_after" in reply:
        for flag in ("history_grouped_after", "history_busy_after"):
            out[flag] = reply[flag] if type(reply.get(flag)) is bool else None
        count = reply.get("history_busy_count_after")
        out["history_busy_count_after"] = count if type(count) is int else None
    elif type(reply.get("history_grouped_after")) is bool:
        # Earlier P310 candidates exported only the combined busy bit here.
        out["history_busy_after"] = reply["history_grouped_after"]
        out["history_grouped_after"] = None
    if type(reply.get("original_destination_restorable")) is bool:
        out["original_destination_restorable"] = (out["original_destination_restorable"]
                                                    and reply["original_destination_restorable"])
    out.update(status="unknown", current=None, request_id=None if reply.get("id") is None else str(reply["id"]))
    old, new = reply.get("before"), reply.get("after")
    key = f"Sends[{slot}]:outputBus" if route == "send" else route + "Bus"
    # Earlier 16 builds reported the route owner's history guard and explicitly
    # skipped the unrelated MIDI census. Do not infer owner identity from a
    # missing flag, a matching integer alone, or a partial modern frame.
    owner_proved = reply.get("same_route_owner_verified") is True
    if (not any(k in reply for k in ("same_route_owner_verified", "midi_census_performed",
                                      "original_destination_restorable", "history_grouped_after",
                                      "history_busy_after", "history_busy_count_after"))
            and reply.get("owner_history_unchanged") is True):
        owner_proved = (reply.get("known_MIDI_unchanged") is True or
                        ("known_MIDI_unchanged" in reply and reply["known_MIDI_unchanged"] is None
                         and reply.get("known_MIDI_why") == "not_read_a_routing_change_touches_no_MIDI_data"))
    confirmed = (reply.get("ok") is True and reply.get("submitted") is True and reply.get("formal_integer_setter_called") is True
            and owner_proved and reply.get("result_unknown") is False and reply.get("effect_verified") is True
            and reply.get("operation") == ASSIGN and reply.get("active_root") == p.root
            and type(reply.get("id")) is int and 0 < reply["id"] < 2**64
            and type(reply.get("pid")) is int and reply["pid"] == p.pid
            and type(reply.get("thread")) is int and reply["thread"] == p.thread
            and type(reply.get("slot")) is int
            and all(type(reply.get(k)) is int and -2**31 <= reply[k] < 2**31
                    for k in ("expected_before_ID", "requested_ID", "actual_accepted_ID"))
            and reply.get("track_id") == mixer.native(ch) and reply.get("route") == route and reply.get("slot") == slot
            and reply.get("expected_before_ID") == now and reply.get("requested_ID") == reply.get("actual_accepted_ID") == target
            and isinstance(old, dict) and isinstance(new, dict) and old.get("key") == new.get("key") == key
            and type(old.get("native_current_id")) is int and type(new.get("native_current_id")) is int
            and old.get("option_tree_token") == state["option_tree_token"] and old.get("native_current_id") == now
            and new.get("native_current_id") == target and not O.uncertain(reply)
            and reply.get("active_project_changed") is not True)
    # The assignment already read back the binding, owner, ID and after-menu.
    # A later read can represent a different edit. Keep it for incomplete
    # replies and legacy labels, never as a substitute for assignment proof.
    label, by_id = (_assigned_label458(new) if confirmed and reply.get("same_route_owner_verified") is True
                    else (None, False))
    if label is not None:
        after = new["native_current_id"]
        if by_id:
            out["current_name_source"] = "observed_menu_id"
    else:
        try:
            observed = _routing(s, mixer, ch, route, number)
            actual = observed["current"]
            after = actual["native_id"]
        except (BridgeError, ValueError, KeyError, TypeError) as exc:
            out.update(result_unknown=True, automatic_retry_allowed=False)
            out["error"] = f"The assignment outcome is unknown. Independent routing read failed: {exc}"
            return out
        label = actual.get("name")
        if label is None:
            # Cubase sometimes updates the integer before the menu checkmark.
            # Show a unique label from the independent observation, never from the old menu.
            hits = [r.get("name") for r in observed.get("choices", ()) if r.get("native_id") == after]
            if len(hits) == 1 and hits[0]:
                label = hits[0]
                out["current_name_source"] = "observed_menu_id"
    out["current"] = {"id": f"{rid}/{after}", "name": label}
    if confirmed and type(after) is int and after == target:
        out["current_native_id"] = after
        out["status"] = "applied"
        if source:
            out.update(_source_report(s.project.id, source))
        if peer:
            out.update(bus_owner_check="native" if peer[1][1] else "legacy_join")
    else:
        out.update(result_unknown=True, automatic_retry_allowed=False)
        out["error"] = reply.get("error") or "The assignment and independent routing read did not confirm the same destination."
    return out


def send_read(s, channel: str, number: int, *, mixer: Mixer | None = None, ch: str | None = None,
              routing: dict | None = None) -> dict:
    slot = _slot(number)
    mixer = mixer or _directory310(s, scoped_send=True)
    ch = ch or mixer.resolve(channel)
    if routing is None:
        routing = _routing(s, mixer, ch, "send", number)
    if "send_state" in routing:
        return routing["send_state"]
    # Legacy positive response only. Never use a second, unrelated read to conceal a failed scope check.
    from .host16_mixer_cells import dedicated_send
    return dedicated_send(s, mixer, ch, number, routing)


def _first_send_values(mixer, ch, slot, steps, scope, *, destination=None):
    """Pin each requested raw value before the first setter. Never infer a fader from the displayed dB."""
    from .host16_mixer_cells import sends
    frame = getattr(mixer, "frame", None)
    if frame is None:
        return {}  # like _first_values, a control-only adapter without the Mixer frame
    native = mixer.native(ch)
    row = next((r for r in frame.get("channels") or () if r["track_id"] == native), {})
    # The existing census has on/volume/pre. P4 menus carry the same trio and no pan.
    # Decode just this slot, with no implicit fallback reads of unrelated controls.
    # Reuse the send frame already taken for the controls. A local bus token or
    # stale display name alone never proves that the destination changed.
    bound = (destination is not None and frame.get("send_bindings_v1") is True
             and frame.get("same_project_verified") is True and frame.get("two_walks_identical") is True)
    seen = sends(row, None, number=slot + 1, channel_id=ch if bound else None) or {}
    if seen.get("error"):
        raise BridgeError(f"Cannot bind send {slot + 1} of {ch} ({seen['error']}). No setter sent.",
                          outcome="not_submitted")
    item = (seen.get("slots") or [{}])[0]
    if (bound and item.get("destination_id_binding_verified") is True
            and item["destination"]["native_id"] != destination):
        raise BridgeError("The send destination changed after routing. No send controls were written.",
                          outcome="not_submitted")
    issues = item.get("control_issues", {})
    expected = {}
    for index, (name, field, _) in enumerate(steps):
        key = {"level_db": "level_normalized", "pan": "pan_normalized"}.get(name, name)
        raw = item.get(key)
        if raw is None:
            why = issues.get(key if name == "pan" else name)
            if why not in (None, "not_reported", "unavailable_on_build:awaiting_live_confirmation",
                           "unavailable_on_build:parameter_lookup_not_read_only_on_16",
                           "unavailable_on_build:send_pan_unavailable_on_build(send_panner_member_map_not_verified)"):
                raise BridgeError(f"Unreliable first observation of {name} on send {slot + 1} of {ch} "
                                  f"({why}). No setter sent.", outcome="not_submitted")
            if not index:
                continue  # set/volume already start with a scoped GET, before any other setter
            raw = mixer.get(ch, field, slot, **scope)["raw"]
            if not 0 <= raw <= 1 or field in SWITCHES and raw not in (0, 1):
                raise BridgeError(f"Invalid {name} of send {slot + 1} on {ch}. No setter sent.",
                                  outcome="not_submitted")
        expected[field] = float(raw)
    return expected


def send_undo(out):
    """A single recipe must account for *all* applied send controls, or it is not a way back."""
    if (not isinstance(out, dict) or out.get("status") != "applied" or "undo" in out
            or not out.get("applied_controls")):
        return out
    from .lenient import LEVEL_RANGES
    from .undo_guidance import describe
    result = describe("mixer_send_edit", out, None, writes=True)
    recipe = result.get("undo") or {}
    fields = set(out["applied_controls"])
    switch = (out.get("control_readback") or {}).get("enabled", {})
    lo, hi = LEVEL_RANGES["send_level_db"]
    if (not recipe or out.get("do_not_replay") or out.get("interrupted") or out.get("modal_dialog_open")
            or fields != recipe.keys() - {"tool", "channel", "send_number"}
            or "enabled" in fields and switch.get("before_raw", recipe["enabled"]) not in (0, 1)
            or "level_db" in fields and (not lo <= recipe["level_db"] <= hi
                                        or not _distinct_level_displays(out.get("level_readback") or {}))):
        return {**out, "undo": {"reason": "no_verified_inverse"},
                "undo_note": "No complete send edit could be verified from the previous values. See before and the control readbacks."}
    if "level_db" in fields:
        result["undo_note"] += " Send dB uses the captured display precision. Exact raw position and a single native undo step remain unverified."
    if out.get("automation_note"):
        result["undo_note"] += " " + out["automation_note"]
    return result


def send_edit(s, channel: str, number: int, *, enabled, level_db, pre_fader, pan, priority_answer,
              checkpoint=None, routing=None) -> dict:
    slot = _slot(number)
    routed = routing or {}
    destination = routed.get("current_native_id")
    chain = (getattr(getattr(s, "only", None), "status", None) or {}).get("read_chain") or {}
    flags = chain.get("mixer_write") or {}
    bindings = destination is not None and flags.get("send_bindings_v1") is True
    mixer = Mixer(s, send_bindings=True) if bindings else Mixer(s)
    ch, source = mixer.resolve_edit(channel)
    if routed.get("channel_id") and routed["channel_id"] != ch:
        raise BridgeError("The routed track now feeds a different mixer channel. No send controls were written.",
                          outcome="not_submitted")
    scope = {"source": source} if source else {}
    if level_db is not None and bool(mixer.get(ch, "readEnable", **scope)["raw"]):
        hit = mixer.curve(ch, f"send{slot}_level", channel, **scope)      # 15 does not look at Write for a send
        if hit is not None:
            return priority_answer([hit])
    # 15 order: switching off first, otherwise the level before the send opens
    level = [("level_db", "send_volume", level_db)] if level_db is not None else []
    switch = [("enabled", "send_on", enabled)] if enabled is not None else []
    steps = (switch + level if enabled is False else level + switch)
    if pre_fader is not None:
        steps.append(("pre_fader", "send_pre", pre_fader))
    if pan is not None:
        steps.append(("pan", "send_pan", pan))
    expected = _first_send_values(mixer, ch, slot, steps, scope, destination=destination)
    scoped = destination is not None and flags.get("send_destination_scope_v1") is True
    channels = [c for c in getattr(mixer, "channels", ()) if c["id"] == ch]
    wanted = [(ch, field) for _, field, value in steps
              if field == "send_volume" or expected.get(field) is None or _f32(expected[field]) != _f32(float(value))]
    blocked = write_on_answer(s, channels, wanted)
    if blocked is not None:
        _report_gap204(mixer, blocked)
        if any(field != "send_volume" and field in expected for _, field in wanted):
            return blocked  # Already a known change on a bridge that cannot perform the gesture.
        # Unknown first switch/pan or dB: let each normal GET prove equality, with setters disabled.
    out = {"channel_id": ch, "send_number": number, "status": "no_change", "before": {}, "observed": {},
           "request_ids": [], "applied_controls": []}
    _report_gap204(mixer, out)
    observed_write = set()
    if source:
        out.update(_source_report(mixer.project.id, source))
    for index, (name, field, value) in enumerate(steps):
        guard = {**scope, "expected_raw": expected.get(field)}
        # Existing native SendScope covers gain and enable only. Keep pre/post
        # and pan on their own setter protocol and do not add any menu reads.
        if scoped and field in ("send_volume", "send_on"):
            guard["send_scope"] = (destination, None)
        if blocked is not None:
            guard["refuse_change"] = blocked
        try:
            res = (mixer.volume(ch, value, slot=slot, checkpoint=checkpoint, **guard) if name == "level_db"
                   else mixer.set(ch, field, value, slot=slot, checkpoint=checkpoint, **guard))
            if blocked is not None and res is blocked:
                return blocked
        except (BridgeError, ValueError) as exc:
            if out["status"] != "applied":
                raise _name_gaps(mixer, exc)
            res = _partial_failure(exc)
            if res["error"].endswith("Nothing was written."):
                res["error"] = res["error"].removesuffix("Nothing was written.") + (
                    "This control was not written. Earlier changes were left in place.")
        _collect_write(out, res, observed_write, ch, field)
        if "expected_raw" in res and name != "level_db":
            res["before"] = mixer.value(field, res["expected_raw"])
        if res.get("request_id"):
            out["request_ids"].append(res["request_id"])
        if name == "level_db":
            out["before"]["level_normalized"] = res.get("before_raw")
            out["level_readback"] = dict(res)
            if res["status"] == "applied" or res["status"] == "no_change" and "before" in res:
                out["before"]["level_db"] = res.get("before")
        else:
            out["before"][name] = res.get("before")
            out.setdefault("control_readback", {})[name] = dict(res)
            if name in ("pan", "pre_fader"):
                # Match the raw cells read by v200's _reverse, retaining 16's full control_readback.
                out[name + "_edit"] = {"status": res["status"], "before": {"raw": res.get("before_raw")},
                                       "after": {"raw": res.get("after_raw")}}
        out["observed"][name] = res.get("after")
        if res["status"] == "incomplete":
            if (out["applied_controls"] or res.get("submitted") or "expected_raw" in res
                    or res.get("do_not_replay") or res.get("automatic_retry_allowed") is False):
                out.update(do_not_replay=True, automatic_retry_allowed=False)
            out.update(status="incomplete", error=res["error"], failed_control=name,
                       failed_outcome=res.get("outcome") or ("unknown" if res.get("submitted") else "not_submitted"),
                       not_attempted=[item[0] for item in steps[index + 1:]])
            if out["applied_controls"] and out["failed_outcome"] == "not_submitted":
                out["outcome"] = "partially_applied"
            if res.get("receipt_pending") is True:
                out["receipt_pending"] = True
            if res.get("setter_not_called") is True and out["failed_outcome"] == "not_submitted":
                out.update(outcome="partially_applied" if out["applied_controls"] else "not_submitted",
                           failed_setter_not_called=True, retryable=False)
            if res.get("result_unknown"):
                out.update(result_unknown=True, do_not_replay=True, outcome="unknown")
            break
        if res["status"] == "applied":
            out["status"] = "applied"
            out["applied_controls"].append(name)
    if _write_gesture(s) or out.get("automation_write_on") or out.get("automation_may_be_written"):
        _report_write_on(mixer, out, {ch}, observed_write)
    return out


# ------------------------------------------------------------------------------------------------ channel switches
def _joined_switch(s, ref, native, suffix, key):
    """Mode g verifies the live channel and original track together. No mixer-wide census."""
    reply = s.native(f"{GET}:{native}|g|0:{key}{suffix}")
    if (not R._ok_reply(reply, s.project) or reply.get("read_only") is not True
            or reply.get("source_track_verified") is not True or reply.get("source_track_ref") != ref
            or reply.get("active_root", s.project.root) != s.project.root
            or reply.get("track_id", native) != native or reply.get("mode") != "g" or reply.get("key") != key
            or not R._num(reply.get("raw")) or reply["raw"] not in (0, 1)
            or reply.get("error") or reply.get("mutation_submitted") or O.uncertain(reply)):
        reason = reply.get("error") if isinstance(reply, dict) else None
        raise BridgeError(f"Could not confirm {key} for the original track ({reason or 'inconsistent switch read'}).",
                          outcome="not_submitted", request_id=reply.get("id") if isinstance(reply, dict) else None)
    return bool(reply["raw"])


def automation_switches(s, ref: str, *, enable_read: bool = False, checkpoint=None, read_error=None) -> dict:
    """Read / Write of the channel of one track; Read switched on after a curve was written, as on 15."""
    track_id = f"{s.project.id}.{ref}"
    out = {**R.automation_ids(track_id), "read": None, "write": None}
    try:
        joined = (R._join(s.real, s.project, ref, required_by=s.only) if read_error is not None
                  else R._join(s.real, s.project, ref))
    except (BridgeError, ValueError) as exc:
        if read_error is not None:
            read_error(exc)
        # The curve's write receipt belongs to the previous operation. Do not
        # reclassify or repeat it when the post-write Read switch is unavailable.
        out.update(error=str(exc), channel_join="unconfirmed", read_enabled_by_this_call=False,
                   note="The track/channel link changed. No Read or Write switch was touched.")
        return out
    if joined is None:
        out["note"] = ("This track has no mixer channel this bridge can join, so Read/Write were not read; check that "
                       "the track's automation Read (R) is on, or Cubase will not play the curve.")
        return out
    try:
        source = _track_source(s, ref, joined)
        ch = f"{s.project.id}.{joined['channel_track_id']}"
        mixer = None
        if source[1]:
            # mode g verifies the same live source and channel on each read.
            # An already-on Read needs no mixer inventory after an edit.
            out["read"], out["write"] = (_joined_switch(s, ref, joined["channel_track_id"], source[1], k)
                                         for k in ("readEnable", "writeEnable"))
        else:
            mixer = Mixer(s)
            out["read"], out["write"] = bool(mixer.raw(ch, "readEnable")), bool(mixer.raw(ch, "writeEnable"))
        out.update(R.automation_ids(track_id, ch))
        if enable_read and out["read"] is False:
            # Keep the existing fresh CAS, ownership checks and single setter.
            if mixer is None:
                mixer = Mixer(s)
            res = mixer.set(ch, "readEnable", True, checkpoint=checkpoint, source=source)
            out.update(_source_report(mixer.project.id, source))
            out["read_enabled_by_this_call"] = res["status"] == "applied"
            if res["status"] == "applied":
                out["read"], out["read_enable_request_id"] = True, res.get("request_id")
            elif res["status"] == "no_change" and res.get("after") is True:
                # The fresh scoped getter already found Read on. The user
                # turned it on between observations; do not claim our setter.
                out["read"] = True
            else:
                out["read_enable_error"] = res.get("error")
                out["read_enable_request_id"] = res.get("request_id")
                if res.get("result_unknown"):
                    out.update(read=None, result_unknown=True, do_not_replay=True)
    except (BridgeError, ValueError) as exc:
        if read_error is not None:
            read_error(exc)
        out["error"] = str(exc)
    if enable_read and out["read"] is None:
        out["playback_note"] = "The automation Read state could not be determined on this track."
    elif enable_read and out["read"] is False:
        out["playback_note"] = ("Automation Read is off on this track, so Cubase will not play the curve; switch it on "
                                "with mixer_edit(edits=[{'channel': ..., 'automation_read': true}]).")
    return out


# ------------------------------------------------------------------------------------------------ inserts
def read_slots(s, channel: str | None, *, mixer=None, post_move=False) -> dict:
    """plugins_read_slots: the Insert slots of one channel, or of every channel (as on 15: no time limit)."""
    from .host16_session import SLOT_COUNT
    mixer = mixer or _directory310(s)
    wanted = [mixer.resolve(channel)] if channel is not None else [c["id"] for c in mixer.channels]
    names = {c["id"]: c.get("name") for c in mixer.channels}
    rows, complete, notes = [], bool(mixer.state.get("complete")) or channel is not None, []
    from . import host16_insert_identity as inv
    inventory = post_move or getattr(getattr(s, "turn", None), "tool", None) in (
        "plugins_read_slots", "sidechain_read", "sidechain_connect"
    )
    for ch in wanted:
        slots, ok = [], True
        native = mixer.native(ch)
        frame, cids, meta = inv.inventory_frame(s, native) if inventory else (None, None, {})
        if meta.get("rack_status") == "unknown":
            ok = False
        for index in range(SLOT_COUNT if frame is None else len(frame)):
            if frame is not None and frame[index] == "0":
                slots.append({"slot_index": index, "state": "empty", "name": None, "plugin_id": None})
                continue
            reply = s.slot_state(native, index)
            error = str(reply.get("error") or "")
            issue = inv.inventory_issue(s, native, index, reply, frame, cids) if inventory else None
            if issue:
                # No transferable control or parameter identity for this channel.
                # Explicitly distinguish absence from an unsupported/inconsistent read.
                ok = issue == inv.NO_CONTAINER
                if issue == inv.UNPROFILED and frame:
                    # Occupancy came from the read-only rack. No attempt to obtain
                    # a parameter ID or a switch from a denied channel class.
                    slots = [({"slot_index": i, "state": "empty", "name": None, "plugin_id": None}
                              if token == "0" else
                              {"slot_index": i, "state": "occupied", "plugin_instance": token,
                               "name": None, "plugin_id": None, "plugin_id_why": issue,
                               "bypassed": None, "power": None, "slot_identity_verified": False})
                             for i, token in enumerate(frame)]
                else:
                    slots = []
                meta.update(rack_status="no_slots" if ok else "occupancy_only" if slots else "unknown",
                            rack_reason=issue, controls_request_id=str(reply.get("id")))
                break
            if reply.get("ok") is True and error:
                raise BridgeError("Conflicting Insert switch response. Refresh plugins_read_slots.", outcome="not_submitted")
            if reply.get("ok") is True:
                slots.append({"slot_index": index, "state": "occupied", "plugin_instance": reply.get("plugin_instance"), "name": reply.get("plugin_name"), "plugin_id": None,
                              "bypassed": None if reply.get("bypassed") is None else bool(reply["bypassed"]),
                              "power": None if reply.get("power") is None else bool(reply["power"])})
                if reply.get("scope_identity_v1") is True:
                    if (reply.get("active_root") != s.project.root or reply.get("track_id") != mixer.native(ch)
                            or reply.get("section") != "Inserts" or reply.get("slot") != index):
                        slots[-1] = {"slot_index": index, "state": "unknown", "name": None, "plugin_id": None,
                                     "plugin_id_why": "slot_scope_changed_during_inventory"}
                        ok = False
                    else:
                        for key in ("slot_identity_token", "controller_identity_token", "plugin_class_id",
                                    "plugin_class_id_why", "slot_identity_verified", "external_hardware"):
                            slots[-1][key] = reply.get(key)
                        from .host16_slot_control import _identity
                        if (reply.get("slot_identity_verified") is True and reply.get("external_hardware") is False
                                and _identity(reply, "Inserts")):
                            slots[-1]["class_id"] = reply["plugin_class_id"]
                            # A direct request has already observed the rack twice, then
                            # the exact slot, controller and target twice in the scoped switch.
                            # Host-provided CID and node must agree with the vector (inventory_issue).
                            # Older layouts without that witness still take the original page path.
                            if inventory and (channel is None or (frame and cids and cids[index])):
                                pid = inv.inventory_id(s.project, ch, native, index, reply)
                                if pid:
                                    slots[-1].update(plugin_id=pid, plugin_id_source="scoped_insert_controls",
                                                     parameter_read_verified=False)
            elif error.startswith("insert_slot_in_strip_mode_not_served_on_16"):
                from .host16_insert_identity import control_refusal
                from .host16_session import SLOT
                native = mixer.native(ch)
                command = f"{SLOT}:{s.project.wire}:track_id={native}:slot={index}"
                if not control_refusal(s.project, command, reply):
                    raise BridgeError("Ambiguous Insert switch refusal. Refresh plugins_read_slots.", outcome="not_submitted")
                ok = False
                slots.append({"slot_index": index, "state": "unknown", "name": None, "plugin_id": None,
                              "bypassed": None, "power": None, "controls_error": error, "controls_request_id": reply["id"],
                              "plugin_id_why": "read_one_channel_for_parameter_identity", "parameter_identity_verified": False})
                if error not in notes:
                    notes.append(error)
            elif "beyond_live" in error:         # the channel has no more slots than Cubase reports
                break
            elif "empty" in error or "no_plugin" in error or "not_occupied" in error:
                slots.append({"slot_index": index, "state": "empty", "name": None, "plugin_id": None})
            else:
                ok = False
                slots.append({"slot_index": index, "state": "unknown", "name": None, "plugin_id": None})
                if inventory:
                    slots[-1]["plugin_id_why"] = error or "insert_controls_unavailable"
                if error and error not in notes:
                    notes.append(error)
        if channel is not None:
            if meta.get("rack_status") != "occupancy_only":
                _plugin_ids(s, native, ch, slots, notes)
            if inventory and frame and any(
                    item.get("plugin_id_why") == "slot_instance_changed_while_reading"
                    or (item.get("plugin_instance") and item["plugin_instance"] != frame[item["slot_index"]])
                    for item in slots):
                ok, slots = False, []
                meta.update(rack_status="unknown", rack_reason="rack_changed_during_inventory")
        if not ok and meta.get("rack_reason") and meta["rack_reason"] not in notes:
            notes.append(meta["rack_reason"])
        rows.append({"channel_id": ch, "channel_name": names.get(ch), "slots": slots, "complete": ok, **meta})
        complete = complete and ok
    from .host16_plugin_reports import fill_names
    fill_names((item for channel_row in rows for item in channel_row["slots"]
                if item.get("class_id") and not item.get("plugin_id_why")), "effect")
    from .parameter_data import forget
    handed_out = {item.get("plugin_id") for row in rows for item in row["slots"]} - {None}
    forget(handed_out.__contains__)
    out = {"project_id": s.project.id, "complete": complete, "channels": rows, "source": "cubase16_insert_slot_controls"}
    if channel is None and any(r["state"] == "occupied" and not r.get("plugin_id")
                               and r.get("external_hardware") is not True for c in rows for r in c["slots"]):
        notes.append("For missing Insert IDs, plugins_read_slots(channel=...) checks parameter identity where available.")
    if notes:
        out["notes"] = notes
    return out


def instrument_slots(s, channel):
    """The native instrument selector is distinct from Insert 0 and never aliases a rack."""
    from .host16_session import instrument_page
    mixer = _directory310(s)
    explicit = mixer.resolve(channel) if channel is not None else None
    rows = []
    complete = bool(mixer.state.get("complete")) or explicit is not None
    for item in mixer.channels:
        ch = item["id"]
        if explicit is not None and ch != explicit:
            continue
        role = (item.get("role") or "").casefold()
        if explicit is None and not any(k in role for k in ("instrument", "sampler", "drum", "synth")):
            continue
        native = mixer.native(ch)
        reply, _ = s._parameter_page(native, "instrument", 0, 1)
        row = dict(channel_id=ch, slot_id=f"{ch}.instrument", channel_name=item.get("name"), class_id=None,
                   state="unknown", name=None, role=item.get("role"))
        node, controller = reply.get("node_identity_token"), reply.get("controller_identity_token")
        if (reply.get("ok") is True and instrument_page(reply)
                and reply.get("channel_serial") == int(native.rpartition("-")[2]) and node and controller):
            row.update(state="loaded", plugin_id=f"{ch}.instrument.0.{node}.{controller}",
                       name=reply.get("plugin_identifier"), controller_source=reply["controller_source"],
                       controller_wrapper=reply["controller_wrapper"], same_instance_verified=True)
        elif reply.get("error") == "no_instrument_loaded":
            row.update(state="empty")
        else:
            complete = False
            row["parameter_read_error"] = reply.get("error") or "instrument_instance_unverified"
        rows.append(row)
    return {"project_id": s.project.id, "complete": complete, "slots": rows}


def _plugin_ids(s, native: str, ch: str, slots: list[dict], notes: list[str]) -> None:
    """The plugin_id of each occupied slot: the identity tokens the parameter tools check on every write. They come
    from the plug-in's own controller, so a slot the bridge cannot open keeps plugin_id null and says why."""
    from .host16_session import PLUGIN_PAGE
    for row in slots:
        if "controls_error" in row:
            from .host16_insert_identity import identify
            try:
                identify(s, native, ch, row)
            except BridgeError as exc:
                row["plugin_id_why"] = str(exc)
                notes.append(f"Insert parameter identity not readable: {exc}")
                return
            continue
        if row["state"] != "occupied":
            continue
        if row.get("plugin_id_source") == "scoped_insert_controls" and row.get("plugin_id"):
            continue  # Address only. No parameter or activity claim and no plug-in call to resolve it again.
        try:
            page = s.native(f"{PLUGIN_PAGE}:{native.rpartition('-')[2]}:{row['slot_index']}:0:1")
        except BridgeError as exc:
            notes.append(f"plugin_id not readable: {exc}")
            return
        node, controller = page.get("node_identity_token"), page.get("controller_identity_token")
        if page.get("ok") is True and node and controller and (
                row.get("plugin_instance") not in (None, node)
                or row.get("controller_identity_token") not in (None, controller)
                or row.get("slot_identity_verified") is False or row.get("external_hardware") is True
                or (page.get("class_id") is not None and row.get("plugin_class_id") not in (None, page["class_id"]))
                or page.get("plugin_kind", "insert") != "insert" or page.get("same_instance_verified") is False
                or page.get("channel_serial", int(native.rpartition("-")[2])) != int(native.rpartition("-")[2])
                or page.get("slot_index") != row["slot_index"]):
            row["plugin_id_why"] = "slot_instance_changed_while_reading"
        elif page.get("ok") is True and node and controller:
            row["plugin_id"] = f"{ch}.insert.{row['slot_index']}.{node}.{controller}"
        elif page.get("error"):
            row["plugin_id_why"] = page["error"]


# ------------------------------------------------------------------------------------------------ MixConsole history
def history_step(s, action: str, checkpoint=None) -> dict:
    """One step of Cubase's MixConsole history (its own Undo / Redo MixConsole Step command)."""
    if action not in ("undo", "redo"):
        raise ValueError("Expected MixConsole undo or redo.")
    p = s.project
    reply = s.native(f"{action}_mixconsole_step:expected_pid={p.pid}:expected_root={p.root}", writes=True,
                     checkpoint=checkpoint)
    phase = O.phase(reply)
    if phase == "not_submitted":
        if reply.get("error") == f"host_reports_no_MixConsole_step_to_{action}":
            return {"action": action, "status": "refused", "error": f"Nothing to {action} in the MixConsole history."}
        if reply.get("error") == "MixConsole_history_took_no_step_now_nothing_changed":
            return {"action": action, "status": "refused", "error": "Cubase made no MixConsole step now: its history is busy, although "
                    f"steps are still listed. Nothing changed. Call {action} again."}
        raise BridgeError(f"{action}_mixconsole_step: {reply.get('error') or 'not executed'}. No command was submitted "
                          f"to {s.only.label}.", outcome="not_submitted", request_id=reply.get("id"))
    if phase in ("submission_unknown", "executed_unconfirmed"):
        return O.unknown(reply, phase, action=action, history="mixconsole")
    return {"action": action, "status": phase, "request_id": str(reply.get("id")),
            "history": "mixconsole", "automatic_retry_allowed": False,
            **({"step": reply["stepped_entry_label"]} if reply.get("stepped_entry_identified") is True
                and isinstance(reply.get("stepped_entry_label"), str) else {}),
            **{k: reply[k] for k in ("executed", "same_project", "verified_by", "stepped_entry_identified",
                                     "warning", "top_entry_check_note", "top_entry_checked",
                                     "stepped_entry_label", "mixconsole_history_before", "mixconsole_history_after")
               if k in reply},
            **_history_now(reply.get("mixconsole_history") or {k: reply.get(f"mixconsole_history_{k}") for k in ("before", "after")}, action)}


def _history_now(history, action: str) -> dict:
    """Keep availability separate from the identity of the step Cubase took."""
    def frame(side):
        items = ((history or {}).get(side) or {}).get("items") if isinstance(history, dict) else None
        return items[0] if isinstance(items, list) and len(items) == 1 and isinstance(items[0], dict) else {}
    after = frame("after")
    if isinstance(history, dict) and isinstance(history.get("after"), dict) and type(history["after"].get("undo_count")) is int:
        after = history["after"]            # known also when this project has no history yet
    out = {}
    if isinstance(history, dict) and isinstance(history.get("after"), dict) and history["after"].get("complete") is False:
        return {**out, "undo_available": None, "redo_available": None}     # not known, never "none left"
    return {**out, **{f"{k}_available": after[f"{k}_count"] > 0 for k in ("undo", "redo")
                      if type(after.get(f"{k}_count")) is int}}


def routing_read_available(only, name, args, kwargs) -> bool:
    # Only a read that lets Cubase rebuild the menu; the plain read keeps its present route.
    a = _routing_args(*args, **kwargs)
    return (routing_flags(only)["prepare"] and a["prepare_choices"] and a["route"] in ("input", "output", "send")
            and (a["send_number"] is None or a["route"] == "send"))


def routing_read_route(name, studio, only, args, kwargs) -> dict:
    from ..facade16 import _with_session, _polish_routing_read
    a = _routing_args(*args, **kwargs)
    return _polish_routing_read(_with_session(studio, only, name, lambda s: routing_read(
        s, a["target"], a["route"], a["send_number"], prepare=True, checkpoint=a["checkpoint"])))


def _routing_args(target, route, *, send_number=None, prepare_choices=True, checkpoint=None) -> dict:
    return locals()


def routing_set_available(only, name, args, kwargs) -> bool:
    return routing_flags(only)["assign"]


def routing_set_route(name, studio, only, args, kwargs) -> dict:
    from ..facade16 import _with_session

    def call(s, channel, route, destination, *, send_number=None, checkpoint=None):
        return routing_set(s, channel, route, destination, send_number, studio._match_routing_choice,
                           prepare=routing_flags(only)["prepare"], checkpoint=checkpoint)
    return _with_session(studio, only, name, lambda s: call(s, *args, **kwargs))
