"""Offline audit of recorded results. No mailbox, session or project required."""
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest import TestCase

from cubase_mcp.diagnose_receipt import diagnose, survey


class ReceiptSurvey(TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def test_nested_contradiction_without_user_data(self):
        label = "PersonalTitle"
        result = {"tool":"cubase_batch","args":{"track":label, "request_id":"7"}, "out":{
            "steps":[{"args":{"file":label, "request_id":"6"}, "result":{
                "request_id":"3","history_fold":{"ok":True,"folded":True,"undo_steps":1},
                "undo_steps":1,"undo":{"request_id":"3","note":"2 step(s)"},
                "before":{"owner_request_id":"10"}, "track_name":label,
                "PersonalTitle":[{"new_command_request_id":22}]}}]}}
        p = self.root/(label+".json")
        p.write_text(json.dumps(result),encoding="utf8")
        r = survey([self.root])
        self.assertEqual({"unindexed_request_id":1, "undo_advice_uses_different_step_count":1},r["counts"])
        self.assertEqual(1,r["receipts_with_clues"])
        self.assertEqual({"3","22"}, {v["request_id"] for v in r["examples"]})
        self.assertNotIn(label, json.dumps(r))
        self.assertNotIn(str(self.root), json.dumps(r))
        self.assertIn("steps[0].result", [x["path"] for x in r["examples"]])

    def test_passive_scan_and_continuation_after_invalid_row(self):
        p = self.root/"events.jsonl"
        a = {"tool":"automation_read","out":{"request_id":"8"}}
        b = {"tool":"plugin_slot_control","structuredContent":{"request_id":"9",
             "receipt_pending":True, "retryable":True, "error":"PRIVATE"}}
        p.write_text(json.dumps(a)+"\ninvalid\n"+json.dumps(b)+"\n",encoding="utf8")
        before=p.read_bytes()
        q = survey([p],tool=b["tool"])
        self.assertEqual({"invalid_json":1, "filtered":1},q["skipped"])
        self.assertEqual(3,q["examples"][0]["line"])
        self.assertEqual(0,q["examples"][0]["file"])
        self.assertEqual({"unsettled_suggests_replay":1},q["counts"])
        self.assertNotIn("PRIVATE",json.dumps(q))
        self.assertEqual(before,p.read_bytes())
        self.assertEqual([p],list(self.root.iterdir()))

    def test_no_guess_from_settings_or_nested_folders(self):
        sub = self.root/"sub"
        sub.mkdir()
        (sub/"ignored.json").write_text("invalid",encoding="utf8")
        direct = self.root/"output.json"
        direct.write_text('{"status":"completed","result_unknown":true}',encoding="utf8")
        self.assertEqual(0,survey([self.root])["reviewed"])
        out = survey([direct],limit=0)
        self.assertEqual(1,out["reviewed"])
        self.assertEqual(1,out["omitted_examples"])
        self.assertEqual({"success_with_unsettled_flag":1},out["counts"])
        self.assertFalse(out["examples"])

    def test_named_out_wrapper_matches_single_lookup(self):
        receipt = {"args":{"request_id":7}, "out":{"request_id":55,
            "status":"saved", "receipt_pending":True, "receipt_released":True}}
        path = self.root/"capture.json"
        path.write_text(json.dumps(receipt), encoding="utf8")
        self.assertEqual(0, survey([self.root])["reviewed"])
        info = survey([path])
        single = diagnose(receipt=receipt)
        self.assertEqual(set(single["clues"]), set(info["counts"]))
        self.assertEqual({"55"}, {row["request_id"] for row in info["examples"]})
        self.assertEqual(2, len(info["counts"]))

    def test_nested_take_problem_has_same_location_in_both_reports(self):
        data = {"structuredContent":{"steps":[{"result":{
            "request_id":"57", "recording_undo":True, "undo_steps":0,
            "undo":{"scope":"midi_batch","request_id":"57"}}}]}}
        cap = self.root/"batch.json"
        cap.write_text(json.dumps(data), encoding="utf8")
        hit, = survey([self.root])["examples"]
        location, = diagnose(receipt=data)["locations"]
        self.assertEqual("take_advertises_standalone_step", hit["clue"])
        self.assertEqual(location["path"], hit["path"])
        self.assertEqual([hit["clue"]], location["clues"])

    def test_script_client_interleaving_and_missing_end(self):
        log = self.root/"dispatch.jsonl"
        records = [
            {"when":"private", "startup_ms":42},
            {"tool":"mixer_edit", "start":7, "args":{"track":"private", "request_id":"112"}},
            {"tool":"mixer_edit", "start":8, "args":{"track":"private", "request_id":"113"}},
            {"tool":"mixer_edit", "end":8, "elapsed_ms":.1, "error":False, "result":{
                "request_id":"114", "receipt_pending":True, "retryable":True}},
            {"tool":"mixer_read", "start":7, "args":{}},
            {"tool":"mixer_read", "end":7, "elapsed_ms":.2, "result":{"status":"ok"}}]
        log.write_text("".join(json.dumps(row)+"\n" for row in records), encoding="utf8")
        report = survey([self.root])
        self.assertEqual(2, report["reviewed"])
        self.assertEqual(1, report["receipts_with_clues"])
        self.assertEqual(1, report["client_starts_without_end"])
        self.assertEqual({"client_start_without_end":1, "unsettled_suggests_replay":1}, report["counts"])
        self.assertEqual({(2,None),(4,"114")}, {(v["line"],v["request_id"]) for v in report["examples"]})
        self.assertNotIn("private", json.dumps(report))
        self.assertEqual(["114"], diagnose(receipt=records[3])["request_ids"])
        single = survey([log],tool="mixer_read")
        self.assertEqual(1, single["reviewed"])
        self.assertEqual({}, single["counts"])

    def test_no_correlation_across_files(self):
        a, b = self.root/"a.jsonl", self.root/"b.jsonl"
        a.write_text('{"start":33,"tool":"midi_edit_notes","args":{}}', encoding="utf8")
        b.write_text('{"end":33,"tool":"midi_edit_notes","elapsed_ms":5,"result":{}}', encoding="utf8")
        r = survey([self.root])
        self.assertEqual(1, r["client_starts_without_end"])
        self.assertEqual(1, r["examples"][0]["file"])
        self.assertIsNone(r["examples"][0]["request_id"])

    def test_named_array_tracks_ordinal_without_reading_job_inputs(self):
        root = self.root/"jobs.json"
        root.write_text(json.dumps([{"tool":"x","args":{"receipt_pending":True, "retryable":True}},
            {"status":"ok"}, {"steps":[{"result":{"status":"completed","result_unknown":True}}]}]),
            encoding="utf8")
        self.assertEqual(0, survey([self.root])["reviewed"])
        report = survey([root])
        self.assertEqual(2, report["reviewed"])
        self.assertEqual("[2].steps[0].result", report["examples"][0]["path"])
