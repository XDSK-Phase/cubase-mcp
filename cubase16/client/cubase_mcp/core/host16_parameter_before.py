"""A Cubase 16 PP2 value witness lives only within one routed parameter edit.

Keep an already-qualified current sample, never a format request, target, inferred value,
parameter index, display text or name. The native side compares the full VST3 binary64 value
before the setter. A bare normalized edit without an existing sample stays a direct write.
"""
from __future__ import annotations

import struct

from .mailbox import BridgeError
from .host16_values import _normal


def enabled(s):
    if s.turn.tool != "plugin_parameters_set" or not s.turn.plugin_id:
        return False
    chain = (getattr(s.only, "status", None) or {}).get("read_chain") or {}
    return (chain.get("plugin_features") or {}).get("expected_before_f64") is True


def _key(s, pid):
    return s.project.id, s.turn.plugin_id, pid


def remember(s, d, *, page=False):
    """After the normal values/page owner check. Keep the first source that an edit may depend on."""
    if not enabled(s) or d.get("ok") is not True:
        return
    refs = d.get("references") or {}
    owned = "controller_owned_by_this_request" if page else "acquired"
    p = s.project
    if (d.get("operation") != ("inspect_plugin_parameters" if page else "inspect_plugin_parameter_values")
            or d.get("active_root") != p.root or d.get("pid") != p.pid or d.get("thread") != p.thread
            or d.get("same_instance_verified") is not True or d.get("read_only") is not True
            or d.get("plugin_fault") is not None or d.get("error") is not None
            or type(d.get("id")) is not int or d["id"] <= 0 or d.get("host_calls_this_request") != 0
            or d.get("writes_performed") is not False or d.get("project_saved") is not False
            or not isinstance(refs, dict) or refs.get(owned) is not True or refs.get("released") is not True
            or not page and (d.get("value_source") != "IEditController" or d.get("probed") is not False
                             or d.get("write_attempted") is not False or d.get("setter_called") is not False
                             or d.get("project_touched") is not False)):
        raise BridgeError("Cannot use an incomplete Cubase 16 controller read for a parameter edit.",
                          request_id=d.get("id"), outcome="not_submitted")
    # The common adapter can inspect values before and after an edit. A later read must not
    # silently replace what a relative/display plan was computed from. Receipts advance only
    # the successfully edited parameter. Other knobs may have moved in the meantime.
    rows = (d.get("controller") or {}).get("parameters") if page else d.get("parameters")
    if not isinstance(rows, list):
        raise BridgeError("Missing parameter rows for an edit.", outcome="not_submitted")
    pending = s.turn.parameter_before
    for row in rows:
        if not isinstance(row, dict) or not page and row.get("known") is not True:
            continue
        pid = row.get("id")
        if type(pid) is int and 0 <= pid <= 0xffffffff and _normal(row.get("normalized")):
            pending.setdefault(_key(s, pid), (d["id"], float(row["normalized"])))


def source(s, pid):
    return s.turn.parameter_before.get(_key(s, pid)) if enabled(s) else None


def suffix(witness):
    return "" if witness is None else ":expected_before_f64=" + struct.pack(">d", witness[1]).hex()


def confirmed(s, pid, witness, d):
    """Only after normal owner, setter, feedback and reference verification."""
    if witness is not None:
        observed = witness[1]
        if (d.get("expected_before_checked") is not True or d.get("expected_before_matched") is not True
                or not _normal(d.get("expected_before_normalized"))
                or d.get("expected_before_normalized") != observed or d["before_normalized"] != observed):
            raise BridgeError("Cubase 16 did not confirm the value seen before this parameter edit.",
                              request_id=d.get("id"), outcome="unknown")
    if not enabled(s):
        return
    key = _key(s, pid)
    # An explicit second edit in the same call should check this fresh controller result,
    # not the older value and not the requested target (rounding and linked parameters exist).
    if type(d.get("id")) is int and _normal(d.get("after_controller")):
        s.turn.parameter_before[key] = (d["id"], float(d["after_controller"]))
    else:
        s.turn.parameter_before.pop(key, None)


_REASONS = ("plugin_parameter_changed_since_read",)


def check_refusal(s, pid, witness, d, native, slot):
    """Only accept the new pre-setter observations for the addressed instance and parameter."""
    reason = d.get("error")
    if reason not in _REASONS:
        return
    refs = d.get("references")
    p = s.project
    kind, index = ("instrument", 0) if slot == "instrument" else ("insert", slot)
    if str(slot).startswith("modulator"):
        kind, index = "modulator", int(slot[9:])
    node, ctl = d.get("node_identity_token"), d.get("controller_identity_token")
    if (not node or not ctl or s.turn.plugin_id != f"{p.id}.{native}.{kind}.{index}.{node}.{ctl}"
            or d.get("pid") != p.pid or d.get("thread") != p.thread
            or d.get("operation") != "set_plugin_parameter" or d.get("plugin_kind") != kind
            or type(d.get("id")) is not int or d["id"] <= 0 or d.get("plugin_fault") is not None
            or type(d.get("channel_serial")) is not int or d["channel_serial"] != int(native.rpartition("-")[2])
            or ("slot_index" not in d or d["slot_index"] is not None if kind == "instrument" else
                type(d.get("slot_index")) is not int or d["slot_index"] != index)
            or type(d.get("param_id")) is not int or d["param_id"] != pid
            or d.get("ok") is not False or d.get("outcome") != "not_submitted"
            or d.get("result_unknown") is not False or d.get("write_attempted") is not False
            or d.get("setter_called") is not False or d.get("host_notification_attempted") is not False
            or d.get("automatic_retry_allowed") is not False or d.get("project_touched") is not False
            or d.get("submitted") or d.get("mutation_submitted") or d.get("writes_performed")
            or type(d.get("host_calls_this_request")) is not int or d["host_calls_this_request"] != 0
            or not isinstance(refs, dict) or refs.get("controller_released") is not True):
        raise BridgeError("Conflicting plug-in pre-write refusal or parameter identity.")
    if (not witness or d.get("expected_before_checked") is not True
            or d.get("expected_before_matched") is not False
            or not _normal(d.get("expected_before_normalized")) or witness[1] != d["expected_before_normalized"]
            or not _normal(d.get("before_normalized")) or witness[1] == d["before_normalized"]):
        raise BridgeError("Conflicting prior and observed controller values.")


def explain(out, receipt):
    """Do not turn an unsubmitted row into an overall rollback or a retryable write."""
    cause = receipt.get("error")
    if cause not in _REASONS:
        return
    # Only after check_refusal and no uncertain write in this turn.
    pid = receipt["param_id"]
    detail = {"parameter_id": pid, "reason": cause, "outcome": "not_submitted",
              "automatic_retry_allowed": False, "request_id": str(receipt.get("id")),
              "expected_normalized": receipt.get("expected_before_normalized"),
              "observed_normalized": receipt.get("before_normalized"),
              "note": "The current controller value changed. Do not replay the edit or restore another value."}
    for row in out.get("parameters") or ():
        if isinstance(row, dict) and row.get("parameter_id") == pid and row.get("status") == "refused":
            row.update(written=False, confirmed=False, retryable=False)
    out["parameter_refusal"] = detail
    out["retryable"] = False
    out["automatic_retry_allowed"] = False
