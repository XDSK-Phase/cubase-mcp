"""One C16 audio-source replacement. The host owns the clip relationships and undo."""
from __future__ import annotations

import os

from . import host16_audio_edit as E, host16_contract as C, host16_outcomes as O
from .history_entries import entry_from_reply


def prepare(event, source_path, scope):
    scope = "events" if scope is None else scope
    if scope not in ("events", "track", "project"):
        raise ValueError("Use scope='events', 'track' or 'project' for replace_clip.")
    ids = event if isinstance(event, list) else [event]
    if not ids or any(not isinstance(e, str) or not e for e in ids):
        raise ValueError("Provide an audio event ID, a list of IDs or '@selected'.")
    selected = ids == ["@selected"]
    if not selected and "@selected" in ids:
        raise ValueError("Use '@selected' on its own, or list event IDs in WAV order.")
    sources = source_path if isinstance(source_path, list) else [source_path]
    if selected and len(sources) != 1:
        raise ValueError("Use one WAV with '@selected'. For different WAVs list the matching event IDs.")
    if len(sources) not in (1, len(ids)):
        raise ValueError(f"Use one WAV or one source_path for each of the {len(ids)} events.")
    paths = []
    for n, source in enumerate(sources):
        if isinstance(source, os.PathLike):
            source = os.fspath(source)
        if not isinstance(source, str) or not source.strip() or "\0" in source:
            raise ValueError(f"Provide a WAV file at source_path[{n}].")
        # The bridge checks all original WAVs before any copy is considered.
        try:
            paths.append(os.path.abspath(source).encode("utf-8").hex())
        except (UnicodeError, ValueError, OSError) as exc:
            raise ValueError(f"Invalid WAV path at source_path[{n}].") from exc
    if len(set(paths)) == 1:
        paths = paths[:1]
    return scope, None if selected else ids, ",".join(paths)


def _event_suffix462(ref, prefix):
    if not isinstance(ref, str):
        return None
    ref = ref.removeprefix(prefix)
    if E._HANDLE.fullmatch(ref):
        return ref
    part, sep, child = ref.partition(".")
    if sep and part != child and E._HANDLE.fullmatch(part) and E._HANDLE.fullmatch(child):
        return ref
    return None


def _event_ids(reply, prefix):
    refs = reply.get("event_ids")
    if not isinstance(refs, list):
        refs = [item.get("event_id", item.get("event_ref")) for item in reply.get("items") or ()
                if isinstance(item, dict)]
    return [prefix + suffix for ref in refs if (suffix := _event_suffix462(ref, prefix))]


def apply(s, project, request, checkpoint):
    scope, ids, paths = request
    prefix = project.id + "."
    items = "selected"
    if ids is not None:
        refs = []
        for i, value in enumerate(ids):
            suffix = _event_suffix462(value, prefix) if value.startswith(prefix) else None
            if suffix is None:
                raise ValueError(f"event[{i}] needs the full audio event ID from this project. "
                                 "Use arrangement_read, audio_part_events child IDs or '@selected'.")
            refs.append(suffix)
        # Keep the request order and repeated references. Only the host can
        # resolve shared sources and conflicting per-event replacements.
        items = ",".join(refs)
    op = E.REPLACE_CLIP
    E.require(s, "audio_event_edit(replace_clip)", op)
    command = f"{op}:{project.wire}:scope={scope}:paths={paths}:items={items}"
    from .host16_clip_rate462 import send462
    raw, converted = send462(s, project, command, paths, checkpoint)
    key = raw.get("id")
    answer = {"scope": scope}
    if converted:
        answer["converted"] = converted
    if key is not None:
        answer["request_id"] = str(key)
    for field in ("changed_count", "matched_count", "point_ids"):
        if field in raw:
            answer[field] = raw[field]
    groups = raw.get("shared_part_groups")
    if isinstance(groups, list):
        links = [[prefix+ref for ref in group if isinstance(ref,str) and E._HANDLE.fullmatch(ref)]
                 for group in groups if isinstance(group,list)]
        links = [group for group in links if len(group)>1]
        if links:
            answer["shared_part_groups"] = links
    events = _event_ids(raw, prefix)
    if events:
        answer["event_ids"] = events
    elif ids:
        answer["event_ids" if scope == "events" else "source_event_ids"] = list(dict.fromkeys(ids))
    if len(answer.get("event_ids", ())) == 1:
        answer["event_id"] = answer["event_ids"][0]

    # Trust the native command. No secondary event census, property scan or retain.
    def mismatched_root(value):
        if value is None:
            return False
        if isinstance(value,str):
            text=value.lower().removeprefix("0x")
            return not E._HANDLE.fullmatch(text) or int(text,16)!=int(project.root,16)
        return type(value) is not int or value!=int(project.root,16)
    wrong_project = (any(mismatched_root(raw.get(k)) for k in ("project_root","active_root","expected_root"))
                     or raw.get("project_id") not in (None, project.id)
                     or raw.get("pid") not in (None, project.pid)
                     or raw.get("expected_pid") not in (None, project.pid)
                     or raw.get("thread") not in (None, project.thread))
    uncertain = O.uncertain(raw) or wrong_project
    if raw.get("ok") is True and not uncertain:
        if raw.get("submitted") is True:
            answer["status"] = "applied" if raw.get("changed_count") != 0 else "no_change"
            if entry_from_reply(project.id, raw) is not None:
                answer["undo"] = {"scope":"midi_batch", "request_id":str(key)}
            return answer
        if raw.get("submitted") is False and raw.get("changed_count") == 0 and not raw.get("project_touched"):
            return dict(answer, status="no_change")
    # A refused transaction and an ambiguous write have different recovery rules.
    sent = C.executed(raw) or raw.get("submitted") is not False
    answer.update(status="incomplete", error=raw.get("error") or (
        "The project changed while replacing clips." if wrong_project else "Cubase did not confirm the clip replacement."))
    for field in ("submitted", "failed_index", "failed_item", "failed_event", "failed_event_id",
                  "failed_stage", "fault_stage", "matched_count", "requested_count", "items", "conflicts",
                  "retained", "history_ownership", "session_changed", "project_touched", "rolled_back",
                  "pool_attempted", "new_pool_clips", "reused_pool_clips"):
        if field in raw:
            answer[field] = raw[field]
    failed = _event_suffix462(answer.get("failed_event_id"), prefix)
    if failed:
        answer["failed_event_id"] = prefix + failed
    if uncertain or sent:
        s.turn.hold(op, raw)
        answer.update(outcome="unknown", result_unknown=True, do_not_replay=True, automatic_retry_allowed=False)
    else:
        answer.update(outcome="not_submitted", written=False)
    return answer
