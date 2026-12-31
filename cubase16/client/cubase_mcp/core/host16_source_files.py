"""One Cubase 16 event -> complete native file list. No Pool walk, level change, retry or local file I/O."""
from __future__ import annotations

import re

from . import batch_scope
from .host16_ladder import Ladder, SET_WRITE
from .mailbox import BridgeError

OP = "inspect_audio_event_source_files"
LEVEL_HINT = "event_source_files_read_level_held"
_ID = re.compile("[1-9a-f][0-9a-f]{0,15}", re.ASCII)
_DRIVE = re.compile(r"[a-zA-Z]:\\")
_PATH_SOURCE = "FPath_composer_replica_3b16730_memory"
_SCOPE = "target_audio_source_and_project_history"


def _handle(value):
    return isinstance(value, str) and _ID.fullmatch(value) is not None


def _path(value):
    if not isinstance(value, str) or not _DRIVE.match(value) or "\0" in value or not 4 <= len(value) <= 8192:
        return False
    try:
        return len(value.encode("utf-16le")) <= 8192 * 2
    except UnicodeEncodeError:
        return False


def _blocked(table):
    """Check the operation's exact current grant. A higher ladder number alone proves nothing."""
    rows = table.raw.get("operation_levels")
    if not isinstance(rows, list):
        return "source_file_read_not_listed"
    refused = table.raw.get("refused_operations", [])
    if not isinstance(refused, list):
        return "source_file_refusal_table_unverified"
    for refusal in refused:
        if isinstance(refusal, dict) and refusal.get("operation") == OP:
            return refusal.get("reason") or "native_source_file_read_refused"
    hits = [r for r in rows if isinstance(r, dict) and r.get("operation") == OP]
    if len(hits) != 1:
        return "missing_or_ambiguous_source_file_operation"
    r = hits[0]
    if r.get("refused") is not None:
        return r["refused"] or "native_source_file_read_refused"
    if (r.get("switch") != SET_WRITE or type(r.get("level")) is not int or r["level"] != 2
            or r.get("also_needs") is not None):
        return "source_file_read_contract_unverified"
    stages = table.raw.get("stages")
    if not isinstance(stages, list) or sum(isinstance(s, dict) and s.get("write_level") == 2 for s in stages) != 1:
        return "ambiguous_or_missing_W2_stage"
    if table.row(2).get("refused"):
        return table.row(2)["refused"]
    if (r.get("available_now") is not True or table.row(2).get("granted") is not True
            or table.level < 2):
        return "source_file_read_requires_existing_W2"
    return None


def _failed(reason, *, status="incomplete", calls=None):
    out = {"status": status, "error": str(reason), "source_paths_verified": False}
    if type(calls) is int and calls >= 0:
        out["host_calls_this_request"] = calls
    return out


def check(reply, project, event, path, clip):
    """A 16 source reply is a separate, event-bound observation. It is never a full Pool or PCM proof."""
    if not isinstance(reply, dict):
        return _failed("source_file_read_missing_reply")
    calls = reply.get("host_calls_this_request")
    if reply.get("ok") is not True:
        return _failed(reply.get("error") or "source_file_read_refused", calls=calls)
    if (any(type(reply.get(k)) is not int or reply[k] != expected
            for k, expected in (("pid", project.pid), ("thread", project.thread)))
            or reply.get("build_id", project.build_id) != project.build_id
            or any(k in reply and str(reply[k]).lower().removeprefix("0x") != project.root for k in
                   ("active_root", "project_root", "expected_root", "active_project_root"))
            or reply.get("event_id") != event or reply.get("event_path", path) != path
            or reply.get("error") is not None):
        return _failed("source_file_reply_scope_changed", calls=calls)
    if (not all(reply.get(k) is True for k in ("read_only", "live_event_source_file_path_join",
                "two_source_file_frames_identical", "target_audio_frame_unchanged", "project_history_unchanged",
                "query_cache_maintenance_possible")) or not all(reply.get(k) is False for k in (
                    "unrelated_project_content_observed", "file_hash_or_loaded_PCM_verified",
                    "Pool_browser_membership_verified", "setter_called", "import_or_aggregate_created"))
            or reply.get("observation_scope") != _SCOPE or reply.get("project_graph_history_unchanged") is not None
            or reply.get("native_mutation_calls", 0) != 0 or reply.get("writes_performed", 0) != 0
            or reply.get("mutation_submitted", False) is not False):
        return _failed("unverified_source_file_frame_or_history", calls=calls)
    source = reply.get("source_files")
    if (not isinstance(source, dict) or source.get("complete") is not True or source.get("error") is not None
            or not _handle(clip) or source.get("source_clip") != clip
            or not _handle(source.get("original_file_collection"))):
        return _failed("source_clip_changed_or_collection_incomplete", calls=calls)
    entries = source.get("files")
    if (not isinstance(entries, list) or not 1 <= len(entries) <= 64 or type(calls) is not int
            or calls != 2 * (len(entries) + 2)):
        return _failed("source_file_count_or_call_count_unverified", calls=calls)
    paths = []
    for index, item in enumerate(entries):
        if (not isinstance(item, dict) or type(item.get("index")) is not int or item["index"] != index
                or not _handle(item.get("AudioFile")) or not _handle(item.get("FPath"))
                or not _path(item.get("absolute_path")) or item.get("path_source") != _PATH_SOURCE
                or item.get("disk_contents_hash_verified") is not False):
            return _failed(f"source_file_row_{index}_unverified", calls=calls)
        paths.append(item["absolute_path"])
    return {"status": "observed", "paths": paths, "source_paths_verified": True,
            "basis": "native_event_and_clip_file_path_join", "observation_scope": _SCOPE,
            "host_calls_this_request": calls, "file_hash_or_loaded_PCM_verified": False,
            "host_verified_on_build": reply.get("host_verified_on_build"),
            "Pool_browser_membership_verified": False, "query_cache_maintenance_possible": True}


def capture(session, only, project, event, path, clip, *, geometry=None, ladder=None):
    """Read the named source once at the bridge's existing level, after a verified single-event geometry read."""
    if (not _handle(event) or not _handle(clip) or not _handle(project.root)
            or not isinstance(path, list) or not 1 <= len(path) <= 64
            or any(type(i) is not int or not 0 <= i <= 0xffffffff for i in path)):
        return _failed("source_file_read_requires_exact_event_path_and_clip", status="unavailable")
    args = f"{project.wire}:event_path={'.'.join(map(str,path))}:event_id={event}"
    if len(args) > 760:
        return _failed("source_file_read_exceeds_native_wire_length", status="unavailable")
    if geometry is not None and (geometry.get("history_unchanged") is False
                                 or (geometry.get("event") or {}).get("clip_identity_verified") is False):
        return _failed("unverified_geometry_clip_or_history")
    try:
        with batch_scope.fresh_reads():
            if geometry is not None and LEVEL_HINT in geometry:
                if geometry[LEVEL_HINT] is not True:
                    return _failed("source_file_read_requires_existing_W2", status="unavailable")
            else:
                if ladder is None:
                    current = (only.status.get("read_chain") or {}).get("write_ladder") or {}
                    if not isinstance(current, dict) or current.get("compiled") is not True:
                        return _failed("source_file_read_not_listed", status="unavailable")
                    if type(current.get("write_level")) is int and current["write_level"] < 2:
                        return _failed("source_file_read_requires_existing_W2", status="unavailable")
                    ladder = Ladder(session, only, project)
                blocked = _blocked(ladder.table())
                if blocked:
                    return _failed(blocked, status="unavailable")
            # Do not use ladder.run()/ensure(). If the grant lapses, the native read refuses without replay.
            reply = session.call(f"{OP}:{args}")
    except BridgeError as exc:
        return _failed(str(exc) or "source_file_read_failed")
    return check(reply, project, event, path, clip)


def attach(data, observation):
    """Expose a complete ordered list. A singular path only makes sense for a single native file."""
    gaps = data.setdefault("unavailable_on_build", {})
    paths = list(observation.get("paths") or [])
    data.update(source_files=paths, source_path=paths[0] if len(paths) == 1 else None,
                source_files_status=observation["status"],
                source_file_observation={k: v for k, v in observation.items() if k != "paths"})
    if len(paths) == 1:
        gaps.pop("source_path", None)
    else:
        gaps["source_path"] = "multiple_source_files_use_source_files" if paths else observation["error"]
    if not gaps:
        data.pop("unavailable_on_build", None)
    return data
