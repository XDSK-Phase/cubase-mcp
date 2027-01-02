"""D79. Cooperative handoff at *completed tool* boundaries only.

No sleeping/pumping during writes. Hints from verified replies carry no key
codes, cursor data or window titles. A hint is a reason to discard observations,
not proof of an edit. Native identity & value guards remain authoritative.
"""
from __future__ import annotations

from contextlib import contextmanager
from collections import deque
from contextvars import ContextVar
from dataclasses import dataclass, field
from functools import wraps
from math import isfinite
import os
import time

from . import batch_scope, transaction
from .aci_errors import receipt

_CURRENT: ContextVar[Turn | None] = ContextVar("cubase_turn", default=None)

# Playhead handover. Evidence is only ever a pair of qualified transport
# snapshots that reached this Turn anyway. Nothing here asks the host.
# These windows are evidence thresholds, not claims about the source of a seek.
STOPPED_JUMP_SECONDS = 0.02   # far above ms rounding of a reported position
PLAY_LEAD_SECONDS = 2.0       # reply latency allowance before "ahead of the clock"
PLAY_DRIFT = 0.01             # per elapsed second
SETTLE_SECONDS = 0.75         # our own stop/locate may still land after its reply
PLAYING_JUMP = True           # False: stopped evidence only (Arranger chain, external sync)
# Round 5. A step back while rolling is judged only against a cycle state
# (cycle_enabled, left, right) that this turn saw unchanged on both sides of it.
BACK_JUMP_SECONDS = 0.5       # smallest step back examined. Also the tolerance at the loop edges
REPLAY_SECONDS = 0.002        # a position already seen in this turn is a repeat, never a move
PLAYING_BACK_JUMP = True      # False: never judge a step back
# Round 5. Let the bridge compare the cursor itself, on its UI thread, right
# before our own locate or Play. Uses only selectors the bridge already has.
GUARD_OWN_TRANSPORT = True
BACK = "playhead_jumped_back_during_playback"

# These observations only revoke this batch's claim on the transport.
# Fresh project/object checks still apply to ordinary edits. A new recording,
# changed document, UI capture or outstanding write is a separate signal.
_TRANSPORT_ONLY = frozenset({
    "playback_changed_during_batch", "transport_changed_after_stop", "playhead_moved_while_stopped",
    "playhead_jumped_during_playback", "playhead_jumped_forward_during_playback", BACK,
    "playback_stopped", "cycle_or_locators_changed", "transport_changed_before_meter_stop",
    "transport_precondition_changed", "transport_changed_during_export", "recording_ended_during_batch",
})


def _would_take_transport(name, args, audition):
    if name == "transport_control":
        return args.get("action") != "status"
    if name == "audio_listen":
        return args.get("action") == "phrase"
    if name == "audio_export_render":
        return args.get("action") in ("mixdown_start", "render_in_place")
    if name == "mixer_meters_read" and args.get("scope") == "range_loudness":
        # An offline range uses Audio Mixdown. Unlike a live meter poll it
        # can pause and restart playback, including in the middle of a batch.
        return args.get("play_from") is not None and args.get("play_seconds") is not None
    return audition or name in ("project_open", "project_create", "project_switch", "project_close")

# Host writes known not to place the project cursor. Every other host write
# may move it and therefore suspends the comparison instead of pausing work.
PLAYHEAD_NEUTRAL = ("midi_", "mixer_")
PLAYHEAD_NEUTRAL_TOOLS = frozenset({
    "chords_edit", "project_copy_paste",
    "part_create", "automation_edit", "plugin_parameters_set", "routing_read", "routing_set",
    "midi_routing_read", "midi_routing_set", "audio_listen",
})
_clock = time.monotonic


def _playhead(row):
    """(seconds, stopped, rolling) of a complete transport snapshot, else None.

    A position_seconds without both flags in the same row is some other
    position (marker, event, write header) and is never used.
    """
    pos, play, rec = row.get("position_seconds"), row.get("playing"), row.get("recording")
    if (type(play) is not bool or type(rec) is not bool or type(pos) not in (int, float)
            or row.get("position_unit", "seconds") != "seconds"):
        return None
    try:
        pos = float(pos)
    except OverflowError:
        return None
    if not isfinite(pos):
        return None
    return pos, not play and not rec, play and not rec


def _loop(row):
    """(cycle_enabled, left, right) of a row that carries all three native values, else None."""
    on, left, right = row.get("cycle_enabled"), row.get("left_seconds"), row.get("right_seconds")
    if type(on) is not bool or type(left) not in (int, float) or type(right) not in (int, float):
        return None
    try:
        left, right = float(left), float(right)
    except OverflowError:
        return None
    return (on, left, right) if isfinite(left) and isfinite(right) else None


def _same_loop(a, b):
    return a[0] is b[0] and all(abs(a[i] - b[i]) <= STOPPED_JUMP_SECONDS for i in (1, 2))


def manual_back_jump(old, pos, lo, hi, loop) -> bool:
    """True only if no cycle wrap puts a rolling cursor at `pos` after `old`.

    lo..hi bounds the wall time between the two samples. `loop` held on both
    sides. Every doubtful case answers False: the work continues.
    """
    on, left, right = loop
    edge = BACK_JUMP_SECONDS
    if old - pos <= edge:
        return False
    if not on:
        return True
    span = right - left
    if span <= 0:
        return False                      # reversed or empty range: not modelled
    if old > right + edge:
        return True                       # already beyond the loop: playback runs on
    if pos < left - edge or pos > right + edge:
        return True                       # a wrap lands inside the loop
    lo = max(0.0, lo * (1 - PLAY_DRIFT) - PLAY_LEAD_SECONDS)
    hi = hi * (1 + PLAY_DRIFT) + PLAY_LEAD_SECONDS
    reach = max(0.0, right - old)         # run time up to the right locator
    if reach > hi:
        return True                       # could not have wrapped yet
    first = max(lo, reach)
    width = hi - first
    if width + 2 * edge >= span:
        return False                      # several cycles possible: any phase fits
    off = (pos - left - (old + first - right)) % span
    return width + edge < off < span - edge


if os.name == "nt":
    import ctypes
    from ctypes import wintypes as w

    # Cache the ABI layout only. A fresh buffer and a fresh GUI sample are
    # required at every boundary, including during the short release grace.
    class _GuiInfo(ctypes.Structure):
        _fields_ = [("size", w.DWORD), ("flags", w.DWORD), ("active", w.HWND),
                    ("focus", w.HWND), ("capture", w.HWND), ("owner", w.HWND),
                    ("move", w.HWND), ("caret", w.HWND), ("rect", w.RECT)]


_MENU_FLAGS = 0x04 | 0x08 | 0x10  # GUI_INMENUMODE, GUI_SYSTEMMENUMODE, GUI_POPUPMENUMODE
_MENU = "manual_menu_active"
_CAPTURE = "manual_capture_active"


def captured(thread: int) -> str | None:
    """Classify existing mouse capture on the observed host thread only.

    Custom plug-in popups can capture the mouse without entering a Windows
    menu loop. Capture alone does not identify a drag. No window or key data
    is retained, and menu flags without capture do not create a new gate.
    """
    if os.name != "nt" or not thread:
        return None
    info = _GuiInfo()
    info.size = ctypes.sizeof(info)
    try:
        if ctypes.windll.user32.GetGUIThreadInfo(w.DWORD(thread), ctypes.byref(info)):
            if not info.capture:
                return None
            return _MENU if info.flags & _MENU_FLAGS or info.owner else _CAPTURE
    except (AttributeError, OSError, OverflowError):
        pass
    # A failed sample cannot prove release of an already observed gesture.
    # It also cannot start a new one.
    turn = _CURRENT.get()
    return "manual_release_not_observed" if turn and turn.drag_thread == thread else None


def capture_reason(active):
    if active == "manual_release_not_observed":
        return active
    return _MENU if active == _MENU else _CAPTURE


def _release_delay(start, active):
    # A menu already owns the interaction. For unclassified capture, retain
    # the 8 x 15 ms release grace but charge timer overshoot to the budget.
    if not active or active == _MENU:
        return 0.0
    return max(0.0, min(.015, .120 - (time.monotonic() - start)))


def observed(reply: dict, identity) -> None:
    turn = _CURRENT.get()
    if turn is None:
        return
    if identity is not None:
        turn.ui_thread = getattr(identity, "thread", 0)
    timing = reply.get("timing")
    if not isinstance(timing, dict):
        return
    if timing.get("yield_for_ui") in (1, 2) or timing.get("gesture_active") is True:
        turn.refresh = True
    if timing.get("gesture_active") is True and identity is not None and turn.uses_ui312:
        turn.drag_thread = identity.thread
    if timing.get("yield_for_ui"):
        turn.yields += 1



def _direct_instrument_file312(args):
    # Match the direct state formats in _instrument_preset_file_load.
    # Do not resolve a path or open a file in the cooperation check.
    from pathlib import Path
    track, path = args.get("track"), args.get("preset_path")
    return (args.get("action", "load") == "load" and args.get("sound_id") is None
            and isinstance(track, str) and track.strip().casefold() not in ("", "@selected")
            and isinstance(path, str) and Path(path).is_absolute()
            and Path(path).suffix.lower() in (".vstpreset", ".vital"))


def _named_targets313(value):
    items = value if isinstance(value, list) else [value]
    return bool(items) and all(isinstance(t, str) and t.strip().casefold() not in ("", "@selected") for t in items)


def _synth_ui313(args):
    """The on-track state/parameter paths never open an editor implicitly."""
    jobs = args.get("jobs")
    jobs = [jobs] if isinstance(jobs, dict) else jobs
    if not isinstance(jobs, list) or not jobs:
        return True
    for job in jobs:
        if not isinstance(job, dict):
            return True
        if _offline_synth({"jobs": job}):
            continue
        if job.get("action", "edit" if job.get("edits") else "inspect") not in (
                "guide", "capabilities", "inspect", "params", "snapshot", "compare", "export",
                "edit", "apply", "restore", "reload_check", "plan", "audition"):
            return True
        # A mixed list may still include a manual editor, selected notes or a
        # voice with its own target. Keep that whole dispatch on the UI path.
        for item in (job, job.get("compare")):
            if not isinstance(item, dict):
                continue
            if any(k in item for k in ("voices", "editor_session", "wire")):
                return True
            if item.get("scope") in ("selection", "editor_selection", "part_selection"):
                return True
            if any(k in item and not _named_targets313(item[k]) for k in ("track", "tracks", "part", "midi_track")):
                return True
    return False


def _uses_ui312(name, args, write, audition, *, browser_open=False, direct_track_preset=False, native_copy_paste=False, native_duplicate_tracks=False):
    """Only a call that uses the interactive surface can conflict with pointer capture.

    A genuine menu, modal window or recording handoff is handled separately.
    Native explicit-target setters check object and content at submission.
    """
    if name == "project_copy_paste":
        return False
    if _would_take_transport(name, args, audition):
        return True
    if name in ("project_select", "project_view_range", "undo_edit"):
        return True
    panel = args.get("read_panel")
    if name == "kontakt_rack" and (not write or args.get("action") == "set_controls"):
        panel = False  # 16 native panel. A 15 editor read is still classified as a write.
    if name == "kontakt_rack" and isinstance(panel, str) and panel.casefold() in ("false", "f", "0", "no", "n", "off"):
        panel = False
    if (args.get("allow_foreground_ui") or panel
            or args.get("suppress_editor_window") is False):
        return True
    action = args.get("action")
    # A few native commands take a temporary selection even when called
    # with explicit IDs. They really do share the user's selection surface.
    if name == "part_duplicate" and (not args.get("source_part") or args["source_part"] == "@selected"):
        return True
    if name == "part_edit" and action in ("duplicate_shared", "to_real_copy"):
        if native_copy_paste and args.get("part") and args.get("part") != "@selected":
            return False
        return True  # Uses the actual Project clip selection, even with an explicit ID on older bridges.
    if name == "track_organize":
        if action == "duplicate_tracks" and native_duplicate_tracks:
            raw_tracks = args.get("tracks")
            tracks_ok = bool(raw_tracks) and not any(
                isinstance(t, str) and t.strip().casefold() == "@selected"
                for t in (raw_tracks if isinstance(raw_tracks, list) else [raw_tracks])
            )
            track_arg = args.get("track")
            track_ok = isinstance(track_arg, str) and track_arg.strip().casefold() not in ("", "@selected")
            has_explicit = (track_ok or tracks_ok) and args.get("scope") not in ("selection", "selected")
            return not has_explicit
        from .host16_versions import WRITES
        if action in WRITES:
            return True
    if name == "midi_transform_notes" and action in (
            "native_transpose_settings", "native_length_settings", "native_scale_settings"):
        # Only an explicitly selected Part depends on selection. Configuration
        # follows the editor and never uses its selected notes.
        return args.get("part") == "@selected"
    if write and name == "midi_transform_notes" and action in (
            "native_strum_settings", "native_strum_apply", "native_strum_reset"):
        return True
    if name == "parts_glue" or name == "track_organize" and action == "move_to_new_stack":
        return True
    if name == "audio_event_edit" and action in ("create_sampler_track", "remove_crossfade", "transpose_up", "transpose_down", "close_gaps"):
        return True
    if write:
        if (args.get("scope") in ("selection", "editor_selection", "part_selection")
                or any(args.get(k) == "@selected" for k in ("track", "tracks", "part", "channel"))
                or (name == "track_organize" and action in ("set_color", "set_channel_configuration")
                    and not (args.get("track") or args.get("tracks") or args.get("scope")=="all"))):
            return True
        if (name in ("part_edit", "part_create", "note_expression_edit", "midi_compose",
                     "midi_set_event_channels", "midi_delete_events", "midi_transform_notes")
                or name.startswith(("midi_add_", "midi_edit_"))):
            return not args.get("part") and not args.get("track") and args.get("part_at") is None
    if name == "track_organize":
        return action in ("expand_folder", "collapse_folder", "expand_automation",
                          "collapse_automation", "show_used_automation")
    if name == "instrument_preset_load":
        # A 16 file load retires a busy editor in the state dispatcher.
        # browser_open denotes a lease still requiring the legacy UI close.
        if not browser_open and _direct_instrument_file312(args):
            return False
        return args.get("foreground", "auto") != "refuse"
    if name == "track_preset":
        return action == "load" and not direct_track_preset
    if name == "cubase_command":
        return action == "run"
    if name == "expression_map":
        return action == "open_setup"
    if browser_open and name in ("kontakt_rack", "synth_patch"):
        return write
    if name == "kontakt_rack":
        if action in ("map_control", "unmap_control", "set_routing", "set_controls"):
            target = args.get("tracks") if args.get("tracks") is not None else args.get("track")
            return write and not _named_targets313(target)
        return write
    if name == "synth_patch":
        return write and _synth_ui313(args)
    return False


def _offline_synth(args):
    jobs = args.get("jobs")
    if isinstance(jobs,dict):
        jobs = [jobs]
    if not isinstance(jobs,list) or not jobs:
        return False
    for j in jobs:
        if not isinstance(j,dict) or j.get("action","edit") not in (
                "guide","capabilities","inspect","tables","routes","plan","audition","edit","params","reload_check",
                "init","export","compare",
                "search","preview","map","arp","bank","wire"):
            return False
        for obj in (j, j.get("compare")):
            if isinstance(obj,dict) and any(k in obj for k in (
                    "track","part","midi_track","scope","editor_session","wire")):
                return False
            if isinstance(obj,dict) and "voices" in obj and not (obj is j and j.get("action") == "wire"):
                return False
    return True


def _offline_query458(name, args):
    """True only for requests that neither modify files nor require the active song."""
    if name == "media_preview" and args.get("delivery") == "audio":
        return args.get("action") == "start"
    if name == "project_create":
        return args.get("list_templates") is True
    if name == "midi_compose" and args.get("dry_run") is True:
        # Named positions can still read the song. Treat a mixed or ambiguous
        # preview as a host read until the normal resolver checks its inputs.
        return not args.get("controls") and not str(args.get("start", "")).startswith("marker:")
    if name == "smf_file_exchange":
        return args.get("action") == "inspect"
    if name == "synth_patch" and _offline_synth(args):
        jobs = args["jobs"]
        return all(j.get("action") in ("guide","capabilities","inspect","plan","search","tables","routes")
                   and not j.get("output") for j in (jobs if isinstance(jobs,list) else [jobs]))
    return False


def _read_only458(name, args):
    """Host reads may still need the correct project and an unobstructed host."""
    if name == "mixer_meters_read":
        return args.get("play_from") is None and args.get("play_seconds") is None
    if name == "mixer_edit":
        return args.get("preview") is True and args.get("restore_token") is not None
    if name=="midi_transform_notes" and args.get("preview") is True and args.get("action") in ('strum', 'delete_identical_notes', 'trim_overlaps_same_pitch', 'trim_overlaps_by_onset', 'nudge', 'nudge_start', 'nudge_end', 'reverse_onsets', 'trim_start', 'trim_end', 'quantize_lengths'):
        return True
    if name == "midi_transform_notes" and args.get("action") == "native_transpose_settings":
        return all(args.get(k) is None for k in (
            "semitones", "use_range", "use_scale_correction",
            "top_note", "bottom_note", "key_note", "scale_number", "old_ref_key_note", "old_scale_number"))
    if name == "midi_transform_notes" and args.get("action") == "native_length_settings":
        return args.get("legato_mode") is None
    if name == "midi_transform_notes" and args.get("action") == "native_scale_settings":
        return all(args.get(k) is None for k in (
            "root_key", "scale_number", "show_scale_guides", "snap_pitch_editing",
            "snap_live_input", "use_chord_track", "chord_track_mode"))
    if name == "midi_transform_notes" and args.get("action") == "native_strum_settings":
        return all(args.get(k) is None for k in ("start_strength_pct", "end_strength_pct", 'start_slope_pct', 'end_slope_pct', 'target_position_pct', 'max_spread', 'keep_end', 'start_enabled', 'end_enabled'))
    if name == "midi_compose":
        return args.get("dry_run") is True
    return _offline_query458(name, args)


def paused(result) -> bool:
    return isinstance(result, dict) and result.get("status") in ("not_run", "busy") and result.get("deferred_by_user_activity") is True


@contextmanager
def handoffs():
    turn = Turn()
    token = _CURRENT.set(turn)
    try:
        yield turn
    finally:
        _CURRENT.reset(token)


def current():
    return _CURRENT.get()


unresolved_generation = 0

def unresolved(request_id=None):
    global unresolved_generation
    unresolved_generation += 1
    turn = current()
    if turn is not None:
        turn.unknown = True
        turn.unknown_request = str(request_id) if request_id else None


def verify_part(project, parts, target) -> None:
    """Do not let a stale part name fall through to auto-create on a track."""
    turn = current()
    if not turn or not turn.write or not target or not turn.previous:
        return
    old = turn.previous.get(target)
    if not old:
        return
    if target.startswith(project.id + "."):
        ids = [p.id for p in parts if p.id == target]
    else:
        ids = [p.id for p in parts if p.node.get("name") == target] or [
            p.id for p in parts if (p.node.get("name") or "").casefold() == target.casefold()]
    if ids != [old]:
        raise RuntimeError(f"Part {target!r} changed or disappeared during handoff. Read the arrangement again.")


def remember_notes(raw: dict) -> None:
    turn = current()
    if turn and raw.get("part_id"):
        turn.observations[raw["part_id"]] = {
            n["id"]: (n["pitch"], n["velocity"], n["channel"], n["start_tick"], n["duration_ticks"])
            for n in raw.get("notes", ())}


def verify_notes(part_id, edits, notes) -> None:
    turn = current()
    if not turn or not turn.refreshes:
        return
    old = turn.observations.get(part_id, {})
    for edit in edits:
        if edit.id not in old:
            continue
        row = notes.get(edit.id)
        if row is None or old[edit.id] != (row["note_pitch"], row["note_velocity_projection"],
                                            row["channel_zero_based"] + 1, row["stored_start_native"],
                                            row["stored_length_native"]):
            raise ValueError(f"Note {edit.id} changed during handoff. Read that note again before editing it.")


@dataclass
class Turn:
    refresh: bool = False
    drag_thread: int = 0
    refreshes: int = 0
    yields: int = 0
    write: bool = False
    wait_ms: float = 0
    previous: dict = field(default_factory=dict)
    names: dict = field(default_factory=dict)
    observations: dict = field(default_factory=dict)
    pause_prints: list = field(default_factory=list)
    deferred: list = field(default_factory=list)
    project_id: str | None = None
    unknown: bool = False
    unknown_request: str | None = None
    receipt_pending: bool = False
    review_write: bool = False
    pending_export: int | None = None
    yielded_drag: bool = False
    modal_open: bool = False
    ui_thread: int = 0
    uses_ui312: bool = False
    recording: bool | None = None
    playing: bool | None = None
    takeover: str | None = None
    transport_origin: bool = False
    playing_at_entry: bool | None = None
    # Playhead baseline of this turn. Armed by before(), so direct tools keep their semantics.
    watch: bool = False
    mover: bool = False            # the running tool may itself place the cursor
    closed: bool = True            # the last tool reached finish()
    own_at: float = float("-inf")  # when our last possible cursor move ended
    cursor: float | None = None
    cursor_at: float = 0.0
    tool_start: float = 0.0
    cursor_earliest: float = 0.0
    cursor_stopped: bool = False
    cursor_rolling: bool = False
    cursor_trusted: bool = False   # settled and not produced by our own move
    cursor_pre: float | None = None  # trusted stopped position before our own command
    cursor_id: int = 0
    state_id: int = 0  # a read-batch header may only contain the Record flag
    cursor_scope: dict = field(default_factory=dict)
    # Round 5
    cursor_exact: bool = False     # self.cursor is the bridge's own double, not a summary
    cursor_guard: float | None = None  # exact trusted stopped position for one native compare-and-act
    cursor_seen: deque = field(default_factory=lambda: deque(maxlen=32))
    cursor_back: tuple | None = None   # a step back waiting for the cycle state after it
    loop: tuple | None = None      # settled (cycle_enabled, left, right), not from our own tool
    # A verified, completed scoped Stop. Its position can still change, e.g.
    # Return to Start Position on Stop. Only compare; never force restoration.
    stopped_sample: tuple[str, float, int] | None = None
    running_sample: tuple[str, int, tuple] | None = None

    def remember_running(self, project, frame):
        """Keep an existing project-bound sample for a later Stop in this batch."""
        if (not self.watch or self.takeover or frame.get("recovered_from_archive")
                or frame.get("ok") is not True or frame.get("verified") is not True
                or frame.get("readback_observed") is not True or frame.get("result_unknown")
                or (frame.get("pid"), frame.get("thread")) != (project.pid, project.thread)
                or frame.get("build_id") not in (None, project.build_id)
                or frame.get("active_root",project.root) != project.root):
            return
        row = frame.get("playback_anchor", frame.get("after"))
        rid, tick = frame.get("id"), frame.get("transport_tick_ms")
        if (not isinstance(row,dict) or type(rid) is not int or rid <= 0
                or type(tick) is not int or tick <= 0
                or rid < self.state_id or rid < self.cursor_id):
            return
        # The original sample establishes ownership. A read after a seek must
        # never adopt the new timeline, even during our own Play settling time.
        # Renew only after an actual successful transport action in this turn.
        # A failed locate, status poll or intervening edit keeps the first sample.
        previous = self.running_sample
        if previous is not None and (previous[0] != project.id or rid <= previous[1]
                or not self.transport_origin or frame.get("submitted") is not True
                or frame.get("read_only") is True):
            return
        spot, loop = _playhead(row), _loop(row)
        if spot and spot[2] and loop:
            self.running_sample = (project.id, rid, (tick, spot[0], *loop))

    def _forget_playhead(self):
        self.cursor = self.cursor_pre = self.cursor_guard = self.cursor_back = self.loop = None
        self.cursor_stopped = self.cursor_rolling = self.cursor_trusted = self.cursor_exact = False
        self.cursor_seen.clear()
        self.stopped_sample = self.running_sample = None

    def stopped_guard(self):
        """One-shot. The exact stopped position this batch last trusted, for the
        tool that is about to place the cursor or start playback itself."""
        guard, self.cursor_guard = self.cursor_guard, None
        if not GUARD_OWN_TRANSPORT or self.takeover or not (self.watch and self.mover):
            return None
        return guard

    def hand_back(self, tool, reason):
        """A native guard refused our command before any write. Same receipt
        as a step withheld by before()."""
        self.takeover = self.takeover or reason
        self.refresh = True
        record = {"tool": tool, "reasons": [self.takeover]}
        self.deferred.append(record)
        return dict(status="not_run", outcome="not_submitted", deferred_by_user_activity=True,
                    collaboration=record, retryable=False, automatic_retry_allowed=False,
                    error="Not submitted. Control returned to the user. Keep completed items, including manual edits.")

    def _loop_seen(self, loop, now):
        if loop is None:
            return
        back, self.cursor_back = self.cursor_back, None
        if self.mover or now - self.own_at < SETTLE_SECONDS:
            self.loop = None  # may still reflect our own toggle or locator write
            return
        if (back is not None and not self.takeover and _same_loop(back[4], loop)
                and manual_back_jump(*back[:4], loop)):
            self.takeover = BACK
        self.loop = loop

    def _playhead_seen(self, reply, row, replay=False, loop_row=None):
        rid = reply.get("id")
        exact = type(rid) is int and rid > 0
        if exact:
            if rid <= self.cursor_id:
                return  # duplicate or late receipt: no evidence, no new baseline
        for key in ("active_root", "project_id"):
            value = reply.get(key)
            if isinstance(value, str) and value and self.cursor_scope.setdefault(key, value) != value:
                # Another timeline. The project guards own that decision.
                self.cursor_scope[key] = value
                self._forget_playhead()
        before = reply.get("before")
        spot = _playhead(row)
        pre = self.cursor_pre
        if isinstance(before, dict) or spot is not None:
            self.cursor_pre = None
        if pre is not None and isinstance(before, dict) and not self.takeover:
            # Our own move reports where the cursor was before it. Too late for
            # this command, in time for every later one.
            was = _playhead(before)
            if was is not None and was[1] and abs(was[0] - pre) > STOPPED_JUMP_SECONDS:
                self.takeover = "playhead_moved_while_stopped"
        if spot is None:
            return
        if exact:
            self.cursor_id = rid
        pos, stopped, rolling = spot
        now = _clock()
        old = self.cursor
        live = old is not None and self.cursor_trusted and not self.mover and not self.takeover
        both = old is not None and rolling and self.cursor_rolling
        # Only a sample known to be newer than the baseline can show a step
        # back: a numbered native reply, or a summary in a turn that never saw
        # a numbered one. A value seen before is a cached or repeated answer.
        back = both and old - pos > BACK_JUMP_SECONDS and not replay and (exact or not self.cursor_id)
        if back:
            self.cursor_back = (old, pos, max(0.0, self.tool_start - self.cursor_at),
                                now - self.cursor_earliest, self.loop) if (
                live and PLAYING_JUMP and PLAYING_BACK_JUMP and self.loop is not None) else None
        # The cycle state of this very sample, or of a later one, settles it.
        self._loop_seen(_loop(loop_row if isinstance(loop_row, dict) else row), now)
        if both:
            if not back:
                gap = now - self.cursor_at
                lead = pos - old - gap
                if lead < 0:
                    # Normal latency, a small or unproven step back, a repeated or
                    # cached reply. Keep the freshest baseline so staleness can
                    # never look like a jump.
                    return
                # The previous position may have been sampled near the beginning
                # of its tool, even if the reply arrived much later. Compare with
                # the largest elapsed time consistent with both observations.
                max_gap = max(gap, now - self.cursor_earliest)
                # Right locator before left with cycle on: forward skips are not modelled.
                skip = self.loop is not None and self.loop[0] and self.loop[1] > self.loop[2]
                if (live and PLAYING_JUMP and not skip
                        and pos - old > PLAY_LEAD_SECONDS + (1 + PLAY_DRIFT) * max_gap):
                    self.takeover = "playhead_jumped_during_playback"
            # else: a fresh sample behind the baseline is the new baseline
        elif live and stopped and self.cursor_stopped and abs(pos - old) > STOPPED_JUMP_SECONDS:
            self.takeover = "playhead_moved_while_stopped"
        if (not exact and stopped and self.cursor_stopped and self.cursor_exact and old is not None
                and abs(pos - old) <= STOPPED_JUMP_SECONDS):
            pos, exact = old, True  # a rounded summary of the same spot never replaces the native value
        self.cursor_trusted = not self.mover and (self.cursor_trusted or now - self.own_at >= SETTLE_SECONDS)
        self.cursor_earliest = self.tool_start
        self.cursor, self.cursor_at, self.cursor_stopped, self.cursor_rolling = pos, now, stopped, rolling
        self.cursor_exact = exact

    def transport_seen(self, reply, playhead=True):
        # Observations are from the current turn only. An existing recording
        # is not a lock. Only an observed handover interrupts the old sequence.
        previous_handoff = self.takeover
        rid = reply.get("id")
        if self.watch:
            if playhead and (type(rid) is not int or rid <= 0):
                # Public transport summaries carry a decimal string. Use it
                # only for ordering, not as evidence of a native cursor sample.
                public_id = reply.get("request_id", rid)
                if (isinstance(public_id, str) and 0 < len(public_id) <= 20
                        and public_id.isascii() and public_id.isdecimal()):
                    public_id = int(public_id)
                if type(public_id) is int and 0 < public_id <= 0xffffffffffffffff:
                    rid = public_id
            # An archive may describe a *past* change of Play/Record. It cannot
            # establish a new playhead or poison the live replay suppression.
            if reply.get("recovered_from_archive") is True or (
                    type(rid) is int and 0 < rid and (rid <= self.cursor_id or rid < self.state_id)):
                return
            if type(rid) is int and rid > self.state_id:
                self.state_id = rid
            rid = reply.get("id")  # Only native frames may consume stopped_sample.
        after = reply.get("after")
        row = after if isinstance(after, dict) else reply
        rec = row.get("recording", reply.get("recording"))
        play = row.get("playing", reply.get("playing"))
        if type(rec) is bool:
            if self.recording is False and rec and (not self.takeover or self.transport_taken):
                self.takeover = "recording_started_during_batch"
            if (self.recording is True and not rec and reply.get("recovered_from_archive") is not True
                    and self.takeover in ("recording_started_during_batch", "recording_started")):
                # This is a live transport observation, not a request to
                # resume the previous take. Leave transport to the operator.
                self.takeover = "recording_ended_during_batch"
            self.recording = rec
        if type(play) is bool:
            if (self.playing is not None and self.playing != play
                    and not self.transport_origin and not self.takeover):
                self.takeover = "playback_changed_during_batch"
            self.playing = play
            if not play or self.recording:
                self.running_sample = None
        if playhead and self.watch:
            spot = _playhead(row)
            replay = spot is not None and any(abs(spot[0] - p) <= REPLAY_SECONDS for p in self.cursor_seen)
            if spot is not None:
                self.cursor_seen.append(spot[0])
            self._playhead_seen(reply, row, replay, reply.get("locators_and_punch"))
            if self.stopped_sample and spot and not self.mover and type(rid) is int and rid > self.stopped_sample[2]:
                # A qualified later native read supersedes the one-shot probe.
                # Do not attribute a change to a human, Cubase or another client.
                if not spot[1] or abs(spot[0] - self.stopped_sample[1]) > STOPPED_JUMP_SECONDS:
                    self.takeover = self.takeover or "transport_changed_after_stop"
                elif spot[1]:
                    self.cursor_trusted = True
                self.stopped_sample = None
        if self.takeover and previous_handoff != self.takeover:
            self.refresh = True

    @property
    def transport_taken(self):
        """The lasting handoff, independent of any simultaneous gesture."""
        return self.takeover in _TRANSPORT_ONLY

    @property
    def transport_only(self):
        """Effective scope for this reply, not a reason to change the next action."""
        return self.transport_taken and not self.drag_thread

    def changed_project(self):
        self._forget_playhead()
        self.refresh = True
        self.takeover = "active_project_changed"

    @property
    def busy(self):
        return bool((self.takeover and not self.transport_taken) or self.modal_open or self.unknown or self.receipt_pending or self.review_write
                    or self.drag_thread or self.pending_export or "export_pending" in self.pause_prints)

    def browser_busy312(self):
        # Closing a cached browser is an independent UI operation, including
        # when the final step was an explicit, non-interactive data edit.
        return bool(self.busy or (self.ui_thread and captured(self.ui_thread)))

    def modal_handoff(self):
        # Only this batch yields. Do not remember a window across independent calls.
        self.modal_open = self.refresh = True

    def invalidate(self):
        from .host import forget_active_project
        scope = batch_scope.current()
        if scope is not None:
            project_id = getattr(scope.project, "id", None) or self.project_id
            if project_id:
                scope.resume_project_id = project_id
            scope.reset()
        forget_active_project()
        # Do not join our entries across a possible human undo boundary.
        transaction.handoff()
        self.previous = self.names.copy()
        self.refresh = False
        self.refreshes += 1

    def finish(self, name, args, result):
        scope = batch_scope.current()
        if scope is not None and scope.project is not None:
            self.project_id = getattr(scope.project, "id", None) or self.project_id
        self.closed = True
        if self.mover:
            self.own_at = _clock()
        if not isinstance(result, dict):
            return
        transport = name in ("transport_read","transport_control")
        # A plain locate returns only before/after. A stop-move-resume result is
        # left to its in-tool observations: its `after` predates the resume.
        located = (name == "transport_control" and isinstance(result.get("after"),dict)
                   and "playback_pause" not in result)
        if isinstance(result.get("recording"),bool) or (transport and "playing" in result) or located:
            self.transport_seen(result, transport)
        if (located and args.get("action") == "set_position" and result.get("status") in ("applied","unchanged")
                and result.get("effect_verified") is True and self.cursor is not None
                and self.cursor_stopped and not self.takeover):
            # Natively verified while stopped: nothing of ours is still in flight.
            spot = _playhead(result["after"])
            if spot is not None and spot[1] and abs(spot[0] - self.cursor) <= STOPPED_JUMP_SECONDS:
                self.cursor_trusted = True
        if result.get("busy") is True and result.get("reason") == "modal_dialog_open":
            self.modal_handoff()
        if (self.unknown_request and result.get("recovered_from_archive") is True
                and result.get("outcome") == "retained" and str(result.get("request_id")) == self.unknown_request):
            self.unknown = False
            self.unknown_request = None
        if (name in batch_scope.PROJECT_TOOLS and name != "project_save" and result.get("outcome") != "not_submitted"
                and result.get("status") not in ("partial", "incomplete", "refused", "failed", "not_run", "templates_listed",
                                                 "unknown", "not_submitted", "busy", "needs_user")):
            self.project_id = result.get("project_id") if name != "project_close" else None
            if scope:
                scope.resume_project_id = self.project_id if self.refreshes else None
            self.recording = self.playing = None
            self._forget_playhead()
            self.cursor_id = self.state_id = 0
            self.cursor_scope.clear()
            self.names.clear()
            self.previous.clear()
            self.observations.clear()
            getattr(self, "_note_keys16", {}).clear()
            getattr(self, "_lane_keys16", {}).clear()
            getattr(self, "_mirrored_notes16", {}).clear()
            self.pause_prints.clear()
        part_id = result.get("part_id")
        if isinstance(part_id, str):
            self.names[part_id] = part_id
            alias = args.get("name" if name == "part_create" else "part")
            if isinstance(alias, str) and name in ("midi_read_notes", "midi_read_controls", "part_create"):
                self.names[alias] = part_id
                if self.refreshes:
                    self.previous[alias] = part_id
            if self.write and name.startswith("midi_") and result.get("status") not in ("refused", "not_run"):
                precise = getattr(self, "_note_keys16", {}).get(part_id)
                if not precise or precise.observed is not self.observations.get(part_id):
                    self.observations.pop(part_id, None)
        collab = result.get("collaboration")
        finished_export = False
        if name == "audio_export_render":
            if args.get("action") == "mixdown_start" and result.get("status") == "running" and result.get("job_id"):
                self.pending_export = result["job_id"]
                if self.unknown_request == str(self.pending_export):
                    # The timed-out request now has an explicit pollable identity.
                    self.unknown = False
                    self.unknown_request = None
                if "export_pending" not in self.pause_prints:
                    self.pause_prints.append("export_pending")
            if args.get("action") == "mixdown_poll":
                # A batch may start by polling the start request of an earlier call.
                # Its archived reply names the start separately from the native ticket.
                ask = args.get("job_id")
                owner = result.get("start_request_job_id", result.get("job_id"))
                same = ask is not None and str(ask) == str(owner)
                pending = self.pending_export
                if same and (pending is None or str(ask) == str(pending)):
                    running = any(result.get(k) in ("running","finishing","rendering","starting","pending")
                                  for k in ("status","state"))
                    waiting = (isinstance(collab, dict) and collab.get("pause") is True
                               and "export_pending" in (collab.get("reasons") or ()))
                    if running or waiting:
                        self.pending_export = ask
                        if "export_pending" not in self.pause_prints:
                            self.pause_prints.append("export_pending")
                    elif result.get("terminal") is True and (pending is not None or "start_request_job_id" in result):
                        finished_export = True
                        if pending is not None:
                            self.pending_export = None
                            self.pause_prints = [r for r in self.pause_prints if r != "export_pending"]
        if isinstance(collab, dict) and collab.get("pause") is True:
            for reason in collab.get("reasons") or ["mix_context_changed"]:
                if reason not in self.pause_prints:
                    self.pause_prints.append(reason)
            self.refresh = True
        # A terminal poll is a read that can settle (or lose) the original write.
        if self.write or finished_export:
            risk = receipt(result)
            if risk.unknown:
                rid = result.get("unknown_request_id", result.get("request_id"))
                if rid is None and finished_export:
                    rid = args.get("job_id")
                self.unknown_request = str(rid) if rid is not None else None
            self.unknown |= risk.unknown
            self.receipt_pending |= risk.pending
            # Ending an audition early leaves a partial *measurement*, not an
            # unverified edit. It must not be replayed, but does not own a write.
            observed = (name == "mixer_meters_read" and self.transport_taken
                        and result.get("status") == "partial" and result.get("reason") == self.takeover
                        and result.get("transport_after") in ("stopped", "not_owned")
                        and isinstance(result.get("audition"), dict)
                        and result["audition"].get("stop_request_id") is None)
            self.review_write |= risk.review and not observed

    async def before(self, name, args, write, *, browser_open=False, direct_track_preset=False, native_copy_paste=False, native_duplicate_tracks=False):
        batch_scope.begin_tool()
        self.write = write = write and not _read_only458(name,args)
        local = (name in ("media_search","wav_export_verify","mediabay_cache_search","smf_file_exchange")
                 or (name == "media_preview" and _offline_query458(name, args))
                 or (name=="synth_patch" and _offline_synth(args))
                 or (name in ("project_create","midi_compose") and _offline_query458(name,args)))
        # A pure status read is an observation, not a transport action of ours.
        status = name == "transport_control" and args.get("action") == "status"
        audition = (name == "mixer_meters_read" and args.get("play_from") is not None
                    and args.get("play_seconds") is not None and args.get("scope") != "range_loudness")
        self.uses_ui312 = not local and _uses_ui312(
            name, args, write, audition, browser_open=browser_open,
            direct_track_preset=direct_track_preset, native_copy_paste=native_copy_paste,
            native_duplicate_tracks=native_duplicate_tracks)
        defer = await self._boundary(name, args, write, local, status, audition)
        if defer is not None:
            return defer
        # A print may observe manual playback in its own preparation, before
        # it has sent anything. Keep the preceding step's observation until then.
        self.playing_at_entry = self.playing
        self.transport_origin = not local and _would_take_transport(name, args, audition)
        if self.mover and not self.closed:
            self.own_at = _clock()  # the previous tool raised. It ended no later than now
        self.cursor_back = None
        self.tool_start = _clock()
        self.watch, self.closed = True, False
        self.mover = self.transport_origin or bool(
            write and not local and not status
            and not (name.startswith(PLAYHEAD_NEUTRAL) or name in PLAYHEAD_NEUTRAL_TOOLS))
        self.cursor_pre = self.cursor_guard = None
        if self.mover:
            # An unrelated write never needs a post-Stop transport probe. Carry
            # the witness until an actual transport command can consume it.
            stopped = self.stopped_sample
            if stopped is not None and (audition or (name == "transport_control" and
                    args.get("action") in ("set_position","set_locators","play","stop"))):
                # A Stop may not yet be a settled baseline for jump detection.
                # Still pass its verified double to the native compare-and-act.
                self.stopped_sample = None
                self.cursor_guard = stopped[1]
            if self.cursor_trusted and self.cursor_stopped:
                self.cursor_pre = self.cursor
                if (name == "transport_control" or audition) and self.cursor_exact:
                    self.cursor_guard = self.cursor
            self.cursor_trusted = False
            self.loop = self.cursor_back = None  # our tool may toggle Cycle, set locators or move the cursor

    async def _boundary(self, name, args, write, local, status, audition):
        import anyio
        if local and not write:
            # No UI, read lease, or project identity needed. Leave any pending
            # refresh, export, or unresolved edit intact for the next host call.
            return None
        # A menu or drag is transient. Keep persistent project, playhead and
        # recording decisions intact when the gesture ends.
        held = self.takeover
        def gesture(thread):
            state = captured(thread)
            # Neither the HWND alone nor a mouse moving over a different
            # control owns this explicit data request. Cubase yields to actual
            # drags in native pickup and compares the live target at submit.
            if not self.uses_ui312 and state in (_CAPTURE, "manual_release_not_observed"):
                return None
            return state
        # Catch input capture that started AFTER the previous reply was sampled.
        # The identity belongs to this turn. Poll no window titles or pointer data.
        if self.ui_thread and not self.drag_thread and (not self.takeover or self.transport_taken) and not local:
            if gesture(self.ui_thread):
                self.drag_thread = self.ui_thread
        if self.refresh or self.drag_thread:
            if self.drag_thread:
                clock = time.monotonic()
                # Bounded grace, never inside a tool, lock or native call.
                active = gesture(self.drag_thread)
                for _ in range(0 if self.yielded_drag else 8):
                    delay = _release_delay(clock, active)
                    if not delay:
                        break
                    await anyio.sleep(delay)
                    active = gesture(self.drag_thread)
                if not active:
                    self.drag_thread = 0
                self.yielded_drag = bool(active)
                if active and (not held or held in _TRANSPORT_ONLY):
                    held = capture_reason(active)
                self.wait_ms += (time.monotonic() - clock) * 1000
            self.invalidate()
        if name == "track_preset" and args.get("action", "search") in ("search", "job"):
            return None
        if self.modal_open and not local and not (
                name == "expression_map" and args.get("action", "read") in ("read", "preview", "edit")):
            record = {"tool": name, "reasons": ["modal_dialog_open"]}
            self.deferred.append(record)
            return {"status": "not_run", "deferred_by_user_activity": True, "collaboration": record,
                    "busy": True, "reason": "modal_dialog_open",
                    "error": "Not submitted. Leave the dialog to the user and resume after they finish."}
        if name == "audio_export_render" and (args.get("action") in ("mixdown_status","mixdown_poll")
                or (args.get("action")=="mixdown_cancel" and not held)):
            return None
        # External map files do not touch the host, even during a print.
        if (name == "expression_map" and args.get("action", "read") in ("read", "preview", "edit")
                and not (write and (self.unknown or self.receipt_pending or self.review_write))):
            return None
        if held in _TRANSPORT_ONLY:
            defer_control = _would_take_transport(name, args, audition)
        elif held in ("recording_started_during_batch", "recording_started"):
            defer_control = write
        else:
            defer_control = write or name not in ("transport_read", "cubase_status", "project_history", "mixdown_status")
        if held and not local and not status and defer_control:
            reasons = [held]
            if self.unknown:
                reasons.append("previous_write_unknown")
            record = {"tool":name,"reasons":reasons}
            self.deferred.append(record)
            return dict(status="not_run",outcome="not_submitted",deferred_by_user_activity=True,
                        collaboration=record,retryable=False,automatic_retry_allowed=False,
                        error="Not submitted. Control returned to the user. Keep completed items, including manual edits.")
        if local and not (self.unknown or self.receipt_pending or self.review_write):
            return None
        if not write and (not self.pending_export or name in ("media_search", "wav_export_verify")):
            return None
        reasons = []
        if self.drag_thread:
            reasons.append(capture_reason(active))
        if self.unknown:
            reasons.append("previous_write_unknown")
        if self.receipt_pending:
            reasons.append("previous_receipt_pending")
        if self.review_write:
            reasons.append("previous_write_needs_review")
        if self.pending_export and (name != "audio_export_render" or args.get("action") != "mixdown_start"):
            reasons.append("export_pending")
        if name == "audio_export_render" and args.get("action") == "mixdown_start":
            reasons.extend(r for r in self.pause_prints
                           if not (r == "unexpected_silence" and args.get("expect_sound") is False))
        if not reasons:
            return None
        record = {"tool": name, "reasons": reasons}
        self.deferred.append(record)
        out = {"status": "not_run", "deferred_by_user_activity": True, "collaboration": record,
               "error": "Not submitted (" + ", ".join(reasons) + "). Check the affected targets before resuming."}
        if self.receipt_pending or self.review_write or self.unknown:
            out.update(retryable=False, automatic_retry_allowed=False)
        return out

    def summary(self):
        if not (self.takeover or self.modal_open or self.yields or self.refreshes or self.pause_prints or self.deferred
                or self.unknown or self.receipt_pending or self.review_write):
            return {}
        return {"ui_yields": self.yields, "handoffs": self.refreshes, "wait_ms": round(self.wait_ms, 1),
                **({"handed_back": self.takeover, "handoff_scope": "transport" if self.transport_only else "session",
                    **({"temporary_ui_gesture": True, "after_release_scope": "transport"}
                       if self.transport_taken and self.drag_thread else {})}
                   if self.takeover else {}),
                **({"unresolved_request_id": self.unknown_request} if self.unknown and self.unknown_request else {}),
                "print_warnings": self.pause_prints, "deferred_groups": len(self.deferred),
                "outcome_unknown": self.unknown, "receipt_pending": self.receipt_pending,
                "previous_write_needs_review": self.review_write, "reasons": sorted(
                    {r for d in self.deferred for r in d["reasons"]} | ({"modal_dialog_open"} if self.modal_open else set()))}


def direct_edit(fn):
    """Direct Studio MIDI loops have no outer MCP batch. Relinquish on
    a captured drag after the WHOLE tool returns and the mailbox unlocks."""
    @wraps(fn)
    def edit(*args, **kwargs):
        if _CURRENT.get() is not None or batch_scope.current() is not None:
            return fn(*args, **kwargs)
        with handoffs() as turn:
            result = fn(*args, **kwargs)
            if turn.refresh:
                turn.invalidate()
                clock = time.monotonic()
                active = turn.drag_thread and captured(turn.drag_thread)
                for _ in range(8):
                    delay = _release_delay(clock, active)
                    if not delay:
                        break
                    time.sleep(delay)
                    active = captured(turn.drag_thread)
                turn.wait_ms = (time.monotonic() - clock) * 1000
                if isinstance(result, dict):
                    result = {**result, "collaboration": {**turn.summary(), "pause": bool(active),
                              **({"capture": capture_reason(active)} if active else {})}}
            return result
    return edit
