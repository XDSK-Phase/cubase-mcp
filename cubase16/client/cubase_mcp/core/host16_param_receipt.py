"""Check one Cubase 16 PP2 exchange. No additional request, repair, replay or synthetic Undo."""
from __future__ import annotations

import math
import struct

from . import host16_values as values
from .mailbox import BridgeError


def _effective(bits, steps):
    # The wire is a float32, and the controller publishes its step count. Match
    # host16_plugin_param_core.hpp::fromWire, including an exactly encoded tie.
    wire, = struct.unpack(">f", bytes.fromhex(bits))
    if not values._normal(wire) or type(steps) is not int or not 0 <= steps <= 0x7fffffff:
        raise BridgeError("Missing or invalid VST3 step count or parameter target.")
    if steps == 0:
        return wire
    scaled = wire * steps
    low = math.floor(scaled)
    if low >= steps:
        return 1.
    tie = steps <= 8388608 and struct.pack(">f", (low+.5)/steps) == bytes.fromhex(bits)
    return (low + int(tie or scaled-low >= .5)) / steps


def _zero(value):
    return type(value) is int and value == 0


def same_setting(a, b, steps):
    """Validated controller values. A stepped parameter has no epsilon across a boundary."""
    if steps:
        return math.floor(a*steps+.5) == math.floor(b*steps+.5)
    return abs(a-b) <= 1e-6


def remember_label(turn, pid, reply):
    """Called only for a checked, changed gesture. Do not bind a label to repeated writes."""
    labels = vars(turn).setdefault("_parameter_label_steps", {})
    key = (turn.plugin_id, pid)
    labels[key] = None if key in labels else (reply["id"], reply["step_count"], reply["after_controller"])


def check(session, r, native, slot, parameter_id, bits):
    """Separate the requested float, its legal step, the notified value and the actual observation."""
    p = session.project
    inst = slot == "instrument"
    kind = "instrument" if inst else "insert"
    if str(slot).startswith("modulator"):
        kind, slot = "modulator", int(slot[9:])
    scoped = (values.enabled(session.only) or "same_instance_verified" in r or "active_root" in r
              or "journal_committed" in r)
    if (type(r.get("param_id")) is not int or r["param_id"] != parameter_id
            or r.get("operation") != "set_plugin_parameter" or r.get("route") != "component_handler"
            or r.get("pid") != p.pid or r.get("thread") != p.thread
            or type(r.get("channel_serial")) is not int or r["channel_serial"] != int(native.rpartition("-")[2])
            or r.get("plugin_kind") != kind
            or (r.get("slot_index") is not None if inst else
                type(r.get("slot_index")) is not int or r["slot_index"] != slot)
            or scoped and (r.get("same_instance_verified") is not True or r.get("active_root") != p.root)):
        raise BridgeError("The current parameter, channel or instance scope was not confirmed.")
    if (r.get("error") is not None or r.get("plugin_fault") is not None
            or r.get("controller_sync_verified") is not True or r.get("processor_state_verified") is not False
            or r.get("plugin_parameter_level") != 2 or r.get("restored") or r.get("latched")
            or type(r.get("write_attempted")) is not bool or type(r.get("changed")) is not bool):
        raise BridgeError("The plug-in did not confirm a complete controller read.")
    target = _effective(bits, r.get("step_count"))
    before = r.get("before_normalized")
    accepted = r.get("accepted_controller_normalized")
    after = r.get("after_controller")
    if (not all(map(values._normal, (before, accepted, after, r.get("target_normalized"))))
            or r["target_normalized"] != target or r["changed"] != (after != before)):
        raise BridgeError("Missing or contradictory controller values for the requested parameter.")
    if not r["write_attempted"]:
        if (r.get("host_notification_attempted") is not False or not _zero(r.get("host_calls_this_request"))
                or r.get("project_touched") is not False or r.get("verification_scope") != "controller_readback_only"
                or r.get("setter_called") or r.get("submitted") or r.get("mutation_submitted")
                or before != accepted or after != before or abs(before-target) >= 1e-7):
            raise BridgeError("Unconfirmed unchanged plug-in parameter.")
        return
    actions = r.get("handler_results")
    refs = r.get("references")
    if (r.get("host_notification_attempted") is not True or r.get("host_calls_this_request") != 3
            or r.get("project_touched") is not True
            or r.get("verification_scope") != "controller_readback_and_api_sequence"
            or not _zero(r.get("controller_set_result")) or not isinstance(actions, dict)
            or not all(_zero(actions.get(name)) for name in ("begin", "perform", "end"))
            or not isinstance(refs, dict) or refs.get("controller_released") is not True
            or scoped and (r.get("journal_committed") is not True or r.get("edit_closed") is not True
                           or r.get("result_unknown") is not False or r.get("automatic_retry_allowed") is not False)):
        raise BridgeError("The native handler sequence, release or commit is incomplete.")
    steps = r["step_count"]
    if not same_setting(accepted, target, steps) or not same_setting(after, target, steps) or abs(after-target) > 1e-6:
        raise BridgeError("The value notified to the host and final controller value do not verify the same target.")


def observe(turn, packet):
    """Keep a later SDK sample only when the same command already obtained it. No polling or compensation."""
    rid = packet.get("id")
    refs = packet.get("references")
    if (type(rid) is not int or packet.get("value_source") != "IEditController"
            or packet.get("plugin_fault") is not None or packet.get("error") is not None
            or packet.get("setter_called") is not False or packet.get("writes_performed") is not False
            or packet.get("project_touched") is not False or packet.get("project_saved") is not False
            or not _zero(packet.get("host_calls_this_request")) or packet.get("write_attempted") is not False
            or not isinstance(refs, dict) or refs.get("released") is not True or refs.get("acquired") is not True):
        return
    for p in packet["parameters"]:
        pid = p["id"]
        sample = turn.parameter_latest.get(pid)
        if p.get("known") is not True or sample and sample["request_id"] >= rid:
            continue
        row = {"request_id": rid, "normalized": p["normalized"], "step_count": p.get("step_count")}
        if p.get("display_result") == 0 and isinstance(p.get("display"), str) and p["display"].strip():
            row["display"] = p["display"]
            row["units"] = p.get("units")
        turn.parameter_latest[pid] = row


def annotate(out, receipts, uncertain, latest=None):
    """Retain the common display/intent result. Fill verified no-op observations without overwriting later reads."""
    rows = out.get("parameters")
    if not isinstance(rows, list):
        return
    by_id = {}
    for r in receipts:
        key = r.get("param_id")
        if type(key) is int:
            # A restore or another write to the same parameter precludes a one-to-one interpretation.
            by_id[key] = r if key not in by_id else None
    unchanged = set(out.get("unchanged_parameter_ids") or ())
    for row in rows:
        if not isinstance(row, dict) or type(row.get("parameter_id")) is not int:
            continue
        pid = row["parameter_id"]
        r = by_id.get(pid)
        if (not r or r.get("ok") is not True
                or (row.get("confirmed") is not True and r.get("controller_sync_verified") is not True)
                or uncertain and r.get("id") == uncertain[1].get("id")):
            continue
        sample = (latest or {}).get(pid)
        if sample and type(r.get("id")) is int and sample["request_id"] > r["id"]:
            actual = sample["normalized"]
            after = r["after_controller"]
            steps = r["step_count"]
            if sample["step_count"] != steps:
                compare = "parameter_metadata_changed"
            elif same_setting(actual, after, steps):
                compare = "same_step" if steps else "same_value"
            else:
                compare = "value_changed"
            row["post_write_read"] = {**sample, "request_id": str(sample["request_id"]),
                                      "compared_to_controller": compare}
            if compare in ("value_changed", "parameter_metadata_changed"):
                # Preserve what was verified during the gesture. A later move may be intentional or linked.
                out.setdefault("different_after_write_ids", []).append(pid)
                out["post_write_note"] = ("A later read differs from the controller value captured "
                                          "during the gesture. See post_write_read for the later value. "
                                          "Cause unknown. Do not replay automatically.")
        # A display or delta read may be unconfirmed precisely because the knob moved.
        # Keep its failure and actual later sample, without reclassifying or retrying it.
        if row.get("confirmed") is not True:
            continue
        if row.get("normalized") is None and pid in unchanged:
            row["normalized"] = r["after_controller"]
        row.setdefault("changed", r["changed"])
        row["write_attempted"] = r["write_attempted"]
        if r["write_attempted"] and not r["changed"]:
            row["gesture_result"] = "accepted_at_existing_value"
        row.setdefault("effective_target_normalized", r["target_normalized"])
        row.setdefault("verification_scope", r["verification_scope"])
        # Keep a display/delta plan's own tolerance and status.
        if row.get("status") == "exact" and values._normal(row.get("requested_normalized")):
            if values._normal(row.get("normalized")) and abs(row["requested_normalized"]-row["normalized"]) > 1e-6:
                row["status"] = "nearest"
            elif pid in unchanged:
                row["status"] = "unchanged"
