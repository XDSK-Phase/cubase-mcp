"""Use real read/dispatch paths, fixed inputs, and call counts instead of timing thresholds."""
from contextlib import nullcontext
from types import SimpleNamespace as NS
from unittest import TestCase
from unittest.mock import Mock, patch

from cubase_mcp import facade as api
from cubase_mcp import server
from cubase_mcp.adapters.note_expression_ops import read_part_note_expression
from cubase_mcp.core import host, midi_caps, midi_program, midi_read_fast as fast
from cubase_mcp.core.change_notice import Observations
from cubase_mcp.core.music import ScoreGrid, Meter


def make_part():
    ops = frozenset([*midi_caps.ENGINE52_OPS, midi_caps.UNBOUNDED_OP])
    project = host.Project(1, 2, "abcd", "0000000012345000", ops)
    return host.Part(dict(event_ref="faaa", event_path=[1,2], name="Notes"), project)


class Paging(TestCase):
    def setUp(self):
        self.part = make_part()
        self.grid = ScoreGrid(480, (Meter(0, 0, 4, 4),))
        self.sink = Mock()
        self.studio = NS(mailbox=NS(session=lambda: nullcontext(self.sink)),
                         core=NS(read_midi_notes=lambda pid, scope, **kw: fast.notes(self.sink, self.part, **kw)))
        rows = [[f"{i+1:x}", "note", 0, 60, .5, i*120, 96, "1.1.0", i/8, .1, 0, False, i%2==0]
                for i in range(4096)]
        self.sink.call.return_value = dict(ok=True, id=1, read_only=True, columns=fast.COLUMNS,
            parts=[dict(ok=True, part_id=self.part.ref, origin={"tick":0}, rows=rows, returned=len(rows))])

    def read(self, **kw):
        self.sink.call.reset_mock()
        with (patch.object(api, "active_project", return_value=self.part.project),
              patch.object(api, "track_rows_wire", return_value="mock:rows"),
              patch.object(api, "project_reads", return_value=({}, None)),
              patch.object(api, "read_grid_and_tempo", return_value=(self.grid,None)),
              patch.object(api, "compact_position", wraps=api.compact_position) as formatted):
            result = api.CubaseStudio.midi_read_notes(self.studio, **kw)
            self.assertEqual(formatted.call_count, len(result["notes"]))
            self.sink.call.assert_called_once()
            self.assertTrue(self.sink.call.call_args[0][0].startswith("read_midi_parts:"))
            return result

    def test_mute_does_not_reread_or_format_the_rest(self):
        page = self.read(offset=2024, limit=8, include_mute=True)
        self.assertEqual((page["total_note_count"], page["next_offset"]), (4096, 2032))
        self.assertEqual([r["muted"] for r in page["notes"]], [True, False] * 4)
        self.assertEqual(self.read(offset=4096, limit=8, include_mute=True)["notes"], [])
        page = self.read(start="2:1", end="3:1", offset=4, limit=1, include_mute=True)
        self.assertEqual((page["total_note_count"], page["notes"][0]["project_start_tick"]), (16, 2400))

    def test_legacy_mute_lookup_receives_only_missing_page_ids(self):
        raw = {"part_id":self.part.id, "notes":[dict(id=str(i), pitch=60, duration_ticks=120,
               project_start_tick=i*120, **({"muted":False} if i==5 else {})) for i in range(20)]}
        self.studio.core.read_midi_notes = Mock(return_value=raw)
        with (patch.object(api, "active_project", return_value=self.part.project),
              patch.object(api, "track_rows_wire", return_value="mock:rows"),
              patch.object(api, "project_reads", return_value=({}, None)),
              patch.object(api, "read_grid_and_tempo", return_value=(self.grid,None)),
              patch.object(api, "current_midi_parts", return_value=(self.part.project, [self.part])),
              patch.object(api, "choose_part", return_value=self.part),
              patch.object(api, "inspect_note_mutes", return_value={"4":True,"6":False}) as inspect):
            page = api.CubaseStudio.midi_read_notes(self.studio, offset=4, limit=3, include_mute=True)
            inspect.assert_called_once_with(self.sink, self.part, ["4","6"])
            self.assertEqual([r["muted"] for r in page["notes"]], [True,False,False])

    def test_expression_census_includes_containers_and_missing_values(self):
        rows = [dict(node_kind="container"), dict(node_kind="value_event",complete=True,normalized_value=0),
                dict(node_kind="value_event",complete=False),dict(node_kind="value_event",complete=True)]
        self.sink.call.return_value = dict(ok=True,two_full_snapshots_stable=True,points=rows,
                                          observed_expression_point_count=len(rows))
        d = read_part_note_expression(self.sink, self.part)
        self.assertEqual((d["point_count"],d["container_count"],d["value_point_count"]), (4,1,1))
        self.assertEqual(d["points"], rows)


class Convenience(TestCase):
    def test_aliases_after_expansion(self):
        apply = server._apply_arg_aliases
        for kind,section in (("vsti","Instrument"), ("channel_strip","Strips"), ("Effects","Inserts")):
            self.assertEqual(apply("plugin_slot_control", dict(kind=kind)), {"section":section})
        self.assertEqual(apply("plugin_slot_control", dict(kind="$item"), partial=True), {"section":"$item"})
        for tool,alias,canonical in [("routing_read","channel","target"), ("routing_set","target","channel")]:
            self.assertEqual(apply(tool, {alias:"A"}), {canonical:"A"})
            with self.assertRaises(ValueError):
                apply(tool, {canonical:"A",alias:"B"})
        for args in [dict(kind="misspelled"), dict(kind="vsti",section="Inserts")]:
            with self.assertRaises(ValueError):
                apply("plugin_slot_control",args)
        self.assertEqual(apply("plugin_load",dict(kind="insert")), dict(kind="effect"))
        self.assertEqual(apply("plugins_read_slots",dict(kind="instrument")), dict(kind="instruments"))

    def test_explicit_part_scale_needs_no_redundant_range(self):
        p = make_part()
        with patch.object(midi_program,"fresh",side_effect=LookupError("read")) as read:
            for transform in [dict(scale=.5),dict(delta=-10),dict(thin=.25)]:
                with self.assertRaisesRegex(LookupError,"read"):
                    midi_program.range_edit(None,p,None,None,controller=None,channel=None,start=None,end=None,
                                            explicit_part=True,**transform)
            self.assertEqual(read.call_count,3)

    def test_notice_compares_identical_scopes_and_includes_curve_and_release(self):
        def changed(tool,key,row,other):
            watch = Observations()
            for r in (row,other):
                out = watch.observe(tool, {"channel":r["channel"]}, {"part_id":"1.2.ab.def","complete":True,
                                  key:[r]},False)
            return bool(out.get("change_notice",{}).get("observation"))
        cc = dict(id="a",channel=1,controller=1,project_tick=120,value=64,curve="linear")
        self.assertFalse(changed("midi_read_controls","controls",cc,dict(cc,channel=2,id="b")))
        self.assertFalse(changed("midi_read_controls","controls",cc,dict(cc)))
        self.assertTrue(changed("midi_read_controls","controls",cc,dict(cc,curve="hold")))
        curve = dict(cc,curve="bezier",bezier_xyw=[.5,.5,1])
        self.assertTrue(changed("midi_read_controls","controls",curve,dict(curve,bezier_xyw=[.5,.7,1])))
        note = dict(id="c",channel=1,pitch=60,velocity=64,release_velocity=64,project_start_tick=120,duration_ticks=120)
        self.assertTrue(changed("midi_read_notes","notes",note,dict(note,release_velocity=99)))
        pb = dict(id="d",kind="pitch_bend",channel=1,value=8192,project_tick=120)
        self.assertFalse(changed("midi_read_lanes","events",pb,dict(pb,id="e",channel=2)))
