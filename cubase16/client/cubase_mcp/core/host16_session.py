"""R20-C: run the existing tool code against the Cubase 16 bridge.

The facades and adapters are written against the operation grammar of the Cubase 15 bridge. The 16 bridge serves the same
write grammar for the operations it has wired, behind its own ladders, and a handful of 15 context reads in another
form. `Session16` stands between the two: it wraps the ONE real mailbox session of the call and
  * sends a wired operation through the ladder manager (levels, proofs, tokens; core/host16_ladder.py),
  * answers the 15 context reads from the 16 reads (track rows, tick <-> seconds, part bounds, slot selectors),
  * turns "not served on this build" into one refusal with the bridge's own reason and the alternatives, and
  * refuses any other operation before it is sent.
Only facade16.py builds one, and only after the census met a Cubase 16 bridge with a compiled write ladder: no 15
session ever passes through here.
"""
from __future__ import annotations

from contextlib import contextmanager
import copy
from dataclasses import dataclass, field, replace
import json
import re

from . import part_bounds, batch_scope, host16_batch as batches, host16_contract as C, host16_reads as R, host16_outcomes as O
from .host16_audio_edit import OPS as AUDIO_OPS, TOOLS as AUDIO_TOOLS, TREE
from .host16_ladder import Ladder, busy
from .mailbox import BridgeError

COORDINATES = "inspect_project_native_coordinates"
ENDPOINTS = "inspect_midi_part_endpoint_frames"
READ_BATCH = "inspect_project_read_batch"
BINDINGS = "inspect_mixer_automation_parameter_bindings"
PLUGIN_PAGE = "inspect_plugin_parameters"
PLUGIN_VALUES = "inspect_plugin_parameter_values"
NO_TEXTS = ("Cubase 16: this bridge does not read a plug-in's value texts; give normalized (0..1), to (min / max / "
            "default) or steps")
_PARAMETER_INDEX: dict[tuple, dict[int, int]] = {}  # bound instance -> page hints only, never parameter values
_RANGE_TOOL_PROJECTS452: set[tuple[int, str]] = set()  # (pid, project.id) that recently ran Range Tool / Select in Loop


def mark_range_tool452(project) -> None:
    if project is not None and getattr(project, "pid", None) and getattr(project, "id", None):
        if len(_RANGE_TOOL_PROJECTS452) >= 64:
            _RANGE_TOOL_PROJECTS452.clear()
        _RANGE_TOOL_PROJECTS452.add((project.pid, project.id))


def clear_range_tool452(project) -> None:
    if project is not None and getattr(project, "pid", None) and getattr(project, "id", None):
        _RANGE_TOOL_PROJECTS452.discard((project.pid, project.id))


def has_range_tool452(project) -> bool:
    if project is None or not getattr(project, "pid", None) or not getattr(project, "id", None):
        return False
    return (project.pid, project.id) in _RANGE_TOOL_PROJECTS452


SLOT = "inspect_insert_slot_controls"
EXPORT_START = "start_headless_audio_export"
PREVIEW = "preview_channel_automation_points"
# Unscoped R19 lookup hint only. Require independent native lane ownership.
FIRST_PLUGIN_KEY = 0x1069
NO_CLASS_ID = "0" * 32            # the 16 bridge does not read the class ID; the instance token is the identity
SLOT_COUNT = 16
_LANE_SCOPED = re.compile(r"(?:track_id=)([0-9a-f]{1,16})-1(?=:|$)")
_LANE_KEY = re.compile(r"parameter_key=([a-z0-9_]+)")
# Remove raw operation names first. A registry entry is not evidence the single-Undo path is open.
_NOT_ON_16 = frozenset({"transaction", "set_plugin_parameters", "set_instrument_parameter",
                        "inspect_mixconsole_history", "convert_automation_volume_values", "mixer_serial_groups_v1"})
# Names the tool code asks for before it sends automation times as project ticks (the 16 wire takes them).
_TICK_WIRES = frozenset({"read_midi_parts", "edit_midi_part_events", "retain_midi_part_events",
                         "undo_midi_part_events"})


def binding_key(session, project):
    pin = getattr(session, "host_pin", None)
    return (getattr(pin, "serial", None), getattr(pin, "generation", None), project.id, project.build_id)


@dataclass
class Turn:
    """What one routed tool call did."""
    tool: str
    refusal: BridgeError | None = None    # the bridge's named refusal of a write
    mutated: bool = False                 # a write reached Cubase
    plugin_lane: tuple[str, int] | None = None   # (the key the tool code uses, native key) of a plug-in lane call
    lane_binding: object | None = None
    project_id: str | None = None
    pending_receipt: dict | None = None
    adds_points: bool = False             # an automation call whose purpose is new points
    lane_action: str | None = None        # the action of an automation_edit on a plug-in parameter
    plugin_id: str = ""
    parameter_values: bool = False        # a plug-in call that needs the values now (steps / to / delta / display)
    parameter_receipts: list = field(default_factory=list)
    raised: list = field(default_factory=list)
    uncertain_write: tuple[str, dict] | None = None
    volume_values: bool = False
    volume_started: bool = False
    volume_gesture: object | None = None
    parameter_latest: dict = field(default_factory=dict)
    parameter_before: dict = field(default_factory=dict)  # one call, exact instance and ID
    unreadable_rows: set = field(default_factory=set)     # parameter rows the plug-in did not answer for in this call
    legacy_lane_preview: tuple | None = None              # exact owner / lane / frame, bound to this call only
    legacy_plugin_codec: tuple | None = None              # binding, (owner, lane, frame), steps for this edit only
    parts_only: bool = False                               # current track selection is irrelevant to Part-only selection
    layout_selection: bool = False                         # resolve this layout request against Cubase's current tracks
    part_channel336: str | None = None    # part_create only, never shared with the next call

    def hold(self, operation, reply):
        """A missing effect in this call must not trigger another setter, Undo, retain or implicit R/W change."""
        self.mutated = True
        if self.uncertain_write is None:
            self.uncertain_write = (operation, reply)

    def check_write(self):
        if self.uncertain_write is not None:
            op, reply = self.uncertain_write
            raise BridgeError(f"{op} is unconfirmed. No further writes were sent. Do not replay.",
                              outcome="unknown", request_id=reply.get("id"))
        if self.pending_receipt is not None:
            raise BridgeError("A submitted edit awaits review. No further writes were sent.", outcome="unknown")

    def finish(self, out):
        missed = getattr(self, "curve_unchecked", None)
        if missed and isinstance(out, dict):
            out = {**out, "automation_read_unavailable": [{"parameter_id": k, "reason": v} for k, v in missed.items()],
                   "automation_curve_note": "Curve check not possible for these parameters. A drawn curve may override the value."}
        if getattr(self, "sampler_read325", None) and isinstance(out, dict) and self.tool == "plugin_parameters_read":
            cid, count = self.sampler_read325
            out = {**out, "class_id": cid, "channel_class": "sampler", "read_only": True,
                   "static_parameter_edit": False, "static_parameter_edit_trial": False,
                   "parameter_scope": ("no_parameters" if not count else
                                       "exact_id_read_only" if "query_match" in out else "table_read_only"),
                   "parameter_read_hint": ("Read-only Sampler Control parameters. Sample status is unknown."
                                           if count else "The controller reported zero parameters.")}
            if count and getattr(self, "sampler_write329", False):
                from .host16_instrument_values import sampler_hint329
                sampler_hint329(out, True)
        if getattr(self, "instrument_note", None) and isinstance(out, dict):
            out = {**out, "instance_note": self.instrument_note}
        if getattr(self, "data_parameters", None) and isinstance(out, dict) and self.tool != "plugin_parameters_set" and not any(
                isinstance(p, dict) and p.get("data") for p in out.get("parameters") or () if isinstance(out.get("parameters"), list)):
            out = {**out, "data_parameters": list(self.data_parameters.values())}
        if self.unreadable_rows and isinstance(out, dict):
            if isinstance(out.get("unreadable_parameter_rows"), list):
                # Keep the SDK indexes already returned by the shared reader.
                out = {**out, "unreadable_parameter_row_count": len(self.unreadable_rows)}
            else:
                out = {**out, "unreadable_parameter_rows": len(self.unreadable_rows)}
        guard = self.volume_gesture
        if guard is not None and (guard.reports or self.uncertain_write is not None):
            out = dict(out) if isinstance(out, dict) else {"original_result": out}
            out["volume_gesture"] = guard.summary()
            if guard.reports and out.get("status") == "incomplete" and out.get("outcome") == "not_submitted":
                # The batch planner's outcome describes only the interrupted next group.
                out.update(outcome="partially_applied", failed_batch_outcome="not_submitted", do_not_replay=True)
                if out.get("request_id") in (None, "None"):
                    out.pop("request_id", None)
            if guard.open:
                out.update(status="incomplete", outcome="applied_pending", do_not_replay=True,
                           receipt_note="The volume edit was verified. Release is pending or unconfirmed. "
                                        "Do not repeat the edit or issue a compensating Undo.")
        if getattr(self, "priority_refresh", None) and isinstance(out, dict):
            out = {**out, "priority_refresh": self.priority_refresh}
        if getattr(self, "parameter_pages454", None) and isinstance(out, dict):
            out = {**out, "native_parameter_pages": self.parameter_pages454}
        if self.parameter_receipts and isinstance(out, dict):
            out["native_parameter_receipts"] = self.parameter_receipts
            from .host16_param_receipt import annotate
            annotate(out, self.parameter_receipts, self.uncertain_write, self.parameter_latest)
            if self.uncertain_write is None:
                from .host16_parameter_before import explain
                explain(out, self.parameter_receipts[-1])
        if self.uncertain_write is None and isinstance(out,dict) and getattr(self,"rip_details",None):
            return {**out,"render_receipts":self.rip_details}
        if self.uncertain_write is None:
            return out
        op, receipt = self.uncertain_write
        info = dict(out) if isinstance(out, dict) else {"original_result": out}
        if op == PLUGIN_VALUES and receipt.get("post_read_unknown") is True:
            # The setter receipt is still valid. Do not use the later read ID as a write ID.
            info.update(status="incomplete", outcome="unknown", result_unknown=True,
                        uncertain_operation=op, post_read_unknown=True, do_not_replay=True,
                        automatic_retry_allowed=False, retryable=False, error=receipt["error"])
            if receipt.get("active_project_changed") is True:
                info["active_project_changed"] = True
            if receipt.get("id") is not None:
                info["post_read_request_id"] = str(receipt["id"])
            return info
        if info.get("request_id") and str(info["request_id"]) != str(receipt.get("id")):
            info["prior_request_id"] = info["request_id"]
        for key in ("failed_outcome", "edit_outcome", "failed_batch_outcome", "request_outcome"):
            if info.get(key) == "not_submitted":
                info[key] = "unknown"
        if (op == "glue_midi_parts" and receipt.get("glue_submitted") is False
                and type(receipt.get("glue_submit_count")) is int and receipt["glue_submit_count"] == 0
                and receipt.get("ok") is False and receipt.get("submitted") is None
                and receipt.get("result_unknown") is False and receipt.get("do_not_replay") is True
                and receipt.get("host_commit_returned") is False and receipt.get("effect_verified") is False
                and receipt.get("native_cleanup_complete") is True
                and type(receipt.get("selection_mutation_calls")) is int and receipt["selection_mutation_calls"] > 0
                and type(receipt.get("selection_after_setup_matches_initial")) is bool
                and not any(receipt.get(k) for k in ("state_unknown", "session_changed", "execution_unknown",
                                                       "submitted_result_unknown", "receipt_preserved", "unconfirmed"))):
            info.update(status="incomplete", result_unknown=False, glue_submitted=False, glue_submit_count=0,
                        do_not_replay=True, automatic_retry_allowed=False, retryable=False,
                        selection_after_setup_matches_initial=receipt["selection_after_setup_matches_initial"],
                        selection_mutation_calls=receipt["selection_mutation_calls"])
            return info
        info.update(O.unknown(receipt), uncertain_operation=op)
        if self.tool == "plugin_parameters_set" and receipt.get("active_project_changed") is True:
            info["active_project_changed"] = True
        return info


def project16(session, only, extra=()):
    """The active project with the capabilities of the 16 path (what the bridge enables + what is translated here)."""
    project = R.observe_project(session, only)
    caps = (set(only.enabled) | C.NATIVE_15_GRAMMAR | C.EXTENSIONS_16 | _TICK_WIRES | {"inspect_mixer_field_raw", "ui_windows"} | set(extra))   # ui_windows: the window lane, no operation of the main lane
    from .host16_plugin_lane import features
    caps -= _NOT_ON_16
    from . import host16_point_gesture as point_gesture
    caps.difference_update((point_gesture.INLINE_ADD, point_gesture.INLINE_MIXED))
    if "edit_channel_automation_points" in caps:
        caps.update(point_gesture.inline_extensions(only))
    if R.has_bounds_only(only):
        caps.add(part_bounds.OP)
    else:
        caps.discard(part_bounds.OP)
    from .host16_part_geometry import clip_selection
    if clip_selection(only):
        caps.update(("set_project_clip_selection","clip_selection_audio_parts_v1"))
    if features(only).get("modulator_parameters_v1") is True:
        caps.add("modulator_parameters_v1")
    if features(only).get("modulator_parameters_read_v1") is True:
        caps.add("modulator_parameters_read_v1")
    if batches.serves(only, "transaction"):
        caps.add("transaction")
    # PP1 is exclusively a read-only conversion service. Even a display packet cannot opt in to setter probes.
    caps.discard("resolve_plugin_parameter_display")
    # lane_status and lane_rows bind this non-editing receipt command to
    # the very same native gate as the move. It is not a read-chain tool.
    observe = "reconcile_insert_slot_move"
    caps.discard(observe)
    if (features(only).get("insert_slot_move_v1") is True
            and not any(isinstance(r, dict) and r.get("operation") == observe and r.get("enabled") is False
                        for r in (only.status.get("read_chain") or {}).get("operations") or ())):
        caps.add(observe)
    # These PP1 reads require the pinned SDK helper. Do not let a 15-style unit_names
    # lookup trigger a full program scan while reading ordinary parameter pages.
    caps.difference_update(("inspect_plugin_program_lists", "inspect_plugin_state_snapshot"))
    if features(only).get("sdk_values_v1") is True:
        caps.add(PLUGIN_VALUES)
    from .host16_instrument_values import tables
    if features(only).get("instrument") is True or tables(only, write=True):
        caps.add("set_instrument_parameter")
    return replace(project, capabilities=frozenset(caps))


class Session16:
    """See the module text. `real` is the mailbox session; everything not defined here is the real session's."""

    parameter_page454 = True
    part_content16 = True              # core/part_duplicate.py reads and writes a Part's content through host16_part_fill

    def __init__(self, real, only, turn: Turn) -> None:
        self.real, self.only, self.turn = real, only, turn
        self.build52 = False
        self.capabilities = frozenset()
        self._project = None
        self._ladder = None
        self._base = None
        self._coordinate_frame = None
        self._part_selection_frame = None
        self._last_id = 0
        self._queue = None
        self._sending = False
        self.audio = None              # AudioLane of an audio tool call

    def __getattr__(self, name):
        if name in ("real", "only", "turn"):
            raise AttributeError(name)
        return getattr(self.real, name)

    @property
    def timeout(self):
        return self.real.timeout

    @timeout.setter
    def timeout(self, value):
        self.real.timeout = value

    # ---- project (core/host.active_project asks the session type for this name)
    def bound_project16(self):
        if self._project is None:
            self._project = project16(self.real, self.only,
                                      (PLUGIN_VALUES,) if self.turn.parameter_values else ())
            if self.turn.project_id is not None and self._project.id != self.turn.project_id:
                self._project = None
                raise BridgeError("Cubase switched projects during this tool call. Refresh the active project.")
            self.turn.project_id = self._project.id
            if self.turn.tool in AUDIO_TOOLS:      # only an audio tool call sees the audio operations
                from .host16_audio_edit import AudioLane, capabilities
                self.audio = AudioLane(self)
                self._project = replace(self._project, capabilities=(self._project.capabilities | capabilities(self)) - {"transaction"})
            # The underlying mailbox sees the native transaction, never its client-side aliases.
            if hasattr(self.real, "history_project_id"):
                self.real.history_project_id = self._project.id
            self.capabilities = self._project.capabilities
            if self.turn.volume_values and not self.turn.volume_started:
                from .host16_point_gesture import begin
                self.turn.volume_started = True
                try:
                    self.turn.volume_gesture = begin(self)
                except BaseException:
                    self._project = None
                    raise
                if self.turn.volume_gesture is None:
                    self.turn.volume_values = False  # older unadvertised API
            elif self.turn.volume_values and self.turn.volume_gesture is None:
                self._project = None
                raise BridgeError("The volume observation was interrupted. No edit was retried.",
                                  outcome="not_submitted")
        return self._project

    @property
    def project(self):
        return self.bound_project16()

    @property
    def ladder(self) -> Ladder:
        if self._ladder is None:
            self._ladder = Ladder(self.real, self.only, self.project)
        return self._ladder

    def pin_coordinate_frame(self, project, grid, tempo):
        # Parse before the host 15 path gets a mutable frame. A later request,
        # a different turn or a write must never reuse this pair.
        from .cooperation import current
        self._base = None
        self._coordinate_frame = (project, self._last_id, getattr(current(), "refreshes", None),
                                  R.time_base(self.real, project, self.only, frames=(grid, tempo)))

    def time_base(self):
        if self._base is None:
            self._base = R.time_base(self.real, self.project, self.only)
        return self._base

    @property
    def channel_value_rows_cap(self):
        return 512 if self.turn.volume_gesture is not None else None  # host16_automation_write_core::kMaxRows

    # ---- sending
    def _deferral_queue(self, command, writes, record, defer):
        # The same queue used by 15. _dispatch must stay above the native ladder:
        # a 15 channel ID and an unbound plug-in key must never enter the wire.
        return batches.deferral_queue(self, command, writes, record, defer)

    def flush(self):
        if self._queue is not None and self._queue.pending and not self._sending:
            self._queue.flush()
        return self.real.flush() if hasattr(self.real, "flush") else None

    def discard(self, why):
        if self._queue is not None:
            self._queue.discard(why)
        if hasattr(self.real, "discard"):
            self.real.discard(why)

    def call(self, command: str, *, writes: bool = False, checkpoint=None, record=None, defer=None) -> dict:
        if self._coordinate_frame is not None and (writes or checkpoint is not None or
                command.partition(":")[0] != COORDINATES):
            self._coordinate_frame = None
        # The only context read between rows and the 15 Part resolver is the grid in
        # project_reads. A queued write, a selection operation or a checkpoint invalidates it.
        if self._part_selection_frame is not None and (writes or checkpoint is not None or command != R.GRID):
            self._part_selection_frame = None
        if not self._sending:
            queue = self._deferral_queue(command, writes, record, defer)
            if queue is not None:
                if writes:
                    self.turn.check_write()
                if checkpoint is not None:
                    checkpoint()
                return queue.add(command, writes)
            if self._queue is not None and self._queue.pending:
                self._queue.flush()
        return self._dispatch(command, writes=writes, checkpoint=checkpoint)

    def _dispatch(self, command: str, *, writes: bool = False, checkpoint=None) -> dict:
        op, _, rest = command.partition(":")
        if writes and op == EXPORT_START and self.turn.uncertain_write is not None:
            # check_write() would answer "unknown" with the id of that earlier write, and the export adapter hands an
            # unknown start back as a running job. This export was never sent.
            held, reply = self.turn.uncertain_write
            raise BridgeError(f"No export was started: {held} (request {reply.get('id')}) is unconfirmed. Do not replay it.",
                              outcome="not_submitted")
        if writes:
            self.turn.check_write()
        if self.turn.volume_values and (writes or op == PREVIEW):
            self.bound_project16()
            if self.turn.volume_values and writes and op not in (
                    "edit_channel_automation_points", "retain_channel_automation_points"):
                raise BridgeError("The volume gesture does not authorize another write or a recovery command.",
                                  outcome="not_submitted")
        if self.turn.tool in AUDIO_TOOLS and (op == TREE or op in AUDIO_OPS):
            self.bound_project16()
            return self.audio.call(op, command, writes, checkpoint)
        if op in batches.OPS:
            return batches.call(self, command, writes=writes, checkpoint=checkpoint)
        translate = _TRANSLATE.get(op)
        if translate is not None:
            return translate(self, op, rest, command, writes, checkpoint)
        if op == "export_midi_file_headless" and self.turn.tool == "midi_file_io":
            part_features = (self.only.status.get("read_chain") or {}).get("midi_part_features") or {}
            rows = [r for r in self.ladder.table().raw.get("operation_levels") or []
                    if isinstance(r, dict) and r.get("operation") == op]
            if (part_features.get("smf_export") is True and len(rows)==1 and not rows[0].get("refused")
                    and rows[0].get("switch") == "set_write_level" and type(rows[0].get("level")) is int):
                return self.native(command, writes=writes, checkpoint=checkpoint)
            raise self.refused(op, self.ladder.refuse(op, "SMF export has not been qualified for this bridge"), writes)
        if writes and op == "reconcile_insert_slot_move" and self.project.supports(op):
            return self.native(command, writes=True, checkpoint=checkpoint)
        if op in C.NATIVE_15_GRAMMAR or op in self.only.enabled:
            return self.native(command, writes=writes, checkpoint=checkpoint)
        raise self.refused(op, self.ladder.refuse(f"{self.turn.tool} ({op})", f"{op} is not wired on this bridge "
                                                  "build for Cubase 16"), writes)

    def refused(self, op: str, exc: BridgeError, writes: bool) -> BridgeError:
        # Reads are part of the tool code's own fallbacks; the write (or its preview) is what the call was about.
        if (writes or op.startswith("preview_")) and self.turn.refusal is None and not self.turn.mutated:
            self.turn.refusal = exc
        return exc

    def prepare_clip_read449(self, operation, checkpoint, *, clear_range: bool = True):
        self.turn.check_write()
        self._prepare_clip_tool(checkpoint, clear_range=clear_range)
        self._prepared_clip449 = (operation, self.project.id)

    def has_range_tool_active(self) -> bool:
        return has_range_tool452(self.project)

    def _prepare_clip_tool(self, checkpoint, *, clear_range: bool = True):
        """Cubase swaps its clip selection object for a range selection object, and can keep
        an active Range Selection after Range Tool + Select in Loop. Clear any active range
        selection while Range Tool is active, then select the Object Selection arrow.
        Never send the actual edit twice.
        """
        from .host16_project import _window313
        from .host16_timecmd import _Lane, _timer_features
        from ..adapters.ui_ops import command_wire
        if _timer_features(self.only.status).get("command_dispatch_project_v1") is not True:
            return
        project = self.project
        frame, _ = _window313(self.real, self.only, project)
        rows = [r for r in (frame or {}).get("window_observations") or ()
                if isinstance(r, dict) and r.get("root") == project.root and r.get("current_is_arrange") is True]
        if len(rows) != 1:
            return
        row = rows[0]
        range_store = (row.get("store_present") is True and row.get("store_type_matches") is False
                       and row.get("issue") == "store_role_or_observer_mismatch")
        range_dirty = has_range_tool452(project)
        if not range_store and not (clear_range and range_dirty):
            return

        ui_mutated = False

        def run_ui(category: str, command: str, label: str):
            nonlocal ui_mutated
            request = "dispatch_command:" + command_wire(category, command)
            answer = _Lane(self).call(request, writes=True, checkpoint=checkpoint)
            receipt = answer.get("timer_receipt") or {}
            job = receipt.get("command_dispatch_job") or {}
            uncertain = (answer.get("result_unknown") or receipt.get("result_unknown")
                         or self.turn.uncertain_write is not None)
            if not uncertain and (receipt.get("outcome") == "not_submitted" or
                    (answer.get("ok") is False and answer.get("queued") is not True and
                     answer.get("dispatch_attempted") is not True)):
                # Select None is disabled when the range store is empty. No
                # edit was sent. Cubase will check the actual object selection
                # when we select clips. Never ignore a failed or uncertain edit.
                if ((category,command)==("Edit","Select None")
                        and (receipt.get("error") or answer.get("error")) == "command_not_enabled"
                        and not any(data.get("dispatch_attempted") or data.get("recovered_from_archive")
                                    for data in (answer, receipt))):
                    return
                if ui_mutated:
                    self.turn.hold("dispatch_command", dict(answer, result_unknown=True))
                    raise BridgeError(f"Earlier tool/selection change ran, then {label} was refused. No clip command sent.",
                                      outcome="unknown", request_id=answer.get("id"))
                raise BridgeError(f"No clip command sent. Cubase could not run {label}: "
                                  + str(receipt.get("error") or answer.get("error") or "not submitted"),
                                  outcome="not_submitted", request_id=answer.get("id"))
            if (uncertain or receipt.get("dispatch_attempted") is not True
                    or job.get("state") != "returned" or receipt.get("recovered_from_archive")
                    or answer.get("recovered_from_archive")):
                self.turn.hold("dispatch_command", dict(answer, result_unknown=True))
                raise BridgeError(f"{label} not confirmed. No clip command sent.",
                                  outcome="unknown", request_id=answer.get("id"))
            ui_mutated = True
            if type(job.get("native_result")) is not int or job["native_result"] != 0 or receipt.get("error"):
                self.turn.hold("dispatch_command", dict(answer, result_unknown=True))
                raise BridgeError(f"Cubase could not complete {label}. No clip command sent.",
                                  outcome="unknown", request_id=answer.get("id"))
            self.turn.check_write()

        if range_store:
            # While Range Tool is active, Edit|Select None clears the Range Selection
            # cleanly before switching back to Object Selection Tool (only when clear_range=True).
            if clear_range:
                run_ui("Edit", "Select None", "Clear Range Selection")
            run_ui("Tool", "Select Tool", "Object Selection")
            if clear_range:
                clear_range_tool452(project)
        elif clear_range and range_dirty:
            # A previous time_range call may leave a Range Selection behind even after
            # switching back to Object Selection; briefly clear it in Range Tool first.
            run_ui("Tool", "Range Tool", "Range Tool")
            run_ui("Edit", "Select None", "Clear Range Selection")
            run_ui("Tool", "Select Tool", "Object Selection")
            clear_range_tool452(project)
        self._clip_tool_clean452 = project.id
        # The actual command already rechecks the active project, the current
        # selection, the store and every clip ID immediately before the write.

    def native(self, command: str, *, writes: bool = False, checkpoint=None) -> dict:
        op = command.partition(":")[0]
        observation310 = None
        if op == "reconcile_insert_slot_move":
            from .host16_insert_move import _observation310, _verify_observation310
            observation310 = _observation310(self, command, writes, checkpoint)
        elif writes:
            self.turn.check_write()
            if (op in ("set_project_midi_part_selection", "glue_midi_parts")
                    and command.startswith(op + ":clips=1:" + self.project.wire + ":hwnd=0:")):
                ready449 = self.__dict__.pop("_prepared_clip449", None)
                if ready449 != (op, self.project.id):
                    self._prepare_clip_tool(checkpoint)
                self._clip_tool_clean452 = self.project.id
            elif op in ("duplicate_shared_midi_part", "make_midi_part_independent"):
                ready449 = self.__dict__.pop("_prepared_clip449", None)
                clean452 = getattr(self, "_clip_tool_clean452", None) == self.project.id and not has_range_tool452(self.project)
                if not clean452 and (ready449 is None or ready449[1] != self.project.id):
                    # Only switch back to Object Selection if Range Tool is active;
                    # never call Edit|Select None here after target selection was already established.
                    self._prepare_clip_tool(checkpoint, clear_range=False)
            if op in ("move_insert_slot_to_empty", "reorder_insert_slot", "retain_insert_slot_move"):
                self.turn.rack_command310 = command
        ladder = self.ladder
        ladder.proofs["automation_preview_passed"] = lambda: self._preview_proof(command)
        try:
            reply = ladder.run(command, writes=writes, checkpoint=checkpoint)
        except BridgeError as exc:
            if getattr(exc, "outcome", None) == "not_submitted":
                self.refused(op, exc, writes)
            elif writes:
                self.turn.hold(op, {"id": exc.request_id, "error": str(exc), "result_unknown": True})
            raise
        except ValueError as exc:            # PreWriteRefusal: the mailbox words a refused first write itself
            reply = getattr(exc, "reply", None)
            if not isinstance(reply, dict):
                raise
            if not C.executed(reply) and reply.get("error") != "host_busy" and C.cause_of(reply) is None:
                raise
        if observation310 is not None:
            _verify_observation310(self, observation310, reply)
        # Preserve the first actual Play observation, including a settle poll.
        # Never substitute a later meter reading as evidence of who started Play.
        if (op in ("set_transport_playback", "inspect_transport_playback")
                and getattr(self.turn,"meter_starting",False) and reply.get("target")=="play"
                and isinstance(reply.get("after"),dict) and reply["after"].get("playing") is True
                and self.turn.meter_start_frame is None):
            self.turn.meter_start_frame = reply
        if op in (R.GRID, R.TEMPO) and self._project is not None and reply.get("ok") is True:
            from .host16_context import _bound, _missing
            if not _bound(self._project, reply):
                _missing(self, reply)
        self._last_id = reply.get("id") or self._last_id
        # host_minimal_service.inc adds trial:true outside mrefuse's exact body.
        # Only a read-only inventory may interpret it as channel-local evidence.
        # Keep the original frame intact for diagnostics and all mutation paths.
        if (not writes and self.turn.tool in ("plugins_read_slots", "sidechain_read", "sidechain_connect")
                and op in (SLOT,"inspect_insert_slot_order")
                and type(reply) is dict and type(reply.get("trial")) is bool and reply.get("ok") is False
                and self.only.status.get("trial", reply["trial"]) is reply["trial"]):
            from .host16_insert_identity import _inventory_refused
            body={k:v for k,v in reply.items() if k!="trial"}
            if _inventory_refused(self.project,body):
                reply=body
        if reply.get("error") == "host_busy" and not C.executed(reply):
            raise self.refused(op, busy(reply, self.only), writes)
        if C.cause_of(reply) is not None:
            if not writes and op == "inspect_master_loudness_h3" and self.turn.tool == "mixer_meters_read":
                # The generic "unconfirmed" capability test drops the original
                # refusal. Keep only this precise frame for the meter parser.
                from .host16_loudness import _denied_controller459
                if _denied_controller459(reply, self.project):
                    return reply
            if not writes and op == R.LANE and self.turn.tool in ("mixer_edit", "mixer_send_edit"):
                from .host16_mixer import _stock_lane_gap204
                if _stock_lane_gap204(reply):
                    return reply  # Mixer.curve will verify project, track and key before any fallback.
            # Keep this failed switch read intact only for the read-only slot inventory.
            if not writes and op == SLOT and self.turn.tool in ("plugins_read_slots", "sidechain_read", "sidechain_connect"):
                from .host16_insert_identity import control_refusal, inventory_class_refusal
                if (control_refusal(self.project, command, reply)
                        or inventory_class_refusal(self.project, command, reply)):
                    return reply
            raise self.refused(op, ladder.refuse_reply(f"{self.turn.tool} ({op})", reply), writes)
        if writes and op in ("start_render_in_place","undo_render_in_place","retain_render_in_place"):
            if not hasattr(self.turn,"rip_details"):
                self.turn.rip_details = {}
            self.turn.rip_details[op] = {k:reply[k] for k in (
                "id","receipt","native_undo_called","native_undo_returned","undo_submitted",
                "result_unknown","receipt_released","track_event_undo_verified","history_mutated",
                "product_event_and_pool_clip_read_back","source_event_mute_read_back","source_track_present",
                "previous_receipt_released","result_retained","history_entry","project_touched",
                "write_level_consumed","host_calls_this_request","error") if k in reply}
        if writes and (C.executed(reply) or reply.get("Submit_called") is True or reply.get("changed") is True):
            self.turn.mutated = True
            from .host16_receipts import pending, conflicting_edit
            if conflicting_edit(op, reply):
                # Both a compensating Undo and a deferred Retain would name
                # another edit. Preserve both IDs without sending either one.
                message = (f"Cubase submitted {op} (request {reply.get('id')}) but named edit "
                           f"{reply.get('mutation_request_id')}. No follow-up sent. Check the actual state.")
                self.turn.hold(op, {**reply, "error": message, "result_unknown": True})
                raise BridgeError(message, outcome="unknown", request_id=reply.get("id"))
            self.turn.pending_receipt = pending(self.project, op, reply) or self.turn.pending_receipt
            if self.turn.pending_receipt is None and op not in ("undo_16_track_command", "undo_mixconsole_step", "redo_mixconsole_step"):
                if O.uncertain(reply) or batches.disputed_lane(op, reply):
                    self.turn.hold(op, reply)
        return reply

    def _preview_proof(self, command: str) -> None:
        """The bridge raises its automation level after a passed preview in this project; the preview is a read of the
        same lane this call edits."""
        scope = re.search(r"expected_pid=\d+:expected_root=[0-9a-f]+:track_id=[0-9a-f]+:parameter_key=[a-z0-9_]+",
                          command)
        if scope is None:
            raise self.ladder.refuse(self.turn.tool, "the bridge first needs a passed preview of an automation lane")
        suffix = self.turn.lane_binding.suffix if self.turn.lane_binding else ""
        reply = self.real.call(f"{PREVIEW}:{scope[0]}{suffix}")
        if self.turn.lane_binding and isinstance(reply, dict):
            self.turn.lane_binding.verify_lane(reply)
            if getattr(self.turn, "legacy_plugin_codec", None):
                from .host16_automation_rows import legacy_codec
                legacy_codec(self.turn, PREVIEW, command, reply, proof=True)
        if not isinstance(reply, dict) or reply.get("ok") is not True:
            raise self.ladder.refuse(self.turn.tool, f"{PREVIEW}: {(reply or {}).get('error') or 'no reply'}",
                                     resolver=C.resolver_of(reply or {}))

    # ---- 15 context reads answered from 16 reads
    def _coordinates(self, op, rest, command, writes, checkpoint):
        from .host16_context import verify_row_scope
        from .cooperation import current
        frame, self._coordinate_frame = self._coordinate_frame, None
        project = self.project
        verify_row_scope(self, command)
        values = rest.partition("values=")[2].split(",")
        if (frame is not None and frame[0] is project and frame[1] == self._last_id and
                frame[2] == getattr(current(), "refreshes", None) and not writes and checkpoint is None):
            _, tempo, why = frame[3]
        else:
            _, tempo, why = self.time_base()
        if tempo is None:
            raise BridgeError(f"{self.only.label}: project ticks and seconds cannot be converted on this host now "
                              f"({why.get('seconds') or 'no tempo map'}). Nothing was sent.", outcome="not_submitted")
        rows = []
        for text in values:
            if text.startswith("s"):
                seconds = float(text[1:])
                tick = R._tick(tempo.seconds_to_tick(seconds))
                if isinstance(tick, float) and abs(tick - round(tick)) < 1e-6:
                    tick = round(tick)
                actual = float(tempo.tick_to_seconds(tick))
                extra = {"input_kind": "seconds", "requested_seconds": seconds, "seconds_roundtrip_delta": actual - seconds}
            else:
                tick = float(text) if "." in text or "e" in text else int(text)
                actual, extra = float(tempo.tick_to_seconds(tick)), {"input_kind": "native"}
            rows.append({"ok": True, "requested_native": tick, "native_absolute_coordinate": tick,
                         "returned_native_absolute": tick, "native_roundtrip_exact": True, "project_seconds": actual,
                         **extra})
        return {"id": 0, "ok": True, "read_only": True, "expected_root": project.root,
                "coordinate_space": "project_absolute", "anchor_unchanged": True, "tempo_frame_unchanged": True,
                "current_project_unchanged": True, "history_unchanged": True, "results": rows,
                "mapper_binding": {"map_interface": "16", "project_root": project.root}}

    def tree(self) -> dict:
        return R.read_tree(self.real, self.project, self.only)

    @staticmethod
    def _picked(node):
        return (node["event_ref"], node.get("native_primary_ref"), node.get("parent_event_ref"),
                tuple(node.get("event_path") or ()))

    def consume_part_selection(self, project, parts, target):
        """Consume the two-pass selection once, only for the immediately related resolver."""
        from .cooperation import current
        observed, self._part_selection_frame = self._part_selection_frame, None
        if observed is None or target is not None or not parts:
            return target
        pid, refreshes, size, picked = observed
        if (project.id != pid or len(parts) != size or refreshes != getattr(current(), "refreshes", None)
                or any(type(p.node.get("part_selected")) is not bool for p in parts)
                or tuple(self._picked(p.node) for p in parts if p.node["part_selected"]) != picked):
            return None  # choose_part reads the current selection again
        if len(picked) != 1:
            raise BridgeError("Select exactly one MIDI part in the Project window, or pass a part ID "
                              "from arrangement_read or part_create.", outcome="not_submitted")
        return f"{project.id}.{picked[0][0]}"

    def _select_clips16(self, op, rest, command, writes, checkpoint):
        if (not writes or self.turn.tool not in ("project_select", "part_edit") or not self.project.supports(op)
                or not rest.startswith(self.project.wire+":hwnd=0:")):
            raise BridgeError("No scoped Project clip selection on this bridge.", outcome="not_submitted")
        return self.native("set_project_midi_part_selection:clips=1:"+rest, writes=True, checkpoint=checkpoint)

    def _track_rows(self, op, rest, command, writes, checkpoint):
        from .host16_context import row_tree, verify_row_scope
        verify_row_scope(self, command)
        if ((self.turn.tool in ("project_select", "track_organize(move_to_new_stack)") or self.turn.layout_selection)
                and not self.turn.parts_only and R.SELECTION in self.only.enabled):
            from .host16_track_view import _native_selection
            rows = _native_selection(self)
            if rows is not None:
                return rows
        return self._rows_of(row_tree(self))

    def layer_part_target16(self, row):
        # Called only after the shared identity, class and selection checks.
        # Do not add duplicate names to an old bridge, colour the wrong
        # target, or grant any other class by its display text.
        family = row.get("native_class_family")
        entry = R._LAYER_MIDI16.get(family) if isinstance(family,str) else None
        if (not entry or row.get("native_concrete_class") != entry[0]
                or R._SPECIAL_TRACKS16.get(str(row.get("native_class_rva"))) != entry):
            return False
        chain = (self.only.status or {}).get("read_chain") or {}
        features = chain.get("project_features") or {}
        if features.get(entry[1]+"_midi_part_v1") is not True:
            raise BridgeError(f"{entry[1]}_midi_part_creation_unconfirmed_on_build")
        return True

    def project_reads16(self, project, operations):
        from .host16_context import read
        return read(self, project, operations)[0]

    def _rows_of(self, tree):
        if self.turn.tool in ("part_edit", "part_duplicate", "midi_file_io"):
            from .cooperation import current
            parts = R._midi_parts(tree, self.project)[1]
            picked = R._selection_from_tree(tree, parts)
            self._part_selection_frame = (None if picked is None else
                (self.project.id, getattr(current(), "refreshes", None), len(parts), tuple(map(self._picked, picked))))
        if self.turn.tool in ("part_create", "part_duplicate", "midi_compose", "midi_add_notes"):
            from .host16_part_create import rows
            return rows(self, tree)
        selected = [n.get("event_ref") for n in tree["nodes"] if isinstance(n, dict) and n.get("selected") is True
                    and n.get("formal_track_compatible") is True]
        return {**tree, "tree": tree["nodes"], "selected_track_refs": tree.get("selected_track_refs", selected),
                "selected_set_complete": tree.get("selected_set_complete", False)}

    def _read_batch(self, op, rest, command, writes, checkpoint):
        from .host16_context import verify_row_scope
        verify_row_scope(self, command)
        wires = [bytes.fromhex(h).decode("ascii") for h in rest.partition("requests=")[2].split(",") if h]
        from .host16_context import read
        results, envelope = read(self, self.project, tuple(wires))
        replies = [{"operation": w, "native_reply_json": json.dumps(result)}
                   for w,result in zip(wires,results)]
        return {"id": envelope["id"] if envelope else None, "ok": True, "replies": replies,
                "requested_count": len(wires), "captured_count": len(wires),
                "batch_capture_complete": True,
                "same_project_and_history_verified": True if envelope else None,
                "observation": "one_native_frame" if envelope else "individual_reads"}

    def _part_bounds(self, op, rest, command, writes, checkpoint):
        project = self.project
        scope, marker, targets = rest.partition(":targets=")
        items = targets.split(";")
        if (writes or not marker or scope != project.wire or not project.supports(part_bounds.OP)
                or any(not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}@[0-9]+(?:\.[0-9]+)+", item) for item in items)):
            raise BridgeError("The Part bounds request does not match the current host, project or targets.",
                              outcome="not_submitted")
        refs, paths = zip(*(pair.split("@") for pair in items))
        reply = R.read_bounds_only(self.real, self.only, project, list(refs), paths)
        rows = []
        for entry in reply["parts"]:
            ref = entry["part_id"]
            ticks = R._bounds(entry) if entry.get("ok") is True else None
            if ticks is None or not all(R._num(t) for t in ticks.values()):
                raise BridgeError(f"Could not resolve {project.id}.{ref}: " +
                                  str(entry.get("error") or "invalid MIDI Part bounds"),
                                  request_id=reply.get("id"), outcome="not_submitted")
            times = entry["bounds"]
            origin = entry.get("origin")
            base = entry.get("time_base")
            rows.append({"id": ref, "path": entry["part_path"],
                         "start": times["start"].get("seconds"), "end": times["end"].get("seconds"),
                         "origin": origin.get("seconds") if isinstance(origin, dict) else None,
                         "origin_tick": origin.get("tick") if isinstance(origin, dict) else None,
                         "start_tick": ticks["project_start_tick"], "end_tick": ticks["project_end_tick"],
                         "time_base": base.get("value") if isinstance(base, dict) else None})
        return {**reply, "parts": rows}

    def _endpoints(self, op, rest, command, writes, checkpoint):
        path = re.search(r"part_paths=([0-9.]+)", rest)
        node = next((n for n in self.tree()["nodes"] if isinstance(n, dict) and path
                     and ".".join(map(str, n.get("event_path") or [])) == path[1]), None)
        if node is None:
            return {"id": 0, "ok": False, "error": "part_path_not_found"}
        ref = node["event_ref"]
        if R.has_bounds_only(self.only):
            bounds_reply = R.read_bounds_only(self.real, self.only, self.project, [ref], [path[1]])
            entry = bounds_reply["parts"][0]
            if entry.get("ok") is not True or not R._num((entry.get("origin") or {}).get("tick")):
                return {"id": bounds_reply.get("id"), "ok": False,
                        "error": entry.get("error") or "part_bounds_not_readable"}
        else:
            entry, _, _ = R._part_entry(R.read_parts(self.real, [ref], self.only), ref, self.only)
        bounds = R._bounds(entry)
        _, tempo, why = self.time_base()
        if bounds is None or tempo is None:
            return {"id": 0, "ok": False, "error": why.get("seconds") or "part_bounds_not_readable"}

        def side(tick):
            return {"native_inverse_scalar": {"value": float(tempo.tick_to_seconds(tick))}, "project_tick": tick}
        return {"id": 0, "ok": True, "parts": [{"part_id": ref, "part_path": path[1],
                                                "Part_start": side(bounds["project_start_tick"]),
                                                "Part_end": side(bounds["project_end_tick"]),
                                                "formal_content_origin_scalar": {"value": float(tempo.tick_to_seconds(entry["origin"]["tick"]))}}]}

    # ---- automation: the tool code addresses a lane by mixer channel, the 16 wire by track
    def discrete_plugin_lane(self, key, preview):
        from .host16_automation_rows import legacy_discrete
        return legacy_discrete(self.turn, key, preview)

    def _lane(self, op, rest, command, writes, checkpoint):
        wire = _LANE_SCOPED.sub(r"track_id=\1", command)
        alias = self.turn.plugin_lane
        if alias is not None:
            wire = _LANE_KEY.sub(lambda m: f"parameter_key=native_{alias[1]}" if m[1] == alias[0] else m[0], wire)
            wire = wire.replace("value_unit=pan_normalized", "value_unit=SDK_normalized")
        binding = self.turn.lane_binding
        if binding is not None:
            key = f"parameter_key=native_{binding.key}"
            pid, _, root = binding.project_id.split(".")
            required = {f"expected_pid={pid}", f"expected_root={root}", f"track_id={binding.track}", key}
            scoped = [p for p in wire.split(":") if p.startswith((
                "expected_pid=", "expected_root=", "track_id=", "parameter_key=", "owner_node=", "owner_controller="))]
            if len(scoped) != len(required) or set(scoped) != required:
                raise BridgeError("The automation target changed during the edit.")
            if binding.suffix:
                wire = wire.replace(key, key + binding.suffix, 1)
            elif op == "ensure_channel_automation_lane":
                raise self.ladder.refuse("creating a plug-in automation lane",
                                         "plugin_lane_create_relative_identifier_unresolved_on_16")
            elif op == PREVIEW:
                self.turn.legacy_lane_preview = None
            elif op.startswith("edit_"):
                # A legacy slot recheck by itself never proves that the lane
                # belongs to that slot. Require the exact owner-bound preview
                # supplying this edit's three native compare tokens as well.
                stamp = tuple(p for p in wire.split(":") if p.startswith(
                    ("expected_owner=", "expected_lane=", "expected_frame=")))
                if self.turn.legacy_lane_preview != (binding, stamp):
                    raise BridgeError("No verified plug-in preview matches this lane and frame. "
                                      "Read the lane on the current plug-in.")
                binding.recheck(self)
        guarded = self.turn.volume_gesture
        if guarded is None and writes and op == "edit_channel_automation_points" and "~" in wire:
            # A deferred 15 transaction may be translated without a Rows gesture.
            from . import host16_point_gesture as point_gesture
            from .host16_automation_rows import _parse_rows
            try:
                point_gesture.require_inline(self.only, _parse_rows(wire.partition(":edits=")[2].partition(":")[0]))
            except (ValueError, TypeError, ArithmeticError) as exc:
                raise BridgeError(str(exc), outcome="not_submitted") from exc
        if guarded is not None and (writes or op == PREVIEW):
            try:
                # Point values already carry native ticks and their independently verified clock, if any.
                # A tempo read here would intervene between the edit and release and could fail after commit.
                return dict(guarded.dispatch(self, op, wire, writes, checkpoint))
            except BridgeError as exc:
                raise self.refused(op, exc, writes)
        else:
            reply = dict(self.native(wire, writes=writes, checkpoint=checkpoint))
        if binding and op in (PREVIEW, "inspect_channel_automation_lane"):
            proved = binding.verify_lane(reply)
            if op == PREVIEW and not binding.scoped and proved:
                snap = reply.get("snapshot")
                keys = ("owner", "lane", "frame")
                if (not isinstance(snap, dict) or any(not isinstance(snap.get(k), str)
                        or not re.fullmatch(r"[0-9a-fA-F]{1,16}", snap[k]) or not int(snap[k], 16) for k in keys)):
                    raise BridgeError("The plug-in preview lacks the native owner, lane or frame token.",
                                      request_id=reply.get("id"))
                self.turn.legacy_lane_preview = binding, tuple(f"expected_{k}={snap[k]}" for k in keys)
        elif binding:
            try:
                binding.verify_effect_owner(reply)
            except BridgeError as exc:
                if writes and exc.outcome == "unknown":
                    self.turn.hold(op, {**reply, "error": str(exc)})
                raise
        if writes and self.turn.uncertain_write is not None:
            raise BridgeError(f"{op} is unconfirmed. Inspect this lane. Do not replay.", outcome="unknown",
                              request_id=reply.get("id"))
        if binding and alias and op in (PREVIEW, "edit_channel_automation_points", "edit_channel_automation_curve"):
            from .host16_automation_rows import legacy_codec
            reply = legacy_codec(self.turn, op, wire, reply)
        if alias is not None:
            if reply.get("parameter_key") == f"native_{alias[1]}":
                reply["parameter_key"] = alias[0]
            if reply.get("value_unit") == "SDK_normalized":
                reply["value_unit"] = "pan_normalized"
        timed = [frame for frame in (reply, reply.get("snapshot"), reply.get("before"), reply.get("after"))
                 if isinstance(frame, dict) and isinstance(frame.get("points"), list) and frame["points"]
                 and R.missing_automation_seconds(reply, frame)]
        if timed:
            tempo = self.time_base()[1]
            for frame in timed:
                for p in frame["points"]:
                    self._point_time(p, tempo)
        return reply

    def _ensure_lane(self, op, rest, command, writes, checkpoint):
        """A lane made only to receive new points is taken back when this build cannot add points: the call then left
        nothing behind. (Whether points can be added is said by the preview, and a preview needs the lane.)"""
        reply = self._lane(op, rest, command, writes, checkpoint)
        if not self.turn.adds_points or reply.get("mutation_submitted") is not True or not reply.get("receipt"):
            return reply
        scope = _LANE_SCOPED.sub(r"track_id=\1", rest)
        if self.turn.lane_binding:
            binding = self.turn.lane_binding
            scope = _LANE_KEY.sub(lambda m: f"parameter_key=native_{binding.key}{binding.suffix}", scope)
        wired = self.native(f"{PREVIEW}:{scope}").get("wired_on_build")
        if not isinstance(wired, dict) or wired.get("add") is not False:
            return reply
        undone = self.native(f"undo_channel_automation_lane:{scope}:receipt={reply['receipt']}", writes=True)
        if undone.get("ok") is not True:
            return reply                      # the tool code goes on and reports the lane and the refusal
        self.turn.mutated = False
        raise self.refused(op, self.ladder.refuse(f"{self.turn.tool} (new automation points)",
                                                  str(wired.get("add_reason") or "adding points is not wired")), True)

    @staticmethod
    def _point_time(p, tempo) -> None:
        """Fill a missing legacy timestamp. Never override a native coordinate, including sub-tick linear starts."""
        tick = p.get("project_tick") if isinstance(p, dict) else None
        if tempo is not None and R._num(tick) and tick >= 0 and not R._num(p.get("context_scalar_time")):
            p["context_scalar_time"] = float(tempo.tick_to_seconds(tick))

    # ---- parts
    def _preview_delete(self, op, rest, command, writes, checkpoint):
        """Use the requested policy in the very plan that binds the delete. A previous read cannot authorize a broader deletion."""
        reply = self.native(command, writes=writes, checkpoint=checkpoint)
        if reply.get("ok") is not True:
            return reply
        policy = rest.partition("content_policy=")[2].partition(":")[0]
        message = None
        if "content_policy" in reply and reply.get("content_policy") != policy:
            message = "Cubase returned a deletion plan for a different content policy."
        elif (policy == "empty_only" and reply.get("content_policy") != policy
              and ((self.only.status.get("read_chain") or {}).get("midi_part_features") or {}).get("empty_only") is not True):
            message = "This bridge did not confirm empty-only deletion. No Parts were deleted."
        if "targets" in reply:
            asked = [v.partition("@") for v in rest.partition("targets=")[2].split(";")]
            seen = reply.get("targets")
            if (not isinstance(seen, list) or len(seen) != len(asked)
                    or any(not isinstance(t, dict) or not isinstance(t.get("part_id"), str) for t in seen)
                    or sorted(t["part_id"] for t in seen) != sorted(ref for ref, _, _ in asked)):
                message = "Cubase returned a deletion plan for different Parts."
            elif policy == "empty_only" and any("stored_child_count" in t and
                    (type(t["stored_child_count"]) is not int or t["stored_child_count"] != 0) for t in seen):
                message = "nonempty_Part_requires_explicit_include_contents"
        if message:
            return {"ok": False, "id": reply.get("id"), "error": message, "submitted": False}
        return reply

    def _part_geometry(self, op, rest, command, writes, checkpoint):
        reply = dict(self.native(command, writes=writes, checkpoint=checkpoint))
        targets = reply.get("targets")
        if isinstance(targets, list) and len(targets) == 1 and isinstance(targets[0], dict):
            from .host16_part_geometry import accepted
            reply = accepted(reply)
        return reply

    # ---- plug-ins
    def _mixer_frame(self, op, rest, command, writes, checkpoint):
        reply = dict(self.native(command))
        reply["active_root"] = str(reply.get("active_root") or "").lower().removeprefix("0x")
        return reply

    def _plugin_slot(self, section, index):
        from .host16_plugin_lane import features
        if section == "Inserts" and 0 <= index < SLOT_COUNT:
            return index
        # host16_plugin_param_core.hpp parseSlot accepts the literal strip0..strip5.
        # Keep writes with channel_strip_edit. A bare number is ALWAYS an Insert.
        if (section == "Strips" and type(index) is int and 0 <= index < 6
                and features(self.only).get("channel_strip_read_v1") is True):
            if self.turn.tool == "automation_edit":
                # This admits only the SDK proof for the turn's own slot.
                # The normal automation writer retains the track, key and
                # node/controller proof through preview and commit.
                from .host16_plugin_lane import strip_keyed
                from ..facade import _PLUGIN_ID_RE
                parsed = _PLUGIN_ID_RE.fullmatch(self.turn.plugin_id or "")
                if (parsed and parsed["kind"]=="strip" and parsed["slot"]==str(index)
                        and parsed["ch"].startswith(self.project.id+".") and strip_keyed(self.only)):
                    return f"strip{index}"
            if self.turn.tool in ("plugin_parameters_read", "automation_read"):
                return f"strip{index}"
            raise self.ladder.refuse(self.turn.tool, "strip_controller_scope_unavailable")
        if section == "Modulators" and (type(index) is not int or not 0 <= index < SLOT_COUNT):
            raise self.ladder.refuse(f"{self.turn.tool} of a track modulator", "invalid_plugin_slot")
        if section == "Modulators" and features(self.only).get("modulator_parameters_v1") is True:
            return f"modulator{index}"
        if section == "Modulators" and features(self.only).get("modulator_parameters_read_v1") is True:
            if self.turn.tool in ("plugin_parameters_read", "automation_read", "mixer_edit", "plugin_slot_control"):      # mixer_edit only looks up a title, plugin_slot_control only reads the state
                return f"modulator{index}"
            raise self.ladder.refuse(f"{self.turn.tool} of a track modulator", "modulator_parameters_not_observed_on_16")
        if section == "Instrument" and index == 0:
            if features(self.only).get("instrument") is True:
                return "instrument"
            raise self.ladder.refuse(f"{self.turn.tool} of an instrument",
                                     "instrument_slot_observation_pending_for_channel_class")
        raise self.ladder.refuse(f"{self.turn.tool} of a {section} slot", "unsupported plug-in slot")

    # The PP1 display reader requires each explicitly requested ID to
    # have one declaration. Keep all usable displays on a mixed page.
    skip_duplicate_formatter310 = True

    def _bindings(self, op, rest, command, writes, checkpoint):
        """A plug-in parameter page (15: mixer parameter bindings)."""
        native, _, args = rest.partition(":")
        f = dict(p.partition("=")[::2] for p in args.split(":"))
        slot, offset, limit = int(f["slot"]), int(f.get("offset") or 0), int(f.get("limit") or 64)
        section = f.get("section")
        from .host16_instrument_values import tables, metadata
        if (section == "Instrument" and self.turn.tool in ("plugin_parameters_read", "plugin_parameters_set")
                and tables(self.only)):
            if (writes or slot != 0 or args != f"section=Instrument:slot=0:child=0:offset={offset}:limit={limit}:metadata_only=1"):
                raise BridgeError("Expected one ordinary instrument SDK page.", outcome="not_submitted")
            wire_slot = "instrument"
            reply = metadata(self, native, offset, min(limit, 256))
        else:
            wire_slot = self._plugin_slot(section, slot)
            reply, _ = self._parameter_page(native, wire_slot, offset, min(limit, 256))
        if reply.get("ok") is not True:
            return reply
        ctl = reply.get("controller") if isinstance(reply.get("controller"), dict) else {}
        self._check_parameter_page(reply, native, wire_slot)
        count = ctl.get("parameter_count")
        rows, gaps, blocks = [], [], {}
        from . import parameter_data
        from .host16_modulator_data import mark
        for i, p in enumerate(mark(self, self.turn.plugin_id, ctl.get("parameters") or [])):
            if isinstance(p, dict) and p.get("index") == offset + i and type(p.get("id")) is int and (
                    p.get("value_why") == parameter_data.ERROR or parameter_data.is_data(p.get("normalized"))):
                parameter_data.note(self.turn, self.turn.plugin_id, p, p.get("data_why") or parameter_data.WHY)
                blocks[offset + i] = {"sdk_index": offset + i, "parameter_id": p["id"], "title": p.get("title")}
                gaps.append(offset + i)          # no number for the shared code; the reply names it as data
                continue
            if (isinstance(p, dict) and p.get("index") == offset + i and type(p.get("id")) is int
                    and not p.get("skipped") and type(p.get("normalized")) in (int, float) and 0 <= p["normalized"] <= 1):
                parameter_data.numeric(self.turn, self.turn.plugin_id, p["id"], p["normalized"])
            if (isinstance(p, dict) and p.get("index") == offset + i
                    and (p.get("skipped") or type(p.get("id")) is int and p.get("normalized") is None)):
                gaps.append(offset + i)
                continue
            if not isinstance(p, dict) or p.get("skipped") or type(p.get("id")) is not int:
                p = p if isinstance(p, dict) else {}
                raise self.ladder.refuse(f"parameter page {offset} of this plug-in",
                                         f"the plug-in's controller did not describe parameter {p.get('index', offset + i)} "
                                         f"({p.get('skipped') or 'no ID'})")
            rows.append({"sdk_index": p.get("index"), "parameter_id": p["id"], "title": p.get("title"),
                         "title_complete": True, "units": p.get("units") or "", "units_complete": True,
                         "step_count": p.get("step_count"), "normalized": p.get("normalized"),
                         "default_normalized": p.get("default_normalized"), "can_automate": p.get("can_automate") is True,
                         "read_only": p.get("read_only") is True, "hidden": p.get("hidden") is True,
                         "unit_id": p.get("unit_id"), "published_parameter_readable": True})
            if p.get("normalized_source") == "shared_controller_id":
                rows[-1].update(normalized_source=p["normalized_source"],
                                normalized_source_index=p["normalized_source_index"])
        project = self.project
        self.turn.unreadable_rows.update(set(gaps) - set(blocks))
        return {"id": reply.get("id"), "ok": True, "section": section, "slot": slot, "child": 0, "unreadable_rows": gaps, "data_rows": list(blocks.values()),
                "read_only_project": True, "metadata_only": True, "controlled_page_state_unchanged": True,
                "project_root_unchanged": True, "reported_parameter_count": count, "offset": offset,
                "has_more": type(count) is int and offset + len(rows) + len(gaps) < count, "parameters": rows,
                "context": {"pid": project.pid, "project_root_token": project.root, "track_id": native,
                            "section": section, "slot": slot, "child": 0,
                            "controller_source": reply.get("controller_source"),
                            "controller_wrapper": reply.get("controller_wrapper"),
                            "plugin_kind": reply.get("plugin_kind"),
                            "same_instance_verified": reply.get("same_instance_verified"),
                            "node_identity_token": reply.get("node_identity_token"),
                            "controller_identity_token": reply.get("controller_identity_token"),
                            "reported_parameter_count": count}}

    def _check_parameter_page(self, reply, native, slot):
        if not self.turn.plugin_id or reply.get("ok") is not True:
            return
        kind, index = ("instrument", 0) if slot == "instrument" else ("insert", slot)
        if isinstance(slot, str) and slot.startswith("strip"):
            kind, index = "strip", int(slot[5:])
            # inspect_plugin_parameters accepts a channel serial and stripN. Never
            # infer a strip from a matching index or the prior selection alone.
            if (reply.get("operation") != PLUGIN_PAGE or reply.get("read_only") is not True
                    or reply.get("same_instance_verified") is not True
                    or reply.get("plugin_kind") != kind or reply.get("section", "Strips") != "Strips"
                    or type(reply.get("slot_index")) is not int or reply["slot_index"] != index
                    or reply.get("active_root") != self.project.root
                    or reply.get("channel_serial") != int(native.rpartition("-")[2])
                    or reply.get("channel_epoch", native.partition("-")[0]) != native.partition("-")[0]):
                raise BridgeError("The Channel Strip page changed. Refresh channel_strip_read.", outcome="not_submitted")
        elif isinstance(slot, str) and slot.startswith("modulator"):
            kind, index = "modulator", int(slot[9:])
        node, ctl = reply.get("node_identity_token"), reply.get("controller_identity_token")
        expected = f"{self.project.id}.{native}.{kind}.{index}.{node}.{ctl}"
        if (not node or not ctl or expected != self.turn.plugin_id
                or reply.get("pid") not in (None, self.project.pid)
                or reply.get("thread") not in (None, self.project.thread)
                or reply.get("active_root") not in (None, self.project.root)
                or reply.get("plugin_kind", kind) != kind or reply.get("same_instance_verified") is False
                or kind == "instrument" and not instrument_page(reply)
                or reply.get("channel_serial") not in (None, int(native.rpartition("-")[2]))
                or (kind == "insert" and reply.get("slot_index") not in (None, slot))
                or kind == "modulator" and (reply.get("plugin_kind") != kind
                    or type(reply.get("slot_index")) is not int or reply["slot_index"] != index
                    or reply.get("channel_epoch", native.partition("-")[0]) != native.partition("-")[0]
                    or reply.get("section", "Modulators") != "Modulators")):
            raise BridgeError("The plug-in or project changed while paging parameters. Refresh plugins_read_slots.")
        from .host16_named import check_class
        check_class(expected,reply)

    def _parameter_page(self, native: str, slot: int | str, offset: int, limit: int) -> tuple[dict, list[dict]]:
        reply = self.native(f"{PLUGIN_PAGE}:{native.rpartition('-')[2]}:{slot}:{offset}:{limit}")
        ctl = reply.get("controller") if isinstance(reply.get("controller"), dict) else {}
        rows = [p for p in ctl.get("parameters") or [] if isinstance(p, dict) and type(p.get("id")) is int]
        if self.turn.plugin_id and self.turn.tool in ("plugin_parameters_read", "plugin_parameters_set"):
            self._check_parameter_page(reply, native, slot)
            if self.turn.tool == "plugin_parameters_set":
                from .host16_parameter_before import remember
                remember(self, reply, page=True)
        if reply.get("ok") is True and self.turn.plugin_id:
            key = (*binding_key(self.real, self.project), self.turn.plugin_id, native, slot)
            index = _PARAMETER_INDEX.setdefault(key, {})
            index.update({p["id"]: p["index"] for p in rows if type(p.get("index")) is int and p["index"] >= 0})
        return reply, rows

    def _values(self, op, rest, command, writes, checkpoint):
        """The values of a few parameters (15: inspect_plugin_parameter_values) from parameter pages: no value texts.
        Where a parameter sits is remembered per plug-in instance, so a later call reads one row instead of all."""
        from . import host16_values
        if host16_values.enabled(self.only):
            packet = host16_values.read(self, rest, writes=writes)
            if self.turn.tool == "plugin_parameters_set":
                from .host16_parameter_before import remember
                remember(self, packet)
            if self.turn.tool == "plugin_parameters_set" and self.turn.parameter_receipts:
                from .host16_param_receipt import observe
                observe(self.turn, packet)
            return packet
        if ":format=" in rest:
            raise BridgeError(f"{NO_TEXTS}. Nothing was sent.", outcome="not_submitted")
        native, _, args = rest.partition(":")
        f = dict(p.partition("=")[::2] for p in args.split(":"))
        slot, ids = self._plugin_slot(f.get("section"), int(f["slot"])), f["ids"].split(",")
        if not all(i.isdigit() for i in ids):
            return {"id": 0, "ok": False, "error": "unsupported_on_16"}
        wanted, found, reply = {int(i) for i in ids}, {}, None
        key = (*binding_key(self.real, self.project), self.turn.plugin_id, native, slot)
        known = _PARAMETER_INDEX.get(key, {})
        for pid in wanted & set(known):
            reply, rows = self._parameter_page(native, slot, known[pid], 1)
            if reply.get("ok") is not True:
                return reply
            found.update({p["id"]: p for p in rows if p["id"] in wanted})
        offset = 0
        while wanted - set(found):
            reply, rows = self._parameter_page(native, slot, offset, 256)
            if reply.get("ok") is not True:
                return reply
            found.update({p["id"]: p for p in rows if p["id"] in wanted})
            offset += 256
            count = (reply.get("controller") or {}).get("parameter_count")
            if type(count) is not int or offset >= count:
                break
        return {**{k: reply.get(k) for k in ("id", "node_identity_token", "controller_identity_token")}, "ok": True,
                "read_only": True, "formats": [], "parses": [],
                "parameters": [{"known": True, "display": None, **p} for p in found.values()]}

    def _set_parameter(self, op, rest, command, writes, checkpoint):
        """Same owner guard on every row. Translate only the private instrument selector."""
        from ..facade import _PLUGIN_ID_RE
        parsed = _PLUGIN_ID_RE.fullmatch(self.turn.plugin_id or "")
        p = self.project
        if (not writes or not parsed or parsed["kind"] not in ("instrument", "insert", "modulator")
                or not parsed["ch"].startswith(p.id + ".")):
            raise BridgeError("No current Cubase 16 plug-in instance. Refresh plugins_read_slots.",
                              outcome="not_submitted")
        native = parsed["ch"][len(p.id)+1:]
        instrument = parsed["kind"] == "instrument"
        from .host16_instrument_values import route, tables
        scoped = instrument and tables(self.only, write=True) and route(self, parsed[0], table=True)
        slot = "instrument" if scoped else self._plugin_slot(
            {"instrument": "Instrument", "modulator": "Modulators"}.get(parsed["kind"], "Inserts"), int(parsed["slot"]))
        if parsed["kind"] == "modulator":      # the one place every parameter write of the 16 path goes through
            from .host16_modulator_data import hit, why
            from .parameter_data import refusal
            if found := hit(self, parsed[0], [rest.split(":")[2]]):
                return refusal(found[0], why(self, parsed[0], found[0]))      # this row only: the others of the list go on
        guard = f"{p.wire}:node={parsed['node']}:controller={parsed['ctrl']}"
        if instrument and op == "set_instrument_parameter":
            head = f"{p.wire}:track_id={native}:node={parsed['node']}:controller={parsed['ctrl']}:param="
            match = re.fullmatch(re.escape(head) + r"([0-9]+):value=([0-9a-f]{8})", rest)
        elif not instrument and op == "set_plugin_parameter":
            match = re.fullmatch(re.escape(f"{native}:{parsed['slot']}:") + r"([0-9]+):([0-9a-f]{8}):" + re.escape(guard), rest)
        else:
            match = None
        if not match:
            raise BridgeError("Cubase 16 needs an exact project, slot and instance guard. Nothing was sent.",
                              outcome="not_submitted")
        from . import host16_parameter_before as before, parameter_data
        if block := parameter_data.noted(parsed[0], int(match[1])):
            return parameter_data.refusal(int(match[1]), block["value_why"])     # known as data on this instance: nothing is sent
        if parameter_data.unsure(self, parsed[0], int(match[1])):
            return parameter_data.refusal(int(match[1]))
        witness = before.source(self, int(match[1]))
        wire = f"set_plugin_parameter:{native}:{slot}:{match[1]}:{match[2]}:{guard}" + before.suffix(witness)
        if scoped:
            proof = getattr(self.turn, "instrument_pp", None)
            if (self.turn.tool != "plugin_parameters_set" or not witness or not proof or proof[0] != self.turn.plugin_id
                    or not re.fullmatch("[A-F0-9]{32}", proof[1]) or proof[1] == "0"*32):
                raise BridgeError("No source value from this instrument in this call.", outcome="not_submitted")
            if getattr(self.turn, "sampler_read325", None):
                if not getattr(self.turn, "sampler_write329", False) or self.turn.sampler_read325 != proof[1:]:
                    raise BridgeError("No matching sampler pre-value in this request.", outcome="not_submitted")
                wire += f":sampler_static={proof[1]}"
            else:
                wire += f":instrument_static={proof[1]}"
        priority = getattr(self.turn, "pp_priority", None)
        if priority and (scoped or not instrument and priority.get("insert_id")):
            from .host16_instrument_values import guarded_static
            priority.pop("continuation_before", None)
            reply = guarded_static(self, parsed, int(match[1]), witness, wire, checkpoint)
            witness = priority.pop("continuation_before", witness)
        else:
            reply = self.native(wire, writes=True, checkpoint=checkpoint)
        self.turn.parameter_receipts.append(reply)
        try:
            before.check_refusal(self, int(match[1]), witness, reply, native, slot)
        except BridgeError as exc:
            self.turn.hold(op, {**reply, "error": str(exc)})
            raise BridgeError(f"Unverified Cubase 16 parameter refusal. Do not replay. {exc}",
                              outcome="unknown", request_id=reply.get("id")) from exc
        if (O.uncertain(reply) or
                reply.get("active_project_changed") is True and (reply.get("ok") is True or C.executed(reply)) or
                (reply.get("write_attempted") is True or reply.get("host_notification_attempted") is True
                 or reply.get("submitted") is True or reply.get("setter_called") is True)
                and (reply.get("ok") is not True or reply.get("controller_sync_verified") is not True)):
            self.turn.hold(op, reply)
            # Acknowledging a setter attempt without controller confirmation is
            # not a pre-write refusal. Stop the batch and preserve actual values.
            return {**reply, "ok": False, "unconfirmed": True, "result_unknown": True}
        if reply.get("ok") is not True:
            return reply
        try:
            self._check_parameter_page(reply, native, slot)
            from .host16_param_receipt import check
            check(self, reply, native, slot, int(match[1]), match[2])
            before.confirmed(self, int(match[1]), witness, reply)
        except BridgeError as exc:
            self.turn.hold(op, {**reply, "error": str(exc)})
            raise BridgeError(f"Unverified Cubase 16 parameter reply. Do not replay. {exc}", outcome="unknown",
                              request_id=reply.get("id")) from exc
        if reply["write_attempted"] is False:  # only an actual pre-write no-op can skip the gesture
            # The shared 15 adapter calls a verified no-op no_change_requested.
            # Keep its original native observation in parameter_receipts.
            return {**reply, "ok": False, "error": "no_change_requested"}
        observed = {**reply, "section": "Instrument"} if instrument else reply
        if reply["changed"] is False:
            from ..adapters.plugin_ops import _AcceptedExistingValue
            return _AcceptedExistingValue(observed)
        # Only a successful setter that passed check(), the instance guards and before.confirmed.
        from .host16_param_receipt import remember_label
        remember_label(self.turn, int(match[1]), reply)
        return observed

    def _same_parameter_step(self, plugin_id, change, row):
        """Match the exact later SDK read to the verified continuous value or discrete index."""
        from .host16_param_receipt import same_setting
        turn = self.turn
        pid = change["parameter_id"]
        proof = vars(turn).get("_parameter_label_steps", {}).get((plugin_id, pid))
        sample = turn.parameter_latest.get(pid)
        if (not proof or not sample or turn.plugin_id != plugin_id or turn.uncertain_write is not None
                or not sample.get("display") or type(row.get("display_result")) is not int or row["display_result"] != 0):
            return False
        rid, count, value = proof
        return (type(rid) is int and str(rid) == change.get("request_id") and value == change["after_normalized"]
                and sample["request_id"] == row.get("_label_read_id") and sample["request_id"] > rid
                and type(row.get("step_count")) is int and sample["step_count"] == row["step_count"] == count
                and sample["normalized"] == row["normalized"] and sample["display"] == row.get("display")
                and sample.get("units") == row.get("units")
                and same_setting(value, row["normalized"], count))

    def slot_state(self, native: str, slot: int) -> dict:
        """One Insert slot of the 16 bridge (memory read)."""
        project = self.project
        return self.native(f"{SLOT}:{project.wire}:track_id={native}:slot={slot}")

    def _slot_read(self, op, rest, command, writes, checkpoint):
        reply = dict(self.native(command.replace("inspect_insert_slot_power:", f"{SLOT}:", 1)))
        if reply.get("ok") is True:
            reply["after"] = _slot_after(reply)
        return reply

    def _slot_write(self, op, rest, command, writes, checkpoint):
        reply = dict(self.native(command, writes=True, checkpoint=checkpoint))
        if reply.get("error") == "no_change_requested":
            reply.update(ok=True, submitted=False, effect_verified=True, error=None)
        elif reply.get("ok") is True and reply.get("effect_verified") is True:
            # the 16 bridge settles the write itself (no receipt to release)
            reply["receipt_id"] = reply.get("receipt_id") or 1
            self.turn.mutated = True
        if isinstance(reply.get("after"), dict):
            reply["after"] = _slot_after(reply["after"])
        else:
            field_name = "bypassed" if op.endswith("bypass") else "power"
            reply["after"] = {field_name: _switch(reply.get("after")), "plugin_class_id": None,
                              "plugin_instance": reply.get("plugin_instance")}
        return reply

    # ---- export
    # A ladder exchange (status, scope, activation) cannot be polled as a job.
    _budget_at_mixdown_dispatch = True

    def _export_start(self, op, rest, command, writes, checkpoint):
        """A bridge whose write table does not name the export observer refuses a request that asks for it."""
        rungs = self.ladder.table().raw.get("project_rungs") or {}
        if (rungs.get("export") or {}).get("status_observer") is not True:
            command = re.sub(r":status_token=[0-9a-f]{32}:status_thread=\d+", "", command)
        try:
            return self.native(command, writes=True, checkpoint=checkpoint)
        except BridgeError as exc:
            if exc.outcome == "unknown" and exc.request_id and not getattr(exc, "host_exited", False):
                # No reply yet is not a lost write: start_audio_export_headless hands back this request as a running job
                # to poll, and the mailbox sends nothing else before its reply. (15 has no such hold either.)
                # Only the hold of this very request goes; any other one stays.
                held = self.turn.uncertain_write
                if held is not None and held[0] == op and str(held[1].get("id")) == str(exc.request_id):
                    self.turn.uncertain_write = None
            raise

    def _settled(self, op, rest, command, writes, checkpoint):
        return {"id": self._last_id, "ok": True, "receipt_released": True, "settled_by_the_bridge": True}


def instrument_page(reply):
    return (reply.get("plugin_kind") == "instrument" and reply.get("slot_index") is None
            and reply.get("same_instance_verified") is True
            and reply.get("controller_source") == "memory_access_getter_0x2068d20_reproduced"
            and reply.get("controller_wrapper") == "VstEditController")


def _switch(value):
    return bool(value) if value in (0, 1, True, False) else None


def _slot_after(reply: dict) -> dict:
    out = {"bypassed": _switch(reply.get("bypassed")), "power": _switch(reply.get("power")),
           "host_on": _switch(reply.get("power")), "plugin_name": reply.get("plugin_name"),
           "plugin_instance": reply.get("plugin_instance"),
           "plugin_class_id": reply.get("plugin_class_id") or NO_CLASS_ID}
    for key in ("bypass_why", "power_why"):
        if reply.get(key):
            out[key] = reply[key]
    return out


_LANE_OPS = tuple(op for op in C.NATIVE_15_GRAMMAR if "channel_automation" in op)
_TRANSLATE = {
    COORDINATES: Session16._coordinates, ENDPOINTS: Session16._endpoints, READ_BATCH: Session16._read_batch,
    part_bounds.OP: Session16._part_bounds,
    "set_project_clip_selection": Session16._select_clips16,
    "inspect_project_track_row_selection": Session16._track_rows, "inspect_project_track_rows": Session16._track_rows,
    "preview_delete_midi_parts": Session16._preview_delete, "edit_midi_part_geometry": Session16._part_geometry, "size_midi_parts_moves_contents": Session16._part_geometry, BINDINGS: Session16._bindings,
    "inspect_mixer_channel_state": Session16._mixer_frame,
    SLOT: Session16._slot_read, "inspect_insert_slot_power": Session16._slot_read,
    "set_insert_slot_bypass": Session16._slot_write, "set_insert_slot_power": Session16._slot_write,
    "retain_insert_slot_bypass": Session16._settled, "retain_insert_slot_power": Session16._settled,
    PLUGIN_VALUES: Session16._values,
    "set_plugin_parameter": Session16._set_parameter, "set_instrument_parameter": Session16._set_parameter,
    "start_headless_audio_export": Session16._export_start,
    **{op: Session16._lane for op in _LANE_OPS},
    "ensure_channel_automation_lane": Session16._ensure_lane,
}


class Mailbox16:
    """`studio.mailbox` of a view: its sessions are Session16 on the same mailbox and the same bridge."""

    def __init__(self, real, only, turn: Turn) -> None:
        self._real, self._only, self._turn = real, only, turn

    def __getattr__(self, name):
        return getattr(self._real, name)

    @contextmanager
    def session(self):
        with batch_scope.fresh_reads(), self._real.session() as session:
            wrapped = Session16(session, self._only, self._turn)
            try:
                yield wrapped
                wrapped.flush()
            except BaseException:
                wrapped.discard("not_sent_the_tool_call_failed_before_use")
                raise
            finally:
                if wrapped._ladder is not None:
                    self._turn.raised += wrapped._ladder.raised


def bound_studio(studio, project_id: str):
    """A copy of the studio for a sequence of tool calls that all belong to one project: each opens a Turn of its own, and none of them
    accepts another active project. The shared studio stays as it is; lock, host pin and request journal are the same objects."""
    if getattr(studio.mailbox, "expected_project_id", None) not in (None, project_id):
        raise BridgeError("The calls of this request belong to another project.", outcome="not_submitted")
    bound = copy.copy(studio)
    bound.mailbox = copy.copy(studio.mailbox)
    bound.mailbox.expected_project_id = project_id
    if hasattr(studio, "core") and hasattr(studio.core, "mailbox"):
        bound.core = copy.copy(studio.core)
        bound.core.mailbox = bound.mailbox
    return bound


def created_track_id(made: dict, project_id: str) -> str | None:
    """The ID of the one track this creation made in this project, or None: it is never replaced by a name."""
    rows = made.get("tracks")
    row = rows[0] if isinstance(rows, list) and len(rows) == 1 and isinstance(rows[0], dict) else {}
    tid = row.get("id")
    if (not isinstance(tid, str) or not tid.strip() or made.get("project_id", project_id) != project_id
            or "." in tid and tid.rpartition(".")[0] != project_id):
        return None
    return tid


def studio_view(studio, only, turn: Turn, overrides: type):
    """The same studio (same state, same methods) on a Mailbox16, with the methods 16 answers differently."""
    view = copy.copy(studio)
    view.__class__ = type("Studio16", (overrides, type(studio)), {})
    view.mailbox = Mailbox16(studio.mailbox, only, turn)
    view.studio = studio           # the studio of the server session: running exports are listed under it
    return view
