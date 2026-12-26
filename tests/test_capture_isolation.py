"""The private bitmap must not shadow an existing file beside the caller's PNG."""
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest import TestCase
from unittest.mock import patch

from cubase_mcp import facade as api
from cubase_mcp.core import prewrite_refusals as errors


class CaptureIsolation(TestCase):
    def test_existing_neighbor_survives_success_and_failure(self):
        for fail in (False, True):
            with self.subTest(fail=fail), TemporaryDirectory() as directory:
                out = Path(directory) / "take.png"
                neighbor = out.with_suffix(".bmp")
                out.write_bytes(b"old")
                neighbor.write_bytes(b"already here")
                work = []
                def call(command):
                    header, handle, encoded = command.split(":")
                    self.assertEqual(("ui_capture", "abc1"), (header, handle))
                    bmp = Path(bytes.fromhex(encoded).decode("utf-16-be"))
                    self.assertTrue(bmp.is_absolute())
                    self.assertNotEqual(bmp, neighbor)
                    work.append(bmp)
                    bmp.write_bytes(b"synthetic")
                    return {"ok": not fail, "error": "test failed" if fail else None}

                studio = SimpleNamespace(_ui_lane=lambda *args: SimpleNamespace(call=call))
                with (patch.object(api.ui_ops, "windows", return_value=[{"handle":"abc1", "title":"Test"}]),
                      patch.object(api.ui_ops, "encode_capture", return_value=(b"encoded", {}))):
                    if fail:
                        with self.assertRaises(api.BridgeError):
                            api.CubaseStudio.window_capture(studio, window="abc1", path=str(out))
                    else:
                        info, data = api.CubaseStudio.window_capture(studio, window="abc1", path=str(out))
                        self.assertEqual((data, info["bytes"]), (b"encoded", 7))
                self.assertEqual(b"already here", neighbor.read_bytes())
                self.assertEqual(b"old" if fail else b"encoded", out.read_bytes())
                self.assertEqual(1, len(work))
                self.assertFalse(work[0].exists())

    def test_busy_owner_is_not_a_bad_palette_or_part(self):
        for operation, code in (("set_project_track_color", "pending_mutation_before_track_color"),
                                ("split_midi_part", "pending_mutation_before_split")):
            answer = dict(ok=False, error=code, submitted=False, submit_count=0,
                          blocked_by_request_id="14506", blocked_by_kind="independent_record")
            _, hint = errors.refusal_for(operation, answer)
            self.assertIn("project_history(request_id='14506')", hint)
            self.assertNotIn("palette", hint)
            # A real write may not be called a pre-write refusal.
            self.assertIsNone(errors.refusal_for(operation, dict(answer, submit_count=1, submitted=True)))
            _, hint = errors.refusal_for(operation, dict(answer, blocked_by_request_id="other/track"))
            self.assertNotIn("other/track", hint)
