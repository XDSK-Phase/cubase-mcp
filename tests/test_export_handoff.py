"""Offline. A render, the temporary Stop and a possible Play have separate outcomes."""
from types import SimpleNamespace
from unittest import IsolatedAsyncioTestCase
from unittest.mock import patch

from cubase_mcp import facade
from cubase_mcp.adapters import transport_ops
from cubase_mcp.adapters.export_guard import ExportGuard
from cubase_mcp.core import batch_scope, cooperation, mixer_temporary
from cubase_mcp.core.mailbox import BridgeError


def state(db=-3., pan=.5, **fields):
    ch = dict(id="1", name="A", volume_db=db, pan_normalized=pan, automation_read=True,
              automation_write=False, mute=False, solo=False)
    return dict(complete=True, channels=[dict(ch, **fields)])


class PrintHandoff(IsolatedAsyncioTestCase):
    def setUp(self):
        self.project = SimpleNamespace(id="p", supports=lambda _key: True)
        self.enterContext(batch_scope.batch())
        self.turn = self.enterContext(cooperation.handoffs())
        self.guard = ExportGuard(state())
        self.stop = dict(status="applied", request_id="101", playing=False, recording=False, position_seconds=5.)
        self.play = dict(self.stop, request_id="102", playing=True)
        self.frame = self.enterContext(patch.object(facade, "read_native_transport",
                                                    side_effect=[self.play, self.stop]))
        self.playback = self.enterContext(patch.object(transport_ops, "scoped_playback",
                                                       side_effect=[(self.stop, None), (self.play, None)]))
        self.controls = self.enterContext(patch.object(facade, "read_mixer_state"))
        self.enterContext(patch.object(facade, "mixer_raw_of", return_value={}))
        self.enterContext(patch.object(mixer_temporary, "observe"))
        self.enterContext(patch.object(batch_scope, "prefetch"))

    async def prepare_print(self):
        await self.turn.before("transport_read", {}, False)
        self.turn.finish("transport_read", {}, dict(self.play, id=100, project_id=self.project.id))
        self.assertIsNone(await self.turn.before("audio_export_render", {}, True))
        return self.guard.prepare(None, self.project, None)

    def finish_print(self, *, late=False):
        out = dict(status="completed", terminal=True, active_project_unchanged=True)
        self.guard.finish(out, None, None, self.project, None, late=late)
        self.turn.finish("audio_export_render", {}, out)
        return out

    def assert_actions(self, *expected):
        self.assertEqual(list(expected), [c.args[2] for c in self.playback.call_args_list])

    async def test_read_automation_at_stop_does_not_look_like_an_edit(self):
        self.controls.side_effect = [state(-8., .25), state(-8., .25)]
        self.assertIsNone(await self.prepare_print())
        out = self.finish_print()
        self.assertEqual({"volume_db": [-3., -8.], "pan_normalized": [.5, .25]},
                         out["changes_at_stop"][0]["before_after"])
        self.assertTrue(out["stopped_for_export_and_resumed_playback"])
        self.assert_actions("stop", "play")

    async def test_after_stop_same_automated_fader_is_still_observed(self):
        self.controls.side_effect = [state(-8.), state(-10.)]
        self.assertIsNone(await self.prepare_print())
        out = self.finish_print()
        self.assertFalse(out["stopped_for_export_and_resumed_playback"])
        self.assertEqual({"volume_db": [-8., -10.]}, out["collaboration"]["mixer_changes"][0]["before_after"])
        self.assert_actions("stop")

    async def test_other_control_changes_are_not_masked(self):
        for item in ({"mute": True}, {"solo": True}, {"automation_write": True},
                     {"automation_read": False}, {"name": "B"}, {"id": "2"}):
            with self.subTest(changed=tuple(item)):
                guard = ExportGuard(state())
                guard._rebase(state(-8., **item))
                self.assertEqual([], guard.pause_observations)
                self.assertEqual(-3., guard.mixer["channels"][0]["volume_db"])

    async def test_unconfirmed_stop_submits_no_print_but_allows_independent_edit(self):
        self.playback.side_effect = BridgeError("unknown", outcome="unknown", request_id=101)
        out = await self.prepare_print()
        self.assertFalse(out["export_submitted"])
        self.assertEqual("not_submitted", out["outcome"])
        self.assertEqual("101", out["playback_pause"]["request_id"])
        self.assertTrue(out["playback_pause"]["result_unknown"])
        self.assertFalse(out["automatic_retry_allowed"])
        self.turn.finish("audio_export_render", {}, out)
        self.assertTrue(cooperation.paused(await self.turn.before("transport_control", {"action":"play"}, True)))
        self.assertIsNone(await self.turn.before("midi_add_controls", {}, True))
        self.assert_actions("stop")

    async def test_lost_resume_never_repeats_a_print(self):
        self.controls.return_value = state()
        self.playback.side_effect = [(self.stop, None),
            (dict(status="unconfirmed", request_id="102", result_unknown=True, action="play"), None)]
        self.assertIsNone(await self.prepare_print())
        out = self.finish_print()
        self.assertEqual("completed", out["status"])
        self.assertEqual("102", out["playback_resume"]["request_id"])
        self.assertFalse(out["stopped_for_export_and_resumed_playback"])
        self.assertTrue(cooperation.paused(await self.turn.before("transport_control", {"action":"stop"}, True)))
        self.assertIsNone(await self.turn.before("mixer_edit", {}, True))
        self.assert_actions("stop", "play")

    async def test_late_observation_does_not_start_playback(self):
        self.controls.return_value = state()
        self.assertIsNone(await self.prepare_print())
        self.assertFalse(self.finish_print(late=True)["stopped_for_export_and_resumed_playback"])
        self.assert_actions("stop")
