"""The original delete ID must still mean only that delete after a fold and a client restart."""
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import unittest

from cubase_mcp.core import removal_receipt as proof, track_delete, transaction as txn
from cubase_mcp.core.request_journal import RequestJournal, HistoryEntry
from cubase_mcp.core.undo_guidance import describe
from cubase_mcp.diagnose_receipt import diagnose


class Removal(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.journal = RequestJournal(self.root)
        self.initial = dict(project_id="100.200.cab", undo_tops=["ac", "ab"], undo_owners=["42", "41"],
                            removed=[dict(name="private string")], undo_before="aa",
                            signature=[((), "private string", "group", 0, 0)], channels=[("private string", "group")])
        self.journal.record_history([HistoryEntry("41", "100.200.cab", "ab"), HistoryEntry("42", "100.200.cab", "ac")])
        self.assertTrue(proof.remember(self.journal, "41", self.initial, [3]))
        self.scope = txn.DeferralScope()

    def fold(self, mixed):
        count = 3 if mixed else 2
        registered = [("ab", ("41",)), ("ac", ("42",))]
        if mixed:
            registered.append(("ad", ("43",)))
        self.journal.record_history([HistoryEntry(rid, "100.200.cab", "ae", fold_id="46", fold_size=count)
                                     for _, (rid,) in registered])
        memory = {"41": self.initial.copy()}
        track_delete.link_removal_folds(memory, registered,
                                        dict(ok=True, id=46, folded=True, resulting_entry="ae"), self.scope)
        result = dict(undo_steps=2, verification={"history_entries_added": 2},
                      undo=dict(scope="track_removal", tool="undo_edit", request_id="41", note="2 step(s)"))
        group = dict(ok=True, folded=True, undo_steps=1)
        return txn.history_report(result, group, self.scope)

    def test_client_restart_before_and_after_fold(self):
        recovered = proof.recall(RequestJournal(self.root), "41")
        self.assertEqual(recovered["undo_tops"], ["ac", "ab"])
        result = self.fold(False)
        recovered = proof.recall(RequestJournal(self.root), "41")
        self.assertEqual(recovered["undo_tops"], ["ae"])
        self.assertEqual(recovered["undo_owners"], ["46"])
        self.assertEqual((recovered["steps"], result["undo_steps"], result["pre_fold_undo_steps"]), (1, 1, 2))
        self.assertIn("1 step(s)", result["undo"]["note"])
        self.assertEqual(diagnose(receipt=result)["clues"], [])
        self.assertNotIn(b"private string", self.journal.path.read_bytes())
        self.assertEqual(recovered["restored_positions"], {3})

    def test_mixed_batch_owns_only_undo(self):
        r = self.fold(True)
        self.assertEqual(r["undo"], {"reason": "part_of_larger_native_group"})
        self.assertIsNone(proof.recall(RequestJournal(self.root), "41"))

    def test_stale_or_incomplete_group_does_not_turn_into_generic_undo(self):
        self.journal.record_history([HistoryEntry("42", "100.200.cab", "ae", fold_id="46", fold_size=2)])
        self.assertIsNone(proof.recall(RequestJournal(self.root), "41"))
        self.assertIsNone(proof.recall(self.journal, "999"))
        self.assertIsNone(proof.recall(self.journal, "0"))

    def test_no_receipt_side_effects_on_missing_database(self):
        journal = RequestJournal(self.root / "missing")
        self.assertFalse(proof.remember(journal, "41", self.initial, [3]))
        self.assertIsNone(proof.recall(journal, "41"))
        self.assertFalse(journal.path.exists())

    def test_bad_storage_keeps_original_edit_and_existing_reference(self):
        self.assertFalse(proof.remember(self.journal, "41", {**self.initial, "undo_before": "00"}, [4]))
        self.assertEqual(proof.recall(self.journal, "41")["undo_before"], "aa")
        self.assertFalse(proof.remember(None, "41", self.initial, [3]))
        with closing(sqlite3.connect(self.journal.path)) as db, db:
            db.execute("UPDATE removal_receipts SET owners='not json'")
        self.assertIsNone(proof.recall(self.journal, "41"))

    def test_explicit_ownership_after_recording(self):
        scope = txn.DeferralScope(in_take=True)
        raw = txn.history_report({"status": "applied", "undo_steps": 2}, None, scope)
        out = describe("automation_edit", raw, scope, True)
        self.assertEqual(out["undo_steps"], 0)
        self.assertEqual(out["undo"], {"reason": "recording_take"})
        self.assertNotIn("tool", out["undo"])


class SoundReceipts(unittest.TestCase):
    def test_snapshot_available_as_separate_action(self):
        back = dict(tool="instrument_preset_load", separate_edit=True,
                    args=dict(action="restore_snapshot", track="target", preset_path="before.vstpreset"))
        out = describe("plugin_load", dict(status="applied", restore_previous=back), None, True)
        self.assertEqual(out["undo"]["reason"], "snapshot_return_available")
        self.assertEqual(out["restore_previous"], back)
        # An automation sub-step is real but it cannot undo the entire replacement.
        scope = txn.DeferralScope(entries=["ab"], entry_txns={"ab": ["123"]})
        r = describe("instrument_preset_load", dict(route="instrument_snapshot_return", status="applied",
                                                   native_undo=False), scope, True)
        self.assertEqual(r["undo"], {"reason": "separate_snapshot_edit"})

    def test_same_confirmed_inverse_from_display_and_normalized(self):
        row = dict(parameter_id=7, changed=True, confirmed=True, before_normalized=.26, status="exact")
        for key in ("parameters", "changes"):
            r = describe("plugin_parameters_set", {"status": "applied", "plugin_id": "p", key: [row]}, None, True)
            self.assertEqual(r["undo"], dict(tool="plugin_parameters_set", plugin_id="p",
                                            parameters=[dict(parameter_id=7, normalized=.26)]))
            for diff in [dict(confirmed=False), dict(shifted_in_batch=True), dict(changed=False),
                         dict(before_normalized=None)]:
                r = describe("plugin_parameters_set", {"status": "applied", "plugin_id": "p",
                                                      key: [{**row, **diff}]}, None, True)
                self.assertNotIn("undo", r)

    def test_unknown_or_pending_is_not_an_invitation_to_restore(self):
        scope = txn.DeferralScope(entries=["ab"], entry_txns={"ab": ["123"]})
        for flag in ("result_unknown", "plan_result_unknown", "receipt_pending", "pending_batch", "applied_pending"):
            r = describe("plugin_load", {"status":"applied", flag: True}, scope, True)
            self.assertNotIn("undo", r)
