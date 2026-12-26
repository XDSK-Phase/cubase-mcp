"""Reproducible first-use cases without reading the user's library or starting a host."""
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
from types import SimpleNamespace as NS
import unittest
from unittest.mock import patch
from xml.etree import ElementTree

from pydantic import TypeAdapter, ValidationError
from cubase_mcp import facade
from cubase_mcp.adapters.export_ops import ExportBitDepth
from cubase_mcp.core import plugins, midi_fast, wav_levels


class SearchFamilies(unittest.TestCase):
    def setUp(self):
        path = Path(self.enterContext(TemporaryDirectory()))
        fixture = path / "Mock.vst3"
        fixture.touch()
        rows = [("Bass Kit", "Instrument"), ("Bass", "Fx"), ("Bass Lead", "Instrument|Fx"),
                ("Utility", "Fx"), ("HALion Example", "Instrument"), ("Hidden", "Analysis")]
        cache = ElementTree.Element("cache")
        plug = ElementTree.SubElement(cache, "plugin")
        ElementTree.SubElement(plug, "path").text = str(fixture)
        for i, (name, kind) in enumerate(rows, 1):
            r = ElementTree.SubElement(plug, "class")
            for k, v in dict(name=name, category="Audio Module Class", vendor="Vendor",
                             subCategories=kind, cid=f"{i:032X}").items():
                ElementTree.SubElement(r, k).text = v
        self.scan = self.enterContext(patch.object(plugins, "_scan_file",
                side_effect=lambda f, **kw: cache if f.name == "vst3plugins.xml" else ElementTree.Element("data")))
        self.enterContext(patch.object(plugins, "_builtin_effects", return_value=[]))

    def test_no_kind_finds_an_instrument_with_one_cache_scan(self):
        r = facade.CubaseStudio.plugins_search(None, query="HALion")
        self.assertTrue(r["instruments"][0]["loads_empty_program"])
        self.assertEqual(r["effects"], [])
        self.assertEqual(self.scan.call_count, 2)  # scan + blocklist

    def test_union_paging_preserves_load_candidates(self):
        f = facade.CubaseStudio.plugins_search
        r = f(None, query="Bass", limit=1)
        self.assertEqual(r["effects"][0]["name"], "Bass")
        self.assertEqual((r["total_matches"], r["next_offset"]), (3, 1))
        tail = f(None, "both", "Bass", offset=1, limit=2)
        self.assertIsNone(tail["next_offset"])
        self.assertEqual(tail["instruments"], f(None, "instrument", "Bass")["instruments"])
        self.assertEqual(f(None, "effect", "Bass")["effects"], r["effects"])
        self.assertEqual(f(None, query="Hidden")["total_matches"], 0)
        self.assertTrue(all(x["load_candidate"] for x in tail["instruments"]))


class EditedRows(unittest.TestCase):
    def edit(self, status):
        reply = dict(part_id="P", status=status, requests=[], native_path="edit_midi_part_events")
        with patch.object(midi_fast.midi_caps, "engine52", return_value=True), \
             patch.object(midi_fast.mpe, "edit_part_events", return_value=reply) as call:
            data = midi_fast.planned_note_ticks(None, NS(project=None), [
                        ("e1", 64, 77, 1920, 2160, 1880, 0), ("e2", None, None, None, 2222, 2050)])
            call.assert_called_once()
            return data

    def test_changed_rows_have_exact_applied_fields(self):
        r = self.edit("applied")
        self.assertEqual(r["changed"], [
            dict(id="e1", pitch=64, velocity=77, start_tick=1920, end_tick=2160, duration_ticks=240, release_velocity=0),
            dict(id="e2", end_tick=2222, duration_ticks=172)])
        self.assertEqual(r["values_source"], "native_verified_edit_rows")

    def test_incomplete_never_echoes_requested_data_as_verified(self):
        r = self.edit("incomplete")
        self.assertFalse(r["changed"])
        self.assertNotIn("values_source", r)


class PrintPreview(unittest.TestCase):
    def test_native_depths(self):
        m = TypeAdapter(ExportBitDepth)
        for depth in (16, 24, 32, "16", "24", "32", "32f", "64f"):
            self.assertEqual(m.validate_python(depth), depth)
        for bad in (True, 16.2, 8, 64, "64", "wav"):
            with self.assertRaises(ValidationError):
                m.validate_python(bad)

    def measure(self, left, right, width, code=1, n=8000):
        p = Path(self.enterContext(TemporaryDirectory()))/"print.raw"
        p.write_bytes((left + right) * n)
        return wav_levels.export_levels(p, {"frames": n, "sample_rate": 8000, "data_bytes": 2*width*n,
                "align": 2*width, "channels": 2, "data_offset": 0, "bits_per_sample": width*8, "code": code})

    def test_peak_and_tail_do_not_sum_anti_phase_channels(self):
        for width in (1, 2, 3, 4):
            def half(sign):
                return (sign * 2**(width*8-2) + (128 if width == 1 else 0)).to_bytes(width, "little", signed=width>1)
            r = self.measure(half(1), half(-1), width, n=56037)
            self.assertEqual(r["tail_frames"], 2000)
            self.assertAlmostEqual(r["tail_rms_dbfs"], -6.021, places=3)
            self.assertAlmostEqual(r["sample_peak_dbfs"], -6.021, places=3)

    def test_float_long_print_does_not_claim_a_full_peak(self):
        for code, width in (("f", 4), ("d", 8)):
            r = self.measure(struct.pack("<"+code, .25), struct.pack("<"+code, -.25), width, 3, n=248000)
            self.assertAlmostEqual(r["tail_rms_dbfs"], -12.041, places=3)
            self.assertNotIn("sample_peak_dbfs", r)

    def test_digital_silence_is_distinct_from_a_missing_measurement(self):
        r = self.measure(bytes(3), bytes(3), 3, n=343)
        self.assertIsNone(r["tail_rms_dbfs"])
        self.assertIsNone(r["sample_peak_dbfs"])
        self.assertEqual(r["tail_frames"], 343)
