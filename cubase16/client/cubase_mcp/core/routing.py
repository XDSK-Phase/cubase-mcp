"""Observe and change ordinary mixer input, output and send destinations."""

from collections.abc import Callable
from dataclasses import dataclass, field
from hashlib import sha256
import re
from typing import Literal, NotRequired, TYPE_CHECKING, TypedDict

from .mailbox import BridgeError, MailboxSession

if TYPE_CHECKING:
    from .host import Project


RouteKind = Literal["input", "output", "send"]
MenuState = Literal["unavailable", "unprepared", "incomplete", "complete"]


class Destination(TypedDict):
    id: str
    name: str


class RoutingChoice(TypedDict):
    id: str
    destination_id: str
    name: str
    groups: list[str]


class RoutingState(TypedDict):
    channel_id: str
    route_id: str
    route: RouteKind
    send_number: int | None
    current: Destination | None
    menu: MenuState
    choices: list[RoutingChoice]
    menu_prepared: NotRequired[bool]
    menu_request_id: NotRequired[str]
    preparation_error: NotRequired[str]
    refresh_deferred: NotRequired[str]
    witness_send_number: NotRequired[int]
    witness_channel_id: NotRequired[str]


class RoutingResult(TypedDict):
    status: Literal["applied", "no_change", "not_submitted", "unknown"]
    route_id: str
    before: Destination | None
    current: Destination | None
    request_id: str | None
    error: str | None


@dataclass
class _Route:
    channel_id: str
    kind: RouteKind
    number: int | None
    track: str
    slot: int

    @property
    def id(self) -> str:
        return f"{self.channel_id}/{self.kind}" + (f"/{self.number}" if self.number else "")

    def wire(self, project: "Project") -> str:
        return (f"expected_pid={project.pid}:expected_active_root={project.root}:track_id={self.track}"
                f":route={self.kind}:slot={self.slot}")


def _route(project: "Project", channel_id: str, kind: RouteKind, number: int | None) -> _Route:
    prefix = f"{project.id}."
    track = channel_id.removeprefix(prefix)
    match = re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}-([1-9][0-9]{0,9})", track)
    if not channel_id.startswith(prefix) or not match or int(match[1]) > 0xffffffff:
        raise BridgeError("Use a channel ID from this project's mixer_state.")
    if kind not in ("input", "output", "send"):
        raise BridgeError("Use input, output or send for the mixer route.")
    if kind == "send":
        from .sends import check_send_number
        check_send_number(number, error=BridgeError)  # R1-C1: the bound host's send count, not a client 8
    if kind != "send" and number is not None:
        raise BridgeError("Only send routes have a send number.")
    return _Route(channel_id, kind, number, track, number - 1 if number else 0)


@dataclass
class _Observation:
    state: RoutingState
    key: str = ""
    current: int | None = None
    tree: str = ""
    # Choice ID -> integer destination and exact native menu path.
    targets: dict[str, tuple[int, str]] = field(default_factory=dict)
    full_tree: bool = False


def _integer(value: object) -> bool:
    return type(value) is int and -2**31 <= value < 2**31


def _observe(session: MailboxSession, project: "Project", route: _Route,
             prepare: bool = False, checkpoint: Callable[[], None] | None = None) -> _Observation:
    if prepare and route.kind == "send" and "guarded_send_menu_v1" not in getattr(project, "capabilities", ()):
        # Legacy Cubase 15 bridges can redirect a send as a side effect of
        # preparing a missing destination. Never refresh an occupied legacy
        # send speculatively. Keep its observed route and normal CAS choices.
        passive = _observe(session, project, route, False, checkpoint)
        if passive.current != 0:
            passive.state.update(refresh_deferred="legacy_occupied_send", menu_prepared=False)
            if passive.state["menu"] == "complete":
                passive.state["menu"] = "incomplete"
            return passive
    action = "prepare" if prepare else "inspect"
    frame = session.call(f"{action}_mixer_routing_destinations:{route.wire(project)}",
                         writes=prepare, checkpoint=checkpoint)
    deferred = (prepare and route.kind == "send" and frame.get("guarded_send_menu_v1") is True
                and frame.get("menu_preparation_called") is False and bool(frame.get("refresh_deferred")))
    if (frame.get("ok") is not True or frame.get("pid") != project.pid or frame.get("thread") != project.thread
            or frame.get("build_id", project.build_id) != project.build_id
            or frame.get("active_root") != project.root or frame.get("track_id") != route.track
            or frame.get("route") != route.kind or type(frame.get("slot")) is not int or frame["slot"] != route.slot
            or frame.get("read_only") is not (not prepare) or frame.get("UI_cache_preparation_requested") is not prepare
            or frame.get("routing_setter_called") is not False or frame.get("project_writes") != 0
            or frame.get("same_route_owner_verified", frame.get("same_project_and_history_verified")) is not True
            or prepare and ((not deferred and frame.get("menu_preparation_called") is not True)
                            or frame.get("controlled_project_state_unchanged") is not True
                            or (frame.get("same_route_owner_verified") is not True
                                and frame.get("known_MIDI_payload_snapshot_unchanged") is not True))):
        detail = frame.get("preparation_error") or frame.get("error") or "route identity or postconditions changed"
        raise BridgeError(f"Cubase could not verify this routing observation: {detail}.",
                          outcome="unknown" if prepare and (frame.get("menu_preparation_called") is not False
                                           or frame.get("send_witness_called") and not frame.get("send_witness_stable"))
                          else "not_submitted",
                          request_id=frame.get("id"))
    state = RoutingState(channel_id=route.channel_id, route_id=route.id, route=route.kind, send_number=route.number,
                         current=None, menu="unavailable", choices=[], menu_prepared=prepare and not deferred)
    if deferred:
        state["refresh_deferred"] = str(frame["refresh_deferred"])
        if type(slot := frame.get("send_witness_slot")) is int and slot >= 0:
            state["witness_send_number"] = slot + 1
            if type(serial := frame.get("witness_channel_serial")) is int and serial > 0:
                state["witness_channel_id"] = route.channel_id.rsplit("-", 1)[0] + "-" + str(serial)
    if frame.get("id") is not None:
        state["menu_request_id"] = str(frame["id"])
    rows = frame.get("parameters")
    if not isinstance(rows, list) or any(not isinstance(row, dict) for row in rows):
        raise BridgeError("Cubase returned an unreadable destination list.")
    typed = [row for row in rows if row.get("typed_binding_role_verified") is True]
    if len(typed) != 1:
        return _Observation(state)
    row = typed[0]
    key, current, name = row.get("key"), row.get("native_current_id"), row.get("current_display")
    valid_key = (isinstance(key, str) and
                 (key.startswith(f"Sends[{route.slot}]:") if route.kind == "send" else key == route.kind + "Bus"))
    if (not valid_key or row.get("formal_provider_acquired") is not True or row.get("binding_and_cache_stable") is not True
            or not _integer(current) or not isinstance(name, str)):
        return _Observation(state)
    scope = f"{route.id}/{key}/"
    state["current"] = Destination(id=scope + str(current), name=name)
    state["menu"] = "unprepared" if row.get("cache_prepared") is False else "incomplete"
    observed = _Observation(state, key, current)
    tree, options = row.get("option_tree_token"), row.get("options")
    if (row.get("cache_available") is not True or row.get("native_ID_mode") is not True
            or not isinstance(tree, str) or not re.fullmatch("[0-9a-f]{16}", tree) or not isinstance(options, list)):
        return observed
    names = {}
    selectable = []
    observed.tree = tree
    observed.full_tree = row.get("cache_truncated") is False
    complete = not deferred and frame.get("enumeration_complete") is True and observed.full_tree
    # The cached target slot alone owns its choice IDs. The witness can
    # eliminate stale choices. It must never create an assignment token.
    live_ids = frame.get("witness_selectable_ids") if deferred else None
    for opt in options:
        path = opt.get("path") if isinstance(opt, dict) else None
        if (not isinstance(path, list) or not 1 <= len(path) <= 64
                or any(type(index) is not int or not 0 <= index < 65536 for index in path)
                or tuple(path) in names):
            observed.targets.clear()
            return observed
        name = opt.get("display_name")
        names[tuple(path)] = name
        if opt.get("native_menu_predicates_verified") is not True:
            complete = False
            continue
        if opt.get("selectable") is not True:
            continue
        native_id = opt.get("native_id")
        if not _integer(native_id) or not isinstance(name, str):
            complete = False
            continue
        if live_ids and native_id not in live_ids:
            continue
        selectable.append((path, native_id, name))
    for path, native_id, name in selectable:
        destination = scope + str(native_id)
        native_path = ".".join(map(str, path))
        choice = sha256(f"{destination}/{tree}/{native_path}".encode()).hexdigest()
        observed.targets[choice] = (native_id, native_path)
        groups = [group for i in range(1, len(path)) if isinstance(group := names.get(tuple(path[:i])), str)]
        state["choices"].append(RoutingChoice(id=choice, destination_id=destination, name=name, groups=groups))
    state["menu"] = "complete" if complete else "incomplete"
    return observed


def read_routing(session: MailboxSession, project: "Project", channel_id: str, route: RouteKind,
                 send_number: int | None = None, prepare_choices: bool = False,
                 checkpoint: Callable[[], None] | None = None) -> RoutingState:
    """Read the current route. Preparing choices rebuilds Cubase's transient destination menu."""
    return _observe(session, project, _route(project, channel_id, route, send_number), prepare_choices, checkpoint).state


def prepare_assignment(session, project, channel_id, kind, send_number, checkpoint):
    """Keep the native menu tree and integer choices local to a single assignment."""
    return _observe(session, project, _route(project, channel_id, kind, send_number), True, checkpoint)


def set_routing_destination(session: MailboxSession, project: "Project", route_id: str, expected_destination_id: str,
                            choice_id: str, checkpoint: Callable[[], None] | None = None, *,
                            prepared: _Observation | None = None) -> RoutingResult:
    """Assign one returned choice against the observed current destination and reread that route."""
    result = RoutingResult(status="not_submitted", route_id=route_id, before=None, current=None, request_id=None, error=None)
    try:
        parts = route_id.split("/")
        if len(parts) == 2 and parts[1] in ("input", "output"):
            route = _route(project, parts[0], parts[1], None)
        elif len(parts) == 3 and parts[1] == "send" and re.fullmatch("[1-9][0-9]?", parts[2]):
            route = _route(project, parts[0], "send", int(parts[2]))
        else:
            raise BridgeError("Use a route ID from a routing observation.")
        # Native assignment checks the ID, exact tree and path again at
        # dispatch. Use only the complete preparation of this very call.
        if (prepared is not None and prepared.full_tree and prepared.state.get("route_id") == route.id
                and prepared.state.get("menu_prepared") is True and prepared.state.get("menu") == "complete"
                and not prepared.state.get("refresh_deferred")):
            before = prepared
        else:
            before = _observe(session, project, route)
        current = before.state["current"]
        result["before"] = result["current"] = current
        if current is None or current["id"] != expected_destination_id:
            raise BridgeError("The route's current destination differs from the expected destination. Read its choices again.")
        if not before.targets or choice_id not in before.targets:
            raise BridgeError("The chosen destination is absent from the current menu. Read or prepare its choices again.")
        target, path = before.targets[choice_id]
        if target == before.current:
            result["status"] = "no_change"
            return result
        if not before.full_tree:
            raise BridgeError("Cubase did not return an untruncated routing menu.")
        result["original_destination_restorable"] = sum(v[0] == before.current for v in before.targets.values()) == 1
        wire = (f"assign_mixer_routing_destination:{route.wire(project)}:expected_id={before.current}"
                f":target_id={target}:expected_tree={before.tree}:option_path={path}")
        reply = session.call(wire, writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result["error"] = str(exc)
        if exc.outcome != "unknown":
            return result
        result["status"] = "unknown"
        result["request_id"] = str(exc.request_id) if exc.request_id is not None else None
        reply = {}
    else:
        result["request_id"] = str(reply["id"]) if type(reply.get("id")) is int else None
        reason = reply.get("error")
        if (reply.get("ok") is False and reply.get("submitted") is not True and isinstance(reason, str)
                and (reason.endswith("_no_setter") or reason == "finish_pending_receipts_before_routing_assignment")):
            result["error"] = reason
            result["current"] = None  # A concurrent edit may have caused the native refusal.
            return result
        result["status"] = "unknown"
    result["current"] = None
    try:
        after = _observe(session, project, route)
        result["current"] = after.state["current"]
    except BridgeError as exc:
        result["error"] = f"The assignment outcome is unknown. Independent routing read failed: {exc}"
        return result
    before_row, after_row = reply.get("before"), reply.get("after")
    if "owner_history_unchanged" in reply:
        result["owner_history_unchanged"] = reply.get("owner_history_unchanged")
    if type(reply.get("original_destination_restorable")) is bool:
        result["original_destination_restorable"] = reply["original_destination_restorable"]
    if (reply.get("ok") is True and reply.get("submitted") is True and reply.get("formal_integer_setter_called") is True
            and (reply.get("same_route_owner_verified") is True or
                 ("same_route_owner_verified" not in reply and reply.get("owner_history_unchanged") is True
                  and reply.get("known_MIDI_unchanged") is True))
            and reply.get("pid") == project.pid and reply.get("thread") == project.thread and result["request_id"]
            and all(_integer(reply.get(k)) for k in ("expected_before_ID", "requested_ID", "actual_accepted_ID"))
            and reply["expected_before_ID"] == before.current and reply["requested_ID"] == reply["actual_accepted_ID"] == target
            and isinstance(before_row, dict) and isinstance(after_row, dict) and before_row.get("option_tree_token") == before.tree
            and before_row.get("key") == after_row.get("key") == after.key == before.key
            and before_row.get("native_current_id") == before.current and after_row.get("native_current_id") == after.current == target):
        result["status"] = "applied"
    elif not result["error"]:
        result["error"] = reply.get("error") or "The assignment and independent routing read did not confirm the same destination."
    return result
