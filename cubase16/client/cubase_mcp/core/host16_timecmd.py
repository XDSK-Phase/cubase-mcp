"""Tempo, time signatures, menu commands and the project view on Cubase 16 (lane timecmd).

The bridge serves the 15 wire, so the 15 code runs on it: adapters/tempo_ops.py edits and settles the receipt, facade.cubase_command
runs as on 15. The shared project_view_range body delegates its scoped writes to the 16 owner.
Reached through the lane routes while the bridge says it serves the operation (project_features tempo_edit_v1, time_signature_edit_v1,
command_dispatch_v1).
"""
from __future__ import annotations

from contextlib import contextmanager
from dataclasses import replace
from time import monotonic, sleep

from .mailbox import BridgeError

_TEMPO = ("set_tempo", "set_fixed_tempo", "edit_tempo_node", "add_tempo_node", "delete_tempo_node", "retain_tempo_edit",
          "undo_tempo_edit", "acknowledge_unverified_tempo_edit")
_METER = ("add_time_signature_event", "edit_time_signature_event", "delete_time_signature_event", "retain_time_signature_edit",
          "undo_time_signature_edit", "acknowledge_unverified_time_signature_edit")
_COMMANDS = ("list_native_commands", "query_command_state", "dispatch_command", "zoom_view")
_OPS = frozenset(_TEMPO + _METER + _COMMANDS)
_FLAG = {"tempo_edit": "tempo_edit_v1", "time_signature_edit": "time_signature_edit_v1", "cubase_command": "command_dispatch_v1",
         "transport_control": "command_dispatch_v1", "project_view_range": "command_dispatch_v1"}
# transport_control actions that 15 runs as a dispatched command (adapters/transport_ops.py _DISPATCH_TRANSPORT); Cycle has a route of
# its own on 16
_MOVES = ("step_bar_forward", "step_bar_back", "goto_end", "locate_next_marker", "locate_prev_marker", "to_left_locator",
          "to_right_locator")
_AT = {"to_left_locator": "left_seconds", "to_right_locator": "right_seconds"}
# commands that another 16 route runs and reads back
_ROUTED = frozenset({("Transport", "Cycle"), ("Edit", "Undo"), ("Edit", "Redo"), ("AddTrack", "Chord"),
                     ("MixConsole History", "Undo MixConsole Step"), ("MixConsole History", "Redo MixConsole Step")})


def _served(only, name) -> bool:
    found = (only.status.get("read_chain") or {}).get("project_features")
    return isinstance(found, dict) and found.get(_FLAG[name]) is True


def available(only, name, args, kwargs) -> bool:
    if not _served(only, name):
        return False
    action = args[0] if args else kwargs.get("action")
    if name == "transport_control":
        if action == "record":
            return True  # status inside the session decides, never a bare toggle
        if action == "locate_marker":
            # Both flags are dispatched by the same native owner on P198. Never fall back to an unscoped command.
            return _timer_features(only.status).get("command_dispatch_project_v1") is True
        return action in _MOVES or action in ("toggle_metronome", "return_to_zero")
    if name == "cubase_command":
        category = kwargs.get("category")
        if str(category or "").strip().casefold() == "mcp receipt":
            return False
        return action != "run" or (category, kwargs.get("command")) not in _ROUTED
    return True


def route(name, studio, only, args, kwargs):
    return {"tempo_edit": _tempo, "time_signature_edit": _meter, "transport_control": _transport, "cubase_command": _command,
            "project_view_range": _view}[name](studio, only, *args, **kwargs)


def _timer_features(status):
    chain = status.get("read_chain") if isinstance(status, dict) else None
    features = chain.get("project_features") if isinstance(chain, dict) else None
    return features if isinstance(features, dict) else {}


def _timer_receipt(session, queue, root, encoded, *, start_take=False):
    """Wait within the old 0.6 s observation budget. Query only, never enqueue a second command."""
    from urllib.parse import unquote_to_bytes
    from . import host16_ui_job as jobs
    from .batch_scope import fresh_reads
    rid = jobs._number(queue.get("id"))
    category, name = queue.get("category"), queue.get("command")
    key = jobs.owner(queue, category, name, scoped=True, expected=root)
    details = dict(request_id=str(rid) if rid else None, runs_on="host UI timer",
                   queued=True, automatic_retry_allowed=False)
    def uncertain(why):
        return dict(details, status="incomplete", outcome="unknown", effect_verified=False,
                    result_unknown=True, do_not_replay=True, error=why)
    intended = tuple(unquote_to_bytes(value).decode("latin-1") for value in encoded.split("|", 1))
    if (not key or rid != jobs._number(queue.get("queued_request")) or not category or not name
            or intended != (category, name)
            or queue.get("dispatch_attempted") is not False):
        return uncertain("Could not match the dispatch queue acknowledgment.")
    if start_take and (queue.get("start_take") is not True or queue.get("recovered_from_archive")):
        return uncertain("No live scoped start-recording acknowledgment.")
    deadline = monotonic() + 0.6
    observed = session.only.status
    for delay in (0.025, 0.055, 0.12, 0.2, 0.2):
        sleep(min(delay, max(0, deadline - monotonic())))
        try:
            with fresh_reads():
                status = session.real.call("status")
        except (BridgeError, ValueError, OSError, TimeoutError) as exc:
            return uncertain(str(exc))
        features = _timer_features(status)
        if (features.get("command_dispatch_project_v1") is not True or status.get("ok") is not True
                or any(status.get(k) != observed.get(k) for k in ("pid", "thread", "build_id"))):
            return uncertain("The host changed or the dispatch receipt was unavailable.")
        job = features.get("command_dispatch_job")
        if (not isinstance(job, dict) or (jobs._number(job.get("request")), job.get("category"),
                job.get("command")) != key[:3] or jobs._scope(job) != key[3:]):
            return uncertain("No matching command receipt in the original project.")
        if start_take and (not _can_start_take(features) or job.get("start_take") is not True
                           or status.get("recovered_from_archive") or job.get("recovered_from_archive")):
            return uncertain("The live start-recording receipt is missing.")
        if status.get("recovered_from_archive"):
            details["recovered_from_archive"] = True
        details["command_dispatch_job"] = job
        phase = job.get("state")
        if (phase == "refused" and job.get("dispatch_attempted") is False
                and job.get("outcome") == "not_submitted" and job.get("result_unknown") is not True):
            return dict(details, status="refused", dispatch_attempted=False, outcome="not_submitted",
                        effect_verified=False, error=job.get("error") or "The queued command was not dispatched.")
        if phase == "returned" and job.get("dispatch_attempted") is True and not job.get("error") and not job.get("result_unknown"):
            # The host's return code alone is not evidence of a musical effect.
            return dict(details, dispatch_attempted=True)
        if phase not in ("queued", "running") or job.get("error") or job.get("result_unknown"):
            return uncertain(job.get("error") or "The outcome of the command was not observable.")
        if monotonic() >= deadline:
            break
    return uncertain("The original command is still pending. Do not issue it again.")


class _Lane:
    """The session the 15 code sees: the operations of this lane go to the bridge as they are, all others as before."""

    def __init__(self, session):
        self.session = session

    def __getattr__(self, name):
        return getattr(self.session, name)

    @property
    def timeout(self):
        return self.session.timeout

    @timeout.setter
    def timeout(self, value):
        self.session.timeout = value

    def project_reads16(self, project, operations):
        # host.project_reads looks up this hook on type(session), not on the instance.
        # A 16 individual read must never be advertised as a 15 History bracket.
        from . import host16_reads as R
        s = self.session
        if (s.turn.tool != "project_view_range" or operations != (R.GRID,)
                or R.TEMPO not in s.only.enabled):
            return s.project_reads16(project, operations)
        # A bar range needs both maps. Use the same Session16 scope checks and one-shot
        # conversion cache as MIDI coordinates. bound_project16 returns a capabilities
        # copy, so the cache key must be the session's original bound Project object.
        grid, clock = s.project_reads16(project, (R.GRID, R.TEMPO))
        a, b = (row.get("timebase_scope") or {} for row in (grid, clock))
        if a and b and a.get("scope_epoch") != b.get("scope_epoch"):
            from .host16_context import _missing
            _missing(s, clock)
        s.pin_coordinate_frame(s.project, grid, clock)
        return [grid]

    def bound_project16(self):
        project = self.session.bound_project16()
        return replace(project, capabilities=project.capabilities | _OPS)

    def call(self, command, *, writes=False, checkpoint=None, **more):
        op = command.partition(":")[0]
        if op not in _OPS:
            return self.session.call(command, writes=writes, checkpoint=checkpoint, **more)
        scoped = (op == "dispatch_command" and writes and
                  _timer_features(self.session.only.status).get("command_dispatch_project_v1") is True)
        start_take = self.__dict__.get("record_start") is True
        if start_take and (not scoped or command != "dispatch_command:Transport|Record" or
                           not _can_start_take(_timer_features(self.session.only.status))):
            raise BridgeError("A project-bound start-recording command is unavailable. No command sent.")
        if scoped:
            root = self.session.project.root.lower().removeprefix("0x").lstrip("0")
            encoded = command.partition(":")[2]
            command += f":expected_root={root}"
            if start_take:
                command += ":start_take=1"
            elif self.__dict__.get("tempo_mode_goal") in ("fixed","track"):
                command += ":tempo_fixed=" + ("1" if self.tempo_mode_goal == "fixed" else "0")
        reply = self.session.native(command, writes=writes, checkpoint=checkpoint)
        if scoped and reply.get("ok") is True and reply.get("queued") is True:
            result = _timer_receipt(self.session, reply, root, encoded, start_take=start_take)
            reply = dict(reply, timer_receipt=result)
        if op.startswith("undo_") and reply.get("ok") is True:
            self.session.turn.pending_receipt = None      # the edit is gone and its receipt with it
        return reply


class _Mail:
    def __init__(self, mailbox):
        self.mailbox = mailbox

    def __getattr__(self, name):
        return getattr(self.mailbox, name)

    @contextmanager
    def session(self, *args, **kwargs):
        with self.mailbox.session(*args, **kwargs) as session:
            yield _Lane(session)


def _edit(studio, only, tool, call):
    """One 15 edit on a Session16. An edit that stays unverified is reported with its open receipt."""
    from ..facade16 import _with_session

    def run(session):
        lane = _Lane(session)
        out = call(lane, lane.bound_project16())
        if session.turn.pending_receipt is not None:
            from .host16_receipts import unsettled
            return unsettled(session.turn.pending_receipt, out)
        return out
    return _with_session(studio, only, tool, run)


def _tempo(studio, only, action, *, project_id=None, bpm=None, position=None, curve_type=None, checkpoint=None, mode=None):
    from ..adapters.tempo_ops import edit_tempo
    from ..musical_notation import parse_position
    from .music import Position, ProjectSeconds, resolve_tick

    def run(session, project):
        if project_id is not None and project.id != project_id:
            raise BridgeError("The active project changed before tempo setup.")
        if action == "set_mode":
            if any(arg is not None for arg in (position, bpm, curve_type)):
                raise ValueError("Use set_mode for the switch and a following set_tempo or edit_node for BPM. Both can be steps of one cubase_batch.")
            from .tempo_mode import set_mode
            return set_mode(session, project, mode, checkpoint)
        if mode is not None:
            raise ValueError("Use mode with action='set_mode'.")
        tick = seconds = None
        if position is not None:
            parsed = parse_position(position, allow_seconds=True)
            if isinstance(parsed, ProjectSeconds):
                seconds = parsed.project_seconds
            else:
                tick = float(resolve_tick(parsed, session.time_base()[0] if isinstance(parsed, Position) else None))
        return edit_tempo(session, project, action, bpm=bpm, project_tick=tick, seconds=seconds, curve_type=curve_type,
                          checkpoint=checkpoint)
    return _edit(studio, only, "tempo_edit", run)


def _meter(studio, only, action, bar, *, numerator=None, denominator=None, checkpoint=None):
    from ..adapters.tempo_ops import edit_time_signature
    if type(bar) is not int or bar < 1:
        raise ValueError("bar must be a 1-based positive integer (bar 1 = project start).")
    exists = "time_signature_event_already_exists_at_bar"

    def run(session, project):
        def send(what):
            return edit_time_signature(session, project, what, bar - 1, numerator=numerator, denominator=denominator, checkpoint=checkpoint)
        try:
            out = send(action)
        except (BridgeError, ValueError) as exc:
            if action != "add" or exists not in str(exc):
                raise
            out = {"error": exists}
        if action == "add" and exists in str(out.get("error") or ""):      # as 15 (facade.time_signature_edit)
            session.turn.refusal = None
            out = {**send("edit"), "note": f"Bar {bar} already had a time signature, so it was edited instead of adding a second one."}
        return out
    return _edit(studio, only, "time_signature_edit", run)


def read_transport(session):
    """The transport state. After a host fault the bridge makes no more host calls, but it still answers this memory read (as 15,
    where reads stay when writes are refused), so the user can be told whether Cubase is playing."""
    try:
        return session.ladder.read_transport()
    except BridgeError as first:
        if first.outcome == "unknown":
            raise
        try:
            reply = session.native(f"inspect_transport_playback:stop:{session.project.wire}")
        except BridgeError:
            raise first from None
        state = reply.get("after")
        if reply.get("ok") is not True or reply.get("active_root") != session.project.root or not isinstance(state, dict):
            raise first
        return {**{k: state.get(k) for k in ("playing", "recording", "position_seconds")}, "limited_read": str(first)}


class _Native:
    """What core/transport.py asks for, on the operations of 16: they carry the project, so its later gate read is not needed."""

    def __init__(self, session):
        self.session, self.reached = session, False

    def call(self, command, *, writes=False, checkpoint=None, **_):
        project = self.session.project
        if command == "transport_status":
            return {"ok": True, "read_only": True, "position_unit": "seconds", **read_transport(self.session)}
        if command == "inspect_native_project_activation_gate":
            return {"ok": True, "registry_stable": True, "broker_matches_active_root": True, "broker_project_root": project.root}
        reply = self.session.native(f"{command}:{project.wire}", writes=writes, checkpoint=checkpoint)
        if reply.get("ok") is True and reply.get("already_at_target") is True:   # the playhead got there after the read: nothing was sent
            self.reached = True
            return {**reply, "accepted": True}
        return reply


def _to_zero(studio, only, checkpoint):
    """15's own return_to_zero: during playback Cubase plays on from the start, so 0 to 0.5 s counts (core/transport.py:50-51)."""
    from ..facade16 import _with_session
    from .transport import transport

    def run(session):
        native = _Native(session)
        out = dict(transport(native, "return_to_zero", checkpoint, expected_root=session.project.root))
        if native.reached and out["status"] == "applied":
            out["status"] = "unchanged"; out.pop("request_id", None)
        if "reason" in out:
            out["note"] = out.pop("reason")
        grid, tempo, _ = session.time_base()
        studio._annotate_seconds(out, float(out["position_seconds"]), grid, tempo)
        return out
    return _with_session(studio, only, "transport_control(return_to_zero)", run)


def _marker_destination(session, slot):
    """An optional witness, never a substitute for Cubase's active marker track."""
    from . import host16_reads as R
    from .batch_scope import fresh_reads
    from .host16_context import _bound
    project = session.project
    if R.MARKERS not in session.only.enabled:
        return None
    with fresh_reads():
        reply = session.call(f"{R.MARKERS}:{project.wire}")
    if isinstance(reply, dict) and (not _bound(project, reply) or reply.get("project_root", project.root) != project.root):
        raise BridgeError("Marker inspection returned for a different active project.")
    if not isinstance(reply, dict) or reply.get("ok") is not True or reply.get("complete") is not True:
        return None
    columns = reply.get("seconds_columns")
    column = columns.get("start_seconds") if isinstance(columns, dict) else None
    tracks = reply.get("tracks")
    if (not isinstance(column, dict) or column.get("served") is not True
            or not isinstance(tracks, list) or len(tracks) != 1 or not isinstance(tracks[0], dict)):
        return None
    track = tracks[0]
    markers = track.get("markers")
    if not isinstance(markers, list) or not all(isinstance(m, dict) for m in markers):
        return None
    matches = [m for m in markers if m.get("type") == "position"
               and type(m.get("marker_id")) is int and m["marker_id"] == slot]
    if len(matches) != 1:
        return None
    item = matches[0]
    target = item.get("start_seconds")
    if (not R._num(target) or not isinstance(track.get("track_ref"), str) or not track["track_ref"]
            or not isinstance(item.get("event_ref"), str) or not item["event_ref"]):
        return None
    clock = track.get("marker_time_base")
    tick = None
    if clock is not None:
        if (not isinstance(clock, dict) or clock.get("unit") != "project_ticks_480" or
                type(clock.get("domain_type")) is not int or clock["domain_type"] != 0 or
                clock.get("seconds_served") is not True or not R._num(item.get("project_tick")) or
                item["project_tick"] != item.get("native_start_raw")):
            return None
        tick = item["project_tick"]
    return project.id, track["track_ref"], item["event_ref"], tick, target


# Included in host16_timecmd only. Transport|Record is a toggle in Cubase.
def _can_start_take(features):
    return (features.get("command_dispatch_project_v1") is True
            and features.get("record_start_v1") is True)


def _start_recording(session, checkpoint):
    from .batch_scope import fresh_reads
    # Ladder.read_transport returns only "after". Preserve archive provenance
    # through that projection for this operation, on this mailbox session.
    real = session.real
    previous = getattr(real, "_take_archives403", None)
    archives = real._take_archives403 = []
    try:
        with fresh_reads():
            return _record_once403(session, checkpoint, archives)
    finally:
        if previous is None:
            del real._take_archives403
        else:
            real._take_archives403 = previous


def _record_once403(session, checkpoint, archives):
    from ..adapters.transport_ops import _dispatch_command
    from . import cooperation
    from .host16_ui_job import _number, root_for

    project = session.project
    base = dict(action="record", project_id=project.id, automatic_retry_allowed=False)
    def fields(frame):
        return {k: frame[k] for k in ("playing", "recording", "position_seconds") if k in frame}
    def uncertain(reason, **more):
        return dict(base, status="incomplete", outcome="unknown", effect_verified=False,
                    result_unknown=True, error=reason, **more)

    turn = cooperation.current()
    before = session.ladder.read_transport()
    if archives or before.get("recovered_from_archive") or session.only.status.get("recovered_from_archive"):
        raise BridgeError("A fresh transport read is required to start recording. No command sent.")
    if turn and (turn.takeover or turn.project_id not in (None, project.id)):
        reason = turn.takeover or "active_project_changed"
        return dict(base, **turn.hand_back("transport_control", reason), submitted=False, started=False)
    if before.get("recording") is True:
        return dict(base, **fields(before), status="unchanged", submitted=False, effect_verified=True,
                    recording_before=True, started=False)
    if not _can_start_take(_timer_features(session.only.status)):
        raise BridgeError("This bridge cannot start a project-bound take. No command sent.")
    lane = _Lane(session)
    lane.record_start = True
    reply = _dispatch_command(lane, "Transport", "Record", checkpoint)
    rid = _number(reply.get("id"))
    base.update(request_id=str(rid) if rid else None, recording_before=before.get("recording"),
                started=None, do_not_replay=True)
    receipt = reply.get("timer_receipt")
    if archives or reply.get("recovered_from_archive"):
        return uncertain("Archived recording receipt. Check transport_read and do not replay.",
                         recovered_from_archive=True)
    if not isinstance(receipt, dict) or not receipt or receipt.get("recovered_from_archive"):
        return uncertain("No recording receipt. Check transport_read and do not replay.")
    base.update(receipt)
    same = receipt.get("status") == "refused" and receipt.get("error") == "take_already_started"
    if not same and receipt.get("status") in ("incomplete", "refused"):
        return base
    job = receipt.get("command_dispatch_job") or {}
    # _timer_receipt already matched the request, epoch, root, native command
    # and build. A user-recorded take after our timer returned is not ours.
    if not (rid and job.get("project_root") == root_for(base)
            and _number(job.get("request")) == rid and job.get("start_take") is True
            and not job.get("recovered_from_archive")):
        return uncertain("No matching recording job. Check transport_read and do not replay.")
    immediate = (not same and before.get("recording") is False
                 and receipt.get("dispatch_attempted") is True
                 and type(job.get("native_result")) is int and job["native_result"] == 0
                 and job.get("recording_after_dispatch") is True)
    if (immediate and turn and turn.watch and turn.transport_origin and not turn.closed
            and not turn.takeover and turn.project_id in (None, project.id)
            and turn.recording is False and max(turn.cursor_id, turn.state_id) <= rid):
        # _note_transport runs inside the next real mailbox read, before
        # Turn.finish. Record the live timer observation now. Never erase a
        # handoff. Only an independent *fresh* read can report applied.
        turn.recording = True
        turn.running_sample = turn.stopped_sample = None
    try:
        after = session.ladder.read_transport()
    except (BridgeError, OSError, ValueError, TimeoutError) as exc:
        return uncertain(str(exc))
    if archives or after.get("recovered_from_archive"):
        return uncertain("Live recording readback unavailable. Do not replay.", recovered_from_archive=True)
    base.update(fields(after))
    if same:
        if after.get("recording") is not True:
            return base
        base.pop("error", None)
        return dict(base, status="unchanged", started=False, submitted=False, effect_verified=True)
    if immediate and after.get("recording") is True:
        return dict(base, status="applied", started=True, submitted=True, effect_verified=True)
    return dict(base, status="unconfirmed", outcome="unknown", result_unknown=True,
                effect_verified=False, submitted=True,
                note="The timer and a fresh transport read did not both confirm this take. "
                     "Check transport_read, including after pre-count. Do not send Record again.")


def _transport(studio, only, action, *, marker_slot=None, position=None, left=None, right=None, seconds=None, left_seconds=None,
               right_seconds=None, checkpoint=None):
    """15 extended_transport: dispatch, then read the transport until it moved (0.6 s as there)."""
    from ..adapters.transport_ops import _DISPATCH_TRANSPORT, _dispatch_command
    from ..facade16 import _with_session
    if action == "record":
        return _with_session(studio, only, "transport_control(record)", lambda s: _start_recording(s, checkpoint))
    if action == "return_to_zero":
        return _to_zero(studio, only, checkpoint)
    numbered = action == "locate_marker"
    if numbered:
        if type(marker_slot) is not int or not 1 <= marker_slot <= 9:
            raise ValueError("action='locate_marker' requires marker_slot from 1 to 9.")
        category, command, moves = "Transport", f"To Marker {marker_slot}", True
    else:
        category, command, moves = _DISPATCH_TRANSPORT[action]
    key = "position_seconds" if moves else "metronome_enabled"
    base = {}

    def run(session):
        lane, before = _Lane(session), session.ladder.read_transport()
        # The native command chooses the marker (including multiple tracks or playback).
        # Only one unchanged, timed position marker can verify the cursor destination.
        marker = None
        same_marker = False
        if numbered and before.get("playing") is False and before.get("recording") is False:
            marker = _marker_destination(session, marker_slot)
            if marker and type(before.get(key)) in (float, int) and abs(before[key] - marker[-1]) <= 1e-6:
                base["grid"], base["tempo"], _ = session.time_base()
                return dict(action=action, project_id=session.project.id, marker_slot=marker_slot, status="unchanged",
                            playing=False, recording=False, position_seconds=before[key], target_seconds=marker[-1],
                            effect_verified=True, **({"target_tick": marker[-2]} if marker[-2] is not None else {}))
        goal = before.get(_AT.get(action))
        if goal is not None and before.get(key) == goal and before.get("playing") is False:   # 15 sends it and waits 0.6 s for a move
            base["grid"], base["tempo"], _ = session.time_base()
            return {"action": action, "status": "unchanged", "playing": False, "recording": before.get("recording"), key: goal}
        reply = _dispatch_command(lane, category, command, checkpoint)
        receipt = reply.get("timer_receipt") or {}
        submitted = dict(action=action, request_id=str(reply["id"]), project_id=session.project.id)
        if numbered:
            submitted.update(marker_slot=marker_slot, position_before_seconds=before.get("position_seconds"))
            if marker:
                submitted.update(target_seconds=marker[-1])
                if marker[-2] is not None:
                    submitted.update(target_tick=marker[-2])
        submitted.update(receipt)
        if receipt.get("status") in ("incomplete", "refused"):
            return submitted
        deadline, after, changed = monotonic() + 0.6, before, False
        while not changed and monotonic() < deadline:
            if not receipt:
                sleep(0.05)
            try:
                after = session.ladder.read_transport()
                if numbered and marker:
                    same_marker = _marker_destination(session, marker_slot) == marker
            except (BridgeError, OSError, ValueError) as exc:
                return dict(submitted, status="incomplete", result_unknown=True, do_not_replay=True, effect_verified=False,
                            automatic_retry_allowed=False, outcome="unknown", error=str(exc))
            old, new = before.get(key), after.get(key)
            if not moves:
                changed = type(old) is bool and type(new) is bool and new is not old
            elif (before.get("playing") is False and after.get("playing") is False
                  and before.get("recording") is not True and after.get("recording") is not True
                  and type(old) in (int, float) and type(new) in (int, float)):
                if numbered:
                    changed = bool(marker and same_marker and before.get("recording") is False
                                   and after.get("recording") is False and abs(new - marker[-1]) <= 1e-6)
                elif action in _AT:
                    changed = (type(goal) in (int, float) and goal == after.get(_AT[action])
                               and abs(new - goal) <= 1e-6 and abs(old - new) > 1e-6)
                elif action in ("step_bar_back", "locate_prev_marker"):
                    changed = new < old - 1e-6
                else:
                    changed = new > old + 1e-6
            if numbered or receipt or moves and before.get("playing") is True:
                break
        out = {**submitted, "status": "applied" if changed else "unconfirmed" if receipt else "queued",
               "effect_verified": changed, "playing": after.get("playing"),
               "recording": after.get("recording"), "position_seconds": after.get("position_seconds")}
        if not changed:
            out.update(automatic_retry_allowed=False, do_not_replay=True,
                       note="Dispatch and the requested move are different. Check the current transport before any new action.")
        if numbered:
            if changed and abs(old - new) <= 1e-6:
                out.update(status="unchanged")
            if not changed:
                out.update(note="Cubase was asked to locate the position marker. Its landing could not be "
                           "verified on a single current marker track with confirmed seconds. The observed "
                           "cursor position alone is not proof of the target. Do not replay the command.")
        if not moves:
            out.update(project_id=session.project.id, metronome_before=before.get(key), metronome_enabled=after.get(key))
            if not changed:
                out.update(status="unconfirmed", note=f"Cubase queued {command}. A flip on the original project was not confirmed. "
                                                      "Read metronome state before submitting another toggle.")
        try:
            base["grid"], base["tempo"], _ = session.time_base()
        except (BridgeError, OSError, ValueError) as exc:
            # This last operation supplies display coordinates only.
            out.update(position_unavailable=str(exc), automatic_retry_allowed=False, do_not_replay=True)
        return out
    out = _with_session(studio, only, f"transport_control({action})", run)
    if moves and "grid" in base and type(out.get("position_seconds")) in (int, float):
        studio._annotate_seconds(out, float(out["position_seconds"]), base.get("grid"), base.get("tempo"))
    return out


def _body(studio, only, tool, call):
    """The 15 body of a tool. What it reads for itself comes from the 16 tools of the same name."""
    from .. import facade16

    class View(facade16._View):
        from . import host16_ui_job as _jobs16
        _timer_scoped16 = _timer_features(only.status).get("command_dispatch_project_v1") is True

        def _command_readback(self, category):
            if category == "AddTrack":
                try:
                    snapshot = studio.project_overview(include_mixer=False, include_inserts=False)
                    self._track_rows16 = snapshot.get("tracks") or ()
                    before = self._jobs16.track_state(snapshot)
                    if before.get("project_id") and self.mailbox._turn.project_id is None:
                        self.mailbox._turn.project_id = before["project_id"]
                    return before
                except BridgeError:
                    return None
            if category == "Transport":
                try:
                    tr = studio.transport_read()
                    if tr.get("project_id") and self.mailbox._turn.project_id is None:
                        self.mailbox._turn.project_id = tr["project_id"]
                    return {k: tr.get(k) for k in ("playing", "recording", "position", "cycle", "position_seconds",
                                                   "project_id", "locators_and_punch", "metronome_enabled")}
                except BridgeError:
                    return None
            return type(studio)._command_readback(studio, category)

    for name in ("status", "arrangement_read", "transport_read", "transport_control", "project_close", "window_capture"):
        setattr(View, name, (lambda n: lambda self, *a, **k: getattr(studio, n)(*a, **k))(name))

    if tool == "project_view_range":
        from .host16_view_owner import ViewOwner, set_view_locators
        View.transport_control = set_view_locators

    def run(view):
        if tool == "project_view_range":
            view._view_owner16 = ViewOwner(view.mailbox._turn)
        view.mailbox = _Mail(view.mailbox)
        out = call(view)
        if tool == "cubase_command" and isinstance(out, dict) and out.get("category") == "AddTrack":
            view._jobs16.add_track_details(out, view.__dict__.get("_track_rows16", ()))
        studio._command_waiting = view.__dict__.get("_command_waiting", studio._command_waiting)   # answered by a later call
        return out
    return facade16._run(studio, only, tool, run, View)


def _command(studio, only, action, **kw):
    # The public wrapper already bound the 16 candidate before entering
    # this lane. Its scoped Session16 now returns a Project (as it should)
    # rather than raising the initial ReadChainOnly routing signal again.
    from ..facade16 import _plain
    out = _body(studio, only, "cubase_command", lambda v: _plain(v.cubase_command)(v, action, **kw))
    # A "safe" menu command can still show a window (side283a/019). Advertise
    # the non-interactive operation BEFORE dispatch. Never replay an issued command.
    if action == "state" and isinstance(out, dict) and (kw.get("category"), kw.get("command")) == ("AddTrack", "Sampler"):
        out["native_modal_risk"] = out.get("bridge_modal_risk")
        out.update(bridge_modal_risk=True, opens_dialog=True)
        flags = ((only.status or {}).get("read_chain") or {}).get("project_features") or {}
        if flags.get("track_create_sampler_v1") is True:
            out["direct_create"] = {"tool": "tracks_create", "args": {"tracks": [{"kind": "sampler", "name": "Sampler"}]}}
    if (action == "state" and isinstance(out, dict) and (kw.get("category"), kw.get("command")) == ("AddTrack", "Drum")
            and _timer_features(only.status).get("track_create_drum_v1") is True):
        out["direct_create"] = {"tool": "tracks_create", "args": {"tracks": [{"kind": "drum", "name": "Drum"}]}}
    return out


def _view(studio, only, **kw):
    from ..facade16 import _plain
    return _body(studio, only, "project_view_range", lambda v: _plain(v.project_view_range)(v, **kw))
