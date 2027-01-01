"""Cubase 16 time selection, on the existing project-bound command and locator paths."""
from __future__ import annotations

import math
from pydantic import BaseModel, ConfigDict, StrictBool, field_validator
from .mailbox import BridgeError, ModalDialogUp
from .music import Position, ProjectSeconds, ProjectTick, resolve_tick
from .tick_inputs import uses_display_ticks
from ..musical_notation import parse_position

class TimeRange404(BaseModel):
    model_config = ConfigDict(extra="forbid")
    start: str | Position | ProjectTick | ProjectSeconds
    end: str | Position | ProjectTick | ProjectSeconds
    restore_locators: StrictBool = True

    @field_validator("start", "end")
    @classmethod
    def _position(cls, value):
        # A nonzero fourth field must be interpreted at the current host's resolution.
        if not uses_display_ticks(value):
            parse_position(value, allow_seconds=True)
        return value

    def bounds(self, session):
        if uses_display_ticks(self.start) or uses_display_ticks(self.end):
            from . import display_resolution
            display_resolution.refresh(session.real, display_resolution.scope16(session.only))
        positions = [parse_position(v, allow_seconds=True) for v in (self.start, self.end)]
        if any(not isinstance(v, ProjectSeconds) for v in positions):
            grid, tempo, why = session.time_base()
            if tempo is None:
                raise ValueError(why.get("seconds") or "No verified tempo map. Use project seconds.")
        return tuple(float(v.project_seconds) if isinstance(v, ProjectSeconds)
                     else float(tempo.tick_to_seconds(resolve_tick(v, grid))) for v in positions)


_RANGE_EDITS409 = {"insert_silence":"Insert Silence", "split_range":"Split Range", "crop_range":"Crop Range"}


def validate_action409(action, target):
    if action is None:
        return
    if not isinstance(action,str) or action not in _RANGE_EDITS409:
        raise ValueError("Use insert_silence, split_range or crop_range for range_action.")
    if target is None:
        raise ValueError("Specify time_range as {start,end} or 'locators' for a range_action.")


def validate_range(value, tracks=None, parts=None, audio_events=None, audio_parts=None, add=False):
    if add or any(v is not None for v in (tracks, parts, audio_events, audio_parts)):
        raise ValueError("Use time_range alone. Cubase Select in Loop has no per-track or additive argument.")
    return value if value=="locators" else TimeRange404.model_validate(value)


_PUNCH = ("punch_linked_to_cycle", "punch_in_seconds", "punch_out_seconds")
_LOCS = ("left_seconds", "right_seconds")

def _same(a, b, keys):
    if not isinstance(a, dict) or not isinstance(b, dict) or any(
            k not in a or a[k] is None or b.get(k) is None for k in keys):
        return None
    return all(a[k]==b[k] for k in keys)

def _differences(a,b):
    if not isinstance(b,dict):
        return "transport_unavailable"
    # A locator edit moves the punch points only if linked. Keep reporting
    # their actual values, but don't take them back after a separate user edit.
    independent = a.get(_PUNCH[0]) is False and b.get(_PUNCH[0]) is False
    for k in (*_LOCS,*(_PUNCH[:1] if independent else _PUNCH)):
        if a.get(k) is not None and a[k]!=b.get(k):
            return k+"_changed"
    return None

def _punch(before, after):
    same = _same(before,after,_PUNCH)
    if same is True or same is None:
        return same
    return (before["punch_linked_to_cycle"] is True and after["punch_linked_to_cycle"] is True
            and all(after[k]==after.get(side) for k,side in zip(_PUNCH[1:],_LOCS)))


def _with_archive_marks412(session, target, checkpoint, range_action):
    if range_action is None:
        return _select(session,target,checkpoint)
    from .batch_scope import fresh_reads
    # Session.call only marks automatic archive retrieval while this opt-in
    # exists. A projected 'after' alone has neither the ID nor the marker.
    real=session.real
    previous=getattr(real,"_take_archives403",None)
    archives=real._take_archives403=[]
    try:
        with fresh_reads():
            result=_select(session,target,checkpoint,range_action,archives)
        if archives:
            result["recovered_from_archive"]=True
        return result
    finally:
        if previous is None:
            del real._take_archives403
        else:
            real._take_archives403=previous


def _frame412(epoch, transport, *, moving=False):
    pair=":expected_epoch=%d:l=%.17g:r=%.17g"%(epoch,transport["left_seconds"],transport["right_seconds"])
    if not moving:
        return pair
    linked=transport.get("punch_linked_to_cycle")
    if type(linked) is not bool or (linked and any(type(transport.get(k)) not in (int,float) for k in _PUNCH[1:])):
        raise BridgeError("The linked punch state for this locator change is unavailable.",outcome="not_submitted")
    return pair+":link="+("1:pin=%.17g:pout=%.17g"%(transport[_PUNCH[1]],transport[_PUNCH[2]]) if linked else "0")


def _matching412(record, action, pair):
    r=record.get("range_edit")
    return (isinstance(r,dict) and r.get("action")==action
            and all(type(r.get(k)) in (int,float) and r[k]==v for k,v in zip(_LOCS,pair)))


def _select(session, target, checkpoint, range_action=None, archives=None):
    from ..adapters.transport_ops import set_transport_seconds
    from ..adapters.ui_ops import command_wire
    from . import cooperation, host16_timecmd as T, host16_outcomes as O
    from .host16_ladder import MixerPreflight
    from .host16_view_owner import _pair
    class _BoundRange412(T._Lane):
        def call(self,command,*,writes=False,checkpoint=None,**more):
            if writes and command.startswith("set_transport_locators:"):
                command+=_frame412(epoch412,expected,moving=True)
            return super().call(command,writes=writes,checkpoint=checkpoint,**more)
    lane=T._Lane(session) if range_action is None else _BoundRange412(session)
    p=lane.bound_project16()
    restore=target!="locators" and target.restore_locators
    requested=None if target=="locators" else target.bounds(session)
    original=session.ladder.read_transport()
    epoch412=getattr(session.ladder,"range_epoch412",None)
    if range_action is not None and (type(epoch412) is not int or epoch412<0 or archives):
        raise BridgeError("No live project generation for this range. Nothing was sent.",outcome="not_submitted")
    old=_pair(original)
    pair=old if requested is None else requested
    if old is None:
        raise BridgeError("Cubase did not report the current locators. Nothing was sent.")
    if not all(map(math.isfinite,pair)) or pair[0]>=pair[1]:
        raise ValueError("Select in Loop needs a nonempty interval with start before end.")
    def recording_linked(state):
        return old!=pair and state.get("recording") is True and state.get("punch_linked_to_cycle") is True
    if recording_linked(original):
        raise BridgeError("Moving the linked punch points could affect this recording. Select the current locators directly.")
    if restore and old[0]>old[1]:
        raise ValueError("The original locators are reversed and cannot be restored. To keep the new pair, use restore_locators=false.")
    if (restore and old!=pair and original.get("punch_linked_to_cycle") is True
            and _same(original,original,_PUNCH) and tuple(original[k] for k in _PUNCH[1:])!=old):
        raise ValueError("The linked punch points differ from the locators. Temporary locator changes could not restore that pair.")

    steps={}
    out=dict(project_id=p.id, status="dispatched_unverified", effect_verified=False,
             selection_verified=False, selection_time_verified=False,
             requested_range_seconds={"start":pair[0],"end":pair[1]},
             source="current_locators" if requested is None else "specified",
             restore_requested=restore, locator_restore="not_needed", steps=steps,
             range_tool_requested=False, active_tool_verified=False, automatic_retry_allowed=False)
    expected=original
    last=original
    changed=False
    handoff=None
    unknown=False
    sent=False
    failure=None

    class _RangePreflight16(MixerPreflight):
        # Before each write the ladder calls guard(), including after a W2 transition.
        # This operation never repositions transport or takes over playback.
        preflight_range_locators16=True

    def guard():
        nonlocal handoff, last
        turn=cooperation.current()
        if turn and turn.takeover and not turn.transport_taken:
            handoff=turn.takeover
        else:
            last=session.ladder.read_transport()
            if range_action is not None:
                if archives:
                    raise BridgeError("The preflight was recovered late. No further command was sent.",outcome="not_submitted")
                if getattr(session.ladder,"range_epoch412",None)!=epoch412:
                    handoff="project_scope_changed"
                    raise BridgeError("The original project generation changed.",outcome="not_submitted")
            handoff=_differences(expected,last)
            if not handoff and recording_linked(last):
                handoff="recording_with_linked_punch"
            if not handoff and turn and turn.takeover and not turn.transport_taken:
                handoff=turn.takeover
        if handoff:
            if turn and not turn.takeover:
                turn.hand_back("project_select",handoff)
            raise BridgeError("Control returned to the user: "+handoff)
    preflight=_RangePreflight16(checkpoint,guard)

    def fail(step,why,*,uncertain=False):
        nonlocal failure, unknown
        if failure is None:
            failure=step
            out.update(failed_step=step,error=why)
        if uncertain:
            unknown=True
            out.update(result_unknown=True,outcome="unknown")
        return False

    def set_pair(step,wanted):
        nonlocal expected, last, changed, sent, handoff
        r=set_transport_seconds(lane,p,"set_locators",left_seconds=wanted[0],right_seconds=wanted[1],
                                checkpoint=preflight)
        steps[step]=r
        if r.get("deferred_by_user_activity"):
            handoff="user_activity"
        uncertain=O.uncertain(r) or session.turn.uncertain_write is not None
        if r.get("status") not in ("applied","unchanged") or uncertain:
            last=r.get("after") if uncertain else r.get("before") or last
            if uncertain and step=="set_locators":
                out["locator_restore"]="unconfirmed"
            return fail(step,r.get("error") or "Locator change not confirmed.",uncertain=uncertain)
        sent=sent or r["status"]=="applied"
        before,after=r.get("before"),r.get("after")
        if (r.get("project_id")!=p.id or r.get("effect_verified") is not True
                or _pair(before) is None or _pair(after)!=wanted or r.get("error")
                or r["status"]=="unchanged" and _pair(before)!=wanted):
            last=None
            return fail(step,"Inconsistent native locator receipt.",uncertain=True)
        last=after
        if step=="set_locators":
            changed=_pair(before)!=wanted
            if changed:
                out["locator_restore"]="not_attempted" if restore else "not_requested"
        handoff=_differences(expected,before)
        if handoff or recording_linked(after) or _punch(before,after) is False:
            handoff=handoff or "transport_or_punch_changed"
            return fail(step,handoff)
        expected=after
        if step=="restore_locators":
            if (_same(original,after,_PUNCH) is False
                    and not (original.get(_PUNCH[0]) is False and after.get(_PUNCH[0]) is False)):
                return fail(step,"Punch points differ after restoring the locators.")
            out["locator_restore"]="restored"
        return True

    def dispatch(step,category,command):
        nonlocal sent, last
        reply=lane.call("dispatch_command:"+command_wire(category,command),writes=True,checkpoint=preflight)
        receipt=reply.get("timer_receipt") or {}
        job=receipt.get("command_dispatch_job") or {}
        rid=reply.get("id")
        detail=dict(category=category,command=command,request_id=str(rid) if rid is not None else None,
                    dispatch_attempted=receipt.get("dispatch_attempted"),state=job.get("state"),
                    native_result=job.get("native_result"))
        steps[step]=detail
        if rid is not None:
            out["request_id"]=str(rid)
        if receipt.get("error") or reply.get("error"):
            detail["error"]=receipt.get("error") or reply.get("error")
        if step=="range_tool" and (reply.get("queued") is True or receipt.get("dispatch_attempted") is True):
            out["range_tool_requested"]=True
            from .host16_session import mark_range_tool452
            mark_range_tool452(p)
        if ((receipt.get("outcome")=="not_submitted" and receipt.get("dispatch_attempted") is False)
                or (reply.get("ok") is False and reply.get("queued") is not True
                    and (reply.get("submitted") is False or (
                        "submitted" not in reply and reply.get("outcome")=="not_submitted"
                        and reply.get("queued") is False and reply.get("dispatch_attempted") is False
                        and reply.get("dispatched") is False and reply.get("project_untouched_by_this_request") is True))
                    and not O.uncertain(reply) and session.turn.uncertain_write is None)):
            return fail(step,detail.get("error") or "Command refused.")
        # _timer_receipt matched PID/thread/build, queue request, project and epoch.
        if (receipt.get("dispatch_attempted") is not True or job.get("state")!="returned"
                or O.uncertain(receipt) or O.uncertain(reply) or session.turn.uncertain_write is not None):
            last=None
            return fail(step,detail.get("error") or "No matching terminal command receipt.",uncertain=True)
        sent=True
        if step=="range_tool":
            out["range_tool_requested"]=True
        if type(job.get("native_result")) is not int or job["native_result"]!=0 or detail.get("error"):
            return fail(step,detail.get("error") or "Cubase did not report a successful command return.",
                        uncertain=step=="range_action")
        return True

    def attempt(step,fn,*args):
        nonlocal last, handoff
        try:
            return fn(step,*args)
        except (BridgeError,ModalDialogUp,ValueError,OSError,TimeoutError) as exc:
            uncertain=(getattr(exc,"outcome",None)=="unknown" or session.turn.uncertain_write is not None
                       or isinstance(exc,OSError))
            if isinstance(exc,ModalDialogUp):
                handoff="modal_dialog_open"
            if uncertain:
                last=None
                if step=="range_tool":
                    out["range_tool_requested"]=None
                    from .host16_session import mark_range_tool452
                    mark_range_tool452(p)
            rid=getattr(exc,"request_id",None)
            steps[step]=dict(error=str(exc),request_id=str(rid) if rid is not None else None)
            return fail(step,str(exc),uncertain=uncertain)

    def combined412(step):
        nonlocal sent, last
        # One queue acknowledgment plus one matching terminal UI job. There
        # is no second dispatch based on a client-side selection receipt.
        encoded=command_wire("Tool","Range Tool")
        root=p.root.lower().removeprefix("0x").lstrip("0")
        wire=("dispatch_command:"+encoded+":expected_root="+root+_frame412(epoch412,expected)
              +":range_action="+range_action)
        reply=session.native(wire,writes=True,checkpoint=preflight)
        rid=reply.get("id")
        request=str(rid) if rid is not None else None
        detail=steps[step]=dict(category="Tool",command="Range Tool",request_id=request,
                               queued=reply.get("queued"),scope_epoch=reply.get("scope_epoch"))
        if request:
            out["request_id"]=request
        if (reply.get("ok") is False and reply.get("queued") is not True and not O.uncertain(reply)
                and session.turn.uncertain_write is None and (reply.get("submitted") is False or (
                    "submitted" not in reply and reply.get("outcome")=="not_submitted"
                    and reply.get("queued") is False and reply.get("dispatch_attempted") is False
                    and reply.get("dispatched") is False and reply.get("project_untouched_by_this_request") is True))):
            detail["error"]=reply.get("error") or "Range command refused."
            return fail(step,detail["error"])
        out.update(range_action_status="unknown",range_tool_requested=True if reply.get("queued") else None)
        from .host16_session import mark_range_tool452
        mark_range_tool452(p)
        def missing(reason):
            nonlocal last
            last=None
            return fail("range_action",reason,uncertain=True)
        if (reply.get("ok") is not True or reply.get("queued") is not True or O.uncertain(reply)
                or session.turn.uncertain_write is not None or type(reply.get("scope_epoch")) is not int
                or reply["scope_epoch"]!=epoch412 or not _matching412(reply,range_action,pair)
                or any(reply["range_edit"].get(k) is not False for k in ("select_attempted","edit_attempted"))):
            return missing(reply.get("error") or "Missing the scoped range acknowledgment.")
        receipt=T._timer_receipt(session,reply,root,encoded)
        job=receipt.get("command_dispatch_job") or {}
        detail.update(state=job.get("state"),dispatch_attempted=job.get("dispatch_attempted"),
                      native_result=job.get("native_result"))
        if any(r.get("recovered_from_archive") for r in (reply,receipt,job)) or archives:
            out["recovered_from_archive"]=True
        if not _matching412(job,range_action,pair):
            return missing(receipt.get("error") or "Missing the matching range job.")
        r=job["range_edit"]
        sel,edited=r.get("select_attempted"),r.get("edit_attempted")
        if type(sel) is not bool or type(edited) is not bool:
            return missing("Incomplete native range steps.")
        if job.get("dispatch_attempted") is True:
            sent=True
        for key,command,fired,code in (
                ("select_in_loop","Select in Loop",sel,r.get("select_result")),
                ("range_action",_RANGE_EDITS409[range_action],edited,r.get("edit_result"))):
            steps[key]=dict(category="Edit",command=command,request_id=request,scope_epoch=epoch412,
                            dispatch_attempted=fired,native_result=code)
        if sel:
            out["selection_request_id"]=request
        if edited:
            out["range_action_request_id"]=request
        if (receipt.get("outcome")=="not_submitted" and receipt.get("dispatch_attempted") is False
                and not sel and not edited):
            out.update(range_action_status="not_submitted")
            return fail(step,receipt.get("error") or "Range command refused.")
        if (job.get("state")!="returned" or receipt.get("dispatch_attempted") is not True
                or O.uncertain(receipt) or session.turn.uncertain_write is not None):
            return missing(receipt.get("error") or "No matching terminal range command.")
        code=job.get("native_result")
        selected=sel and type(r.get("select_result")) is int and r["select_result"]==0
        if type(code) is not int or (sel and code!=0) or (edited and not selected):
            return missing("Inconsistent native range steps.")
        if not edited:
            if not r.get("error"):
                return missing("No terminal Edit evidence.")
            out.update(range_action_status="not_submitted")
            return fail(step if code else ("range_action" if selected else "select_in_loop"),r["error"])
        if type(r.get("edit_result")) is not int or r["edit_result"]!=0 or r.get("error"):
            return missing(r.get("error") or "Cubase did not report a successful Edit return.")
        out.update(range_action_status="dispatched_unverified",do_not_replay=True)
        return True

    prepared=old==pair or attempt("set_locators",set_pair,pair)
    if range_action is not None:
        out.update(range_action=range_action,range_action_status="not_submitted",
                   range_action_request_id=None,selection_request_id=None,
                   range_scope="native_range_across_tracks",affected_tracks_verified=False,
                   locator_observation="selection_and_edit",history_ownership=None)
        if prepared:
            if archives:
                fail("range_tool","The locator receipt was recovered late. No range command was sent.")
            elif not attempt("range_tool",combined412) and unknown:
                out["range_action_status"]="unknown"
        if archives or out.get("recovered_from_archive"):
            # Only the terminal job can prove an archived dispatch. Do not use
            # late preparation or status to trigger another command or restore.
            if changed and restore:
                out["locator_restore"]="not_attempted_archived"
            last=None
    elif prepared and attempt("range_tool",dispatch,"Tool","Range Tool"):
        attempt("select_in_loop",dispatch,"Edit","Select in Loop")
    late412=range_action is not None and (archives or out.get("recovered_from_archive"))
    if prepared and restore and changed and not (unknown or handoff or late412):
        if not attempt("restore_locators",set_pair,old):
            out["locator_restore"]="unconfirmed" if unknown else "not_restored"
    elif sent and not (unknown or handoff or late412):
        try:
            last=session.ladder.read_transport()
        except (BridgeError,ModalDialogUp,ValueError,OSError) as exc:
            last=None
            fail("transport_after",str(exc))
        if last and (reason:=_differences(expected,last)):
            handoff=reason
            fail("transport_after",reason)
    out.update(locators_preserved=_same(original,last,_LOCS),punch_preserved=_same(original,last,_PUNCH))
    if failure=="set_locators" and unknown:
        out["locator_restore"]="unconfirmed"
    if last:
        out["last_observed"]={k:last.get(k) for k in (*_LOCS,*_PUNCH,"cycle_enabled")}

    if handoff:
        out.update(deferred_by_user_activity=True,collaboration={"tool":"project_select","reasons":[handoff]})
    if failure:
        out["status"]="incomplete" if sent or unknown else "refused"
        if unknown or sent:
            out["do_not_replay"]=True
        else:
            out["outcome"]="not_submitted"
    elif range_action is None:
        loc_note = ("Original locators were preserved." if out.get("locators_preserved") is True
                    else "Locators remain at the requested range." if not restore
                    else "Check locator_restore for locator state.")
        out["note"] = ("Range selection was dispatched via Range Tool + Select in Loop. Cubase does not expose "
                       f"range-selection readback, so bounds are unverified. {loc_note}")
    return out


def select(studio, only, *, time_range, tracks=None, parts=None, audio_events=None, audio_parts=None,
           add=False, checkpoint=None, range_action=None):
    from ..facade16 import _with_session
    from .host16_timecmd import _timer_features
    validate_action409(range_action,time_range)
    target=validate_range(time_range,tracks,parts,audio_events,audio_parts,add)
    flags=_timer_features(only.status)
    if any(flags.get(k) is not True for k in ("command_dispatch_v1","command_dispatch_project_v1")):
        raise BridgeError("Time selection needs project-bound Cubase 16 commands. Nothing was sent.")
    if range_action is not None and flags.get("range_edit_timer_v1") is not True:
        raise BridgeError("This Cubase 16 bridge does not support a single-turn range edit. Nothing was sent.",
                          outcome="not_submitted")
    return _with_session(studio,only,"project_select",lambda s:_with_archive_marks412(s,target,checkpoint,range_action))
