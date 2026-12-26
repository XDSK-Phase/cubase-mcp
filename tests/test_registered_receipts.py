"""Receipt contracts against a fake mailbox, including client restart and native ownership."""
import json
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
import unittest
from unittest.mock import patch

from cubase_mcp import facade, server
from cubase_mcp.adapters import transport_ops as transport
from cubase_mcp.core import host, mailbox, transaction as txn
from cubase_mcp.core.midi_part_events import Row, edit_part_events
from cubase_mcp.core.recovery import OriginalRequest, INSERT, RETAIN_INSERT
from cubase_mcp.core.request_journal import RequestJournal

CAPS = frozenset({"inspect_project_history_tops", "inspect_project_repeat_parts",
                  "undo_observed_project_part_history", "fold_history_entries"})
PROJECT = host.Project(101, 202, "abc", capabilities=CAPS)


class TestIDUndo(unittest.TestCase):
    """Real local mailbox and SQLite paths with a synchronous, isolated bridge double."""
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.path = Path(self.temp.name).resolve()
        self.top, self.redo, self.size, self.seq = "ba", "0", 2, 100
        self.project = PROJECT
        self.wires, self.undo_calls = [], []
        self.fault = None
        self.unregistered = set()
        self._replace = os.replace
        for context in (patch.object(mailbox.EVENTS, "pair", return_value=None),
                        patch.object(host, "_resolve_active_project", side_effect=lambda s: self.project),
                        patch("os.replace", side_effect=self.respond)):
            context.start()
            self.addCleanup(context.stop)
        self.restart()

    def restart(self):
        txn.TXN_ENTRY.clear()
        txn.WRITE_ENTRY.clear()
        host.forget_active_project()
        self.box = mailbox.NativeMailbox(self.path, timeout=.3, journal=RequestJournal(self.path))
        self.studio = facade.CubaseStudio(self.box)
        self.wires.clear()

    def respond(self, src, dst):
        self._replace(src, dst)
        if Path(dst) != self.path / "bridge-request.txt":
            return
        rid, wire = Path(dst).read_text().split()
        self.wires.append(wire)
        op = wire.split(":")[0]
        p = self.project
        r = dict(id=int(rid), pid=p.pid, thread=p.thread, protocol=1, ok=True)
        if op == "inspect_project_history_tops":
            r.update(root=p.root, undo_entry=self.top, redo_entry=self.redo,
                     inhibited_or_active_group=self.fault == "busy")
            if self.fault == "foreign_label":
                r.update(undo_label="Manual edit")
        elif op == "inspect_project_history":
            r.update(undo_entry_present=self.top != "0", redo_entry_present=self.redo != "0",
                     inhibited_or_active_group=False)
        elif op == "inspect_project_repeat_parts":
            if self.fault == "late":
                self.top = "bad"
            r.update(history_token="bbb", read_only=True, history_known=True, history_snapshot_unchanged=True,
                     active_root_unchanged=True, complete_native_Part_payload_snapshot_unchanged=True,
                     undo_entry_token=self.top, Part_frame_fingerprint="caa",
                     frame={"part_count": self.size, "complete": True, "parts": [{}] * self.size})
        elif op == "undo_observed_project_part_history":
            self.assertIn(f"{p.wire}:expected_history=bbb:expected_entry={self.top}:expected_frame=caa", wire)
            if self.fault == "during":
                self.top = "d00d"
                r.update(ok=False, error="qualified_history_identity_top_or_pending_guard_failed_no_Undo")
            elif self.fault == "ambiguous_failure":
                r.update(ok=False, error="state_unknown")
            else:
                self.undo_calls.append(self.top)
                self.top, self.redo = "ba", self.top
                r.update(Undo_called=True, native_Undo_result=True, observed_entry_state2=True,
                         active_root_unchanged=True, native_redo_is_observed_entry=self.fault != "unconfirmed",
                         undo_label_verified="expected_label_hex" in wire)
        elif op == "fold_history_entries":
            if "," not in wire:
                self.assertRegex(wire, r"^fold_history_entries:entries=[a-f0-9]+$")
                r.update(ok=self.fault != "lost_pin", folded=False, entries_before=8, entries_after=8,
                         history_command_called=False, resulting_entry=self.top)
            elif self.fault == "no_fold":
                r.update(ok=False, folded=False, error="not_my_top")
            else:
                self.top = "d1"
                r.update(folded=True, resulting_entry=self.top, label="MCP cubase_batch [mcp#0bad.1]")
        elif op in ("edit_midi_part_events", "edit_channel_automation_points", "split_audio_event"):
            self.seq += 1
            self.top = f"{self.seq:x}"
            r.update(history_ownership=True, submitted=True, history_entries=1, effect_verified=True,
                     stored_ticks_exact=True, new_event_ids=["f22"])
            if self.seq in self.unregistered:
                r.update(fold_entry=None, fold_entry_note="user input reached Windows")
            else:
                r.update(fold_entry=self.top, fold_entry_registered=True)
        elif op == "retain_midi_part_events":
            r.update(retained=True)
        else:
            self.fail(wire)
        (self.path / "bridge-response.json").write_text(json.dumps(r), encoding="utf-8")

    def cc(self):
        with self.box.session() as session:
            part = host.Part({"event_path": [1, 1], "event_ref": "c2"}, host.active_project(session))
            return edit_part_events(session, part, [Row("ins_cc", position="t:3840", a=11, b=72)])["requests"][0]

    def undo(self, rid):
        return self.studio.undo_edit("midi_batch", request_id=str(rid))

    def assert_no_write(self, result):
        self.assertEqual(result["status"], "refused")
        self.assertEqual(self.undo_calls, [])
        self.assertTrue(all(w.startswith("inspect_") or (w.startswith("fold_history_entries:") and "," not in w)
                            for w in self.wires), self.wires)
        self.assertIn("project_undo", result["next_step"])

    def test_unknown_user_top(self):
        txn.TXN_ENTRY["777"] = self.top
        r = self.undo("777")
        self.assert_no_write(r)
        self.assertTrue(all(w.startswith("inspect_") for w in self.wires))
        self.assertEqual(r["undo_entry"], "ba")
        self.assertIsNone(r["step_was_ours"])

    def test_unknown_our_top(self):
        self.cc()
        self.restart()
        result = self.undo("888")
        self.assert_no_write(result)
        self.assertTrue(result["step_was_ours"])

    def test_history_request_aliases_after_restart(self):
        pair = self.cc()
        self.restart()
        for key in ("edit_request_id", "retain_request_id"):
            result = self.studio.project_history(request_id=str(pair[key]))["request_status"]
            self.assertEqual(result["status"], "finalized")
            self.assertIs(result["automatic_retry_allowed"], False)
            history = result["history"]
            self.assertEqual(history["mutation_request_id"], str(pair["edit_request_id"]))
            self.assertEqual(history["retain_request_id"], str(pair["retain_request_id"]))
            self.assertEqual(history["position"], "unverified_owner")
            self.assertIsNone(history["undoable_now"])
        self.assertTrue(all(w == "inspect_project_history_tops" for w in self.wires))

    def test_native_owner_controls_history_position(self):
        from cubase_mcp.core.history_entries import current_position
        history = dict(project_id=self.project.id, entry="abcd", owner_request_id="333")
        tops = dict(ok=True, pid=self.project.pid, thread=self.project.thread, root=self.project.root,
                    undo_entry="abcd", undo_registered=True, undo_owner_request_id=333,
                    redo_entry="0", inhibited_or_active_group=False)
        self.assertIs(current_position(history, tops)["undoable_now"], True)
        self.assertIs(current_position(history, dict(tops, undo_owner_request_id=444))["undoable_now"], False)
        self.assertIs(current_position(history, dict(tops, inhibited_or_active_group=True))["undoable_now"], False)
        redo = dict(tops, undo_entry="0", redo_entry="abcd", redo_registered=True, redo_owner_request_id="333")
        self.assertIs(current_position(history, redo)["redoable_now"], True)
        self.assertEqual(current_position(history, dict(redo, root="fff"))["position"], "different_project_session")
        self.assertIsNone(current_position(history, None)["undoable_now"])

    def test_fold_lookup_is_not_proof_of_every_child(self):
        with txn.deferral() as scope:
            pairs = [self.cc() for _ in range(3)]
            self.assertEqual(self.studio.fold_scope_history(scope)["undo_steps"], 1)
        self.restart()
        h = self.box.journal.history_for(pairs[0]["edit_request_id"])
        hit = self.studio.project_history(request_id=h.fold_id)["request_status"]
        self.assertEqual(hit["history"]["folded_entries"], 3)
        self.assertEqual(hit["history"]["owner_request_id"], h.fold_id)
        self.assertNotIn("retain_request_id", hit["history"])
        self.assertNotEqual(hit["status"], "finalized")

    def test_edit_id_after_restart(self):
        ids = self.cc()
        self.restart()
        self.assertEqual(self.undo(ids["edit_request_id"])["status"], "applied")
        self.assertEqual(self.undo_calls, ["65"])
        self.assertFalse(any(w.startswith("dispatch_command") for w in self.wires))

    def test_retain_id_after_restart(self):
        ids = self.cc()
        self.restart()
        self.assertEqual(self.undo(ids["retain_request_id"])["mutation_request_id"], ids["edit_request_id"])
        self.assertEqual(self.undo_calls, ["65"])

    def test_unregistered_never_claimed(self):
        self.unregistered.add(101)
        ids = self.cc()
        self.restart()
        for field in ("edit_request_id", "retain_request_id"):
            self.assert_no_write(self.undo(ids[field]))

    def test_folded_after_restart(self):
        with txn.deferral() as scope:
            ids = [self.cc() for _ in range(3)]
            self.assertEqual(self.studio.fold_scope_history(scope)["undo_steps"], 1)
        self.restart()
        for pair in ids:
            for key in ("edit_request_id", "retain_request_id"):
                row = self.box.journal.history_for(pair[key])
                self.assertEqual((row.entry, row.fold_size), ("d1", 3))
        r = self.undo(ids[1]["retain_request_id"])
        self.assertEqual(r["folded_entries"], 3)
        self.assertIn("expected_label_hex=", self.wires[-1])
        self.assertEqual(self.undo_calls, ["d1"])
        self.assertEqual(self.undo(ids[0]["edit_request_id"])["status"], "refused")
        self.assertEqual(self.undo_calls, ["d1"])

    def test_later_user_edit(self):
        ids = self.cc()
        self.restart()
        self.top = "feed"
        self.assert_no_write(self.undo(ids["retain_request_id"]))
        self.assertEqual(self.top, "feed")

    def test_project_change(self):
        rid = self.cc()["edit_request_id"]
        self.restart()
        for pid, thread, root in ((102,202,"abc"),(101,204,"abc"),(101,202,"ab1")):
            self.project = host.Project(pid, thread, root, capabilities=CAPS)
            self.assert_no_write(self.undo(rid))

    def test_busy_or_late_edit(self):
        rid = self.cc()["edit_request_id"]
        self.restart()
        for self.fault in ("busy", "late"):
            self.assert_no_write(self.undo(rid))

    def test_large_or_empty_frame(self):
        rid = self.cc()["edit_request_id"]
        self.restart()
        for self.size in (0, 65, 800):
            self.assert_no_write(self.undo(rid))

    def test_no_atomic_support_never_posts_menu(self):
        rid = self.cc()["edit_request_id"]
        self.restart()
        self.project = host.Project(101,202,"abc",capabilities=frozenset({"inspect_project_history_tops"}))
        self.assert_no_write(self.undo(rid))

    def test_corrupt_response_is_not_refusal(self):
        rid = self.cc()["edit_request_id"]
        self.restart()
        self.fault = "ambiguous_failure"
        result = self.undo(rid)
        self.assertEqual(result["status"], "unconfirmed")
        self.assertTrue(result["result_unknown"])
        self.assertFalse(result["automatic_retry_allowed"])

    def test_history_inspection_and_foreign_label(self):
        with txn.deferral() as scope:
            rid = self.cc()["edit_request_id"]
            self.cc()
            self.studio.fold_scope_history(scope)
        self.restart()
        top = self.studio.project_history()
        self.assertTrue(top["step_was_ours"])
        self.assertEqual(top["undo_top"]["entry"], "d1")
        self.assertEqual(top["redo_top"]["entry"], None)
        self.fault = "foreign_label"
        r = self.undo(rid)
        self.assert_no_write(r)
        self.assertFalse(r["step_was_ours"])
        self.assertEqual(r["step_label"], "Manual edit")

    def test_edit_after_guard_sent(self):
        rid = self.cc()["edit_request_id"]
        self.restart()
        self.fault = "during"
        r = self.undo(rid)
        self.assertEqual((r["status"], r["undo_entry"], self.undo_calls), ("refused", "d00d", []))
        self.assertEqual(len([w for w in self.wires if w.startswith("undo_")]), 1)
        self.assertEqual(len([w for w in self.wires if w.startswith("fold_history_entries")]), 1)

    def test_lost_live_pin_after_restart(self):
        rid = self.cc()["edit_request_id"]
        self.restart()
        self.fault = "lost_pin"
        r = self.undo(rid)
        self.assert_no_write(r)
        self.assertEqual(r["reason"], "native_owner_unavailable")
        self.assertNotIn("inspect_project_repeat_parts", " ".join(self.wires))

    def test_address_reused_by_other_client(self):
        rid = self.cc()["edit_request_id"]
        other = mailbox.NativeMailbox(self.path, timeout=.3, journal=RequestJournal(self.path))
        old_box = self.box
        self.seq = 100
        self.box = other
        latest = self.cc()["edit_request_id"]
        self.box = old_box
        self.wires.clear()
        for restart in (False, True):
            if restart:
                self.restart()
            r = self.undo(rid)
            self.assert_no_write(r)
            self.assertEqual(r["reason"], "history_address_reused")
            self.assertEqual(r["current_top"]["edit_request_id"], latest)
        self.assertEqual(self.undo(latest)["status"], "applied")

    def test_unknown_after_submission(self):
        rid = self.cc()["edit_request_id"]
        self.restart()
        self.fault = "unconfirmed"
        r = self.undo(rid)
        self.assertEqual(r["status"], "unconfirmed")
        self.assertFalse(r["automatic_retry_allowed"])
        self.assertNotIn("undid_history_entry", r)
        self.assertEqual(self.undo_calls, ["65"])

    def archive(self, rid, **values):
        archive = self.path / "bridge-results" / f"p101-t202-r{rid}.json"
        archive.parent.mkdir(exist_ok=True)
        self.box.journal.prepare(OriginalRequest(rid,101,202,INSERT,"abc","c2","uncertain"),
                                 archive_path=archive, item_index=1 if values.get("transaction") else None)
        data = {"id":rid, "pid":101, "thread":202, "protocol":1, "ok":True, **values}
        archive.write_text(json.dumps(data), encoding="utf-8")
        self.restart()

    def test_pre_upgrade_archive_transaction(self):
        self.archive(111, transaction=True, state="committed", undo_entries=1,
                     history_entry=self.top, history_label="MCP test [mcp#ab1d.4]")
        self.assertEqual(self.undo(111)["status"], "applied")
        self.assertIn("expected_label_hex=", self.wires[-1])

    def test_pre_upgrade_archive_standalone(self):
        self.archive(121, fold_entry=self.top, fold_entry_registered=True)
        self.assertEqual(self.undo(121)["status"], "applied")

    def test_wrong_archive_envelope(self):
        for i, kw in enumerate((dict(pid=303), dict(thread=404), dict(ok=False), dict(fold_entry_registered=False),
                                dict(project_root_token="abcde"), dict(rolled_back=True))):
            self.archive(501+i, **{"fold_entry":self.top, "fold_entry_registered":True, **kw})
            self.assert_no_write(self.undo(501+i))

    def test_legacy_retain_contract(self):
        self.archive(212)
        archive = self.path / "bridge-results" / "p101-t202-r213.json"
        self.box.journal.prepare(OriginalRequest(213,101,202,RETAIN_INSERT,"abc","c2","uncertain"),
            archive_path=archive, expected={"kind":"retention", "mutation_request_id":"212"})
        with patch("cubase_mcp.core.midi_undo.undo_midi_batch", return_value={"status":"applied"}) as m:
            self.assertEqual(self.undo(212)["request_id_mapped"]["retain_request_id"], "213")
            self.assertEqual(m.call_args.args[3], "213")

    def test_disabled_journal_works_in_process(self):
        self.box = mailbox.NativeMailbox(self.path, timeout=.3)
        self.studio = facade.CubaseStudio(self.box)
        rid = self.cc()["retain_request_id"]
        self.assertEqual(self.undo(rid)["status"], "applied")
        self.assertFalse((self.path / "requests.sqlite3").exists())

    def test_bad_ids(self):
        for rid in ("00", "0", "-47", "18446744073709551616", "null", "one"):
            self.assert_no_write(self.undo(rid))

    def test_invalid_archive_does_not_grant_ownership(self):
        for i, fields in enumerate((dict(state="rolled_back"), dict(undo_entries=2), dict(history_entry="0"),
                                   dict(host_fault={"where":"submitted"}))):
            self.archive(611+i, **{"transaction":True,"state":"committed","undo_entries":1,"history_entry":"ba",**fields})
            self.assert_no_write(self.undo(611+i))

    def test_journal_failure(self):
        with txn.deferral() as scope, patch.object(self.box.journal, "record_history", side_effect=sqlite3.Error):
            ids = self.cc()
            self.assertIn("not saved", scope.history_warning)
        self.assertEqual(self.undo(ids["retain_request_id"])["status"], "applied")

    def offset(self, n=7, op="edit_channel_automation_points"):
        class Studio(facade.CubaseStudio):
            def run(self):
                with self.mailbox.session() as session:
                    host.active_project(session)
                    for _ in range(n):
                        session.call(op, writes=True)
                return {"status":"applied","undo_steps":n}
            automation_edit = audio_event_edit = run
        return server._run(Studio(self.box).run)

    def test_seven_steps(self):
        r = self.offset()
        self.assertEqual((r["pre_fold_undo_steps"], r["undo_steps"]), (7, 1))

    def test_audio_cuts(self):
        r = self.offset(5, "split_audio_event")
        self.assertEqual((r["pre_fold_undo_steps"], r["undo_steps"]), (5, 1))

    def test_no_fold(self):
        self.fault = "no_fold"
        self.assertEqual(self.offset()["undo_steps"], 7)

    def test_interruption(self):
        self.unregistered.update({105,106,107})
        r = self.offset()
        self.assertEqual(r["undo_steps"], 7)
        self.assertIn("user input", r["history_fold"]["skipped"])

    def test_partial_fold(self):
        self.unregistered.add(104)
        self.assertEqual(self.offset()["undo_steps"], 5)

    def test_batch_counts(self):
        steps = [{"result":{"undo_steps":7}},{"items":[{"result":{"undo_steps":2}}]}]
        r = txn.history_report({"steps":steps}, {"ok":True,"folded":True,"undo_steps":1}, txn.DeferralScope(), batch=True)
        self.assertEqual(r["undo_steps"], 1)
        self.assertEqual(r["steps"][0]["result"], {"pre_fold_undo_steps":7})
        self.assertEqual(r["steps"][1]["items"][0]["result"], {"pre_fold_undo_steps":2})


class TestMixedSteps(unittest.TestCase):
    @staticmethod
    def push(rid):
        txn.note_history("edit_channel_automation_points", True,
                         dict(id=rid,ok=True,fold_entry_registered=True,fold_entry=f"{rid:x}"), CAPS)

    @staticmethod
    def fold(scope):
        return txn.fold_result(scope, {"ok":True, "folded":True,"resulting_entry":scope.entries[0]})

    def test_noop_does_not_split(self):
        for noop in (dict(ok=True,no_op=True), dict(ok=True,no_change=True), dict(ok=True,changed=False),
                     dict(ok=True,zero_effect=True), dict(ok=False,submitted=False,submit_count=0)):
            with txn.deferral() as scope:
                self.push(11)
                txn.note_history("example", True, noop, CAPS)
                self.push(12)
                self.assertEqual(scope.entries, ["b","c"])
                self.assertEqual(self.fold(scope)["undo_steps"], 1)

    def test_take_then_registered_writes(self):
        with txn.deferral() as scope:
            txn.note_history("set_fader",True,dict(ok=True,recording=True,
                undo_bracket="unavailable_while_recording", verified_by="content_read_back",receipt_kept=False),CAPS)
            for state in txn._TAKE_STATES:
                txn.note_history("transaction:", True, dict(state=state,undo_entries=0), CAPS)
            self.assertEqual(txn.history_report({"undo_steps":2}, None, scope, batch=True)["undo_steps"],0)
            self.push(21)
            self.push(22)
            self.assertEqual(self.fold(scope)["undo_steps"], 1)

    def test_group_boundary_preserves_prior_steps(self):
        with txn.deferral() as scope:
            self.push(11)
            txn.note_history("transaction:",True,dict(state=txn._TAKE_STATES[0],undo_entries=0), CAPS)
            self.push(21)
            self.push(22)
            self.assertEqual(self.fold(scope)["undo_steps"], 2)

    def test_unsupported_writes_do_not_claim_a_count(self):
        for response in (dict(ok=True), dict(ok=True,submitted=True,nested={"zero_effect":True}),
                         dict(ok=True,submitted=True,changed=False), dict(ok=False,error="interrupted")):
            with txn.deferral() as scope:
                self.push(11)
                txn.note_history("ambiguous", True, response, CAPS)
                self.push(21)
                self.push(22)
                report = txn.history_report({"undo_steps":7}, self.fold(scope), scope)
                self.assertIsNone(report["undo_steps"])
                self.assertEqual(report["pre_fold_undo_steps"],7)
                self.assertIn("no verified", report["history_fold"]["not_folded"])

    def test_multiple_earlier_steps(self):
        with txn.deferral() as scope:
            txn.note_history("transaction:", True, dict(state="committed",undo_entries=3), CAPS)
            self.push(21)
            self.push(22)
            self.assertEqual(self.fold(scope)["undo_steps"],4)


class TestMenuUndo(unittest.TestCase):
    def transition(self, before, after, action="undo", legacy=False):
        class Session:
            capabilities = () if legacy else CAPS
            sent = False
            def call(self, cmd, **kwargs):
                if cmd == "inspect_project_history":
                    return dict(ok=True, undo_entry_present=True, redo_entry_present=self.sent or action=="redo")
                if cmd == "inspect_project_history_tops":
                    if self.sent and after is None:
                        return {"ok":False}
                    undo, redo, root = after if self.sent else before
                    return dict(ok=True, undo_entry=undo, redo_entry=redo, root=root)
                if not cmd.startswith("dispatch_command:Edit|") or self.sent: raise AssertionError(cmd)
                self.sent=True
                return dict(id=1001, ok=True, queued=True)
        with patch.object(transport, "sleep"), patch.object(transport, "monotonic", side_effect=[0.,3.]):
            return transport.dispatch_project_undo_redo(Session(), action)

    def test_matching(self):
        self.assertEqual(self.transition(("a","0","1"), ("b","a","1"))["status"], "applied")
        self.assertEqual(self.transition(("b","a","1"), ("a","0","1"), "redo")["status"], "applied")

    def test_mismatched(self):
        for after in (("1","0","1"), ("b","a","2"), ("a","a","1"), None):
            r = self.transition(("a","0","1"), after)
            self.assertEqual(r["status"], "queued")
            self.assertFalse(r["automatic_retry_allowed"])
        self.assertIn("differently", self.transition(("1","2","1"), ("b","0","1"), "redo")["note"])

    def test_legacy(self):
        self.assertEqual(self.transition(None, None, legacy=True)["status"], "applied")


class TestRecordPersistence(unittest.TestCase):
    def test_actual_process_restart(self):
        import subprocess
        script = """
import sys
sys.path.insert(0,sys.argv[1])
from pathlib import Path
from cubase_mcp.core.request_journal import RequestJournal
from cubase_mcp.core.history_entries import HistoryIndex
idx = HistoryIndex(RequestJournal(Path(sys.argv[2])))
if sys.argv[3]=='write':
    idx.observe('1.2.abc',dict(id=101,pid=1,thread=2,ok=True,fold_entry_registered=True,fold_entry='beef'),None)
    idx.retain('101',dict(id=102,ok=True,pid=1,thread=2,retained=True),None)
else:
    assert idx.lookup('101') == idx.lookup('102')
    assert idx.lookup('102').entry == 'beef'
    assert idx.lookup('103') is None
"""
        with tempfile.TemporaryDirectory() as temp:
            for step in ('write', 'read'):
                subprocess.run([sys.executable, '-B','-c',script,str(Path(facade.__file__).resolve().parents[1]),temp,step],check=True,
                               creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))


if __name__ == "__main__":
    unittest.main(verbosity=2)
