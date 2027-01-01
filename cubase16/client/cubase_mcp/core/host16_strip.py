"""The channel strip on Cubase 16: channel_strip_read, channel_strip_edit and plugin_slot_control(section='Strips'), with the results of 15.

15: adapters/strip_ops.py and facade.py (channel_strip_read, channel_strip_edit). There every parameter write went through a native group with
receipts; here it is one set_plugin_parameter per value, which checks instance and value itself and, for the EQ, does the resync of 15.
"""
from __future__ import annotations

import math
import struct

from ..adapters import strip_ops as O15
from . import host16_plugin_load as PL, host16_slot_control as SC, parameter_data as PD
from .mailbox import BridgeError

SLOTS, PAGE = 6, 256
EQ = "297BA567D83144E1AE921DEF07B41156"
_SWITCHES = ("inspect_controls", "inspect_power", "set_power", "set_bypass")
_PRESETS = ("inspect_preset", "apply_preset")


def available(only, name, args, kwargs) -> bool:
    flags = (only.status.get("read_chain") or {}).get("plugin_features") or {}
    if name != "plugin_slot_control":
        return flags.get("channel_strip_read_v1") is True   # an edit that is still closed is refused by the bridge, by name
    action = kwargs.get("action", args[0] if args else None)
    if kwargs.get("section") == "Strips" and action in _PRESETS:
        from . import host16_insert_apply as IA, host16_presets as PR
        return flags.get("channel_strip_read_v1") is True and (PR.enabled(only, PR.SNAPSHOT) if action == "inspect_preset" else IA.enabled(only))
    return kwargs.get("section") == "Strips" and action in _SWITCHES and flags.get("channel_strip_read_v1") is True and SC.available(only)


def route(name, studio, only, args, kwargs) -> dict:
    from ..facade16 import _with_session
    if name == "plugin_slot_control":
        return _with_session(studio, only, name, lambda s: _switch(s, *args, **kwargs))
    call = {"channel_strip_read": _read, "channel_strip_edit": _edit}[name]
    return _with_session(studio, only, name, lambda s: PL._named(s, lambda x: call(x, *args, **kwargs)))


def _index(slot):
    if type(slot) is not int or not 0 <= slot < SLOTS:
        raise ValueError("Channel Strip slot_index must be 0..5.")
    return slot


def _channel(s, channel):
    from .host16_mixer import Mixer
    mixer = Mixer(s)
    ch = mixer.resolve(channel)
    return mixer, ch, mixer.native(ch)


def _switch(s, action, channel, slot_index, *, section="Strips", **kw):
    if action in _PRESETS:
        return _preset(s, action, channel, _index(slot_index), **kw)
    return SC.run(s, action, channel, _index(slot_index), section=section, **kw)


def _preset(s, action, channel, slot, *, preset_path=None, checkpoint=None, **kw):
    """15 inspect_slot_preset_state and apply_slot_preset with section=Strips, through the engine of the inserts."""
    from . import host16_insert_apply as IA, host16_presets as PR
    if action == "apply_preset":
        return IA.run(s, channel, slot, preset_path=preset_path, checkpoint=checkpoint, section="Strips", **kw)
    if any(v is not None for v in kw.values()):
        raise ValueError("inspect_preset is read-only. Omit edit fields.")
    if isinstance(preset_path, str) and (preset_path == "vst3:programs" or preset_path.startswith("vst3:programs:")):
        return PR.read_programs(s, channel, "Strips", slot, preset_path)
    return PR.inspect_slot(s, channel, "Strips", slot, PR.files.inspect_file(preset_path) if preset_path is not None else None)


def preset_binding(s, channel, slot):
    """What host16_plugin_reports.binding says of an insert, for a strip slot. The EQ is included; its class comes from the module list."""
    slot = _index(slot)
    _, ch, native = _channel(s, channel)
    sel, r = _selection(s, native, slot)
    if sel is None:
        raise BridgeError(f"The strip slot could not be read ({r.get('error') or 'the project changed'}). Nothing was submitted.", outcome="not_submitted", request_id=r.get("id"))
    who, cid = _identity(sel), sel.get("selected_class_id")
    if sel.get("child_count") and not (who and cid):
        raise BridgeError(f"The module in strip slot {slot} could not be identified ({sel.get('class_id_why') or 'no controller'}). Nothing was submitted.",
                          outcome="not_submitted", request_id=sel.get("id"))
    row = dict(plugin_kind="strip", slot_index=slot, slot_is_empty=who is None, class_id=cid if who else None, current_display=sel.get("actual_name"),
               node_identity_token=who[0] if who else None, controller_identity_token=who[1] if who else None)
    if who:
        _label446(row, slot, cid, field="current_display")
    return dict(status="observed", project_id=s.project.id, action="inspect_preset", section="Strips", slot_index=slot, channel_id=ch, read_only=True,
                observed_state="loaded" if who else "empty", slot_observation=row, preset_verified=False, state_capture_enabled=False,
                note="Slot identity only. No preset, plugin state or audio was captured.")


# ------------------------------------------------------------------------------------------------ read
# Display only. Current slot + actual loaded class, never the requested
# name, the last loaded plugin, a bare menu number or a cross-call cache.
# The P445 R4 strip menu had one label per class on this build.
_STRIP_NAMES446 = {
    (0, "C3B0615A2A444991B423673DEE2379A7"): 'Noise Gate',
    (1, "E022B5972163463CBA2036708D5AF5A5"): 'Standard Compressor',
    (1, "7186B3CC877647BAADD5EAC0785001DF"): 'Tube Compressor',
    (1, "2CA7A4D872A14FDD99B4932F2FD98854"): 'VintageCompressor',
    (3, "464DF4539C164C03869900DF86BD887F"): 'DeEsser',
    (3, "051F2973F3B0488895948E8F6D51461D"): 'EnvelopeShaper',
    (4, "0F8B309075D044C0846CF8C4F703DB14"): 'Magneto II',
    (4, "12597CCB1D564942AEE0817D1223C384"): 'Tape Saturation',
    (4, "59131618D1BA4F12BE0DC717C765F214"): 'Tube Saturation',
    (5, "C7357C68564844EE8DF77B6E303819E1"): 'Brickwall Limiter',
    (5, "D5376CF1351C4E45B3170016D89E4D70"): 'Maximizer',
    (5, "76005C045DD848B993D3F39249C470C9"): 'Standard Limiter',
}


def _label446(out, slot, cid, *, field="module_name"):
    name = out.get(field)
    if isinstance(name, str) and name.strip():
        return
    label = _STRIP_NAMES446.get((slot, cid.upper())) if isinstance(cid, str) else None
    if label:
        out[field] = label
        out[field + "_source"] = "strip_catalog_class_id"


def _selection(s, native, slot):
    r = s.native(f"inspect_strip_module_selection:{native}:section=Strips:slot={slot}")
    if r.get("ok") is not True or r.get("slot") != slot or r.get("active_root") != s.project.root:
        return None, r
    return r, r


def _identity(r):
    node, controller = r.get("node_identity_token"), r.get("controller_identity_token")
    return (node, controller) if r.get("child_count") == 1 and PL._token(node) and PL._token(controller) else None


def _plugin_id(ch, slot, who):
    return f"{ch}.strip.{slot}.{who[0]}.{who[1]}"


def _strip_id(s, native, slot, who):
    return _plugin_id(f"{s.project.id}.{native}", slot, who)


def _options(s, native, slot, owner, *, item_id=None):
    """Read each page once. Name uniqueness needs the whole menu, an ID needs its own class."""
    # host16_strip.inc:147-161. No additional host/prepare calls. Older
    # replies may omit an echo, but a contradictory echo never belongs here.
    rows, paths, labels_issue = [], set(), None
    epoch, _, serial = native.partition("-")
    p = s.project
    expected = dict(pid=p.pid, thread=p.thread, active_root=p.root, channel_epoch=epoch,
                    channel_serial=int(serial), track_id=native, section="Strips", slot=slot, slot_index=slot,
                    controlled_project_state_unchanged=True, cache_available=True)
    for echo, source in (("current_item_id", "selected_item_id"), ("slot_role_filter_diagnostic", "category"),
                         ("slot_identity_token", "slot_identity_token")):
        if owner.get(source) is not None:
            expected[echo] = owner[source]

    while True:
        offset, rid = len(rows), None
        def incomplete(reason):
            return rows, dict(offset=offset, reason=reason, request_id=rid)
        try:
            r = s.native(f"inspect_strip_module_options:{native}:section=Strips:slot={slot}:prepare={int(offset == 0)}:offset={offset}:limit=8")
        except BridgeError as exc:
            if exc.pending_batch is not None:
                raise
            rid = exc.request_id
            return incomplete(str(exc))
        if not isinstance(r, dict):
            return incomplete("invalid_reply")
        rid = r.get("id")
        if r.get("ok") is not True:
            return incomplete(r.get("error") or r.get("status") or "menu_unavailable")
        expected["offset"] = offset
        for key, value in expected.items():
            if key in r and (type(r[key]) is not type(value) or r[key] != value):
                return incomplete(f"menu_changed_or_mismatched_{key}")
        for key in ("current_item_id", "slot_role_filter_diagnostic", "observed_items", "slot_identity_token"):
            if key in r:
                expected.setdefault(key, r[key])
        page = r.get("options")
        if not isinstance(page, list) or len(page) > 8:
            return incomplete("invalid_options_page")
        if any(not isinstance(row, dict) or type(row.get("item_id")) is not int for row in page):
            return incomplete("invalid_option")
        for row in page:
            path = row.get("path")
            if isinstance(path, str):
                if path in paths:
                    return incomplete("repeated_option_path")
                paths.add(path)
        total = expected.get("observed_items")
        stop = offset + len(page)
        if "observed_items" in expected and (type(total) is not int or stop > total):
            return incomplete("invalid_observed_items")
        # Preserve even a partial snapshot for display. No value from a
        # truncated cache is an authoritative class (host16_strip.inc:156).
        rows.extend({k: row.get(k) for k in ("item_id", "label", "class_id")} for row in page)
        if r.get("cache_truncated", False) is not False:
            return incomplete("menu_cache_truncated")
        more = r.get("has_more", total is not None and stop < total)
        if (type(more) is not bool or (total is not None and more != (stop < total))
                or "has_more" not in r and total is None and ("offset" in r or len(page) == 8)):
            return incomplete("menu_page_count_inconsistent")
        if more and not page:
            return incomplete("menu_page_no_progress")
        if item_id is not None and any(row["item_id"] == item_id for row in page):
            # classOf() maps this native item globally. Never submit twice or
            # read a later page on behalf of an unrelated item.
            return rows, None
        if item_id is None and not labels_issue and any(
                row["item_id"] > 0 and not (isinstance(row.get("label"), str) and row["label"].strip()) for row in page):
            labels_issue = dict(offset=offset, reason="module_label_unavailable", request_id=rid)
        if not more:
            return rows, labels_issue
        if stop >= 2048:  # host16_routing.inc p4::kRows, same walker as the strip
            return incomplete("menu_exceeds_native_extent")


def _same_module(s, native, slot, who, reply):
    # emitNodeMembers + emitSlot on all four native surfaces. The older read
    # protocol has no epoch/section echo on pages or group plans. An explicit
    # mismatch in any supplied owner field cannot describe the requested module.
    if not who or (reply.get("node_identity_token"), reply.get("controller_identity_token")) != who:
        return False
    epoch, _, serial = native.partition("-")
    p = s.project
    expected = dict(pid=p.pid, thread=p.thread, active_root=p.root, channel_epoch=epoch, channel_serial=int(serial),
                    section="Strips", slot_index=slot, plugin_kind="strip", same_instance_verified=True)
    return all(name not in reply or type(reply[name]) is type(value) and reply[name] == value
               for name, value in expected.items())


def _parameters(s, native, slot, who):
    """All parameters of the module, in the module's order."""
    rows, offset = [], 0
    while True:
        r = s.native(f"inspect_plugin_parameters:{native.rpartition('-')[2]}:strip{slot}:{offset}:{PAGE}")
        table = r.get("controller") or {}
        if r.get("ok") is not True or not _same_module(s, native, slot, who, r):
            raise BridgeError(f"The module's parameters could not be read ({r.get('error') or 'the module changed'}).", request_id=r.get("id"))
        page = table.get("parameters") or []
        rows += PD.mark_rows(s.turn, _strip_id(s, native, slot, who), [p for p in page if type(p.get("id")) is int])
        offset += len(page)
        if not page or offset >= table.get("parameter_count", 0):
            return rows


def _values(s, native, slot, who, ids, *, final=False):
    """{id: the module's own text and value}. A text that cannot be read never fails the call it belongs to."""
    r = s.native(f"inspect_plugin_parameter_values:{native}:section=Strips:slot={slot}:child=0:ids={','.join(map(str, ids))}"
                 f":{s.project.wire}:node={who[0]}:controller={who[1]}")
    if (r.get("ok") is not True or r.get("same_instance_verified") is not True
            or not _same_module(s, native, slot, who, r)):
        raise BridgeError(str(r.get("error") or "the values could not be read"), request_id=r.get("id"))
    if final:
        from .host16_outcomes import uncertain
        rows = r.get("parameters")
        if (uncertain(r) or r.get("active_project_changed") or r.get("error") or r.get("receipt_pending")
                or r.get("reply_truncated") or r.get("requested_rows_complete") is False
                or r.get("operation", "inspect_plugin_parameter_values") != "inspect_plugin_parameter_values"
                or r.get("read_only") is False or r.get("setter_called") or r.get("write_attempted")
                or r.get("plugin_fault") or r.get("host_fault") or not isinstance(rows, list)
                or len(rows) != len(ids) or not all(isinstance(p, dict) and type(p.get("id")) is int for p in rows)
                or {p["id"] for p in rows} != set(ids)):
            raise BridgeError("The final Channel Strip value read is incomplete or inconsistent.", request_id=r.get("id"))
    return {p["id"]: p for p in PD.mark_rows(s.turn, _strip_id(s, native, slot, who), [p for p in r.get("parameters") or [] if p.get("known")])}


def _matching(rows, query):
    from .param_words import term_in
    words = query.strip().casefold().split()

    def fits(p):
        text = f"{p.get('title') or ''} {p.get('units') or ''} {p['id']}".casefold()
        return all(w in text or term_in(w, text) for w in words)
    return [p for p in rows if fits(p)]


def _read(s, channel, *, slot_index=None, include_parameters=False, include_options=False, param_query="", max_parameters=32):
    from .param_display import decorate
    if slot_index is not None:
        _index(slot_index)
    _, ch, native = _channel(s, channel)
    modules = []
    selections = _selections456(s, native) if slot_index is None else None
    for slot in range(SLOTS) if slot_index is None else (slot_index,):
        sel, raw = selections[slot] if selections is not None else _selection(s, native, slot)
        if sel is None:
            modules.append({"slot_index": slot, "status": "unavailable", "module_name": None, "class_id": None, "child_count": 0,
                            "why": raw.get("error") or "the reply does not match the request"})
            if include_options:
                modules[-1].update(available_options=[], options_complete=False, options_error=modules[-1]["why"])
            continue
        cid, name, who = sel.get("selected_class_id"), sel.get("actual_name"), _identity(sel)
        if sel.get("strip_eq") is True or cid == EQ:
            cid, name = cid or EQ, name or "Channel EQ (4-Band)"
        # The native selection precedes the optional menu read. A ready or
        # deliberately unrequested menu is never a pending operation.
        status = sel["status"].removesuffix("_options_pending")
        m = {"slot_index": slot, "status": status, "module_name": name, "class_id": cid, "child_count": sel["child_count"]}
        if include_parameters and sel["child_count"] > 0:
            try:
                if who is None:
                    raise BridgeError("The module has no readable controller.")
                rows = _parameters(s, native, slot, who)
                m["parameter_count"] = len(rows)
                rows = _matching(rows, param_query)[:max_parameters]
                m["parameters"] = [{"parameter_id": p["id"], "title": p.get("title"), "units": p.get("units"), "normalized": p.get("normalized"),
                                    "step_count": p.get("step_count"), "can_automate": p.get("can_automate"),
                                    **({"data": True} if p.get("data") else {})} for p in rows]
                if rows:
                    try:
                        known = _values(s, native, slot, who, [p["id"] for p in rows])
                        for row in m["parameters"]:
                            if row["parameter_id"] in known and not known[row["parameter_id"]].get("data"):
                                decorate(row, known[row["parameter_id"]])
                    except (BridgeError, ValueError):
                        m["display_note"] = "the module's display text could not be read"
            except BridgeError as exc:
                m["parameters_error"] = str(exc)
        if include_options:
            options, issue = _options(s, native, slot, sel)
            m.update(available_options=options, options_complete=issue is None)
            if cid and sel["child_count"] == 1 and not (isinstance(name, str) and name.strip()):
                names = [o["label"] for o in options if o.get("item_id") == sel.get("selected_item_id")
                         and o.get("class_id") == cid and isinstance(o.get("label"), str) and o["label"].strip()]
                if len(names) == 1 and issue is None:
                    m.update(module_name=names[0], module_name_source="matched_slot_menu")
            if issue:
                m.update(options_error=issue["reason"], options_failed_offset=issue["offset"])
                if issue["request_id"] is not None:
                    m["options_request_id"] = str(issue["request_id"])
        if who and not m.get("module_name_source"):
            _label446(m, slot, cid)
        if cid:
            m["plugin_id"] = _plugin_id(ch, slot, who) if who else None
        modules.append(m)
    return {"channel_id": ch, "modules": modules}


# ------------------------------------------------------------------------------------------------ load and clear
class _Slot(PL.Target):
    """A strip slot for the load route of host16_plugin_load."""

    def __init__(self, s, ch, native, index):
        super().__init__(s, ch, native, "strip", index)
        self.section = "Strips"

    @property
    def wire(self):
        return f"expected_pid={self.p.pid}:expected_root={self.p.root}:track_id={self.native}:section=Strips:slot={self.index}"

    def plugin_id(self, slot):
        return _plugin_id(self.id, self.index, (slot["node_identity_token"], slot["controller_identity_token"]))


def _forget(ch, slot):
    from ..facade import _forget_slot_plugins
    _forget_slot_plugins(ch, "strip", slot)


def _chosen(s, native, slot, module, before=None):
    if not (type(module) is int or isinstance(module, str) and module.strip()):
        raise ValueError("action='load_empty_module' requires module (native item_id int or unique module label).")
    explicit = module if type(module) is int else None
    rows, issue = _options(s, native, slot, before or {}, item_id=explicit)
    if issue:
        raise BridgeError(f"Channel Strip slot {slot}: incomplete module menu at offset {issue['offset']} "
                          f"({issue['reason']}). Nothing was written. A confirmed native item_id can be used directly.",
                          outcome="not_submitted", request_id=issue["request_id"])
    if explicit is not None:
        hits = [o for o in rows if o["item_id"] == module]
    else:
        word, named = module.strip().casefold(), [o for o in rows if isinstance(o["label"], str)]
        hits = [o for o in named if o["label"].casefold() == word] or [o for o in named if word in o["label"].casefold()]
    if len(hits) > 1:
        raise ValueError(f"Strip module {module!r} is ambiguous: " + ", ".join(f"{o['label']!r} (item_id={o['item_id']})" for o in hits[:8]))
    if not hits:
        raise ValueError(f"No Channel Strip module matched {module!r} in slot {slot}. Available: "
                         + ", ".join(repr(o["label"]) for o in rows[:10] if o["label"]))
    cid = hits[0]["class_id"]
    if type(hits[0]["item_id"]) is not int or hits[0]["item_id"] <= 0 or not (
            isinstance(cid, str) and PL._CID.fullmatch(cid) and cid != "0" * 32):
        raise BridgeError(f"The class of {hits[0]['label']!r} could not be read from Cubase's module list. Nothing was written.", outcome="not_submitted")
    return hits[0]


def _strip_features(s):
    chain = (getattr(s.only, "status", None) or {}).get("read_chain") or {}
    return chain.get("plugin_features") or {}


def _slot_witness(s, before):
    # _open verified this live slot token. Prior bridges keep their exact grammar.
    if _strip_features(s).get("channel_strip_slot_scope_v1") is True:
        return f":expected_strip_slot={before['slot_identity_token']}"
    return ""


def _load(s, ch, native, slot, module, checkpoint, *, allow_foreground_ui=False):
    target = _Slot(s, ch, native, slot)
    _, before = PL._open(s, target)
    if before["empty"] is not True:
        sel, _ = _selection(s, native, slot)
        raise BridgeError(f"Channel Strip slot {slot} is already occupied ({(sel or {}).get('actual_name')!r}). "
                          "The current module was left intact. load_empty_module takes an empty slot.",
                          outcome="not_submitted")
    item = _chosen(s, native, slot, module, before)
    out = {"channel_id": ch, "slot_index": slot, "native_item_id": item["item_id"], "status": "incomplete"}
    # T8: the same SetFx call with openEditor=0. T6: 15's selection
    # service, for an explicit UI request or the previous protocol only.
    silent = not allow_foreground_ui and _strip_features(s).get("channel_strip_silent_load_v1") is True
    op = (PL.SILENT if silent else PL.LOAD)["effect"]
    tail = ":suppress_editor_window=1" if silent else ""
    out.update(section="Strips", requested_class_id=item["class_id"], suppress_editor_window_requested=silent)
    wire = f"{op}:{target.wire}:cid={item['class_id']}{tail}{_slot_witness(s,before)}{target.ticket}"
    reply = PL._send(s, op, wire, checkpoint)
    if not PL._finish(target, op, reply, before, out):
        return out
    if (out["after"]["empty"] is not False or out["after"]["class_id"] != item["class_id"]
            or reply.get("requested_cid", item["class_id"]) != item["class_id"]):
        out.update(effect_verified=False, outcome="unknown", result_unknown=True, do_not_replay=True,
                   error="The slot does not hold the requested module. Read channel_strip_read.")
        s.turn.hold(op, {**reply, "ok": False, "result_unknown": True})
        return out
    after = out["after"]
    power = after.get("slot_power_on")
    name, observed = reply.get("strip_module_name"), after.get("selected_item_id")
    if "strip_module_name" not in reply and not (
            observed == item["item_id"] and isinstance(item.get("label"), str) and item["label"].strip()):
        # Legacy optional name read. It cannot replace the confirmed instance
        # or turn an already-applied change into an invitation to repeat it.
        try:
            sel, _ = _selection(s, native, slot)
        except BridgeError as exc:
            sel = None
            out["name_read_issue"] = str(exc)
        if (sel and _identity(sel) == (after["node_identity_token"], after["controller_identity_token"])
                and sel.get("selected_class_id") in (None,after["class_id"])):
            name, observed = sel.get("actual_name"), sel.get("selected_item_id")
    if (not (isinstance(name, str) and name.strip()) and observed == item["item_id"]
            and isinstance(item.get("label"), str) and item["label"].strip()):
        name = item["label"]
        out["module_name_source"] = "matched_slot_menu"
    out.update(status="applied", module_name=name, plugin_id=target.plugin_id(after), slot_power_on=power,
               selected_item_id=observed, load_route=reply.get("load_route"), editor_open=reply.get("editor_open"),
               foreground_window_unchanged=reply.get("foreground_window_unchanged"),
               editor_window_suppressed=reply.get("host_auto_open_suppressed") if silent else False,
               **PL._processor(after))
    _label446(out, slot, after["class_id"])
    if observed is not None and observed != item["item_id"]:
        # The native slot's class is conclusive. Surface the differing item
        # separately, just as inspect_strip_module_selection does.
        out["item_id_differs"] = True
    if reply.get("undo_kind") == "tool_compensating_clear":
        out["undo_note"] = ("Cubase undo was not verified. The scoped take-back of this load empties "
                            "the slot only while it still holds this instance.")
    if reply.get("mutation_request_id") is not None:
        out["mutation_request_id"] = str(reply["mutation_request_id"])
    if power is False:
        out.update(status="incomplete", error="The module is loaded but switched off, so it does nothing. Switch it on with plugin_slot_control("
                   f"action='set_power', section='Strips', channel={ch!r}, slot_index={slot}, power=true). Do not load it again.")
    elif power is None:
        out["slot_power_note"] = "Loaded. Its on switch could not be read: plugin_slot_control(action='inspect_power', section='Strips')."
    _forget(ch, slot)
    return out


def _clear(s, ch, native, slot, allow_foreground_ui, checkpoint):
    target = _Slot(s, ch, native, slot)
    _, before = PL._open(s, target)
    out = {"channel_id": ch, "slot_index": slot, "status": "incomplete", "requires_foreground_ui": False}
    if before["empty"] is True:
        _forget(ch, slot)
        return {**out, "after": before, "status": "already_empty"}
    reply = PL._send(s, PL.CLEAR, f"{PL.CLEAR}:{target.wire}:node={before['node_identity_token']}:controller={before['controller_identity_token']}"
                     f":cid={before['class_id']}:discard_state=1{':allow_foreground_ui=1' if allow_foreground_ui is True else ''}"
                     f"{_slot_witness(s,before)}{target.ticket}", checkpoint)
    if not PL._finish(target, PL.CLEAR, reply, before, out):
        return PL._maybe_asking(out)
    if (out["after"]["empty"] is not True
            or reply.get("removed_class_id", before["class_id"]) != before["class_id"]):
        out.update(effect_verified=False, outcome="unknown", result_unknown=True, do_not_replay=True,
                   error="The cleared module or the resulting empty slot could not be confirmed.")
        s.turn.hold(PL.CLEAR, {**reply, "ok": False, "result_unknown": True})
        return out
    out.update(status="cleared", section="Strips", removed_class_id=before["class_id"],
               load_route=reply.get("load_route"), requires_foreground_ui=reply.get("requires_foreground_ui", False))
    _forget(ch, slot)
    return out


# ------------------------------------------------------------------------------------------------ parameters
def _conflicts(s, mixer, ch, plugin_id, ids):
    """15's rule: a value whose curve plays (Read on, a lane with points) is not written over. An unreadable lane is no curve (15 too)."""
    from ..facade16 import _MixerView
    try:
        return _MixerView._plugin_automation_conflicts(None, s, s.project, plugin_id, ids, None) if mixer.raw(ch, "readEnable") else []
    except (BridgeError, ValueError):
        return []


def _plan(s, native, slot, changes):
    r = s.native(f"plan_strip_parameter_group:{native}:section=Strips:slot={slot}:child=0:changes={O15._changes_wire(changes)}")
    return r, (O15._plan_rows(r) if r.get("ok") is True else None)


def _refused(s, native, slot, who, changes, reply, out):
    """Name what the plan refused, and what can be edited (15 facade text)."""
    out.update(request_id=str(reply.get("id")), status="incomplete")
    try:
        rows = {p["id"]: p for p in _parameters(s, native, slot, who)}
    except BridgeError:
        rows = {}
    editable = {i: p.get("title") for i, p in rows.items() if p.get("can_automate") is True and not p.get("read_only") and not p.get("hidden")}
    bad = [c.parameter_id for c in changes if editable and c.parameter_id not in editable]
    if bad:
        what = "; ".join(f"{i} ({rows[i].get('title')!r}, a non-automatable control)" if i in rows else f"{i} (no such parameter)" for i in bad)
        out.update(refused_parameter_ids=bad, error=f"Nothing was written. Not editable in Channel Strip slot {slot}: {what}. Editable parameters: "
                   + ", ".join(f"{i}={t}" for i, t in list(editable.items())[:24]) + ".")
        return out
    out["error"] = (f"Nothing was written. The request was refused: {reply.get('error') or 'plan failed'}. Check the ids and ranges with "
                    f"channel_strip_read(channel, slot_index={slot}, include_parameters=True).")
    return out


def _write(s, native, slot, who, change, row, checkpoint):
    step = {"parameter_id": change.parameter_id, "status": "incomplete"}
    bits = struct.pack(">f", row["planned_normalized"]).hex()
    try:
        r = s.native(f"set_plugin_parameter:{native}:strip{slot}:{change.parameter_id}:{bits}:{s.project.wire}:node={who[0]}:controller={who[1]}",
                     writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        return {**step, "request_id": str(exc.request_id) if exc.request_id is not None else None, "error": str(exc), "outcome": exc.outcome}
    step["request_id"] = str(r.get("id"))
    if "reactivated_module" in r:
        step["reactivation"] = {k: r[k] for k in O15._REACTIVATION_KEYS if k in r}
    if r.get("ok") is True:
        if (r.get("same_instance_verified") is True and _same_module(s, native, slot, who, r)
                and r.get("operation", "set_plugin_parameter") == "set_plugin_parameter"
                and r.get("param_id", change.parameter_id) == change.parameter_id
                and r.get("controller_sync_verified", True) is True and not r.get("result_unknown")
                and not r.get("error") and type(r.get("changed")) is bool):
            return {**step, "status": "applied" if r["changed"] else "no_change"}
        return {**step, "error": "The strip controller or parameter receipt changed. Do not replay.",
                "outcome": "unknown"}
    unknown = r.get("result_unknown") is True or r.get("write_attempted") is not False
    return {**step, "error": r.get("error") or "Cubase did not verify the write", "outcome": "unknown" if unknown else "not_submitted"}


def _strip_checked458(done, plans, known):
    """Compare the same SDK sample used for display with the targets resolved before the setters."""
    checked = {}
    for pid in done:
        plan, row = plans[pid], known.get(pid, {})
        value = row.get("normalized")
        if (row.get("known") is not True or row.get("data") or type(value) not in (int, float)
                or not 0 <= value <= 1 or type(row.get("step_count")) is not int
                or row["step_count"] != plan["step_count"]):
            raise BridgeError("A Channel Strip parameter or its step count changed during the edit.")
        # A mode switch can change plain units. If the plug-in does not return the
        # projected value, keep the original conversion check for the group.
        if plan["requested_units"] == "plain":
            plain, projected = row.get("plain"), plan.get("projected_plain")
            if (type(plain) not in (float, int) or type(projected) not in (float, int)
                    or not math.isfinite(plain) or not math.isfinite(projected)
                    or not math.isclose(plain, projected, rel_tol=1e-6, abs_tol=1e-6)):
                return None
        # Never copy the preflight no_op flag, which described the old value.
        checked[pid] = dict(before_normalized=value, planned_normalized=plan["planned_normalized"])
    return checked


def _set(s, mixer, ch, native, slot, parameters, checkpoint):
    from ..facade import _automation_priority_answer
    from .param_display import decorate
    if not parameters:
        raise ValueError("action='set_parameters' requires at least one parameter.")
    changes = [O15.StripParamChange(p.parameter_id, p.value, p.mode) for p in parameters]
    if len({c.parameter_id for c in changes}) != len(changes):
        raise ValueError("Each Channel Strip parameter_id may appear at most once per call.")
    for c in changes:
        if c.mode == "normalized" and (not math.isfinite(c.value) or not 0.0 <= c.value <= 1.0):
            raise ValueError(f"Normalized value for parameter {c.parameter_id} must be in 0.0..1.0.")
    out = {"channel_id": ch, "slot_index": slot, "status": "incomplete", "changed_parameter_ids": []}
    sel, raw = _selection(s, native, slot)
    who = _identity(sel) if sel else None
    if who is None:
        return {**out, "request_id": str(raw.get("id")), "error": f"Nothing was written. Channel Strip slot {slot} "
                + ("is empty." if sel and not sel["child_count"] else f"could not be read ({raw.get('error') or 'no readable controller'}).")}
    conflicts = _conflicts(s, mixer, ch, _plugin_id(ch, slot, who), [c.parameter_id for c in changes])
    if conflicts:
        return _automation_priority_answer(conflicts)
    rows = {}
    for first in range(0, len(changes), 16):       # the plan takes 16; everything is checked before anything is written
        part = changes[first:first + 16]
        reply, planned = _plan(s, native, slot, part)
        if planned is not None and not _same_module(s, native, slot, who, reply):
            return {**out, "request_id": str(reply.get("id")), "submitted": False, "outcome": "not_submitted",
                    "error": "Channel Strip module changed before applying the plan. Nothing was written."}
        if planned is None or any(c.parameter_id not in planned for c in part):
            return _refused(s, native, slot, who, part, reply, out)
        rows.update(planned)
    for c in changes:       # the value just read decides, not an older note; 0.0 decides nothing
        now = rows[c.parameter_id].get("before_normalized")
        if type(now) in (int, float) and now and not PD.is_data(now):
            PD.numeric(s.turn, _plugin_id(ch, slot, who), c.parameter_id, now)
    data = [c for c in changes if PD.is_data(rows[c.parameter_id].get("before_normalized")) or PD.noted(_plugin_id(ch, slot, who), c.parameter_id)]
    if data:
        out["data_skipped"] = [{"parameter_id": c.parameter_id, "reason": PD.WHY} for c in data]
        changes = [c for c in changes if c not in data]
        if not changes:
            return {**out, "submitted": False, "outcome": "not_submitted", "error": f"Parameter {data[0].parameter_id}: {PD.WHY} Nothing was written."}
    todo = [c for c in changes if not O15._is_noop(rows[c.parameter_id])]
    skipped = [c.parameter_id for c in changes if c not in todo]
    steps, failed = [], None
    for c in todo:
        step = _write(s, native, slot, who, c, rows[c.parameter_id], checkpoint)
        steps.append(step)
        if step.get("request_id"):
            out["request_id"] = step["request_id"]
        if step["status"] == "applied":
            out["changed_parameter_ids"].append(c.parameter_id)
        elif step["status"] == "no_change":
            skipped.append(c.parameter_id)
        else:
            failed = step
            break
    if len(changes) > 1 and steps:
        out.update(write_mode="one_parameter_at_a_time", steps=steps)
    if skipped:
        out["skipped_no_op_parameter_ids"] = skipped
    summary = O15._reactivation_summary(steps)
    if summary:
        out["eq_reactivation"] = summary
    done = out["changed_parameter_ids"]
    if failed:
        left = [c.parameter_id for c in todo[len(steps):]]
        tail = "Nothing was written for it." if failed["outcome"] == "not_submitted" else "Its result is not confirmed: read the module before another edit."
        out["error"] = f"Parameter {failed['parameter_id']} failed: {failed['error']}. Applied and kept: {done or 'none'}; not attempted: {left or 'none'}. {tail}"
        if failed["outcome"] != "not_submitted":
            out.update(result_unknown=True, do_not_replay=True)
            return out                             # no further call to a module whose last write is unclear
    else:
        out["status"] = "applied" if done else "no_change"
    seen = done + skipped
    known = checked = None
    if (done and not failed and all(type(rows[i].get("step_count")) is int
            and rows[i].get("requested_units") in ("plain", "normalized") for i in done)):
        # The display read already includes each actual normalized value. Use it
        # once, including for groups over 16. Keep legacy plans for older bridges.
        try:
            known = _values(s, native, slot, who, sorted(seen), final=True)
            checked = _strip_checked458(done, rows, known)
        except (BridgeError, ValueError) as exc:
            out.update(readback_matches_request=None, do_not_replay=True, readback_error=str(exc),
                       display_note="Current strip values unavailable. The writes above were verified one by one.")
            return _eq_facts(out) if sel.get("strip_eq") is True or sel.get("selected_class_id") == EQ else out
    if done and checked is None:
        checked = {}
        for first in range(0, len(done), 16):
            part = [c for c in changes if c.parameter_id in done[first:first + 16]]
            try:
                packet, values = _plan(s, native, slot, part)
            except BridgeError as exc:
                packet, values = {"error": str(exc)}, None
            if (values is None or not _same_module(s, native, slot, who, packet)
                    or any(c.parameter_id not in values for c in part)):
                # Keep completed setters and any prior refusal. No replay or
                # readback from the replacement controller, even on the same node.
                out.update(readback_matches_request=None, do_not_replay=True,
                           readback_error=packet.get("error") or "The Channel Strip module or parameter list changed.")
                return out
            checked.update(values)
    if checked:
        wrong = {str(i): (checked.get(i) or {}).get("before_normalized") for i in done if not O15._is_noop(checked.get(i))}
        out["readback_matches_request"] = not wrong
        if wrong:
            out["readback_mismatch"] = wrong
    if seen:
        try:
            if known is None:
                known = _values(s, native, slot, who, sorted(seen))
            out["parameters"] = []
            for c in changes:
                if c.parameter_id in known:
                    row = {"parameter_id": c.parameter_id, "requested_mode": c.mode, "requested": c.value}
                    decorate(row, known[c.parameter_id])
                    out["parameters"].append(row)
        except (BridgeError, ValueError):
            out.pop("parameters", None)
            out["display_note"] = "Current strip values unavailable. The writes above were verified one by one."
    return _eq_facts(out) if sel.get("strip_eq") is True or sel.get("selected_class_id") == EQ else out


def _eq_facts(out):
    """Expose what the native command reported, without implying an audio test."""
    if out.get("status") not in ("applied", "partial"):
        return out
    act = out.get("eq_reactivation") or {}
    active = act.get("reactivated_module") is True
    info = {**out, "audible": None, "reactivated": active}
    if active:
        return {**info, "fact": "EQ module re-activated. See the readback for each band."}
    reason = str(act.get("reactivation_error") or "no activation reported")
    if "host_fault" in reason or "session_tainted" in reason:
        info["warning"] = f"EQ resync hit a host fault ({reason}). Restart Cubase before further writes."
    elif "module_was_off_left_unchanged" in reason:
        info["fact"] = "The EQ module was off and was left off. See per-band readback."
    else:
        info["warning"] = f"EQ settings read back but module activation is unconfirmed ({reason})."
    return info


# 15 replace_strip_module semantics: one occupied-slot change, never a clear/load pair.
def _state_word(cid, signature):
    return ".".join((cid.upper(), signature["Comp"][1], signature["Cont"][1] if signature["Cont"] else "-"))


def _strip_archive(s, snapshot, original_id, before, signature):
    """15 archives on a best-effort basis. Retain the exact state in memory through settlement."""
    import os
    import uuid
    from . import host16_insert_apply as IA, host16_preset_file as files
    folder = IA._root(s).parent / "strip-replace-16"
    folder.mkdir(exist_ok=True)
    path = folder / f"strip-{uuid.uuid4().hex}.vstpreset"
    archive = files.export_new(snapshot, path)
    with path.open("r+b") as stream:
        os.fsync(stream.fileno())
    readback = files.inspect_file(path)
    if (archive["file_sha256"] != readback["file_sha256"] or
            files.compare(snapshot, readback)["comparison"] != "exact_file_state_bytes"):
        raise ValueError("The archived strip state could not be verified.")
    IA._write_receipt(path.with_suffix(".before.json"), dict(
        project_id=s.project.id, pid=s.project.pid, thread=s.project.thread, plugin_id=original_id,
        before=before, original=signature, archive_sha256=archive["file_sha256"]))
    return archive


def _strip_exchange(s, target, before, item, word, checkpoint, out, *, capture=False):
    """One conditional native call. No fallback to unbound SetFx, no retry after any submission."""
    s.turn.check_write()
    op = PL.SILENT["effect"]
    keys = ("slot_power_on", "editor_switch_on")
    expected = {}
    if _strip_features(s).get("channel_strip_replace_switches_v1") is True:
        expected = {k: before[k] for k in keys if type(before.get(k)) is bool}
    switches = ""
    if expected:
        switches = ":strip_switches=" + "".join(str(int(expected[k])) if k in expected else "-" for k in keys)
    wire = (f"{op}:{target.wire}:node={before['node_identity_token']}:controller={before['controller_identity_token']}"
            f":cid={item['class_id']}:replace=1:suppress_editor_window=1:strip_before={'capture.' if capture else ''}{word}"
            f"{switches}{_slot_witness(s, before)}{target.ticket}")
    try:
        reply = PL._send(s, op, wire, checkpoint)
    except (BridgeError, ValueError, OSError, MemoryError) as exc:
        known = getattr(exc, "outcome", None) == "not_submitted"
        out.update(submitted=False if known else None, result_unknown=not known, do_not_replay=not known,
                   outcome="not_submitted" if known else "unknown", error=str(exc),
                   request_id=str(exc.request_id) if getattr(exc, "request_id", None) is not None else None)
        if not known:
            s.turn.hold(op, {"ok": False, "result_unknown": True, "error": str(exc)})
        return None
    finally:
        _forget(target.id, target.index)
    if not PL._finish(target, op, reply, before, out):
        return None
    after = out["after"]
    if (after["empty"] is not False or after["class_id"] != item["class_id"] or
            reply.get("requested_cid") != item["class_id"] or reply.get("load_route") != "SetFx" or
            any(reply["before"].get(k) is not value for k, value in expected.items()) or
            reply.get("strip_state_matched_before_submit") is not True or
            reply.get("mutation_request_id") is None):
        out.update(result_unknown=True, do_not_replay=True, effect_verified=False, outcome="unknown",
                   error="A strip replacement was submitted but its binding is unconfirmed. Read channel_strip_read.")
        s.turn.hold(op, {**reply, "ok": False, "result_unknown": True})
        return None
    out.update(class_id=after["class_id"], plugin_id=target.plugin_id(after),
               mutation_request_id=str(reply["mutation_request_id"]), slot_power_on=after.get("slot_power_on"),
               load_route=reply["load_route"], editor_open=reply.get("editor_open"),
               host_auto_open_suppressed=reply.get("host_auto_open_suppressed"),
               foreground_window_unchanged=reply.get("foreground_window_unchanged"),
               module_name=reply.get("strip_module_name"), selected_item_id=after.get("selected_item_id"),
               original_state_matched=True)
    if (not (isinstance(out["module_name"], str) and out["module_name"].strip())
            and isinstance(item.get("label"), str) and item["label"].strip()):
        out.update(module_name=item["label"], module_name_source="matched_slot_menu")
    _label446(out, target.index, after["class_id"])
    if out["selected_item_id"] is not None and out["selected_item_id"] != item["item_id"]:
        out["item_id_differs"] = True
    return reply


def _restore_owned_strip(s, target, out, reply, archive, snapshot, signature, checkpoint):
    """As on 15, recover only an owned, settled instance. A stale target never triggers a second attempt."""
    import re
    import tempfile
    from contextlib import ExitStack
    from pathlib import Path
    from . import host16_insert_apply as IA, host16_preset_file as files
    proof = reply.get("strip_post_state")
    original, current = out["before"], out["after"]
    if (not isinstance(proof, str) or
            not re.fullmatch(current["class_id"] + r"\.[0-9a-f]{64}\.(?:-|[0-9a-f]{64})", proof)):
        out.update(restore_error="strip_post_state_unavailable", restored=False)
        return
    recovery = out["settlement"] = {"operation": "restore_original", "submitted": False}
    try:
        with ExitStack() as stack:
            if archive is None:
                tmp = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="strip-restore-")))
                archive = files.export_new(snapshot, tmp / "original.vstpreset")
            source = files.inspect_file(archive["path"])
            if (source["file_sha256"] != archive["file_sha256"] or
                    files.compare(snapshot, source)["comparison"] != "exact_file_state_bytes"):
                raise ValueError("The archived strip state changed.")
            _, live = PL._open(s, target)
            if any(live.get(k) != current.get(k) for k in ("slot_identity_token", "class_id", "node_identity_token",
                                                          "controller_identity_token", "slot_power_on", "editor_switch_on")):
                raise ValueError("The module or one of its slot switches changed after replacement.")
            # Some occupied slots can report a CID without a selected-item index. Resolve by
            # the exact original class in the same slot, never a guessed name or menu position.
            options, issue = _options(s, target.native, target.index, current)
            matching = [o for o in options if o["class_id"] == original["class_id"] and o["item_id"] > 0]
            same_item = [o for o in matching if o["item_id"] == original.get("selected_item_id")]
            if issue or len(same_item or matching) != 1:
                raise ValueError("The original module no longer matches this slot's menu.")
            old = (same_item or matching)[0]
            recovered = _strip_exchange(s, target, current, old, proof, checkpoint, recovery, capture=True)
            if not recovered:
                raise ValueError(recovery.get("error") or "The replacement could not be restored.")
            # Bind the existing compare-and-set PP2 apply to the freshly restored class and its state.
            prior = recovered.get("strip_post_state")
            if not prior:
                raise ValueError("The re-created module has no verified state.")
            applied = IA.run(s, target.id, target.index, section="Strips", preset_path=archive["path"],
                             checkpoint=checkpoint, _restoring=True,
                             _strip_recovery=(recovery["plugin_id"], source["file_sha256"], prior))
            recovery.update(preset_status=applied.get("status"), preset_request_id=applied.get("request_id"),
                            state_after=applied.get("after"), result_unknown=applied.get("result_unknown", False))
            if (applied.get("status") not in ("applied", "unchanged") or applied.get("verified_target") is not True or
                    applied.get("after") != signature or recovery["result_unknown"] is not False):
                raise ValueError(applied.get("error") or "The original state bytes could not be confirmed.")
            # settlement.after belongs to SetFx. The user's power/editor settings can
            # change before PP2 or its final SDK read without changing either state chunk.
            final = dict(recovery["after"], slot_power_on=None, editor_switch_on=None)
            out.update(original_full_component_state_restored=True, restored=True, outcome="restored",
                       restored_scope="module_and_serialized_state",
                       final=final, final_plugin_id=recovery["plugin_id"],
                       final_state_request_id=applied.get("independent_read_request_id") or applied.get("request_id"),
                       final_switch_source=None, slot_power_matches_original=None, editor_switch_matches_original=None,
                       restore_note="The original module and its serialized state were verified. "
                                    "Power and editor switches were sampled at SetFx only. "
                                    "Their final values are unknown.")
            # PP1 already verified channel, slot index, CID, node and controller.
            # The separate slot token also has to match this specific B -> A SetFx.
            flags = applied.get("final_strip_switches")
            token = final.get("slot_identity_token")
            if (isinstance(flags, dict) and token and token == flags.get("slot_identity_token")
                    and out["final_state_request_id"] not in (None, "", "None")):
                for name, field in (("slot_power_on", "slot_power_matches_original"),
                                    ("editor_switch_on", "editor_switch_matches_original")):
                    if type(flags.get(name)) is bool:
                        final[name] = flags[name]
                        if type(original.get(name)) is bool:
                            out[field] = flags[name] is original[name]
                        out["final_switch_source"] = "inspect_plugin_state_snapshot"
                if out["final_switch_source"]:
                    out["restore_note"] = ("The original module and its serialized state were verified. "
                                           "Reported switch values were observed on the final state read. "
                                           "Null means unavailable. The bridge did not reapply the switches.")
    except (BridgeError, ValueError, OSError, MemoryError) as exc:
        unknown = recovery.get("result_unknown") is True or getattr(exc, "outcome", None) == "unknown"
        out.update(restore_error=str(exc), restored=False, result_unknown=unknown,
                   outcome="unknown" if unknown else "partial_state")


def _replace(s, ch, native, slot, module, checkpoint, *, _sandbox_roundtrip=False):
    from . import host16_insert_apply as IA, host16_presets as PR
    if not (type(module) is int or isinstance(module, str) and module.strip()):
        raise ValueError("replace_module requires module (native item_id int or unique module label).")
    out = dict(channel_id=ch, slot_index=slot, operation="replace_module", requested_module=module,
               status="incomplete", submitted=False, outcome="not_submitted", result_unknown=False,
               section="Strips", audio_verified=False, native_undo_verified=False, archive_available=False)
    flags = _strip_features(s)
    if not (all(flags.get(k) is True for k in ("channel_strip_replace_v1", "channel_strip_edit_v1",
            "channel_strip_slot_scope_v1", "channel_strip_silent_load_v1", "channel_strip_preset_v1")) and IA.enabled(s.only)):
        return dict(out, error="strip_replacement_unavailable_on_this_bridge",
                    hint="This bridge has no verified occupied-strip replacement. No module was cleared or loaded.")
    target = _Slot(s, ch, native, slot)
    _, before = PL._open(s, target)
    out["before"] = before
    if before["empty"]:
        return dict(out, error="one_loaded_strip_module_required", hint="Use load_empty_module for an empty slot.")
    item = _chosen(s, native, slot, module, before)
    out.update(requested=item, native_item_id=item["item_id"], requested_class_id=item["class_id"])
    if item["class_id"] == before["class_id"]:
        _, now = PL._open(s, target)
        if any(now.get(k) != before.get(k) for k in ("slot_identity_token", "node_identity_token",
                                                     "controller_identity_token", "class_id")):
            return dict(out, error="strip_changed_while_reading_options")
        out.update(status="no_change", outcome="unchanged", after=now,
                   plugin_id=target.plugin_id(now), class_id=now["class_id"], module_name=item["label"])
        if isinstance(item["label"], str) and item["label"].strip():
            out["module_name_source"] = "matched_slot_menu"
        _label446(out, slot, now["class_id"])
        return out
    s.turn.check_write()
    IA._declarations(s)
    original_id = target.plugin_id(before)
    snapshot = PR.snapshot(s, original_id, payload=True, expected_class=before["class_id"])
    signature = IA._signature(snapshot["state_chunks"])
    if not signature or snapshot.get("preset_exportable") is not True or snapshot.get("byte_stable") is not True:
        return dict(out, error="strip_replace_original_binary_or_context_unstable")
    out.update(replaced_plugin_id=original_id, original_binary_bytes=signature["Comp"][0],
               original_binary_sha256=signature["Comp"][1], before_request_id=str(snapshot.get("id")))
    archive = None
    try:
        archive = _strip_archive(s, snapshot, original_id, before, signature)
        out.update(binary_archive_path=archive["path"], archive_sha256=archive["file_sha256"],
                   archive_available=True)
    except (BridgeError, ValueError, OSError, MemoryError) as exc:
        out.update(archive_warning=str(exc))
    # Both identity tokens + slot + original CID + exact Comp and Cont. No automatic retry.
    out.pop("outcome")
    reply = _strip_exchange(s, target, before, item, _state_word(before["class_id"], signature),
                            checkpoint, out, capture=_sandbox_roundtrip)
    if not reply:
        return out
    if _sandbox_roundtrip or reply.get("error") == PL._POWER_OFF or out["slot_power_on"] is False:
        out.update(error="sandbox_restore_requested" if _sandbox_roundtrip else "module_loaded_but_slot_power_off",
                   do_not_replay=True, outcome="partial_state", effect_verified=False)
        _restore_owned_strip(s, target, out, reply, archive, snapshot, signature, checkpoint)
        return out
    return dict(out, status="applied", outcome="applied", receipt_pending=False, restore_receipt_available=False,
                history_note="No native undo was verified. Any archived preset describes the original module only.")


def _edit(s, channel, slot_index, action, *, module=None, parameters=None, allow_foreground_ui=False, checkpoint=None):
    slot = _index(slot_index)
    if action not in ("load_empty_module", "set_parameters", "clear_module", "replace_module"):
        raise ValueError("action must be load_empty_module, set_parameters, clear_module or replace_module.")
    mixer, ch, native = _channel(s, channel)
    if action == "replace_module":
        return _replace(s, ch, native, slot, module, checkpoint)
    if action == "load_empty_module":
        return _load(s, ch, native, slot, module, checkpoint, allow_foreground_ui=allow_foreground_ui)
    if action == "clear_module":
        return _clear(s, ch, native, slot, allow_foreground_ui, checkpoint)
    return _set(s, mixer, ch, native, slot, parameters, checkpoint)


def _selections456(s, native):
    """Use only the six independent read-only selection requests, never an option prepare or a setter."""
    from . import transaction, host16_batch, host16_contract
    only = getattr(s, "only", None)
    if (not transaction.READ_BATCH or not host16_batch.serves(only, "read_batch")
            or getattr(getattr(s,"turn",None),"tool",None) != "channel_strip_read"
            or getattr(getattr(s,"_queue",None),"pending",False)
            or not callable(getattr(getattr(s,"ladder",None),"stand_ready",None))):
        return None
    op = "inspect_strip_module_selection"
    if not transaction.read_batchable(op):
        return None
    verbs = [f"{op}:{native}:section=Strips:slot={k}" for k in range(SLOTS)]
    p = s.project
    # Like host16_batch.call, prepare the listed operation first. Both
    # declarations are level 0. Validate the original ok_count before the
    # generic read helper can recompute it or negotiate a per-item retry.
    s.ladder.stand_ready(op)
    packet = s.native(transaction.encode_read_batch(verbs))
    request = packet.get("id") if isinstance(packet,dict) else None

    def bad(why):
        raise BridgeError("Channel Strip read could not be verified: " + str(why),
                          outcome="not_submitted", request_id=request)

    def checked(row, required):
        return all(type(row.get(k)) is type(v) and row.get(k)==v for k,v in required.items())

    if (not isinstance(packet,dict) or type(request) is not int or request <= 0
            or not checked(packet, dict(pid=p.pid,thread=p.thread,read_batch=True,read_only=True,
                                        count=SLOTS,run=SLOTS,host_fault=False))
            or packet.get("active_root",p.root)!=p.root or host16_contract.executed(packet)
            or packet.get("reply_truncated") or packet.get("active_project_changed")
            or not isinstance(packet.get("items"),list) or len(packet["items"]) != SLOTS):
        bad((packet.get("error") if isinstance(packet,dict) else None) or "incomplete read_batch")
    rows = packet["items"]
    ok = sum(isinstance(r,dict) and r.get("ok") is True for r in rows)
    if (not checked(packet, dict(ok_count=ok,ok=(ok==SLOTS)))
            or packet.get("error") not in ((None, "") if ok==SLOTS else ("some_reads_failed_see_items",))):
        bad("read_batch status and slot receipts disagree")
    epoch,_,serial = native.partition("-")
    result = []
    for k,r in enumerate(rows):
        # readOnce passes the OUTER request id verbatim. The slot and section
        # are in the native selection reply; channel is fixed by this one list.
        echoes = dict(id=request,pid=p.pid,thread=p.thread,active_root=p.root,track_id=native,
                      channel_epoch=epoch,channel_serial=int(serial),slot=k,slot_index=k,
                      section="Strips",operation=op,read_only=True,project_touched=False,host_calls_this_request=0)
        if (not isinstance(r,dict) or type(r.get("ok")) is not bool
                or host16_contract.executed(r) or r.get("active_project_changed") or r.get("reply_truncated")
                or r.get("host_fault") or not checked(r,{key:v for key,v in echoes.items() if key in r})):
            bad(f"slot {k} changed or has an inconsistent receipt")
        if not r["ok"]:
            from .mailbox import ModalDialogUp, MODAL_REFUSAL
            if r.get("error")==MODAL_REFUSAL or r.get("modal_dialog_open"):
                raise ModalDialogUp(request, r)
            if r.get("error")=="host_busy":
                from .host16_ladder import busy
                raise busy(r, only)
            if host16_contract.cause_of(r) is not None:
                raise s.ladder.refuse_reply(f"channel_strip_read ({op})", r)
            result.append((None,r))
            continue
        required = ("id","slot","section","read_only","active_root","project_touched","host_calls_this_request")
        if (not all(key in r for key in required) or r.get("error")
                or type(r.get("child_count")) is not int or r["child_count"] < 0
                or not isinstance(r.get("status"),str)):
            bad(f"slot {k} has incomplete module metadata")
        result.append((r,r))
    return result
