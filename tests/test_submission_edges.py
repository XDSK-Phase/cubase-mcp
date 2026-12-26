"""Keep the intent, the host effect and release of its receipt independently testable."""
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace as NS
from unittest import TestCase
from unittest.mock import Mock, patch

from cubase_mcp import facade
from cubase_mcp.core import host, own_receipts
from cubase_mcp.core.history_entries import entry_from_reply
from cubase_mcp.core.mailbox import BridgeError
from cubase_mcp.core.recovery import OriginalRequest, INSERT, classify_recorded_response
from cubase_mcp.core.request_journal import RequestJournal
from cubase_mcp.core.transaction import command_item_count
from cubase_mcp.adapters import audio_plan as plan, plugin_ops as slots
from cubase_mcp.adapters.project_lifecycle_ops import save_project_copy_native
from cubase_mcp.diagnose_receipt import diagnose


class OriginalEnvelope(TestCase):
    def setUp(self):
        self.original = OriginalRequest(55, 101, 202, INSERT, "abc", "de", "uncertain")
        self.reply = dict(id=55, pid=101, thread=202, protocol=1, ok=False, transaction=True,
                          state="committed", rolled_back=False, count=2, run=1, failed_at=1,
                          items=[{"ok": False, "submitted": False}], ok_count=0)

    def recover(self, **changes):
        return classify_recorded_response(self.original, {}, {**self.reply, **changes},
                                          item_index=2, expected_count=2)

    def test_unseen_op_requires_known_boundary(self):
        self.assertEqual(self.recover(), "refused")
        for changes in (dict(failed_at=None), dict(failed_at=2), dict(count=3), dict(host_fault=False),
                        dict(state="rolled_back", pid=12), dict(items=[None]), dict(items=[]),
                        dict(items=[dict(ok=False, reply_truncated=True)])):
            with self.subTest(changes=changes):
                self.assertEqual(self.recover(**changes), "unknown")

    def test_preflight_refusal_and_rollback(self):
        denied = dict(id=55, pid=101, thread=202, protocol=1, ok=False, submitted=False)
        self.assertEqual(classify_recorded_response(self.original, {}, denied,
                                                    item_index=1, expected_count=2), "refused")
        self.assertEqual(self.recover(state="rolled_back", rolled_back=True), "refused")

    def test_history_does_not_accept_a_partial_or_short_message(self):
        good = dict(self.reply, ok=True, run=2, ok_count=2, history_entry="de", undo_entries=1,
                    failed_at=None, items=[dict(ok=True), dict(ok=True)])
        def load(r, n=2):
            return entry_from_reply("101.202.abc", r, expected_count=n)
        self.assertEqual(load(good).request_id, "55")
        self.assertIsNone(load(good, 3))
        self.assertIsNone(load(dict(good, items=[])))
        self.assertIsNone(load(dict(good, host_fault="error")))
        legacy = {k: v for k, v in good.items() if k not in ("run", "count", "items", "failed_at")}
        self.assertIsNotNone(load(legacy, None))
        self.assertIsNone(load(legacy, 2))

    def test_journal_remembers_the_size_without_changing_old_rows(self):
        with TemporaryDirectory() as root:
            path = Path(root)
            old = RequestJournal(path)
            old.prepare(self.original, archive_path=path/"bridge-results"/"p101-t202-r55.json", item_index=1)
            self.assertIsNone(old.lookup("55").expected_count)
            new = OriginalRequest(56, 101, 202, INSERT, "abc", "de", "uncertain")
            n = command_item_count("transaction:items=aa,bb:undo=single:label_hex=43")
            old.prepare(new, archive_path=path/"bridge-results"/"p101-t202-r56.json",
                        item_index=1, retain_index=2, expected_count=n)
            clean = RequestJournal(path)
            self.assertIsNone(clean.lookup("55").expected_count)
            self.assertEqual(clean.lookup("56").expected_count, 2)
            self.assertEqual(command_item_count("apply_to_set:targets=a,b,c:template=7a"), 3)
            self.assertIsNone(command_item_count("read_batch:items=aa,bb"))

    def test_for_each_and_synth_children_can_be_traced_without_arguments(self):
        report = diagnose(receipt={"steps": [{"items": [{"args": {"request_id": "994"},
                                           "result": {"previous_snapshot": {"request_id": 441},
                                                      "class_load": {"request_id": 442},
                                                      "preset_load": {"request_id": 443},
                                                      "playback_resume": {"request_id": 444}}}]}]})
        self.assertEqual(report["request_ids"], ["441", "442", "443", "444"])


class AudioReleases(TestCase):
    def setUp(self):
        self.session = NS(capabilities={"transaction"}, call=Mock())
        self.plan = plan.AudioPlan(None, self.session, host.Project(101,202,"abc"),
                                  [("audio_event_edit", {}), ("audio_event_edit", {})])
        self.row = self.plan.calls[0]
        self.row.items = [(0, 1, "edit_audio_event_properties")]
        self.tx = plan._Txn()
        self.tx.add("edit_audio_event_properties:abcdef")
        self.tx.last_write = 1, "edit_audio_event_properties"

    def test_retain_failed_but_readback_succeeded(self):
        self.session.call.side_effect = [
            dict(ok=True, transaction=True, state="committed", id=150, count=1,
                 items=[dict(ok=True, audio_properties_request_id=151, owned_entry="de")]),
            dict(ok=False, id=152, error="busy")]
        self.assertFalse(self.plan._send(self.tx, [self.row]))
        self.row.result["status"] = "applied"
        self.plan.gate_after = dict(observed=True, pending_receipt_count=1)
        self.plan._report_release()
        self.assertEqual(self.session.call.call_count, 2)
        self.assertTrue(self.row.result["receipt_pending"])
        self.assertFalse(self.row.result["automatic_retry_allowed"])
        self.assertEqual(self.row.result["edit_status"], "applied")
        self.assertEqual(self.row.result["receipt_context"]["release_unconfirmed"][0]["request_id"], "152")
        self.assertFalse(self.plan.calls[1].result)

    def test_unrelated_gate_count_is_not_claimed_and_cleared_gate_wins(self):
        self.plan.gate_after = dict(observed=True, pending_receipt_count=1)
        self.plan._report_release()
        self.assertEqual(self.plan.pending["receipt_context"], dict(scope="host_gate", pending_receipt_count=1))
        self.plan.pending = {}
        self.session.call.side_effect = BridgeError("lost", outcome="unknown", request_id=90)
        self.plan.carry = (0, "retain_marker_edit:r")
        self.plan._release_carry()
        self.plan.gate_after = dict(observed=True, pending_receipt_count=0)
        self.plan._report_release()
        self.assertFalse(self.plan.pending)
        self.assertTrue(self.plan.notes)

    def test_unknown_carried_retain_is_never_repeated(self):
        for reply in (BridgeError("lost", outcome="unknown", request_id=90),
                      dict(state="committed", id=155, ok=True, transaction=True, items=[])):
            self.plan.carry = self.tx.carried = (0, "retain_marker_edit:r")
            self.session.call.side_effect = [reply]
            self.assertFalse(self.plan._send(self.tx, [self.row]))
            self.plan._release_carry()
            self.assertEqual(self.session.call.call_count, 1)
            self.session.call.reset_mock()


class GuardedWrites(TestCase):
    def setUp(self):
        self.p = host.Project(101, 202, "abc", capabilities={"synth_load_identity_v1"})
        self.session = NS(call=Mock())
        for name, result in (("_channel_address", ("a", 7)), ("_retry_rack_observation", None),
                             ("_parameter_address", ("a", "Instrument", 0, "dd", "cc"))):
            self.enterContext(patch.object(slots, name, return_value=result))
        self.enterContext(patch.object(own_receipts, "note"))
        self.previous = dict(device="dd", plugin_id="original", class_id="B"*32)

    def load(self):
        return slots._scoped_load(self.session, self.p, "channel", "instrument", "A"*32,
                                  track_ref="7", previous=self.previous)

    def test_identity_on_wire_and_nothing_sent_on_inconsistent_source(self):
        self.session.call.return_value = dict(id=8, ok=False, submitted=False, error="stale")
        result = self.load()
        self.assertIn(":prior_cid="+"B"*32+":node=dd:controller=cc", self.session.call.call_args.args[0])
        self.assertEqual(result["outcome"], "not_submitted")
        self.previous.update(device="ef")
        with self.assertRaises(ValueError):
            self.load()
        self.session.call.assert_called_once()

    def test_load_and_release_failures_are_distinct(self):
        lost = BridgeError("lost", outcome="unknown", request_id=88)
        self.session.call.side_effect = [lost]
        result = self.load()
        self.assertTrue(result["result_unknown"])
        self.assertFalse(result["automatic_retry_allowed"])
        self.session.call.side_effect = [dict(id=9, ok=True, receipt_id=9, effect_verified=True), lost]
        result = self.load()
        self.assertTrue(result["plugin_loaded"])
        self.assertTrue(result["receipt_pending"])
        self.assertIsNone(result["receipt_released"])
        self.assertEqual(result["retain_request_id"], "88")
        self.assertFalse(result["automatic_retry_allowed"])
        self.assertEqual(self.session.call.call_count, 3)

    def test_save_aliases_never_turn_a_target_into_an_in_place_save(self):
        with TemporaryDirectory() as tmp:
            for mode in ("save", "headless_save"):
                for kw in (dict(name="copy"), dict(target_path="copy.cpr"), dict(after_utc=1)):
                    with self.assertRaisesRegex(ValueError, "active file"):
                        facade.CubaseStudio.project_save(NS(), mode, **kw)
            self.session.call.return_value = dict(id=23, ok=False, error="copy_write_exception_no_replay")
            res = save_project_copy_native(self.session, self.p, str(Path(tmp)/"test.cpr"))
            self.assertTrue(res["result_unknown"])
            self.assertFalse(res["automatic_retry_allowed"])
