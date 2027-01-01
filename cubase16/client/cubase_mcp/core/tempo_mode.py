"""Set a target tempo mode through Cubase's transport command, once per actual transition."""
def set_mode(lane, project, mode, checkpoint):
    from ..adapters.ui_ops import command_wire
    from .host16_p7_time import _reply, TEMPO
    from .host16_timecmd import _timer_features
    from .mailbox import BridgeError
    if mode not in ("fixed", "track"):
        raise ValueError("Choose mode='fixed' or mode='track'.")
    def observe(check):
        frame = _reply(lane.session, TEMPO, check)
        flag = frame.get("fast_path_mode")
        if type(flag) is not bool:
            raise BridgeError("The current tempo mode is unavailable.")
        out = {"mode": "fixed" if flag else "track"}
        if flag:
            out["bpm"] = frame.get("fast_path_bpm")
        return out

    before = observe(checkpoint)
    result = dict(action="set_mode", project_id=project.id, requested_mode=mode, before=before)
    if before["mode"] == mode:
        return dict(result, status="no_change", mode=mode, after=before, dispatch_attempted=False)
    if _timer_features(lane.session.only.status).get("command_dispatch_project_v1") is not True:
        raise BridgeError("This bridge does not support project-scoped transport commands.", outcome="not_submitted")
    wire = command_wire("Transport", "Tempo Track Rehearsal Mode On/Off")
    if _timer_features(lane.session.only.status).get("tempo_mode_goal_v1") is True:
        lane.tempo_mode_goal = mode
    answer = lane.call("dispatch_command:" + wire, writes=True, checkpoint=checkpoint)
    receipt = answer.get("timer_receipt") or {}
    result.update(request_id=receipt.get("request_id") or answer.get("id"), automatic_retry_allowed=False)
    already = (receipt.get("status") == "refused" and receipt.get("dispatch_attempted") is False
               and receipt.get("error") == "tempo_mode_already_set")
    if not already and (receipt.get("status") == "refused" or (answer.get("ok") is False and answer.get("dispatch_attempted") is False)):
        return dict(result, status="refused", outcome="not_submitted", dispatch_attempted=False,
                    error=receipt.get("error") or answer.get("error") or "Tempo mode command unavailable.")
    if (not already and receipt.get("dispatch_attempted") is not True) or receipt.get("result_unknown"):
        return dict(result, status="incomplete", outcome="unknown", do_not_replay=True,
                    error=receipt.get("error") or "Tempo command receipt is pending. Read the mode before any further change.",
                    result_unknown=True)
    result["dispatch_attempted"] = not already
    try:
        after = observe(None)
    except (BridgeError, ValueError, OSError):
        return dict(result, status="incomplete", outcome="unknown", result_unknown=True, do_not_replay=True,
                    error="Cannot confirm tempo mode in the original project. Check transport_read before continuing.")
    result.update(mode=after["mode"], after=after)
    if after["mode"] != mode:
        return dict(result, status="incomplete", outcome="requested_mode_not_observed", do_not_replay=True,
                    error="The requested tempo mode was not observed.")
    return dict(result, status="no_change" if already else "applied", outcome="mode_observed")
