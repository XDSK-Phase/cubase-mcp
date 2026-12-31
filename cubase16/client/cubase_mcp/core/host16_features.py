"""R20-C: what Cubase 16 reads add to existing tools' answers: channel values, modulators, Instrument Stacks, lyrics.

Every function adds to a reply the 15-shaped read (host16_reads) already made; a fact the bridge does not confirm stays
null and is named once. Nothing here writes.
"""
from __future__ import annotations

from collections import Counter, defaultdict

from . import host16_reads as R
from .mailbox import BridgeError

MODULATORS, ROUTINGS = "inspect_track_modulators", "inspect_modulation_routings"
STACK_UNCONFIRMED = "stack_facts_unconfirmed"


def serves_values(only) -> bool:
    """Access to the legacy memory GET. Census cells are independent of the write ladder."""
    return ((only.status.get("read_chain") or {}).get("mixer_write") or {}).get("compiled") is True


def fill_values(session, only, project_id: str, state: dict, fields=None, one_channel: bool = False,
                *, frame=None, project=None) -> None:
    from .host16_mixer_cells import fill_values as project_values
    project_values(session, only, project_id, state, fields, one_channel,
                   frame=frame, project=project, get_enabled=serves_values(only))


# ---- modulators (Cubase 16)
def _confirmed(packet, field):
    """Older, non-audit replies had no per-field flags. An explicit veto beats even a populated field."""
    fields = packet.get("field_confirmations", {})
    return isinstance(fields, dict) and fields.get(field, True) is True


def _device(row):
    value = row.get("device_id")
    return str(value) if type(value) in (str, int) and str(value).strip() else None


# Cubase's own numbers of the channel controls that can be modulated, by the name the other tools use for them.
CONTROLS = {("channel", 0x401): "volume", ("channel", 0x403): "mute", ("panner", 0x1069): "pan", ("send", 0x1001): "level",
            ("send", 0x1000): "on"}
_KINDS = ("insert", "instrument", "strip", "modulator")


def plugin_id_of(here, project_id):
    """The plugin_id every plug-in tool takes, from a place the bridge names; None when the plug-in has no controller."""
    if here.get("section") == "modulator" and (type(here.get("slot")) is not int or not 0 <= here["slot"] < 16):
        return None
    tokens = [here.get(k) for k in ("node_identity_token", "controller_identity_token")]
    if not here.get("track_id") or here.get("section") not in _KINDS or type(here.get("slot")) is not int or not all(
            isinstance(t, str) and R._HEX.fullmatch(t) for t in tokens):
        return None
    return ".".join([project_id, here["track_id"], here["section"], str(here["slot"]), *tokens])


def _class_of_modulator(raw, packet):
    import re
    cid = raw.get("class_id")
    if (isinstance(cid, str) and re.fullmatch("[a-fA-F0-9]{32}", cid) and cid != "0" * 32
            and _confirmed(packet, "slot_plugin_node") and _confirmed(packet, "class_id")):
        return cid.upper()
    return None


def _label_modulators(rows, served):
    """Resolve blank names via the verified device class, at most one local table per read. No new bridge calls."""
    missing = defaultdict(list)

    def consider(obj):
        name = obj.get("plugin_name")
        if not isinstance(name, str) or not name.strip():
            obj["plugin_name"] = None
            if obj.get("class_id"):
                missing[obj["class_id"]].append(obj)

    for row in rows:
        for slot in (row.get("modulators") or {}).get("slots") or ():
            consider(slot)
            for link in slot.get("routings") or ():
                for endpoint in (link["source"], link["target"]):
                    if endpoint.get("section") == "modulator":
                        if not served:
                            endpoint.pop("plugin_id", None)
                        consider(endpoint)
    if not missing:
        return
    from xml.etree import ElementTree
    from .plugins import modulator_list
    choices = defaultdict(set)
    try:
        listed = modulator_list()
        for name, cid in listed:
            if cid.upper() in missing and name.strip():
                choices[cid.upper()].add(name.strip())
    except (OSError, ElementTree.ParseError, LookupError, ValueError):
        return
    for cid, names in choices.items():
        if len(names) == 1:
            for obj in missing[cid]:
                obj.update(plugin_name=next(iter(names)), plugin_name_source=getattr(listed, "source", "cubase_module_list") + ".class_id")


def _endpoint(node, project_id, names, packet=None):
    place = node.get("place")
    here = place if isinstance(place, dict) else {}
    track = here.get("track_id")
    out = {"device_id": node.get("device_id"), "parameter_tag": node.get("param_tag"),
           "channel_id": f"{project_id}.{track}" if track else None,
           **{k: here[k] for k in ("section", "slot", "plugin_name") if k in here and (names or k != "plugin_name")}}
    if out.get("plugin_name") == "":
        out["plugin_name"] = None
    if packet is not None and here.get("section") == "modulator":
        if cid := _class_of_modulator(here, packet):
            out["class_id"] = cid
    if pid := plugin_id_of(here, project_id):
        out["plugin_id"] = pid
    if "parameter_id" in node:
        out["parameter_id"] = node["parameter_id"]
        if node.get("parameter_id_why"):
            out["parameter_id_why"] = node["parameter_id_why"]
    elif here.get("section") in ("channel", "panner", "send"):
        word = CONTROLS.get((here["section"], node.get("param_tag")))
        # the word mixer_edit takes for it
        out["parameter"] = {"level": f"send{here['slot'] + 1}", "on": f"send{here['slot'] + 1}_on"}.get(word, word) if type(here.get("slot")) is int else word
    return out


def name_targets(state, read) -> None:
    """The title of every plug-in target, one read per plug-in. `read(plugin_id, ids)` -> its parameter rows. A title that cannot be
    read never costs the routing itself."""
    wanted = defaultdict(list)
    for channel in state.get("channels") or ():
        for slot in (channel.get("modulators") or {}).get("slots") or ():
            for link in slot.get("routings") or ():
                target = link["target"]
                if target.get("plugin_id") and type(target.get("parameter_id")) is int:
                    wanted[target["plugin_id"]].append(target)
            if slot.get("plugin_id") and len(slot.get("outputs") or ()) > 1:       # only then a caller has to choose
                wanted[slot["plugin_id"]].extend(slot["outputs"])
    for plugin_id, targets in wanted.items():
        try:
            number = lambda t: t["output"] if "output" in t else t["parameter_id"]
            rows = {r["parameter_id"]: r["title"] for r in read(plugin_id, sorted({number(t) for t in targets}))}
            why = "parameter_not_listed_by_the_plugin"
        except (BridgeError, ValueError, KeyError, TypeError) as exc:
            rows, why = {}, str(exc)
        for target in targets:
            key = "title" if "output" in target else "parameter_title"
            target[key] = rows.get(number(target))
            if target[key] is None:
                target[key + "_why"] = why


def _route_index(packet, project_id, reasons):
    """The store is session-wide. Only return rows through the requested channel's modulator slot."""
    links = packet.get("routings")
    if not isinstance(links, list) or not _confirmed(packet, "connection_store"):
        if packet:
            reasons.add(str(packet.get("unavailable_reason") or "modulation routing store unconfirmed"))
        return None
    if (packet.get("two_walks_identical") is False or packet.get("routing_count", len(links)) != len(links)
            or not _confirmed(packet, "device_id") or packet.get("mixer_census_error")):
        reasons.add(str(packet.get("mixer_census_error") or "routing census inconsistent or unconfirmed"))
        return None
    routes = defaultdict(list)
    for link in links:
        source = link.get("source") if isinstance(link, dict) else None
        target = link.get("target") if isinstance(link, dict) else None
        if not isinstance(source, dict) or _device(source) is None or not isinstance(target, dict):
            reasons.add("incomplete modulation endpoints")
            return None  # an unidentified source could otherwise turn a missing connection into an empty list
        names = _confirmed(packet, "plugin_name")
        routes[_device(source)].append({
            "source": _endpoint(source, project_id, names, packet), "target": _endpoint(target, project_id, names, packet),
            "depth": link.get("depth"), "active": link.get("active"),
            "polarity": link.get("polarity") if _confirmed(packet, "polarity_encoding") else None,
            **{k: link[k] for k in ("polarity_raw", "config_reason") if k in link},
            **({"source_place_known": isinstance(source["place"], dict)} if "place" in source else {})})
    return routes


def _route_conflict(links, channel, slot, outgoing, instance=None, cid=None):
    if outgoing is not None and outgoing != len(links):
        return "outgoing count changed between inventory and routing reads"
    for link in links:
        if "source_place_known" not in link:
            continue  # legacy store, device join only
        source = link["source"]
        if (source["channel_id"] != channel or source.get("section") != "modulator"
                or source.get("slot") != slot or slot is None):
            return "routing source location is unknown or differs from the modulator slot"
        if ((instance and source.get("plugin_id") and instance != source["plugin_id"])
                or (cid and source.get("class_id") and cid != source["class_id"])):
            return "modulator instance changed between inventory and routing reads"
    return None


NO_MODULATORS = "no_modulators_folder_on_channel_role"       # outputs, inputs, VCAs: read, and there is nothing to list
NO_MODULATORS_NOTE = "This kind of channel has no modulator slots."


def modulator_list_gap(found: dict) -> tuple[bool, str | None]:
    """(the slot rows can be read, why the list is not known to be complete)."""
    why = str(found.get("error") or "modulator inventory incomplete")
    if found.get("available") is False or not isinstance(found.get("slots"), list):
        return False, why
    short = found.get("complete") is False or found.get("complete") is True and found.get("slot_count") != len(found["slots"])
    return True, why if short else None


def modulator_slot_unknown(slot, inventory) -> str | None:
    """Why it is not known whether this slot is occupied; None when it is known."""
    if isinstance(slot, dict) and _confirmed(inventory, "slot_plugin_node") and type(slot.get("occupied")) is bool:
        return None
    return str((slot.get("unavailable_reason") if isinstance(slot, dict) else None) or "slot occupancy unconfirmed")


def modulators(session, only, state: dict, project_id: str, *, project=None) -> None:
    """channels[].modulators = {slots: [{slot, plugin_name, plugin_id, device_id, routings}]}, joined by device id."""
    project_root = project_id.rpartition(".")[2]
    reasons: set[str] = set()
    allowed = set(only.enabled)
    # The R19 read-chain census covers legacy reads. The integrated operation
    # table is authoritative for the two new level-zero modulator reads.
    if not {MODULATORS, ROUTINGS} <= allowed and ((only.status.get("read_chain") or {}).get("write_ladder") or {}).get("compiled") is True:
        table = session.call("inspect_write_ladder")
        if table.get("ok") is True and table.get("pid") == only.status.get("pid"):
            allowed.update(row["operation"] for row in table.get("operation_levels") or []
                           if isinstance(row, dict) and row.get("operation") in (MODULATORS, ROUTINGS)
                           and row.get("available_now") is True and not row.get("refused")
                           and row.get("level") == 0 and row.get("switch") is None)

    def read(op, extra=""):
        if op not in allowed:
            reasons.add(f"{op}: {only.why_off(op)}")
            return {}
        reply = session.call(op + extra)
        if not isinstance(reply, dict) or reply.get("audit", False) is not False or "witness" in reply:
            reasons.add(f"{op}: invalid or audit-only data")
            return {}
        root = str(reply.get("active_root") or "").lower().removeprefix("0x")
        if (reply.get("ok") is not True or root != project_root or reply.get("active_root_unchanged", True) is not True
                or project is not None and not R._ok_reply(reply, project)):
            reasons.add(f"{op}: {(reply or {}).get('error') or 'another project answered'}")
            return {}
        return reply
    rows = state["channels"]
    serial = rows[0]["id"].rpartition("-")[2] if len(rows) == 1 else ""
    inventory = read(MODULATORS, f":serial={serial}" if serial.isdigit() else "")
    from .host16_plugin_lane import features
    flags = features(only)      # its plugin_id is of use for the parameters or for the side-chain
    writable213 = flags.get("modulator_parameters_v1") is True
    readable213 = writable213 or flags.get("modulator_parameters_read_v1") is True
    served = readable213 or flags.get("sidechain_connect_v1") is True
    slots, owners = {}, Counter()
    for source in inventory.get("channels") or []:
        if not isinstance(source,dict):
            continue
        mod = source.get("modulators")
        if isinstance(mod, dict):
            key = source.get("track_id")
            slots[key] = mod if key not in slots else None
            owners.update(_device(s) for s in mod.get("slots") or [] if isinstance(s, dict) and s.get("occupied") is True)
        reason = source.get("unavailable_reason") or source.get("error")
        if reason:
            reasons.add(str(reason))
    if inventory.get("unavailable_reason"):
        reasons.add(str(inventory["unavailable_reason"]))
    routes = read(ROUTINGS)
    by_source = _route_index(routes, project_id, reasons)
    state["modulation_readback"] = {
        "inventory": {k: inventory[k] for k in ("field_confirmations", "channels_reported", "places_overflow",
                                               "parameters", "routing_store_ok", "routing_store_error") if k in inventory},
        "routing_store": {k: routes[k] for k in ("field_confirmations", "session_scope", "places_overflow",
                                                 "two_walks_identical", "mixer_census_error", "target_tag_reading") if k in routes}}
    if readable213 and not writable213 and inventory:
        facts213 = state["modulation_readback"]["inventory"]
        reported213 = facts213.get("parameters")
        if not isinstance(reported213, dict) or reported213.get("readable") is not False:
            facts213["parameters"] = {"available": True, "readable": True, "writable": False,
                                      "route": "plugin_parameters_read",
                                      "note": "Read the current modulator by plugin_id. Change its settings in Cubase."}
    elif not readable213 and "parameters" in state["modulation_readback"]["inventory"]:
        state["modulation_readback"]["inventory"]["parameters"] = {"available": False, "note": "The settings of a modulator are made by hand in Cubase on this build."}
    if by_source is not None and "routing_count" in routes:
        state["modulation_readback"]["routing_store"]["routing_count"] = routes["routing_count"]
    for row in rows:
        native = row["id"][len(project_id) + 1:]
        found = slots.get(native)
        if found is None:
            row["modulators"] = None
            if inventory:
                reasons.add("channel missing or ambiguous in modulator inventory")
            continue
        if found.get("error") == NO_MODULATORS:
            row["modulators"] = {"available": False, "complete": True, "slot_count": 0, "slots": [], "note": NO_MODULATORS_NOTE}
            continue
        listed, unknown = [], []
        result = {"slot_count": found.get("slot_count"), "slots": listed,
                  **{k: found[k] for k in ("available", "complete", "error", "unavailable_reason") if k in found}}
        row["modulators"] = result
        if found.get("error") or found.get("unavailable_reason"):
            reasons.add(str(found.get("error") or found["unavailable_reason"]))
        rows_read, gap = modulator_list_gap(found)
        if gap:
            result["complete"] = False
            reasons.add(gap)
        if not rows_read:
            continue
        for s in found["slots"]:
            why = modulator_slot_unknown(s, inventory)
            if why:
                unknown.append({"slot": s.get("slot") if isinstance(s, dict) else None, "occupied": None, "unavailable_reason": why})
                reasons.add(why)
                continue
            if s.get("occupied") is False:
                continue
            key = _device(s) if _confirmed(inventory, "device_id") else None
            outgoing = s.get("routings_out") if (key and _confirmed(inventory, "connection_store")
                                                   and inventory.get("routing_store_ok", True) is True) else None
            instance = plugin_id_of({**s, "section": "modulator", "track_id": native}, project_id)
            cid = _class_of_modulator(s, inventory)
            entry = {"slot": s.get("slot"), "occupied": True,
                     **({"class_id": cid} if cid else {}),
                     "plugin_name": s.get("plugin_name") if _confirmed(inventory, "plugin_name") else None,
                     "device_id": s.get("device_id") if key else None,
                     "plugin_id": instance if served else None, "routings_out": outgoing, "routings": None}
            if key and by_source is not None and isinstance(routes.get("outputs"), list):
                entry["outputs"] = [{"output": o["param_tag"] - 0x1069, "connections": sum(link["source"]["parameter_tag"] == o["param_tag"] for link in by_source.get(key, ()))}
                                    for o in routes["outputs"] if isinstance(o, dict) and _device(o) == key and type(o.get("param_tag")) is int]
            if entry["plugin_id"] is None:
                entry["plugin_id_why"] = ("modulator_slot_outside_parameter_address_range"
                    if type(s.get("slot")) is not int or not 0 <= s["slot"] < 16 else
                    "no_controller_identity" if served else "modulator_parameters_not_open_on_this_bridge")
            listed.append(entry)
            why = s.get("unavailable_reason")
            if not key or owners[key] != 1:
                why = why or "modulator device unknown or ambiguous"
            elif by_source is not None:
                links = by_source.get(key, [])
                if outgoing is not None and outgoing != len(links):
                    # Both native reads may be complete in isolation. They do
                    # not agree on this slot, e.g. while MixConsole restores it.
                    entry["routing_counts"] = {"inventory": outgoing, "routing_read": len(links)}
                    result["complete"] = False
                    state["modulation_readback"]["routing_counts_agree"] = False
                why = why or _route_conflict(links, row["id"], s.get("slot"), outgoing, instance, cid)
                if not why:
                    entry["routings"] = links
            if why:
                entry["unavailable_reason"] = str(why)
                reasons.add(str(why))
        if unknown:
            result.update(unknown_slots=unknown, complete=False)
    _label_modulators(rows, served)
    if by_source is not None and inventory and routes.get("routings_token"):
        state["routings_token"] = routes["routings_token"]
    if reasons:
        state.setdefault("unavailable_on_build", {})
        if isinstance(state["unavailable_on_build"], dict):
            state["unavailable_on_build"]["modulators"] = "; ".join(sorted(reasons))


# ---- Instrument Stacks (Cubase 16)
def stack_roles(tree: dict) -> tuple[dict[str, dict], str | None]:
    """({track event ref: {kind, ...}}, why the stack facts are not served). Older bridges have no such member."""
    if "instrument_stacks" not in tree:
        return {}, None
    stacks = tree["instrument_stacks"]
    if not isinstance(stacks, list):
        return {}, str(tree.get("instrument_stacks_unavailable") or "not served")
    out: dict[str, dict] = {}
    incomplete = tree.get("instrument_stacks_complete") is False
    for folder in tree.get("instrument_stacks_unread_folders") or []:
        if isinstance(folder, str):
            out[folder] = {"kind": None}      # a folder whose stack member could not be read: unknown, never "not a stack"

    def ref(x):
        return x.get("event_ref") if isinstance(x, dict) else None
    for stack in stacks:
        if not isinstance(stack, dict):
            incomplete = True
            continue
        layers = stack.get("layers")
        owner = {"stack_ref": ref(stack.get("folder"))}
        count = len(layers) if isinstance(layers, list) else None
        if count is None or stack.get("layer_count", count) != count:
            incomplete, count = True, None
        if ref(stack.get("folder")):
            out[ref(stack["folder"])] = {"kind": "instrument_stack", "stack_layers": count}
        if ref(stack.get("group_track")):
            out[ref(stack["group_track"])] = {"kind": "stack_group", **owner}
        if ref(stack.get("stack_midi_track")):
            out[ref(stack["stack_midi_track"])] = {"kind": "stack_midi", **owner}
        # Layer position is child order, not Cubase's private layer index. Never renumber around a gap.
        for index, row in enumerate(layers if isinstance(layers, list) else []):
            if not isinstance(row, dict) or not (r := ref(row.get("track"))):
                incomplete = True
                continue
            pos = row.get("layer_position", index)
            if type(pos) is not int or pos < 0:
                incomplete, pos = True, None
            out[r] = {"kind": "stack_layer", "stack_layer_number": pos + 1 if pos is not None else None, **owner}
    return out, "instrument stack membership incomplete" if incomplete else None


_LAYER_KIND = {"MInstrumentTrackEvent": "instrument", "MSamplerTrackEvent": "sampler", "MDrumTrackEvent": "drum"}


def stack_table(tree: dict, project_id: str, only: set | None = None) -> list[dict] | None:
    """The stacks with the track ids of this project, layers top to bottom. None = not known on this bridge.
    `only`: just the stacks with these folder refs."""
    stacks = tree.get("instrument_stacks")
    if not isinstance(stacks, list):
        return None

    def track(row):
        ref = row.get("event_ref") if isinstance(row, dict) else None
        return f"{project_id}.{ref}" if ref else None
    out = []
    for stack in stacks:
        if not isinstance(stack, dict) or track(stack.get("folder")) is None:
            continue
        if only is not None and stack["folder"]["event_ref"] not in only:
            continue
        layers = []
        for index, row in enumerate(stack["layers"] if isinstance(stack.get("layers"), list) else []):
            unit = row.get("track") if isinstance(row, dict) else None
            pos = row.get("layer_position", index) if isinstance(row, dict) else None
            layers.append({"number": pos + 1 if type(pos) is int and pos >= 0 else None, "track_id": track(unit),
                           "name": unit.get("name") if isinstance(unit, dict) else None,
                           "kind": _LAYER_KIND.get(unit.get("class")) if isinstance(unit, dict) else None})
        layers.sort(key=lambda x: (x["number"] is None, x["number"] or 0))
        entry = {"track_id": track(stack["folder"]), "name": stack["folder"].get("name"), "layers": layers,
                 "midi_track_id": track(stack.get("stack_midi_track"))}
        if stack.get("group_track") is not None:
            entry["group_track_id"] = track(stack["group_track"])
        notes = [f"No {what} found: {stack[key]}." for what, key in (("MIDI track", "stack_midi_track_why"), ("group track", "group_track_why"))
                 if isinstance(stack.get(key), str)]
        if stack.get("layer_count_within_host_bound") is False:
            notes.append("More than 8 layers. By its code Cubase sends MIDI to the first 8 only (not seen live).")
        if isinstance(stack.get("other_children"), list) and stack["other_children"]:
            notes.append(f"Also holds {len(stack['other_children'])} track(s) that are not layers.")
        if notes:
            entry["notes"] = notes
        out.append(entry)
    return out


def stack_channel(tree: dict, ref: str) -> tuple[str | None, bool]:
    """(ref of the group track that is the mixer channel of the whole stack, the bridge says it is a stack). `ref`: its folder or MIDI track."""
    stacks = tree.get("instrument_stacks")
    if isinstance(stacks, list):
        for s in stacks:
            parts = {k: (s.get(k) or {}).get("event_ref") for k in ("folder", "stack_midi_track", "group_track")} if isinstance(s, dict) else {}
            if ref and ref in (parts.get("folder"), parts.get("stack_midi_track")):
                return parts["group_track"], True
        return None, False
    nodes = {n["event_ref"]: n for n in tree.get("nodes") or () if isinstance(n, dict) and isinstance(n.get("event_ref"), str)}
    node = nodes.get(ref) or {}
    folder = node if node.get("native_concrete_class") == "MFolderTrack" else nodes.get(node.get("parent_event_ref")) or {}
    if folder.get("native_concrete_class") != "MFolderTrack" or not folder.get("name"):
        return None, False
    # The host names the group track after its folder. A system folder holds channels with names of their own.
    groups = [r for r, n in nodes.items() if n.get("parent_event_ref") == folder["event_ref"] and n.get("name") == folder["name"]
              and n.get("native_concrete_class") == "MDeviceTrackEvent"]
    return (groups[0] if len(groups) == 1 else None), False


def stack_channel_text(tree: dict, project_id: str, ref: str) -> str:
    """The next step for a refusal: the group track's ID, or nothing when there is none to name."""
    group, sure = stack_channel(tree, ref)
    if not group:
        return ""
    tid = f"{project_id}.{group}"
    return (f"This belongs to an Instrument Stack. The mixer channel of the whole Stack is its group track: {tid}." if sure else
            f"A same-name device track in that folder has ID {tid}. Its group role and routing are unconfirmed. "
            "Use mixer_read to identify the channel you want.")


def _role(role: dict, project_id: str) -> dict:
    """One track's role as a reply says it: the owning stack by its track id."""
    out = {k: v for k, v in role.items() if k != "stack_ref"}
    if role.get("stack_ref"):
        out["stack_track_id"] = f"{project_id}.{role['stack_ref']}"
    return out


def _stack_item_fields(role: dict) -> dict:
    # Keep any clip kind. Layers retain the native child position, including gaps.
    return {"track_kind": role["kind"], **{k:v for k,v in role.items() if k != "kind"}}


def annotate_stacks(tree: dict, tracks: list[dict], out: dict) -> None:
    """project_overview tracks: kind of a stack's folder and MIDI track; a layer keeps its own kind (as on 15) and says
    its stack and number. A folder says is_instrument_stack true / false / null (null = could not be read)."""
    roles, why = stack_roles(tree)
    served = isinstance(tree.get("instrument_stacks"), list)
    listed = isinstance(tree.get("instrument_stacks_unread_folders"), list)
    # The matched track, not the Part's name or shared event data, owns its role.
    # Do not narrow the overview's stack table to stacks that contain Parts.
    by_track = {}
    for entry in tracks:
        project_id, _, ref = entry["id"].rpartition(".")
        role = roles.get(ref)
        if served and "folder" in str(entry.get("kind")):
            entry["is_instrument_stack"] = (True if role and role["kind"] == "instrument_stack" else
                                            None if role and role["kind"] is None or why and not listed else False)
        if role and role["kind"]:
            role = _role(role, project_id)
            by_track[entry["id"]] = _stack_item_fields(role)
            if role["kind"] == "stack_layer":
                del role["kind"]
            entry.update(role)
    if by_track:
        for part in out.get("parts") or ():
            fields = by_track.get(part.get("track_id"))
            if fields:
                part.update(fields)
    if "instrument_stacks" in tree:
        out["instrument_stacks"] = stack_table(tree, tracks[0]["id"].rpartition(".")[0]) if tracks else (
            [] if served else None)
        joins = {t["id"]: t["channel_join"] for t in tracks if "channel_id" not in t and "channel_join" in t}
        for layer in (x for s in out["instrument_stacks"] or [] for x in s["layers"] if x["track_id"] in joins):
            layer["channel_join"] = joins[layer["track_id"]]        # why there is no channel_id: name the channel instead
        if (out["instrument_stacks"] and tree.get("instrument_stack_layer_values", "") is None
                and tree.get("instrument_stack_layer_values_unavailable")):
            out["layer_filters_note"] = ("Key range, velocity range and transpose per layer exist in Cubase (Inspector of the Stack). "
                                         "This bridge does not read or set them.")
    _note_stacks(tree, why, out)


def annotate_stack_items(tree: dict, items: list[dict], out: dict) -> None:
    """arrangement_read items: the role of the clip's track (the item's own kind stays the clip's)."""
    roles, why = stack_roles(tree)
    seen: dict[str, set] = {}
    for item in items:
        project_id, _, ref = str(item.get("track_id")).rpartition(".")
        role = roles.get(ref)
        if role and role["kind"]:
            item.update(_stack_item_fields(_role(role, project_id)))
            if role.get("stack_ref"):
                seen.setdefault(project_id, set()).add(role["stack_ref"])
    if seen:        # the stacks these items lie in: parent, layers in order
        out["instrument_stacks"] = [s for project_id, refs in seen.items() for s in stack_table(tree, project_id, refs) or []]
    _note_stacks(tree, why, out)


def _note_stacks(tree: dict, why: str | None, out: dict) -> None:
    if "instrument_stacks_complete" in tree:
        out["instrument_stacks_complete"] = tree["instrument_stacks_complete"]
    if why is not None and any("folder" in str(n.get("native_class_family")) for n in tree.get("nodes") or []
                               if isinstance(n, dict)):
        out[STACK_UNCONFIRMED] = (f"A folder may be an Instrument Stack; this bridge cannot tell yet ({why}). "
                                 "A folder child alone does not identify the Stack MIDI track. Use its exact ID if known.")


# ---- lyrics and strum offsets (Cubase 16)
def note_extras(session, ref: str, entry: dict, only, raw: dict) -> None:
    """`lyrics` of the part and `strum_offset_ticks` per note, when the bridge says it serves them."""
    if "native_score" in raw:
        # Keep the normal fields when explicitly served, but never merge an
        # older read, a missing/stale row or an unconfirmed family into them.
        view = raw["native_score"]
        words, sweep = view.get("lyrics", {}), view.get("strum", {})
        if words.get("state") == "served":
            raw["lyrics"] = [dict(r, duration_ticks=r["duration_ppq"]) for r in words["rows"]]
        if sweep.get("state") == "served":
            by_id = {r["id"]:r for r in sweep["rows"]}
            if sweep["unreadable"]:
                raw["strum_unreadable"] = sweep["unreadable"]
            for n in raw["notes"]:
                if (r := by_id.get(n["id"])) is not None:
                    n["strum_offset_ticks"] = {"start":r["start_offset_tick"], "length":r["length_offset_tick"]}
        return
    lyrics, strum = entry.get("lyrics"), _serves_strum(only)
    features = ((only.status.get("read_chain") or {}).get("midi_features") or {})
    if features.get("strum") is False and features.get("lyrics") is False:
        # No advertised note decorations. Never consume disabled audit payloads.
        return
    want = ("lyrics=1",) if (features.get("lyrics") is not False and isinstance(lyrics, dict)
                             and lyrics.get("returned") is False and lyrics.get("count")) else ()
    want += ("strum=1",) if strum and not entry.get("strum_offsets") else ()
    if want:
        try:
            from .host16_midi_details import for_edit
            options = for_edit(only) + ":" + ":".join(want)
            again = R.read_parts(session, [ref], only, options)
            current = R._part_entry(again, ref, only)[0]
            if (current.get("rows") != entry.get("rows") or current.get("origin") != entry.get("origin")
                    or current.get("expected_part") != entry.get("expected_part")):
                raise BridgeError("The part changed between note and feature reads; refresh midi_read_notes.")
            entry = current
        except BridgeError as exc:
            for opt in want:
                raw[opt.partition("=")[0] + "_unavailable"] = str(exc)
            return
    lyrics = entry.get("lyrics")
    if (features.get("lyrics") is not False and isinstance(lyrics, dict) and isinstance(lyrics.get("rows"), list)
            and not str(lyrics.get("evidence")).startswith("audit")):
        rows = [dict(zip(lyrics.get("columns") or (), row)) for row in lyrics["rows"]]
        raw["lyrics"] = [{"id": r.get("event_id"), "project_tick": R._tick(r.get("tick")), "text": r.get("text"),
                          "syllable_type": r.get("syllable_type"), "duration_ticks": r.get("duration_ppq"),
                          **{k: r[k] for k in ("truncated", "muted") if k in r},
                          **({"unavailable_reason": r["unavailable_reason"]} if r.get("unavailable_reason") else {})}
                         for r in rows]
    if features.get("lyrics") is False or (isinstance(lyrics,dict) and "lyrics" not in raw):
        raw["lyrics_unavailable"] = (lyrics or {}).get("unavailable_reason") or "No verified lyric rows on this build."
    offsets = entry.get("strum_offsets")
    if features.get("strum") is False or (strum and (not isinstance(offsets, dict)
            or str(offsets.get("evidence")).startswith("audit") or not isinstance(offsets.get("rows"), list))):
        raw["strum_unavailable"] = "No verified strum offsets on this build."
        return
    if not strum:
        return
    columns = ["event_id", "start_offset_tick", "length_offset_tick"]
    if offsets.get("columns", columns) != columns:
        raw["strum_unavailable"] = "Unknown strum offset columns."
        return
    by_id = {}
    for row in offsets["rows"]:
        if (not isinstance(row, list) or len(row) != 3 or not isinstance(row[0], str)
                or row[0] in by_id or not R._num(row[1]) or not R._num(row[2])):
            raw["strum_unavailable"] = "Inconsistent strum offset rows."
            return
        by_id[row[0]] = row
    if offsets.get("unreadable"):
        raw["strum_unreadable"] = offsets["unreadable"]
        for failed in offsets["unreadable"]:
            if isinstance(failed, dict):
                by_id.pop(failed.get("event_id"), None)
    for note in raw.get("notes") or []:
        if row := by_id.get(note["id"]):
            note["strum_offset_ticks"] = {"start": R._tick(row[1]), "length": R._tick(row[2])}


def _serves_strum(only) -> bool:
    """To reconcile with the bridge: a build that serves strum=1 has to say so in its status (a build that does not
    refuses the whole read for the unknown word)."""
    return ((only.status.get("read_chain") or {}).get("midi_features") or {}).get("strum") is True

