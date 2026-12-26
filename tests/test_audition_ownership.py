"""Exercise the metering transport contract without a DAW or an audio driver."""
from contextlib import contextmanager, nullcontext
from types import SimpleNamespace
from unittest import TestCase
from unittest.mock import patch

from cubase_mcp import facade as api
from cubase_mcp.core import meter_audition as meter
from cubase_mcp.core.mailbox import BridgeError


class MeterTransport(TestCase):
    def setUp(self):
        self.project = SimpleNamespace(id="one", pid=33, thread=18, root="abc", build_id="first",
                                       wire="root=abc", supports=lambda name: True)
        self.studio = SimpleNamespace(mailbox=SimpleNamespace(session=nullcontext))
        self.playback = self.enterContext(patch.object(meter, "scoped_playback"))
        self.active = self.enterContext(patch.object(meter, "active_project", return_value=self.project))
        self.playback.side_effect = [
            (dict(status="applied", playing=True, recording=False, request_id="11", position_seconds=1.), None),
            (dict(status="applied", playing=False, recording=False, request_id="12", position_seconds=1.), None),
        ]

    def locate(self, **after):
        row = dict(playing=False, recording=False, position_seconds=1., cycle_enabled=False,
                   left_seconds=0., right_seconds=2.)
        row.update(after)
        return meter.Pass(dict(status="applied", request_id="10", project_id="one", after=row), "1.0s")

    def start(self, **after):
        subject = self.locate(**after)
        self.assertIsNone(subject.begin(self.studio, None))
        return subject

    def frame(self, **after):
        row = dict(playing=True, recording=False, position_seconds=1.01, cycle_enabled=False,
                   left_seconds=0., right_seconds=2.)
        row.update(after)
        return dict(id=15, pid=33, thread=18, active_root="abc", ok=True, read_only=True,
                    verified=True, readback_observed=True, submitted=False, after=row)

    def test_dispatch_is_conditional_and_exactly_once(self):
        s = self.start()
        s.observe(self.frame(), self.project, s.first_at)
        s.end(self.studio)
        self.assertTrue(s.stopped())
        play, stop = self.playback.call_args_list
        self.assertEqual("play", play.args[2])
        self.assertEqual(1., play.kwargs["resume_at"])
        self.assertEqual("stop", stop.args[2])
        self.assertTrue(stop.kwargs["pause_for_move"])
        state = s.detail()
        self.assertEqual(["10","11","12"], [state[k+"_request_id"] for k in ("locate","play","stop")])
        for key in ("started_here", "stopped_here", "stopped"):
            self.assertIs(True, state[key])

    def test_only_the_last_good_transport_sample_reaches_stop(self):
        s = self.start()
        for tick in (781, 842):
            s.observe(dict(self.frame(), transport_tick_ms=tick), self.project, s.first_at)
        s.end(self.studio)
        self.assertEqual((842, 1.01, False, 0., 2.), self.playback.call_args.kwargs["meter_anchor"])

    def test_dropped_last_tick_never_means_unconditional_stop(self):
        s = self.start()
        s.observe(dict(self.frame(), transport_tick_ms=80), self.project, s.first_at)
        s.observe(self.frame(), self.project, s.first_at)
        s.end(self.studio)
        self.assertEqual(self.playback.call_count, 1)
        self.assertEqual(s.problem()["reason"], "audition_transport_not_observed")

    def test_unconfirmed_resume_does_not_send_a_second_play(self):
        for r in (dict(result_unknown=True), dict(status="failed"), dict(status="applied", playing=True)):
            s = self.locate()
            s.located["playback_resume"] = r
            failure = s.begin(self.studio, None)
            self.assertFalse(failure["automatic_retry_allowed"])
            self.assertFalse(failure["audition"]["play_sent"])
            s.end(self.studio)
        self.playback.assert_not_called()

    def test_playing_before_audition_has_no_matching_stop(self):
        s = self.start(playing=True)
        s.observe(self.frame(), self.project, s.first_at)
        s.end(self.studio)
        self.playback.assert_not_called()
        self.assertFalse(s.detail()["started_here"])
        self.assertFalse(s.detail()["stopped"])

    def test_manual_stop_consumes_no_second_stop(self):
        s = self.start()
        s.observe(self.frame(playing=False), self.project, s.first_at)
        s.end(self.studio)
        self.assertEqual(1, self.playback.call_count)
        r = s.problem()
        self.assertEqual("playback_stopped", r["reason"])
        self.assertTrue(r["audition"]["stopped"])
        self.assertFalse(r["audition"]["stopped_here"])
        self.assertIsNone(r["audition"]["stop_request_id"])
        self.assertIs(False, r["retryable"])

    def test_recording_is_never_a_meter_stop_target(self):
        s = self.start()
        s.observe(self.frame(recording=True), self.project, s.first_at)
        s.end(self.studio)
        self.assertEqual("recording", s.problem()["transport_after"])
        self.assertEqual(1, self.playback.call_count)

    def test_unknown_play_is_not_replayed_or_stopped(self):
        self.playback.side_effect = BridgeError("lost", outcome="unknown", request_id=11)
        s = self.locate()
        failure = s.begin(self.studio, None)
        s.end(self.studio)
        self.assertIs(failure["result_unknown"], True)
        self.assertIs(failure["automatic_retry_allowed"], False)
        self.assertEqual("11", failure["audition"]["play_request_id"])
        self.playback.assert_called_once()

    def test_unknown_stop_is_not_reported_as_stopped(self):
        s = self.start()
        self.playback.side_effect = BridgeError("lost", outcome="unknown", request_id=13)
        s.observe(self.frame(), self.project, s.first_at)
        s.end(self.studio)
        failure = s.problem("stop_not_confirmed")
        self.assertIsNone(failure["audition"]["stopped"])
        self.assertFalse(failure["audition"]["stopped_here"])
        self.assertTrue(failure["result_unknown"])
        self.assertEqual("13", failure["audition"]["stop_request_id"])
        self.assertEqual(2, self.playback.call_count)

    def test_missing_observation_never_substitutes_previous_sample(self):
        s = self.start()
        s.observe(self.frame(), self.project, s.first_at)
        s.observe(dict(error="no observation"), self.project, s.first_at)
        s.end(self.studio)
        self.assertEqual(1, self.playback.call_count)
        self.assertIsNone(s.detail()["stopped"])
        self.assertIn("may still be running", s.problem()["error"])

    def test_changed_project_even_at_the_final_dispatch(self):
        s = self.start()
        self.active.return_value = SimpleNamespace(id="two")
        s.end(self.studio)
        self.assertEqual("project_changed_during_audition", s.interrupted)
        self.playback.assert_called_once()

    def test_user_seek_within_the_same_pass(self):
        s = self.start()
        s.observe(self.frame(position_seconds=18.), self.project, s.first_at)
        s.end(self.studio)
        self.assertEqual("playhead_jumped_forward_during_playback", s.interrupted)
        self.playback.assert_called_once()

    def test_a_natural_wrap_does_not_forfeit_the_pass(self):
        s = self.start(position_seconds=1.99, cycle_enabled=True)
        s.observe(self.frame(position_seconds=.02, cycle_enabled=True), self.project, s.first_at)
        s.end(self.studio)
        self.assertIsNone(s.interrupted)
        self.assertTrue(s.stopped())

    def test_no_mailbox_lock_between_samples_or_extra_project_reads(self):
        busy = False
        gaps = []
        @contextmanager
        def session():
            nonlocal busy
            self.assertFalse(busy)
            try:
                busy = True
                yield object()
            finally:
                busy = False

        s = self.start()
        self.studio.mailbox.session = session
        def read(*args, **kwargs):
            self.assertTrue(busy)
            self.assertIs(s, kwargs["audition"])
            return None, None, None, None
        def gap(seconds):
            self.assertFalse(busy)
            gaps.append(seconds)
        with (patch.object(api, "active_project", return_value=self.project) as active,
              patch.object(api, "read_meter_sample", side_effect=read) as read_sample,
              patch.object(api.time, "sleep", side_effect=gap)):
            api.CubaseStudio._audition_snapshots(self.studio, "master_loudness", None, 0, 2,
                                                3, 500, s.first_at+1., None, s)
            active.assert_called_once()
            self.assertEqual(3, read_sample.call_count)
            self.assertEqual(2, len(gaps))
