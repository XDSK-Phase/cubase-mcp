"""Request-level observability, independently of editing policy. No live host."""
import asyncio
import json
from pathlib import Path
import sqlite3
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest import TestCase
from unittest.mock import patch

from cubase_mcp.core import receipt_trace as trace, request_journal as journal
from cubase_mcp.diagnose_receipt import diagnose, findings

EDIT, GROUP, UNDO = ("179827222222222222" + str(i) for i in range(3))


class Diagnostics(TestCase):
    def setUp(self):
        root = TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.root = Path(root.name)
        self.db = self.root / "requests.sqlite3"
        self.tool = SimpleNamespace(_tool_manager=SimpleNamespace(get_tool=lambda name: name))
        self.target = self.root / "logs"

    def group(self):
        with sqlite3.connect(self.db) as db:
            db.executescript(journal._HISTORY_SCHEMA + ";" + journal._SCHEMA + ";" + journal._ITEMS_SCHEMA)
            for rid, retain in ((EDIT, "73"), ("22", None)):
                db.execute("INSERT INTO history_entries VALUES(?,?,?,?,?,?,?)",
                           (rid, "private", "abcd", "private", retain, GROUP, 2))
            db.execute("INSERT INTO requests VALUES(?,?,?,?,?,?,?,?,?,?)",
                       (EDIT, 21, 3, "transaction", "private", "private", "published", "private", None, None))
            db.execute("INSERT INTO transaction_items VALUES(?,?,?)", (EDIT, 4, 5))
        db.close()

    def test_read_only_history_lookup_via_every_alias(self):
        self.group()
        before = self.db.read_bytes()
        for key in [EDIT, "22", "73", GROUP]:
            result = diagnose(key, db=self.db)
            self.assertEqual(set(result["request_ids"]), {EDIT, "22", "73", GROUP})
            self.assertEqual(result["journal"][EDIT]["retain_item"], 5)
            self.assertNotIn("private", json.dumps(result))
        self.assertEqual(before, self.db.read_bytes())

    def test_missing_and_mismatched_archive_are_not_success_or_failure(self):
        p = self.root / "bridge-results"
        p.mkdir()
        archive = p / f"p2-t3-r{EDIT}.json"
        log = self.root / "bridge-publication.jsonl"
        log.write_text(json.dumps({"id": int(EDIT), "op": "transaction", "handler_us": 22, "payload": "private"})
                       + "\ntruncated")
        for row in ({"id": EDIT, "pid": 1, "thread": 3}, {"id": 2, "pid": 2, "thread": 3}):
            archive.write_text(json.dumps(row))
            result = diagnose(EDIT, box=self.root, db=self.db)
            self.assertFalse(self.db.exists())
            self.assertEqual(result["archives"], [])
            self.assertEqual(result["missing_archive_ids"], [EDIT])
            self.assertEqual(result["skipped_rows"], 1)
            self.assertEqual(result["publication"][0]["handler_us"], 22)
        archive.write_text(json.dumps(dict(id=int(EDIT), pid=2, thread=3, ok=True, before="private")))
        result = diagnose(EDIT, box=self.root)
        self.assertEqual(result["archives"], [dict(request_id=EDIT, receipt={"ok": True})])
        self.assertNotIn("private", json.dumps(result))

    def test_never_guess_a_large_number_from_float(self):
        for value in (float(EDIT), 0, -1, 2**64, True, "000999", "1.9e+18"):
            with self.subTest(value=value), self.assertRaises(ValueError):
                diagnose(value)

    def test_legacy_folded_count_conflict_and_current_advice(self):
        for steps in (1, 2):
            r = dict(undo_steps=1, pre_fold_undo_steps=2,
                     history_fold=dict(ok=True, folded=True, label="private", undo_steps=1),
                     undo={"tool": "undo_edit", "scope": "track_removal", "request_id": EDIT,
                           "note": f"Delete ({steps} step(s)). private"})
            result = diagnose(receipt={"out": r, "args": "private"})
            self.assertEqual(result["clues"], ["undo_advice_uses_different_step_count"] if steps == 2 else [])
            self.assertNotIn("private", json.dumps(result))
        self.assertEqual(findings(dict(undo_steps=0, recording_undo=True, undo={"reason": "recording_take"})), [])
        self.assertEqual(findings(dict(result_unknown=True, retryable=True)), ["unsettled_suggests_replay"])

    def test_disabled_passthrough_and_enabled_failure_isolated(self):
        obj = SimpleNamespace(structured_content={"status": "applied"})
        calls = []
        async def execute(self, name, arguments, context):
            calls.append(name)
            trace.native(EDIT, "transaction:private", True, dict(ok=True))
            return obj
        with patch.object(trace, "DIRECTORY", ""):
            self.assertIs(trace.capture(execute), execute)
        with patch.object(trace, "DIRECTORY", str(self.target)), patch.object(trace, "_flush", side_effect=OSError):
            self.assertIs(asyncio.run(trace.capture(execute)(self.tool, "track_rename", {})), obj)
        self.assertEqual(calls, ["track_rename"])
        self.assertIsNone(trace._CALL.get())

    def test_interleaved_calls_preserve_scopes_and_unknown_results(self):
        with patch.object(trace, "DIRECTORY", str(self.target)):
            @trace.capture
            async def run(self, name, arguments, context):
                if name == "cubase_batch":
                    await run(self, "track_rename", arguments)
                else:
                    await asyncio.to_thread(trace.native, arguments["id"], "rename:private", True, None, "unknown")
                    if name == "other":
                        raise ValueError("private")
                return SimpleNamespace(structured_content={"result_unknown": True,
                    "request_id": arguments["id"], "track": "private", "error": "private"})
            async def both():
                return await asyncio.gather(run(self.tool, "cubase_batch", {"id": EDIT}),
                                            run(self.tool, "other", {"id": UNDO}), return_exceptions=True)
            a, b = asyncio.run(both())
        self.assertTrue(a.structured_content["result_unknown"])
        self.assertIsInstance(b, ValueError)
        self.assertIsNone(trace._CALL.get())
        for rid, failed, count in ((EDIT, False, 2), (UNDO, True, 1)):
            result = diagnose(rid, directory=self.target)
            self.assertNotIn("private", json.dumps(result))
            self.assertEqual(result["request_ids"], [rid])
            self.assertEqual(len(result["calls"]), 1)
            one = result["calls"][0]
            self.assertEqual((one["result"]["failed"], len(one["events"])), (failed, count))
            self.assertEqual(one["events"][0]["exchange_outcome"], "unknown")
            self.assertFalse(one["events"][0]["verified_reply"])

    def test_late_undo_discovered_from_journal_without_replaying_anything(self):
        self.group()
        self.target.mkdir()
        rows = [dict(schema=1, started_ns="33", events=[dict(kind="native", request_id=UNDO)],
                     result=dict(tool="undo_edit", receipt=dict(owner_request_id=GROUP))),
                dict(schema=1, started_ns="22", events=[dict(kind="native", request_id=EDIT)],
                     result=dict(tool="track_rename", receipt=dict(request_id=EDIT)))]
        (self.target / "receipt-test.jsonl").write_text("\n".join(map(json.dumps, rows)))
        result = diagnose(UNDO, directory=self.target, db=self.db)
        self.assertEqual([row["result"]["tool"] for row in result["calls"]], ["track_rename", "undo_edit"])
        self.assertEqual(set(result["request_ids"]), {EDIT, "22", "73", GROUP, UNDO})
        self.assertEqual(result["gaps"], [])

    def test_supplied_result_and_foreign_trace_are_reprojected(self):
        self.target.mkdir()
        extra = {"arguments": "private", "track": "private", "name": "private"}
        raw = {"schema": 1, **extra, "events": [
            {"kind": "native", "request_id": EDIT, "receipt": {"ok": True, **extra}, **extra},
            {"kind": "tool", "tool": "plugin_parameters_set", "receipt": {"status": "applied", **extra}}],
            "result": {"tool":"mixer_meters_read", "receipt": {"audition":{
                "started_here": True, "play_request_id": UNDO, "stop_request_id": GROUP, **extra}}}}
        (self.target / "receipt-1.jsonl").write_text(json.dumps(raw))
        r = diagnose(receipt={"parameters": [{"request_id": EDIT, "normalized": 0.854321, **extra}],
                              "changes": [{"request_id": EDIT, **extra}]}, directory=self.target)
        self.assertNotIn("private", json.dumps(r))
        self.assertNotIn("854321", json.dumps(r))
        self.assertEqual(r["provided"]["batch_requests"], [EDIT])
        self.assertEqual(set(r["request_ids"]), {UNDO, EDIT, GROUP})

    def test_invalid_result_and_interleaved_gap(self):
        self.target.mkdir()
        (self.target / "receipt-1.jsonl").write_text(
            json.dumps({"schema": 1, "events": [], "result": {"receipt": []}}) + "\n" +
            json.dumps({"schema": 1, "events": [{"kind": "native", "request_id": EDIT,
                                                    "published": True, "verified_reply": False}],
                        "result": {"tool": "automation_edit", "receipt": {"status": "incomplete"}}}))
        r = diagnose(EDIT, directory=self.target)
        self.assertEqual(r["skipped_rows"], 1)
        self.assertIn("native_reply_not_observed", r["gaps"])
