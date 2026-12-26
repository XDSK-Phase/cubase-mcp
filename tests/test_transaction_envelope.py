"""Native transaction receipts, exercised with an in-memory exchange only."""
import unittest
from unittest.mock import Mock, patch

from cubase_mcp.core import transaction as tx
from cubase_mcp.core.mailbox import BridgeError, RecordedWrite, TransactionRecord


def group(*rows, **kwargs):
    result = dict(id=500, transaction=True, state="committed", count=len(rows),
                  run=len(rows), items=list(rows), host_fault=None)
    return {**result, **kwargs}


def ok(rid):
    return {"id": rid, "ok": True}


class QueueContracts(unittest.TestCase):
    def queue(self, *responses, after=None, scope=None):
        self.send = Mock(side_effect=responses)
        self.after = after or Mock(return_value=None)
        self.q = tx.TransactionQueue(self.send, self.after, scope or tx.DeferralScope())
        return self.q

    def assert_sent(self, *ops):
        self.q.flush()
        self.q.flush()
        self.assertFalse(self.q.pending)
        self.assertEqual([c.args[0].partition(":")[0] for c in self.send.call_args_list], list(ops))

    def test_malformed_envelopes_never_replay_writes(self):
        for data in (
            {"transaction": True, "state": "committed", "run": 1, "items": []},
            {"transaction": True, "state": "unknown_after_host_fault", "items": None, "host_fault": {"where": "op"}},
            {"state": "committed", "items": [ok(501), ok(502)]}, {"ok": False}, None,
            group(ok(501), count=2, run=2), group(ok(501), count=2, failed_at=2),
            group(ok(501), count=2), group(ok(501), None), group(ok(501), {}),
            group(ok(501), ok(502), run=True), group(ok(501), ok(502), count=3),
            group(ok(501), ok(502), ok(503)), group(ok(501), {"ok": True, "reply_truncated": True}),
            group(ok(501), {"ok": False, "executed": "unknown"}),
            group(ok(501), {"ok": True, "result_unknown": True}),
            group(ok(501), {"ok": False}, ok=True),
            group({"ok": False}, count=2, failed_at=1, ok=True),
            group({"ok": False}, count=2, failed_at=1, ok_count=1),
            group(ok(501), ok(502), rolled_back=True),
            group(ok(501), ok(502), items_effect_unknown_while_recording=1),
            {"ok": False, "error": tx._OLD_BRIDGE_OPTION_ERRORS[0], "run": 1},
            {"ok": False, "error": "unsupported_operation", "write_attempted": True},
        ):
            with self.subTest(data=data):
                reply = dict(data, id=500) if isinstance(data, dict) else data
                q = self.queue(reply)
                a, b = q.add("edit_first", True), q.add("edit_last", True)
                self.assert_sent("transaction")
                for item in (a, b):
                    self.assertFalse(item["ok"])
                    self.assertEqual("unknown", item["executed"])
                    self.assertTrue(tx.outcome_unknown(item))
                    self.assertFalse(item["automatic_retry_allowed"])
                    if reply:
                        self.assertEqual(500, item["transaction_request_id"])
                        self.assertEqual(reply.get("host_fault"), item["transaction_host_fault"])
                self.assertEqual(2, self.after.call_count)

    def test_unknown_state_blocks_missing_and_held_operations(self):
        for shared in (False, True):
            with self.subTest(shared=shared):
                source = group(ok(501), count=2, state="unknown_after_host_fault", host_fault={"where": "edit"})
                q = self.queue(source)
                q.transaction_receipts = shared
                a = q.add("edit_first", True)
                keep = tx.pre_retain(None, a, lambda field: "retain_first:request_id=" + field("id"))
                b = q.add("edit_last", True)
                self.assert_sent("transaction")
                self.assertEqual(501, a["id"])
                self.assertTrue(tx.outcome_unknown(a))
                self.assertTrue(tx.outcome_unknown(b))
                self.assertFalse(tx.retained(keep))
                extra = Mock()
                self.assertIs(tx.retain_now(extra, keep, "retain_first"), keep)
                self.assertEqual({}, tx.undo_unless(extra, a, keep, "undo_first"))
                extra.call.assert_not_called()

    def test_stop_at_failure_allows_only_proven_independent_suffix(self):
        q = self.queue(group(ok(501), {"ok": False, "id": 502}, count=4, ok=False,
                             ok_count=1, failed_at=2, on_error="keep"), ok(505))
        a = q.add("first", True)
        b = q.add("second", True)
        blocked = q.add("third", True, after=b._gid)
        independent = q.add("last:from=" + tx.ref(a, "id"), True)
        self.assert_sent("transaction", "last")
        self.assertEqual("last:from=501", self.send.call_args_list[1].args[0])
        self.assertEqual(500, a["transaction_request_id"])
        self.assertEqual(501, a["id"])
        self.assertFalse(b["ok"])
        self.assertTrue(blocked["deferred_not_run"])
        self.assertEqual(505, independent["id"])

    def test_rollback_skips_suffix_and_own_receipt(self):
        q = self.queue(group(ok(501), {"ok": False}, count=3, failed_at=2, state="rolled_back", rolled_back=True))
        first = q.add("first", True)
        keep = tx.pre_retain(None, first, lambda f: "retain_first:id=" + f("id"))
        failed, last = q.add("fail", True), q.add("last", True)
        self.assert_sent("transaction")
        self.assertTrue(tx.rolled_back(first))
        self.assertTrue(tx.rolled_back(failed))
        self.assertFalse(tx.retained(keep))
        self.assertTrue(last["deferred_not_run"])
        self.after.assert_not_called()

    def test_old_option_refusal_removes_only_unsupported_options(self):
        for message in tx._OLD_BRIDGE_OPTION_ERRORS:
            q = self.queue({"ok": False, "error": message}, {"transaction": True, "items": [ok(41), ok(42)]})
            a, b = q.add("first", True), q.add("next", True)
            self.assert_sent("transaction", "transaction")
            first, second = (c.args[0] for c in self.send.call_args_list)
            self.assertEqual(first.partition(":undo=")[0], second)
            self.assertEqual((41, 42), (a["id"], b["id"]))

    def test_explicit_unsupported_falls_back_but_not_with_unresolved_dependencies(self):
        q = self.queue({"ok": False, "error": "unsupported_operation"}, ok(41), {"ok": False}, ok(42))
        a = q.add("first", True)
        b = q.add("second:from=" + tx.ref(a, "id"), True)
        skipped = q.add("dependent:from=" + tx.ref(b, "id"), True)
        q.add("independent", True)
        self.assert_sent("transaction", "first", "second", "independent")
        self.assertEqual("second:from=41", self.send.call_args_list[2].args[0])
        self.assertTrue(skipped["deferred_not_run"])

    def test_non_compatibility_refusal_stays_unsubmitted(self):
        refused = {"id": 500, "ok": False, "error": "busy", "write_attempted": False}
        q = self.queue(refused)
        a, b = q.add("first", True), q.add("next", True)
        self.assert_sent("transaction")
        for item in (a, b):
            self.assertFalse(item["submitted"])
            self.assertEqual("busy", item["error"])
            self.assertFalse(tx.outcome_unknown(item))
            self.assertEqual(500, item["transaction_request_id"])

    def test_reads_can_still_fall_back(self):
        q = self.queue({"ok": False}, group(), ok(41), ok(42))
        q.read_batch = True
        with patch.object(tx, "_READ_ONLY_OPS", {"inspect_one", "inspect_two"}), patch.object(tx, "READ_BATCH", True):
            a, b = q.add("inspect_one", False), q.add("inspect_two", False)
            self.assert_sent("read_batch", "transaction", "inspect_one", "inspect_two")
        self.assertTrue(a["ok"] and b["ok"])
        self.assertTrue(all(c.args[1] is False for c in self.send.call_args_list))

    def test_callback_error_does_not_reopen_transaction_or_plain_dispatch(self):
        for size in (1, 2):
            with self.subTest(size=size):
                after = Mock(side_effect=[RuntimeError("observer"), None])
                q = self.queue(ok(501) if size == 1 else group(ok(501), ok(502)), after=after)
                items = [q.add("edit", True) for _ in range(size)]
                with self.assertRaisesRegex(RuntimeError, "observer"):
                    q.flush()
                self.assert_sent("edit" if size == 1 else "transaction")
                self.assertEqual([item["id"] for item in items], [501, 502][:size])

    def test_single_write_with_combined_retain_on_exchange_failure(self):
        error = BridgeError("timeout", outcome="unknown", request_id=500)
        q = self.queue(error)
        q.retain_on_write = True
        with patch.object(tx, "RETAIN_ON_WRITE", True):
            write = q.add("edit_audio_event_properties", True)
            keep = tx.pre_retain(None, write, lambda f: "retain_audio_event_properties:request_id=" + f("id"))
            self.assert_sent("edit_audio_event_properties")
        with self.assertRaises(BridgeError):
            tx.force(write)
        self.assertEqual(500, write["id"])
        self.assertFalse(tx.retained(keep))
        session = Mock()
        tx.retain_now(session, keep, "retain_again")
        tx.undo_unless(session, write, keep, "undo_again")
        session.call.assert_not_called()

    def test_journal_record_and_shared_receipt_identity(self):
        for shared in (False, True):
            with self.subTest(shared=shared):
                record = RecordedWrite("project", "part", {})
                receipts = dict(before=0, after=0, invariant_held=True, retired=["edit"])
                q = self.queue(group(ok(501), ok(502), receipts=receipts))
                q.transaction_receipts = shared
                q.add("inspect_first", False)
                write = q.add("edit:abc", True, record=record)
                keep = tx.pre_retain(None, write, lambda field: "retain_edit:mutation_request_id=" + field("id"))
                self.assert_sent("transaction")
                self.assertEqual(TransactionRecord(record, "edit", 2, None), self.send.call_args.args[2])
                self.assertEqual(502, write["id"])
                self.assertEqual(500, write["transaction_request_id"])
                self.assertTrue(tx.retained(keep))
                self.assertEqual(500, keep["id"])
                self.assertEqual("502", keep["mutation_request_id"])

    def test_partial_take_without_a_verified_write_claims_no_success(self):
        reply = group({"ok": False, "id": 501}, ok=False, state=tx._TAKE_STATES[1], failed_at=1,
                      ok_count=0, undo_entries=0, items_left_applied_while_recording=[],
                      items_effect_unknown_while_recording=[1])
        with tx.deferral() as scope:
            tx.note_history("transaction:items=00", True, reply)
            q = self.queue(reply, scope=scope)
            write = q.add("edit", True)
            keep = tx.pre_retain(None, write, lambda f: "retain_edit:id=" + f("id"))
            self.assert_sent("transaction")
            self.assertFalse(write["ok"])
            self.assertEqual("unknown", write["executed"])
            self.assertFalse(tx.retained(keep))
            session = Mock()
            tx.undo_unless(session, write, keep, "undo_edit")
            session.call.assert_not_called()
            summary = tx.history_report({}, None, scope, batch=True)
            self.assertNotIn("verified", summary["recording_undo"].lower())
            self.assertNotIn("applied", summary["recording_undo"].lower())

    def test_transport_exception_preserves_outer_id_and_never_releases_held_receipt(self):
        q = self.queue(BridgeError("timeout", outcome="unknown", request_id=600))
        write = q.add("edit", True)
        keep = tx.pre_retain(None, write, lambda f: "retain_edit:id=" + f("id"))
        with self.assertRaises(BridgeError):
            tx.force(write)
        self.assert_sent("transaction")
        self.assertEqual(600, write["transaction_request_id"])
        self.assertEqual(600, keep["transaction_request_id"])
        self.assertFalse(tx.retained(keep))

    def test_unknown_inline_retain_is_not_submitted_as_a_second_request(self):
        q = self.queue({"ok": True, "id": 123, "result_unknown": True, "retained": []})
        q.retain_on_write = True
        with patch.object(tx, "RETAIN_ON_WRITE", True):
            write = q.add("edit_audio_event_properties", True)
            keep = tx.pre_retain(None, write, lambda f: "retain_audio_event_properties:request_id=" + f("id"))
            self.assert_sent("edit_audio_event_properties")
        self.assertTrue(tx.outcome_unknown(write))
        self.assertFalse(tx.retained(keep))

    def test_compatibility_fallback_refuses_to_act_on_the_wrong_envelope(self):
        wrong_kind = {"apply_to_set": True, "items": [ok(501), ok(502)]}
        self.assertIsNone(tx.transaction_envelope_issue(wrong_kind, 2))
        q = self.queue(wrong_kind)
        first, second = q.add("edit", True), q.add("other", True)
        self.assert_sent("transaction")
        self.assertTrue(tx.outcome_unknown(first))
        self.assertTrue(tx.outcome_unknown(second))

    def test_recorded_take_keeps_success_distinct_from_failed_neighbor(self):
        first = dict(ok(501), recording=True, verified_by="content_read_back", receipt_kept=False,
                     undo_bracket="unavailable_while_recording", effect_verified=True, submitted=True)
        q = self.queue(group(first, {"ok": False}, state=tx._TAKE_STATES[1], failed_at=2,
                             items_left_applied_while_recording=[1], items_effect_unknown_while_recording=[2]))
        a = q.add("edit", True)
        keep = tx.pre_retain(None, a, lambda f: "retain_edit:id=" + f("id"))
        b = q.add("next", True)
        self.assert_sent("transaction")
        self.assertTrue(tx.take_applied(a))
        self.assertTrue(tx.retained(keep))
        self.assertFalse(b["ok"])
        self.assertEqual("unknown", b["executed"])

    def test_history_archive_without_items_is_not_a_live_write_receipt(self):
        old = dict(transaction=True, id=500, ok=True, state="committed", history_entry="abc", undo_entries=1)
        self.assertIsNone(tx.transaction_envelope_issue(old))
        self.assertTrue(tx.transaction_envelope_issue(old, 2))
        with patch.dict(tx.TXN_ENTRY), tx.deferral() as scope:
            tx.note_history("transaction:items=00,01", True, old)
            self.assertFalse(scope.entries)
            self.assertNotIn("500", tx.TXN_ENTRY)
            self.assertFalse(scope.separate_steps_known)
            tx.note_history("transaction:items=00,01", True, dict(old, items=[ok(501), ok(502)]))
            self.assertEqual("abc", tx.TXN_ENTRY["500"])
            self.assertEqual(["abc"], scope.entries)
