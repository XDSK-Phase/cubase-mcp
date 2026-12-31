"""Connect a mixer send to an input owned by an existing insert effect."""

from __future__ import annotations

from collections.abc import Callable
from contextlib import contextmanager
from math import isfinite
import re
import time
from typing import TYPE_CHECKING, Literal, NamedTuple, NotRequired, TypedDict

from . import transaction as _txn
from .batch_scope import fresh_reads as _fresh_route_reads
from .mailbox import BridgeError, MailboxSession
from .mixer import _volume_db, parse_mixer_state
from .mixer_write import _f32, _same_raw, _volume_display_matches, _volume_not_sent
from .plugins import _handle, _plugin_address
from .routing import Destination, _observe, _route, set_routing_destination
from .transport import transport

if TYPE_CHECKING:
    from .host import Project


class PluginSidechain(TypedDict):
    plugin_id: str
    input_numbers: list[int]
    enabled: bool | None
    processing_enabled: bool | None


class SourceSend(TypedDict):
    enabled: bool
    level_db: float | Literal["negative_infinity"]
    pre_post_display: str


class SendFrame(NamedTuple):
    state: SourceSend
    raw_gain: float
    raw_position: float
    automation_write: bool | None


class SidechainResult(TypedDict):
    status: Literal["connected", "disconnected", "unchanged", "incomplete"]
    send_number: NotRequired[int]
    reused: NotRequired[bool]
    automatic_send: NotRequired[bool]
    routing_retained: NotRequired[bool | None]
    plugin_id: str
    input_number: int
    route_id: str | None
    verified_steps: list[str]
    request_ids: dict[str, str]
    original_destination: NotRequired[Destination]
    destination: NotRequired[Destination]
    original_send: NotRequired[SourceSend]
    send: NotRequired[SourceSend]
    receiver: NotRequired[PluginSidechain]
    failed_step: NotRequired[str]
    failed_outcome: NotRequired[str]
    error: NotRequired[str]


class _SnapshotReleaseError(BridgeError):
    pass


def _release_receiver(session, project, lease):
    try:
        reply = session.call(f"release_plugin_sidechain_snapshot:{project.wire}:snapshot={lease}")
    except BridgeError as exc:
        raise _SnapshotReleaseError(str(exc), outcome=exc.outcome, request_id=exc.request_id) from exc
    if (reply.get("ok") is not True or reply.get("snapshot_released") is not True
            or reply.get("project_edit_called") is not False):
        raise _SnapshotReleaseError("Cubase could not confirm release of the receiver observation.",
                                    outcome="unknown", request_id=reply.get("id"))


def _activation(session, snapshot, effect):
    reply = session.call(f"inspect_plugin_sidechain_activation:receiver_snapshot={snapshot}")
    if (reply.get("ok") is not True or reply.get("read_only_project") is not True
            or reply.get("two_snapshots_equal") is not True or reply.get("formal_boolean_interface_verified") is not True
            or reply.get("processing_effect") != effect or type(reply.get("enabled")) is not bool
            or type(reply.get("processing_enabled_flag")) is not bool):
        raise BridgeError("Cubase could not verify both receiver activation flags.")
    return reply["enabled"], reply["processing_enabled_flag"]


@contextmanager
def _receiver(session, project, plugin_id):
    track, slot, node, controller = _plugin_address(project, plugin_id)
    reply = session.call(f"inspect_plugin_sidechain_endpoints:{project.wire}:track_id={track}:slot={slot}")
    lease = reply.get("snapshot")
    if (reply.get("ok") is not True or reply.get("pid") != project.pid or reply.get("thread") != project.thread
            or reply.get("expected_pid") != project.pid or reply.get("active_root") != project.root or not _handle(lease)):
        raise BridgeError("Cubase could not acquire sidechain inputs for the active project.")
    original_error = None
    try:
        if (reply.get("track_id") != track or reply.get("insert_slot") != slot
                or reply.get("plugin_instance") != node or reply.get("controller_identity") != controller
                or reply.get("snapshot_retains_instance_and_controller") is not True
                or reply.get("read_only_project") is not True or reply.get("two_full_snapshots_equal") is not True
                or not _handle(reply.get("processing_effect"))):
            raise BridgeError("The receiver insert changed. Read its current plugin ID.")
        endpoints = reply.get("endpoints")
        if not isinstance(endpoints, list) or len(endpoints) != reply.get("sidechain_count"):
            raise BridgeError("Cubase returned incomplete sidechain inputs.")
        ports = {}
        for index, endpoint in enumerate(endpoints):
            if (not isinstance(endpoint, dict) or type(endpoint.get("host_sidechain_ordinal")) is not int
                    or endpoint["host_sidechain_ordinal"] != index or endpoint.get("owner_join_is_native") is not True
                    or type(endpoint.get("native_destination_id")) is not int or not _handle(endpoint.get("native_port"))):
                raise BridgeError("Cubase could not bind the sidechain input to its receiver.")
            if endpoint["native_destination_id"] != 0:
                ports[index + 1] = (endpoint["native_destination_id"], endpoint["native_port"])
        yield lease, reply["processing_effect"], ports
    except BaseException as exc:
        original_error = exc
        raise
    finally:
        try:
            _release_receiver(session, project, lease)
        except _SnapshotReleaseError as exc:
            if original_error is None:
                raise
            original_error.add_note(f"Receiver observation cleanup was unconfirmed. Request {exc.request_id}.")


def read_plugin_sidechain(session: MailboxSession, project: Project, plugin_id: str) -> PluginSidechain:
    """Return the receiver-owned input numbers and the insert's two activation flags."""
    with _receiver(session, project, plugin_id) as (snapshot, effect, ports):
        enabled, processing = _activation(session, snapshot, effect) if ports else (None, None)
        return PluginSidechain(plugin_id=plugin_id, input_numbers=list(ports), enabled=enabled, processing_enabled=processing)


def read_send_controls(session, project, route) -> SendFrame:
    frame = session.call("inspect_mixer_channel_state")
    state = parse_mixer_state(frame, project)
    channels = [c for c in frame["channels"] if c["track_id"] == route.track]
    if len(channels) != 1:
        raise BridgeError("The source channel is no longer visible in the mixer.")
    channel = next(c for c in state["channels"] if c["id"] == route.channel_id)
    slots = [s for s in channels[0].get("sends", {}).get("slots", []) if s.get("slot") == route.slot]
    if len(slots) != 1:
        raise BridgeError("Cubase could not locate the requested send on the source channel.")
    cells = {}
    for field, key in (("enabled", "on"), ("level_db", "volume"), ("pre_post_display", "prePost")):
        matches = [c for c in slots[0].get("controls", []) if c.get("key") == f"Sends[{route.slot}]:{key}"
                   and c.get("available") is True and c.get("display_whole") is True]
        if len(matches) != 1 or type(matches[0].get("raw")) not in (float, int) or not isfinite(matches[0]["raw"]):
            raise BridgeError("Cubase did not return the source send's switch, gain and pre/post control.")
        cells[field] = matches[0]
    on, level, position = cells["enabled"], cells["level_db"], cells["pre_post_display"]
    # This bound key is the audio send fader, including sends on instruments.
    db = _volume_db(level, "AudioChannel")
    if on["raw"] not in (0, 1) or db is None or not isinstance(position.get("display"), str):
        raise BridgeError("Cubase returned unknown send units or switch state.")
    return SendFrame(SourceSend(enabled=bool(on["raw"]), level_db=db, pre_post_display=position["display"]),
                     level["raw"], position["raw"], channel["automation_write"])


def require_send_switch_transport(session: MailboxSession) -> None:
    """Pass 2 (owner: no limit beyond Cubase's own): the send switch is changed in any transport state; Cubase's
    own answer (the native reply and the read-back) decides."""
    return None


def set_send_control(session, project, route, before: SendFrame, field: Literal["level_db", "enabled"],
                     value: bool | float, checkpoint=None) -> tuple[str, SendFrame]:
    """Change one source send control against its observed value and reread its sibling controls."""
    prefix = f"expected_pid={project.pid}:expected_active_root={project.root}:track_id={route.track}"
    if field == "level_db" and type(value) in (float, int) and -60 <= value <= 6:
        wire = f"set_mixer_volume_db:{prefix}:expected_raw={_f32(before.raw_gain)!r}:db={float(value)!r}:send_slot={route.slot}"
    elif field == "enabled" and type(value) is bool:
        wire = (f"set_mixer_field_raw:{prefix}:field=send_on:send_slot={route.slot}:"
                f"expected_raw={float(before.state['enabled'])!r}:value={float(value)!r}")
    else:
        raise ValueError("Use a boolean send switch or a native send gain from −60 to +6 dB.")
    # Pass 4: the write and its read-back travel in one transaction when the bridge has transactions (MixConsole
    # controls are outside the shared edit aggregate: on_error=keep, the reply reports exactly what stayed).
    reply = _txn.queued_write(session, wire, checkpoint, keep=True)
    try:
        after, read_error = read_send_controls(session, project, route), None
    except BridgeError as exc:
        after, read_error = None, exc
    request_id = reply["id"]
    if _txn.outcome_unknown(reply):
        raise BridgeError(_txn.unknown_text(reply), outcome="unknown", request_id=request_id)
    if reply.get("ok") is not True:
        reason = reply.get("error") or "unconfirmed send control"
        refused = (reply.get("mutation_submitted") is False or str(reason).endswith("_no_setter")
                   or _txn.rolled_back(reply)
                   or (field == "level_db" and _volume_not_sent(reply, project)))
        outcome = "not_submitted" if refused or reason == "mixer_field_stopped_transport_required" else "unknown"
        raise BridgeError(str(reason), outcome=outcome, request_id=request_id)
    if read_error is not None:
        raise BridgeError(f"The send control was submitted. {read_error}", outcome="unknown",
                          request_id=request_id) from read_error
    same = (reply.get("same_parameter_and_project_verified") is True and before.raw_position == after.raw_position
            and before.state["pre_post_display"] == after.state["pre_post_display"])
    if field == "level_db":
        db = after.state["level_db"]
        accepted = (reply.get("track_id") == route.track and reply.get("key") == f"Sends[{route.slot}]:volume"
                    and reply.get("rolled_back") is False and _same_raw(reply.get("before_raw"), before.raw_gain)
                    and _same_raw(reply.get("after_raw"), after.raw_gain) and reply.get("requested_db") == value
                    and _volume_display_matches(reply, value, db)
                    and before.state["enabled"] == after.state["enabled"])
    else:
        accepted = (reply.get("mutation_submitted") is True and reply.get("setter_calls") == 1
                    and reply.get("native_compare_and_set") is True and reply.get("journal_complete") is True
                    and _same_raw(reply.get("before_raw"), float(before.state["enabled"]))
                    and _same_raw(reply.get("requested_raw"), float(value)) and _same_raw(reply.get("after_raw"), float(value))
                    and after.state["enabled"] is value and _same_raw(after.raw_gain, before.raw_gain))
    if not same or not accepted:
        raise BridgeError("The source send control or its other settings could not be verified.", outcome="unknown", request_id=request_id)
    return str(request_id), after


class _ReceiverRouting:
    """Use the ordinary routing parser and CAS with the bridge's receiver-scoped commands."""

    def __init__(self, session, snapshot, input_number, native_id):
        self.session, self.snapshot = session, snapshot
        self.ordinal, self.native_id = input_number - 1, native_id

    def call(self, wire, **kwargs):
        scope = f"receiver_snapshot={self.snapshot}"
        if wire.startswith("prepare_mixer_routing_destinations:"):
            reply = self.session.call(f"prepare_plugin_sidechain_sender:{scope}:receiver_owned_load_receipt=none:sender={wire}", **kwargs)
            if reply.get("ok") is True and reply.get("sidechain_owner_guard_verified") is not True:
                raise BridgeError("The menu did not confirm the original sidechain receiver.")
            return reply
        if wire.startswith("assign_mixer_routing_destination:"):
            reply = self.session.call(f"assign_plugin_sidechain_send:{scope}:receiver_bus={self.ordinal}"
                                      f":receiver_owned_load_receipt=none:sender={wire}", **kwargs)
            if reply.get("ok") is True and (reply.get("sidechain_owner_guard_verified") is not True
                    or reply.get("sidechain_receiver_snapshot") != self.snapshot or reply.get("sidechain_ordinal") != self.ordinal
                    or reply.get("sidechain_destination_id") != self.native_id):
                return reply | {"ok": False, "error": "The assignment did not confirm the original receiver input."}
            return reply
        return self.session.call(wire, **kwargs)


def _preferred_send(observations, native_id, *, permit_empty=True):
    """Share the choice rule, keeping the host-specific route observation opaque."""
    rows, first_empty = [], None
    for n, destination, raw, ref in observations:
        rows.append({"send_number": n, "destination": destination})
        if not destination or type(raw) is not int:
            continue
        if raw == native_id:
            return ref, rows
        if permit_empty and first_empty is None and raw == 0:
            first_empty = ref
    return first_empty, rows


def _choose_send(session, project, channel_id, native_id, checkpoint, permit_empty=True):
    """Select from native destination IDs, not display labels or presence of menu items."""
    from .host_caps import C15
    from .sends import send_limit
    def observations():
        count = send_limit().value or C15.sends.value
        for n in range(1, count + 1):
            if checkpoint:
                checkpoint()
            route = _route(project, channel_id, "send", n)
            current = _observe(session, project, route, checkpoint=checkpoint)
            yield n, current.state.get("current"), current.current, (route, current)
    return _preferred_send(observations(), native_id, permit_empty=permit_empty)


def _write_receiver(session, project, snapshot, effect, enabled, target, result, checkpoint):
    """Submit one CAS. If Cubase still reports the old value, poll only the same receiver's two flags."""
    if enabled is target:
        return
    wire = (f"set_plugin_sidechain_activation:receiver_snapshot={snapshot}:expected={int(enabled)}"
            f":target={int(target)}:receiver_owned_load_receipt=none")
    reply = session.call(wire, writes=True, checkpoint=checkpoint)
    rid = reply.get("id")
    if rid:
        result["request_ids"]["receiver_activation"] = str(rid)
    if reply.get("submitted") is False or reply.get("mutation_submitted") is False or str(reply.get("error")).endswith("_no_setter"):
        raise BridgeError(reply.get("error") or "Receiver did not accept the change.", request_id=rid)
    scoped = reply.get("same_route_owner_verified")
    old = "same_route_owner_verified" not in reply and reply.get("owner_history_unchanged") is True and reply.get("known_MIDI_unchanged") is True
    if (reply.get("setter_called") is not True or reply.get("submitted") is not True or not rid or
            reply.get("after_journal_durable") is not True or not (scoped is True or old) or
            reply.get("host_fault") or reply.get("result_unknown") or
            reply.get("requested", target) is not target or reply.get("expected_before", enabled) is not enabled or
            (reply.get("ok") is not True and not (reply.get("activation_read_pending") is True and scoped is True))):
        raise BridgeError(reply.get("error") or "Receiver activation not confirmed.", outcome="unknown", request_id=rid)
    if "owner_history_unchanged" in reply:
        result["owner_history_unchanged"] = reply["owner_history_unchanged"]
    deadline = time.monotonic() + 1
    i = 0
    while True:
        if checkpoint:
            checkpoint()
        with _fresh_route_reads():
            now = _activation(session, snapshot, effect)
        if now == (target, target):
            if i or reply.get("activation_read_pending"):
                result["receiver_readback_delayed"] = True
                result["activation_reads"] = i + 1
            return
        left = deadline - time.monotonic()
        if left <= 0:
            break
        time.sleep(min(left, (.025, .05, .10, .15)[min(i, 3)]))
        i += 1
    raise BridgeError("Receiver change submitted once, but activation and processing did not settle. Inspect sidechain_read.",
                      outcome="unknown", request_id=rid)


def connect_sidechain(session: MailboxSession, project: Project, plugin_id: str, input_number: int,
                      route_id: str | None, expected_destination_id: str | None, level_db: float | None = None,
                      checkpoint: Callable[[], None] | None = None, *, source_id: str | None = None,
                      enabled: bool = True, disable_send: bool = False) -> SidechainResult:
    """An explicit send may be repurposed. Automatic mode never takes over a different destination."""
    match = re.fullmatch(r"([^/]+)/send/([1-9][0-9]?)", route_id or "")
    if ((route_id and not match) or not (source_id or match) and (enabled or disable_send)
            or type(input_number) is not int or input_number < 1):
        raise ValueError("Choose a source channel and a receiver input number.")
    if enabled and disable_send or not enabled and level_db is not None:
        raise ValueError("Use disable_send only with enabled=false, level_db only with enabled=true.")
    if level_db is not None and (type(level_db) not in (int, float) or not -60 <= level_db <= 6):
        raise ValueError("The native send fader accepts −60 through +6 dB.")
    route = _route(project, match[1], "send", int(match[2])) if match else None
    desired = enabled
    target = PluginSidechain(plugin_id=plugin_id, input_numbers=[], enabled=None, processing_enabled=None)
    result = SidechainResult(status="incomplete", plugin_id=plugin_id, input_number=input_number, route_id=route.id if route else None,
                             verified_steps=[], request_ids={})
    stage = "inspect"

    try:
        with _receiver(session, project, plugin_id) as (snapshot, effect, ports):
            if input_number not in ports:
                raise BridgeError("The selected input is unavailable on this effect.")
            native_id, port = ports[input_number]
            guarded = _ReceiverRouting(session, snapshot, input_number, native_id)
            if route is None and (desired or disable_send):
                stage = "choose_send"
                picked, slots = _choose_send(session, project, source_id, native_id, checkpoint, desired)
                if picked is None:
                    if desired or any(x["destination"] is None for x in slots):
                        result.update(send_destinations=slots,failed_step=stage,failed_outcome="not_submitted",
                                      error="No reusable or confirmed empty send. Specify send_number to replace a destination."
                                      if desired else "Could not confirm a send to this receiver.")
                        return result
                    result["source_send_found"] = False
                else:
                    route, candidate = picked
                    expected_destination_id = candidate.state["current"]["id"]
                    result.update(route_id=route.id, automatic_send=True)
            if route is not None:
                before = _observe(session, project, route)
                if not before.state["current"] or before.state["current"]["id"] != expected_destination_id:
                    raise BridgeError("The source send destination changed. Inspect routing_read.")
                result.update(original_destination=before.state["current"], send_number=route.number,
                              reused=before.current == native_id)
                if not desired and disable_send and before.current != native_id:
                    raise BridgeError("This send is not connected to the requested input. Nothing changed.")
                baseline = read_send_controls(session, project, route)
                original, _, _, automation = baseline
                result["original_send"] = baseline.state
                if desired and not original["enabled"]:
                    require_send_switch_transport(session)
            current_enabled, processing = _activation(session, snapshot, effect)
            target.update(input_numbers=list(ports), enabled=current_enabled, processing_enabled=processing)
            result["receiver"] = target
            result["receiver_before"] = dict(target)
            if current_enabled != processing:
                raise BridgeError("The receiver's activation and processing flags disagree.")
            stage = "receiver_activation"
            _write_receiver(session, project, snapshot, effect, current_enabled, desired, result, checkpoint)
            target.update(enabled=desired, processing_enabled=desired)
            result["verified_steps"].append(stage)
            if not desired:
                if disable_send and route is not None:
                    stage = "send_disable"
                    controls = read_send_controls(session, project, route)
                    if controls != baseline or _observe(session, project, route).current != native_id:
                        raise BridgeError("The send changed. Receiver is off, send untouched.")
                    if controls.state["enabled"]:
                        result["request_ids"][stage], controls = set_send_control(session, project, route, controls, "enabled", False, checkpoint)
                    result.update(send=controls.state, source_send_found=True)
                    result["verified_steps"].append(stage)
                if _activation(session, snapshot, effect) != (False, False):
                    raise BridgeError("Receiver changed after deactivation.", outcome="unknown")
                result["status"] = "disconnected" if result["request_ids"] else "unchanged"
                # Receiver-only operations do not establish a sender fact.
                result["routing_retained"] = None
                if route is not None:
                    stage = "verify_send_destination"
                    now = _observe(session, project, route)
                    result["destination"] = now.state.get("current")
                    if now.current is not None:
                        result["routing_retained"] = now.current == before.current
                    if result["routing_retained"] is not True:
                        result["status"] = "incomplete"
                        raise BridgeError("Receiver is off. The send destination changed or could not be read.",
                                          outcome="unknown")
                    result["verified_steps"].append(stage)
                return result
            stage = "send_destination"
            if before.current != native_id:
                prepared = _observe(guarded, project, route, True, checkpoint)
                choices = [choice for choice, (destination, _) in prepared.targets.items() if destination == native_id]
                if len(choices) != 1:
                    raise BridgeError("Cubase did not offer one selectable destination for this receiver input.")
                assigned = set_routing_destination(guarded, project, route.id, expected_destination_id, choices[0], checkpoint)
                if assigned["request_id"]:
                    result["request_ids"][stage] = assigned["request_id"]
                if assigned["status"] not in ("applied", "no_change"):
                    raise BridgeError(assigned["error"] or "The send destination was not confirmed.", outcome=assigned["status"])
            routed = _observe(session, project, route)
            if routed.current != native_id or not routed.state["current"]:
                raise BridgeError("The sender no longer points to the requested sidechain input.", outcome="unknown")
            if before.current not in (0, native_id):
                result["replaced_destination"] = before.state["current"]
            result["destination"] = routed.state["current"]
            result["verified_steps"].append(stage)
            controls = read_send_controls(session, project, route)
            if controls[:3] != baseline[:3]:
                raise BridgeError("The send controls changed during routing. Read them before continuing.")
            stage = "send_level"
            db = controls.state["level_db"]
            if level_db is not None and db != level_db:
                result["request_ids"][stage], controls = set_send_control(session, project, route, controls, "level_db", level_db, checkpoint)
            result["verified_steps"].append(stage)
            stage = "send_enable"
            if not controls.state["enabled"]:
                result["request_ids"][stage], controls = set_send_control(session, project, route, controls, "enabled", True, checkpoint)
            result["send"] = controls.state
            result["verified_steps"].append(stage)
            stage = "verify_connection"
            with _receiver(session, project, plugin_id) as (fresh, effect_now, current_ports):
                if (effect_now != effect or current_ports.get(input_number) != (native_id, port)
                        or _activation(session, fresh, effect_now) != (True, True)
                        or _observe(session, project, route).current != native_id):
                    raise BridgeError("The sender and requested receiver input could not be confirmed together.", outcome="unknown")
    except BridgeError as exc:
        if isinstance(exc, _SnapshotReleaseError):
            stage = "release_receiver_observation"
        if exc.request_id and stage not in result["request_ids"] and exc.outcome == "unknown":
            result["request_ids"][stage] = str(exc.request_id)
        outcome = exc.outcome
        if exc.request_id is None and stage in result["request_ids"] and stage not in result["verified_steps"]:
            outcome = "unknown"
        result.update(status="incomplete", failed_step=stage, failed_outcome=outcome, error=str(exc))
        if result["request_ids"]:
            result.update(automatic_retry_allowed=False, result_unknown=(outcome=="unknown"),
                          partial=bool(result["verified_steps"]))
        return result
    result["status"] = "connected" if result["request_ids"] else "unchanged"
    return result
