"""Resolve a Cubase 16 automation lane to its actual plug-in instance.

R19 only supports track + native key. A key is never permission to target
a different instance. A later bridge can publish an instance-aware scope.
"""
from __future__ import annotations

from dataclasses import dataclass

from .mailbox import BridgeError
from . import host16_reads as R


def features(only):
    return ((only.status.get("read_chain") or {}).get("plugin_features") or {})


@dataclass(frozen=True)
class Binding:
    project_id: str
    track: str
    native: str
    slot: int | str
    node: str
    controller: str
    parameter_id: int
    key: int
    scoped: bool
    display_targets: tuple[tuple[str, float, int], ...] = ()  # text, resolved SDK value, SDK step count

    direct_id: bool = False  # by-ID scope. Do not interpret a legacy page as an SDK lane proof.

    @property
    def suffix(self):
        return f":owner_node={self.node}:owner_controller={self.controller}" if self.scoped else ""

    def check(self, reply):
        if reply.get("ok") is not True:
            return
        from .host16_session import instrument_page
        pid, thread, root = self.project_id.split(".")
        if (reply.get("node_identity_token") != self.node or reply.get("controller_identity_token") != self.controller
                or reply.get("pid") not in (None, int(pid)) or reply.get("thread") not in (None, int(thread))
                or reply.get("active_root") not in (None, root)
                or reply.get("channel_serial") not in (None, int(self.native.rpartition("-")[2]))
                or reply.get("channel_epoch", self.native.rpartition("-")[0]) != self.native.rpartition("-")[0]
                or reply.get("same_instance_verified", True) is not True
                or reply.get("plugin_fault") or ("references" in reply and (
                    not isinstance(reply["references"], dict) or reply["references"].get("released") is not True))
                or self.slot == "instrument" and not instrument_page(reply)
                or self.slot != "instrument" and reply.get("plugin_kind", "insert") != (str(self.slot).rstrip("0123456789") or "insert")
                or (self.slot != "instrument" and reply.get("slot_index") not in (None, int(str(self.slot).lstrip("stripmodula"))))):
            raise BridgeError("The plug-in instance changed. Refresh plugins_read_slots for this channel.",
                              request_id=reply.get("id"))

    def recheck(self, session):
        if self.project_id != session.project.id:
            raise BridgeError("The active project changed before the automation edit. Refresh plugins_read_slots.")
        page, _ = session._parameter_page(self.native, self.slot, 0, 1)
        if page.get("ok") is not True:
            raise BridgeError(f"Could not confirm the plug-in instance: {page.get('error') or 'unreadable'}.",
                              request_id=page.get("id"))
        self.check(page)

    def _scope_matches(self, data):
        """Check every identity the bridge actually returned. A lane owner handle
        (owner) is not the plug-in device (owner_node). Never equate the two."""
        pid, thread, root = self.project_id.split(".")
        wanted = {"pid": int(pid), "observed_pid": int(pid), "thread": int(thread),
                  "track_ref": self.track, "active_root": root, "expected_root": root,
                  "observed_walks_equal": True, "active_project_unchanged": True,
                  "same_instance_verified": True, "parameter_key": f"native_{self.key}",
                  "owner_node": self.node, "owner_controller": self.controller,
                  "parameter_id": self.parameter_id}
        if data.get("formal_native_key") is not None:
            wanted["formal_native_key"] = self.key
        return all(k not in data or (type(data[k]) is type(v) and data[k] == v)
                   for k, v in wanted.items())

    def _owner_proved(self, reply):
        return (reply.get("owner_node") == self.node and reply.get("owner_controller") == self.controller
                and reply.get("requested_plugin_owner_matched", True) is True)

    def verify_lane(self, reply, *, observe_only=False):
        """Only an explicitly read-only legacy lookup may return an unattributed key."""
        if reply.get("ok") is not True:
            return False
        if reply.get("parameter_key") != f"native_{self.key}":
            raise BridgeError("The automation parameter returned by Cubase is different. Read the lane again.")
        if not self._scope_matches(reply):
            raise BridgeError("The automation lane belongs to a different track, project or plug-in instance, or it changed.",
                              request_id=reply.get("id"))
        snap = reply.get("snapshot")
        if isinstance(snap, dict) and not self._scope_matches(snap):
            raise BridgeError("The automation preview belongs to a different plug-in instance or parameter.",
                              request_id=reply.get("id"))
        codec = reply.get("value_codec")
        owner = codec.get("plugin_parameter") if isinstance(codec, dict) else None
        if not isinstance(owner, dict):
            owner = {}
        if not self._scope_matches(owner):
            raise BridgeError("The plug-in parameter codec contradicts the requested instance or parameter.",
                              request_id=reply.get("id"))
        # A bare track/key read can report requested_plugin_owner_matched=false
        # simply because the bridge received no owner selector. It is not a proof.
        proved = self._owner_proved(reply)
        if not proved and not (observe_only and not self.scoped):
            raise BridgeError("The automation lane does not identify this plug-in instance. "
                              "Use automation_read(target='channel_keys', channel=...) for native lanes. "
                              "A track and parameter ID alone cannot authorize a plug-in edit.",
                              request_id=reply.get("id"))
        if reply.get("lane_present") is False:
            return proved
        actual = owner.get("parameter_id", reply.get("parameter_id"))
        # A scoped exact read publishes both route and parameter evidence. Previews carry only the ID.
        exact = self.scoped and "requested_plugin_owner_matched" in reply
        if (type(actual) is not int or actual != self.parameter_id
                or owner.get("resolved", not exact) is not True or owner.get("route_confirmed", not exact) is not True
                or owner.get("owner_field_is_device", True) is not True):
            if observe_only and not self.scoped:
                return False  # raw observed values may still be useful, never as this plug-in's verified lane
            reason = owner.get("why") or "parameter identity unconfirmed"
            raise BridgeError(f"Cannot identify the automation lane of this plug-in ({reason}). "
                              "Read automation_read(target='channel_keys', channel=...) for the native keys.",
                              request_id=reply.get("id"))
        if self.display_targets:
            from .host16_plugin_curve import check_steps
            check_steps(self, reply)
        return proved

    def verify_effect_owner(self, reply):
        """The edit, undo and reconcile each belong to the instance that supplied the preview."""
        from .host16_contract import executed
        if reply.get("ok") is not True and not executed(reply):
            return
        pid, thread, _ = self.project_id.split(".")
        if (not self._owner_proved(reply) or reply.get("pid") != int(pid) or reply.get("thread") != int(thread)
                or not self._scope_matches(reply)
                or any(isinstance(reply.get(side), dict) and (not self._scope_matches(reply[side])
                       or reply[side].get("requested_plugin_owner_matched", True) is not True)
                       for side in ("before", "after"))):
            raise BridgeError("The automation receipt does not identify this plug-in instance. "
                              "Do not replay this edit. Read the lane on the current plug-in.",
                              request_id=reply.get("id"), outcome="unknown")


def keyed_lane_writer(only):
    """The direct controller-ID and owner-bound lane forms, independent of full page enumeration."""
    from .host16_instrument_values import enabled
    project = ((only.status.get("read_chain") or {}).get("project_features") or {})
    return (enabled(only, lane=True)
            and project.get("automation_point_rows_v1") is True
            and project.get("automation_plugin_lane_create_v1") is True)


def strip_keyed(only):
    f = features(only)
    return (f.get("channel_strip_read_v1") is True and f.get("lane_identity") is True
            and keyed_lane_writer(only))


def _gives_values(session):
    """automation_edit that makes a lane or changes points. Reading and delete_points put no value anywhere."""
    turn = session.turn
    return getattr(turn, "tool", None) == "automation_edit" and getattr(turn, "lane_action", None) != "delete_points"


def _refuse_data(session, parsed, parameter):
    """The row in hand shows a pointer where a number belongs: noted, and no lane follows it."""
    from . import parameter_data as PD
    if parameter.get("value_why") == PD.ERROR or PD.is_data(parameter.get("normalized")):
        PD.note(session.turn, parsed[0], parameter, parameter.get("data_why") or PD.WHY)
        if _gives_values(session):
            PD.refuse_noted(parsed[0], [parameter["id"]])
        return True
    return False


def _by_id(session, parsed, parameter_id):
    """Use the same explicit SDK ID as automation_read. The native key is a candidate only.
    capLane always checks the exact owner, controller, unique key and joined track before creating;
    an existing lane must agree with that owner and its own parameter codec before any edit.
    """
    from ..facade16 import session_mixer
    from .host16_session import FIRST_PLUGIN_KEY, SLOT_COUNT
    from . import host16_instrument_lane as lanes, host16_param_selection as sel, param_display
    from .host16_insert_identity import _matches, _token, _uint
    from .host16_reads import _num
    if type(parameter_id) is not int or not 0 <= parameter_id <= 0xFFFFFFFF - FIRST_PLUGIN_KEY:
        raise ValueError("Use the parameter ID from plugin_parameters_read.")
    plugin_id, instrument = parsed[0], parsed["kind"] == "instrument"
    if (session.turn.plugin_id and session.turn.plugin_id != plugin_id
            or parsed["slot"] != str(int(parsed["slot"]))
            or not (parsed["slot"] == "0" if instrument else 0 <= int(parsed["slot"]) < SLOT_COUNT)):
        raise BridgeError("Plug-in address changed. Refresh plugins_read_slots.", outcome="not_submitted")
    session.turn.plugin_id = plugin_id
    if not lanes._served(session, parsed, plugin_id):
        raise BridgeError("This slot has no controller-ID lane route.", outcome="not_submitted")
    # The current all_tracks reply already supplies BOTH the exact native
    # channel handle and its reverse join. Its two native walks validate the
    # active project and reject conflicts. No channel names or send cells
    # are used. Preserve controller, Lane key and editor checks below.
    channel = parsed["ch"]
    prefix = session.project.id + "."
    native = channel[len(prefix):] if channel.startswith(prefix) else ""
    mapping = None
    if (getattr(session, "_mixer16", None) is None and R._CHANNEL.fullmatch(native)
            and R._has_map(session.project, session.only)):
        mapping = R._join_map(session.real, session.project, session.only)
    if mapping is not None:
        track = R._mapped_ref(mapping, native)
        if track is None:
            # A plug-in lane without a joined track still needs a live
            # mixer channel and the independent owner lookup, as before.
            native = session_mixer(session).native(channel)
            track = _track_from_owner(session, parsed)
    else:
        mixer = session_mixer(session)
        native = mixer.native(channel)
        track = mixer.track_ref(channel) or _track_from_owner(session, parsed)
    if not track:
        raise session.ladder.refuse("automation of this plug-in", "no matching track or automation owner")
    key = FIRST_PLUGIN_KEY + parameter_id
    form = lanes._forms(session, instrument)[1]
    sdk = lanes._controller(session, f"{param_display._head(session.project, plugin_id)}:ids={parameter_id}", form)
    raw = sdk["parameters"][0]
    if raw.get("known") is True and _refuse_data(session, parsed, raw):
        raw = {**raw, "normalized": 0.0}      # delete_points: only the other fields of the row are looked at
    row = sel._row(raw, sdk["parameter_count"], False)
    from .host16_named import verify
    verify(plugin_id,parameter_id,row["title"],sdk)
    if (row["parameter_id"] != parameter_id or not row["can_automate"] or row["read_only"] or row["hidden"]
            or sdk["parameters"][0]["flags"] & lanes._PROGRAM_CHANGE):
        raise BridgeError("This controller parameter cannot receive automation.", outcome="not_submitted")
    if form == "lane":
        ref = sdk["instrument_read"]["parameter"]
        if (not _matches(ref, sdk_id=parameter_id, native_key=key, owner_field_is_device=True, page_key_matched=True)
                or not _token(ref.get("parameter_identity_token")) or not _uint(ref.get("value_mode"))
                or not _num(ref.get("native_min")) or not _num(ref.get("native_max"))
                or ref["native_min"] >= ref["native_max"]):
            raise BridgeError("The control and its native lane key disagree.", outcome="not_submitted")
    slot = ("instrument" if instrument else parsed["kind"]+parsed["slot"]
            if parsed["kind"] in ("modulator","strip") else int(parsed["slot"]))
    return Binding(session.project.id, track, native, slot, parsed["node"], parsed["ctrl"], parameter_id, key, True, direct_id=True)


def resolve(session, parsed, parameter_id):
    if parsed["kind"] == "modulator":
        if getattr(session.turn, "tool", None) == "automation_edit":
            session._plugin_slot("Modulators", int(parsed["slot"]))      # the read switch alone opens no edit, whatever else is confirmed
        if _gives_values(session):
            from .host16_modulator_data import refuse
            refuse(session, parsed[0], [parameter_id])
    if (getattr(session.turn,"tool",None)=="automation_edit" and parsed["kind"]=="strip"
            and strip_keyed(session.only)):
        return _by_id(session, parsed, parameter_id)
    if (getattr(session.turn, "tool", None) == "automation_edit" and parsed["kind"] in ("insert", "instrument", "modulator")
            and keyed_lane_writer(session.only)
            and (features(session.only).get("parameter_route_confirmed") is False
                 or parsed["kind"] == "instrument" and features(session.only).get("instrument") is False)):
        return _by_id(session, parsed, parameter_id)
    return resolve_many(session, parsed, [parameter_id])[parameter_id]


def _track_from_owner(session, parsed):
    """An existing sibling lane can locate the same plugin, even when the mixer cannot join this track.

    Only the build's admitted all-track lookup counts. The normal controller/key proof
    and all subsequent scope checks still apply, including when creating a first lane for a parameter.
    """
    from .host16_instrument_lane import _lookup
    from .host16_instrument_values import enabled
    from .host16_session import FIRST_PLUGIN_KEY
    if (parsed["kind"] not in ("instrument", "insert", "modulator") or not enabled(session.only, lane=True)
            or getattr(session.turn, "tool", None) != "automation_edit"):
        return None
    reply, present = _lookup(session, parsed, "all")
    if not present or reply["owner_lookup"]["complete"] is not True:
        return None
    lanes = reply.get("lanes")
    if (not isinstance(lanes, list) or not lanes or any(
            not isinstance(lane, dict) or type(lane.get("parameter_id")) is not int or lane["parameter_id"] < 0
            or lane.get("native_key") != FIRST_PLUGIN_KEY + lane["parameter_id"]
            or not isinstance(lane.get("lane_ref"), str) or not R._HEX.fullmatch(lane["lane_ref"])
            for lane in lanes)):
        raise BridgeError("The instrument owner could not be tied to its native automation lanes.",
                          outcome="not_submitted", request_id=reply.get("id"))
    return reply["track_ref"]


def resolve_many(session, parsed, parameter_ids):
    """One controller walk for a batch. Never retain a lane key across tool calls."""
    from . import parameter_data
    from ..facade16 import session_mixer
    from .host16_session import FIRST_PLUGIN_KEY, SLOT_COUNT
    wanted = set(parameter_ids)
    if not wanted:
        return {}
    if any(type(key) is not int or not 0 <= key <= 0xFFFFFFFF for key in wanted):
        raise ValueError("Use the parameter ID from plugin_parameters_read.")
    if _gives_values(session):
        parameter_data.refuse_noted(".".join(parsed[g] for g in ("ch", "kind", "slot", "node", "ctrl")), wanted)
    flags = features(session.only)
    scoped = flags.get("lane_identity") is True
    if parsed["kind"] == "instrument" and parsed["slot"] == "0" and flags.get("instrument") is True and scoped:
        slot = "instrument"
    elif parsed["kind"] == "insert":
        slot = int(parsed["slot"])
        if not 0 <= slot < SLOT_COUNT or str(slot) != parsed["slot"]:
            raise BridgeError("Insert slot is not available. Refresh plugins_read_slots.")
    elif parsed["kind"] in ("strip", "modulator") and scoped:
        slot = parsed["kind"] + parsed["slot"]
    else:
        raise session.ladder.refuse("automation of this plug-in", "instrument_slot_node_not_mapped"
                                    if parsed["kind"] == "instrument" else "strip_section_not_served_on_16")
    # A PP1 controller can supply a value while the automation lane still
    # lacks an owner/key mapping. Only an explicit denial is conclusive.
    observe_only = not scoped and getattr(session.turn, "tool", None) == "automation_read"
    if flags.get("parameter_route_confirmed") is False and not observe_only:
        raise BridgeError(
            "not_available_on_build: plugin_parameter_route_unconfirmed_on_build. "
            "automation_read(target='channel_keys', channel=...) lists native lanes, "
            "but the bridge cannot attribute a lane to this plug-in parameter. "
            "Read its current controller value with plugin_parameters_read.",
            outcome="not_submitted")
    mixer = session_mixer(session)
    native = mixer.native(parsed["ch"])
    track = mixer.track_ref(parsed["ch"])
    if track is None and scoped:
        track = _track_from_owner(session, parsed)
    if track is None:
        raise session.ladder.refuse("automation of this plug-in", "its channel has no track this bridge can join",
                                    extra="No unique native track or existing automation owner was available. "
                                          "Use automation_read(target='channel_keys', channel=<track>) "
                                          "to inspect this track. No helper lane was created.")
    binding = Binding(session.project.id, track, native, slot, parsed["node"], parsed["ctrl"], 0, 0, scoped)
    offset, found, prior_count = 0, {}, None
    while wanted - found.keys():
        page, rows = session._parameter_page(native, slot, offset, 256)
        binding.check(page)
        if page.get("ok") is not True:
            raise BridgeError(f"Could not read the target plug-in: {page.get('error') or 'no reply'}. "
                              "Refresh plugins_read_slots.", request_id=page.get("id"))
        ctl = page.get("controller") or {}
        count = ctl.get("parameter_count")
        if (ctl.get("offset", offset) != offset or
                prior_count is not None and (type(count) is not int or count != prior_count)):
            raise BridgeError("The plug-in parameter page changed. Refresh plugin_parameters_read.",
                              outcome="not_submitted", request_id=page.get("id"))
        prior_count = count
        for parameter in rows:
            pid = parameter.get("id")
            if pid not in wanted:
                continue
            if pid in found:
                raise BridgeError("The plug-in parameter ID was returned twice. Refresh plugin_parameters_read.")
            if parsed["kind"] != "strip" or getattr(session.turn, "tool", None) == "automation_edit":
                _refuse_data(session, parsed, parameter)
            from .host16_named import verify
            verify(getattr(parsed,"string",None),pid,parameter.get("title"),page)
            key = parameter.get("automation_native_key")
            if type(pid) is not int:
                raise BridgeError("The current plug-in parameter ID is invalid.")
            if key is not None and (type(key) is not int or pid > 0xFFFFFFFF - FIRST_PLUGIN_KEY
                    or key != FIRST_PLUGIN_KEY + pid or parameter.get("automation_native_key_why")
                    or parameter.get("read_only") is True or parameter.get("hidden") is True
                    or parameter.get("can_automate") is False):
                raise BridgeError("The current plug-in parameter and its native automation key disagree.")
            if type(key) is not int or not 0 <= key <= 0xFFFFFFFF:
                if (scoped or "automation_native_key" in parameter or parameter.get("automation_native_key_why")
                        or pid > 0xFFFFFFFF - FIRST_PLUGIN_KEY):
                    cause = parameter.get("automation_native_key_why") or "no confirmed parameter key"
                    raise session.ladder.refuse("automation of this plug-in", cause,
                                                extra="Use automation_read(target='channel_keys', channel=...) "
                                                      "for the native lane list. A key alone cannot identify this "
                                                      "plug-in parameter.")
                # R19: lookup candidate only. The bridge must independently identify
                # this exact parameter in the O10 readback before any edit.
                key = FIRST_PLUGIN_KEY + pid
            found[pid] = Binding(binding.project_id, track, native, slot, binding.node, binding.controller,
                                 pid, key, scoped)
        if not (wanted - found.keys()):
            break
        # inspect_plugin_parameters emits one position for every SDK
        # index, including skipped ones. A page may have no numeric IDs.
        width = len(ctl.get("parameters") or rows)
        offset += width
        if not width or type(count) is not int or offset >= count:
            raise BridgeError(f"Missing parameters {sorted(wanted-found.keys())}. Refresh plugin_parameters_read.")
    # A census of other Inserts cannot identify the actual owner. Instruments
    # and Strip modules may share the key. Inspect the requested lane itself.
    return found


def read(session, parsed, parameter_id):
    if parsed["kind"] in ("instrument", "insert", "modulator", "strip"):
        from .host16_instrument_lane import read as read_instrument
        out = read_instrument(session, parsed, parameter_id)
        if out is not None:
            if (parsed["kind"]=="strip" and features(session.only).get("parameter_route_confirmed") is False
                    and not strip_keyed(session.only)):
                if parameter_id is None:
                    for item in out["automated_parameters"]:
                        item["controller_automatable"]=item["writer_eligible"]
                        item["writer_eligible"]=False
                else:
                    for k in ("edit_scope","edit_route","edit_note"):
                        out.pop(k,None)
                    out.update(editable=False,writer_eligible=False)
                out["edit_unavailable_why"]="strip_write_route_not_confirmed"
            ref = out.get("track_ref")
            track_id = f"{session.project.id}.{ref}" if ref else (out.get("automation_read_write") or {}).get("track_id")
            out.update(R.automation_ids(track_id, parsed["ch"]))
            return out
    if parameter_id is None:
        raise ValueError("This build lists automated plug-in parameters only while plug-in lanes are open. "
                         "Pass parameter_id, or use automation_read(target='channel_keys', channel=...).")
    b = resolve(session, parsed, parameter_id)
    out = R.automation_read(session.real, session.only, "channel_lane",
                            channel=f"{b.project_id}.{b.track}", parameter_key=f"native_{b.key}",
                            binding=b, observe_only=not b.scoped)
    # A replacement while a legacy lane was read must not be labeled as the original instance.
    if not b.scoped:
        b.recheck(session)
        if features(session.only).get("parameter_route_confirmed") is False:
            out["plugin_owner_confirmed"] = False
    if out.get("plugin_owner_confirmed") is False:
        out["requested_parameter_id"] = parameter_id
        out["lane_identity"] = "unattributed_native_key"
        out["lane_identity_note"] = ("These values were read by track and native key only. "
                                     "The bridge could not verify which plug-in owns this lane.")
    else:
        out["parameter_id"] = parameter_id
        out["lane_identity"] = "native_instance" if b.scoped else "observed_instance"
        out.update(R.automation_ids(f"{b.project_id}.{b.track}", f"{b.project_id}.{b.native}"))
        if out.get("mixer_channel_id"):
            out.get("unavailable_on_build", {}).pop("mixer_channel_id", None)
    return out


def decode_points(reply, points):
    """Use the bridge's verified codec. Never infer a range from raw VST values."""
    codec = reply.get("value_codec")
    if not isinstance(codec, dict):
        return {}
    meta = {k: v for k, v in codec.items() if k != "values"}
    result = {"value_codec": meta}
    values = codec.get("values")
    if codec.get("served") is not True or not isinstance(values, list) or not isinstance(points, list):
        return result
    unit = codec.get("unit")
    if len(values) != len(points) or not all(R._num(v) for v in values):
        result["value_codec"] = {**meta, "served": False, "why": "returned values do not match the point list"}
        return result
    if unit == "SDK_normalized":
        if reply.get("parameter_key") and not reply["parameter_key"].startswith("native_"):
            result["value_codec"] = {**meta, "served": False, "why": "SDK values on a non-plugin lane"}
            return result
        if not all(0 <= v <= 1 for v in values):
            result["value_codec"] = {**meta, "served": False, "why": "invalid SDK normalized range"}
            return result
        for point, value in zip(points, values):
            point["normalized"] = value
        result.update(value_unit=unit, stored_value_unit=reply.get("value_unit"))
    elif unit == "linear_gain":
        key = reply.get("parameter_key")
        if (not isinstance(key, str) or not (key == "volume" or key.startswith("send") and key.endswith("_level"))
                or reply.get("value_normalisation_unavailable_why") or any(v < 0 for v in values)):
            result["value_codec"] = {**meta, "served": False, "why": "gain unit, value or lane not confirmed"}
            return result
        for point, value in zip(points, values):
            point["linear_gain"] = value
        result["value_codec"]["values"] = values  # retain the original parallel array
        result.update(value_unit=unit, stored_value_unit=reply.get("value_unit"))
    else:
        result["value_codec"]["values"] = values
    return result
