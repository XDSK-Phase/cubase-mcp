"""automation_edit on a Cubase 16 bridge that serves whole point batches: add, move, set and delete on any existing lane.

The 15 tool code plans the edit. This module gives it one session in which every automation write of the call is
checked against the lane it was planned from, one request is one native history entry, and nothing is sent twice. It is
used only while the bridge reports project_features.automation_point_rows_v1; otherwise today's route runs unchanged.
"""
from __future__ import annotations

from contextlib import contextmanager
from copy import deepcopy
from dataclasses import dataclass, replace
import re

from . import batch_scope, host16_batch, host16_batch_proof
from . import host16_contract as C
from . import host16_observation as O
from . import host16_outcomes as outcomes
from . import host16_point_gesture as G
from . import transaction as txn
from .host16_observation import exact, integer, need
from .host16_reads import automation_clock_consistent, automation_seconds_available
from .host16_session import Mailbox16, Session16
from .mailbox import BridgeError
from .midi_caps import ENGINE52_OPS

ENSURE, RETAIN_LANE = "ensure_channel_automation_lane", "retain_channel_automation_lane"
INSPECT, NO_LANE = "inspect_channel_automation_lane", "no_lane_for_current_plugin_instance_and_parameter"
CURVE, RETAIN_CURVE = "edit_channel_automation_curve", "retain_channel_automation_curve"
NEW_POINT = "a new point (from level 6; in a batch from level 7)"
_NUM = r"(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?"
_ROW = re.compile(rf"(?:1,0,(?P<at1>\d+t|{_NUM}),(?P<v1>{_NUM})|2,(?P<p2>{G.HEX}),0,(?P<v2>{_NUM})|3,(?P<p3>{G.HEX}),(?P<at3>\d+t|{_NUM}),0"
                  rf"|4,(?P<p4>{G.HEX}),(?P<at4>\d+t|{_NUM}),(?P<v4>{_NUM})|5,(?P<p5>{G.HEX}),0,0|6,(?P<p6>{G.HEX}),0,0)")
_SCOPE = re.compile(rf":track_id={G.HEX}:parameter_key=(?P<key>[a-z0-9_]+)(?::owner_node={G.HEX}:owner_controller={G.HEX})?")
_DERIVED = ("index_observation", "linear_gain", "normalized", "context_scalar_time", "project_seconds", "tick_seconds_noise")


def _features(only):
    return ((only.status.get("read_chain") or {}).get("project_features") or {})


def any_track(only):
    """The bridge joins every track class to its mixer channel (not audio and instrument tracks only)."""
    return _features(only).get("automation_track_channel_v1") is True


def available(only, name, args, kwargs):
    return _features(only).get("automation_point_rows_v1") is True


def _unit(key):
    return ("SDK_normalized" if key.startswith("native_") else "pan_normalized" if key == "pan"
            else "mute_binary" if key == "mute" else "linear_gain")


def _frame(frame):
    """{point id: row} of a complete frame, in lane order."""
    need(isinstance(frame, dict) and isinstance(frame.get("points"), list)
         and all(type(frame.get(k)) is str and re.fullmatch(G.HEX, frame[k]) for k in ("owner", "lane", "frame")),
         "incomplete point frame")
    points = {}
    for p in frame["points"]:
        need(isinstance(p, dict) and type(p.get("point_id")) is str and re.fullmatch(G.HEX, p["point_id"])
             and p["point_id"] not in points and G._finite(_at(p))
             and G._finite(p.get("native_float_value")), "invalid point frame")
        points[p["point_id"]] = p
    return points


def _at(p):
    """Project tick, or the stored number of a lane whose time domain is not decoded. Only compared, never shown as a time."""
    return p["project_tick"] if p.get("project_tick") is not None else p.get("native_time")


def _tokens(frame):
    return tuple(frame.get(k) for k in ("owner", "lane", "frame"))


def _stored(p):
    return {k: v for k, v in p.items() if k not in _DERIVED}


def _curve_delta(before, after, pid, changed, *, linear):
    """Only the addressed point's shape can differ, even inside a transaction.

    The native token in host16_automation_write_core includes every stored
    shape. Derived wall time (musical) and ticks (linear) are not inputs.
    """
    old, new = _frame(before), _frame(after)
    need(list(old) == list(new) and pid in new, "the point census changed")
    need(_tokens(before)[:2] == _tokens(after)[:2], "the curve owner or lane changed")
    need((before["frame"] != after["frame"]) == changed, "the curve frame contradicts the native outcome")
    for i in old:
        a, b = _stored(old[i]), _stored(new[i])
        if linear:
            a.pop("project_tick", None)
            b.pop("project_tick", None)
            need(G._finite(old[i].get("context_scalar_time"))
                 and old[i]["context_scalar_time"] == new[i].get("context_scalar_time"),
                 "a linear automation point moved")
        if changed and i == pid:
            a, b = ({k: v for k, v in x.items() if "shape" not in k and "interpolator" not in k} for x in (a, b))
        need(a == b, "an unrelated point changed")


def _reply_scope(op, wire, d, *, release=False):
    """Validate only identifiers the native operation actually echoed."""
    fields = dict(p.partition("=")[::2] for p in wire.split(":")[1:] if "=" in p)
    names = ("parameter_key", "owner_node", "owner_controller", "expected_pid", "expected_root")
    mapped = {k:fields.get(k) for k in names}
    mapped.update(track_ref=fields.get("track_id"), track_id=fields.get("track_id"), op=op, operation=op,
                  active_root=fields.get("expected_root"))
    if release:
        mapped["receipt"] = fields.get("receipt")
    need(host16_batch_proof._identities(d, mapped), "an automation response names another request")
    if isinstance(d.get("scope"), dict):
        need(host16_batch_proof._identities(d["scope"], mapped), "an automation scope changed")


def _value(p, unit):
    if unit in ("pan_normalized", "mute_binary"):
        return p["native_float_value"]     # encodeStock writes the validated float itself
    if unit == "SDK_normalized":
        return p.get("normalized", p["native_float_value"])  # sort even a raw-only continuous frame
    return p.get("linear_gain" if unit == "linear_gain" else "normalized")


def _near(asked, got, unit):
    if got is None:                     # this lane kind reports only the native value; the bridge's own effect check stands
        return True
    return G._finite(got) and abs(got - asked) <= (8e-7 * asked if unit == "linear_gain" else 1e-6)


def _steps(reply):
    """host16_automation_codec::plugin::stepsOf, from the preview of this exact lane."""
    codec = reply.get("value_codec")
    param = codec.get("plugin_parameter") if isinstance(codec, dict) else None
    if not isinstance(param, dict) or param.get("stepped") is not True:
        return None
    top = param.get("native_max")
    if (G._finite(param.get("native_min")) and param["native_min"] == 0
            and type(param.get("value_mode")) is int and param["value_mode"] in (1, 3)
            and G._finite(top) and 1 <= top <= 1_000_000 and int(top) == top
            and (param["value_mode"] != 1 or top == 1)):
        return int(top)
    return None


def _plugin_codec(reply):
    """None for no evidence, zero for continuous, N for a native step table (codec.hpp)."""
    codec = reply.get("value_codec")
    param = codec.get("plugin_parameter") if isinstance(codec, dict) else None
    if not isinstance(param, dict) or not any(k in param for k in ("stepped", "value_mode")):
        return None  # Older bridges may supply only the parameter identity.
    steps = _steps(reply)
    mode = param.get("value_mode")
    if (type(mode) is int and mode == 2 and param.get("stepped", False) is False
            and G._finite(param.get("native_min")) and param["native_min"] == 0
            and G._finite(param.get("native_max")) and param["native_max"] in (1, 32767)):
        steps = 0
    if reply.get("add_and_set_value") is True and reply.get("value_unit") == "SDK_normalized":
        if (steps is None or codec.get("unit", "SDK_normalized") != "SDK_normalized"
                or codec.get("value_writes", True) is not True):
            raise _stopped("inconsistent plug-in value codec in the current preview", reply)
    return steps


def _step_frames(reply, steps):
    """Enrich only display copies, after the instance, frame and range checks. Preserve native_float_value."""
    if not steps:
        return reply
    from .host16_plugin_curve import _f32

    def annotate(row):
        out = dict(row, plugin_step_count=steps)
        out.pop("step_index", None)
        normalized, native = row.get("normalized"), row.get("native_float_value")
        if G._finite(normalized) and 0 <= normalized <= 1 and G._finite(native) and 0 <= native <= steps:
            k = round(normalized * steps)
            # Same encode/decode tolerance as host16_automation_codec::plugin::encodeStep.
            if (abs(normalized * steps - k) <= .25 and abs(native - k) <= .25
                    and _f32(normalized) == _f32(_f32(native) / steps)):
                out["step_index"] = k
        return out
    frames = {}
    for key in ("snapshot", "before", "after"):
        frame = reply.get(key)
        if isinstance(frame, dict) and isinstance(frame.get("points"), list):
            frames[key] = dict(frame, points=[annotate(p) for p in frame["points"]])
    return {**reply, **frames}


def _inline_shape(text):
    if text in ("0", "2"):
        return ("linear" if text == "0" else "step", None)
    parts = text.split(",")
    need(len(parts) == 4 and parts[0] == "1" and all(
         len(v) <= 64 and re.fullmatch(rf"[-+]?{_NUM}", v) for v in parts[1:]), "invalid inline point curve")
    xyw = tuple(float(v) for v in parts[1:])
    need(0 <= xyw[0] <= 1 and 0 <= xyw[1] <= 1 and .05 <= xyw[2] <= 20,
         "invalid inline Bezier x, y, or weight")
    return "bezier", xyw


def _parse_rows(text):
    rows, seen = [], set()
    for item in text.split("|"):
        t, delim, curve = item.partition("~")
        m = _ROW.fullmatch(t)
        need(m, "invalid automation row")
        action = int(t[0])
        at, value, pid = (m.groupdict().get(f"{k}{action}") for k in ("at", "v", "p"))
        need(pid is None or pid not in seen, "one point is named twice")
        seen.add(pid)
        row = {"action": action, "id": pid, "value": None if value is None else float(value),
               "tick": int(at[:-1]) if at and at.endswith("t") else None,
               "seconds": float(at) if at and not at.endswith("t") else None}
        need(action != 6 or delim, "shape-only edit requires a curve")
        if delim:
            need(action != 5, "a remove cannot carry a curve")
            row["curve"] = _inline_shape(curve)
        rows.append(row)
    return rows


def _discrete(turn, key, preview, frame, steps):
    binding = turn.lane_binding
    return bool(binding and binding.scoped and turn.plugin_lane == (key, binding.key)
                and frame and steps and steps == _steps(preview)
                and frame == _tokens(preview.get("snapshot") or {})
                and preview.get("owner_node") == binding.node and preview.get("owner_controller") == binding.controller
                and preview["value_codec"]["plugin_parameter"].get("parameter_id") == binding.parameter_id)


def legacy_discrete(turn, key, preview):
    cached = getattr(turn, "legacy_plugin_codec", None)
    return bool(cached and cached[0] == turn.lane_binding and _discrete(turn, key, preview, cached[1], cached[2]))


def legacy_codec(turn, op, wire, reply, *, proof=False):
    """No Rows gesture. Reuse only this turn's already owner-checked SDK preview and exact frame."""
    cached = getattr(turn, "legacy_plugin_codec", None)
    binding = turn.lane_binding
    if op == G.PREVIEW:
        if not proof:
            turn.legacy_plugin_codec = None
        if reply.get("ok") is not True:
            return reply
        steps = _plugin_codec(reply)
        frame = _tokens(reply.get("snapshot") or {})
        claim = (binding, frame, steps)
        if proof:
            if cached and claim != cached:
                raise _stopped("the plug-in lane or value codec changed before the edit", reply)
            return reply
        if steps is None or not all(frame):
            return reply
        turn.legacy_plugin_codec = claim
        return _step_frames(reply, steps)
    if not cached or not reply.get("ok") or op not in (G.EDIT, CURVE):
        return reply
    if reply.get("effect_verified") is not True or reply.get("independent_readback") is not True:
        return reply
    _, frame, steps = cached
    try:
        before, after = reply["before"], reply["after"]
        need(cached[0] == binding and _tokens(before) == frame and _tokens(after)[:2] == frame[:2],
             "the plug-in lane or frame changed")
        if op == G.EDIT and ":value_unit=SDK_normalized:" in wire:
            rows = _parse_rows(wire.partition(":edits=")[2].partition(":")[0])
            if any(r["value"] is not None or "curve" in r for r in rows):
                need(reply.get("value_unit", "SDK_normalized") == "SDK_normalized", "a different plug-in value unit")
                _rows_effect(before, after, rows, "SDK_normalized", steps,
                             canonical=reply.get("time_unit") == "project_canonical_seconds",
                             linear=reply.get("time_domain") == "stored_project_seconds")
        turn.legacy_plugin_codec = binding, _tokens(after), steps
        return _step_frames(reply, steps)
    except (ValueError, TypeError, KeyError, ArithmeticError, AttributeError) as exc:
        turn.hold(op, {**reply, "error": str(exc)})
        raise BridgeError(f"Unconfirmed plug-in automation readback ({exc}). Do not replay.",
                          request_id=reply.get("id"), outcome="unknown") from exc


def _rows_effect(before, after, rows, unit, steps=None, linear=False, *, canonical=False, execution_before=None):
    """The bridge verified the effect. Read the same facts from its two frames: nothing else moved, nothing is missing."""
    old, new = _frame(before), _frame(after)
    exact(after, owner=before["owner"], lane=before["lane"])
    edited = {r["id"]: r for r in rows if r["action"] != 1}
    gone = {i for i, r in edited.items() if r["action"] == 5}
    kept = [i for i in old if i not in gone]
    fresh = [i for i in new if i not in old]
    need(not gone & new.keys() and set(kept) <= new.keys(), "the point census differs from the request")
    adds = [r for r in rows if r["action"] == 1]
    need(len(fresh) == len(adds), "the number of new points differs from the request")
    if unit == "SDK_normalized":
        from .host16_plugin_curve import value_matches
        need(edited.keys() <= old.keys(), "a requested plug-in point was not in the original frame")

    inline = any("curve" in r for r in rows)
    if inline:
        need(edited.keys() <= old.keys(), "an inline point was not on the original lane")
        from .automation import observed_channel_shapes
        shapes = dict(zip(new, observed_channel_shapes(list(new.values())), strict=True))

    def match_shape(row, p):
        if "curve" not in row:
            return True
        shape, values = row["curve"]
        if shapes.get(p["point_id"]) != shape:
            return False
        if shape != "bezier":
            return True
        actual = host16_batch_proof._curve_triplet(p.get("shape_xyw"))
        return actual is not None and actual == host16_batch_proof._curve_triplet(values)

    def match_value(asked, point):
        if unit == "SDK_normalized":
            return value_matches(asked, point, steps)
        return _near(asked, _value(point, unit), unit)

    def match_position(row, point):
        if row["tick"] is not None:
            tick = point.get("project_tick")
            return G._finite(tick) and abs(tick - row["tick"]) <= 1e-3
        if not (linear or canonical):
            return True  # No qualified clock. Keep the native effect check; never project an unknown domain.
        at = point.get("context_scalar_time")
        # The new writer supplies the local tick window only for inserted/moved points.
        # Older canonical replies and lanes stored in seconds have no tick-based allowance.
        noise = 0 if linear else point.get("tick_seconds_noise", 0)
        return (G._finite(at) and G._finite(noise) and noise >= 0
                and abs(at - row["seconds"]) <= max(1e-9, noise))

    # On a seconds lane the tempo projection can change between a
    # preview and submission. Only for a pure value edit, use the matching
    # native before/after pair to distinguish that from a moved point.
    by_seconds = (linear and canonical and execution_before is not None and not inline
                  and rows and all(r["action"] == 2 for r in rows))
    if by_seconds:
        at_submit = _frame(execution_before)
        need(_tokens(execution_before) == _tokens(before) and at_submit.keys() == old.keys(),
             "the linear lane changed before submission")
    for i in kept:
        if by_seconds:
            # A tempo boundary may change the tick projection of only part of
            # the lane. Verify stored seconds and the same-call pair throughout.
            actual = at_submit[i]
            seconds = old[i].get("context_scalar_time")
            need(G._finite(seconds) and seconds == actual.get("context_scalar_time") == new[i].get("context_scalar_time"),
                 "a linear automation point moved")
            preview = old[i]
            if _at(preview) != _at(new[i]):
                tick = new[i].get("project_tick")
                need(G._finite(preview.get("project_tick")) and G._finite(tick), "a linear tick is unavailable")
                preview = dict(preview, project_tick=tick)
            need(_stored(preview) == _stored(actual), "the linear point changed before submission")
            old[i] = actual
        row = edited.get(i)
        if row is None:
            need(_stored(old[i]) == _stored(new[i]), "an unrelated point changed")
            continue
        if inline or by_seconds:
            need(match_shape(row, new[i]), "the requested point shape differs on readback")
            # A shape-only row cannot move a point or change flags, and a value/time
            # row without a suffix cannot flatten a sibling's existing segment.
            skip = {"native_float_value", "stored_value_out_of_range", "step_index", "option",
                    "project_tick", "native_time"}
            if "curve" in row:
                skip.update(("shape_kind", "shape_vtable", "interpolator_vtable", "shape_xyw", "curve_shape"))
            need({k:v for k,v in _stored(old[i]).items() if k not in skip} ==
                 {k:v for k,v in _stored(new[i]).items() if k not in skip},
                 "an unrequested shape or point property changed")
            if linear and row["tick"] is None and row["seconds"] is None:
                need(G._finite(old[i].get("context_scalar_time"))
                     and old[i]["context_scalar_time"] == new[i].get("context_scalar_time"),
                     "a linear automation point moved")
        if row["tick"] is not None or row["seconds"] is not None:
            need(match_position(row, new[i]), "a point is not at the requested position")
        else:
            need(_at(new[i]) == _at(old[i]), "a point moved without a request")
        if row["value"] is not None:
            need(match_value(row["value"], new[i]), "a point has a different value on readback")
        else:
            need(new[i]["native_float_value"] == old[i]["native_float_value"], "a moved point changed its value")
    if not adds:
        return
    # Preserve each value's position. Comparing two independent multisets accepts a reversed duck.
    # Merge two sorted lists against the same monotonically ordered host clock. This
    # also binds a value to its position in mixed tick/second batches without a tempo read.
    def ordered(key):
        chosen = (r for r in adds if r[key] is not None)
        if not inline:
            return sorted(chosen, key=lambda r: (r[key], r["value"]), reverse=True)
        # Native stable sort uses request order for ties. Pop from the end.
        seq = sorted(chosen, key=lambda r: r[key])
        seq.reverse()
        return seq
    ticks, seconds = ordered("tick"), ordered("seconds")
    qualified = linear or canonical
    remainder = []
    # Rows verifies a fresh ID and its entire (time, value, curve) triple
    # against this packet's owner-bound native frames. Keep the actual
    # association for the inline receipt only. It never selects a write.
    receipt = {} if canonical and inline and len(adds) == len(rows) and not ticks else None
    for p in sorted((new[i] for i in fresh), key=lambda p: (_at(p), 0 if inline else _value(p, unit) or 0)):
        for group in (ticks, seconds) if qualified else (ticks,):
            if (group and match_position(group[-1], p) and match_value(group[-1]["value"], p)
                    and match_shape(group[-1], p)):
                matched = group.pop()
                if receipt is not None:
                    receipt[p["point_id"]] = (matched["seconds"], p["context_scalar_time"], p.get("project_tick"))
                break
        else:
            need(not qualified, "a new point is not at the requested position and value")
            remainder.append(p)
    need(not ticks and len(remainder) == len(seconds), "a new point is not at the requested position")
    for row, point in zip(sorted(seconds, key=lambda r: r["value"]),
                          sorted(remainder, key=lambda p: _value(p, unit) or 0)):
        need(match_value(row["value"], point) and match_shape(row, point),
             "a new point has a different value or shape on readback")
    return receipt


def _capability(table):
    group = G._entry(table)
    can = group.get("cooperative_point_rows")
    exact(can, version=1, point_rows=True, edit_actions=[1, 2, 3, 4, 5])
    need(all(integer(can.get(k), 1) for k in ("max_rows", "max_lane_points", "max_wire_bytes", "base_calls"))
         and isinstance(can.get("calls_per_action"), list) and len(can["calls_per_action"]) == 5
         and all(integer(n, 1) for n in can["calls_per_action"])
         and all(type(can.get(k)) is bool for k in ("curves", "plugin_lane_create", "track_join")),
         "incomplete point row capability")
    return can


def begin(session):
    """The project and the levels of this call, before a target is resolved or a preview is read. As on 15, neither the window
    in front, nor the transport, nor a take matters: the lane and frame tokens in every request refuse a lane that changed."""
    ladder = session.ladder
    try:
        table = ladder.table(fresh=True)
        _capability(table)
        if not table.held(1):
            ladder.ensure(1, _just_read=table)
            table = ladder.table(fresh=True)
        can = _capability(table)
        O.available_form(table, G.PREVIEW, 1)
        return Rows(_Call(session.project.id, table.raw.get("id") or 0), can)
    except (ValueError, TypeError, KeyError, OSError) as exc:
        raise _stopped(str(exc)) from exc


@dataclass(frozen=True)
class _Call:
    """The project this call belongs to and the newest reply it has seen."""
    project_id: str
    request_id: int


# What makes the edit possible after a refusal of the curve writer.
_CURVE_NEXT = {
    "channel_automation_curve_invalid_exact_scope_or_shape":
        "Read the lane again with automation_read. Send action='set_curve' with a point_id from that read and curve_shape 'step', 'linear' or 'bezier'. "
        "For bezier, x and y go from 0 to 1 and w from 0.05 to 20.",
    "channel_automation_curve_exact_point_or_private_edit_required":
        "The point is no longer in the lane. Read the lane again with automation_read and send the curve with the point_id from that read.",
    "channel_automation_curve_pinned_engine_and_unencumbered_scope_required":
        "An earlier automation edit is still open in the bridge (its result had receipt_pending or an unknown outcome) and blocks every further automation edit of the project. "
        "Read that lane with automation_read to see whether the edit is there. The block ends when the project is saved, closed and opened again. Then send this curve once.",
}


def _stopped(why, reply=None):
    todo = _CURVE_NEXT.get(reply.get("error")) if isinstance(reply, dict) and isinstance(reply.get("error"), str) else None
    return BridgeError(f"Cubase 16 automation edit stopped before submission ({why})." + (f" Nothing was sent. {todo}" if todo else ""), outcome="not_submitted",
                       request_id=reply.get("id") if isinstance(reply, dict) else None)


def _device202(scope, key):
    need(isinstance(scope, dict) and all(isinstance(scope.get(f), str) and re.fullmatch(G.HEX, scope[f])
         for f in ("token", "device", "channel")), "missing channel device observation")
    send = re.fullmatch(r"send([0-9]+)_level", key)
    if send:
        dest = scope.get("send_destination_id")
        need(type(dest) is int and -(1 << 31) <= dest < (1 << 31), "unobserved send destination")
        exact(scope, send_slot=int(send[1]), send_number=int(send[1])+1)
    else:
        need(key == "pan" and not any(f in scope for f in ("send_slot","send_number","send_destination_id")),
             "different panner owner")
    return dict(scope)


def _lane_refusal_proof(d):
    """After _fresh and _nothing_sent, accept only the pre-call autoError shape.

    Batch timing is emitted by host_minimal_service before the op and carries
    no effect evidence. In particular a cleanup or receipt frame is not this
    shape, even if the issuer also reported mutation_submitted=false.
    """
    from .prewrite_refusals import _W8_REFUSAL_KEYS, _conflicts_with_refusal, _typed
    if (not d.keys() <= _W8_REFUSAL_KEYS | {"timing", "main_thread_us"}
            or d.get("ok") is not False or type(d.get("id")) is not int or d["id"] <= 0
            or d.get("project_touched") is not False or d.get("mutation_submitted") is not False
            or d.get("modulation_step_still_open", False) is not False
            or type(d.get("host_calls_this_request")) is not int or d["host_calls_this_request"] != 0
            or d.get("host_verified_on_build") is not False
            or type(d.get("write_level")) is not int or d["write_level"] < 0
            or not isinstance(d.get("write_level_name"), str)
            or not isinstance(d.get("error"), str) or not d["error"].strip()
            or any(k in d and not isinstance(d[k], str) for k in ("detail", "also"))
            or not _typed(d) or _conflicts_with_refusal(d)):
        return None
    if "timing" in d or "main_thread_us" in d:
        t, elapsed = d.get("timing"), d.get("main_thread_us")
        if (not isinstance(t, dict) or set(t) != {"pickup", "yield_for_ui"}
                or t["pickup"] not in ("event", "timer")
                or type(t["yield_for_ui"]) is not int or t["yield_for_ui"] < 0
                or "main_thread_us" not in d
                or elapsed is not None and (type(elapsed) is not int or elapsed < 0)):
            return None
    return (ENSURE, str(d["id"]), d["error"])


class Rows(G.Gesture):
    """The point gesture for every row kind, lane kind, curve type and the creation of a missing lane."""

    _edit_ops = (G.EDIT, CURVE, ENSURE)
    _release_ops = (G.RETAIN, RETAIN_CURVE, RETAIN_LANE)

    def __init__(self, call, can):
        super().__init__(call, None)
        self.can, self.wired, self.lane_receipt = can, {}, None
        self.steps = None
        self.clock = None
        self.new_lane = None
        self.curve_values = None
        self.device202 = self.lane202 = None
        self.missing202 = False

    def _observe_device202(self, session, key, d, absent=False):
        if key != "pan" and not key.startswith("send"):
            return
        current = d.get("channel_device_scope")
        if current is None and self.device202 is None:
            only = getattr(session, "only", None)
            if only is None or _features(only).get("automation_device_scope_v1") is not True:
                return
        current = _device202(current, key)
        need(self.device202 is None or self.device202 == current,
             "the panner, send slot, destination or channel changed")
        self.device202 = current
        if absent:
            self.missing202 = True

    def _scoped(self, session, scope):
        need(scope.startswith(session.project.wire), "different project scope")
        m = _SCOPE.fullmatch(scope[len(session.project.wire):])
        need(m and self.scope in (None, scope), "different automation scope")
        return m["key"]

    def _clock(self, d, frame):
        if not frame["points"] and d.get("time_unit") is None:
            return
        if d.get("time_unit") != "stored_native_time":      # a domain not decoded: no tick and no second, so rows without a time only
            need(d.get("time_domain") in ("stored_project_ticks_480", "stored_project_seconds"), "unknown time domain")
        seconds = d.get("time_unit") == "project_canonical_seconds"
        if seconds:
            # A frame may omit the header. It must not revoke the qualified clock
            # or contradict it and turn a seconds edit into a values-only check.
            need(automation_seconds_available(d, frame), "unconfirmed automation seconds")
            for field in ("time_domain", "point_list_domain_type", "point_list_domain_period"):
                need(field not in frame or field not in d or frame[field] == d[field],
                     "inconsistent automation point-list time domain")
            need(automation_clock_consistent({**d, **frame}), "inconsistent automation point-list time domain")
        need(seconds or d.get("time_unit") in ("stored_native_ticks", "stored_native_time"), "unknown automation clock")
        need(all(G._finite(p.get("context_scalar_time")) if seconds else p.get("context_scalar_time") is None
                 for p in frame["points"]), "invalid automation time")
        need(self.time_unit in (None, d["time_unit"]), "automation clock changed")
        clock = (d.get("time_domain"), d.get("point_list_domain_type"), d.get("point_list_domain_period"))
        need(self.clock in (None, clock), "automation point-list time domain changed")
        self.clock = clock
        self.time_unit = d["time_unit"]

    def _preview(self, session, wire):
        scope = wire.removeprefix(G.PREVIEW + ":")
        need(not self.open, "an edit is not released yet")
        key = self._scoped(session, scope)
        d = self._fresh(session.ladder.send(wire, allow_raise=False), session.project)
        if d.get("ok") is not True:
            if d.get("error") == "channel_automation_existing_lane_required":
                self._observe_device202(session, key, d, absent=True)
            elif (key == "pan" or key.startswith("send")) and _features(session.only).get("automation_device_scope_v1") is True:
                raise _stopped(d.get("error") or "missing device proof", d)
            need(self.frame is None, f"the lane is no longer readable: {d.get('error')}")
            return d                    # no lane yet, or no stable frame: the tool code reads which
        self._observe_device202(session, key, d)
        need(not self.missing202, "another edit created this automation lane")
        exact(d, read_only_project=True, parameter_key=key, stored_value_unit="native_float_value",
              host_calls_this_request=0, project_touched=False)
        exact(d.get("capture_phase_ms"), captures=2)
        need(isinstance(d.get("wired_on_build"), dict), "missing write census")
        # _raise may repeat this preview internally. Validate every owner before
        # accepting a frame, including that last proof just before the edit.
        if session.turn.lane_binding is not None:
            session.turn.lane_binding.verify_lane(d)
        snap = d.get("snapshot")
        _frame(snap)
        if self.new_lane is not None:
            _, lookup, clock = self.new_lane
            try:
                need(not snap["points"], "another edit reached the newly created lane")
                if lookup is not None:
                    need(snap["lane"] == lookup, "the new lane was replaced before the first point")
                    need(clock == self._lane_clock(d), "new lane time base changed before the first point")
            except ValueError as exc:
                self._hold(session, ENSURE, d, exc)
            self.new_lane = None
        self._clock(d, snap)
        need(self.frame is None or _tokens(snap) == _tokens(self.frame), "the lane changed")
        steps = _plugin_codec(d) if session.turn.lane_binding is not None else None
        need(self.frame is None or steps == self.steps, "the plug-in value codec changed")
        self.scope, self.frame, self.wired = scope, deepcopy(snap), d["wired_on_build"]
        # On this bridge values_served for linear_gain follows gainLawWhy(): slot pin,
        # mode and all four codec bodies. It is rechecked again on native submission.
        codec = d.get("value_codec")
        self.gain_v5_mode0 = (isinstance(codec, dict) and codec.get("unit") == "linear_gain"
                              and codec.get("values_served") is True and not codec.get("why")
                              and str(codec.get("law", "")).startswith("15 converter V5 mode 0 "))
        self.value_unit = d.get("value_unit") if d.get("add_and_set_value") is True else None
        self.steps = steps
        return d

    def _raise(self, session, stage):
        """The table's own proof and base. Never a simulated undo, a first edit or a locate."""
        table = session.ladder.table(fresh=True)
        _capability(table)
        G._gesture_path(table, stage)
        if not table.held(stage):
            session.ladder.ensure(stage, {"automation_preview_passed": lambda: self._preview(
                session, f"{G.PREVIEW}:{self.scope}")}, _just_read=table)
            table = session.ladder.table(fresh=True)
            _capability(table)
        G._gesture_path(table, stage, ready=True)
        return table

    def _once(self, wire):
        self.sent.add(wire)
        return wire

    def _head(self, op):
        f = self.frame
        return f"{op}:{self.scope}:expected_owner={f['owner']}:expected_lane={f['lane']}:expected_frame={f['frame']}"

    def _rows(self, session, wire):
        need(not self.open and self.lane_receipt is None and self.scope and self.frame and wire not in self.sent,
             "missing preview or repeated edit")
        unit = _unit(self._scoped(session, self.scope))
        head = self._head(G.EDIT) + ":time_unit=project_canonical_seconds:value_unit="
        need(wire.startswith(head), "unmatched automation edit scope")
        given, _, text = wire[len(head):].partition(":edits=")
        rows = _parse_rows(text)
        if "~" in text:
            G.require_inline(session.only, rows, self.can)
        valued = any(r["value"] is not None for r in rows)
        need(given == unit or (given == "none" and not valued), "a different value unit")
        need(not valued or self.value_unit == unit, f"no {unit} write codec for this lane")
        if given == "none" and unit == "SDK_normalized":
            # Pure move/delete from the shared 15 adapter. 16 still expects the lane's unit
            # in the header. Keep 3/5 rows byte-for-byte; never supply a new knob value.
            wire = head + unit + ":edits=" + text
            need(wire not in self.sent, "repeated edit")
        if any(r["id"] is not None for r in rows):
            existing = _frame(self.frame)
            need(all(r["id"] is None or r["id"] in existing for r in rows), "a point is not on this lane")
        need(len(rows) <= self.can["max_rows"] and len(wire) <= self.can["max_wire_bytes"],
             f"more than {self.can['max_rows']} points in one request")
        for action, name in ((1, "add"), (2, "value"), (3, "move"), (4, "move"), (5, "delete")):
            if any(r["action"] == action for r in rows):
                need(self.wired.get(name) is True, self.wired.get(f"{name}_reason") or f"{name} is not wired")
        table = self._raise(session, 6 if len(rows) == 1 else 7)
        if any(r["action"] == 1 for r in rows):
            O.available_form(table, G.EDIT, 6, NEW_POINT)
        if len(rows) > 1:
            O.available_form(table, G.EDIT, 7, "batches of existing points")
        elif rows[0]["action"] != 1:
            O.available_form(table, G.EDIT, 6, "one existing point")
        O.available_form(table, G.RETAIN, 6)
        return self._once(wire), rows, unit

    def _submitted(self, session, d, retain):
        """One history entry and its receipt, or an edit inside a running take: no receipt and no entry of its own (15
        transaction.take_applied)."""
        exact(d, no_op=False, mutation_submitted=True, project_touched=True)
        if txn.take_applied(d):
            exact(d, native_history_owned=False, receipt=0, undo=None)
        else:
            exact(d, native_history_owned=True)
            need(integer(d.get("receipt"), 1, (1 << 64) - 1), "missing native receipt")
            self.open = f"{retain}:{self.scope}:receipt={d['receipt']}"
        self.curve_values = None
        self.frame = deepcopy(d["after"])

    def _settled(self, d):
        need(not outcomes.uncertain(d), "uncertain automation edit")
        need(d.get("ok") is True, str(d.get("error") or "the bridge did not verify the edit"))
        exact(d, ok=True, parameter_key=_SCOPE.search(self.scope)["key"], independent_readback=True, effect_verified=True,
              error=None)                   # 15 does not judge its releases: an object that was not given back is reported (_report)
        need(isinstance(d.get("before"), dict) and _tokens(d["before"]) == _tokens(self.frame), "the lane changed")
        # the curve reply names no time_unit (as on 15): its frames are in the unit of the preview it was planned from
        clock = {"time_unit": self.time_unit, **d}
        self._clock(clock, d["before"])
        self._clock(clock, d["after"])
        if d.get("no_op") is True:
            exact(d, mutation_submitted=False, receipt=0, project_touched=False)
            need(_tokens(d["before"]) == _tokens(d["after"]), "disputed no-op")
            return False
        return True

    def _verify_rows(self, session, d, rows, unit):
        changed = self._settled(d)
        shaped = any("curve" in r for r in rows)
        if shaped:
            need([_stored(p) for p in d["before"]["points"]] == [_stored(p) for p in self.frame["points"]],
                 "the original point frame contradicts the preview")
            need((self.frame["frame"] != d["after"].get("frame")) == changed,
                 "the curve frame contradicts the native outcome")
        if unit == "SDK_normalized" and any(r["value"] is not None for r in rows):
            need(d.get("value_unit", unit) == unit, "a different plug-in value unit")
        elif not changed and not shaped:
            return
        if changed or shaped:
            exact(d, queued_edits=len(rows), stored_value_unit="native_float_value")
        # _settled has checked both frames against the preview, including replies
        # that omit the redundant outer unit. A qualified preview stays qualified.
        canonical = self.time_unit == "project_canonical_seconds"
        matched = _rows_effect(self.frame, d["after"], rows, unit, self.steps,
                               linear=canonical and d.get("time_domain") == "stored_project_seconds", canonical=canonical,
                               execution_before=d["before"])
        if not changed:
            return
        self._submitted(session, d, G.RETAIN)
        self._report(d, len(rows))
        if matched:
            # Kept only in this one channel gesture. A large lane can use
            # several existing wire groups in the same public operation.
            if not hasattr(self, "_inline_times303"):
                self._inline_times303 = {}
            self._inline_times303.update(matched)

    def _report(self, d, n):
        self.reports.append({"request_id": str(d["id"]), "native_receipt": str(d["receipt"]), "points": n,
                             "effect_verified": True, "receipt_released": False, "history_label": d["label"],
                             "host_calls": d.get("host_calls_this_request")})
        if isinstance(d.get("lane_display"), str):
            self.reports[-1]["lane_display"] = d["lane_display"]
            if type(d.get("display_host_calls")) is int:
                self.reports[-1]["display_host_calls"] = d["display_host_calls"]
        if d.get("release_report", {}).get("complete") is not True:
            self.reports[-1]["release_report"] = d.get("release_report")
        if not self.open:
            self.reports[-1].update(native_receipt=None, undo_bracket=d["undo_bracket"])

    def summary(self):
        out = super().summary()
        out.pop("observation_id")
        out["confirmed_native_undo_steps"] = sum(r["native_receipt"] is not None for r in self.reports)
        return out

    def _verify_curve(self, session, d, pid, kind, xyw):
        changed = self._settled(d)
        exact(d, point_id=pid, shape_kind=kind)
        exact(d["after"], owner=self.frame["owner"], lane=self.frame["lane"])
        need(host16_batch_proof.curve_matches({"point_id": pid, "shape_kind": kind, "shape_xyw": xyw}, d),
             "the returned curve does not match this point and shape")
        _curve_delta(self.frame, d["after"], pid, changed,
                     linear=d.get("time_domain") == "stored_project_seconds")
        if not changed:
            return
        # APX omits its converter. _curve_delta above already proved the
        # stored value, point IDs, owner and lane unchanged. Preserve only
        # measured values for display, never for the next CAS or submission.
        measured = self.curve_values or self.frame
        self._submitted(session, d, RETAIN_CURVE)
        self.curve_values = measured
        self._report(d, 1)

    def _release(self, session, op, wire, checkpoint):
        need(self.open and wire == self.open, "foreign automation receipt")
        d = self._send(session, op, wire, checkpoint)
        self._fresh(d, session.project)
        _reply_scope(op, wire, d, release=True)
        exact(d, ok=True, retained_effect_verified=True, receipt_released=True, native_undo_called=False,
              next_edit_allowed=True, project_touched=False, host_calls_this_request=0)
        need(not outcomes.uncertain(d) and not d.get("error") and not d.get("mutation_submitted"), "contradictory release")
        self._effect_owner(session, op, d)
        self.reports[-1].update(receipt_released=True, release_request_id=str(d["id"]))
        self.open = None
        return d

    @staticmethod
    def _effect_owner(session, op, d):
        binding = session.turn.lane_binding
        if binding is not None:
            try:
                binding.verify_effect_owner(d)
            except BridgeError as exc:
                session.turn.hold(op, {**d, "error": str(exc)})
                raise

    def _nothing_sent(self, d):
        """A named refusal of the bridge before anything reached the project."""
        releases = d.get("release_report")
        if d.get("error") == "channel_automation_invalid_exact_scope_or_point_edit":
            from .prewrite_refusals import is_prewrite_refusal
            if not is_prewrite_refusal(G.EDIT, d):
                return False  # contradictory submission/receipt evidence must go through _hold
        return (d.get("ok") is False and d.get("error") and (releases is None or isinstance(releases, dict)
                and releases.get("complete") is True) and d.get("mutation_submitted") is not True
                and d.get("project_touched") is not True and not C.executed(d) and not outcomes.uncertain(d))

    @staticmethod
    def _lane_clock(d):
        return (d.get("time_domain"), d.get("point_list_domain_type"), d.get("point_list_domain_period"))

    def _lane_bound(self, session, scope, d):
        key = self._scoped(session, scope)
        native = (int(key[7:]) if key.startswith("native_") else 0x1001 if key.startswith("send")
                  else {"pan": 0x1069, "volume": 0x401, "mute": 0x403}.get(key))
        need(native is not None, "unknown lane parameter")
        exact(d, parameter_key=key, effect_verified=True, error=None)
        self._observe_device202(session, key, d)
        exact(d.get("after"), lane_present=True, stored_native_key=native)
        lane, lookup = d["after"].get("lane"), d.get("observed_lane_lookup")
        need(isinstance(lane, str) and re.fullmatch(G.HEX, lane), "missing created lane identity")
        bound = getattr(getattr(session, "turn", None), "lane_binding", None)
        if key.startswith("native_") and getattr(bound, "direct_id", False):
            # The current bridge returns these with its existing capture. No extra request.
            need(lookup is not None and lookup != "0" and isinstance(lookup, str) and lookup.strip("0"),
                 "missing direct SDK lane identity")
            exact(d, owner_node=bound.node, owner_controller=bound.controller)
        if "observed_lane_lookup" in d:
            need(isinstance(lookup, str) and re.fullmatch(G.HEX, lookup), "missing lane lookup identity")
            if d.get("time_domain") in ("stored_project_seconds", "stored_project_ticks_480"):
                need(automation_clock_consistent(d), "inconsistent created lane clock")
        if key.startswith("native_") and (lookup is not None or "owner_node" in d or "owner_controller" in d):
            need(d.get("requested_plugin_owner_matched", True) is True, "different plug-in lane owner")
            fields = dict(k.split("=", 1) for k in scope.split(":") if "=" in k)
            exact(d, owner_node=fields["owner_node"], owner_controller=fields["owner_controller"])
        return lane, lookup, self._lane_clock(d) if lookup is not None else None

    def _lane(self, session, op, wire, checkpoint):
        """Create the missing lane as on 15: no history entry of its own, released before the first point."""
        scope = wire[len(ENSURE) + 1:]
        self._scoped(session, scope)
        need(not self.open and self.frame is None and self.lane_receipt is None and wire not in self.sent, "repeated lane request")
        command = wire
        if self.missing202:
            command += ":expected_missing_route=" + self.device202["token"]
        self._once(wire)
        for attempt in (0, 1):
            d = self._send(session, op, command, checkpoint)
            if d.get("mutation_submitted") is True:
                # Keep evidence even if verification, release or the first point fails later.
                self.lane202 = dict(status="creation_unconfirmed", request_id=str(d.get("id")),
                                    receipt=d.get("receipt"), receipt_released=False)
                if self.device202 is not None:
                    self.lane202["mutation_submitted"] = True
                    if d.get("error"):
                        self.lane202["native_error"] = d["error"]
                if isinstance(d.get("after"), dict):
                    self.lane202["after"] = dict(d["after"])
                if isinstance(d.get("verification"), dict):
                    self.lane202["verification"] = dict(d["verification"])
            try:
                self._fresh(d, session.project)
            except (ValueError, TypeError, KeyError) as exc:
                self._hold(session, op, d, exc)
            level = C.need_of({k: v for k, v in d.items() if k != "retry_automatically"}) if self._nothing_sent(d) else None
            if attempt or level is None or level[0] != "write_level":
                break
            session.ladder.ensure(level[1])
        if self._nothing_sent(d):
            error = (session.ladder.refuse_reply("creating this automation lane", d)
                     if C.cause_of(d) is not None else _stopped(str(d["error"]), d))
            if (op == ENSURE and wire.startswith(ENSURE + ":") and not self.lane202
                    and self.lane_receipt is None and not self.open
                    and session.turn.uncertain_write is None and session.turn.pending_receipt is None):
                proof = _lane_refusal_proof(d)
                if proof is not None and isinstance(error, BridgeError) and error.request_id == d["id"]:
                    error._refused_ensure_lane = proof
            raise error
        try:
            need(not outcomes.uncertain(d), "uncertain lane creation")
            exact(d, ok=True, error=None)
            bound = self._lane_bound(session, scope, d)
            if d.get("mutation_submitted") is False:
                exact(d, receipt=0, project_touched=False)
                need(not self.missing202, "another edit created this automation lane")
                return d
            exact(d, mutation_submitted=True, effect_verified=True, receipt_released=False, project_touched=True)
            exact(d.get("after"), lane_present=True, history_boundary_preserved=True)
            exact(d.get("verification"), lane_empty=True, created_is_bound=True)
            need(integer(d.get("receipt"), 1), "missing lane receipt")
        except (ValueError, KeyError, TypeError) as exc:
            self._hold(session, op, d, exc)
        self.lane202.update(status="created", lane=bound[0])
        self.missing202 = False
        self.new_lane = bound
        self.scope, self.lane_receipt = scope, d["receipt"]
        session.turn.mutated = True
        return d

    def _release_lane(self, session, op, wire, checkpoint):
        need(self.lane_receipt is not None and wire == f"{RETAIN_LANE}:{self.scope}:receipt={self.lane_receipt}", "foreign lane receipt")
        d = None
        try:
            d = self._send(session, op, wire, checkpoint)
            self._fresh(d, session.project)
            if self.device202 is not None and self.lane202 is not None and d.get("error"):
                self.lane202.update(release_native_error=d["error"], release_request_id=str(d["id"]))
            if d.get("ok") is True or d.get("receipt_released") is True:
                exact(d, ok=True, receipt_released=True, receipt=self.lane_receipt, mutation_submitted=False,
                      project_touched=False)
                need(not outcomes.uncertain(d) and self._lane_bound(session, self.scope, d) == self.new_lane,
                     "release cannot identify the newly created automation lane")
                exact(d.get("verification"), lane_empty=True, created_is_bound=True)
                if self.lane202 is not None:
                    self.lane202.pop("release_native_error", None)
                    self.lane202.update(receipt_released=True, release_request_id=str(d["id"]))
                self.lane_receipt = None
            else:
                # D156 may re-read only this exact receipt on a transient native
                # readback failure. A changed scope or lost acknowledgement is not that.
                exact(d, ok=False, mutation_submitted=False, error="channel_lane_receipt_readback_incomplete")
                need(not outcomes.uncertain(d) and d.get("receipt", self.lane_receipt) == self.lane_receipt,
                     "unconfirmed release of the created lane")
        except (ValueError, TypeError, KeyError) as exc:
            self._hold(session, op, d, exc)
        return d                        # not released yet: the tool code asks again (retain changes nothing)

    def _edit(self, session, op, wire, checkpoint):
        paired = op in (G.EDIT, CURVE) and session._sending and wire.endswith(":retain=1")
        if paired:
            wire = wire.removesuffix(":retain=1")
        if op == G.EDIT:
            command, *what = self._rows(session, wire)
            verify = self._verify_rows
        else:
            need(not self.open and self.scope and self.frame and wire not in self.sent, "missing preview or repeated edit")
            m = re.fullmatch(re.escape(self._head(CURVE)) + rf":point_id=({G.HEX}):shape_kind=(\w+)(?::shape_xyw=([-+.,\deE]+))?", wire)
            need(m and m[1] in _frame(self.frame), "unmatched curve request")
            what, verify = [m[1], {"ramp": "linear", "hold": "step"}.get(m[2], m[2]), m[3]], self._verify_curve
            O.available_form(self._raise(session, 6), CURVE, 6)
            command = self._once(wire)
        d = self._send(session, op, command + (":retain=1" if paired else ""), checkpoint)
        try:
            self._fresh(d, session.project)
            if self._nothing_sent(d):
                why = str(d["error"])
                if d.get("detail") and isinstance(d["detail"], str):
                    why += ": " + d["detail"]
                raise _stopped(why, d)
            if d.get("cubase_did_not_apply_while_recording") is True and not (
                    outcomes.uncertain(d) or host16_batch.disputed_lane(op, d)):
                self.failed = True      # 15: Cubase's own answer goes to the tool code as it is
                return d
            _reply_scope(op, wire, d)
            # Do this before adding an entry to the verified gesture, not after
            # it has already been counted as a confirmed native Undo step.
            self._effect_owner(session, op, d)
            verify(session, d, *what)
            self.meter_at_edit = (self.frame, d.get("meter_at_edit"))
            if paired and d.get("retained"):
                need(self.open and d.get("retain_requested") is True and not d.get("retain_kept")
                     and d["retained"] == [host16_batch._HISTORY[op]], "unrelated retained receipt")
                self.reports[-1].update(receipt_released=True, release_request_id=str(d["id"]), retained_by_write=True)
                self.open = None
        except (ValueError, KeyError, TypeError, ArithmeticError) as exc:
            self._hold(session, op, d, exc)
        if d.get("mutation_submitted") is True:
            session.turn.mutated = True
        return d

    def dispatch(self, session, op, wire, writes, checkpoint):
        try:
            need(not self.failed and self.observation.project_id == session.project.id, "stale gesture owner")
            if op == G.PREVIEW and not writes:
                return self._preview(session, wire)
            session.turn.check_write()
            step = {G.EDIT: self._edit, CURVE: self._edit, G.RETAIN: self._release, RETAIN_CURVE: self._release,
                    ENSURE: self._lane, RETAIN_LANE: self._release_lane}
            need(writes is True and op in step, "unexpected operation in an automation edit")
            return step[op](session, op, wire, checkpoint)
        except BridgeError:
            self.failed = True
            raise
        except (ValueError, KeyError, TypeError, OSError, ArithmeticError) as exc:
            self.failed = True
            if self.open:
                self.reports[-1]["release_error"] = str(exc)
                raise BridgeError(f"The automation edit is applied, its receipt release is unconfirmed ({exc}). Do not replay.",
                                  outcome="applied_pending") from exc
            raise _stopped(str(exc)) from exc


GUARDED = (G.PREVIEW, G.EDIT, G.RETAIN, CURVE, RETAIN_CURVE, ENSURE, RETAIN_LANE)



def _decoded_gain_samples(values):
    """The same binary32 cast as 15's automation-gain-conversion-operation.inc.
    Evaluate host16_automation_codec::gain::inverse0 in its native order. These
    are interpolated fader samples for the plan, not host-confirmed edits.
    """
    import math
    import struct
    out = []
    f32 = struct.Struct("<f")
    for sample in values:
        if type(sample) not in (float, int):
            raise _stopped("the interpolated fader value is not numeric")
        try:
            stored, = f32.unpack(f32.pack(sample))
        except (struct.error, OverflowError):
            raise _stopped("the interpolated fader value cannot be stored as a float") from None
        if not math.isfinite(stored):
            raise _stopped("the interpolated fader value is not finite")
        y = stored * 32767.0
        if y < 18688.0:
            v = y * (y * 1.43167471e-09)
        elif abs(y - 25856.0) < 0.001:
            v = 1.0
        elif y < 25856.0:
            v = y * 6.975446428e-05 - 0.80357142857
        elif y == 32767.0:
            v = 2.0
        else:
            v = y * 0.00014469686 - 2.74128201418
        if not math.isfinite(v) or v < 0:
            raise _stopped("no valid linear gain for this fader value")
        out.append(v)
    return tuple(out)


class RowsSession(Session16):
    """Session16 whose automation writes all go through one Rows gesture."""

    paired_points = True
    paired_curves = True
    _curve_scope = None

    def verified_inline_times303(self, result):
        g = self.turn.volume_gesture
        if (g is None or g.failed or g.open or self.turn.uncertain_write is not None
                or not g.frame or not result.get("frame") or g.frame.get("frame") != result["frame"]):
            return {}
        return getattr(g, "_inline_times303", {})

    def lane_plan_times(self, preview, *, relative_only, needs_add):
        """Planning copy only. Never turn a raw lane into a clock-qualified native frame."""
        if self.turn.uncertain_write is not None:
            self.turn.check_write()
        g, snap = self.turn.volume_gesture, preview["snapshot"]
        if not g or g.failed or not g.frame or _tokens(g.frame) != _tokens(snap):
            raise _stopped("the automation preview is no longer current")
        domain, kind, period = g.clock
        why = (preview.get("start_domain_unavailable_why") or snap.get("start_domain_unavailable_why")
               or preview.get("seconds_unavailable_why") or snap.get("seconds_unavailable_why")
               or g.wired.get("add_reason") or g.wired.get("move_reason"))
        def missing(reason):
            return _stopped(f"the automation lane has no usable time coordinates: {reason}", preview)
        if domain not in ("stored_project_ticks_480", "stored_project_seconds"):
            raise missing(why or "unconfirmed point-list time domain")
        fields = ("time_unit", "time_domain", "point_list_domain_type", "point_list_domain_period")
        if (any(k in snap and snap[k] != preview.get(k) for k in fields)
                or not automation_clock_consistent({**preview, **snap})
                or any(d.get("start_domain_unavailable_why") for d in (preview, snap))):
            raise missing("conflicting or unconfirmed point-list clock")
        ticks = domain == "stored_project_ticks_480" and g.time_unit == "stored_native_ticks"
        periodic = (domain == "stored_project_seconds" and g.time_unit == "stored_native_time"
                    and type(kind) is int and kind > 0 and kind != 0x11 and G._finite(period) and period > 0)
        if not (ticks or periodic):
            raise missing(why or "unconfirmed point-list time domain")
        points = g.frame["points"]
        values = [p.get("project_tick" if ticks else "native_time") for p in points]
        if not all(map(G._finite, values)):
            raise missing("incomplete coordinates for the observed point-list domain")
        # Pure unbounded thinning uses only ordering and fractions on the stored
        # axis. No point moves, and no raw coordinate is presented as a second.
        if not relative_only:
            # A hard edge always adds points. A tempo read cannot make a
            # native "add" refusal writable or change the current preview.
            if needs_add and g.wired.get("add") is False:
                raise _stopped(g.wired.get("add_reason") or "adding points is not wired", preview)
            if (any(d.get("seconds_qualified", True) is not True or d.get("seconds_unavailable_why")
                    for d in (preview, snap)) or str(why).startswith("automation_seconds_never_compared_live")):
                raise missing(why or "unconfirmed seconds on this lane")
            if periodic:
                values = [v * period for v in values]  # host16_time_domain16.inc: Domain16.toSeconds
            else:
                from .project_time import map_project_ticks
                values = map_project_ticks(self, self.project, values)
            if not all(map(G._finite, values)):
                raise missing("non-finite project time")
        return {p["point_id"]:v for p,v in zip(points, values, strict=True)}

    def decode_lane_fader_samples(self, values):
        """Only the current native preview can qualify the volume law. Never carry this across lanes."""
        g = self.turn.volume_gesture
        if self.turn.uncertain_write is not None:
            self.turn.check_write()
        if (not g or not g.frame or g.failed or not getattr(g, "gain_v5_mode0", False)
                or self.turn.lane_binding is not None):
            raise _stopped("no verified volume law for this automation lane")
        return _decoded_gain_samples(values)

    @staticmethod
    def lane_gain_db(value):
        """Numerical gain for planning only. No dB display rounding or silence label."""
        from math import log10
        return 20.0 * log10(value) if value else -float("inf")

    @classmethod
    def offset_lane_gain(cls, gain, multiplier, delta, ceiling):
        """Keep actual silence exact; evaluate positive gains before display rounding."""
        if gain == 0:
            return gain, False
        source = cls.lane_gain_db(gain)
        want = source * multiplier + delta
        if want == source:
            return gain, False
        return 10.0 ** (min(want, ceiling) / 20.0), want > ceiling

    def discrete_plugin_lane(self, key, preview):
        """Only a verified, scoped SDK lane whose current preview is a toggle or native step table."""
        gesture = self.turn.volume_gesture
        return bool(gesture and not gesture.failed and gesture.frame and gesture.value_unit == "SDK_normalized"
                    and _discrete(self.turn, key, preview, _tokens(gesture.frame), gesture.steps))

    def curve_frame(self, scope, expected):
        """Continue this exact sequence only. Every native edit still compares
        the live owner, lane and frame, including layout and clock, before submit."""
        gesture, binding = self.turn.volume_gesture, self.turn.lane_binding
        if (scope != self._curve_scope or not expected or gesture is None or gesture.failed
                or gesture.open or gesture.lane_receipt is not None or self.turn.uncertain_write is not None
                or binding is not None and not binding.scoped
                or not gesture.frame or gesture.frame.get("frame") != expected):
            return None
        return gesture.frame

    @property
    def channel_value_rows_cap(self):
        # The old observed-volume gesture has a 512-row limit. Whole-lane rows advertise their own limit.
        return self.turn.volume_gesture.can["max_rows"] if self.turn.volume_gesture else None

    def bound_project16(self):
        # A failed ensure/release can fall through the 15 adapter's optional Read
        # annotation. Surface the original uncertain write before another project
        # or controller is read under this interrupted gesture.
        if self.turn.uncertain_write is not None:
            self.turn.check_write()
        if self._project is not None:
            return self._project
        project = super().bound_project16()
        # The point ops of this bridge read the whole request and take ticks, as build 53 of the 15 bridge does. The 15 tool
        # code asks for that through these names (midi_caps.engine53); no MIDI operation is reachable from this session.
        self._project = replace(project, capabilities=project.capabilities | set(ENGINE52_OPS))
        turn = self.turn
        try:
            if not turn.volume_started:
                turn.volume_started = True
                turn.volume_gesture = begin(self)
            need(turn.volume_gesture is not None, "the edit was interrupted")
        except ValueError as exc:
            self._project = None
            raise _stopped(str(exc)) from exc
        except BaseException:
            self._project = None
            raise
        return self._project

    def _dispatch(self, command, *, writes=False, checkpoint=None):
        op, _, rest = command.partition(":")
        if op not in GUARDED:
            # The 15 caller falls back to inspect on a missing preview. A verified
            # missing lane still follows that route. A rejected proof is terminal.
            if (op == INSPECT and self.turn.refusal is not None and self.turn.volume_gesture is not None
                    and self.turn.volume_gesture.failed):
                raise self.turn.refusal
            if writes:
                raise BridgeError("This automation edit does not authorize another write or a recovery command.",
                                  outcome="not_submitted")
            reply = super()._dispatch(command, writes=writes, checkpoint=checkpoint)
            binding = self.turn.lane_binding
            if op == INSPECT and binding is None and reply.get("ok") is True:
                gesture = self.turn.volume_gesture
                key = reply.get("parameter_key") or ""
                if gesture is not None and (key == "pan" or key.startswith("send")):
                    try:
                        gesture._observe_device202(self, key, reply, absent=reply.get("lane_present") is False)
                        need(not gesture.missing202 or reply.get("lane_present") is False,
                             "another edit created this automation lane")
                    except (ValueError, KeyError, TypeError) as exc:
                        if self.turn.mutated or self.turn.uncertain_write is not None:
                            raise
                        gesture.failed = True
                        raise _stopped(str(exc), reply) from exc
            if (op == INSPECT and binding is not None and binding.scoped and reply.get("ok") is False
                    and reply.get("error") == NO_LANE):
                # 15 answers lane_present=false here, and add_points then creates the lane. Only this one name means "no lane":
                # any other refusal stays an error. The bridge proves the absence again before it creates.
                key = self.turn.plugin_lane[0] if self.turn.plugin_lane else f"native_{binding.key}"
                return {**reply, "ok": True, "error": None, "lane_present": False, "parameter_key": key, "points": [], "points_complete": True}
            return reply
        self.bound_project16()
        reply = self._lane(op, rest, command, writes, checkpoint)     # scope translation, then Rows.dispatch
        if op in (G.EDIT, CURVE):
            # Bind only the exact 15-shaped caller scope, before any plug-in
            # alias is translated. Rows._edit checks the complete native scope.
            self._curve_scope = (rest.partition(":expected_owner=")[0] if reply.get("ok") is True
                                 and reply.get("independent_readback") is True
                                 and reply.get("effect_verified") is True else None)
        binding, alias = self.turn.lane_binding, self.turn.plugin_lane
        if binding is not None and reply.get("ok") is True and op in (G.PREVIEW, G.EDIT, CURVE):
            reply = _step_frames(reply, self.turn.volume_gesture.steps)
        if alias is not None:
            if reply.get("parameter_key") == f"native_{alias[1]}":
                reply["parameter_key"] = alias[0]
            if reply.get("value_unit") == "SDK_normalized":
                reply["value_unit"] = "pan_normalized"
        return reply


class RowsMailbox(Mailbox16):
    @contextmanager
    def session(self):
        with batch_scope.fresh_reads(), self._real.session() as real:
            wrapped = RowsSession(real, self._only, self._turn)
            try:
                yield wrapped
                wrapped.flush()
            except BaseException:
                wrapped.discard("not_sent_the_tool_call_failed_before_use")
                raise
            finally:
                if wrapped._ladder is not None:
                    self._turn.raised += wrapped._ladder.raised


def _in_a_take(out, asked):
    """The 15 tool code knows a running take only when it changes values (automation_ops.py:809); for new, moved and deleted points
    and for curves it asks for a receipt that cannot exist then, and calls a proven edit incomplete. Say what the bridge proved."""
    batches = out["automation_gesture"]["batches"]
    if hasattr(txn, "settle_take"):
        # New 15 adapters distinguish a confirmed take from a partially completed plan. Do not turn a
        # failed follow-up (for example a curve after insertion) into success by counting earlier points.
        if batches and all(b.get("undo_bracket") for b in batches):
            out["undo_steps"] = 0
            if out.get("status") == "applied":
                out.setdefault("recording_note", txn.TAKE_NOTE)
        return
    if out.get("status") != "incomplete" or out.get("result_unknown") or not batches or not all(b.get("undo_bracket") for b in batches):
        return
    done = sum(b["points"] for b in batches)
    out["recording_note"] = txn.TAKE_NOTE
    if done == asked:
        out.pop("error", None)
        out.update(status="applied", operation_count=len(batches))
    else:
        out.update(outcome="partially_applied", do_not_replay=True,
                   error=f"{done} points are applied and verified during the recording take; the rest was not sent. Read the lane before going on.")


def _edit_grid(guard):
    # Use this verified frame only. Neither a project/session cache nor a
    # separately requested grid can prove the meter at the point edit.
    sample = getattr(guard, "meter_at_edit", None)
    if not sample or sample[0] is not guard.frame or not isinstance(sample[1], dict):
        return None
    from .music import ScoreGrid
    packet = sample[1]
    try:
        sig = packet["time_signature"]
        if (packet.get("ppq") != 480 or type(sig.get("event_count")) is not int
                or not isinstance(sig.get("events"), list) or sig["event_count"] != len(sig["events"])):
            return None
        grid = ScoreGrid.from_native(packet)
        if all(m.beat_unit <= 128 and not m.beat_unit & (m.beat_unit - 1) for m in grid.meters):
            return grid
    except (AttributeError, KeyError, TypeError, ValueError, ArithmeticError):
        pass
    return None


def _observed_points(out, guard, evidence=None):
    """Use only the final native frame already accepted by Rows. Preserve the 15
    receipt's subset and order (edit_points), identities, raw data and both tokens.
    Never fill a failed receipt with the previous preview or a requested value."""
    if (not isinstance(out, dict) or out.get("status") not in ("applied", "no_change")
            or out.get("result_unknown") or out.get("do_not_replay") or out.get("frame_note")
            or not isinstance(out.get("points"), list) or not out["points"]
            or not isinstance(guard, Rows) or guard.failed or guard.open or not guard.frame
            or not guard.scope or not guard.frame.get("frame") or guard.frame["frame"] != out.get("frame")):
        return out
    match = _SCOPE.search(guard.scope)
    if not match:
        return out
    from ..facade import CubaseStudio
    from ..musical_notation import linear_to_db

    unit = _unit(match["key"])
    grid = _edit_grid(guard)
    raw = guard.frame["points"]
    if guard.curve_values:
        previous = guard.curve_values["points"]
        if (len(previous) != len(raw) or _tokens(guard.curve_values)[:2] != _tokens(guard.frame)[:2]
                or any(a["point_id"] != b["point_id"] or a["native_float_value"] != b["native_float_value"]
                       for a, b in zip(previous, raw))):
            return out
        raw = [{**{k: prev[k] for k in ("linear_gain", "normalized") if k in prev}, **p}
               for prev, p in zip(previous, raw)]
    if unit == "SDK_normalized" and guard.steps:
        raw = _step_frames({"after": {"points": raw}}, guard.steps)["after"]["points"]
    by_id = {p["point_id"]: p for p in raw}
    labels = {}
    if unit == "SDK_normalized" and evidence:
        from .host16_plugin_curve import option_labels, observed_label
        labels = option_labels(evidence, guard.steps)
    enriched = []
    for item in out["points"]:
        pid = item.get("point_id", item.get("id")) if isinstance(item, dict) else None
        point = by_id.get(pid)
        if point is None or item.get("id", pid) != pid:
            return out
        if any(k in item and k in point and item[k] != point[k] for k in
               ("native_float_value", "project_tick", "context_scalar_time", "linear_gain", "normalized")):
            return out
        row = dict(item)
        for k in ("native_float_value", "context_scalar_time", "project_tick", "stored_value_out_of_range",
                  "plugin_step_count", "step_index"):
            if k in point:
                row.setdefault(k, point[k])
        if unit == "linear_gain":
            gain = point.get("linear_gain")
            if G._finite(gain) and gain >= 0:
                row.update(linear_gain=gain, db=linear_to_db(gain))
        elif unit in ("pan_normalized", "mute_binary") and guard.value_unit == unit:
            value = point.get("native_float_value")
            if G._finite(value) and 0 <= value <= 1 and (unit != "mute_binary" or value in (0, 1)):
                row["normalized"] = value
        elif unit == "SDK_normalized":
            # Never treat the pan adapter's native float (possibly an enum index)
            # as the normalized plug-in value. Respect the exact same codec as reads.
            value = point.get("normalized")
            if G._finite(value) and 0 <= value <= 1:
                row["normalized"] = value
                if labels and (seen := observed_label(labels, point, value, guard.steps)):
                    row["display"], row["display_source"] = seen
            else:
                row.pop("normalized", None)
        seconds = point.get("context_scalar_time")
        if guard.time_unit == "project_canonical_seconds" and G._finite(seconds):
            # No extra clock request. An exact tick and a decimal seconds literal
            # are reusable even when this write never needed a project meter.
            CubaseStudio._annotate_automation_time(row, seconds, grid, None)
        enriched.append(row)
    result = dict(out, points=enriched)
    if isinstance(out.get("added"), list):
        added = {p.get("point_id", p.get("id")): p for p in enriched}
        result["added"] = [{**p, **added.get(p.get("point_id", p.get("id")), {})}
                           if isinstance(p, dict) else p for p in out["added"]]
    if guard.time_unit:
        result.setdefault("time_unit", guard.time_unit)
        result.setdefault("seconds_qualified", guard.time_unit == "project_canonical_seconds")
    if guard.clock and guard.clock[0]:
        result.setdefault("time_domain", guard.clock[0])
    if guard.value_unit:
        result.setdefault("value_unit", guard.value_unit)
    return result


def _run(studio, only, target, action, kw, *, evidence=None, **turn):
    from .. import facade16 as F16
    from ..adapters.automation_ops import ChannelAutoPointOp, mutate_channel_automation_points

    class View(F16._View):
        @staticmethod
        def _offset_channel_batches(session, project, ch_id, key, plan, old, gain, checkpoint, first_preview=None):
            """One request, one undo step (the 15 planner sends 32 points per request)."""
            res = mutate_channel_automation_points(session, project, ch_id, key, [ChannelAutoPointOp(
                action="set_value", point_id=pid, **({"linear_gain": v} if gain else {"normalized": v})) for pid, v in plan.items()],
                checkpoint=checkpoint, **({"first_preview": first_preview} if first_preview else {}))
            steps = [{k: res.get(k) for k in ("status", "request_id", "error")}]
            if res.get("status") not in ("applied", "no_change"):
                return {"status": "incomplete", "error": res.get("error") or "Cubase did not verify the new point values.",
                        "batches": steps, **{k: res[k] for k in (
                            "rolled_back", "rollback_request_ids", "result_unknown", "do_not_replay",
                            "automatic_retry_allowed", "outcome", "receipt_pending", "request_id") if k in res}}
            return {"status": res["status"], "changed_point_ids": list(plan) if res["status"] == "applied" else [], "batches": steps,
                    "undo_steps": res.get("operation_count", 0)}

    observation = None

    def call(view):
        nonlocal observation
        view.mailbox = RowsMailbox(studio.mailbox, only, view.mailbox._turn)
        try:
            return view.automation_edit(target, action, **kw)
        except (BridgeError, ValueError) as exc:
            guard = view.mailbox._turn.volume_gesture
            if not getattr(guard, "lane202", None) or view.mailbox._turn.uncertain_write is not None:
                raise
            return dict(status="incomplete", error=str(exc), automatic_retry_allowed=False, do_not_replay=True)
        finally:
            observation = view.mailbox._turn.volume_gesture

    def words(out):
        if isinstance(out, dict):
            if getattr(observation, "device202", None):
                out["channel_device_scope"] = observation.device202
            lane = getattr(observation, "lane202", None)
            if lane:
                out["lane_creation"] = lane
                if out.get("status") not in ("created", "applied"):
                    out.update(automatic_retry_allowed=False, do_not_replay=True)
                    if (lane["status"] == "created" and not out.get("result_unknown")
                            and out.get("outcome") in (None, "not_submitted")):
                        out.update(status="incomplete", outcome="partially_applied")
                    if getattr(observation,"device202",None):
                        native = lane.get("release_native_error") or lane.get("native_error")
                        if native and out.get("result_unknown"):
                            out["native_error"] = native
                            out["error"] = f"{native}. Inspect the automation lane before any new edit. Do not replay."
                        if (out.get("outcome") == "partially_applied" and not observation.reports
                                and lane["status"] == "created" and lane.get("receipt_released") is True):
                            if out.get("error"):
                                out["subsequent_error"] = out["error"]
                            out["error"] = ("Cubase created an empty automation lane. The following point edit "
                                            "was not confirmed. Do not replay the whole action.")
        if isinstance(out, dict) and "volume_gesture" in out:
            out["automation_gesture"] = out.pop("volume_gesture")
            batches = out["automation_gesture"].get("batches", ()) if isinstance(out["automation_gesture"], dict) else ()
            if batches and isinstance(batches[-1], dict) and isinstance(batches[-1].get("lane_display"), str):
                out["lane_display"] = batches[-1]["lane_display"]
            if "receipt_note" in out:
                out["receipt_note"] = out["receipt_note"].replace("volume edit", "automation edit")
            _in_a_take(out, len(kw.get("points") or kw.get("point_ids") or [action]))
        return out
    # _run asks this exact class whether track IDs need their public form back
    out = F16._run(studio, only, "automation_edit", call, View, **turn)
    return words(F16._track_ids(_observed_points(out, observation, evidence)))


def route(name, studio, only, args, kwargs):
    from .. import facade as F
    from .. import facade16 as F16
    from .host16_plugin_lane import features, resolve
    kw = dict(kwargs)
    given = dict(zip(("target", "action"), args))
    target, action = (given.get(k, kw.pop(k, d)) for k, d in (("target", "channel_lane"), ("action", None)))
    if target == "channel_volume":
        if kw.get("parameter_key") not in (None, "volume"):
            raise ValueError("Use channel_lane with parameter_key for non-volume points.")
        target, kw["parameter_key"] = "channel_lane", "volume"
    if target != "plugin_parameter":
        return _run(studio, only, target, action, kw)
    if features(only).get("lane_identity") is not True:      # no instance in the scope: today's route and its refusals
        return F16.automation_edit(studio, only, target, action, **kw)
    plugin_id, parameter_id = kw.pop("plugin_id", None), kw.pop("parameter_id", None)
    parsed = F._PLUGIN_ID_RE.fullmatch(plugin_id or "")
    if parsed is None or type(parameter_id) is not int or parameter_id < 0:
        raise ValueError("target='plugin_parameter' requires plugin_id (plugins_read_slots) and parameter_id "
                         "(plugin_parameters_read).")

    from .host16_plugin_curve import prepare, receipt

    options, evidence = {}, []
    def owner(s):
        s.turn.lane_action = action
        return prepare(s, resolve(s, parsed, parameter_id), plugin_id, action, kw, options, evidence)

    binding = F16._with_session(studio, only, "automation_edit", owner)
    kw.pop("channel", None)
    kw.pop("parameter_key", None)
    out = _run(studio, only, "channel_lane", action, {**kw, "channel": f"{binding.project_id}.{binding.track}", "parameter_key": "pan"},
               plugin_lane=("pan", binding.key), lane_binding=binding, project_id=binding.project_id, evidence=evidence)
    return receipt(out, plugin_id, binding, options)
