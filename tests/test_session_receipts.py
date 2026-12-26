"""Receipts must distinguish a clear observation from unavailable or pending state."""
import errno
import wave
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest import TestCase, skipUnless
from unittest.mock import Mock, patch
from importlib.util import find_spec

from cubase_mcp import facade as api
from cubase_mcp.adapters import mixdown_channels as mixdown
from cubase_mcp.adapters.wav_verify_ops import inspect_wav_file
from cubase_mcp.core import mailbox
from cubase_mcp.core.batch import midi_receipt
from cubase_mcp.core.host import Project


class Readiness(TestCase):
    def busy(self, blocking, timeout, errors=100):
        lock = Mock()
        lock.fileno.return_value = 11
        call = Mock(side_effect=[OSError(errno.EACCES, "busy") for _ in range(errors)] + [None])
        clock = [0.]
        with patch.object(mailbox.msvcrt, "locking", call), \
                patch.object(mailbox, "monotonic", lambda: clock[0]), \
                patch.object(mailbox, "sleep", lambda delay: clock.__setitem__(0, clock[0]+delay)):
            try:
                mailbox._acquire_client_slot(lock, blocking=blocking, timeout=timeout)
            except mailbox.BridgeError as exc:
                self.assertEqual("not_submitted", exc.outcome)
                self.assertIsNone(exc.request_id)
                return clock[0], False
        return clock[0], True

    def test_same_session_is_never_published_twice(self):
        self.assertEqual(self.busy(True, 2, errors=1), (.004, True))
        self.assertEqual(self.busy(True, 20), (.350, False))
        self.assertEqual(self.busy(True, .05), (.05, False))
        self.assertEqual(self.busy(False, 5), (0., False))
        self.assertEqual(self.busy(True, 0), (0., False))

    def test_permanent_io_failure_does_not_wait(self):
        with patch.object(mailbox.msvcrt, "locking", side_effect=OSError(errno.EBADF, "bad")), \
                patch.object(mailbox, "sleep") as wait:
            with self.assertRaises(mailbox.BridgeError):
                mailbox._acquire_client_slot(Mock(), blocking=True, timeout=1)
            wait.assert_not_called()

    def test_overview_respects_native_modified_predicate_without_an_extra_read(self):
        project = Project(101, 102, "abc", capabilities=frozenset({"inspect_project_modified", "read_batch"}))
        for root, flag, expected in (("abc", False, False), ("abc", True, True),
                                     ("def", True, None), ("abc", 1, None)):
            session = Mock()
            hist = dict(ok=True, undo_entry="b1", redo_entry="c")
            state = dict(ok=True, read_only=True, project_root=root, modified=flag,
                         modified_source="cubase_close_predicate")
            session.call.return_value = dict(read_batch=True, items=[hist, state])
            entry, result = api.CubaseStudio._overview_close(session, project, True)
            self.assertIs(entry, hist)
            self.assertIs(expected, result["modified"])
            session.call.assert_called_once()


class CompactResults(TestCase):
    def test_expression_aliases_only_elide_redundant_values(self):
        events = [
            dict(id="a", kind="pitch_bend", value=8192, signed_value=0, normalized=.5),
            dict(id="b", kind="pitch_bend", value=16383, signed_value=8191, normalized=1.),
            dict(id="c", kind="pitch_bend", value=0, signed_value=-8192, normalized=0.),
            dict(id="d", kind="poly_pressure", pressure=64, normalized=.5),
            dict(id="e", kind="channel_pressure", pressure=127, normalized=1.),
            dict(id="f", kind="channel_pressure", pressure=64, normalized=.501),
            dict(id="g", kind="pitch_bend", value=8192, signed_value=1),
            dict(id="h", kind="pitch_bend", value=8192, normalized=.5, tick_delta=.035),
            dict(id="i", kind="pitch_bend", value=8192, normalized=.5, future_hint="extra"),
        ]
        result = dict(status="applied", added=events, request_id="39")
        for mode in ("summary", "ids"):
            out = midi_receipt(result, mode)
            self.assertNotIn("added", out)
            self.assertEqual("39", out["request_id"])
            self.assertEqual(len(events), out["added_count"])
            self.assertEqual([5,6,7,8], [v["index"] for v in out["event_details"]])
            self.assertEqual(events[5:], [v["event"] for v in out["event_details"]])
            self.assertEqual(list("abcdefghi") if mode == "ids" else None, out.get("added_ids"))
        for bad in (dict(result, added=events+events), dict(result, result_unknown=True),
                    dict(result, receipt_pending=True), dict(result, status="partial")):
            self.assertIs(bad, midi_receipt(bad, "summary"))

    def wav(self, name, body, rate):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        path = Path(directory.name)/name
        with wave.open(str(path), "wb") as f:
            f.setparams((2,3,rate,0,"NONE","not compressed"))
            f.writeframes(body)
        return path

    def test_silent_print_has_explicit_zero_and_no_fictitious_db(self):
        path = self.wav("empty signal.wav", bytes(6*44100), 44100)
        r = api._wav_signal_summary(path)
        self.assertTrue(r["silent"])
        self.assertEqual(r["peak"], 0.)
        self.assertEqual(r["peak_frames"], 44100)
        self.assertEqual(r["tail_frames"], 11025)
        self.assertIsNone(r["sample_peak_dbfs"])
        self.assertIsNone(r["tail_rms_dbfs"])

    @skipUnless(find_spec("numpy"), "Full-sample levels use numpy")
    def test_pcm24_peak_between_preview_samples_and_multiblock_tail(self):
        # Peak on only one channel. Tail has opposite polarities, so a
        # destructive downmix would falsely report a silent tail.
        rate = 192000
        frames = rate * 4
        samples = bytearray(6*frames)
        samples[9:12] = (-8388608).to_bytes(3, "little", signed=True)
        samples[-6*(rate//4):] = (b"\0\0\x40" + b"\0\0\xc0")*(rate//4)
        path = self.wav("one frame.wav", samples, rate)
        for r in (api._wav_signal_summary(path), inspect_wav_file(path)):
            self.assertEqual(0., r["sample_peak_dbfs"])
            self.assertEqual(frames, r["peak_frames"])
            self.assertEqual(rate//4, r["tail_frames"])
            self.assertAlmostEqual(-6.021, r["tail_rms_dbfs"], places=3)
            self.assertEqual("all_samples_all_channels", r["peak_scope"])


class PagedPrints(TestCase):
    def setUp(self):
        self.ids = ["proj-1", "proj-2", "proj-3"]
        self.targets = [(dict(id=i, name=i), [i]) for i in self.ids]
        self.args = dict(project_id="proj", file_stem="T", channel_limit=1)
        self.good = dict(status="completed", ok=True, target_path="one.wav",
                         verified_poll=dict(product_unchanged_since_finish=True))

    def test_successful_page_contains_a_continuation_for_unprinted_tracks_only(self):
        render = Mock(return_value=self.good)
        r = mixdown.run(self.targets, {}, render, None, self.args)
        render.assert_called_once()
        self.assertTrue(render.call_args.args[-1])
        self.assertEqual("page_completed", r["status"])
        self.assertEqual(self.ids[1:], r["remaining_args"]["channels"])
        self.assertEqual(1, r["verified_count"])
        self.assertEqual(1, r["remaining_args"]["channel_limit"])
        self.assertEqual("proj", r["remaining_args"]["project_id"])

    def test_manual_play_after_first_file_is_not_a_failed_file(self):
        render = Mock(return_value=dict(self.good, collaboration=dict(pause=True, reasons=["transport_changed"])))
        r = mixdown.run(self.targets, {}, render, None, dict(self.args, channel_limit=3))
        render.assert_called_once()
        self.assertEqual("incomplete", r["status"])
        self.assertEqual("partial", r["outcome"])
        self.assertIn("Printed 1 of 3", r["error"])
        self.assertIn("transport_changed", r["error"])
        self.assertEqual(["one.wav"], r["target_paths"])
        self.assertEqual(self.ids[1:], r["remaining_args"]["channels"])
        self.assertFalse(r["automatic_retry_allowed"])
        self.assertEqual(1, r["verified_count"])

    def test_first_job_never_sent_keeps_all_ids(self):
        render = Mock(return_value=dict(status="not_run", outcome="not_submitted", deferred_by_user_activity=True))
        r = mixdown.run(self.targets, {}, render, None, self.args)
        self.assertFalse(r["results"])
        self.assertEqual(self.ids, r["remaining_args"]["channels"])
        self.assertEqual(0, r["completed_count"])

    def test_missing_reply_excludes_sent_file_and_preserves_request_id(self):
        render = Mock(side_effect=[self.good, mailbox.BridgeError("lost", outcome="unknown", request_id=32)])
        r = mixdown.run(self.targets, {}, render, None, dict(self.args, channel_limit=3))
        self.assertEqual(2, render.call_count)
        self.assertTrue(r["result_unknown"])
        self.assertEqual("unknown", r["status"])
        self.assertEqual("32", r["request_id"])
        self.assertEqual(self.ids[2:], r["remaining_args"]["channels"])
        self.assertEqual(["one.wav"], r["target_paths"])
