"""Existing volume values on 16. One turn, one stopped observation, explicit releases.

Re-use the normal 15 planner, grouping, editor, preview and receipts. This
adapter only owns the stricter native W6/W7 volume value wire and its proof.
"""
from __future__ import annotations

from copy import deepcopy
import math
import re

from . import host16_contract as C
from . import host16_observation as O
from . import host16_outcomes as outcomes
from .mailbox import BridgeError
from .host16_observation import exact, integer, need

PREVIEW = "preview_channel_automation_points"
EDIT = "edit_channel_automation_points"
RETAIN = "retain_channel_automation_points"
HEX = r"[1-9a-f][0-9a-f]{0,15}"
_ROW = re.compile(r"2,(" + HEX + r"),0,((?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?)")


INLINE_ADD = "automation_points_inline_curves_v1"
INLINE_MIXED = "automation_mixed_curves_v1"


def inline_extensions(only):
    flags = (((getattr(only, "status", None) or {}).get("read_chain") or {}).get("project_features") or {})
    if (flags.get("automation_point_rows_v1") is not True or flags.get("automation_curves_v1") is not True
            or flags.get("channel_automation_point_edit_v1") is False):
        return set()
    return {name for name in (INLINE_ADD, INLINE_MIXED) if flags.get(name) is True}


def require_inline(only, rows, can=None):
    if not any("curve" in r for r in rows):
        return
    supplied = inline_extensions(only)
    # Mixed includes inserts in the same aggregate. A pure insert from add_points is
    # planned by inline_curves.supported, a range replacement by inline_curves.mixed.
    need(INLINE_MIXED in supplied or INLINE_ADD in supplied and all(r["action"] == 1 for r in rows),
         "this bridge does not advertise inline curves for those point edits")
    if can is not None:
        need(can.get("curves") is True, "native curve edits are unavailable on this bridge")
        profile = can.get("inline_curves")
        if profile is not None:
            need(isinstance(profile, dict) and type(profile.get("shape_only_action")) is int
                 and profile["shape_only_action"] == 6 and all(integer(profile.get(k), 1)
                  for k in ("simple_calls", "bezier_calls")), "invalid native inline curve report")


def applicable(target, action, kwargs):
    return (target == "channel_lane" and kwargs.get("parameter_key") == "volume"
            and (action == "edit_points" or (action == "edit_point" and kwargs.get("position") is None
                 and any(kwargs.get(f) is not None for f in ("linear_gain", "db")))))


def _entry(table):
    # No second route once the capability has been advertised.
    group = table.raw.get("automation")
    need(isinstance(group, dict), "missing automation report")
    exact(group.get("cooperative_point_values"), version=1, edit_action=2, requires_same_observation_for_undo=True,
          ordered_frame_exact=True, history_and_mix_pinned=True)
    exact(group, receipt=None, lane_receipt=None, offline_test_hooks_compiled=False)
    need("receipt" in table.raw, "missing native MIDI receipt state")
    midi = table.raw["receipt"]
    need(midi is None or (isinstance(midi, dict) and midi.get("interaction_bound") is False),
         "preserving a trial MIDI Undo witness or an older bridge's unclassified witness. "
         "A regular finished MIDI edit does not require Undo")
    exact(table.raw, offline_test_hooks_compiled=False, edit_rungs_reachable=True,
          edit_rungs_refusal=None, acquisition_confirmed_by_data=True)
    return group


def _gesture_path(table, stage, *, ready=False):
    # R23 requires an actual one-point undo to raise W7. R24 uses the
    # same W4 preview as W6. Neither path needs transport or other proofs.
    stages = table.raw.get("stages")
    need(isinstance(stages, list), "missing volume stage rows")
    for level in range(6, stage + 1):
        rows = [r for r in stages if isinstance(r, dict) and r.get("write_level") == level]
        need(len(rows) == 1, f"missing or ambiguous W{level} stage")
        row = rows[0]
        exact(row, write_level=level, base_level=4 if level == 6 else 6)
        proof = row.get("proof")
        need(proof == "automation_preview_passed" or
             (level == 7 and proof == "automation_edit_undone_by_receipt"), f"unexpected W{level} proof")
        need(type(row.get("granted")) is bool and type(row.get("proof_held")) is bool,
             f"missing W{level} grant or proof state")
        if ready or row["granted"]:
            exact(row, granted=True, proof_held=True, refused=None)


def _no_write(reason, reply=None):
    return BridgeError(f"Cubase 16 volume gesture stopped before submission ({reason}).",
                       outcome="not_submitted", request_id=reply.get("id") if isinstance(reply, dict) else None)


def begin(session):
    """Select one route before even resolving a target or reading a preview."""
    ladder = session.ladder
    try:
        table = ladder.table(fresh=True)
        group = table.raw.get("automation")
        if not isinstance(group, dict) or "cooperative_point_values" not in group:
            # Older clients and bridges keep their previous path. A failed v1 check can never drop into it.
            return None
        _entry(table)
        if not table.held(1):
            ladder.ensure(1, _just_read=table)
            table = ladder.table(fresh=True)
            _entry(table)
        O.available_form(table, PREVIEW, 1)
        observation, previous = O.capture(session, table)
        return Gesture(observation, previous)
    except (ValueError, TypeError, KeyError, OSError) as exc:
        raise _no_write(str(exc)) from exc


def _finite(x):
    return type(x) in (float, int) and math.isfinite(x)


def _points(frame):
    need(isinstance(frame, dict) and isinstance(frame.get("points"), list)
         and all(type(frame.get(k)) is str and re.fullmatch(HEX, frame[k]) for k in ("owner", "lane", "frame")),
         "incomplete point frame")
    points = {}
    for p in frame["points"]:
        need(isinstance(p, dict) and type(p.get("point_id")) is str and re.fullmatch(HEX, p["point_id"])
             and p["point_id"] not in points and _finite(p.get("project_tick"))
             and _finite(p.get("linear_gain")) and _finite(p.get("native_float_value")), "invalid point frame")
        points[p["point_id"]] = p
    return points


def _clock(d, frame):
    """Carry ticks as-is. Only qualified seconds may reach an older point-receipt formatter."""
    exact(d, time_domain="stored_project_ticks_480")
    seconds = d.get("time_unit") == "project_canonical_seconds"
    exact(d, time_unit="project_canonical_seconds" if seconds else "stored_native_ticks",
          seconds_source="time_base_replica_from_stored_ticks" if seconds else None)
    for p in _points(frame).values():
        need("context_scalar_time" in p and (_finite(p["context_scalar_time"]) if seconds
                                             else p["context_scalar_time"] is None), "invalid automation time")
        need("project_seconds" not in p or p["project_seconds"] == p["context_scalar_time"],
             "conflicting automation seconds")
    return d["time_unit"]


def _changed(before, after, proposed):
    old, new = _points(before), _points(after)
    exact(after, owner=before["owner"], lane=before["lane"])
    need(list(old) == list(new) and proposed.keys() <= old.keys(), "ordered point identities changed")
    for pid, a in old.items():
        b = new[pid]
        if pid not in proposed:
            need(a == b, "an unrelated point changed")
            continue
        stable = lambda x: {k: v for k, v in x.items() if k not in ("native_float_value", "linear_gain")}
        need(stable(a) == stable(b), "point position, shape or metadata changed")
        need(abs(b["linear_gain"] - proposed[pid]) <= 8e-7 * proposed[pid], "different gain on readback")


def _one_step(data, previous, pid):
    exact(data, history_before=previous, modified_before=previous["modified"], modified_after=True)
    h = O.idle_history(data.get("history_after"))
    need(type(h.get("undo_count")) is int and h["undo_count"] > 0
         and h["undo_count"] - previous["undo_count"] in (0, 1), "not one new undo step")
    exact(h, redo_count=0, redo_top=None, modified=True,
          saved_top_is_top=False, pool_modified_bit=previous["pool_modified_bit"])
    need(h["history_token"] != previous["history_token"], "stale undo history")
    label = data.get("label")
    need(isinstance(label, str) and re.fullmatch(rf"Codex channel automation {pid} [1-9]\d* {data['receipt']}", label),
         "missing scoped history entry")
    exact(h.get("top"), label=label, label_read=True, label_truncated=False, label_why=None, class_is_GAction=True)
    return h


class Gesture:
    _edit_ops = (EDIT,)
    _release_ops = (RETAIN,)

    def __init__(self, observation, previous):
        self.observation, self.history = observation, deepcopy(previous)
        self.scope = self.frame = self.open = None
        self.failed = False
        self.sent = set()
        self.reports = []
        self.last_id = observation.request_id
        self.time_unit = None

    def _fresh(self, packet, project):
        O.envelope(packet, project)
        need(packet["id"] > self.last_id, "a stale volume reply")
        self.last_id = packet["id"]
        return packet

    def summary(self):
        return {"observation_id": str(self.observation.request_id), "batches": self.reports,
                "confirmed_native_undo_steps": len(self.reports), "time_unit": self.time_unit,
                "independent_undo_requested": False, "retry_automatically": False}

    def _preview(self, session, wire):
        prefix = PREVIEW + ":"
        scope = wire.removeprefix(prefix)
        need(not self.open and wire == prefix + scope
             and re.fullmatch(re.escape(session.project.wire) + rf":track_id={HEX}:parameter_key=volume", scope)
             and self.scope in (None, scope), "different preview scope")
        d = self._fresh(session.ladder.send(wire, allow_raise=False), session.project)
        if d.get("ok") is not True:
            raise ValueError(d.get("error") or "volume preview unavailable")
        exact(d, read_only_project=True, parameter_key="volume", stored_value_unit="native_float_value",
              value_unit="linear_gain", add_and_set_value=True, time_domain="stored_project_ticks_480",
              host_calls_this_request=0, project_touched=False)
        exact(d.get("capture_phase_ms"), captures=2)
        exact(d.get("wired_on_build"), value=True, acquisition=None)
        exact(d.get("value_codec"), unit="linear_gain", values_served=True, why=None, value_writes=True, write_why=None)
        snap = d.get("snapshot")
        clock = _clock(d, snap)
        need(self.time_unit in (None, clock), "automation time domain changed")
        self.time_unit = clock
        need(self.frame is None or snap == self.frame, "changed volume lane frame")
        self.scope, self.frame = scope, deepcopy(snap)
        return d

    def _wire(self, session, wire):
        need(not self.open and self.scope and self.frame and wire not in self.sent, "missing preview or repeated edit")
        f = self.frame
        head = (f"{EDIT}:{self.scope}:expected_owner={f['owner']}:expected_lane={f['lane']}:expected_frame={f['frame']}"
                ":time_unit=project_canonical_seconds:value_unit=linear_gain:edits=")
        need(wire.startswith(head), "unmatched volume edit scope")
        rows = wire[len(head):].split("|")
        need(1 <= len(rows) <= 512, "invalid native volume row count")
        proposed = {}
        for row in rows:
            m = _ROW.fullmatch(row)
            need(m and m[1] not in proposed and math.isfinite(float(m[2])), "invalid or duplicate volume row")
            proposed[m[1]] = float(m[2])
        need(proposed.keys() <= _points(f).keys(), "volume point absent")
        stage = 6 if len(rows) == 1 else 7
        ladder = session.ladder
        # Ask the current table for the actual proof and base. Never simulate a
        # user undo, a first edit, a preview of a different lane, or a locate.
        table = ladder.table(fresh=True)
        _entry(table)
        _gesture_path(table, stage)
        if not table.held(stage):
            def preview():
                self._preview(session, f"{PREVIEW}:{self.scope}")
            ladder.ensure(stage, {"automation_preview_passed": preview}, _just_read=table)
            table = ladder.table(fresh=True)
            _entry(table)
        _gesture_path(table, stage, ready=True)
        O.available_form(table, EDIT, stage, "one existing point" if stage == 6 else "batches of existing points")
        O.available_form(table, RETAIN, 6)
        need(O.read_history(session) == self.history, "history or save boundary changed before the volume edit")
        self.sent.add(wire)
        return wire + self.observation.suffix(session.project, self.history), proposed

    def _verify(self, session, d, proposed):
        need(not outcomes.uncertain(d), "uncertain volume gesture")
        exact(d, ok=True, parameter_key="volume", value_unit="linear_gain", stored_value_unit="native_float_value",
              queued_edits=len(proposed), independent_readback=True, effect_verified=True, error=None,
              saved=False, aggregate_released=True)
        exact(d.get("release_report"), obtained=7, attempted=7, blocked=0, returned=7, complete=True, why=None)
        need(d.get("before") == self.frame, "volume baseline changed")
        need(_clock(d, d.get("after")) == self.time_unit, "automation clock changed")
        _changed(self.frame, d.get("after"), proposed)
        if d.get("no_op") is True:
            exact(d, mutation_submitted=False, receipt=0, project_touched=False, nothing_reached_the_history=True)
            need(d["before"] == d["after"], "disputed no-op")
            return
        exact(d, no_op=False, mutation_submitted=True, interaction_bound=True, interaction_preserved=True,
              native_history_owned=True, retry_automatically=False, result_unknown=False, project_touched=True,
              host_calls_this_request=8 + len(proposed))
        need(integer(d.get("receipt"), 1, (1 << 64)-1), "missing native volume receipt")
        h = _one_step(d, self.history, session.project.pid)
        scope = f"{self.scope}:receipt={d['receipt']}"
        tail = self.observation.suffix(session.project, h)
        exact(d, undo="undo_channel_automation_points:" + scope + tail)
        self.frame, self.history = deepcopy(d["after"]), deepcopy(h)
        self.open = (RETAIN + ":" + scope, tail)
        self.reports.append({"request_id": str(d["id"]), "native_receipt": str(d["receipt"]),
                             "points": len(proposed), "effect_verified": True, "receipt_released": False,
                             "history_label": d["label"], "host_calls": d["host_calls_this_request"]})

    def _hold(self, session, op, reply, error):
        r = dict(reply) if isinstance(reply, dict) else {}
        r.update(result_unknown=True, error=str(error), do_not_replay=True)
        session.turn.hold(op, r)
        raise BridgeError(f"Unconfirmed Cubase volume gesture ({error}). Inspect the current lane. Do not replay.",
                          outcome="unknown", request_id=r.get("id"))

    def _send(self, session, op, command, checkpoint):
        try:
            return session.ladder.send(command, writes=True, checkpoint=checkpoint, allow_raise=False)
        except Exception as exc:
            d = getattr(exc, "reply", None)
            if isinstance(d, dict):
                return d
            if op in self._edit_ops and getattr(exc, "outcome", None) == "not_submitted":
                raise
            if op in self._release_ops:
                raise ValueError("release response lost") from exc
            self._hold(session, op, {"id": getattr(exc, "request_id", None)}, exc)

    def dispatch(self, session, op, wire, writes, checkpoint):
        """Native effect evidence is evaluated before the 15 adapter can attempt legacy recovery."""
        try:
            need(not self.failed and self.observation.project_id == session.project.id, "stale gesture owner")
            if op == PREVIEW and not writes:
                return self._preview(session, wire)
            need(writes is True and op in (EDIT, RETAIN), "unexpected operation in a volume gesture")
            session.turn.check_write()
            if op == RETAIN:
                need(self.open and wire == self.open[0], "foreign volume receipt")
                d = self._send(session, op, wire + self.open[1], checkpoint)
                self._fresh(d, session.project)
                exact(d, ok=True, retained_effect_verified=True, receipt_released=True, native_undo_called=False,
                      next_edit_allowed=True, project_touched=False, host_calls_this_request=0)
                need(not outcomes.uncertain(d) and not d.get("error") and not d.get("mutation_submitted"),
                     "contradictory release")
                self.reports[-1].update(receipt_released=True, release_request_id=str(d["id"]))
                self.open = None
                return d
            command, proposed = self._wire(session, wire)
            d = self._send(session, op, command, checkpoint)
            try:
                self._fresh(d, session.project)
                releases = d.get("release_report")
                if (d.get("ok") is False and (releases is None or
                        isinstance(releases, dict) and releases.get("complete") is True) and d.get("mutation_submitted") is False
                        and d.get("project_touched") is False and not C.executed(d)
                        and not outcomes.uncertain(d) and d.get("error")):
                    raise _no_write(str(d["error"]), d)
                self._verify(session, d, proposed)
            except (ValueError, KeyError, TypeError, ArithmeticError) as exc:
                self._hold(session, op, d, exc)
            if self.open:
                session.turn.mutated = True
            return d
        except BridgeError:
            self.failed = True
            raise
        except (ValueError, KeyError, TypeError, OSError, ArithmeticError) as exc:
            self.failed = True
            if self.open:
                self.reports[-1]["release_error"] = str(exc)
                raise BridgeError(f"Volume values applied, receipt release unconfirmed ({exc}). Do not replay.",
                                  outcome="applied_pending") from exc
            raise _no_write(str(exc)) from exc

