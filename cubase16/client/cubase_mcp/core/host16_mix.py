"""Temporary listening mixes and Cubase's two global switches on Cubase 16: 15's own code (facade.mixer_edit and
core/mixer_temporary.py) on a 16 view. The bridge gives the frame and reply members that code compares (status mixer_write.mix_frames_v1);
the global commands go out as the dispatched command 15 sends (lane timecmd). Only what 16 forces is written here."""
from __future__ import annotations

from types import SimpleNamespace as NS

from . import batch_scope, host16_reads as R, host16_timecmd as T, mixer_temporary as tm
from .host16_mixer import _add_gap, _name_gaps, _report_gap204
from .mailbox import BridgeError


def _frames(only) -> bool:
    state = (only.status.get("read_chain") or {}).get("mixer_write")
    return isinstance(state, dict) and state.get("mix_frames_v1") is True


def _view(prefix=None):
    from .. import facade16 as X

    class MixView(X._MixerView):
        _view_of_16 = True      # 15's own code runs here: facade16.routed16 does not decide the host again

        def _automation_read_conflicts(self, session, project, wanted):
            """As 15: a lane that cannot be read is left to the write's own read-back."""
            out, mixer = [], X.session_mixer(session)
            for channel, label, key in wanted:
                try:
                    hit = mixer.curve(channel, key, label)
                except BridgeError as exc:
                    _add_gap(mixer, label, channel, key, R.gap_reason(exc), getattr(exc, "request_id", None))
                    continue
                if hit is not None:
                    out.append({**hit, "channel_id": channel})
            self._gaps = mixer
            return out

        def _writes_with_write_on(self, session):
            from .host16_mixer import _write_gesture
            return _write_gesture(session)

        def _write_on_answer(self, session, channels, edits):
            from .host16_mixer import write_on_answer
            from .mixer_write import _matches
            # edit_mixer sends nothing for an equal value (_prepare), a level included
            return write_on_answer(session, channels, [(e.channel_id, e.field) for e in edits if not _matches(e.expected, e.value, e.field)])

        def _write_on_restore(self, session, channels, claims):
            from .host16_mixer import write_on_answer
            # One private view per call. Never infer W from the ticket, nor from another operation.
            self._restore_channels262 = tuple(channels)
            return write_on_answer(session, self._restore_channels262, [(c.channel_id, c.field) for c in claims])

        def _mixer_edit_static(self, edits, *, checkpoint, temporary=False):
            if temporary:
                self._gaps = NS(_priority_gaps204=[])
                try:
                    out = super()._mixer_edit_static(edits, checkpoint=checkpoint, temporary=True)
                except BridgeError as exc:
                    raise _name_gaps(self._gaps, exc)
                _report_gap204(self._gaps, out)
                return out
            result = X.mixer_edit(self.studio, self.mailbox._only, edits, checkpoint=checkpoint)
            if prefix is not None:
                prefix.append(result)
            return result
    return MixView


def edit(studio, only, edits, *, action, temporary, restore_token, preview, checkpoint):
    from .. import facade16 as X
    if action is None and not _frames(only):
        raise X._refusal(studio, only, "mixer_edit(temporary / restore_token)", "this bridge does not give the complete switch frame "
                         "a temporary mix is checked against",
                         extra="Each change's before value is in the result: send it back with mixer_edit to restore it.")
    if action is not None and restore_token is None and not temporary and not preview and not T._served(only, "cubase_command"):
        raise X._refusal(studio, only, f"mixer_edit(action={action!r})", "this bridge does not send menu commands",
                         extra="Name the channels instead: mixer_edit(edits=[{'channel': ..., 'mute': false}, ...]).")
    vars(studio).setdefault("_mix_tickets", {})        # the view is a copy of the studio: both must hold the same tickets

    def call(view):
        view.mailbox = T._Mail(view.mailbox)           # lets the dispatched command pass
        out = view.mixer_edit(edits, action=action, temporary=temporary, restore_token=restore_token, preview=preview,
                              checkpoint=checkpoint)
        if restore_token is not None and not preview and isinstance(out, dict) and out.get("changed"):
            # The pre-restore census is evidence only for this call. Limit the notice
            # to restored controls and their independently verified native links.
            from .host16_mixer import _report_write_on
            affected = {item["channel_id"] for row in out["changed"] for item in (row, *row.get("linked_changes", ()))}
            _report_write_on(NS(channels=getattr(view, "_restore_channels262", ())), out, affected)
            if out.get("write_channel_ids"):
                out["automation_write_evidence"] = "pre_restore_mixer_frame"
        return out
    if action is None:
        return X._run(studio, only, "mixer_edit", call, _view())
    # The static step and the timer live in separate Turns. A refusal or lost
    # response in the second one cannot speak for the edits in the first.
    from .mailbox import ModalDialogUp
    from .prewrite_refusals import PreWriteRefusal
    prefix = []
    try:
        result = X._run(studio, only, "mixer_edit", call, _view(prefix))
    except (BridgeError, ModalDialogUp, PreWriteRefusal) as exc:
        if not prefix:
            raise
        from . import host16_contract as C
        refused = (getattr(exc, "outcome", None) == "not_submitted"
                   or isinstance(exc, PreWriteRefusal) and not C.executed(exc.reply or {}))
        result = dict(action=action, effect_verified=False, error=str(exc))
        if exc.request_id is not None:
            result["request_id"] = str(exc.request_id)
        if isinstance(exc, ModalDialogUp):
            result.update(busy=True, reason="modal_dialog_open")
        if getattr(exc, "pending_batch", None):
            result["pending_batch"] = exc.pending_batch
        if refused:
            result.update(status="refused", outcome="not_submitted", dispatch_attempted=False)
        else:
            result.update(status="incomplete", outcome="unknown", result_unknown=True)
    if result.get("uncertain_operation") == "dispatch_command" or (prefix and result.get("result_unknown") and "channel_edits" not in result):
        tm.invalidate(studio, action)
    if prefix and "channel_edits" not in result:
        return after_global(prefix[0], result)
    return result


def look(studio, session, only, project=None):
    """Show the open temporary mixes the mixer as it is now."""
    batch_scope.forget("inspect_mixer_channel_state")
    project = project or R.observe_project(session, only)
    try:
        frame, state = R._mixer_frame(session, project, only)
    except BridgeError:
        frame = state = None                           # 15: without a complete frame no claim can be kept
    tm.observe(studio, project, state, frame)


def after_global(edits, result):
    from .aci_errors import receipt
    out = dict(status="incomplete", channel_edits=edits, global_command=result, retryable=False,
               error=f"Channel edits: {edits.get('status')}. Global command only: "
                     f"{result.get('error') or result.get('status')}.")
    if "collaboration" in edits:
        out["collaboration"] = edits["collaboration"]
    for source in (edits, result):
        for key in ("busy", "pending_batch", "interrupted", "modal_dialog_open"):
            if source.get(key):
                out[key] = source[key]
        if source.get("reason") == "modal_dialog_open":
            out.update(reason="modal_dialog_open", busy=True)
    risk = receipt(edits)
    out.update(risk.flags())
    if result.get("result_unknown") or risk.unknown:
        out.update(result_unknown=True, outcome="unknown", do_not_replay=True, automatic_retry_allowed=False)
    elif risk.hold or risk.partial or edits.get("changed") or edits.get("status") == "applied":
        out["do_not_replay"] = True
    return out


def skipped(edits, action, command, reason):
    return after_global(edits, dict(action=action, command=command, status="not_run",
                        outcome="not_submitted", submitted=False, queued=False,
                        dispatch_attempted=False, effect_verified=False, reason=reason,
                        error=f"{command} was not sent ({reason})."))


def before_global(edits, action, command):
    from .aci_errors import receipt
    if (receipt(edits).hold or edits.get("interrupted") or edits.get("modal_dialog_open")
            or edits.get("reason") == "modal_dialog_open"):
        return skipped(edits, action, command, "previous_mix_step_unresolved")
    return None


def watched(studio, session, call):
    result = _watched(studio, session, call)
    # The static edit runs on its own 16 Turn. Preserve the already bound project
    # through the second, global step, without asking Cubase for another sample.
    project = getattr(getattr(session, "turn", None), "project_id", None)
    if project and isinstance(result, dict):
        result.setdefault("project_id", project)
    return result


def _watched(studio, session, call):
    """An ordinary edit while temporary mixes are open: 15 looks at the mixer before and after it. Without one: no extra read."""
    if not tm.pending(studio):
        return call(None)
    # Reuse the exact pre-edit sample which resolves the targets. D156's
    # _mixer_edit_static also observes that frame and reads again after writing.
    from .host16_mixer import Mixer
    batch_scope.forget("inspect_mixer_channel_state")
    mixer = Mixer(session)
    tm.observe(studio, session.project, mixer.state, mixer.frame)
    try:
        return call(mixer)
    finally:
        look(studio, session.real, session.only, session.project)
