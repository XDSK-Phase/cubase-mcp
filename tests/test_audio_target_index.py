"""Bulk edit, cleanup and delete share the same project-scoped ID lookup semantics."""
import unittest

from cubase_mcp.core.host import Project
from cubase_mcp.core.mailbox import BridgeError
from cubase_mcp.facade import CubaseStudio


class Counted(list):
    scans = 0

    def __iter__(self):
        self.scans += 1
        return super().__iter__()


class TargetIndex(unittest.TestCase):
    def setUp(self):
        self.p = Project(100, 200, "aa")
        self.rows = Counted({"event_ref": f"{i:x}", "event_path": [i % 13, i], "name": f"Event{i}"}
                            for i in range(1, 1201))
        self.prefix = self.p.id + "."

    def test_one_pass_keeps_order_and_repetitions(self):
        by_ref = CubaseStudio._audio_events_by_ref(self.rows)
        for i in [*range(1200, 0, -1), 18, 18, 99]:
            ref = f"{i:x}"
            self.assertEqual(CubaseStudio._match_audio_event(self.p, self.prefix + ref, self.rows, by_ref=by_ref),
                             ([i % 13, i], ref))
        self.assertEqual(self.rows.scans, 1)

    def test_snapshot_does_not_leak_paths(self):
        self.rows.append(dict(event_ref="1", event_path=[4, 5], name="Other"))
        by_ref = CubaseStudio._audio_events_by_ref(self.rows)
        self.assertEqual(by_ref["1"]["event_path"], [1, 1])
        rows = self.rows[1:]
        self.assertEqual(CubaseStudio._match_audio_event(self.p, self.prefix+"1", rows,
                         by_ref=CubaseStudio._audio_events_by_ref(rows)), ([4, 5], "1"))

    def test_identical_name_ambiguity_and_stale_id_diagnostics(self):
        self.rows.append(dict(event_ref="fff", event_path=[7, 8], name="Event1"))
        by_ref = CubaseStudio._audio_events_by_ref(self.rows)
        def observe(key, **kw):
            try:
                return CubaseStudio._match_audio_event(self.p, key, self.rows, **kw)
            except (ValueError, BridgeError) as exc:
                return type(exc), str(exc)
        for key in ("Event1", "event1", "EVENT2", self.prefix + "fff", "100.201.aa.1", self.prefix+"aaa"):
            self.assertEqual(observe(key), observe(key, by_ref=by_ref))
        self.assertEqual(observe("Event1", by_ref=by_ref)[0], ValueError)
        self.assertEqual(observe("100.201.aa.1", by_ref=by_ref)[0], BridgeError)
