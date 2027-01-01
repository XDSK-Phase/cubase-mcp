"""Explicit Cubase 16 channel and loudness metering. No implicit playback, render, resume or seek back."""
from __future__ import annotations
import time
from . import cooperation as co
from . import host16_p4 as live
from .host16_reads import _pass_fits
from .mailbox import BridgeError
from .meter_audition import Pass
from ..adapters.transport_ops import set_transport_seconds
from .host16_ladder import observed_transport16


def _anchor(frame, project):
    """Only a running witness from the same qualified read. No client clock substitution."""
    if not isinstance(frame,dict):
        return None
    row=frame.get("playback_anchor")
    after=frame.get("after")
    tick=frame.get("transport_tick_ms")
    if (not isinstance(row,dict) or not isinstance(after,dict)
            or frame.get("active_root")!=project.root or frame.get("target")!="play"
            or frame.get("ok") is not True or frame.get("verified") is not True
            or frame.get("result_unknown") or frame.get("receipt_pending")
            or type(tick) is not int or not 0<tick<1<<64):
        return None
    spot,loop=co._playhead(row),co._loop(row)
    if not spot or not spot[2] or not loop or spot!=co._playhead(after):
        return None
    return (tick,spot[0],*loop)


def _ids(rows):
    return [(row["index"],row["track_id"]) for row in rows["channels"]]


def _no_group_meter(row, expected):
    """An unavailable local delegate, not a stale reading, silence, or a missing owner."""
    return (expected.get("role") in ("GroupChannel", "FxChannel")
            and row.get("role") == expected["role"] and row.get("channel_id") == expected.get("channel_id")
            and row.get("qualified_audio_owner") is True
            and row.get("availability") == "unavailable"
            and row.get("availability_reason") == "no_qualified_stock_local_delegate"
            and row.get("transport_playing") is True and row.get("transport_recording") is False
            and row.get("recent_two_sample_steady") is False
            and all(row.get(k) is None for k in ("peak", "max_hold", "clip")))


def finish_group(view, only, out, point, checkpoint):
    """An explicit audition only. Finish and leave the playback turn before a scoped mixdown."""
    if not point or not isinstance(out,dict):
        return out
    pid, dest, label, start, seconds, stop, loop = point
    if (out.get("transport_after") != "stopped" or out.get("project_id") != pid
            or out.get("status") not in (None,"completed","applied","ok","observed")
            or out.get("result_unknown") or out.get("receipt_pending") or out.get("outcome") == "unknown"):
        return out
    from ..facade16 import _with_session
    from .host16_export import _directory_scope
    from .music import ProjectSeconds
    from .host16_mixer import Mixer

    def reopen(session):
        if session.project.id != pid:
            return None
        # The qualified ID is never resolved again by name or by selection.
        rows = [x for x in Mixer(session).channels if x["id"] == dest]
        if len(rows)!=1 or rows[0].get("role") != label:
            return None
        root=_directory_scope(session,"Mixdown",True)[0]
        here=observed_transport16(session,session.project)
        position=co._playhead(here)
        cycle=co._loop(here)
        if (not position or not position[1] or position[0] != stop or not cycle
                or not co._same_loop(loop,cycle)):
            return None
        return root,rows[0].get("name")

    turn=co.current()
    def changed():
        return bool(turn and (turn.takeover or turn.project_id and turn.project_id != pid))
    began=time.monotonic()
    try:
        if checkpoint:
            checkpoint()
        pair=None if changed() else _with_session(view,only,"mixer_meters_read",reopen)
        if not isinstance(pair,tuple) or changed():
            return {**out,"meter_context_changed":True,"offline_fallback":False}
        root,name=pair
        # Use the exact seconds from the successful locate even if the tempo was changed afterwards.
        absolute=ProjectSeconds(project_seconds=start)
        measured=view._range_loudness(absolute,seconds,dest,checkpoint,_bound16=(pid,root))
        if isinstance(measured.get("from"),ProjectSeconds):
            measured["from"]=measured["from"].model_dump()
        measured.setdefault("channel_id",dest)
        if name and measured.get("channel") in (None,dest):
            measured["channel"]=name
    except (BridgeError,ValueError,OSError) as exc:
        measured={"status":"failed","error":str(exc)[:300],"channel_id":dest}
        if isinstance(exc,BridgeError):
            measured.update(outcome=exc.outcome,automatic_retry_allowed=False)
            if exc.request_id is not None:
                measured["request_id"]=str(exc.request_id)
    answer={**out,"offline_measurement":measured,"offline_elapsed_seconds":round(time.monotonic()-began,4)}
    if (measured.get("status") in ("running","finishing","unknown") or measured.get("outcome")=="unknown"
            or measured.get("result_unknown") or measured.get("receipt_pending")):
        answer.update(status="incomplete",automatic_retry_allowed=False,retryable=False)
        for k in ("outcome","result_unknown","receipt_pending","job_id","request_id","poll_args","next","collaboration"):
            if k in measured:answer[k]=measured[k]
    elif measured.get("status")!="measured":
        answer.update(status="partial",offline_error=measured.get("error") or measured.get("status"))
    return answer


def _stop_problem(why,project):
    if turn:=co.current():
        turn.takeover=turn.takeover or ("playback_changed_during_batch" if why=="playback_already_running" else why)
        turn.refresh=True
    return dict(status="partial",reason=why,project_id=project.id,retryable=False,automatic_retry_allowed=False,
                transport_after="not_owned",
                audition={"stage":"before_locate","play_sent":False,"stop_sent":False})


def _level_counts264(out, snaps):
    """Do not promote a held peak or an unchanged cache to a live level sample."""
    counts = {}
    for snap in snaps:
        for observation in snap.get("channels", ()):
            # audition() keys snapshots by the verified channel ID, not a possibly duplicated label.
            key = observation["channel"]
            tally = counts.setdefault(key, {})
            status = observation.get("level_status")
            tally[status] = tally.get(status, 0) + 1
    for row in out.get("channels", ()):
        tally = counts.get(row["channel"], {})
        zero = tally.get("live_zero", 0)
        live = zero + tally.get("live_signal", 0)
        steady = tally.get("steady_cache_signal", 0) + tally.get("steady_cache_zero", 0)
        row.update(live_snapshots=live, live_zero_snapshots=zero, steady_snapshots=steady,
                   unobserved_snapshots=len(snaps) - live - steady)
        # Keep cached readings and latched peaks. A partial window with only
        # live zeros has neither a current positive sample nor complete coverage.
        if live < len(snaps) and live == zero:
            row["window_active"] = None


class _Loudness482:
    """The same H3 source as passive reads. A preflight or stopped frame never counts."""
    def __init__(self,session,channels):
        from . import host16_loudness as meter
        self.meter=meter
        self.channels=channels
        self.frames=[]
        self.base=meter.observe(session,passive=True,with_channels=channels)
        self.ready=self._available(self.base)
        self.failure=None if self.ready else self.base

    @staticmethod
    def _available(row):
        return (row.get("availability")!="unavailable" and row.get("source")=="cubase_big_meter"
                and bool(row.get("source_token")) and row.get("measurement_enabled") is True)

    @staticmethod
    def takeover(row,playing):
        if row.get("transport_recording") is True:
            return "recording_started"
        # A stop/restart inside a meter poll still means a handoff even if the
        # next transport sample happens to be back on the original timeline.
        if (row.get("availability_reason")=="transport_changed_during_meter_read" or
                row.get("source")=="cubase_big_meter" and
                (row.get("transport_playing") is not playing or row.get("transport_recording") is not False)):
            return "audition_transport_not_observed" if playing else "playback_changed_during_batch"

    def sample(self,session):
        opts={}
        if getattr(self.meter,"PREVIOUS_METER",False):
            opts["previous_meter"]=self.frames[-1] if self.frames else self.base
        return self.meter.observe(session,passive=True,with_channels=self.channels,**opts)

    def accept(self,row):
        previous=self.frames[-1] if self.frames else self.base
        if not self._available(row):
            self.failure=row
        elif (any(row.get(k)!=self.base.get(k) for k in
                  ("project_id","source_token","meter_token","source_attribution","hold_on_stop"))
              or (row.get("main_output") or {}).get("channel_id")!=
                 (self.base.get("main_output") or {}).get("channel_id")
              or any((row.get("native_diagnostics") or {}).get(k)!=
                     (self.base.get("native_diagnostics") or {}).get(k)
                     for k in ("output_count","vu_bus_distinct","main_output_issue"))):
            self.failure={"availability":"unavailable","availability_reason":"loudness_source_changed",
                          "request_id":row.get("request_id")}
        elif (row.get("request_id")==previous.get("request_id") or
              row["observation_start_ms"]<previous["sample_timestamp_ms"]):
            self.failure={"availability":"unavailable","availability_reason":"loudness_frame_not_fresh",
                          "request_id":row.get("request_id")}
        else:
            self.frames.append(row)
            return
        # Drop the series, never join two sources or try a second preparation.
        self.ready=False
        self.frames.clear()

    def publish(self,out,start,seconds,interval):
        from ..facade import compact_meters
        if self.frames:
            data={"master_loudness":self.frames[-1]}
            self.meter.finish(data,self.frames,interval)
            row=data["master_loudness"]
            if data.get("witness"):
                out["witness"]=data["witness"]
                out["moving"]=bool(out.get("moving") or data["witness"]["live_movement_confirmed"])
        else:
            row=self.failure
        answer=compact_meters({"master_loudness":row})
        self.meter.compact(answer,row)
        main=answer["main"]
        main["samples_observed"]=len(self.frames)
        if "meter_startup" in self.base:
            main["meter_startup"]=self.base["meter_startup"]
        if self.frames:
            peak=max((x["momentary_lufs"] for x in self.frames if x["momentary_lufs"] is not None),default=None)
            main["max_momentary_lufs"]=round(peak,2) if peak is not None else None
        unavailable=out.setdefault("meter_unavailable",{})
        if "main" in answer.get("meter_unavailable",{}):
            unavailable["main"]=answer["meter_unavailable"]["main"]
        else:
            unavailable.pop("main",None)
        if not unavailable:
            del out["meter_unavailable"]
        out.update({k:answer[k] for k in ("main","master_loudness_issue","main_output") if k in answer})
        out["master_loudness_audit_only"]=row.get("audit_only",False)
        out["live_lufs_supported"]=row.get("live_lufs_supported",False)
        out["main_explicit_measurement"]=live._main_range_hint(start,seconds)
        if "mix_diagnosis" in out:
            out["mix_diagnosis"]["master"]=dict(evaluated=False,availability=row["availability"],
                reason=("meter_input_not_verified_as_main" if self.frames else row["availability_reason"]),
                hint=row.get("hint") or row.get("source_note") or "Use range_loudness to measure this mix interval.")


def audition(view,scope,*,channel=None,offset=0,limit=32,samples=1,sample_interval_ms=250,
             target_profile=None,compact=False,play_from=None,play_seconds=None,checkpoint=None,offline_fallback=True,_group_range=None):
    from ..facade import audition_summary,compact_meters,_meter_coverage,diagnose_mix_meters,audition_meters_for_diagnosis
    if play_from is None or play_seconds is None:
        raise ValueError("Give play_from and play_seconds together.")
    if scope not in ("channels","both","master_loudness"):
        raise ValueError("Use channels, master_loudness or both for live metering.")
    channels=scope!="master_loudness"
    if type(samples) is not int or not 1<=samples<=3:
        raise ValueError("samples must be 1..3.")
    asked_seconds=float(play_seconds)
    if not 0<asked_seconds<=600:
        raise ValueError("play_seconds must be positive and at most 600 seconds.")
    if type(sample_interval_ms) is not int or not 50<=sample_interval_ms<=1000:
        raise ValueError("Use sample_interval_ms=50..1000.")
    play_seconds=max(.5,asked_seconds)
    n=max(2,min(40,round(play_seconds*1000/max(sample_interval_ms,100))))
    interval=round(play_seconds*1000/(n-1))
    if target_profile is not None:
        from ..adapters.mix_coach import canonical_profile
        profile=canonical_profile(target_profile)
    if checkpoint: checkpoint()
    with view.mailbox.session() as session:
        project=session.project
        if (session.ladder.table().raw.get("project_rungs") or {}).get("meter_playback_anchor_v1") is not True:
            raise BridgeError("No guarded meter stop on this bridge. Use passive meters or offline range_loudness.",
                              outcome="not_submitted")
        turn=co.current()
        if turn and turn.takeover:
            return _stop_problem(turn.takeover,project)
        if turn and turn.project_id and turn.project_id!=project.id:
            return _stop_problem("active_project_changed",project)
        prior=turn.stopped_sample if turn else None
        guard=turn.stopped_guard() if turn else None
        before=observed_transport16(session,project)
        if before["playing"] or before["recording"]:
            return _stop_problem("recording_started" if before["recording"] else "playback_already_running",project)
        at=before["position_seconds"]
        if prior and prior[0]!=project.id:
            return _stop_problem("active_project_changed",project)
        if any(x is not None and at!=x for x in (guard,prior[1] if prior else None)):
            return _stop_problem("playhead_moved_while_stopped",project)
        if not co._loop(before):
            return _stop_problem("audition_transport_not_observed",project)
        target=view._positions_seconds(session,project,[play_from],None)[0]
        # Resolve the channel and prime the page while still stopped, not on a possibly changed project.
        first=(live.meters(session,"channels",channel=channel,offset=offset,limit=limit,checkpoint=checkpoint,
                           _passive=False) if channels else {"channels":[]})
        initial=first
        keys=_ids(initial)
        specific=initial["channels"][0] if channel is not None and len(keys)==1 else {}
        missing=specific.get("role") in ("GroupChannel","FxChannel")
        if channels and not keys:
            if scope=="both":
                # Preserve the previous empty-page shape. No preparation or transport change.
                from .host16_loudness import observe
                first={"project_id":project.id,"read_only":True,"channel_meters":first,
                       "master_loudness":observe(session,passive=False)}
                _meter_coverage(first,channel,offset,limit)
            return {**first,"audition":{"stage":"empty_page","play_sent":False,"stop_sent":False}}
        meter=None
        if scope!="channels":
            meter=_Loudness482(session,channels)
            changed=meter.takeover(meter.base,False)
            if changed:
                return _stop_problem(changed,project)
            if not channels and not meter.ready:
                denied={"status":"partial","project_id":project.id,
                        "audition":{"stage":"master_unavailable","play_sent":False,"stop_sent":False}}
                meter.publish(denied,play_from,play_seconds,interval)
                return denied
        if turn and turn.takeover:
            return _stop_problem(turn.takeover,project)
        try:
            located=set_transport_seconds(session,project,"set_position",seconds=target,checkpoint=checkpoint,stopped_at=at)
        except BridgeError as exc:
            return {**Pass.failure(exc),"project_id":project.id,"automatic_retry_allowed":False,"retryable":False,
                    "audition":{"stage":"locate","play_sent":False,"stop_sent":False}}
        st=session.turn
    p=Pass(located,play_from)
    after=located.get("after") or {}
    if located.get("status") in ("applied","unchanged") and (
            not isinstance(after,dict) or not co._playhead(after) or after["playing"] or after["recording"]
            or after["position_seconds"]!=target or located.get("effect_verified") is not True
            or not co._loop(after) or not co._same_loop(co._loop(before),co._loop(after))):
        p.interrupt("transport_changed_after_stop")
        return p.problem()
    st.meter_start_frame=None
    st.meter_starting=True
    try:
        failure=p.begin(view,checkpoint)
    finally:
        st.meter_starting=False
    if failure:
        return {**failure,"retryable":False,"automatic_retry_allowed":False}
    origin=_anchor(st.meter_start_frame or {},project)
    if (not p.owned or not origin or not co._same_loop(origin[2:],co._loop(after))
            or not _pass_fits((origin[0],after["position_seconds"],*origin[2:]),origin[0],origin[1])):
        p.interrupt("audition_transport_not_observed")
        return p.problem()
    # Keep the original anchor for the final native compare. A late sample
    # can invalidate the pass, never acquire ownership of a new timeline.
    snaps=[]
    last=origin
    # Play has already reached the host. Receipt is an upper bound on
    # that instant; dispatch time can precede playback by many seconds.
    latest_start=time.monotonic()
    first_tick=None
    slot=0
    problem=None
    try:
        for i in range(n):
            if checkpoint: checkpoint()
            with view.mailbox.session() as session:
                if not p.same_project(session.project):
                    break
                ch=(live.meters(session,"channels",channel=channel,offset=offset,limit=limit,checkpoint=checkpoint)
                    if channels else {"channels":[]})
                master=meter.sample(session) if meter and meter.ready else None
                sent=time.monotonic()
                frame=session.call("inspect_transport_playback:play:"+project.wire,defer=False)
                received=time.monotonic()
                sample=_anchor(frame,project)
                if not sample:
                    observed=frame.get("after") if isinstance(frame,dict) else None
                    if isinstance(observed,dict) and (not observed.get("playing") or observed.get("recording")):
                        p.observe(frame,project,sent)
                    p.interrupt("audition_transport_not_observed")
                    break
                if frame.get("settled") is not True:
                    p.interrupt("audition_transport_not_observed")
                    break
                if (sample[0]<last[0] or not co._same_loop(origin[2:],sample[2:])
                        or not _pass_fits(origin,sample[0],sample[1]) or not _pass_fits(last,sample[0],sample[1])):
                    p.interrupt("playback_changed_during_batch")
                    break
                p.observe({**frame,"after":{**frame["after"],**frame["playback_anchor"]}},project,sent)
                if p.interrupted:
                    break
                if master is not None:
                    changed=meter.takeover(master,True)
                    if changed:
                        p.interrupt(changed)
                        break
                    meter.accept(master)
                last=sample
                if _ids(ch)!=keys:
                    problem="meter channels changed between samples"
                    break
                if missing:
                    missing=not ch.get("primed") and _no_group_meter(ch["channels"][0],specific)
                small=compact_meters(ch)
                live._compact_levels264(small,ch)
                # 15 aggregates by display name. Key by channel ID first, so namesakes stay distinct.
                for row,raw in zip(small["channels"],ch["channels"]):
                    row["channel"]=raw["channel_id"]
                snaps.append(small)
            if first_tick is None:
                first_tick=sample[0]
            # Tighten, never extend, our client-clock bound with verified
            # native deltas. A delayed Play ACK may have spent the whole
            # budget. Skip missed slots rather than collecting a burst.
            age=(sample[0]-origin[0])/1000.
            latest_start=min(latest_start,received-age)
            now=time.monotonic()
            elapsed=max(age,now-latest_start)
            if slot>=n-1 or elapsed>=play_seconds or (not channels and not meter.ready):
                break
            slot=max(slot+1,int(elapsed*(n-1)/play_seconds)+1)
            due=min(play_seconds,slot*play_seconds/(n-1))
            time.sleep(max(0.,due-elapsed))
    except (BridgeError,ValueError) as exc:
        p.interrupt("audition_transport_not_observed")
        problem=str(exc)
    finally:
        p.meter_anchor=origin
        p.end(view)
    if turn and turn.watch and p.stopped() and not turn.takeover and p.stop.get("request_id"):
        # Like scoped_playback's normal Stop, keep the exact stopped cursor
        # for the next guarded transport command in the same batch.
        turn.stopped_sample=(project.id,p.stop["position_seconds"],int(p.stop["request_id"]))
    out=audition_summary(snaps) if snaps else {}
    _level_counts264(out,snaps)
    out["project_id"]=project.id
    if problem:
        out["meter_error"]=problem
    if p.interrupted or not p.stopped() or problem:
        return {**out,**p.problem("meter_channel_changed" if problem and p.stopped() else "stop_not_confirmed")}
    # Playback has stopped. Use one optional label read for the whole page,
    # never a directory walk per sample or a join on potentially duplicate names.
    rows = out.get("channels", [])
    names = {c["channel_id"]:c["name"] for c in ch["channels"] if c.get("name")}
    if channel is None and any(row.get("channel") not in names for row in rows):
        from . import host16_reads as R
        try:
            with view.mailbox.session() as lookup:
                if lookup.project.id == project.id and R._directory_controls310(lookup.only):
                    _, page = R._mixer_frame(lookup.real, lookup.project, lookup.only, "inspect_mixer_controls_state")
                    names.update({c["id"]: c["name"] for c in page["channels"] if c.get("name")})
        except (BridgeError, ValueError, OSError):
            pass  # A stopped meter pass remains useful without display labels.
    for row in rows:
        key = row["channel"]
        row.update(channel_id=key, name=names.get(key))
        if channel is not None and names.get(key):
            row["channel"]=names[key]
    if target_profile is not None:
        # Only channels are resolved here. No Main-bus diagnosis from meter history.
        out["mix_diagnosis"]=diagnose_mix_meters(target_profile=profile,**audition_meters_for_diagnosis(out))
        out["target_profile_used"]=profile
    if meter:
        meter.publish(out,play_from,play_seconds,interval)
        if not channels and not meter.ready:
            out["status"]="partial"
    _meter_coverage(out,channel,offset,limit)
    aud={"from":play_from,"seconds":play_seconds,"snapshots_taken":len(snaps),"interval_ms":interval,**p.detail()}
    # Host observations bracket meter polls, not audio samples or Stop.
    aud.update(first_transport_sample_seconds=(first_tick-origin[0])/1000.,
               last_transport_sample_seconds=(last[0]-origin[0])/1000.,
               transport_sample_span_seconds=(last[0]-first_tick)/1000.)
    if samples!=1:
        aud["note"]="samples applies to passive reads. A live pass samples at the reported interval."
    if asked_seconds!=play_seconds:
        aud["seconds_requested"]=asked_seconds
    if missing and snaps:
        out["offline_fallback"]=bool(offline_fallback)
        stopped=co._playhead(p.stop)
        if offline_fallback and stopped and stopped[1] and _group_range is not None:
            _group_range.extend((project.id,specific["channel_id"],specific["role"],target,
                                 play_seconds,stopped[0],origin[2:]))
    return {**out,"transport_after":"stopped","audition":aud}
