"""Development checks only. No tool dispatch, user mailbox, or native generation."""
import copy
import re
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

CHECKOUT = Path(__file__).resolve().parents[1]
with patch.object(sys, "path", [str(CHECKOUT / "scripts"), *sys.path]):
    import check_contracts as check


class ContractInventory(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.expected = check.load(check.BASELINE)
        cls.current = check.collect(CHECKOUT)

    def test_complete_reviewed_inventory(self):
        self.assertEqual([], list(check.reviewed(self.expected, self.current)))

    def test_effectful_modes_are_not_read_only(self):
        # Meter audition can locate, play and stop. Captures can replace an explicit PNG.
        tools = self.current["tools"]
        for tool, access in {"mixer_meters_read": "write", "cubase_window_capture": "destructive",
                             "mixer_read": "read", "transport_read": "read", "media_preview": "idempotent",
                             "media_search": "read"}.items():
            self.assertEqual(access, tools[tool]["access"], tool)

    def test_lost_rows_identify_the_specific_path(self):
        for tool, key, value in (
            ("project_history", None, None),
            ("project_select", "fields", "audio_events"),
            ("automation_edit", "fields", "edits[].point_id"),
            ("midi_add_notes", "accepted_fields", "notes[].start.project_tick"),
            ("cubase_batch", "fields", "steps[].fields[]"),
            ("synth_patch", "job_actions", "init"),
            ("cubase_window_capture", "profiles", "maintenance"),
            ("mixer_read", "background", "core"),
            ("audio_event_edit", "tool_aliases", "audio_event_duplicate"),
            ("plugin_slot_control", "arg_aliases", "kind"),
        ):
            with self.subTest(tool=tool, key=key, value=value):
                old = copy.deepcopy(self.expected)
                if key is None:
                    del old["tools"][tool]
                else:
                    collection = old["tools"][tool][key]
                    if isinstance(collection, list):
                        collection.remove(value)
                    else:
                        del collection[value]
                issues = list(check.reviewed(old, self.current))
                path = ".".join(x for x in ("tools", tool, key, value) if x)
                self.assertIn(f"{path} missing from inventory", issues)

    def test_owner_and_status_cannot_be_lost_even_if_every_name_matches(self):
        for field, invalid in (("owner", ""), ("owner", "unknown"), ("status", None), ("status", "live")):
            with self.subTest(field=field, invalid=invalid):
                old = copy.deepcopy(self.expected)
                old["tools"]["midi_add_notes"][field] = invalid
                issues = list(check.reviewed(old, self.current))
                self.assertIn(f"midi_add_notes missing or unknown {field}", issues)

    def test_changed_actions_and_classifications_are_named(self):
        current = copy.deepcopy(self.current)
        for tool, field, choice in (
            ("audio_event_edit", "action", "remove_crossfade"),
            ("plugin_slot_control", "action", "restore_order"),
            ("instrument_preset_load", "action", "restore_snapshot"),
            ("channel_strip_edit", "action", "replace_module"),
            ("undo_edit", "scope", "mixer_redo"),
            ("midi_edit_lane_points", "edits[].curve_shape", "bezier"),
            ("cubase_batch", "receipt", "summary"),
        ):
            with self.subTest(tool=tool, choice=choice):
                options = current["tools"][tool]["choices"][field]
                options[options.index(choice)] = "accidental_rename"
                issues = list(check.reviewed(self.expected, current))
                path = f"tools.{tool}.choices.{field}"
                self.assertIn(f"{path}.{choice} missing from source", issues)
                self.assertIn(f"{path}.accidental_rename missing from inventory", issues)
        current["tools"]["mixer_edit"]["access"] = "read"
        current["tools"]["automation_edit"]["batch"] = False
        current["native"]["read_batch"].remove("transport_status")
        del current["native"]["extensions"]["mixer_serial_groups_v1"]
        issues = "\n".join(check.reviewed(self.expected, current))
        for path in ("tools.mixer_edit.access", "tools.automation_edit.batch",
                     "native.read_batch.transport_status", "native.extensions.mixer_serial_groups_v1"):
            self.assertIn(path, issues)

    def test_full_catalog_when_shipped(self):
        path = CHECKOUT / "docs" / "tools.full.json"
        if not path.exists() and not (CHECKOUT / "scripts" / "catalog.py").is_file():
            self.skipTest("Development tree without a published tools/list catalog")
        docs = check.documented(check.load(path))
        self.assertEqual([], list(check.differences(docs, check.full_catalog(self.current), "catalog")))

        # A client or human may follow the reference table before examining a schema.
        # Keep side-effect hints and the first profile that exposes a tool in sync.
        reference = path.with_name("TOOLS.md").read_text(encoding="utf-8")
        rows = {}
        for line in reference.splitlines():
            row = re.match(r"^\s*\|\s*`(\w+)`\s*\|\s*`(core|full|maintenance)`\s*\|\s*(Yes|—)\s*\|", line)
            if row:
                self.assertNotIn(row[1], rows, "Duplicate tool in docs/TOOLS.md")
                rows[row[1]] = (row[2], row[3] == "Yes")
        expected = {key: (next(p for p in check.PROFILES if p in tool["profiles"]), tool["access"] == "read")
                    for key, tool in self.current["tools"].items()}
        self.assertEqual(set(expected), set(rows))
        for key, value in expected.items():
            self.assertEqual(value, rows[key], f"docs/TOOLS.md profile or read-only hint for {key}")


class ExtractorTests(unittest.TestCase):
    def test_missing_or_conflicting_access_is_not_assumed_to_be_safe(self):
        for hints in ({}, {"readOnlyHint": True, "destructiveHint": True}):
            with self.assertRaises(ValueError):
                check.access(hints)

    def test_inline_and_shared_nested_definitions_have_the_same_semantics(self):
        action = {"anyOf": [{"type": "null"}, {"enum": ["copy", "clear"], "type": "string"}]}
        obj = {"properties": {"action": action, "point_id": {"type": "integer"}}, "required": ["point_id"]}
        ref = {"$ref": "#/$defs/MyItem"}
        root = {"$defs": {"MyItem": obj}, "properties": {
            "steps": {"items": {"oneOf": [ref, {"type": "null"}]}, "type": "array"},
            "draft": {"allOf": [ref]},
        }}
        before = check.shape(root)
        self.assertEqual("integer!", before["fields"]["steps[].point_id"])
        self.assertEqual(["clear", "copy"], before["choices"]["draft.action"])
        root["properties"]["steps"]["items"] = copy.deepcopy(obj)
        obj["properties"]["action"]["anyOf"][1]["enum"].reverse()
        obj["description"] = "Edited help text"
        self.assertEqual(before, check.shape(root))
        del obj["properties"]["point_id"]
        self.assertEqual(["fields.draft.point_id missing from source"],
                         list(check.differences(before, check.shape(root))))

    def test_registry_disagreement_names_the_missing_read(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / "core").mkdir()
            (folder / "bridge-read-only-ops.inc").write_text(
                'static const char* const kReadOnlyOps[] = {"a", "b"};', encoding="utf-8")
            (folder / "core/read_only_ops.json").write_text('{"ops":["a"]}', encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "disagreement.*'b'"):
                check.registry(folder, folder)

    def test_duplicate_rows_or_unknown_references_cannot_silently_disappear(self):
        with self.assertRaisesRegex(ValueError, "duplicate"):
            check.documented([{"name": "same"}, {"name": "same"}])
        with self.assertRaisesRegex(ValueError, "recursive ref"):
            check.shape({"$ref": "#/$defs/X", "$defs": {"X": {"$ref": "#/$defs/X"}}})
