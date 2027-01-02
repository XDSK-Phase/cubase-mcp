"""Agent-first MCP server for autonomous music production in Cubase 16."""

from __future__ import annotations

import argparse
import asyncio

import anyio
from collections.abc import Callable
from contextvars import ContextVar
from datetime import datetime
import json
import os
from math import isfinite
from pathlib import Path
import re
import threading
import time
from typing import Annotated, Any, Literal
import weakref

from anyio.from_thread import check_cancelled
from mcp.server import MCPServer
from mcp.server.mcpserver import Context
from mcp.server.mcpserver.exceptions import ToolError
from mcp.types import CallToolResult, Icon, TextContent, ToolAnnotations
from mcp.server.mcpserver.utilities.types import Image
from pydantic import BeforeValidator, Field, StrictBool, ValidationError
from .core.host16_lyrics import LyricEdit426

from . import __version__
from .core.automation_edits import AutomationValueEdit
from .core.lenient import mixer_db_input
from .core.mixer_text import pan_input, send_position
from .adapters.audio_event_ops import AudioEditAction
from .core import batch as _batch
from .core import batch_scope as _batch_scope
from .core import observed_changes as _changes
from .core import cooperation as _coop
from .core import resource_pressure as _pressure
from .core import script as _script
from .core import transaction as _txn
from .core.batch import BatchStep
from .core.expression_map import Selector as SoundSlotSelector, SlotTiming
from .adapters.automation_ops import ChannelAutoCurveShape, ChannelAutoKey
from .adapters.export_ops import ExportBitDepth, RenderInPlaceType
from .adapters.mixdown_status import PROJECT_ID_PATTERN, TOKEN_PATTERN
from .adapters.midi_event_channels import EditMidiEventChannelsResult, MidiEventChannelEdit
from .adapters.midi_transform import TransformKind
from .adapters.mix_coach import LoudnessProfileAlias, LoudnessTargetProfile
from .adapters.part_ops import CrossingNotePolicy, PartEditAction
from .adapters.project_templates import EMPTY16_HELP
from .adapters.tempo_ops import TempoAction, TempoCurveKind, TimeSigAction
from .adapters.transport_ops import DirectTransportAction, ExtendedTransportAction, MarkerType
from .adapters.wav_verify_ops import TerminalSignal
from .core.aci_errors import enrich_error_message, kontakt_result, receipt as _receipt
from .core.mailbox import BridgeError, ModalDialogUp, NativeMailbox
from .core.media import LocalMedia, MediaKind
from .core.prewrite_refusals import PreWriteRefusal, tool_call_scope, was_published as _published
from .core.midi_lanes import MidiLaneKind
from .core.music import Tick
from .core.music_theory import PatternKind, VelocityContour, normalize_pattern
from .core.request_journal import RequestJournal
from .core import receipt_trace as _receipt_trace
from .core.repeat import Follow, Repeat
from .core.routing import RouteKind
from .core.host16_chords import ChordSpec
from .core import host16_versions as _versions399
from .core.host16_range import TimeRange404, validate_range as _validate_range404
from .core.track_create import TrackSpec
from .lean_schema import is_trivial_output_schema, lean_input_schema
from .facade import (
    AgentAutomationPointInput,
    AutomationPositionSpec,
    MidiReplaceRange,
    AutomationRepeat,
    AutomationSeconds,
    AgentControlEditInput,
    AgentControlInput,
    ControlDraw,
    AgentLaneAddInput,
    LaneDraw,
    AgentLaneEditInput,
    AgentLayerFilterInput,
    AgentMixerEditInput,
    AgentNoteEditInput,
    AgentNoteExpressionCurveInput,
    AgentNoteExpressionEditInput,
    AgentNoteExpressionPointInput,
    AgentNoteInput,
    AgentPluginParamInput,
    AgentStripParamInput,
    CubaseStudio,
    PositionSpec,
    ProjectPositionSpec,
    discover_default_mailbox,
)

# MIDI read tools are where agents probe with invented part values (Stage E r1: part='__none__'), so their
# `part` parameter says where valid values come from. Kept to the read tools to stay inside the schema budget.
PartRef = Annotated[
    str | None,
    Field(
        description=(
            "Part ID/name from arrangement_read or part_create; never invent one."
        )
    ),
]

_WINDOW_OPENING_TOOLS = {"audio_import", "plugin_load"}
_PRESET_FOREGROUND = "Loading through MediaBay requires a foreground-capable profile."

# In-process UI layer maintenance tools: only in `--profile maintenance` (= full + these), so the full and
# core schemas keep their budgets. They are fallbacks for tests/maintenance, not the verified background path.
_MAINTENANCE_TOOLS = frozenset({"cubase_ui", "cubase_window_capture", "cubase_command"})

# Curated 48-tool RAG-MCP / Anthropic lean core workflow profile (~35% smaller schema for fast/small-context agents).
_CORE_PROFILE_TOOLS = frozenset({
    "cubase_status",
    "cubase_launch",
    "project_create",
    "project_overview",
    "arrangement_read",
    "project_history",
    "project_save",
    "project_switch",
    "undo_edit",
    "transport_read",
    "transport_control",
    "tempo_edit",
    "time_signature_edit",
    "chords_edit",
    "markers_edit",
    "tracks_create",
    "track_rename",
    "track_organize",
    "tracks_group_to_folder",
    "tracks_delete",
    "part_create",
    "part_edit",
    "part_duplicate",
    "project_copy_paste",
    "parts_glue",
    "parts_delete",
    "audio_event_edit",
    "audio_import",
    "audio_export_render",
    "wav_export_verify",
    "midi_read_notes",
    "midi_compose",
    "midi_add_notes",
    "midi_edit_notes",
    "midi_transform_notes",
    "midi_delete_events",
    "midi_add_controls",
    "mixer_read",
    "mixer_meters_read",
    "mixer_edit",
    "routing_read",
    "routing_set",
    "plugins_search",
    "plugins_read_slots",
    "plugin_load",
    "plugin_slot_control",
    "plugin_parameters_read",
    "plugin_parameters_set",
    "channel_strip_read",
    "automation_read",
    "automation_edit",
    "cubase_batch",
})

# Set while cubase_batch dispatches its steps: nested calls skip the per-server call gate the batch already holds.
_OBSERVE_BUSY_CANCEL: ContextVar[bool] = ContextVar("cubase_observe_busy_cancel", default=False)
_IN_BATCH: ContextVar[bool] = ContextVar("cubase_in_batch", default=False)
# Deploy 29: a nested (batch/script) call reports whether it wrote to Cubase, so a stopped script can say
# "nothing written" vs "unknown" for the call that failed. Holder list set by the batch dispatcher.
_NESTED_WRITES: ContextVar[list | None] = ContextVar("cubase_nested_writes", default=None)
NOTHING_WRITTEN_MARK = "[no Cubase write was made by this call]"

_ALWAYS_LOAD_TOOLS = frozenset({"cubase_status", "project_overview", "arrangement_read"})

_QUICKSTART_GUIDE_MD = """# Cubase 16 MCP Agent Quickstart

## 1. Golden Rules
- **Start with `project_overview`** (or `cubase_status` when unsure if Cubase is running or at the Hub; if Cubase is not running, call **`cubase_launch(wait_for_bridge=true)`**; if at the Hub with no open project, call **`project_create(name=..., template=..., bpm=...)`** to create & open a new project from a local .cpr seed or an explicit template_path, or `project_switch(open_path=...)` to open an existing `.cpr`—never retry blindly while offline).
- **Coordinates**: as Cubase shows them, `bar.beat.16th.tick` (`'3.2.3.0'` = bar 3, beat 2, third 16th; 120 ticks per 16th by default, 480 per quarter). Also `'bar:beat'` (`'2:1'`), `'bar:beat:tick'` (`'2:1:240'`, tick from the beat), `'tick:960'`, or `'4.0s'` where a tool takes seconds; told apart by field count. Steps: grid values `'1/16'`, `'1/8T'`, `'1/8D'`.
- **Pitch**: Cubase/Yamaha convention — **Middle C (MIDI 60) = `'C3'`** (not C4).
- **Targets**: Pass exact IDs OR unique names for tracks, channels, parts, audio events, plugins, and routing destinations.
- **Token & Turn Efficiency**: Put calls whose arguments you already know into ONE `cubase_batch` (ordered steps, `${id.path}` refs to earlier results, `for_each` for one action over many targets/positions, `fields` to trim results, independent steps can continue after failures. Use `stop_on_error=true` to stop except for `always=true` cleanup. Check each step before resuming). E.g. load a plug-in and set its parameters, or play -> mixer_meters_read -> stop, in one call; use `midi_read_notes(limit=...)` when sampling large parts; write specific notes with part_create + midi_add_notes, or use midi_compose to generate patterns from chords.
- **Receipts**: Use the returned status, IDs and receipts. Never replay pending or unknown writes. Follow any `[Recovery Hint]` on errors or `status='incomplete'`—never repeat an identical failing call.

## 2. Recommended High-Leverage Workflows
1. **One-Shot Multi-Track Composition**: Preview offline with `midi_compose(chords=['i7','VI','III','VII'], key='D minor', pattern='comp_syncopated', dry_run=true)`, then call `midi_compose(..., track='Synth Pad', create_track_if_missing=true)` to create track + MIDI Part + voice-led notes in a single call!
2. **Shape Mix & Effect Chain**: `plugins_search` -> `plugin_load` -> `plugin_parameters_read(query=...)` -> `plugin_parameters_set` -> reorder losslessly with `plugin_slot_control(action='move_to_empty'|'reorder')`.
3. **Automation**: `automation_edit(target='channel_lane', channel='Piano', parameter_key='volume', action='add_points', points=[{'position':'50.000s','db':-6}])`. Reuse a numeric project_seconds from automation_read directly as position. Bare strings without a unit remain musical. For individual values on existing points use `automation_edit(target='channel_volume', channel='Piano', action='edit_points', edits=[{'point_id':'a1','db':-5},{'point_id':'a2','db':-3}])` with IDs from automation_read. Pass revision or frame as expected_revision for a versioned edit. For repeat, until (otherwise end) excludes group starts at the limit. Started groups keep all offsets.
4. **Closed-Loop Loudness & Mastering**: Play (`transport_control(action='play')`) -> `mixer_meters_read(target_profile='spotify'|'club'|'ebu_r128'|'tracking_headroom')` (sample twice within 500 ms for live witness) -> adjust faders/limiter -> stop -> `audio_export_render(action='mixdown_start'|'render_in_place')` -> `project_save(mode='headless_save'|'headless_save_copy')`.
"""

# Server instructions: what tool-search clients load up front (Claude Code: "what category of tasks your tools
# handle, when to search for them, key capabilities"). Conventions every tool shares live here and in the
# quickstart resource instead of in each tool. Clients that drop instructions still get them from the tools.
_CREATE16_HELP = (
    "Create at a new path from a local blank seed or template_path (.cpr). Use name with optional directory, or path. "
    "Use template for a named template or list_templates=true to browse. Optional bpm and tracks. "
    "Initial tracks accept kind='drum' for a native Drum Track on bridges with track_create_drum. "
    "Use detail=true for native tempo data. " + EMPTY16_HELP
)


_SERVER_INSTRUCTIONS = (
    "Cubase music production: create/open/save projects; tracks, MIDI parts and audio events; compose and edit "
    "MIDI notes/CC; tempo, time signature, markers, transport; MixConsole levels/pan/mute, plug-ins, routing, sends, "
    "channel strip, automation, loudness meters; mixdown/render export and WAV checks. Use these tools for any "
    "request about the user's Cubase song (歌曲/工程/轨道/混音/导出).\n"
    "Start: project_overview (cubase_status if unsure Cubase is running; cubase_launch starts it; project_create or "
    "project_switch opens a project).\n"
    "Positions, as Cubase shows them: bar.beat.16th.tick, 120 ticks per 16th by default (480 per quarter); e.g. "
    "'3.2.3.0' = bar 3, beat 2, third 16th (a beat is the signature's denominator note: an eighth in 6/8). Also "
    "accepted, told apart by field count: 'bar:beat' ('5:1'), 'bar:beat:tick' ('3:2:240' = 3.2.3.0, tick from the "
    "beat), 'tick:960', {'bar':3,'beat':2,'sixteenth':3,'tick':0}; seconds ('12.5s') only where a tool takes them. "
    "Lengths: '1 bar', '240 ticks', '3/16', '1/8', '1/8T', '1/8D', or bars.beats.16ths.ticks. In 6/8, '0.1.0.0' = "
    "one eighth. Numeric duration, duration_beats, repeat.every and delta_beats always count quarter notes. "
    "Result rows carry at={bbt, tick, seconds}. Reuse bbt for the displayed location. For sub-tick precision "
    "use raw project ticks or seconds where accepted. See position_format for the display resolution. "
    "Named musical positions: marker:Verse and marker:Verse@end (cycle end), also in notes, controls, "
    "points, repeat.until and edit lists. Resolved project ticks appear in resolved_markers. "
    "MIDI note pitch: C3 = sci:C4 = 60. Tracks, channels, parts, events, plug-ins and destinations "
    "take an exact ID or a unique name; omit part to use the selected MIDI part.\n"
    "Write your own notes with part_create + midi_add_notes. Generate from chords with midi_compose. Preview a range with mixer_meters_read(play_from=..., play_seconds=...) or audio_export_render(start=..., end=...).\n"
    "Many of one action: give the tool a list or repeat, e.g. audio_event_edit(action='duplicate', event=E, "
    "repeat={'every': 1, 'count': 31}) or position=['2:1','3:1']; mixer_edit(edits=[...]) for all channels.\n"
    "Known calls in one go: cubase_batch(steps=[{'id': 'eq', 'tool': 'plugin_load', 'args': {...}}, "
    "{'tool': 'plugin_parameters_read', 'args': {'plugin_id': '${eq.plugin_id}'}}]).\n"
    "Calls that depend on results (pick, compute, loop): cubase_batch(code=\"ps = plugin_parameters_read("
    "plugin_id=P, query='Cutoff')['parameters']\\nreturn plugin_parameters_set(plugin_id=P, parameters="
    "[{'parameter_id': p['parameter_id'], 'normalized': 0.4} for p in ps])['status']\").\n"
    "Results are facts: act on their ids, status and warnings instead of re-reading; a 'hint' says how to do the rest "
    "in one call. Writes verify Cubase readback. Follow any [Recovery Hint]; never repeat a write whose outcome is "
    "'unknown'. "
    "Workflow map: resource cubase://guide/quickstart."
)


def _compact_json_schema(node: Any, *, in_properties: bool = False) -> Any:
    """Strip Pydantic's redundant auto-generated JSON Schema 'title' metadata (~12% fewer tool tokens) and
    '"default": null' (deploy 27: an optional field already says that by being absent from 'required'; non-null
    defaults are kept because they carry information)."""
    if isinstance(node, dict):
        out: dict[str, Any] = {}
        for k, v in node.items():
            if not in_properties and k == "title" and isinstance(v, str):
                continue
            if not in_properties and k == "default" and v is None:
                continue
            out[k] = _compact_json_schema(v, in_properties=(k == "properties" and not in_properties))
        return out
    if isinstance(node, list):
        return [_compact_json_schema(item, in_properties=False) for item in node]
    return node


def _points_rows(schema):
    """The point properties of automation_edit in one freshly built input schema."""
    points = schema["properties"]["points"]
    return [x["items"]["properties"] for x in (points, *points.get("anyOf", ()))
            if "bezier_xyw" in x.get("items", {}).get("properties", {})]


class CubaseAgentServer(MCPServer):
    has_stacks: bool = False
    _args_pin = None

    _version_catalogs = None

    def _sync_contract(self):
        """No process discovery or I/O. Only a binding already observed by this server can switch it."""
        if self._version_catalogs is None:
            return None
        pin = self._args_pin
        version = getattr(getattr(pin, "bound", None), "version", None)
        if not isinstance(version, str) or version.partition(".")[0] not in ("15", "16"):
            return None
        target = version.partition(".")[0] == "16"
        if target == self.has_stacks:
            return version
        chosen = self._version_catalogs.get(target)
        if chosen is None:
            # Build locally before publication. Reuse the running server's studio, batch
            # callbacks and serialization gate. Do not initialize another transport.
            fresh = create_server(self._catalog_studio, profile=self.profile, background_only=self.background_only,
                                  _catalog_target=(self, version))
            for name in self._removed_registrations:
                if fresh._tool_manager.get_tool(name) is not None:
                    fresh.remove_tool(name)
            for spec in self._extra_registrations.values():
                fresh.add_tool(**spec)
            chosen = (fresh._tool_manager, fresh._receipt_only_command)
            self._version_catalogs[target] = chosen
        self._tool_manager, self._receipt_only_command = chosen
        self._repeat_run.clear()
        self.has_stacks = target
        return version

    def _read_only_expression(self) -> bool:
        # Keep normal discovery and all 15 tools. A concrete registered route replaces the fallback.
        return self.has_stacks and self._missing_expression_writer16()

    @staticmethod
    def _missing_expression_writer16():
        from .facade16 import ROUTES
        from .core.host16_lane_routes import _ROUTES
        return ("note_expression_edit" not in _ROUTES and
                getattr(ROUTES.get("note_expression_edit"),"no_note_writer",False) is True)

    def _step_supported(self, name):
        if name != "note_expression_edit":
            return
        pin = self._args_pin
        current = getattr(getattr(pin,"bound",None),"version",None) or getattr(pin,"expected",None)
        if (isinstance(current,str) and current.partition(".")[0]=="16"
                and self._read_only_expression()):
            raise ValueError("This Cubase 16 client can read Note Expression but has no point writer yet. "
                             "Edit the note in Cubase’s Note Expression Editor. Read the result with "
                             "note_expression_read(scope='editor_selection', detail=true) or pass part with optional note_ids.")

    def _args_for_15(self) -> bool:
        # Discovery may show 15 while an auto-started client is still free to bind to 16.
        # Check only this session's existing binding or its explicit --host, at dispatch too.
        pin = self._args_pin
        version = getattr(getattr(pin, "bound", None), "version", None) or getattr(pin, "expected", None)
        return isinstance(version, str) and version.partition(".")[0] == "15"

    def __init__(
        self,
        *args,
        background_only: bool = False,
        profile: Literal["full", "core", "maintenance"] = "full",
        **kwargs,
    ):
        self.profile = profile
        self._receipt_only_command = None
        super().__init__(*args, **kwargs)
        self.background_only = background_only
        # Optional harness hook: called as guard(tool, args) for every cubase_batch step, before the batch runs (steps
        # without refs) and again with resolved args right before the step is dispatched. Raise to refuse; return a
        # dict to replace the arguments. A harness that checks direct calls registers the same check here.
        self.batch_step_guard: Callable[[str, dict[str, Any]], dict[str, Any] | None] | None = None
        # Deploy 29: told about every successful nested call (a harness keeps its own books for project/file tools).
        self.batch_step_after: Callable[[str, dict[str, Any], Any], None] | None = None
        self._call_gates: weakref.WeakKeyDictionary = weakref.WeakKeyDictionary()
        self._repeat_run: list[tuple[tuple, dict[str, Any]]] = []  # deploy 28: same-shape write calls in a row

    def _call_gate(self) -> asyncio.Lock:
        """One top-level tool call at a time per server (per event loop). Tools already serialise on _TOOL_LOCK; the
        gate also keeps another call from landing between the steps of a cubase_batch."""
        loop = asyncio.get_running_loop()
        gate = self._call_gates.get(loop)
        if gate is None:
            gate = self._call_gates[loop] = asyncio.Lock()
        return gate

    def _receipt_catalog_hint(self, name: str) -> str | None:
        if name == "cubase_command" and self.profile != "maintenance" and self._receipt_only_command is None:
            return ("This tool list has no Cubase 16 MCP Receipt command. Check cubase_status and request "
                    "the current tool list. Check pending edits on the original host. Never replay an uncertain edit.")
        return None

    def batch_validate(self, name: str, args: dict[str, Any], partial: bool) -> tuple[str, dict[str, Any]]:
        """cubase_batch step check: same names, aliases, gates and argument rules as a direct call (raises ValueError)."""
        self._sync_contract()
        if name in _AUDIO_EVENT_ALIASES and "action" not in args:
            name, args = "audio_event_edit", {**args, "action": _AUDIO_EVENT_ALIASES[name]}
        if name in _TOOL_NAME_HINTS:
            raise ValueError(f"Unknown tool: {name}. Use {_TOOL_NAME_HINTS[name]}.")
        if hint := self._receipt_catalog_hint(name):
            raise ValueError(hint)
        if name in _batch.NOT_BATCHABLE:
            raise ValueError(f"'{name}' is not batchable. Call it separately.")
        tool = self._tool_manager.get_tool(name)
        if tool is None or self._is_hidden(name):
            raise ValueError(f"Unknown or unavailable tool '{name}' in this profile.")
        self._step_supported(name)
        args = _apply_arg_aliases(name, args, partial=partial, modulators=self.has_stacks, on15=self._args_for_15())
        props = tool.parameters.get("properties", {})
        if self.background_only and name == "track_preset" and args.get("action") == "load" and (
                self._args_for_15() or "output_path" not in props):
            raise ValueError(_PRESET_FOREGROUND)
        unknown = set(args) - set(props)
        if unknown:
            raise ValueError(f"Unknown arguments: {', '.join(sorted(unknown))}. Valid parameters for '{name}': "
                             f"{', '.join(sorted(props)) or '(none)'}.")
        if not partial:
            if any(k in _POSITION_ARGS and isinstance(v,(list,dict)) for k,v in args.items()):
                args = _normalize_positions(args, _dispatch_properties(tool))
            try:
                checked = tool.fn_metadata.validate_arguments(args)
                # Keep the export ID in exactly the type the child will poll.
                # Turn.finish receives this argument dictionary in both batch modes.
                if name == "audio_export_render" and checked.get("action") == "mixdown_poll" and "job_id" in args:
                    args = {**args, "job_id": checked["job_id"]}
                if name in ("automation_read", "automation_edit"):
                    _facade._automation_lane_key(
                        _facade._automation_target(checked["target"], checked["plugin_id"], checked["parameter_key"],
                                                   checked["send_number"]),
                        checked["parameter_key"], checked["send_number"])
            except ValidationError as exc:
                raise ValueError("; ".join(
                    f"{'.'.join(str(p) for p in err['loc'])}: {err['msg']}" for err in exc.errors()[:6]
                )) from None
        return name, args

    def add_tool(
        self,
        fn: Callable[..., Any],
        name: str | None = None,
        title: str | None = None,
        description: str | None = None,
        annotations: ToolAnnotations | None = None,
        icons: list[Icon] | None = None,
        meta: dict[str, Any] | None = None,
        structured_output: bool | None = None,
    ) -> None:
        # Never expose the general UI command in the production profiles.
        if fn is not self._receipt_only_command or name != "cubase_command":
            if self.profile == "core" and (name or fn.__name__) not in _CORE_PROFILE_TOOLS:
                return
            if self.profile != "maintenance" and (name or fn.__name__) in _MAINTENANCE_TOOLS:
                return
        super().add_tool(
            fn, name=name, title=title, description=description, annotations=annotations,
            icons=icons, meta=meta, structured_output=structured_output,
        )

        if self._version_catalogs is not None:
            key = name or fn.__name__
            entry = self._tool_manager.get_tool(key)
            if entry is not None and entry.fn is fn and key not in self._extra_registrations:
                self._extra_registrations[key] = dict(fn=fn, name=name, title=title, description=description,
                                                      annotations=annotations, icons=icons, meta=meta,
                                                      structured_output=structured_output)
                self._version_catalogs.pop(not self.has_stacks, None)

    def remove_tool(self, name: str) -> None:
        # A successful SDK removal is intentional even if the original
        # catalog is reconstructed before the next call.
        super().remove_tool(name)
        if self._version_catalogs is not None:
            self._removed_registrations.add(name)
            self._extra_registrations.pop(name, None)
            self._version_catalogs.pop(not self.has_stacks, None)

    def _is_hidden(self, name: str) -> bool:
        if name == "cubase_command" and self._receipt_only_command is not None:
            return False
        if self.profile == "core" and name not in _CORE_PROFILE_TOOLS:
            return True
        if self.profile != "maintenance" and name in _MAINTENANCE_TOOLS:
            return True
        if not self.background_only:
            return False
        if name in _WINDOW_OPENING_TOOLS:
            return True
        return False

    async def list_tools(self):
        self._sync_contract()
        out = []
        for tool in await super().list_tools():
            if self._is_hidden(tool.name):
                continue
            compact_in = lean_input_schema(_compact_json_schema({**tool.input_schema, "additionalProperties": False}))
            updates: dict[str, Any] = {"input_schema": compact_in}
            # The 16 stack command wraps existing layers. Neither bridge creates a
            # standalone generic "instrument_stack" track in either create path.
            if tool.name in ("project_create", "tracks_create") or (not self.has_stacks and tool.name == "track_organize"):
                # lean_input_schema returns a new tree per call, never rewrite a shared Pydantic schema.
                props = compact_in["properties"]
                if tool.name == "track_organize":
                    act = props["action"]
                    act["enum"] = [x for x in act["enum"] if x not in ("move_to_new_stack", "set_layer_filters")]
                    props.pop("layers", None)
                    updates["description"] = (tool.description or "").replace(
                        "; target_folder may be an Instrument Stack", "").replace(
                        "move_to_new_stack (Cubase 16; a folder holding the tracks as layers), ", "")
                else:
                    kind = props["tracks"]["items"]["properties"]["kind"]
                    kind["enum"] = [x for x in kind["enum"] if x != "instrument_stack"
                                    and (x not in ("sampler", "drum", "arranger", "chord") or self.has_stacks)]
            if not self.has_stacks and tool.name == "automation_edit":     # the published 15 tool stays as it is
                compact_in["properties"].pop("thin", None)
                values = compact_in["properties"]["boundary"]
                values["enum"] = [x for x in values["enum"] if x != "hard_edges"]
            if not self.has_stacks and tool.name == "mixer_edit":      # these tools reach track modulators only on Cubase 16
                one = next(x for x in (compact_in["properties"]["edits"], *compact_in["properties"]["edits"].get("anyOf", ()))
                           if "items" in x)
                one["items"]["properties"].pop("modulation", None)
            if not self.has_stacks and tool.name in ("plugin_load", "plugin_remove", "plugins_search"):
                values = compact_in["properties"]["kind"]
                values["enum"] = [x for x in values["enum"] if x != "modulator"]
            if not self.has_stacks and tool.name == "plugin_slot_control":
                values = compact_in["properties"]["section"]
                values["enum"] = [x for x in values["enum"] if x != "Modulators"]
                actions = compact_in["properties"]["action"]
                actions["enum"] = [x for x in actions["enum"] if x not in ("save_snapshot", "inspect_curve", "set_curve", "inspect_script", "set_script")]
                compact_in["properties"].pop("curve", None)
                compact_in["properties"].pop("script", None)
            if self.has_stacks:
                desc = tool.description or ""
                if tool.name == "note_expression_edit" and self._read_only_expression():
                    updates["description"] = (
                        "Point writes are unavailable on this Cubase 16 client. "
                        "Edit in Cubase’s Note Expression Editor. Read the selected notes with "
                        "note_expression_read(scope='editor_selection', detail=true) or pass part with optional note_ids.")
                elif tool.name == "note_expression_edit":
                    updates["description"] = (
                        "On supported Cubase 16 bridges, use one Part or the selected Part (existing articulations, directions and lyrics are preserved). "
                        "Easiest multi-curve path: pass action='upsert' (or 'initialize'/'add_points') with note_id and "
                        "curves=[{parameter_id, points:[{position, normalized}]}] to write one or multiple parameter curves in a SINGLE call "
                        "(empty notes initialize all curves atomically in one step; existing notes add/update each curve). "
                        "Single-curve path: initialize takes note_id and points=[{position, normalized, parameter_id}] (top-level parameter_id fills missing row IDs); "
                        "add_parameter/add_points/delete_points take note_id, top-level parameter_id and points and/or delete_point_ids "
                        "(add_points/add_parameter also auto-initialize an empty note or reuse an empty stream). "
                        "edit_points takes edits=[{note_id, point_id, parameter_id, normalized, position}] (normalized, position, or both). "
                        "Use measured MNoteChangeEvent event_id as point_id and native_note_expression_parameter_u32 as parameter_id for existing points. "
                        "Use a musical position or absolute 'tick:2425' (480/quarter). Stored native positions use the stream clock. "
                        "First curve example: parameter_id=0 was stored and read on Cubase 16.0.5.174. "
                        "Plugin meaning is unverified. An SDK type_id alone does not identify a native lane.")
                if tool.name == "expression_map":
                    updates["description"] = desc.replace("Cubase 15 .expressionmap","Cubase .expressionmap",1) + (
                        " switch_labels follows each slot's raw remote_trigger, output_events and off_events in order. "
                        "read_track takes track, tracks or scope=selection (default) / all. MIDI and instrument rows report track_map, pool_ordinal and observed articulations. "
                        "read_project lists the project pool even without tracks. Add pool_ordinal (1-based) for one map's articulation list. "
                        "import_project imports a local .expressionmap file_path into the active project's Expression Map pool. "
                        "assign binds a project-pool map (by map name or 1-based pool_ordinal) or unassign=true on existing MIDI/Instrument tracks (single track, tracks=[...], '@selected', or scope='all'); does not add a project undo step. "
                        "edit_notes writes note attributes on the Part's active map. "
                        "Use part and notes=[{note_id,articulation:'Staccato',enabled:true}]. "
                        "articulation also accepts map_ordinal. false removes that attribute. One native step. "
                        "Read via midi_read_notes(native_score=true,detail=true). edit_directions on a Part takes directions=[{articulation,position},{id,position},{id,delete:true}] to create a mapped text direction by name or ordinal, move or delete. IDs from native_score.directions. project_tick also works.")
                if tool.name == "mixer_meters_read":
                    updates["description"] = (
                        "Channel peak/clip, 1–3 passive samples, next_offset for pages. target_profile for trim diagnosis. "
                        "play_from+play_seconds auditions 0.5..600s. On 16, master_loudness or both samples the existing Loudness Meter during the same pass. Its input may differ from Main. Integrated LUFS, LRA and true peak include retained meter history. "
                        "A named Group/FX lacking its own meter adds an offline measurement unless offline_fallback=false. "
                        "Use scope='master_loudness', samples=2 during playback. Supported bridges can initialize Cubase's meter in the background. "
                        "Its selected source is not verified as Main. For a measured interval use "
                        "scope='range_loudness' with play_from+play_seconds (0.4..3600s), omit channel for Main.")
                if tool.name == "plugin_parameters_read":
                    updates["description"] = desc + (
                        " For exact IDs use query='id:12,21,22,110,111' (request order, include_hidden=true for hidden rows). "
                        "See unavailable_parameters for omissions. For Sampler Control use the instrument slot's plugin_id. "
                        "Read display together with units."
                        " For track modulators, an unfiltered page with include_hidden=true can list nonnumeric items separately in data_parameters. "
                        "An exact ID query such as query='id:30' can return Envelope Follower Live View Data in parameters with data=true and normalized=null. "
                        "Shaper Curve can be absent from the controller. Check unavailable_parameters for query='id:200'. Neither item takes a number.")
                if tool.name == "plugin_parameters_set":
                    updates["description"] = desc + (
                        " Includes Sampler Control via the instrument slot's plugin_id. Use display='2.0 %' "
                        "for a percent value. normalized is a 0..1 control position. Its display scale can vary. "
                        "Check units before interpreting a bare display number.")
                    item = compact_in.get("properties", {}).get("parameters", {}).get("items")
                    if isinstance(item, dict) and item.get("description") == "One VST3 insert parameter change.":
                        item["description"] = "One parameter change for an instrument, Sampler Control, insert or track modulator."
                if tool.name == "plugin_slot_control":
                    updates["description"] = desc + (
                        " For a Sampler Track pass the slot's sampler_control.inspect when present "
                        "(action='inspect_preset', channel=channel_id, section='Instrument', slot_index=0). "
                        "sampler_control.source_path identifies the assigned file. Audio is unverified. "
                        "section='Modulators' (or kind='modulator'): inspect_power reads slot On. set_power requires bridge support. inspect_controls reads module Bypass. set_bypass takes bypassed=true/false. Single link: mixer_edit modulation.active. To move or reorder modulators on this channel, give the source slot_index and target_slot_index. Use the returned restore_order for the inverse.  inspect_preset reads or compares state. "
                        "Shaper: inspect_curve or set_curve with a full curve=[[0,-1],[0.2,1,-0.4],[1,-1]]. "
                        "Each point is [cycle position 0..1, value -1..1, optional bend to next -1..1]. "
                        "ModScripter: inspect_script or set_script with explicit script text. Cubase runs the script. "
                        "Both edits preserve the slot and return restore args on change. "
                        "Only this section accepts save_snapshot with a new absolute .vstpreset preset_path. "
                        "Saves stable component state plus controller if available. Empty and missing slots are distinct. "
                        "When cubase_status.modulators.apply_preset is open, apply_preset takes an absolute .vstpreset "
                        "for the same modulator class. Pass its returned restore object to this tool to restore the "
                        "prior state on that unchanged instance. Connections and automation are not verified by a preset.")
                if tool.name == "plugin_load":
                    updates["description"] = desc + (
                        " Reuse plugin_id. For with_parameters=true, take parameters.parameters[].id as parameter_id. kind='modulator' accepts a source modulator plugin_id as plugin to copy its settings without links or automation. Omit slot_index for a new copy. An explicit same-type destination keeps its instance and connections. A name instead loads a track modulator on a channel or Stack (plugins_search(kind='modulator')), where "
                        "cubase_status.modulators.load is open. Omit slot_index for the first empty modulator slot; an occupied one is replaced and loses "
                        "its connections: the reply's reconnect.edits makes them again.")
                elif tool.name == "plugins_search":
                    updates["description"] = desc + (
                        " kind='modulator' lists Cubase's track modulators. A query for one name adds catalog hints. "
                        "Use plugin_parameters_read to see which parameters the instance exposes.")
                elif tool.name == "plugin_remove":
                    updates["description"] = desc + " kind='modulator' needs slot_index, from mixer_read(fields=['modulators'])."
                elif tool.name in ("sidechain_read", "sidechain_connect"):
                    updates["description"] = desc + " Also takes the plugin_id of an Envelope Follower track modulator."
                    if tool.name == "sidechain_read":
                        updates["description"] += (
                            " Receiver activation alone does not identify the sender or prove audible routing. "
                            "For one source use routing_read(target=channel_id, route='send', send_number=n). "
                            "A missing name means unknown. Check the route and send switch separately.")
                    else:
                        updates["description"] += " On Cubase 16 a send from a stereo audio channel can feed the Envelope Follower's first sidechain input. Check the sender with routing_read and the receiver with sidechain_read."
                if tool.name == "project_overview":
                    updates["description"] = desc + (
                        " instrument_stacks lists each Instrument Stack: midi_track_id (notes and CC for all layers), group_track_id "
                        "(volume, automation, inserts, export of the whole Stack), layers and their filters. Do not write to the parent folder.")
                elif tool.name == "cubase_batch":
                    updates["description"] = desc.replace("Refs stay full.",
                        "For MIDI note, CC and lane edits, ids/summary keep changed events and merge identical "
                        "verified shared_copy stages. Refs stay full. Arrays start at 0, e.g. ${read.notes.0.id}.", 1)
                elif tool.name == "undo_edit":
                    updates["description"] = desc + (
                        " After a cubase_batch: if its outer undo names a tool, call that tool once with the other fields (for undo_edit: scope and request_id, "
                        "without tool). That call takes back the batch's project steps: all of them when undo_steps is 1, otherwise read undo_note. It does not take "
                        "back mixer, plug-in, modulation or layer-filter steps, even when it looks complete: use the undo in those steps' own results. "
                        "No outer undo, or only a reason: look for an undo in the steps' own results first; project_history is for project steps. "
                        "Do not count one project_undo per tool call: a folded batch is one step, so further project_undo calls take back older edits "
                        "of the user.")
                elif tool.name == "audio_export_render":
                    updates["description"] = desc + (
                        " Print a Stack by its track_id: all layers go into one file. Freeze: by hand in Cubase.")
                if tool.name == "midi_routing_read":
                    updates["description"] = desc + " VST destinations can include modulator_midi_input with a modulator slot and plugin_id. Use the returned port_ref for a specific input."
                elif tool.name == "midi_routing_set":
                    updates["description"] = desc + " For a modulator use its port_ref from midi_routing_read, or its exact plugin_id when it has a single listed input."
                if tool.name == "mixer_read":
                    updates["description"] = desc + (
                        " fields=['sends'] lists send controls and verified destination IDs where available. A null destination means unknown. A disabled send can remain connected. A name from the cached menu may be stale. "
                        "For the current ID, menu and send controls, use routing_read(target=channel_id, route='send', send_number=n)."
                        " fields=['modulators'] reads slots and source/target routings where confirmed. "
                        "A slot's plugin_id works in plugin_parameters_read/set where cubase_status.modulators shows it; for an Envelope Follower use its plugin_id in sidechain_read or sidechain_connect. "
                        "modulators is {slots, complete, unknown_slots}: slots [] = none, slots[].routings not empty = connected, null or complete=false = unknown. polarity_raw 0 = bipolar, 1 = unipolar. Older bridges may return only the raw code. See modulation_readback.")
                elif tool.name == "mixer_edit":
                    updates["description"] = desc + (
                        " modulation: op='add' connects to volume, pan, mute, a send or a plug-in, including a Stack's layers. preview=true asks Cubase about each add without connecting. 'set' changes "
                        "an existing connection, 'remove' deletes it. Connections use MixConsole history. Use the returned undo.edits with mixer_edit. "
                        "To go back send the reply's undo.edits to mixer_edit. Drawn points that a connection replaces are project history: undo both or neither.")
                elif tool.name == "midi_read_notes":
                    updates["description"] = desc + (
                        " native_score=true observes Part lyrics (not selection) and native Strum offsets for this note page. Check native_score.*.state for unconfirmed evidence."
                        " Use native_score.lyrics.rows[].id as lyric_id in midi_edit_notes. start/end filter lyrics, offset/limit page notes only. On a mapped Part use detail=true with native_score=true for notes[].score_symbols and native_score.directions (see native_score.directions_status). Use expression_map(action='edit_notes') or expression_map(action='edit_directions'). "
                        "For Part reads, attachments lists score owners and attribute types. A note move or deletion "
                        "can return lyric_event_changes by lyric ID. "
                        "part_count covers all lyrics and complete_text covers returned rows. On stored tick Parts, "
                        "native_score.strum.rows show start_offset_tick (STSt), length_offset_tick (STLe), "
                        "end_offset_tick (their sum), unstrummed_project_start_tick, unstrummed_duration_ticks and "
                        "unstrummed_project_end_tick where known. stored identifies present keys, including explicit zero. "
                        "strum.observed summarizes the returned notes. A common base tick allows actual span and "
                        "adjacent gaps. These do not reveal panel settings. Use detail=true for the note-expression flag."
                        " detail=true includes release_velocity, note_expression and whole-Part Shared Copies even "
                        "for editor_selection. Use project_start_tick for absolute position, start_tick for local. "
                        "shared_copy.part_ids includes this Part. shared_copy.is_shared=null means unknown.")
                elif tool.name == "midi_add_controls":
                    updates["description"] = desc + (
                        " All points of one call go into one Part. "
                        "Points outside its range are stored but not played, outside_part names them.")
                elif tool.name == "smf_file_exchange":
                    updates["description"] = desc + (
                        " inspect shows pitch bend counts and tempo/meter changes at file ticks. include_lyrics=true returns tracks[].lyrics (FF05) and text_events (FF01) "
                        "with zero-based event_index, file_tick at file PPQ, text in decoder_charset and bytes_hex. "
                        "SMF does not guarantee a text encoding. This is file data only.")
                elif tool.name == "midi_file_io":
                    updates["description"] = desc + (
                        " export_tracks returns smf_transfer for Cubase-only details and tick rounding. source_track is zero-based. For export_tracks files use 1 for the first musical track "
                        "(0 is conductor). import_into_part accepts SysEx and skips meta events including FF05 lyrics and FF01 text. "
                        "Inspect a file via smf_file_exchange(action='inspect', source_path=..., include_lyrics=true).")
                elif tool.name == "midi_transform_notes":
                    updates["description"] = desc + (
                        " strum changes note timing. max_spread_ticks caps each adjacent gap. strum_summary.spread_ticks_max covers the whole chord.")
                elif tool.name == "automation_read":
                    updates["description"] = desc.replace("Use plugin_id=channel/plugin and",
                        "A plug-in parameter needs no target: plugin_id=channel/plugin and") + (
                        " For current-only plug-in displays, detail=true may open an isolated VST3 copy to label "
                        "returned points. Normalized values are the stored values.")
                elif tool.name == "automation_edit":
                    desc += " For edit_points use edits=[{point_id,db},...] and optionally expected_revision from automation_read.revision."
                    updates["description"] = desc.replace(
                        "Plugin automation accepts channel/plugin + exact title or ID.",
                        "A plug-in parameter needs no target: plugin_id=channel/plugin + parameter_id=exact title or ID.").replace(
                        "replace/clear an inclusive range.",
                        "replace/clear an inclusive range (all points covered = empty lane). "
                        "Applied points switch the track's automation Read on. "
                        "With repeat the first group starts at the top-level position and points carry only offset, e.g. "
                        "position='1:1', repeat={every:'1 beats',count:16}, points=[{offset:0,normalized:.2,curve_shape:'bezier',"
                        "bezier_xyw:[.25,.75,1]},{offset:'0.4 beats',normalized:.8},{offset:'470 ticks',normalized:.8}].")
                    updates["description"] = updates["description"].replace(
                        "boundary=preserve keeps linear edges, points_only changes IDs without protecting across-edge interpolation.",
                        "boundary=preserve keeps linear edges: a point exactly on an edge stays with its value (kept_edge_points). "
                        "points_only removes every point in the range, the curve then runs between the neighbours outside.")
                    updates["description"] += (
                        " offset_points changes existing points only, so outside position..end the curve ramps to the next point. "
                        "boundary='hard_edges' with delta/scale, position and end limits the change to the range, with a jump at each edge. "
                        "thin=max error (dB for volume/sends, else normalized) drops redundant points, alone or with shift_*.")
                    for row in _points_rows(compact_in):
                        row["bezier_xyw"]["description"] = (
                            "x,y 0..1 inside the segment to the next point (y=1 is its end value), w 0.05..20 pull. "
                            ".5,.5=straight, .25,.75=fast start (default).")
                elif tool.name == "project_create":
                    updates["description"] = _CREATE16_HELP
                elif tool.name == "project_switch":
                    updates["description"] = (
                        "Use open_path to open a .cpr directly from the Hub or an active project. "
                        "For an already open project, target_root requires native activation support. "
                        "Check cubase_status after an uncertain open, do not send twice.")
                elif tool.name == "plugins_read_slots":
                    updates["description"] = desc + (
                        " For duplicate names match project_overview.tracks[].channel_id to instruments.slots[].channel_id "
                        "using kind='instruments'. Use the slot's plugin_id for plugin_parameters_read/set. "
                        "A loaded Sampler Control component alone leaves the sample unobserved. "
                        "For its path pass sampler_control.inspect to plugin_slot_control if present. "
                        "Assign a WAV with instrument_preset_load(track=channel_id, preset_path=absolute_path).")
                elif tool.name == "instrument_preset_load":
                    updates["description"] = desc + (
                        " Sampler Track on 16: set or replace its sample in place with track=channel_id "
                        "or a unique name and preset_path=absolute WAV path from media_search. "
                        "Keep that file. A WAV sound_id imports an audio event instead.")
                elif tool.name == "audio_import":
                    updates["description"] = desc + (
                        " This creates an Audio event. Omitting track with source_path creates an Audio track. "
                        "To set a Sampler Track source, pass the WAV path to instrument_preset_load(track, preset_path).")
                elif tool.name == "audio_event_read":
                    updates["description"] = desc.replace(
                        "An audio_part_events child ID reads Part-context timing, properties and available edits.",
                        "Use a full audio_part_events child ID for timing, event gain and mute, and supported properties in its Audio Part." + " Direct time_pitch shows duration_seconds, total_cents and stretch_factor when available. Offset and active fades can be null. For point_curve, see the point count and mode for that side under fades.")
                elif tool.name == "audio_event_edit":
                    updates["description"] = desc.replace(
                        "For Audio Part children, use full audio_part_events IDs with set_properties only (gain_db and/or muted) when editable_properties is present.",
                        "For Audio Part children use full audio_part_events IDs with replace_clip or set_properties (gain_db, muted), alone or with direct events. Requires a compatible bridge.")
                elif tool.name == "project_close":
                    updates["description"] = (
                        "Close the active project or specify an open project ID with target_root. An inactive target (also the only open project if none is active) is activated first where supported. Default unsaved='refuse' preserves changes. "
                        "An existing path does not mean the project is clean. On 16, return_to_previous=true requests a return after this call activated another project and closed it or declined unsaved changes. "
                        "It never saves or discards by itself. Check project_closed and active_project_id separately. Use quit_cubase=true to exit Cubase.")
                elif tool.name == "part_create":
                    desc += " Use the returned part_id in later steps, e.g. ${p.part_id}."
                    updates["description"] = desc.replace("on a MIDI or Instrument track",
                        "on a MIDI or Instrument track, or a Sampler/Drum Track with sampler_midi_part/drum_midi_part")
                elif tool.name == "parts_batch_move":
                    updates["description"] = (
                        "delta_beats shifts each Part by quarter notes from its own start (move) or content origin "
                        "(slip). delta_seconds shifts all by the same time. For different second deltas see targets. "
                        "Large batches or an older bridge may use multiple commands. On partial completion inspect confirmed "
                        "targets and remaining items before making further edits.")
                elif tool.name == "part_duplicate":
                    updates["description"] = (
                        "Clone a whole MIDI or Audio Part. Set start to a position or list, use repeat, or omit it to copy after the source. "
                        "target_track is optional. Use ${copy.part_id} or ${copy.part_ids}. "
                        "For shared copies use part_edit(action='duplicate_shared'). "
                        "include_controls=false requests filtered MIDI reconstruction, which may omit attached data.")
                elif tool.name == "part_edit":
                    updates["description"] = desc + (
                        " stretch_left/right require native Part stretch. For note timing inside a Part "
                        "use midi_transform_notes(action='scale_length', anchor='start', factor=...).")
                elif tool.name == "parts_glue":
                    updates["description"] = (
                        "Glue MIDI Parts on the same track. Next step: part='${joined.merged_part_id}' for step joined, or use merged_part_ids for groups. "
                        "Uses native selection, with one undo for the combined edit.")
                elif tool.name == "tracks_group_to_folder":
                    updates["description"] = desc.replace("MIDI, Instrument, Audio, or Folder", "MIDI, Instrument, Sampler, Drum, Audio, or Folder")
                elif tool.name == "tracks_create":
                    desc += " Returned IDs follow creation order in tracks, e.g. ${made.tracks.0.id}."
                    updates["description"] = desc.replace("kind='instrument_stack' needs Cubase 16",
                        "kind='sampler' creates an empty Sampler Track without a dialog, including in mixed batches. "
                        "kind='drum' requests a native Drum Track (track_create_drum), also in mixed batches. "
                        "This does not load a kit or assign a Drum Map. "
                        "Use kind='chord' or 'arranger' with a name for the project's single Chord or Arranger track, also in mixed batches. "
                        "For a Stack, select existing instrument tracks with track_organize(action='move_to_new_stack', tracks=[...])")
                elif tool.name == "track_organize":
                    updates["description"] = desc.replace(
                        "set_color(track,palette_index) incl. FX and folders.",
                        "set_color with palette_index and track, tracks or scope='selection' assigns one colour "
                        "per target (incl. FX and folders). Use cubase_batch for different colours.").replace(
                        "Uses native control or visible lower MixConsole icon.",
                        "Channel format changes use the native control only.").replace(
                        "read_color(track or tracks) reads assigned indices.",
                        "read_color uses track, tracks, scope='selection' (default) or scope='all'.").replace(
                        "Move (no target_folder for root; target_folder may be an Instrument Stack)",
                        "move_to_folder(tracks, target_folder, before_track): no target_folder = root (takes a layer out of its Stack), "
                        "into an Instrument Stack's track ID = add a layer, before_track = place, omitted = last").replace(
                        ", reorder. Automation", ". Stack layers follow project order, top row first, not the order of tracks. "
                        "reorder(tracks, before_track) = order among siblings and layers. Fold is view only, not in Cubase's Undo. Automation").replace(
                        "move_to_new_stack (Cubase 16; a folder holding the tracks as layers)",
                        "move_to_new_stack (tracks, if the bridge confirms the native command and layer readback)") + (
                        " set_layer_filters(layers=[{track,key_high:'B2'},{track,key_low:'C3'}]): key and velocity range and transpose "
                        "per Stack layer. For a MIDI 1 split at velocity 88, use velocity_high=87 on the softer layer and velocity_low=87 on the harder layer. Use where the layer's filter_access in project_overview is not read_only. An equal transpose can resync a mismatched note filter. Compare transpose_in_use.after with filter.transpose. Audio is not measured. To silence a layer, mute its track.")
            if self.has_stacks and tool.name in ("automation_read", "automation_edit"):
                updates["description"] += (
                    " Reuse track_id as channel for the same lane. channel_id_kind marks channel_id as mixer "
                    "or track (fallback or shared). mixer_channel_id is present only when known.")
            if getattr(tool, "output_schema", None) is not None:
                if tool.name == "midi_set_event_channels":
                    # Reuse the published shape, but do not pass the native receipt through a
                    # string-only output validator. Validation here must not discard native fields.
                    from pydantic import TypeAdapter
                    schema = TypeAdapter(EditMidiEventChannelsResult).json_schema()
                    if self.has_stacks:  # 16 interface, independent of the current stack selection
                        props = schema["properties"]
                        props["batches"]["items"]["additionalProperties"] = True
                        props["status"]["enum"].append("refused")
                    compact_out = _compact_json_schema(schema)
                else:
                    compact_out = _compact_json_schema(tool.output_schema)
                # An open-object outputSchema tells no client anything; results still carry structuredContent.
                updates["output_schema"] = None if is_trivial_output_schema(compact_out) else compact_out
            if tool.name in _ALWAYS_LOAD_TOOLS:
                # Tool-search clients (Claude Code) defer MCP tools; the orientation tools every session starts
                # with load up front. Other clients ignore this vendor-prefixed _meta key.
                updates["meta"] = {**(tool.meta or {}), "anthropic/alwaysLoad": True}
            out.append(tool.model_copy(update=updates))
        return out

    def _prepare_dispatch(self, name, arguments):
        """Validate against the active contract at dispatch, not before an earlier command finishes."""
        self._sync_contract()
        if name in _AUDIO_EVENT_ALIASES and isinstance(arguments, dict) and "action" not in arguments:
            # Blind r26: the model asked for 'audio_event_duplicate' (a capability flag) three times; the intent is
            # clear, so route it to the real tool instead of refusing.
            name, arguments = "audio_event_edit", {**arguments, "action": _AUDIO_EVENT_ALIASES[name]}
        if name in _TOOL_NAME_HINTS:
            raise ToolError(f"Unknown tool: {name}. Use {_TOOL_NAME_HINTS[name]}.")
        if hint := self._receipt_catalog_hint(name):
            raise ToolError(hint)
        if self._is_hidden(name):
            if self.profile == "core" and name not in _CORE_PROFILE_TOOLS:
                raise ToolError(
                    f"Tool '{name}' is outside the lean '--profile core' toolset. Restart with '--profile full' to access all tools."
                )
            raise ToolError(
                f"Tool '{name}' may open a Cubase window and is disabled in --background-only mode."
            )
        if isinstance(arguments, dict):
            try:
                arguments = _apply_arg_aliases(name, arguments, modulators=self.has_stacks, on15=self._args_for_15())
            except ValueError as exc:
                raise ToolError(str(exc)) from None
        # Same advertised schema, just for the tool being dispatched. Rebuilding
        # the entire catalogue on every step stalled even in-flight status reads.
        tool = self._tool_manager.get_tool(name)
        if tool is not None:
            props = _dispatch_properties(tool)
            if isinstance(arguments, dict):
                arguments = _normalize_positions(arguments, props)
            unknown = (arguments or {}).keys() - props.keys()
            if unknown:
                valid_str = ", ".join(sorted(props.keys())) or "(none)"
                raise ToolError(
                    enrich_error_message(
                        f"Unknown arguments: {', '.join(sorted(unknown))}. Valid parameters for '{name}': {valid_str}."
                    )
                )
        return name, arguments

    # Admission only. No preflight, reordering or retry. The outer batch never
    # owns a lease budget: each real child or native plan has its own dispatch.
    _SHORT_TURNS316 = frozenset({
        "cubase_batch", "cubase_status", "project_history",
        "transport_control", "audio_listen", "audio_export_render", "mixer_meters_read", "media_preview",
        "cubase_launch", "project_open", "project_create", "project_switch", "project_close",
        "cubase_ui", "cubase_window_capture", "cubase_command",
    })

    def _read_turn315(self, name, arguments=None):
        from .core.mailbox import _read_turn315
        args = arguments if isinstance(arguments, dict) else {}
        short = name in self._SHORT_TURNS316
        if name == "track_preset":
            # MediaBay load has its own deadline. A job is a status observation.
            short = args.get("action") not in ("inspect", "restore_outputs", "save")
        elif name == "undo_edit":
            # Unqualified history heads can belong to another edit after a wait.
            short = not (args.get("request_id") and args.get("scope") in
                         ("midi_batch", "track_creation", "track_removal", "mixer_undo"))
        owner = None
        if not short and self.has_stacks and not self._args_for_15() and self._tool_manager.get_tool(name) is not None:
            owner = getattr(self, "_lease_mailbox315", None)
        return _read_turn315(owner, check_cancelled)

    @_receipt_trace.capture
    async def call_tool(self, name, arguments, context=None):
        if _changes.waiting(name, arguments):
            return await _changes.poll(self.call_tool, name, arguments, context)
        try:
            if name == "cubase_status" and self._call_gate().locked() and not _IN_BATCH.get():
                self._prepare_dispatch(name, arguments)
                # Only this narrow observation can bypass the writer. Never run status() or
                # publish a main request while a project open owns the tool gate.
                observe = getattr(self, "_open_observer", None)
                pending = await asyncio.to_thread(observe) if observe else None
                if pending:
                    return CallToolResult(structured_content=pending,
                                          content=[TextContent(type="text", text=json.dumps(pending, ensure_ascii=False))])
            if (name == "audio_export_render" and type(arguments) is dict
                    and arguments.get("action") == "mixdown_cancel" and self._call_gate().locked()):
                # Never enter the writer's mailbox. A stop for untouched stems
                # can signal only the client event for this exact start request.
                name, arguments = self._prepare_dispatch(name, arguments)
                token = _OBSERVE_BUSY_CANCEL.set(True)
                try:
                    return await super().call_tool(name, arguments, context)
                finally:
                    _OBSERVE_BUSY_CANCEL.reset(token)
            if _IN_BATCH.get() or (name == "audio_export_render" and type(arguments) is dict
                                   and arguments.get("action") == "mixdown_status"):
                name, arguments = self._prepare_dispatch(name, arguments)
                with self._read_turn315(name, arguments):
                    return await super().call_tool(name, arguments, context)
            async with self._call_gate():
                name, arguments = self._prepare_dispatch(name, arguments)
                with self._read_turn315(name, arguments):
                    result = await super().call_tool(name, arguments, context)
        except ToolError as exc:
            # The SDK wraps ToolError once. Preserve isError and a typed reason across
            # the SDK boundary, including nested calls. Never parse a window title.
            busy = exc if isinstance(exc, (_ModalBusy, _VerifiedRefusal)) else exc.__cause__
            if not isinstance(busy, (_ModalBusy, _UnsettledWrite, _VerifiedRefusal)):
                raise
            return CallToolResult(is_error=True, structured_content=busy.detail,
                                  content=[TextContent(type="text", text=str(busy))])
        return self._with_repeat_hint(name, arguments or {}, result)

    def _with_repeat_hint(self, name: str, arguments: dict[str, Any], result: Any) -> Any:
        """Blind r36c: 30 single audio_event_edit calls, cubase_batch used twice. When the model makes the 3rd call in a
        row of the same write tool with the same argument names (and action), the result gets one line saying how to do
        the rest in one call. Read-only tools, errors and calls inside a batch are not counted."""
        tool = self._tool_manager.get_tool(name)
        annotations = getattr(tool, "annotations", None)
        # The SDK's ToolAnnotations field is read_only_hint (readOnlyHint is only its JSON alias).
        read_only = bool(getattr(annotations, "read_only_hint", None) or getattr(annotations, "readOnlyHint", None))
        if name == "mixer_meters_read" and not any(arguments.get(k) is not None for k in ("play_from", "play_seconds")):
            read_only = True
        if tool is None or read_only or getattr(result, "is_error", False) or self._is_hidden("cubase_batch"):
            return result  # reads and failed calls in between do not break a run of the same write
        # Instructions for combining single writes are noise after a real multi-item call.
        if (_already_batched(arguments) or name in _batch.NOT_BATCHABLE
                or _batch.failure_of(getattr(result, "structured_content", None))):
            self._repeat_run = []
            return result
        shape = (name, tuple(sorted(arguments)), arguments.get("action") if isinstance(arguments.get("action"), str) else None)
        run = getattr(self, "_repeat_run", [])
        run = run + [(shape, arguments)] if run and run[-1][0] == shape else [(shape, arguments)]
        self._repeat_run = run[-12:]
        n = len(run)
        if n != _REPEAT_HINT_AT and (n < _REPEAT_HINT_AT or (n - _REPEAT_HINT_AT) % 10):
            return result
        varying = [k for k in shape[1] if len({json.dumps(a.get(k), sort_keys=True, default=str) for _, a in run[-3:]}) > 1]
        each = ", ".join(f"'{k}': [...]" for k in varying[:3]) or "'<argument>': [...]"
        own = _REPEAT_FORMS.get((name, shape[2])) or _REPEAT_FORMS.get((name, None))
        hint = (f"This is call {n} in a row of {name}" + (f"(action='{shape[2]}')" if shape[2] else "") + ". One call can do "
                "the rest: " + (f"{own}; or " if own else "") + "cubase_batch(steps=[{tool, args}, ...]) - one step with "
                f"for_each={{{each}}} runs it once per value; or cubase_batch(code=...) with a loop when each call "
                "depends on a result.")
        sc = getattr(result, "structured_content", None)
        if not isinstance(sc, dict):
            return result
        try:
            from mcp.types import TextContent
            content = list(getattr(result, "content", None) or []) + [TextContent(type="text", text=f"hint: {hint}")]
            return result.model_copy(update={"structured_content": {**sc, "hint": hint}, "content": content})
        except Exception:  # noqa: BLE001 - a hint must never break a result
            return result


_AUDIO_EVENT_ALIASES = {"audio_event_duplicate": "duplicate", "audio_event_split": "split", "audio_event_move": "move",
                         "audio_event_fades": "set_fades", "audio_event_properties": "set_properties",
                         "audio_crossfade": "crossfade"}
_TOOL_NAME_HINTS = {"audio_event_delete": "audio_events_delete(events=[...])"}
_REPEAT_HINT_AT = 3
# Tool-own ways to do many in one call (the repeat hint names them before cubase_batch).
def _already_batched(arguments: dict) -> bool:
    return bool(arguments.get("repeat") or any(
        isinstance(arguments.get(k), (list, tuple)) and len(arguments[k]) > 1
        for k in ("position", "start", "positions", "notes", "controls", "events", "steps", "edits",
                  "points", "tracks", "parameters", "parts", "jobs", "targets", "event_ids", "ids")))


_REPEAT_FORMS = {
    ("audio_event_edit", "duplicate"): "position=[...] or repeat={every, count}",
    ("part_duplicate", None): "start=[...] or repeat={every, count}",
    ("midi_add_notes", None): "all notes in one notes=[...], or repeat={every, count}",
    ("automation_edit", "edit_point"): "for different values on one lane use action='edit_points', edits=[{point_id, db|linear_gain|normalized|option}, ...]",
    ("automation_edit", "add_points"): "all points in one points=[...], or offset + repeat/follow",
    ("mixer_edit", None): "edits=[...] with every channel",
    ("plugin_parameters_set", None): "parameters=[...] with every parameter",
    ("tracks_create", None): "tracks=[...]",
}


_NON_RETRIABLE_NEEDLES = (
    "effective_priority_mismatch",
    "complete_selected_root_midi_or_folder_midi_subtree",
    "unsupported_operation",
    "does not advertise",
    "does not support",
    "overwrite_refused",
    "unnamed_project_refused",
    "native_application_singleton_type_mismatch",
    "has no audio mixer channel",
    "source_track_has_no_renderable_audio_events",
    "previous_render_in_place_receipt_must_be_retained_or_undone",
    "channel_automation_unqualified_mixer_owner",
)


_TOOL_LOCK = threading.RLock()


from . import facade as _facade  # noqa: E402


_STUDIOS: list = []  # fallback for ID resolution and history when a tool is not a bound method


def _fallback_studio():
    return _STUDIOS[-1] if _STUDIOS else None


def _unpublished222(exc, holder, scope):
    """A local bridge refusal before this nested call published a write."""
    if (not holder or not hasattr(scope, "_step_aliases222")
            or len(scope.fold_owners) < 2 or any(map(_published, holder))):
        return None
    cause = exc.__cause__
    if isinstance(cause, ToolError):
        cause = cause.__cause__  # SDK wrapper
    if (type(cause) is BridgeError and cause.outcome == "not_submitted"
            and cause.request_id is None and cause.pending_batch is None):
        return {"status": "refused", "outcome": "not_submitted", "submitted": False,
                "written": False, "error": str(exc), "automatic_retry_allowed": False, "retryable": False}
    return None


def _tell_step_wait(exc, writes) -> None:
    """An error has no field for the wait: its words say it."""
    waited = getattr(writes, "step_wait", None)
    if waited and exc.args and isinstance(exc.args[0], str):
        told = [f"It waited {waited['ms']} ms for Cubase's open modulation step."] if waited["ms"] else []
        exc.args = (" ".join([exc.args[0], *told, *filter(None, [writes.step_wait_note()])]), *exc.args[1:])


class _VerifiedRefusal(ToolError):
    """The adapter and the verified native refusal identify this exact request."""
    def __init__(self, error, proof):
        rid, op, code = proof[:3]
        self.detail = {"status": "refused", "outcome": "not_submitted", "request_outcome": "not_submitted",
                       "written": False, "submitted": False, "result_unknown": False, "retryable": False,
                       "automatic_retry_allowed": False, "request_id": rid, "operation": op, "reason": code,
                       "error": str(error)}
        if len(proof) == 4:
            why = proof[3]
            self.detail["why"] = why
            if why not in self.detail["error"]:
                self.detail["error"] += f" ({why})"
        super().__init__(self.detail["error"])


class _UnsettledWrite(ToolError):
    """Preserve the bridge's own outcome instead of presenting an unsafe generic retry hint."""

    def __init__(self, error, earlier=()):
        detail = {"status": "incomplete", "outcome": getattr(error, "outcome", None) or "unknown",
                  "automatic_retry_allowed": False, "retryable": False}
        if getattr(error, "request_id", None) is not None:
            detail["request_id"] = str(error.request_id)
        if getattr(error, "pending_batch", None):
            detail["pending_batch"] = error.pending_batch
        side_effect = getattr(error, "detail", None) if type(error).__name__ == "ProbeSideEffect" else None
        if isinstance(side_effect, dict) and side_effect:
            # param_display.ProbeSideEffect: the raw native evidence (restore_failures with original/current values,
            # setter_called, instance difference) stays machine-readable next to the message.
            # A conversion trial is not the requested parameter edit. A missing read
            # cannot prove either that a value changed or that it was restored.
            detail["display_probe"] = {**side_effect, "requested_value_submitted": False}
            if side_effect.get("restore_failures") or side_effect.get("restoration_unconfirmed"):
                detail["restore_confirmed"] = False
                if detail["outcome"] == "unknown":
                    detail.update(result_unknown=True, restored=None)
                else:
                    detail.update(written=True, restored=False, write_kind="display_probe")
        # A direct plugin request is logged on publication, before the adapter can
        # report a pre-setter refusal. Keep the actual write log intact for retry guards.
        rid = detail.get("request_id")
        # Only the last publication of this exact, verified pre-call refusal.
        # Keep the real ledger and every earlier action, including duplicate IDs.
        lane_proof = getattr(error, "_refused_ensure_lane", None)
        if (earlier and not side_effect and isinstance(error, BridgeError) and error.outcome == "not_submitted"
                and error.pending_batch is None and type(error.request_id) is int and error.request_id > 0
                and type(lane_proof) is tuple and len(lane_proof) == 3
                and lane_proof[:2] == ("ensure_channel_automation_lane", rid)
                and earlier[-1] == f"ensure_channel_automation_lane (request {rid})"
                and not any(str(item).endswith(f" (request {rid})") for item in earlier[:-1])):
            earlier = earlier[:-1]
            detail.update(operation=lane_proof[0], request_outcome="not_submitted", native_error=lane_proof[2])
            if not earlier:
                detail.update(written=False, submitted=False, result_unknown=False)
        elif (lane_proof is None and earlier and not side_effect and isinstance(error, BridgeError) and error.outcome == "not_submitted"
                and not error.pending_batch and rid and rid.isascii() and rid.isdecimal() and int(rid) > 0
                and earlier[-1] in (f"set_plugin_parameters (request {rid})", f"set_plugin_parameter (request {rid})",
                                    f"export_midi_file_headless (request {rid})")
                and earlier[-1] not in earlier[:-1]):
            earlier = earlier[:-1]
            detail["request_outcome"] = "not_submitted"
            if not earlier:
                detail.update(written=False, result_unknown=False)
        if (earlier and not side_effect and isinstance(error, BridgeError) and error.outcome == "unknown"
                and not error.pending_batch and rid and rid.isascii() and rid.isdecimal() and int(rid) > 0
                and earlier[-1] not in earlier[:-1]):
            for operation in ("add_modulation_routing", "set_modulation_routing", "set_modulation_routing_active", "remove_modulation_routing"):
                if earlier[-1] == f"{operation} (request {rid})":
                    earlier = earlier[:-1]
                    detail.update(operation=operation, request_outcome="unknown", result_unknown=True)
                    break
        if earlier:
            detail["earlier_writes"] = list(earlier)
            if detail["outcome"] == "not_submitted":
                detail.update(outcome="unknown", request_outcome="not_submitted")
        risk = _receipt(detail)
        text = str(error)
        if earlier and isinstance(error, PreWriteRefusal):      # its own words are about its one request, script mode reads them as about the call
            text = "Earlier requests of this call were sent. This one wrote nothing: " + text.removeprefix("Nothing was written: ")
        detail.update(risk.flags(), error=f"{text} {risk.advice()}")
        self.detail = detail
        super().__init__(detail["error"])


class _ModalBusy(ToolError):
    """Keep a refused native request separate from earlier work in a composite tool."""

    def __init__(self, exc: ModalDialogUp, writes: list):
        if turn := _coop.current():
            turn.modal_handoff()
        message = str(exc)
        if writes:
            _coop.unresolved()
            message += f" {len(writes)} earlier write request(s) may have taken effect. Read back before resuming."
        else:
            message += " " + NOTHING_WRITTEN_MARK
        self.detail = {"status": "incomplete" if writes else "busy", "busy": True,
                       "reason": "modal_dialog_open", "request_id": str(exc.request_id),
                       "request_outcome": exc.outcome, "dialogs": exc.names, "error": message,
                       "deferred_by_user_activity": not writes, "earlier_writes": list(writes),
                       "result_unknown": bool(writes)}
        super().__init__(message)


def _history_label(fn, args=(), kwargs=None) -> str:
    from .core.undo_guidance import label
    return label(getattr(fn, "__name__", "edit"), args, kwargs or {})


def _settled_curves202(name, out, scope):
    group=out.get("history_fold")
    batch=name=="cubase_batch"
    if not isinstance(group,dict) or group.get("skipped") or group.get("folded") is False:
        # A compose call may create the Part or track as well. Its local MIDI
        # passes cannot state an overall count for those preceding steps.
        placed = out.get("part_used")
        if not batch and (out.get("created_part_id") or out.get("created_track_id")
                          or (isinstance(placed,dict) and placed.get("created") is True)):
            out=dict(out)
            out.pop("one_host_undo_step",None)
            if scope.separate_steps_known and scope.entries and not scope.in_take:
                out["undo_steps"]=len(scope.entries)+scope.separate_steps
            else:
                out.pop("undo_steps",None)
        return out
    key=group.get("resulting_entry")
    proven=(group.get("ok") is True and group.get("folded") is True and
            "undo_steps" in group and key and scope.entries==[key])
    covered=set(scope.entry_txns.get(key,())) if proven else set()
    owner=scope.fold_owners.get(key) if proven else None
    alias=out.get("undo")
    rid=alias.get("request_id") if isinstance(alias,dict) and alias.get("scope")=="midi_batch" else None

    def settled(item):
        hist=item.get("curve_history")
        if not isinstance(hist,dict) or not hist.get("passes"):
            return item
        ids={p["request_id"] for p in hist["passes"] if p.get("native_steps")==1}
        if proven and ids.isdisjoint(covered):
            return item
        item=dict(item)
        view=item["curve_history"]=dict(hist)
        for k in ("undo_order_if_current","scope","note"):
            view.pop(k,None)
        if not proven:
            # A missing fold response can mean the fold committed. Neither an
            # insertion ID nor a curve ID proves the resulting top.
            view.update(grouping="fold_unconfirmed",note="Check project_history. Do not repeat edits or assume the step count.")
            for k in ("one_host_undo_step","undo_steps","undo","undo_note"):
                item.pop(k,None)
            return item
        if owner:
            view["fold_owner_request_id"]=owner
        if batch or not ids or ids!=covered or hist.get("grouping") not in ("separate","single"):
            item.pop("one_host_undo_step",None)
            view.update(grouping="shared_fold" if ids<=covered else "partial_fold",
                        note="See the outer history_fold. Undo of that step affects the entire group.")
        else:
            view["grouping"]="folded"
            item["one_host_undo_step"]=True
            if rid in covered:
                view.update(scope="midi_batch",undo_order_if_current=[rid])
        return item

    if not batch:
        return settled(out)
    changed=False
    for step in out.get("steps") or ():
        if not isinstance(step,dict) or step.get("tool") not in (
                "midi_compose","midi_add_notes","midi_add_controls","midi_add_lane_points"):
            continue
        for j,item in enumerate(step.get("items") or (step,)):
            result=item.get("result") if isinstance(item,dict) else None
            if not isinstance(result,dict):
                continue
            hist=getattr(scope,"_curve_views203",{}).get((step.get("step"),j))
            if hist is None:
                if "curve_history" in result:
                    changed=True
                    item["result"]=settled(result)
                continue
            changed=True
            # project() returns literal dotted keys. Resolve those keys again only
            # against the settled history, retaining the original user projection.
            source=dict(result,curve_history=hist)
            final=settled(source)
            if final is source:
                continue
            from .core.batch import lookup, StepFailed
            for key in result:
                path=[s for s in key.split(".") if s]
                if not path:
                    # Legacy lookup of an empty path returns the entire result.
                    if isinstance(result[key],dict) and result[key].get("curve_history") is hist:
                        whole=settled(result[key])
                        if proven and "undo_steps" in whole:
                            whole["pre_fold_undo_steps"]=whole.pop("undo_steps")
                        final[key]=whole
                    continue
                if path[0]=="curve_history":
                    try:
                        final[key]=lookup(final,key,key)
                    except StepFailed:
                        final.pop(key,None)
                elif path[0] in ("one_host_undo_step","undo_steps","undo","undo_note"):
                    final.pop(key,None)
            if "curve_history" not in result:
                final.pop("curve_history",None)
            item["result"]=final
    if changed and not proven:
        out=dict(out)
        for k in ("undo","undo_note","undo_steps"):
            out.pop(k,None)
    return out


def _undo_hint(name, out, scope, wrote):
    from .core.undo_guidance import describe
    try:
        result = describe(name, out, scope, wrote)
        if scope is not None and isinstance(result, dict) and ("curve_history" in result or name=="cubase_batch"):
            return _settled_curves202(name, result, scope)
        return result
    except (ValueError, KeyError, TypeError, AttributeError, OverflowError):
        # An unusual or incomplete adapter reply must not turn a real edit into a failed tool call.
        return out


def _recording_now(since_ns: int = 0) -> bool:
    """True when this call already saw Cubase recording: a transport read made inside the call, or a native write reply
    that carries `recording` (bridge build 37+). Never an extra exchange (pass 3 decision). Writes are never refused
    for recording (owner decision); the result only says so."""
    from .core.mailbox import TRANSPORT_SEEN
    return bool(since_ns) and TRANSPORT_SEEN["ns"] >= since_ns and TRANSPORT_SEEN["recording"] is True


# Blind regress (d2): argument names models used for an existing parameter of the same tool. Applied only when the
# real parameter is not given too; a value map turns the model's word into the parameter's value.
_ARG_ALIASES: dict[str, dict[str, tuple[str, dict[str, str] | None]]] = {
    "audio_import": {"sound_id": ("media_id", None), "file_path": ("source_path", None), "path": ("source_path", None)},
    # blind d6 (C5): media_search returns sound_id; media_preview takes the same id
    "media_preview": {"sound_id": ("media_id", None)},
    "routing_read": {"channel": ("target", None)},
    "routing_set": {"target": ("channel", None)},
    # blind d5 (52.1): duplicate with repeat + start='9:2:240' meant the first copy's position
    "audio_event_edit": {"start": ("position", None), "positions": ("position", None)},
    "plugin_slot_control": {"kind": ("section", {
        "instrument": "Instrument", "instruments": "Instrument", "vsti": "Instrument",
        "effect": "Inserts", "effects": "Inserts", "insert": "Inserts", "inserts": "Inserts",
        "strip": "Strips", "strips": "Strips", "channel_strip": "Strips", "channel strip": "Strips",
        "modulator": "Modulators", "modulators": "Modulators", "track modulator": "Modulators", "track_modulator": "Modulators"})},
}


_POSITION_ARGS = frozenset({"position", "positions", "start", "end", "left", "right", "play_from", "at", "to", "from_"})
_POS_KEYS = frozenset({"bar", "beat", "sixteenth", "tick"})


def _schema_accepts(schema: Any, kind: str) -> bool:
    """Does a (compacted) JSON schema accept a value of JSON type `kind` (also through anyOf/oneOf)?"""
    if not isinstance(schema, dict):
        return False
    t = schema.get("type")
    if t == kind or (isinstance(t, list) and kind in t):
        return True
    return any(_schema_accepts(x, kind) for key in ("anyOf", "oneOf") for x in schema.get(key) or [])


def _array_items(schema: Any) -> list[dict]:
    if not isinstance(schema, dict):
        return []
    out = [schema["items"]] if schema.get("type") == "array" and isinstance(schema.get("items"), dict) else []
    for key in ("anyOf", "oneOf"):
        for x in schema.get(key) or []:
            out += _array_items(x)
    return out


def _int_like(v: Any) -> int | None:
    if isinstance(v, bool):
        return None
    if isinstance(v, int):
        return v
    if isinstance(v, float) and v.is_integer():
        return int(v)
    if isinstance(v, str) and v.strip().isdigit():
        return int(v.strip())
    return None


def _bbt(v: Any) -> Any:
    """{bar, beat, tick} -> 'bar:beat:tick'; {bar, beat, sixteenth, tick} -> Cubase's 'bar.beat.16th.tick' (ints,
    integral floats or digit strings); anything else unchanged."""
    if not isinstance(v, dict) or "bar" not in v or not set(v) <= _POS_KEYS:
        return v
    bar, beat, tick = _int_like(v.get("bar")), _int_like(v.get("beat", 1)), _int_like(v.get("tick", 0))
    if bar is None or beat is None or tick is None:
        return v
    if "sixteenth" in v:
        s = _int_like(v.get("sixteenth"))
        return v if s is None else f"{bar}.{beat}.{s}.{tick}"
    return f"{bar}:{beat}:{tick}"


def _normalize_positions(args: dict[str, Any], props: dict[str, Any]) -> dict[str, Any]:
    """Blind d5 (52.1): a position given as {bar, beat, tick}, or a list of them, where the tool takes 'bar:beat:tick'
    strings (e.g. audio_event_edit position=[{...}, {...}]) is read as those strings instead of failing validation."""
    out = None
    for key, value in args.items():
        schema = props.get(key)
        if key not in _POSITION_ARGS or schema is None:
            continue
        new = value
        if isinstance(value, dict) and _schema_accepts(schema, "string"):
            new = _bbt(value)
        elif isinstance(value, list) and any(isinstance(x, dict) for x in value):
            if any(_schema_accepts(it, "string") for it in _array_items(schema)):
                new = [_bbt(x) for x in value]
        if new is not value:
            out = dict(args) if out is None else out
            out[key] = new
    return args if out is None else out


_SLOT_KIND_ALIASES = {
    "plugins_read_slots": {"instrument": "instruments", "insert": "inserts", "effect": "inserts", "effects": "inserts"},
    "plugin_load": {"instruments": "instrument", "inserts": "effect", "insert": "effect", "effects": "effect"},
    "plugin_remove": {"instruments": "instrument", "inserts": "effect", "insert": "effect", "effects": "effect"},
}


_EMPTY_TO_NONE_BY_TOOL: dict[str, frozenset[str]] = {
    "project_switch": frozenset({"open_path", "target_root"}),
    "project_close": frozenset({"target_root"}),
    "project_save": frozenset({"name", "target_path", "project_id"}),
    "midi_file_io": frozenset({"part", "position"}),
    "audio_export_render": frozenset({
        "directory", "file_stem", "channel", "start", "end",
        "status_token", "stop_after_request_id", "project_id", "track", "render_type",
    }),
    "expression_map": frozenset({"file_path", "output_path", "source_sha256", "track", "project_id", "map", "part"}),
    "part_edit": frozenset({"part", "position", "crossing_note_policy", "target_track"}),
    "audio_event_edit": frozenset({"target_track", "right_event"}),
    "project_copy_paste": frozenset({"target_track", "target_part", "source_part", "position", "name"}),
    "sidechain_connect": frozenset({"source_channel"}),
    "mixer_send_edit": frozenset({"destination"}),
    "tracks_group_to_folder": frozenset({"folder_name"}),
    "project_select": frozenset({"range_action", "part", "note_action", "project_id"}),
    "track_organize": frozenset({"track", "target_folder", "before_track", "scope"}),
    "arrangement_read": frozenset({"track"}),
    "project_history": frozenset({"request_id", "cursor"}),
    "undo_edit": frozenset({"request_id"}),
    "mixer_read": frozenset({"channel"}),
    "mixer_meters_read": frozenset({"channel"}),
    "plugins_read_slots": frozenset({"channel"}),
    "track_preset": frozenset({"preset", "job_id"}),
    "midi_read_notes": frozenset({"part", "track", "part_at", "start", "end"}),
    "midi_read_controls": frozenset({"part", "track", "part_at", "start", "end"}),
    "midi_read_lanes": frozenset({"part", "track", "part_at", "start", "end"}),
    "note_expression_read": frozenset({"part", "channel"}),
    "note_expression_edit": frozenset({"part", "note_id"}),
    "midi_add_notes": frozenset({"part", "track"}),
    "midi_edit_notes": frozenset({"part", "track", "part_at"}),
    "midi_transform_notes": frozenset({"part", "track", "part_at", "start", "end", "anchor", "key_note", "old_ref_key_note", "root_key"}),
    "midi_delete_events": frozenset({"part", "track", "part_at", "start", "end"}),
    "midi_add_controls": frozenset({"part", "track", "part_at"}),
    "midi_edit_controls": frozenset({"part", "track", "part_at", "start", "end"}),
}


def _apply_arg_aliases(name: str, args: dict[str, Any], *, partial: bool = False, modulators: bool = False, on15: bool = False) -> dict[str, Any]:
    empty_fields = _EMPTY_TO_NONE_BY_TOOL.get(name)
    if empty_fields and any(isinstance(args.get(k), str) and not args[k].strip() for k in empty_fields):
        args = {k: (None if k in empty_fields and isinstance(v, str) and not v.strip() else v) for k, v in args.items()}
    if name == "plugin_parameters_set" and modulators and not on15 and not args.get("parameters"):
        values = args.get("step_values")
        if values is None or isinstance(values, list) and not any(v is not None for v in values):
            raise ValueError("Give parameters or at least one Step Modulator value in step_values.")
        if "parameters" in args and args["parameters"] in (None, []):
            args = {k: v for k, v in args.items() if k != "parameters"}
    if (name == "midi_transform_notes" and args.get("preview")
            and (on15 or args.get("action") not in ('strum', 'delete_identical_notes', 'trim_overlaps_same_pitch', 'trim_overlaps_by_onset', 'nudge', 'nudge_start', 'nudge_end', 'reverse_onsets', 'trim_start', 'trim_end', 'quantize_lengths')
                 and not (partial and _batch.find_refs(args.get("action"))))):
        raise ValueError("Use preview on 16 with strum, cleanup, trim, nudge, reverse_onsets or quantize_lengths. No edit sent.")
    if not on15 and name == "midi_transform_notes":
        action = args.get("action")
        _transpose_only = ("use_range", "use_scale_correction", "top_note", "bottom_note", "key_note", "old_ref_key_note", "old_scale_number")
        _length_only = ("legato_mode",)
        _scale_only = ("root_key", "show_scale_guides", "snap_pitch_editing", "snap_live_input", "use_chord_track", "chord_track_mode")
        if action == "native_transpose_settings":
            if args.get("semitones") is not None and type(args["semitones"]) is not int and not (
                    partial and _batch.find_refs(args["semitones"])):
                raise ValueError("Use an integer for semitones.")
            allowed = ("action", "part", "semitones", "scale_number", "preview", *_transpose_only)
            extra = [k for k, v in args.items() if v is not None and k not in allowed]
            if extra:
                raise ValueError(f"native_transpose_settings does not take {', '.join(extra)}. No edit sent.")
        elif not (partial and _batch.find_refs(action)) and any(args.get(k) is not None for k in _transpose_only):
            raise ValueError("Use transpose preference fields with native_transpose_settings.")
        if action == "native_length_settings":
            allowed = ("action", "part", "legato_mode", "preview")
            extra = [k for k, v in args.items() if v is not None and k not in allowed]
            if extra:
                raise ValueError(f"native_length_settings does not take {', '.join(extra)}. No edit sent.")
        elif not (partial and _batch.find_refs(action)) and any(args.get(k) is not None for k in _length_only):
            raise ValueError("Use legato_mode with native_length_settings.")
        if action == "native_scale_settings":
            allowed = ("action", "part", "scale_number", "preview", *_scale_only)
            extra = [k for k, v in args.items() if v is not None and k not in allowed]
            if extra:
                raise ValueError(f"native_scale_settings does not take {', '.join(extra)}. No edit sent.")
        elif not (partial and _batch.find_refs(action)) and any(args.get(k) is not None for k in _scale_only):
            raise ValueError("Use Scale Assistant fields with native_scale_settings.")
        if (action not in ("native_transpose_settings", "native_scale_settings")
                and not (partial and _batch.find_refs(action))
                and args.get("scale_number") is not None):
            raise ValueError("Use scale_number with native_transpose_settings or native_scale_settings.")
        if action == "native_strum_settings":
            allowed = ("action", "part", "event_ids", "start_strength_pct", "end_strength_pct", "preview", "strum_fields", "max_spread", "keep_end", "start_enabled", "end_enabled", 'start_slope_pct', 'end_slope_pct', 'target_position_pct')
            extra = [k for k, v in args.items() if k not in allowed and v is not None]
            if extra:
                raise ValueError(f"native_strum_settings does not take {', '.join(extra)}. No edit sent.")
        elif (not (partial and _batch.find_refs(action)) and
              any(args.get(k) is not None for k in ("start_strength_pct", "end_strength_pct", "strum_fields", "max_spread", "keep_end", "start_enabled", "end_enabled", 'start_slope_pct', 'end_slope_pct', 'target_position_pct'))):
            raise ValueError("Strength percentages require action='native_strum_settings'. No edit sent.")
    # The SDK fills transform defaults after this point. Only raw arguments
    # distinguish an omitted setting from an explicit strength=1 or slope=0.
    if (not on15 and name == "midi_transform_notes"
            and args.get("action") in ("native_strum_apply", "native_strum_reset")):
        controls = ("strength", "slope", "position_pct", "max_spread_ticks", "fixed_note_ends", "velocity_slope")
        extra = [k for k, v in args.items() if k in controls
                 and v is not None and not (partial and _batch.find_refs(v))]
        if extra:
            raise ValueError(f"{args['action']} cannot use {', '.join(extra)}. No Strum command was sent. "
                             "Use the current Key Editor selection, optionally checked by part and event_ids. "
                             "Apply uses the current panel settings. For calculated note timing use action='strum'.")
    if name == "project_select" and any(args.get(k) is not None for k in ("note_ids", "note_action", "part", "project_id")):
        if on15:
            raise ValueError("Per-note selection requires Cubase 16.")
        if not partial:
            from .core.host16_note_selection import validate
            validate(args.get("note_ids"), args.get("add", False),
                     *(args.get(k) for k in ("tracks", "parts", "audio_events", "audio_parts", "time_range", "range_action")),
                     note_action=args.get("note_action"))
    if name == "project_select" and args.get("range_action") is not None:
        if on15:
            raise ValueError("project_select range_action requires Cubase 16.")
        if not partial:
            from .core.host16_range import validate_action409
            validate_action409(args["range_action"],args.get("time_range"))
    if name == "project_select" and args.get("time_range") is not None:
        if on15:
            raise ValueError("project_select time_range requires Cubase 16.")
        if not partial:
            _validate_range404(args["time_range"], args.get("tracks"), args.get("parts"), args.get("audio_events"),
                               args.get("audio_parts"), args.get("add", False))
    if (not on15 and name == "track_organize" and args.get("action") in _versions399.ACTIONS
            and args.get("tracks") == "@selected"):
        args = {**args, "tracks": ["@selected"]}
    if not on15 and not partial:
        if name == "media_search" and args.get("kind") in ("audio", "sample"):
            # Keep the catalog and cursor on one sample query, with no rhythm filter.
            if args.get("sound_types") not in (None, [], ["sample"]):
                raise ValueError("kind='audio' means sound_types=['sample']. For mixed types omit kind.")
            args = {**args, "kind": None, "sound_types": ["sample"]}
        if (name == "track_organize" and args.get("action") == "read_color"
                and all(args.get(key) is None for key in ("track", "tracks", "scope"))):
            args = {**args, "scope": "selection"}
    if not on15 and name in ("track_preset", "expression_map"):
        if args.get("tracks") == "@selected":
            args = {**args, "tracks": ["@selected"]}
        if name == "track_preset" and args.get("track_ids") == "@selected":
            args = {**args, "track_ids": ["@selected"]}
    if on15:
        if name in ("tracks_create","project_create"):
            from .core.track_create import require_create15
            require_create15(args.get("tracks"))
        if name == "track_organize" and args.get("action") in _versions399.ACTIONS:
            raise ValueError(f"track_organize {args['action']} requires Cubase 16.")
        if name == "track_organize" and args.get("action") in ("move_to_new_stack", "set_layer_filters"):
            from .core.instrument_stack import ALTERNATIVE
            raise ValueError(f"track_organize {args['action']} requires Cubase 16. {ALTERNATIVE}")
        if name == "mixer_read" and isinstance(args.get("fields"), (tuple, list)):
            from .core.mixer_text import PRE_FIELDS
            unsupported = [k for k in args["fields"] if isinstance(k, str)
                           and (k in ("modulators", "sends") or k in PRE_FIELDS)]
            if unsupported:
                raise ValueError(f"Cubase 15 mixer_read does not expose {', '.join(dict.fromkeys(unsupported))}. "
                                 "Omit those fields or use Cubase 16.")
        if name == "automation_edit" and (args.get("thin") is not None or args.get("boundary") == "hard_edges"):
            raise ValueError("Cubase 15 automation_edit does not publish thin or boundary=hard_edges. Omit thin and use a published boundary.")
        # Literal values can be checked even with other arguments unresolved.
        # Result references and for_each placeholders are checked again on expansion.
        if name == "plugin_slot_control":
            kinds = _ARG_ALIASES[name]["kind"][1]
            if args.get("section") == "Modulators" or kinds.get(str(args.get("kind")).strip().casefold()) == "Modulators":
                raise ValueError("Track modulators require Cubase 16. Use section=Inserts, Strips or Instrument on Cubase 15.")
        if name in ("plugins_search", "plugin_load", "plugin_remove") and args.get("kind") == "modulator":
            raise ValueError("kind=modulator requires Cubase 16.")
        if name == "mixer_edit" and isinstance(args.get("edits"), (list, tuple)):
            if any(isinstance(row, dict) and row.get("modulation") is not None for row in args["edits"]):
                raise ValueError("mixer_edit modulation requires Cubase 16.")
    if name == "plugin_slot_control" and not partial:
        for field in ("script", "curve"):
            if args.get(field) is not None and args.get("action") != "set_" + field:
                raise ValueError(f"{field} belongs to set_{field}.")
    if name == "plugin_slot_control" and args.get("action") in ("inspect_curve", "set_curve", "inspect_script", "set_script"):
        if on15:
            raise ValueError("Editing track modulator data requires Cubase 16.")
        if "section" not in args and "kind" not in args:
            args = dict(args, section="Modulators")
    if name == "plugin_slot_control" and args.get("action") == "save_snapshot":
        if on15:
            raise ValueError("Modulator snapshots require Cubase 16.")
        if not partial:
            kinds = _ARG_ALIASES[name]["kind"][1]
            section = args.get("section", kinds.get(str(args.get("kind")).strip().casefold()))
            if section != "Modulators" or not args.get("preset_path"):
                raise ValueError("Use section='Modulators' and a new absolute .vstpreset preset_path for save_snapshot.")
    if name == "plugin_slot_control" and modulators:
        kinds = _ARG_ALIASES[name]["kind"][1]
        action = args.get("action")
        if (args.get("section") == "Modulators" or kinds.get(str(args.get("kind")).strip().casefold()) == "Modulators"):
            if (isinstance(action, str) and action not in ("move", "move_to_empty", "reorder", "restore_order", "inspect_power", "set_power", "inspect_controls", "set_bypass", "inspect_preset", "save_snapshot", "apply_preset", "inspect_curve", "set_curve", "inspect_script", "set_script")
                    and not (partial and _batch.find_refs(action))):
                raise ValueError("section='Modulators' takes move, reorder, restore_order, inspect_power, set_power, inspect_controls, set_bypass, inspect_preset, save_snapshot, apply_preset, inspect_curve, set_curve, inspect_script or set_script. "
                                 "Use plugin_parameters_set for settings and mixer_edit for connections "
                                 "where cubase_status.modulators shows support.")
    if name in _SLOT_KIND_ALIASES and isinstance(args.get("kind"), str):
        kind = _SLOT_KIND_ALIASES[name].get(args["kind"].strip().casefold())
        if name == "plugins_read_slots" and args["kind"].strip().casefold() in ("modulator", "modulators"):
            if on15:
                raise ValueError("Track modulator slots require Cubase 16.")
            if modulators:
                kind = "modulator"
        if kind is not None:
            args = {**args, "kind": kind}
    aliases = _ARG_ALIASES.get(name)
    if not aliases or not any(k in args for k in aliases):
        return args
    out = dict(args)
    for alias, (real, values) in aliases.items():
        if alias not in out:
            continue
        value = out.pop(alias)
        # for_each and result references have no usable values until expanded.
        if partial:
            if (modulators and name=="plugin_slot_control" and alias=="kind" and isinstance(value,str)
                    and values is not None and values.get(value.strip().casefold())=="Modulators"):
                value="Modulators"
            out.setdefault(real, value)
            continue
        if values is not None:
            value = values.get(str(value).strip().casefold())
            if value is None:
                raise ValueError(f"Unknown {alias} for {name}. Use {real}=" + ", ".join(sorted(v for v in set(values.values()) if modulators or v != "Modulators")))
        if real in out:
            if name in ("routing_read", "routing_set") and out[real] != value:
                raise ValueError(f"Conflicting channel and target. Pass one {real} for {name}.")
            if name in ("plugin_slot_control", "audio_import", "media_preview") and out[real] != value:
                raise ValueError(f"Conflicting {alias} and {real} for {name}. Specify one target.")
            continue
        out[real] = value
    return out


def _dispatch_properties(tool):
    return lean_input_schema(_compact_json_schema({
        **tool.parameters, "additionalProperties": False})).get("properties", {})


def _call_with_fresh_project_retry(fn, writes: list, *args, _check_reply=None, **kwargs):
    """Refresh a stale first read once. Never resolve a live target again in a different project."""
    from .core import host as _host
    first = [True]

    def invoke():
        if first[0]:
            first[0] = False
            answer = fn(*args, **kwargs)
        else:
            from .core import host_identity as _hid
            with _hid.no_adopt():  # R1-C1: an automatic re-run never switches to another Cubase process
                answer = fn(*args, **kwargs)
        return _check_reply(answer) if _check_reply else answer

    def stale_read_only():
        # Neither the cache hit nor a local selection hint is evidence from
        # this invocation. Only refresh before this call has seen a project.
        scope = _batch_scope.current()
        return (_host.CACHED_PROJECT_USED.get() and not _published(writes)
                and not (scope and (scope.live_context or scope.writes or scope.resume_project_id
                                    or getattr(scope, "marker_binding", None))))

    def invalidate():
        _host.forget_active_project()
        _batch_scope.note_failure()

    token = _host.CACHED_PROJECT_USED.set(False)
    try:
        # A local file must never be regenerated against a namesake in another project.
        if getattr(fn, "__name__", "") == "plugin_slot_control" and (args[0] if args else kwargs.get("action")) in ("save_snapshot", "set_curve", "set_script"):
            return invoke()
        # A mixed gesture is bound to one Part and one native receipt. Never rebase even a
        # stale pre-write refusal onto another project or Part selected by the same name.
        if kwargs.get("controls") and getattr(fn, "__name__", "") in ("midi_compose", "midi_add_notes"):
            return invoke()
        try:
            out = invoke()
        except (BridgeError, ValueError) as exc:
            if isinstance(exc, BridgeError) and (exc.outcome != "not_submitted" or exc.pending_batch):
                raise
            if (turn := _coop.current()) and turn.write and (
                    turn.refresh or turn.refreshes or turn.unknown or getattr(exc, "outcome", None) == "unknown"
                    or (turn.project_id and _host.stale_project_error(str(exc)))):
                if getattr(exc, "outcome", None) == "unknown":
                    turn.unknown = True
                raise
            if _host.stale_project_error(str(exc)):
                refresh = stale_read_only() and not getattr(exc, "no_rerun", False)
                invalidate()
                if not refresh:
                    raise
                from .core.change_notice import note
                return note(invoke(), "Active project context refreshed after a stale read. No earlier edit was sent.")
            code = _stale_snapshot_code(exc)
            if code is None or _published(writes) or getattr(exc, "no_rerun", False):
                # no_rerun: the caller named an explicit object that is gone or replaced (a stale plugin_id / channel
                # ID); the same arguments would only be refused again, and a write tool is not sent twice for it.
                raise
            # Rebuild the unfinished read once, before the first submission.
            _batch_scope.note_failure()
            return _note_stale_retry(invoke(), code)
        if isinstance(out, dict) and _receipt(out).no_retry:
            return out
        if (turn := _coop.current()) and turn.write and (
                turn.refresh or turn.refreshes or turn.unknown or (isinstance(out, dict) and (
                    out.get("result_unknown") or out.get("outcome") == "unknown" or
                    (turn.project_id and _host.stale_project_error(str(out.get("error") or "")))))):
            return out
        if (isinstance(out, dict) and out.get("status") in ("incomplete", "refused")
                and _host.stale_project_error(str(out.get("error") or ""))):
            refresh = stale_read_only() and not out.get("no_rerun")
            invalidate()
            if not refresh:
                return out
            from .core.change_notice import note
            return note(invoke(), "Active project context refreshed after a stale read. No earlier edit was sent.")
        if isinstance(out, dict) and out.get("status") in ("incomplete", "refused") and not _published(writes) \
                and not out.get("result_unknown") and not out.get("retried_after"):
            code = _stale_snapshot_code(out.get("error"))
            if code is not None:
                _batch_scope.note_failure()
                return _note_stale_retry(invoke(), code)
        return out
    finally:
        _host.CACHED_PROJECT_USED.reset(token)


_TARGET_CONFLICTS = frozenset({
    "track_or_history_changed_before_rename", "stale_or_unqualified_audio_duplicate_source",
    "stale_or_unqualified_audio_split_source", "insert_plugin_or_expected_bypass_changed_no_setter",
    "mixer_volume_expected_raw_or_display_changed", "mixer_field_session_changed", "mixer_volume_session_changed",
    "track_color_event_identity_changed", "time_signature_or_history_changed_during_read",
    "tempo_owner_payload_or_history_changed_before_staging", "transport_local_owner_or_state_changed",
    "transport_active_project_changed_during_inspect", "routing_assignment_precommit_changed_no_setter",
    "routing_assignment_session_changed_no_setter",
    "routing_assignment_CAS_tree_or_recoverable_current_option_changed_no_setter",
    "preview_context_changed_no_Remove", "parent_time_mapping_changed_repreview_no_factory",
    "plugin_point_pending_ownership_changed",
})


# Only an incomplete initial read or an unconsumed creation preview can be
# rebuilt here. A changed value, assignment, instance, owner, selection or
# history entry is a conflict. Rebuilding that comparison with the latest
# value would silently overwrite the other operator's change.
STALE_SNAPSHOT_REFUSALS = frozenset({
    "fresh_formal_track_and_name_snapshot_required",
    "preview_token_or_owner_conflict_repreview_required_zero_factory",
})


def _stale_snapshot_code(value) -> str | None:
    code = getattr(value, "code", None)
    if isinstance(code, str) and code in STALE_SNAPSHOT_REFUSALS:
        return code
    text = str(value or "")
    return next((c for c in STALE_SNAPSHOT_REFUSALS if c in text), None)


def _note_stale_retry(out, code: str):
    if isinstance(out, dict):
        from .core.change_notice import note
        out = note({**out, "retried_after_stale_refusal": code},
                   "Snapshot changed before submission. Read again and retried once.", reason_code=code)
    return out


# Only fields whose contract is literal. Keep the existing ID translation for
# channel, plugin_id, expected_plugin_id, target, destination and nested IDs.
_LITERAL_POSITIONS = {
    "project_save": 1, "track_rename": 1, "part_create": 0, "plugins_search": 1, "plugin_load": 2,
    "media_search": 0, "mediabay_cache_search": 0, "instrument_preset_load": 1, "midi_file_io": 1,
}
_LITERAL_FIELDS = frozenset((
    "name", "new_name", "part_name", "plugin_name", "control_name", "preset_name",
    "description", "query", "param_query", "title", "title_contains", "label", "text",
    "path", "target_path", "source_path", "open_path", "file_path", "output_path", "project_path",
    "preset_path", "conductor_path", "dest_path", "file_stem",
    # After schema normalization, a title or option is still user text.
    "parameter_id", "display", "option",
))
_LITERAL_TOOL_FIELDS = {
    "chords_edit": ("track", "tracks", "mode", "voice", "event_ids", "project_id", "chord", "key", "bass"),
    "plugin_load": ("plugin",),
    "media_search": ("plugin", "folder", "sound_types", "key", "cursor"),
    "mediabay_cache_search": ("category", "style"),
    "track_preset": ("preset", "roots", "output_path"),
    "expression_map": ("map",),
}


def _translate_ids(fn, value, notes: list, field=None):
    """Pass 4 (blind g6): every argument of every tool that is a plugin id or a mixer channel id handed out before
    Cubase re-issued the channel IDs (EQ re-sync, activation cycle, slot move) is translated to the current id here,
    once, for every consumer (sidechain, routing, automation, batch steps...)."""
    if isinstance(value, str):
        tool = getattr(fn, "__name__", "")
        if (field in _LITERAL_FIELDS or field in _LITERAL_TOOL_FIELDS.get(tool, ())
                or (type(field) is int and _LITERAL_POSITIONS.get(tool) == field)):
            return value
        studio = getattr(fn, "__self__", None) or _fallback_studio()
        if _facade._PLUGIN_ID_RE.fullmatch(value) and (value in _facade._PLUGIN_ID_ALIAS or (
                _facade._proven_remap(_facade._PLUGIN_ID_RE.fullmatch(value)["ch"]))) and studio is not None:
            new, _ = studio._refresh_plugin_id_outside(value)
            if new and new != value:
                notes.append({"from": value, "to": new, "kind": "plugin_id"})
                return new
            return value
        head, sep, tail = value.partition("/")
        proven = _facade._proven_remap(head)  # only a natively proven re-issue; a name-only entry is dropped
        if proven:
            new = proven + sep + tail
            notes.append({"from": value, "to": new, "kind": "channel_id"})
            return new
        return value
    if isinstance(value, list):
        return [_translate_ids(fn, v, notes, field) for v in value]
    if isinstance(value, tuple):
        return tuple(_translate_ids(fn, v, notes, field) for v in value)
    if isinstance(value, dict):
        return {k: _translate_ids(fn, v, notes, k) for k, v in value.items()}
    if hasattr(value, "model_dump") and hasattr(value, "model_copy"):
        fields = {k: getattr(value, k) for k in getattr(type(value), "model_fields", {})}
        moved = {k: _translate_ids(fn, v, notes, k) for k, v in fields.items()}
        changed = {k: v for k, v in moved.items() if v is not fields[k]}
        return value.model_copy(update=changed) if changed else value
    return value


from .core.tick_inputs import POSITION_FORMAT as _POSITION_FORMAT  # noqa: E402
_POSITION_READS = frozenset({"chords_edit", "transport_read", "arrangement_read", "audio_event_read", "automation_read", "midi_read_notes",
                             "midi_read_controls", "midi_read_lanes"})


def _refresh_display_resolution(fn) -> None:
    """d54.1: Cubase's MIDI Display Resolution for the 4-field positions (one exchange at most every 2 minutes)."""
    studio = getattr(fn, "__self__", None)
    mailbox = getattr(studio, "mailbox", None)
    if mailbox is None:
        return
    try:
        from .core import display_resolution
        from .core.host import active_project
        with mailbox.session() as session:
            from .core.host16_reads import ReadChainOnly
            try:
                scope = active_project(session)
            except ReadChainOnly as only:
                # Unsupported hosts must also reset a prior host's display unit.
                scope = display_resolution.scope16(only)
            display_resolution.refresh(session, scope)
    except ModalDialogUp:
        raise
    except Exception:  # noqa: BLE001 - a display preference never blocks the read itself
        return


# d54.1 A2: per-call timing only on request (env CUBASE_MCP_TIMING=1): a compact block, never in normal results.
_TIMING_ON_REQUEST = os.environ.get("CUBASE_MCP_TIMING") == "1"


def _compact_timing(started_ns: int, rows: list[dict]) -> dict[str, Any]:
    timing = _batch_scope.Timing()
    for row in rows:
        timing.add(row)
    return {**timing.summary(), "wall_ms": round((time.time_ns() - started_ns) / 1e6, 1)}


def _session_host_scope(fn):
    """R10-C3 (CODEX P1-1): the whole tool call sees its own session's host record (limits, profile) and UI-lane pin."""
    from .core.host_identity import session_scope
    owner = getattr(fn, "__self__", None)
    if owner is None:
        try:
            owner = _fallback_studio()
        except Exception:  # noqa: BLE001 - no studio yet: the process default applies, as before
            owner = None
    return session_scope(getattr(getattr(owner, "mailbox", None), "host_pin", None))


def _measure_product(result):
    """An optional WAV read can never turn a completed edit into a request to render again."""
    if not isinstance(result, dict):
        return
    group = result.get("results")
    for row in group if isinstance(group, list) else (result,):
        if not isinstance(row, dict):
            continue
        if row.get("status") != "completed" or row.get("ok") is False:
            continue
        name = row.get("target_path")
        meta = row.get("product_at_finish") or {}
        try:
            if not isinstance(name, str) or not name or Path(name).suffix.lower() != ".wav":
                raise ValueError("No completed WAV path in this result.")
            from .core.loudness import measure_file
            row["loudness"] = measure_file(Path(name), meta.get("bytes"))
        except Exception as exc:
            row["loudness"] = {"status": "unavailable", "reason": str(exc), "source": "wav_file"}


def _run(fn, *args, **kwargs):
    id_notes: list[dict] = []
    # A mixdown and its untouched remainder bind to the captured IDs. A channel reissued
    # under the same name during an activation cycle may belong to a different project.
    exact_export = getattr(fn, "__name__", "") == "audio_export_render" and (
        args[0] if args else kwargs.get("action")) == "mixdown_start"
    if not exact_export and (_facade._CHANNEL_ID_REMAP or _facade._PLUGIN_ID_ALIAS):
        try:
            args = tuple(_translate_ids(fn, a, id_notes, i) for i, a in enumerate(args))
            kwargs = {k: _translate_ids(fn, v, id_notes, k) for k, v in kwargs.items()}
        except ModalDialogUp as exc:
            raise _ModalBusy(exc, []) from exc
        except Exception:  # noqa: BLE001 - translation is a convenience; the tool still answers for the ids given
            id_notes = []
    # Sync tools run on worker threads, so a client's parallel calls would interleave between a tool's mailbox
    # sessions (blind r26). One tool at a time: each tool's before/after reads see only its own writes.
    holder = _NESTED_WRITES.get()
    started_ns = time.time_ns()
    clock = time.monotonic_ns()
    owns_scope = _txn.current() is None  # outermost: this call's History entries are folded at its end (build 42)
    try:
        with (_batch_scope.timing_capture(_TIMING_ON_REQUEST and holder is None) as timing,
              _TOOL_LOCK, _session_host_scope(fn), tool_call_scope() as writes, _batch_scope.tool_call(),
              _txn.deferral(label=_history_label(fn, args, kwargs), on_error="rollback") as tscope):
            if holder is not None:
                holder.append(writes)  # the same list object: it fills as the call writes
            _facade._CHANNEL_RESOLUTIONS.clear()
            _facade._NAME_RESOLUTIONS.clear()
            if getattr(fn, "__name__", "") in _POSITION_READS:
                _refresh_display_resolution(fn)
            last_entry = tscope.entries[-1] if tscope.entries else None
            from .core.marker_positions import named_positions
            with named_positions(fn, args, kwargs) as (resolved_args, resolved_kwargs, markers):
                out = _call_with_fresh_project_retry(fn, writes, *resolved_args, **resolved_kwargs)
            if markers and isinstance(out, dict):
                out = {**out, "resolved_markers": markers}
            unsettled = isinstance(out, dict) and _receipt(out).hold
            if unsettled or (isinstance(out, dict) and out.get("busy") and out.get("reason") == "modal_dialog_open"):
                _txn.handoff()
            fold = None
            if owns_scope and not unsettled and len(tscope.entries) >= 2:
                fold_owner = getattr(fn, "__self__", None) or _fallback_studio()
                fold = fold_owner.fold_scope_history(tscope)
            if owns_scope and isinstance(out, dict):
                out = _txn.history_report(out, fold, tscope)
            if isinstance(out, dict):
                # Child reverse settings remain valid as recipes. Native IDs are attached once, after any batch fold.
                out = _undo_hint(getattr(fn, "__name__", ""), out, tscope if owns_scope else None, bool(writes))
            if getattr(fn, "__name__", "") in _POSITION_READS and isinstance(out, dict):
                # d52b: once per result, what the positions in it mean (d54.1: the display resolution as read)
                from .core.tick_inputs import position_format
                out = {**out, "position_format": position_format()}
            from .core.change_notice import observe
            entry = tscope.entries[-1] if tscope.entries and not tscope.in_take else None
            project_id = getattr(_batch_scope.current(), "notice_project_id", None)
            committed = (project_id, entry) if project_id and entry and entry != last_entry else None
            out = observe(fn, kwargs, out, bool(writes), committed=committed)
            if getattr(fn, "__name__", "") in _batch_scope.PROJECT_TOOLS:
                from .core.host import forget_active_project
                forget_active_project()
            if _facade._CHANNEL_RESOLUTIONS and isinstance(out, dict):
                # Blind r34: a re-issued mixer channel ID was resolved to the channel it named.
                out = {**out, "channel_id_resolved": list(_facade._CHANNEL_RESOLUTIONS)}
            if _facade._NAME_RESOLUTIONS and isinstance(out, dict):
                # Blind r36c: a track's former name was resolved to the same (renamed) track.
                out = {**out, "name_resolved": list(_facade._NAME_RESOLUTIONS)}
    except PreWriteRefusal as exc:
        _tell_step_wait(exc, locals().get("writes"))
        if locals().get("writes"):
            raise _UnsettledWrite(exc, writes) from exc
        if exc.code in _TARGET_CONFLICTS:
            _batch_scope.note_failure()
            return {"status": "refused", "outcome": "not_submitted", "written": False,
                    "operation": exc.operation, "reason": exc.code, "retryable": False,
                    "automatic_retry_allowed": False,
                    **({"request_id": str(exc.request_id)} if exc.request_id is not None else {}),
                    "error": "Target or project context changed before submission. No change was made by this call. "
                             "Keep the current edit and inspect the target if still needed."}
        raise ToolError(str(exc)) from exc
    except ModalDialogUp as exc:
        # A modal classification never identifies the operator who opened it.
        # Do not send input, dismiss, inspect again, or resubmit the refused command.
        raise _ModalBusy(exc, writes) from exc
    except (BridgeError, ValueError, RuntimeError, FileNotFoundError) as exc:
        ledger = locals().get("writes")
        _tell_step_wait(exc, ledger)
        earlier = ledger or []
        proof = getattr(ledger, "refused_native", None)
        if (not earlier and proof and isinstance(exc, BridgeError) and exc.outcome == "not_submitted"
                and not exc.pending_batch and str(exc.request_id) == proof[0]):
            refusal = _VerifiedRefusal(exc, proof)
            refusal.detail.update(getattr(ledger, "refused_more", None) or {})
            raise refusal from exc
        if earlier or (isinstance(exc, BridgeError) and (exc.outcome != "not_submitted" or exc.pending_batch)):
            raise _UnsettledWrite(exc, earlier) from exc
        raise ToolError(enrich_error_message(str(exc))) from exc
    except ToolError:
        raise
    except Exception as exc:  # noqa: BLE001 - blind g4-b31: never let the client see a bare "Error executing tool X"
        written = len(writes) if isinstance(locals().get("writes"), list) else 0
        if written:
            raise _UnsettledWrite(exc, writes) from exc
        tail = NOTHING_WRITTEN_MARK
        raise ToolError(f"{getattr(fn, '__name__', 'tool')} failed inside the MCP server ({type(exc).__name__}: "
                        f"{exc or 'no message'}). {tail}") from exc
    if id_notes and isinstance(out, dict):
        out = {**out, "ids_translated": id_notes}
    if timing is not None and isinstance(out, dict):
        out = {**out, "timing": {**timing.summary(), "wall_ms": round((time.monotonic_ns() - clock) / 1e6, 1)}}
    if holder is None and writes and isinstance(out, dict) and _recording_now(started_ns):
        out = {**out, "recording_in_progress": True}  # owner: never blocked, only noted
    if (waited := getattr(locals().get("writes"), "step_wait", None)) and isinstance(out, dict):
        out = {**out, "waited_for_modulation_step": {"ms": waited["ms"], **({"note": note} if (note := writes.step_wait_note()) else {})}}
    if isinstance(out, dict):
        risk = _receipt(out)
        patch = risk.flags()
        if out.get("status") == "incomplete" and isinstance(out.get("error"), str):
            raw_err = out["error"]
            if any(needle in raw_err.casefold() for needle in _NON_RETRIABLE_NEEDLES):
                patch["retryable"] = False
            if not risk.no_retry:
                enriched = enrich_error_message(raw_err)
                if enriched != raw_err:
                    patch["error"] = enriched
        if patch:
            out = {**out, **patch}
        _record_native_request452(fn, args, kwargs, out, risk)
    return out


_CONFIRMED_WRITE_STATUSES452 = frozenset({"applied", "saved", "saved_copy", "created", "connected", "completed"})
_REQ_ID_RE452 = re.compile(r"^[1-9][0-9]{0,19}$")


def _record_native_request452(fn, args: tuple, kwargs: dict, out: dict, risk) -> None:
    if (risk.hold or out.get("result_unknown") or out.get("outcome") == "unknown"
            or out.get("error") or out.get("rename_result_unknown") or out.get("rename_error")):
        return
    owner = getattr(fn, "__self__", None)
    if owner is None:
        return
    tool = getattr(fn, "__name__", "")
    if not tool or tool in ("project_history", "cubase_status", "project_overview"):
        return
    top_status = out.get("status")
    top_ok = top_status in _CONFIRMED_WRITE_STATUSES452
    proj_id = out.get("project_id")
    action = (
        (kwargs.get("action") if isinstance(kwargs, dict) else None)
        or out.get("action")
        or (args[1] if tool == "part_edit" and len(args) > 1 and isinstance(args[1], str) else None)
        or (args[0] if args and isinstance(args[0], str) and tool in (
            "markers_edit", "note_expression_edit", "track_organize",
            "audio_export_render", "track_preset", "expression_map", "midi_file_io",
            "tempo_edit", "time_signature_edit", "transport_control",
        ) else None)
    )
    rids: list[tuple[str, str]] = []
    if top_ok:
        for key in ("request_id", "rename_request_id"):
            val = out.get(key)
            if isinstance(val, (str, int)) and _REQ_ID_RE452.fullmatch(str(val)):
                rids.append((str(val), str(top_status)))
    routing = out.get("routing")
    if (isinstance(routing, dict) and routing.get("status") in _CONFIRMED_WRITE_STATUSES452
            and not routing.get("result_unknown") and not routing.get("error")):
        val = routing.get("request_id")
        if isinstance(val, (str, int)) and _REQ_ID_RE452.fullmatch(str(val)):
            rids.append((str(val), str(routing["status"])))
    for container_key in ("results", "batches", "curve_results"):
        items = out.get(container_key)
        if not isinstance(items, list):
            continue
        for item in items:
            if not isinstance(item, dict) or item.get("result_unknown") or item.get("outcome") == "unknown" or item.get("error"):
                continue
            st = item.get("status")
            if st in _CONFIRMED_WRITE_STATUSES452 or (container_key == "batches" and top_ok):
                val = item.get("request_id")
                if isinstance(val, (str, int)) and _REQ_ID_RE452.fullmatch(str(val)):
                    rids.append((str(val), str(st or top_status)))
    if not rids:
        return
    log = getattr(owner, "_native_request_log452", None)
    if not isinstance(log, dict):
        log = {}
        setattr(owner, "_native_request_log452", log)
    for rid, st in rids:
        log[rid] = {"tool": tool, "action": action, "status": st, "project_id": proj_id}
    while len(log) > 512:
        log.pop(next(iter(log)))


_ChannelAutoKey16 = Literal[ChannelAutoKey, "send8_level", "send9_level", "send10_level", "send11_level",
                            "send12_level", "send13_level", "send14_level", "send15_level"]


def create_server(
    studio: CubaseStudio,
    *,
    background_only: bool = False,
    profile: Literal["full", "core", "maintenance"] = "full",
    _catalog_target=None,
) -> MCPServer:
    # Versioned signatures and defaults are built together. The discovery path
    # uses only the CLI choice or a previously verified mailbox binding.
    if _catalog_target is None:
        _STUDIOS.append(studio)
        from inspect import getattr_static
        version = (studio._session_host_version() if getattr_static(studio, "_session_host_version", None) is not None
                   else None)
    else:
        version = _catalog_target[1]
    midi16 = isinstance(version, str) and version.partition(".")[0] == "16"
    pin = getattr(getattr(studio, "mailbox", None), "host_pin", None)
    auto_catalog = pin is not None and getattr(pin, "expected", None) is None
    instructions = _SERVER_INSTRUCTIONS
    if auto_catalog:
        instructions += ("\nThis session can switch between Cubase 15 and 16. After switching, check cubase_status, "
                         "request the current tool list and reread cubase://guide/quickstart. "
                         "Check pending edits on the original host. Never replay an uncertain write.")
    if midi16:
        instructions = instructions.replace("part_create + midi_add_notes",
            "midi_add_notes(track=..., notes=...) to find or create the Part, or part=... to name it")
        instructions += "\nOnly on Cubase 16. " if auto_catalog else "\nCubase 16. "
        instructions += ("Use midi_add_notes or midi_compose with controls=[{controller:11,value:92,"
                         "position:'2:1'}] for notes and CC together. On shared Parts edit the intended Part once. "
                         "Track modulators (LFO, Shaper, Envelope Follower, Step Modulator, Macro Knob, Random, Attack Decay, Morph LFO, "
                         "Wavefold LFO, Crossfader, Sample & Hold, ModScripter) sit on a source channel. "
                         "Set modulation.target to a channel or plugin_id, including a stack layer. Omit it for the source channel. To target another modulator give target_modulator_slot and parameter. "
                         "Use parameter='volume', 'pan', or an exact plug-in title or parameter ID. One cubase_batch: plugin_load(kind='modulator'), plugin_parameters_set, then mixer_edit modulation op='add'. Way back: "
                         "the reply's undo.edits to mixer_edit, not undo_edit. plugin_remove removes the source. "
                         "plugin_slot_control(section='Modulators') edits a Shaper curve or a ModScripter script, reorders slots and restores snapshots. "
                         "For a settings copy, plugin_load(kind='modulator', plugin=source_plugin_id, channel=destination) leaves links on the source. "
                         "Check cubase_status.modulators for the connected build. "
                         "Instrument Stack: write notes and CC once, on instrument_stacks[].midi_track_id from project_overview. All layers "
                         "play them. Parts on a layer play that layer only. Making a Stack moves only the top track's Parts to that MIDI "
                         "track, with new IDs. The other layers keep theirs, which sound in addition. Volume, EQ, inserts, mute, solo, "
                         "export and automation_edit lanes (a volume curve) of the whole Stack: its own group channel, group_track_id. "
                         "A folder is not a Stack. "
                         "Undo of a cubase_batch: see undo_edit. Do not count one project_undo per tool call.")
    server = CubaseAgentServer(
        "Cubase 16 MCP",
        version=__version__,
        background_only=background_only,
        profile=profile,
        instructions=instructions,
    )

    server._open_observer = getattr(studio, "_observe_open", None)
    server._lease_mailbox315 = getattr(studio, "mailbox", None)
    server.has_stacks = midi16
    server._args_pin = pin

    def _route_channel(channel, target):
        if channel and target and channel != target:
            raise ToolError("channel and target refer to different sources. Supply the same source channel or use just one field.")
        if not (channel or target):
            raise ToolError("Give the source channel name or ID in channel (or target).")
        return channel or target

    def _send_contract(fn):
        # The signature is local to this server. Preserve strictness and nullable/required metadata.
        if not midi16:
            spec = fn.__annotations__["send_number"]
            if not isinstance(spec, str) or spec.count("le=16") != 1:
                raise ValueError("Unexpected send_number contract for " + fn.__name__)
            fn.__annotations__["send_number"] = spec.replace("le=16", "le=8")
            fn.__doc__ = (fn.__doc__ or "").replace("1..16 as the host has", "1..8")
        elif fn.__annotations__.get("parameter_key") == "ChannelAutoKey | None":
            fn.__annotations__["parameter_key"] = "_ChannelAutoKey16 | None"
        return fn

    ro = ToolAnnotations(readOnlyHint=True, openWorldHint=False)
    wr = ToolAnnotations(destructiveHint=False, idempotentHint=False, openWorldHint=False)
    wr_idem = ToolAnnotations(destructiveHint=False, idempotentHint=True, openWorldHint=False)
    destr = ToolAnnotations(destructiveHint=True, idempotentHint=False, openWorldHint=False)

    # ======================================================================
    # DOMAIN A: Studio Status, Project Overview, Arrangement & Persistence
    # ======================================================================

    @server.tool(annotations=ro, structured_output=True)
    def cubase_status() -> dict[str, Any]:
        """Check Cubase bridge connection, host version, PID, loaded build ID, capabilities, and whether a project is active. Re-attaches this session to the host now answering. Safe at the Hub. For long opens, project_open reports available progress."""
        return _run(studio.status, reattach=True)

    @server.tool(annotations=wr_idem, structured_output=True)
    def cubase_launch(
        project_path: str | None = None,
        wait_for_bridge: bool = True,
        timeout_seconds: Annotated[float, Field(ge=5.0, le=300.0)] = 120.0,
        executable_path: str | None = None,
    ) -> dict[str, Any]:
        """Launch this session's Cubase if no Cubase is running (idempotent; never spawns a duplicate or a second version), wait until the bridge responds, report Safe Mode / startup blockers, and optionally open a .cpr project."""
        return _run(
            studio.launch_cubase,
            project_path=project_path,
            wait_for_bridge=wait_for_bridge,
            timeout_seconds=timeout_seconds,
            executable_path=executable_path,
            checkpoint=check_cancelled,
        )

    def _create_help320(fn):
        if midi16:
            fn.__doc__ = _CREATE16_HELP
        return fn

    @server.tool(annotations=wr, structured_output=True)
    @_create_help320
    def project_create(
        name: str | None = None,
        directory: str | None = None,
        path: str | None = None,
        template: str | None = None,
        template_path: str | None = None,
        bpm: Annotated[float, Field(ge=6.0, le=60000.0, allow_inf_nan=False)] | None = None,
        tracks: list[TrackSpec] | None = None,
        save_after_setup: bool = True,
        list_templates: bool = False,
        detail: bool = False,
    ) -> dict[str, Any]:
        """Create by name + directory or .cpr path. Use a saved blank .cpr as the local seed or specify a template. Optional bpm, tracks, template or template_path. list_templates=true lists templates. detail=true for native tempo data."""
        result = _run(
            studio.project_create,
            path=path,
            name=name,
            directory=directory,
            template=template,
            template_path=template_path,
            bpm=bpm,
            tracks=tracks,
            save_after_setup=save_after_setup,
            list_templates=list_templates,
            allow_hub=not background_only,
            checkpoint=check_cancelled,
        )
        from .adapters.project_templates import create_receipt
        return create_receipt(result, detail=detail)

    def _overview_contract222(fn):
        # On 15 the native snapshot already supplies history when available.
        if not midi16:
            from inspect import signature
            sig = signature(fn, eval_str=True)
            fn.__signature__ = sig.replace(parameters=[p for p in sig.parameters.values() if p.name != "include_history"])
            fn.__annotations__.pop("include_history", None)
            fn.__doc__ = (fn.__doc__ or "").partition(" On 16 project_id aliases")[0]
        return fn

    @server.tool(annotations=ro, structured_output=True)
    @_overview_contract222
    def project_overview(
        identity_only: bool = False,
        brief: bool = False,
        include_mixer: bool = True,
        include_inserts: bool = True,
        include_history: bool = False,
    ) -> dict[str, Any]:
        """Get a one-shot studio snapshot: project ID/name/path, tempo map, meter, PPQ, transport (bar:beat + sec), tracks joined with mixer channels & inserts, MIDI parts, audio items, and selection. Tracks keep their native family. Other kinds include fx, group, marker and channel (role unavailable). brief=true returns counts, populated or selected tracks with time ranges, markers, transport and selected track/Part/audio IDs without mixer and insert inventory. document.status is path state. modified reports unsaved edits. identity_only reads ID/build only. Null selection means unreadable. On 16 project_id aliases project.id. include_history=true compares both history heads before and after a non-identity overview (two extra reads). history_observation is present only for stable heads."""
        return _run(
            studio.project_overview,
            identity_only=identity_only,
            brief=brief,
            include_mixer=include_mixer,
            include_inserts=include_inserts,
            **({"include_history": True} if include_history else {}),
        )

    @server.tool(annotations=ro, structured_output=True)
    def arrangement_read(
        tracks: list[str] | None = None,
        offset: Annotated[int, Field(ge=0)] = 0,
        limit: Annotated[int, Field(ge=1)] = 32,
        track: str | None = None,
        event_ids: list[str] | None = None,
        columns: list[str] | None = None,
    ) -> dict[str, Any]:
        """List clips with bar.beat.16th.tick, ticks and seconds. Audio events include their own muted flag (null if unknown). Audio Parts list audio_part_events with child IDs, Part-context timing, gain/mute and editable_properties when verified. Filter by track IDs or names (track for one, tracks for a list). On 16 event_ids selects top-level events/Parts by full ID in request order before paging. columns=['track_name','project_start_seconds','duration_seconds','source_clip','source_offset_frames','source_offset_seconds'] keeps id and issues. Use one audio_event_read per distinct verified source_clip if a file path is needed."""
        if track is not None:
            tracks = list(dict.fromkeys([*(tracks or []),track]))
        if event_ids is not None or columns is not None:
            return _run(studio.arrangement_read, tracks, offset, limit, event_ids=event_ids, columns=columns)
        return _run(studio.arrangement_read, tracks, offset, limit)

    observations = _changes.Observations()

    def _history_sample(owner, watch, cursor):
        return observations.read(owner, watch, cursor)

    @server.tool(annotations=ro, structured_output=True)
    def project_history(
        request_id: Annotated[str, Field(pattern=r"^[1-9][0-9]{0,19}$")] | None = None,
        watch: str | list[str] | None = None, cursor: str | None = None,
        wait_seconds: Annotated[float, Field(ge=0, allow_inf_nan=False)] = 0,
    ) -> dict[str, Any]:
        """Project Undo/Redo, unsaved flag and separate mixconsole_history. null = unknown. With request_id, read the recorded result and, if registered, current Undo/Redo position. history_recorded alone leaves item outcomes open.
        Alternatively watch project, transport, selection, history, mixer or arrangement (track/clip inventory and time map). Reuse the returned cursor
        on this connection, optionally wait_seconds. Compares snapshots, not every intermediate event or its author."""
        if watch is not None or cursor is not None or wait_seconds or _changes.polling():
            if request_id is not None:
                raise ValueError("Use request_id alone for the recorded result. watch compares live state.")
            return _run(_history_sample.__get__(studio), watch, cursor)
        return _run(studio.project_history, request_id)

    @server.tool(annotations=wr, structured_output=True)
    def project_save(
        name: str | None = None,
        mode: Literal["save", "save_copy", "preserve_auto_save", "headless_save", "headless_save_copy"] = "save_copy",
        target_path: str | None = None,
        project_id: str | None = None,
        after_utc: datetime | None = None,
    ) -> dict[str, Any]:
        """In place: mode='save' (alias headless_save). New copy: name='Mix.cpr' (default save_copy), or headless_save_copy + target_path. name alone uses the configured project output root. preserve_auto_save needs name and --project-backup-source pointing to an existing .cpr. Copies a matching Auto Saves backup beside that source, not in the output root."""
        return _run(
            studio.project_save,
            mode,
            name,
            target_path=target_path,
            project_id=project_id,
            after_utc=after_utc,
            allow_foreground_ui=not background_only,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr_idem, structured_output=True)
    def project_switch(
        target_root: str | None = None,
        open_path: str | None = None,
    ) -> dict[str, Any]:
        """Switch to an already-open project (target_root from cubase_status.open_projects) OR open and activate a .cpr file directly without the activation prompt (open_path). Check cubase_status after a timeout instead of opening again."""
        return _run(studio.project_switch, target_root, open_path=open_path, checkpoint=check_cancelled)

    # ======================================================================
    # DOMAIN B: Transport & Markers
    # ======================================================================

    @server.tool(annotations=ro, structured_output=True)
    def transport_read(include_markers: bool = False) -> dict[str, Any]:
        """Read current playback state (playing, recording), playhead ('bar.beat.16th.tick', seconds), active BPM, and optionally enabled marker slots."""
        return _run(studio.transport_read, include_markers=include_markers)

    def _take403(fn):
        if midi16:
            from typing import get_type_hints
            prior = get_type_hints(fn)["action"]
            fn.__annotations__["action"] = prior | Literal["record"]
            fn.__doc__ = ("Cubase 16: record starts recording on armed inputs, including pre-count. "
                          "Leaves track arm, monitoring and pre-count settings alone. If unconfirmed, "
                          "read transport instead of sending Record again. Use stop to end a take. " + fn.__doc__)
        return fn

    @server.tool(annotations=wr_idem, structured_output=True)
    @_take403
    def transport_control(
        action: ExtendedTransportAction | DirectTransportAction,
        marker_slot: Annotated[int, Field(ge=1, le=9)] | None = None,
        position: ProjectPositionSpec | None = None,
        left: ProjectPositionSpec | None = None,
        right: ProjectPositionSpec | None = None,
        seconds: float | None = None,
        left_seconds: float | None = None,
        right_seconds: float | None = None,
    ) -> dict[str, Any]:
        """Control playback, cursor, and locators. set_position takes musical position ('5:1', preferred) or seconds; set_locators takes left/right ('5:1','9:1') or left_seconds/right_seconds (also while playing)."""
        return _run(
            studio.transport_control,
            action,
            marker_slot=marker_slot,
            position=position,
            left=left,
            right=right,
            seconds=seconds,
            left_seconds=left_seconds,
            right_seconds=right_seconds,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def tempo_edit(
        action: TempoAction,
        bpm: Annotated[float, Field(ge=6.0, le=60000.0)] | None = None,
        position: ProjectPositionSpec | None = None,
        curve_type: TempoCurveKind | None = None,
        mode: Literal["track", "fixed"] | None = None,
    ) -> dict[str, Any]:
        """set_mode selects mode='fixed' or 'track'. Then set_tempo(bpm) edits fixed BPM or a single tempo node. set_fixed_tempo only writes fixed mode. On a tempo track use add_node/edit_node/delete_node at position, with bpm and curve_type jump or ramp."""
        return _run(
            studio.tempo_edit,
            action,
            **({"mode": mode} if mode is not None else {}),
            bpm=bpm,
            position=position,
            curve_type=curve_type,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def time_signature_edit(
        action: TimeSigAction,
        bar: Annotated[int, Field(ge=1)],
        numerator: Annotated[int, Field(ge=1, le=64)] | None = None,
        denominator: Literal[1, 2, 4, 8, 16, 32, 64, 128] | None = None,
    ) -> dict[str, Any]:
        """Add, edit, or delete a time-signature event at 1-based musical bar number (e.g. bar=5, numerator=3, denominator=4). Bar 1 only supports action='edit'."""
        return _run(
            studio.time_signature_edit,
            action,
            bar,
            numerator=numerator,
            denominator=denominator,
            checkpoint=check_cancelled,
        )

    if midi16:
        @server.tool(annotations=wr, structured_output=True)
        def chords_edit(
            action: Literal["read", "read_followers", "set_follow", "add", "remove", "replace", "edit"] = "read",
            chords: list[ChordSpec] | None = None,
            event_ids: list[str] | None = None,
            track: str | None = None,
            project_id: str | None = None,
            tracks: list[str] | None = None,
            scope: Literal["tracks", "selection", "all"] | None = None,
            mode: Annotated[int, Field(strict=True, ge=0, le=6)] | str | None = None,
            voice: Annotated[int, Field(strict=True, ge=0, le=3)] | str | None = None,
        ) -> dict[str, Any]:
            """Cubase 16 Chord Track. Read returns track_id, items and event_ids. Add chords=[{"position":"2:1","chord":"Am7/G"},{"position":"3:1","key":"D","bass":"F#","structure":72}]. Positions also take "tick:960" or "1.25s". Remove by explicit event_ids. Replace (edit) takes both lists in one native edit. Omit track for the sole Chord Track or pass its ID. No implicit track creation.

            read_followers reads existing MIDI, instrument, audio, sampler and drum tracks, even without a Chord Track.
            Use track="Bass", tracks=["id1","id2"], scope="selection" (default, also @selected), or scope="all".
            tracks[] returns state, mode_name, voice_name and raw chord_follower. Only single_voice uses voice.
            Uninitialized differs from off. Unknown numbers are kept. No selection change.

            set_follow uses the same targets. Mode 0..6 in order: off, chords, scales, root_notes,
            chords_and_scales, voicings, single_voice. Voice 0..3: soprano, alto, tenor, bass.
            Use names or numbers. Omit voice to leave it unspecified. Example: track="Bass", mode="single_voice", voice="bass".
            Cubase may rewrite notes. Undo can restore pitches but leave following on. Empty MIDI tracks can remain off."""
            return _run(studio.chords_edit, action, chords=chords, event_ids=event_ids, track=track,
                        project_id=project_id, tracks=tracks, scope=scope, mode=mode, voice=voice,
                        checkpoint=check_cancelled)

    if midi16:
        @server.tool(annotations=wr, structured_output=True)
        def markers_edit(
            action: Literal["read", "create", "edit", "delete"],
            track: str | None = None,
            marker: str | int | list[str | dict[str, Any]] | None = None,
            marker_type: Literal["position","cycle","arranger","arranger_chain"] | None = None,
            start: ProjectPositionSpec | None = None,
            end: ProjectPositionSpec | None = None,
            description: str | None = None,
        ) -> dict[str, Any]:
            """Read, create, edit, or delete Position or Cycle markers on native Marker Tracks (musical positions preferred, sent as ticks; or seconds; UTF-8 description, and auto-selects sole Marker Track). A cycle marker needs start and end. Read returns both marker types. Use the full id for edits because marker numbers may overlap.

            marker_type="arranger" reads, creates, edits ranges or deletes sections on the Arranger track.
        Create with start,end and optional description or marker=[{"name":"A","start":"1:1","end":"5:1"}].
            Edit marker=id with description to rename, start to move, end to resize. Combine fields or pass marker=[{"id":id,"name":"Verse","start":"3:1"}].
            Batch delete via marker=[id1,id2]. Omit track for the sole Arranger or supply its track ID. Omitted names are kept. A null name is unreadable.

            marker_type="arranger_chain": read returns chains with entry_id, section_id, name, seconds and repeats.
            edit appends to the active chain by section ID or unique exact readable name. Example marker=["Verse",{"name":"Hook","append_count":2},verse_id]. See results[].section_id.
            marker=[{"copy_entry_id":entry_id}] appends a copy with its current whole repeats. The source remains in place.
            Cubase can merge adjacent equal sections. append_count adds plays at the end.
            After a confirmed whole-play merge a native repeats step can finish an append range.
            Check actual repeats and append_number..append_through in results. Each row has its own receipt.
            To change an existing entry's repeat count in place, pass marker=[{"entry_id":entry_id,"repeats":2}] (or {"entry":1,"repeats":2,"chain_id":...}). Do not combine repeats with append_count.
            Optional chain_id defaults to the previous row's target or initially the active chain.
            Move an existing item on the active chain with marker=[{"entry_id":item,"before_entry_id":destination}].
            Repeats travel with each item. Each change has its own receipt. Use entry IDs from read, even when names repeat.
            delete with marker=entry_id or a list removes whole entries and keeps source sections. Each removal takes one step before grouping. In cubase_batch use the outer undo and history_fold for the whole batch.
            Host actions run in order. Earlier changes are kept if any later row fails."""
            if marker_type not in ("arranger","arranger_chain") and isinstance(marker,list):
                raise ValueError("List marker IDs only for arranger sections.")
            return _run(
                studio.markers_edit,
                action,
                track=track,
                marker=marker,
                marker_type=marker_type,
                start=start,
                end=end,
                description=description,
                checkpoint=check_cancelled,
            )
    else:
        @server.tool(annotations=wr, structured_output=True)
        def markers_edit(
            action: Literal["read", "create", "edit", "delete"],
            track: str | None = None,
            marker: str | int | None = None,
            marker_type: MarkerType | None = None,
            start: ProjectPositionSpec | None = None,
            end: ProjectPositionSpec | None = None,
            description: str | None = None,
        ) -> dict[str, Any]:
            """Read, create, edit, or delete Position or Cycle markers on native Marker Tracks (musical positions preferred, sent as ticks; or seconds; UTF-8 description, and auto-selects sole Marker Track). A cycle marker needs start and end."""
            return _run(
                studio.markers_edit,
                action,
                track=track,
                marker=marker,
                marker_type=marker_type,
                start=start,
                end=end,
                description=description,
                checkpoint=check_cancelled,
            )

    # ======================================================================
    # DOMAIN C: Tracks, Parts & Audio Timeline
    # ======================================================================

    @server.tool(annotations=wr, structured_output=True)
    def tracks_create(
        tracks: Annotated[list[TrackSpec], Field(min_length=1)],
        project_id: str | None = None,
        palette_index: Annotated[int, Field(ge=0, le=511, strict=True)] | None = None,
    ) -> dict[str, Any]:
        """Create named tracks. Synths need kind='instrument'; kind='instrument_stack' needs Cubase 16. Returns track IDs and undoable batch request_id. Optional palette_index chooses one project color at creation for a same-kind, same-layout batch (except Marker). Omit for native defaults. See track_organize(action='read_palette')."""
        options = {} if palette_index is None else {"palette_index": palette_index}
        return _run(studio.tracks_create, tracks, project_id=project_id, checkpoint=check_cancelled, **options)

    @server.tool(annotations=wr, structured_output=True)
    def track_rename(
        track: str,
        new_name: str,
        occurrence_index: Annotated[int, Field(ge=0)] | None = None,
    ) -> dict[str, Any]:
        """Rename a track by its current name or exact project track ID. Use occurrence_index (0-based) when names repeat."""
        return _run(studio.track_rename, track, new_name, occurrence_index=occurrence_index, checkpoint=check_cancelled)

    def _range404_contract(fn):
        if midi16:
            fn.__doc__ += (
                " For MIDI notes in the Key Editor use note_ids from midi_read_notes with part=part_id (or full Part-qualified note IDs), "
                "or omit part for the current editor. [] clears without deleting notes; add=true extends. "
                "Optional note_action selects replace, add, remove, toggle, clear, all, or invert (clear/all/invert take no note_ids). "
                "Optional project_id checks the active project. Do not combine note selection with track, clip or range selectors. "
                "Returns verified note_ids and qualified_note_ids without touching Undo history. "
                "Read with midi_read_notes(scope='editor_selection') or midi_read_notes(part=part_id, scope='part_selection').")
            fn.__doc__ += (
                ' On Cubase 16 use time_range without object selectors, e.g. {"start":"2:1","end":"4:1"}'
                ' (or "2s", "tick:960") or "locators" for the current loop.'
                ' Uses Range Tool then Select in Loop. The next edit requiring clip selection may activate Object Selection and leave it active.'
                ' Temporary locators are restored by default, unless restore_locators=false in the object.'
                ' Default selects only. Optional range_action edits the native range across tracks,'
                ' including unselected tracks: insert_silence opens a gap and shifts later events,'
                ' split_range splits at both edges, crop_range trims crossing events to the range and leaves disjoint events alone.'
                ' Selection and edit run on one UI turn before conditional locator return. No direct selection or affected-track readback.'
                ' Never replay an uncertain edit. Use Cubase project Undo only if this is still the latest edit.')
        else:
            from inspect import signature
            sig = signature(fn, eval_str=True)
            fn.__signature__ = sig.replace(parameters=[p for p in sig.parameters.values() if p.name not in ("time_range","range_action","part","note_ids","note_action","project_id")])
            fn.__annotations__.pop("time_range", None)
            fn.__annotations__.pop("range_action", None)
            for item in ("part", "note_ids", "note_action", "project_id"):
                fn.__annotations__.pop(item, None)
        return fn

    @server.tool(annotations=destr if midi16 else wr_idem, structured_output=True)
    @_range404_contract
    def project_select(
        tracks: list[str] | None = None,
        parts: list[str] | None = None,
        audio_events: list[str] | None = None,
        add: bool = False,
        audio_parts: list[str] | None = None,
        time_range: TimeRange404 | Literal["locators"] | None = None,
        range_action: Literal["insert_silence", "split_range", "crop_range"] | None = None,
        part: str | None = None,
        note_ids: list[str] | str | None = None,
        note_action: Literal["replace", "add", "remove", "toggle", "clear", "all", "invert"] | None = None,
        project_id: str | None = None,
    ) -> dict[str, Any]:
        """Select tracks (including Group/FX) or MIDI parts by ID/name. audio_events and audio_parts take track-level IDs from project_overview.audio_items and replace the combined audio selection. [] clears audio, add=True extends. Omit parts to keep MIDI, parts=[] for audio only. Nonempty parts replace clips on combined-selection bridges. Returns actual IDs including grouped selections."""
        if note_ids is not None or note_action is not None or part is not None or project_id is not None:
            from .core.host16_note_selection import validate
            validate(note_ids, add, tracks, parts, audio_events, audio_parts, time_range, range_action,
                     note_action=note_action)
            return _run(studio.project_select, part=part, note_ids=note_ids, note_action=note_action,
                        project_id=project_id, add=add, checkpoint=check_cancelled)
        return _run(studio.project_select, tracks=tracks, parts=parts, audio_events=audio_events, audio_parts=audio_parts, add=add,
                    checkpoint=check_cancelled, **({"time_range": time_range} if time_range is not None else {}),
                    **({"range_action": range_action} if range_action is not None else {}))

    @server.tool(annotations=destr, structured_output=True)
    def tracks_delete(
        tracks: Annotated[list[str], Field(min_length=1)],
        content_policy: Literal["refuse_contents", "include_contents", "include_folder_contents"] = "refuse_contents",
    ) -> dict[str, Any]:
        """Delete tracks of any kind, nested too (Group/FX/VCA, Marker/Chord/Tempo...). Default refuses tracks holding parts, events, plugins, automation or child tracks; include_contents deletes them; folders with tracks need include_folder_contents."""
        return _run(studio.tracks_delete, tracks, content_policy=content_policy, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def tracks_group_to_folder(
        tracks: Annotated[list[str], Field(min_length=1)],
        folder_name: str | None = None,
    ) -> dict[str, Any]:
        """Move one or more root tracks (MIDI, Instrument, Audio, or Folder) into a newly created Folder track. Optional folder_name immediately renames the new Folder track in the same call."""
        return _run(studio.tracks_group_to_folder, tracks, folder_name=folder_name, checkpoint=check_cancelled)

    def _track_actions399(fn):
        if midi16:
            from typing import get_type_hints
            prior = get_type_hints(fn)["action"]
            fn.__annotations__["action"] = Literal[(prior, *_versions399.ACTIONS)]
            fn.__doc__ = (
                "Cubase 16: read_versions lists versions. new_version, duplicate_version, previous_version and "
                "next_version act on versions within each track. duplicate_tracks creates whole tracks natively "
                "inside the project (zero selection mutation, one Undo step; supports MIDI, Audio, Instrument, "
                "Folder, Marker, Drum, Sampler tracks, plus optional target_folder). "
                "Use track, tracks or @selected (default selection). " + fn.__doc__)
        return fn

    @server.tool(annotations=wr, structured_output=True)
    @_track_actions399
    def track_organize(
        action: Literal[
            "read_channel_configuration", "set_channel_configuration",
            "read_palette", "read_color", "set_color", "move_to_folder", "move_to_new_stack", "reorder",
            "show_used_automation", "expand_automation", "collapse_automation",
            "expand_folder", "collapse_folder",
            "set_layer_filters",
        ],
        track: str | None = None,
        tracks: list[str] | None = None,
        palette_index: Annotated[int, Field(ge=0, le=511)] | None = None,
        target_folder: str | None = None,
        before_track: str | None = None,
        scope: Literal["selection", "tracks", "all"] | None = None,
        channel_configuration: Literal["mono", "stereo"] | None = None,
        layers: list[AgentLayerFilterInput] | None = None,
    ) -> dict[str, Any]:
        """read_palette returns project colors in choices (aliased as colors, with palette_index and hex). set_color(track,palette_index) incl. FX and folders. read_color(track or tracks) reads assigned indices. Move (no target_folder for root; target_folder may be an Instrument Stack), move_to_new_stack (Cubase 16; a folder holding the tracks as layers), reorder. Automation/folder display and Audio/Group/FX channel_configuration use track, tracks, selection (default) or all. Uses native control or visible lower MixConsole icon."""
        if layers is not None and action != "set_layer_filters":
            raise ToolError("layers goes with action='set_layer_filters'. Nothing was sent.")
        return _run(
            studio.track_organize,
            action,
            **({} if layers is None else {"layers": layers}),
            channel_configuration=channel_configuration,
            track=track,
            tracks=tracks,
            palette_index=palette_index,
            target_folder=target_folder,
            before_track=before_track,
            scope=scope,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def part_create(
        name: str,
        start: ProjectPositionSpec,
        end: ProjectPositionSpec,
        track: str | None = None,
        allow_overlap: bool = True,
    ) -> dict[str, Any]:
        """Create an empty MIDI Part on a MIDI or Instrument track (by ID, unique name, or current selection). Overlaps are allowed by default. Pass allow_overlap=false only to require a clear interval."""
        return _run(
            studio.part_create,
            name,
            start,
            end,
            track=track,
            allow_overlap=allow_overlap,
            checkpoint=check_cancelled,
        )

    def _part_actions318(fn):
        if midi16:
            fn.__annotations__["action"] = Literal[PartEditAction, "duplicate_shared", "to_real_copy"]
            fn.__annotations__["position"] = ProjectPositionSpec | float | None
            fn.__defaults__ = (None, *fn.__defaults__)
            fn.__doc__ = (
                "duplicate_shared creates a native project-internal Shared Copy (MIDI or Audio Part; zero selection "
                "mutation, one Undo step; optional position and target_track, default places directly after source). "
                "to_real_copy detaches a shared MIDI or Audio Part into an independent real copy natively (zero "
                "selection mutation, one Undo step; omit position and crossing_note_policy). Use result_part_id. "
                "Detaching creates new independent Part data, so read fresh child IDs with midi_read_notes or "
                "midi_read_controls before editing them. Geometry actions need position. "
            ) + (fn.__doc__ or "")
            from functools import wraps
            from inspect import Parameter, signature
            @wraps(fn)
            def edit_part16(*args, target_track: str | None = None, **kwargs):
                if target_track is not None:
                    act = args[0] if args else kwargs.get("action")
                    if act != "duplicate_shared":
                        raise ToolError("target_track on part_edit is only valid with action='duplicate_shared'.")
                    return _run(
                        studio.part_edit,
                        args[2] if len(args) > 2 else kwargs.get("part"),
                        act,
                        args[1] if len(args) > 1 else kwargs.get("position"),
                        crossing_note_policy=args[3] if len(args) > 3 else kwargs.get("crossing_note_policy"),
                        target_track=target_track,
                        checkpoint=check_cancelled,
                    )
                return fn(*args, **kwargs)
            sig = signature(fn, eval_str=True)
            extra = Parameter("target_track", Parameter.KEYWORD_ONLY, default=None, annotation=str | None)
            edit_part16.__signature__ = sig.replace(parameters=[*sig.parameters.values(), extra])
            return edit_part16
        return fn

    @server.tool(annotations=wr, structured_output=True)
    @_part_actions318
    def part_edit(
        action: PartEditAction,
        position: ProjectPositionSpec | float,
        part: str | None = None,
        crossing_note_policy: CrossingNotePolicy | None = None,
    ) -> dict[str, Any]:
        """Edit an existing MIDI Part's timeline geometry: move, resize_left, resize_right, resize_right_normal, slip, stretch_left, stretch_right, or split (cut at position; optional crossing_note_policy='split'|'keep_left'). Omit part to use selected MIDI part.
        Use absolute positions. Both right resizes keep the Part start. Use resize_right_normal for a new end with notes and CC kept at their project positions. Use resize_right to move the content with the right edge. See before/after.content_origin_seconds for the observed shift. resize_left sets the new start and preserves the project positions of the content and the right edge. move sets the new start. slip sets the absolute content origin and accepts negative seconds such as -0.25s. Use parts_batch_move with mode=slip for a relative shift."""
        if midi16 and position is None and action not in ("duplicate_shared", "to_real_copy"):
            raise ToolError("This Part geometry action requires position.")
        return _run(
            studio.part_edit,
            part,
            action,
            position,
            crossing_note_policy=crossing_note_policy,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def parts_batch_move(
        parts: Annotated[list[str], Field(min_length=1)],
        mode: Literal["move", "slip"] = "move",
        delta_beats: float | None = None,
        delta_seconds: float | None = None,
    ) -> dict[str, Any]:
        """Move or slip MIDI Parts together (any count, one transaction) by delta_beats (+later, -earlier) or delta_seconds."""
        return _run(
            studio.parts_batch_move,
            parts,
            mode=mode,
            delta_beats=delta_beats,
            delta_seconds=delta_seconds,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def part_duplicate(
        start: PositionSpec | list[PositionSpec] | None = None,
        source_part: str | None = None,
        target_track: str | None = None,
        name: str | None = None,
        include_controls: bool = True,
        allow_overlap: bool = True,
        repeat: Repeat | None = None,
    ) -> dict[str, Any]:
        """Copy MIDI notes, optional CCs and supported lane events. Score events (including lyrics) stay in the source. Check events_not_copied and events_unverified, even on applied copies. Place at start ('5:1', a list or repeat makes many copies), optionally on target_track. Offsets on linear tracks follow project seconds from the visible Part start. Overlap is allowed by default."""
        return _run(
            studio.part_duplicate,
            source_part,
            start,
            target_track=target_track,
            name=name,
            include_controls=include_controls,
            allow_overlap=allow_overlap,
            repeat=repeat,
            checkpoint=check_cancelled,
        )

    if midi16:
        @server.tool(annotations=wr, structured_output=True)
        def project_copy_paste(
            action: Literal[
                "copy",
                "paste",
                "duplicate",
                "duplicate_shared",
                "to_real_copy",
                "clipboard",
                "clear_clipboard",
            ],
            items: str | list[str] | None = None,
            position: ProjectPositionSpec | list[ProjectPositionSpec] | float | None = None,
            target_track: str | None = None,
            target_part: str | None = None,
            source_part: str | None = None,
            shared: bool = False,
            count: Annotated[int, Field(ge=1, le=64)] = 1,
            name: str | None = None,
            repeat: Repeat | None = None,
        ) -> dict[str, Any]:
            """Copy items within this project. Use duplicate(items, position) for a direct copy or copy then paste for repeated placement. Positions include '5:1', '12s', 'keep' and 'after'. Pass item IDs for Parts, audio events, markers, chords, arranger sections, tempo events or tracks. For notes and CC use 'part_id:event_id' or pass source_part. Use target_track or target_part to change destination. duplicate_shared links Parts and to_real_copy separates them. The project clipboard is independent of the OS clipboard. Reuse created_ids in later steps."""
            return _run(
                studio.project_copy_paste,
                action,
                items,
                position,
                target_track=target_track,
                target_part=target_part,
                source_part=source_part,
                shared=shared,
                count=count,
                name=name,
                repeat=repeat,
                checkpoint=check_cancelled,
            )

    @server.tool(annotations=wr, structured_output=True)
    def parts_glue(
        parts: Annotated[list[str], Field(min_length=2, max_length=512)],
    ) -> dict[str, Any]:
        """Glue same-track MIDI Parts into one merged Part (64 per Cubase step; more are glued in chunks)."""
        return _run(studio.parts_glue, parts, checkpoint=check_cancelled)

    @server.tool(annotations=destr, structured_output=True)
    def parts_delete(
        parts: Annotated[list[str], Field(min_length=1)],
        include_contents: bool = False,
    ) -> dict[str, Any]:
        """Delete one or more MIDI Parts by ID or unique name. Non-empty parts require include_contents=true to prevent accidental deletion."""
        return _run(studio.parts_delete, parts, include_contents=include_contents, checkpoint=check_cancelled)

    @server.tool(annotations=ro, structured_output=True)
    def audio_event_read(event: str, columns: list[str] | None = None) -> dict[str, Any]:
        """Inspect an Audio event's exact timeline geometry (musical start/end + seconds), source WAV path, sample rate, clip gain/mute, properties.volume_curve (read only, verified Audio points use clip sample positions and linear amplitudes, with clip_seconds and gain_db) and fades with verified crossfade peer IDs when available. Pass an event ID or unique name. Optional columns=['source_path','properties.source_clip','time_pitch.offset_seconds'] keeps id. Use arrangement_read(event_ids=[...], columns=[...]) for multiple top-level events. An audio_part_events child ID reads Part-context timing, properties and available edits."""
        if columns is None:
            return _run(studio.audio_event_read, event)
        from .core.arrangement486 import fields, project_detail
        keys=fields(columns)
        return project_detail(_run(studio.audio_event_read, event),keys)

    def _sampler296_contract(fn):
        if midi16:
            spec = fn.__annotations__["action"]
            if not isinstance(spec, str) or not spec.startswith("Literal[") or not spec.endswith("]"):
                raise ValueError("Unexpected audio event contract")
            fn.__annotations__["action"] = spec[:-1].rstrip(", ") + ", 'create_sampler_track', 'transpose_up', 'transpose_down', 'close_gaps', 'time_pitch', 'replace_clip']"
            fn.__doc__ += (" close_gaps uses Audio > Close Gaps on the specified direct events or '@selected'."
                           " See events[].extended and length_ratio. It does not accept a target duration.")
            fn.__doc__ += (" transpose_up/down moves each direct audio event by one semitone (IDs, list, or "
                           "'@selected') in one native Project command. Read pitch_semitones in arrangement_read.")
            fn.__doc__ += (" create_sampler_track (Cubase 16) takes one track-level audio event ID. "
                           "Replaces the current Project clip selection with that event if needed. Cubase creates a NEW sampler track, may open Sampler Control and keeps its resulting selection. "
                           "Reports track creation and presence of the source, not sample identity. "
                           "Use cubase_batch for separate creations, one event per step.")
            from functools import wraps
            from inspect import Parameter, signature
            from pydantic import StrictFloat
            fn.__doc__ = (fn.__doc__ or "").replace(
                "fades s, 0 clears",
                "fades in seconds, 0 clears linear fades, positive lengths preserve existing point curves")
            fn.__doc__ += (" split returns piece_ids ordered by time. time_pitch accepts direct event IDs or '@selected'. Set duration_seconds or absolute"
                           " stretch_factor (1=original, 1.25=longer), optionally with pitch. Duration changes currently"
                           " scale fixed-unit source offsets and fade lengths. Linear fades and existing point curves retain their shape. Keep paired crossfades, scaling both lengths with their resulting overlap. For pitch use total_cents"
                           " or transpose (semitones) and/or fine_tune (cents). Omitted pitch components retain the"
                           " nearest semitone or its residual. Each field takes a scalar or one value per event"
                           " with null for unused entries. Read actual duration and factor in events[].")
            @wraps(fn)
            def edit433(*args, transpose=None, fine_tune=None, total_cents=None, duration_seconds=None, stretch_factor=None, target_track=None, source_path=None, scope=None, **kwargs):
                act = args[1] if len(args)>1 else kwargs.get("action")
                if act == "replace_clip":
                    if any(x is not None for x in (transpose, fine_tune, total_cents, duration_seconds, stretch_factor, target_track)):
                        raise ValueError("Use event, source_path and scope for replace_clip.")
                    return _run(studio.audio_event_edit,*args,**kwargs,source_path=source_path,scope=scope,
                                checkpoint=check_cancelled)
                if source_path is not None or scope is not None:
                    raise ValueError("Use source_path and scope with action='replace_clip'.")
                if act == "time_pitch":
                    if target_track is not None:
                        raise ValueError("target_track is only valid with action='duplicate'.")
                    return _run(studio.audio_event_edit,*args,**kwargs,transpose=transpose,fine_tune=fine_tune,
                                total_cents=total_cents,duration_seconds=duration_seconds,stretch_factor=stretch_factor,checkpoint=check_cancelled)
                if any(x is not None for x in (transpose,fine_tune,total_cents,duration_seconds,stretch_factor)):
                    raise ValueError("Use action='time_pitch' for duration and pitch changes.")
                if target_track is not None:
                    if act != "duplicate":
                        raise ValueError("target_track is only valid with action='duplicate'.")
                    return _run(studio.audio_event_edit, *args, **kwargs, target_track=target_track, checkpoint=check_cancelled)
                return fn(*args, **kwargs)
            sig=signature(fn,eval_str=True)
            extras=[Parameter(k,Parameter.KEYWORD_ONLY,default=None,annotation=StrictFloat|list[StrictFloat|None]|None)
                    for k in ("transpose","fine_tune","total_cents","duration_seconds","stretch_factor")]
            extras.append(Parameter("target_track", Parameter.KEYWORD_ONLY, default=None, annotation=str | None))
            extras += [Parameter("source_path", Parameter.KEYWORD_ONLY, default=None, annotation=str|list[str]|None),
                       Parameter("scope", Parameter.KEYWORD_ONLY, default=None,
                                 annotation=Literal["events","track","project"]|None)]
            edit433.__signature__=sig.replace(parameters=[*sig.parameters.values(),*extras])
            edit433.__doc__ = (edit433.__doc__ or "") + (
                " replace_clip replaces the audio source in one native edit. Use event=ID, a list of IDs or '@selected',"
                " source_path=one WAV for all or a WAV list in event order (one WAV for selection)."
                " Full audio_part_events child IDs include both the Part occurrence and its child."
                " '@selected' uses selected audio events, not all children of a selected Part."
                " scope defaults to 'events'. 'track' and 'project' also include direct events and Part children"
                " sharing the original Pool clip on each targeted track or across this project."
                " Shared children change once for all linked Parts. shared_part_groups lists links for changed children."
                " New WAVs of a different sample rate get project copies. See changed_count, event_ids and undo.")
            edit433.__doc__ = (edit433.__doc__ or "") + " Pass target_track with action='duplicate' to copy audio events natively onto another Audio track in one Undo step."
            return edit433
        return fn

    @server.tool(annotations=wr, structured_output=True)
    @_sampler296_contract
    def audio_event_edit(
        event: str | list[str],
        action: Literal[
            "move",
            "trim_left",
            "trim_right",
            "set_properties",
            "set_fades",
            "duplicate",
            "split",
            "crossfade",
            "remove_crossfade",
        ],
        position: ProjectPositionSpec | list[ProjectPositionSpec] | None = None,
        right_event: str | None = None,
        gain_db: float | None = None,
        muted: bool | None = None,
        fade_in_seconds: Annotated[float, Field(ge=0.0, le=1_000_000.0)] | None = None,
        fade_out_seconds: Annotated[float, Field(ge=0.0, le=1_000_000.0)] | None = None,
        repeat: Repeat | None = None,
    ) -> dict[str, Any]:
        """For Audio Part children, use full audio_part_events IDs with set_properties only (gain_db and/or muted) when editable_properties is present. Audio event: move/trim_left: new start, trim_right: new end (lists pair up), set_properties/set_fades (event list ok; gain_db -60..+24, muted; fades s, 0 clears), split (position list cuts in time order, returns piece_ids, stops at first unverified cut), crossfade (right_event). remove_crossfade uses Audio > Remove Fades only for an isolated pair with no outer fades. Select exactly those track-level events first via project_select(audio_events=[left_id,right_id], parts=[]), then event=left_id and right_event=right_id. duplicate: a copy per position; repeat = a series from each position (else after the event); an event list copies as a group. Cubase carries event curves on copies and splits. See carried for available details. Split point counts can change."""
        return _run(
            studio.audio_event_edit,
            event,
            action,
            position=position,
            right_event=right_event,
            gain_db=gain_db,
            muted=muted,
            fade_in_seconds=fade_in_seconds,
            fade_out_seconds=fade_out_seconds,
            repeat=repeat,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=destr, structured_output=True)
    def audio_events_delete(events: list[str]) -> dict[str, Any]:
        """Delete explicit audio events by ID or unique name. Use arrangement_read to identify the events."""
        return _run(studio.audio_events_delete, events, checkpoint=check_cancelled)

    # ======================================================================
    # DOMAIN D: Piano Roll — MIDI Notes, CC & Controller Lanes
    # ======================================================================

    def _row_fields(fn):
        """Limit response size after a live read. All defaults and batch syntax remain unchanged."""
        if not midi16:
            return fn
        from functools import wraps
        from inspect import Parameter, signature
        key = {"midi_read_notes":"notes", "midi_read_controls":"controls", "midi_read_lanes":"events"}[fn.__name__]

        @wraps(fn)
        def compact(*args, columns=None, **kwargs):
            result=fn(*args, **kwargs)
            if not columns or not isinstance(result,dict) or not isinstance(result.get(key),list):
                return result
            names=list(dict.fromkeys(c.strip() for c in columns if c.strip()))
            if not names or any(not isinstance(r,dict) for r in result[key]):
                return result
            cells=[]
            missing=set(names)
            for row in result[key]:
                projected={}
                for name in names:
                    field=name
                    if name=="project_tick" and "project_tick" not in row and key=="notes":
                        field="project_start_tick"
                    if field in row:
                        projected[name]=row[field]
                        missing.discard(name)
                cells.append(projected)
            out={**result,key:cells}
            if cells and missing:
                out["columns_not_present"]=[c for c in names if c in missing]
            return out
        sig=signature(fn,eval_str=True)
        arg=Parameter("columns",Parameter.KEYWORD_ONLY,default=None,annotation=list[str]|None)
        compact.__signature__=sig.replace(parameters=[*sig.parameters.values(),arg])
        compact.__doc__=(fn.__doc__ or "")+(" Optional columns selects keys per event. Use project_tick for the project start. "
            "IDs, note velocity and positions can be requested together." if key=="notes" else
            " Optional columns=['id','project_tick','channel','value'] selects row keys. For other lanes request kind, signed_value or pressure as needed.")
        return compact

    def _part_marks298(fn):
        if midi16:
            fn.__annotations__["scope"] = Literal["part", "editor_selection", "part_selection"]
            fn.__doc__ = (fn.__doc__ or "") + (
                " part='@selected' reads the one selected Project Part. Use its part_id for edits or a literal "
                "'@selected' name. Default scope='part' reads it all. scope='part_selection' returns marked events "
                "(including Lower Zone) in the given Part or, without part/track/part_at, the selected Part. "
                "No marks is valid. If supplied, track and part_at must match @selected. For scope='editor_selection' omit part. "
                "Without a separate Key Editor, supporting bridges use event marks in the single selected Project MIDI Part "
                "(Lower Zone). editor_view_verified=false means the active view is unknown.")
        return fn

    def _note_detail(fn):
        if midi16:
            fn.__doc__ = (fn.__doc__ or "") + (
                " On 16 note_ids contains the returned page only. Use project_select(part=part_id, "
                "note_ids=note_ids) to highlight those notes in the Key Editor.")
        # Keep the original 15 signature. Direct, batch and script calls
        # share the same 16-only argument model, as for _joint_midi below.
        if not midi16:
            return fn
        from functools import wraps
        from inspect import Parameter, signature

        @wraps(fn)
        def read(*args, detail=False, native_score=False, **kwargs):
            if native_score:
                return _run(studio.midi_read_notes, *args, **kwargs, detail=detail, native_score=True)
            if detail:
                return _run(studio.midi_read_notes, *args, **kwargs, detail=True)
            return fn(*args, **kwargs)

        sig = signature(fn, eval_str=True)
        flag = Parameter("detail", Parameter.KEYWORD_ONLY, default=False, annotation=bool)
        score = Parameter("native_score", Parameter.KEYWORD_ONLY, default=False, annotation=bool)
        read.__signature__ = sig.replace(parameters=[*sig.parameters.values(), flag, score])
        return read

    @server.tool(annotations=ro, structured_output=True)
    @_row_fields
    @_note_detail
    @_part_marks298
    def midi_read_notes(
        part: PartRef = None,
        scope: Literal["part", "editor_selection"] = "part",
        start: PositionSpec | None = None,
        end: PositionSpec | None = None,
        include_mute: bool = False,
        offset: Annotated[int, Field(ge=0)] = 0,
        limit: Annotated[int, Field(ge=1, le=500)] | None = None,
        track: str | None = None,
        part_at: AutomationPositionSpec | None = None,
    ) -> dict[str, Any]:
        """Read notes in a MIDI Part (or Key Editor selection). Returns ID, pitch, note_name (C3=60), velocity, channel, position ('bar.beat.16th.tick'), duration_beats, project ticks. Filter by start/end; paginate with offset/limit. track and part_at (position inside the Part) disambiguate names."""
        return _run(
            studio.midi_read_notes,
            part,
            scope=scope,
            start=start,
            end=end,
            include_mute=include_mute,
            offset=offset,
            limit=limit,
            track=track, part_at=part_at,
        )

    def _joint_midi(fn):
        if not midi16:
            return fn
        from functools import wraps
        from inspect import Parameter, signature

        @wraps(fn)
        def joint(*args, controls=None, **kwargs):
            if not controls:
                if fn.__name__ == "midi_add_notes":
                    return fn(*args, **kwargs)
                receipt = kwargs.pop("receipt", "full")
                result = fn(*args, **kwargs)
                # The 16 projector knows about the twelve-note compose preview.
                return _batch.midi_receipt(result, receipt)
            receipt = kwargs.pop("receipt", "full")
            result = _run(getattr(studio, fn.__name__), *args, **kwargs,
                          controls=controls, checkpoint=check_cancelled)
            return _batch.midi_receipt(result, receipt)

        # The same MCP argument model validates direct calls, steps and code-mode calls.
        sig = signature(fn, eval_str=True)
        cc = Parameter("controls", Parameter.KEYWORD_ONLY, default=None,
                       annotation=list[AgentControlInput] | None)
        params = [*sig.parameters.values(), cc]
        if fn.__name__ == "midi_compose":
            params.append(Parameter("receipt", Parameter.KEYWORD_ONLY, default="full",
                                    annotation=Literal["full", "ids", "summary"]))
        joint.__signature__ = sig.replace(parameters=params)
        joint.__doc__ = (
            # phrase482: match native track placement for notes with or without CC.
            ("Choose part by ID/name, or give track alone. On a track, reuse the one Part covering all notes and CC, "
             "or create one spanning their bars if none fits. Multiple matches need part. See part_used. "
             "C3=60. release_velocity=0..127 sets note-off velocity on insertion. repeat affects notes. receipt=ids/summary for shorter results."
             if fn.__name__ == "midi_add_notes" else
             "Compose in an existing Part, or use track to create a Part. create_track_if_missing=true can create a track. dry_run previews offline. "
             "receipt=ids returns added_ids in input order. Above 12 notes without CC use new_event_ids "
             "in Part order instead. With CC use controls_added_ids for the controls. receipt=summary keeps counts and exceptions.")
            + " Optional controls=[{controller:11,value:92,position:'2:1'}] use explicit project positions. "
              "Notes and CC are inserted together. Current 16 inserts the curve with the event. Older bridges can need a second edit. "
              "Read controls_added and curve_history. Follow the final undo receipt. Separate steps "
              "undo the curve first, then the insertion only if still wanted and current.")
        return joint

    @server.tool(annotations=wr, structured_output=True, meta={"cubase/settlesBeforeCancellation": True})
    @_joint_midi
    def midi_add_notes(
        notes: Annotated[list[AgentNoteInput], Field(min_length=1)],
        part: str | None = None,
        track: str | None = None,
        default_channel: Annotated[int, Field(ge=1, le=16)] = 1,
        default_velocity: Annotated[int, Field(ge=1, le=127)] = 100,
        repeat: Repeat | None = None,
        receipt: Literal["full", "ids", "summary"] = "full",
        part_at: AutomationPositionSpec | None = None,
    ) -> dict[str, Any]:
        """Add to a part (ID/name/selected) or track= (find/create part). C3 = sci:C4 = 60. Example {'pitch':'sci:D4','start':'2:1','duration':'1/8'}. Numeric duration and repeat.every count quarters. repeat includes group 1. receipt=ids/summary keeps counts, optional IDs and anomalies. track and part_at (position inside the Part) disambiguate names. release_velocity sets the note-off velocity (0..127)."""
        result = _run(
            studio.midi_add_notes,
            notes,
            part=part,
            track=track,
            default_channel=default_channel,
            default_velocity=default_velocity,
            repeat=repeat,
            checkpoint=check_cancelled,
            part_at=part_at,
        )
        return _batch.midi_receipt(result, receipt)

    @server.tool(annotations=wr, structured_output=True, meta={"cubase/settlesBeforeCancellation": True})
    @_joint_midi
    def midi_compose(
        chords: Annotated[list[str], Field(min_length=1, max_length=64)],
        part: str | None = None,
        track: str | None = None,
        part_name: str | None = None,
        create_track_if_missing: bool = False,
        color_index: Annotated[int, Field(ge=0, le=511)] | None = None,
        start: PositionSpec = "1:1",
        key: str = "C major",
        pattern: Annotated[PatternKind, BeforeValidator(normalize_pattern)] = "block",
        beats_per_chord: Annotated[float, Field(gt=0.0, le=32.0)] = 4.0,
        octave: Annotated[int, Field(ge=0, le=7)] = 3,
        velocity: Annotated[int, Field(ge=1, le=127)] | list[Annotated[int, Field(ge=1, le=127)]] = 92,
        velocity_contour: VelocityContour = "accent_downbeat",
        gate: Annotated[float, Field(gt=0.05, le=1.5)] = 0.92,
        swing: Annotated[float, Field(ge=0.0, le=0.5)] = 0.0,
        humanize_velocity: Annotated[int, Field(ge=0, le=32)] = 6,
        humanize_timing_beats: Annotated[float, Field(ge=0.0, le=0.25)] = 0.0,
        voice_lead: bool = True,
        channel: Annotated[int, Field(ge=1, le=16)] = 1,
        seed: int = 42,
        dry_run: bool = False,
    ) -> dict[str, Any]:
        """For exact notes use part_create + midi_add_notes. Compose voice-led chords ('Cmaj7','Dm7:2','NC:2' or Roman 'I','vi','ii7','V7'), piano ballad, melody motif, arps, basslines, or GM drums (incl. trap/pop_rock). Pass track + create_track_if_missing=true (+ optional color_index) to create track, color, part and notes in one call."""
        return _run(
            studio.midi_compose,
            chords,
            part=part,
            track=track,
            part_name=part_name,
            create_track_if_missing=create_track_if_missing,
            color_index=color_index,
            start=start,
            key=key,
            pattern=pattern,
            beats_per_chord=beats_per_chord,
            octave=octave,
            velocity=velocity,
            velocity_contour=velocity_contour,
            gate=gate,
            swing=swing,
            humanize_velocity=humanize_velocity,
            humanize_timing_beats=humanize_timing_beats,
            voice_lead=voice_lead,
            channel=channel,
            seed=seed,
            dry_run=dry_run,
            checkpoint=check_cancelled,
        )

    def _release_help307(fn):
        if midi16:
            fn.__annotations__["edits"]="Annotated[list[AgentNoteEditInput] | list[LyricEdit426], Field(min_length=1)]"
            fn.__doc__=(fn.__doc__ or "")+' Edit short lyrics in a Part with edits=[{"lyric_id":"…","text":"la"}] using native_score.lyrics.rows[].id from midi_read_notes(native_score=true). Up to 7 UTF-16 units. Use a separate step for notes.'

        return fn

    @server.tool(annotations=wr, structured_output=True)
    @_release_help307
    def midi_edit_notes(
        edits: Annotated[list[AgentNoteEditInput], Field(min_length=1)],
        part: str | None = None,
        track: str | None = None,
        part_at: AutomationPositionSpec | None = None,
    ) -> dict[str, Any]:
        """Edit notes by ID. Pitch (C3 = sci:C4 = 60), velocity, start, duration ('3/16', '1/8T', '1 bar', '240 ticks' or quarter count), duration_beats/duration_ticks/end or muted. track and part_at (position inside the Part) disambiguate names. release_velocity sets the note-off velocity (0..127)."""
        return _run(studio.midi_edit_notes, edits, part=part, track=track, part_at=part_at, checkpoint=check_cancelled)

    def _editor_strum(fn):
        if midi16:
            fn.__annotations__["action"] = "Literal[TransformKind, 'native_strum_reset', 'native_strum_apply', 'native_strum_settings', 'native_transpose_settings', 'native_length_settings', 'native_scale_settings', 'delete_identical_notes', 'trim_overlaps_same_pitch', 'trim_overlaps_by_onset', 'nudge', 'nudge_start', 'nudge_end', 'reverse_onsets', 'trim_start', 'trim_end', 'quantize_lengths']"
            fn.__doc__ = (fn.__doc__ or "") + (
                '\n16 · Background edits. Use part and optional event_ids or a start/end range. Full midi_read_notes.note_ids from one Part can supply part. No editor or UI selection needed.\n'
                'transpose edits pitches. Optional pitch_range=[low,high] folds by octave after scale snap. legato approaches the next selected onset minus gap_ticks (default 1, negative overlaps). strength=0.5 goes halfway. Last chord stays.\n'
                'Preview with preview=true or edit directly. nudge, nudge_start and nudge_end take signed shift_ticks. reverse_onsets mirrors starts. trim_overlaps_same_pitch or trim_overlaps_by_onset shortens within each channel (gap_ticks default 0). trim_start and trim_end use anchor or cut_line=[{pitch,position},{pitch,position}]. quantize_lengths uses grid_division and strength 0..1, keeping starts. delete_identical_notes removes exact duplicates, retaining distinct values.\n'
                'strum writes timing at current note positions. Add end_strength and optional end_slope (-1..1) for two-edge curves. Use strength=0 for releases alone, end_strength=0 for attacks alone. Positive releases end lower notes first. fixed_note_ends anchors releases. preview=true is optional. Undo with Cubase Undo.\n'
                '16 · Separate Key Editor. native_transpose_settings reads or sets Transpose Inspector preferences without transposing notes: semitones, use_range, use_scale_correction, top_note/bottom_note (0..127), key_note/old_ref_key_note (0..11 or C..B), scale_number/old_scale_number. '
                'native_length_settings reads Key Editor Length state (legato_mode, read-only legato_sliding/overlap) and sets legato_mode without modifying notes. '
                'native_scale_settings reads or sets Scale Assistant preferences without quantizing notes: root_key (0..11 or C..B), scale_number, show_scale_guides, snap_pitch_editing, snap_live_input, use_chord_track (requires a Chord Track with events), chord_track_mode (0..2).\n'
                'native_strum_settings acts immediately on selected notes. For releases alone set start_enabled=false, end_enabled=true, end_strength_pct=25. Only explicit switches change activation. Read strengths by default. Add strum_fields for start_enabled, end_enabled, start_slope_pct, end_slope_pct, target_position_pct, keep_end or max_spread. See before/after for switches. Top-level flags report strength availability. Set any directly. Strengths (start_strength_pct, end_strength_pct), slopes and position use -100..100. max_spread takes 1/64, 1/32, 1/16, 1/8 or 1/4. It is set first and alone does not retime notes. For multiple Parts omit part/event_ids and read qualified_note_ids. For one Part optional event_ids must match all selected notes.\n'
                "Do not follow a panel edit with Apply. native_strum_apply uses existing settings and can clear offsets. native_strum_reset clears native offsets only. Both target selected notes and may add an Undo step even if timing stays. For Lower Zone commands select one Project Part and notes in it. Inspect offsets via midi_read_notes(scope='editor_selection',native_score=true).")
            from inspect import Parameter, signature
            from functools import wraps
            sig = signature(fn, eval_str=True)

            @wraps(fn)
            def plan(*args, preview=False, start_strength_pct=None, end_strength_pct=None,
                     start_slope_pct=None, end_slope_pct=None, target_position_pct=None, max_spread=None, strum_fields=None, keep_end=None, start_enabled=None, end_enabled=None, shift_ticks=None, cut_line=None, pitch_range=None, **kwargs):
                action = args[0] if args else kwargs.get("action")
                t_prefs = {k: kwargs.pop(k) for k in ("use_range", "use_scale_correction", "top_note", "bottom_note", "key_note", "old_ref_key_note", "old_scale_number") if k in kwargs}
                l_prefs = {k: kwargs.pop(k) for k in ("legato_mode",) if k in kwargs}
                s_prefs = {k: kwargs.pop(k) for k in ("root_key", "show_scale_guides", "snap_pitch_editing", "snap_live_input", "use_chord_track", "chord_track_mode") if k in kwargs}
                scale_num = kwargs.pop("scale_number", None)
                other_panel = (shift_ticks, cut_line, pitch_range, start_strength_pct,
                               end_strength_pct, start_slope_pct, end_slope_pct, target_position_pct, max_spread, strum_fields,
                               keep_end, start_enabled, end_enabled, kwargs.get("event_ids"), kwargs.get("end_strength"), kwargs.get("end_slope"))
                if action == "native_transpose_settings":
                    if preview or any(v is not None for v in (*other_panel, *l_prefs.values(), *s_prefs.values())):
                        raise ValueError("Use only part and transpose preference fields with native_transpose_settings.")
                    return _run(studio.midi_transform_notes, action, part=kwargs.get("part"),
                                semitones=kwargs.get("semitones"), scale_number=scale_num,
                                checkpoint=check_cancelled, **t_prefs)
                if any(v is not None for v in t_prefs.values()):
                    raise ValueError("Transpose settings require native_transpose_settings.")
                if action == "native_length_settings":
                    if preview or scale_num is not None or kwargs.get("semitones") is not None or any(v is not None for v in (*other_panel, *s_prefs.values())):
                        raise ValueError("Use only part and legato_mode with native_length_settings.")
                    return _run(studio.midi_transform_notes, action, part=kwargs.get("part"),
                                checkpoint=check_cancelled, **l_prefs)
                if any(v is not None for v in l_prefs.values()):
                    raise ValueError("Length settings require native_length_settings.")
                if action == "native_scale_settings":
                    if preview or kwargs.get("semitones") is not None or any(v is not None for v in other_panel):
                        raise ValueError("Use only part and Scale Assistant fields with native_scale_settings.")
                    return _run(studio.midi_transform_notes, action, part=kwargs.get("part"),
                                scale_number=scale_num, checkpoint=check_cancelled, **s_prefs)
                if any(v is not None for v in s_prefs.values()):
                    raise ValueError("Scale Assistant settings require native_scale_settings.")
                if scale_num is not None:
                    raise ValueError("Use scale_number with native_transpose_settings or native_scale_settings.")
                if kwargs.get("semitones") is None:
                    kwargs.pop("semitones",None)
                elif not -127 <= kwargs["semitones"] <= 127:
                    raise ValueError("Use -127 to 127 semitones for a note transform.")
                edges={k:kwargs.pop(k) for k in ("end_strength","end_slope") if k in kwargs}
                edges={k:v for k,v in edges.items() if v is not None}
                if edges and (action!="strum" or "end_strength" not in edges):
                    raise ValueError("Use end_strength and optional end_slope with action='strum'.")
                contour = dict(start_slope_pct=start_slope_pct,end_slope_pct=end_slope_pct,
                               target_position_pct=target_position_pct,max_spread=max_spread,strum_fields=strum_fields,keep_end=keep_end,
                               start_enabled=start_enabled,end_enabled=end_enabled)
                if action != "native_strum_settings" and any(x is not None for x in contour.values()):
                    raise ValueError("Strum panel fields require native_strum_settings.")
                if pitch_range is not None and action != "transpose":
                    raise ValueError("Use pitch_range with transpose.")
                if action in ('delete_identical_notes', 'trim_overlaps_same_pitch', 'trim_overlaps_by_onset', 'nudge', 'nudge_start', 'nudge_end', 'reverse_onsets', 'trim_start', 'trim_end', 'quantize_lengths'):
                    if start_strength_pct is not None or end_strength_pct is not None:
                        raise ValueError("Strength percentages require native_strum_settings.")
                    x=sig.bind(*args, **kwargs).arguments
                    return _run(studio.midi_transform_notes,action,part=x.get("part"),event_ids=x.get("event_ids"),
                                start=x.get("start"),end=x.get("end"),gap_ticks=x.get("gap_ticks") or 0,
                                shift_ticks=shift_ticks,anchor=x.get("anchor"),cut_line=cut_line,preview=preview,checkpoint=check_cancelled,
                                **({"grid_division": x.get("grid_division","1/16"), "strength": x.get("strength",1)}
                                   if action=="quantize_lengths" else {}))
                if cut_line is not None:
                    raise ValueError("Use cut_line with trim_start or trim_end.")
                if shift_ticks is not None:
                    raise ValueError("Use shift_ticks with nudge, nudge_start or nudge_end.")
                if kwargs.get("gap_ticks",1) is None:
                    kwargs.pop("gap_ticks")
                if action == "native_strum_settings":
                    if preview:
                        raise ValueError("Omit the strengths to read the panel. No edit sent.")
                    # The SDK can supply defaults of the unrelated transform actions.
                    bound = sig.bind(*args, **kwargs)
                    return _run(studio.midi_transform_notes, action, part=bound.arguments.get("part"),
                                event_ids=bound.arguments.get("event_ids"), start_strength_pct=start_strength_pct,
                                end_strength_pct=end_strength_pct, checkpoint=check_cancelled, **contour)
                if start_strength_pct is not None or end_strength_pct is not None:
                    raise ValueError("Strength percentages require action='native_strum_settings'. No edit sent.")
                if pitch_range is not None:
                    if preview:
                        raise ValueError("Transpose does not support preview.")
                    bound = sig.bind(*args, **kwargs)
                    return _run(studio.midi_transform_notes, **bound.arguments, pitch_range=pitch_range, checkpoint=check_cancelled)
                if edges:
                    bound=sig.bind(*args,**kwargs)
                    return _run(studio.midi_transform_notes,**bound.arguments,**edges,
                                preview=preview,checkpoint=check_cancelled)
                if not preview:
                    return fn(*args, **kwargs)
                bound = sig.bind(*args, **kwargs)
                bound.apply_defaults()
                if bound.arguments["action"] != "strum":
                    raise ValueError("Use preview only with action='strum'. No edit sent.")
                return _run(studio.midi_transform_notes, **bound.arguments, preview=True, checkpoint=check_cancelled)

            pct = Annotated[float, Field(ge=-100, le=100, strict=True, allow_inf_nan=False)] | None
            strengths = [Parameter(k, Parameter.KEYWORD_ONLY, default=None, annotation=pct)
                         for k in ("start_strength_pct", "end_strength_pct", 'start_slope_pct', 'end_slope_pct', 'target_position_pct')]
            strengths.append(Parameter("strum_fields",Parameter.KEYWORD_ONLY,default=None,annotation=list[str] | None))
            strengths.extend(Parameter(k,Parameter.KEYWORD_ONLY,default=None,annotation=Annotated[float, Field(ge=-1,le=1,strict=True,allow_inf_nan=False)] | None) for k in ("end_strength","end_slope"))
            strengths.append(Parameter("max_spread",Parameter.KEYWORD_ONLY,default=None,annotation=Annotated[str, Field(strict=True)] | None))
            strengths.extend(Parameter(k,Parameter.KEYWORD_ONLY,default=None,annotation=Annotated[bool, Field(strict=True)] | None) for k in ("start_enabled", "end_enabled"))
            strengths.append(Parameter("keep_end",Parameter.KEYWORD_ONLY,default=None,annotation=Annotated[bool, Field(strict=True)] | None))
            strengths.extend(Parameter(k,Parameter.KEYWORD_ONLY,default=None,
                             annotation=Annotated[bool,Field(strict=True)] | None) for k in ("use_range","use_scale_correction","legato_mode","show_scale_guides","snap_pitch_editing","snap_live_input","use_chord_track"))
            strengths.extend(Parameter(k,Parameter.KEYWORD_ONLY,default=None,
                             annotation=Annotated[int,Field(strict=True,ge=0,le=127)] | None) for k in ("top_note","bottom_note"))
            strengths.extend(Parameter(k,Parameter.KEYWORD_ONLY,default=None,
                             annotation=Annotated[int,Field(strict=True,ge=0,le=11)] | str | None) for k in ("key_note","old_ref_key_note","root_key"))
            strengths.extend(Parameter(k,Parameter.KEYWORD_ONLY,default=None,
                             annotation=Annotated[int,Field(strict=True,ge=0,le=4096)] | None) for k in ("scale_number","old_scale_number"))
            strengths.append(Parameter("chord_track_mode",Parameter.KEYWORD_ONLY,default=None,
                             annotation=Annotated[int,Field(strict=True,ge=0,le=2)] | None))
            exposed=[p.replace(default=None,annotation=int | None) if p.name=="gap_ticks" else
                     p.replace(default=None,annotation=Annotated[int,Field(ge=-(2**31),le=2**31-1)] | None) if p.name=="semitones" else p
                     for p in sig.parameters.values()]
            plan.__signature__ = sig.replace(parameters=[*exposed,
                Parameter("pitch_range",Parameter.KEYWORD_ONLY,default=None,
                          annotation=Annotated[list[Annotated[int,Field(strict=True,ge=0,le=127)]],Field(min_length=2,max_length=2)] | None),
                Parameter("cut_line",Parameter.KEYWORD_ONLY,default=None,annotation=list[dict] | None),
                Parameter("shift_ticks",Parameter.KEYWORD_ONLY,default=None,
                          annotation=Annotated[float,Field(strict=True,allow_inf_nan=False)] | None),
                Parameter("preview", Parameter.KEYWORD_ONLY, default=False, annotation=bool), *strengths])
            return plan
        return fn

    @server.tool(annotations=wr, structured_output=True)
    @_editor_strum
    def midi_transform_notes(
        action: TransformKind,
        part: str | None = None,
        event_ids: list[str] | None = None,
        start: PositionSpec | None = None,
        end: PositionSpec | None = None,
        grid_division: str = "1/16",
        strength: Annotated[float, Field(ge=-1.0, le=1.0)] = 1.0,
        swing: Annotated[float, Field(ge=0.0, le=1.0)] = 0.0,
        quantize_ends: bool = False,
        semitones: Annotated[int, Field(ge=-127, le=127)] = 0,
        scale: str | None = None,
        factor: float = 1.0,
        offset: int = 0,
        start_velocity: Annotated[int, Field(ge=1, le=127)] | None = None,
        end_velocity: Annotated[int, Field(ge=1, le=127)] | None = None,
        timing_ticks: Annotated[int, Field(ge=0, le=480)] = 12,
        velocity_range: Annotated[int, Field(ge=0, le=64)] = 8,
        seed: int = 42,
        gap_ticks: Annotated[int, Field(ge=0)] = 1,
        duration_beats: Annotated[float, Field(gt=0)] | None = None,
        anchor: str | None = None,
        include_controllers: bool = False,
        slope: Annotated[float, Field(ge=-1.0, le=1.0)] = 0.0,
        position_pct: Annotated[float, Field(ge=-100.0, le=100.0)] = 100.0,
        max_spread_ticks: Annotated[int, Field(ge=0, description="Limit per adjacent pair. Three notes at 48 and strength 1 span 96 ticks at slope 0.")] = 30,
        fixed_note_ends: bool = False,
        velocity_slope: Annotated[int, Field(ge=-126, le=126)] = 0,
    ) -> dict[str, Any]:
        """Piano Roll transforms: quantize (grid_division='1/4'..'1/64' or triplets '1/8T'/'1/16T', strength 0..1, swing), transpose (semitones + optional scale snap like 'C major' / 'A minor' / 'D dorian'), velocity_scale, velocity_ramp, humanize, legato (chord-aware), fixed_length, scale_length (factor; anchor 'start'/'end'/position also moves starts; include_controllers moves CC/pitch bend/aftertouch in range too, one undo per 10,000 changes), or strum (chords within 1/32: strength -1..1 sign=direction times max_spread_ticks, slope -1..1, position_pct, fixed_note_ends, velocity_slope)."""
        return _run(
            studio.midi_transform_notes,
            action,
            part=part,
            event_ids=event_ids,
            start=start,
            end=end,
            grid_division=grid_division,
            strength=strength,
            swing=swing,
            quantize_ends=quantize_ends,
            semitones=semitones,
            scale=scale,
            factor=factor,
            offset=offset,
            start_velocity=start_velocity,
            end_velocity=end_velocity,
            timing_ticks=timing_ticks,
            velocity_range=velocity_range,
            seed=seed,
            gap_ticks=gap_ticks,
            duration_beats=duration_beats,
            anchor=anchor,
            include_controllers=include_controllers,
            slope=slope,
            position_pct=position_pct,
            max_spread_ticks=max_spread_ticks,
            fixed_note_ends=fixed_note_ends,
            velocity_slope=velocity_slope,
            checkpoint=check_cancelled,
        )

    def _expression_scope206(fn):
        if not midi16:
            return fn
        from functools import wraps
        from inspect import Parameter, signature

        @wraps(fn)
        def read(*args, scope="part", note_ids=None, detail=False, **kwargs):
            if detail is not False:
                kwargs["detail"] = detail
            if note_ids is not None:
                kwargs["note_ids"] = note_ids
            elif scope == "part" and detail is False:
                return fn(*args, **kwargs)
            return _run(studio.note_expression_read, *args, scope=scope, **kwargs)

        sig = signature(fn, eval_str=True)
        scope = Parameter("scope", Parameter.KEYWORD_ONLY, default="part",
                          annotation=Literal["part", "editor_selection", "part_selection"])
        ids = Parameter("note_ids", Parameter.KEYWORD_ONLY, default=None, annotation=str | list[str] | None)
        detail = Parameter("detail", Parameter.KEYWORD_ONLY, default=False, annotation=bool)
        read.__signature__ = sig.replace(parameters=[*sig.parameters.values(), scope, ids, detail])
        read.__doc__ = ("Read Note Expression streams and values for a Part or scope='editor_selection' "
                        "for selected notes of the current Key Editor Part. Without a separate editor, supporting bridges use "
                        "marks in the single selected Project MIDI Part (editor_view_verified=false). Optional part must match it. "
                        "For Lower Zone marks, scope='part_selection' reads marked notes and their expression from one "
                        "named Part or the single project-selected MIDI Part (omit part or use '@selected'). "
                        "This scope does not identify a current editor. "
                        "Optional note_ids takes one note ID or a list from midi_read_notes. "
                        "detail=true adds velocity, velocity_normalized, release_velocity and the observed "
                        "release_normalized when available. It also returns "
                        "track_id_at_part_resolution for a resolved Part. When available, track_id_at_part_read gives the "
                        "owner observed alongside the notes. "
                        "Return matching notes in Part order with their streams and point IDs. "
                        "missing_note_ids lists IDs outside the requested scope. "
                        "selected_note_ids keeps the captured note selection before filtering. "
                        "point_count includes containers, value_point_count excludes them. Stored native position "
                        "has no verified musical time conversion. include_catalog queries VST3 types on the Part’s instrument track "
                        "or an explicit channel (required for separate MIDI tracks). A catalog lists supported types. "
                        "Use part_expression.value_point_count for stored values. A complete zero means there are no "
                        "stored value points in this scope. part_expression.observed_parameter_ids lists measured native "
                        "IDs. Empty results can show a separate parameter_id_example. SDK type IDs have no confirmed "
                        "mapping to native parameter IDs.")
        return read

    @server.tool(annotations=ro, structured_output=True)
    @_expression_scope206
    def note_expression_read(
        part: PartRef = None,
        channel: str | None = None,
        include_catalog: bool = False,
        bus_index: Annotated[int, Field(ge=0, le=63)] = 0,
        midi_channel: Annotated[int, Field(ge=1, le=16)] = 1,
    ) -> dict[str, Any]:
        """Read per-note expression streams and points with musical positions. point_count includes containers, value_point_count counts measured values. Query VST3 types with include_catalog=true and channel."""
        return _run(
            studio.note_expression_read,
            part=part,
            channel=channel,
            include_catalog=include_catalog,
            bus_index=bus_index,
            midi_channel=midi_channel,
        )

    @server.tool(annotations=wr, structured_output=True)
    def note_expression_edit(
        action: Literal["initialize", "add_parameter", "add_points", "delete_points", "edit_points", "upsert"],
        part: str | None = None,
        note_id: str | None = None,
        parameter_id: Annotated[int, Field(ge=0)] | None = None,
        points: list[AgentNoteExpressionPointInput] | None = None,
        curves: list[AgentNoteExpressionCurveInput] | None = None,
        delete_point_ids: list[str] | None = None,
        edits: list[AgentNoteExpressionEditInput] | None = None,
    ) -> dict[str, Any]:
        """Initialize, upsert, add/delete, or edit per-note VST3 Note Expression points at musical positions while preserving existing articulations, directions and lyrics. Easiest multi-curve path: pass action='upsert' (or 'initialize'/'add_points') with curves=[{parameter_id, points:[{position, normalized}]}] to write one or multiple parameter curves in a SINGLE call (empty notes initialize all curves atomically in one step; existing notes add/update each curve). Single-curve path: pass parameter_id (e.g. 0, 1, 2) and points=[{position, normalized, parameter_id?}]. For edit_points, pass edits=[{note_id, point_id, parameter_id, normalized?, position?}]."""
        return _run(
            studio.note_expression_edit,
            action,
            part=part,
            note_id=note_id,
            parameter_id=parameter_id,
            points=points,
            curves=curves,
            delete_point_ids=delete_point_ids,
            edits=edits,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=destr, structured_output=True)
    def midi_delete_events(
        event_ids: Annotated[list[str], Field(min_length=1)] | None = None,
        part: str | None = None,
        track: str | None = None,
        part_at: AutomationPositionSpec | None = None,
        start: AutomationPositionSpec | None = None,
        end: AutomationPositionSpec | None = None,
        channel: Annotated[int, Field(ge=1, le=16)] | None = None,
        controller: Annotated[int, Field(ge=0, le=127)] | None = None,
    ) -> dict[str, Any]:
        """Delete existing MIDI events (notes, CC, pitch bend, program, pressure, SysEx) by exact event IDs from midi_read_*. Auto-batched up to 128 events per transaction. track and part_at (position inside the Part) disambiguate names. [start,end) accepts musical positions, project_tick or seconds (numeric or 2.5s). Omit IDs to target CC only by controller, channel and/or time range."""
        return _run(studio.midi_delete_events, event_ids, part=part, track=track, part_at=part_at, start=start, end=end, channel=channel, controller=controller, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def midi_set_event_channels(
        edits: Annotated[list[MidiEventChannelEdit], Field(min_length=1)],
        part: str | None = None,
    ) -> dict[str, Any]:
        """Change the stored MIDI channel (1–16) of existing Notes or CC points. Shared Copies change together, with affected Part IDs on the mixed MIDI path. Use their IDs and current channels from a MIDI read. Omit part to use the selected part. Returns retain_request_id per native Undo batch. Requires the native event channel capability."""
        return _run(studio.midi_set_event_channels, edits, part=part, checkpoint=check_cancelled)

    @server.tool(annotations=ro, structured_output=True)
    @_row_fields
    @_part_marks298
    def midi_read_controls(
        part: PartRef = None,
        controller: Annotated[int, Field(ge=0, le=127)] | None = None,
        scope: Literal["part", "editor_selection"] = "part",
        track: str | None = None,
        part_at: AutomationPositionSpec | None = None,
        start: AutomationPositionSpec | None = None,
        end: AutomationPositionSpec | None = None,
        channel: Annotated[int, Field(ge=1, le=16)] | None = None,
        offset: Annotated[int, Field(ge=0)] = 0,
        limit: Annotated[int, Field(ge=1)] | None = None,
    ) -> dict[str, Any]:
        """Read MIDI Control Change (CC) points with IDs, controller number/name, value, channel, curve shape, musical position, and project_tick. track and part_at (position inside the Part) disambiguate names. [start,end) accepts musical positions, project_tick or seconds (numeric or 2.5s). Use offset, limit, next_offset to page."""
        return _run(studio.midi_read_controls, part, controller=controller, scope=scope, track=track, part_at=part_at, start=start, end=end, channel=channel, offset=offset, limit=limit)

    @server.tool(annotations=wr, structured_output=True)
    def midi_add_controls(
        controls: Annotated[list[ControlDraw], Field(min_length=1)],
        part: str | None = None,
        default_channel: Annotated[int, Field(ge=1, le=16)] = 1,
        receipt: Literal["full", "ids", "summary"] = "full",
        track: str | None = None,
        part_at: AutomationPositionSpec | None = None,
        replace: MidiReplaceRange | None = None,
        repeat: AutomationRepeat | None = None,
    ) -> dict[str, Any]:
        """Add MIDI Control Change points at musical positions (e.g. {'controller': 1, 'value': 80, 'position': '2:1'}). Omit part to use selected MIDI part. receipt=ids/summary keeps counts, optional IDs and anomalies. track and part_at (position inside the Part) disambiguate names. Native curve/curve_shape per point: linear, hold, bezier (default xyw .25,.75,1). repeat.every accepts bars/beats/ticks/seconds. replace={start,end} replaces only incoming lanes and channels in [start,end). Current 16 inserts curves with their events. Older bridges may need two edits. Track alone uses the Part at the earliest point, even if later points extend past it. On a gap, creates one Part spanning the expanded points. replace requires an existing Part. Optional ramp={end:'3:1',to:90,every:'1/16'} writes discrete points through end minus one tick. No Program ramps."""
        result = _run(
            studio.midi_add_controls,
            controls,
            part=part,
            default_channel=default_channel,
            checkpoint=check_cancelled,
            track=track, part_at=part_at, replace=replace, repeat=repeat,
        )
        return _batch.midi_receipt(result, receipt)

    @server.tool(annotations=wr, structured_output=True)
    def midi_edit_controls(
        edits: Annotated[list[AgentControlEditInput], Field(min_length=1)] | None = None,
        part: str | None = None,
        track: str | None = None,
        part_at: AutomationPositionSpec | None = None,
        start: AutomationPositionSpec | None = None,
        end: AutomationPositionSpec | None = None,
        channel: Annotated[int, Field(ge=1, le=16)] | None = None,
        controller: Annotated[int, Field(ge=0, le=127)] | None = None,
        scale: float | None = None,
        delta: float | None = None,
        thin: float | None = None,
    ) -> dict[str, Any]:
        """Edit existing MIDI CC points by ID: change value (0..127), move to a new musical position, and/or change curve shape ('linear', 'hold', 'bezier'). track and part_at (position inside the Part) disambiguate names. [start,end) accepts musical positions, project_tick or seconds (numeric or 2.5s). Without edits, transform CC by controller, channel or time range. An explicit part alone covers all its CC. Apply scale*value+delta (round half up, clamp 0..127) and/or thin=max CC error. Native curve_shape aliases curve."""
        return _run(studio.midi_edit_controls, edits, part=part, track=track, part_at=part_at, start=start, end=end, channel=channel, controller=controller, scale=scale, delta=delta, thin=thin, checkpoint=check_cancelled)

    @server.tool(annotations=ro, structured_output=True)
    @_row_fields
    @_part_marks298
    def midi_read_lanes(
        part: PartRef = None,
        kind: MidiLaneKind | None = None,
        scope: Literal["part", "editor_selection"] = "part",
        track: str | None = None,
        part_at: AutomationPositionSpec | None = None,
        start: AutomationPositionSpec | None = None,
        end: AutomationPositionSpec | None = None,
        channel: Annotated[int, Field(ge=1, le=16)] | None = None,
        offset: Annotated[int, Field(ge=0)] = 0,
        limit: Annotated[int, Field(ge=1)] | None = None,
    ) -> dict[str, Any]:
        """Read non-CC MIDI lanes (pitch_bend, program_change, channel_pressure, poly_pressure, sysex) with decoded values and musical positions. track and part_at (position inside the Part) disambiguate names. [start,end) accepts musical positions, project_tick or seconds (numeric or 2.5s). Use offset, limit, next_offset to page."""
        return _run(studio.midi_read_lanes, part, kind=kind, scope=scope, track=track, part_at=part_at, start=start, end=end, channel=channel, offset=offset, limit=limit)

    def _lane_help445(fn):
        if midi16:
            if fn.__name__ == "midi_edit_lane_points":
                from .facade import AgentLaneEditInput16
                fn.__annotations__["edits"] = Annotated[list[AgentLaneEditInput16], Field(min_length=1)]
                fn.__doc__ = ("Edit non-CC MIDI by ID in one Part. Use signed_value (-8192..8191), pressure, "
                              "program_number or message_hex from midi_read_lanes. value (unsigned), signed_pitch_bend "
                              "and sysex_hex still work. Combine position, channel, poly key or curve as applicable. "
                              "For existing SysEx use complete F0...F7 hex without spaces (up to 65536 bytes), "
                              "no channel. Check changed and unconfirmed_events.")
            fn.__doc__ += " To add SysEx use midi_file_io(action='import_into_part') with a .mid file."
        return fn

    @server.tool(annotations=wr, structured_output=True, meta={"cubase/settlesBeforeCancellation": True})
    @_lane_help445
    def midi_add_lane_points(
        points: Annotated[list[LaneDraw], Field(min_length=1)],
        part: str | None = None,
        default_channel: Annotated[int, Field(ge=1, le=16)] = 1,
        receipt: Literal["full", "ids", "summary"] = "full",
        track: str | None = None,
        part_at: AutomationPositionSpec | None = None,
        replace: MidiReplaceRange | None = None,
        repeat: AutomationRepeat | None = None,
    ) -> dict[str, Any]:
        """Add Pitch Bend, Program Change, Channel Pressure, or Poly Pressure points at musical positions in an unshared MIDI Part. receipt=ids/summary keeps counts, optional IDs and anomalies. track and part_at (position inside the Part) disambiguate names. Native curve/curve_shape per point: linear, hold, bezier (default xyw .25,.75,1). repeat.every accepts bars/beats/ticks/seconds. replace={start,end} replaces only incoming lanes and channels in [start,end). Current 16 inserts curves with their events. Older bridges may need two edits. Track alone uses the Part at the earliest point, even if later points extend past it. On a gap, creates one Part spanning the expanded points. replace requires an existing Part. Optional ramp={end:'3:1',to:90,every:'1/16'} writes discrete points through end minus one tick. No Program ramps."""
        result = _run(
            studio.midi_add_lane_points,
            points,
            part=part,
            default_channel=default_channel,
            checkpoint=check_cancelled,
            track=track, part_at=part_at, replace=replace, repeat=repeat,
        )
        return _batch.midi_receipt(result, receipt)

    @server.tool(annotations=wr, structured_output=True)
    @_lane_help445
    def midi_edit_lane_points(
        edits: Annotated[list[AgentLaneEditInput], Field(min_length=1)],
        part: str | None = None,
        track: str | None = None,
        part_at: AutomationPositionSpec | None = None,
    ) -> dict[str, Any]:
        """Edit existing Pitch Bend, Program Change, Pressure, or SysEx events by ID in one Part. Use track and part_at to disambiguate a name. Set value, position, channel, poly key or curve as applicable. For SysEx, read id and message_hex with midi_read_lanes, then pass one {id, sysex_hex} per event in edits. Use a complete F0...F7 hex message without spaces, up to 512 bytes on 15 or 65536 on 16 per message within the native batch limits. SysEx has no channel. Cubase 16 can move and replace the same event in place with position and sysex_hex in the same row. Check changed[].message_hex and any unconfirmed_events on 16."""
        return _run(studio.midi_edit_lane_points, edits, part=part, track=track, part_at=part_at, checkpoint=check_cancelled)

    if midi16:
        @server.tool(annotations=wr, structured_output=True)
        def track_preset(
            action: Literal["search", "load", "save", "inspect", "job", "restore_outputs"] = "search",
            preset: str | list[str] | None = None,
            roots: list[str] | None = None, query: str = "", preview: StrictBool = False,
            offset: int = 0, limit: int = 20, track_ids: list[str] | None = None,
            channel_ids: list[str] | None = None, job_id: str | None = None,
            timeout: float = 15.,
            output_path: str | None = None,
            tracks: list[str] | None = None,
            overwrite: StrictBool = False,
            restore_outputs: StrictBool = True,
        ) -> dict[str, Any]:
            """Cubase .trackpreset. Use results[].tracks[].channel_id for track-to-mixer matches. Never zip track_ids with channel_ids. Search Multi and roots by query offline, preview=true for tracks, inserts and routing. Use search with preview=true and preset (one path or ordered list) for exact file readback. On supported Cubase 16 bridges, action='load' directly loads local .trackpreset files via Cubase's native multi-track loader (no MediaBay UI), separates file_saved_outputs, internal_outputs_before_restore, and restored_internal_outputs, and restores internal outputs by default (set restore_outputs=false to inspect raw native wiring first). action='save' natively writes specified tracks/track_ids (or '@selected' when omitted) to an absolute output_path (or preset) .trackpreset file without overwriting unless overwrite=true. action='restore_outputs' explicitly assigns saved internal outputs for one instance's track_ids/channel_ids. Inspect is read-only. Do not repeat creation on uncertain results."""
            return _run(studio.track_preset, action, preset=preset, roots=roots, query=query, preview=preview,
                        offset=offset, limit=limit, track_ids=track_ids, channel_ids=channel_ids, job_id=job_id,
                        timeout=timeout, output_path=output_path, tracks=tracks, overwrite=overwrite,
                        restore_outputs=restore_outputs, allow_mediabay=not background_only, checkpoint=check_cancelled)
    else:
        @server.tool(annotations=wr, structured_output=True)
        def track_preset(
            action: Literal["search", "load", "inspect", "job"] = "search",
            preset: str | list[str] | None = None,
            roots: list[str] | None = None, query: str = "", preview: StrictBool = False,
            offset: int = 0, limit: int = 20, track_ids: list[str] | None = None,
            channel_ids: list[str] | None = None, job_id: str | None = None,
            timeout: float = 15.,
        ) -> dict[str, Any]:
            """Cubase .trackpreset. Search Multi and extra roots offline by query, preview=true for saved tracks, inserts and routing. Load preset by unique name, full path or ordered list (repeat for separate instances). Uses active MediaBay, creates new tracks, no overlay. Check per-instance new IDs and issues before retrying. Inspect one preset with its track_ids and channel_ids. Job reads a pending MediaBay command by job_id."""
            if background_only and action == "load":
                raise ToolError(_PRESET_FOREGROUND)
            return _run(studio.track_preset, action, preset=preset, roots=roots, query=query, preview=preview,
                        offset=offset, limit=limit, track_ids=track_ids, channel_ids=channel_ids, job_id=job_id,
                        timeout=timeout, checkpoint=check_cancelled)

    if midi16:
        @server.tool(annotations=wr, structured_output=True)
        def expression_map(
            action: Literal["read", "preview", "edit", "setup_state", "open_setup", "read_track", "read_project", "assign", "import_project", "edit_notes", "edit_directions"] = "read",
            file_path: str | None = None,
            slots: SoundSlotSelector | list[SoundSlotSelector] | None = None,
            edits: list[SlotTiming] | None = None,
            output_path: str | None = None,
            in_place: StrictBool = False,
            source_sha256: str | None = None,
            track_delay_ms: float | None = None,
            note_shift_ms: float | None = None,
            track: str | None = None,
            tracks: list[str] | None = None,
            scope: Literal["tracks","selection","all"] | None = None,
            project_id: str | None = None,
            pool_ordinal: Annotated[int, Field(strict=True, ge=1)] | None = None,
            map: str | None = None,
            unassign: StrictBool = False,
            part: str | None = None,
            notes: list[dict] | None = None,
            directions: list[dict] | None = None,
        ) -> dict[str, Any]:
            """Cubase 16 Expression Maps & articulations. Sound Slot names can differ from live articulations. Use read_track and its tracks[].articulations for playable choices. File actions: read/preview/edit .expressionmap Sound Slots (edits=[{slot:['Long',2],attack_compensation_ms:80,separation_ms:12}], '*' for all; optional track_delay_ms/note_shift_ms). Project pool actions: read_project (list project maps and optional pool_ordinal articulations), import_project (import local .expressionmap file_path into active project pool). Track assignment: read_track (inspect track map and articulations), assign (bind map or pool_ordinal, or unassign=true, on MIDI/Instrument track/tracks/scope). Part articulation edits: edit_notes (notes=[{note_id,articulation,enabled?}]), edit_directions (directions=[{articulation,position}|{id,position}|{id,delete:true}]). Window: setup_state/open_setup."""
            if background_only and action == "open_setup":
                raise ToolError("Opening the Expression Map Setup window requires a foreground-capable profile. "
                                "File actions and setup_state are available in background-only mode.")
            return _run(studio.expression_map, action, file_path=file_path, slots=slots, edits=edits,
                        output_path=output_path, in_place=in_place, source_sha256=source_sha256,
                        track_delay_ms=track_delay_ms, note_shift_ms=note_shift_ms, track=track, tracks=tracks, scope=scope,
                        project_id=project_id, pool_ordinal=pool_ordinal, map=map, unassign=unassign,
                        part=part, notes=notes, directions=directions, checkpoint=check_cancelled)
    else:
        @server.tool(annotations=wr, structured_output=True)
        def expression_map(
            action: Literal["read", "preview", "edit", "setup_state", "open_setup"] = "read",
            file_path: str | None = None,
            slots: SoundSlotSelector | list[SoundSlotSelector] | None = None,
            edits: list[SlotTiming] | None = None,
            output_path: str | None = None,
            in_place: StrictBool = False,
            source_sha256: str | None = None,
            track_delay_ms: float | None = None,
            note_shift_ms: float | None = None,
        ) -> dict[str, Any]:
            """Cubase 15 .expressionmap Sound Slots. read slots by name, 1-based index or slot_id. preview/edit edits=[{slot:['Long',2],attack_compensation_ms:80,separation_ms:12}], '*' for all. Absolute note advance and earlier switch lead respectively. For total target_advance_ms supply track_delay_ms and note_shift_ms (negative=early). Edit writes a new file and reads it back, in_place makes a backup. No MIDI moves or live assignment. setup_state/open_setup only inspect/open the setup window."""
            if background_only and action == "open_setup":
                raise ToolError("Opening the Expression Map Setup window requires a foreground-capable profile. "
                                "File actions and setup_state are available in background-only mode.")
            return _run(studio.expression_map, action, file_path=file_path, slots=slots, edits=edits,
                        output_path=output_path, in_place=in_place, source_sha256=source_sha256,
                        track_delay_ms=track_delay_ms, note_shift_ms=note_shift_ms, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def midi_file_io(
        action: Literal["export_part", "export_tracks", "import_into_part"],
        file_path: str,
        part: str | None = None,
        position: PositionSpec | None = None,
        source_track: Annotated[int, Field(ge=0)] = 0,
        tracks: list[str] | None = None,
    ) -> dict[str, Any]:
        """Export one MIDI Part to a new Type 0 480-PPQN .mid file, with events timed from project zero. Import adds the supplied position to each file tick and requires all resulting events to fit the target Part. To place an exported Part at a later start, use the destination Part start minus the source Part start as position (in project ticks). export_tracks takes tracks=[track ID or name, ...] for one Type 1 file with a tempo/meter track. Stored events only, from project zero. Export refuses overwrite."""
        return _run(
            studio.midi_file_io,
            action,
            file_path,
            part=part,
            position=position,
            source_track=source_track,
            **({"tracks": tracks} if tracks is not None else {}),
            checkpoint=check_cancelled,
        )

    def _smf_lyrics(fn):
        if not midi16:
            return fn
        from functools import wraps
        from inspect import Parameter, signature

        @wraps(fn)
        def inspect(*args, include_lyrics=False, **kwargs):
            if include_lyrics:
                return _run(studio.smf_file_exchange, *args, include_lyrics=True, **kwargs)
            return fn(*args, **kwargs)

        sig = signature(fn, eval_str=True)
        flag = Parameter("include_lyrics", Parameter.KEYWORD_ONLY, default=False, annotation=bool)
        inspect.__signature__ = sig.replace(parameters=[*sig.parameters.values(), flag])
        return inspect

    @server.tool(annotations=wr, structured_output=True)
    @_smf_lyrics
    def smf_file_exchange(
        action: Literal["inspect", "split", "bundle"],
        source_path: str | None = None,
        target_dir: str | None = None,
        conductor_path: str | None = None,
        part_paths: list[str] | None = None,
        dest_path: str | None = None,
    ) -> dict[str, Any]:
        """Offline multi-track Standard MIDI File tool (works even when Cubase is offline): inspect any Type 0/1 PPQ .mid, split a Type 1 SMF (with explicit meta-only conductor) into single-track Type 0 files + manifest.json, or bundle a Type 0 conductor + Type 0 parts into a lossless Type 1 SMF with exact LCM PPQ."""
        return _run(
            studio.smf_file_exchange,
            action,
            source_path=source_path,
            target_dir=target_dir,
            conductor_path=conductor_path,
            part_paths=part_paths,
            dest_path=dest_path,
        )

    # ======================================================================
    # DOMAIN E: Mixer, Routing, Sends, Plugins, Channel Strip & Automation
    # ======================================================================

    @server.tool(annotations=ro, structured_output=True)
    def mixer_read(channel: str | None = None, fields: list[str] | None = None) -> dict[str, Any]:
        """All channels or one by channel/track ID or name. fields=[pan,mute,solo] keeps id/name. pan=pan_normalized (0 left, .5 center, 1 right). 16 also accepts explicit fields pre_gain, phase_invert, pre_low_cut, pre_high_cut, pre_low_cut_on, pre_high_cut_on. They use separate reads. control_details carries native values and display availability."""
        if fields is not None:
            return _run(studio.mixer_read, channel, fields=fields)
        return _run(studio.mixer_read, channel)

    @server.tool(annotations=wr, structured_output=True)
    def mixer_meters_read(
        scope: Literal["both", "channels", "master_loudness", "range_loudness"] = "both",
        channel: str | None = None,
        offset: Annotated[int, Field(ge=0, le=65535)] = 0,
        limit: Annotated[int, Field(ge=1, le=64)] = 32,
        target_profile: LoudnessTargetProfile | LoudnessProfileAlias | None = None,
        samples: Annotated[int, Field(ge=1, le=3)] = 1,
        sample_interval_ms: Annotated[int, Field(ge=50, le=1000)] = 250,
        compact: bool = False,
        play_from: ProjectPositionSpec | None = None,
        play_seconds: Annotated[float, Field(gt=0, le=3600)] | None = None,
        offline_fallback: bool = True,
    ) -> dict[str, Any]:
        """Channel Peak/Clip meters and/or Main LUFS (M/S/I), LRA, True Peak. target_profile = trim diagnosis (spotify -14 LUFS, apple_music -16, club -9, ebu_r128 -23, ...). Channel pages include next_offset. Live samples=1..3. play_from+play_seconds auditions 0.5..600s. On 16, master_loudness or both samples the existing Loudness Meter during the same pass. Its input may differ from Main. Integrated LUFS, LRA and true peak include retained meter history. A named group/FX without a live meter adds an offline render unless offline_fallback=false. scope='range_loudness' renders directly for LUFS + true peak (0.4..3600s)."""
        return _run(
            studio.mixer_meters_read,
            scope,
            channel=channel,
            offset=offset,
            limit=limit,
            target_profile=target_profile,
            samples=samples,
            sample_interval_ms=sample_interval_ms,
            compact=compact,
            play_from=play_from,
            play_seconds=play_seconds,
            offline_fallback=offline_fallback,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def mixer_edit(
        edits: Annotated[list[AgentMixerEditInput], Field(min_length=1)] | None = None,
        action: Literal["unsolo_all", "unmute_all"] | None = None,
        temporary: bool = False,
        restore_token: str | None = None,
        preview: bool = False,
    ) -> dict[str, Any]:
        """Edit channels (pan 0..1 or L30/C/R50, volume_db in dB, cuts 0..1 or Hz, pre_gain 0..1). Optional native unsolo_all/unmute_all. temporary for mute/solo/pan/volume_db returns restore_token. Pass it alone to restore still-owned fields once, or with preview to inspect."""
        if temporary or restore_token is not None or preview:
            return _run(studio.mixer_edit, edits, action=action, temporary=temporary, restore_token=restore_token,
                        preview=preview, checkpoint=check_cancelled)
        if action is None:
            return _run(studio.mixer_edit, edits, checkpoint=check_cancelled)
        return _run(studio.mixer_edit, edits, action=action, checkpoint=check_cancelled)

    @server.tool(annotations=wr_idem, structured_output=True)
    @_send_contract
    def routing_read(
        route: Literal["input", "output", "send", "midi_track"],
        target: str | None = None,
        channel: str | None = None,
        send_number: Annotated[int, Field(ge=1, le=16)] | None = None,
        prepare_choices: bool = True,
    ) -> dict[str, Any]:
        """Read input, output or send (1..16 as the host has) for channel (alias target). Use midi_track for MIDI. Refresh the menu unless prepare_choices=false."""
        return _run(
            studio.routing_read,
            _route_channel(channel, target),
            route,
            send_number=send_number,
            prepare_choices=prepare_choices,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    @_send_contract
    def routing_set(
        route: RouteKind,
        destination: str,
        channel: str | None = None,
        target: str | None = None,
        send_number: Annotated[int, Field(ge=1, le=16)] | None = None,
    ) -> dict[str, Any]:
        """Route channel (alias target) by name or current choice_id. Use cubase_batch for several channels to a Group or FX."""
        return _run(
            studio.routing_set,
            _route_channel(channel, target),
            route,
            destination,
            send_number=send_number,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr_idem, structured_output=True)
    @_send_contract
    def mixer_send_edit(
        channel: str,
        send_number: Annotated[int, Field(ge=1, le=16)],
        destination: str | None = None,
        enabled: bool | None = None,
        level_db: Annotated[float | str, BeforeValidator(mixer_db_input)] | None = None,
        pre_fader: Annotated[bool | str, BeforeValidator(send_position)] | None = None,
        pan: Annotated[Annotated[float, Field(ge=0.0, le=1.0)] | str, BeforeValidator(pan_input)] | None = None,
    ) -> dict[str, Any]:
        """Configure a mixer send (1..16 as the host has) in one call: optional destination (FX/Group channel name or choice_id) routes the send first, then sets enabled, level_db (number or text like '-16.85 dB'), pre_fader (true=Pre, false=Post), and/or send pan (0..1 or L30/C/R50)."""
        return _run(
            studio.mixer_send_edit,
            channel,
            send_number,
            destination=destination,
            enabled=enabled,
            level_db=level_db,
            pre_fader=pre_fader,
            pan=pan,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=ro, structured_output=True)
    def plugins_search(
        kind: Literal["both", "effect", "instrument", "modulator"] = "both",
        query: str = "",
        offset: Annotated[int, Field(ge=0)] = 0,
        limit: Annotated[int, Field(ge=1, le=200)] = 32,
    ) -> dict[str, Any]:
        """Search Cubase’s local plug-in list by name, vendor or class_id. Default searches instruments and effects on one page. Filter with kind."""
        return _run(studio.plugins_search, kind, query, offset=offset, limit=limit)

    def _slot_kinds302(fn):
        if midi16:
            fn.__annotations__["kind"] = Literal["inserts", "instruments", "both", "modulator"]
            fn.__doc__ = (fn.__doc__ or "") + (
                " Cubase 16: kind='modulator' returns mixer_read(channel=..., fields=['modulators']) directly. "
                "Read channels[].modulators.slots and check complete and unknown_slots. "
                "Both still means inserts and instruments.")
        return fn

    @server.tool(annotations=ro, structured_output=True)
    @_slot_kinds302
    def plugins_read_slots(
        channel: str | None = None,
        kind: Literal["inserts", "instruments", "both"] = "both",
    ) -> dict[str, Any]:
        """Read effect inserts (0..15) or primary instrument slots for one channel or the mixer. Loaded instances include a plugin_id when the bridge verifies the controller."""
        return _run(studio.plugins_read_slots, channel=channel, kind=kind)

    @server.tool(annotations=wr, structured_output=True)
    def plugin_load(
        kind: Literal["effect", "instrument", "modulator"],
        channel: str,
        plugin: str,
        slot_index: Annotated[int, Field(ge=0, le=15)] | None = None,
        suppress_editor_window: bool = True,
        with_parameters: Annotated[int, Field(ge=1, le=256, strict=True)] | Literal["all"] | Annotated[bool, Field(strict=True)] | None = None,
        keep_previous: bool = False,
        parameter_columns: list[str] | None = None,
    ) -> dict[str, Any]:
        """Add parameter_columns=['title','display','units','normalized'] for a short parameter page. IDs stay available. Omit with_parameters for the default page when columns are supplied. Load a VST3 effect (insert slot 0..15; omit for the first empty one) or instrument by class_id or unique name, from plugins_search. An occupied slot is replaced. For silent instrument replacement, keep_previous=true snapshots the VST3 sound and readable instrument automation. restore_previous is a separate edit. Check automation_captured for omissions. with_parameters: false omits parameters, 1..256 selects page size, true or "all" returns the first 256 rows including hidden ones. Strip EQ/Comp/Gate: channel_strip_edit."""
        columns = list(dict.fromkeys(c.strip() for c in (parameter_columns or ()) if c.strip()))
        if columns and with_parameters is None:
            with_parameters = True
        result = _run(
            studio.plugin_load,
            kind,
            channel,
            plugin,
            slot_index=slot_index,
            suppress_editor_window=suppress_editor_window,
            keep_previous=keep_previous,
            checkpoint=check_cancelled,
            **({"with_parameters": with_parameters} if with_parameters is not None else {}),
        )
        if not columns or not isinstance(result, dict) or result.get("result_unknown") or result.get("error"):
            return result
        page = result.get("parameters")
        rows = page.get("parameters") if isinstance(page, dict) else None
        if not isinstance(rows, list) or not rows or not all(isinstance(p, dict) for p in rows):
            return result
        wanted = list(dict.fromkeys(["id", "parameter_id", *columns]))
        sparse = []
        for row in rows:
            if (row.get("error") or row.get("known") is False or row.get("value_why")
                    or row.get("ok") is False or row.get("normalized_only") is True):
                sparse.append(row)
                continue
            sparse.append({k: row.get(k) for k in wanted})
        view = {**page, "parameters": sparse, "columns": wanted}
        missing = [k for k in columns if not any(k in row for row in rows)]
        if missing:
            view["columns_not_present"] = missing
        return {**result, "parameters": view}

    @server.tool(annotations=destr, structured_output=True)
    def plugin_remove(
        channel: str,
        slot_index: Annotated[int, Field(ge=0, le=15)] | None = None,
        kind: Literal["effect", "instrument", "modulator"] = "effect",
        allow_foreground_ui: bool = False,
        expected_plugin_id: str | None = None,
    ) -> dict[str, Any]:
        """Clear a plug-in. For kind='effect' (default), pass slot_index (0..15). For kind='instrument', omit slot_index or use 0. Pass expected_plugin_id from plugins_read_slots to remove only that instance in this slot."""
        return _run(
            studio.plugin_remove,
            channel,
            slot_index,
            kind=kind,
            allow_foreground_ui=allow_foreground_ui,
            checkpoint=check_cancelled,
            **({"expected_plugin_id": expected_plugin_id} if expected_plugin_id is not None else {}),
        )

    @server.tool(annotations=wr, structured_output=True)
    def plugin_slot_control(
        action: Literal[
            "inspect_controls",
            "set_bypass",
            "inspect_power",
            "set_power",
            "inspect_preset",
            "save_snapshot",
            "inspect_curve", "set_curve", "inspect_script", "set_script",
            "apply_preset",
            "move",
            "move_to_empty",
            "reorder",
            "restore_order",
        ],
        channel: str,
        slot_index: Annotated[int, Field(ge=0, le=15)],
        section: Literal["Inserts", "Strips", "Instrument", "Modulators"] = "Inserts",
        target_slot_index: Annotated[int, Field(ge=0, le=15)] | None = None,
        expected_instances: list[str] | None = None,
        original_instances: list[str] | None = None,
        bypassed: bool | None = None,
        power: bool | None = None,
        preset_path: str | None = None,
        curve: list[Any] | None = None,
        script: str | None = None,
    ) -> dict[str, Any]:
        """Bypass, processor power, presets: Inserts (0–15), qualified Strips (0–5; power needs a stock module) or Instrument (power or apply_preset via instrument_preset_load; off = silent). Inserts move/reorder (others between shift). To reverse a move, pass its restore_order object (slot_index, target_slot_index, expected_instances and original_instances) while the same instances are present. Modulators can save and apply a snapshot. Counts refer to MixConsole, not project Undo."""
        return _run(
            studio.plugin_slot_control,
            action,
            channel,
            slot_index,
            section=section,
            target_slot_index=target_slot_index,
            expected_instances=expected_instances,
            original_instances=original_instances,
            bypassed=bypassed,
            power=power,
            preset_path=preset_path,
            **({"curve": curve} if curve is not None else {}),
            **({"script": script} if script is not None else {}),
            checkpoint=check_cancelled,
        )

    def _parameter_report342(fn):
        # Match the MIDI read decorators: 15 registers the original callable.
        if not midi16:
            return fn
        from functools import wraps
        from inspect import Parameter, signature
        writing = fn.__name__ == "plugin_parameters_set"

        @wraps(fn)
        def report(*args, receipt="full", **kwargs):
            if writing and kwargs.get("step_values") is not None:
                steps = kwargs.pop("step_values")
                bound = sig.bind_partial(*args, **kwargs)
                out = _run(studio.plugin_parameters_set, bound.arguments["plugin_id"], bound.arguments.get("parameters"),
                           step_values=steps, checkpoint=check_cancelled)
            else:
                if writing:
                    kwargs.pop("step_values", None)
                out = fn(*args, **kwargs)
            return _batch.parameter_receipt(out, receipt, writing=writing)

        sig = signature(fn, eval_str=True)
        option = Parameter("receipt", Parameter.KEYWORD_ONLY, default="full",
                           annotation=Literal["full", "ids", "summary"])
        params = list(sig.parameters.values())
        if writing:
            params = [p.replace(default=None) if p.name == "parameters" else p for p in params]
            point = Annotated[float, Field(ge=-1, le=1, strict=True, allow_inf_nan=False)]
            sequence = Annotated[list[point | None], Field(min_length=1, max_length=32)]
            params.append(Parameter("step_values", Parameter.KEYWORD_ONLY, default=None, annotation=sequence))
        report.__signature__ = sig.replace(parameters=[*params, option])
        report.__doc__ = (fn.__doc__ or "") + (
            " receipt=full by default. summary returns per-control readback and undo. "
            "ids shares native_parameter_defaults. Failed or unconfirmed writes stay full." if writing else
            " receipt=full by default. ids keeps named rows over parameter_defaults. "
            "summary always uses parameter_table (columns, rows, optional extra_by_row) for 1 or more matched rows. "
            "Errors and unconfirmed reads stay full.")
        if writing:
            report.__doc__ += (
                " Step Modulator: step_values=[1,0,null,-0.5] sets signed Step 1..32 display values. Null skips, "
                "zero centers. Omit parameters or combine with e.g. parameters=[{parameter_id:'Number of Steps',display:4}]. "
                "Length and sync stay unchanged unless specified.")
        return report

    def _batch_report342(fn):
        if midi16:
            fn.__doc__ = (fn.__doc__ or "") + (
                " Parameter steps default to full. ids shares parameter_defaults or native_parameter_defaults. "
                "Rows override defaults. summary keeps per-control write results and undo. Reads pack rows in parameter_table "
                "(columns, rows, optional extra_by_row by zero-based string index). "
                "Kontakt inspect/controls with read_panel and ids/summary shares panel.host_controls and panel.label_table. "
                "The table preserves label indices and separates file-only IDs from live bindings. "
                "Step receipt overrides batch. Refs and fields use full results. Code sets its own output.")
        return fn

    @server.tool(annotations=ro, structured_output=True)
    @_parameter_report342
    def plugin_parameters_read(
        plugin_id: str,
        query: str = "",
        automatable_only: bool = False,
        include_hidden: bool = False,
        offset: Annotated[int, Field(ge=0)] = 0,
        limit: Annotated[int, Field(ge=1, le=200)] = 40,
    ) -> dict[str, Any]:
        """Search instrument/effect parameters. Plug-in display, units, options when available. plain may use another scale. normalized_only uses 0..1. current_only text applies to the knob only."""
        return _run(
            studio.plugin_parameters_read,
            plugin_id,
            query=query,
            automatable_only=automatable_only,
            include_hidden=include_hidden,
            offset=offset,
            limit=limit,
        )

    @server.tool(annotations=wr, structured_output=True)
    @_parameter_report342
    def plugin_parameters_set(
        plugin_id: str,
        parameters: Annotated[list[AgentPluginParamInput], Field(min_length=1)],
    ) -> dict[str, Any]:
        """Set parameters. parameter_id: id or exact title. normalized|display|delta|steps|factor|to. Compare display_target and display_after. exact|nearest|refused|unconfirmed."""
        return _run(studio.plugin_parameters_set, plugin_id, parameters, checkpoint=check_cancelled)

    @server.tool(annotations=ro, structured_output=True)
    def sidechain_read(plugin_id: str) -> dict[str, Any]:
        """Read an insert plugin's sidechain activation state and available sidechain input numbers."""
        return _run(studio.sidechain_read, plugin_id)

    @server.tool(annotations=wr, structured_output=True)
    @_send_contract
    def sidechain_connect(
        plugin_id: str,
        source_channel: str | None = None,
        send_number: Annotated[int, Field(ge=1, le=16)] | None = None,
        input_number: Annotated[int, Field(ge=1)] = 1,
        level_db: float | None = None,
        enabled: bool = True,
        disable_send: bool = False,
    ) -> dict[str, Any]:
        """Connect an insert sidechain. Omit send_number for same input or first empty send, 1..16 as the host has replaces explicitly. enabled=false turns the receiver off, disable_send=true also switches off the matching send. Routing is retained."""
        return _run(
            studio.sidechain_connect,
            plugin_id,
            source_channel,
            send_number,
            input_number=input_number,
            level_db=level_db,
            enabled=enabled, disable_send=disable_send,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=ro, structured_output=True)
    def channel_strip_read(
        channel: str,
        slot_index: Annotated[int, Field(ge=0, le=5)] | None = None,
        include_parameters: bool = False,
        include_options: bool = False,
        param_query: str = "",
        max_parameters: Annotated[int, Field(ge=1, le=128)] = 32,
    ) -> dict[str, Any]:
        """Inspect a mixer channel's built-in Cubase Channel Strip slots (0..5: Gate, Comp, EQ, Tools, Sat, Limiter), optionally read/search their parameters, and optionally list loadable module options (include_options=true). Loaded modules carry a plugin_id for automation."""
        return _run(
            studio.channel_strip_read,
            channel,
            slot_index=slot_index,
            include_parameters=include_parameters,
            include_options=include_options,
            param_query=param_query,
            max_parameters=max_parameters,
        )

    @server.tool(annotations=wr, structured_output=True)
    def channel_strip_edit(
        channel: str,
        slot_index: Annotated[int, Field(ge=0, le=5)],
        action: Literal["load_empty_module", "replace_module", "set_parameters", "clear_module"],
        module: int | str | None = None,
        parameters: list[AgentStripParamInput] | None = None,
        allow_foreground_ui: bool = False,
    ) -> dict[str, Any]:
        """Channel Strip (0..5). load_empty_module fills an empty slot. replace_module switches an occupied slot directly by module label or item ID from channel_strip_read(include_options=True), without clearing first. Read the new parameters before editing. set_parameters edits in batches. clear_module removes a module, allow_foreground_ui permits a dialog-capable route."""
        return _run(
            studio.channel_strip_edit,
            channel,
            slot_index,
            action,
            module=module,
            parameters=parameters,
            allow_foreground_ui=allow_foreground_ui,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=ro, structured_output=True)
    def midi_routing_read(
        track: str | list[str],
        mode: Literal["vst_instrument", "mme"] = "vst_instrument",
        detail: Literal["full", "summary"] = "full",
    ) -> dict[str, Any]:
        """Read MIDI routing for one track or a list. detail='summary' keeps assignments, port choices and warnings. mode='mme' lists hardware."""
        if detail == "summary":
            return _run(studio.midi_routing_read, track, mode=mode, detail=detail)
        return _run(studio.midi_routing_read, track, mode=mode)

    @server.tool(annotations=wr, structured_output=True)
    def midi_routing_set(
        track: str | list[str],
        destinations: list[str] | None = None,
        mode: Literal["vst_instrument", "mme"] = "vst_instrument",
        input_port: str | None = None,
        output_channel: Annotated[int, Field(ge=1, le=16)] | Literal["any", "Any"] | None = None,
    ) -> dict[str, Any]:
        """Route one MIDI track or a list alike, stopping at first failure. Use instrument track IDs, names or port refs. In cubase_batch, skip the port lookup with destinations=["${made.tracks.0.id}"] after tracks_create or ["${loaded.track.track_id}"] after plugin_load. For a specific port use midi_routing_read. [] clears destinations, input_port='none' disconnects, output_channel='any' follows notes."""
        return _run(studio.midi_routing_set, track, destinations, mode=mode, input_port=input_port,
                    output_channel=output_channel, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def synth_patch(jobs: dict[str, Any] | list[dict[str, Any]]) -> dict[str, Any]:
        """Inspect and design synth patches. Start with jobs={"action":"guide","plugin":"Nexus"} or Serum 2, Vital, Phase Plant, Spire. One job or list. From Init use plugin='Serum 2', source='init' (optional without a track) with inspect, edit or audition. action=init saves the startup preset. Reuse output as source. Or use track (name/ID/list/@selected), source (preset path) or rack_from (Nexus). inspect, capabilities, params, plan, edit (new file), apply (to track), restore, snapshot, compare, export, search, preview, map, bank, arp, wire. search takes query and optional roots. preview takes source WAV, output WAV and frame_samples, or preview_mode='sample' for ordinary audio. map takes zones=[{path,root,lokey,hikey}] and a new .sfz output. edits=[{"op":"set","target":"ENV 1","params":{"Release":"85ms"}}]. Use detail=brief, fields, trace or display_query. Nexus edits address osc, layer, route, arp, fx, macro and bind on a private copy. inspect fields=['routes','matrix','fx']. Use variant only to switch sounds. editor opens an isolated copy. Pass editor_session to editor_result to capture a take. Nothing is applied to a track. audition compares variants or against, optional sound_report. With a Part it uses notes at a constant BPM, without controllers, pitch bend, pressure, host FX or automation. Use a track mixdown to hear the chain. Use a fresh output path. reload_check optional."""
        return _run(studio.synth_patch, jobs, checkpoint=check_cancelled)

    @server.tool(annotations=wr, structured_output=True)
    def instrument_preset_load(
        track: str | None = None,
        preset_path: str | None = None,
        sound_id: str | None = None,
        action: Literal["load", "save_snapshot", "restore_snapshot", "finish_load", "close_browser"] = "load",
        name: str | None = None,
        position: str = "1:1",
        foreground: Literal["auto", "allow", "refuse"] = "auto",
        keep_browser_open: bool = False,
    ) -> dict[str, Any]:
        """Load a sound_id from media_search or track+preset_path (.vstpreset, .vital, .SerumPreset/.fxp, or Kontakt .nki/.nksn/.nkm) onto track (or a new track if omitted). track+name resolves exact Kontakt sounds (returning ambiguous candidates on duplicates) or searches the plug-in's preset browser. In cubase_batch, keep_browser_open=true reuses a parked browser. close_browser releases browsers opened by this client. save_snapshot saves the track's full instrument state (.vstpreset). restore_snapshot takes track+preset_path from plugin_load.keep_previous and targets the same replacement instance. The .vstpreset remains reusable with load. External files and automation are separate. After needs_user, let the user handle dialogs and call finish_load on the same track, even after reconnect."""
        if action == "restore_snapshot" and server._is_hidden("plugin_load"):
            raise ToolError("Returning a replaced instrument requires plugin_load in this server profile.")
        return _run(studio.instrument_preset_load, track, preset_path, sound_id=sound_id, action=action, name=name,
                    position=position, foreground=foreground, keep_browser_open=keep_browser_open,
                    checkpoint=check_cancelled)

    def _rack_help365(fn):
        if midi16:
            fn.__doc__ = (fn.__doc__ or "") + (
                " Cubase 16 reads panel labels from host and session NKS assignments without an editor."
                " controls with controls=[0,'Color',{'page':'Space','name':'Size'}] returns exact controls."
                " set_controls accepts e.g. [{'page':'Space','name':'Size','display':'110 %'}] or [{'parameter_id':0,'normalized':0.5}]."
                " Explicit controls default to compact replies. receipt='full' adds metadata and underlying write receipts."
                " IDs are rack-wide. Slot/page qualify an NKS label. Use returned plugin_id and parameter_id for automation."
                " Use .nkm for load_multi. read_state=true returns slot_routes and kontakt_outputs. "
                "load_multi also accepts mode='replace_multi' with a Kontakt .vstpreset to replace the entire rack, "
                "optionally setting routes in that same state write. A host control ID or CC hint does not bind a knob.")
        return fn

    @server.tool(annotations=wr, structured_output=True)
    @_rack_help365
    def kontakt_rack(
        action: Literal[
            "inspect", "controls", "load_slot", "load_snapshot", "load_multi",
            "map_control", "unmap_control", "set_routing", "set_controls",
        ] = "inspect",
        track: str | list[str] | None = None,
        tracks: list[str] | None = None,
        slot: Annotated[int, Field(ge=1)] | str | None = None,
        mode: Literal["replace_slot", "append_slot", "replace_multi", "append_multi", "single_slot"] | None = None,
        sound_id: str | None = None,
        preset_path: str | None = None,
        name: str | None = None,
        library: str | None = None,
        midi_channel: Annotated[int, Field(ge=1, le=16)] | Literal["omni", "Omni"] | None = None,
        output: str | None = None,
        key_range: dict[str, int] | None = None,
        routes: list[dict] | None = None,
        controls: Annotated[list[int | str | dict[str, Any]], Field(min_length=1, description="Kontakt 16. Host IDs, exact names or {page,name,slot}. For set_controls add normalized, display, delta, steps, factor or to.")] | None = None,
        control_name: str | None = None,
        receipt: Literal["summary","full"] = "summary",
        host_automation_id: Annotated[int, Field(ge=0)] | None = None,
        midi_cc: Annotated[int, Field(ge=0, le=127)] | None = None,
        query: str | None = None,
        control_kind: Literal["all", "host", "midi_cc", "keyswitch"] = "all",
        param_limit: Annotated[int, Field(ge=1)] = 64,
        param_offset: Annotated[int, Field(ge=0)] = 0,
        include_unbound: bool = False,
        read_state: bool = False,
        read_panel: bool = False,
        replace_existing: bool = False,
        record_observed: bool = False,
        auto_load_parent: bool = False,
        configure_track_channel: bool = False,
    ) -> dict[str, Any]:
        """Kontakt 8, one/many tracks or @selected. inspect/controls: read_state for live slots, read_panel for panel labels and availability. A slot title filters matching instruments, including duplicate names. Host Automation stays rack-wide. For free IDs use include_unbound=true. load_slot or load_snapshot: slot=1-based ID or exact header name. append_slot adds. set_routing: slot + midi_channel/output or routes=[{slot,midi_channel,output}] in one rack edit. Multi and mapping use the same tracks."""
        return _run(
            studio.kontakt_rack,
            action,
            _check_reply=lambda value: kontakt_result(
                value, write=action not in ("inspect", "controls"),
                need_routing=action == "load_slot" and (
                    midi_channel is not None or output is not None or configure_track_channel),
                verify_routes=routes is not None or midi_channel is not None or output is not None),
            track=track,
            tracks=tracks,
            slot=slot,
            mode=mode,
            sound_id=sound_id,
            preset_path=preset_path,
            name=name,
            library=library,
            midi_channel=midi_channel,
            output=output,
            key_range=key_range,
            routes=routes,
            **({"controls":controls} if controls is not None else {}),
            control_name=control_name,
            **({"receipt":receipt} if controls is not None else {}),
            host_automation_id=host_automation_id,
            midi_cc=midi_cc,
            query=query,
            control_kind=control_kind,
            param_limit=param_limit,
            param_offset=param_offset,
            include_unbound=include_unbound,
            read_state=read_state,
            read_panel=read_panel,
            replace_existing=replace_existing,
            record_observed=record_observed,
            auto_load_parent=auto_load_parent,
            configure_track_channel=configure_track_channel,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=ro, structured_output=True)
    @_send_contract
    def automation_read(
        target: Literal["channel_volume", "plugin_parameter", "channel_keys", "channel_lane"] = "channel_lane",
        channel: str | None = None,
        parameter_key: ChannelAutoKey | None = None,
        plugin_id: str | None = None,
        parameter_id: int | str | None = None,
        send_number: Annotated[int, Field(ge=1, le=16, strict=True)] | None = None,
        start: AutomationPositionSpec | None = None,
        end: AutomationPositionSpec | None = None,
        offset: Annotated[int, Field(ge=0)] = 0,
        limit: Annotated[int, Field(ge=1)] | None = None,
        detail: bool = False,
    ) -> dict[str, Any]:
        """For a VCA fader use its mixer channel ID and parameter_key='volume'. Ordinary MIDI track automation has a separate owner, not exposed here. For sends use channel + send_number (1..16 as the host has). Reuse point_id, project_seconds and frame/revision. Use plugin_id=channel/plugin and parameter_id=exact title or ID. Omit parameter_id for inventory. Inclusive start/end, offset/limit with neighbors and whole-lane revision. detail=true for raw fields."""
        from .core.automation_receipt import automation_receipt
        result = _run(
            studio.automation_read,
            _facade._automation_target(target, plugin_id, parameter_key, send_number),
            channel=channel,
            parameter_key=parameter_key,
            plugin_id=plugin_id, start=start, end=end, offset=offset, limit=limit,
            parameter_id=parameter_id,
            send_number=send_number,
            **({"detail":True} if midi16 and detail and plugin_id and parameter_id is not None else {}),
        )
        return automation_receipt(result, detail=detail)

    @server.tool(annotations=wr, structured_output=True)
    @_send_contract
    def automation_edit(
        target: Literal["channel_volume", "plugin_parameter", "channel_lane"] = "channel_lane",
        *,
        action: Literal["ensure_lane", "add_points", "edit_point", "edit_points", "delete_points", "set_curve", "offset_points"],
        channel: str | None = None,
        parameter_key: ChannelAutoKey | None = None,
        plugin_id: str | None = None,
        parameter_id: int | str | None = None,
        points: list[AgentAutomationPointInput] | None = None,
        edits: list[AutomationValueEdit] | None = None,
        point_id: str | None = None,
        point_ids: list[str] | None = None,
        position: AutomationPositionSpec | None = None,
        project_seconds: AutomationSeconds | None = None,
        project_tick: Tick | None = None,
        normalized: Annotated[float, Field(ge=0.0, le=1.0)] | None = None,
        db: float | Literal["negative_infinity"] | None = None,
        linear_gain: Annotated[float, Field(ge=0.0)] | None = None,
        curve_shape: ChannelAutoCurveShape | None = None,
        bezier_xyw: tuple[float, float, float] | None = None,
        expected_revision: str | None = None,
        replace: bool = False,
        boundary: Literal["preserve", "points_only", "hard_edges"] = "preserve",
        shift_seconds: float | None = None,
        shift_ticks: float | None = None,
        thin: float | None = None,
        delta: float | None = None,
        scale: float | None = None,
        end: AutomationPositionSpec | None = None,
        repeat: AutomationRepeat | None = None,
        follow: Follow | None = None,
        send_number: Annotated[int, Field(ge=1, le=16, strict=True)] | None = None,
        receipt: Literal["changes", "full", "ids", "summary"] = "changes",
        step_mode: Literal["persistent", "native"] = "persistent",
        detail: bool = False,
    ) -> dict[str, Any]:
        """For VCA volume choose the VCA channel itself. MIDI Part CC7/CC10 are separate events, never channel dB or pan automation. Sends: channel + send_number (1..16 as the host has). Plugin automation accepts channel/plugin + exact title or ID. receipt=changes returns affected rows, full keeps the lane, ids/summary reduce output. edit_points accepts per-ID values, position/project_tick/project_seconds and curve_shape with bezier_xyw. offset_points can combine shift_seconds or shift_ticks with scale/delta on the same points. Select by original range, point_id or point_ids. An explicit empty list edits no points. Mute supports shift only. add_points replace=true or delete_points with position..end replace/clear an inclusive range. boundary=preserve keeps linear edges, points_only changes IDs without protecting across-edge interpolation. Shapes may add Undo steps. Pan (.5 center)/plugins normalized, mute 0/1, volume/sends dB or gain. offset_points scales then adds delta (dB for volume/sends). Continuous step/hold adds a support point up to 10 ticks before the next existing or new point. step_mode=native keeps the original shape command which can reopen as linear. detail=true for raw fields."""
        from .core.automation_receipt import automation_receipt
        if project_seconds is not None or project_tick is not None:
            position = AgentAutomationPointInput(position=position, project_seconds=project_seconds,
                                                 project_tick=project_tick).position
        result = _run(
            studio.automation_edit,
            _facade._automation_target(target, plugin_id, parameter_key, send_number),
            action,
            channel=channel,
            parameter_key=parameter_key,
            send_number=send_number,
            plugin_id=plugin_id,
            parameter_id=parameter_id,
            points=points,
            edits=edits,
            point_id=point_id,
            point_ids=point_ids,
            position=position,
            normalized=normalized,
            db=db,
            linear_gain=linear_gain,
            curve_shape=curve_shape, step_mode=step_mode,
            bezier_xyw=bezier_xyw,
            expected_revision=expected_revision,
            replace=replace, boundary=boundary, shift_seconds=shift_seconds, shift_ticks=shift_ticks, thin=thin,
            delta=delta,
            scale=scale,
            end=end,
            repeat=repeat,
            follow=follow,
            checkpoint=check_cancelled,
        )
        from .core.automation_views import write_view
        try:
            projected = write_view(result, action, "full" if detail and receipt == "changes" else receipt,
                                   point_id_arg=point_id, point_ids=point_ids)
            return automation_receipt(projected, detail=detail)
        except (MemoryError, TypeError, LookupError, ValueError, ArithmeticError, AttributeError) as exc:
            # Never turn an optional point summary fault into another write.
            if not isinstance(result, dict):
                return result
            fallback = dict(result, projection_error=type(exc).__name__)
            # Never give a caller expecting affected rows the entire lane
            # under the same key. Preserve verified insertion and outcome data.
            if "points" in fallback and receipt != "full" and not (detail and receipt == "changes"):
                for key in ("points", "points_ids", "points_scope"):
                    fallback.pop(key, None)
                fallback["points_unavailable"] = True
            return fallback

    def _write_call(name: str, args: dict[str, Any]) -> bool:
        # Resolve actual actions after validation and references, including mixed read/write tools.
        tool = server._tool_manager.get_tool(name)
        if tool and getattr(tool.annotations, "read_only_hint", None):
            return False
        if _coop._read_only458(name, args):
            return False
        if name == "kontakt_rack":
            # The 16 panel route reads published controls without an editor.
            if midi16 and not server._args_for_15():
                return args.get("action", "inspect") not in ("inspect", "controls")
            return (args.get("action", "inspect") not in ("inspect", "controls")
                    or str(args.get("read_panel", False)).casefold() in ("true", "1", "y", "yes", "on", "t"))
        if name == "track_preset":
            return args.get("action", "search") in ("load", "save", "restore_outputs")
        if name == "expression_map":
            return args.get("action", "read") not in ("read", "read_track", "read_project", "preview", "setup_state")
        if name == "routing_read":
            return args.get("route") != "midi_track" and args.get("prepare_choices", True) is not False
        if name == "synth_patch" and _coop._offline_synth(args):
            jobs = args["jobs"]
            return any(job.get("action") not in ("guide", "capabilities")
                       for job in (jobs if isinstance(jobs, list) else [jobs]))
        reads = {"transport_control": ("status",), "audio_listen": ("status", "get", "ab"),
                 "audio_export_render": ("mixdown_status", "mixdown_poll"), "chords_edit": ("read", "read_followers", None), "markers_edit": ("read",),
                 "smf_file_exchange": ("inspect",), "track_organize": ("read_palette", "read_color", "read_channel_configuration", "read_versions"),
                 "plugin_slot_control": ("inspect_controls", "inspect_power", "inspect_preset", "inspect_curve", "inspect_script"),
                 "project_copy_paste": ("clipboard", "clear_clipboard", "copy")}
        action = args.get("action", "status" if name == "audio_listen" else None)
        return action not in reads.get(name, ())

    def _nested_dispatch(ctx: Context):
        """(call, progress) for cubase_batch steps and scripts: each nested call goes through server.call_tool - same
        aliases, profile gates, argument checks and validation as a direct call - without re-taking the call gate the
        outer call holds."""
        nested = ctx._nested_invocation() if getattr(ctx, "_request_context", None) is not None else None

        async def call(name: str, args: dict[str, Any]) -> Any:
            turn = _coop.current()
            if turn is not None:
                write = _write_call(name, args)
                # Only the 16 state loader can retire a busy editor without
                # closing it. Keep the existing 15 path when it holds a lease.
                browser_open = (name in ("instrument_preset_load", "synth_patch", "kontakt_rack")
                                and bool(getattr(studio, "_browser_contexts", None)) and server._args_for_15())
                direct_track_preset = False
                native_copy_paste = False
                native_duplicate_tracks = False
                if midi16 and not server._args_for_15():
                    bound = getattr(server._args_pin, "bound", None)
                    avail = bound.availability if bound is not None and isinstance(bound.availability, dict) else {}
                    enabled = avail.get("enabled_operations")
                    pfeat = avail.get("project_features") if isinstance(avail.get("project_features"), dict) else {}
                    if isinstance(enabled, list):
                        if name == "track_preset" and args.get("action") == "load":
                            from .core.host16_track_preset import LOAD_DIRECT
                            direct_track_preset = LOAD_DIRECT in enabled
                        if name in ("part_edit", "project_copy_paste"):
                            from .core.host16_copy_paste import OP_COPY_PASTE
                            native_copy_paste = (pfeat.get("native_copy_paste_v1") is True) or (OP_COPY_PASTE in enabled)
                        if name == "track_organize" and args.get("action") == "duplicate_tracks":
                            native_duplicate_tracks = pfeat.get("native_duplicate_tracks_v1") is True
                    if name in ("midi_edit_notes","midi_transform_notes"):
                        from .facade16 import _note_args
                        args=_note_args(name,args)
                if hold := await turn.before(name, args, write, browser_open=browser_open,
                                             direct_track_preset=direct_track_preset,
                                             native_copy_paste=native_copy_paste,
                                             native_duplicate_tracks=native_duplicate_tracks):
                    return hold
            reply = await invoke(name, args)
            if turn is not None:
                turn.finish(name, args, reply)
            return reply

        async def invoke(name: str, args: dict[str, Any]) -> Any:
            # Deploy 30: no per-write modal probe here any more; build 30 refuses every write while a host or
            # plug-in modal is up (host_or_plugin_modal_dialog_up_write_refused -> ModalDialogUp, translated in _run).
            token = _IN_BATCH.set(True)
            holder: list = []
            wtoken = _NESTED_WRITES.set(holder)
            try:
                res = await server.call_tool(name, args, nested)
            except BaseException as exc:
                _batch_scope.note_failure()
                if isinstance(exc, ToolError):
                    unsent = _unpublished222(exc, holder, _txn.current())
                    if unsent is not None:
                        return unsent
                raise
            finally:
                _IN_BATCH.reset(token)
                _NESTED_WRITES.reset(wtoken)
            if getattr(res, "is_error", False):
                _batch_scope.note_failure()  # resolve the project and context reads again before the next call
                if isinstance(getattr(res, "structured_content", None), dict) and (
                        res.structured_content.get("reason") == "modal_dialog_open" or _receipt(res.structured_content).hold
                        or (res.structured_content.get("outcome") == "not_submitted"
                            and res.structured_content.get("automatic_retry_allowed") is False)):
                    return res.structured_content
                text = " ".join(getattr(b, "text", "") for b in (res.content or [])) or "tool error"
                if holder and not any(map(_published, holder)):
                    text += " " + NOTHING_WRITTEN_MARK
                failed_census = await _census_text()
                if failed_census:
                    text += " " + failed_census
                raise ToolError(text)
            if name in _batch_scope.PROJECT_TOOLS:
                _batch_scope.note_failure()  # not a failure: the active project may have changed
            if res.structured_content is not None:
                if server.batch_step_after is not None:
                    server.batch_step_after(name, args, res.structured_content)
                return res.structured_content
            text = " ".join(getattr(b, "text", "") for b in (res.content or []))
            try:
                return json.loads(text)
            except ValueError:
                return {"text": text}

        async def progress(done: int, total: int | None, message: str) -> None:
            if nested is None:
                return
            try:
                await ctx.report_progress(done, total, message)
            except Exception:  # noqa: BLE001 - progress is best effort (clients without a progress token)
                pass

        return call, progress

    def _planned_dispatch(call):
        """d40 public-path speed: (plannable, plan) for scripts and step lists. Consecutive audio_event_edit /
        markers_edit(create) calls go to Cubase as one set (studio.plan_edits: one context read, one state read, the
        writes as few transactions as the bridge allows, one read-back). A set the planner cannot take (nothing
        written) runs call by call exactly as before. Off with CUBASE_MCP_PLAN=0."""
        if os.environ.get("CUBASE_MCP_PLAN", "1") == "0":
            return None, None
        from .adapters.audio_plan import plannable as _plannable

        def plannable(name: str, args: dict[str, Any]) -> bool:
            if name=="markers_edit" and args.get("marker_type")=="arranger":
                return False
            if midi16 and name=="audio_event_edit" and any(
                    args.get(k) is not None for k in ("total_cents","transpose","fine_tune","duration_seconds","stretch_factor","source_path","scope")):
                return False
            return not server._is_hidden(name) and _plannable(name, args)

        # The planner only accepts these tools. Avoid validating unrelated
        # calls again just to find that no host plan applies.
        plannable.tool_names = frozenset(("audio_event_edit", "markers_edit"))

        async def one_by_one(calls):
            out, stopped = [], False
            for name, args in calls:
                if stopped:
                    out.append((None, "not run: an earlier call of this set failed", False))
                    continue
                try:
                    res = await call(name, args)
                    failed = _batch.failure_of(res)
                except ToolError as exc:
                    res, failed = None, str(exc) or "ToolError"
                except MemoryError:
                    _coop.unresolved()
                    failed = "MemoryError during this edit. Read back the target. Do not replay."
                    res = {"status": "incomplete", "error": failed, "result_unknown": True, "plan_result_unknown": True}
                out.append((res, failed, not _coop.paused(res)))
                stopped = bool(failed)
            return out

        async def plan(calls):
            if len(calls) < 2:
                return await one_by_one(calls)
            turn = _coop.current()
            if turn is not None:
                if hold := await turn.before(*calls[0], True):
                    return [({**hold, "collaboration": {**hold["collaboration"], "tool": name}},
                             hold["error"], False) for name, _ in calls]
            token = _IN_BATCH.set(True)
            holder: list = []
            wtoken = _NESTED_WRITES.set(holder)
            try:
                # The native audio/marker planner bypasses call_tool. A plan
                # is one operation and waits once, never once per member.
                with server._read_turn315(*calls[0]):
                    got = await anyio.to_thread.run_sync(
                        lambda: _run(studio.plan_edits, list(calls), label="MCP cubase_batch", checkpoint=check_cancelled))
            except _ModalBusy as exc:
                _batch_scope.note_failure()
                detail = exc.detail
                if detail["earlier_writes"]:
                    # This is a refusal of one request *inside* the grouped plan.
                    # No item-level outcomes survived. Never relabel its tail as unsent.
                    error = ("Cubase busy (modal_dialog_open). Some writes in this plan may have completed. "
                             "Leave the dialog to the user. Check all affected items before resuming.")
                    group = {"status": "incomplete", "busy": True, "reason": detail["reason"],
                             "plan_result_unknown": True, "result_unknown": True, "group_size": len(calls),
                             "blocked_request_id": detail["request_id"], "error": error}
                    return [({**group, "earlier_writes": detail["earlier_writes"], "dialogs": detail["dialogs"]},
                             error, True)] + [(dict(group), error, True) for _ in calls[1:]]
                skipped = {"status": "not_run", "deferred_by_user_activity": True, "busy": True,
                           "reason": "modal_dialog_open", "error": "Not submitted. Cubase is busy with a dialog."}
                return [(detail, str(exc), not _coop.paused(detail))] + [
                    (dict(skipped), skipped["error"], False) for _ in calls[1:]]
            except _VerifiedRefusal as exc:
                _batch_scope.note_failure()
                return [(exc.detail, str(exc), True)] + [
                    (None, "not run: the plan was refused before submission", False) for _ in calls[1:]]
            except _UnsettledWrite as exc:
                _batch_scope.note_failure()
                group = {**exc.detail, "plan_result_unknown": True, "result_unknown": True, "group_size": len(calls)}
                if turn is not None:
                    turn.finish(*calls[0], group)
                return [(dict(group), str(exc), True) for _ in calls]
            except ToolError as exc:
                _batch_scope.note_failure()
                cause = exc.__cause__
                memory = isinstance(cause, MemoryError) or isinstance(getattr(cause, "__cause__", None), MemoryError)
                unknown = (turn is not None and turn.unknown) or getattr(cause, "outcome", None) == "unknown"
                if (memory and not unknown and isinstance(cause, BridgeError) and cause.outcome == "not_submitted"
                        and cause.request_id is None and holder and not any(map(_published, holder))):
                    error = f"Plan not submitted. {cause}"
                    return [({"status": "not_submitted", "error": error}, error, False) for _ in calls]
                if unknown or memory:
                    # A transaction can have reached Cubase without filling any
                    # per-tool write list. No item in this set can be replayed.
                    request = getattr(cause, "request_id", None) or getattr(turn, "unknown_request", None)
                    _coop.unresolved(request)
                    error = "Plan outcome unconfirmed. Do not replay." + (
                        " Insufficient memory." if memory else f" {exc}")
                    group = {"status": "incomplete", "plan_result_unknown": True, "result_unknown": True,
                             "group_size": len(calls), "error": error}
                    if request is not None:
                        group["request_id"] = str(request)
                    return [(dict(group), error, True) for _ in calls]
                if holder and not any(map(_published, holder)):
                    return await one_by_one(calls)  # nothing was written: the calls run one by one
                return [(None, f"{exc}", True)] + [(None, "not run: an earlier call of this set failed", False)
                                                    for _ in calls[1:]]
            finally:
                _IN_BATCH.reset(token)
                _NESTED_WRITES.reset(wtoken)
            if not isinstance(got, dict):
                got = {}
            if (got.get("fallback") is not None and not got.get("results")
                    and not _receipt(got).no_retry and not any(map(_published, holder))):
                return await one_by_one(calls)
            plan_info = got.get("plan") or {}
            rows = got.get("results") or []
            if not isinstance(rows, list):
                rows = []
            plan_error = _batch.failure_of(got)
            # Preserve individual receipts if a grouped writer also reports an unresolved envelope.
            # If all available rows succeeded, put the unassigned group failure on the last response.
            target = next((i for i, row in enumerate(rows[:len(calls)]) if _batch.failure_of(row)),
                          len(calls) - 1) if plan_error else None
            out = []
            for index, (name, args) in enumerate(calls):
                res = rows[index] if index < len(rows) else None
                if not isinstance(res, dict) or not isinstance(res.get("status"), str):
                    res = {**({"raw_receipt": res} if isinstance(res, dict) else {}),
                           **_receipt(res).flags(), **_receipt(got).flags(), "status": "incomplete", "result_unknown": True,
                           "plan_result_unknown": True, "error": "Missing plan receipt. Do not replay this group."}
                if index == target:
                    envelope = {k: v for k, v in got.items() if k not in ("plan", "results")}
                    res = {**res, **_receipt(got).flags(), "plan_failure": envelope}
                    if not _batch.failure_of(rows[index] if index < len(rows) else None):
                        res.update(item_status=res.get("status"),
                                   status="partial" if got.get("status") == "partial" else "incomplete",
                                   error=plan_error)
                    if res.get("status") in ("not_run", "not_submitted") and _receipt(got).hold:
                        res.update(item_status=res["status"], status="incomplete", error=plan_error)
                status = res.get("status")
                ran = status not in ("not_run", "not_submitted")
                if turn is not None and ran:
                    turn.finish(name, args, res)
                failed = _batch.failure_of(res)
                if failed is None and status not in ("applied", "no_change"):
                    failed = res.get("error") or f"status {status}"
                if ran and failed is None and server.batch_step_after is not None:
                    server.batch_step_after(name, args, res)
                out.append(({**res, "planned_set": {k: plan_info.get(k) for k in ("exchanges", "undo_entries")}}, failed, ran))
            if any(f for _, f, _ in out):
                _batch_scope.note_failure()
            return out

        return plannable, plan

    async def _census() -> dict[str, Any]:
        """One state check (pending receipts / blocking window / active project); {} when all is well."""
        scope = _batch_scope.current()
        if scope and scope.failure_census and scope.failure_census[0] == scope.exchanges:
            return scope.failure_census[1]
        try:
            result = await anyio.to_thread.run_sync(lambda: _run(studio.batch_census))
        except Exception as exc:  # noqa: BLE001 - the check itself failed: say so, do not hide the batch result
            return {"note": f"The end-of-batch state check could not run: {exc}"}
        if scope:
            # Empty means the check found nothing to report. Reuse it too.
            # Any later exchange, including a fold, requires a new observation.
            scope.failure_census = (scope.exchanges, result)
        return result

    async def _census_text() -> str:
        if (turn := _coop.current()) and turn.busy:
            return ""
        scope = _batch_scope.current()
        if scope is None or not scope.exchanges:
            return ""  # nothing reached Cubase in this batch
        found = await _census()
        return ("Cubase state after the failure: " + json.dumps(found, ensure_ascii=False)) if found else ""

    async def _scoped_batch(run, label="MCP batch") -> dict[str, Any]:
        """Deploy 29 Part D: one project census for the whole batch (at the first call). Deploy 33: the state check at
        the end runs only after a failure (the DLL itself refuses writes while a receipt is pending or a modal is up)."""
        started_ns = time.time_ns()
        clock = time.monotonic_ns()
        before = _pressure.snapshot()
        with (_batch_scope.batch() as scope, _txn.deferral(label=label) as tscope,
              _batch_scope.timing_capture(_TIMING_ON_REQUEST) as timing, _coop.handoffs() as turn):
            try:
                out = await run()
            finally:
                if turn.refresh:
                    turn.invalidate()
                if turn.busy:
                    _txn.handoff()
                browser_deferred312 = bool(getattr(studio, "_browser_contexts", None) and turn.browser_busy312())
                if getattr(studio, "_browser_contexts", None) and not browser_deferred312:
                    with anyio.CancelScope(shield=True):
                        await anyio.to_thread.run_sync(studio._close_cached_browsers)
            fold = None
            if not turn.busy and len(tscope.entries) >= 2:
                fold = await anyio.to_thread.run_sync(lambda: _run(studio.fold_scope_history, tscope))
            if isinstance(out, dict):
                out = _txn.history_report(out, fold, tscope, batch=True)
                out = _undo_hint("cubase_batch", out, tscope, bool(scope.writes))
            if isinstance(out, dict) and scope.writes and await anyio.to_thread.run_sync(_recording_now, started_ns):
                out = {**out, "recording_in_progress": True}
            if (isinstance(out, dict) and not out.get("nothing_ran") and out.get("status") not in ("valid", "completed")
                    and scope.exchanges and not turn.busy):
                found = await _census()
                if found:
                    out = {**out, "cubase_needs_attention": found}
            if timing is not None:
                out["timing"] = {**timing.summary(), "wall_ms": round((time.monotonic_ns() - clock) / 1e6, 1)}
            if turn.modal_open:
                out.update(busy=True, reason="modal_dialog_open")
                if turn.unknown:
                    out.update(result_unknown=True, note="Some writes may have taken effect. Leave the dialog to "
                               "the user. Read back the affected targets before resuming. Do not replay the batch.")
            if turn.unknown or turn.receipt_pending or turn.review_write:
                out.update(automatic_retry_allowed=False, retryable=False)
                if turn.unknown:
                    out["result_unknown"] = True
                if turn.receipt_pending:
                    out["receipt_pending"] = True
                if out.get("status") in ("completed", "completed_with_handled_failures"):
                    out["status"] = "incomplete"
                if not turn.modal_open and "Do not replay" not in str(out.get("note") or ""):
                    out["note"] = _receipt(out).advice()
            if (summary := turn.summary()) or browser_deferred312:
                if browser_deferred312:
                    summary["browser_cleanup_deferred"] = True
                out["collaboration"] = summary
                if turn.takeover and turn.deferred:
                    out.update(automatic_retry_allowed=False,retryable=False)
                if turn.unknown and turn.unknown_request:
                    out["unresolved_request_id"]=turn.unknown_request
            if (tscope.fold_owners and scope.writes and isinstance(out, dict) and out.get("history_fold")
                    and hasattr(tscope, "_step_aliases222")):
                from .core.undo_guidance import _batch_fold222
                # Finalize after all collaboration, recording and unknown flags.
                # Advice must never turn a completed native operation into a failed call.
                try:
                    out = _batch_fold222(out, tscope, getattr(studio.mailbox, "history_index", None), turn)
                except (ValueError, KeyError, TypeError, AttributeError, MemoryError):
                    pass
            if vars(scope).get("_layer_events"):        # Cubase 16: the batch undo does not list layer filters. Last: it adds to the undo hint above
                from .core.host16_stack_filters import batch_undo
                out = batch_undo(out, scope, lambda name: not getattr(getattr(server._tool_manager.get_tool(name), "annotations", None), "read_only_hint", None))
            if scope.writes:        # last of all: it adds to what the finished receipt says, and is no part of the edit
                from .core.undo_guidance import batch_steps
                try:
                    out = batch_steps(out, tscope)
                except (ValueError, KeyError, TypeError, AttributeError):
                    pass
            return _pressure.annotate(out, before)

    def _straight_tools239(tree, names):
        import ast
        # Only unconditional calls in straight-line expressions. Never resolve
        # variables, call user functions, or walk skipped arms and deferred bodies.
        def eager(node):
            if isinstance(node, (ast.Lambda, ast.GeneratorExp, ast.ListComp, ast.SetComp, ast.DictComp)):
                return
            if isinstance(node, ast.BoolOp):
                yield from eager(node.values[0])
            elif isinstance(node, ast.IfExp):
                yield from eager(node.test)
            elif isinstance(node, ast.Compare):
                yield from eager(node.left)
                yield from eager(node.comparators[0])
            else:
                if isinstance(node, ast.Call) and isinstance(node.func, ast.Name):
                    yield node
                for child in ast.iter_child_nodes(node):
                    yield from eager(child)

        unknown = object()
        def literal(node):
            try:
                return ast.literal_eval(node)
            except (ValueError, TypeError, SyntaxError, MemoryError, RecursionError):
                return unknown

        calls, shadowed = [], set()
        for stmt in tree.body:
            if isinstance(stmt, ast.Pass):
                continue
            if not isinstance(stmt, (ast.Expr, ast.Assign, ast.AugAssign, ast.Return)):
                break
            if stmt.value is None:
                break
            # A walrus can change a binding inside the expression. Leave that
            # name to the runtime. Later assignment statements cannot change
            # the meaning of an earlier call.
            shadowed.update(n.target.id for n in ast.walk(stmt.value) if isinstance(n, ast.NamedExpr))
            for call in eager(stmt.value):
                name = call.func.id
                if name not in names or name in shadowed:
                    continue
                if name in ("note_expression_edit", "mixer_edit"):
                    # Both tools are edits for every action, even with **params.
                    calls.append((name, {}))
                    continue
                args, dynamic = {}, False
                for arg in (*call.args, *(kw.value for kw in call.keywords if not kw.arg)):
                    raw = literal(arg)
                    if isinstance(raw, dict):
                        args.update(raw)
                    else:
                        dynamic = True
                for kw in call.keywords:
                    if kw.arg:
                        args[kw.arg] = literal(kw.value)
                if args.get("action") is unknown:
                    continue
                if name in ("synth_patch", "routing_read", "kontakt_rack"):
                    if dynamic or any(args.get(k) is unknown for k in ("jobs", "route", "prepare_choices", "read_panel")):
                        continue
                if dynamic:
                    tool = server._tool_manager.get_tool(name)
                    if not tool or "action" in tool.parameters.get("properties", {}):
                        continue
                calls.append((name, args))
            if isinstance(stmt, ast.Return):
                break
            shadowed.update(n.id for n in ast.walk(stmt) if isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store))
        return calls

    async def _expression_batch239(calls, invalid, validate_only):
        name = "note_expression_edit"
        pin = server._args_pin
        if (pin is None or not any(tool == name for tool,_ in calls)
                or not server._missing_expression_writer16()):
            return
        # --host and a live observation win. The initial discovery catalogue
        # can be stale in either direction. Never bind on a dry run or a lone call.
        if (not validate_only and getattr(pin,"bound",None) is None and not getattr(pin,"expected",None)
                and any(tool != name and _write_call(tool,args) for tool,args in calls)):
            from .core.host import _pin_host, read_bridge_status

            def observe():
                with _TOOL_LOCK, studio.mailbox.session() as session, _batch_scope.fresh_reads():
                    if getattr(pin,"bound",None) is None:
                        _pin_host(session,read_bridge_status(session),None)
                        if getattr(pin,"bound",None) is None:
                            raise BridgeError("The bridge did not return a host identity.", outcome="not_submitted")
            try:
                await anyio.to_thread.run_sync(observe)
            except (BridgeError, ModalDialogUp) as exc:
                if isinstance(exc,ModalDialogUp) and (turn := _coop.current()):
                    turn.modal_handoff()
                raise invalid([f"Cannot identify the host before a mixed Note Expression edit. {exc}"]) from None
        server._sync_contract()
        try:
            server._step_supported(name)
        except ValueError as exc:
            raise invalid([f"{name}: {exc}"]) from None

    async def _script_mode(code: str, call, progress, validate_only: bool) -> dict[str, Any]:
        """cubase_batch(code=...): the script's tool calls use the same validation, harness guard and dispatch as
        batch steps; the interpreter (core/script.py) never exec()s the code."""
        visible = {t.name for t in server._tool_manager.list_tools() if not server._is_hidden(t.name)}

        def is_write(name: str) -> bool:
            tool = server._tool_manager.get_tool(name)
            return not (tool is not None and getattr(tool.annotations, "read_only_hint", None))

        async def script_progress(done: int, message: str) -> None:
            await progress(done, None, message)

        aliases = set(_AUDIO_EVENT_ALIASES) if "audio_event_edit" in visible else set()
        planned = _planned_dispatch(call)
        host = _script.Host(
            names=(visible | aliases) - _script.NOT_SCRIPTABLE, validate=server.batch_validate, call=call,
            is_write=is_write, is_write_call=_write_call, guard=server.batch_step_guard, progress=script_progress,
            plannable=planned[0], plan=planned[1],
        )
        async def ready(tree):
            # A runtime dictionary still names the actual tool. Respect local functions,
            # conditions, loops and exception handling instead of evaluating the script.
            await _expression_batch239(_straight_tools239(tree,host.names), _script.ScriptInvalid, validate_only)

        check_direct = "note_expression_edit" in code
        try:
            if validate_only:
                tree = _script.check(code, host)
                if check_direct:
                    await ready(tree)
                return {"status": "valid", "note": "Nothing was run: the script parses, its names exist and its "
                                                   "literal tool calls validate."}
            return await _script.run(code, host, before_run=ready if check_direct else None)
        except _script.ScriptInvalid as exc:
            # Deploy 29 (blind d1): an invalid script is an answer, not a crash - nothing ran, here is why.
            return {"status": "refused", "nothing_ran": True, "problems": list(exc.problems),
                    "error": str(exc), "note": "Scripts can only call the MCP tools: no imports, files or OS access."}

    @server.tool(annotations=destr, structured_output=True)
    @_batch_report342
    async def cubase_batch(
        ctx: Context,
        steps: list[BatchStep] | None = None,  # MAX_STEPS is checked in plan()
        code: str = "",
        validate_only: bool = False,
        stop_on_error: bool = False,
        receipt: Literal["full", "ids", "summary"] = "full",
    ) -> dict[str, Any]:
        """Ordered steps=[{tool,args}]. '${id.path}' uses prior results. for_each={'position':[..]} repeats. Equal empty lists run zero calls and return items=[]. receipt=ids/summary trims MIDI inserts to counts, optional IDs and anomalies. Refs stay full. Step fields override. Independent steps continue on error (stop_on_error leaves always=true). Resume deferred items at resume_at. Or code= Python subset returning tool dicts:
ps = plugin_parameters_read(plugin_id=pid, query='Cutoff')['parameters']
plugin_parameters_set(plugin_id=pid, parameters=[{'parameter_id': p['parameter_id'], 'normalized': .4} for p in ps])
Builtins: type isinstance len range min max abs round sorted enumerate zip str int float bool any all sum math.*
Only return/print/statuses shown. Script stops on error (try/except ToolFailed). Writes stay."""
        call, progress = _nested_dispatch(ctx)
        if code.strip():
            if steps:
                raise ToolError("Give steps or code, not both.")
            return await _scoped_batch(lambda: _script_mode(code, call, progress, validate_only))
        if not steps:
            raise ToolError("Give steps=[{tool, args}, ...] or code='...'.")

        async def run_steps() -> dict[str, Any]:
            async def ready():
                pin = server._args_pin
                if pin is None or getattr(pin,"bound",None) is not None or getattr(pin,"expected",None):
                    return  # ordinary validation already used the known version
                calls = []
                for step in steps:
                    if step.for_each and all(isinstance(v, list) and not v for v in step.for_each.values()):
                        continue
                    if step.tool in ("note_expression_edit", "mixer_edit"):
                        # The result of an action reference never turns either edit into a read.
                        calls.append((step.tool, {}))
                        continue
                    args = step.args
                    if step.for_each:
                        keys = step.for_each
                        if all(isinstance(v, list) for v in keys.values()):
                            # Already size-checked by plan(). Stop at the first actual write.
                            args = next((row for row, _ in _batch._expand(step, keys)
                                         if _write_call(step.tool,row)), None)
                            if args is None:
                                continue
                        elif "action" in keys:
                            continue
                    if _batch.find_refs(args.get("action")):
                        continue  # the runtime value decides whether this step writes
                    calls.append((step.tool,args))
                await _expression_batch239(calls, _batch.BatchInvalid, False)

            try:
                planned = _planned_dispatch(call)
                return await _batch.run(
                    steps, validate=server.batch_validate, call=call, guard=server.batch_step_guard,
                    progress=progress, validate_only=validate_only, plannable=planned[0], plan_set=planned[1],
                    stop_on_error=stop_on_error, is_write_call=_write_call, midi_report=receipt,
                    parameter_reports=midi16,
                    before_run=ready if len(steps)>1 and any(s.tool=="note_expression_edit" for s in steps) else None,
                )
            except _batch.BatchInvalid as exc:
                return {"status": "refused", "nothing_ran": True, "problems": list(exc.problems), "error": str(exc)}
        return await _scoped_batch(run_steps, f"MCP batch ({len(steps)} actions)")

    # ======================================================================
    # DOMAIN F: Local Media, MediaBay Cache, WAV Verifier, Audio Import & Undo
    # ======================================================================

    @server.tool(annotations=ro, structured_output=True)
    def media_search(
        query: str = "",
        kind: MediaKind | None = None,
        min_bpm: Annotated[float, Field(gt=0, allow_inf_nan=False)] | None = None,
        max_bpm: Annotated[float, Field(gt=0, allow_inf_nan=False)] | None = None,
        limit: Annotated[int, Field(ge=1, le=20)] = 20,
        cursor: str | None = None,
        sound_types: list[Literal["sample", "preset", "patch", "kit", "midi"]] | None = None,
        plugin: str | None = None,
        key: str | None = None,
        refresh: bool = False,
        offset: Annotated[int, Field(ge=0)] | None = None,
        folder: str | None = None,
    ) -> dict[str, Any]:
        """Search local samples/presets/patches/kits (English or Chinese words; type, plugin, key 'Am', BPM, loop/one_shot). Results: sound_id, auto_loadable (else why_not), use = the tool that takes the id. folder=<absolute path> or 'project' searches only there (empty query lists it). Next pages reuse the folder index while unchanged. refresh re-indexes."""
        return _run(
            studio.media_search,
            query,
            kind=kind,
            min_bpm=min_bpm,
            max_bpm=max_bpm,
            limit=limit,
            cursor=cursor,
            sound_types=sound_types,
            plugin=plugin,
            key=key,
            refresh=refresh,
            offset=offset,
            folder=folder,
        )

    @server.tool(annotations=ro, structured_output=True)
    def mediabay_cache_search(
        query: str = "",
        media_type: str | None = None,
        plugin_name: str | None = None,
        category: str | None = None,
        style: str | None = None,
        min_bpm: Annotated[float, Field(gt=0, allow_inf_nan=False)] | None = None,
        max_bpm: Annotated[float, Field(gt=0, allow_inf_nan=False)] | None = None,
        offset: Annotated[int, Field(ge=0)] = 0,
        limit: Annotated[int, Field(ge=1, le=100)] = 25,
    ) -> dict[str, Any]:
        """Read-only search over Steinberg MediaBay Server's local SQLite cache (mediabay3.db) for Audio loops, VstPreset, Midi, StripPreset, etc. Offline catalog snapshot only (does not open F5 MediaBay or extract vstsound:// archives)."""
        return _run(
            studio.mediabay_cache_search,
            query,
            media_type=media_type,
            plugin_name=plugin_name,
            category=category,
            style=style,
            min_bpm=min_bpm,
            max_bpm=max_bpm,
            offset=offset,
            limit=limit,
        )

    @server.tool(annotations=ro, structured_output=True)
    def wav_export_verify(
        action: Literal["baseline", "verify", "inspect"],
        path: str | None = None,
        baseline_id: str | None = None,
        owner: str | None = None,
        attempt: str | None = None,
        terminal: TerminalSignal = "UNKNOWN",
        measure_loudness: bool = False,
    ) -> dict[str, Any]:
        """Offline WAV check. With inspect or verify, measure_loudness=true reads the file for integrated LUFS and peak levels, without another render. path is always one .wav FILE, never a folder: inspect it with action='inspect' (e.g. a mixdown's target_path); or action='baseline' on the future .wav before export, then action='verify' with baseline_id (frames, SHA-256). export_comparison compares this session's completed mixdown with the baseline path when available. For caller_terminal supply the same owner and attempt on both calls. host_success_verified is always false."""
        result = _run(
            studio.wav_export_verify,
            action,
            path=path,
            baseline_id=baseline_id,
            owner=owner,
            attempt=attempt,
            terminal=terminal,
            **({"measure_loudness": True} if measure_loudness else {}),
        )
        return result

    @server.tool(annotations=wr_idem, structured_output=True)
    def media_preview(
        action: Literal["start", "stop"],
        media_id: str | None = None,
        start_seconds: float = 0.0,
        duration_seconds: float | None = None,
        gain_db: float = 0.0,
    ) -> dict[str, Any]:
        """Play or stop a WAV locally via Windows. Use sound_id as media_id. Optional clip in seconds, gain_db relative to source (e.g. -18), no system volume changes."""
        if action == "start" and not media_id:
            raise ToolError("action='start' requires media_id from media_search.")
        if action == "start" and (start_seconds or duration_seconds is not None or gain_db):
            return _run(studio.media_preview, action, media_id, start_seconds=start_seconds,
                        duration_seconds=duration_seconds, gain_db=gain_db)
        return _run(studio.media_preview, action, media_id)

    @server.tool(annotations=wr, structured_output=True)
    def audio_import(
        media_id: str | None = None,
        position: ProjectPositionSpec = "1:1",
        track: str | None = None,
        source_path: str | None = None,
        copy_to_project_audio: bool = False,
        convert_sample_rate: bool = False,
        convert_bit_depth: bool = False,
    ) -> dict[str, Any]:
        """Import WAV by path or media_id to Audio ID/name at musical position or seconds. Use the returned event_id in the next step. Reports source_channels and target_channels without changing format."""
        return _run(
            studio.audio_import,
            media_id,
            position,
            source_path=source_path,
            track=track,
            copy_to_project_audio=copy_to_project_audio,
            convert_sample_rate=convert_sample_rate,
            convert_bit_depth=convert_bit_depth,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=wr, structured_output=True)
    def audio_export_render(
        action: Literal["mixdown_start", "mixdown_status", "mixdown_poll", "mixdown_cancel", "render_in_place", "render_in_place_undo"],
        directory: str | None = None,
        file_stem: str | None = None,
        sample_rate: Annotated[int, Field(ge=8000, le=768000)] | None = None,
        bit_depth: ExportBitDepth | None = None,
        channel: str | None = None,
        channels: list[str] | str | None = None,
        channel_limit: Annotated[int, Field(ge=1, strict=True)] | None = None,
        start: ProjectPositionSpec | None = None,
        end: ProjectPositionSpec | None = None,
        start_seconds: Annotated[float, Field(ge=0.0)] | None = None,
        length_seconds: Annotated[float, Field(gt=0.0)] | None = None,
        auto_verify: bool = True,
        job_id: Annotated[int, Field(ge=1, description="Use the original job_id to poll. Plain mixdown_cancel can observe a unique active export without an ID. Stopping later stems needs the full stop_remaining_args.")] | None = None,
        status_token: Annotated[str, Field(pattern=f"^{TOKEN_PATTERN}$")] | None = None,
        stop_after_request_id: Annotated[str, Field(description="Copy stop_remaining_args from mixdown_status or plain mixdown_cancel. Stops only later stems in this call.")] | None = None,
        project_id: Annotated[str, Field(pattern=f"^{PROJECT_ID_PATTERN}$")] | None = None,
        expect_sound: bool | None = None,
        track: str | None = None,
        render_type: RenderInPlaceType | None = None,
        mute_source_events: Annotated[bool, Field(description="Mute the source after rendering. Channel prints may mute notes or the channel.")] = True,
        auto_retain: bool = True,
        receipt: Annotated[int, Field(ge=1)] | None = None,
        measure_loudness: bool = False,
    ) -> dict[str, Any]:
        """Optional measure_loudness=true on mixdown_start or mixdown_poll reads each completed WAV for integrated LUFS and peak levels without another mixdown. Mixdown WAV defaults to 48000 Hz, 24-bit. bit_depth accepts 16/24/32 PCM or '32f'/'64f'. channel or channels=[IDs/names], 'selected' (Project tracks) or 'all' for separate stems without Mute/Solo edits. render_type selects processing. start/end (no start = bar 1), seconds, none = locators. Verified, no overwrite. For another connection, set project_id and a fresh status_token (32 lowercase hex) on mixdown_start. Use mixdown_status with both during export for phase and approximate request age. No percent or ETA. After completion use mixdown_poll with the original job_id. Plain mixdown_cancel only observes the given job or unique live export. To skip later stems pass stop_remaining_args from that reply or mixdown_status unchanged, then confirm stopped_between_files on the original batch. For the current synchronous file, use Cancel in Cubase if available. If start returns running, mixdown_poll with its original job_id. Never repeat start to check progress. Optional channel_limit ends a page between stems. Resume with remaining_args. expect_sound flags silence. signal includes tail RMS and short WAV sample peak. For live audio, use audio_listen only when the optional extension is enabled. render_in_place on Audio uses track + directory, all source events, Cubase filenames, project rate, dry by default. Use mixdown_start for a range or file_stem. On Audio, arrangement_read_args can be passed to arrangement_read for event IDs and actual mute flags. After undo, check the original source_track_id. A false read_back means no observation. For the latest retained Audio render use render_in_place_undo with its receipt while its step is on top. WAV/Pool remain. For full Instrument/MIDI tracks omit sample_rate and bit_depth to render each Part natively at project rate, 32f. 32f also works. Ranges, Stacks or an explicit rate or PCM depth print the channel. Use mixdown_start for a file only."""
        if stop_after_request_id is not None:
            if action != "mixdown_cancel" or channels is not None:
                raise ToolError("Use stop_after_request_id only with mixdown_cancel and the observed job_id.")
            from .adapters.mixdown_status import studio_observation
            try:
                return studio_observation(studio, project_id, status_token, job_id=job_id,
                                          stop_after_request_id=stop_after_request_id)
            except (BridgeError, ValueError, OSError) as exc:
                raise ToolError(str(exc)) from exc
        if action == "mixdown_cancel" and (job_id is None or _OBSERVE_BUSY_CANCEL.get() or project_id is not None
                or status_token is not None or job_id is not None and job_id >= _facade.PENDING_JOB_MIN):
            try:
                if channels is not None:
                    raise ValueError("Use channels with action='mixdown_start'.")
                return _facade.mixdown_cancel_observation(studio, job_id, project_id, status_token, observation_only=True)
            except (BridgeError, ValueError, OSError) as exc:
                raise ToolError(str(exc)) from exc
        if action == "mixdown_status":
            # No _run here: a purely observational query can run while the
            # writer owns the gate, tool lock, transaction and mailbox.
            from .adapters.mixdown_status import studio_observation
            try:
                return studio_observation(studio, project_id, status_token, job_id=job_id)
            except (BridgeError, ValueError, OSError) as exc:
                raise ToolError(str(exc)) from exc
        result = _run(
            studio.audio_export_render,
            action,
            directory=directory,
            file_stem=file_stem,
            **({"sample_rate": sample_rate} if sample_rate is not None else {}),
            **({"bit_depth": bit_depth} if bit_depth is not None else {}),
            channel=channel, channels=channels, channel_limit=channel_limit,
            start=start,
            end=end,
            start_seconds=start_seconds,
            length_seconds=length_seconds,
            auto_verify=auto_verify,
            job_id=job_id,
            status_token=status_token,
            project_id=project_id,
            expect_sound=expect_sound,
            track=track,
            render_type=render_type,
            mute_source_events=mute_source_events,
            auto_retain=auto_retain,
            receipt=receipt,
            checkpoint=check_cancelled,
        )
        if measure_loudness and action in ("mixdown_start", "mixdown_poll"):
            _measure_product(result)
        return result

    @server.tool(annotations=destr, structured_output=True)
    def undo_edit(
        scope: Literal["midi_batch", "track_creation", "track_removal", "project_undo", "project_redo", "mixer_undo", "mixer_redo"],
        request_id: Annotated[str, Field(pattern=r"^[1-9][0-9]{0,19}$")] | None = None,
    ) -> dict[str, Any]:
        """midi_batch covers native edits including audio. Use the returned scope and ID (whole group if folded). track_creation/removal take creation/deletion IDs. project_undo/redo and mixer_undo/redo step the named history regardless of owner. mixer_undo with a guarded replacement/removal ID requires that exact slot and step."""
        return _run(studio.undo_edit, scope, request_id=request_id, checkpoint=check_cancelled)

    @server.tool(annotations=destr, structured_output=True)
    def project_close(
        unsaved: Literal["refuse", "discard", "save"] = "refuse",
        quit_cubase: bool = False,
        target_root: str | None = None,
        return_to_previous: bool = False,
    ) -> dict[str, Any]:
        """Close the active project (or target_root from open_projects; an only open inactive one is activated first), or quit Cubase. Save prompts: refuse=Cancel, discard=Don't Save, save=Save. Verified by the open-project list."""
        return _run(studio.project_close, unsaved=unsaved, quit_cubase=quit_cubase, target_root=target_root,
                    checkpoint=check_cancelled, **({"return_to_previous": True} if return_to_previous else {}))

    @server.tool(annotations=wr, structured_output=True)
    def project_view_range(
        start: ProjectPositionSpec | None = None,
        end: ProjectPositionSpec | None = None,
        mode: Literal["range", "full"] = "range",
        hide_lower_zone: bool | None = None,
        restore_locators: bool = True,
        verify_capture: bool = True,
    ) -> dict[str, Any]:
        """Show a specified musical range (e.g. start='1:1', end='25:1') or full project (mode='full') in the active Cubase Project window, optionally collapsing the Lower Zone (hide_lower_zone=true). Reports `project_timeline` (arrangement content & locators) and `window_view` (zoom status, Lower Zone state, and observed bar labels) separately. requested_range_visible=true means the ruler labels bracket the requested bars. Unknown bounds do not imply zoom failed."""
        return _run(
            studio.project_view_range,
            start=start,
            end=end,
            mode=mode,
            hide_lower_zone=hide_lower_zone,
            restore_locators=restore_locators,
            verify_capture=verify_capture,
            checkpoint=check_cancelled,
        )

    @server.tool(annotations=destr, structured_output=True)
    def cubase_ui(
        action: Literal["status", "windows", "dialogs", "answer_dialog", "close_window", "post_input"],
        answer: str | None = None,
        rule: str | None = None,
        window: str | None = None,
        path: str | None = None,
        input_kind: Literal["click", "key", "char"] | None = None,
        x: int | None = None,
        y: int | None = None,
        allow_input: bool = False,
        include_hidden: bool = False,
    ) -> dict[str, Any]:
        """Maintenance: in-process Cubase window layer that works while a modal dialog blocks the bridge. dialogs lists modal dialogs with their whitelist rule/answers; answer_dialog presses only whitelisted answers (path for select_project_folder); close_window posts SC_CLOSE; post_input (click x,y client / key vk / char) needs allow_input=true."""
        return _run(studio.cubase_ui, action, answer=answer, rule=rule, window=window, path=path, input_kind=input_kind,
                    x=x, y=y, allow_input=allow_input, include_hidden=include_hidden)

    @server.tool(annotations=destr)
    def cubase_window_capture(
        window: str | None = None,
        title_contains: str | None = None,
        path: str | None = None,
        max_side: Annotated[int, Field(ge=256, le=4096)] = 1568,
    ) -> list:
        """Maintenance: render one Cubase window (MixConsole, plug-in editor, dialog) to PNG without focus or z-order change and return it as an image. Use a window handle or unique title substring. Supplying a PNG path replaces that file."""
        try:
            meta, png = studio.window_capture(window=window, title_contains=title_contains, path=path, max_side=max_side)
        except (BridgeError, ValueError, OSError) as exc:
            raise ToolError(enrich_error_message(str(exc))) from exc
        return [json.dumps(meta, ensure_ascii=False), Image(data=png, format="png")]

    @server.tool(annotations=destr, structured_output=True)
    def cubase_command(
        action: Literal["list", "state", "run", "answer"],
        category: str | None = None,
        command: str | None = None,
        allow_unverified: bool = False,
        answer: str | None = None,
        window: str | None = None,
    ) -> dict[str, Any]:
        """Maintenance: list Cubase key commands (category+name), query one's enabled state, or run one. native_edit runs once with before/after history tokens and available labels. Use dedicated tools for file operations and project_close. effect_unverified remains refused. Effect is read back where possible. A command that opens a dialog returns it with available_answers: pass answer with run to press it when it opens, or action='answer' (answer, optional window handle) to press it on the open dialog and finish the readback."""
        return _run(studio.cubase_command, action, category=category, command=command,
                    allow_unverified=allow_unverified, answer=answer, window=window, checkpoint=check_cancelled)

    if midi16 and profile != "maintenance":
        # This is the same narrow grammar used by all release_if_acknowledged receipts.
        # Add after the hidden maintenance function, without exposing key commands.
        def _receipt_command(
            action: Literal["list", "run"],
            category: Literal["MCP Receipt"] = "MCP Receipt",
            command: str | None = None,
        ) -> dict[str, Any]:
            """List pending Cubase 16 receipts or run a returned MCP Receipt action. Call separately from cubase_batch. List covers only the reported scope. Check the affected item before acknowledging. Releasing a receipt does not verify the edit. Never repeat an uncertain edit."""
            if (category != "MCP Receipt" or action not in ("list", "run")
                    or (command is not None if action == "list" else not isinstance(command, str) or not command.strip())):
                raise ValueError("Use action='list' alone or the exact MCP Receipt command in the last result.")
            return _run(studio.cubase_command, action, category="MCP Receipt", command=command,
                        checkpoint=check_cancelled)
        server._receipt_only_command = _receipt_command
        server.add_tool(_receipt_command, name="cubase_command", annotations=destr, structured_output=True)

    if _catalog_target is not None:
        # Functions registered above close over "server" (notably cubase_batch
        # and cubase_script). Point them at the existing server before returning.
        definitions, server = server, _catalog_target[0]
        return definitions
    if auto_catalog:
        server._catalog_studio = studio
        server._version_catalogs = {midi16: (server._tool_manager, server._receipt_only_command)}
        server._extra_registrations = {}
        server._removed_registrations = set()

    # ======================================================================
    # MCP RESOURCES (Live Studio Context)
    # ======================================================================

    @server.resource(
        "cubase://status",
        name="cubase_status",
        title="Cubase Bridge Status",
        description="Live Cubase bridge connection, PID, build ID, capabilities, and active project status.",
        mime_type="application/json",
    )
    def resource_status() -> str:
        return json.dumps(_run(studio.status), ensure_ascii=False, indent=2)

    @server.resource(
        "cubase://project/overview",
        name="project_overview",
        title="Active Project Overview",
        description="Complete snapshot of the active Cubase project: tempo, meter, transport, tracks, mixer channels, inserts, parts, and selection.",
        mime_type="application/json",
    )
    def resource_overview() -> str:
        return json.dumps(_run(studio.project_overview), ensure_ascii=False, indent=2)

    @server.resource(
        "cubase://project/mixer",
        name="project_mixer",
        title="Active Project Mixer",
        description="Current mixer channel faders, pan, mute, solo, and automation states.",
        mime_type="application/json",
    )
    def resource_mixer() -> str:
        return json.dumps(_run(studio.mixer_read), ensure_ascii=False, indent=2)

    @server.resource(
        "cubase://project/arrangement",
        name="project_arrangement",
        title="Active Project Arrangement",
        description="Paginated clip timeline of MIDI parts and audio events with musical positions.",
        mime_type="application/json",
    )
    def resource_arrangement() -> str:
        return json.dumps(_run(studio.arrangement_read), ensure_ascii=False, indent=2)

    def _guide_binding():
        pin = server._args_pin if server._version_catalogs is not None else None
        observed = getattr(getattr(pin, "bound", None), "version", None)
        return observed if isinstance(observed, str) and observed.partition(".")[0] in ("15", "16") else version

    @server.resource(
        "cubase://guide/quickstart",
        name="quickstart_guide",
        title="Cubase MCP Agent Quickstart",
        description="Concise workflow playbook: coordinates, C3=60 pitch rule, music composition, mixing, metering, and export loops.",
        mime_type="text/markdown",
    )
    def resource_quickstart() -> str:
        # Resources may run in an SDK worker while a request is rebinding.
        # Use one snapshot for the heading and text, without publishing tools.
        current = _guide_binding()
        if not isinstance(current, str) or current.partition(".")[0] != "16":
            return _QUICKSTART_GUIDE_MD
        title = f"# Cubase {current} MCP Agent Quickstart"
        body = _QUICKSTART_GUIDE_MD.split("\n", 1)[1].replace(
            "part_create + midi_add_notes", "midi_add_notes with track or part")
        body = "\n".join(
            "4. **Loudness and headroom**. Live channel meters give peak and clip. "
            "Read Cubase's Loudness Meter with scope='master_loudness', samples=2. It starts on demand on supported builds. "
            "For a short pass, use play_from and play_seconds. The integrated reading includes meter history. "
            "Report the selected meter separately from Main. "
            "For a separate offline measurement use `mixer_meters_read(scope='range_loudness', "
            "play_from=..., play_seconds=...)` with no channel for Main."
            if line.startswith("4. **Closed-Loop Loudness & Mastering**") else line for line in body.split("\n"))
        return title + "\n" + body + (
            "\n## 3. Cubase 16\n"
            f"- {EMPTY16_HELP}\n"
            "- Use cubase_status for the capabilities of the connected build. A listed command alone does not prove execution.\n"
            "- With track alone, midi_add_notes uses a single block covering the whole phrase, or creates one. "
            "Add controls to send notes and CC together. For a custom boundary, create a Part explicitly. "
            "For midi_add_controls and midi_add_lane_points the earliest point chooses the block. "
            "An empty location creates a block covering the points. See outside_part if later points fall outside an existing block.\n"
            "- A shared Part follows its current "
            "host links. Target one Part and avoid repeating the same edit for its copies.\n"
            "- For a short MIDI readback give columns=['id','project_tick','pitch','duration_ticks','velocity',"
            "'release_velocity','channel'] for notes or columns=['id','project_tick','controller','value'] for CC. "
            "Omit columns to read the whole row. Batch fields trims the outer result.\n"
            "- Use track and part_at to distinguish Parts with the same name. Use midi_read_notes(detail=true) for details.\n"
            "- To vary one shared Part, use steps id=own part_edit(action='to_real_copy', part=...), "
            "id=n midi_read_notes(part='${own.result_part_id}',detail=true), then midi_edit_notes("
            "part='${n.part_id}', edits=[{'id':'${n.notes.1.id}','velocity':78}]) for its second returned note. "
            "Use the index only when the intended note is known. Detachment can replace note and CC IDs.\n"
            "- expression_map(action='read', file_path=..., slots=['Long',2]) reads exported Sound Slots. "
            "remote_trigger describes the input. output_events and off_events describe what the slot sends. "
            "switch_labels uses C3=60 and null for undecoded messages. keyswitch_offset_from_grid_ms is the "
            "estimated outgoing note-on offset. A file or setup window does not identify the current track map "
            "or list project maps. Use expression_map(action='read_project') for the pool, optionally pool_ordinal=1 for its first map. Use expression_map(action='import_project', file_path=...) to import a local .expressionmap into the pool. Use expression_map(action='assign', track=..., map=...|pool_ordinal=...|unassign=true) to bind/unbind MIDI or Instrument tracks (or tracks=[...]/'@selected'). Use expression_map(action='read_track', scope='all') or name a track for current assignments. Pool ordinals belong only to this result. For assigned articulations use midi_read_notes(part=..., native_score=true, detail=true). Use expression_map(action='edit_notes') for individual note symbols, edit_directions for continuing articulations, midi_edit_notes for lyric text and note_expression_read for per-note expression curves.\n"
            "- **Sampler Control**. With duplicate names, match a `project_overview` track's `channel_id` to "
            "`plugins_read_slots(kind='instruments')` → `instruments.slots[].channel_id`. "
            "Use the track's `id` for `part_create(track=...)` and the slot's `plugin_id` as P below. "
            "Where present, pass `sampler_control.inspect` unchanged as the args of `plugin_slot_control` "
            "(`action='inspect_preset'`) to see `sampler_control.source_path`. Assignment alone cannot verify sound.\n"
            "- `plugin_parameters_read(plugin_id=P, query='id:12,21,22,110,111', include_hidden=True)` reads specific IDs. "
            "Check titles and units. If 21/22 are Sample Start/End and 12 is Pitch Env Amount, try "
            "`plugin_parameters_set(plugin_id=P, parameters=[{'parameter_id':21,'display':'2.0 %'},"
            "{'parameter_id':22,'display':'55.0 %'},{'parameter_id':12,'normalized':0.625}])`. "
            "An amount displayed as 5 without units has no confirmed semitone scale. "
            "Attack/Decay percentages leave the timing in milliseconds unknown. For separate MIDI bends use "
            "`midi_add_lane_points` with `kind='pitch_bend'` per point and `signed_value=0` to return to center. "
            "Batch different instances with `cubase_batch`.\n"
            "- Use the channel's reported send slots.\n"
            "- Instrument Stacks: project_overview lists instrument_stacks (track_id = the parent folder, layers in order, midi_track_id, "
            "group_track_id). Names can be identical. After creation use stack.track_id for the parent, stack.group_track_id for its audio bus and stack.midi_track_id for the notes. Use layers[].track_id for a layer, parts[].id for an existing Part. "
            "parts[].track_id is the actual owner, stack_track_id the parent and stack_layer_number the layer where applicable. "
            "See is_instrument_stack per folder (null = unknown, not 'no'). Notes and CC go once on midi_track_id. "
            "That track has a channel of the Stack itself, not an ordinary MIDI output: midi_routing_set cannot assign its output. "
            "A layer's key and velocity ranges stop notes only. CC, pitch bend and pressure pass to each active layer. "
            "Transpose reports the stored value. Cubase 16.0.5 can still play an earlier pitch even after the Inspector shows the new one. "
            "Check the same shared note on the selected layer to hear the effect. To write on midi_track_id: cubase_batch part_create(track=midi_track_id, name=..., start=..., end=...) as step id 'p', then midi_add_notes(part='${p.part_id}'). "
            "Do not use part_at for it: a Part that moved there with the Stack may cover the same bars. "
            "Cubase routes the layers to group_track_id, the group track inside the folder: use it in mixer_edit, plugin_load, "
            "automation_edit (a volume lane for the whole Stack) and channel_strip_edit, do not add another Group. Layers are ordinary channels; one with channel_join instead of channel_id: pass its channel name. Stems: audio_export_render("
            "channels=[group_track_id, layer IDs]).\n"
            "- cubase_status.instrument_stacks reports read, create, add_layer, rename, delete, filters_read and filters_set where known. "
            "Layers with filter_access='read_only' can be set only where filters_set_instrument_channel is open too. "
            "Missing or unknown means unreported. Open describes build support. The target and edit receipt still matter.\n"
            "- When create and rename are supported, use cubase_batch with track_organize(action='move_to_new_stack', tracks=[layer_id_1, layer_id_2]) as step id 's', then "
            "track_rename(track='${s.stack_track_id}', new_name='Keys'). Earlier successful steps stay applied if a later step fails.\n"
            "- To dissolve a Stack while keeping layers, first part_duplicate Parts from midi_track_id to the intended layers. "
            "Use whole Part copies for attached content. Move layers with track_organize(action='move_to_folder', tracks=[layer_id_1, layer_id_2]) without target_folder. Only to discard the parent and remaining contents, use tracks_delete(tracks=[parent_id], "
            "content_policy='include_folder_contents'). Deleting the parent also deletes its MIDI and group track with their Parts, "
            "inserts, sends and automation, and any layer still in it. A layer taken out has only its own notes, and without the Stack's key, velocity and "
            "transpose filter it can sound different. By hand, Disable Group Channel on a Stack (or dragging its group track out) also "
            "dissolves it and deletes its MIDI track with the Parts and the layer filters.\n"
            "- A Stack is kept in the .cpr. Users report that Cubase does not duplicate one: save it as a track preset by hand, load that with "
            "track_preset, then part_duplicate the Parts to the new midi_track_id.\n"
            "- move_to_new_stack selects the tracks, then gives the "
            "earlier selection back; one that is not its own (the named tracks, the new stack's tracks) is left alone: see track_selection. "
            "The parent is a folder track for rename, color, fold and delete. At most 8 layers; none = an empty stack. Do not move its MIDI track.\n"
            "- Find a track modulator with plugins_search(kind='modulator'). Use plugin_load(kind='modulator', "
            "channel=C, plugin='Shaper'). For shape editing use plugin_slot_control(section='Modulators', channel=C, "
            "slot_index=S, action='set_curve', curve=[[0,-1],[0.2,1,-0.4],[1,-1]]). The bend applies to the next segment. "
            "Use inspect_curve to read it. ModScripter uses inspect_script and set_script with explicit script text. "
            "For a Step Modulator send plugin_parameters_set(plugin_id=P,step_values=[1,0,None,-0.5]) with null for a disabled step.\n"
            "- For example mixer_edit(edits=[{'channel':C,'modulation':{'op':'add','slot':S,'parameter':'pan','depth':0.25}}]). "
            "Tune or disable one connection with op='set'. To undo, send the returned undo.edits to mixer_edit. "
            "Moving a module with plugin_slot_control(action='move') keeps its links. Use slots_after for updated IDs. "
            "To copy module settings, give the source plugin_id as plugin to plugin_load on the destination channel. "
            "The copy leaves source links and automation behind. The destination accepts its own assignments. "
            "Use automation_edit for a separate editable automation lane.\n"
            "- Layer filters: each layer in instrument_stacks has filter (key and velocity range, transpose; null = not read). on=false means "
            "Cubase sends the layer no MIDI now: no instrument on it, or its order, mute or solo. It is not a mute switch. Where enabled, "
            "track_organize(action='set_layer_filters', layers=[...]) sets a whole split in one call. transpose is the absolute value, not a step; "
            "Read the stored key and velocity limits separately from actual note triggering. A matching stored transpose may be sent once if the native note filter differs. "
            "Check transpose_edit.sent_again and transpose_readback.note_filter_matches_stored. Audio is not measured. "
            "Filters belong to positions. Moving a layer can shift the filters below it. A read or a move after that "
            "returns layer_filters, with restore_filters where the bridge can set them. A new layer takes over the filter already set at its position: see layer_filters.taken_over. stack_receipts reports both histories. If present, undo contains the previous values for a separate explicit edit. "
            "automation_object.layers follows stack order. 'present' reports an object only. A curve, points and active playback are separate observations. status=stored confirms the changed numbers. See effect_not_confirmed_tracks and automation_note for effects still unverified.\n"
            "- To stretch notes and CC together use midi_transform_notes(action='scale_length', factor=2, "
            "anchor='start', include_controllers=true) on the chosen range.\n"
        )

    @server.resource(
        "cubase://capabilities",
        name="bridge_capabilities",
        title="Loaded Bridge Capabilities",
        description="Summary of live Cubase bridge build ID, active capability flags, and unlocked feature families.",
        mime_type="application/json",
    )
    def resource_capabilities() -> str:
        st = _run(studio.status)
        summary = {
            "connected": st.get("connected"),
            "build_id": st.get("build_id"),
            "cubase_pid": st.get("cubase_pid"),
            "native_operation_count": st.get("native_operation_count"),
            "active_project": st.get("active_project"),
            "capabilities": st.get("capabilities"),
            "profile": profile,
            "background_only": background_only,
        }
        if "capability_context" in st:
            summary.update(capability_context=st["capability_context"], capabilities_note=st["capabilities_note"])
            if "instrument_stacks" in st:
                summary["instrument_stacks"] = st["instrument_stacks"]
        return json.dumps(summary, ensure_ascii=False, indent=2)

    @server.resource(
        "cubase://part/{part}/notes",
        name="part_notes",
        title="MIDI Part Notes",
        description="Read all notes in a specific MIDI Part (by ID or unique name) with Cubase bar.beat.16th.tick coordinates.",
        mime_type="application/json",
    )
    def resource_part_notes(part: str) -> str:
        return json.dumps(_run(studio.midi_read_notes, part, include_mute=True), ensure_ascii=False, indent=2)

    @server.resource(
        "cubase://channel/{channel}/strip",
        name="channel_strip",
        title="Channel Strip Inspector",
        description="Read built-in Cubase Channel Strip slots (0..5) and key parameters for one mixer channel.",
        mime_type="application/json",
    )
    def resource_channel_strip(channel: str) -> str:
        return json.dumps(_run(studio.channel_strip_read, channel, include_parameters=True), ensure_ascii=False, indent=2)

    # ======================================================================
    # MCP PROMPTS (Reusable Music Production Workflows)
    # ======================================================================

    @server.prompt(
        name="compose_midi_part",
        title="Compose MIDI Part",
        description="Guide the assistant to inspect the project, create or select a MIDI Part, compose expressive notes + CC, and verify readback.",
    )
    def prompt_compose_midi_part(style: str = "", bars: str = "1:1 to 9:1", track: str = "") -> str:
        target_hint = f" on track '{track}'" if track else ""
        style_hint = f" in style '{style}'" if style else ""
        return (
            f"Compose a musical MIDI passage{style_hint} spanning {bars}{target_hint}.\n"
            "1. Call `project_overview` to inspect current tempo, meter, tracks, and existing parts.\n"
            "2. If needed, create an instrument/MIDI track with `tracks_create` (and load an instrument with `plugins_search` + `plugin_load`), "
            "then create a part with `part_create`.\n"
            "3. Write notes using `midi_add_notes` with Cubase note names (C3=60), musical 'bar:beat' positions, varied velocities, and human phrasing.\n"
            "4. Add expressive dynamics (CC1 Modulation, CC11 Expression, or CC64 Sustain) via `midi_add_controls`.\n"
            "5. Re-read with `midi_read_notes` to verify the actual musical result and summarize what was created."
        )

    @server.prompt(
        name="mix_and_automate",
        title="Mix, Route & Automate",
        description="Guide the assistant through balancing the mix, inserting plugins, configuring FX sends/sidechain, and writing automation.",
    )
    def prompt_mix_and_automate(goal: str = "Balance levels, add FX reverb send, and shape dynamics") -> str:
        return (
            f"Mixing goal: {goal}\n"
            "1. Call `project_overview` and `mixer_read` to inspect all tracks, buses, current fader/pan/mute/solo states, and loaded inserts.\n"
            "2. Balance levels and stereo image with `mixer_edit` (using dB and normalized pan 0..1).\n"
            "3. Inspect or load VST3 effects (`plugins_search` -> `plugin_load`), find key parameters via `plugin_parameters_read(query=...)`, "
            "and dial them in with `plugin_parameters_set`.\n"
            "4. For FX sends or sidechain ducking, create an FX track if needed, route sends via `routing_set` + `mixer_send_edit` or `sidechain_connect`.\n"
            "5. Add musical movement with `automation_edit` (Volume dB curves or insert parameter envelopes).\n"
            "6. Audition with `transport_control` and report exact changes made."
        )

    @server.prompt(
        name="inspect_and_revise",
        title="Inspect & Revise Existing Part",
        description="Guide the assistant to audit an existing MIDI part, fix wrong notes or timing, delete clutter, and refine dynamics.",
    )
    def prompt_inspect_and_revise(part: str = "") -> str:
        part_hint = f" '{part}'" if part else " (or the currently selected part)"
        return (
            f"Inspect and musically refine MIDI part{part_hint}.\n"
            "1. Call `project_overview` and `midi_read_notes(include_mute=True)` plus `midi_read_controls`.\n"
            "2. Analyze harmony, voice leading, rhythm, note durations, and dynamics.\n"
            "3. Fix notes in place using `midi_edit_notes` (pitch, velocity, start, duration_beats, muted), "
            "remove unwanted events with `midi_delete_events`, and add counter-melody or harmony with `midi_add_notes`.\n"
            "4. Verify the revised part with `midi_read_notes` and explain the musical improvements."
        )

    @server.prompt(
        name="arrange_chord_progression",
        title="Arrange Multi-Track Progression",
        description="Compose a coordinated multi-track arrangement (chords, bass, arp/pad, drums) using voice-led `midi_compose`.",
    )
    def prompt_arrange_chord_progression(
        chords: str = "I, vi, ii7, V7",
        key: str = "C major",
        style: str = "modern pop / lo-fi",
        bars: int = 8,
    ) -> str:
        return (
            f"Arrange a cohesive {bars}-bar {style} section in {key} over chords [{chords}].\n"
            "1. Call `project_overview` to inspect existing tempo, time signature, and instrument tracks.\n"
            "2. Preview harmony voice-leading offline with `midi_compose(chords=..., key=..., pattern='block', dry_run=True)`.\n"
            "3. Ensure tracks and parts exist (`tracks_create` / `part_create`) for Chords, Bass, Top/Arp, and Drums.\n"
            "4. Write complementary layers via `midi_compose`: e.g. `pattern='comp_syncopated'` (octave 3) for keys, "
            "`pattern='bass_octave'` or `'bass_walking'` (octave 1) for bass, `'arp_updown'` (octave 4) for texture, "
            "and `'drum_boom_bap'` / `'drum_four_on_floor'` for drums.\n"
            "5. Add subtle groove/expression (`midi_transform_notes` or `midi_add_controls` CC1/CC11) and verify readback."
        )

    @server.prompt(
        name="master_loudness_check",
        title="Closed-Loop Loudness & Headroom Check",
        description=("Check channel peaks and report how Main loudness was measured on the bound host."
                     if auto_catalog or midi16 else "Audition the active mix, sample live Ticket 6 channel peaks & master LUFS/True Peak, and iteratively adjust levels to target."),
    )
    def prompt_master_loudness_check(target_profile: str = "spotify") -> str:
        current = _guide_binding()
        if isinstance(current, str) and current.partition(".")[0] == "16":
            return (
                f"Check Cubase 16 headroom against `{target_profile}`.\n"
                "1. Use `project_overview` and `mixer_read` to identify the output and signal chain.\n"
                f"2. Use `mixer_meters_read(scope='both', samples=2, target_profile='{target_profile}')` "
                "for channel levels and Main diagnostics. Channel peaks and clip flags do not measure true peak or LUFS. "
                "Respect the current transport and report missing or stale readings.\n"
                "3. Report Cubase meter snapshots, live movement and retained values separately. "
                "Its input is not verified as Main. If an offline result is wanted, "
                "use `mixer_meters_read(scope='range_loudness', play_from=..., play_seconds=...)` with no channel for Main. "
                "Label integrated LUFS and true peak as an offline measurement and identify the interval.\n"
                "4. Keep any suggested gain or limiter change separate from the observations. "
                "Only apply changes the producer requests."
            )
        return (
            f"Run a closed-loop loudness and headroom check targeting `{target_profile}`.\n"
            "1. Call `project_overview` and `mixer_read` to inspect channels, Stereo Out inserts/limiter, and locators.\n"
            "2. Start playback over the loudest section (`transport_control(action='locate', ...)` -> `action='play'`).\n"
            f"3. Call `mixer_meters_read(scope='both', target_profile='{target_profile}')` twice ~300 ms apart to verify live movement and inspect `mix_diagnosis`.\n"
            "4. Fix any clipping channels (`mixer_edit`) and apply the recommended master/bus trim or limiter adjustment (`plugin_parameters_set`).\n"
            "5. Stop playback (`transport_control(action='stop')`), re-verify once more, and report final Integrated LUFS, True Peak dBTP, and headroom."
        )

    @server.prompt(
        name="export_and_verify_master",
        title="Headless Mixdown, WAV Verify & Safe Save",
        description="Run a complete headless Ticket 4 Audio Mixdown or Render in Place, verify WAV RIFF/SHA integrity, and save safely with Ticket 5.",
    )
    def prompt_export_and_verify_master(directory: str = "", file_stem: str = "master_mix") -> str:
        dir_hint = f" into '{directory}'" if directory else " into an authorized export directory"
        return (
            f"Export '{file_stem}'{dir_hint}, verify audio file integrity, and save the project safely.\n"
            "1. Call `project_overview` to check active locators/time range and verify transport is stopped.\n"
            "2. Capture a clean pre-export baseline with `wav_export_verify(action='baseline', path=...)`.\n"
            "3. Launch windowless export via `audio_export_render(action='mixdown_start', directory=..., file_stem=..., bit_depth='24')`, "
            "then poll with `action='mixdown_poll'` until completion.\n"
            "4. Cross-check output frames, sample rate, duration, and SHA-256 via `wav_export_verify(action='verify', baseline_id=...)`.\n"
            "5. Save a timestamped backup with `project_save(mode='headless_save_copy', target_path=...)` without disturbing the current working file."
        )

    return server


def configure_instance():
    from .core import release16
    parser = argparse.ArgumentParser(description="Cubase 16 MCP server (stdio).")
    parser.add_argument(
        "--mailbox",
        type=Path,
        default=None,
        help="Exact 16 mailbox. Defaults to the per-user cubase-internals/hosts directory for this build.",
    )
    parser.add_argument("--timeout", type=float, default=6.0, help="Seconds to wait per native bridge response.")
    parser.add_argument("--state-dir", type=Path, help="Directory for durable SQLite write recovery journal.")
    parser.add_argument(
        "--media-root",
        type=Path,
        action="append",
        default=[],
        help="Authorized local WAV sample library folder (repeatable).",
    )
    parser.add_argument(
        "--sound-root",
        type=Path,
        action="append",
        default=[],
        help="Sound library folder for media_search/instrument_preset_load (repeatable; default CUBASE_MCP_SOUND_ROOTS or the built-in list).",
    )
    parser.add_argument("--project-output-root", type=Path, help="Existing folder authorized for Save As copies.")
    parser.add_argument(
        "--project-backup-source",
        type=Path,
        help="Specific existing .cpr authorized for background Auto Save snapshot copies beside it.",
    )
    parser.add_argument("--project-id", help="Pin host tools to one verified project session ID.")
    parser.add_argument(
        "--cubase-exe",
        type=Path,
        default=None,
        help="Optional path to the Cubase exe used by cubase_launch (defaults to CUBASE_EXE_PATH or the installed "
             "exe of the --host build).",
    )
    parser.add_argument(
        "--host",
        default="16",
        help="Bind to Cubase 16 (default) or the exact supported four-part version.",
    )
    parser.add_argument(
        "--profile",
        choices=("full", "core", "maintenance"),
        default="full",
        help=f"Tool exposure profile: 'full' (all tools), 'core' ({len(_CORE_PROFILE_TOOLS)} workflow tools) or 'maintenance' (full + in-process UI tools).",
    )
    parser.add_argument(
        "--background-only",
        action="store_true",
        help="Disable plugin_load, audio_import, and the legacy Save As fallback.",
    )
    args = parser.parse_args()

    if not isfinite(args.timeout) or args.timeout <= 0:
        parser.error("--timeout must be finite and positive.")
    if args.project_id is not None and not re.fullmatch(
        r"[1-9][0-9]*\.[1-9][0-9]*\.[1-9a-f][0-9a-f]{0,15}", args.project_id
    ):
        parser.error("--project-id must match <pid>.<thread>.<root_hex> from project_overview.")

    try:
        requested_host = release16.version(args.host)
        mailbox_root, args.state_dir = release16.prepare(args.mailbox, args.state_dir)
    except (ValueError, OSError, RuntimeError) as exc:
        parser.error(str(exc))

    mailbox = NativeMailbox(
        mailbox_root,
        args.timeout,
        journal=RequestJournal(args.state_dir),
        expected_project_id=args.project_id,
        expected_host=requested_host,
    )
    mailbox.requested_host = requested_host
    media = LocalMedia(args.media_root)
    studio = CubaseStudio(
        mailbox,
        media,
        project_output_root=args.project_output_root,
        project_backup_source=args.project_backup_source,
        cubase_exe=args.cubase_exe,
        sound_roots=args.sound_root,
    )
    try:
        return create_server(
            studio,
            background_only=args.background_only,
            profile=args.profile,
        ), studio
    except BaseException:
        media.close()
        raise


def main() -> None:
    instance, studio = configure_instance()
    try:
        instance.run(transport="stdio")
    finally:
        studio.media.close()
