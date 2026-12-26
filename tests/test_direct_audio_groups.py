"""Direct gain + mute groups share a host submission. The request still identifies every event."""
import unittest
from unittest.mock import Mock, patch

from cubase_mcp.adapters import audio_event_ops as audio
from cubase_mcp.core.host import Project, _bridge_capabilities
from cubase_mcp.core.mailbox import BridgeError

FLAG = "audio_property_groups_v1"
P = Project(123, 456, "bb", capabilities=frozenset({FLAG}))


def state(ref, muted=True):
    return dict(event_ref=ref, state_token=ref[-1] * 64, muted=muted, gain_db=-4.5, gain_silent=False)


def write(refs):
    return (dict(ok=True, id=37, audio_properties_request_id=37, submitted=True, effect_verified=True,
                 receipt_preserved=True, owned_entry="a4", native_history_owned=True,
                 events=list(map(state, refs)), changes=[True] * len(refs), transaction_request_id=93),
            dict(ok=True, id=93, receipt_released=True))


class DirectGroup(unittest.TestCase):
    def setUp(self):
        self.call = Mock()
        self.refs = ["b4", "f0", "a3"]
        self.call.call.return_value = dict(ok=True, events=list(map(state, self.refs)))

    def run_group(self, callback, **kwargs):
        with patch.object(audio, "_p0_write", side_effect=callback) as submit:
            out = audio.edit_audio_events_many(self.call, P, self.refs, **kwargs)
            self.assertEqual(submit.call_count, 1)
        return out

    def test_only_advertised_capability(self):
        ext = dict(diagnostic_operations=["edit_audio_event_properties"])
        self.assertNotIn(FLAG, _bridge_capabilities(ext))
        self.assertNotIn(FLAG, _bridge_capabilities({FLAG:True, "diagnostic_operations":[]}))
        self.assertIn(FLAG, _bridge_capabilities({FLAG:True, **ext}))

    def test_one_aggregate_and_order(self):
        def grouped(session, project, wire, *args):
            self.assertIn(":event_id=b4:gain_db=-4.5:muted=1:token=" + "4"*64, wire)
            self.assertTrue(wire.endswith(":peers=f0." + "0"*64 + ",a3." + "3"*64))
            out, kept = write(self.refs)
            out["changes"][1] = False
            return out, kept
        result = self.run_group(grouped, gain_db=-4.5, muted=True)
        self.call.call.assert_called_once()
        self.assertTrue(self.call.call.call_args.args[0].endswith(":event_id=b4:peers=f0,a3"))
        self.assertEqual((result["status"],result["applied_count"], result["modified_count"],
                          result["unchanged_count"]), ("applied", 3, 2, 1))
        for i, row in enumerate(result["events"]):
            self.assertEqual(row["event_id"], f"{P.id}.{self.refs[i]}")
            self.assertEqual(row["request_id"], "37")
            self.assertEqual(row["transaction_request_id"], "93")
            self.assertEqual(row["after"], dict(gain_db=-4.5, muted=True))

    def test_noop_no_second_retain(self):
        self.call.call.return_value["events"][1]["state_token"] = "7"*64
        out = self.run_group(lambda *_: (dict(ok=True, id=29, changes=[False]*3, changed=False,
                                submitted=False, effect_verified=True, events=list(map(state, self.refs))),None),
                             muted=True)
        self.assertEqual(out["status"], "no_change")
        self.assertEqual(out["unchanged_count"],3)
        self.call.call.assert_called_once()

    def test_refusal_has_no_second_attempt(self):
        out = self.run_group(lambda *_: (dict(id=34, ok=False, submitted=False, error="stale"),None), muted=False)
        self.assertEqual(out["status"], "refused")
        self.assertEqual(out["events"][2]["error"], "stale")
        self.call.call.assert_called_once()

    def test_malformed_or_unknown_reply_is_not_a_verified_row(self):
        for fragment in (dict(events=[]), dict(changes=[0, 1, 1]), dict(changes=[False]*3),
                         dict(transaction_outcome_unknown=True), dict(events=list(map(state, self.refs[::-1])))):
            with self.subTest(fragment=fragment):
                data, kept = write(self.refs)
                data.update(fragment)
                out = self.run_group(lambda *_: (data, kept), gain_db=-4.5)
                self.assertEqual(out["status"], "incomplete")
                self.assertIs(out["automatic_retry_allowed"], False)
                self.assertIs(out["result_unknown"],True)
                self.assertEqual(out["applied_count"],0)

    def test_incomplete_inspection_never_submits(self):
        for rows in ([], list(map(state, self.refs[::-1])), [{**state(q),"state_token":"bad"} for q in self.refs]):
            self.call.call.return_value["events"] = rows
            with patch.object(audio, "_p0_write") as submit, self.assertRaises(BridgeError):
                audio.edit_audio_events_many(self.call,P,self.refs,muted=True)
            submit.assert_not_called()

    def test_page_boundary_and_stop_after_lost_retain(self):
        refs = [f"{v:x}" for v in range(1, audio.txn.MAX_ITEMS+2)]
        self.call.call.side_effect = [dict(ok=True, events=list(map(state, page))) for page in (refs[:-2],refs[-2:])]
        with patch.object(audio, "_p0_write", return_value=(write(refs[:-2])[0], {"ok":False, "id":90})) as submit:
            out = audio.edit_audio_events_many(self.call,P,refs,muted=True)
        self.assertEqual(out["status"],"incomplete")
        submit.assert_called_once()
        self.assertIs(out["events"][0]["receipt_pending"],True)
        self.assertEqual([r["status"] for r in out["events"][-2:]],["not_run"]*2)
        self.assertEqual(self.call.call.call_count, 2)

    def test_unknown_submission_never_undone(self):
        out = self.run_group(BridgeError("late", outcome="result_unknown",request_id=42), muted=True)
        self.assertIs(out["result_unknown"],True)
        self.assertEqual(out["events"][0]["request_id"],"42")
        self.call.call.assert_called_once()

    def test_old_bridge_and_children_keep_legacy_wires(self):
        for project, refs in ((Project(123,456,"bb"), self.refs), (P, ["cc.b4","f0"])):
            self.call.call.side_effect = BridgeError("capture")
            with self.assertRaises(BridgeError):
                audio.edit_audio_events_many(self.call, project, refs, muted=True)
            self.assertNotIn("peers=", self.call.call.call_args.args[0])
