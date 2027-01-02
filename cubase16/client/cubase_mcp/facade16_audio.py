"""The Cubase 16 routes of the EXISTING audio event tools (audio_event_edit, audio_events_delete, audio_import).

Each runs the 15 adapters on one Session16 whose AudioLane (core/host16_audio_edit.py) reads the project once and judges
every reply once. What differs from the 15 orchestration, and why:
  * one request makes one edit: no clear-and-set for a replaced fade, no copy-and-delete for a move, no resend of a
    refused copy, no removal of copies already made. The bridge says what it applied and the result says it too;
  * a list (move / trim, gain / mute, fades, delete, copies) goes to the bridge as one request, which is one undo step as on 15.
    16 has no transactions that could join several requests: past the size of one request (64 events, 512 copies, about
    8 KB) every request is a step of its own. `undo_steps` counts them and `undo_note` says so then;
  * a list stops at the first unknown result, at an open receipt and at any refusal that would meet the remaining items
    as well. `not_run` names what was not sent.
"""
from __future__ import annotations

from contextlib import contextmanager
import math

from .adapters import audio_event_ops as A
from .core import host16_audio_edit as E
from .core.batch_result import SUCCESS, batch_status
from .core.mailbox import BridgeError, ModalDialogUp
from .facade16 import _run, _View

_GEOMETRY_ACTIONS = ("move", "trim_left", "trim_right")
_OP = {**dict.fromkeys(_GEOMETRY_ACTIONS, "edit_audio_event_geometry"), "set_properties": "edit_audio_event_properties",
       "set_fades": "edit_audio_event_fades", "duplicate": "duplicate_audio_event", "split": "split_audio_event",
       "crossfade": "create_crossfade", "remove_crossfade": E.UNFADE,
       "create_sampler_track": E.SAMPLER296}


def _part_child(project, target):
    from .core.host16_reads import is_audio_child_id
    from .core.arrangement import audio_child_refs
    if not isinstance(target, str) or not is_audio_child_id(target):
        return None
    refs = audio_child_refs(project, target)
    if not refs or refs[0] == refs[1]:
        raise BridgeError("Audio Part child ID outside the active project or invalid. "
                          "Use arrangement_read for current IDs.", outcome="not_submitted")
    return ".".join(refs)


class _AudioView(_View):
    def _match_audio_event(self, project, target, audio_nodes, **kwargs):
        if _part_child(project, target):
            raise BridgeError("Audio Part children support set_properties for gain_db and/or muted only. "
                              "Use audio_event_read for the child.", outcome="not_submitted")
        if isinstance(self.mailbox, _Held) and not target.startswith(project.id + "."):
            self.mailbox._session.audio.fill_display_names(target, audio_nodes)
        return super()._match_audio_event(project, target, audio_nodes, **kwargs)

    def _audio_import_converting(self, *args, track, **kwargs):
        self._wav_destination = (track, None)
        try:
            return super()._audio_import_converting(*args, track=track, **kwargs)
        finally:
            self._wav_destination = None

    def _resolve_track_id(self, project, rows, target, **kwargs):
        resolved = super()._resolve_track_id(project, rows, target, **kwargs)
        # The first adapter call resolves names BEFORE WAV preflight can reject a local encoding.
        if (getattr(self, "_wav_destination", None) == (target, None)
                and kwargs.get("allowed_families") == ("native_audio_track_event",)):
            self._wav_destination = (target, resolved)
        return resolved

    def _audio_import_raw(self, *args, track=None, **kwargs):
        # Exact IDs use the existing native owner checks or, on older bridges, exact row lookup.
        binding = getattr(self, "_wav_destination", None)
        if binding and track == binding[0] and binding[1]:
            track = binding[1]
        return super()._audio_import_raw(*args, track=track, **kwargs)

    def _import_converted_copy(self, source_path, reason, first, once):
        from pathlib import Path
        from .core import host16_project as P
        from .core.host import active_project

        # The format refusal is local. A rate refusal comes from the first native request.
        if reason == "sample_rate" and not _import_declined16(first):
            return first
        try:
            with self.mailbox.session() as s:
                project = active_project(s)
                target313 = getattr(self, "_wav_destination", None)
                if target313 and target313[1] is None and "audio_import_track_ref" in project.capabilities:
                    from .core.host import project_track_grid
                    name313 = target313[0]
                    if not isinstance(name313, str) or not name313.startswith(project.id + "."):
                        raise BridgeError("The import target no longer belongs to the active project.",
                                          outcome="not_submitted")
                    rows313, _ = project_track_grid(s, project, False)
                    self._resolve_track_id(project, rows313, name313, allowed_families=("native_audio_track_event",))
                doc = P.document(s.real, project)
            if doc["status"] not in ("saved", "unsaved"):
                raise BridgeError(doc.get("why") or "unverified project document")
        except BridgeError as exc:
            return {**first, "interrupted": True, "automatic_retry_allowed": False,
                    "error": f"Could not verify the active project for WAV conversion: {exc}. No converted file was made."}

        # This view lives for one call. The next native request still verifies the target and project.
        self._wav_folder = Path(doc["path"]).parent if doc["path"] else None
        return super()._import_converted_copy(source_path, reason, first, once)

    def _project_folder(self, binding=None):
        if hasattr(self, "_wav_folder") and binding is None:
            return self._wav_folder
        return super()._project_folder(binding)

    def _project_audio_folder_rate(self):
        # Older bridges and local format rejections may lack the Pool rate.
        # Use the 15 heuristic on the same verified folder, without reopening a path query.
        if not hasattr(self, "_wav_folder"):
            return super()._project_audio_folder_rate()
        folder = self._wav_folder / "Audio"
        rates: set[int] = set()
        try:
            for wav in sorted(folder.glob("*.wav"))[:40]:
                with wav.open("rb") as fh:
                    head = fh.read(64)
                if head[:4] == b"RIFF" and head[8:12] == b"WAVE" and head[12:16] == b"fmt ":
                    rates.add(int.from_bytes(head[24:28], "little"))
        except OSError:
            return None
        return rates.pop() if len(rates) == 1 else None


class _Held:
    """The view's mailbox while the call's one session is open: the 15 methods join it instead of opening their own."""

    def __init__(self, mailbox, session) -> None:
        self._mailbox, self._session = mailbox, session

    def __getattr__(self, name):
        return getattr(self._mailbox, name)

    @contextmanager
    def session(self):
        yield self._session


def _on_one_session(studio, only, tool, body):
    def run(view):
        with view.mailbox.session() as s:
            outer, view.mailbox = view.mailbox, _Held(view.mailbox, s)
            try:
                return _annotate(s, body(view, s, s.project))
            finally:
                view.mailbox = outer
    return _run(studio, only, tool, run, _AudioView)


def _annotate(s, value):
    """History facts the 15 result has no member for, and the scope of every mute flag."""
    if isinstance(value, list):
        return [_annotate(s, v) for v in value]
    if not isinstance(value, dict):
        return value
    out = {k: _annotate(s, v) if k != "native_reply" else v for k, v in value.items()}
    note = s.audio.notes.get(str(out.get("request_id")))
    if note:
        if "history_note" in note:
            out.pop("retain_request_id", None)
        out.update(note)
    if type(out.get("muted")) is bool:
        out.setdefault("muted_scope", E.MUTE_SCOPE)
    return out


def _each(s, items, run, *, stop=False) -> tuple[list[dict], list]:
    """run(item) one after the other -> (one row per item that was tried, the items that were not).
    stop: the items build on each other, so the first one that is not applied ends it."""
    rows, lane = [], s.audio
    items = list(items)
    for i, item in enumerate(items):
        try:
            row = run(item)
        except (BridgeError, ValueError, ModalDialogUp) as exc:
            if isinstance(exc, ModalDialogUp) and not lane.applied:
                raise
            unknown = getattr(exc, "outcome", None) == "unknown"
            row = {"status": "incomplete" if unknown else "refused", "error": str(exc)}
        except Exception as exc:             # the call was cancelled between two items: say what exists
            if not lane.applied:
                raise
            row, lane.halt = {"status": "not_attempted", "error": str(exc)}, str(exc) or "cancelled"
        rows.append(row)
        if lane.halt or s.turn.pending_receipt is not None or stop and row.get("status") != "applied":
            return rows, items[i + 1:]
    return rows, []


def _steps(s) -> int:
    return s.audio.applied - sum(n.get("merged_into_previous_undo_step") is True for n in s.audio.notes.values())


def _finish(s, out: dict, not_run: list) -> dict:
    out["undo_steps"] = _steps(s)
    if s.audio.halt:
        out["stopped"] = s.audio.halt[:600]
    if not_run:
        out["not_run"] = not_run
    return out


# ------------------------------------------------------------------------------------------------ audio_event_edit
def _resolve_audio_ids(view, project, nodes):
    index = {}
    for n in nodes:
        ref = n["event_ref"]
        key = f"{project.id}.{ref}"
        if key in index:
            raise BridgeError(f"Ambiguous audio event {key}. Refresh arrangement_read.", outcome="not_submitted")
        index[key] = (n["event_path"], ref)
    def resolve(target):
        if type(target) is str and target in index:
            return index[target]
        return view._match_audio_event(project, target, nodes)
    return resolve


def _select_sampler296(s, project, rows, target, checkpoint):
    """Use the existing Project clip compare/exchange. No second change or selection restore."""
    from .adapters.track_ops import _selection_ids
    old = {"midi_part": [], "audio_event": [], "audio_part": []}
    def wire(row):
        ref, path = row.get("event_ref"), row.get("event_path")
        if (not isinstance(ref, str) or not E._HANDLE.fullmatch(ref) or not isinstance(path, list)
                or not path or any(type(n) is not int or n < 0 for n in path)):
            raise BridgeError("Cannot identify a selected clip in the current Project.")
        return ".".join(map(str, path)) + "," + ref
    for row in rows:
        kind = (row.get("typed_content_identity") or {}).get("kind")
        if kind in old and row.get("part_selected" if kind == "midi_part" else "clip_selected") is True:
            old[kind].append(wire(row))
    wanted = wire(target)
    if old == {"midi_part": [], "audio_event": [wanted], "audio_part": []}:
        return {"status":"no_change", "selection_mutation_calls":0, "source":"project_tree"}
    def observed(kind):
        return ";".join(old[kind]) or "none"
    command = (f"set_project_midi_part_selection:clips=1:{project.wire}:hwnd=0"
               f":expected_selected={observed('midi_part')}:expected_audio={observed('audio_event')}"
               f":parts=none:audio_events={wanted}:expected_audio_parts={observed('audio_part')}:audio_parts=none")
    reply = s.native(command, writes=True, checkpoint=checkpoint)
    if reply.get("selection_mutation_calls"):
        s.turn.mutated = True
    selection = {k:reply[k] for k in ("selection_mutation_calls", "history_unchanged",
                 "track_selection_unchanged", "selection_expanded_by_host", "other_selected_after") if k in reply}
    if reply.get("id") is not None:
        selection["request_id"] = str(reply["id"])
    if reply.get("current_selected_set_complete") is True:
        for key in ("selected_part_ids","selected_audio_event_ids","selected_audio_part_ids"):
            selection[key] = _selection_ids(project, reply.get("current_"+key))
    if (reply.get("ok") is True and reply.get("effect_verified") is True and not reply.get("error")
            and reply.get("selection_tree_and_history_preserved") is True
            and reply.get("other_selected_after") == 0 and reply.get("selection_expanded_by_host") is not True
            and selection.get("selected_part_ids") == [] and selection.get("selected_audio_part_ids") == []
            and selection.get("selected_audio_event_ids") == [f"{project.id}.{target['event_ref']}"]
            and s.turn.uncertain_write is None):
        return dict(selection, status="applied" if reply.get("selection_mutation_calls") else "no_change")
    return dict(selection, status="incomplete", error=reply.get("error") or
                "The selection changed, expanded or was not confirmed. No sampler command was sent.")


def _create_sampler296(s, project, event, checkpoint):
    from .adapters.track_ops import resolve_audio_events, _selection_ids
    from .facade import _forget_track_joins
    rows = s.audio.tree()["nodes"]
    events, _ = resolve_audio_events(project, {"tree":rows}, [event], [])
    target = events[event]
    ref, track = target["event_ref"], target["parent_event_ref"]
    out = dict(action="create_sampler_track", status="incomplete", project_id=project.id,
               source_event_id=event, source_track_id=f"{project.id}.{track}", sampler_submitted=False,
               sample_loaded=None, sample_status="unobserved", automatic_retry=False)
    stage = "selection"
    try:
        pick = out["selection_before_command"] = _select_sampler296(s, project, rows, target, checkpoint)
        if pick["status"] == "incomplete":
            return dict(out, error=pick["error"], outcome="partially_applied" if s.turn.mutated else "not_submitted",
                        do_not_replay=True)
        # Selection changes r.flags in the event token. Never bind a pre-selection token.
        stage = "event_state"
        s.audio.rows.pop(ref, None)
        s.audio.prime([ref], peers=False, checkpoint=checkpoint)
        row = s.audio.rows[ref]
        token = row.get("state_token")
        if (not isinstance(token, str) or not E._TOKEN64.fullmatch(token) or row.get("event_id") != ref
                or row.get("parent_event_ref",track) != track or row.get("event_path") != target["event_path"]):
            raise BridgeError("The source event, track or edit token changed before the sampler command.")
        stage = "sampler_command"
        try:
            reply = s.call(f"{E.SAMPLER296}:{project.wire}:track_id={track}:event_id={ref}:token={token}",
                           writes=True, checkpoint=checkpoint)
        finally:
            _forget_track_joins()
    except (BridgeError, ValueError, ModalDialogUp) as exc:
        if not s.turn.mutated and getattr(exc, "outcome", "not_submitted") == "not_submitted":
            raise
        unknown = s.turn.uncertain_write is not None or (
            stage != "event_state" and getattr(exc, "outcome", "not_submitted") != "not_submitted")
        if unknown and stage == "sampler_command":
            out["sampler_submitted"] = None
        if getattr(exc, "request_id", None) is not None:
            out["request_id"] = str(exc.request_id)
        return dict(out, error=str(exc).replace("Nothing was written.", "No sampler command was submitted."),
                    failed_stage=stage, result_unknown=unknown, do_not_replay=True,
                    outcome="unknown" if unknown else "partially_applied")
    if reply.get("id") is not None:
        out["request_id"] = str(reply["id"])
    for k in ("native_result", "history_before", "history_after", "history_entries", "submit_count",
              "source_event_present", "source_event_selected", "new_sampler_count", "new_sampler_selected",
              "formal_command_receiver_verified", "host_calls_this_request"):
        if k in reply:
            out[k] = reply[k]
    if "selected_track_refs" in reply:
        out["selected_track_ids"] = _selection_ids(project,reply.get("selected_track_refs"))
        out["unknown_selection_track_ids"] = _selection_ids(project,reply.get("unknown_selection_track_refs"))
        out["selected_set_complete"] = (reply.get("selected_set_complete") is True
            and out["selected_track_ids"] is not None and out["unknown_selection_track_ids"] == [])
    new = reply.get("created_track_ref")
    out["sampler_submitted"] = reply.get("submitted")
    if (reply.get("ok") is True and not reply.get("error") and reply.get("effect_verified") is True
            and reply.get("submitted") is True and reply.get("write_attempted") is True
            and type(reply.get("submit_count")) is int and reply["submit_count"] == 1
            and reply.get("result_unknown") is False and reply.get("automatic_retry") is False
            and reply.get("command") == "Audio|Create Sampler Track" and reply.get("source_event_ref") == ref
            and reply.get("source_track_ref") == track and reply.get("source_event_present") is True
            and type(reply.get("new_sampler_count")) is int and reply["new_sampler_count"] == 1
            and isinstance(new,str) and E._HANDLE.fullmatch(new) and all(n.get("event_ref") != new for n in rows)
            and s.turn.uncertain_write is None):
        s.turn.mutated = True
        return dict(out, status="applied", outcome="applied", track_id=f"{project.id}.{new}",
                    created_track_id=f"{project.id}.{new}", verified_scope="new_sampler_track_and_source_event_presence",
                    note="Look up the current mixer channel by track ID after Undo/Redo. Sample data was not read.")
    if (reply.get("ok") is False and reply.get("submitted") is False and reply.get("write_attempted") is False
            and type(reply.get("submit_count")) is int and reply["submit_count"] == 0
            and reply.get("result_unknown") is False and not E.C.executed(reply) and not new):
        return dict(out,error=reply.get("error") or "Sampler command refused.",
                    outcome="partially_applied" if s.turn.mutated else "not_submitted",do_not_replay=s.turn.mutated)
    s.turn.hold(E.SAMPLER296,reply)
    return dict(out,error=reply.get("error") or "Sampler command not confirmed. Inspect project_overview before editing.",
                outcome="unknown",result_unknown=True,do_not_replay=True)


# Applied inside facade16_audio.py only. Both variants use the same scoped selection and W2 handler.
def _shift407(view, s, project, event, action, checkpoint):
    from .core import host16_audio as audio407
    from .core.prewrite_refusals import PreWriteRefusal
    from .adapters.track_ops import _selection_ids
    from math import isclose
    op="audio_event_"+action
    E.require(s,"audio_event_edit("+action+")",op)
    rows=s.audio.tree()["nodes"]
    nodes=s.audio.nodes()
    kinds=("midi_part","audio_event","audio_part")
    previous={k:[] for k in kinds}
    def item(n):
        key,path=n.get("event_ref"),n.get("event_path")
        if (not isinstance(key,str) or not E._HANDLE.fullmatch(key) or not isinstance(path,list) or
                not path or any(type(i) is not int or i<0 for i in path)):
            raise BridgeError("Cannot identify the current clip selection.",outcome="not_submitted")
        return (".".join(map(str,path)),key)
    for row in rows:
        kind=(row.get("typed_content_identity") or {}).get("kind")
        if kind in previous and row.get("part_selected" if kind=="midi_part" else "clip_selected") is True:
            previous[kind].append(item(row))
    explicit=event!="@selected"
    if explicit:
        resolve=_resolve_audio_ids(view,project,nodes)
        by_ref={row["event_ref"]:row for row in nodes}
        wanted=[item(by_ref[resolve(v)[1]]) for v in (event if isinstance(event,list) else [event])]
    else:
        wanted=list(previous["audio_event"])
    refs=[r for _,r in wanted]
    if not refs or len(set(refs))!=len(refs):
        raise ValueError("Choose distinct track-level audio events, or use event='@selected' with an audio selection.")
    desired={"midi_part":[],"audio_part":[],"audio_event":wanted}
    ids=[f"{project.id}.{r}" for r in refs]
    def wire(rows):
        return ";".join(f"{path},{ref}" for path,ref in rows) or "none"
    def set_wire(a,b):
        return (f"set_project_midi_part_selection:clips=1:{project.wire}:hwnd=0"
                f":expected_selected={wire(a['midi_part'])}:expected_audio={wire(a['audio_event'])}"
                f":parts={wire(b['midi_part'])}:audio_events={wire(b['audio_event'])}"
                f":expected_audio_parts={wire(a['audio_part'])}:audio_parts={wire(b['audio_part'])}")
    def select(a,b):
        try:
            frame=s.native(set_wire(a,b),writes=True,checkpoint=checkpoint)
        except (PreWriteRefusal,BridgeError) as exc:
            return dict(status="incomplete",error=str(exc),result_unknown=s.turn.uncertain_write is not None)
        if frame.get("selection_mutation_calls"):
            s.turn.mutated=True
        got={k:_selection_ids(project,frame.get("current_selected_"+name+"_ids"))
             for k,name in zip(kinds,("part","audio_event","audio_part"))}
        matched=(frame.get("ok") is True and frame.get("current_selected_set_complete") is True and
                 frame.get("other_selected_after")==0 and all(
                     got[k] is not None and set(got[k])=={f"{project.id}.{ref}" for _,ref in b[k]} for k in kinds))
        return dict(status="applied" if matched else "incomplete",request_id=str(frame.get("id")),
                    selected=got,error=frame.get("error"),result_unknown=s.turn.uncertain_write is not None,
                    selection_mutation_calls=frame.get("selection_mutation_calls"),
                    selection_expanded_by_host=bool(not matched and frame.get("current_selected_set_complete") is True
                        and frame.get("selection_mutation_calls") and all(got[k] is not None for k in kinds)
                        and all({f"{project.id}.{ref}" for _,ref in b[k]}<=set(got[k]) for k in kinds)
                        and (any(len(got[k])>len(b[k]) for k in kinds) or frame.get("other_selected_after"))))
    temporary=any(set(previous[k])!=set(desired[k]) for k in kinds)
    cmd=f"{op}:{project.wire}:hwnd=0:expected_selected={','.join(refs)}:parts={wire(wanted)}"
    if max(len(v.encode("utf8")) for v in (cmd,set_wire(previous,desired),set_wire(desired,previous)))>E.MAX_BYTES:
        raise ValueError("The event list exceeds a native message. Split the selection into smaller groups.")
    gaps=action=="close_gaps"
    delta=None if gaps else (1 if action=="transpose_up" else -1)
    out=dict(action=action,project_id=project.id,event_ids=ids,delta_semitones=delta,
             status="incomplete",submitted=False,outcome="not_submitted",automatic_retry_allowed=False)
    if gaps: out.pop("delta_semitones")
    if temporary:
        pick=out["selection_before_command"]=select(previous,desired)
        if pick["status"]!="applied" or pick["result_unknown"]:
            if pick.get("selection_mutation_calls") or pick["result_unknown"]:
                out["selection_restore"]=dict(status="skipped",reason="temporary_selection_not_confirmed")
            return dict(out,result_unknown=pick["result_unknown"],error=pick.get("error") or
                        "The selection changed. No audio command was sent.")
    try:
        reply=s.native(cmd,writes=True,checkpoint=checkpoint)
    except (PreWriteRefusal,BridgeError) as exc:
        reply=getattr(exc,"reply",None)
        if not isinstance(reply,dict):
            known=isinstance(exc,PreWriteRefusal) or getattr(exc,"outcome",None)=="not_submitted"
            reply=dict(id=getattr(exc,"request_id",None),submitted=False if known else None,
                       result_unknown=not known,error=str(exc))
    entries=reply.get("events")
    details=[]
    if isinstance(entries,list):
        for r in entries:
            if not isinstance(r,dict) or r.get("event_ref") not in refs:
                break
            note=audio407.pitch_fields407(r)
            before=r.get("before_factor")
            if gaps:
                from math import isfinite
                a,b=r.get("before_length_native"),r.get("after_length_native")
                if not all(type(v) in (int,float) and isfinite(v) and v>0 for v in (a,b)): break
                details.append(dict(event_id=project.id+"."+r["event_ref"], length_ratio=b/a,
                    extended=b>a, target_observed=r.get("effect_verified") is True, **note))
                continue
            matched=bool(r.get("effect_verified") is True and type(before) in (float,int) and before>0 and
                         note.get("pitch_factor") and isclose(note["pitch_factor"]/before,2**(delta/12),rel_tol=1e-9))
            details.append(dict(event_id=project.id+"."+r["event_ref"],before_factor=before,effect_verified=matched,**note))
    reported=([r["event_id"] for r in details]==ids and len(entries or [])==len(details)
              and reply.get("expected_pid")==project.pid and reply.get("active_root")==project.id.rsplit(".",1)[1]
              and reply.get("command")==("Close Gaps" if gaps else "Transpose Up" if delta==1 else "Transpose Down"))
    verified=(reported and reply.get("ok") is True and reply.get("executed") is True and
              reply.get("submitted") is True and reply.get("effect_verified") is True and
              (all(r["target_observed"] for r in details) and any(r["extended"] for r in details)
               if gaps else all(r["effect_verified"] for r in details)))
    sent=reply.get("submitted")
    lost=(s.turn.uncertain_write is not None or bool(reply.get("result_unknown")) or
          (sent is not False and not reported))
    if sent is not False:
        s.turn.mutated=True
    if lost and s.turn.uncertain_write is None:
        s.turn.hold(op,reply)
    if verified and not lost:
        out.update(status="applied",outcome="applied")
    elif sent is not False or lost:
        out.update(outcome="unknown" if lost else "observed",do_not_replay=True)
    out.update(request_id=str(reply["id"]) if reply.get("id") else None, submitted=sent,
               result_unknown=lost, effect_verified=verified and not lost, events=details if reported else [],
               one_host_undo_step=reply.get("one_host_undo_step"), history_ownership=reply.get("history_ownership"))
    if not out["effect_verified"]:
        out["error"]=reply.get("error") or "Result not confirmed. Check the named audio events."
    if temporary:
        # Host compare/exchange expects exactly our temporary clips. Never overwrite a later click.
        if lost:
            out["selection_restore"]={"status":"skipped","reason":"command_outcome_unknown"}
        else:
            out["selection_restore"]=select(desired,previous)
    return out


"""Included in facade16_audio. Shared W11 property receipts, including no-op."""
def _pitch433(view, only, s, project, event, transpose, fine_tune, total_cents, checkpoint,
              duration_seconds=None, stretch_factor=None):
    from .core import host16_audio as audio407
    lane=s.audio
    op="edit_audio_event_properties"
    E.require(s,"audio_event_edit(time_pitch)",op)
    direct=E.features(only).get("direct_property_page")
    prefix=project.id+"."
    if event=="@selected":
        refs=[node["event_ref"] for node in lane.nodes() if node.get("clip_selected") is True
              and (node.get("typed_content_identity") or {}).get("kind")=="audio_event"]
    else:
        events=event if isinstance(event,list) else [event]
        if all(isinstance(e,str) and e.startswith(prefix) and E._HANDLE.fullmatch(e[len(prefix):]) for e in events):
            refs=[e[len(prefix):] for e in events]
        else:
            resolve=_resolve_audio_ids(view,project,lane.nodes())
            refs=[resolve(e)[1] for e in events]
    if not refs or len(set(refs))!=len(refs):
        raise ValueError("Choose distinct direct audio events to tune.")
    count=len(refs)
    inputs=[{} for _ in refs]
    for key,column in (("transpose",transpose),("fine_tune",fine_tune),("total_cents",total_cents),
                       ("duration_seconds",duration_seconds),("stretch_factor",stretch_factor)):
        seq=column if isinstance(column,list) else [column]*count
        if len(seq)!=count:
            raise ValueError(f"{key} needs one value or {count} values.")
        for n,value in enumerate(seq):
            if value is None:
                continue
            if type(value) not in (int,float) or not math.isfinite(value):
                raise ValueError(f"{key}[{n}] must be finite.")
            inputs[n][key]=value
    for i,v in enumerate(inputs):
        if not v:
            raise ValueError(f"Event {i} needs a duration, stretch factor or pitch target.")
        if "total_cents" in v and ("transpose" in v or "fine_tune" in v):
            raise ValueError(f"Event {i} needs total_cents or transpose and/or fine_tune.")
        if "stretch_factor" in v and "duration_seconds" in v:
            raise ValueError(f"Event {i} needs either duration_seconds or stretch_factor.")
        if v.get("stretch_factor",1)<=0 or v.get("duration_seconds",1)<=0:
            raise ValueError(f"Event {i} needs a positive duration or stretch factor.")
    if type(direct) is int and 0<direct<=256:
        lane.prime_properties(refs,checkpoint,direct_limit=direct)
    else:
        lane.prime(refs,peers=False,checkpoint=checkpoint)
    plan={}
    for ref,v in zip(refs,inputs):
        wire=""
        info=dict(request=v)
        if "duration_seconds" in v or "stretch_factor" in v:
            current=lane.rows[ref]
            factor=audio407.stretch_fields435(current).get("stretch_factor")
            length=current.get("formal_length_seconds")
            if (not lane.direct_properties310 or not factor or type(length) not in (float,int)
                    or not math.isfinite(length) or length<=0 or
                    "formal_length_seconds" in (current.get("_reported_gaps") or {})):
                raise BridgeError(f"Direct event {ref} has no confirmed stretch factor or duration on this bridge.",
                                  outcome="not_submitted")
            if "duration_seconds" in v:
                seconds=v["duration_seconds"]
                target=factor*(seconds/length)
            else:
                target=v["stretch_factor"]
                seconds=length*(target/factor)
            if not (math.isfinite(target) and target>0 and math.isfinite(seconds) and seconds>0):
                raise ValueError(f"Event {ref} has an unrepresentable stretch target.")
            wire=f"s{target:.17g}"
            if current.get("offset_seconds") is not None:
                info["before_offset_seconds"]=current["offset_seconds"]
            info.update(before_duration_seconds=length,before_stretch_factor=factor,
                        requested_duration_seconds=seconds,requested_stretch_factor=target)
        if "transpose" in v or "fine_tune" in v or "total_cents" in v:
            pitch=audio407.pitch_fields407(lane.rows[ref]).get("pitch_factor")
            if pitch is None or pitch<=0:
                raise BridgeError("The current event pitch is unavailable on this bridge.",outcome="not_submitted")
            old=1200*math.log2(pitch)
            # A single ratio cannot distinguish several coarse/fine knob pairs.
            # Round half-away with allowance for the exp2/log2 representation at exactly 50 cents.
            whole,remainder=divmod(abs(old),100.)
            nearest=math.copysign(whole+(remainder>=50.0-1e-10),old)
            total=v["total_cents"] if "total_cents" in v else (
                v.get("transpose",nearest)*100+v.get("fine_tune",old-100*nearest))
            try:
                ratio=math.exp2(total/1200.)
            except OverflowError:
                ratio=math.inf
            if not math.isfinite(ratio) or ratio<=0:
                raise ValueError("The pitch is outside the representable frequency range.")
            wire+=f"p{ratio:.17g}"
            info.update(before_cents=old,requested_cents=total)
        plan[ref]=(wire+"@keep",info)
    out=_list_edit(s,project,op,"time_pitch",refs,plan,{},checkpoint)
    for item in out.get("events",[]):
        if item.get("status") in SUCCESS:
            current=lane.rows.get(item["event_id"][len(prefix):],{})
            read=audio407.pitch_fields407(current)
            if read.get("pitch_factor"):
                item["total_cents"]=1200*math.log2(read["pitch_factor"])
                item["pitch_factor"]=read["pitch_factor"]
            if "requested_stretch_factor" in item:
                observed=E._time_pitch424(current)
                for key in ("stretch_factor","stretch_source","duration_seconds","project_start_seconds",
                            "project_end_seconds","project_span_seconds","offset_seconds","fade_in_seconds","fade_out_seconds"):
                    if key in observed:
                        item[key]=observed[key]
    return out


def audio_event_edit(studio, only, event, action, position=None, *, right_event=None, gain_db=None, muted=None,
                     fade_in_seconds=None, fade_out_seconds=None, repeat=None, checkpoint=None,
                     transpose=None, fine_tune=None, total_cents=None, duration_seconds=None, stretch_factor=None,
                     source_path=None, scope=None):
    if action=="replace_clip":
        from .core import host16_clip_replace as clip
        if any(x is not None for x in (position,right_event,gain_db,muted,fade_in_seconds,fade_out_seconds,repeat,
                                      transpose,fine_tune,total_cents,duration_seconds,stretch_factor)):
            raise ValueError("Use event, source_path and scope for replace_clip.")
        request=clip.prepare(event,source_path,scope)
        return _on_one_session(studio,only,"audio_event_edit",lambda v,s,p: clip.apply(s,p,request,checkpoint))
    if source_path is not None or scope is not None:
        raise ValueError("Use source_path and scope with action='replace_clip'.")
    if action=="time_pitch":
        if any(x is not None for x in (position,right_event,gain_db,muted,fade_in_seconds,fade_out_seconds,repeat)):
            raise ValueError("Use time_pitch only for duration and pitch changes.")
        return _on_one_session(studio,only,"audio_event_edit",lambda v,s,p:
            _pitch433(v,only,s,p,event,transpose,fine_tune,total_cents,checkpoint,duration_seconds,stretch_factor))
    if any(x is not None for x in (transpose,fine_tune,total_cents,duration_seconds,stretch_factor)):
        raise ValueError("Use action='time_pitch' for duration and pitch changes.")
    from . import facade as F
    if isinstance(repeat, dict):
        repeat = F.Repeat.model_validate(repeat)
    if isinstance(position, list) and len(position) == 1 and not isinstance(event, list):
        position = position[0]
    if action in ("set_properties", "set_fades"):
        has_level = gain_db is not None or muted is not None
        has_fade = fade_in_seconds is not None or fade_out_seconds is not None
        if has_level and has_fade:
            if isinstance(event, str):
                event = [event]
        elif has_level:
            action = "set_properties"
        elif has_fade:
            action = "set_fades"
    if isinstance(event, list) and len(event) == 1:
        paired = action in ("move", "trim_left", "trim_right") and isinstance(position, list)
        mixed = (action in ("set_properties", "set_fades") and (gain_db is not None or muted is not None)
                 and (fade_in_seconds is not None or fade_out_seconds is not None))
        if not (paired or mixed):
            event = event[0]
    events, places = isinstance(event, list), isinstance(position, list)
    if action in ("transpose_up","transpose_down","close_gaps"):
        if any(v is not None for v in (position,right_event,gain_db,muted,fade_in_seconds,fade_out_seconds,repeat)):
            raise ValueError("Use only event and action for this edit.")
        return _on_one_session(studio,only,"audio_event_edit",lambda v,s,p: _shift407(v,s,p,event,action,checkpoint))
    if action not in _OP:
        raise ValueError(f"Unknown action {action!r}. Use one of {', '.join(_OP)}.")
    if repeat is not None and action != "duplicate":
        raise ValueError("repeat is only used by action='duplicate'.")
    if events and places and action in _GEOMETRY_ACTIONS:
        if len(event) != len(position):
            raise ValueError(f"Give one position per event ({len(event)} events, {len(position)} positions).")
    elif places and action not in ("duplicate", "split"):
        raise ValueError("A position list is used by action='duplicate' and 'split' (one event), or by "
                         "'move'/'trim_left'/'trim_right' with an event list of the same length.")
    elif events and action not in ("set_fades", "set_properties", "duplicate"):
        raise ValueError("A list of events is taken by set_fades / set_properties, duplicate (the group is copied "
                         "together), and move / trim_left / trim_right with one position per event; "
                         f"action={action!r} takes one event.")
    if action == "create_sampler_track" and any(value is not None for value in (
            right_event, position, gain_db, muted, fade_in_seconds, fade_out_seconds)):
        raise ValueError("create_sampler_track takes a single explicit event ID only. Other edits are separate actions.")
    if action == "remove_crossfade" and any(value is not None for value in (
            position, gain_db, muted, fade_in_seconds, fade_out_seconds)):
        raise ValueError("remove_crossfade takes only event and right_event. Other edits are separate actions.")
    if action == "crossfade" and not right_event:
        raise ValueError("action='crossfade' requires right_event (ID or unique name of overlapping right event).")
    if action in (*_GEOMETRY_ACTIONS, "split") and position is None:
        raise ValueError(f"action={action!r} requires position (musical 'bar:beat' or project seconds).")
    if action == "duplicate" and position is None and repeat is None:
        raise ValueError("action='duplicate' requires position (musical 'bar:beat' or project seconds) or repeat.")
    if places and not position:
        raise ValueError("The position list is empty.")
    fades = fade_in_seconds is not None or fade_out_seconds is not None
    properties = gain_db is not None or muted is not None
    if action == "set_fades" and not events or events and fades:
        _check_fades(fade_in_seconds, fade_out_seconds)
    if action in ("set_fades", "set_properties") and events:
        if not (fades or properties):
            raise ValueError("Give fades (fade_in_seconds/fade_out_seconds) or properties (gain_db/muted).")
        ops = [_OP["set_fades"]] * fades + [_OP["set_properties"]] * properties
    else:
        ops = [_OP[action]]
    clamp = None
    if gain_db is not None:
        gain_db, clamp = F.clamp_level(gain_db, "gain_db")

    def body(view, s, project):
        E.require(s, f"audio_event_edit({action})", *ops)
        lane = s.audio
        children = [_part_child(project, value) for value in (event if events else [event])]
        if right_event is not None and _part_child(project, right_event):
            raise BridgeError("A crossfade needs two track-level events.", outcome="not_submitted")
        if any(children):
            if action != "set_properties" or fades:
                raise BridgeError("Audio Part children support set_properties for gain_db and/or muted only. "
                                  "Use audio_event_read for the child.", outcome="not_submitted")
            lane._part_properties()
        if action == "create_sampler_track":
            return _create_sampler296(s, project, event, checkpoint)
        if action == "remove_crossfade":
            outcome = A.remove_audio_crossfade(s, project, event, right_event, checkpoint, _bind_in_16=True)
            if outcome.get("submitted") is True or outcome.get("result_unknown") is True:
                s.turn.mutated = True
                if outcome.get("status") != "applied":
                    outcome["do_not_replay"] = True
                if outcome.get("result_unknown") is True:
                    s.turn.hold(E.UNFADE, dict(outcome, id=outcome.get("request_id")))
            return outcome

        def one(target):
            path, ref = view._match_audio_event(project, target, lane.nodes())
            return list(path), ref
        if events and action in ("set_fades", "set_properties"):
            # Explicit direct IDs need no extra project-wide tree exchange. The
            # property reader resolves their owner and token on the live tree.
            direct = E.features(only).get("direct_property_page") if not fades and not any(children) else 0
            prefix = f"{project.id}."
            if not (type(direct) is int and 0 < direct <= 256 and all(
                    isinstance(e, str) and e.startswith(prefix) and E._HANDLE.fullmatch(e[len(prefix):])
                    for e in event)):
                direct = 0
            if direct:
                refs = [e[len(prefix):] for e in event]
            else:
                resolve = None if all(children) else _resolve_audio_ids(view, project, lane.nodes())
                refs = [child or resolve(e)[1] for e, child in zip(event, children)]
            if len(set(refs)) != len(refs):
                raise ValueError("The event list names an event twice.")
            if fades:
                _links(lane, refs, checkpoint)
            elif direct:
                lane.prime_properties(refs, checkpoint, direct_limit=direct)
            elif any(children):
                lane.prime_properties(refs, checkpoint)
            else:
                lane.prime(refs, peers=False, checkpoint=checkpoint)
            out = {}
            if fades and properties and E.features(only).get("fade_properties_v1") is True:
                combo = _fades_many(s, project, refs, fade_in_seconds, fade_out_seconds, checkpoint,
                                    level=(gain_db, muted))
                combo.update(action=action, edits=["set_fades", "set_properties"])
                # Compatibility for callers checking the individual status fields.
                # Both refer to the same edits. Per-event results stay at top level.
                for key in ("fades", "properties"):
                    combo[key] = {field: combo[field] for field in (
                        "status", "requested_count", "applied_count", "changed_count", "no_change_count") if field in combo}
                    combo[key]["shared_receipt"] = "events"
                if clamp:
                    combo["clamped_gain"] = clamp
                return combo
            if fades:
                out["fades"] = _fades_many(s, project, refs, fade_in_seconds, fade_out_seconds, checkpoint)
            if properties:
                if lane.halt or s.turn.pending_receipt is not None:
                    out["properties"] = {"status": "not_attempted", "not_run": [f"{project.id}.{r}" for r in refs]}
                else:
                    out["properties"] = _properties_many(s, project, refs, gain_db, muted, clamp, checkpoint)
                if any(children) and lane.part_sibling_changes:
                    out["properties"]["part_sibling_changes_by_request"] = dict(lane.part_sibling_changes)
            if len(out) == 1:
                return next(iter(out.values()))
            return _level_fade_pair455(out, len(refs), _steps(s))
        if events and action == "duplicate":
            return _duplicate_group(view, s, project, event, position, repeat, checkpoint)
        if events:
            return _pairs(view, s, project, event, action, position, checkpoint)
        path, ref = (None, children[0]) if children[0] else one(event)
        if action == "set_properties":
            out = A.edit_audio_event_properties(s, project, ref, gain_db=gain_db, muted=muted, checkpoint=checkpoint)
            if children[0] and lane.part_sibling_changes:
                out["part_sibling_changes_by_request"] = dict(lane.part_sibling_changes)
            return _level_fade_counts455({**out, "clamped": clamp} if clamp else out)
        if action == "set_fades":
            out = _fades(s, project, ref, fade_in_seconds, fade_out_seconds, _links(lane, [ref]), checkpoint)
            return _level_fade_counts455(out)
        if action == "crossfade":
            r_path, r_ref = one(right_event)
            if r_ref != ref and r_path[:-1] != path[:-1]:
                raise ValueError("Nothing was written: the two events are on different tracks. A crossfade joins two "
                                 "overlapping events of one track.")
            lane.prime([ref, r_ref])
            return A.create_audio_crossfade(s, project, path, ref, r_path, r_ref, checkpoint)
        if action == "split" and places:
            return _split_many(view, s, project, event, path, ref, position, checkpoint)
        if action == "duplicate" and (places or repeat is not None):
            return _duplicate_many(view, s, project, path, ref, position, repeat, checkpoint)
        seconds = view._position_seconds(s, project, position, None)
        if action == "duplicate":
            result = A.explain_audio_edit_refusal(
                A.duplicate_audio_event(s, project, path, ref, seconds, checkpoint), action)
            if result.get("new_event_id") and result.get("status") == "applied":
                result["new_event_ids"] = [result["new_event_id"]]
                result.setdefault("copies", [{"event_id": result["new_event_id"],
                                              "start_seconds": result.get("project_start_seconds"),
                                              "end_seconds": result.get("project_end_seconds")}])
            return result
        if action == "split":
            return F._note_split_pieces(A.explain_audio_edit_refusal(A.split_audio_event(
                s, project, path, ref, seconds, checkpoint,
                grid_tempo_reader=lambda: F.read_grid_and_tempo(s, project)), action))
        return dict(A.edit_audio_event(s, project, path, ref, action, seconds, checkpoint))
    return _on_one_session(studio, only, "audio_event_edit", body)


def _level_fade_counts455(out):
    """Count satisfied events as before. Only a completed, wholly unchanged list changes status."""
    if "events" in out:
        same = out.get("unchanged_count")
        if same is None:
            same = sum(row["status"] == "no_change" for row in out["events"])
        if out["status"] == "applied" and same == out["requested_count"]:
            out["status"] = "no_change"
    else:
        same = int(out["status"] == "no_change")
        out.update(requested_count=1, applied_count=int(out["status"] in SUCCESS))
    out.update(changed_count=out["applied_count"] - same, no_change_count=same)
    return out


def _level_fade_pair455(out, requested, steps):
    """On older bridges each event can be reported twice. A change to either leg is real,
    but an event is satisfied only if both succeeded. A missing leg is never no_change."""
    fades, props = ({row["event_id"]: row["status"] for row in leg.get("events", ())}
                    for leg in (out["fades"], out["properties"]))
    done = same = changed = 0
    for key in fades.keys() | props.keys():
        a, b = fades.get(key), props.get(key)
        done += a in SUCCESS and b in SUCCESS
        same += a == b == "no_change"
        changed += a == "applied" or b == "applied"
    status = "incomplete"
    if all(leg["status"] in SUCCESS for leg in out.values()) and done == requested:
        status = "applied" if changed else "no_change"
    return {"status": status, **out, "undo_steps": steps, "requested_count": requested,
            "applied_count": done, "changed_count": changed, "no_change_count": same}


def _check_fades(*values) -> None:
    if values == (None, None):
        raise ValueError("Specify fade_in_seconds and/or fade_out_seconds (0 clears that fade).")
    for label, v in zip(("fade_in_seconds", "fade_out_seconds"), values):
        if v is not None and (type(v) not in (int, float) or not math.isfinite(v) or not 0.0 <= float(v) <= 1_000_000.0):
            raise ValueError(f"{label} must be finite and in [0, 1000000].")


def _links(lane, refs, checkpoint=None) -> set[str]:
    """Which of these events may be crossfaded, so that their fades have to be read. A row can say so itself."""
    lane.prime(refs, peers=False, checkpoint=checkpoint)
    said = {r: lane.rows[r].get("crossfade_linked") for r in refs}
    if all(type(v) is bool for v in said.values()):
        return {r for r, v in said.items() if v}
    lane.prime(refs)
    near = _overlapped(lane)
    return {r for r, v in said.items() if v is True or v is None and r in near}


def _overlapped(lane) -> set[str]:
    """Events that share time with another event of their track (only those can be crossfaded); an event whose times
    are not known counts, and so do its neighbours."""
    tracks: dict[tuple, list[dict]] = {}
    for row in lane.rows.values():
        if isinstance(row.get("event_path"), list):
            tracks.setdefault(tuple(row["event_path"][:-1]), []).append(row)
    out: set[str] = set()
    for rows in tracks.values():
        if any(type(r.get(k)) not in (int, float) for r in rows for k in ("project_start_seconds", "project_end_seconds")):
            out.update(r["event_id"] for r in rows)
            continue
        furthest = None
        for r in sorted(rows, key=lambda r: (r["project_start_seconds"], r["project_end_seconds"])):
            if furthest is not None and r["project_start_seconds"] < furthest["project_end_seconds"]:
                out.update((r["event_id"], furthest["event_id"]))
            if furthest is None or r["project_end_seconds"] > furthest["project_end_seconds"]:
                furthest = r
    return out


def _fade_plan(s, project, ref, fade_in, fade_out, overlapped) -> tuple:
    """(current, fade in, fade out, how they were fitted). The current fades are read only when the answer depends on
    them: the event may be crossfaded, or one side is given and has to fit next to the other."""
    from .facade import fades_clamped
    row = s.audio.rows[ref]
    current = {"event_ref": ref, "state_token": row["state_token"]}
    one_side = (fade_in is None) != (fade_out is None) and bool(fade_in or fade_out)
    if ref in overlapped or one_side:
        current = A.read_audio_event_fades(s, project, ref)
    if current.get("crossfade_linked") is True:
        raise ValueError(f"Nothing was written: audio event {project.id}.{ref} is part of a crossfade, so its fades belong "
                         "to both events. Remove the crossfade first (in Cubase: select the events, Audio > Remove "
                         "Fades), then set the fades.")
    start, end = row.get("project_start_seconds"), row.get("project_end_seconds")
    length = end - start if type(start) in (int, float) and type(end) in (int, float) else 0.0
    return (current, *fades_clamped(length, current, fade_in, fade_out))


def _fades(s, project, ref, fade_in, fade_out, overlapped, checkpoint) -> dict:
    current, fade_in, fade_out, fit = _fade_plan(s, project, ref, fade_in, fade_out, overlapped)
    out = A._submit_audio_event_fades(s, project, ref, current, fade_in, fade_out, checkpoint)
    return {**out, "clamped": fit} if fit else out


def _fades_many(s, project, refs, fade_in, fade_out, checkpoint, *, level=None) -> dict:
    overlapped, plan, rows = _links(s.audio, refs), {}, {}
    text = lambda v: "keep" if v is None else f"{float(v):.17g}"  # noqa: E731
    for ref in refs:
        if checkpoint is not None:
            checkpoint()
        try:
            _, first, last, fit = _fade_plan(s, project, ref, fade_in, fade_out, overlapped)
        except (BridgeError, ValueError) as exc:
            rows[ref] = {"event_id": f"{project.id}.{ref}", "status": "refused", "error": str(exc)}
            continue
        tuple_text = f"{text(first)}@{text(last)}"
        if level is not None:
            gain, muted = level
            tuple_text += f"@{text(gain)}@" + ("keep" if muted is None else str(int(muted)))
        plan[ref] = tuple_text, {"clamped": fit} if fit else {}
    return _list_edit(s, project, "edit_audio_event_fades", "set_fades", refs, plan, rows, checkpoint)


def _list_edit(s, project, op, action, refs, plan, rows, checkpoint) -> dict:
    """plan: event -> (what the request says between its reference and its token, members of its result row).
    rows: the events that were refused before. An event whose token the edit left as it was had no change."""
    lane, before, left = s.audio, _steps(s), [r for r in refs if r in plan]
    pairs441=[]
    while left and not lane.halt and s.turn.pending_receipt is None:
        items = [f"{r}@{plan[r][0]}@{lane.rows[r]['state_token']}" for r in left[:E.MAX_ITEMS]]
        n = _page(project, op, items, left)
        page, left = left[:n], left[n:]
        old = {r: lane.rows[r]["state_token"] for r in page}
        got = _request(s, project, op, _list_wire(project, op, items[:n]), checkpoint)
        if got["status"] == "refused" and not lane.applied:
            raise _whole_refusal(s, project, got, page, "to edit these events")
        ids = {k: got[k] for k in ("request_id", "retain_request_id", "error") if got.get(k)}
        for r in page:
            same = got["status"] == "applied" and (lane.rows.get(r) or {}).get("state_token") == old[r]
            rows[r] = {"event_id": f"{project.id}.{r}", "status": "no_change" if same else got["status"], **ids, **plan[r][1]}
        if action == "set_fades" and got["status"] in SUCCESS:
            for actual in (got.get("reply") or {}).get("items") or ():
                ref = actual.get("event_ref") if isinstance(actual, dict) else None
                if ref in rows and "gain_native_linear" in actual:
                    rows[ref]["observed"] = {k: actual[k] for k in
                        ("gain_db", "muted", "fade_in_seconds", "fade_out_seconds") if k in actual}
        if action=="time_pitch" and got["status"]=="applied":
            for pair in (got.get("reply") or {}).get("linked_crossfades",[]):
                pairs441.append({"left":f"{project.id}.{pair['left']}","right":f"{project.id}.{pair['right']}",
                                 "before_overlap_seconds":pair["before_overlap_seconds"],
                                 "overlap_seconds":pair["overlap_seconds"]})
        if got["status"] not in SUCCESS:
            break
    done = sum(r["status"] in SUCCESS for r in rows.values())
    out = {"status": "applied" if done == len(refs) else "incomplete", "action": action,
           "events": [rows[r] for r in refs if r in rows], "applied_count": done, "requested_count": len(refs)}
    if action == "set_fades":
        _level_fade_counts455(out)
    if pairs441: out["linked_crossfades"]=pairs441
    return _paged_note(s, _finish(s, out, [f"{project.id}.{r}" for r in left]), before)


# ---- lists that the bridge takes as one edit
def _list_wire(project, op, items) -> str:
    name = {"delete_audio_events": "targets", "edit_audio_event_fades": "fade_curve_shape=linear:items"}.get(op, "items")
    return f"{op}:{project.wire}:{name}=" + ("|" if op == "delete_audio_events" else ",").join(items)


def _page(project, op, items, refs) -> int:
    """How many of the items fit into one request (at least one). An event is in a request only once."""
    size, seen = len(_list_wire(project, op, [])), set()
    for n, (item, ref) in enumerate(zip(items, refs)):
        size += len(item) + 1
        if n and (n == E.MAX_ITEMS or size > E.MAX_BYTES or ref in seen):
            return n
        seen.add(ref)
    return len(items)


def _request(s, project, op, wire, checkpoint) -> dict:
    """One list edit and its receipt -> {status, reply, error, request_id, retain_request_id}. status: applied, no_change,
    refused (nothing was submitted) or incomplete (see `error`)."""
    lane, e = s.audio, E.EDITS[op]
    try:
        reply = s.call(wire, writes=True, checkpoint=checkpoint)
    except (BridgeError, ValueError, ModalDialogUp) as exc:
        if isinstance(exc, ModalDialogUp) and not lane.applied:
            raise
        unknown = getattr(exc, "outcome", None) == "unknown"
        rid = getattr(exc, "request_id", None)
        return {"status": "incomplete" if unknown else "refused", "error": str(exc), "reply": getattr(exc, "reply", None) or {},
                **({"request_id": str(rid)} if rid is not None else {})}
    except Exception as exc:                 # cancelled between two requests: say what exists
        if not lane.applied:
            raise
        lane.halt = str(exc) or "cancelled"
        return {"status": "refused", "error": lane.halt, "reply": {}}
    out = {"reply": reply, "request_id": str(reply.get("id"))}
    if reply.get("cubase_made_no_change"):
        return {**out, "status": "incomplete", "error": str(reply.get("error") or "Cubase made no change.")}
    if reply.get("submitted") is not True:
        same = reply.get("ok") is True or reply.get("error") == "no_change_requested" and "failed_item" not in reply
        return {**out, "status": "no_change"} if same else {
            **out, "status": "refused", "error": str(reply.get("error") or "refused by the bridge")}
    try:
        kept = s.call(f"{e.retain}:{project.wire}:expected_entry={reply['owned_entry']}"
                      f":expected_request_id={reply[e.request_field]}", writes=True)
    except (BridgeError, ModalDialogUp) as exc:
        if op == "duplicate_audio_event":
            out["retain_unconfirmed"] = True
        return {**out, "status": "incomplete", "error": f"The edit was applied, but its receipt is still open: {exc}",
                **({"retain_request_id": str(exc.request_id)} if getattr(exc, "request_id", None) is not None else {})}
    if kept.get("ok") is not True or kept.get("receipt_released") is not True:
        if op == "duplicate_audio_event":
            out["retain_unconfirmed"] = True
        return {**out, "status": "incomplete",
                **({"retain_request_id": str(kept["id"])} if kept.get("id") is not None else {}),
                "error": f"The edit was applied, but its receipt is still open: {kept.get('error')}"}
    return {**out, "status": "applied", "retain_request_id": str(kept.get("id"))}


def _whole_refusal(s, project, got, refs, what) -> BridgeError:
    """Nothing of the call was written. An own named reason of the bridge (turn.refusal) goes out as it is."""
    if s.turn.refusal is not None:
        return s.turn.refusal
    at, error = E.failed_item(got["reply"], len(refs)), got["error"].rstrip(".")
    who = f" because of {project.id}.{refs[at]}" if at is not None else ""
    hint = (" An event changed since it was read; read the track again (arrangement_read) and repeat the call."
            if E.STALE.search(error) and not got["reply"].get("event_resolution") else " Leave that event out to edit the others." if who and len(refs) > 1 else "")
    return BridgeError(f"Nothing was changed: the bridge refused {what}{who}: {error}"
                       f"{_resolution(got['reply'])}.{hint}", outcome="not_submitted")


def _resolution(reply) -> str:
    """The precise reason that stands beside a 15 error name."""
    why = reply.get("event_resolution")
    return f" ({why})" if isinstance(why, str) and why else ""


def _paged_note(s, out: dict, before: int = 0) -> dict:
    out["undo_steps"] = steps = _steps(s) - before
    if steps > 1:
        out["undo_note"] = (f"The list was too long for one bridge request, so it was sent as {steps} requests, one undo step "
                            "each. If `history_fold` in this reply says folded, they are one step.")
    return out


def _properties_many(s, project, refs, gain_db, muted, clamp, checkpoint) -> dict:
    lane, op, before = s.audio, "edit_audio_event_properties", _steps(s)
    gain = "keep" if gain_db is None else f"{float(gain_db):.17g}"
    mute = "keep" if muted is None else str(int(muted))
    rows, left = [], list(refs)
    direct = lane.direct_properties310
    unsettled = None
    while left and not lane.halt and s.turn.pending_receipt is None:
        items = [f"{r}@{gain}@{mute}@{lane.rows[r]['state_token']}" for r in left[:direct or E.MAX_ITEMS]]
        # Only the two property operations use the dynamic envelope here.
        n = len(items) if direct else _page(project, op, items, left)
        page, left = left[:n], left[n:]
        # _follow updates lane.rows in place. Keep only the two prior values
        # for this page. Cubase stores gain as float amplitude, not exact dB.
        prior = {r: (lane.rows[r].get("gain_native_linear"), lane.rows[r].get("muted")) for r in page}
        got = _request(s, project, op, _list_wire(project, op, items[:n]), checkpoint)
        if got["status"] == "refused" and not lane.applied:
            raise _whole_refusal(s, project, got, page, "to edit these events")
        ids = {k: got[k] for k in ("request_id", "retain_request_id", "error") if got.get(k)}
        # Only _unsettled after an attributed, read-back edit can attest a
        # failed retain. A timeout on the edit itself is never that evidence.
        pending = s.turn.pending_receipt or {}
        if (got["status"] == "incomplete" and pending.get("edit_outcome") == "applied"
                and pending.get("operation") == op and pending.get("project_id") == project.id
                and pending.get("mutation_request_id") == got.get("request_id")
                and got.get("request_id") == str(got["reply"].get("id"))
                and E.judge(op, got["reply"]) == "applied"):
            unsettled = ids
        status = "applied" if unsettled else got["status"]
        actuals = got["reply"].get("items") if status in SUCCESS else None
        for i, r in enumerate(page):
            item = {"event_id": f"{project.id}.{r}", "status": status, **ids}
            if unsettled:
                item["receipt_pending"] = True
            actual = actuals[i] if isinstance(actuals, list) and i < len(actuals) else None
            if (isinstance(actual, dict) and actual.get("event_id") == r
                    and A._property_identity(r, actual) and type(actual.get("muted")) is bool):
                prior_gain, prior_mute = prior[r]
                if (prior_mute is actual["muted"] and prior_gain is not None
                        and prior_gain == actual.get("gain_native_linear")):
                    item["status"] = "no_change"
                keys = ("part_ref","event_ref","verified_part_children","parent_content_verified","source_clip",
                        "gain_native_linear","gain_db","muted","muted_scope") if "." in r else ("gain_db", "muted")
                item["after"] = {k: actual[k] for k in keys if k in actual}
            rows.append(item)
        if got["status"] not in SUCCESS:
            break
    done = sum(r["status"] in SUCCESS for r in rows)
    out = {"status": "applied" if done == len(refs) else "incomplete", "action": "set_properties", "events": rows,
           "applied_count": done, "requested_count": len(refs),
           "modified_count": sum(r["status"] == "applied" for r in rows),
           "unchanged_count": sum(r["status"] == "no_change" for r in rows)}
    if unsettled:
        out.update(status="incomplete", receipt_pending=True, outcome="applied_receipt_unconfirmed",
                   **unsettled)
    if unsettled or done < len(refs):
        out["automatic_retry_allowed"] = False
        if (s.turn.pending_receipt or {}).get("edit_outcome") == "unknown":
            out["result_unknown"] = True
    if clamp:
        out["clamped"] = clamp
    if muted is not None:
        out["muted_scope"] = E.MUTE_SCOPE
    _level_fade_counts455(out)
    return _paged_note(s, _finish(s, out, [f"{project.id}.{r}" for r in left]), before)


def _plan_geometry(row, action, at) -> tuple[str | None, dict | None]:
    """(what to ask the bridge for, None) or (None, the result row when there is nothing to ask), as the 15 adapter."""
    start, end = row.get("project_start_seconds"), row.get("project_end_seconds")
    if type(start) not in (int, float) or type(end) not in (int, float):
        return action, None
    if at == (end if action == "trim_right" else start):
        return None, {"status": "no_change", "project_start_seconds": start, "project_end_seconds": end,
                      "note": "The event is already at that position/length; nothing was changed."}
    if action == "move" or start < at < end:
        return action, None
    if at > end if action == "trim_right" else at < start:
        return "extend_right" if action == "trim_right" else "extend_left", None
    return None, {"status": "refused", "error": f"Nothing was written: {action} to {at:.3f}s would leave no audio (event "
                                                f"spans {start:.3f}s..{end:.3f}s)."}


def _pairs(view, s, project, events, action, positions, checkpoint) -> dict:
    """One position per event, in one bridge edit. All positions are converted first. An item the bridge refuses by name is
    taken out (or shortened to the end of its recording) and the others are sent again; nothing was submitted then."""
    seconds = view._positions_seconds(s, project, positions, None)
    lane, op, results = s.audio, "edit_audio_event_geometry", [None] * len(events)
    refs: dict[int, str] = {}
    resolve = _resolve_audio_ids(view, project, lane.nodes())
    for i, e in enumerate(events):
        try:
            refs[i] = resolve(e)[1]
        except (BridgeError, ValueError) as exc:
            results[i] = {"status": "refused", "error": str(exc)}
    if refs:
        lane.prime(refs.values(), checkpoint=checkpoint)
    left, clamped = list(refs), {}
    while left and not lane.halt and s.turn.pending_receipt is None:
        items, page = [], []
        for i in list(left):
            if len(page) == E.MAX_ITEMS or refs[i] in {refs[k] for k in page}:
                break
            ask, row = _plan_geometry(lane.rows[refs[i]], action, seconds[i])
            if row is not None:
                results[i] = {"event_id": f"{project.id}.{refs[i]}", "action": action, "requested_seconds": seconds[i], **row}
                left.remove(i)
                continue
            path = ".".join(map(str, lane.path(refs[i])))
            items.append(f"{path}@{refs[i]}@{ask}@{seconds[i]:.17g}@{lane.rows[refs[i]]['state_token']}")
            page.append(i)
        if not page:
            continue
        n = _page(project, op, items, [refs[i] for i in page])
        page = page[:n]
        got = _request(s, project, op, _list_wire(project, op, items[:n]), checkpoint)
        reply = got["reply"]
        at = E.failed_item(reply, n) if got["status"] == "refused" else None
        if at is not None:
            i, start, end = page[at], *(lane.rows[refs[page[at]]].get(k) for k in ("project_start_seconds", "project_end_seconds"))
            limit = _extend_limit(reply, at, action, start, end)
            if limit is not None and i not in clamped:
                clamped[i] = {"requested_seconds": seconds[i], "applied_seconds": limit, "note": (
                    f"The recording {'ends' if action == 'trim_right' else 'starts'} at {limit:.3f}s on the timeline, so the "
                    "event was lengthened to there. " + A._LONGER_HINT)}
                seconds[i] = limit
                continue
            same = reply.get("error") == "no_change_requested"
            results[i] = {"event_id": f"{project.id}.{refs[i]}", "action": action, "requested_seconds": seconds[i],
                          "status": "no_change" if same else "refused",
                          **({} if same else {"error": f"Nothing was written: the bridge refuses this item: "
                                                         f"{got['error']}{_resolution(reply)}"})}
            left.remove(i)
            continue
        after = reply.get("items") if isinstance(reply.get("items"), list) else []
        for k, i in enumerate(page):
            left.remove(i)
            item = after[k] if k < len(after) and isinstance(after[k], dict) else {}
            now = item.get("after") if isinstance(item.get("after"), dict) else {}
            row = {"event_id": f"{project.id}.{refs[i]}", "action": action, "status": got["status"],
                   "requested_seconds": clamped[i]["requested_seconds"] if i in clamped else seconds[i],
                   "accepted_seconds": item.get("accepted_parent_boundary_seconds"),
                   "project_start_seconds": now.get("project_start_seconds"),
                   "project_end_seconds": now.get("project_end_seconds"),
                   **{key: got[key] for key in ("request_id", "retain_request_id", "error") if got.get(key)}}
            if i in clamped:
                row["clamped_to_clip"] = clamped[i]
            results[i] = A._with_overlap(row, project, list(lane.rows.values()), lane.rows[refs[i]]["event_path"], refs[i])
        if got["status"] not in SUCCESS:
            break
    for i in left:
        results[i] = {"status": "not_run"}
    out = batch_status([{"event": e, "position": p, **r} for e, p, r in zip(events, positions, results)], action=action)
    return _paged_note(s, _finish(s, out, [events[i] for i in sorted(left)]))


def _extend_limit(reply, at, action, start, end) -> float | None:
    """The end (or start) of the recording when an item asked for more than it holds and there is something to gain."""
    items = reply.get("items")
    item = items[at] if isinstance(items, list) and at < len(items) and isinstance(items[at], dict) else {}
    reach = item.get("extend") if isinstance(item.get("extend"), dict) else {}
    limit = reach.get("max_end_seconds" if action == "trim_right" else "min_start_seconds")
    if reply.get("error") != A._EXTEND_REFUSAL or type(limit) not in (int, float):
        return None
    gain = limit - end if action == "trim_right" else start - limit
    return float(limit) if gain > 1e-6 else None


# ---- copies
# ---- several cuts of one event
_ONE_BY_ONE = ("event_group_member_is_also_split_in_this_request(split_them_in_two_requests)",
               "crossfade_partner_is_also_split_in_this_request(split_them_in_two_requests)")


def _split_many(view, s, project, event, path, ref, positions, checkpoint) -> dict:
    from . import facade as F
    lane, op = s.audio, "split_audio_event"
    asked = sorted({round(v, 9) for v in view._positions_seconds(s, project, positions, None)})
    near = _links(lane, [ref])
    start, end = (lane.rows[ref].get(k) for k in ("project_start_seconds", "project_end_seconds"))
    known = type(start) in (int, float) and type(end) in (int, float)
    secs = [v for v in asked if not known or start + 1e-4 <= v <= end - 1e-4]
    if not secs:
        return view._split_audio_many(event, positions, checkpoint)     # says where the event is; writes nothing
    if near and A.read_audio_event_fades(s, project, ref).get("crossfade_linked") is True:
        # As on 15 (audio_event_ops.split_audio_event): Cubase changes the partner of the crossfade too.
        raise ValueError(f"Nothing was split: audio event {project.id}.{ref} is part of a crossfade, and splitting a "
                         "crossfaded event also changes the other event of the crossfade. Remove the crossfade first (in "
                         "Cubase: select the events, Audio > Remove Fades), or split it in Cubase itself.")
    pieces, todo, steps, stopped, limit = {ref}, [(ref, secs)], [], None, E.MAX_ITEMS
    while todo and stopped is None:
        now = todo[:limit]
        items = [f"{r}@{cuts[len(cuts) // 2]:.17g}@{lane.rows[r]['state_token']}" for r, cuts in now]
        now = now[:_page(project, op, items, [r for r, _ in now])]
        got = _request(s, project, op, _list_wire(project, op, items[:len(now)]), checkpoint)
        reply = got["reply"]
        if (got["status"] == "refused" and len(now) > 1 and reply.get("error") in _ONE_BY_ONE
                and type(reply.get("submit_count")) is int and reply["submit_count"] == 0
                and reply.get("ok") is False and reply.get("receipt_preserved") is not True
                and reply.get("submitted") is False and not E.C.executed(reply)
                and not lane.halt and s.turn.pending_receipt is None):
            limit = 1
            continue
        made = reply.get("items") if reply.get("submitted") is True and isinstance(reply.get("items"), list) else []
        todo, later = todo[len(now):], []
        for k, (r, cuts) in enumerate(now):
            row = made[k] if k < len(made) and isinstance(made[k], dict) else {}
            halves = [h for h in (row.get("left_event_ref"), row.get("right_event_ref")) if isinstance(h, str)]
            middle = len(cuts) // 2
            step = {"status": got["status"], "cut_seconds": cuts[middle], "source_event_id": f"{project.id}.{r}",
                    **{key: got[key] for key in ("request_id", "retain_request_id", "error") if got.get(key)}}
            if got["status"] == "applied" and len(set(halves)) == 2 and all(lane.has(h) for h in halves):
                step.update(left_event_id=f"{project.id}.{halves[0]}", right_event_id=f"{project.id}.{halves[1]}")
                pieces = pieces - {r} | set(halves)
                later += [(h, c) for h, c in zip(halves, (cuts[:middle], cuts[middle + 1:])) if c]
                carry = row.get("carried")
                if isinstance(carry, dict):
                    observed = {side: carry[side]["volume_curve"] for side in ("left", "right")
                                if isinstance(carry.get(side), dict) and isinstance(carry[side].get("volume_curve"), dict)}
                    if observed:
                        step["volume_curve"] = observed
                F._note_split_pieces(dict(step))
            else:
                if got["status"] == "applied":
                    step.update(status="incomplete", error="Cubase made this cut, but the bridge did not name both pieces. "
                                                           "Read the track with arrangement_read before you go on.")
                stopped = stopped or A.explain_audio_edit_refusal(
                    {**step, **{key: reply[key] for key in ("volume_model_check", "volume_model_flags") if key in reply}}, "split")
            if reply.get("other_events_changed") not in (0, None):
                step["other_events_changed"] = reply["other_events_changed"]    # group members that Cubase cut too
            if isinstance(reply.get("group_members_split"), list) and reply["group_members_split"]:
                step["group_members_split"] = reply["group_members_split"]
            steps.append(step)
        todo += later
        if stopped is None and todo and (lane.halt or s.turn.pending_receipt is not None):
            stopped = {"cut_seconds": todo[0][1][0], "error": lane.halt or got.get("error") or "stopped"}
    steps.sort(key=lambda v: v["cut_seconds"])
    done = [v for v in steps if "left_event_id" in v]
    rows = sorted((lane.rows[p] for p in pieces if p in lane.rows), key=lambda r: r.get("project_start_seconds") or 0.0)
    ids = [f"{project.id}.{r.get('event_id') or r.get('event_ref')}" for r in rows]
    out = {"status": "applied" if stopped is None else "incomplete" if done else "refused", "action": "split",
           "source_event_id": f"{project.id}.{ref}", "cuts_requested": len(asked), "cuts_made": len(done),
           "cut_seconds": [round(v, 6) for v in secs], "piece_ids": ids, "piece_count": len(ids)}
    if done:
        grid, tempo = F.read_grid_and_tempo(s, project)
        out["pieces"] = [_piece(i, r, grid, tempo, F) for i, r in zip(ids, rows)]
    out["steps"] = steps
    out["ids_note"] = (f"{project.id}.{ref} no longer exists; only use piece_ids / pieces (in time order). Pieces named in "
                       "steps may have been split again." if done else "No cut was confirmed. Inspect the track before deciding." if any(
                            v["status"] == "incomplete" for v in steps) else "Nothing was cut.")
    _finish(s, out, [])
    if out["undo_steps"] > 1:
        out["undo_note"] = (f"Later cuts need the pieces of earlier ones, so Cubase holds {out['undo_steps']} undo steps for "
                            f"these {len(done)} cuts.")
    if stopped is not None:
        if any(v["status"] == "incomplete" for v in steps):
            out.update(status="incomplete", piece_ids_are_last_verified=True,
                       ids_note="The last cut is unconfirmed. The piece list is the last verified state. "
                                "Refresh arrangement_read before using IDs or choosing another edit.")
        cuts = {v["cut_seconds"] for v in done}
        out["stopped_at"] = {"cut_index": len(done) + 1, "seconds": round(stopped["cut_seconds"], 6),
                             "error": stopped.get("user_message") or stopped.get("error") or "Cubase did not verify this cut."}
        out["cuts_not_confirmed"] = [round(v, 6) for v in secs if v not in cuts]
    if len(secs) < len(asked):
        out["skipped_outside_event"] = [round(v, 6) for v in asked if v not in secs]
        out["note"] = (f"{len(asked) - len(secs)} cut position(s) lie outside the event and were skipped; the cuts inside "
                       "it are listed in steps.")
    return out


def _piece(event_id, row, grid, tempo, F) -> dict:
    out = {"event_id": event_id}
    for name in ("start", "end"):
        at = row.get(f"project_{name}_seconds")
        out[f"{name}_seconds"] = round(at, 6) if type(at) in (int, float) else None
        if grid is not None and tempo is not None and type(at) in (int, float):
            out[f"{name}_position"] = F.format_tick_position(grid, tempo.seconds_to_tick(at))["formatted"]
    return out


def _copy_pages(s, project, path, ref, seconds, checkpoint) -> tuple[list[dict], list[dict], dict | None]:
    """(copies made, applied page results, the page that ended it or None)."""
    made, pages, seen = [], [], {ref}
    todo = A.duplicate_pages(project, ref, seconds)
    def copy(page):
        row = A.explain_audio_edit_refusal(
            A.duplicate_audio_event(s, project, path, ref, page, checkpoint), "duplicate")
        ids = row.get("new_event_ids") or [row.get("new_event_id")]
        refs = [i[len(project.id) + 1:] for i in ids if isinstance(i, str) and i.startswith(project.id + ".")]
        if row.get("status") != "applied":
            return {**row, **({"reported_event_ids": [i for i in ids if i]} if any(ids) else {})}
        if (len(ids) != len(page) or len(refs) != len(page) or not all(E._HANDLE.fullmatch(r) for r in refs)
                or len(set(refs)) != len(refs) or not seen.isdisjoint(refs)):
            return {**row, "status": "incomplete", "result_unknown": True,
                    "reported_event_ids": ids, "error": "The bridge did not name every copy uniquely. "
                    "Read the track with arrangement_read before you go on."}
        seen.update(refs)
        return row
    rows, left = _each(s, todo, copy, stop=True)
    for page, row in zip(todo, rows):
        if row.get("status") != "applied":
            return made, pages, {**row, "copy_index": len(made) + 1, "seconds": round(page[0], 6)}
        refs = [i[len(project.id) + 1:] for i in (row.get("new_event_ids") or [row["new_event_id"]])]
        pages.append(row)
        made += [{"ref": r, "seconds": at, "request_id": row.get("request_id")} for r, at in zip(refs, page)]
    if left:
        return made, pages, {"status": "not_run", "copy_index": len(made) + 1, "seconds": round(left[0][0], 6),
                             "error": s.audio.halt or "stopped"}
    return made, pages, None


def _distinct(seconds) -> None:
    ordered = sorted(seconds)
    for a, b in zip(ordered, ordered[1:]):
        if abs(b - a) <= 1e-4:
            raise ValueError(f"Nothing was written: target position {a:.4f} s appears twice in one duplicate call. "
                             "Pass distinct target positions (to copy a group of events as one unit to a bar, pass a "
                             "single anchor position like position='30:1', not one position per event).")


def _read_back(s, made) -> tuple[dict, str | None]:
    if not made or s.turn.pending_receipt is not None:
        return {}, None
    try:
        found = s.audio.starts([c["ref"] for c in made])
    except (BridgeError, ValueError, ModalDialogUp) as exc:
        return {}, str(exc)
    return found, None if found else "the bridge gave no project seconds for the new events"


def _copies_result(s, project, ref, requested, made, pages, stopped, found, why, grid, tempo) -> dict:
    from .facade import format_tick_position
    rows = []
    for c in made:
        got = found.get(c["ref"])
        row = {"event_id": f"{project.id}.{c['ref']}", "start_seconds": round(got, 6) if got is not None else None,
               "read_back": got is not None and abs(got - c["seconds"]) <= 1e-3}
        if grid is not None and tempo is not None and got is not None:
            row["start_position"] = format_tick_position(grid, tempo.seconds_to_tick(got))["formatted"]
        rows.append(row)
    back = sum(r["read_back"] for r in rows)
    whole = stopped is None and why is None and back == requested == len(rows)
    uncertain = bool(stopped and (stopped.get("result_unknown") or stopped.get("outcome") == "unknown"
                                  or s.turn.pending_receipt is not None and not stopped.get("group_outcome")))
    out = {"status": "applied" if whole else "incomplete" if rows or uncertain else "refused",
           "source_event_id": f"{project.id}.{ref}", "requested_copies": requested, "created": len(rows),
           "new_event_ids": [c["event_id"] for c in rows],
           "read_back": back, "copies": rows, "undo_steps": len(pages), "native_exchanges": len(pages) + bool(stopped)}
    if not whole and (rows or uncertain):
        out["automatic_retry_allowed"] = False
    if uncertain:
        out["result_unknown"] = True
    if why is not None:
        out["readback_error"] = str(why)[:600]
        out["read_back_note"] = f"Cubase verified each copy when it was made. A second look was not possible: {why}"[:600]
    carried = [c for p in pages for c in (p["carried"] if isinstance(p.get("carried"), list) else [p.get("carried")]) if c]
    if carried:
        out["carried"] = carried[0] if all(c == carried[0] for c in carried) else carried
    overlaps = list(dict.fromkeys(o for p in pages for o in p.get("overlaps") or []))
    if overlaps:
        out["overlaps"] = overlaps
    notes = [n for p in pages if (n := s.audio.notes.get(str(p.get("request_id"))))]
    if notes:
        out.update(notes[-1])
    if rows:
        out["first"] = rows[0].get("start_position") or rows[0]["start_seconds"]
        out["last"] = rows[-1].get("start_position") or rows[-1]["start_seconds"]
    if stopped is not None:
        out["stopped_at"] = {k: stopped[k] for k in ("copy_index", "seconds", "status", "error", "user_message",
                                                     "request_id", "reported_event_ids") if stopped.get(k) is not None}
        reason = stopped.get("user_message") or stopped.get("error") or "Cubase did not verify these copies."
        out["error"] = (f"Stopped at copy {stopped['copy_index']} of {requested}: {reason} " + (
            f"{len(rows)} copies were confirmed when made." if rows else "No copy was confirmed."
            if uncertain else "Nothing was copied."))
    elif not whole:
        out["error"] = f"{len(rows)} copies were made, but only {back} read back at their positions."
    return out


def _start_of(s, ref) -> float:
    start = s.audio.rows[ref].get("project_start_seconds")
    if type(start) not in (int, float):
        raise BridgeError("The bridge gives no project seconds for this event, so copies relative to it cannot be placed. "
                          "Nothing was written. Pass the target position(s) instead of repeat.", outcome="not_submitted")
    return float(start)


def _duplicate_many(view, s, project, path, ref, position, repeat, checkpoint) -> dict:
    from . import facade as F
    grid, tempo = F.read_grid_and_tempo(s, project)
    s.audio.prime([ref])
    anchor = _start_of(s, ref) if position is None else 0.0
    seconds = view._group_anchor_seconds(s, project, grid, tempo, anchor, position, repeat)
    if len(seconds) > F.MAX_PLACEMENTS:
        raise ValueError(f"At most {F.MAX_PLACEMENTS} copies per call.")
    _distinct(seconds)
    made, pages, stopped = _copy_pages(s, project, path, ref, seconds, checkpoint)
    found, why = _read_back(s, made)
    return _paged_note(s, _copies_result(s, project, ref, len(seconds), made, pages, stopped, found, why, grid, tempo))


def _duplicate_group(view, s, project, events, position, repeat, checkpoint) -> dict:
    from . import facade as F
    lane = s.audio
    resolve = _resolve_audio_ids(view, project, lane.nodes())
    members = [resolve(e) for e in events]
    if len({ref for _, ref in members}) != len(members):
        raise ValueError("The event list names an event twice.")
    lane.prime([ref for _, ref in members], checkpoint=checkpoint)
    members = [(list(path), ref, None, _start_of(s, ref)) for path, ref in members]
    grid, tempo = F.read_grid_and_tempo(s, project)
    first = min(m[3] for m in members)
    anchors = view._group_anchor_seconds(s, project, grid, tempo, first, position, repeat)
    _distinct(anchors)
    note = None
    if repeat is None and isinstance(position, list) and len(anchors) == len(members) >= 3:
        # The 15 rule: positions that repeat the group's own offsets mean one copy of the group, not n x n copies.
        low = min(anchors)
        if all(abs((a - low) - (m - first)) <= 0.025 for a, m in zip(sorted(anchors), sorted(m[3] for m in members))):
            anchors = [low]
            note = (f"position=[{len(position)} positions] matched the relative offsets of the {len(members)} source "
                    "events, so the group was duplicated once to its first anchor. Next time pass one anchor position.")
    total = len(anchors) * len(members)
    if total > F.MAX_PLACEMENTS:
        raise ValueError(f"At most {F.MAX_PLACEMENTS} copies per call ({len(anchors)} x {len(members)} requested).")
    per_event = view._group_member_seconds(s, project, tempo, first, anchors, members, repeat)
    op, size = "duplicate_audio_event", A.duplicate_batch_size(project)
    made: dict[str, list] = {m[1]: [] for m in members}
    pages: dict[str, list] = {m[1]: [] for m in members}
    todo = [(m[1], at) for m, seconds in zip(members, per_event) for at in seconds]
    stopped = None
    affected = {}
    seen = set(made)
    while todo:                              # as many copies as one request holds, source after source
        items, used, room = [], 0, E.MAX_BYTES - len(_list_wire(project, op, []))
        for ref, at in todo:
            new = not items or items[-1][0] != ref
            room -= len(f"{at:.17g}") + 1 + (len(ref) + 67 if new else 0)
            if used and (used == size or room < 0 or new and len(items) == E.MAX_ITEMS):
                break
            items.append((ref, [at])) if new else items[-1][1].append(at)
            used += 1
        got = _request(s, project, op, _list_wire(project, op, [
            f"{ref}@{';'.join(f'{v:.17g}' for v in at)}@{lane.rows[ref]['state_token']}" for ref, at in items]), checkpoint)
        new_refs = got["reply"].get("new_event_refs")
        if got["status"] == "refused" and not lane.applied:
            raise _whole_refusal(s, project, got, [ref for ref, _ in items], "to copy the group")
        retained_edit = got.get("retain_unconfirmed") is True and got["reply"].get("effect_verified") is True
        if (got["status"] == "applied" or retained_edit) and (not isinstance(new_refs, list) or len(new_refs) != used
                or not all(isinstance(r, str) and E._HANDLE.fullmatch(r) for r in new_refs)
                or len(set(new_refs)) != used or not seen.isdisjoint(new_refs)):
            got.update(status="incomplete", result_unknown=True, error="The bridge did not name every copy uniquely. "
                       "Read the track with arrangement_read before you go on.")
        if got["status"] != "applied":
            # A page can finish B, contain all of C and start D. Capture these
            # spans before recording any confirmed writes from a failed retain.
            affected = {r: (len(made[r]), ats) for r, ats in items}
            if got.get("result_unknown"):
                outcome = "unknown"
            elif retained_edit:
                outcome = "applied_receipt_unconfirmed"
            elif got["status"] == "refused" and got["reply"].get("submitted") is not True:
                outcome = "not_submitted"
            elif got["status"] == "no_change" or got["reply"].get("cubase_made_no_change") is True:
                outcome = "no_change"
            else:
                outcome = "unknown"
            stopped = {**got, "outcome": outcome, "group_outcome": True}
            if outcome != "applied_receipt_unconfirmed":
                if isinstance(new_refs, list):
                    stopped["reported_event_ids"] = [f"{project.id}.{r}" for r in new_refs
                                                     if isinstance(r, str) and E._HANDLE.fullmatch(r)]
                break
        seen.update(new_refs)
        carried = got["reply"].get("carried") or []
        page = {"request_id": got["request_id"]}
        for k, ((ref, at), copy) in enumerate(zip(todo[:used], new_refs)):
            made[ref].append({"ref": copy, "seconds": at, "request_id": got["request_id"]})
            if not pages[ref] or pages[ref][-1]["request_id"] != got["request_id"]:
                pages[ref].append({**page, "carried": []})
            pages[ref][-1]["carried"] += carried[k:k + 1]
        if stopped is not None:
            break
        todo = todo[used:]
    if stopped and stopped.get("retain_unconfirmed"):
        found, why = {}, "the edit receipt was not settled"
    else:
        found, why = _read_back(s, [c for rows in made.values() for c in rows])
    results = []
    for (_, ref, _, _), seconds in zip(members, per_event):
        end = None
        if ref in affected:
            start, ats = affected[ref]
            end = {**stopped, "copy_index": start + 1, "seconds": round(ats[0], 6)}
            # Never assign an unverified page-wide list of IDs to one source.
            if len(affected) > 1:
                end.pop("reported_event_ids", None)
        elif stopped and not made[ref]:
            break                            # no placement on any attempted page
        row = _copies_result(s, project, ref, len(seconds), made[ref], pages[ref], end, found, why, grid, tempo)
        carry = row.get("carried")
        details = carry if isinstance(carry, list) else [carry]
        models = [x["volume_curve"] for x in details if isinstance(x, dict)
                  and isinstance(x.get("volume_curve"), dict)]
        if models:
            row["volume_curve"] = dict(models[0])
            hint = next((v["observation"] for v in models if v.get("observation")), None)
            if hint:
                row["volume_curve"]["observation"] = hint
        if end:
            row["stopped_at"].update(count=len(ats), outcome=end["outcome"])
            row["not_run_copies"] = len(seconds) - start - len(ats)
            if end["outcome"] == "unknown":
                row["unknown_copies"] = len(ats)
        results.append(row)
    created = sum(r["created"] for r in results)
    whole = len(results) == len(members) and all(r["status"] == "applied" for r in results)
    uncertain = any(r.get("result_unknown") for r in results)
    out = {"status": "applied" if whole else "incomplete" if created or uncertain else "refused", "events": len(members),
           "group_copies": len(anchors), "requested_copies": total, "created": created,
           "read_back": sum(r["read_back"] for r in results),
           "per_event": [{k: r[k] for k in ("source_event_id", "created", "first", "last", "status", "error",
                                            "read_back_note", "read_back", "stopped_at", "unknown_copies",
                                            "not_run_copies", "volume_curve") if k in r} for r in results],
           "new_event_ids": [c["event_id"] for r in results for c in r["copies"]]}
    _paged_note(s, out)
    if note:
        out["note"] = note
    if not whole:
        out["not_run_events"] = [f"{project.id}.{m[1]}" for m in members[len(results):]]
        if stopped:
            count = sum(len(ats) for _, ats in affected.values())
            out["failed_batch"] = {
                "stage": "retain" if stopped.get("retain_unconfirmed") else "duplicate",
                "events": [f"{project.id}.{r}" for r in affected], "count": count,
                **{k: stopped[k] for k in ("outcome", "request_id", "retain_request_id", "reported_event_ids")
                   if stopped.get(k) is not None}}
            out["not_run_copies"] = len(todo) - count
            if stopped["outcome"] == "unknown":
                out["unknown_copies"] = count
            if stopped.get("retain_unconfirmed") or s.turn.pending_receipt is not None:
                out["receipt_pending"] = True
        if why is not None:
            out["readback_error"] = str(why)[:600]
        if created or uncertain:
            out["automatic_retry_allowed"] = False
        if uncertain:
            out["result_unknown"] = True
        bad = next((r for r in results if r.get("stopped_at")), None) or next(
            r for r in results if r["status"] != "applied")
        out["error"] = f"{bad['source_event_id']}: {bad.get('error')} See new_event_ids for copies confirmed when made."
    return out


# ------------------------------------------------------------------------------------------------ delete, import
def _delete_failure310(s, project, out, got, page, later, retained_edit):
    """Keep the failed native group distinct from confirmed deletions and unsent IDs."""
    pending = s.turn.pending_receipt is not None
    failed = [f"{project.id}.{r}" for r in page]
    suffix = [f"{project.id}.{r}" for r in later]
    stage = "retain" if retained_edit else "delete"
    if retained_edit:
        outcome = "applied_receipt_unconfirmed"
    elif got["status"] == "refused" and not pending and got["reply"].get("submitted") is not True:
        outcome = "not_submitted"
        suffix = failed + suffix
    else:
        outcome = "unknown"
    index = len(out["operations"]) - int(retained_edit)
    detail = {"index": index, "events": failed, "stage": stage, "status": "incomplete",
              "outcome": outcome, "request_id": got.get("request_id")}
    if retained_edit and got.get("retain_request_id") is not None:
        detail["retain_request_id"] = out["retain_request_id"] = got["retain_request_id"]
    if pending:
        detail["receipt_pending"] = out["receipt_pending"] = True
    if outcome == "unknown":
        out["result_unknown"] = True
    if out["deleted_event_ids"]:
        out["written"] = True
    partial = out["deleted_event_ids"] and not retained_edit
    out.update(status="partial" if partial else "incomplete", error=got.get("error") or "Unconfirmed audio deletion",
               outcome="partial" if partial else outcome, request_id=got.get("request_id"), failed_batch=detail,
               failed_batch_outcome=outcome, not_sent_event_ids=suffix, automatic_retry_allowed=False)


def audio_events_delete(studio, only, events, *, checkpoint=None):
    from . import facade as F

    def body(view, s, project):
        E.require(s, "audio_events_delete", "delete_audio_events")
        resolve = _resolve_audio_ids(view, project, s.audio.nodes())
        targets = [resolve(e) for e in events]
        refs = [ref for _, ref in targets]
        if not refs or len(set(refs)) != len(refs):
            raise ValueError("Provide distinct audio events to delete.")
        linked = [f"{project.id}.{r}" for r in _links(s.audio, refs, checkpoint)
                  if s.audio.rows[r].get("crossfade_linked") is True
                  or A.read_audio_event_fades(s, project, r).get("crossfade_linked") is True]
        if linked:
            raise ValueError(f"Nothing was deleted: audio event(s) {sorted(linked)} are part of a crossfade, and deleting a "
                             "crossfaded event cannot be verified by the bridge. Remove the crossfade first (in Cubase: "
                             "select the events, Audio > Remove Fades), or delete the events in Cubase itself.")
        op, out, left = "delete_audio_events", {"status": "applied", "project_id": project.id, "deleted_event_ids": [],
                                                "operations": []}, refs
        while left and not s.audio.halt and s.turn.pending_receipt is None:
            items = [f"{r},{s.audio.rows[r]['state_token']}" for r in left[:E.MAX_ITEMS]]
            n = _page(project, op, items, left)
            page = left[:n]
            got = _request(s, project, op, _list_wire(project, op, items[:n]), checkpoint)
            reply, done = got["reply"], got["status"] == "applied"
            if got["status"] == "refused" and not s.audio.applied:
                raise _whole_refusal(s, project, got, page, "to delete these events")
            after = reply.get("after")
            observed = after.get("target_events") if isinstance(after, dict) else None
            confirmed = (reply.get("submitted") is True and reply.get("effect_verified") is True
                         and reply.get("deleted_event_refs") == page
                         and isinstance(observed, list) and len(observed) == len(page)
                         and all(isinstance(row, dict) and row.get("event_ref") == r and row.get("present") is False
                                 for r, row in zip(page, observed)))
            later = left[n:]
            if confirmed:
                ids = [f"{project.id}.{r}" for r in page]
                out["deleted_event_ids"] += ids
                out["operations"].append({"request_id": reply.get("id"), "deleted_event_ids": ids, "receipt_released": done})
                left = left[n:]
                F._DELETED_AUDIO_EVENTS.update(dict.fromkeys(ids, str(reply.get("id"))))
            elif done:
                got.update(status="incomplete", error="Cubase applied the deletion, but the bridge did not confirm every event.")
            if got["status"] != "applied":
                _delete_failure310(s, project, out, got, page, later, confirmed)
                break
        if left:
            if "failed_batch" not in out:
                out.update(status="incomplete", automatic_retry_allowed=False)
            out["not_confirmed_deleted"] = [f"{project.id}.{r}" for r in left]
        return _paged_note(s, _finish(s, out, []))
    return _on_one_session(studio, only, "audio_events_delete", body)


# One tool call is one Undo step when the bridge could register and join both history entries (history_fold); the count says which.
_TWO_EDITS = ("undo_steps counts the Undo steps of this call. 1: one Undo takes back {what} together. "
              "2: the first takes back {second}, the next {first}.")


def _audio_request_id(reply):
    batches = reply.get("batches")
    batch = batches[0] if isinstance(batches, list) and len(batches) == 1 and isinstance(batches[0], dict) else {}
    rid = reply.get("failed_request_id") or reply.get("request_id") or batch.get("request_id")
    return str(rid) if rid is not None else None


def _audio_unsettled(reply):
    from .core.aci_errors import receipt
    risk = receipt(reply)
    return (risk.hold or _audio_uncertain(reply)
            or (reply.get("status") != "imported" and (reply.get("receipt_id") or reply.get("reconcile_operation"))
                and reply.get("receipt_released") is not True))


def _audio_uncertain(reply):
    return (reply.get("outcome") == "unknown" or any(reply.get(key) is True for key in
            ("outcome_unknown", "result_unknown", "state_unknown", "execution_unknown", "submitted_result_unknown")))


def _import_declined16(reply):
    """No call is repeated. Offer the track-bound continuation only on a known refusal before attachment."""
    from .core.aci_errors import receipt
    if (reply.get("outcome") not in (None, "not_submitted")
            or reply.get("status") in ("imported", "applied", "unknown", "pending", "needs_user", "partial", "unconfirmed")
            or reply.get("ok") is True or _audio_unsettled(reply) or receipt(reply).partial
            or any(reply.get(k) for k in (
                "interrupted", "modal_dialog_open", "deferred_by_user_activity", "do_not_replay",
                "session_changed", "project_changed", "target_changed", "user_takeover", "cancelled",
                "submitted", "executed", "written", "event_id", "event_ref", "effect_verified",
                "pool_attachment_attempted", "pool_clip_retained", "project_audio_copy_created",
                "native_history_owned", "timeline_event_undone", "pending_batch", "pending_receipt", "reconcile_operation"))):
        return False
    # A bound studio can refuse a changed project without a cooperation turn or a structured native error.
    reason = str(reply.get("error") or "").casefold()
    if reason.startswith(("the attached project is no longer active", "the active project changed",
                          "active project changed", "changed project", "cubase switched projects",
                          "the track or channel id belongs to another project", "host_pin_mismatch:",
                          "expected_active_project_mismatch", "expected_active_root_mismatch", "host_busy", "cubase is busy",
                          "settle_existing_wav_import_receipt_first", "previous_audio_geometry_receipt_pending",
                          "deferred_by_user_activity", "control returned to the user")):
        return False
    return (reply.get("outcome") == "not_submitted"
            or reply.get("submitted") is False and reply.get("pool_attachment_attempted") is False
            or reply.get("error") == "WAV_sample_rate_differs_from_active_project_and_conversion_not_supported")


def _import_failed(reply, created, again, cleanup=None):
    """Creation has committed. A later phase may be refused or still open."""
    from .core.aci_errors import receipt
    out = dict(reply)
    # Preserve the import-stage facts without attributing 'nothing ran' to the tool.
    for key in ("status", "outcome", "submitted", "write_attempted", "written", "nothing_ran", "executed"):
        if key in out:
            out["import_" + key] = out.pop(key)
    out.update(status="incomplete", outcome="partially_applied", written=True, submitted=True, write_attempted=True,
               do_not_replay=True, retryable=False, created_track=created,
               error=str(reply.get("error") or "The import did not complete."))
    pending = cleanup if cleanup is not None else reply
    if cleanup is not None:
        rid = _audio_request_id(cleanup)
        if rid is not None:
            out["cleanup_request_id"] = rid
        out["cleanup_status"] = cleanup.get("status")
        for flag in ("interrupted", "modal_dialog_open"):
            if cleanup.get(flag) is True:
                out[flag] = True
        if "submitted" in cleanup or cleanup.get("outcome") == "not_submitted":
            out["cleanup_submitted"] = cleanup.get("submitted", False)
        if cleanup.get("status") == "applied" and not _audio_unsettled(cleanup):
            out.pop("created_track")
            out.update(outcome="track_removed", created_track_removed=True, undo_steps=2,
                       undo_note="Cubase refused the file, so the new track was removed again. "
                                 "undo_steps counts creation and removal. Any converted file is kept.")
            return out
        out["cleanup_error"] = cleanup.get("error") or cleanup.get("status")
        if cleanup.get("preflight"):
            out["cleanup_preflight"] = cleanup["preflight"]
        out["created_track_removed"] = None if _audio_unsettled(cleanup) else False
    if _audio_unsettled(pending):
        risk = receipt(pending)
        unknown = risk.unknown or _audio_uncertain(pending)
        out.update(automatic_retry_allowed=False)
        if unknown:
            out.update(outcome="unknown", result_unknown=True)
        if risk.pending or (pending.get("receipt_released") is not True and
                            (pending.get("receipt_id") or pending.get("reconcile_operation"))):
            if cleanup is not None and "receipt_released" in out:
                out["import_receipt_released"] = out.pop("receipt_released")
            out["receipt_pending"] = True
            if not unknown:
                out["outcome"] = "applied_pending"
        if cleanup is not None:
            if rid is not None:
                out["request_id"] = rid
            if pending.get("pending_batch"):
                out["pending_batch"] = pending["pending_batch"]
            if pending.get("pending_receipt"):
                out["pending_receipt"] = pending["pending_receipt"]
            out["next_step"] = "Removal is not confirmed. Read project_overview and the outstanding receipt. Do not replay."
            return out
        out["next_step"] = "Check the pending receipt and arrangement_read on the created track. Do not replay."
        return out
    if _import_declined16(reply):
        out["undo_steps"] = 1
        if cleanup is None or cleanup.get("cleanup_unavailable") is True and _import_declined16(cleanup):
            out.update(import_again={"tool": "audio_import", "args": again},
                       next_step="The track was created but the file was not attached. Resolve the issue and, if wanted, "
                                 "use import_again on that track. Do not repeat track creation.")
            return out
    out["next_step"] = "The track was created. Check it in its original project. Leave user changes in place. Do not replay."
    return out


def _import_on_new_track(studio, only, path, position, *, checkpoint, **options):
    """15's audio_import without a track: a new Audio track named after the file, the import onto it, and the track taken away again
    when Cubase certainly refused before anything was attached. Every step is a tool call of its own, bound to one project."""
    import re
    from pathlib import Path
    from .adapters.audio_import_ops import _validate_wav_path, preflight_wav_source
    from .core.aci_errors import receipt
    from .core.host16_session import bound_studio, created_track_id
    from .core.track_create import TrackSpec, _REF
    from .core.cooperation import current
    from .core.host16_track_lifecycle import _retire_import16
    from .musical_notation import parse_position

    # A wrong position or file is refused before the track is made. An encoding that 15 converts passes.
    parse_position(position, allow_seconds=True)
    try:
        preflight_wav_source(_validate_wav_path(path), wide=True)
    except ValueError as exc:
        if not studio._CONVERTIBLE.search(str(exc)):
            raise
    seen = {}

    def look(view):
        with view.mailbox.session() as s:
            s.bound_project16()
            edit = E.EDITS[E.IMPORT]
            E.require(s, "audio_import", E.IMPORT, edit.retain, edit.undo, edit.acknowledge)
            seen.update(project=s.project.id, names={n.get("name") for n in s.tree().get("nodes") or () if isinstance(n, dict)})
        return {}
    _run(studio, only, "audio_import", look, _AudioView)
    project, bound = seen["project"], bound_studio(studio, seen["project"])
    stem = re.sub(r"\s+", " ", Path(path).stem).strip()[:40] or "Sound"
    name, n = stem, 2
    while name in seen["names"]:
        name, n = f"{stem} {n}", n + 1

    def next_checkpoint():
        if checkpoint is not None:
            checkpoint()
        turn = current()
        if turn is not None and turn.busy:
            raise BridgeError("Control returned to the user before the next write.")

    def call(tool, *args, **kw):
        """(reply, the refusal). An exception without a known outcome is an unknown result with its request ID."""
        try:
            turn = current()
            if turn is not None and turn.busy:
                raise BridgeError("Control returned to the user before " + tool + ". No further request was sent.")
            if tool == "tracks_delete":
                return _retire_import16(bound, only, *args, checkpoint=next_checkpoint), None
            return getattr(bound, tool)(*args, **kw), None
        except (BridgeError, ValueError, ModalDialogUp) as exc:
            rid = getattr(exc, "request_id", None)
            if isinstance(exc, ModalDialogUp) and turn is not None:
                turn.modal_handoff()
            if getattr(exc, "outcome", "not_submitted") == "not_submitted" and not getattr(exc, "pending_batch", None):
                detail = getattr(exc, "reply", None)
                extra = {}
                if tool == "audio_import" and isinstance(detail, dict):
                    # Keep the original refusal separate from a pending older receipt or a handoff.
                    if not _import_declined16({"outcome": "not_submitted", **detail}):
                        extra = {k: detail[k] for k in ("pending_batch", "pending_receipt", "receipt_pending",
                                 "deferred_by_user_activity", "modal_dialog_open", "result_unknown") if k in detail}
                        extra["do_not_replay"] = True
                return {"status": "incomplete", "error": str(exc), "outcome": "not_submitted",
                        **extra,
                        **({"interrupted": True} if isinstance(exc, ModalDialogUp) or turn is not None and turn.busy else {}),
                        **({"modal_dialog_open": True} if isinstance(exc, ModalDialogUp) else {}),
                        **({"request_id": str(rid)} if rid is not None else {})}, exc
            return {"status": "incomplete", "outcome": "unknown", "result_unknown": True, "error": str(exc),
                    **({"request_id": str(rid)} if rid is not None else {}),
                    **({"pending_batch": exc.pending_batch} if getattr(exc, "pending_batch", None) else {})}, exc

    made, refusal = call("tracks_create", [TrackSpec(kind="audio", name=name)], project_id=project, checkpoint=next_checkpoint)
    rid = _audio_request_id(made)
    risk = receipt(made)
    tid = created_track_id(made, project) if made.get("status") == "applied" and not _audio_unsettled(made) else None
    if not tid or not tid.startswith(project + ".") or not _REF.fullmatch(tid[len(project)+1:]):
        if (made.get("status") != "applied" and not _audio_unsettled(made) and not risk.partial
                and not any(made.get(k) for k in ("tracks", "submitted", "written", "created"))):
            raise refusal or BridgeError(f"Could not create the audio track for this sound: {made.get('error') or made}",
                                         outcome="not_submitted", request_id=int(rid) if rid and rid.isdecimal() else None)
        return {**made, **({"request_id": str(rid)} if rid is not None else {}), "status": "incomplete", "outcome": "unknown",
                "result_unknown": True, "do_not_replay": True, "automatic_retry_allowed": False, "retryable": False, "source_path": path,
                "error": f"The new Audio track {name!r} is not confirmed ({made.get('error') or 'no usable track ID'}). Nothing was imported.",
                "next_step": "Read project_overview. If the track is there, import onto it with audio_import(track=<its ID>)."}
    created = {"id": tid, "name": made["tracks"][0].get("name") or name}
    again = {"track": tid, "source_path": path, "position": position.model_dump(mode="json") if hasattr(position, "model_dump") else position, **{k: v for k, v in options.items() if v}}
    out, _ = call("audio_import", source_path=path, position=position, track=tid, checkpoint=next_checkpoint, **options)
    out = dict(out)
    if rid is not None:
        out["creation_request_id"] = rid
    if (import_rid := _audio_request_id(out)) is not None:
        out["import_request_id"] = import_rid
    if _audio_unsettled(out):
        return _import_failed(out, created, again)
    if out.get("status") == "imported":
        return {**out, "created_track": created, "undo_steps": 2,
                "undo_note": _TWO_EDITS.format(what="the audio event and the new track", second="the event", first="the track")}
    turn = current()
    if turn is not None and turn.busy:
        out["interrupted"] = True
    if not studio._wav_refused_before_attach(out) or not _import_declined16(out):
        return _import_failed(out, created, again)
    gone, _ = call("tracks_delete", created, rid)
    return _import_failed(out, created, again, gone)


def audio_import(studio, only, media_id=None, position="1:1", *, source_path=None, track=None,
                 copy_to_project_audio=False, convert_sample_rate=False, convert_bit_depth=False, checkpoint=None):
    if media_id is None and source_path is None:
        raise ValueError("Provide either media_id (from media_search) or source_path (absolute local .wav path).")
    if track is None:
        named = source_path
        if named is None and isinstance(media_id, str) and not media_id.strip().startswith("wav-"):
            named = str(studio._media_path(media_id))
        if named is not None:
            return _import_on_new_track(studio, only, named, position, checkpoint=checkpoint, copy_to_project_audio=copy_to_project_audio,
                                        convert_sample_rate=convert_sample_rate, convert_bit_depth=convert_bit_depth)

    def run(view):
        # Asked first: a file is converted and copied only for a bridge that can take it.
        with view.mailbox.session() as s:
            s.bound_project16()
            edit = E.EDITS[E.IMPORT]
            E.require(s, "audio_import", E.IMPORT, edit.retain, edit.undo, edit.acknowledge)
            if track is None:
                raise s.refused(E.IMPORT, s.ladder.refuse(
                    "audio_import of an old 'wav-' media_id without track", "15 puts such a file on the selected track, which 16 does not serve",
                    extra="Pass the file as source_path (it gets a new track), or track=<Audio track ID>."), True)
        path, media = source_path, media_id
        if path is None and isinstance(media, str) and not media.strip().startswith("wav-"):
            path, media = str(view._media_path(media)), None
        return view._audio_import_converting(media, position, source_path=path, track=track,
                                             copy_to_project_audio=copy_to_project_audio,
                                             asked_to_convert=convert_sample_rate or convert_bit_depth,
                                             checkpoint=checkpoint)
    return _run(studio, only, "audio_import", run, _AudioView)


AUDIO_ROUTES = {f.__name__: f for f in (audio_event_edit, audio_events_delete, audio_import)}
