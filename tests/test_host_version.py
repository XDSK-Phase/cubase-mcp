"""A failed version measurement is different from a known unsupported image."""
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest import TestCase
from unittest.mock import Mock, patch

from cubase_mcp.adapters import host_version as version
from cubase_mcp.adapters.host_lifecycle import launch_cubase_host


class HostDiagnostic(TestCase):
    def test_identity_only_on_evidence_and_file_changes_invalidate_cache(self):
        with TemporaryDirectory() as tmp:
            path = Path(tmp) / "Cubase15.exe"
            with patch.object(version, "_image", return_value=path), patch.object(
                    version, "_version", return_value="15.0.30.287"):
                self.assertFalse(version.disconnected_image([21, 22]))
                self.assertFalse(version.disconnected_image([21]))
                path.write_bytes(b"test fixture")
                first = version.disconnected_image([21])
                self.assertFalse(first["host_image"]["matches"])
                self.assertIn("15.0.30.287", version.mismatch_hint(first))
                path.write_bytes(b"second fixture")
                second = version.disconnected_image([21])
                self.assertNotEqual(first["host_image"]["sha256"], second["host_image"]["sha256"])
                with patch.object(version, "EXPECTED_SHA256", second["host_image"]["sha256"]):
                    self.assertIsNone(version.mismatch_hint(version.disconnected_image([21])))
                with patch.object(version, "_digest", side_effect=OSError):
                    self.assertEqual(version.disconnected_image([21]), {})

    def test_unrelated_process_not_hashed(self):
        with patch.object(version, "_image", return_value=Path("another.exe")), patch.object(version, "_digest") as d:
            self.assertFalse(version.disconnected_image([4]))
            d.assert_not_called()

    def test_existing_mismatch_returns_original_evidence_without_duplicate_launch(self):
        probe = Mock(return_value={"connected": False, "reason": "unsupported_host_image",
                                   "host_image": {"matches": False}, "retryable": False})
        spawn, opener = Mock(), Mock()
        result = launch_cubase_host(probe_status=probe, open_project=opener, _find_exe=lambda _: Path("Cubase15.exe"),
                                    _list_pids=lambda _: [21], _spawn=spawn, _sleep=lambda _: self.fail("busy loop"))
        self.assertEqual((result["status"], result["launched"]), ("unsupported_host_image", False))
        self.assertFalse(result["host_image"]["matches"])
        self.assertEqual(probe.call_count, 1)
        spawn.assert_not_called()
        opener.assert_not_called()
