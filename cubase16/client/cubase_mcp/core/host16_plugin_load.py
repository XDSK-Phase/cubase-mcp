"""plugin_load / plugin_remove on Cubase 16, as on 15: silently through the slot itself (SetFx), or, with
suppress_editor_window=False, through Cubase's plug-in selection service.

Off until the bridge declares it (read_chain.plugin_lifecycle.load / .clear); until then the callers keep their refusal.
Each call reads the slot first, sends at most one changing request, and accepts success only from an exact reply. An
unconfirmed result stays open in the bridge until it is acknowledged. A read shows what the slot holds and releases
nothing; the change is never sent again."""
from __future__ import annotations

import re

from .mailbox import BridgeError
from . import host16_contract as C, host16_outcomes as O

INSPECT = "inspect_plugin_selection_service"
CLEAR = "clear_scoped_plugin_slot"
ACKNOWLEDGE = "acknowledge_unverified_plugin_slot_change"
_RELEASE = re.compile(ACKNOWLEDGE + r" ([1-9][0-9]*\.[1-9][0-9]*\.[0-9a-f]{1,16}) ([1-9][0-9]{0,19})")
LOAD = {"effect": "insert_plugin", "instrument": "load_instrument", "modulator": "insert_plugin"}
SILENT = {k: v + "_suppress_editor_window" for k, v in LOAD.items()}
_POWER_OFF = "plugin_loaded_but_slot_power_stayed_off"
_EDITOR_OPEN = "verified_closed_plugin_editor_required_for_background_clear"
_CID = re.compile(r"[0-9A-F]{32}")
_TOKEN = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_PLUGIN_ID = re.compile(r"(?P<channel>.+)\.(?P<section>insert|instrument|modulator)\.(?P<slot>\d+)\.(?P<node>[0-9a-f]+)\.(?P<controller>[0-9a-f]+)")
_UNDO = "Check Cubase's MixConsole history before you undo."


def _removals():
    from .. import facade as F
    return F._REMOVAL_UNDO_TOP   # 15's own record: project -> (undo top at the removal, what was removed); its resets clear it


def _undo_top(session, project):
    from . import host16_project as P
    return P.history(session, project)["undo_entry"]


def available(only, name, args, kwargs):
    if name == "undo_edit":        # only after a removal in this client session, to refuse as 15 does
        return bool(_removals()) and (args[0] if args else kwargs.get("scope")) == "project_undo"
    if name == "cubase_command":   # this family's receipt, the receipt list, and Edit|Undo after a removal
        category, command = kwargs.get("category"), kwargs.get("command")
        if category == "Edit" and command == "Undo":
            return bool(_removals()) and (args[0] if args else kwargs.get("action")) == "run"
        listing = (args[0] if args else kwargs.get("action")) == "list" and command is None
        if not (category == "MCP Receipt" and (listing or isinstance(command, str)
                                               and command.startswith(ACKNOWLEDGE + " "))):
            return False
    report = ((getattr(only, "status", None) or {}).get("read_chain") or {}).get("plugin_lifecycle")
    return (isinstance(report, dict) and report.get("report_only") is True
            and report.get("selection_service_observation_v1") is True
            and report.get("clear" if name == "plugin_remove" else "load") is True)


def _report(only):
    return ((getattr(only, "status", None) or {}).get("read_chain") or {}).get("plugin_lifecycle") or {}


def _not_sent(why, reply=None):
    error = BridgeError(why, outcome="not_submitted", request_id=(reply or {}).get("id"))
    error.no_rerun = True
    return error


def _token(value):
    return isinstance(value, str) and _TOKEN.fullmatch(value) is not None


def _slot(value):
    """A slot member of a bridge reply, or None when it does not prove what the slot holds."""
    if not isinstance(value, dict) or not _token(value.get("slot_identity_token")):
        return None
    if value.get("empty") is True:
        return value if (value.get("class_id") is None and value.get("node_identity_token") is None
                         and value.get("controller_identity_token") is None) else None
    cid = value.get("class_id")
    good = (value.get("empty") is False and isinstance(cid, str) and _CID.fullmatch(cid) and cid != "0" * 32
            and _token(value.get("node_identity_token")) and _token(value.get("controller_identity_token")))
    return value if good else None


class Target:
    """One slot of one channel in the bound project."""

    def __init__(self, s, channel_id, native, kind, index):
        self.s, self.p, self.id, self.native, self.kind, self.index = s, s.project, channel_id, native, kind, index
        self.section = {"instrument": "Synth", "modulator": "Modulators"}.get(kind, "Inserts")

    @property
    def wire(self):
        place = "section=Instrument" if self.kind == "instrument" else f"section={self.section}:slot={self.index}"
        return f"expected_pid={self.p.pid}:expected_root={self.p.root}:track_id={self.native}:{place}"

    def same(self, r, op):
        return (isinstance(r, dict) and r.get("operation") == op and r.get("active_root") == self.p.root
                and r.get("track_id") == self.native and r.get("section") == self.section
                and r.get("slot_index") == self.index and type(r.get("slot_index")) is type(self.index)
                and r.get("pid", self.p.pid) == self.p.pid and r.get("thread", self.p.thread) == self.p.thread)

    @property
    def ticket(self):
        """The bridge's own ticket when it admitted the route in this process instead of in its build."""
        value = _report(self.s.only).get("observation_ticket")
        return f":observation={value}" if isinstance(value, str) and re.fullmatch(r"[0-9a-f]{16}", value) else ""

    @property
    def listed_by(self):
        return "mixer_read(fields=['modulators'])" if self.kind == "modulator" else "plugins_read_slots"

    def plugin_id(self, slot):
        kind = "instrument.0" if self.kind == "instrument" else f"{'modulator' if self.kind == 'modulator' else 'insert'}.{self.index}"
        return f"{self.id}.{kind}.{slot['node_identity_token']}.{slot['controller_identity_token']}"

    def read(self):
        r = self.s.native(f"{INSPECT}:{self.wire}")
        if not self.same(r, INSPECT) or r.get("submitted") is not False or r.get("host_calls_this_request") != 0:
            raise _not_sent(f"The slot could not be read ({(r or {}).get('error') or 'reply does not match the request'}). "
                            "Nothing was written.", r if isinstance(r, dict) else None)
        slot = _slot(r.get("slot"))
        if r.get("ok") is not True or slot is None:
            raise _not_sent(f"The slot could not be verified ({r.get('why') or 'its contents are not identified'}). "
                            "Nothing was written.", r)
        return r, slot


def _receipt(project_id, rid, reply):
    rid = str(rid)
    data = {"operation": reply.get("operation"), "project_id": project_id, "native_reply": reply}
    if re.fullmatch(r"[1-9][0-9]{0,19}", rid) and int(rid) < 2 ** 64:
        data["mutation_request_id"] = rid
        data["release_if_acknowledged"] = {"tool": "cubase_command", "action": "run", "category": "MCP Receipt",
                                           "command": f"{ACKNOWLEDGE} {project_id} {rid}"}
    return data


def open_receipt(s):
    """The unconfirmed plug-in change of this project, or None. Reads memory only and releases nothing."""
    p = s.project
    r = s.native(f"{INSPECT}:{p.wire}:receipt=1")
    if not (isinstance(r, dict) and r.get("ok") is True and r.get("operation") == INSPECT and r.get("receipt_only") is True
            and r.get("active_root") == p.root and r.get("pid", p.pid) == p.pid and r.get("host_calls_this_request") == 0
            and "pending" in r):
        raise _not_sent(f"The open plug-in result could not be read ({(r or {}).get('error') or 'unexpected reply'}). "
                        "Nothing was written.", r if isinstance(r, dict) else None)
    other, root = r["pending"], r.get("pending_root")
    if other is None:
        return None
    if not isinstance(other, dict) or not _token(root):
        raise _not_sent("The open plug-in result is not identified. Nothing was written.", r)
    owner = f"{p.id.rsplit('.', 1)[0]}.{root}"
    here, seen, can = root == p.root, r.get("pending_reads_as"), r.get("acknowledge_available") is True
    what = {"applied": "that slot now holds what was asked for", "not_applied": "that slot is as it was before",
            "other_plugin_present": "that slot now holds another plug-in", "slot_empty": "that slot is empty",
            "slot_replaced": "that slot was replaced"}.get(
        seen, "that slot could not be read" if here else "its project is open but not active")
    note = f"An earlier plug-in change was sent but never confirmed; {what}. "
    note += ("Release it with release_if_acknowledged. That changes nothing in Cubase and does not repeat the change."
             if can else "It cannot be released in this state. Remove the plug-in by hand, or undo by hand, until the slot "
                         "is empty; or close the project.")
    row = _receipt(owner, other.get("mutation_request_id"), r)
    if not can:
        row.pop("release_if_acknowledged", None)
    return {**row, "earlier_edit": True, "action": other.get("action"), "channel_id": f"{owner}.{other.get('track_id')}",
            "section": other.get("section"), "slot_index": None if other.get("section") == "Synth" else other.get("slot_index"),
            "class_id": other.get("class_id"), "slot_reads_as": seen, "acknowledge_available": can, "note": note}


def _open(s, target):
    """Read the slot. An earlier change whose result is still open stops this call before anything is sent."""
    r, slot = target.read()
    if isinstance(r.get("pending"), dict):
        s.turn.pending_receipt = open_receipt(s) or _receipt(s.project.id, r["pending"].get("mutation_request_id"), r)
        raise _not_sent("An earlier plug-in change is still unconfirmed. Nothing was written.", r)
    return r, slot


def _finish(target, op, reply, before, out):
    """True: proven. Otherwise `out` says what is known, and an open result is held for the rest of the call."""
    r = reply if isinstance(reply, dict) else {}
    out["request_id"] = str(r["id"]) if r.get("id") is not None else None
    for check_name in ("registry_check", "strip_menu_check"):
        if isinstance(r.get(check_name), str):
            out[check_name] = r[check_name]
    after = _slot(r.get("after"))
    exact = (target.same(r, op) and after is not None and _slot(r.get("before")) is not None
             and r["before"]["slot_identity_token"] == after["slot_identity_token"] == before["slot_identity_token"]
             and all(r["before"].get(k) == before.get(k) for k in
                     ("empty", "node_identity_token", "controller_identity_token", "class_id"))
             and not O.uncertain(r))
    off = r.get("ok") is False and r.get("error") == _POWER_OFF   # loaded and verified, but the slot reads "off"
    if (exact and (r.get("ok") is True or off) and r.get("effect_verified") is True and r.get("changed") is True
            and r.get("result_unknown") is False and r.get("submitted") is True and r.get("journal_complete") is True
            and r.get("pending") is None):
        out.update(after=after, submitted=True, effect_verified=True, result_unknown=False,
                   undo_kind=r.get("undo_kind"), undo_note=r.get("undo_note") or _UNDO)
        return True
    not_sent = (r.get("ok") is False and r.get("submitted", r.get("mutation_submitted")) is False
                and r.get("mutation_submitted") is False and not O.uncertain(r) and not C.executed(r))
    declined = (exact and r.get("ok") is False and r.get("changed") is False and r.get("result_unknown") is False
                and r.get("effect_verified") is False and r.get("pending") is None)
    # 15 p0_background_plugin_load_native.inc:738, 755-756: a slot that Cubase left empty settles the request. The old plug-in is gone.
    emptied = (exact and not off and r.get("ok") is False and r.get("submitted") is True and r.get("changed") is True
               and r.get("result_unknown") is False and r.get("effect_verified") is False and r.get("pending") is None
               and before["empty"] is False and after["empty"] is True)
    error = r.get("error") or "the reply does not match the request"
    out.update(effect_verified=False, submitted=False if not_sent else True if declined or emptied else None)
    if not_sent:
        out.update(outcome="not_submitted", result_unknown=False, error=f"Nothing was written: {error}.")
    elif declined:
        out.update(outcome="not_applied", result_unknown=False, after=after,
                   error=f"Cubase did not make the change ({error}). The slot is as it was.")
        if error == "same_plugin_already_loaded_instance_kept":
            out["error"] = "The slot already held this plug-in, and Cubase kept that instance with its settings."
    elif emptied:
        out.update(result_unknown=False, after=after)
        if op == CLEAR:   # 15 plugin_ops.py clear_scoped_plugin_slot: the bridge's own error, status incomplete, no outcome word
            out["error"] = error
        else:   # 15 core/instruments.py:257
            out.update(outcome="not_loaded", error=f"Cubase removed the old plug-in but did not load the new one ({error}). "
                                                   "The slot is empty now. The bridge offers no undo for this.")
    else:
        out.update(outcome="unknown", result_unknown=True, do_not_replay=True,
                   error=f"Cubase was asked, but the result is not confirmed ({error}). Read {target.listed_by}; do not repeat the call.")
        if (target.same(r, op) and r.get("submitted") is True and r.get("result_unknown") is True and r.get("latched") is not True
                and r.get("mutation_request_id") is not None and isinstance(r.get("pending"), dict)
                and str(r["mutation_request_id"]) == str(r["pending"].get("mutation_request_id"))):
            target.s.turn.pending_receipt = _receipt(target.s.project.id, r["mutation_request_id"], r)
        target.s.turn.hold(op, {**r, "ok": False, "result_unknown": True})
    return False


def _send(s, op, wire, checkpoint, out=None):
    """Only 16 reports this pre-SetFx refusal. Repeat a frozen wire only when no operation started."""
    MOVED_BEFORE_SUBMIT = "SetFx_slot_transport_or_foreground_changed_before_submit"
    reply = _send_once(s, op, wire, checkpoint)
    if (out is None or not isinstance(reply, dict) or reply.get("ok") is not False or reply.get("error") != MOVED_BEFORE_SUBMIT
            or reply.get("submitted") is not False or reply.get("mutation_submitted") is not False
            or reply.get("session_changed") is True or reply.get("latched") or C.replay_forbidden(reply)
            or reply.get("automatic_retry") is False or reply.get("project_touched") or reply.get("writes_performed")
            or O.uncertain(reply) or C.executed(reply)):
        return reply
    out["retried_after"] = {"refusal": MOVED_BEFORE_SUBMIT, "request_id": str(reply.get("id")), "written": False}
    return _send_once(s, op, wire, checkpoint)


def _send_once(s, op, wire, checkpoint):
    from .prewrite_refusals import PreWriteRefusal
    try:
        reply = s.native(wire, writes=True, checkpoint=checkpoint)
    except PreWriteRefusal as exc:
        reply = dict(exc.reply, id=exc.request_id) if isinstance(exc.reply, dict) else {}
    except BridgeError as exc:
        if _EDITOR_OPEN not in str(exc):
            raise
        reply = {"error": _EDITOR_OPEN, "id": exc.request_id}
    if isinstance(reply, dict) and reply.get("error") == _EDITOR_OPEN:   # 15 facade.py _CLEAR_REFUSAL_HINTS
        raise _not_sent("Nothing was written: the plug-in's editor window is open in Cubase; close it, then retry.", reply)
    return reply


def _track(s, mixer, ch):
    """(track ref, name) of an instrument channel, or None. Only for keeping the user's track name; never blocks a load."""
    from . import host16_reads as R
    try:
        ref = mixer.track_ref(ch)
        if ref is None:
            return None
        owners = getattr(mixer, "_owners", None)
        if isinstance(owners,dict) and ref in owners:
            return ref, owners[ref].get("name")
        return ref, R._name(R._tracks(s.tree())[ref])
    except (BridgeError, KeyError):
        return None


def _processor(after):
    # Only a direct processor observation on the verified load's own slot qualifies.
    # The current 16 profile emits the power switch alone. Do not infer DSP from a
    # switch, a visible editor, controller values, a successful load or a meter.
    active = after.get("processor_active")
    if type(active) is not bool:
        return {"processor_active": None, "processing_active": None, "activation_verified": False,
                "processor_state_observed": False, "processor_active_why": "processor_state_not_observed"}
    status = {"processor_active": active, "processor_state_observed": True,
              "processing_active": active, "activation_verified": active}
    if isinstance(after.get("activation"), dict):
        status["activation"] = after["activation"]
    return status


def _load_times(out, target, op, reply, timing):
    """Observations only. The SetFx call includes Cubase and the plug-in; it is not an audio or UI measurement."""
    if (timing is None or not isinstance(reply, dict) or reply.get("load_route") != "SetFx"
            or reply.get("submitted") is not True or not target.same(reply, op)):
        return
    def us(n):
        return type(n) is int and 0 <= n < 1 << 63
    def fields(source, keys):
        return {k: source[k] for k in keys if isinstance(source, dict) and us(source.get(k))}
    out["load_route"] = "SetFx"
    if us(reply.get("setfx_call_us")):
        out["setfx_call_us"] = reply["setfx_call_us"]
    stages = fields(reply.get("slot_timing_us"), ("first", "prepare", "readback", "power", "settle"))
    if stages:
        out["slot_timing_us"] = stages
    # These are overlapping details of the above stages. Do not add them to total time.
    prepare = fields(reply.get("slot_prepare_us"), ("until_journal", "confirmed", "after_journal_and_final"))
    if prepare:
        out["slot_prepare_us"] = prepare
    registry = reply.get("slot_registry_us")
    if us(registry) and registry <= stages.get("first", -1):
        out["slot_registry_us"] = registry
    # A ladder transition may have exchanged other messages. Only report an unambiguous
    # write from this dispatch, never estimate from the slowest member of the enclosing batch.
    if timing.exchanges == len(timing.slowest):
        matches = [ms for ms, name in timing.slowest if name == op]
        if len(matches) == 1 and 0 <= matches[0] < (1 << 63)/1000:
            out["slot_published_to_observed_us"] = round(matches[0] * 1000)


def load(s, kind, channel, class_id, slot_index, checkpoint=None, silent=True, *, with_parameters=None, synth_guard=None):
    from . import plugin_load_readback
    page = plugin_load_readback.page_size(with_parameters)
    from .host16_mixer import Mixer, read_slots
    mixer = Mixer(s)
    ch = mixer.resolve(channel)
    native = mixer.native(ch)
    choose_empty = kind == "effect" and slot_index is None
    if choose_empty:
        from . import host16_insert_move as moves
        from ..adapters.plugin_ops import _checked_frame
        # Read one validated 16-slot order. This is a memory read, independent
        # of the move setter. Do not page every existing effect's parameters.
        order = (moves.order(s, native, for_load=True)
                 if moves.FRAME in (getattr(s.only, "enabled", ()) or ()) else None)
        if order is not None:
            frame = _checked_frame(order)
            slot_index = next((i for i, token in enumerate(frame) if token == "0"), None)
        else:
            rows = read_slots(s, ch, mixer=mixer)["channels"][0]["slots"]
            slot_index = next((r["slot_index"] for r in rows if r["state"] == "empty"), None)
        if slot_index is None:
            raise _not_sent("No empty insert slot is available on this channel.")
    auto_mod = kind == "modulator" and slot_index is None
    if auto_mod:
        slot_index = next((r["slot"] for r in _modulator_slots(s, native) if r.get("occupied") is False), None)
        if slot_index is None:
            raise _not_sent("No empty modulator slot was found on this channel.")
    target = Target(s, ch, native, kind, None if kind == "instrument" else slot_index)
    _, before = _open(s, target)
    # A slot offered as empty may have filled since the inventory read. A later change is
    # caught in Cubase by section=Modulators without replace=1. Only effects use require_empty.
    if auto_mod and before["empty"] is not True:
        return dict(channel_id=ch, section=target.section, slot_index=slot_index, class_id=class_id,
                    status="incomplete", outcome="not_submitted", submitted=False, result_unknown=False,
                    effect_verified=False, reason="modulator_slot_filled_before_load", existing_plugin_kept=True,
                    existing_plugin_id=target.plugin_id(before),
                    error="The chosen modulator slot filled before the load. Nothing was written. Use plugin_load again to choose a new empty slot or specify slot_index for an intentional replacement.")
    if choose_empty and before["empty"] is not True:
        return dict(channel_id=ch, section=target.section, slot_index=slot_index, class_id=class_id,
                    status="incomplete", outcome="not_submitted", submitted=False, result_unknown=False,
                    effect_verified=False, reason="SetFx_empty_insert_required", existing_insert_kept=True,
                    existing_plugin_id=target.plugin_id(before),
                    error="The chosen insert was filled before the load. Nothing was written.")
    if kind == "instrument":
        from . import sound_outcome
        sound_outcome.check_before_replace(channel, class_id, target, before)
    replacing = before["empty"] is not True   # as on 15: an occupied slot is replaced in place, by one change
    _, back = _connections_of(s, native, slot_index, ch) if kind == "modulator" and replacing else (None, None)
    track = _track(s, mixer, ch) if kind == "instrument" else None
    if synth_guard is not None:
        synth_guard.before16(target, before, track, checkpoint)
    op = (SILENT if silent else LOAD)[kind]
    out = {"channel_id": ch, "section": target.section, "slot_index": target.index, "class_id": class_id,
           "status": "incomplete"}
    if (replacing and silent and kind == "effect"
            and _report(s.only).get("setfx_occupied_insert_v1") is False):
        # Keep the caller's UI policy. The native report distinguishes the selection
        # service from SetFx. No second dispatch and no clear/load substitution.
        report = _report(s.only)
        direct = (report.get("selection_service_observation_v1") is True
                  and report.get("selection_service_used") is True)
        hint = ("For an explicit replacement that may open the editor, use plugin_load with "
                "suppress_editor_window=False and the same slot_index. " if direct else "")
        return {**out, "outcome": "not_submitted", "submitted": False, "effect_verified": False,
                "result_unknown": False, "existing_insert_kept": True, "existing_plugin_id": target.plugin_id(before),
                "reason": "SetFx_occupied_insert_replace_not_observed_on_16",
                "error": "This bridge cannot replace an occupied insert in the background. Nothing was sent. "
                         + hint + "To add an effect separately, use an empty slot or omit slot_index."}
    named = f":node={before['node_identity_token']}:controller={before['controller_identity_token']}" if replacing else ""
    if choose_empty and silent and type(_report(s.only).get("setfx_occupied_insert_v1")) is bool:
        # The new 16 bridge accepts 15's existing require_empty wire. The
        # explicit empty constraint also stops retries after a changed slot.
        wire = (f"{op}:{s.project.wire}:track_id={native}:slot={slot_index}:cid={class_id}:"
                "suppress_editor_window=1:require_empty=1")
    else:
        # 16's legacy section= form requires an empty slot unless replace=1
        # is explicit. Never send that word for an automatically chosen slot.
        wire = (f"{op}:{target.wire}{named}:cid={class_id}{':replace=1' if replacing else ''}"
                f"{':suppress_editor_window=1' if silent else ''}{target.ticket}")
    if kind == "modulator":
        s.turn.links_before = back
    # A silent, automatic modulator load always has a pinned project/channel/slot
    # and no replace=1. It is safe to repeat the SAME empty-only wire once on
    # the one explicit pre-submit refusal. Never look for another slot here.
    frozen_empty_mod = auto_mod and ":section=Modulators:slot=" in wire and ":replace=" not in wire
    from . import batch_scope
    with batch_scope.timing_capture(enabled=silent and kind in ("effect", "instrument")) as timing:
        reply = _send(s, op, wire, checkpoint, out if silent and (not auto_mod or frozen_empty_mod) else None)
    _load_times(out, target, op, reply, timing)
    if not _finish(target, op, reply, before, out):
        if (auto_mod and out.get("outcome") == "not_submitted" and isinstance(reply, dict)
                and reply.get("error") in ("require_empty_insert_slot", "SetFx_empty_insert_required")
                and reply.get("latched") is not True and not C.replay_forbidden(reply)):
            out.update(existing_plugin_kept=True,
                       hint="The slot filled before the load. Use plugin_load again to choose a new empty slot or specify slot_index for an intentional replacement.")
        return _keep_way_back(out, back)
    after = out["after"]
    if after["empty"] is not False or after["class_id"] != class_id or reply.get("requested_cid") != class_id:
        out.update(effect_verified=False, outcome="unknown", result_unknown=True, do_not_replay=True,
                   error=f"The slot does not hold the requested plug-in. Read {target.listed_by}.")
        s.turn.hold(op, {**reply, "ok": False, "result_unknown": True})
        return _keep_way_back(out, back)
    power = after.get("slot_power_on")
    out.update(status="applied", outcome="applied", plugin_id=target.plugin_id(after), slot_power_on=power,
               **_processor(after),
               editor_open=after.get("editor_switch_on"), editor_window_suppressed=(
                   reply.get("host_auto_open_suppressed") if silent else False))
    out["parameter_read"] = {"tool": "plugin_parameters_read", "plugin_id": out["plugin_id"]}
    if kind == "modulator":
        from .host16_plugin_lane import features as lane
        if not any(lane(s.only).get(k) is True for k in ("modulator_parameters_v1", "modulator_parameters_read_v1")):
            out.pop("parameter_read", None)
            if page is not None:
                out["parameter_readback"] = {"status": "unavailable", "error": "This bridge does not serve modulator parameters yet.",
                                              "note": "Do not repeat the load to obtain a page."}
                page = None
        if not replacing:
            out["undo"] = {"tool": "plugin_remove", "kind": "modulator", "channel": ch, "slot_index": slot_index, "expected_plugin_id": out["plugin_id"]}
        out["connect_with"] = f"mixer_edit(edits=[{{'channel': {ch!r}, 'modulation': {{'slot': {slot_index}, 'op': 'add', ...}}}}])"
    if kind == "instrument":
        features = (((getattr(s.only, "status", None) or {}).get("read_chain") or {}).get("plugin_features") or {})
        from .host16_instrument_values import tables, hint
        if tables(s.only):
            hint(s.only, out)
        elif features.get("instrument") is False:
            from .host16_instrument_values import enabled
            explicit = enabled(s.only)
            why = ("Only exact instrument parameter IDs are readable. Use plugin_parameters_read(query='id:...')."
                   if explicit else "The slot is identified, but this bridge cannot read instrument parameters.")
            out.update(parameter_scope="exact_id_read_only" if explicit else "slot_only", parameter_read_hint=why)
            if not explicit:
                out.pop("parameter_read", None)
            if page is not None:
                out["parameter_readback"] = {"status": "unavailable", "error": "instrument page unavailable. " + why,
                                              "note": "Do not repeat the load to obtain a page."}
                page = None
    if reply.get("undo_kind") == "tool_compensating_clear":   # the bridge's way back is the clear that plugin_remove sends
        out["undo_note"] = ("To take this load back, call "
                            "plugin_remove with this plugin_id as expected_plugin_id."
                            " Whether Cubase's own undo has a step for it is not confirmed.")
    if power is False:   # 15 adapters/plugin_ops.py _scoped_load
        out.update(status="incomplete", error="The plug-in loaded but its slot is still switched off, so it will not "
                                              + ("sound." if kind == "instrument" else "process audio."))
    elif power is None:
        out["slot_power_why"] = reply.get("slot_power_why")
    if replacing:
        out.update(replaced=reply.get("replaced"), replace_undo=reply.get("replace_undo") or "unknown", replace_undo_verified=False,
                   replaced_plugin_id=target.plugin_id(before))
        if back is not None:
            out["reconnect"] = back
            out["note"] = ("The connections of the modulator that was here went with it. To connect the new one the same way, send reconnect.edits to mixer_edit."
                           if back["edits"] else "The connections of the modulator that was here could not be kept as edits: see reconnect.not_covered.")
    from ..adapters import load_progress
    if load_progress.check_plugin_window(s, s.project, out, checkpoint):   # 15's wait while Cubase shows its loading window
        return out
    if page is not None and s.turn.pending_receipt is None and s.turn.uncertain_write is None:
        plugin_load_readback.attach(out, page, session16=s)
    if track is not None:
        from . import host16_reads as R
        ref, name_before = track
        try:
            if isinstance(getattr(mixer, "_owners",None),dict):
                owners = R._join_map(s.real, s.project, s.only)
                name_after = (owners[ref].get("name") if owners and R._mapped_ref(owners,native)==ref else None)
            else:
                name_after = R._name(R._tracks(s.tree()).get(ref, {}))
        except BridgeError as exc:
            name_after = None
            out["track_name_read_error"] = str(exc)
        changed = bool(name_before and name_after and name_before != name_after)
        transition = reply.get("instrument_name_transition")
        own = (changed and isinstance(transition, dict) and transition.get("scope")=="same_slot_load"
               and transition.get("conditional_rename") is True and transition.get("before")==name_before
               and transition.get("after")==name_after)
        item = out["track"] = {"track_id": f"{s.project.id}.{ref}", "name_before_load": name_before,
                               "name_after_load": name_after, "renamed_by_cubase": own if not changed or own else None}
        if own:
            item["name_change_basis"]="same_slot_load"
        elif changed:
            # A later user edit or an older bridge with only two distant observations.
            # Never let an automatic rename erase the temporary-track safety check.
            item.update(name_change_basis="outside_load_or_unconfirmed", name_restored=False,
                        note="The name changed. No automatic rename was requested.")
    return out


def remove(s, channel, slot_index, kind, allow_foreground_ui, expected_plugin_id, checkpoint=None):
    from .host16_mixer import Mixer
    if kind != "instrument" and slot_index is None:
        raise ValueError(f"kind='{kind}' requires slot_index (0..15).")
    mixer = Mixer(s)
    ch = mixer.resolve(channel)
    target = Target(s, ch, mixer.native(ch), kind, None if kind == "instrument" else slot_index)
    if expected_plugin_id is not None:
        match = _PLUGIN_ID.fullmatch(expected_plugin_id) if isinstance(expected_plugin_id, str) else None
        place = ("instrument", 0) if kind == "instrument" else ("modulator" if kind == "modulator" else "insert", slot_index)
        if match is None or match["channel"] != ch or (match["section"], int(match["slot"])) != place:
            raise ValueError("The expected_plugin_id does not name this channel and slot. Nothing was removed.")
    _, before = _open(s, target)
    out = {"channel_id": ch, "section": target.section, "slot_index": target.index}
    if before["empty"] is True:
        return {**out, "status": "already_empty"}
    held = target.plugin_id(before)
    if expected_plugin_id is not None and held != expected_plugin_id:
        raise _not_sent("The expected plugin instance no longer occupies this slot. Nothing was removed. "
                        f"Read {target.listed_by} for the current selection.")
    out.update(status="incomplete", removed_plugin_id=held, removed_class_id=before["class_id"])
    links, back = _connections_of(s, target.native, slot_index, ch) if kind == "modulator" else (None, None)
    what = f"{'the instrument' if kind == 'instrument' else 'modulator' if kind == 'modulator' else 'insert'} {before['class_id']}" + (
        "" if kind == "instrument" else f" from slot {slot_index}")
    if kind == "modulator":
        s.turn.links_before = back
    reply = _send(s, CLEAR, f"{CLEAR}:{target.wire}:node={before['node_identity_token']}:controller="
                            f"{before['controller_identity_token']}:cid={before['class_id']}:discard_state=1"
                            f"{target.ticket}", checkpoint)
    if not _finish(target, CLEAR, reply, before, out):
        if reply.get("error") == "slot_does_not_hold_the_expected_plugin_class":   # 15 facade.py _CLEAR_REFUSAL_HINTS
            out["error"] = f"Nothing was written: the slot changed since it was read; read {target.listed_by} and retry."
        return _keep_way_back(out, back)
    if out["after"]["empty"] is not True:
        out.update(effect_verified=False, outcome="unknown", result_unknown=True, do_not_replay=True,
                   error=f"The slot is not empty after the removal. Read {target.listed_by}.")
        s.turn.hold(CLEAR, {**reply, "ok": False, "result_unknown": True})
        return _keep_way_back(out, back)
    try:   # 15 facade.py _note_removal
        top = _undo_top(s, s.project)
    except BridgeError:
        top = None
    _removals()[s.project.id] = (top, what, kind)
    out.update(status="cleared", outcome="applied", settings_kept=False, undo_restores_plugin=False,
               note="Removed. Its settings are not kept, and this is not a Cubase undo step: project_undo right after it would "
                    "revert the step before it, so that undo is refused. To bring the plug-in back, plugin_load it again.")
    if kind == "modulator":
        out.update(connections_removed=links, undo_restores_plugin=None,
                   note="Removed. Its settings are not kept. Whether Cubase lists this removal as a MixConsole step is not known, so do not count on an undo. "
                        "To bring the modulator back, plugin_load it again" + (" and send reconnect.edits to mixer_edit." if back and back["edits"] else "."))
        if back is not None:
            out["reconnect"] = back
    return out


def _keep_way_back(out, back):
    """Cubase was asked and the end is not confirmed: the connections read before are handed over all the same, nobody can read them later."""
    if back is not None and out.get("submitted") is not False and out.get("outcome") != "not_applied":
        out["reconnect"] = {**back, "note": "Only if the modulator that was here is gone: load one into this slot, then send these edits to mixer_edit."}
    return out


def _unanswered(out, turns):
    """No reply at all: `out` was built from the lost request alone and knows nothing of the connections."""
    back = getattr(turns[0], "links_before", None) if turns else None
    return _keep_way_back(out, back) if out.get("uncertain_operation") and "reconnect" not in out else out


def _connections_of(s, native, slot_index, ch):
    """(number of connections, the same as ready edits) of the modulator in this slot."""
    links = next((r.get("routings_out") for r in _modulator_slots(s, native) if r.get("slot") == slot_index), None)
    if links is None:
        return None, {"edits": [], "not_covered": ["its connections could not be read"]}
    if not links:
        return links, None
    from .host16_modulation import removed_with
    return links, removed_with(s, native, slot_index, ch)


def _check_modulator_source(s, row):
    from .host16_context import _same_source
    if isinstance(row, dict) and (not _same_source(s.project, row) or row.get("session_changed") is True
            or row.get("active_project_changed") is True
            or ("project_id" in row and row["project_id"] != s.project.id)):
        raise _not_sent("The project or bridge changed while reading modulator slots or connections. "
                        "No slot was changed. Read the current project again.", row)


def _modulator_slots(s, native):
    r = s.native(f"inspect_track_modulators:serial={native.rpartition('-')[2]}")
    _check_modulator_source(s, r)
    rows = [c for c in (r or {}).get("channels") or () if c.get("track_id") == native] if isinstance(r, dict) and r.get("ok") is True else []
    if len(rows) != 1:
        raise _not_sent(f"The modulator slots could not be read ({(r or {}).get('error') or 'channel not listed'}).", r if isinstance(r, dict) else None)
    return (rows[0].get("modulators") or {}).get("slots") or []


def _named(s, work):
    """Run `work` and name an open receipt in the answer, as facade16._run does for its tools."""
    from .host16_receipts import unsettled
    try:
        out = work(s)
    except BridgeError as exc:
        if s.turn.pending_receipt is None or s.turn.uncertain_write is not None:
            raise
        out = {"error": str(exc)}
    return out if s.turn.pending_receipt is None else unsettled(s.turn.pending_receipt, out)


def _validate_slot(kind, slot_index):
    if kind not in LOAD:
        raise ValueError("kind must be 'effect', 'instrument' or 'modulator'.")
    if kind == "modulator" and slot_index is not None and (type(slot_index) is not int or not 0 <= slot_index <= 15):
        raise ValueError("A modulator slot is 0..15, from mixer_read(fields=['modulators']). Nothing was sent.")
    if kind == "instrument" and slot_index is not None and (type(slot_index) is not int or slot_index != 0):
        raise ValueError("An instrument occupies slot_index=0. Omit the index or use 0. Nothing was sent.")


def _modulators_open(only, what="plugin_load"):
    from .host16_plugin_lane import features
    if features(only).get("modulator_slots_v1") is not True:
        from .host16_reads import modulator_by_hand
        raise _not_sent("Nothing was changed. " + modulator_by_hand(only, what))


# ── the facade's routes: called with the tool's own arguments when available() is true ──
def _plugin_load(studio, only, kind, channel, plugin, *, slot_index=None, suppress_editor_window=True,
                 with_parameters=None, checkpoint=None, keep_previous=False, synth_guard=None):
    from .. import facade as F, facade16 as F16
    from . import plugins, plugin_load_readback
    page = plugin_load_readback.page_size(with_parameters)
    _validate_slot(kind, slot_index)
    if keep_previous:
        if kind != "instrument" or not suppress_editor_window:
            raise ValueError("keep_previous is for background instrument replacement only.")
        from . import host16_swap
        return host16_swap.preserve(studio, only, channel, plugin, checkpoint, page)
    if kind == "effect" and isinstance(plugin, str) and plugin.strip().upper() in (
            plugins.STRIP_MODULE_CIDS | plugins._INSERT_REFUSED):
        raise ValueError(F._not_insert_message(plugin))
    from .host16_plugin_reports import resolve_for_load
    if kind == "modulator":
        _modulators_open(only)
        suppress_editor_window = True       # Cubase's own route for a modulator opens no window
        from .host16_modulation import class_of
        class_id, resolved_label = class_of(plugin)
    else:
        class_id, resolved_label = resolve_for_load(studio._resolve_plugin_class_id, plugin, kind)
    turns = []
    out = F16._with_session(studio, only, "plugin_load", lambda s: turns.append(s.turn) or _named(
        s, lambda x: load(x, kind, channel, class_id, slot_index, checkpoint, suppress_editor_window,
                          **({"synth_guard": synth_guard} if synth_guard is not None else {}),
                          **({"with_parameters": page} if page is not None else {}))))
    out = _unanswered(out, turns)
    if suppress_editor_window and "editor_window_suppressed" in out and out["editor_window_suppressed"] is not True:
        out["editor_window_suppressed_reason"] = (
            "The load asked for a closed plug-in window, but the window is open or could not be read. editor_open says which.")
    if out.get("channel_id") and (out.get("outcome") == "not_loaded" or out.get("result_unknown") is True):
        # A replacement may empty a slot, or lose its reply. Do not publish stale data for the former device.
        F._forget_slot_plugins(out["channel_id"], kind, 0 if kind == "instrument" else out["slot_index"])
    if out.get("effect_verified") is True and out.get("plugin_id"):
        F._forget_slot_plugins(out["channel_id"], kind, 0 if kind == "instrument" else out["slot_index"])
        F._remember_plugin(out["plugin_id"], class_id=class_id)
        if (isinstance(class_id, str) and isinstance(out.get("class_id"), str) and out["class_id"].upper() == class_id.upper()
                and isinstance(out.get("after"), dict) and out["after"].get("class_id") == out["class_id"]):
            if resolved_label and not str(out.get("plugin_name") or "").strip():
                out.update(plugin_name=resolved_label, plugin_name_source="cubase_load_catalog")
            else:
                from .host16_plugin_reports import fill_names
                fill_names((out,), kind, "plugin_name")
        track = out.get("track") or {}
        if track.get("renamed_by_cubase"):
            return _restore_scoped_name(studio, only, out, checkpoint)
    return _maybe_asking(out)


def _restore_scoped_name(studio, only, out, checkpoint):
    """Restore only a name changed by SetFx. Never resolve by a new name or retry a stale guard."""
    from .. import facade16 as F16
    from ..adapters.track_ops import rename_track_by_ref
    item=out["track"]
    project, _, ref=item["track_id"].rpartition(".")
    def apply(s):
        if project!=s.project.id:
            return {"status":"incomplete", "error":"Project changed after loading the plug-in."}
        return _named(s, lambda current: dict(rename_track_by_ref(
            current, current.project, ref, item["name_after_load"], item["name_before_load"], checkpoint,
            if_name_unchanged=True)))
    try:
        renamed=F16._with_session(studio, only, "track_rename", apply)
    except Exception as exc:   # The plug-in load itself already succeeded.
        renamed={"error":str(exc),"result_unknown":getattr(exc,"outcome",None)=="unknown"}
        if getattr(exc,"request_id",None) is not None:
            renamed["request_id"]=str(exc.request_id)
    item["name_restored"]=(renamed.get("status") in ("applied","no_change")
                           and renamed.get("after_name")==item["name_before_load"])
    if renamed.get("request_id"):
        item["rename_request_id"]=renamed["request_id"]
    if not item["name_restored"]:
        item.update(restore_error=renamed.get("error"),name_restore=renamed,
                    note="The plug-in load stands. No second rename was attempted.")
        if renamed.get("result_unknown") or renamed.get("receipt_pending"):
            out.update(do_not_replay=True,automatic_retry_allowed=False)
            if renamed.get("result_unknown"):
                out.update(result_unknown=True, status="incomplete", failed_stage="track_name_restore",
                           plugin_loaded=True, error="Plug-in loaded. Automatic track rename unconfirmed. Do not reload.")
    return out


def _maybe_asking(out):   # no answer from the bridge: 15's member name (facade.py _clear_insert_answering_discard)
    if out.get("uncertain_operation") in LOAD.values() and out.get("submitted") is None:
        out["waiting_for_cubase"] = ("Cubase may be asking whether to discard the changes of the plug-in in this slot. If so, answer "
                                     "it in Cubase, then plugins_read_slots shows what the slot holds.")
    return out


def _plugin_remove(studio, only, channel, slot_index=None, *, kind="effect", allow_foreground_ui=False,
                   expected_plugin_id=None, checkpoint=None):
    from .. import facade as F, facade16 as F16
    _validate_slot(kind, slot_index)
    if kind == "modulator":
        _modulators_open(only, "plugin_remove")
    turns = []
    out = _unanswered(F16._with_session(studio, only, "plugin_remove", lambda s: turns.append(s.turn) or _named(
        s, lambda x: remove(x, channel, slot_index, kind, allow_foreground_ui, expected_plugin_id, checkpoint))), turns)
    if out.get("channel_id") and (out.get("status") in ("cleared", "already_empty") or out.get("result_unknown") is True):
        F._forget_slot_plugins(out["channel_id"], kind, 0 if kind == "instrument" else slot_index)
    return _maybe_asking(out)


def release(s, project_id, rid, checkpoint=None):
    """Drop the record of an unconfirmed plug-in change. Nothing in Cubase changes and nothing is sent again."""
    p = s.project
    process, root = project_id.rsplit(".", 1)
    if p.id.rsplit(".", 1)[0] != process:
        raise _not_sent("The pending receipt belongs to a different Cubase process. Nothing was released.")
    # A project that is open but not active: the bridge checks that itself and drops the record without reading the slot (15).
    r = _send(s, ACKNOWLEDGE, f"{ACKNOWLEDGE}:expected_pid={p.pid}:expected_root={root}:mutation_request_id={rid}:acknowledge_unknown_effect=1", checkpoint)
    r = r if isinstance(r, dict) else {}
    done = (r.get("ok") is True and r.get("operation") == ACKNOWLEDGE and r.get("active_root") == root
            and r.get("pid", p.pid) == p.pid and r.get("thread", p.thread) == p.thread
            and str(r.get("mutation_request_id")) == rid
            and r.get("receipt_released") is True and r.get("unknown_effect_acknowledged") is True
            and r.get("host_calls_this_request") == 0
            and all(r.get(k) is False for k in ("submitted", "native_undo_called", "history_command_called",
                                                "project_content_changed", "project_touched")))
    return {"status": "receipt_released" if done else "incomplete", "receipt_release_confirmed": done,
            "operation": ACKNOWLEDGE, "project_id": project_id, "mutation_request_id": rid, "edit_outcome": "unknown",
            "slot_reads_as": r.get("slot_reads_as"), "result_unknown": True, "do_not_replay": True, "native_reply": r}


def _acknowledge(studio, only, action, *, category=None, command=None, allow_unverified=False, answer=None, window=None,
                 checkpoint=None):
    from .. import facade16 as F16
    if category == "Edit":
        return _undo_guard(studio, only, lambda: F16.cubase_command(
            studio, only, action, category=category, command=command, allow_unverified=allow_unverified, answer=answer,
            window=window, checkpoint=checkpoint))
    if action == "list":
        if allow_unverified is not False or answer is not None or window is not None:
            raise ValueError("Use cubase_command(action='list', category='MCP Receipt') without other arguments.")
        return F16._with_session(studio, only, "cubase_command(receipt)", _listing)
    m = _RELEASE.fullmatch(command)
    if action != "run" or m is None or int(m[2]) >= 2 ** 64 or allow_unverified is not False or answer is not None or window is not None:
        raise ValueError("Use the exact explicit acknowledgment returned in pending_receipt.release_if_acknowledged.")
    return F16._with_session(studio, only, "cubase_command(receipt)", lambda s: release(s, m[1], m[2], checkpoint))


def _listing(s):
    """The receipts of the other families as before; an open plug-in result comes first, because it blocks them too."""
    from .host16_audio_recovery import inspect
    def describe(res):
        checked = ["plugin_slot"]
        if res.get("status") and res.get("status") != "unavailable":
            checked.append("audio_event")
            if res.get("includes_wav_import") is True:
                checked.append("wav_import")
        return {"checked_scopes": checked,
                "handles_receipts": "Checked " + ", ".join(checked) + ". Other edits report status inline or via project_history(request_id=...)."}
    mine = open_receipt(s)
    if mine is None:
        res = inspect(s)
        if isinstance(res, dict):
            res = {**res, **describe(res)}
            if res.get("status") == "no_open_audio_receipt":
                res.update(scope="_and_".join(res["checked_scopes"]), scope_kind="checked_scopes",
                           note="No pending receipt in checked_scopes. No recovery action was executed.")
            elif res.get("pending_receipt"):
                res.update(scope="wav_import" if res.get("scope") == "wav_import" else "audio_event",
                           scope_kind="receipt_owner")
        return res
    try:
        others = inspect(s)
    except (BridgeError, ValueError) as exc:
        others = {"error": str(exc)}
    out = {"project_id": s.project.id, "read_only": True, "submitted": False, "scope": "plugin_slot",
           **describe(others), "scope_kind": "receipt_owner", "status": "receipt_open",
           "pending_receipt": mine, "do_not_replay": True}
    return out if others.get("status") == "no_open_audio_receipt" else {**out, "other_receipts": others}


def _undo_guard(studio, only, go):
    """15 facade.undo_edit: the one Edit|Undo right after a removal is refused; once a later step is on top, undo is normal."""
    from .host16_reads import observe_project
    with studio.mailbox.session() as session:
        project = observe_project(session, only)
        mark = _removals().get(project.id)
        try:
            top = None if mark is None else _undo_top(session, project)
        except BridgeError:
            top = mark[0]
    if mark is None or top != mark[0]:
        _removals().pop(project.id, None)
        return go()
    step = "whether that is a Cubase undo step is not known, and Edit|Undo may " if mark[2:] == ("modulator",) else "which is not a Cubase undo step, so Edit|Undo would "
    raise ValueError(
        f"Nothing was undone: the last change here removed {mark[1]}, {step}"
        "instead revert the change made before it. To bring the plug-in back, plugin_load it again (its previous settings were "
        "not kept). To undo an earlier edit of yours, pass its ID: undo_edit(scope='midi_batch', request_id=...). Or make any other edit first.")


def _undo_edit(studio, only, scope, *, request_id=None, checkpoint=None):
    from .. import facade16 as F16
    go = lambda: F16.undo_edit(studio, only, scope, request_id=request_id, checkpoint=checkpoint)
    return go() if request_id is not None else _undo_guard(studio, only, go)


def route(name, studio, only, args, kwargs):
    return {"plugin_load": _plugin_load, "plugin_remove": _plugin_remove, "undo_edit": _undo_edit,
            "cubase_command": _acknowledge}[name](studio, only, *args, **kwargs)
