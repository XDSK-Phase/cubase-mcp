"""A missing transport response must not move a rack twice."""
import unittest
from unittest.mock import Mock, patch

from cubase_mcp.adapters import plugin_ops as ops
from cubase_mcp.core.mailbox import BridgeError
from cubase_mcp.core.host import Project
from cubase_mcp.core.aci_errors import receipt


class TestRackReceipt(unittest.TestCase):
    def setUp(self):
        self.p = Project(101, 102, "abc", capabilities=frozenset({"reconcile_insert_slot_move"}))
        self.before = ["b1", "c2"] + ["0"] * 14
        self.after = ["c2", "b1"] + ["0"] * 14
        self.s = Mock()
        self.success = dict(ok=True, id=33, receipt_id=32, receipt_released=True,
                            after_instances=self.after, disposition="observed")
        for ctx in (patch.dict(ops._PENDING_RACK, clear=True),
                    patch.object(ops, "_channel_address", return_value=("bcd-1", 1))):
            ctx.start()
            self.addCleanup(ctx.stop)

    def call(self):
        return ops.move_insert_slot(self.s, self.p, "target", 1, 0, "reorder", expected_instances=self.before)

    def test_reconcile_only_original_request(self):
        self.s.call.side_effect = [BridgeError("late", outcome="unknown", request_id=32), self.success]
        result = self.call()
        self.assertIs(result["result_unknown"], True)
        self.assertIs(result["automatic_retry_allowed"], False)
        self.assertTrue(result["receipt_released"])
        self.assertEqual(result["after_instances"], self.after)
        self.assertNotIn("restore_order", result)
        first, settle = [call.args[0] for call in self.s.call.call_args_list]
        self.assertEqual(settle, first.replace("reorder_insert_slot:", "reconcile_insert_slot_move:") + ":receipt=32")
        self.assertFalse(ops._PENDING_RACK)

    def test_observation_busy(self):
        self.s.call.side_effect = [BridgeError("late", outcome="unknown", request_id=32),
                                   BridgeError("busy"), self.success]
        self.assertFalse(self.call()["receipt_released"])
        self.assertIsNone(ops._retry_rack_observation(self.s, Project(101,102,"def")))
        self.assertTrue(ops._retry_rack_observation(self.s, self.p)["receipt_released"])
        self.assertIsNone(ops._retry_rack_observation(self.s, self.p))
        self.assertEqual([c.args[0].split(":")[0] for c in self.s.call.call_args_list],
                         ["reorder_insert_slot", "reconcile_insert_slot_move", "reconcile_insert_slot_move"])

    def test_no_guess_from_missing_id(self):
        self.s.call.side_effect = BridgeError("late",outcome="unknown")
        result = self.call()
        self.assertTrue(result["result_unknown"])
        self.assertFalse(ops._PENDING_RACK)
        self.s.call.assert_called_once()

    def test_refused_has_no_probe(self):
        self.s.call.side_effect = BridgeError("not sent",request_id=32)
        self.assertEqual(self.call()["outcome"], "not_submitted")
        self.s.call.assert_called_once()
        self.assertFalse(ops._PENDING_RACK)

    def chain(self, *responses):
        self.s.call.side_effect = list(responses)
        return ops.move_insert_slot(self.s, self.p, "target", 0, 1, "reorder", expected_instances=self.before)

    def test_live_negative_reply_is_not_an_unresolved_write(self):
        stale = dict(id=32, ok=False, submitted=False, result_unknown=False,
                     receipt_id=0, mixconsole_history_appended=False, after_instances=self.after,
                     error="stale_expected_16_slot_instance_snapshot")
        out = self.chain(stale)
        self.assertEqual("not_submitted", out["outcome"])
        self.assertTrue(out["observed_order_changed"])
        self.assertFalse(receipt(out).review)
        self.assertFalse(out["automatic_retry_allowed"])
        self.s.call.assert_called_once()

    def test_settled_non_move_does_not_close_the_rest_of_the_batch(self):
        out = self.chain(dict(id=32, ok=False, submitted=True, result_unknown=False, receipt_id=32,
                              mixconsole_history_appended=False, disposition="unchanged",
                              after_instances=self.before, receipt_released=True))
        self.assertFalse(out["observed_order_changed"])
        self.assertTrue(out["receipt_released"])
        self.assertEqual(0, out["undo_steps"])
        self.assertEqual("no_change", out["outcome"])
        self.assertFalse(receipt(out).review)
        self.s.call.assert_called_once()

    def partial(self, observed):
        return self.chain(dict(id=32, ok=True, submitted=True, disposition="applied", effect_verified=True,
                               receipt_id=32, mixconsole_history_appended=True, result_unknown=False,
                               verification_scope="rack_order_and_instance_state",
                               after_instances=self.after, inverse_baseline_complete=True),
                          dict(id=33, ok=False, receipt_id=32, receipt_released=False, error="unconfirmed"),
                          observed)

    def test_one_physical_move_even_if_retain_fails(self):
        out = self.partial(dict(self.success, id=34))
        self.assertEqual("partial", out["outcome"])
        self.assertTrue(out["observed_order_changed"])
        self.assertEqual(1, out["undo_steps"])
        self.assertFalse(receipt(out).review)
        self.assertTrue(out["receipt_released"])
        self.assertEqual("33", out["steps"][0]["retain_request_id"])
        self.assertEqual("rack_order_and_instance_state", out["steps"][0]["verification_scope"])
        self.assertEqual(["reorder_insert_slot", "retain_insert_slot_move", "reconcile_insert_slot_move"],
                         [c.args[0].split(":")[0] for c in self.s.call.call_args_list])

    def test_unstable_receipt_is_not_mistaken_for_a_settled_order(self):
        out = self.partial(dict(id=34, ok=False, receipt_id=32, receipt_released=False, result_unknown=True,
                                error="insert_move_reconcile_unstable_receipt_retained"))
        self.assertTrue(out["receipt_pending"])
        self.assertTrue(out["result_unknown"])
        self.assertTrue(receipt(out).pending)
        self.assertTrue(receipt(out).unknown)
        self.assertNotIn("restore_order", out)

    def test_foreign_lease_is_not_ours(self):
        out = self.partial(dict(id=34, ok=False, receipt_id=31, receipt_released=False,
                                error="exact_pending_insert_move_scope_and_receipt_required"))
        self.assertFalse(out.get("receipt_pending"))
        self.assertFalse(out["automatic_retry_allowed"])
        self.assertFalse(out["receipt_released"])
