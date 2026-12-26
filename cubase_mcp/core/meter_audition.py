"""Keep a metering pass associated with its own transport, never a later recording.

This object lives only for a single live audition. Its observations travel with the
existing meter samples. It doesn't start a timer, read input devices or install a tap.
"""
from __future__ import annotations

import time

from . import cooperation as co
from .host import active_project
from .mailbox import BridgeError
from ..adapters.transport_ops import _qualify_transport_snapshot, scoped_playback


class Pass:
    def __init__(self, located, requested):
        self.located = located
        self.project_id = located.get("project_id")
        self.requested = requested
        self.start = {}
        self.stop = {}
        self.interrupted = None
        self.owned = False
        self.last = None
        self.last_seen = None
        self.samples = 0
        self.meter_anchor = None
        self.first_at = self.previous_at = time.monotonic()

    def interrupt(self, reason):
        self.interrupted = self.interrupted or reason
        if turn := co.current():
            turn.takeover = turn.takeover or reason
            turn.refresh = True

    def same_project(self, project):
        if project.id != self.project_id:
            self.interrupt("project_changed_during_audition")
        if (turn := co.current()) and turn.takeover:
            self.interrupt(turn.takeover)
        return not self.interrupted

    def begin(self, studio, checkpoint):
        move = self.located
        if move.get("status") not in ("applied", "unchanged"):
            return {**move, "audition": {"stage": "locate", "play_sent": False, "stop_sent": False}}
        row = move.get("after") or {}
        resumed = move.get("playback_resume") or {}
        # A fallback seek can succeed while the operator's Resume is still uncertain.
        # Its "after" describes the seek, not the final playback state.
        if (move.get("result_unknown") or move.get("handed_back") or resumed.get("result_unknown")
                or (("playback_resume" in move or "playback_pause" in move
                     or "stopped_to_move_and_resumed_playback" in move)
                    and (move.get("stopped_to_move_and_resumed_playback") is False
                         or resumed.get("status") != "applied" or resumed.get("playing") is not True
                         or resumed.get("recording") is not False))):
            self.interrupt(move.get("handed_back") or "locate_playback_not_confirmed")
            unknown = bool(move.get("result_unknown") or resumed.get("result_unknown"))
            return {**move, "status": "incomplete" if unknown else "partial",
                    "reason": self.interrupted, "result_unknown": unknown, "retryable": False,
                    "automatic_retry_allowed": False,
                    "audition": {"stage": "locate", "play_sent": False, "stop_sent": False,
                                 "resume_request_id": resumed.get("request_id")}}
        if resumed.get("playing") is True:
            row = {**row, **resumed}
        spot = co._playhead(row)
        if not spot or row.get("recording"):
            self.interrupt("recording_or_missing_transport_after_locate")
            return self.problem()
        self.last = row
        self.first_at = self.previous_at = time.monotonic()
        if row.get("playing") is True:
            # The requested seek happened during someone else's playback.
            self.start = {"playing": True, "recording": False, "status": "unchanged"}
            return None
        try:
            with studio.mailbox.session() as session:
                project = active_project(session)
                if not self.same_project(project):
                    return self.problem()
                if not project.supports("set_transport_playback"):
                    return self.problem("native_guard_unsupported")
                self.start, _ = scoped_playback(session, project, "play", checkpoint, resume_at=spot[0])
        except BridgeError as exc:
            self.start = self.failure(exc)
        if (self.start.get("status") != "applied" or self.start.get("playing") is not True
                or self.start.get("recording") is not False or not self.start.get("request_id")):
            return self.problem("play_not_confirmed")
        self.owned = True
        return None

    @staticmethod
    def failure(exc):
        out = {"status": "incomplete", "error": str(exc),
               "result_unknown": getattr(exc, "outcome", None) != "not_submitted"}
        if getattr(exc, "request_id", None):
            out["request_id"] = str(exc.request_id)
        return out

    def observe(self, frame, project, sent_at):
        """Use only project-scoped samples. A normal wrap and a late read both count."""
        if not self.same_project(project):
            return
        try:
            row, _ = _qualify_transport_snapshot(frame, project)
        except (BridgeError, TypeError, AttributeError, OverflowError):
            self.interrupt("audition_transport_not_observed")
            return
        self.samples += 1
        old = self.last
        self.last = row
        now = time.monotonic()
        if row["recording"] or not row["playing"]:
            self.interrupt("recording_started" if row["recording"] else "playback_stopped")
            return
        previous, current = co._loop(old), co._loop(row)
        pos, prev = row["position_seconds"], old["position_seconds"]
        hi = max(0., now - self.previous_at)
        lo = max(0., sent_at - self.last_seen) if self.last_seen is not None else 0.
        if previous and current and not co._same_loop(previous, current):
            self.interrupt("cycle_or_locators_changed")
        elif co.PLAYING_JUMP and pos - prev > hi * (1.0 + co.PLAY_DRIFT) + co.PLAY_LEAD_SECONDS:
            self.interrupt("playhead_jumped_forward_during_playback")
        elif (co.PLAYING_JUMP and co.PLAYING_BACK_JUMP and previous and current
              and co.manual_back_jump(prev, pos, lo, hi, current)):
            self.interrupt(co.BACK)
        tick = frame.get("transport_tick_ms")
        if tick is not None or self.meter_anchor is not None:
            if type(tick) is not int or tick <= 0 or not current:
                self.interrupt("audition_transport_not_observed")
            else:
                self.meter_anchor = (tick, pos, *current)
        self.previous_at, self.last_seen = sent_at, now

    def end(self, studio):
        if not self.owned or self.interrupted:
            return
        try:
            with studio.mailbox.session() as session:
                project = active_project(session)
                if not self.same_project(project):
                    return
                # Checks the active project and "still playing, not recording" again
                # on Cubase's thread at dispatch. Never fall back to a bare Stop.
                self.stop, _ = scoped_playback(session, project, "stop", pause_for_move=True,
                                               meter_anchor=self.meter_anchor)
        except BridgeError as exc:
            self.stop = self.failure(exc)
            if exc.outcome == "not_submitted":
                self.interrupt("transport_changed_before_meter_stop")

    def stopped(self):
        return (self.stop.get("status") == "applied" and self.stop.get("playing") is False
                and self.stop.get("recording") is False)

    def detail(self):
        seen = self.last if self.samples and not self.stop else self.stop
        if self.interrupted and self.interrupted not in ("playback_stopped", "recording_started"):
            seen = None  # A stale observation cannot tell us how the pass finished.
        final = co._playhead(seen or {})
        stopped = final[1] if final is not None else None
        return dict(locate_request_id=self.located.get("request_id"), play_request_id=self.start.get("request_id"),
                    stop_request_id=self.stop.get("request_id"), started_here=self.owned, stopped=stopped,
                    stopped_here=self.stopped(), transport_samples=self.samples,
                    elapsed_seconds=round(time.monotonic()-self.first_at, 4))

    def problem(self, default=None):
        reason = self.interrupted or default
        row = self.stop or self.start
        out = {"status": "incomplete" if not self.interrupted else "partial", "reason": reason,
               "error": row.get("error") or f"Live metering interrupted ({reason}). Check transport_read.",
               "audition": {**self.detail(), "from": self.requested}, "project_id": self.project_id,
               "automatic_retry_allowed": False, "retryable": False}
        if self.interrupted in ("playback_stopped", "recording_started"):
            out["transport_after"] = "stopped" if self.interrupted == "playback_stopped" else "recording"
            out["error"] = f"Live metering interrupted ({reason}). No Stop was sent by this pass."
        elif (self.interrupted and not self.stop.get("result_unknown")
              and (self.owned or (self.start.get("status") == "unchanged" and self.start.get("playing") is True
                                  and not self.start.get("request_id") and not self.stop))):
            out["transport_after"] = "not_owned"
            out["error"] = (f"Live metering interrupted ({reason}). No Stop was sent. "
                            "Playback may still be running. Check transport_read.")
        if row.get("result_unknown"):
            out["result_unknown"] = True
        if row.get("request_id"):
            out["request_id"] = row["request_id"]
        return out
