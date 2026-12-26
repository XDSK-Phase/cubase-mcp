"""A manual transport change is a handoff of transport, not an edit lock."""
from types import SimpleNamespace as NS
from unittest import IsolatedAsyncioTestCase
from unittest.mock import patch

from cubase_mcp.core import cooperation as co
from cubase_mcp.adapters.transport_ops import scoped_playback


class TransportHandoff(IsolatedAsyncioTestCase):
    def setUp(self):
        self.project = NS(id="1.2.abc", root="abc", build_id="test", pid=1, thread=2, wire="expected_pid=1",
                          supports=lambda _name: True)
        self.turn = self.enterContext(co.handoffs())

    async def observe(self, rid, playing=False, at=2., recording=False):
        t = self.turn
        self.assertIsNone(await t.before("transport_read", {}, False))
        row = dict(id=rid, playing=playing, recording=recording, position_seconds=at,
                   project_id=self.project.id)
        t.finish("transport_read", {}, row)

    async def test_changed_play_state_keeps_edits_and_reads(self):
        await self.observe(10, False)
        await self.observe(11, True)
        t = self.turn
        for name in ("midi_read_controls", "midi_read_notes", "mixer_read", "midi_edit_controls",
                     "part_create", "automation_edit", "plugin_parameters_set", "mixer_edit"):
            write = "read" not in name
            self.assertIsNone(await t.before(name, {}, write), name)
            t.finish(name, {}, {"status": "applied"} if write else {})
        self.assertFalse(t.busy)
        self.assertIsNone(await t.before("transport_control", {"action": "status"}, False))
        for name, args in (("transport_control", {"action": "stop"}), ("audio_listen", {"action":"phrase"}),
                           ("mixer_meters_read", {"play_from":"1:1","play_seconds":1})):
            self.assertTrue(co.paused(await t.before(name, args, True)))
        self.assertEqual("transport", t.summary()["handoff_scope"])

    async def test_stop_and_jump_do_not_overrule_project_change(self):
        await self.observe(10, True)
        await self.observe(11, False)
        t = self.turn
        self.assertIsNone(await t.before("mixer_edit", {}, True))
        self.assertTrue(co.paused(await t.before("transport_control", {"action":"play"}, True)))
        t.changed_project()
        self.assertTrue(co.paused(await t.before("mixer_edit", {}, True)))
        self.assertEqual("session", t.summary()["handoff_scope"])

    async def test_record_transition_only_yields_stale_writes(self):
        await self.observe(10)
        await self.observe(11, True)
        await self.observe(12, True, recording=True)
        self.assertIsNone(await self.turn.before("midi_read_notes", {}, False))
        self.assertTrue(co.paused(await self.turn.before("midi_edit_notes", {}, True)))
        with co.handoffs() as fresh:
            await fresh.before("transport_read", {}, False)
            fresh.finish("transport_read", {}, dict(id=13, playing=True, recording=True))
            self.assertIsNone(await fresh.before("midi_edit_notes", {}, True))

    async def test_drag_and_unknown_are_independent_signals(self):
        await self.observe(10)
        await self.observe(11, at=9.)
        self.assertTrue(self.turn.transport_only)
        self.turn.unknown = True
        self.assertTrue(co.paused(await self.turn.before("plugin_parameters_set", {}, True)))
        self.turn.unknown = False
        self.turn.drag_thread, self.turn.yielded_drag = 2, True
        with patch.object(co, "captured", return_value="drag"):
            self.assertTrue(co.paused(await self.turn.before("mixer_edit", {}, True)))
            self.assertFalse(self.turn.transport_only)

    async def test_known_stop_of_short_measurement_does_not_mark_unrelated_edits_for_review(self):
        t = self.turn
        args = dict(play_from="1:1", play_seconds=5)
        await t.before("mixer_meters_read", args, True)
        t.takeover = "playback_stopped"
        partial = dict(status="partial", reason=t.takeover, automatic_retry_allowed=False,
                       transport_after="stopped", audition=dict(stop_request_id=None))
        t.finish("mixer_meters_read", args, partial)
        self.assertFalse(t.review_write)
        self.assertIsNone(await t.before("midi_edit_controls", {}, True))
        t.finish("midi_edit_controls", {}, dict(status="partial", automatic_retry_allowed=False))
        self.assertTrue(t.review_write)
        with co.handoffs() as other:
            await other.before("mixer_meters_read", args, True)
            other.takeover = t.takeover
            other.finish("mixer_meters_read", args, dict(partial, result_unknown=True))
            self.assertTrue(other.unknown)
            self.assertTrue(co.paused(await other.before("mixer_edit", {}, True)))

    async def test_existing_stop_witness_survives_unrelated_writes(self):
        await self.observe(10)
        self.turn.stopped_sample=(self.project.id,2.,10)
        for name, args, write in (("automation_edit",{},True), ("plugin_parameters_set", {}, True),
                                  ("routing_read", {"prepare_choices":True}, True),
                                  ("audio_export_render", {"action":"mixdown_status"}, False),
                                  ("audio_listen", {"action":"get"}, False)):
            self.assertIsNone(await self.turn.before(name,args,write))
            self.turn.finish(name,args,{})
            self.assertFalse(self.turn.mover)
        await self.turn.before("transport_control", {"action":"play"}, True)
        self.assertEqual(2.,self.turn.stopped_guard())
        self.assertIsNone(self.turn.stopped_guard())

    async def test_old_stop_compares_on_dispatch_without_replaying(self):
        await self.observe(10,True)
        t=self.turn
        frame=dict(id=11, transport_tick_ms=1000, ok=True, verified=True, readback_observed=True, pid=1,thread=2,
                   after=dict(position_seconds=2.,cycle_enabled=False,left_seconds=0.,right_seconds=12.,
                              playing=True,recording=False))
        for bad in ({"pid":3},{"active_root":"other"},{"recovered_from_archive":True},
                    {"transport_tick_ms":-1},{"verified":False},{"result_unknown":True}):
            t.remember_running(self.project,{**frame,**bad})
            self.assertIsNone(t.running_sample)
        t.remember_running(self.project,frame)
        t.remember_running(self.project,{**frame,"id":9,"transport_tick_ms":900})
        await t.before("transport_control",{"action":"stop"},True)
        sent=[]
        def refuse(op,**_):
            sent.append(op)
            return dict(id=88,ok=False,submitted=False,accepted=False,error="transport_precondition_changed")
        result,_=scoped_playback(NS(call=refuse),self.project,"stop")
        self.assertEqual(1,len(sent))
        self.assertIn("stop_after_sample=1000,2,0,0,12:",sent[0])
        self.assertTrue(co.paused(result))
        self.assertEqual("88",result["request_id"])
        self.assertIsNone(await t.before("mixer_edit", {}, True))

    async def test_seek_during_an_own_play_keeps_original_anchor_until_next_confirmed_action(self):
        await self.observe(10, True)
        t = self.turn
        first = dict(id=11, transport_tick_ms=1000, ok=True, verified=True, readback_observed=True,
                     pid=1, thread=2, after=dict(position_seconds=2., cycle_enabled=False,
                                                left_seconds=0., right_seconds=12., playing=True, recording=False))
        later = dict(first, id=12, transport_tick_ms=1010,
                     after=dict(first["after"], position_seconds=42.))
        t.remember_running(self.project, first)
        original = t.running_sample
        self.assertEqual(2., original[2][1])
        t.transport_origin = False
        t.remember_running(self.project, dict(later, submitted=True))
        self.assertEqual(original, t.running_sample)
        t.transport_origin = True
        for flags in ({}, {"submitted": False}, {"read_only": True, "submitted": True}):
            t.remember_running(self.project, dict(later, **flags))
            self.assertEqual(original, t.running_sample)
        t.remember_running(self.project, dict(later, submitted=True))
        self.assertEqual(42., t.running_sample[2][1])

    async def test_no_submission_on_project_change_does_not_replay(self):
        from cubase_mcp.core.prewrite_refusals import is_prewrite_refusal
        await self.observe(10)
        await self.turn.before("transport_control", {"action": "play"}, True)
        sent = []
        refusal = dict(id=13, ok=False, submitted=False, accepted=False,
                       error="transport_active_project_unavailable_or_changed")
        self.assertTrue(is_prewrite_refusal("set_transport_playback", refusal))
        for bad in (dict(submitted=True), dict(accepted=True), dict(submit_count=1),
                    dict(outcome="unknown"), dict(result_unknown=True), dict(receipt_id="7"),
                    dict(receipt_pending=True), dict(write_attempted=True)):
            self.assertFalse(is_prewrite_refusal("set_transport_playback", {**refusal, **bad}))
        def refuse(op, **kw):
            sent.append(op)
            return refusal
        result, _ = scoped_playback(NS(call=refuse), self.project, "play")
        self.assertEqual(1, len(sent))
        self.assertEqual("not_submitted", result["outcome"])
        self.assertEqual("13", result["request_id"])
        self.assertFalse(result.get("result_unknown"))
        self.assertTrue(co.paused(await self.turn.before("mixer_edit", {}, True)))
        self.assertEqual("session", self.turn.summary()["handoff_scope"])
