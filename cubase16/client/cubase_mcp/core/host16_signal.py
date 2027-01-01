"""Side-chain connections and MIDI track routing on Cubase 16, with the results of 15.

15: core/sidechain.py connect_sidechain, adapters/midi_routing_ops.py and the two facade methods. The mixer steps are the ones of
host16_mixer (one native write per change, verified by the bridge). `s` is a host16_session.Session16.
"""
from __future__ import annotations

from contextlib import contextmanager
import re
import time

from . import host16_mixer as M, host16_p4 as P4
from .lenient import clamp_level
from .mailbox import BridgeError, ModalDialogUp
from . import host16_contract as C, host16_outcomes as O
from .plugins import _sidechain_address

_REF = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
SETTLE_SECONDS = 1.0      # Cubase restarts the plug-in for its new input, sometimes after the reply


def available(only, name, args, kwargs) -> bool:
    chain = only.status.get("read_chain") or {}
    if name == "sidechain_connect":
        return (chain.get("plugin_features") or {}).get("sidechain_connect_v1") is True and M.routing_flags(only)["assign"]
    flags = chain.get("project_features") or {}      # one open half is enough: the bridge refuses the closed one by name, before any call
    return True in (flags.get("midi_track_io_set_v1"), flags.get("midi_output_routing_set_v1"))


def route(name, studio, only, args, kwargs) -> dict:
    from ..facade16 import _with_session
    call = {"sidechain_connect": _connect, "midi_routing_set": _midi}[name]
    return _with_session(studio, only, name, lambda s: call(s, studio, *args, **kwargs))


# ------------------------------------------------------------------------------------------------ side-chain
@contextmanager
def _receiver(s, plugin_id):
    """The plug-in's inputs under one bridge snapshot: (snapshot, effect, {input number: (destination id, port)})."""
    p = s.project
    native, slot, node, controller = _sidechain_address(p, plugin_id)
    op = "inspect_plugin_sidechain_endpoints"
    r = P4._checked(s, s.native(f"{op}:{p.wire}:track_id={native}:slot={slot}"), op, native)
    if r.get("insert_slot") != slot or r.get("plugin_instance") != node or r.get("controller_identity") != controller:
        raise BridgeError("The receiver changed. Read its current plugin_id.", outcome="not_submitted")
    rows, lease = r.get("endpoints"), r.get("snapshot")
    if not isinstance(rows, list) or len(rows) != r.get("sidechain_count") or not isinstance(lease, str):
        raise BridgeError(f"Cubase returned incomplete sidechain inputs ({r.get('endpoint_issue')}).", outcome="not_submitted")
    if not rows and slot >= 200:
        s.native(f"release_plugin_sidechain_snapshot:{p.wire}:snapshot={lease}")
        raise BridgeError("This modulator has no audio side-chain input. Of LFO, Shaper, Step Modulator, Macro Knob and Envelope Follower only the "
                          "Envelope Follower has one.", outcome="not_submitted")
    blocked = False
    try:
        yield lease, r["processing_effect"], {i + 1: (e["native_destination_id"], e["native_port"]) for i, e in enumerate(rows)
                                              if e["native_destination_id"]}
    except ModalDialogUp:
        blocked = True
        raise
    finally:
        # The snapshot carries numbers only. The bridge evicts the oldest.
        # Do not issue even a cleanup read through an operator's open dialog.
        if not blocked:
            try:
                s.native(f"release_plugin_sidechain_snapshot:{p.wire}:snapshot={lease}")
            except BridgeError:
                pass


def _activation(s, lease, effect):
    r = s.native(f"inspect_plugin_sidechain_activation:receiver_snapshot={lease}")
    if (r.get("ok") is not True or r.get("processing_effect") != effect or type(r.get("enabled")) is not bool
            or type(r.get("processing_enabled_flag")) is not bool):
        raise BridgeError(f"Cubase could not verify both receiver activation flags ({r.get('error')}).")
    return r["enabled"], r["processing_enabled_flag"]


class _ReceiverRouting:
    """The mixer's menu and assignment, sent with the receiver they are meant for."""

    def __init__(self, s, lease, number, native_id, remember):
        self._remember = remember
        self._s, self._lease, self._bus, self._id = s, lease, number - 1, native_id

    def __getattr__(self, name):
        return getattr(self._s, name)

    def native(self, wire, **kw):
        scope = f"receiver_snapshot={self._lease}"
        if wire.startswith(M.PREPARE + ":"):
            return self._s.native(f"prepare_plugin_sidechain_sender:{scope}:receiver_owned_load_receipt=none:sender={wire}", **kw)
        if wire.startswith(M.ASSIGN + ":"):
            try:
                r = self._s.native(f"assign_plugin_sidechain_send:{scope}:receiver_bus={self._bus}:receiver_owned_load_receipt=none"
                                   f":sender={wire}", **kw)
            except BridgeError as exc:
                if exc.outcome == "unknown":
                    self._remember({"result_unknown": True, "id": exc.request_id})
                raise
            self._remember(r)
            if O.uncertain(r):
                return {**r, "ok": False}
            if r.get("ok") is True and (r.get("sidechain_receiver_snapshot") != self._lease or r.get("sidechain_destination_id") != self._id):
                return {**r, "ok": False, "error": "The assignment did not confirm the original receiver input."}
            return r
        return self._s.native(wire, **kw)


def _controls(s, ch, number, mixer=None, routing=None):
    state = M.send_read(s, ch, number, mixer=mixer or M.Mixer(s), ch=ch, routing=routing)
    cells = state["controls"]
    if cells.get("enabled") is None:
        raise BridgeError(f"Cubase did not return the source send's switch ({state.get('control_issues')}).")
    return {k: cells.get(k) for k in ("enabled", "level_db", "level_normalized", "pre_post_display")}


def _choose_send16(s, mixer, ch, target, enabled, checkpoint):
    from .host_caps import C16
    from .sidechain import _preferred_send
    def observations():
        # The first menu carries the live count and all the controls needed for
        # this send. Even if no display names have been prepared, use native IDs.
        n, count = 1, C16.sends.value
        while n <= count:
            if checkpoint:
                checkpoint()
            state = M._routing(s, mixer, ch, "send", n)
            available = state.get("live_send_count")
            if available is not None:
                if type(available) is not int or available < n or (n != 1 and available != count):
                    raise BridgeError("The source channel's send count changed.", outcome="not_submitted")
                count = available
            dest = state.get("current")
            raw = (dest or {}).get("native_id")
            yield n, dest if type(raw) is int else None, raw, (n, raw)
            n += 1
    return _preferred_send(observations(), target, permit_empty=enabled)


def _connect(s, studio, plugin_id, source_channel=None, send_number=None, *, enabled=True, disable_send=False,
             input_number=1, level_db=None, checkpoint=None) -> dict:
    if type(enabled) is not bool or type(disable_send) is not bool:
        raise ValueError("enabled and disable_send are booleans.")
    if (enabled and disable_send) or (not enabled and level_db is not None):
        raise ValueError("Use disable_send only with enabled=false, level_db only with enabled=true.")
    if not source_channel and (enabled or disable_send or send_number is not None):
        raise ValueError("A source_channel is required to connect or address a send.")
    clamp = None
    if level_db is not None:
        level_db, clamp = clamp_level(level_db, "send_level_db")
    slot = M._slot(send_number) if send_number is not None else None
    if type(input_number) is not int or input_number < 1:
        raise ValueError("Choose a receiver input number from sidechain_read. They count from 1.")
    mixer = M.Mixer(s) if (source_channel or (isinstance(plugin_id, str) and "/" in plugin_id)) else None
    plugin_id, resolved_meta = P4.resolve_sidechain_plugin_id(s, plugin_id, mixer=mixer)
    ch, source = mixer.resolve_edit(source_channel) if source_channel else (None, None)
    send_owner = source
    if source:
        caps = ((getattr(s.only, "status", None) or {}).get("read_chain") or {}).get("mixer_write") or {}
        if caps.get("sidechain_sender_scope_v1") is not True:
            # The receiver wrapper acquired its own sender suffix after routing.
            send_owner = (source[0], "")
    owners = dict(native_owners=((ch, send_owner), None)) if send_owner else {}
    controls = dict(source=source) if source else {}
    rid = f"{ch}/send/{send_number}" if send_number is not None else None
    out = {"status": "incomplete", "plugin_id": plugin_id, "input_number": input_number, "route_id": rid,
           "verified_steps": [], "applied_steps": [], "request_ids": {}}
    if resolved_meta:
        out["plugin_id_resolved"] = resolved_meta
    stage, sent = "inspect", False      # sent: the current stage may have submitted a setter
    write_seen, gesture = set(), {}                    # what the bridge saw of Cubase Write at the send's level and switch

    def report(result):
        """The undo note, and what an active Write mode means for it. A receiver or a destination alone is no control gesture."""
        if result.get("result_unknown") or result.get("partial"):
            result["undo_note"] = ("Do not replay or undo this connection as a whole. Read the receiver and send "
                                   "before deciding on any remaining changes.")
        elif result["applied_steps"]:
            result["undo_note"] = M.UNDO_NOTE
        if gesture:
            result.update(gesture)
            if "undo_note" in result:
                result["undo"] = result.pop("undo_note")
            M._report_write_on(mixer, result, {ch}, write_seen)
            if "undo" in result:
                result["undo_note"] = result.pop("undo")
        if result.get("status") in ("connected","unchanged","disconnected") and result.get("receiver"):
            seen = result["receiver"]
            wire = result.get("send") or {}
            result["summary"] = {"source": source_channel, "channel_id": ch,
                                 "send_number": result.get("send_number"), "destination": result.get("destination"),
                                 "plugin_id": seen.get("plugin_id") or plugin_id, "input_number": input_number,
                                 "send_enabled": wire.get("enabled"), "level_db": wire.get("level_db"),
                                 "receiver_enabled": seen.get("enabled"),
                                 "processing_enabled": seen.get("processing_enabled")}
        return result

    def now():
        menu = M._routing(s, mixer, ch, "send", send_number)
        current = menu["current"]
        if current is None or type(current.get("native_id")) is not int:
            raise BridgeError("Could not read current destination of the source send.")
        return current["native_id"], {"id": current["id"], "name": current.get("name")}, menu

    def remember(reply):
        nonlocal sent
        sent = C.executed(reply) or O.uncertain(reply)
        if reply.get("id") is not None:
            out["request_ids"][stage] = str(reply["id"])

    def settle(step):
        nonlocal sent
        if step.get("request_id") not in (None, "", "None"):
            out["request_ids"][stage] = str(step["request_id"])
        M._collect_write(gesture, step, write_seen, ch, stage)
        if C.replay_forbidden(step):
            out.update(do_not_replay=True, automatic_retry_allowed=False)
        if step.get("receipt_pending") is True:
            out["receipt_pending"] = True
        status = step["status"]
        unknown = (step.get("result_unknown") is True or step.get("receipt_pending") is True or status == "unknown"
                   or step.get("outcome") in ("unknown", "result_unknown", "applied_pending"))
        if unknown or status not in ("applied", "no_change"):
            sent = sent or unknown or (status != "not_submitted" and step.get("submitted") is not False)
            if not sent and step.get("setter_not_called") is True:
                out.update(failed_setter_not_called=True, retryable=False)
            raise BridgeError(step.get("error") or f"Cubase could not confirm {stage}.",
                              outcome="unknown" if sent else "not_submitted", request_id=out["request_ids"].get(stage))
        sent = status == "applied"
        if sent:
            out["applied_steps"].append(stage)

    try:
        with _receiver(s, plugin_id) as (lease, effect, ports):
            if input_number not in ports:
                raise BridgeError(f"The selected input is unavailable on this effect. It has inputs {list(ports) or 'none'}.")
            target, port = ports[input_number]
            automatic = send_number is None and (enabled or disable_send)
            if automatic:
                stage = "choose_send"
                picked, rows = _choose_send16(s, mixer, ch, target, enabled, checkpoint)
                if picked is None:
                    if enabled or any(not row["destination"] for row in rows):
                        out.update(send_destinations=rows, failed_step=stage, failed_outcome="not_submitted",
                                   error="No reusable or confirmed empty send. Specify send_number to replace a destination."
                                   if enabled else "Could not confirm a send to this receiver.")
                        return out
                    out["source_send_found"] = False
                else:
                    send_number, observed = picked
                    slot = M._slot(send_number)
                    out.update(route_id=f"{ch}/send/{send_number}", automatic_send=True)
            if send_number is not None:
                before, out["original_destination"], initial_menu = now()
                if automatic and before != observed:
                    raise BridgeError("The source send changed while locating the receiver. Nothing changed.")
                if disable_send and before != target:
                    raise BridgeError("The specified send is not connected to that input. Nothing changed.")
                out.update(send_number=send_number, reused=before == target)
                base = out["original_send"] = _controls(s, ch, send_number, mixer, initial_menu)
            on, processing = _activation(s, lease, effect)
            out["receiver"] = {"plugin_id": plugin_id, "input_numbers": list(ports), "enabled": on, "processing_enabled": processing}
            out["receiver_before"] = dict(out["receiver"])
            if on != processing:
                raise BridgeError("The receiver's activation and processing flags disagree.")
            wanted = [] if send_number is None else [field for field, change in (
                ("send_volume", enabled and level_db is not None and base["level_db"] != level_db),
                ("send_on", not base["enabled"] if enabled else disable_send and base["enabled"])) if change]
            blocked = M.write_on_answer(s, mixer.channels, [(ch, field) for field in wanted]) if wanted else None
            if blocked is not None:         # these two setters come last: without this the call would stop half way
                return {**out, **blocked}
            stage = "receiver_activation"
            if on != enabled:
                r = s.native(f"set_plugin_sidechain_activation:receiver_snapshot={lease}:expected={int(on)}:target={int(enabled)}"
                             ":receiver_owned_load_receipt=none", writes=True, checkpoint=checkpoint)
                remember(r)         # keep the setter ID even if a subsequent read raises
                unknown = O.uncertain(r) or (r.get("ok") is True and (r.get("submitted") is not True or r.get("mutation_submitted") is False))
                done = not unknown and r.get("ok") is True and r.get("submitted") is True
                if not done and not unknown and r.get("submitted") is True and r.get("result_unknown") is False:        # the value or the engine may follow a moment later
                    until = time.monotonic() + SETTLE_SECONDS
                    while not (done := _activation(s, lease, effect) == (enabled, enabled)) and time.monotonic() < until:
                        time.sleep(0.05)
                settle({"status": "applied" if done else "incomplete", "request_id": str(r["id"]) if r.get("id") else None, "error": r.get("error"),
                        "result_unknown": unknown, "submitted": r.get("submitted", r.get("mutation_submitted"))})
                out["receiver"].update(enabled=enabled, processing_enabled=enabled)
            out["verified_steps"].append(stage)
            if not enabled:
                out["routing_retained"] = None
                if disable_send and send_number is not None:
                    stage, sent = "send_disable", False
                    actual, _, menu = now()
                    if actual != target or _controls(s, ch, send_number, mixer, menu) != base:
                        raise BridgeError("The send changed. Receiver is off, send untouched.")
                    if base["enabled"]:
                        settle(mixer.set(ch, "send_on", False, slot=slot, checkpoint=checkpoint,
                                         expected_raw=1.0, send_scope=(target, None), **controls))
                    out["source_send_found"] = True
                    out["verified_steps"].append(stage)
                stage, sent = "verify_disconnect", False
                with _receiver(s, plugin_id) as (fresh, effect_now, ports_now):
                    if (effect_now != effect or ports_now.get(input_number) != (target, port)
                            or _activation(s, fresh, effect_now) != (False, False)):
                        raise BridgeError("Receiver changed after deactivation.", outcome="unknown")
                if send_number is not None:
                    actual, out["destination"], menu = now()
                    out["routing_retained"] = actual == before
                    if not out["routing_retained"]:
                        raise BridgeError("Receiver is off. The send destination changed.", outcome="unknown")
                    out["send"] = _controls(s, ch, send_number, mixer, menu)
                    if disable_send and out["send"]["enabled"]:
                        raise BridgeError("Receiver is off but the send is still enabled.", outcome="unknown")
                out["verified_steps"].append(stage)
                out["status"] = "disconnected" if out["applied_steps"] else "unchanged"
                return report(out)
            stage, sent = "send_destination", False
            if before != target:
                def pick(offered, _):
                    found = [c["id"] for c in offered if c["native_id"] == target]
                    if len(found) != 1:
                        raise ValueError("Cubase did not offer one selectable destination for this receiver input.")
                    return found[0]
                settle(M.routing_set(_ReceiverRouting(s, lease, input_number, target, remember), ch, "send", "", send_number, pick,
                                     prepare=True, checkpoint=checkpoint, expected_current=before, **owners))
            routed, out["destination"], routed_menu = now()
            if routed != target:
                raise BridgeError("The sender no longer points to the requested sidechain input.", outcome="unknown")
            out["verified_steps"].append(stage)
            stage, sent = "verify_send_controls", False
            send = _controls(s, ch, send_number, mixer, routed_menu)
            if send != base:
                raise BridgeError("The send controls changed during routing. Read them before continuing.")
            stage, sent = "send_level", False
            expected_gain, accepted_db = send.get("level_normalized"), send.get("level_db")
            if level_db is not None and send["level_db"] != level_db:
                level_step = mixer.volume(ch, level_db, slot=slot, checkpoint=checkpoint,
                                          expected_raw=expected_gain, send_scope=(target, None), **controls)
                settle(level_step)
                expected_gain = level_step.get("after_raw")
                accepted_db = level_step.get("after")
                if accepted_db is None:
                    accepted_db = level_step.get("accepted_db")
                if expected_gain is None and accepted_db is None:
                    raise BridgeError("The send gain was not returned. No further control sent.", outcome="unknown")
            out["verified_steps"].append(stage)
            stage, sent = "send_enable", False
            if not send["enabled"]:
                settle(mixer.set(ch, "send_on", True, slot=slot, checkpoint=checkpoint,
                                 expected_raw=0.0, send_scope=(target, expected_gain if level_db is not None else None),
                                 **controls))
            out["verified_steps"].append(stage)
            stage, sent = "verify_connection", False
            with _receiver(s, plugin_id) as (fresh, effect_now, ports_now):
                if (effect_now != effect or ports_now.get(input_number) != (target, port)
                        or _activation(s, fresh, effect_now) != (True, True)):
                    raise BridgeError("The receiver changed while checking the send.", outcome="unknown")
                actual, out["destination"], end_menu = now()
                out["send"] = _controls(s, ch, send_number, mixer, end_menu)
                if level_db is not None:
                    final = out["send"].get("level_normalized")
                    if expected_gain is not None:
                        same = (type(final) in (float, int) and 0 <= final <= 1 and
                                type(expected_gain) in (float, int) and 0 <= expected_gain <= 1
                                and M._f32(expected_gain) == M._f32(final))
                    else:
                        same = accepted_db is not None and accepted_db == out["send"].get("level_db")
                    if not same:
                        raise BridgeError("The verified send level changed during connection.", outcome="unknown")
                if actual != target or not out["send"]["enabled"]:
                    raise BridgeError("The sender and requested receiver input could not be confirmed together.", outcome="unknown")
    except (BridgeError, ValueError, ModalDialogUp) as exc:
        modal = exc if isinstance(exc, ModalDialogUp) else None
        if modal and isinstance(modal.__context__, BridgeError) and modal.__context__.outcome == "unknown":
            exc = modal.__context__     # a popup on snapshot release cannot mask an earlier lost response
        if stage == "inspect" or (modal is exc and not sent and not out["applied_steps"]):
            raise            # nothing was touched: the plain refusal, as for any other read
        outcome = getattr(exc, "outcome", None) or "not_submitted"
        if getattr(exc, "request_id", None) and outcome == "unknown":
            out["request_ids"].setdefault(stage, str(exc.request_id))
        if not modal and stage in ("send_enable", "send_disable") and "send" not in out:
            # Evidence only, no restore or replay after a user redirect or a lost reply.
            try:
                _, out["destination"], last_menu = now()
                out["send"] = _controls(s, ch, send_number, mixer, last_menu)
            except ModalDialogUp as dialog:
                modal = dialog
            except (BridgeError, ValueError):
                pass
        out.update(status="incomplete", failed_step=stage, failed_outcome="unknown" if sent else outcome, error=str(exc))
        if out["applied_steps"]:
            out.update(partial=True, written=True, outcome="partially_applied")
            detail = str(exc).removeprefix("Nothing was written: ").removesuffix(" Nothing was written.")
            detail = detail.replace("then retry. Nothing was changed.", "then inspect this send.")
            out["error"] = f"{stage} only. Earlier verified edits: {', '.join(out['applied_steps'])}. {detail}"
        if out["applied_steps"] or out["failed_outcome"] == "unknown":
            out.update(automatic_retry_allowed=False, do_not_replay=True, result_unknown=out["failed_outcome"] == "unknown")
        elif out["request_ids"] and outcome == "not_submitted":
            out.update(outcome=outcome, automatic_retry_allowed=False, result_unknown=False)
        if modal:
            from .cooperation import current
            if turn := current():
                turn.modal_handoff()
            out.update(busy=True, reason="modal_dialog_open", dialogs=modal.names,
                       modal_request_id=str(modal.request_id), modal_request_outcome=modal.outcome)
            if exc is not modal:
                out["error"] += f" {modal}"
    else:
        out["status"] = "connected" if out["applied_steps"] else "unchanged"
    report(out)
    return {**out, "clamped": clamp} if clamp else out


# ------------------------------------------------------------------------------------------------ MIDI track routing
def _named(rows):
    """Keep public names and use a legacy mixer label only as a temporary matching alias."""
    out = []
    for r in rows:
        r = dict(r)
        if r.get("destination_kind") == "modulator_midi_input":
            out.append(r)
            continue
        if r.get("destination_kind") == "insert_effect_midi_input":
            port = ((r.get("port") or {}).get("native_stored_name") or {}).get("label")
            old = f"{r.get('mixer_node_name')}: Ins. {r['insert_slot_index'] + 1} - {port or 'MIDI Input'}"
            if not r.get("display_name"):
                r["display_name"] = old
            elif old != r["display_name"]:
                r["_legacy_insert_label314"] = old
        elif r.get("mixer_node_name") and not r.get("instrument_track_name"):
            r["instrument_track_name"] = r["mixer_node_name"]
        out.append(r)
    return out


def _result(s, ref, r, extra=()):
    done = r.get("ok") is True and r.get("effect_verified") is True and r.get("track_ref") == ref
    out = {"track_id": f"{s.project.id}.{ref}", **dict(extra), "request_id": str(r["id"]) if r.get("id") is not None else None,
           "status": "no_change" if done and r.get("noop") is True else "applied" if done else "incomplete"}
    if not done:
        out["error"] = r.get("error") or "Cubase did not verify the MIDI routing change."
        if r.get("result_unknown") is True:
            out["result_unknown"] = True
    if r.get("attempted") is True and isinstance(r.get("before_connections"), list):
        out["before_refs"] = r["before_connections"]      # give these back as destinations / input_port to return
    return out


def _output_scope314(seen, refs):
    # A port connected outside the discovered catalog and old bridges retain
    # the full-snapshot form. Do not substitute labels for missing identities.
    scope = seen.get("_output_scope314")
    if not scope:
        return ""
    source, before, ports = scope
    if not isinstance(ports, dict):
        return ""
    terms = [source, before, *(ports.get(ref) for ref in refs)]
    if not all(isinstance(t, str) and re.fullmatch(r"(?:0|[1-9a-f][0-9a-f]{0,15})", t) for t in terms):
        return ""
    return ":output_scope=" + ",".join(terms)


def _midi(s, studio, track, destinations=None, *, mode="vst_instrument", input_port=None, output_channel=None, checkpoint=None) -> dict:
    from .. import facade as F
    p, set_io = s.project, input_port is not None or output_channel is not None
    if destinations is None and not set_io:
        raise ValueError("Provide destinations, input_port or output_channel.")
    if mode not in ("vst_instrument", "mme"):
        raise ValueError("Use mode='vst_instrument' or 'mme'.")

    def choose(rows, wanted, what):
        # Multiple ports of one verified project Instrument: keep 15's bus-zero
        # preference. Two distinct Synth instances sharing a display name must
        # stay ambiguous even when only one happens to have bus zero.
        needle = wanted.strip().casefold()
        # Never change an old instrument/insert name match by adding this new catalog.
        # A modulator is addressed by its exact live ID, or its actual port_ref for a specific input.
        if what == "vst_instrument destination" and re.match(
                r"[0-9]+\.[0-9]+\.[0-9a-f]+\.[0-9a-f]+-[0-9]+\.modulator\.", needle):
            matches = [r["port_ref"] for r in rows if r.get("destination_kind") == "modulator_midi_input"
                       and r.get("plugin_id") == needle]
            if len(matches) == 1:
                return matches[0]
            raise ValueError(f"{len(matches)} verified MIDI inputs for this modulator. "
                             "Use a current modulator plugin_id with one input or a specific port_ref "
                             "from midi_routing_read. Nothing was written.")
        rows = [r for r in rows if r.get("destination_kind") != "modulator_midi_input"]
        direct = [r for r in rows if r.get("instrument_track_id") == wanted.strip()]
        same = direct or [r for r in rows if r.get("instrument_track_name") and
                          r["instrument_track_name"].casefold() == needle]
        if direct:
            first = [r for r in direct if r["native_input_bus_index"] == 0]
            found = [(r["port_ref"], F._midi_destination_labels(r)[0])
                     for r in (first if len(first) == 1 else direct)]
        elif len(same) > 1 and len({(r.get("instrument_track_ref"), r.get("instrument_channel_ref"),
                                    r.get("loaded_device_ref")) for r in same}) > 1:
            found = [(r["port_ref"], F._midi_destination_labels(r)[0]) for r in same]
        else:
            # Accept the former role/slot label as well. The same physical
            # port must count only once even if both labels matched. A plug-in
            # identity is exact, never a substring such as a stale shorter ID.
            if re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9a-f]+\.[0-9a-f]+-[0-9]+\.insert\.[0-9]+\.[0-9a-f]+\.[0-9a-f]+", needle):
                found = [(r["port_ref"], F._midi_destination_labels(r)[0]) for r in rows
                         if r.get("plugin_id") == needle]
            else:
                aliases = []
                for r in rows:
                    if r.get("destination_kind") == "insert_effect_midi_input":
                        if r.get("_legacy_insert_label314"):
                            # Keep the current label first for diagnostics.
                            aliases.append(dict(r, plugin_id=None))
                            aliases.append(dict(r, display_name=r["_legacy_insert_label314"], plugin_id=None, plugin_name=None))
                            continue
                        r = dict(r, plugin_id=None)
                    aliases.append(r)
                unique = {}
                for ref, shown in F._match_midi_destination(aliases, wanted):
                    unique.setdefault(ref, shown)
                found = list(unique.items())
        if len(found) == 1:
            return found[0][0]
        if found:
            raise ValueError(f"MIDI {what} {wanted!r} is ambiguous: " + ", ".join(f"{m[1]!r} ({m[0]})" for m in found[:6]))
        names = ", ".join(repr(n) for n in F._midi_destination_names(rows)[:12]) or "(none)"
        raise ValueError(f"No {what} matched {wanted!r}. Nothing was written. Available: {names}.")

    def one(ref):
        port = "keep"
        if input_port is not None:
            port = input_port.strip()
            if port.casefold() in ("none", "not connected", "未连接"):
                port = "none"
            elif not _REF.fullmatch(port):
                port = choose(P4.midi(s, ref)["available_input_ports"], port, "input port") if destinations is None else None
        output, linked = None, ""
        if destinations is not None:
            # Explicit port IDs and disconnects keep the old wire and do not
            # acquire a name dependency, even on a bridge that supports joins.
            named = any(not _REF.fullmatch(d.strip()) for d in destinations)
            seen = P4.midi(s, ref, mode, track_bindings=named)
            if port is None:
                port = choose(seen["available_input_ports"], input_port.strip(), "input port")
            if seen["current_destinations"] is None:
                raise BridgeError(f"The current MIDI output could not be read ({seen['midi_output'].get('error')}). Nothing was written.",
                                  outcome="not_submitted")
            rows = _named(seen["available_destinations"])
            refs = [d.strip() if _REF.fullmatch(d.strip()) else choose(rows, d, f"{mode} destination") for d in destinations]
            op = "midi_output_routing" if mode == "mme" else "vst_instrument_output_routing"
            suffix = ":track_bindings=1" if seen.get("instrument_binding_source") == "registered_channel_and_slot_v1" else ""
            from .prewrite_refusals import PreWriteRefusal
            guard = _output_scope314(seen, refs)
            moved = "MIDI_output_or_target_changed_before_assignment"
            try:
                r = s.native(f"{op}:{p.wire}:track_ref={ref}{suffix}:snapshot={seen['snapshot_token']}{guard}:destinations={','.join(refs) or 'none'}",
                             writes=True, checkpoint=checkpoint)
            except PreWriteRefusal as exc:
                if not guard or exc.operation != op or exc.code != moved:
                    raise
                r = exc.reply
            output = _result(s, ref, r, {"mode": mode})
            if O.uncertain(r):
                return dict(output, status="incomplete", result_unknown=True, do_not_replay=True, automatic_retry_allowed=False)
            if (guard and r.get("error") == moved and not C.executed(r) and r.get("ok") is False
                    and r.get("track_ref") == ref and r.get("submitted") is False and r.get("submit_count") == 0):
                current = P4._port(r, "current_output_routing")["connections"]
                return dict(output, outcome="not_submitted", automatic_retry_allowed=False,
                            current_destinations=current, current_destination_refs=[d["port_ref"] for d in current])
            after = ((r.get("after_snapshot") or {}).get("current_output_routing") or {}).get("connections")
            if isinstance(after, list):
                output["after_destinations"] = after
            if not set_io or output["status"] == "incomplete":
                return output
            # The port identity belongs to this action, never to a cached lookup.
            pair = seen.get("_input_before314")
            if suffix or guard or pair:
                token = r.get("output_identity")
                if (not isinstance(token, str) or not re.fullmatch(r"(?:0|[1-9a-f][0-9a-f]{0,15})", token)
                        or not isinstance(after,list) or not all(isinstance(c,dict) and isinstance(c.get("port_ref"),str) for c in after)
                        or sorted(c["port_ref"] for c in after) != sorted(refs)):
                    return dict(output,status="incomplete",result_unknown=True,automatic_retry_allowed=False,
                                error="Cubase did not confirm the requested MIDI output. No track I/O followed.")
                linked = ":output_identity=" + token
                if pair:
                    if input_port is not None:
                        linked += ":input_before=" + pair
                    if output_channel is not None:
                        linked += ":channel_before=" + str(seen["output_channel"])
        channel = "keep" if output_channel is None else str(output_channel).lower()
        from .prewrite_refusals import PreWriteRefusal as IORefusal
        try:
            moved_io = "MIDI_track_IO_changed_before_assignment"
            try:
                r = s.native(f"set_midi_track_io:{p.wire}:track_ref={ref}:input={port}:channel={channel}{linked}", writes=True, checkpoint=checkpoint)
            except IORefusal as exc:
                if not linked or exc.operation != "set_midi_track_io" or exc.code != moved_io:
                    raise
                r = exc.reply
        except (BridgeError, ModalDialogUp, IORefusal) as exc:
            if output is None:
                raise
            # The second request cannot contradict an already verified output
            # operation or discard its receipt. Do not retry either request.
            error = (f"Track I/O refused ({exc.code}). {exc.hint}" if isinstance(exc, IORefusal) else str(exc))
            io = {"track_id": output["track_id"], "status": "incomplete", "error": error,
                  "failed_stage": "track_io", "failed_outcome": getattr(exc, "outcome", "not_submitted"),
                  "request_id": str(exc.request_id) if exc.request_id is not None else None}
            if io["failed_outcome"] == "unknown":
                io["result_unknown"] = True
            if getattr(exc, "pending_batch", None) is not None:
                io["pending_batch"] = exc.pending_batch
            if isinstance(exc, ModalDialogUp):
                io.update(busy=True, reason="modal_dialog_open", dialogs=exc.names)
        else:
            io = _result(s, ref, r, {"midi_input": r.get("MIDI_input_routing"), "midi_output": r.get("MIDI_output_routing"),
                                     "output_channel": r.get("output_channel"), "available_input_ports": r.get("available_input_ports") or []})
            if (linked and r.get("error") == moved_io and r.get("track_ref") == ref and r.get("ok") is False
                    and r.get("submitted") is False and r.get("submit_count") == 0
                    and not C.executed(r) and not O.uncertain(r)):
                io.update(failed_stage="track_io", failed_outcome="not_submitted", failed_setter_not_called=True,
                          automatic_retry_allowed=False, do_not_replay=True, outcome="not_submitted",
                          input_changed=r.get("input_changed"), channel_changed=r.get("channel_changed"))
            if r.get("attempted") is True and r.get("before_output_channel") is not None:
                io["before_output_channel"] = r["before_output_channel"]
        if output is not None:
            io["output"] = output
            if output["status"] == "applied" and io["status"] == "no_change":
                io["status"] = "applied"
            elif output["status"] == "applied" and io["status"] == "incomplete":
                io.update(written=True, failed_stage="track_io", do_not_replay=True, retryable=False)
                if io.get("result_unknown") or io.get("pending_batch"):
                    io["automatic_retry_allowed"] = False
                elif io.get("failed_outcome") == "not_submitted":
                    io.update(outcome="partially_applied", failed_setter_not_called=True, automatic_retry_allowed=False)
        return io

    result = studio._midi_routing_targets(s, p, track, one, write=True)
    if result.get("status") == "incomplete" and result.get("results"):
        last = result["results"][-1]
        if last.get("failed_stage") == "track_io" and last.get("written") is True:
            result.update({k: last[k] for k in ("written", "failed_stage", "failed_outcome", "outcome",
                           "failed_setter_not_called", "automatic_retry_allowed", "do_not_replay", "retryable") if k in last})
    return result
