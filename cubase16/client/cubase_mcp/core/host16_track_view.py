"""Cubase 16 routes of project_select (tracks), tracks_group_to_folder, the view actions of track_organize, move_to_new_stack
without a hand selection, markers_edit(create) in a project without a fitting Marker track, and track_rename during a take.

The 15 code decides and words the answers (facade.py, adapters/track_ops.py). What differs on 16:
  * no Project window is looked up: the bridge selects each track itself, so the window token of the 15 wire is 0.
  * grouping into a new folder is one request without a preview, a selection or a receipt; one Cubase undo step.
  * mono / stereo of an existing track: 15's core/channel_configuration.py does the work; the answer adds what the change left in
    Cubase's undo history, because the bridge calls the channel's own setter instead of pressing the mixer button.
  * a rename during a take is reported as applied when the bridge read the new name back (15's client calls it unknown).
Reached through int's lane routes, except the rename only while the bridge says it serves the operation.
"""
from __future__ import annotations

from contextlib import contextmanager
from dataclasses import replace
import re

from .host16_track_lifecycle import TRACK_ROWS, _create, _features, _rows, _session
from . import host16_outcomes as O
from .track_create import _REF
from .mailbox import BridgeError

_VIEW = {"show_used_automation": "show_used", "expand_automation": "show_automation", "collapse_automation": "hide_automation",
         "expand_folder": "expand_folder", "collapse_folder": "collapse_folder"}
_FOLD = {"expand_folder": "collapse_folder", "collapse_folder": "expand_folder"}
_LAYOUT = {"read_channel_configuration": "track_layout_read_v1", "set_channel_configuration": "track_layout_v1"}
_HWND, _POLICY = "0", ":side_effect_policy=keep_native_behavior"


def _action(args, kwargs):
    return args[0] if args else kwargs.get("action")


def available(only, name, args, kwargs) -> bool:
    has = _features(only)
    if name == "track_rename":
        return True
    if name == "project_select":        # Parts have a route of their own
        from .host16_part_geometry import SELECT
        return (has.get("track_select_v1") is True and kwargs.get("tracks") is not None
                and (kwargs.get("parts") is None or has.get(SELECT) is True))
    if name == "tracks_group_to_folder":
        return has.get("track_new_folder_v1") is True
    if name == "markers_edit":
        return has.get("track_create_v1") is True and _action(args, kwargs) == "create"
    if name == "track_organize":
        action = _action(args, kwargs)
        return (action in _LAYOUT and has.get(_LAYOUT[action]) is True or action in _VIEW and has.get("track_view_v1") is True
                or action == "move_to_new_stack" and has.get("track_select_v1") is True and bool(kwargs.get("tracks")))
    return False


def route(name, studio, only, args, kwargs):
    if name == "track_organize":
        action = _action(args, kwargs)
        return (_view if action in _VIEW else _layout if action in _LAYOUT else _stack)(studio, only, *args, **kwargs)
    return {"track_rename": _rename, "project_select": _select, "tracks_group_to_folder": _group,
            "markers_edit": _marker}[name](studio, only, *args, **kwargs)


def _refs(studio, project, rows, names) -> list[str]:
    return list(dict.fromkeys(studio._resolve_track_id(project, rows, n).removeprefix(f"{project.id}.") for n in names))


def _native_selection(s):
    """P62 emits tracks and the selected set in one stable SELECTION. TREE has no selected bit for tracks."""
    from ..adapters.track_ops import _selection_ids
    from . import host16_reads as R
    project = s.project
    from .host16_ladder import _check_scope
    packet = s.real.call(f"{R.SELECTION}:{project.wire}")
    _check_scope(project, packet, project=True)
    if (not isinstance(packet, dict) or O.uncertain(packet)
            or packet.get("busy") is True or packet.get("active_project_unchanged") is False
            or packet.get("expected_pid", project.pid) != project.pid
            or packet.get("expected_root", project.root) != project.root
            or packet.get("active_root_unchanged", True) is not True
            or packet.get("two_track_snapshots_stable", True) is not True):
        raise BridgeError("The project or selection changed during the track read.", outcome="not_submitted")
    if ("tree" not in packet and packet.get("ok") is True and not packet.get("unknown_selection_track_refs")
            and packet.get("selected_set_complete", True) is True):
        return None  # Older replies: keep using the legacy TREE. Never splice two independent frames.
    tree, selected = packet.get("tree"), packet.get("selected_track_refs")
    if (not R._ok_reply(packet, project) or packet.get("active_root") is None
            or packet.get("formal_track_traversal_complete") is not True
            or not isinstance(tree, list) or not all(isinstance(n, dict) for n in tree)
            or packet.get("node_count", len(tree)) != len(tree)):
        raise BridgeError("Cubase did not return a stable track selection tree.", outcome="not_submitted")
    known = {n.get("event_ref") for n in tree if n.get("formal_track_compatible") is True}
    complete = (packet.get("selected_set_complete") is True and not packet.get("unknown_selection_track_refs")
                and _selection_ids(project, selected) is not None and set(selected) <= known)
    if complete and isinstance(packet.get("tracks"), list):
        chosen = set(selected)
        for row in packet["tracks"]:
            if (isinstance(row, dict) and (row.get("selection_known") is False
                    or type(row.get("selected")) is bool and row.get("selected") != (row.get("track_ref") in chosen))):
                complete = False
                break
    return {**packet, "formal_track_children_traversal_complete": True,
            "selected_set_complete": complete, "selected_track_refs": selected if complete else None}


# ---- selection
def _select_refs(lane, project, rows, target, checkpoint, *, add=False, unset=None) -> dict:
    """15 facade.py project_select, the track half. `unset`: "keep" = a selected track the bridge cannot deselect stays
    selected; "report" = one it cannot select stays out as well. Both are named in unset_track_ids."""
    from ..adapters.track_ops import _selection_ids, select_project_tracks
    current = rows.get("selected_track_refs")
    if rows.get("selected_set_complete") is not True or _selection_ids(project, current) is None:
        raise BridgeError("Cubase did not identify the active project's current track selection.", outcome="not_submitted")
    if add:
        # Merge against precisely the selection sent as the native precondition, never a second observation.
        target = list(dict.fromkeys(current + target))
    project = replace(project, capabilities=project.capabilities | {"select_project_tracks_current"})
    out = select_project_tracks(lane, project, current, target, hwnd=_HWND, checkpoint=checkpoint, use_current=True, unset=unset)
    receipt = lane.last
    left = _selection_ids(project, receipt.get("unset_track_refs")) if unset else None
    if left:
        out["unset_track_ids"] = left
    requested = set(out["requested_track_ids"])
    echoed = _selection_ids(project, receipt.get("requested_track_refs"))
    effective = out.get("effective_track_ids")
    if ("requested_track_refs" in receipt and (echoed is None or set(echoed) != requested)
            or "effective_model_target_refs" in receipt and (effective is None or not requested.issubset({*effective, *(left or [])}))
            or O.uncertain(receipt)):
        # Forwarded Folder/group members can add to the request. Missing requested tracks cannot count as success.
        out.update(status="incomplete", do_not_replay=True)
        out.setdefault("error", "The track selection receipt did not confirm the requested identities. Check project_overview.")
        if O.uncertain(receipt):
            out["result_unknown"] = True
    elif (receipt.get("ok") is False and out["status"] == "incomplete"
          and (type(receipt.get("bulk_selection_calls")) is int and receipt["bulk_selection_calls"] == 0
               or receipt.get("executed") is False and receipt.get("project_touched") is False)):
        out["result_unknown"] = False       # the bridge refused it before the first selection call
    if out.get("selection_complete") or out.get("result_unknown"):
        return out
    try:                                # a refusal can omit the observed set; the selection is never sent twice
        now = lane.call(f"{TRACK_ROWS}:{project.wire}")
        seen = _selection_ids(project, now.get("selected_track_refs")) if now.get("selected_set_complete") is True else None
    except BridgeError as exc:
        seen, out["read_error"] = None, str(exc)
    out.update(selected_track_ids=seen, selection_complete=seen is not None,
               selection_source="project_rows" if seen is not None else "unknown")
    expected = out.get("effective_track_ids", out["requested_track_ids"])
    if seen is None or set(seen) != set(expected):
        out["status"] = "incomplete"
        out.setdefault("error", "Cubase did not confirm the effective track selection.")
    return out


def _select(studio, only, *, tracks=None, parts=None, audio_events=None, audio_parts=None, add=False, checkpoint=None):
    if type(add) is not bool:
        raise ValueError("add must be a boolean.")
    if parts is not None or audio_events is not None or audio_parts is not None:
        # Explicit empty lists are clears, too. The 15 facade verifies every object (including native
        # clip support) before selecting any track. It then observes the Part set after a track change.
        from .host16_part_geometry import route as combined
        return combined("project_select", studio, only, (), dict(tracks=tracks, parts=parts,
                        audio_events=audio_events, audio_parts=audio_parts, add=add, checkpoint=checkpoint))
    def run(s, lane):
        rows, _ = _rows(lane, s.project, "selected")
        out = _select_refs(lane, s.project, rows, _refs(studio, s.project, rows, tracks), checkpoint, add=add)
        return {"project_id": s.project.id, "track_selection": out, "status": out["status"]}
    return _session(studio, only, "project_select", run)


def _give_back(lane, project, current, before, asked, known, changed, created=()) -> dict:
    """Select again what was selected before a command that needed its own selection. `current` is the last set the bridge
    reported; the bridge compares it with the live selection first, so a selection made by hand in between stays.
    One made while the command ran is already in `current`. So only a set this request made is replaced: the tracks it
    selected, or rows proven to belong to this particular new stack, possibly together with all selected layers.
    A new unrelated track, even one absent from the original tree, is never ours to deselect."""
    out = {"changed_for_command": changed, "restored": False}
    if not isinstance(current, list):
        return {**out, "reason": "The bridge did not report the selection after the command. It was left as it is."}
    now, asked = set(current), set(asked)
    if now == set(before):
        return {**out, "restored": True}
    owned = set(created) - set(known)
    ours = bool(now & owned) and (now <= owned or now - owned == asked)
    if not (changed and now == asked) and not ours:
        return {**out, "changed_for_command": changed, "selected_track_ids": [f"{project.id}.{r}" for r in current],
                "reason": "The selection after the command is not one this request made. It was left as it is."}
    try:
        back = _select_refs(lane, project, {"selected_track_refs": current, "selected_set_complete": True}, before, None, unset="report")
    except (BridgeError, ValueError) as exc:
        return {**out, "reason": str(exc), **({"result_unknown": True} if getattr(exc, "outcome", None) == "unknown" else {})}
    if back["status"] in ("applied", "no_change"):
        if back.get("unset_track_ids"):
            return {**out, "reason": "The bridge cannot select or deselect some of these tracks. The others are as before.",
                    "unset_track_ids": back["unset_track_ids"], "selected_track_ids": back.get("selected_track_ids")}
        return {**out, "restored": True}
    return {**out, "reason": back.get("error"), "selected_track_ids": back.get("selected_track_ids"),
            **({"result_unknown": True} if back.get("result_unknown") else {})}


def _stack(studio, only, action, *, tracks=None, checkpoint=None, **_):
    """Cubase's command works on the selected tracks: select them first, as 15 does before its own selection commands.
    What was selected before is selected again afterwards."""
    from ..facade16 import _new_stack, _stack_command

    def run(s, lane):
        _stack_command(s.ladder)   # no track selection to probe for a command that isn't served
        rows, _tree = _rows(lane, s.project, "moved")
        refs = _refs(studio, s.project, rows, tracks)
        if len(refs) > 8:  # native parseTracks, host16_stack_profile.hpp::kMaxLayers
            raise ValueError("This Cubase Stack command accepts at most eight distinct layers. Selection left unchanged.")
        # opStackCommand checks the same shortClass against kLayerClasses. Don't change selection
        # for a known impossible request. Unclassified tracks remain subject to Cubase's own check.
        for n in _tree:
            if (n.get("event_ref") in refs and n.get("native_concrete_class_verified") is True
                    and n.get("native_concrete_class") and n["native_concrete_class"] not in
                    ("MInstrumentTrackEvent", "MSamplerTrackEvent", "MDrumTrackEvent")):
                raise ValueError(f"{n['event_ref']} cannot be a Stack layer (instrument, sampler or drum required). "
                                 "Selection left unchanged.")
        selected = None
        before = seen = rows.get("selected_track_refs")
        if set(rows.get("selected_track_refs") or []) != set(refs) or rows.get("selected_set_complete") is not True:
            selected = _select_refs(lane, s.project, rows, refs, checkpoint, unset="keep")
            if selected["status"] == "incomplete":
                now = selected.get("selected_track_ids")
                unsent = selected.get("result_unknown") is False            # refused before Cubase got it
                same = set(now) == {f"{s.project.id}.{r}" for r in before} if now is not None else unsent
                listed = ", ".join(now or []) or "none"
                raise BridgeError(f"The tracks could not be selected for Cubase's command: {selected.get('error')}. No stack was made."
                                  + ("" if same else f" The track selection changed meanwhile. Selected now: {listed}. "
                                     "Nothing was sent to Cubase. Repeat the call." if unsent
                                     else " The track selection may have changed and was not given back. "
                                     + (f"Selected now: {listed}." if now is not None else "It could not be read.")),
                                  outcome="not_submitted" if unsent or same and not selected.get("result_unknown") else "unknown",
                                  request_id=selected.get("request_id"))
            seen = [t.removeprefix(f"{s.project.id}.") for t in selected.get("selected_track_ids") or []]
        # Bind IDs once, even if a name or the selected set changes before dispatch. Cubase checks
        # expected_tracks again immediately before execution.
        after = None
        try:
            out = _new_stack(studio, s, tracks, checkpoint, bound=(refs, seen))
            after = out.pop("selected_after", None)
        except BridgeError as exc:
            if selected is None:
                raise
            after = seen if exc.outcome == "not_submitted" else None
            out = {"status": "incomplete", "action": "move_to_new_stack",
                   "stack_outcome": exc.outcome or "unknown", "do_not_replay": True,
                   "automatic_retry_allowed": False, "error": str(exc)}
            if exc.request_id is not None:
                out["request_id"] = str(exc.request_id)
            if exc.outcome != "not_submitted":
                out["result_unknown"] = True
        if out.get("result_unknown"):       # nothing more is written after an unknown result
            if selected is not None:
                out["track_selection"] = {"changed_for_command": True, "restored": False, "reason": "The result of the "
                                          "command is not known, so nothing more was sent. The tracks may still be selected."}
        elif selected is not None or isinstance(after, list) and set(after) != set(before):
            created = set()
            if out.get("status") == "applied" and out.get("stack_track_id"):
                stack = out["stack"]
                created = {v.removeprefix(s.project.id + ".") for k in ("track_id", "midi_track_id", "group_track_id")
                           if isinstance(v := stack.get(k), str) and v.startswith(s.project.id + ".")}
            out["track_selection"] = _give_back(lane, s.project, after, before, seen,
                                                {n.get("event_ref") for n in _tree}, selected is not None, created)
        return out
    return _session(studio, only, "track_organize(move_to_new_stack)", run)


# ---- a new folder
def _group(studio, only, tracks, *, folder_name=None, checkpoint=None):
    if not tracks:
        raise ValueError("Provide at least one root track ID/name to group into a Folder.")
    if folder_name is not None and not str(folder_name).strip():
        folder_name = None

    def run(s, lane):
        project = s.project
        rows, _tree = _rows(lane, project, "grouped")
        refs = _refs(studio, project, rows, tracks)
        out = {"project_id": project.id, "folder_track_id": None, "requested_track_ids": [f"{project.id}.{r}" for r in refs],
               "grouped_track_ids": None, "status": "incomplete"}
        try:
            reply = lane.call(f"create_selected_tracks_new_folder:{project.wire}:hwnd={_HWND}:selected={','.join(refs)}{_POLICY}",
                              writes=True, checkpoint=checkpoint)
        except BridgeError as exc:
            out.update(request_id=str(exc.request_id) if exc.request_id is not None else None, error=str(exc))
            if exc.outcome == "unknown":
                out["result_unknown"] = True
            return out
        out["request_id"] = str(reply.get("id"))
        folder = reply.get("new_folder_ref")
        members = reply.get("grouped_track_refs")
        matched = (isinstance(members, list) and len(members) == len(refs)
                   and all(isinstance(r, str) for r in members) and set(members) == set(refs))
        ownership = reply.get("history_ownership") is True
        if (reply.get("ok") is True and reply.get("submitted") is True and not O.uncertain(reply)
                and reply.get("effect_verified") is True and reply.get("exact_members_verified") is True and matched
                and ownership and isinstance(folder, str) and _REF.fullmatch(folder) and folder not in refs):
            from ..adapters.track_ops import say_layer_numbers
            say_layer_numbers(reply, out)
            out.update(folder_track_id=f"{project.id}.{folder}", status="applied", folder_name=reply.get("new_folder_name"),
                       grouped_track_ids=out["requested_track_ids"],
                       undo_note="One Cubase undo step: undo_edit(scope='project_undo') while it is the latest edit.")
            return out
        out["error"] = reply.get("error") or "Cubase did not verify creating the Folder track."
        if reply.get("submitted") is False and not O.uncertain(reply):
            out.update(submitted=False, grouped_track_ids=[])
            return out
        label = reply.get("undo_label")
        # 15 takes a known failed grouping back. Only that native edit with its exact history label may be undone.
        held = s.turn.uncertain_write
        if (reply.get("submitted") is True and reply.get("session_changed") is not True and matched and ownership
                and reply.get("exact_members_verified") is False and reply.get("undo_available") is True
                and reply.get("error") == "new_folder_members_or_tree_effect_unverified"
                and type(reply.get("id")) is int and label == f"Codex folder track creation proof {project.pid} {reply['id']}"
                and s.turn.pending_receipt is None
                and (held is None or (held[0] == "create_selected_tracks_new_folder" and held[1].get("id") == reply.get("id")))):
            s.turn.uncertain_write = None
            try:
                back = lane.call(f"undo_created_tracks:{project.wire}:undo_label_hex={label.encode('ascii').hex()}", writes=True)
                if back.get("ok") is True and back.get("undo_result") is True and not O.uncertain(back):
                    out.update(unverified_edit_undone=True, grouped_track_ids=[], undo_request_id=str(back.get("id")))
                    return out
            except (BridgeError, ValueError):
                pass
            if s.turn.uncertain_write is None:
                s.turn.uncertain_write = held
        out.update(result_unknown=True, do_not_replay=True)
        return out
    out = _session(studio, only, "tracks_group_to_folder", run)
    if (folder_name is not None and isinstance(out, dict)
            and out.get("status") == "applied" and out.get("folder_track_id")
            and not out.get("result_unknown")):
        try:
            ren = _rename(studio, only, out["folder_track_id"], folder_name, checkpoint=checkpoint)
        except (BridgeError, ValueError) as exc:
            is_unk = isinstance(exc, BridgeError) and exc.outcome == "unknown"
            out.update(
                folder_renamed=False,
                rename_error=str(exc),
                do_not_replay=True,
                automatic_retry_allowed=False,
                **({"rename_result_unknown": True, "stage_outcome": "unknown"} if is_unk else {}),
            )
        else:
            if isinstance(ren, dict) and ren.get("status") in ("applied", "no_change") and not ren.get("result_unknown"):
                upd = {
                    "folder_name": folder_name,
                    "folder_renamed": True,
                }
                if ren.get("status") == "applied":
                    upd["undo_note"] = "Two Cubase undo steps (folder creation + rename): inspect project_history before calling undo_edit(scope='project_undo')."
                if ren.get("request_id"):
                    upd["rename_request_id"] = ren["request_id"]
                out.update(upd)
            else:
                is_unk = isinstance(ren, dict) and bool(ren.get("result_unknown"))
                out.update(
                    folder_renamed=False,
                    rename_error=(ren.get("error") if isinstance(ren, dict) else "Rename did not confirm."),
                    do_not_replay=True,
                    automatic_retry_allowed=False,
                    **({"rename_result_unknown": True, "stage_outcome": "unknown"} if is_unk else {}),
                )
    return out


# ---- fold and automation view
def _view(studio, only, action, *, track=None, tracks=None, scope=None, checkpoint=None, **_):
    """15 facade.py _set_track_visibility on the 16 session."""
    from .host import checked
    targets = ([track] if track is not None else []) + (tracks or [])
    scope = scope or ("tracks" if targets else "selection")
    if scope not in ("tracks", "selection", "all"):
        raise ValueError("Use scope='tracks', 'selection' or 'all'.")
    if scope == "tracks" and not targets:
        raise ValueError("scope='tracks' needs track or tracks.")
    if targets and scope != "tracks":
        raise ValueError("To name tracks, omit scope or use scope='tracks'. Use scope='selection' or 'all' without track names.")

    def run(s, lane):
        project = s.project
        wire, prefix = f"track_view_visibility:{project.wire}:action={_VIEW[action]}:scope={scope}", f"{project.id}."
        refs = []
        if targets:
            rows, _tree = _rows(lane, project, "changed")
            refs = sorted(_refs(studio, project, rows, targets), key=lambda ref: int(ref, 16))
            wire += ":tracks=" + ",".join(refs)
        reply = checked(lane, wire, writes=True, checkpoint=checkpoint)
        out = {key: reply[key] for key in ("status", "track_count", "native_command", "native_result", "view_confirmed",
                                            "history_unchanged", "error") if key in reply}
        out.update(project_id=project.id, request_id=str(reply.get("id")), scope=scope)
        if not refs and "native_command" in reply and "results" not in reply:
            out["view_confirmed"] = False     # global command returns a submission result, not observed rows
            return out
        seen, results = set(), []
        raw = reply.get("results")
        valid = isinstance(raw, list) and type(reply.get("track_count")) is int and reply["track_count"] == len(raw)
        for row in raw if isinstance(raw, list) else ():
            ref = row.get("track_ref") if isinstance(row, dict) else None
            if (not isinstance(ref, str) or not _REF.fullmatch(ref) or ref in seen
                    or type(row.get("changed")) is not bool or not isinstance(row.get("status"), str)):
                valid = False
                continue
            seen.add(ref)
            results.append({"track_id": prefix + ref, **{k: v for k, v in row.items() if k not in ("track_ref", "track_id")}})
        out.update(results=results, changed_count=sum(r["changed"] for r in results))
        if (not valid or refs and seen != set(refs) or O.uncertain(reply)
                or out.get("status") not in (("applied", "incomplete") if results else ("no_matching_tracks", "incomplete"))):
            out.update(status="incomplete", view_confirmed=False, do_not_replay=True)
            out.setdefault("error", "The returned view rows did not cover exactly the requested tracks. Check project_overview.")
        elif (out.get("status") == "applied" and results and out["changed_count"] == 0):
            out.update(status="no_change", already_in_requested_state=True,
                       note="All requested tracks were already in the requested visibility state; no lane visibility changed.")
        elif (action in _FOLD and out.get("status") == "applied" and out.get("history_unchanged") is True
              and (moved := [r["track_id"] for r in results if r["changed"]])):
            out.update(undo={"tool": "track_organize", "args": {"action": _FOLD[action], "tracks": moved}},
                       undo_note="View only, not in Cubase's Undo. This call puts it back.")
        return out
    return _session(studio, only, f"track_organize({action})", run)


# ---- mono / stereo of an existing track
_HISTORY = {"no_step": "Cubase made no step in the project's undo history for it: set the previous layout again to go back.",
            "one_new_step": "One step in the project's undo history: undo_edit(scope='project_undo') while it is the latest edit."}


class _LayoutLane:
    """Collect the bus ID in the existing, per-track layout poll. Do not retry the setter or prepare menus."""

    def __init__(self, session, lane):
        self.session, self.lane = session, lane
        self.replies, self.readback, self.outputs, self.inputs = {}, {}, {}, {}

    def output(self, ref, route="output"):
        """The track's scoped ID joins to a mixer channel. A namesake is never a fallback."""
        from .host16_mixer import routing_read
        try:
            current = routing_read(self.session, f"{self.session.project.id}.{ref}", route, None).get("current") or {}
            if type(current.get("native_id")) is int:
                return {current["native_id"]: current.get("name")}
        except (BridgeError, ValueError, KeyError, TypeError, AttributeError):
            pass                        # only the optional label is missing
        return {}

    def __getattr__(self, name):
        return getattr(self.lane, name)

    def _observe(self, pairs, envelope=None):
        # Keep the original ID evidence before track_create reduces each reply to its speaker layout.
        from .host16_context import _bound
        for ref, _ in pairs:
            self.readback.pop(ref, None)
        for item in ([envelope] if envelope is not None else []) + [r for _, r in pairs]:
            if (not _bound(self.session.project, item) or O.uncertain(item)
                    or item.get("read_only") is False or item.get("write_attempted") is True
                    or type(item.get("native_mutation_calls", 0)) is not int or item.get("native_mutation_calls", 0) != 0):
                raise BridgeError("The track layout read lost its project or read-only identity.",
                                  outcome="unknown", request_id=item.get("id") if isinstance(item, dict) else None)
        for ref, item in pairs:
            if ("track_ref" in item or item.get("ok") is True) and item.get("track_ref") != ref:
                raise BridgeError("The track layout read returned a different track.",
                                  outcome="unknown", request_id=item.get("id"))
            if (item.get("ok") is True and item.get("track_ref") == ref and item.get("read_only") is True
                    and item.get("two_reads_stable") is True and item.get("native_mutation_calls") == 0):
                self.readback[ref] = item

    def _observe_page(self, command, reply):
        # Only the pure layout pages from read_track_configurations(..., kind="auto").
        # A refused read_batch is allowed to fall through to read_items' existing transaction.
        from .host16_batch import items_of
        op = command.partition(":")[0]
        project = self.session.project
        if op == "inspect_project_track_channel_settings_batch":
            prefix = f"{op}:{project.wire}:tracks="
            if reply.get("ok") is not True or not command.startswith(prefix) or not command.endswith(":kind=auto"):
                return
            refs = command[len(prefix):].removesuffix(":kind=auto").split(",")
        else:
            if reply.get(op) is not True:
                return
            wires = items_of(command)
            prefix = f"inspect_project_track_channel_settings:{project.wire}:track_ref="
            if not wires or not all(c.startswith(prefix) and c.endswith(":kind=auto") for c in wires):
                return
            refs = [c[len(prefix):].removesuffix(":kind=auto") for c in wires]
        rows = reply.get("items")
        if (isinstance(rows, list) and len(rows) == len(refs) and len(set(refs)) == len(refs)
                and all(_REF.fullmatch(r) for r in refs)):
            self._observe(list(zip(refs, rows)), reply)

    def call(self, command, **kw):
        writing = command.startswith("set_project_track_channel_settings:")
        reading = command.startswith("inspect_project_track_channel_settings:")
        if not (reading or writing):
            reply = self.lane.call(command, **kw)
            if not kw.get("writes") and command.startswith(("read_batch:", "transaction:",
                                                           "inspect_project_track_channel_settings_batch:")):
                self._observe_page(command, reply)
            return reply
        ref = command.partition(":track_ref=")[2].partition(":")[0]
        if writing:
            before = self.readback.pop(ref, None)  # no preflight snapshot masquerading as an independent readback
            self.inputs.pop(ref, None)
            if before and before.get("kind") == "audio" and before.get("input_available") is True:
                self.inputs[ref] = self.output(ref, "input")
            self.outputs[ref] = self.output(ref)
        from .prewrite_refusals import PreWriteRefusal
        try:
            reply = self.lane.call(command, **kw)
        except PreWriteRefusal as exc:
            if not writing or exc.code != "channel_configuration_control_unavailable":
                raise
            raise BridgeError(str(exc), outcome="not_submitted", request_id=exc.request_id) from exc
        if reading:
            self._observe([(ref, reply)])
        elif reply.get("submitted") is True and reply.get("track_ref") == ref:
            self.replies[ref] = reply
        elif (reply.get("submitted") is False and reply.get("error") == "channel_configuration_control_unavailable"
              and reply.get("write_attempted") is False and reply.get("ok") is False):
            # 15's fallback would click a strip via its UI bridge. 16 has no such fallback.
            raise BridgeError("channel_configuration_control_unavailable on Cubase 16. No switch was pressed.",
                              outcome="not_submitted", request_id=reply.get("id"))
        return reply

    def _input_change(self, ref, row, read, reply):
        # Input labels in the old menu are often absent from the new one (Stereo In -> Left).
        # The names are optional. Derive change strictly from the IDs on the same channel.
        def valid(v):
            return v if type(v) is int else None
        checked = read.get("input_checked") is True
        if not checked and "input_bus_id_before" not in reply:
            return
        old = valid(reply.get("input_bus_id_before"))
        first = valid(reply.get("input_bus_id_after"))
        seen = valid(read.get("native_input_bus_id")) if read.get("input_available") is True else None
        new = seen if checked else first
        moved = None if old is None or new is None else old != new
        row["input_bus_changed"] = moved
        row["input_bus_source"] = "layout_readback" if checked else "setter_receipt"
        row["input_bus_id_at_setter"] = first
        labels = self.inputs.get(ref, {})
        row["input_before"] = {"native_id": old, "name": labels.get(old)}
        if new is not None and new not in labels:
            from .mailbox import ModalDialogUp
            try:
                labels = self.output(ref, "input")
            except ModalDialogUp as exc:
                row["input_label_unavailable"] = str(exc)
        row["input_after"] = {"native_id": new, "name": labels.get(new)}
        if checked and first is not None and new is not None and first != new:
            row["input_changed_after_setter"] = True
        if moved:
            row["input_note"] = "Cubase also changed the input. To choose another one, use routing_set(route='input')."

    def describe(self, ref, row):
        """A bus ID can change on Cubase's next idle turn. Keep the synchronous observation as separate evidence."""
        read = self.readback.get(ref) or {}
        if read.get("kind") != row.get("kind"):
            read = {}
        polled = read.get("native_output_bus_id") if read.get("output_available") is True else None
        if type(polled) is not int:
            polled = None
        # An old audio reply has output_available=false and a placeholder zero, even for a routed track.
        checked = read.get("output_checked") is True or read.get("output_available") is True
        reply = self.replies.get(ref)
        if reply is None:
            if checked:
                row["output_bus_id"] = polled
            if row.get("kind") == "audio" and read.get("input_checked") is True:
                v = read.get("native_input_bus_id")
                row["input_bus_id"] = v if read.get("input_available") is True and type(v) is int else None
            return
        if (row.get("submitted") is not True or reply.get("kind") != row.get("kind")
                or reply.get("expected") != row.get("before") or reply.get("target") != row.get("requested")):
            return
        row["method"] = "native_channel_setter"
        if row.get("kind") == "audio":
            self._input_change(ref, row, read, reply)
        row["project_history"] = reply.get("project_history")
        row["undo_note"] = (_HISTORY.get(reply.get("project_history"), "What it left in the undo history is not known: read project_history before an undo.")
                            + " A MixConsole History step, if Cubase makes one, appears later and was not read.")
        old, immediate = reply.get("output_bus_id_before"), reply.get("output_bus_id_after")
        old = old if type(old) is int else None
        immediate = immediate if type(immediate) is int else None
        new = polled if checked else immediate
        row["output_bus_source"] = "layout_readback" if checked else "setter_receipt"
        row["output_bus_id_at_setter"] = immediate
        moved = old != new if old is not None and new is not None else None
        if (not checked and reply.get("output_bus_changed") is not moved):
            moved = None                # incomplete or internally inconsistent legacy evidence
        row["output_bus_changed"] = moved
        row["output_before"] = {"native_id": old, "name": self.outputs.get(ref, {}).get(old)}
        from .mailbox import ModalDialogUp
        try:
            names = self.output(ref) if moved is True else self.outputs.get(ref, {})
        except ModalDialogUp as exc:
            # A new dialog cannot invalidate the setter and poll that already finished.
            names = {}
            row["output_label_unavailable"] = str(exc)
        row["output_after"] = {"native_id": new, "name": names.get(new)}
        if checked and new is not None and immediate is not None and immediate != new:
            row["output_changed_after_setter"] = True
            row["undo_note"] += f" The output was bus {immediate} at the switch and bus {new} on readback."
        if moved:
            row["undo_note"] += (f" The output changed from {row['output_before']['name'] or f'bus {old}'} to "
                                 f"{row['output_after']['name'] or f'bus {new}'}: the previous layout alone may not bring it back. "
                                 "Check it with routing_read, and set it with routing_set(route='output').")
        elif moved is None:
            row["undo_note"] += " Whether the output changed could not be read: check it with routing_read."


def _layout(studio, only, action, *, track=None, tracks=None, scope=None, channel_configuration=None, checkpoint=None, **_):
    """15 facade.py track_organize(read / set_channel_configuration)."""
    from .channel_configuration import configure
    writing = action == "set_channel_configuration"
    if writing and channel_configuration not in ("mono", "stereo"):
        raise ValueError("Pass channel_configuration='mono' or 'stereo'.")

    def run(s, lane):
        # Match channel_configuration._resolve; a plain TREE has no selected-track set.
        s.turn.layout_selection = track is None and not tracks and scope in (None, "selection")
        lane = _LayoutLane(s, lane)
        out = configure(studio, lane, s.project, track, tracks, scope, channel_configuration if writing else None, checkpoint)
        for row in out["results"]:
            ref = row["track_id"].removeprefix(f"{s.project.id}.")
            lane.describe(ref, row)
        if lane.replies:
            out["host_confirmation_box"] = "Cubase's own question before a layout change is not shown on this route."
            if any("input_bus_changed" in r for r in out["results"]):
                out["input_changed_track_ids"] = [r["track_id"] for r in out["results"] if r.get("input_bus_changed") is True]
                out["input_unknown_track_ids"] = [r["track_id"] for r in out["results"]
                                                  if "input_bus_changed" in r and r["input_bus_changed"] is None]
            out["output_changed_track_ids"] = [r["track_id"] for r in out["results"] if r.get("output_bus_changed") is True]
            out["output_unknown_track_ids"] = [r["track_id"] for r in out["results"]
                                               if "submitted" in r and r["submitted"] is not False and r.get("output_bus_changed") is None]
        return out
    return _session(studio, only, f"track_organize({action})", run)


# ---- a marker in a project without a fitting Marker track
def _marker(studio, only, action, *, track=None, marker_type=None, end=None, checkpoint=None, **kw):
    """15 facade.py markers_edit(create): the Marker track is made first when none fits, and the answer says so."""
    from ..facade16 import _run, markers_edit
    from .track_create import TrackSpec
    kw.update(marker_type=marker_type, end=end, checkpoint=checkpoint)
    if marker_type == "cycle" and end is None:
        return markers_edit(studio, only, action, track=track, **kw)
    found = _run(studio, only, "markers_edit", lambda v: v.markers_edit("read"))["tracks"]
    id_like = isinstance(track, str) and bool(re.fullmatch(r"(?:[0-9]+\.)*[0-9a-fA-F]{6,16}", track.strip()))
    wanted = track.strip() if isinstance(track, str) else ""

    def fits(t):
        return track in (t.get("track_id"), t.get("track_ref")) or isinstance(t.get("name"), str) and t["name"].casefold() == wanted.casefold()
    if found and (track is None or id_like or any(fits(t) for t in found)):
        return markers_edit(studio, only, action, track=track, **kw)
    made = _create(studio, only, [TrackSpec(kind="marker", name=wanted if wanted and not id_like else "Markers")], checkpoint=checkpoint)
    if made.get("status") != "applied" or not made.get("tracks"):
        raise BridgeError(f"No Marker Track matched and creating one failed: {made.get('error') or made}",
                          outcome=made.get("outcome") or "unknown", request_id=made.get("failed_request_id"))
    new = made["tracks"][0]
    try:
        out = markers_edit(studio, only, action, track=new["id"], **kw)
    except (BridgeError, ValueError) as exc:        # the new track stays: say so instead of leaving it to be found
        exc.args = (f"{exc} The Marker track {new['name']!r} ({new['id']}) was created for it and is still there.",)
        raise
    out["created_marker_track"] = new
    out["note"] = ((f"No Marker track was named {track!r}; " if track and found else "The project had no Marker track; ")
                   + f"created {new['name']!r} and added the marker to it.")
    return out


# ---- rename
def refresh_rename_target(studio, session, project, target, occurrence_index, identity, name, refused):
    """A stale snapshot refusal permits a refresh, not a change of target or of its observed name."""
    from .host import checked
    from .host16_context import _bound

    def stop(reason, current=None, resolved=None, **facts):
        return [], {**refused, "first_refusal": dict(refused), "outcome": "not_submitted", "submitted": False,
                    "automatic_retry_allowed": False, "retry_skipped": reason, "refreshed_track_identity": resolved,
                    "requested_name": refused.get("after_name"), "after_name": current, "name_now": current, **facts,
                    "error": "Could not confirm the same track and name after refusal. No second rename was sent."}

    try:
        tree = checked(session, f"inspect_project_track_tree:{project.wire}")
    except BridgeError as exc:
        if exc.pending_batch or exc.outcome != "not_submitted":
            raise
        return stop("rename_refresh_failed", read_error=str(exc))
    nodes = tree.get("nodes")
    if (not _bound(project, tree) or tree.get("two_track_snapshots_stable", True) is not True
            or not isinstance(nodes, list) or tree.get("node_count", len(nodes)) != len(nodes)
            or not all(isinstance(node, dict) for node in nodes)):
        return stop("rename_refresh_unstable")
    original = identity.removeprefix(f"{project.id}.")
    current = next((n.get("name") for n in nodes if n.get("event_ref") == original), None)
    try:
        resolved = studio._resolve_track_id(project, {"tree": nodes}, target, occurrence_index=occurrence_index)
    except (BridgeError, ValueError):
        # A missing or now ambiguous name may result from an intervening edit.
        resolved = None
    if resolved != identity or current != name:
        return stop("rename_target_changed", current, resolved)
    return nodes, None


def _taken(reply) -> bool:
    return reply.get("undo_bracket") == "unavailable_while_recording" and reply.get("receipt_kept") is False


def _rename(studio, only, track, new_name, **kw):
    from ..facade16 import _run
    from .transaction import TAKE_NOTE
    seen: dict = {}

    def call(view):
        opened = view.mailbox.session

        @contextmanager
        def session(*a, **k):
            with opened(*a, **k) as s:
                native = s.native

                def watched(command, **options):
                    reply = native(command, **options)
                    if command.startswith("rename_track_by_ref:"):
                        seen.clear()
                        seen.update(reply)
                        if _taken(reply):       # nothing to keep, nothing to undo
                            s.turn.pending_receipt = None
                    return reply
                s.native = watched
                yield s
        view.mailbox.session = session
        return view.track_rename(track, new_name, **kw)
    from .host16_reads import _remember_rename312
    out = _run(studio, only, "track_rename", call)
    if not _taken(seen):
        return _remember_rename312(out)
    out.pop("result_unknown", None)
    if seen.get("ok") is True and seen.get("effect_verified") is True:
        out.pop("error", None)
        out.update(status="applied", recording=True, name_now=new_name, note=TAKE_NOTE)
    else:
        out.update(status="incomplete", recording=True, error="Cubase did not apply the rename while it was recording. The name is unchanged.")
    return _remember_rename312(out)
