"""Read the current arrangement from the formal tree and qualified clip endpoints."""

from dataclasses import dataclass
from itertools import batched
from typing import TYPE_CHECKING, Literal, NotRequired, TypedDict

from . import part_bounds, transaction
from .audio_import import _geometry_projection, _path
from .mailbox import BridgeError, MailboxSession
from .music import Tick
from .timeline import _context, _endpoint, _number, _scalar

if TYPE_CHECKING:
    from .host import Project


ClipKind = Literal["midi_part", "audio_event", "audio_part"]
_CLIP_CLASSES = {"midi_part": "MMidiPartEvent", "audio_event": "MAudioEvent", "audio_part": "MAudioPartEvent"}
_NATIVE_PART_BATCH_SIZE = 8
_LEGACY_AUDIO_GRAPH_NODE_LIMIT = 512
_CONTEXT_READ_PAGE = 8  # bound work per host turn on the targeted fallback only


class ArrangementItem(TypedDict):
    id: str
    track_id: str
    name: str | None
    kind: ClipKind
    muted: NotRequired[bool | None]
    timing_status: Literal["verified", "partial", "unavailable"]
    timing_issue: NotRequired[str]
    time_base: NotRequired[str]
    contents_complete: NotRequired[bool]
    contents_issue: NotRequired[str]
    audio_part_events: NotRequired[list[dict]]
    native_bounds: NotRequired[dict]
    project_start_tick: NotRequired[Tick]
    project_end_tick: NotRequired[Tick]
    project_start_seconds: NotRequired[float]
    project_end_seconds: NotRequired[float]
    project_duration_seconds: NotRequired[float]


class ArrangementPage(TypedDict):
    project_id: str
    inventory_scope: Literal["direct_track_children"]
    track_tree_complete: bool
    inventory_issue: NotRequired[str]
    timing_complete: bool
    total_items: int | None
    unclassified_item_count: int | None
    next_offset: int | None
    items: list[ArrangementItem]


@dataclass(frozen=True)
class _Clip:
    ref: str
    track_ref: str
    name: str | None
    kind: ClipKind
    path: tuple[int, ...]

    @property
    def wire_path(self) -> str:
        return ".".join(map(str, self.path))


def _clip_kind(node: dict) -> ClipKind | None:
    identity = node.get("typed_content_identity")
    if not isinstance(identity, dict) or not isinstance(kind := identity.get("kind"), str):
        return None
    if (kind in _CLIP_CLASSES and node.get("formal_track_compatible") is False
            and node.get("native_concrete_class_verified") is True
            and node.get("native_concrete_class") == _CLIP_CLASSES[kind]
            and identity.get("generic_event_id") == node.get("event_ref")
            and identity.get("parent_event_ref") == node.get("parent_event_ref")):
        return kind
    return None


def _tree_nodes(frame: dict, project: "Project") -> list[dict] | None:
    from .host import HEX_HANDLE

    if (frame.get("pid") != project.pid or frame.get("thread") != project.thread
            or frame.get("expected_pid") != project.pid or frame.get("active_root") != project.root
            or frame.get("active_root_unchanged") is not True):
        return None
    nodes = frame.get("nodes")
    if (frame.get("ok") is not True or frame.get("read_only") is not True
            or frame.get("history_unchanged") is not True or frame.get("two_track_snapshots_stable") is not True
            or frame.get("formal_track_children_traversal_complete") is not True or not isinstance(nodes, list)
            or type(frame.get("node_count")) is not int or frame["node_count"] != len(nodes)):
        return None
    seen = set()
    for node in nodes:
        ref = node.get("event_ref") if isinstance(node, dict) else None
        if not isinstance(ref, str) or not HEX_HANDLE.fullmatch(ref) or ref in seen:
            return None
        seen.add(ref)
    return nodes


def _clip_inventory(nodes: list[dict], project: "Project", track_ids: list[str] | None) -> tuple[list[_Clip], int]:
    tracks = {node["event_ref"]: _path(node) for node in nodes if node.get("formal_track_compatible") is True}
    if track_ids is None:
        refs = tracks.keys()
    else:
        refs = {track_id[len(project.id) + 1:] for track_id in track_ids}
        if not refs <= tracks.keys():
            raise ValueError("Use current project track IDs from project_overview.")

    clips = []
    unclassified = 0
    for node in nodes:
        parent = node.get("parent_event_ref")
        if not isinstance(parent, str) or parent not in refs or node.get("formal_track_compatible") is True:
            continue
        path = _path(node)
        kind = _clip_kind(node)
        if not path or path[:-1] != tracks[parent] or kind is None:
            unclassified += 1
            continue
        name = node.get("name")
        clips.append(_Clip(node["event_ref"], parent, name if isinstance(name, str) else None, kind, path))
    return clips, unclassified


def _same_host(reply: dict, project: "Project") -> bool:
    return reply.get("pid") == project.pid and reply.get("thread") == project.thread


def _read(session: MailboxSession, command: str) -> dict:
    try:
        return session.call(command)
    except BridgeError:
        # A timing read can fail without invalidating the independent clip identity.
        return {}


def _part_rows(reply: dict, project: "Project", count: int) -> dict[str, dict]:
    rows = reply.get("parts")
    guarded = (reply.get("ok") is True
               or reply.get("ok") is False and reply.get("error") == "some_requested_Part_endpoint_claim_unverified")
    if (not guarded or not _same_host(reply, project) or reply.get("read_only") is not True
            or reply.get("expected_pid") != project.pid or reply.get("active_root_before") != project.root
            or reply.get("active_root_after") != project.root or reply.get("active_root_unchanged") is not True
            or reply.get("history_unchanged") is not True or reply.get("observation_scope") != "part_bounds"
            or reply.get("event_payload_observed") is not False or reply.get("part_count") != count
            or not isinstance(rows, list) or len(rows) != count):
        return {}
    by_path = {row["part_path"]: row for row in rows
               if isinstance(row, dict) and isinstance(row.get("part_path"), str)}
    return by_path if len(by_path) == count else {}


def _midi_timing(item: ArrangementItem, clip: _Clip, row: dict) -> None:
    if (row.get("part_id") == clip.ref and row.get("complete") is True
            and row.get("two_geometry_snapshots_stable") is True and row.get("observation_scope") == "part_bounds"
            and row.get("event_payload_observed") is False and row.get("events", False) is None):
        parent = _context(row.get("parent_context_for_Part"))
        if parent is not None:
            start_field, end_field = row.get("Part_start"), row.get("Part_end")
            start, end = _endpoint(start_field, parent.origin), _endpoint(end_field, parent.origin)
            if start is not None and end is not None and end >= start:
                item.update(timing_status="verified", project_start_tick=start, project_end_tick=end)
                # The same native mapper emits the inverse on the exact stored endpoints.
                seconds_start = _scalar(start_field.get("native_inverse_scalar"))
                seconds_end = _scalar(end_field.get("native_inverse_scalar"))
                if seconds_start is not None and seconds_end is not None and seconds_end >= seconds_start:
                    item.update(project_start_seconds=float(seconds_start), project_end_seconds=float(seconds_end))
                return
    item["timing_issue"] = "Cubase could not verify the MIDI Part's project bounds."


def _audio_geometry_rows(reply: dict, project: "Project", seed: _Clip) -> dict[str, dict]:
    event, rows = reply.get("event"), reply.get("all_Audio_events")
    if (reply.get("ok") is not True or not _same_host(reply, project) or reply.get("read_only") is not True
            or reply.get("two_complete_snapshots_stable") is not True or reply.get("serialization_called") is not False
            or not isinstance(event, dict) or event.get("event_id") != seed.ref
            or event.get("event_path") != list(seed.path) or not isinstance(rows, list)
            or reply.get("observed_Audio_events") != len(rows)):
        return {}
    by_id = {row["event_id"]: row for row in rows
             if isinstance(row, dict) and isinstance(row.get("event_id"), str)}
    return by_id if len(by_id) == len(rows) and by_id.get(seed.ref) == event else {}


def _audio_seconds(row: dict, clip: _Clip) -> tuple[float, float] | None:
    start, end = _number(row.get("project_start_seconds")), _number(row.get("project_end_seconds"))
    if (row.get("event_id") == clip.ref and row.get("event_path") == list(clip.path)
            and row.get("complete_known_payload") is True and row.get("geometry_read_eligible") is True
            and start is not None and end is not None and end > start):
        return float(start), float(end)
    return None


def _audio_start_length(reply: dict, project: "Project", clip: _Clip) -> tuple[float, float] | None:
    if (reply.get("ok") is not True or not _same_host(reply, project) or reply.get("read_only") is not True
            or reply.get("expected_pid") != project.pid or reply.get("active_root_unchanged") is not True
            or reply.get("history_unchanged") is not True or reply.get("two_comparisons_stable") is not True
            or reply.get("fresh_event_and_context_identity_unchanged") is not True
            or reply.get("event_token") != clip.ref or reply.get("event_path") != list(clip.path)):
        return None
    first, second = reply.get("first"), reply.get("second")
    if any(not isinstance(row, dict) or row.get("known") is not True or row.get("seconds_verified") is not True
           or row.get("getter_unit") != "seconds" for row in (first, second)):
        return None
    start = _scalar(second.get("formal_parent_start_raw"))
    duration = _scalar(second.get("formal_parent_length_raw"))
    if (start is not None and duration is not None and duration > 0
            and start == _scalar(first.get("formal_parent_start_raw"))
            and duration == _scalar(first.get("formal_parent_length_raw"))):
        return float(start), float(duration)
    return None


def _context_replies(session: MailboxSession, project: "Project", commands: list[str]):
    """Return answers in wire order. Each context row still has to verify identity and both reads."""
    batch = (transaction.READ_BATCH and "read_batch" in (getattr(session, "capabilities", ()) or ())
             and transaction.read_batchable("inspect_audio_event_context_comparison"))
    for group in batched(commands, _CONTEXT_READ_PAGE):
        if batch and len(group) > 1:
            try:
                envelope = session.call(transaction.encode_read_batch(list(group)), defer=False)
            except BridgeError:
                envelope = {}
            items = envelope.get("items")
            if (envelope.get("read_batch") is True and _same_host(envelope, project)
                    and isinstance(items, list) and len(items) == len(group)):
                for answer in items:
                    yield ({"pid": envelope["pid"], "thread": envelope["thread"], **answer}
                           if isinstance(answer, dict) else {})
                continue
            if envelope.get("read_batch") is True:
                # Do not substitute a new snapshot for a partial or wrong-host batch.
                yield from ({} for _ in group)
                continue
        for command in group:
            yield _read(session, command)


def _read_audio(session: MailboxSession, project: "Project", page: list[tuple[_Clip, ArrangementItem]],
                node_count: int, *, targeted_fallback: bool = True) -> None:
    rows = {}
    large = node_count > _LEGACY_AUDIO_GRAPH_NODE_LIMIT
    caps = getattr(project, "capabilities", ()) or ()
    if "audio_geometry_page_v1" in caps:
        # Keep every requested row. Bound each main-thread turn, not the caller's page size.
        for group in batched(page, 128):
            keys = [(c.wire_path, c.track_ref, c.ref) for c, _ in group]
            try:
                rows.update(_geometry_projection(session, project, keys))
            except BridgeError:
                pass  # Existing per-event fallback still checks path, identity and context.
    # D91 graph capture is dynamic. Legacy parsers keep the old 512-node boundary.
    elif not large or "audio_large_geometry" in caps:
        seed, _ = page[0]
        command = f"inspect_audio_event_geometry:{project.wire}:event_path={seed.wire_path}:event_id={seed.ref}"
        try:
            # Do not wrap a whole-project geometry response in a size-limited transaction.
            snapshot = session.call(command, defer=False) if large else _read(session, command)
            rows = _audio_geometry_rows(snapshot, project, seed)
        except BridgeError:
            pass
    missing = []
    for clip, item in page:
        row = rows.get(clip.ref, {})
        bounds = _audio_seconds(row, clip)
        if bounds is not None:
            start, end = bounds
            item.update(timing_status="verified", project_start_seconds=start, project_end_seconds=end)
            if isinstance(muted := row.get("muted"), bool):
                item["muted"] = muted
            continue
        missing.append((clip, item))
    if not targeted_fallback:
        return
    commands = [f"inspect_audio_event_context_comparison:{project.wire}:event_path={clip.wire_path}"
                for clip, _ in missing]
    for (clip, item), reply in zip(missing, _context_replies(session, project, commands), strict=True):
        start_length = _audio_start_length(reply, project, clip)
        if start_length is None:
            item["timing_issue"] = "Cubase could not verify the Audio event's project timing."
        else:
            start, duration = start_length
            item.update(timing_status="partial", project_start_seconds=start, project_duration_seconds=duration,
                        timing_issue="Cubase verified the start and duration. The exact end is unavailable.")


def read_audio_starts(session: MailboxSession, project: "Project", track_id: str,
                      event_ids: set[str] | None = None) -> dict[str, float]:
    """Read back direct audio children once. Never hydrate unrelated mutes, Parts, or other pages."""
    from . import batch_scope
    from .host import HEX_HANDLE

    prefix = project.id + "."
    if not track_id.startswith(prefix) or not HEX_HANDLE.fullmatch(track_id[len(prefix):]):
        raise ValueError("Use a current project track ID from project_overview.")
    with batch_scope.fresh_reads():
        nodes = _tree_nodes(_read(session, f"inspect_project_track_tree:{project.wire}"), project)
        if nodes is None:
            return {}
        if not any(n.get("formal_track_compatible") is True and prefix + n["event_ref"] == track_id for n in nodes):
            # The user may have removed the track just after a successful write. Report unconfirmed IDs.
            return {}
        clips, _ = _clip_inventory(nodes, project, [track_id])
        audio = [(c, ArrangementItem(id=prefix + c.ref, track_id=track_id, name=c.name, kind=c.kind,
                                     timing_status="unavailable")) for c in clips if c.kind == "audio_event"
                 and (event_ids is None or prefix + c.ref in event_ids)]
        if audio:
            _read_audio(session, project, audio, len(nodes))
        return {item["id"]: item["project_start_seconds"] for _, item in audio if "project_start_seconds" in item}


def _read_audio_mutes(session: MailboxSession, project: "Project", page: list[tuple[_Clip, ArrangementItem]]) -> None:
    op = "inspect_audio_event_properties"
    missing = [(clip, item) for clip, item in page if item["muted"] is None]
    if not missing or not project.supports(op):
        return
    commands = [f"{op}:{project.wire}:event_id={clip.ref}" for clip, _ in missing]
    try:
        if len(commands) == 1:
            envelope = session.call(commands[0])
            replies = [envelope]
        else:
            envelope, replies = transaction.read_items(session, commands)
    except BridgeError:
        return
    if not _same_host(envelope, project) or replies is None:
        return
    for (clip, item), reply in zip(missing, replies):
        if not isinstance(reply, dict) or reply.get("ok") is not True:
            continue
        properties = reply.get("properties")
        if isinstance(properties, dict) and properties.get("event_ref") == clip.ref:
            muted = properties.get("muted")
            if isinstance(muted, bool):
                item["muted"] = muted


def _track_row_nodes(session: MailboxSession, project: "Project", rows: dict) -> list[dict] | None:
    """Validate this call's selection tree. The host's project_track_tree::emit supplies both node formats."""
    # project_reads checks history before/after the batch. MailboxSession checks the
    # outer PID/thread, which may be absent from nested read_batch items.
    identity = getattr(session, "identity", None)
    if (identity is None or identity.pid != project.pid or identity.thread != project.thread
            or rows.get("selected_set_complete") is not True):
        return None
    # Shallow envelope only. Preserve any explicit inner PID/thread so conflicting
    # headers fail _tree_nodes, along with unstable or partial trees and duplicates.
    return _tree_nodes({
        "pid": identity.pid, "thread": identity.thread, **rows,
        "nodes": rows.get("tree"),
        "formal_track_children_traversal_complete": rows.get("formal_track_traversal_complete"),
    }, project)


def read_with_grid(session: MailboxSession, project: "Project", command: str) -> tuple[dict, dict | None]:
    """Pair a read-only tree or ID-checked detail with this call's grid. Never reuse timing."""
    commands = [command, "inspect_time_grid"]
    if (transaction.READ_BATCH and project.supports("read_batch") and project.supports("audio_geometry_detail_v1")
            and all(transaction.read_batchable(op) for op in commands)):
        reply = session.call(transaction.encode_read_batch(commands), defer=False)
        if reply.get("read_batch") is True:
            items = reply.get("items")
            if (not _same_host(reply, project) or reply.get("build_id", project.build_id) != project.build_id
                    or not isinstance(items, list) or len(items) != 2
                    or any(not isinstance(item, dict) or item.get("pid", project.pid) != project.pid
                           or item.get("thread", project.thread) != project.thread
                           or item.get("build_id", project.build_id) != project.build_id
                           or item.get("active_root", project.root) != project.root for item in items)):
                raise BridgeError("Cubase changed during the audio event lookup.")
            return {"id": reply.get("id"), **items[0]}, items[1]
    return session.call(command, defer=False), None


def _populate_midi(session: MailboxSession, project: "Project", midi) -> None:
    if project.supports(part_bounds.OP):
        for group in batched(midi, part_bounds.PAGE):
            try:
                bounds = list(part_bounds.bounds_pages(
                    session, project, ((clip.ref, clip.wire_path) for clip, _ in group)))
            except BridgeError:
                # A concurrent edit can invalidate this page, not the inventory.
                bounds = [None] * len(group)
            for (clip, item), row in zip(group, bounds, strict=True):
                if row is None:
                    item["timing_issue"] = "The current MIDI Part bounds were not available."
                    continue
                item.update(project_start_seconds=row["start"], project_end_seconds=row["end"])
                if row.get("time_base") in ("musical", "linear"):
                    item["time_base"] = row["time_base"]
                start, end = _number(row.get("start_tick")), _number(row.get("end_tick"))
                if start is not None and end is not None and end >= start:
                    item.update(timing_status="verified", project_start_tick=start, project_end_tick=end)
                else:
                    item["timing_issue"] = "Cubase reported Part bounds in seconds only."
        return
    for group in batched(midi, _NATIVE_PART_BATCH_SIZE):
        paths = ";".join(clip.wire_path for clip, _ in group)
        command = f"inspect_midi_part_endpoint_frames:{project.wire}:part_paths={paths}:scope=part_bounds"
        rows = _part_rows(_read(session, command), project, len(group))
        for clip, item in group:
            _midi_timing(item, clip, rows.get(clip.wire_path, {}))


def track_midi_bounds(session: MailboxSession, project: "Project", track_id: str, rows: dict,
                      *, requested: set[str] | None = None):
    """Consume this call's MIDI inventory once, hydrating only the requested bounds."""
    if getattr(session, "part_content16", False):
        from .host16_part_fill import track_bounds
        yield from track_bounds(session, project, track_id, requested, rows=rows)
        return
    if rows.get("row_view") not in (None, "midi"):
        raise BridgeError("A partial track view cannot identify the MIDI parts on a track.")
    if "node_count" in rows:
        nodes = _track_row_nodes(session, project, rows)
    else:
        nodes = _tree_nodes(_read(session, f"inspect_project_track_tree:{project.wire}"), project)
    if nodes is None:
        raise BridgeError("Cubase could not identify the current MIDI parts on the track.")
    clips, _ = _clip_inventory(nodes, project, [track_id])
    prefix = project.id + "."
    midi = ((clip, ArrangementItem(id=prefix + clip.ref, track_id=track_id, name=clip.name,
                                   kind=clip.kind, timing_status="unavailable"))
            for clip in clips if clip.kind == "midi_part" and (requested is None or prefix + clip.ref in requested))
    for group in batched(midi, part_bounds.PAGE if project.supports(part_bounds.OP) else _NATIVE_PART_BATCH_SIZE):
        _populate_midi(session, project, group)
        for _, item in group:
            yield item


def _audio_part_rows(session: MailboxSession, project: "Project") -> tuple[dict, str]:
    from .host import HEX_HANDLE
    issue = "Audio Part bounds were not verified by this bridge."
    rows = {}
    if project.supports("inspect_audio_parts"):
        try:
            reply = session.call(f"inspect_audio_parts:{project.wire}")
        except BridgeError as exc:
            issue = str(exc)
        else:
            raw = reply.get("parts")
            if (_same_host(reply, project) and reply.get("ok") is True and reply.get("read_only") is True
                    and reply.get("active_root") == project.root and reply.get("two_snapshots_stable") is True
                    and isinstance(raw, list)):
                rows = {x["event_ref"]: x for x in raw if isinstance(x, dict)
                        and isinstance(x.get("event_ref"), str) and HEX_HANDLE.fullmatch(x["event_ref"])}
                if len(rows) != len(raw):
                    rows.clear()
    return rows, issue


def _audio_part_children(project: "Project", row: dict) -> list[dict] | None:
    from .host import HEX_HANDLE
    children = row.get("children")
    if row.get("contents_complete") is not True or not isinstance(children, list):
        return None
    parent = row["event_ref"]
    seen = {parent, row["parent_event_ref"]}
    contents = []
    for child in children:
        ref = child.get("event_ref") if isinstance(child, dict) else None
        if not isinstance(ref, str) or not HEX_HANDLE.fullmatch(ref) or ref in seen:
            return None
        start, duration = child.get("native_start"), child.get("native_duration")
        if (child.get("unit") != "part_context" or _number(start) is None or _number(duration) is None
                or duration < 0 or _number(start + duration) is None):
            return None
        seen.add(ref)
        item = dict(id=f"{project.id}.{parent}.{ref}", event_ref=ref, name=child.get("name"),
                    native_start=start, native_duration=duration, unit="part_context", editable=False,
                    muted=child.get("muted") if isinstance(child.get("muted"), bool) else None)
        for key in ("volume_model_present", "crossfade_linked"):
            if isinstance(child.get(key), bool):
                item[key] = child[key]
        gain = _number(child.get("gain_native_linear"))
        db = _number(child.get("gain_db"))
        if gain is not None and (gain == 0 or (gain > 0 and db is not None)):
            item.update(gain_native_linear=gain, gain_silent=gain == 0, gain_db=db if gain else None)
        if isinstance(child.get("property_issue"), str):
            item["property_issue"] = child["property_issue"]
        if isinstance(child.get("property_edit_issue"), str):
            item["property_edit_issue"] = child["property_edit_issue"]
        elif (child.get("editable_properties") == ["gain_db", "muted"]
              and child.get("parent_content_verified") is True and "property_issue" not in item
              and item["muted"] is not None and "gain_db" in item):
            item.update(editable=True, editable_properties=["gain_db", "muted"], parent_content_verified=True)
        contents.append(item)
    return contents


def audio_child_refs(project: "Project", event: str) -> tuple[str, str] | None:
    from .host import HEX_HANDLE
    prefix = project.id + "."
    if isinstance(event, str) and event.startswith(prefix):
        part, _, child = event[len(prefix):].partition(".")
        if HEX_HANDLE.fullmatch(part) and HEX_HANDLE.fullmatch(child):
            return part, child
    return None


def read_audio_child(session: MailboxSession, project: "Project", refs: tuple[str, str]) -> dict:
    from .host import HEX_HANDLE
    rows, issue = _audio_part_rows(session, project)
    part, child = refs
    row = rows.get(part)
    track = row.get("parent_event_ref") if row else None
    if not isinstance(track, str) or not HEX_HANDLE.fullmatch(track) or track == part:
        raise BridgeError(f"Audio Part {part} is unavailable in the active project. {issue}")
    contents = _audio_part_children(project, row)
    if contents is None:
        raise BridgeError(row.get("contents_issue") or "The Audio Part child inventory could not be verified.")
    for item in contents:
        if item["event_ref"] == child:
            return dict(item, kind="audio_part_child", part_id=f"{project.id}.{part}",
                        track_id=f"{project.id}.{track}", read_scope="part_context")
    raise BridgeError("The Audio Part no longer contains this event. Refresh arrangement_read.")


def _populate_audio_parts(session: MailboxSession, project: "Project", parts) -> None:
    if not parts:
        return
    rows, issue = _audio_part_rows(session, project)
    for clip, item in parts:
        row = rows.get(clip.ref)
        if not row or row.get("parent_event_ref") != clip.track_ref:
            item.update(timing_issue=issue, contents_complete=False)
            continue
        a, length = row.get("native_start"), row.get("native_duration")
        if (_number(a) is not None and _number(length) is not None and length >= 0
                and _number(a + length) is not None):
            item["native_bounds"] = dict(unit=row.get("unit"), start=a, duration=length)
            if row.get("unit") == "project_seconds":
                item.update(timing_status="verified", project_start_seconds=a, project_end_seconds=a+length,
                            project_duration_seconds=length)
        if item.get("timing_status") != "verified":
            item["timing_issue"] = issue
        contents = _audio_part_children(project, row)
        item["contents_complete"] = contents is not None
        if contents is not None:
            item["audio_part_events"] = contents
        elif isinstance(row.get("contents_issue"), str):
            item["contents_issue"] = row["contents_issue"]


def read_arrangement(session: MailboxSession, project: "Project", track_ids: list[str] | None = None,
                     offset: int = 0, limit: int = 32, *, track_rows: dict | None = None,
                     paged: bool = False) -> ArrangementPage:
    """Page through clip identities in tree order and observe timing for the requested page."""
    from .host import HEX_HANDLE

    if type(offset) is not int or offset < 0 or type(limit) is not int or limit < 1:
        raise ValueError("Use a nonnegative offset and a positive page size.")
    prefix = project.id + "."
    if track_ids is not None and (not isinstance(track_ids, list) or any(
            not isinstance(track_id, str) or not track_id.startswith(prefix)
            or not HEX_HANDLE.fullmatch(track_id[len(prefix):]) for track_id in track_ids)):
        raise ValueError("Use current project track IDs from project_overview.")

    page = ArrangementPage(project_id=project.id, inventory_scope="direct_track_children", track_tree_complete=False,
                           timing_complete=False, total_items=None, unclassified_item_count=None,
                           next_offset=None, items=[])
    # D99 selection replies include the independently reported node count. Reuse
    # only this invocation's observation. A malformed new frame stays incomplete.
    if paged and (not isinstance(track_rows, dict) or track_ids is not None
                  or track_rows.get("row_view") != "page" or "node_count" not in track_rows):
        page["inventory_issue"] = "Cubase did not return the requested arrangement page."
        return page
    if not paged and track_rows is not None and "row_view" in track_rows:
        page["inventory_issue"] = "A partial track view cannot serve a full arrangement."
        return page
    if track_rows is not None and "node_count" in track_rows:
        nodes = _track_row_nodes(session, project, track_rows)
    else:  # Direct callers and older bridges still use the dedicated inventory.
        nodes = _tree_nodes(_read(session, f"inspect_project_track_tree:{project.wire}"), project)
    if nodes is None:
        page["inventory_issue"] = "Cubase could not verify a complete, stable project track tree."
        return page

    clips, unclassified = _clip_inventory(nodes, project, track_ids)
    end = offset + limit
    total = len(clips)
    if paged:
        # Only tracks + this exact slice are serialized. Totals were counted on
        # the entire twice-observed tree; never derive them from the short list.
        total = track_rows.get("clip_total")
        unknown = track_rows.get("clip_unclassified")
        if (any(type(track_rows.get(k)) is not int for k in
                ("clip_offset", "clip_limit", "clip_total", "clip_unclassified"))
                or track_rows["clip_offset"] != offset or track_rows["clip_limit"] != limit
                or total < 0 or unknown < 0 or unclassified
                or len(clips) != max(0, min(limit, total - offset))
                or sum(1 for n in nodes if not n.get("formal_track_compatible") and n.get("event_path")) != len(clips)):
            page["inventory_issue"] = "The native clip page and the requested interval did not agree."
            return page
        unclassified = unknown
    page.update(track_tree_complete=True, total_items=total, unclassified_item_count=unclassified,
                next_offset=end if end < total else None)
    midi, audio, parts = [], [], []
    for clip in (clips if paged else clips[offset:end]):
        item = ArrangementItem(id=prefix + clip.ref, track_id=prefix + clip.track_ref, name=clip.name,
                               kind=clip.kind, timing_status="unavailable")
        page["items"].append(item)
        if clip.kind == "midi_part":
            midi.append((clip, item))
        elif clip.kind == "audio_event":
            item["muted"] = None
            audio.append((clip, item))
        else:
            parts.append((clip, item))

    _populate_audio_parts(session, project, parts)
    _populate_midi(session, project, midi)
    if audio:
        # The exact Audio geometry read compares a bounded, whole-project graph.
        # Its targeted sibling can still read an Audio event when the graph cannot qualify.
        # d54.1 live: marker events (formal_track_compatible false) switched this off, yet the graph read qualified
        # with them present; the fallback then cost one ~250 ms exchange per Audio event (12.9 s for 51). The reply is
        # checked strictly (_audio_geometry_rows), so a graph that does not qualify still falls back, for one exchange.
        _read_audio(session, project, audio, len(nodes))
        _read_audio_mutes(session, project, audio)
    page["timing_complete"] = all(item["timing_status"] == "verified" for item in page["items"])
    return page
