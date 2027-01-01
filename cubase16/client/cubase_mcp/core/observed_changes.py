"""On-demand comparisons for project_history. No subscriptions, writes or author inference."""
from __future__ import annotations

import asyncio
import hashlib
import json
import math
import secrets
import time
from collections import OrderedDict
from contextvars import ContextVar

from .batch_scope import fresh_reads


SCOPES = ("project", "transport", "selection", "history", "mixer", "arrangement")
_MOVES = ("playing", "recording", "position_seconds")
_LOCATORS = ("cycle_enabled", "left_seconds", "right_seconds", "punch_in_seconds",
             "punch_out_seconds", "punch_in_enabled", "punch_out_enabled", "metronome_enabled")
_SELECTION = ("selected_track_ids", "selected_part_ids", "selected_audio_event_ids",
              "selected_audio_part_ids")
_HEADS = ("undo_entry", "redo_entry", "undo_state", "redo_state", "step_label",
          "modified", "undo_available", "redo_available")
_MIX_HEADS = ("top_entry", "redo_entry", "undo_available", "redo_available", "undo_count", "redo_count")
_CHANNEL = ("volume_db", "pan_normalized", "mute", "solo", "solo_defeat",
            "automation_read", "automation_write", "monitor", "record_enable")
_poll = ContextVar("project_history_wait", default=None)


def _present(src, fields):
    return {k: src[k] for k in fields if src.get(k) is not None}


def _pick(watch, prior):
    if watch is None:
        return prior[0] if prior else ("history",)
    if isinstance(watch, str):
        watch = [watch]
    if not isinstance(watch, list) or not watch or any(k not in SCOPES for k in watch):
        raise ValueError("watch needs a scope or list from " + ", ".join(SCOPES))
    return tuple(k for k in SCOPES if k in watch)


def _sample(studio, scopes):
    state, issues, ids = {}, [], []
    overview = None

    def project(row):
        pid = row.get("project_id") or (row.get("project") or {}).get("id")
        if not pid and row.get("at_hub") is not True:
            issues.append("missing_project_id")
        ids.append(pid)
        return len(set(ids)) == 1 and (pid or row.get("at_hub") is True)

    if "selection" in scopes or "arrangement" in scopes or scopes == ("project",):
        quick = "selection" in scopes and "arrangement" not in scopes
        frame = _selection_frame(studio) if quick else None
        overview = frame if frame is not None else studio.project_overview(**(
            dict(brief=False, include_mixer=False, include_inserts=False)
            if "selection" in scopes or "arrangement" in scopes else dict(identity_only=True)))
        if not project(overview) or overview.get("at_hub") is True:
            return ids, state, issues
        if overview.get("snapshot_consistency") == "project_history_changed_during_read":
            issues.append("project_history_changed_during_read")
        if "arrangement" in scopes:
            inventory = {}
            if overview.get("track_tree_complete") is False:
                issues.append("track_tree")
            if overview.get("midi_part_inventory_complete") is False:
                issues.append("parts")
            for key in ("tracks", "parts", "audio_items"):
                group = overview.get(key)
                if not isinstance(group, list):
                    issues.append(key)
                    continue
                for row in group:
                    rid = row.get("id")
                    if not rid or rid in inventory:
                        issues.append(key + ".id")
                        continue
                    inventory[rid] = {"collection":key, **_present(row, (
                        "name", "kind", "track_id", "project_start_tick", "project_end_tick",
                        "project_start_seconds", "project_end_seconds", "muted"))}
                    if key == "tracks":
                        inventory[rid]["parent_track_id"] = row.get("parent_track_id")
                        # Keep only a short fingerprint. Snapshot cursors do not retain potentially
                        # thousands of arranger or chord items. It is a membership/order signal only.
                        for view, status, label in (("arranger","order_only","arranger_order"),
                                                     ("chord_inventory","identities_only","chord_membership")):
                            block = row.get(view)
                            if isinstance(block,dict) and block.get("status") == status:
                                raw = json.dumps(block,sort_keys=True,separators=(",",":")).encode()
                                inventory[rid][label] = hashlib.blake2s(raw,digest_size=16).digest()
            state["arrangement"] = inventory
            state["timeline"] = _present(overview, ("tempo","grid"))
        if "selection" in scopes:
            state["selection"] = {}
            for key in _SELECTION:
                if key not in overview and key == "selected_audio_part_ids":
                    continue
                group = overview.get(key)
                if isinstance(group, list) and all(isinstance(g, str) and g for g in group):
                    state["selection"][key] = sorted(set(group))
                else:
                    issues.append(key)
    if "transport" in scopes:
        row = (overview or {}).get("transport") or {}
        if not all(row.get(k) is not None for k in _MOVES) or not row.get("locators_and_punch"):
            row = studio.transport_read()
            if not project(row):
                return ids, state, issues
        state["transport"] = {
            **_present(row, _MOVES + _LOCATORS),
            **_present(row.get("locators_and_punch") or {}, _LOCATORS)}
        if not all(k in state["transport"] for k in _MOVES):
            issues.append("transport")
    if "history" in scopes:
        row = studio.project_history()
        if not project(row):
            return ids, state, issues
        state["history"] = _present(row, _HEADS)
        # 15's details use undo_top.entry, 16 can also expose undo_entry at the root.
        for side in ("undo","redo"):
            top = row.get(side+"_top")
            if isinstance(top, dict) and "entry" in top:
                state["history"].setdefault(side+"_entry",top["entry"])
        if not any(k in state["history"] for k in ("undo_entry", "redo_entry", "undo_available")):
            issues.append("history")
        mix = row.get("mixconsole_history") or {}
        if mix.get("available") is not False:
            state["history"].update({"mixconsole." + k: v for k, v in _present(mix, _MIX_HEADS).items()})
    if "mixer" in scopes:
        row = studio.mixer_read(fields=list(_CHANNEL))
        if not project(row):
            return ids, state, issues
        channels = row.get("channels")
        collection = {}
        for ch in channels or ():
            if not ch.get("id") or ch["id"] in collection:
                issues.append("mixer.channel_id")
                continue
            collection[ch["id"]] = _present(ch, ("name",) + _CHANNEL)
        if (not isinstance(channels, list) or row.get("complete") is not True
                or row.get("total_channels", len(collection)) != len(collection)):
            issues.append("mixer.channels")
        state["mixer"] = collection
    return ids, state, issues


def _diff(old, new, *, transport=False):
    changes = {}
    for key, now in new.items():
        if key not in old or old[key] == now:
            continue
        if transport and key == "position_seconds":
            if old.get("playing") is not False or new.get("playing") is not False:
                continue
        if key in ("arranger_order", "chord_membership"):
            changes[key] = {"changed":True}
            continue
        changes[key] = {"from": old[key], "to": now}
    return changes


def _compare(before, after):
    out = []
    for scope, new in after.items():
        old = before.get(scope, {})
        if scope in ("mixer","arrangement"):
            for channel in sorted(old.keys() | new.keys()):
                fields = new.get(channel, old.get(channel, {}))
                row = {"scope":scope, "name":fields.get("name")}
                if scope == "mixer":
                    row["channel"] = channel
                else:
                    row.update(id=channel, collection=fields["collection"])
                if channel not in old or channel not in new:
                    out.append({**row, "change": "added" if channel in new else "removed"})
                elif edits := _diff(old[channel], new[channel]):
                    out.append({**row, "changes": edits})
        elif edits := _diff(old, new, transport=scope == "transport"):
            out.append({"scope": scope, "changes": edits})
    return out


class Observations:
    """Owned by one server catalog. Reader calls are serialized by the normal tool gate."""
    def __init__(self):
        self._snapshots = OrderedDict()

    def read(self, studio, watch, cursor):
        prior = self._snapshots.get(cursor)
        if cursor is not None and prior is None and watch is None:
            return dict(observation="expired", events=[], cursor=None,
                        hint="Pass watch again to start a new snapshot on this connection.")
        scopes = _pick(watch, prior)
        with fresh_reads():
            ids, state, issues = _sample(studio, scopes)
        pid = ids[-1]
        events = []
        result = dict(source="snapshot_comparison", project_id=pid, watch=list(scopes),
                      events=events, cursor=cursor if prior else None)
        if len(set(ids)) != 1 or issues:
            return dict(result, observation="incomplete",
                        hint="Some requested areas could not be compared. Other edits remain available. To track fewer areas, pass only their names in watch.",
                        unavailable=list(dict.fromkeys(
                issues + (["project_changed_during_read"] if len(set(ids)) > 1 else []))))
        if prior is None:
            status = "baseline" if cursor is None else "rebased"
            if cursor is not None:
                result["reason"] = "cursor_expired"
        elif prior[0] != scopes:
            status = "rebased"
            result["reason"] = "scope_changed"
        else:
            if prior[1] != pid:
                events.append(dict(scope="project", changes={"project_id": {"from": prior[1], "to": pid}}))
            else:
                events.extend(_compare(prior[2], state))
            status = "changed" if events else "unchanged"
        if status != "unchanged":
            cursor = secrets.token_urlsafe(16)
            self._snapshots[cursor] = (scopes, pid, state)
            if len(self._snapshots) > 64:
                self._snapshots.popitem(last=False)
        else:
            self._snapshots.move_to_end(cursor)
        result.update(cursor=cursor, observation=status)
        # Only return compact current context. Full mixer rows already have their own read tool.
        result.update({k: v for k, v in state.items() if k not in ("mixer","arrangement","timeline")})
        if "arrangement" in state:
            result["object_count"] = len(state["arrangement"])
        if "mixer" in state:
            result["channel_count"] = len(state["mixer"])
        current = _poll.get()
        if current:
            start, stop, count = current
            result.update(samples=count, waited_seconds=round(time.monotonic() - start, 3),
                          timed_out=not events and status in ("baseline", "unchanged") and time.monotonic() >= stop)
        return result


def polling():
    return _poll.get() is not None


def waiting(name, arguments):
    if name != "project_history" or not isinstance(arguments, dict):
        return False
    wait = arguments.get("wait_seconds")
    if type(wait) is str:
        try:
            wait = float(wait)
        except ValueError:
            return False
    return type(wait) in (int, float) and wait > 0 and math.isfinite(wait)


async def poll(dispatch, name, arguments, context):
    # Called outside the dispatch gate. Each observation takes its normal, short-lived turn.
    # A surrounding cubase_batch keeps its ordinary ordering and never yields its own turn.
    start = time.monotonic()
    stop = start + float(arguments["wait_seconds"])
    args = dict(arguments, wait_seconds=0)
    count = 0
    while True:
        count += 1
        sample_start = time.monotonic()
        token = _poll.set((start, stop, count))
        try:
            result = await dispatch(name, args, context)
        finally:
            _poll.reset(token)
        data = getattr(result, "structured_content", None)
        if (getattr(result, "is_error", False) or not isinstance(data, dict)
                or data.get("observation") not in ("baseline", "unchanged")
                or not data.get("cursor") or data.get("busy")):
            return result
        now = time.monotonic()
        if now >= stop:
            return result
        args["cursor"] = data["cursor"]
        scopes = data["watch"]
        gap = 1.0 if {"selection","mixer","arrangement"}.intersection(scopes) else 0.5 if "history" in scopes else 0.25
        await asyncio.sleep(min(stop - now, max(gap, 2 * (now - sample_start))))


def _selection16(session, only):
    from . import host16_reads as r, host16_project as p
    if not (p.features(only).get("project_row_frame_v1") is True
            and {r.SELECTION, r.TREE}.issubset(only.enabled)):
        return None  # an older reader can still provide a complete overview
    project = r.observe_project(session, only)
    tree = r.checked_tree(session.call(f"{r.TREE}:{project.wire}:with_selection=1"), project, only)
    tracks, parts = r._midi_parts(tree, project)
    # Match project_overview: only a positively identified Arranger
    # section can be excluded from the MIDI/audio selection census.
    complete = not r.tree_issues(tree, arrangement437=True)
    prefix = project.id + "."
    picks = tree.get("selected_track_refs")
    selected = None
    if (r._ok_reply(tree, project) and tree.get("selected_set_complete") is True
            and tree.get("track_selection_from_snapshot") is True
            and tree.get("formal_track_traversal_complete") is True
            and tree.get("unknown_selection_track_refs") == []
            and isinstance(picks, list) and all(isinstance(ref, str) for ref in picks)
            and len(set(picks)) == len(picks) and set(picks) <= tracks.keys()):
        selected = set(picks)
    audio, midi_count = [], 0
    for n in tree["nodes"]:
        if not isinstance(n, dict):
            continue
        typ = (n.get("typed_content_identity") or {}).get("kind")
        if typ == "midi_part" or n.get("native_concrete_class") == "MMidiPartEvent":
            midi_count += 1
        if (typ in ("audio_event","audio_part") and n.get("parent_event_ref") in tracks
                and isinstance(n.get("event_ref"), str)):
            audio.append(dict(id=prefix + n["event_ref"], kind=typ, selected=n.get("clip_selected")))
    out = dict(project_id=project.id, track_tree_complete=complete, audio_items=audio,
               tracks=[dict(id=prefix+ref, selected=True) for ref in (selected or ())],
               selected_part_ids=None, unavailable_on_build={})
    r._overview_selections(tree, selected, out)
    if complete and (parts or r.SELECTED in only.enabled) and midi_count == len(parts) == len({
            n["event_ref"] for n in parts}) and all(type(n.get("part_selected")) is bool for n in parts):
        out["selected_part_ids"] = [prefix + n["event_ref"] for n in parts if n["part_selected"]]
    return out


def _part_inventory15(candidates, parts, tracks):
    def located(n):
        ref, parent = n.get("event_ref"), n.get("parent_event_ref")
        path, ident = n.get("event_path"), n.get("typed_content_identity") or {}
        return (parent in tracks and isinstance(path, list) and path and path[:-1] == tracks[parent].get("event_path")
                and ident.get("generic_event_id", ref) == ref and ident.get("parent_event_ref", parent) == parent)
    # A trustworthy neighbour can still seed the existing audio selection read.
    usable = [part for part in parts if located(part.node)]
    if len({part.id for part in usable}) != len(usable):
        return False, []
    return len(candidates) == len(parts) == len(usable), usable


def _selection15(studio, session, project):
    from .host import TRACK_ROWS, project_reads, midi_parts, selected_clips
    if project.supports("inspect_overview_track_rows"):
        frame = studio._overview_track_rows(session, project, False)
    else:
        frame, = project_reads(session, project, f"{TRACK_ROWS}:{project.wire}")
    nodes = frame.get("tree") or []
    tracks = {n["event_ref"]: n for n in nodes if n.get("formal_track_compatible")}
    prefix = project.id + "."
    picks = frame.get("selected_track_refs")
    out = dict(project_id=project.id, selected_track_ids=None)
    if (frame.get("selected_set_complete") is True and isinstance(picks, list)
            and all(isinstance(ref, str) and ref in tracks for ref in picks)):
        out["selected_track_ids"] = [prefix + ref for ref in picks]
    native, kinds, total = {}, {}, 0
    for n in nodes:
        identity = n.get("typed_content_identity") or {}
        kind = identity.get("kind")
        if kind not in ("audio_event", "audio_part"):
            continue
        total += 1
        parent, ref, path = n.get("parent_event_ref"), n.get("event_ref"), n.get("event_path")
        if (parent in tracks and isinstance(ref, str) and isinstance(path, list)
                and path[:-1] == tracks[parent].get("event_path")
                and identity.get("generic_event_id") == ref and identity.get("parent_event_ref") == parent
                and n.get("native_primary_ref")):
            native[n["native_primary_ref"]] = prefix + ref
            kinds[prefix + ref] = kind
    candidates = [n for n in nodes if (n.get("typed_content_identity") or {}).get("kind") == "midi_part"
                  or n.get("native_concrete_class") == "MMidiPartEvent"]
    parts = midi_parts(frame, project)
    known_parts, _ = _part_inventory15(candidates, parts, tracks)
    if not known_parts:
        # A partial directory must not supply a Part path for an object read.
        return dict(out, selected_part_ids=None, selected_audio_event_ids=None, selected_audio_part_ids=None)
    midi, picked = selected_clips(session, parts, native, project)
    out["selected_part_ids"] = midi
    known = picked is not None and total == len(native) == len(kinds)
    for kind in ("audio_event", "audio_part"):
        out["selected_"+kind+"_ids"] = [key for key in picked if kinds.get(key) == kind] if known else None
    return out


def _selection_frame(studio):
    if not hasattr(type(studio), "_overview_track_rows"):
        return None
    from .. import facade as f
    with studio.mailbox.session() as session:
        try:
            project = f.active_project(session)
        except f.ReadChainOnly as only:
            return _selection16(session, only)
        except f.BridgeError as exc:
            if "No project is open (Cubase is at the Hub)" not in str(exc):
                raise
            return {"at_hub": True}
        return _selection15(studio, session, project)
