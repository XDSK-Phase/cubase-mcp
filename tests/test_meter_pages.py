"""No synthetic 'silent' verdict for a quiet channel, partial page or missing meter."""
import wave
from contextlib import contextmanager
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace as NS
from unittest import TestCase
from unittest.mock import patch

from cubase_mcp import facade as api
from cubase_mcp.core import loudness
from cubase_mcp.core.mailbox import BridgeError


def raw(ch, live=True):
    return dict(track_id=ch, channel=ch, name=ch, availability="live" if live else "missing",
                clip=False, peak_db=-18.0 if live else None, level_db=-20.0 if live else None)


class Page(TestCase):
    def test_measured_and_missing(self):
        data = dict(channel_count=47, channels=[raw(1),raw(2,False)])
        for r in (data, {"channel_meters":data}, api.compact_meters(data)):
            api._meter_coverage(r, None, 33, 8)
            self.assertEqual((47,2,1,35),tuple(r[k] for k in
                               ("channel_count","returned_count","unavailable_count","next_offset")))
        r = api.compact_meters(data)
        api._meter_coverage(r,"selected",0,1)
        self.assertIsNone(r["next_offset"])
        self.assertNotIn("offset",r)

    def test_changing_rows_do_not_claim_a_complete_page(self):
        samples = [api.compact_meters(dict(channel_count=47,channels=[raw(ch)])) for ch in (1,2)]
        report = api.audition_summary(samples)
        api._meter_coverage(report,None,0,1)
        self.assertTrue(report["channel_set_changed"])
        self.assertIn("page_note",report)
        self.assertIsNone(report["next_offset"])

    def test_last_page_and_empty_query(self):
        for rows in ([raw(13)], []):
            sample = api.compact_meters(dict(channel_count=47, channels=rows))
            out = api.audition_summary([sample])
            api._meter_coverage(out,None,46,1)
            self.assertEqual(len(rows),out["returned_count"])
            self.assertIsNone(out["next_offset"])

    def setup_sampling(self,ids):
        self.active=[]
        @contextmanager
        def session():
            self.assertFalse(self.active)
            self.active.append("locked")
            try:
                yield object()
            finally:
                self.active.pop()
        def wait(_):
            self.assertFalse(self.active, "a second client must be free during meter intervals")
        def meter(*args,**kw):
            self.assertEqual(["locked"],self.active)
            return dict(channel_count=1,channels=[raw("7")])
        self.enterContext(patch.object(api,"active_project",side_effect=[NS(id=x) for x in ids]))
        self.wait=self.enterContext(patch.object(api.time,"sleep",side_effect=wait))
        self.read=self.enterContext(patch.object(api,"read_mixer_channel_meters",side_effect=meter))
        return NS(mailbox=NS(session=session))

    def test_release_between_samples_and_reprime_only_when_needed(self):
        h=self.setup_sampling(["A","A","A"])
        o=api.CubaseStudio._mixer_meters_full(h,"channels",samples=3,sample_interval_ms=200)
        self.assertEqual(1,len(o["channels"]))
        self.assertEqual(2,self.wait.call_count)
        self.assertEqual(4,self.read.call_count)
        self.assertFalse(self.active)

    def test_changed_project_stops_observation_before_second_read(self):
        h=self.setup_sampling(["A","B"])
        with self.assertRaisesRegex(BridgeError,"project changed"):
            api.CubaseStudio._mixer_meters_full(h,"channels",samples=2,sample_interval_ms=600)
        self.assertEqual(2,self.read.call_count)
        self.assertFalse(self.active)

    def test_digital_silence_versus_unmeasurable_loudness(self):
        with TemporaryDirectory() as root:
            for sample,frames,reason in ((0,48000,"digital_silence"),(1,48000,"below_absolute_gate"),
                                         (500,480,"insufficient_duration"),(650,48000,None)):
                path=Path(root)/"level.wav"
                with wave.open(str(path),"wb") as f:
                    f.setnchannels(1)
                    f.setsampwidth(2)
                    f.setframerate(48000)
                    frame=sample.to_bytes(2,"little",signed=True)+(-sample).to_bytes(2,"little",signed=True)
                    f.writeframes(frame*(frames//2))
                r=loudness.analyze_wav(path)
                self.assertEqual(sample==0,r["silent"])
                self.assertEqual(sample==0,r["sample_peak_dbfs"] is None)
                self.assertEqual(reason,r.get("loudness_unavailable"))
