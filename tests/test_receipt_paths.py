"""Offline receipt search keeps nested operations separate from arguments."""
import json
import sqlite3
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest import TestCase

from cubase_mcp.core import receipt_trace as trace
from cubase_mcp.diagnose_receipt import diagnose, recent


class ReceiptPaths(TestCase):
    def test_partial_steps_lead_to_exact_result_and_fields_only(self):
        body = {"status": "incomplete", "steps": [
            {"tool": "mixer_edit", "result": {"changed": [{"request_id": 200}],
                "extended_changes": [{"request_id": "201"}]}},
            {"tool": "plugin_load", "args": {"request_id": 999, "signal": "private"},
             "result": {"open_request_id": 204, "drive_request_id": 205, "receipt_pending": True,
                        "ui_evidence": {"close": {"request_id": "206"}}, "automatic_retry_allowed": True}},
            {"result": {"events": [{"request_id": 207}, {"id": 123}], "request_ids": [208, True, -1]}},
            {"result": {"results": [{"job": {"request_id": "209"}}, {"job": {"request_id": "210"}}]}},
            {"result": {"part_selection": {"request_id": "211"}}},
        ]}
        report = diagnose(receipt={"structuredContent": body})
        self.assertEqual(["200","201","204","205","206","207","208","209","210","211"], report["request_ids"])
        self.assertEqual(["unsettled_suggests_replay"], report["clues"])
        self.assertEqual("steps[1].result", report["locations"][0]["path"])
        self.assertNotIn("private", json.dumps(report))

    def test_repeated_references_deduplicated(self):
        r = trace.summary({"steps": [{"args": {"request_id": "3"}, "result": {"request_id": 1}}],
                           "events": [{"request_id": 1}], "request_ids": [1,2]})
        self.assertEqual(["1", "2"], r["batch_requests"])
        self.assertEqual(r, trace.summary(r))

    def test_follow_receipt_owner_not_unrelated_watermark(self):
        report = diagnose(receipt={"request_id": "55", "blocked_by_request_id": "54",
                                    "last_mailbox_request_id": "999", "expected_request_id": 888})
        self.assertEqual(["54", "55"], report["request_ids"])

    def test_recent_works_with_only_a_native_id_and_partial_trace(self):
        with TemporaryDirectory() as w:
            target = Path(w)
            rows = [dict(schema=1, started_ns=str(k), events=[
                    dict(kind="native", request_id=str(100+k), op="sample", arguments={"x":"secret"})],
                    result=dict(tool=tool, receipt={"status":"completed"})) for k,tool in
                    [(8,"project_close"), (13,"project_close"), (15,"plugin_load")]]
            (target / "receipt-test.jsonl").write_text("\n".join(map(json.dumps, rows)) + "\n[")
            found = recent(target, 1, "project_close")
            self.assertEqual(1, found["skipped_rows"])
            self.assertEqual(["113"], found["recent"][0]["request_ids"])
            self.assertNotIn("secret", json.dumps(found))
            self.assertEqual("15", recent(target, 2)["recent"][0]["started_ns"])

    def test_first_lane_read_switch_is_context_not_a_failure(self):
        # Identical evidence may be present in a verbose step and in its child.
        step = {"result": {"request_id": "10", "automation_read_write": {
            "read_enabled_by_this_call": True, "read_enable_request_id": "11", "channel_id": "private"}}}
        original = {"status": "completed", "undo": {"reason": "no_verified_inverse"},
                    "steps": [step, step, {"result": {"automation_read_write": {
                        "read_enabled_by_this_call": False, "read_enable_request_id": None}}}]}
        body = trace.summary(original)
        self.assertEqual(body["separate_read_enables"], 1)
        self.assertEqual(body, trace.summary(body))
        report = diagnose(receipt=original)
        self.assertEqual(report["request_ids"], ["10", "11"])
        self.assertEqual(report["history_context"], ["automation_read_enabled_separately"])
        self.assertEqual(report["clues"], [])
        self.assertNotIn("private", json.dumps(report))
        self.assertNotIn("history_context", diagnose(receipt={"steps": []}))

    def test_group_lookup_in_bounded_batches_follows_every_sibling(self):
        with TemporaryDirectory() as root:
            path = Path(root) / "r.db"
            db = sqlite3.connect(path)
            try:
                db.execute("CREATE TABLE history_entries(request_id, retain_id, fold_id, fold_size)")
                db.executemany("INSERT INTO history_entries VALUES(?,?,?,?)",
                               ((str(n), str(n + 2000), "6543", 800) for n in range(1, 801)))
                db.commit()
            finally:
                db.close()
            report = diagnose("2001", db=path)
            self.assertEqual(len(report["history"]), 800)
            self.assertEqual(len(report["request_ids"]), 1601)
            self.assertEqual(report["history"]["800"]["retain"], "2800")
            self.assertNotIn("journal_unavailable_or_incompatible", report["gaps"])
