"""plugin_slot_control move / move_to_empty / reorder on Cubase 16.

The decision, the wire, the steps and the answer are 15's own (adapters/plugin_ops.move_insert_slot). Only the 16-slot
frame comes from one native read here; 15 collects it slot by slot. The plugin_ids of moved effects are followed as on 15."""
from __future__ import annotations

from .mailbox import BridgeError

MOVES = ("move", "move_to_empty", "reorder", "restore_order")
FRAME = "inspect_insert_slot_order"


def available(only, name, args, kwargs):
    """A move of an insert effect on a bridge that serves it. Other sections go on to their existing answer."""
    if name != "plugin_slot_control" or (args[0] if args else kwargs.get("action")) not in MOVES:
        return False
    flags = ((getattr(only, "status", None) or {}).get("read_chain") or {}).get("plugin_features")
    if kwargs.get("section") == "Modulators":
        return isinstance(flags, dict) and flags.get("modulator_slot_move_v1") is True
    return (kwargs.get("section", "Inserts") == "Inserts" and isinstance(flags, dict)
            and flags.get("insert_slot_move_v1") is True)


def _observation310(s, command, writes, checkpoint):
    """Only the adapter's matching observation may cross an uncertain insert move."""
    from ..adapters import plugin_ops
    p, turn = s.project, s.turn
    op, _, rest = command.partition(":")
    scope, sep, digits = rest.rpartition(":receipt=")
    rid = int(digits) if digits.isascii() and digits.isdigit() and len(digits) <= 20 else 0
    if not (writes is True and checkpoint is None and turn.pending_receipt is None
            and p.supports(op) and turn.project_id == p.id and sep and 0 < rid < 2**64
            and str(rid) == digits and scope.startswith((p.wire + ":track_id=", "section=Modulators:" + p.wire + ":track_id="))
            and plugin_ops._PENDING_RACK.get(p.id) == command):
        raise BridgeError("No matching insert observation pending. No rack command was sent.", outcome="not_submitted")
    if turn.uncertain_write is not None:
        held, reply = turn.uncertain_write
        sent = getattr(turn, "rack_command310", "")
        # Retain has its own request ID, but still refers to the original edit.
        if held == "retain_insert_slot_move":
            matches = sent == f"{held}:{rest}"
        else:
            matches = (held in ("move_insert_slot_to_empty", "reorder_insert_slot")
                       and sent == f"{held}:{scope}" and type(reply.get("id")) is int and reply["id"] == rid)
        if (not matches or reply.get("active_project_changed") is True or reply.get("session_changed") is True
                or reply.get("receipt_released") is True or reply.get("operation", held) != held
                or reply.get("pid", p.pid) != p.pid or reply.get("thread", p.thread) != p.thread
                or any(k in reply and (type(reply[k]) is not int or reply[k] != rid)
                       for k in ("mutation_request_id", "receipt_id"))):
            # Do not carry a contradicted claim into the next call as a retry.
            if plugin_ops._PENDING_RACK.get(p.id) == command:
                plugin_ops._PENDING_RACK.pop(p.id, None)
            turn.check_write()
        turn.rack_command310 = ""  # at most one such observation in this held turn
    return rid, scope


def _verify_observation310(s, receipt, reply):
    """A reconciled order is evidence about the present, never proof of the earlier effect."""
    from ..adapters.plugin_ops import _checked_frame
    if reply.get("receipt_released") is not True and reply.get("ok") is not True:
        return
    rid, scope = receipt
    p = s.project
    if (reply.get("ok") is True and reply.get("receipt_released") is True
            and reply.get("operation") == "reconcile_insert_slot_move"
            and (reply.get("section") == "Modulators") == scope.startswith("section=Modulators:")
            and reply.get("disposition") == "current_rack_observed_move_unconfirmed"
            and type(reply.get("id")) is int and 0 < reply["id"] < 2**64 and reply["id"] != rid
            and type(reply.get("operation_request_id")) is int and reply["operation_request_id"] == reply["id"]
            and type(reply.get("receipt_id")) is int and reply["receipt_id"] == rid
            and type(reply.get("mutation_request_id")) is int and reply["mutation_request_id"] == rid
            and type(reply.get("from_slot")) is int and type(reply.get("to_slot")) is int
            and f":from_slot={reply['from_slot']}:to_slot={reply['to_slot']}:" in scope
            and reply.get("pid") == p.pid and reply.get("thread") == p.thread
            and reply.get("read_only") is True and reply.get("submitted") is False
            and reply.get("mutation_submitted") is False and reply.get("project_touched") is False
            and reply.get("effect_verified") is False and reply.get("result_unknown") is False
            and reply.get("session_changed") is not True and reply.get("active_project_changed") is not True
            and type(reply.get("host_calls_this_request")) is int and reply["host_calls_this_request"] == 0):
        _checked_frame(reply.get("after_instances"))
        return
    raise BridgeError("The rack observation did not confirm this receipt. Do not repeat the move.",
                      outcome="unknown", request_id=reply.get("id"))


class _Wire:
    """The session as 15's adapter uses it: every request of this family goes to the bridge as it is."""

    def __init__(self, s, *, width=16, modulators=False):
        self._s = s
        self.modulators = modulators
        self.slot_count = width

    def call(self, command, *, writes=False, checkpoint=None):
        reply = self._s.native(command, writes=writes, checkpoint=checkpoint)
        if self.modulators and reply.get("ok") is True:
            op = command.partition(":")[0]
            rid = int(command.rpartition(":receipt=")[2]) if ":receipt=" in command else reply.get("id")
            if (reply.get("section")!="Modulators" or reply.get("operation")!=op
                    or type(rid) is not int or reply.get("receipt_id")!=rid):
                raise BridgeError("Unconfirmed reply for this modulator rack. Do not repeat the move.",
                                  outcome="unknown", request_id=reply.get("id"))
        return reply


def order(s, native, *, for_load=False):
    reply = s.native(f"{FRAME}:{s.project.wire}:track_id={native}")
    if for_load:
        # A smaller rack or different folder layout may still be readable by
        # the older individual controls. Never downgrade a scope change.
        if (reply.get("ok") is False and reply.get("mutation_submitted") is False
                and reply.get("project_touched") is False and reply.get("result_unknown") is False
                and reply.get("error") in ("insert_folder_does_not_hold_16_slots",
                                            "insert_folder_message_handler_differs",
                                            "insert_move_slot_owner_or_ordinal_unverified",
                                            "missing_live_insert_slot")):
            return None
        if reply.get("ok") is True and (
                reply.get("operation") != FRAME or reply.get("read_only") is not True
                or reply.get("active_root") != s.project.root or reply.get("pid") != s.project.pid
                or reply.get("thread") != s.project.thread or reply.get("submitted") is not False
                or reply.get("project_touched") is not False or reply.get("host_calls_this_request") != 0):
            raise BridgeError("The slot order does not match the active host and project. Nothing was written.",
                              outcome="not_submitted", request_id=reply.get("id"))
    frame = reply.get("instances")
    if reply.get("ok") is not True or reply.get("track_id") != native or not isinstance(frame, list):
        error = BridgeError(f"The insert order could not be read: {reply.get('error') or 'reply does not match'}. "
                            "Nothing was written.", outcome="not_submitted", request_id=reply.get("id"))
        error.no_rerun = True
        raise error
    return frame


def run(s, action, channel, slot_index, target_slot_index, checkpoint=None, *,
        expected_instances=None, original_instances=None):
    from .. import facade as F
    from ..adapters.plugin_ops import move_insert_slot, _checked_frame
    from . import host16_mixer as M
    if target_slot_index is None:
        raise ValueError(f"action={action!r} requires target_slot_index (0..15).")
    mixer = M.Mixer(s)
    ch = mixer.resolve(channel)
    native = mixer.native(ch)
    # The caller owns the expected order. Never rebase an explicit or
    # reverse move onto whatever is currently at the old slot index.
    if action == "restore_order" and (expected_instances is None or original_instances is None):
        raise ValueError("Use both instance lists from the successful move's restore_order.")
    before = _checked_frame(order(s, native))
    if expected_instances is not None and _checked_frame(expected_instances) != before:
        return dict(status="not_submitted", outcome="not_submitted", submitted=False,
                    channel_id=ch, before_instances=before, automatic_retry_allowed=False,
                    reason="stale_expected_16_slot_instance_snapshot",
                    error="The rack order changed. No insert was moved.")
    moved = move_insert_slot(_Wire(s), s.project, ch, slot_index, target_slot_index, action,
                             expected_instances=before, original_instances=original_instances, checkpoint=checkpoint)
    if s.turn.uncertain_write is not None:
        return moved
    try:      # informational, as on 15: the move result stands without it
        snapshot = M.read_slots(s, ch, mixer=mixer, post_move=True)
        if snapshot.get("complete") is False:
            # A best-effort refresh never overrides the prior host receipt, and
            # a partial rack cannot establish which instances followed the move.
            moved["slots_after_error"] = (snapshot.get("notes") or ["insert_inventory_incomplete"])[0]
            return moved
        rows = snapshot["channels"][0]["slots"]
        was = {token: slot for slot, token in enumerate(before) if token != "0"}
        updated = []
        for row in rows:
            _remember_insert(F, row)
            pid = row.get("plugin_id")
            parsed = F._PLUGIN_ID_RE.fullmatch(pid or "")
            slot = was.get(parsed["node"]) if parsed else None
            if slot is not None and slot != row["slot_index"]:      # the same (node, controller) pair in another slot
                old = f"{ch}.insert.{slot}.{parsed['node']}.{parsed['ctrl']}"
                prior = F._PLUGIN_REGISTRY.get(old) or {}
                current_class = row.get("class_id") or row.get("plugin_class_id")
                _prune_conflicts(F, old, current_class)
                if F._identity.instance_conflict(parsed["node"], parsed["ctrl"], parsed["node"], parsed["ctrl"],
                                                 old_class=prior.get("class_id"),
                                                 new_class=current_class) is None:
                    F._alias_plugin_id(old, pid)
                    updated.append({"from": old, "to": pid})
                else:
                    F._PLUGIN_ID_ALIAS.pop(old, None)
                    F._PLUGIN_ID_ALIAS.pop(pid, None)
        moved["slots_after"] = [{"slot": r["slot_index"], "name": r.get("name"), "plugin_id": r.get("plugin_id")}
                                for r in rows if r.get("state") == "occupied" or r.get("name")]
        moved["insert_chain"] = [r["name"] for r in moved["slots_after"] if r.get("name")]
        if updated:
            moved["plugin_ids_updated"] = updated
    except Exception as exc:  # noqa: BLE001
        moved["slots_after_error"] = str(exc)[:300]
    return moved


def _prune_conflicts(F, pid, cid):
    # _alias_plugin_id flattens chains. Drop known conflicts both before
    # redirecting aliases to a moved instance and when listing a reused ID.
    if not isinstance(cid, str) or not cid:
        return
    destination = (F._PLUGIN_REGISTRY.get(pid) or {}).get("class_id")
    for old, current in list(F._PLUGIN_ID_ALIAS.items()):
        if current == pid:
            prior = (F._PLUGIN_REGISTRY.get(old) or {}).get("class_id") or destination
            if prior and prior.upper() != cid.upper():
                F._PLUGIN_ID_ALIAS.pop(old, None)


def _remember_insert(F, row):
    # The complete ID is minted by read_slots after the controller page joins.
    # A catalog label is cosmetic. Only the observed class can constrain identity.
    pid = row.get("plugin_id")
    if not pid:
        return
    F._PLUGIN_ID_ALIAS.pop(pid, None)
    cid = row.get("class_id") or row.get("plugin_class_id")
    from .host16_slot_control import _identity
    if (row.get("slot_identity_verified") is True and row.get("external_hardware") is False
            and cid == row.get("plugin_class_id") and _identity(row, "Inserts")):
        _prune_conflicts(F, pid, cid)
        F._remember_plugin(pid, class_id=cid)


def follow(name, args, kwargs):
    """A moved insert follows its instance only in plugin ID fields. User text can equal an old ID."""
    from .. import facade as F
    alias = F._PLUGIN_ID_ALIAS
    if not alias:
        return args, kwargs

    def now(value):
        return alias.get(value, value) if isinstance(value, str) else value
    if args and name in ("plugin_parameters_read", "plugin_parameters_set", "sidechain_read", "sidechain_connect"):
        args = (now(args[0]), *args[1:])
    if "plugin_id" in kwargs or "expected_plugin_id" in kwargs:
        kwargs = {k: now(v) if k in ("plugin_id", "expected_plugin_id") else v for k, v in kwargs.items()}
    return args, kwargs


def seen(inserts):
    """plugins_read_slots just listed these ids: they are current, so none of them is an old name any more."""
    from .. import facade as F
    for channel in (inserts or {}).get("channels") or []:
        for row in channel.get("slots") or []:
            _remember_insert(F, row)
    return inserts


def _modulator_order(s, action, channel, src, dst, checkpoint, expected, original):
    from ..adapters.plugin_ops import _checked_frame, move_insert_slot
    from . import host16_mixer as M, host16_features as G
    m=M.Mixer(s)
    ch=m.resolve(channel)
    native=m.native(ch)
    row=s.native(f"{FRAME}:section=Modulators:{s.project.wire}:track_id={native}")
    width=row.get("slot_count")
    if (row.get("ok") is not True or row.get("section")!="Modulators"
            or row.get("track_id")!=native or row.get("read_only") is not True
            or type(width) is not int or not 1<=width<=16 or row.get("move_available") is not True):
        raise BridgeError(f"Modulator order unavailable for this channel ({row.get('error') or 'unverified folder'}).",
                          outcome="not_submitted",request_id=row.get("id"))
    if not all(type(i) is int and 0<=i<width for i in (src,dst)):
        raise ValueError(f"Choose two slots from 0 through {width-1} on this channel.")
    before=_checked_frame(row["instances"])
    if any(i!="0" for i in before[width:]):
        raise ValueError("Unexpected occupied slot outside this modulator rack.")
    def expand(values):
        if values is None:
            return None
        if not isinstance(values,(tuple,list)) or len(values)!=width:
            raise ValueError(f"Use the {width} entries returned for this modulator rack.")
        return _checked_frame([*values,*(["0"]*(16-width))])
    if expected is not None and expand(expected)!=before:
        raise ValueError("Modulator rack changed since the requested order was observed.")
    if action=="restore_order" and (expected is None or original is None):
        raise ValueError("Supply the restore_order object from this move.")
    result=move_insert_slot(_Wire(s,width=width,modulators=True),s.project,ch,src,dst,action,
                            expected_instances=before, original_instances=expand(original),checkpoint=checkpoint)
    result.update(section="Modulators", slot_count=width)
    if "note" in result:
        result["note"]="Use the new plugin_ids from slots_after or inspect the channel again."
    for data in (result, result.get("restore_order") or {}):
        data["section"]="Modulators"
        for key in ("before_instances","after_instances","after_device_ptrs","last_confirmed_instances","expected_instances","original_instances"):
            if isinstance(data.get(key),list):
                data[key]=data[key][:width]
    if result.get("status")!="applied" or s.turn.uncertain_write is not None:
        return result
    # Refresh handles after a real move. Do not infer a controller ID from a destination slot.
    try:
        data=s.native(f"inspect_track_modulators:serial={native.rpartition('-')[2]}")
        channel_row,=[r for r in data["channels"] if r.get("track_id")==native]
        slots=channel_row["modulators"]["slots"]
        if (data.get("ok") is not True or data.get("complete") is False or len(slots)!=width
                or channel_row["modulators"].get("complete") is False
                or sorted(r.get("slot") for r in slots)!=list(range(width))):
            raise ValueError("Incomplete rack read.")
        active=[]
        for item in slots:
            slot=item["slot"]
            if item.get("occupied") is False and result["after_instances"][slot]=="0":
                continue
            if item.get("occupied") is not True:
                raise ValueError("The live modulator order changed after the move.")
            pid=G.plugin_id_of({**item,"section":"modulator","track_id":native},s.project.id)
            if pid and pid.split(".")[-2]==result["after_instances"][slot]:
                active.append(dict(slot_index=slot,plugin_id=pid,class_id=G._class_of_modulator(item,data)))
            else:
                raise ValueError("The refreshed plug-in handle does not match the moved modulator.")
        result["slots_after"]=active
    except (ValueError, KeyError, TypeError, AttributeError, IndexError, BridgeError) as exc:
        result["slots_after_error"]=str(exc)[:160]
    return result


def route(name, studio, only, args, kwargs):
    from .. import facade16 as F16

    def call(action, channel, slot_index, *, section="Inserts", target_slot_index=None,
             expected_instances=None, original_instances=None, checkpoint=None, **_):
        if section=="Modulators":
            if any(v is not None for v in _.values()):
                raise ValueError("Use slot_index, target_slot_index and the order fields only.")
            return F16._with_session(studio,only,name,lambda s:_modulator_order(
                s,action,channel,slot_index,target_slot_index,checkpoint,expected_instances,original_instances))
        return F16._with_session(studio, only, name, lambda s: run(
            s, action, channel, slot_index, target_slot_index, checkpoint,
            expected_instances=expected_instances, original_instances=original_instances))
    return call(*args, **kwargs)
