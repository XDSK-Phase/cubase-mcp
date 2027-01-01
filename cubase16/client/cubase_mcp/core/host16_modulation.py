"""mixer_edit(edits=[{channel, modulation}]) on Cubase 16: the connections of the track modulators.

Every address is resolved, and what this bridge or Cubase would refuse is asked, before the first write. The connection is read again before
each write: its token travels with the request and the bridge compares it in the tick of the call, so a change made by hand in between is
refused, never overwritten. Cubase keeps one step per target channel open for about 2 s: the edits of one call go into it, a new call waits.
"""
from __future__ import annotations

import re

from . import batch_scope, host16_contract as C, host16_features as X, host16_reads as R
from .mailbox import BridgeError, ModalDialogUp
from .prewrite_refusals import current_tool_writes

KEY_BIAS = 0x1069       # Cubase's own number of a plug-in parameter = VST3 parameter id + this
CHANNEL = {"volume": ("channel", None, 0x401), "mute": ("channel", None, 0x403), "pan": ("panner", None, 0x1069)}
REFUSED = {"read_chain_guarded_fault_during_host_check": "Cubase faulted during the connection check. No Add was submitted. Do not continue editing in this Cubase process",
           "connection_changed_since_the_read": "The connection was changed in Cubase since this call read it",
           "modulator_was_replaced_or_the_project_changed_since_the_read": "The modulator was replaced, or the project changed, since this call read them",
           "target_was_replaced_since_the_read": "The target was replaced since this call read it",
           "open_modulation_steps_unreadable": "This bridge could not read how many modulation steps Cubase has open (its own reading failed, Cubase did not refuse)",
           "source_is_not_a_registered_modulator_output": "Cubase does not list this output of the modulator any more"}
CLOSED = "modulation_write_needs_a_recorded_live_observation"
UNDO = "To go back, send undo.edits to mixer_edit, not a MixConsole undo."
STEPS = "One MixConsole step per target channel, by code reading only. The last one stays open for about 2 s before Cubase lists it."
ONLY_HERE = "destination_is_not_part_of_the_channel"
EXISTS = "connection_exists_already"


def class_of(text):
    """(class id, name) of a modulator named as Cubase lists it. Whether the class is a modulator is decided by the bridge from Cubase's registry."""
    from xml.etree import ElementTree
    from .plugins import modulator_list
    word = text.strip() if isinstance(text, str) else ""
    if re.fullmatch(r"[0-9A-Fa-f]{32}", word):
        return word.upper(), None
    try:
        rows = modulator_list()
    except (OSError, ElementTree.ParseError) as exc:
        raise _no(f"Cubase's plug-in list could not be read ({exc}). Pass the modulator's class_id.") from exc
    from .host16_plugin_reports import catalog_key
    key = catalog_key(word)
    found = {cid: name for name, cid in rows if name.casefold() == word.casefold()} or {
        cid: name for name, cid in rows if key and catalog_key(name) == key}
    if len(found) != 1:
        names = ", ".join(name for name, _ in rows) if 0 < len(rows) <= 40 else "LFO, Shaper, Envelope Follower"     # the fallback list holds other things too
        raise _no(f"{'Several modulators are' if found else 'No modulator is'} named {text!r} in Cubase's list. Use Cubase's name ({names}) or a class_id.")
    return next(iter(found.items()))


def _no(text, **kw):
    return BridgeError(text + " Nothing was written.", outcome="not_submitted", **kw)


def _edit_store(s) -> dict:
    """The active project may have switched even if the reply names our expected root."""
    table = _store(s)
    from .host16_context import _same_source
    if not _same_source(s.project, table):
        raise _no("The active project or bridge changed while reading the modulation connections.",
                  request_id=table.get("id"))
    return table


def _store(s) -> dict:
    return _decode_store(s, _store_reply(s))


def _store_reply(s):
    with batch_scope.fresh_reads():
        return s.real.call(X.ROUTINGS + ":places=1")


def _decode_store(s, reply):
    if not isinstance(reply, dict) or reply.get("ok") is not True or not R._ok_reply(reply, s.project):
        raise _no(f"The modulation connections could not be read ({(reply or {}).get('error') or 'another project answered'}).")
    if not isinstance(reply.get("routings"), list) or not re.fullmatch("[0-9a-f]{16}", str(reply.get("routings_token"))):
        raise _no("This bridge does not give the modulation connections yet "
                  f"({reply.get('unavailable_reason') or 'no token'}).")
    if (reply.get("two_walks_identical") is not True or reply.get("routing_count") != len(reply["routings"])
            or reply.get("mixer_census_error") or reply.get("places_overflow")):
        raise _no("The modulation connections were not read completely.")
    return reply


def _address(node) -> tuple:
    return str(node.get("device_id")), node.get("param_tag")


def _device(store, what, test, then="Refresh mixer_read(fields=['modulators'])") -> str:
    found = [p["device_id"] for p in store.get("places") or () if isinstance(p.get("place"), dict) and test(p["place"])]
    if len(found) != 1:
        raise _no(f"{what} was not found exactly once in the open project. {then}.")
    return found[0]


def _parameter_reader(owner, plugin_id):
    """Same mailbox, project and controller. No extra census and no mixer-write state in the SDK read."""
    from .host16_session import Session16, Turn
    project = owner.project
    view = Session16(owner.real, owner.only,
                     Turn("plugin_parameters_read", project_id=project.id, plugin_id=plugin_id))
    view._project, view.capabilities = project, project.capabilities
    return view


def _source(s, store, native, m) -> tuple[str, int | None, int]:
    """(device, tag of the output or None when it was not named, number of outputs Cubase lists for this modulator)."""
    mine = lambda p: p.get("track_id") == native and p.get("section") == "modulator" and p.get("slot") == m.slot
    from .host16_plugin_lane import features
    load = "Load one with plugin_load(kind='modulator')" if features(s.only).get("modulator_slots_v1") is True else "This bridge does not load one yet; add it by hand in Cubase"
    device = _device(store, f"A modulator in slot {m.slot}", mine, load)
    tags = _tags(store, device)
    if m.output is not None:
        wanted = m.output
        if isinstance(wanted, str) and not re.fullmatch("-?[0-9]+", wanted.strip()):
            place = next(p["place"] for p in store["places"] if isinstance(p.get("place"), dict) and mine(p["place"]))
            plugin = X.plugin_id_of(place, s.project.id)
            if plugin is None:
                raise _no("The outputs of this modulator have no readable names. Give the output's number from mixer_read(fields=['modulators']).")
            from .host16_named import _title
            wanted = _title(_parameter_reader(s, plugin), plugin, wanted)["parameter_id"]
        tag = int(wanted) + KEY_BIAS
        if tag not in tags:
            raise _no(f"The modulator in slot {m.slot} has no output {m.output!r}. Cubase lists: {_outputs(tags)}.")
        return device, tag, len(tags)
    if m.op != "add":
        return device, None, len(tags)
    if not tags:
        raise _no(f"Cubase lists no output for the modulator in slot {m.slot} yet, so it cannot be connected now.")
    if len(tags) > 1:
        raise _no(f"The modulator in slot {m.slot} has several outputs: {_outputs(tags)}. Name one with modulation.output.")
    return device, tags[0], 1


def _tags(store, device) -> list[int]:
    """The outputs Cubase lists for this very modulator. Another device never stands in for it."""
    return sorted({o["param_tag"] for o in store.get("outputs") or () if str(o.get("device_id")) == device and type(o.get("param_tag")) is int})


def _outputs(tags) -> str:
    return ", ".join(str(t - KEY_BIAS) for t in tags) or "none"


def _bare(exc) -> str:
    return re.sub(r"(\.?\s*(Nothing was written|No setter sent|Nothing sent))*\.?\s*$", "", str(exc))


def _look(s, plugin_id, parameter_id) -> None:
    """A target named by number was not read yet: one read tells whether it is a block of data. A read that fails decides nothing."""
    from . import host16_param_selection as selection, parameter_data
    if (plugin_id, parameter_id) in parameter_data.CHECKED or parameter_data.noted(plugin_id, parameter_id):
        return
    try:
        selection.by_id(s, plugin_id, [parameter_id], limit=1, include_hidden=True, display=False)
    except (BridgeError, ValueError):
        pass


def _target(s, mixer, store, native, item) -> dict:
    """{place test, parameter id or channel tag} of the wanted target."""
    from ..facade import _PLUGIN_ID_RE
    target, wanted, ch = item.target, item.parameter, None
    slot461 = getattr(item,"target_modulator_slot",None)
    if slot461 is not None:
        if _PLUGIN_ID_RE.fullmatch(target or ""):
            raise _no("Use target=plugin_id alone, or target=channel with target_modulator_slot.")
        other = mixer.native(mixer.resolve(target)) if target else native
        places = [x["place"] for x in store["places"] if isinstance(x.get("place"),dict)
                  and x["place"].get("section")=="modulator" and x["place"].get("track_id")==other
                  and x["place"].get("slot")==slot461]
        target = X.plugin_id_of(places[0],s.project.id) if len(places)==1 else None
        if not target:
            raise _no(f"Modulator slot {slot461} has no unique connected controller on the target channel. Check mixer_read(fields=['modulators']).")
        # Reuse the standard parameter and identity checks below, including protected data controls.
    parsed = _PLUGIN_ID_RE.fullmatch(target or "")
    if target and not parsed:
        try:
            ch = mixer.resolve(target)
        except (BridgeError, ValueError) as exc:        # no channel: a plug-in by name, as plugin_parameters_read takes it
            from .host16_named import _instance
            try:
                target = _instance(s, target)["id"]
            except (BridgeError, ValueError) as other:
                raise _no(f"{target!r} is no mixer channel ({_bare(exc)}) and no plug-in ({_bare(other)}). plugins_read_slots gives the plugin_id.") from exc
            parsed = _PLUGIN_ID_RE.fullmatch(target)
    if parsed:
        if not parsed["ch"].startswith(s.project.id + "."):
            raise _no("The target plug-in is not in the current project.")
        reader = _parameter_reader(s, target)
        if isinstance(wanted, str):
            from .host16_named import _title
            wanted = int(wanted) if wanted.isdecimal() else _title(reader, target, wanted)["parameter_id"]
        from .host16_modulator_data import refuse
        from .parameter_data import refuse_noted
        refuse(s, target, [wanted])
        _look(reader, target, wanted)
        refuse_noted(target, [wanted])
        here = parsed["ch"][len(s.project.id) + 1:]
        device = _device(store, "The target plug-in", lambda p: p.get("track_id") == here and p.get("section") == parsed["kind"]
                         and p.get("slot") == int(parsed["slot"]) and p.get("node_identity_token") == parsed["node"]
                         and p.get("controller_identity_token") == parsed["ctrl"], "Read plugins_read_slots for its current plugin_id")
        return {"device": device, "parameter_id": wanted, "channel_id": parsed["ch"], "plugin_id": target}
    ch = ch or s.project.id + "." + native
    here, name = mixer.native(ch), str(wanted).strip().casefold()
    send = re.fullmatch("send([1-9]|1[0-6])(_on)?", name)
    spec = ("send", int(send[1]) - 1, 0x1000 if send[2] else 0x1001) if send else CHANNEL.get(name)
    if spec is None:
        raise _no(f"{wanted!r} is no channel parameter a modulator reaches here. Use volume, pan, mute, send1..send16 or "
                  "send1_on..send16_on. For a plug-in, name it as target: its plugin_id from plugins_read_slots, or 'Channel/Plug-in'.")
    section, slot, tag = spec
    device = _device(store, f"{name} of the target channel", lambda p: p.get("track_id") == here and p.get("section") == section
                     and (slot is None or p.get("slot") == slot))
    return {"device": device, "tag": tag, "channel_id": ch, "parameter": name}


def _tag(target) -> int:
    """Cubase's own number of the target; a plug-in parameter is always its ID + KEY_BIAS (sealed map, modulation-r1 Q1)."""
    return target["tag"] if "tag" in target else target["parameter_id"] + KEY_BIAS


def _links(store, device, output=None) -> list[dict]:
    return [r for r in store["routings"] if str(r["source"].get("device_id")) == device and output in (None, r["source"].get("param_tag"))]


def _at(store, device) -> str:
    """The bridge's token of the object a device ID stands for. It comes from the read the edit was resolved with, never from a later one."""
    places = [p.get("place") for p in store.get("places") or () if p.get("device_id") == device]
    if not places or places == [None]:
        return "none"
    at = places[0].get("at") if len(places) == 1 and isinstance(places[0], dict) else None
    if not isinstance(at, str) or not re.fullmatch("[0-9a-f]{16}", at):
        raise _no("This bridge does not identify the objects of a modulation connection.")
    return at


def _others(s, store, plan) -> str:
    """What this modulator moves besides the target of this edit, in words."""
    said = []
    for link in _links(store, plan["device"]):
        if _address(link["target"]) == plan.get("end") or (_address(link["source"]), _address(link["target"])) in plan.get("leaves", ()):
            continue
        end = X._endpoint(link["target"], s.project.id, True)
        name = end.get("parameter_title") or end.get("parameter") or (
            f"parameter {end['parameter_id']}" if end.get("parameter_id") is not None else "a target no tool can name")
        said.append(f"{end['plugin_name'] + ' ' if end.get('plugin_name') else ''}{name} (depth {link.get('depth')})")
    return ", ".join(said)


def _find(store, plan) -> dict | None:
    if plan.get("pin"):         # the connection this call resolved first; what the slot holds now does not matter
        return next((r for r in store["routings"] if (_address(r["source"]), _address(r["target"])) == plan["pin"]), None)
    links = _links(store, plan["device"], plan["source_tag"])
    if plan["target"] is None:
        if len(links) != 1:
            raise _no(f"The modulator in slot {plan['item'].slot} has {len(links)} connections. " + ("Name target and parameter." if links else "Nothing to change."))
        return links[0]
    want = plan["target"]
    hits = [r for r in links if _address(r["target"]) == (want["device"], _tag(want))]
    if len(hits) > 1:
        raise _no(f"Several outputs of this modulator are connected to this target: {_outputs(sorted(h['source']['param_tag'] for h in hits))}. "
                  "Name one with modulation.output.")
    return hits[0] if hits else None


def _state(row) -> dict | None:
    if row is None:
        return None
    out = {k: row.get(k) for k in ("depth", "polarity", "active")}
    # Older 16 readers expose the same raw enum without its display name.
    out["polarity"] = {0: "bipolar", 1: "unipolar"}.get(row.get("polarity_raw"), out["polarity"])
    return out


def _plan(s, mixer, store, index, item) -> dict:
    ch = mixer.resolve(item.channel)
    m, native = item.modulation, mixer.native(ch)
    device, tag, outputs = _source(s, store, native, m)
    plan = {"index": index, "channel_id": ch, "item": m, "device": device, "source_tag": tag, "outputs": outputs,
            "target": _target(s, mixer, store, native, m) if m.parameter is not None else None}
    link = _find(store, plan)
    plan["token"] = (link or {}).get("connection") or "none"
    if m.op == "add":
        end = (plan["target"]["device"], _tag(plan["target"]))
    elif link is None and m.op == "remove":     # the wanted state is there already: a repeated undo, or a removal by hand
        end = (plan["target"]["device"], _tag(plan["target"]))
        plan["gone"] = "It was not connected already." + (f" This modulator moves {there}." if (there := _others(s, store, plan)) else "")
    elif link is None:
        there = _others(s, store, plan)
        raise _no(f"The modulator in slot {m.slot} is not connected to that parameter. " + (f"It moves {there}. Name that target to change it, or use" if there else "Use")
                  + " op='add' for a new connection.")
    else:
        plan["pin"], plan["source_tag"] = (_address(link["source"]), _address(link["target"])), link["source"]["param_tag"]
        plan["initial"] = _state(link)
        _name_target(plan, link, s)
        end = plan["pin"][1]
    plan["end"], plan["at"] = end, f":source_at={_at(store, device)}:target_at={_at(store, end[0])}"
    plan["calls"] = [] if plan.get("gone") else [op for op, _ in _calls(plan, store, link)]
    plan["on"] = next((p["place"].get("track_id") for p in store["places"] if str(p.get("device_id")) == end[0] and isinstance(p.get("place"), dict)), None)
    return plan


def _calls(plan, store, link) -> list[tuple[str, str]]:
    """(operation, values) of one edit: Cubase has one gesture for depth and polarity and another for on/off."""
    m = plan["item"]
    if m.op == "remove":
        return [("remove_modulation_routing", "")]
    pol, act = f":polarity={m.polarity}" if m.polarity else "", "" if m.active is None else f":active={int(m.active)}"
    if m.op == "add":
        return [("add_modulation_routing", f":depth={m.depth!r}{pol}{act}")]
    out = []
    if m.depth is not None and m.depth != link.get("depth") or m.polarity and m.polarity != _state(link)["polarity"]:
        out.append(("set_modulation_routing", (f":depth={m.depth!r}" if m.depth is not None else "") + pol))
    if m.active is not None and m.active is not link.get("active"):
        out.append(("set_modulation_routing_active", act))
    return out


def _inverse(plan, before, fields=None) -> dict | None:
    """The way back of what was confirmed; `fields` limits a half finished "set" to the part that was. None: it cannot be said as an edit."""
    m, want = plan["item"], plan["target"]
    if want is None and m.op == "remove":
        return None
    out = {"slot": m.slot, **({"output": plan["source_tag"] - KEY_BIAS} if plan["outputs"] > 1 else {})}
    if want is not None:
        out.update({"target": want.get("plugin_id") or want["channel_id"], "parameter": want.get("parameter_id", want.get("parameter"))})
    if m.op == "add":
        out["op"] = "remove"
    else:
        out["op"] = "add" if m.op == "remove" else "set"
        keep = ("depth", "polarity", "active") if m.op == "remove" else [k for k in ("depth", "polarity", "active")
                                                                         if getattr(m, k) is not None]
        out.update({k: before[k] for k in keep if before.get(k) is not None and (fields is None or k in fields)})
    return {"channel": plan["channel_id"], "modulation": out}


def _unread(plan, before) -> str | None:
    """What the way back leaves out because it was not readable before the change."""
    m = plan["item"]
    lost = [k for k in ("depth", "polarity", "active") if before.get(k) is None and (m.op == "remove" or m.op == "set" and getattr(m, k) is not None)]
    return f"Its former {' and '.join(lost)} could not be read, so undo.edits does not restore that." if lost else None


def _name_target(plan, link, s) -> None:
    """A slot's only connection was meant: name it, so the answer and the way back say which one."""
    if plan["target"] is not None:
        return
    here = X._endpoint(link["target"], s.project.id, True)
    device, tag = _address(link["target"])
    if here.get("plugin_id") and type(here.get("parameter_id")) is int:
        plan["target"] = {"device": device, "parameter_id": here["parameter_id"], "channel_id": here["channel_id"],
                          "plugin_id": here["plugin_id"]}
    elif here.get("channel_id") and here.get("parameter"):
        plan["target"] = {"device": device, "tag": tag, "channel_id": here["channel_id"], "parameter": here["parameter"]}


def _inverse_issue(plan, at, now):
    if at != plan["at"]:
        return "The original modulation source or target could not be identified in the follow-up read."
    if (now is None) != (plan["item"].op == "remove"):
        return "A later read shows that the connection changed again."
    if now is not None and plan.get("confirmed") and now.get("connection") != plan["confirmed"]:
        return "The connection no longer matches the confirmed change."


def _observe_prefix(s, plan, view):
    """Only a full observation in this project can contradict an earlier edit."""
    prefix = plan.get("_prefix")
    if not prefix:
        return
    project = s.project
    if (view.get("active_root") != project.root or view.get("pid") != project.pid
            or view.get("thread") != project.thread
            or (getattr(project, "build_id", None) and view.get("build_id") != project.build_id)
            or not isinstance(view.get("places"), list)):
        return
    _earlier_inverses(prefix, len(prefix), view, prefix_only=True)


def _earlier_inverses(pending, count, view, *, prefix_only=False):
    """Use the current observation only for edits already confirmed by then."""
    if count < (1 if prefix_only else 2) or view.get("read_only") is not True or view.get("source") != "memory_modulators_service_published_record":
        return
    sources = {pending[i][0]["device"] for i in range(count) if not pending[i][1].get("undo_unavailable")}
    if not sources:
        return
    devices = sources | {pending[i][0]["end"][0] for i in range(count)}
    places, links = {}, {}
    for entry in view.get("places") or ():
        device = str(entry.get("device_id"))
        if device not in devices:
            continue
        place = entry.get("place") or {}
        places[device] = place.get("at", "none") if device not in places else None
    for link in view["routings"]:
        if str(link["source"].get("device_id")) not in sources:
            continue
        key = (_address(link["source"]), _address(link["target"]))
        links[key] = link
    # Only the terminal state of a sequence on one connection is observable.
    # Keep the original inverse order for that sequence when it still matches.
    terminal = {}
    for pos in range(count - 1, -1, -1):
        plan, row, _ = pending[pos]
        key = ((plan["device"], plan["source_tag"]), plan["end"])
        if key not in terminal:
            reason = row.get("undo_unavailable")
            if not reason and (prefix_only or pos != count - 1) and plan.get("confirmed") is not None:
                a, b = places.get(key[0][0], "none"), places.get(key[1][0], "none")
                reason = _inverse_issue(plan, f":source_at={a}:target_at={b}", links.get(key))
            terminal[key] = reason
        if terminal[key]:
            row["undo_unavailable"] = terminal[key]


def _check_edit(plan, store, link):
    m = plan["item"]
    if m.op == "add":
        # the token of the connection says nothing about the outputs; which one is meant was settled by _source
        if plan["source_tag"] not in _tags(store, plan["device"]):
            raise _no("The modulator output changed in Cubase since this call read it.")
        # Do not adopt a connection made or replaced during this request.
        # A duplicate already present at both reads remains Cubase's decision.
        if ("none" if link is None else link.get("connection")) != plan["token"]:
            raise _no("The modulation connection changed while this request was being prepared. The later change was kept.")
    elif link is None:
        raise _no("The connection was changed in Cubase since this call read it.")
    # Reuse the pre-submit read. The native check still compares the
    # original two places and this connection's token on submission.
    at = f":source_at={_at(store, plan['device'])}:target_at={_at(store, plan['end'][0])}"
    if at != plan["at"]:
        raise _no("The connection's source or target was replaced in Cubase since this call read it.")
    if m.op == "add":
        return
    initial, now = plan["initial"], _state(link)
    for field in ("depth", "polarity", "active"):
        wanted = getattr(m, field)
        if m.op == "set" and (wanted is None or wanted == now[field]):
            continue
        if initial[field] != now[field]:
            raise _no(f"The connection's {field} changed in Cubase since this call read it. The later change was kept.")


def _nameless(plan) -> str:
    device, tag = plan["end"]
    return f"No tool can name this target (device {device}, parameter tag {tag}), so the connection can only be made again by hand."


def _routing_pairs482(store):
    # Compare the two ends rather than connection tokens. Depth alone can change a token.
    from collections import Counter
    pairs = Counter()
    for link in store["routings"]:
        if not isinstance(link, dict):
            raise ValueError("Invalid modulation row.")
        ends = (link.get("source"), link.get("target"))
        if not all(isinstance(p, dict) and X._device(p) is not None and type(p.get("param_tag")) is int for p in ends):
            raise ValueError("Incomplete modulation endpoints.")
        pairs[tuple(_address(p) for p in ends)] += 1
    return pairs


def _neighbors482(store):
    # Cubase's place token binds the device, slot, channel and controller. Do not
    # offer an edit against a different instance which happens to have this slot.
    places = {}
    for row in store.get("places") or ():
        device = X._device(row)
        place = row.get("place")
        token = place.get("at") if isinstance(place, dict) else None
        places[device] = token if device not in places and isinstance(token, str) else None
    return places


def removed_with(s, native, slot, project_channel, *, expected=None, held=None) -> dict:
    """One fresh pre-change table, including links TO a modulator which has no outgoing links."""
    reply = _store_reply(s)
    from .host16_plugin_load import _check_modulator_source
    _check_modulator_source(s, reply)
    try:
        store = _decode_store(s, reply)
        return _reconnect_edits(s, native, slot, project_channel, store, expected=expected, held=held)
    except (BridgeError, ValueError, TypeError, KeyError, AttributeError) as exc:
        return {"edits": [], "not_covered": [_bare(exc)]}


def _reconnect_edits(s, native, slot, project_channel, store, *, expected=None, held=None):
    from math import isfinite
    from types import SimpleNamespace as Item
    item = Item(slot=slot, op="remove", output=None)
    device, _, outputs = _source(s, store, native, item)
    device = str(device)
    places = [p.get("place") for p in store["places"] if X._device(p) == device]
    if len(places) != 1 or not isinstance(places[0], dict):
        raise ValueError("The modulator has no unique device identity.")
    if expected and X.plugin_id_of(places[0], s.project.id) != expected:
        raise ValueError("The routing table could not identify the original modulator instance.")
    pairs = _routing_pairs482(store)
    involved = {k: n for k, n in pairs.items() if device in (k[0][0], k[1][0])}
    outgoing = sum(n for (start, _), n in involved.items() if start[0] == device)
    incoming = sum(n for (_, end), n in involved.items() if end[0] == device)
    outputs_by_device = {}
    for row in store.get("outputs") or ():
        if isinstance(row, dict) and type(row.get("param_tag")) is int:
            outputs_by_device.setdefault(X._device(row), set()).add(row["param_tag"])
    edits, lost, plans = [], [], []
    for link in store["routings"]:
        start, end = _address(link["source"]), _address(link["target"])
        key = (start, end)
        if key not in involved:
            continue
        if involved[key] != 1:
            lost.append("Repeated modulation endpoints cannot be restored independently.")
            continue
        state = _state(link)
        if (type(state["depth"]) not in (int, float) or not isfinite(state["depth"])
                or state["polarity"] not in ("bipolar", "unipolar") or type(state["active"]) is not bool):
            lost.append("A connection had unreadable depth, polarity or activation.")
            continue
        if start[1] < KEY_BIAS or start[1] not in outputs_by_device.get(start[0], ()):
            lost.append("The original modulation output could not be identified.")
            continue
        if start[0] == device and end[0] != device:
            plan = {"item": item, "target": None, "device": device, "channel_id": project_channel, "outputs": outputs,
                    "source_tag": start[1], "end": end}
            _name_target(plan, link, s)
            back = _inverse(plan, state)
            if back is None:
                lost.append(_nameless(plan))
                continue
        else:
            # A new load has a new plug-in ID. Resolve the destination by channel + slot
            # at the user's next request, including an incoming route across stack layers.
            src = X._endpoint(link["source"], s.project.id, False)
            dst = X._endpoint(link["target"], s.project.id, False)
            if (src.get("section") != "modulator" or not src.get("plugin_id")
                    or type(dst.get("parameter_id")) is not int
                    or dst["parameter_id"] < 0 or dst["parameter_id"] + KEY_BIAS != end[1]
                    or dst.get("section") != "modulator" or dst.get("channel_id") != project_channel
                    or dst.get("slot") != slot or (expected and dst.get("plugin_id") != expected)):
                lost.append("The source or target of an incoming connection could not be identified.")
                continue
            back = {"channel": src["channel_id"], "modulation": {
                "op": "add", "slot": src["slot"], "output": start[1] - KEY_BIAS,
                "target": project_channel, "target_modulator_slot": slot,
                "parameter": dst["parameter_id"], **state}}
        edits.append(back)
        plans.append(key)
    if held is not None:
        held.update(before=involved, planned=plans, incoming=incoming, outgoing=outgoing,
                    removed_device=device, neighbors=_neighbors482(store))
    return {"edits": edits, **({"not_covered": lost} if lost else {})}


def check_detached482(s, held, back):
    """Count former endpoint pairs absent from the current project. Never sends an edit."""
    before = held.get("before")
    if before is None:
        return {"status": "before_unknown", "removed": None}
    total = sum(before.values())
    out = {"before": total, "incoming_before": held["incoming"], "outgoing_before": held["outgoing"]}
    if not total:
        return {**out, "status": "none_before", "removed": 0}
    try:
        reply = _store_reply(s)
        from .host16_plugin_load import _check_modulator_source
        _check_modulator_source(s, reply)
        store = _decode_store(s, reply)
        current = _routing_pairs482(store)
        neighbors = _neighbors482(store)
    except (BridgeError, ModalDialogUp, OSError, ValueError, TypeError, KeyError, AttributeError):
        # A confirmed slot change stays confirmed even if the routing read is unavailable.
        return {**out, "status": "after_unknown", "removed": None}
    present = sum(min(n, current[k]) for k, n in before.items())
    if back:
        checked = []
        for key, edit in zip(held["planned"], back["edits"]):
            if current[key]:
                continue
            other = [d for d, _ in key if d != held["removed_device"]]
            if any(held["neighbors"].get(d) and held["neighbors"][d] != neighbors.get(d) for d in other):
                back.setdefault("not_covered", []).append("An adjacent device moved or is no longer identifiable.")
                continue
            checked.append(edit)
        back["edits"] = checked
    return {**out, "status": "old_endpoints_present" if present else "old_endpoints_absent",
            "removed": total - present, "still_present": present}


def _numbered(exc, index):
    """The same error, with the edit it belongs to in front."""
    if exc.args and isinstance(exc.args[0], str) and not exc.args[0].startswith("Edit "):
        exc.args = (f"Edit {index}: {exc.args[0]}", *exc.args[1:])
    return exc


def _ask_first(s, plans, checkpoint) -> None:
    """A call with more than one part: what would be refused is found out before the first of them is written."""
    report = s.real.call("inspect_modulation_write_targets")
    rows = {row.get("op"): row.get("callable") for row in (report or {}).get("rows") or () if isinstance(row, dict)} if (
        isinstance(report, dict) and report.get("ok") is True) else {}
    for op in dict.fromkeys(op for p in plans for op in p["calls"]):
        if rows.get(op) is None:
            raise _no(f"This bridge does not say whether it can make this change ({op}: {(report or {}).get('error') or 'not reported'}).", request_id=(report or {}).get("id"))
        if rows[op] is not True:
            raise s.refused(op, s.ladder.refuse_reply(f"{s.turn.tool} ({op})", {"ok": False, "id": (report or {}).get("id"), "error": CLOSED}), True)
    # An add is asked also when the call removes something: no edit of a call removes the very connection another one adds.
    for p in plans:
        if p["item"].op != "add":
            continue
        if checkpoint is not None:
            checkpoint()
        try:
            reply = _send(s, "add_modulation_routing", p, p["token"], f":depth={p['item'].depth!r}:test_only=1", checkpoint)
        except (BridgeError, ValueError) as exc:
            raise _numbered(exc, p["index"])
        if reply.get("outcome") != "allowed_by_cubase":
            raise _no(f"Edit {p['index']}: Cubase could not be asked about this connection ({reply.get('error') or 'no answer'}).", request_id=reply.get("id"))


def _send(s, op, plan, token, values, checkpoint) -> dict:
    """One request. A refusal that sent nothing says so, in words; a reply that is no refusal goes back as it is."""
    source, target = (plan["device"], plan["source_tag"]), plan["end"]
    wire = f"{op}:source={source[0]}.{source[1]}:target={target[0]}.{target[1]}:expected_connection={token}{plan['at']}{values}"
    try:
        reply = s.native(wire, writes=True, checkpoint=checkpoint)
    except ValueError as exc:            # the mailbox words the first refused write of a tool call itself
        reply = getattr(exc, "reply", None)
        if not isinstance(reply, dict):
            raise
    # Even a positive answer to the test must not authorize another request
    # if that same answer says an edit was submitted or is unresolved. Older
    # replies can omit counters. One host check alone is not a write.
    if op == "add_modulation_routing" and values.endswith(":test_only=1"):
        count = reply.get("writes_performed")
        if (C.executed(reply) or (type(count) is int and count > 0)
                or reply.get("outcome") in ("applied", "submitted_result_unknown", "pending")):
            raise BridgeError("The modulation check reported a possible edit. Do not replay this request. "
                              "Check mixer_read(fields=['modulators']) on the original channel first.",
                              outcome="unknown", request_id=reply.get("id"))
    code = str(reply.get("error") or "no reason given")
    if reply.get("ok") is False and code in ("target_was_replaced_since_the_read",
                                              "modulator_was_replaced_or_the_project_changed_since_the_read"):
        device = plan["end"][0] if code.startswith("target_") else plan["device"]
        for previous, row, _ in plan.get("_prefix", ()):
            if device in (previous["device"], previous["end"][0]):
                row.setdefault("undo_unavailable", "A later step reported " + code + ".")
    if reply.get("ok") is True or C.executed(reply):
        return reply
    if code in ("new_modulation_connection_or_open_step_changed", "connection_changed_since_the_read", "target_was_replaced_since_the_read",
                "modulator_was_replaced_or_the_project_changed_since_the_read"):
        plan["stale_confirmation"] = code
    if reply.get("host_result_meaning"):
        text = f"Cubase does not allow this connection: {reply['host_result_meaning']}."
        if reply["host_result_meaning"] == EXISTS:
            text += " The connection is there: change it with op='set'."
        if reply["host_result_meaning"] == ONLY_HERE:
            text += " Cubase rejected this source and destination. Use a modulator on the target channel or its instrument Stack."
    else:
        text = f"{REFUSED[code.partition('(')[0]]} ({code.partition('(')[0]})." if code.partition("(")[0] in REFUSED else f"{op}: {code}."
    raise BridgeError(text + " Nothing was written by this request.", outcome="not_submitted", request_id=reply.get("id"))


def _published_after(s, plan, op, reply):
    """Only read. Accept one complete, fresh observation with both original endpoints.
    Older bridges need a full matching table. New bridges also report one connection's
    native tokens. Concurrent, unrelated work then need not fail this action.
    """
    from . import host16_outcomes
    proof = reply.get("receipt")
    if (reply.get("ok") is not False or reply.get("submitted") is not True or reply.get("executed") is not True
            or reply.get("outcome") != "submitted_result_unconfirmed" or host16_outcomes.uncertain(reply)
            or reply.get("writes_performed") != 1 or reply.get("automatic_retry") is not False
            or not isinstance(proof, dict) or proof.get("operation") != op or type(reply.get("id")) is not int):
        return None
    late = reply.get("error") == "new_modulation_connection_not_observed"
    if late:
        if (op != "add_modulation_routing" or plan["token"] != "none" or proof.get("host_result") != 6
                or proof.get("update_sent") is not False or proof.get("connection_submitted") is not True
                or proof.get("update_not_sent_because") != reply["error"] or proof.get("connection_absent_before") is not True
                or proof.get("connection_after") != "none" or proof.get("awaiting_publication") is not True):
            return None
    elif reply.get("error") != "routings_after_the_call_are_not_the_requested_ones" or proof.get("update_sent") is False:
        return None
    if op == "add_modulation_routing" and (plan["token"] != "none" or proof.get("host_result", 6) != 6):
        return None
    prior = proof.get("routings_token_before")
    expected = (proof.get("routings_expected"), proof.get("routings_alternate"))
    def token(v):
        return isinstance(v, str) and re.fullmatch("[0-9a-f]{16}", v)
    try:
        project = s.project
        if (reply.get("pid") != project.pid or reply.get("thread") != project.thread
                or reply.get("build_id") not in (None, project.build_id)
                or reply.get("active_root") not in (None, project.root)):
            return None
        full = (proof.get("immediate_store") == "before" and proof.get("root_before") == project.root
                and all(token(v) for v in (prior, *expected)) and prior not in expected
                and prior == proof.get("routings_token_after"))
        before = proof.get("scope_prior")
        goals = (proof.get("scope_expected"), proof.get("scope_alternate"))
        empty = "0" * 16
        scoped = (proof.get("scope_root") == project.root and all(token(v) for v in (before, *goals))
                  and before not in goals and (empty in goals) == (op == "remove_modulation_routing")
                  and ((proof.get("target_still_prior") is True and proof.get("connection_after") == ("none" if before == empty else before))
                       or (proof.get("target_already_expected") is True and
                           (empty if proof.get("connection_after") == "none" else proof.get("connection_after")) in goals)))
        if not (full or scoped) or (late and not full):
            return None
        # Use distinct mailbox dispatches. No sleeping or forced publication on the UI thread.
        reads = {reply["id"]}
        for _ in range(3):
            try:
                view = _store(s)
            except OSError:
                continue  # one lost *read*. No retry of the edit, a refusal, modal or invalid observation
            if (view.get("read_only") is not True or view.get("source") != "memory_modulators_service_published_record"
                    or view.get("pid") != project.pid or view.get("thread") != project.thread
                    or view.get("active_root") != project.root or view.get("build_id") != project.build_id
                    or type(view.get("id")) is not int or view["id"] in reads):
                return None
            reads.add(view["id"])
            _observe_prefix(s, plan, view)
            if f":source_at={_at(view, plan['device'])}:target_at={_at(view, plan['end'][0])}" != plan["at"]:
                return None
            link = _find(view, plan)
            observed = (link or {}).get("connection") if link is not None else empty
            if link is not None and (not token(observed) or observed == empty or type(link.get("active")) is not bool
                                     or type(link.get("depth")) not in (float, int) or type(link.get("polarity_raw")) is not int):
                return None
            if full and view["routings_token"] == prior:
                if late and link is not None:
                    return None
                continue
            if late:
                if link is None:
                    continue
                # Use this exact connection's token, including the host's own initial settings.
                return view
            if scoped and observed == before and proof.get("target_still_prior") is True:
                continue
            if (not full or view["routings_token"] not in expected) and (not scoped or observed not in goals):
                return None
            if scoped and observed not in goals:
                return None
            if (link is None) != (op == "remove_modulation_routing"):
                return None
            return view
    except (BridgeError, ModalDialogUp, OSError, ValueError, AttributeError, KeyError, TypeError):
        return None
    return None


def _add_goal(ask):
    wanted = {k: v for k in ("depth", "polarity", "active") if (v := getattr(ask, k)) is not None}
    wanted.setdefault("active", True)  # Native Add requests on by default. No default polarity is imposed.
    return wanted


def _add_diff(wanted, state):
    import math
    def matches(key, value):
        seen = state.get(key)
        if key == "depth":
            return type(seen) in (float, int) and math.isclose(seen, value, rel_tol=1.2e-7, abs_tol=1e-12)
        return seen is value if key == "active" else seen == value
    return [k for k, v in wanted.items() if not matches(k, v)]


def _pending_settings(plan, reply, view, row, request, calls):
    """Return True only when there is a still-unsent configuration we may finish."""
    initial = _find(view, plan)
    state, ask, proof = _state(initial), plan["item"], reply["receipt"]
    wanted = _add_goal(ask)
    row.update(connection_submitted=True, first_published=state, update_sent=False)
    request["connection_submitted"] = True
    if not _add_diff(wanted, state):
        row["settings_source"] = "first_publication"
        return False
    row["requested"] = wanted
    handle = proof.get("finish_add")
    if not handle or handle != f"{reply['id']:016x}" or plan.get("on") is None:
        return False
    # The bridge compares original request, open step, both places, both keys
    # and the actual token again. Never retry either call.
    calls.append(("set_modulation_routing", calls[0][1] + ":finish_add=" + handle))
    return True


def _peer_routes393(plan, before, after):
    """Counts at this edit, never a claim about a future history action.
    Ownership comes from each endpoint's current mixer place. Multiple slots
    on the same channel can be affected by the same MixConsole action.
    """
    owner, target = plan.get("channel_id"), plan.get("on")
    if not isinstance(owner, str) or not owner or not target:
        return None
    channel = owner.rpartition(".")[2]

    def observed(view):
        total, sibling, peers = 0, 0, set()
        for link in view["routings"]:
            source, dest = link["source"], link["target"]
            src, dst = source.get("place"), dest.get("place")
            if not isinstance(src, dict) or src.get("section") != "modulator" or src.get("track_id") != channel:
                continue
            total += 1
            if not isinstance(dst, dict) or not dst.get("track_id") or dst["track_id"] == target:
                continue
            if (type(src.get("slot")) is not int or not src.get("at") or not dst.get("at")
                    or not link.get("connection") or link.get("config_reason")):
                return None
            key = (_address(source), src["at"], _address(dest), dst["at"], link["connection"])
            if key in peers:
                return None
            peers.add(key)
            sibling += src.get("slot") != plan["item"].slot
        return total, sibling, peers

    try:
        first = observed(before)
        if first is None or not first[2]:
            return None
        total, sibling, peers = first
        current = observed(after)
        return {"source_channel_before": total, "to_other_channels_before": len(peers),
                "of_those_from_other_slots": sibling,
                "of_those_still_connected_at_readback": len(peers & current[2]) if current is not None else None}
    except (AttributeError, KeyError, TypeError):
        return None    # old or incomplete optional inventory cannot change a confirmed result


def _apply(s, plan, checkpoint, joins=None) -> dict:
    if plan.get("gone"):
        return {"edit_index": plan["index"], "channel_id": plan["channel_id"], "field": "modulation", "slot": plan["item"].slot, "op": "remove",
                "target": {k: v for k, v in plan["target"].items() if k not in ("device", "tag")}, "status": "no_change", "before": None, "after": None,
                "note": plan["gone"]}
    try:
        store = _edit_store(s)
    except OSError as exc:
        # This request is a read before the first call of this row, not a dispatch failure.
        raise BridgeError(f"Could not read the current modulation connections: {exc}",
                          outcome="not_submitted") from exc
    _observe_prefix(s, plan, store)
    link = _find(store, plan)
    m = plan["item"]
    _check_edit(plan, store, link)
    before = _state(link)
    want = plan["target"]
    target = plan["end"]
    row = {"edit_index": plan["index"], "channel_id": plan["channel_id"], "field": "modulation", "slot": m.slot, "op": m.op,
           "target": {k: v for k, v in (want or {}).items() if k not in ("device", "tag")} or
                     {"device_id": target[0], "parameter_tag": target[1]}, "before": before}
    calls, unsent = _calls(plan, store, link), None
    token, requests = "none" if link is None else link.get("connection"), []
    if token != "none" and not re.fullmatch("[0-9a-f]{16}", str(token)):
        raise _no("This bridge does not identify a single modulation connection.")
    def stopped(n, exc, unknown=None):
        if row.get("first_published") and n:
            if unknown:
                row.update(update_sent=None, undo_unavailable="A settings write was dispatched and has no confirmed result.")
            elif plan.get("stale_confirmation"):
                row["undo_unavailable"] = "Cubase kept a later edit to this connection or its endpoints."
        return _Partial(row, requests, exc, unknown, [name for name, _ in calls[n + bool(unknown):]])
    publication = None
    for n, (op, values) in enumerate(calls):
        try:
            if checkpoint is not None:
                checkpoint()
            more = ":continue=1" if plan["on"] is not None and joins == plan["on"] else ""     # the same call, the same target channel: one step
            try:
                reply = _send(s, op, plan, token, values + more, checkpoint)
                if op == "add_modulation_routing":
                    proof = reply["receipt"] if isinstance(reply.get("receipt"), dict) else reply
                    code = proof.get("host_result", reply.get("host_result"))
                    if code is not None and code != 6 and reply.get("submitted") is True:  # mcalls::kAllowed
                        why = proof.get("host_result_meaning") or reply.get("host_result_meaning") or "not allowed"
                        row.update(submitted=True, host_result=code, host_result_meaning=why)
                        raise BridgeError(f"Add was submitted, but Cubase returned {why} ({code}). "
                                          "The connection cannot be attributed to this request. Do not replay. "
                                          "Read mixer_read(fields=['modulators']) before editing it.",
                                          outcome="unknown", request_id=reply.get("id"))
            except OSError as exc:
                # Publication is unknown. Never infer not_submitted for an exchange interrupted by the OS.
                raise BridgeError(f"{op}: {exc}. Do not replay the edit.", outcome="unknown",
                                  request_id=getattr(exc, "request_id", None)) from exc
            if ":finish_add=" in values:
                finish_proof = reply.get("receipt")
                if (not isinstance(finish_proof, dict) or finish_proof.get("joined_open_step") is not True
                        or finish_proof.get("finishes_add") != f"{requests[0]['request_id']:016x}"
                        or finish_proof.get("operation") != op or reply.get("submitted") is not True
                        or reply.get("executed") is not True or reply.get("writes_performed") != 1):
                    raise BridgeError("The confirmation of the settings could not be tied to the new connection. Do not repeat Add or the settings.",
                                      outcome="unknown", request_id=reply.get("id"))
            publication = _published_after(s, plan, op, reply) if reply.get("ok") is not True else None
            if publication is None and (reply.get("ok") is not True or reply.get("outcome") not in ("applied", "no_change")):
                half = reply.get("receipt") if isinstance(reply.get("receipt"), dict) else {}
                made = " The connecting itself was sent; the requested depth, polarity and on/off were not." if half.get("connection_submitted") is True and half.get("update_sent") is False else ""
                raise BridgeError(f"{op}: {reply.get('error') or 'no confirmation'}.{made} Do not replay; read the modulators again.",
                                  outcome="unknown", request_id=reply.get("id"))
        except (BridgeError, ModalDialogUp, ValueError) as exc:
            unknown = {"operation": op, "request_id": getattr(exc, "request_id", None)} if getattr(exc, "outcome", None) == "unknown" else None
            raise stopped(n, exc, unknown) from exc
        except _Stopped as exc:         # cancelled: the mailbox asks before it publishes a request, so this one was not sent
            raise stopped(n, exc) from exc
        receipt = reply.get("receipt") or reply
        token = receipt.get("connection_after")
        if receipt.get("update_sent") is False:
            unsent = receipt.get("update_not_sent_because") or "no reason given"
        joins = plan["on"] if publication is not None or reply["outcome"] == "applied" else joins
        request = {"operation": op, "request_id": reply.get("id")}
        if publication is not None:
            token = (_find(publication, plan) or {}).get("connection")
            request.update(confirmed_by="published_routings", read_request_id=publication["id"])
        requests.append(request)
        if "joined_open_step" in receipt:
            request["joined_open_step"] = receipt["joined_open_step"]
        if publication is not None and op == "add_modulation_routing" and receipt.get("awaiting_publication") is True:
            plan["confirmed"] = token
            more_settings = _pending_settings(plan, reply, publication, row, request, calls)
            unsent = None
            if not more_settings and row.get("requested"):
                row["after"] = row["first_published"]
                reason = "The connection is present. The requested settings were not sent. The new connection could not be tied to this Add's open MixConsole step. Read the current value and use op='set' if needed."
                row["unfinished_operation"] = "set_modulation_routing"
                raise _Partial(row, requests, BridgeError(reason, outcome="not_submitted"), unsent=["set_modulation_routing"])
        if ":finish_add=" in values:
            row.update(update_sent=True, settings_source="continued_original_add")
            request["finishes_add_request_id"] = requests[0]["request_id"]
    if not calls:
        return {**row, "status": "no_change", "after": before}
    done = {**row, "status": "applied", "requests": requests, "target_channel": (want or {}).get("channel_id")}
    plan["confirmed"] = token if m.op != "remove" else "none"
    if m.op == "add" and unsent:
        done.update(connection_submitted=True, update_sent=False)
    if m.op == "add" and publication is None and receipt.get("depth_kept") is not None and not unsent:
        import math
        kept = receipt["depth_kept"]
        done["depth_kept"] = kept
        if type(kept) not in (float, int) or not math.isclose(kept, m.depth, rel_tol=1.2e-7, abs_tol=1e-12):
            done["undo_unavailable"] = "Cubase reported a different depth. A host limit or a later edit is possible."
    if m.op == "add" and before is not None:
        done["undo_unavailable"] = "This connection already existed before Add. A removal could erase an earlier edit."
    try:
        view = publication if publication is not None else _store(s)
        if (view.get("active_root") not in (None, s.project.root)
                or (getattr(s.project, "build_id", None) and view.get("build_id") not in (None, s.project.build_id))):
            reason = "The follow-up read belongs to a different project or bridge."
            return {**done, "after": None, "after_unread": reason, "undo_unavailable": reason}
        if publication is None:
            _observe_prefix(s, plan, view)
        now = _find(view, plan)
    except (BridgeError, ModalDialogUp, OSError, ValueError) as exc:       # the bridge read the store in the tick of the change and confirmed it; only this second look is missing
        if m.op == "add" and unsent:
            done.setdefault("undo_unavailable", "The new configuration has not been independently observed yet.")
        return {**done, "after": None, "after_unread": str(exc).removesuffix(" Nothing was written.") or type(exc).__name__}
    # The native action was confirmed. Its inverse is a separate edit by slot
    # and parameter, so it can otherwise address a replacement in the same slot.
    if publication is None:
        try:
            at = f":source_at={_at(view, plan['device'])}:target_at={_at(view, plan['end'][0])}"
        except BridgeError:
            at = None
        if reason := _inverse_issue(plan, at, now):
            done["undo_unavailable"] = reason
    if (now is None) != (m.op == "remove"):
        return {**done, "after": _state(now), "note": "Cubase confirmed this change, but the look after it shows " + (
            "no such connection" if now is None else "the connection again") + ": it was changed once more in the meantime."}
    row = {**done, "after": _state(now)}
    if m.op == "set" and calls[0][0] == "set_modulation_routing":
        if peers := _peer_routes393(plan, store, view):
            row["route_counts"] = peers
    if m.op == "add" and now is not None and not unsent:
        # Retain the actual stored depth. Float32 rounding is ordinary. A
        # materially different state may instead be a later edit/host limit.
        if _add_diff(_add_goal(m), row["after"]):
            row.setdefault("undo_unavailable", "The observed configuration differs from the request. A host adjustment or a later edit is possible. The observed settings were kept.")
    if unsent and now is not None:      # connected, but the second call was not made: nothing Cubase refused or changed
        asked = _add_diff(_add_goal(m), row["after"])
        row["update_sent"] = False
        row["settings_source"] = "observed_after_connection"
        row["note"] = f"Observed depth {now.get('depth')}. Settings were not sent ({unsent}). " + (
            "Use op='set' to change " + " and ".join(asked) + "." if asked else "The observed settings match the request.")
    elif row.get("undo_unavailable"):
        row["note"] = row["undo_unavailable"]
    elif m.depth is not None and now is not None and now.get("depth") != m.depth:
        row["note"] = f"Cubase kept depth {now.get('depth')} instead of {m.depth}."
    more, old = [row["note"]] if "note" in row else [], (before or {}).get("depth")
    if m.op == "set" and m.depth is not None and type(old) in (int, float) and old * m.depth < 0:
        more.append(f"The sign changed (was {old}): the movement is inverted now.")
    if m.op == "add" and (there := _others(s, store, plan)):
        row["also_moves"] = there
    return {**row, "note": " ".join(more)} if more else row


class _Partial(Exception):
    """One edit that did not finish: its confirmed requests, the one whose result is unknown, and those never sent."""
    def __init__(self, row, requests, cause, unknown=None, unsent=()):
        super().__init__(str(cause))
        self.row, self.requests, self.cause, self.unknown, self.unsent = row, requests, cause, unknown, list(unsent)


class _Stopped(Exception):
    """The caller cancelled. `cause` is the original signal, which may not be an Exception."""
    def __init__(self, cause):
        super().__init__("The call was cancelled")
        self.cause = cause


def _checked(checkpoint):
    if checkpoint is None:
        return None
    def run():
        try:
            checkpoint()
        except (BridgeError, ValueError):
            raise
        except BaseException as exc:
            raise _Stopped(exc) from exc
    return run


def _done(requests) -> set:
    """The fields that confirmed requests have set."""
    names = {r["operation"] for r in requests}
    return ({"depth", "polarity"} if "set_modulation_routing" in names else set()) | ({"active"} if "set_modulation_routing_active" in names else set())


def _undo(out, inverse, uncovered, mixer_note, channels=()) -> None:
    """`undo` of a call with modulation is always an object of the same shape."""
    if isinstance(out.get("undo"), dict) and out["undo"].get("reason") == "no_verified_inverse":
        mixer_note = out.get("undo_note") or mixer_note
    if not inverse and not uncovered:
        if out.get("undo"):
            out["undo"] = {"edits": [], "note": "undo.edits holds modulation only, and none was changed.", "mixer": mixer_note}
        return
    note = ("undo.edits covers the modulation part only. " if out.get("undo") else "") + (
        "It covers the confirmed changes only; not_covered says which edits it leaves out and why. " if uncovered else "") + (
        UNDO if inverse else "There is no edit to send for a way back.")
    waited = getattr(current_tool_writes(), "step_wait", None)
    steps = {"expected": len(channels), "basis": "code_reading", "note": STEPS}
    if waited and waited["still_open"] is not False:
        steps.update(expected=None, reason="An earlier modulation change was still open in Cubase when this was sent, so the two may share a step." if waited["still_open"] else
                     "Whether an earlier modulation change was still open in Cubase could not be read, so the two may share a step.")
    out["undo"] = {"edits": inverse, **({"not_covered": uncovered} if uncovered else {}), "note": note, **({"mixer": mixer_note} if out.get("undo") else {}),
                   **({"mixconsole_steps": steps} if channels else {})}


def _refuse_closed(s, edits, original) -> None:
    """The status of the bridge answers this without a request; only a bridge that does not say is asked. The first error is never lost."""
    state = R.modulation_parts((getattr(s.only, "status", None) or {}).get("read_chain") or {})[1]
    verbs = dict.fromkeys(v for e in edits if e.modulation is not None for v in (
        *([e.modulation.op] if e.modulation.op != "set" or e.modulation.depth is not None or e.modulation.polarity else []),
        *(["active"] if e.modulation.op == "set" and e.modulation.active is not None else [])))
    ops = {v: "set_modulation_routing_active" if v == "active" else f"{v}_modulation_routing" for v in verbs}
    shut, report = [op for v, op in ops.items() if state[v] == "not_opened_yet"], {}
    if not shut and any(state[v] == "unknown" for v in verbs):
        try:
            report = s.real.call("inspect_modulation_write_targets")
        except BridgeError:
            return
        if not isinstance(report, dict) or report.get("ok") is not True:
            return
        shut = [row["op"] for row in report.get("rows") or () if isinstance(row, dict) and row.get("callable") is False and row.get("op") in ops.values()]
    if shut:
        closed = s.ladder.refuse_reply(f"mixer_edit ({shut[0]})", {"ok": False, "id": report.get("id"), "error": CLOSED})
        closed.args = (f"{closed} Also, before that: {original}",)
        raise s.refused(shut[0], closed, True) from original


def preview461(s, edits, checkpoint=None):
    """No write route. Ask Cubase about each new connection in isolation; show exact existing targets for edits."""
    from . import host16_mixer as M, host16_outcomes as outcomes
    if not edits or any(e.modulation is None or
                        set(e.model_dump(exclude_none=True,exclude_defaults=True)) - {"channel","modulation"}
                        for e in edits):
        raise ValueError("To preview modulation, send only channel and modulation in each edit.")
    mixer = M.Mixer(s)
    store = _edit_store(s)
    rows = []
    for i,e in enumerate(edits):
        if checkpoint is not None:
            checkpoint()
        try:
            p = _plan(s,mixer,store,i,e)
        except (BridgeError,ValueError) as exc:
            if isinstance(exc,BridgeError) and getattr(exc,"outcome",None)!="not_submitted":
                raise
            rows.append(dict(index=i,status="unresolved",detail=str(exc)))
            continue
        m = p["item"]
        t = p.get("target") or {}
        row = {"index":i,"op":m.op,"channel_id":p["channel_id"],"slot":m.slot,
               "target":{k:t[k] for k in ("channel_id","parameter_id","parameter","plugin_id") if k in t}}
        rows.append(row)
        old = _find(store,p)
        if old is not None:
            row["current"] = _state(old)
        if m.op!="add":
            row.update(status="resolved" if p["calls"] else "unchanged",checked_by_cubase=False)
            continue
        # The .174 test branch asks the modulation service if the endpoint pair is eligible.
        # It never calls Add with test=false and does not validate follow-on depth or polarity.
        wire = (f"add_modulation_routing:source={p['device']}.{p['source_tag']}"
                f":target={p['end'][0]}.{p['end'][1]}:expected_connection={p['token']}"
                f"{p['at']}:depth={m.depth!r}:test_only=1")
        r = s.native(wire, writes=False, checkpoint=checkpoint)
        if (not isinstance(r,dict) or C.executed(r) or outcomes.uncertain(r)
                or any(r.get(k) for k in ("receipt_pending","pending_receipt","pending_batch",
                                              "result_unknown","changed","project_touched","active_project_changed"))
                or r.get("submitted") is not False or r.get("executed") is not False
                or r.get("writes_performed") != 0 or r.get("submit_count") != 0):
            raise BridgeError("Modulation check did not confirm zero submissions. Do not replay.",
                              outcome="unknown", request_id=r.get("id") if isinstance(r,dict) else None)
        row["request_id"] = r.get("id")
        accepted = (r.get("ok") is True and r.get("outcome")=="allowed_by_cubase"
                    and r.get("host_result")==6 and r.get("host_result_meaning")=="allowed")
        denied = (r.get("ok") is False and r.get("outcome")=="refused_by_cubase"
                  and type(r.get("host_result")) is int and r["host_result"] in range(6))
        if not (accepted or denied):
            raise _no(f"Edit {i}: {r.get('error') or 'Cubase did not answer the connection check'}.",
                      request_id=r.get("id"))
        reason = r.get("host_result_meaning")
        row.update(status="allowed" if accepted else "refused",checked_by_cubase=True,
                   reason=reason,output=m.output if m.output is not None else p["source_tag"]-KEY_BIAS)
        if reason==EXISTS:
            row["hint"]="Use op='set' to edit the existing connection."
        elif reason==ONLY_HERE:
            row["hint"]="Use the destination channel's modulator or its parent Stack."
    return {"status":"preview","preview":True,"project_id":s.project.id,"submitted":False,
            "writes_performed":0,"edits":rows,
            "scope":"Add checks each source and target in the current project, independently. Set/remove show current links. Depth, later batch edits and resulting sound are not predicted."}


def edit(s, edits, priority_answer, checkpoint=None, mixer=None) -> dict:
    from . import host16_mixer as M
    mixer = mixer or M.Mixer(s)
    store = _edit_store(s)
    try:
        plans, at = [], None
        for at, item in enumerate(edits):
            if item.modulation is not None:
                plans.append(_plan(s, mixer, store, at, item))
    except (BridgeError, ValueError) as exc:
        if len(edits) > 1:
            _numbered(exc, at)
        _refuse_closed(s, edits, exc)   # a bridge that cannot connect says that first, and then what this address lacks
        raise
    seen = {}
    for p in plans:
        # one edit per connection; two that do not name their target are the same connection of the same slot
        key = (p["device"], p["source_tag"], *p["end"])
        if key in seen:
            raise ValueError(f"Edits {seen[key]} and {p['index']} address the same connection. Nothing was written.")
        seen[key] = p["index"]
    leaves = {p["pin"] for p in plans if p["item"].op == "remove" and "pin" in p}      # what the end of this call no longer has
    for p in plans:
        p["leaves"] = leaves
    # one Cubase step per target channel: the edits of a channel follow each other, in the order they were given
    order = list(dict.fromkeys(p["on"] for p in plans))
    plans.sort(key=lambda p: order.index(p["on"]))
    plain = any(M._steps(e) for e in edits)
    if plain or len([op for p in plans for op in p["calls"]]) > 1:
        _ask_first(s, plans, checkpoint)
    out = {"status": "no_change", "changed": [], "unchanged": []}
    if plain:
        out = M.mixer_edit(s, edits, priority_answer, checkpoint, mixer=mixer)       # all edits: its numbers are the caller's
        if out.get("status") not in ("applied", "no_change"):
            _undo(out, [], [], M.UNDO_NOTE)
            return {**out, "modulation_not_attempted": sorted(p["index"] for p in plans)}
    rows, inverse, uncovered, joins, changed = [], [], [], None, set()
    checkpoint = _checked(checkpoint)
    pending = []
    def back(plan, before, fields=None):
        edit = _inverse(plan, before or {}, fields)
        if edit is None:
            uncovered.append({"edit_index": plan["index"], "reason": _nameless(plan)})
        else:
            inverse.insert(0, edit)
            if gap := _unread(plan, before or {}):
                uncovered.append({"edit_index": plan["index"], "reason": gap})
    for n, plan in enumerate(plans):
        if pending:
            plan["_prefix"] = pending
        try:
            row = _apply(s, plan, checkpoint, joins)
        except (BridgeError, ModalDialogUp, ValueError, _Partial) as exc:
            half = exc if isinstance(exc, _Partial) else None
            cause = half.cause if half else exc
            unowned_add = half is not None and "host_result" in half.row
            if out["status"] != "applied" and not out.get("submitted") and not (half and half.requests) and not unowned_add:      # nothing of this call is confirmed: the error itself says what is known
                raise cause.cause if isinstance(cause, _Stopped) else _numbered(cause, plan["index"]) if len(edits) > 1 else cause
            if isinstance(cause, _Stopped):
                out["cancelled"] = True
            out.update(status="incomplete", **{k: v for k, v in M._partial_failure(cause).items() if k != "status"})
            out.update(failed_edit_index=plan["index"], failed_outcome=out.pop("outcome"), do_not_replay=True,
                       not_attempted=[{"edit_index": p["index"], "field": "modulation"} for p in plans[n + 1:]])
            out["error"] = out["error"].removesuffix(" Nothing was written.").removesuffix(" Nothing was written by this request.").removesuffix(".") + (
                ". The result of this edit is unknown; the edits before it are confirmed." if half and half.unknown else
                ". This edit was not finished; what is confirmed was left in place.")
            if unowned_add:
                out.update(error=str(cause), submitted=True, automatic_retry_allowed=False)
            if half:
                out["failed_edit"] = {**half.row, "requests": half.requests, "unknown": half.unknown, "not_sent": half.unsent}
                if half.requests:
                    changed.add(plan["on"])
                    if plan.get("stale_confirmation"):
                        out["failed_edit"]["undo_unavailable"] = "The next step reported " + plan["stale_confirmation"] + "."
                    pending.append((plan, out["failed_edit"], _done(half.requests)))
                if half.unknown:
                    uncovered.append({"edit_index": plan["index"], "reason": "Its result is unknown. Read the modulators before you do anything about it."})
            break
        finally:
            plan.pop("_prefix", None)
        rows.append(row)
        if row["status"] == "applied":
            out["status"], joins = "applied", plan["on"]
            changed.add(plan["on"])
            pending.append((plan, row, None))
    for plan, row, fields in pending:
        if row.get("undo_unavailable"):
            uncovered.append({"edit_index": plan["index"], "reason": row["undo_unavailable"]})
        else:
            back(plan, row["before"], fields)
    out["modulation"] = rows
    _undo(out, inverse, uncovered, M.UNDO_NOTE, () if None in changed else changed)
    steps = (out.get("undo") or {}).get("mixconsole_steps")
    if steps and any(r.get("joined_open_step") is False for e in rows + [out.get("failed_edit", {})] for r in e.get("requests", ())):
        steps.update(expected=None, reason="Cubase did not join an earlier step. The native history determines the step count.")     # an unplaced target: the count is not known
    return out
