"""Check both the editor result and the receipt consumed by a later batch step."""
from unittest import TestCase
from unittest.mock import Mock, patch

from cubase_mcp.adapters import audio_event_ops as audio
from cubase_mcp.core import aci_errors, receipt_trace
from cubase_mcp.core.host import Project
from cubase_mcp.core.mailbox import BridgeError


class PartialAudioDelete(TestCase):
    def run_case(self, failure, batch=2):
        project = Project(1, 2, "abcd")
        targets = [([0, i], format(i+1, "x")) for i in range(130)]
        self.all_ids = [f"{project.id}.{ref}" for _, ref in targets]
        geometry = [dict(event_id=ref, event_path=path, state_token="1"*64, crossfade_linked=False)
                    for path, ref in targets]
        session = Mock()
        session.call.return_value = dict(ok=True, id=100, two_complete_snapshots_stable=True,
                                        all_Audio_events=geometry, observed_Audio_events=len(geometry))
        self.sent = []

        def write(s, p, wire, *args):
            keys = [r.split(",")[0] for r in wire.split("targets=")[1].split("|")]
            self.sent.append([f"{project.id}.{ref}" for ref in keys])
            index = len(self.sent)
            action = failure if index == batch else None
            rid = 100 + index
            if action == "unknown":
                raise BridgeError("reply lost", outcome="unknown", request_id=rid)
            if action == "refused":
                return dict(id=rid, ok=False, submitted=False, receipt_preserved=False, error="stale"), None
            result = dict(id=rid, ok=True, submitted=True, effect_verified=True, native_history_owned=True,
                          deleted_event_refs=keys, after=dict(target_events=[
                              dict(event_ref=ref, present=False) for ref in keys]),
                          owned_entry="ad", audio_delete_request_id=rid)
            retained = action != "retain"
            return result, dict(id=200+index, ok=retained, receipt_released=retained,
                                receipt_preserved=not retained)

        with patch.object(audio, "_p0_write", side_effect=write):
            out = audio.delete_audio_events(session, project, targets)
        session.call.assert_called_once()
        self.assertGreater(len(self.all_ids), sum(map(len, self.sent)))
        self.assertEqual(batch, len(self.sent))
        self.assertTrue(set(out["not_sent_event_ids"]).isdisjoint(out["deleted_event_ids"]))
        return out

    def test_refused_group_does_not_erase_previous_deletions(self):
        out = self.run_case("refused")
        self.assertEqual("partial", out["status"])
        self.assertEqual("not_submitted", out["failed_batch_outcome"])
        self.assertEqual(self.sent[0], out["deleted_event_ids"])
        self.assertEqual(self.all_ids, self.sent[0] + out["not_sent_event_ids"])
        self.assertFalse(out["automatic_retry_allowed"])
        self.assertFalse(aci_errors.receipt(out).hold)

    def test_first_refusal_leaves_the_entire_input(self):
        out = self.run_case("refused", batch=1)
        self.assertEqual("not_submitted", out["outcome"])
        self.assertEqual([], out["deleted_event_ids"])
        self.assertEqual(self.all_ids, out["not_sent_event_ids"])

    def test_unknown_group_belongs_to_neither_confirmed_nor_unsent(self):
        out = self.run_case("unknown")
        self.assertEqual(self.sent[0], out["deleted_event_ids"])
        self.assertEqual(self.sent[1], out["failed_batch"]["events"])
        self.assertEqual(self.all_ids, self.sent[0] + self.sent[1] + out["not_sent_event_ids"])
        self.assertTrue(out["result_unknown"])
        self.assertTrue(aci_errors.receipt(out).hold)
        self.assertFalse(out["automatic_retry_allowed"])
        self.assertEqual("102", receipt_trace.summary(out)["request_id"])

    def test_retain_failure_keeps_real_deletion_and_its_two_ids(self):
        out = self.run_case("retain")
        self.assertEqual("retain", out["failed_batch"]["stage"])
        self.assertEqual(self.sent[0] + self.sent[1], out["deleted_event_ids"])
        self.assertEqual(self.all_ids, out["deleted_event_ids"] + out["not_sent_event_ids"])
        self.assertTrue(out["receipt_pending"])
        self.assertTrue(aci_errors.receipt(out).hold)
        trace = receipt_trace.summary(out)
        self.assertEqual("102", trace["request_id"])
        self.assertEqual("202", trace["retain_request_id"])
        self.assertTrue({"101", "201"}.issubset(trace["batch_requests"]))
