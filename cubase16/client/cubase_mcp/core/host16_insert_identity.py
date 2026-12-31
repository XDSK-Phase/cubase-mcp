"""Read an Insert's existing PP1 identity independently of mode-2 switch/preset binding.
No Strip probe, preset call, setter, or inferred identity from a class, display name or position.
"""
from __future__ import annotations

import math
import re
from types import SimpleNamespace


CONTROLS = "inspect_insert_slot_controls"
UNSERVED = "insert_slot_in_strip_mode_not_served_on_16(bind 0x1636830 binds both proxies to slot+0x620)"
PRESET_DENIED = "channel_strip_preset_binding_unverified_on_16"
VALUES = "inspect_plugin_parameter_values"
_SLOT = re.compile(r"([1-9a-f][0-9a-f]{0,15}-[1-9][0-9]{0,9}):slot=([0-9]|1[0-5])")
_HEX = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_MIX_NAMES = ("mixer_write_off", "mixer_value_writes", "mixer_value_writes_and_mixconsole_history")


def _uint(value, high=0xffffffff, low=0):
    return type(value) is int and low <= value <= high


def _token(value):
    return type(value) is str and bool(_HEX.fullmatch(value))


def _matches(data, *, exact=False, **fields):
    return (type(data) is dict and (not exact or data.keys() == fields.keys())
            and all(k in data and type(data[k]) is type(v) and data[k] == v
                    for k, v in fields.items()))


def _address(p, channel, index):
    if not (type(channel) is str and _uint(index, 15) and _uint(p.pid, low=1)
            and _uint(p.thread, low=1) and _token(p.root)
            and p.wire == f"expected_pid={p.pid}:expected_root={p.root}"):
        return False
    match = _SLOT.fullmatch(f"{channel}:slot={index}")
    return match is not None and int(channel.rpartition("-")[2]) <= 0xffffffff


UNPROFILED = "mixer_field_channel_class_not_profiled_for_writes"
NO_CONTAINER = "no_inserts_container_on_channel_role"
_LAYOUT = ("insert_folder_does_not_hold_16_slots", "insert_folder_message_handler_differs",
           "insert_move_slot_owner_or_ordinal_unverified", "missing_live_insert_slot")
_STALE = ("invalid_or_stale_scoped_insert_move_request", "mixer_field_session_changed",
          "mixer_field_active_project_changed", "slot_or_project_changed_during_read",
          "insert_move_mixer_owner_changed_during_readback", "read_chain_guarded_read_fault")


def _inventory_refused(p, r):
    """host16_mixer_write::mrefuse, only for an exact read with no side effects."""
    if type(r) is not dict:
        return False
    level, wid, rid = r.get("mixer_write_level"), r.get("write_level"), r.get("id")
    extra = {}
    if "live_observation_that_resolves_it" in r:
        hint = r["live_observation_that_resolves_it"]
        if not isinstance(hint, str):
            return False
        extra["live_observation_that_resolves_it"] = hint
    return bool(_uint(level, len(_MIX_NAMES)-1) and _uint(wid) and _uint(rid, 2**63-1, 1)
                and _matches(r, exact=True, id=rid, pid=p.pid, thread=p.thread, protocol=1, ok=False,
                             mutation_submitted=False, setter_calls=0, effect_verified=False, result_unknown=False,
                             error=r.get("error"), executed=False, host_calls_this_request=0,
                             mixer_write_level=level, mixer_write_level_name=_MIX_NAMES[level],
                             write_level=wid, project_touched=False, host_verified_on_build=False, **extra))


def inventory_class_refusal(p, command, r):
    """Only the read-only inventory can keep a per-channel VCA/VU refusal as data."""
    if type(r) is not dict or r.get("error") != UNPROFILED:
        return False
    head = f"{CONTROLS}:{p.wire}:track_id="
    match = command.startswith(head) and _SLOT.fullmatch(command[len(head):])
    return bool(match and _address(p, match[1], int(match[2])) and _inventory_refused(p, r))


def _inventory_error(r):
    from .mailbox import BridgeError
    raise BridgeError("Cubase 16 could not confirm the active Insert inventory: "
                      + str(r.get("error") or "inconsistent rack reply"),
                      request_id=r.get("id"), outcome="not_submitted")


def inventory_frame(s, native):
    """One native double walk of this rack, if the serving bridge declares it."""
    from .host16_insert_move import FRAME
    from ..adapters.plugin_ops import _checked_frame
    if FRAME not in (getattr(s.only, "enabled", ()) or ()):
        return None, None, {}
    p = s.project
    r = s.native(f"{FRAME}:{p.wire}:track_id={native}")
    if type(r) is not dict:
        _inventory_error({})
    why = r.get("error")
    if why:
        if not _inventory_refused(p, r):
            _inventory_error(r)
        if why in _LAYOUT:
            # A smaller/older layout may still have ordinary, readable controls.
            return None, None, {"rack_fallback_reason": why}
        if why in (NO_CONTAINER, "insert_slot_beyond_live_slot_count", "ambiguous_inserts_container",
                   "insert_slot_child_is_not_the_bound_effect"):
            absent = why in (NO_CONTAINER, "insert_slot_beyond_live_slot_count")
            return [], None, dict(rack_status="no_slots" if absent else "unknown",
                                  rack_reason=why, rack_request_id=str(r["id"]))
        _inventory_error(r)
    if (not _matches(r, ok=True, pid=p.pid, thread=p.thread, operation=FRAME, active_root=p.root,
                     track_id=native, read_only=True, submitted=False, host_calls_this_request=0,
                     project_touched=False) or r.get("result_unknown") or r.get("host_fault")
            or r.get("executed") or r.get("mutation_submitted") or not _uint(r.get("id"), 2**63-1, 1)):
        _inventory_error(r)
    try:
        frame = _checked_frame(r.get("instances"))
    except ValueError:
        _inventory_error(r)
    cids = r.get("class_ids")
    if cids is not None and (type(cids) is not list or len(cids) != len(frame)
            or any(cid is not None and (not isinstance(cid, str) or not re.fullmatch("[0-9a-fA-F]{32}", cid)
                                        or tok == "0") for cid, tok in zip(cids, frame))):
        _inventory_error(r)
    return frame, cids, {"rack_status": "observed", "rack_request_id": str(r["id"])}


def inventory_id(p, ch, native, index, reply):
    """The scoped switch read compares the same Insert node and controller as PP1, twice.
    This is an address only. No parameter or processor activity has been observed.
    """
    from .host16_slot_control import _matches as bound, _identity
    if (not _address(p, native, index) or ch != f"{p.id}.{native}"
            or not _matches(reply, ok=True, protocol=1, pid=p.pid, thread=p.thread, read_only=True,
                            host_calls_this_request=0, slot_identity_verified=True, external_hardware=False)
            or not _uint(reply.get("id"), 2**63-1, 1)
            or not bound(reply, CONTROLS, p, native, "Inserts", index)
            or not _identity(reply, "Inserts")
            or any(reply.get(k) for k in ("plugin_class_id_why", "error", "host_fault", "result_unknown",
                                           "submitted", "mutation_submitted", "project_touched"))):
        return None
    return f"{ch}.insert.{index}.{reply['plugin_instance']}.{reply['controller_identity_token']}"


def inventory_issue(s, native, index, r, frame, cids):
    """Do not turn a declined class into an empty rack or a moved instance into a different plug-in."""
    p = s.project
    why = r.get("error")
    if why in _STALE or r.get("pid", p.pid) != p.pid or r.get("thread", p.thread) != p.thread:
        _inventory_error(r)
    if why == UNPROFILED:
        if not inventory_class_refusal(p, f"{CONTROLS}:{p.wire}:track_id={native}:slot={index}", r):
            _inventory_error(r)
        return why
    if why in (NO_CONTAINER, "ambiguous_inserts_container"):
        if not _inventory_refused(p, r):
            _inventory_error(r)
        if frame is None and index == 0:
            return why
        return "rack_changed_during_inventory"
    if frame is not None:
        if why in ("insert_slot_empty", "insert_slot_beyond_live_slot_count"):
            return "rack_changed_during_inventory"
        if r.get("ok") is True:
            cid = r.get("plugin_class_id")
            if (r.get("plugin_instance") != frame[index]
                    or (cids and cids[index] and cid and str(cid).upper() != cids[index].upper())
                    or r.get("active_root", p.root) != p.root or r.get("track_id", native) != native
                    or r.get("section", "Inserts") != "Inserts" or r.get("slot", index) != index):
                return "rack_changed_during_inventory"
    return None


def control_refusal(p, command, r):
    """Recognise only the existing mixer switch refusal. It remains a failed switch read."""
    if not isinstance(r, dict) or r.get("error") != UNSERVED:
        return False
    head = f"{CONTROLS}:{p.wire}:track_id="
    match = command.startswith(head) and _SLOT.fullmatch(command[len(head):])
    level, wid = r.get("mixer_write_level"), r.get("write_level")
    rid = r.get("id")
    return bool(match and _address(p, match[1], int(match[2]))
                and _uint(level, len(_MIX_NAMES)-1) and _uint(wid) and _uint(rid, 2**63-1, 1)
                and _matches(r, exact=True, id=rid, pid=p.pid, thread=p.thread, protocol=1, ok=False,
                             mutation_submitted=False, setter_calls=0, effect_verified=False, result_unknown=False,
                             error=UNSERVED, executed=False, host_calls_this_request=0,
                             mixer_write_level=level, mixer_write_level_name=_MIX_NAMES[level],
                             write_level=wid, project_touched=False, host_verified_on_build=False))


def observation(p, channel, index, row, *, after):
    """F3 discovery only. The denial has to carry an independent pair of equal slot reads."""
    if not _address(p, channel, index) or type(row) is not dict or not _uint(after, 2**63-1):
        return None
    rid = row.get("id")
    data = row.get("insert_observation")
    if (not _uint(rid, 2**63-1, after+1) or type(data) is not dict
            or not _matches(row, exact=True, id=rid, pid=p.pid, thread=p.thread, protocol=1, ok=False,
                            read_only=True, error=PRESET_DENIED, latched=False, host_calls_this_request=0,
                            writes_performed=0, project_touched=False, plugin_calls=0, insert_observation=data)):
        return None
    slot, node, ctrl = (data.get(k+"_identity_token") for k in ("slot", "node", "controller"))
    category, ix = data.get("category"), data.get("channel_index")
    if (not all(_token(t) for t in (slot, node, ctrl)) or len({slot, node, ctrl}) != 3
            or not _uint(category) or not _uint(ix)
            or not _matches(data, exact=True, version=1, section="Inserts", slot_source="single_named_inserts_folder",
                            active_root=p.root, track_id=channel, channel_index=ix, slot_index=index, mode=2,
                            category=category, two_reads_match=True, device_child_agreement=True, class_id=None,
                            slot_identity_token=slot, node_identity_token=node, controller_identity_token=ctrl,
                            strip_binding_verified=False, slot_binding_verified=False,
                            reason="mode2_insert_preset_unverified")):
        return None
    return data.copy()


def page_suffix(data, parameter_id=None):
    if parameter_id is not None and not _uint(parameter_id):
        raise ValueError("a native parameter ID must be unsigned")
    target = "all:offset=0:limit=1" if parameter_id is None else str(parameter_id)
    return f"{data['track_id']}:section=Inserts:slot={data['slot_index']}:child=0:ids={target}"


UNREADABLE = ("info_result_nonzero", "invalid_parameter_info_utf16")


def sdk_identity(p, data, r, *, after, parameter_id=None):
    """One first row (or one explicit ID in the offline evidence check). No enumeration or conversion."""
    channel, index = data["track_id"], data["slot_index"]
    epoch, _, serial = channel.partition("-")
    if (not _address(p, channel, index) or type(r) is not dict or not _uint(after, 2**63-1)
            or parameter_id is not None and not _uint(parameter_id)
            or not _uint(r.get("id"), 2**63-1, after+1) or not _uint(r.get("plugin_calls"), low=1)
            or not _uint(r.get("plugin_parameter_level"), 2, 1)
            or not _matches(r, pid=p.pid, thread=p.thread, protocol=1, ok=True, error=None, active_root=p.root,
                            read_only=True, operation=VALUES, plugin_kind="insert", section="Inserts",
                            channel_serial=int(serial), channel_epoch=epoch, slot_index=index, plugin_fault=None,
                            same_instance_verified=True, node_identity_token=data["node_identity_token"],
                            controller_identity_token=data["controller_identity_token"],
                            controller_wrapper="VstEditController", controller_is_plugin_code=True, hosting="in_process",
                            controller_source="memory_access_getter_0x2068d20_reproduced",
                            host_calls_this_request=0, setter_called=False, write_attempted=False, writes_performed=False,
                            project_touched=False, project_saved=False, probed=False, value_source="IEditController",
                            requested_rows_complete=True, formats=[], parses=[])
            or not _matches(r.get("references"), exact=True, acquired=True, released=True)
            or any(k in r and r[k] is not False and not _uint(r[k], 0)
                   for k in ("setter_calls","executed","host_writes","submitted","mutation_submitted",
                             "latched","faulted","selection_changed","result_unknown"))):
        return None
    rows = r.get("parameters")
    count = r.get("parameter_count")
    if (parameter_id is None and rows == [] and _uint(count, 2**31-1, 1) and r.get("metadata_rows_scanned") == 1
            and [(q.get("index"), q.get("skipped") in UNREADABLE) for q in r.get("skipped_rows") or () if type(q) is dict] == [(0, True)]):
        return {}   # the instance is checked above, as for any other row; only its first parameter row is unreadable
    if (not _uint(count, 2**31-1, 1) or type(rows) is not list or len(rows) != 1 or type(rows[0]) is not dict
            or not _matches(r, table_complete=parameter_id is not None or count == 1,
                            metadata_rows_scanned=1 if parameter_id is None else count)):
        return None
    q = rows[0]
    n = q.get("normalized")
    if (parameter_id is None and q.get("known") is True and q.get("data") is True and n is None and _uint(q.get("id")) and q.get("index") == 0):
        return {}   # the first parameter is a block of data: the instance is checked above all the same
    if (q.get("known") is not True or not _uint(q.get("id")) or not _uint(q.get("index"), count-1)
            or (q["index"] != 0 if parameter_id is None else q["id"] != parameter_id)
            or type(n) not in (float, int) or not 0 <= n <= 1 or not math.isfinite(n)):
        return None
    return q.copy()



def _declared(p, table, op, level, switch):
    if type(table) is not dict or table.get("pid", p.pid) != p.pid or table.get("thread", p.thread) != p.thread:
        return False
    fields = table.get("operation_levels")
    if type(fields) is not list:
        return False
    # This insert discovery only uses the unqualified binding and SDK forms.
    rows = [x for x in fields if type(x) is dict and x.get("operation") == op and x.get("form") is None]
    return (len(rows) == 1 and _matches(rows[0], level=level, switch=switch, refused=None)
            and type(rows[0].get("available_now")) is bool
            and (level != 0 or rows[0]["available_now"]))


def identify(s, channel, ch, row):
    """Single-channel inventory only. Preserve the failed controls and independent preset refusal."""
    from . import host16_plugin_reports as reports, host16_values as values
    p, index = s.project, row["slot_index"]
    if (s.turn.tool != "plugins_read_slots" or row.get("controls_error") != UNSERVED
            or not _address(p, channel, index) or ch != f"{p.id}.{channel}"
            or not _uint(row.get("controls_request_id"), 2**63-1, 1)):
        row["plugin_id_why"] = "unverified_insert_slot_scope"
        return
    if reports.flags(s.only).get("state_binding_audit") is not True or not values.enabled(s.only):
        row["plugin_id_why"] = "insert_discovery_or_pp1_not_available"
        return
    table = s.ladder.table().raw
    if (not _declared(p, table, reports.BINDING, 0, None)
            or not _declared(p, table, VALUES, 1, "set_plugin_parameter_level")):
        row["plugin_id_why"] = "insert_discovery_or_pp1_not_declared"
        return
    # The same fixed unbound, level-zero observation as reports._report. No selector or state read.
    packet = s.real.call(f"{reports.BINDING}:{p.wire}:track_id={channel}:section=Inserts:slot={index}")
    if isinstance(packet, dict) and packet.get("error") == "host_busy":
        from .host16_ladder import busy
        raise busy(packet, s.only)
    data = observation(p, channel, index, packet, after=row["controls_request_id"])
    if data is None:
        # A changed slot (including a now-successful preset binding) cannot justify a second lookup.
        row["plugin_id_why"] = "current_insert_observation_missing_or_changed"
        return
    node, ctrl = data["node_identity_token"], data["controller_identity_token"]
    row.update(preset_binding_error=PRESET_DENIED, slot_observation_request_id=packet["id"])
    plugin_id = f"{ch}.insert.{index}.{node}.{ctrl}"
    # A scoped, immutable-in-use view for just this read. Never mutate the caller's turn or cache a transient ID.
    view = SimpleNamespace(project=p, only=s.only, turn=SimpleNamespace(plugin_id=plugin_id),
                           native=s.native, ladder=s.ladder, _plugin_slot=s._plugin_slot)
    result = values.read(view, page_suffix(data))
    head = sdk_identity(p, data, result, after=packet["id"])
    if head is None:
        row["plugin_id_why"] = "controller_identity_or_release_unverified"
        return
    row.update(state="occupied", plugin_instance=node, plugin_id=plugin_id, plugin_id_source="scoped_insert_pp1",
               controller_identity_token=ctrl, slot_identity_token=data["slot_identity_token"],
               slot_identity_verified=False, preset_binding_verified=False, parameter_identity_verified=bool(head),
               parameter_count=result["parameter_count"], parameter_read_request_id=result["id"],
               section="Inserts", controller_source=result["controller_source"])
    row.pop("plugin_id_why", None)

