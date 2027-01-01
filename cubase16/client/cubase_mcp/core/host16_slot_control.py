"""Cubase 16 scoped slot switches. The class, node, controller and slot are distinct."""
from __future__ import annotations

import re

from .mailbox import BridgeError
from . import host16_contract as C, host16_outcomes as O

_INSPECT = "inspect_insert_slot_controls"
_FIELDS = ("plugin_instance", "plugin_class_id", "external_hardware", "controller_identity_token",
           "slot_identity_token", "instrument_class_qualified")
_TOKEN = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_CID = re.compile(r"[0-9A-F]{32}")


def available(only):
    chain = (getattr(only, "status", None) or {}).get("read_chain") or {}
    mixer = chain.get("mixer_write") or {}
    return isinstance(mixer, dict) and mixer.get("compiled") is True and mixer.get("slot_identity_v1") is True


def mod_power461(only):
    chain=(getattr(only,"status",None) or {}).get("read_chain") or {}
    return available(only) and chain["mixer_write"].get("modulator_power_switch_v1") is True


def _matches(r, op, project, native, section, index):
    return (r.get("operation") == op and r.get("scope_identity_v1") is True
            and r.get("pid", project.pid) == project.pid and r.get("thread", project.thread) == project.thread
            and r.get("active_root") == project.root and r.get("track_id") == native
            and r.get("section") == section and type(r.get("slot")) is int and r["slot"] == index
            and r.get("class_is_instance") is False)


def _token(a):
    return isinstance(a, str) and _TOKEN.fullmatch(a) is not None


def _identity(r, section):
    if not (_token(r.get("plugin_instance")) and _token(r.get("slot_identity_token"))):
        return False
    cid = r.get("plugin_class_id")
    if r.get("external_hardware") is True:
        return section == "Inserts" and cid is None and r.get("controller_identity_token") is None
    return (r.get("external_hardware") is False and isinstance(cid, str) and bool(_CID.fullmatch(cid))
            and cid != "0" * 32 and _token(r.get("controller_identity_token")))


def _power(on):
    # On does not prove plug-in activation, a particular program or sound.
    return {"slot_power_on": on, "host_on": on, "activation_verified": False,
            "processing_active": False if on is False else None}


def _refuse(reason, reply):
    raise BridgeError(reason, request_id=reply.get("id"), outcome="not_submitted")


def run(s, action, channel, index, *, section, power=None, bypassed=None, checkpoint=None,
        target_slot_index=None, preset_path=None):
    """The real native calls go through Session16's usual ladder and takeover guards."""
    from .host16_mixer import Mixer, _source_report
    if not available(s.only):
        raise BridgeError("The scoped slot-control reader is unavailable.", outcome="not_submitted")
    if (type(index) is not int or not 0 <= index <= 63 or section not in ("Inserts", "Instrument", "Strips", "Modulators") or section == "Strips" and index > 5
            or section=="Modulators" and (index>15 or action!="set_power" or not mod_power461(s.only))
            or section == "Instrument" and index != 0):
        raise ValueError("Use an Insert index or instrument slot_index=0.")
    if (action not in ("inspect_power", "inspect_controls", "set_power", "set_bypass")
            or section == "Instrument" and action not in ("inspect_power", "set_power")):
        raise ValueError("Instrument slots have a power switch. Bypass requires an Insert.")
    if target_slot_index is not None or preset_path is not None:
        raise ValueError("Target slot and preset fields do not apply to switch operations.")
    if (bypassed is not None and action != "set_bypass") or (power is not None and action != "set_power"):
        raise ValueError("Supply only the switch named by action.")
    write = action.startswith("set_")
    key, what, desired = ("bypassed", "bypass", bypassed) if action == "set_bypass" else ("power", "power", power)
    if write and type(desired) is not bool:
        raise ValueError(f"{action} requires a boolean {key}.")
    p = s.project
    mixer = Mixer(s)
    ch, source = mixer.resolve_edit(channel, slot_control=True)
    native = mixer.native(ch)
    scope = f"expected_pid={p.pid}:expected_root={p.root}:track_id={native}"
    if section == "Instrument":
        scope += ":section=Instrument"
    elif section == "Strips":
        scope += ":section=Strips"
    elif section=="Modulators":
        scope += ":section=Modulators"
    scope += f":slot={index}"
    first = mixer._control(f"{_INSPECT}:{scope}", ch, source)
    if not isinstance(first, dict):
        _refuse("No slot reply.", {})
    if (first.get("ok") is not True or not _matches(first, _INSPECT, p, native, section, index)
            or first.get("read_only") is not True or first.get("host_calls_this_request") != 0
            or any(first.get(k) is not None and type(first[k]) is not bool for k in ("bypassed", "power"))):
        _refuse(first.get("error") or "Slot scope or switch readback changed.", first)
    if section=="Modulators" and (first.get("external_hardware") is not False or first.get("bypassed") is not None):
        _refuse("Expected the modulator's own On switch.",first)
    identified = first.get("slot_identity_verified") is True and _identity(first, section)
    identity = {k: first.get(k) for k in _FIELDS}
    current = {**identity, **{k: first.get(k) for k in ("plugin_name", "power", "bypassed", "power_why",
                                                       "bypass_why", "plugin_class_id_why")},
               "slot_identity_verified": identified, **_power(first.get("power"))}
    if section == "Modulators":
        # "On" is a slot switch. It reports no processing state, even when off.
        current["processing_active"] = None
    base = {"channel_id": ch, "section": section, "slot_index": index, "action": action,
            "before_slot_power_on": first.get("power"), "read_request_id": str(first.get("id"))}
    if source:
        base.update(_source_report(p.id, source))
    if not write:
        mixer._legacy_join(ch, source)
        if identified and section in ("Instrument", "Inserts") and first.get("external_hardware") is False:
            from .host16_plugin_reports import fill_names
            fill_names((current,), "instrument" if section == "Instrument" else "effect", "plugin_name")
        return {**base, **current, "status": "read"}
    before = first.get(key)
    if not identified or type(before) is not bool:
        _refuse(first.get(what + "_why") or first.get("plugin_class_id_why")
                or "The slot binding or current switch value is unverified.", first)
    if action == "set_bypass":
        from .host16_export import _print_control
        expected = _print_control.get()
        if expected and expected[:3] == (ch, section, index) and expected[3] != identity:
            _refuse("The printed slot was replaced or moved. No bypass sent.", first)
    result = {**base, **identity, key: desired, "before": current}
    if before is desired:
        mixer._legacy_join(ch, source)
        return {**result, "after": current, "status": "no_change", "submitted": False,
                "effect_verified": True, "setter_calls": 0, **_power(current["power"]), **({"processing_active":None} if section=="Modulators" else {})}
    if section == "Instrument" and first.get("instrument_class_qualified") is not True:
        _refuse("instrument_slot_observation_pending_for_channel_class", first)
    op = "set_insert_slot_" + what
    hardware = first["external_hardware"]
    cid = "0" * 32 if hardware else first["plugin_class_id"]
    wire = (f"{op}:{scope}:expected_cid={cid}:expected_instance={first['plugin_instance']}"
            f":expected_{what}={int(before)}:{what}={int(desired)}")
    if not hardware:
        wire += ":expected_controller=" + first["controller_identity_token"]
    wire += ":expected_slot_token=" + first["slot_identity_token"]
    r = mixer._control(wire, ch, source, writes=True, checkpoint=checkpoint)
    if not isinstance(r, dict):
        r = {}
    exact = (_matches(r, op, p, native, section, index) and _identity(r, section)
             and all(r.get(k) == v for k, v in identity.items())
             and r.get("same_instance_verified") is True and r.get("expected_slot_compared") is True
             and r.get("expected_controller_compared") is (not hardware)
             and r.get("class_id_compared") is (not hardware))
    matched = (exact and not O.uncertain(r) and r.get("ok") is True and r.get("effect_verified") is True
               and r.get("after") is desired and r.get("result_unknown") is False
               and r.get("before") is before and r.get("requested") is desired
               and r.get("mutation_submitted") is True and r.get("journal_complete") is True
               and type(r.get("setter_calls")) is int and r["setter_calls"] == 1)
    result.update(request_id=str(r["id"]) if r.get("id") is not None else None,
                  submitted=r.get("mutation_submitted"), setter_calls=r.get("setter_calls"),
                  same_instance_verified=exact, effect_verified=matched,
                  after={**identity, key:r["after"]} if exact and type(r.get("after")) is bool else None)
    if key == "power":
        result.update(_power(r.get("after") if exact else None))
        if section=="Modulators": result["processing_active"]=None
    if matched:
        result.update(status="applied", result_unknown=False, undo_kind=r.get("undo_kind"),
                      mixconsole_history_verified=r.get("mixconsole_history_verified") is True,
                      project_history=r.get("project_history"), compensation=r.get("compensation"))
        return result
    from .prewrite_refusals import gesture_conflict
    if r.get("receipt_pending") is True:
        result["receipt_pending"] = True
    not_sent = (not C.executed(r) and not O.uncertain(r) and not gesture_conflict(r)
                and r.get("mutation_submitted") is False and r.get("setter_calls") == 0
                and r.get("result_unknown") is not True and r.get("ok") is False)
    result.update(status="incomplete", error=r.get("error") or "slot_switch_or_scope_not_confirmed",
                  result_unknown=not not_sent, retry_allowed=False, automatic_retry_allowed=False,
                  do_not_replay=not not_sent)
    from .prewrite_refusals import gesture_next
    if not_sent and (todo := gesture_next(r)):
        result.update(error=f"{r['error']}. {todo}", outcome="not_submitted", setter_not_called=True)
    if not not_sent and result["submitted"] is False:
        result["submitted"] = None
    if not not_sent:
        turn = getattr(s, "turn", None)
        if hasattr(turn, "hold"):
            turn.hold(op, {**r, "ok": False, "result_unknown": True})
    return result

