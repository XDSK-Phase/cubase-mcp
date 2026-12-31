"""Current insert slots, exact SDK parameter pages, and verified empty-slot loading."""

from __future__ import annotations

from collections import defaultdict
from collections.abc import Callable
import os
from pathlib import Path
import re
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict
from xml.etree import ElementTree

from . import batch_scope, transaction
from .mailbox import BridgeError, MailboxSession
from .mixer import MixerChannel, MixerState, _NATIVE_ID, read_mixer_state

if TYPE_CHECKING:
    from .host import Project


_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_RECEIPT = re.compile(r"([1-9a-f][0-9a-f]{0,15})-([1-9][0-9]{0,19})")
_CID = re.compile(r"[0-9A-F]{32}")
_INSERT_SLOTS = 16
_SELECTOR_CHANNELS = 8  # Return to the UI between packets. No plug-in pages in these packets.
_GROUP_CHANNELS = 5  # 5 x 16 x 64 fits the scope reader's 5200-unit budget.
_MAX_CACHE_BYTES = 16 * 1024 * 1024
_INSERT_PREFLIGHT_FAILURES = frozenset((
    "invalid_plugin_request", "plugin_receipt_capacity_reached", "stale_session_track_id",
    "no_current_project_identity", "track_no_longer_present", "channel_identity_unavailable",
    "plugin_journal_unavailable", "plugin_journal_commit_failed", "project_or_channel_changed",
    "invalid_slot_or_cid", "unsupported_effect_type_parameter", "plugin_selection_service_unavailable",
    "require_empty_insert_slot",
))


class InsertSlot(TypedDict):
    slot_index: int
    state: Literal["empty", "occupied", "unknown"]
    name: str | None
    plugin_id: str | None


class ChannelInserts(TypedDict):
    channel_id: str
    channel_name: str | None
    slots: list[InsertSlot]
    complete: bool


class InsertSlots(TypedDict):
    project_id: str
    complete: bool
    channels: list[ChannelInserts]
    source: Literal["native_insert_effect_selectors"]


class PluginParameter(TypedDict):
    index: int
    parameter_id: int
    title: str | None
    units: str | None
    step_count: int
    normalized: float
    default_normalized: float | None
    can_automate: bool
    read_only: bool
    hidden: bool
    unit_id: NotRequired[int]
    unit_name: NotRequired[str]
    parameter_error: NotRequired[str]
    normalized_source: NotRequired[str]
    normalized_source_index: NotRequired[int]


class PluginParameters(TypedDict):
    plugin_id: str
    parameter_count: int
    offset: int
    next_offset: int | None
    parameters: list[PluginParameter]
    skipped_rows: NotRequired[int]
    unreadable_parameter_rows: NotRequired[list[int]]
    duplicate_parameter_ids: NotRequired[list[int]]


class CatalogEffect(TypedDict):
    name: str
    vendor: str
    class_id: str
    load_candidate: bool


class PluginCatalog(TypedDict):
    source: Literal["cubase_vst3_scan_cache"]
    blocklist_available: bool
    total_matches: int
    next_offset: int | None
    effects: list[CatalogEffect]


class PluginInsertResult(TypedDict):
    channel_id: str
    slot_index: int
    class_id: str
    status: Literal["applied", "incomplete"]
    outcome: Literal["not_submitted", "unknown", "applied_pending", "retained"]
    receipt: NotRequired[str]
    insert_request_id: NotRequired[str]
    retain_request_id: NotRequired[str]
    receipt_released: NotRequired[bool]
    error: NotRequired[str]


def _handle(value: object) -> bool:
    return isinstance(value, str) and _HANDLE.fullmatch(value) is not None


def _integer(value: object, lo: int, hi: int) -> bool:
    return type(value) is int and lo <= value <= hi


def _normalized(value: object) -> bool:
    return type(value) in (int, float) and 0 <= value <= 1


def _channel_address(project: Project, channel_id: str) -> tuple[str, int]:
    prefix = f"{project.id}."
    native = channel_id[len(prefix):] if isinstance(channel_id, str) and channel_id.startswith(prefix) else ""
    match = _NATIVE_ID.fullmatch(native)
    if match is None or int(match[1]) > 0xffff_ffff:
        raise ValueError("Pass a current mixer channel ID from mixer_state.")
    return native, int(match[1])


def _plugin_address(project: Project, plugin_id: str) -> tuple[str, int, str, str]:
    if not isinstance(plugin_id, str):
        raise ValueError("Pass a current insert plugin_id from plugins_read_slots.")
    channel_id, separator, selector = plugin_id.partition(".insert.")
    match = re.fullmatch(r"([0-9]|1[0-5])\.([1-9a-f][0-9a-f]{0,15})\.([1-9a-f][0-9a-f]{0,15})", selector)
    if not separator or match is None:
        raise ValueError("Pass a current insert plugin_id from plugins_read_slots.")
    native, _ = _channel_address(project, channel_id)
    return native, int(match[1]), match[2], match[3]


MODULATOR_SLOT = 200        # the bridge counts the modulator slots of a channel from here


def _sidechain_address(project: Project, plugin_id: str) -> tuple[str, int, str, str]:
    """Cubase 16: the receiver of a side-chain is an insert or a track modulator (Envelope Follower, Sample & Hold, ModScripter)."""
    if not isinstance(plugin_id, str) or ".modulator." not in plugin_id:
        return _plugin_address(project, plugin_id)
    channel_id, _, selector = plugin_id.partition(".modulator.")
    match = re.fullmatch(r"([0-9]|1[0-5])\.([1-9a-f][0-9a-f]{0,15})\.([1-9a-f][0-9a-f]{0,15})", selector)
    if match is None:
        raise ValueError("Pass a current modulator plugin_id from mixer_read(channel, fields=['modulators']).")
    native, _ = _channel_address(project, channel_id)
    return native, MODULATOR_SLOT + int(match[1]), match[2], match[3]


PluginSection = Literal["Inserts", "Instrument", "Strips", "Modulators"]


def _parameter_address(project: Project, plugin_id: str) -> tuple[str, PluginSection, int, str, str]:
    if isinstance(plugin_id, str) and ".strip." in plugin_id:
        # Channel Strip module ids (<channel>.strip.<slot 0..5>.<node>.<controller>) from channel_strip_read.
        channel_id, _, selector = plugin_id.partition(".strip.")
        fields = selector.split(".")
        if len(fields) != 3 or fields[0] not in "012345" or len(fields[0]) != 1 or not all(_handle(t) for t in fields[1:]):
            raise ValueError("Pass a current Channel Strip plugin_id from channel_strip_read.")
        native, _ = _channel_address(project, channel_id)
        return native, "Strips", int(fields[0]), fields[1], fields[2]
    if isinstance(plugin_id, str) and ".modulator." in plugin_id:
        # Cubase 16 track modulators (<channel>.modulator.<slot>.<node>.<controller>) from mixer_read(fields=['modulators']).
        channel_id, _, selector = plugin_id.partition(".modulator.")
        fields = selector.split(".")
        if len(fields) != 3 or not re.fullmatch("[0-9]|1[0-5]", fields[0]) or not all(_handle(t) for t in fields[1:]):
            raise ValueError("Pass a current modulator plugin_id from mixer_read(channel, fields=['modulators']) on Cubase 16.")
        if not (project.supports("modulator_parameters_v1") or project.supports("modulator_parameters_read_v1")):
            raise ValueError("This bridge does not serve the parameters of a modulator yet: set them by hand in Cubase's Modulators section. cubase_status.modulators lists what else is closed. Nothing was sent.")
        native, _ = _channel_address(project, channel_id)
        return native, "Modulators", int(fields[0]), fields[1], fields[2]
    if isinstance(plugin_id, str) and ".instrument." in plugin_id:
        channel_id, _, selector = plugin_id.partition(".instrument.")
        fields = selector.split(".")
        if len(fields) != 3 or fields[0] != "0" or not all(_handle(token) for token in fields[1:]):
            raise ValueError("Pass a current instrument plugin_id from plugins_read_slots.")
        native, _ = _channel_address(project, channel_id)
        return native, "Instrument", 0, fields[1], fields[2]
    native, slot, node, controller = _plugin_address(project, plugin_id)
    return native, "Inserts", slot, node, controller


def _selectors_wire(serial: int | list[int], indexes: range | tuple[int, ...]) -> str:
    names = ",".join(f"inserts_slot{index + 1}_effectType" for index in indexes)
    target = "serials=" + ",".join(map(str, serial)) if isinstance(serial, list) else f"serial={serial}"
    return f"inspect_mixer_scopes:{target}:channel=1:names={names}"


def _slot_selectors(session: MailboxSession, serial: int, indexes: range | tuple[int, ...]) -> dict[int, dict]:
    return _parse_selectors(session.call(_selectors_wire(serial, indexes)), serial, indexes)


def _parse_selectors(reply: dict, serial: int, indexes: range | tuple[int, ...]) -> dict[int, dict]:
    rows = _scope_rows(reply)
    if len(rows) != 1:
        raise BridgeError(f"Cubase did not return one insert scope for channel {serial}.", request_id=reply.get("id"))
    return _channel_selectors(rows[0], serial, indexes, reply.get("id"))


def _scope_rows(reply: dict) -> list[dict]:
    rows = reply.get("channels")
    if (reply.get("ok") is not True or reply.get("error") or reply.get("read_only") is not True
            or reply.get("truncated") is not False or reply.get("reply_truncated") or reply.get("host_fault")
            or reply.get("executed") in (False, "unknown") or not isinstance(rows, list)):
        detail = reply.get("error") or "incomplete or truncated scope"
        raise BridgeError(f"Cubase could not read insert scopes: {detail}.", request_id=reply.get("id"))
    return rows


def _channel_selectors(row: dict, serial: int, indexes: range | tuple[int, ...],
                       request_id: int | None) -> dict[int, dict]:
    # Direct keys avoid the generic scope walk's per-channel reply budget. Zero is
    # the selector's None value. The native loader also checks the slot's child count and CID.
    if (not isinstance(row, dict) or type(row.get("serial")) is not int or row["serial"] != serial
            or row.get("channel_only") is not True or not isinstance(row.get("channel_candidates"), list)):
        raise BridgeError(f"Incomplete or mismatched insert scope for channel {serial}.", request_id=request_id)
    values = row["channel_candidates"]
    result = {}
    seen, repeated = set(), set()
    for item in values:
        if not isinstance(item, dict):
            continue
        key, raw = item.get("key"), item.get("raw")
        match = re.fullmatch(r"inserts:slot([1-9]|1[0-6]):effectType", key) if isinstance(key, str) else None
        if not match:
            continue
        index = int(match[1]) - 1
        if index not in indexes:
            continue
        if index in seen:
            repeated.add(index)
        seen.add(index)
        if _normalized(raw):
            result[index] = item
    return {index: value for index, value in result.items() if index not in repeated}


def _check_scope_host(reply: dict, project: Project, request_id: int | None) -> None:
    if reply.get("host_fault") or reply.get("executed") == "unknown":
        raise BridgeError("Cubase reported a host fault or unknown execution during the insert inventory.",
                          request_id=request_id, outcome="unknown")
    for key, expected in (("pid", project.pid), ("thread", project.thread), ("active_root", project.root),
                          ("build_id", project.build_id), ("id", request_id)):
        if key in reply and reply[key] != expected:
            raise BridgeError("The Cubase project or request changed during the insert inventory.",
                              request_id=request_id)


def _selector_group(session: MailboxSession, project: Project, serials: list[int]) -> list[dict[int, dict]]:
    """One native mixer traversal. The host enumerates mixer order, not request order."""
    indexes = range(_INSERT_SLOTS)
    reply = session.call(_selectors_wire(serials, indexes), defer=False)
    rid = reply.get("id")
    _check_scope_host(reply, project, rid)
    rows = _scope_rows(reply)
    if reply.get("group_selected") is not True:
        raise BridgeError("Cubase did not confirm the requested mixer channel group.", request_id=rid)
    by_serial = {}
    for row in rows:
        serial = row.get("serial") if isinstance(row, dict) else None
        if type(serial) is not int or serial not in serials or serial in by_serial:
            raise BridgeError("Unexpected or duplicate mixer channel in the insert inventory.", request_id=rid)
        by_serial[serial] = _channel_selectors(row, serial, indexes, rid)
    if len(by_serial) != len(serials):
        raise BridgeError("Cubase omitted a mixer channel from the insert inventory.", request_id=rid)
    return [by_serial[serial] for serial in serials]


def _selector_packet(session: MailboxSession, project: Project,
                     channels: list[MixerChannel]) -> list[dict[int, dict]] | None:
    """One ordered selector vector. Only an explicit pre-dispatch refusal permits the old path."""
    indexes = range(_INSERT_SLOTS)
    serials = [_channel_address(project, ch["id"])[1] for ch in channels]
    wires = [_selectors_wire(serial, indexes) for serial in serials]
    reply = session.call(transaction.encode_read_batch(wires), defer=False)
    rid = reply.get("id")
    _check_scope_host(reply, project, rid)
    items = reply.get("items")
    if (reply.get("ok") is False and "read_batch" not in reply and items is None
            and not reply.get("run") and not reply.get("executed")
            and reply.get("error") in ("unsupported_operation",
                                      "read_batch_item_is_not_a_read_only_op_send_writes_in_a_transaction")):
        return None
    if (reply.get("read_batch") is not True or reply.get("read_only") is not True or reply.get("ok") is not True
            or reply.get("error") or reply.get("reply_truncated") or reply.get("truncated") or not isinstance(items, list)
            or len(items) != len(wires) or any(not isinstance(i, dict) for i in items)
            or any(reply.get(k, len(wires)) != len(wires) for k in ("count", "run", "ok_count"))):
        detail = reply.get("error") or "incomplete read batch"
        raise BridgeError(f"Cubase could not read the insert inventory: {detail}.", request_id=rid)
    # Validate the whole packet before issuing any more reads, including the optional controller identities.
    selectors = []
    for serial, item in zip(serials, items):
        _check_scope_host(item, project, rid)
        if (item.get("reply_truncated") is True and item.get("ok") is True
                and item.get("executed") is not False and not item.get("error")):
            # The bridge can replace an otherwise successful reply at its aggregate byte budget.
            selectors.append(None)
        else:
            selectors.append(_parse_selectors(item, serial, indexes))
    for i, values in enumerate(selectors):
        if values is None:
            single = session.call(wires[i], defer=False)
            _check_scope_host(single, project, single.get("id"))
            selectors[i] = _parse_selectors(single, serials[i], indexes)
    return selectors


@batch_scope.fresh_reads()
def strip_plugin_id(session: MailboxSession, project: Project, channel_id: str, slot: int) -> str | None:
    """plugin_id of the loaded Channel Strip module in `slot` (0..5), or None when the slot cannot be verified."""
    native, _ = _channel_address(project, channel_id)
    try:
        _, context = _parameter_page(session, project, native, slot, 0, 1, section="Strips")
    except BridgeError:
        return None
    return f"{channel_id}.strip.{slot}.{context['node_identity_token']}.{context['controller_identity_token']}"


def _parameter_page(session: MailboxSession, project: Project, native: str, slot: int,
                    offset: int, limit: int, *, section: PluginSection = "Inserts") -> tuple[dict, dict]:
    reply = session.call(_page_wire(native, slot, offset, limit, section))
    return _checked_session_page(session, reply, project, native, slot, section)


def _checked_session_page(session, reply, project, native, slot, section):
    if section == "Instrument" and getattr(type(session), "bound_project16", None) is not None:
        from .host16_session import Session16
        if isinstance(session, Session16):
            return _check_page(reply, project, native, slot, section, instrument16=True)
    return _check_page(reply, project, native, slot, section)


def _page_wire(native: str, slot: int, offset: int, limit: int, section: PluginSection = "Inserts") -> str:
    return (f"inspect_mixer_automation_parameter_bindings:{native}:section={section}:slot={slot}:child=0:"
            f"offset={offset}:limit={limit}:metadata_only=1")


def _check_page(reply: dict, project: Project, native: str, slot: int, section: PluginSection, *,
                instrument16: bool = False) -> tuple[dict, dict]:
    context = reply.get("context")
    instrument_source = ("memory_access_getter_0x2068d20_reproduced" if instrument16
                         else "formal_Instrument_receiver_standard_IEditController")
    expected = {"pid": project.pid, "project_root_token": project.root, "track_id": native,
                "section": section, "slot": slot, "child": 0}
    # R11 emits a placeholder at each SDK index but sets ok=false when one row is unreadable.
    # Only a fully bounded metadata-only page with both ownership checks below may use that fallback.
    partial = (reply.get("ok") is False and not reply.get("error") and isinstance(reply.get("parameters"), list)
               and any(isinstance(row, dict) and row.get("published_parameter_readable") is False
                       for row in reply["parameters"]))
    if ((reply.get("ok") is not True and not partial) or not isinstance(context, dict)
            or any(context.get(field) != value for field, value in expected.items())
            or any(reply.get(flag) is not True for flag in ("read_only_project", "metadata_only",
                                                           "controlled_page_state_unchanged", "project_root_unchanged"))
            or not _handle(context.get("node_identity_token")) or not _handle(context.get("controller_identity_token"))
            or reply.get("section") != section or reply.get("slot") != slot or reply.get("child") != 0
            or section == "Instrument" and context.get("controller_source") != instrument_source
            or instrument16 and (context.get("controller_wrapper") != "VstEditController"
                                 or context.get("plugin_kind") != "instrument"
                                 or context.get("same_instance_verified") is not True)):
        detail = reply.get("error") or "instance or controller identity unavailable"
        raise BridgeError(f"Cubase could not verify the {section} plugin and its controller: {detail}.", request_id=reply.get("id"))
    return reply, context


def _read_channel_inserts(session: MailboxSession, project: Project, channel: MixerChannel,
                          *, identities: bool = True, selectors: dict[int, dict] | None = None) -> ChannelInserts:
    channel_id = channel["id"]
    native, serial = _channel_address(project, channel_id)
    if selectors is None:
        selectors = _slot_selectors(session, serial, range(_INSERT_SLOTS))
    slots = []
    # g7: the identity pages of all occupied slots in ONE exchange (read_batch), not one exchange per slot.
    occupied = [i for i in range(_INSERT_SLOTS) if selectors and selectors.get(i) is not None and selectors[i]["raw"] != 0]
    pages: dict[int, dict] = {}
    if identities and len(occupied) > 1:
        from . import transaction as _txn
        try:
            _reply, items = _txn.read_items(session, [_page_wire(native, i, 0, 1) for i in occupied])
        except BridgeError:
            items = None
        if items is not None:
            pages = {i: r for i, r in zip(occupied, items) if isinstance(r, dict)}
    for index in range(_INSERT_SLOTS) if selectors else ():
        row = selectors.get(index)
        state = "unknown" if row is None else "empty" if row["raw"] == 0 else "occupied"
        name, plugin_id = None, None
        if state == "occupied":
            title = row.get("display")
            if isinstance(title, str):
                name = title.strip() or None
        if identities and state == "occupied":
            try:
                if index in pages:
                    _, context = _check_page(pages[index], project, native, index, "Inserts")
                else:
                    _, context = _parameter_page(session, project, native, index, 0, 1)
            except BridgeError:
                pass
            else:
                plugin_id = (f"{channel_id}.insert.{index}.{context['node_identity_token']}."
                             f"{context['controller_identity_token']}")
        slots.append(InsertSlot(slot_index=index, state=state, name=name, plugin_id=plugin_id))
    return ChannelInserts(channel_id=channel_id, channel_name=channel["name"], slots=slots,
                          complete=len(selectors) == _INSERT_SLOTS)


@batch_scope.fresh_reads()
def read_insert_slots(session: MailboxSession, project: Project, channel_id: str | None = None, *,
                      initial_mixer: MixerState | None = None,
                      mixer_reader: Callable[[MailboxSession, Project], MixerState] | None = None) -> InsertSlots:
    if channel_id is not None:
        _channel_address(project, channel_id)
    reader = mixer_reader or read_mixer_state
    mixer = initial_mixer if initial_mixer is not None else reader(session, project)
    selected = [channel for channel in mixer["channels"] if channel_id is None or channel["id"] == channel_id]
    if channel_id is not None and not selected:
        raise BridgeError("The mixer channel is stale or unavailable. Refresh mixer_state.")
    grouped = len(selected) > 1 and "mixer_serial_groups_v1" in project.capabilities
    if grouped:
        serials = [_channel_address(project, ch["id"])[1] for ch in selected]
        if len(set(serials)) != len(serials):
            raise BridgeError("Cubase returned duplicate mixer channel serials. Refresh mixer_state.")
    batched = (not grouped and len(selected) > 1 and transaction.READ_BATCH
               and "read_batch" in (getattr(session, "capabilities", None) or ())
               and transaction.read_batchable("inspect_mixer_scopes"))
    records = []
    width = _GROUP_CHANNELS if grouped else _SELECTOR_CHANNELS
    for start in range(0, len(selected), width):
        group = selected[start:start + width]
        packets = None
        if grouped and len(group) > 1:
            packets = _selector_group(session, project, serials[start:start + width])
        elif batched and len(group) > 1:
            packets = _selector_packet(session, project, group)
            batched = packets is not None
        for index, channel in enumerate(group):
            records.append(_read_channel_inserts(session, project, channel,
                                                  selectors=packets[index] if packets is not None else None))
    closing = reader(session, project)
    opening_ids = {row["id"] for row in mixer["channels"]}
    closing_ids = {row["id"] for row in closing["channels"]}
    if (channel_id is None and opening_ids != closing_ids) or (channel_id is not None and channel_id not in closing_ids):
        raise BridgeError("The current mixer channel identities changed during the insert inventory.")
    complete = (channel_id is not None or mixer["complete"] and closing["complete"]) and all(row["complete"] for row in records)
    return InsertSlots(project_id=project.id, complete=complete, channels=records, source="native_insert_effect_selectors")


@batch_scope.fresh_reads()
def read_plugin_parameters(session: MailboxSession, project: Project, plugin_id: str,
                           offset: int = 0, limit: int = 32) -> PluginParameters:
    if not _integer(offset, 0, 65536) or not _integer(limit, 1, 256):
        raise ValueError("Use an offset from 0 to 65536 and a page size from 1 to 256.")
    native, section, slot, node, controller = _parameter_address(project, plugin_id)
    reply, context = _parameter_page(session, project, native, slot, offset, limit, section=section)
    return _parameters_from_page(reply, context, plugin_id, offset, limit, node, controller)


@batch_scope.fresh_reads()
def read_plugin_parameter_pages(session: MailboxSession, project: Project, plugin_id: str,
                                offsets: list[int], limit: int = 256) -> list[PluginParameters]:
    """d53c (HALion 7: 9,793 parameters, ~70 ms native per page whatever its size, 256 rows at most): several pages in
    ONE exchange (read_batch), each checked exactly as read_plugin_parameters checks one; page by page otherwise."""
    if not offsets:
        return []
    if not _integer(limit, 1, 256) or not all(_integer(o, 0, 65536) for o in offsets):
        raise ValueError("Use offsets from 0 to 65536 and a page size from 1 to 256.")
    native, section, slot, node, controller = _parameter_address(project, plugin_id)
    items = None
    if len(offsets) > 1:
        from . import transaction as _txn
        _reply, items = _txn.read_items(session, [_page_wire(native, slot, o, limit, section) for o in offsets])
    if items is None:
        return [read_plugin_parameters(session, project, plugin_id, o, limit) for o in offsets]
    pages = []
    for o, item in zip(offsets, items):
        reply, context = _checked_session_page(session, item if isinstance(item, dict) else {}, project, native, slot, section)
        pages.append(_parameters_from_page(reply, context, plugin_id, o, limit, node, controller))
    return pages


def _parameters_from_page(reply: dict, context: dict, plugin_id: str, offset: int, limit: int,
                          node: str, controller: str) -> PluginParameters:
    if context["node_identity_token"] != node or context["controller_identity_token"] != controller:
        raise BridgeError("The plugin instance changed. Refresh plugins_read_slots.", request_id=reply.get("id"))
    count, rows = reply.get("reported_parameter_count"), reply.get("parameters")
    # Session16._bindings sends a compact list and SDK indexes under
    # unreadable_rows. RC8 also understands placeholder rows on 15.
    compact16 = "unreadable_rows" in reply
    declared = reply.get("unreadable_parameter_rows", reply.get("unreadable_rows", []))
    if compact16:
        gaps = reply["unreadable_rows"]
        if not isinstance(gaps, list) or any(type(i) is not int for i in gaps) or gaps != declared:
            raise BridgeError("Cubase returned conflicting parameter gaps.", request_id=reply.get("id"))
    if (not _integer(count, 0, 65536) or context.get("reported_parameter_count") != count
            or reply.get("offset") != offset or not isinstance(rows, list) or any(r is None for r in rows)
            or not isinstance(declared, list)
            or not all(_integer(i, offset, min(offset + limit, count) - 1) for i in declared)
            or sorted(set(declared)) != declared
            or compact16 and len(rows) + len(declared) != max(0, min(count - offset, limit))
            or not _integer(reply.get("skipped_rows", len(declared)), len(declared), len(declared))):
        raise BridgeError("Cubase returned an incomplete plugin parameter page.", request_id=reply.get("id"))
    end = offset + max(0, min(count - offset, limit))
    if reply.get("has_more") is not (end < count):
        raise BridgeError("Cubase returned inconsistent parameter pagination.", request_id=reply.get("id"))
    parameters: list[PluginParameter] = []
    ids: dict[int, PluginParameter] = {}
    duplicates = set()
    holes = set(declared)
    cursor = iter(rows)
    row = next(cursor, None)
    for index in range(offset, end):
        if index in holes and (row is None or isinstance(row, dict) and row.get("sdk_index") != index):
            continue
        if (not isinstance(row, dict) or not _integer(row.get("sdk_index"), index, index)
                or type(row.get("published_parameter_readable")) is not bool):
            raise BridgeError("Cubase returned an invalid SDK parameter position.", request_id=reply.get("id"))
        if not row["published_parameter_readable"]:
            holes.add(index)
            row = next(cursor, None)
            continue
        if (index in holes or not _integer(row.get("parameter_id"), 0, 0xffff_ffff)
                or not _normalized(row.get("normalized")) or not _integer(row.get("step_count"), 0, 0x7fff_ffff)
                or any(type(row.get(flag)) is not bool for flag in ("can_automate", "read_only", "hidden"))):
            raise BridgeError("Cubase returned an invalid SDK parameter identity or value.", request_id=reply.get("id"))
        p_row = PluginParameter(index=index, parameter_id=row["parameter_id"],
            title=row.get("title") if row.get("title_complete") is True and isinstance(row.get("title"), str) else None,
            units=row.get("units") if row.get("units_complete") is True and isinstance(row.get("units"), str) else None,
            step_count=row["step_count"], normalized=row["normalized"],
            default_normalized=row.get("default_normalized") if _normalized(row.get("default_normalized")) else None,
            can_automate=row["can_automate"], read_only=row["read_only"], hidden=row["hidden"])
        if type(row.get("unit_id")) is int:
            p_row["unit_id"] = row["unit_id"]
        pid = p_row["parameter_id"]
        if compact16 and row.get("normalized_source") == "shared_controller_id":
            p_row.update(normalized_source="shared_controller_id",
                         normalized_source_index=row["normalized_source_index"])
        if pid in ids:
            duplicates.add(pid)
            ids[pid]["parameter_error"] = p_row["parameter_error"] = "duplicate_parameter_id_in_controller"
        ids[pid] = p_row
        parameters.append(p_row)
        row = next(cursor, None)
    if (row is not None or len(rows) not in (end - offset, len(parameters))
            or ((compact16 or "unreadable_parameter_rows" in reply) and sorted(holes) != declared)
            or ("skipped_rows" in reply and len(holes) != reply["skipped_rows"])):
        raise BridgeError("Cubase returned inconsistent parameter row coverage.", request_id=reply.get("id"))
    # A data parameter is no hole: its identity is known, only its value is no number.
    data = [d for d in reply.get("data_rows") or () if isinstance(d, dict) and d.get("sdk_index") in holes and _integer(d.get("parameter_id"), 0, 0xffff_ffff)]
    holes -= {d["sdk_index"] for d in data}
    result = PluginParameters(plugin_id=plugin_id, parameter_count=count, offset=offset,
                              next_offset=end if reply["has_more"] else None, parameters=parameters)
    if holes:
        result.update(skipped_rows=len(holes), unreadable_parameter_rows=sorted(holes))
    if data:
        result["data_parameters"] = [{"index": d["sdk_index"], "parameter_id": d["parameter_id"], "title": d.get("title"), "data": True} for d in data]
    if duplicates:
        result["duplicate_parameter_ids"] = sorted(duplicates)
    return result


class _ScanTree(ElementTree.TreeBuilder):
    def doctype(self, name, public_id, system_id):
        raise ValueError("Cubase's VST3 scan cache contains an unexpected document type.")


def _scan_file(path: Path, *, optional: bool = False) -> ElementTree.Element | None:
    try:
        with path.open("rb") as stream:
            before = os.fstat(stream.fileno())
            payload = stream.read(_MAX_CACHE_BYTES + 1)
            after = os.fstat(stream.fileno())
    except FileNotFoundError as exc:
        if optional:
            return None
        raise ValueError("Cubase's VST3 scan cache is unavailable.") from exc
    except OSError as exc:
        raise ValueError("Cubase's VST3 scan cache could not be opened.") from exc
    if len(payload) > _MAX_CACHE_BYTES or (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
        raise ValueError("Cubase's VST3 scan cache changed during reading or exceeded its supported size.")
    try:
        parsed = ElementTree.fromstring(payload, parser=ElementTree.XMLParser(target=_ScanTree()))
    except ElementTree.ParseError as exc:
        raise ValueError("Cubase's VST3 scan cache is unreadable.") from exc
    if parsed.tag != "plugins":
        raise ValueError("Cubase's VST3 scan cache has an unsupported layout.")
    return parsed


def _scan_cache(cache_dir: Path | None, *,
                kind: Literal["effect", "instrument"] = "effect",
                deferred_paths: dict[str, tuple[str, ...]] | None = None) -> tuple[list[CatalogEffect], bool]:
    return _catalog_family(kind, *_catalog_index(cache_dir), deferred_paths=deferred_paths)


def _catalog_roaming() -> Path:
    """Keep caller-selected profiles (including isolated runs). Resolve only missing APPDATA."""
    explicit = os.environ.get("APPDATA")
    if explicit:
        return Path(explicit)
    from ..system_paths import folder
    try:
        return folder("APPDATA")
    except ValueError:
        # Keep the legacy non-Windows / shell-unavailable layout where it exists.
        try:
            return Path.home() / "AppData" / "Roaming"
        except RuntimeError:
            raise ValueError("Could not locate the Cubase plug-in catalog. Supply APPDATA to this MCP session.") from None


def _catalog_index(cache_dir: Path | None):
    """Parse the scan once for both families. Class ambiguity is shared, loadability is per family."""
    if cache_dir is None:
        from .host_caps import active
        caps = active()  # R1-C1: the bound host's own scan cache (16 keeps its own under "Cubase 16_64")
        if not caps.prefs_dir:
            raise ValueError(caps.unmapped("preferences folder (VST3 scan cache)"))
        roaming = _catalog_roaming()
        cache_dir = roaming / "Steinberg" / caps.prefs_dir / "Cubase Pro VST3 Cache"
    cache = _scan_file(cache_dir / "vst3plugins.xml")
    blocklist = _scan_file(cache_dir / "vst3blocklist.xml", optional=True)
    blocked_paths = set() if blocklist is None else {_module_key(row.text or "") for row in blocklist.iter("path")}
    blocked_classes = set() if blocklist is None else {(row.text or "").strip().upper() for row in blocklist.iter("cid")}
    classes = defaultdict(dict)
    for plugin in cache.findall("plugin"):
        module = plugin.findtext("path", "").strip()
        if not module or not Path(module).is_absolute():
            continue
        module_key = _module_key(module)
        for item in plugin.findall("class"):
            cid = item.findtext("cid", "").strip().upper()
            if item.findtext("category") != "Audio Module Class" or not _CID.fullmatch(cid) or cid == "0" * 32:
                continue
            categories = set(item.findtext("subCategories", "").split("|"))
            instrument = "Instrument" in categories
            family = "instrument" if instrument else "effect" if "Fx" in categories else "other"
            name = item.findtext("name", "").strip()
            vendor = (item.findtext("vendor") or plugin.findtext("vendor", "")).strip()
            variants = classes[cid].setdefault(module_key, set())
            variants.add((module, name, vendor, family))
    return cache_dir, classes, blocked_paths, blocked_classes, blocklist is not None


def _catalog_family(kind, cache_dir, classes, blocked_paths, blocked_classes, has_blocklist, *, deferred_paths=None):
    entries = []
    for cid, modules in classes.items():
        variants = [row for rows in modules.values() for row in rows]
        eligible = (has_blocklist and len(modules) == 1 and all(row[3] == kind for row in variants)
                    and cid not in blocked_classes and next(iter(modules)) not in blocked_paths)
        for rows in modules.values():
            labels = sorted(row for row in rows if row[3] == kind and row[1])
            if not labels:
                continue
            _, name, vendor, _ = labels[0]
            # The private load resolver can defer file checks until after the name match.
            # Only an unambiguous class is eligible. Rows stay unavailable until checked.
            available = False
            if eligible:
                if deferred_paths is None:
                    available = any(Path(row[0]).exists() for row in labels)
                else:
                    deferred_paths[cid] = tuple(row[0] for row in labels)
            entries.append(CatalogEffect(name=name, vendor=vendor, class_id=cid, load_candidate=available))
    if kind == "effect":
        known = {row["class_id"] for row in entries} | set(classes)
        refused = STRIP_MODULE_CIDS | _INSERT_REFUSED
        entries = [row for row in entries if row["class_id"] not in refused]
        for name, cid in _builtin_effects(cache_dir.parent / "VstPlugInfoV4.xml"):
            if cid not in known and cid not in refused:
                known.add(cid)
                vendor = VST2_LIST_VENDOR if cid.startswith(_VST2_WRAPPED_PREFIX) else BUILTIN_VENDOR
                entries.append(CatalogEffect(name=name, vendor=vendor, class_id=cid,
                                            load_candidate=has_blocklist and cid not in blocked_classes))
    entries.sort(key=lambda row: (row["name"].casefold(), row["vendor"].casefold(), row["class_id"]))
    return entries, has_blocklist


def _search_key16(needle: str) -> str:
    from .host_caps import active
    caps = active()
    if not needle or caps.major != 16 or not caps.known:
        return ""
    # Same exact spelling fallback used when loading, including non-ASCII text.
    return "".join(c for c in needle if c.isalnum())


def search_both_catalogs(query: str, offset: int, limit: int, *, cache_dir: Path | None = None) -> dict:
    """One shared page. Keep the same family keys and class IDs as explicit searches."""
    if type(query) is not str or len(query) > 128 or not _integer(offset, 0, 100000) or not _integer(limit, 1, 200):
        raise ValueError("Use a search string of up to 128 characters and a page size from 1 to 200.")
    idx = _catalog_index(cache_dir)
    needle = query.strip().casefold()
    spelling = _search_key16(needle)
    found = []
    for kind in ("effect", "instrument"):
        entries, _ = _catalog_family(kind, *idx)
        for row in entries:
            name, vendor, cid = row["name"].casefold(), row["vendor"].casefold(), row["class_id"].casefold()
            same_name = spelling and spelling == "".join(c for c in name if c.isalnum())
            if needle in f"{name} {vendor} {cid}" or same_name:
                rank = (0 if needle in (name, cid) or same_name else 1 if name.startswith(needle)
                        else 2 if needle in name else 3)
                found.append(((rank, name, vendor, cid, kind), kind, row))
    found.sort(key=lambda item: item[0])
    end = offset + limit
    page = found[offset:end]
    return {"source": "cubase_vst3_scan_cache", "blocklist_available": idx[-1],
            "total_matches": len(found), "next_offset": end if end < len(found) else None,
            "effects": [row for _, family, row in page if family == "effect"],
            "instruments": [row for _, family, row in page if family == "instrument"]}


BUILTIN_VENDOR = "Steinberg (Cubase built-in)"
VST2_LIST_VENDOR = "VST 2 plug-in (from Cubase's plug-in list)"
_VST2_WRAPPED_PREFIX = "ABCDEF019182FAEB"   # Cubase's class-id prefix for VST 2 plug-ins (e.g. A.O.M. Cyclic Panner)
_BUILTIN_FLAGS = 11   # VstPlugInfoV4 flags of Cubase's own audio effects (third-party VST2 rows: 9, instruments: 13)

# Live d53b (Cubase 15, build 53; all 53 flags-11 ids loaded into an audio track's Insert slot 0): Cubase's own
# plug-in registry refuses these in an Insert slot (slot_compatible_registered_CID_required, nothing written). They
# are the Channel Strip modules (edit them with channel_strip_edit) and the Standard Panner; VstPlugInfoV4 lists
# them exactly like insert effects (same flags and busses), so they are named here. The insert versions of the same
# processors load: Compressor, VintageCompressor E0E5..., Tube Compressor 80BD..., StudioEQ, Limiter.
STRIP_MODULE_CIDS = frozenset({
    "12597CCB1D564942AEE0817D1223C384",  # Tape Saturation
    "0F8B309075D044C0846CF8C4F703DB14",  # Magneto II
    "59131618D1BA4F12BE0DC717C765F214",  # Tube Saturation
    "E022B5972163463CBA2036708D5AF5A5",  # Standard Compressor
    "464DF4539C164C03869900DF86BD887F",  # DeEsser
    "051F2973F3B0488895948E8F6D51461D",  # EnvelopeShaper
    "C3B0615A2A444991B423673DEE2379A7",  # Noise Gate
    "76005C045DD848B993D3F39249C470C9",  # Standard Limiter
    "C7357C68564844EE8DF77B6E303819E1",  # Brickwall Limiter
    "D5376CF1351C4E45B3170016D89E4D70",  # Maximizer
    "2CA7A4D872A14FDD99B4932F2FD98854",  # VintageCompressor (strip module)
    "7186B3CC877647BAADD5EAC0785001DF",  # Tube Compressor (strip module)
    "297BA567D83144E1AE921DEF07B41156",  # EQ (Channel Strip EQ)
    "44E1149EDB3E4387BDD827FEA3A39EE7",  # Standard Panner
})
_INSERT_REFUSED: set[str] = set()   # ids Cubase refused for an Insert slot in this process (same native answer)


def note_insert_refused(class_id: str) -> None:
    """Cubase refused this class id for an Insert slot (slot_compatible_registered_CID_required): stop listing it."""
    if isinstance(class_id, str) and _CID.fullmatch(class_id.upper()):
        _INSERT_REFUSED.add(class_id.upper())


def _builtin_effects(path: Path) -> list[tuple[str, str]]:
    """Blind d5 (52.1, 'RoomWorks'): Cubase's built-in effects (RoomWorks, StudioEQ, Compressor, ...) are not in the
    VST3 scan cache; Cubase lists them in VstPlugInfoV4.xml. Live d52: RoomWorks loads by this class id through
    insert_plugin (verified, retained). [(name, class_id)] of audio effects (>= 1 input bus, built-in flags)."""
    try:
        root = ElementTree.parse(path).getroot()
    except (OSError, ElementTree.ParseError):
        return []
    from .host_caps import active
    caps = active()
    v16 = caps.major == 16 and caps.known
    out, cold = [], {}
    for obj in root.iter("obj"):
        if obj.get("class") != "VstPlugInfo":
            continue
        vals = {c.get("name"): c.get("value") for c in obj if c.get("name")}
        cid, name = (vals.get("uid") or "").strip().upper(), (vals.get("name") or "").strip()
        try:
            inputs, flags = int(vals.get("Number of Input Busses") or 0), int(vals.get("Flags") or 0)
        except ValueError:
            continue
        if name and _CID.fullmatch(cid) and cid != "0" * 32 and inputs >= 1 and flags == _BUILTIN_FLAGS:
            out.append((name, cid))
        elif (v16 and name and _CID.fullmatch(cid) and cid != "0"*32
              and vals.get("Flags") == "0" and vals.get("Number of Input Busses") == "0"):
            # These two zeros are also found on modulators and controllers.
            # A cold row alone cannot say what kind of component it describes.
            cold.setdefault(cid, set()).add(name)
    if cold:
        out.extend(_cold_effects16(path.with_name("Cubase Pro Module Cache.xml"), cold))
    return out


def _cold_effects16(path, candidates):
    """Catalog hints only. The existing registry/slot path decides compatibility."""
    found = {}
    try:
        if path.stat().st_size > _MAX_CACHE_BYTES:
            return []
        for row in _module_classes(path):
            cid = row.get("CID", "").strip().upper()
            if cid not in candidates:
                continue
            tags = set(row.get("SubCategories", "").split("|"))
            name = row.get("Name", "").strip()
            valid = (row.get("Category") == "Audio Module Class" and "Fx" in tags
                     and not tags.intersection({"Instrument", "Modulator"})
                     and candidates[cid] == {name})
            if cid not in found or not valid:
                found[cid] = name if valid else None
    except (OSError, ValueError, ElementTree.ParseError):
        return []
    return [(name, cid) for cid, name in found.items() if name]


def _module_classes(path: Path):
    """The class rows of Cubase's "Module Cache.xml": {CID, Category, Name, SubCategories, ...} per class."""
    for values in ElementTree.parse(path).getroot().iter("member"):
        rows: dict[str, dict] = {}
        for cell in values:
            if match := re.fullmatch(r"Class (\d+) - (.+)", cell.get("name") or ""):
                rows.setdefault(match[1], {})[match[2]] = cell.get("value") or ""
        yield from rows.values()


class _Modulators(list):
    """The rows, and which of Cubase's two files they come from."""
    source, complete = "cubase_module_list", True


def modulator_list() -> list[tuple[str, str]]:
    """[(name, class_id)] of Cubase 16's track modulators, from the module list Cubase itself writes: sub-category Modulator, without the
    "... Controller" classes. VstPlugInfoV4.xml, the fallback, does not mark them and changes their flags once they were used. For names and
    hints only: whether a class is a modulator is decided by the bridge from Cubase's registry."""
    from .host_caps import active
    folder = _catalog_roaming() / "Steinberg" / active().prefs_dir
    found: dict[str, str] = {}
    try:
        for row in _module_classes(folder / "Cubase Pro Module Cache.xml"):
            cid, name = row.get("CID", "").strip().upper(), row.get("Name", "").strip()
            if (name and _CID.fullmatch(cid) and cid != "0" * 32 and row.get("Category") == "Audio Module Class"
                    and "Modulator" in row.get("SubCategories", "").split("|")):
                found[cid] = name
    except (OSError, ElementTree.ParseError):
        pass
    if found:
        return _Modulators(sorted(((name, cid) for cid, name in found.items()), key=lambda row: row[0].casefold()))
    out = _Modulators()
    out.source, out.complete = "VstPlugInfoV4.xml", False
    for obj in ElementTree.parse(folder / "VstPlugInfoV4.xml").getroot().iter("obj"):
        vals = {c.get("name"): c.get("value") for c in obj if c.get("name")} if obj.get("class") == "VstPlugInfo" else {}
        cid, name = (vals.get("uid") or "").strip().upper(), (vals.get("name") or "").strip()
        if name and _CID.fullmatch(cid) and cid != "0" * 32 and vals.get("Number of Output Busses") == "0":
            out.append((name, cid))
    return out


def modulator_hints() -> dict:
    """{class_id: settings and inputs} of Cubase's own modulators, from its program files. Hints for the caller, never a gate."""
    import json
    try:
        return json.loads((Path(__file__).resolve().parents[1] / "knowledge" / "modulators16.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def search_modulators(query: str = "", offset: int = 0, limit: int = 32) -> dict:
    if type(query) is not str or len(query) > 128 or not _integer(offset, 0, 100000) or not _integer(limit, 1, 200):
        raise ValueError("Use a search string of up to 128 characters and a page size from 1 to 200.")
    from .host16_plugin_reports import catalog_key
    try:
        rows = modulator_list()
    except (OSError, ElementTree.ParseError) as exc:
        raise BridgeError(f"Cubase's plug-in list could not be read ({exc}). plugin_load takes a modulator's name or class_id all the same.") from exc
    needle, source, only = catalog_key(query), getattr(rows, "source", "cubase_module_list"), getattr(rows, "complete", True)
    rows = [{"name": name, "class_id": cid} for name, cid in rows if needle in catalog_key(name) or query.strip().upper() == cid]
    out = {"source": source, "total_matches": len(rows), "next_offset": offset + limit if offset + limit < len(rows) else None,
           "modulators": rows[offset:offset + limit], "note": ("" if only else "This file does not mark modulators, so other plug-ins are listed too. ") + "Load one with plugin_load(kind='modulator', plugin=name) where cubase_status.modulators.load is open, else add it by hand in Cubase. A query for one name adds its settings."}
    exact = [row for row in rows if catalog_key(row["name"]) == needle or len(rows) == 1]
    hints = modulator_hints()
    if len(exact) == 1 and (known := (hints.get("modulators") or {}).get(exact[0]["class_id"])):
        out["settings_of"] = {**known, "source": hints.get("source")}
    return out


def _module_key(path: str) -> str:
    return path.replace("\\", "/").rstrip("/").casefold()


def search_plugin_catalog(query: str = "", offset: int = 0, limit: int = 32, *, cache_dir: Path | None = None) -> PluginCatalog:
    if type(query) is not str or len(query) > 128 or not _integer(offset, 0, 100000) or not _integer(limit, 1, 200):
        raise ValueError("Use a search string of up to 128 characters and a page size from 1 to 200.")
    effects, blocklist = _scan_cache(cache_dir)
    needle = query.casefold().strip()
    spelling = _search_key16(needle)
    matches = [row for row in effects if needle in f"{row['name']} {row['vendor']} {row['class_id']}".casefold()
               or (spelling and spelling == "".join(c for c in row["name"].casefold() if c.isalnum()))]
    return PluginCatalog(source="cubase_vst3_scan_cache", blocklist_available=blocklist,
                         total_matches=len(matches), next_offset=offset + limit if offset + limit < len(matches) else None,
                         effects=matches[offset:offset + limit])


def insert_plugin(session: MailboxSession, project: Project, channel_id: str, slot_index: int,
                  class_id: str, checkpoint: Callable[[], None] | None = None, *,
                  cache_dir: Path | None = None) -> PluginInsertResult:
    native, serial = _channel_address(project, channel_id)
    cid = class_id.upper() if isinstance(class_id, str) else ""
    if not _CID.fullmatch(cid) or cid == "0" * 32 or not _integer(slot_index, 0, _INSERT_SLOTS - 1):
        raise ValueError("Choose a VST3 effect class_id and an insert slot index from 0 to 15.")
    effects, _ = _scan_cache(cache_dir)
    if not any(row["class_id"] == cid and row["load_candidate"] for row in effects):
        raise ValueError("Choose an unblocked, unambiguous VST3 effect from search_plugin_catalog.")
    if channel_id not in {row["id"] for row in read_mixer_state(session, project)["channels"]}:
        raise BridgeError("The mixer channel is stale. Refresh mixer_state.")
    selectors = _slot_selectors(session, serial, (slot_index,))
    if slot_index not in selectors or selectors[slot_index]["raw"] != 0:
        raise BridgeError("Choose an observed empty insert slot from read_insert_slots.")
    result = PluginInsertResult(channel_id=channel_id, slot_index=slot_index, class_id=cid,
                                status="incomplete", outcome="not_submitted")
    try:
        original = session.call(f"insert_plugin:{native}:{slot_index}:{cid}", writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result["error"] = str(exc)
        if exc.request_id is not None:
            result["insert_request_id"] = str(exc.request_id)
        if exc.outcome == "unknown":
            result["outcome"] = "unknown"
        return result
    result["insert_request_id"] = str(original["id"])
    receipt = original.get("receipt")
    match = _RECEIPT.fullmatch(receipt) if isinstance(receipt, str) else None
    qualified = match is not None and match[1] == native.split("-", 1)[0] and int(match[2]) <= 0xffff_ffff_ffff_ffff
    if qualified:
        result["receipt"] = receipt
    if original.get("ok") is not True or original.get("changed") is not True or not qualified:
        reason = original.get("error")
        refused = (original.get("executed") is False or receipt is None and original.get("changed") is False
                   and isinstance(reason, str) and reason in _INSERT_PREFLIGHT_FAILURES)
        result["outcome"] = "not_submitted" if refused else "unknown"
        result["error"] = "Cubase did not confirm the requested VST3 insert. Read the current slot before continuing."
        return result

    result["outcome"] = "applied_pending"
    try:
        kept = session.call(f"retain_tool_plugin:{receipt}:{project.wire}", writes=True)
    except BridgeError as exc:
        result["error"] = "Cubase loaded the VST3 effect. Its finalization is unconfirmed."
        if exc.request_id is not None:
            result["retain_request_id"] = str(exc.request_id)
        return result
    result["retain_request_id"] = str(kept["id"])
    if kept.get("original_receipt") == receipt and kept.get("slot_index") == slot_index:
        if type(kept.get("receipt_released")) is bool:
            result["receipt_released"] = kept["receipt_released"]
    if (kept.get("ok") is not True or kept.get("original_receipt") != receipt or kept.get("slot_index") != slot_index
            or kept.get("receipt_released") is not True or kept.get("same_instance_present") is not True
            or kept.get("plugin_changed") is not False or kept.get("plugin_removed") is not False
            or kept.get("native_submit_called") is not False or kept.get("native_undo_called") is not False):
        result["error"] = "Cubase loaded the VST3 effect. Its finalization is unconfirmed."
        return result
    result.update(status="applied", outcome="retained")
    return result
