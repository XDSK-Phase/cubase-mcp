"""Cubase 16 ordinary command observations and the scoped Cycle setter.
Only predefined names are observable. Registration does not authorize execution.
"""
from __future__ import annotations

import math
from time import monotonic, sleep
from urllib.parse import quote

from . import batch_scope, cooperation
from .mailbox import BridgeError

CYCLE = ("Transport", "Cycle")
ORDINARY = {
    "Transport": frozenset({"Stop", "To Left Locator", "To Right Locator", "Return to Zero", "Cycle",
                            *(f"To {kind}Marker {i}" for kind in ("", "Cycle ") for i in range(1, 10))}),
    "Edit": frozenset({"Undo", "Redo"}),
    "Zoom": frozenset({"Undo Zoom", "Redo Zoom", "Zoom In", "Zoom Out"}),
}


def capability(table, key):
    flags = table.raw.get("p7")
    return isinstance(flags, dict) and flags.get(key) is True and flags.get("unrestricted_dispatch") is False


def _bound(project, reply, op):
    root = reply.get("expected_root")
    scope = {"list_native_commands": "command_registration", "query_command_state": "command_state",
             "set_transport_cycle": "scoped_cycle"}[op]
    if reply.get("ok") is True or reply.get("submitted") is True:
        if (reply.get("request_gate") != scope or reply.get("request_gate_checked") is not True
                or reply.get("approval_reusable") is not False):
            return False
    return (reply.get("operation") == op and type(reply.get("expected_pid")) is int
            and reply["expected_pid"] == project.pid and isinstance(root, str)
            and root.lower().lstrip("0") == project.root.lower().removeprefix("0x").lstrip("0")
            and reply.get("command_dispatched") is False and reply.get("restore_performed", False) is False
            and reply.get("automatic_retry_allowed") is False)


def _number(v):
    return type(v) in (int, float) and math.isfinite(v)


def _claim(project):
    turn = cooperation.current()
    if turn is not None and turn.takeover:
        return {**turn.hand_back("transport_control", turn.takeover), "action": "toggle_cycle",
                "project_id": project.id, "submitted": False, "automatic_retry_allowed": False}
    return None


def _settled(s, wanted):
    # 15 reads the flag for up to 0.6 s after the switch (adapters/transport_ops.py:209-232)
    deadline = monotonic() + 0.6
    while True:
        try:
            state = s.ladder.read_transport()
        except BridgeError:
            return None
        if state.get("cycle_enabled") is wanted:
            return state
        if monotonic() >= deadline:
            return None
        sleep(0.06)


def _frame(sample, expected):
    # The user may play, record or move a locator meanwhile (15 compares only the flag): the frame has to be complete, not equal.
    return (isinstance(sample, dict) and type(sample.get("playing")) is bool and type(sample.get("recording")) is bool
            and sample.get("cycle_enabled") is expected and sample.get("cycle_parameter") is expected
            and all(_number(sample.get(k)) for k in ("left_seconds", "right_seconds", "position_seconds")))


def cycle(s, checkpoint=None, *, phrase_idle=False):
    """Convert toggle_cycle to exactly one absolute compare-and-set under a single session."""
    with batch_scope.fresh_reads():
        project = s.project
        paused = _claim(project)
        if paused is not None:
            return paused
        table = s.ladder.table()
        guarded = phrase_idle and capability(table, "phrase_idle_v1")
        if not capability(table, "absolute_cycle"):
            raise s.ladder.refuse("toggle_cycle", "this bridge does not advertise scoped set_transport_cycle")
        s.ladder.ensure(5)
        before = s.ladder.read_transport()
        if (type(before.get("recording")) is not bool or type(before.get("playing")) is not bool
                or type(before.get("cycle_enabled")) is not bool
                or not all(_number(before.get(k)) for k in ("position_seconds", "left_seconds", "right_seconds"))):
            raise s.ladder.refuse("toggle_cycle", "incomplete transport observation")
        expected, wanted = before["cycle_enabled"], not before["cycle_enabled"]
        op = "set_transport_cycle"
        wire = (f"{op}:{project.wire}:expected_cycle={int(expected)}:enabled={int(wanted)}"
                f":expected_playing={int(before['playing'])}:expected_position_seconds={before['position_seconds']:.17g}"
                f":expected_left_seconds={before['left_seconds']:.17g}:expected_right_seconds={before['right_seconds']:.17g}")
        turn = cooperation.current()
        rolling = turn.running_sample if turn and turn.watch and turn.transport_origin else None
        track = (rolling is not None and rolling[0] == project.id and before["playing"] and not before["recording"]
                 and getattr(s.ladder, "cycle_sample_v1", False) is True)
        if guarded:
            wire += ":phrase_idle=1"
        elif track:
            tick, at, cycle_flag, l, r = rolling[2]
            wire += f":stop_sample={tick},{at:.17g},{int(cycle_flag)},{l:.17g},{r:.17g}"
        paused = _claim(project)
        if paused is not None:
            return paused

        def last_check():
            if checkpoint is not None:
                checkpoint()
            turn = cooperation.current()
            if turn is not None and turn.takeover:
                raise BridgeError("Transport taken over before Cycle. No change was submitted.")

        try:
            reply = s.real.call(wire, writes=True, checkpoint=last_check, defer=False)
        except BridgeError as exc:
            if exc.outcome != "not_submitted":
                s.turn.mutated = True
            raise
        except ValueError as exc:
            reply = getattr(exc, "reply", None)
            if not isinstance(reply, dict):
                raise
        if not isinstance(reply, dict):
            s.turn.mutated = True
            raise BridgeError("Cycle did not return a receipt. Read transport state before another action.",
                              outcome="unknown")
        if reply.get("error") == "host_busy" and reply.get("submitted") is False:
            from .host16_ladder import busy
            raise s.refused(op, busy(reply, s.only), True)
        bound = _bound(project, reply, op)
        bare_denial = ("operation" not in reply and reply.get("submitted") in (None, False)
                       and reply.get("host_calls_this_request") == 0 and reply.get("project_touched") is False)
        refused = (reply.get("ok") is False and reply.get("executed") is False
                   and not reply.get("result_unknown") and not reply.get("submit_count")
                   and ((bound and reply.get("submitted") is False) or bare_denial))
        if not refused:
            s.turn.mutated = True
        observed = (bound and reply.get("readback_observed") is True
                    and type(reply.get("cycle_enabled")) is bool
                    and reply["cycle_enabled"] is reply.get("cycle_parameter")
                    and _frame(reply.get("before"), expected)
                    and _frame(reply.get("after"), reply["cycle_enabled"])
                    and reply.get("playing") is reply["after"]["playing"] and reply.get("recording") is reply["after"]["recording"]
                    and _number(reply.get("position_seconds"))
                    and reply["position_seconds"] == reply["after"]["position_seconds"])
        matched = not guarded or reply.get("phrase_idle_matched_before_set") is True
        written = (observed and matched and reply.get("ok") is True and reply.get("effect_verified") is True
                   and reply.get("cycle_requested") is wanted and reply.get("cycle_before") is expected
                   and reply["cycle_enabled"] is wanted and reply.get("submitted") is True
                   and reply.get("executed") is True and reply.get("result_unknown") is False
                   and type(reply.get("submit_count")) is int and reply["submit_count"] == 1
                   and reply.get("no_op") is False and reply.get("read_only") is False)
        if (written and track and turn.running_sample == rolling
                and reply.get("transport_tick_ms") is not None):
            # Only a verified, explicitly requested change on our original pass
            # can advance a running anchor. Polls never mint a new one.
            turn.remember_running(project, dict(reply, verified=reply["effect_verified"], playback_anchor=reply.get("after")))
        out = {"action": "toggle_cycle", "project_id": project.id, "operation": op,
               "status": "applied" if written else "refused" if refused else "incomplete",
               "outcome": "applied" if written else "not_submitted" if refused else "unknown",
               "submitted": False if refused else reply.get("submitted") if bound else None,
               "automatic_retry_allowed": False, "request_id": str(reply["id"]) if "id" in reply else None,
               "cycle_before": expected, "cycle_requested": wanted, "cycle_enabled": reply["cycle_enabled"] if observed else None,
               "readback_observed": observed, "effect_verified": written, "before": before,
               "after": reply["after"] if observed else None, "receipt": reply}
        if observed:
            out.update(playing=reply["playing"], recording=reply["recording"], position_seconds=reply["position_seconds"])
        if phrase_idle:
            out["phrase_idle_guard"] = "before_set" if guarded else "client_observation"
        if not written and matched and bound and reply.get("error") == "cycle_requested_value_not_observed" and reply.get("submitted") is True:
            later = _settled(s, wanted)
            if later is not None:
                out.update(status="applied", outcome="applied", readback_observed=True, effect_verified=True, cycle_enabled=wanted,
                           after=later, **{k: later.get(k) for k in ("playing", "recording", "position_seconds")})
                return out
        if not written:
            out["error"] = reply.get("error") or "Cycle receipt did not verify this scope, outcome or frame"
        return out


def _catalog(s, category, command, checkpoint):
    project = s.project
    op = "list_native_commands" if command is None else "query_command_state"
    wire = op + ":" + project.wire
    if category is not None:
        wire += ":category=" + quote(category, safe="")
    if command is not None:
        wire += ":name=" + quote(command, safe="")
    with batch_scope.fresh_reads():
        s.ladder.ensure(2)
        r = s.real.call(wire, writes=False, checkpoint=checkpoint, defer=False)
    if (not isinstance(r, dict) or not _bound(project, r, op) or r.get("ok") is not True
            or r.get("read_only") is not True or r.get("submitted") is not False or r.get("observed_twice") is not True
            or r.get("catalog_scope") != "ordinary_names_only" or r.get("execution_verified") is not False):
        why = r.get("error") if isinstance(r, dict) else None
        raise s.ladder.refuse(op, why or "ordinary-command observation did not match the project or operation")
    return r


def observe(s, table, served, action, category, command, checkpoint):
    """Called only for list/state. Return None to use the original table-only result."""
    if action not in ("list", "state"):
        return None
    scoped_cycle = capability(table, "absolute_cycle")
    if scoped_cycle and CYCLE not in served:
        served.append(CYCLE)
    if (not capability(table, "ordinary_command_catalog") or not capability(table, "query_only_known_names")
            or (category is not None and category not in ORDINARY)):
        return None
    if action == "state":
        if category not in ORDINARY or command not in ORDINARY[category]:
            return None
        r = _catalog(s, category, command, checkpoint)
        raw = r.get("raw_tresult")
        registered = r.get("registered")
        known = type(raw) is int and raw in (0, 1)
        if (r.get("category") != category or r.get("command") != command or type(registered) is not bool
                or r.get("enabled_queried") is not registered or registered != (type(raw) is int)
                or (not registered and raw is not None)
                or r.get("enabled") is not ((raw == 0) if known else None)):
            raise s.ladder.refuse("query_command_state", "unexpected target or isEnabled result")
        return {**r, "served": (category, command) in served, "status": "observed" if known or not registered else "incomplete",
                "project_id": s.project.id, "note": "Registration, whether the command is enabled, and whether Cycle "
                "is switched on are separate. transport_read reports cycle_enabled."}
    r = _catalog(s, category, None, checkpoint)
    cats = r.get("categories")
    if not isinstance(cats, list):
        raise s.ladder.refuse("list_native_commands", "missing command categories")
    names = {}
    seen = set()
    def row(c, n, registered):
        run = (c, n) in served
        return {"name": n, "registered": registered, "served": run,
                "policy": "scoped_absolute_cycle" if (c, n) == CYCLE and scoped_cycle else
                "existing_verified_route" if run else "state_only"}
    for cat in cats:
        if (not isinstance(cat, dict) or cat.get("name") not in ORDINARY or cat["name"] in names
                or category not in (None, cat["name"]) or not isinstance(cat.get("commands"), list)):
            raise s.ladder.refuse("list_native_commands", "unexpected command category")
        c = cat["name"]
        names[c] = []
        for n in cat["commands"]:
            if not isinstance(n, str) or n not in ORDINARY[c] or (c, n) in seen:
                raise s.ladder.refuse("list_native_commands", "unexpected ordinary command or duplicate")
            seen.add((c, n))
            names[c].append(row(c, n, True))
    if len(seen) != r.get("registered_ordinary_count"):
        raise s.ladder.refuse("list_native_commands", "incomplete command inventory")
    for c, n in served:
        if (c, n) not in seen and category in (None, c):
            names.setdefault(c, []).append(row(c, n, False if n in ORDINARY.get(c, ()) else None))
            seen.add((c, n))
    return {"total_commands": sum(map(len, names.values())), "category_count": len(names),
            "categories": [{"name": c, "count": len(rows), "commands": rows} for c, rows in names.items()],
            "host": s.only.label, "project_id": s.project.id, "registration": r,
            "policy": "Only served routes can run. Other names in this limited catalog are for state queries only."}

