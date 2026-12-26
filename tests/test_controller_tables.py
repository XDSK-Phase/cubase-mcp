"""Controller metadata holes, ambiguous IDs and parameter-name resolution (offline)."""
from types import SimpleNamespace
from unittest import TestCase
from unittest.mock import patch

from cubase_mcp.core import param_display
from cubase_mcp.core.host import Project
from cubase_mcp.adapters import plugin_ops as p
from cubase_mcp.facade import _resolve_parameter_refs, resolve_parameter_name

P = Project(19,21,"ab",capabilities=frozenset({"inspect_insert_rack_instances","reconcile_insert_slot_move",
         "plugin_target_identity_v1", "set_instrument_parameter"}))
C = P.id+".b-5"
PLUG = C+".insert.1.ac.ef"
class Session:
    def __init__(self,*returns):
        self.calls=[]
        self.responses=list(returns)

    def call(self,wire,**kwargs):
        self.calls.append(wire)
        row=self.responses.pop(0)
        if isinstance(row,Exception):
            raise row
        return dict(row)


def metadata(count=42, offset=0, limit=40, broken=(13,), duplicate=False):
    rows=[]
    for i in range(offset,min(offset+limit,count)):
        row=dict(sdk_index=i,published_parameter_readable=i not in broken)
        if i not in broken:
            row.update(parameter_id=0 if duplicate and i in (1,256) else i,
                       normalized=0.125,step_count=0,title_complete=True,title=f"Knob{i}",
                       read_only=False,can_automate=True,hidden=False)
        rows.append(row)
    ctx=dict(node_identity_token="ac",controller_identity_token="ef",reported_parameter_count=count,
             pid=P.pid,project_root_token=P.root,track_id="b-5",section="Inserts",slot=1,child=0)
    return dict(id=431,ok=True,context=ctx,offset=offset,reported_parameter_count=count,parameters=rows,
                has_more=offset+limit<count,read_only_project=True,metadata_only=True,section="Inserts",slot=1,child=0,
                controlled_page_state_unchanged=True,project_root_unchanged=True)



class ControllerTables(TestCase):
    def setUp(self):
        p.forget_published()
        patcher = patch.object(param_display, "unit_names", return_value={})
        patcher.start()
        self.addCleanup(patcher.stop)
        self.addCleanup(p.forget_published)

    def listing(self, *pages, plugin=PLUG, wanted=None):
        if ".instrument." in plugin:
            for page in pages:
                page.update(section="Instrument", slot=0)
                page["context"].update(section="Instrument", slot=0,
                                       controller_source="formal_Instrument_receiver_standard_IEditController")
        session = Session(*pages)
        table = p._published_parameters(session, P, plugin, wanted)
        self.assertIsNotNone(table)
        self.assertFalse(session.responses)
        return table

    def test_bad_row_does_not_change_indices_or_cancel_other_writes(self):
        t = self.listing(metadata(40))
        self.assertEqual((len(t), t.holes, t[14]["index"]), (39, [13], 14))
        self.assertEqual(resolve_parameter_name("Knob14", t), (14, "Knob14"))
        self.assertIsNone(p.parameter_ids_error([14], t))
        self.assertIn("partial_controller_table", p.parameter_ids_error([13], t))
        self.assertNotIn(PLUG, p._PUBLISHED_CACHE)
        # A missing full name must not fall through to an arbitrary substring of a different knob.
        t[17]["title"] = "Knob13 Width"
        with self.assertRaisesRegex(ValueError, "partial_controller_table"):
            resolve_parameter_name("Knob13", t)

    def test_all_bad_on_first_page_still_reaches_second_page(self):
        t = self.listing(metadata(261, limit=256, broken=range(256)), metadata(261, offset=256))
        self.assertEqual((len(t), len(t.holes)), (5, 256))
        self.assertEqual(resolve_parameter_name("Knob259", t), (259, "Knob259"))
        t = self.listing(metadata(40, broken=range(40)))
        self.assertTrue(t)
        self.assertIn("partial_controller_table", p.parameter_ids_error([1], t))
        with self.assertRaisesRegex(ValueError, "partial_controller_table"):
            _resolve_parameter_refs([SimpleNamespace(parameter_id="Knob1")], t)

    def test_cross_page_duplicate_names_not_usable_as_separate_ids(self):
        page = metadata(261, limit=256, broken=())
        last = metadata(261, offset=256, duplicate=True)
        t = self.listing(page, last)
        self.assertEqual((t.duplicates, len(t.rows)), ({0}, 261))
        for name in ("Knob0", "Knob256"):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "duplicate_parameter_id"):
                _resolve_parameter_refs([SimpleNamespace(parameter_id=name)], t)
        self.assertIn("duplicate_parameter_id", p.parameter_ids_error([0], t))
        self.assertEqual(resolve_parameter_name("Knob3", t), (3, "Knob3"))
        self.assertNotIn(PLUG, p._PUBLISHED_CACHE)
        r = p.search_plugin_parameters(Session(page, last), P, PLUG, query="Knob0")
        self.assertEqual(r["duplicate_parameter_ids"], [0])
        self.assertNotIn("name_match", r)

    def test_no_stale_negative_cache_after_program_change(self):
        instrument = C + ".instrument.0.ac.ef"
        self.listing(metadata(40, broken=()), plugin=instrument)
        t = self.listing(metadata(40), plugin=instrument)
        self.assertNotIn(instrument, p._PUBLISHED_CACHE)
        self.assertIn("partial_controller_table", p.parameter_ids_error([13], t))
        next_table = self.listing(metadata(40, broken=()), plugin=instrument, wanted=[13])
        self.assertIsNone(p.parameter_ids_error([13], next_table))

    def test_same_title_different_units_are_not_duplicate_ids(self):
        t = self.listing(metadata(40, broken=()))
        for i in (5, 6):
            t[i].update(title="Cutoff", unit_name=f"Filter {i}")
        with self.assertRaisesRegex(ValueError, "matches 2 parameters"):
            resolve_parameter_name("Cutoff", t)
        self.assertEqual(resolve_parameter_name("Filter 6/Cutoff", t), (6, "Cutoff"))
        self.assertEqual(resolve_parameter_name("Filter 6", t), (6, "Cutoff"))


if __name__ == "__main__":
    import unittest
    unittest.main()
