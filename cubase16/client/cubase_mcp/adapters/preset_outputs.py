"""Resolve a saved internal bus by native menus; no global search or assignments to older tracks."""
from ..core.routing import read_routing, set_routing_destination
from ..core.mailbox import BridgeError, ModalDialogUp
from .track_preset_inventory import _label, _text, compare, either

read_routing = either(read_routing)
set_routing_destination = either(set_routing_destination)


def _ids(menu, name):
    if menu.get("menu") != "complete":
        return None
    choices = [x for x in menu["choices"] if _label(x["name"], name)]
    tokens = {x["destination_id"].rsplit("/", 1)[-1] for x in choices}
    if len(tokens) != len(choices) or "0" in tokens or not all(t.isdecimal() for t in tokens):
        return None
    return tokens


def identify(source, target_menu, target, count):
    # In Cubase the output menu of a group omits itself. Never infer a destination
    # from enumeration order or the serial of a mixer strip.
    choices = _ids(source, target["name"])
    if not choices or len(choices) != count:
        return None
    if count == 1:
        return next(iter(choices))
    other = _ids(target_menu or {}, target["name"])
    if other is None or len(other) != count - 1 or not other < choices:
        return None
    return next(iter(choices - other))


def _same_bus_title(src, current, old, batch, prior, menus):
    """Only a former Group - X item becoming the X item in that exact Group submenu."""
    previous = src["output"]
    link = src.get("output_binding") or {}
    tag = previous.get("native_id")
    if (not current or type(tag) is not int or tag <= 0 or not current.get("name")
            or type(current.get("native_id")) is not int or current != dict(previous, name=current["name"])
            or previous["id"] != src["id"] + "/output/outputBus/" + str(tag)
            or not link.get("channel_id") or prior.get(str(tag)) != link.get("channel_id")
            or link.get("native_destination") != str(tag)
            or src.get("track_binding") != "native"):
        return False
    same = [c for instance in batch for c in instance["channels"]
            if c["role"] in ("GroupChannel", "FxChannel", "OutputChannel") and _label(current["name"], c["name"])]
    ids = {c["id"] for c in same}
    count = len(ids)
    if (count < 2 or count != len(same) or any(c["role"] != "GroupChannel" or c.get("track_binding") != "native"
            or c["name"] != current["name"] for c in same)):
        return False
    expected = {token for token, channel in prior.items() if channel in ids}
    group = next((g for g in same if g["id"] == link["channel_id"]), None)
    if (not group or group["id"] not in old["channel_ids"] or len(expected) != count
            or {prior[k] for k in expected} != ids):
        return False
    source = menus[src["id"]]
    owner = menus.get(group["id"]) or {}
    for channel, menu in ((src, source), (group, owner)):
        if (menu.get("channel_id") != channel["id"] or menu.get("route_id") != channel["id"] + "/output"
                or menu.get("route") != "output" or menu.get("menu_prepared") is not True
                or menu.get("menu_may_be_stale") is not False or menu.get("menu") != "complete"):
            return False
    if (owner.get("current") != group["output"] or _ids(source, group["name"]) != expected
            or identify(source, owner, group, count) != str(tag)):
        return False
    # For three or more groups the source must enumerate every claimed destination,
    # and the target must omit exactly its own one. Check the native IDs and roles
    # too. The historical two-instance adapter and single loads are unchanged.
    if count > 2 and (not _role305(source) or not _role305(owner)
                      or not _compatible305((source, owner), expected, group["name"])):
        return False
    options = [x for x in source["choices"] if x.get("native_id") == tag]
    if len(options) != 1:
        return False
    item = options[0]
    groups = item.get("groups") or []
    return (len(groups) == 1 and item.get("name") == current["name"] and item.get("destination_id") == current["id"]
            and previous["name"] == f"{groups[0]} - {current['name']}" and _label(previous["name"], current["name"]))


def _bus_check(group, namesakes):
    # The native witness pins the channel to its track. It does not map
    # a menu integer to that channel. A rename can change which ID we
    # pick even though both track bindings and the label count survive.
    bus, label = group["id"], group["name"]
    expected = {(c["id"], c["role"], _text(c["name"])) for c in namesakes}

    def matches(mixer, peer):
        if mixer.state.get("complete") is not True or (peer is not None and peer[0] != bus):
            return False
        current = {(c["id"], c["role"], _text(c["name"])) for c in mixer.channels
                   if c["role"] in ("GroupChannel", "FxChannel", "OutputChannel")
                   and (_label(c["name"], label) or _label(label, c["name"]))}
        return current == expected

    return matches


def _group_peer(group, namesakes):
    # Restrict this alternative identity proof to the two homogeneous groups
    # whose output menus exclude exactly their own bus. Never use strip order.
    if (len(namesakes) == 2 and group.get("track_binding") == "native"
            and all(c.get("role") == "GroupChannel" and not c.get("track_binding_conflict") for c in namesakes)):
        peers = [c for c in namesakes if c["id"] != group["id"]]
        if len(peers) == 1:
            return peers[0]


def _opposite_bus(menu, channel, name):
    """The only identically labelled destination, on a group which cannot select itself."""
    route = channel["id"] + "/output"
    current = menu.get("current") or {}
    tag = current.get("native_id")
    if (menu.get("channel_id") != channel["id"] or menu.get("route_id") != route
            or menu.get("route") != "output" or menu.get("menu") != "complete"
            or menu.get("enumeration_complete") is not True or menu.get("current_in_cache") is not True
            or menu.get("role_matches_class") is not True or menu.get("id_mode") is not True
            or menu.get("truncated") is not False or type(tag) is not int
            or current.get("id") != f"{route}/outputBus/{tag}" or _label(current.get("name"), name)):
        return
    ids = _ids(menu, name)
    if not ids or len(ids) != 1:
        return
    token = next(iter(ids))
    exact = [x for x in menu["choices"] if x.get("native_id") == int(token)]
    if (len(exact) == 1 and type(exact[0]["native_id"]) is int
            and exact[0].get("destination_id") == f"{route}/outputBus/{token}"
            and _label(exact[0]["name"], name) and tag != int(token)):
        return token


def _role305(menu):
    # P4 checks an output role and ID mode independently of cached titles.
    # Older menu adapters do not carry either field.
    if (menu.get("source") == "memory_cached_menu"
            or "role_matches_class" in menu or "id_mode" in menu):
        return menu.get("role_matches_class") is True and menu.get("id_mode") is True
    return True


def _compatible305(menus, tags, name):
    """A missing cached option is not a competing assignment. A conflicting one is."""
    for menu in menus:
        if menu.get("menu") != "complete":
            continue
        route = menu.get("route_id")
        seen = set()
        for item in menu["choices"]:
            raw = item.get("native_id")
            tag = str(raw)
            destination = item.get("destination_id") or ""
            if tag not in tags and destination.rsplit("/", 1)[-1] not in tags:
                continue
            if (type(raw) is not int or tag in seen or route != f"{menu.get('channel_id')}/output"
                    or destination != f"{route}/outputBus/{tag}" or not _label(item.get("name"), name)):
                return False
            seen.add(tag)
    return True


def _inspect_bus(group, sources, count, menus, row, *, peer, observe_peer):
    """One full source and the group's exclusions map the shared native ID for this inspect only."""
    full, owner, seen = None, None, set()
    needed = []
    for channel in (group, *sources):
        cid = channel["id"]
        menu = menus.get(cid) or {}
        route = cid + "/output"
        output = channel.get("output") or {}
        tag = output.get("native_id")
        if (not _role305(menu) or channel.get("track_binding") != "native" or menu.get("channel_id") != cid
                or channel.get("route_id") != route or menu.get("route_id") != route
                or type(tag) is not int or output.get("id") != f"{route}/outputBus/{tag}"
                or menu.get("current") != output):
            row["routing_note"] = "The current channel or output is unverified. No route assigned."
            return
        if channel is not group:
            if tag <= 0 or not _label(output.get("name"), group["name"]):
                return
            seen.add(str(tag))
        if menu.get("menu") != "complete":
            continue
        ids = _ids(menu, group["name"])
        expected = count - int(channel is group)
        if ids is None or len(ids) > expected:
            row["routing_note"] = "The output menu has conflicting native bus IDs. No route assigned."
            return
        if len(ids) == expected:
            if channel is group:
                owner = menu
            elif full and _ids(full, group["name"]) != ids:
                row["routing_note"] = "The complete source menus disagree. No route assigned."
                return
            else:
                full = menu
    if len(seen) != 1:
        return
    if owner and not full and peer:
        # Both complete menus must positively identify the opposite bus.
        # A passive read of the peer never prepares a menu or assigns a route.
        other = _opposite_bus(owner, group, group["name"])
        if other and other not in seen:
            try:
                other_menu = observe_peer(peer["id"])
            except (BridgeError, ModalDialogUp, ValueError) as exc:
                row["routing_note"] = "The other group could not be checked. No menu preparation or assignment was sent."
                if isinstance(exc, ModalDialogUp) or getattr(exc, "busy", False):
                    row["busy"] = True
                return
            here = _opposite_bus(other_menu, peer, group["name"])
            if here in seen and _compatible305((*menus.values(), other_menu), {here, other}, group["name"]):
                row.setdefault("group_menu_pairs", []).append({
                    "group_channel_id": group["id"], "native_id": int(here),
                    "peer_channel_id": peer["id"], "peer_native_id": int(other),
                    "basis": "two_complete_self_excluding_group_menus"})
                return here
    if not owner:
        needed.append(group)
    if not full:
        needed.append(sources[0])
    if needed:
        row["routing_note"] = ("Duplicate bus names. The cached menus lack a complete source and group pair. "
                               "Optional: use routing_read with each routing_menu_reads entry, then inspect again. "
                               "No route assigned.")
        row["routing_menu_reads"] = [{"target": c["id"], "route": "output", "prepare_choices": True} for c in needed]
        return
    token = identify(full, owner, group, count)
    if token not in seen or not _compatible305(menus.values(), _ids(full, group["name"]), group["name"]):
        row["routing_note"] = "The menus do not identify the current bus as this group. No route assigned."
        return
    return token


def _current305(channel, menu):
    """A current output belongs to its own route. A menu label is not required."""
    route = channel["id"] + "/output"
    out = channel.get("output") or {}
    tag = out.get("native_id")
    if (_role305(menu) and channel.get("track_binding") == "native" and channel.get("track_id")
            and menu.get("channel_id") == channel["id"] and menu.get("route") == "output"
            and channel.get("route_id") == route == menu.get("route_id") and type(tag) is int
            and out.get("id") == f"{route}/outputBus/{tag}" and menu.get("current") == out):
        return str(tag)


def _pair305(group, sources, buses, menus):
    """The same source/group set difference as identify(), without requiring every title."""
    name = group.get("name")
    peers = [c for c in buses if _label(c["name"], name) or _label(name, c["name"])]
    if (not name or not peers or not any(c["id"] == group["id"] for c in peers)
            or any(_text(c["name"]) != _text(name) or c["role"] != "GroupChannel"
                   or c.get("track_binding_conflict") for c in peers)):
        return
    all_ids = set()
    full = owner = None
    for c in (group, *sources):
        menu = menus.get(c["id"]) or {}
        if menu.get("menu") != "complete":
            continue
        if (not _current305(c, menu) or menu.get("source") != "memory_cached_menu"
                or menu.get("role_matches_class") is not True or menu.get("id_mode") is not True
                or menu.get("enumeration_complete") is not True or menu.get("current_in_cache") is not True
                or menu.get("truncated") is not False):
            return
        ids = _ids(menu, name)
        if ids is None:
            return
        all_ids.update(ids)
        if c is group:
            owner = menu
        elif len(ids) == len(peers):
            if len(peers) == 1 and (menu.get("menu_may_be_stale") is not False or
                                    menu.get("menu_prepared") is not True):
                continue
            if full is None or menu["channel_id"] < full["channel_id"]:
                full = menu
    if (full and owner and len(all_ids) == len(peers)
            and _compatible305(menus.values(), all_ids, name)):
        if len(peers) == 1:
            # A single label is still just a label. Require the opposite menu:
            # all complete source views agree, and the bus cannot feed itself.
            if (_ids(owner, name) != set() or owner.get("menu_may_be_stale") is not False
                    or owner.get("menu_prepared") is not True):
                return
        tag = identify(full, owner, group, len(peers))
        if tag and tag != _current305(group, owner):
            return tag, full["channel_id"]


def inspect_links305(inv, row, preview, menus):
    """Report each edge independently. Only existing observations of this inspect are eligible."""
    # A previously successful comparison may have matched only a label.
    # Use already captured menus when available. No new menu request or setter.
    linked = {c["preset_index"]: c for c in row["channels"] if "preset_index" in c}
    edges = {}
    for spec in preview.get("tracks", ()):
        output = spec.get("output") or {}
        if output.get("scope") == "internal" and spec["index"] in linked:
            edges.setdefault(output.get("track_index"), []).append(linked[spec["index"]])
    buses = [c for c in inv.channels.values() if c["role"] in ("GroupChannel", "FxChannel", "OutputChannel")]
    pairs, claims = {}, {}
    for c in row["channels"]:
        binding = c.get("output_binding") or {}
        owner = binding.get("channel_id")
        key = binding.get("native_destination") or _current305(c, menus.get(c["id"]) or {})
        if owner and key:
            claims.setdefault(key, set()).add(owner)
    for idx, sources in edges.items():
        group = linked.get(idx)
        if (not group or group["role"] != "GroupChannel" or group in sources
                or not _current305(group, menus.get(group["id"]) or {})):
            continue
        pair = _pair305(group, sources, buses, menus)
        if pair:
            pairs[idx] = pair
            claims.setdefault(pair[0], set()).add(group["id"])
    if not row.get("issues") and not pairs:
        return
    for c in row["channels"]:
        binding = c.get("output_binding") or {}
        tag = binding.get("native_destination") or _current305(c, menus.get(c["id"]) or {})
        if binding.get("channel_id") and len(claims.get(tag, ())) > 1:
            c["output_binding"] = dict(channel_id=None, native_destination=tag, basis="conflicting_bus_owners")
            issue = f"{c['preset_index']}:ambiguous_bus_identity"
            if issue not in row["issues"]:
                row["issues"].append(issue)
    superseded, pending = set(), {}
    for idx, (expected, witness) in pairs.items():
        if len(claims[expected]) != 1:
            continue
        group = linked[idx]
        for c in edges[idx]:
            menu = menus.get(c["id"]) or {}
            tag = _current305(c, menu)
            if tag is None:
                continue
            title = c["output"].get("name")
            i = c["preset_index"]
            if tag == expected:
                if title and not _label(title, group["name"]):
                    continue
                # The current ID may exist when this source lacks a label.
                # Do not synthesize the label or promote an incomplete menu.
                if not title and (menu.get("source") != "memory_cached_menu"
                                  or menu.get("role_matches_class") is not True or menu.get("id_mode") is not True
                                  or menu.get("current_name_status") == "current_id_ambiguous"):
                    continue
                c["output_binding"] = dict(channel_id=group["id"], native_destination=tag,
                                            basis="current_id_and_complete_source_and_group_menus",
                                            menu_source_channel_id=witness)
            else:
                c["output_binding"] = dict(channel_id=None, native_destination=tag,
                                            basis="different_native_destination", expected_channel_id=group["id"],
                                            expected_native_destination=expected, menu_source_channel_id=witness)
                pending[i] = f"{i}:internal_output_destination_mismatch"
            superseded.update(f"{i}:{why}" for why in
                              ("ambiguous_bus_identity", "internal_output_unverified", "split_group_destination"))
    row["issues"] = [s for s in row["issues"] if s not in superseded] + list(pending.values())
    # compare() uses the entire map to spot conflicting *claims*. Only expose
    # those accompanied by a positive per-channel binding in the inspect result.
    confirmed = {}
    for c in row["channels"]:
        link = c.get("output_binding") or {}
        dest = link.get("channel_id")
        key = link.get("native_destination")
        if dest and not key:
            key = str((c.get("output") or {}).get("native_id"))
        if dest and key and key.isdecimal() and int(key) > 0:
            confirmed.setdefault(key, set()).add(dest)
    row["internal_destinations"] = {k: next(iter(v)) for k, v in confirmed.items() if len(v) == 1}
    if not row["issues"]:
        row.pop("routing_menu_reads", None)
        row.pop("routing_note", None)


def _peer_cache(session, project, row, peer, token, checkpoint):
    """No assignment. Limit to this stale native group output, after creation has succeeded."""
    cid = peer["id"]
    info = {"channel_id": cid, "expected_group_id": int(token), "status": "unverified"}
    row.setdefault("same_name_group_menus", []).append(info)
    route = cid + "/output"
    if checkpoint:
        checkpoint()
    state = read_routing(session, project, cid, "output")
    current = state.get("current") or {}
    tag = current.get("native_id")
    if (state.get("channel_id") != cid or state.get("route_id") != route or state.get("route") != "output"
            or type(tag) is not int or current.get("id") != f"{route}/outputBus/{tag}"
            or tag == int(token) or _label(current.get("name"), peer["name"])):
        return
    other = _opposite_bus(state, peer, peer["name"])
    if other == token:
        info["status"] = "already_visible"
        return
    if (other or state.get("menu_may_be_stale") is not True
            or state.get("menu") != "complete" or _ids(state, peer["name"]) != set()):
        return   # conflict or no positive evidence of the specific stale pre-creation menu
    if checkpoint:
        checkpoint()
    checked = read_routing(session, project, cid, "output", prepare_choices=True, checkpoint=checkpoint)
    if (checked.get("menu_prepared") is True and checked.get("menu_may_be_stale") is False
            and _opposite_bus(checked, peer, peer["name"]) == token
            and checked["current"]["native_id"] == tag and checked["current"]["id"] == current["id"]):
        info.update(status="prepared", menu_request_id=checked.get("menu_request_id"))


def internal_outputs(session, project, inv, row, preview, checkpoint, previous=(), *, create=False, inspect_menus=None, recent_peers=None, inspect_association=None):
    """Only fill missing internal edges after a guarded creation with a complete inventory.
    Inspect can disambiguate duplicate names but never writes routing.
    """
    # The initial 16 read can know the exact bus ID but have no menu yet.
    # Only the successful Create path reaches this branch. Reuse its prepared
    # menus in the regular planner below. The setter still checks a fresh menu,
    # original ID, owners and mixer bindings before each possible assignment.
    prepared = {}
    if (create and hasattr(type(session), "bound_project16") and row.get("issues")
            and all(i.endswith((":internal_output_unverified", ":ambiguous_bus_identity",
                                ":external_output_unverified")) for i in row["issues"])):
        declared = {e["index"] for e in preview["tracks"] if e.get("output")}
        for c in row["channels"]:
            old, cid = c.get("output") or {}, c["id"]
            if c.get("preset_index") not in declared or old.get("name") is not None:
                continue
            tag = old.get("native_id")
            if (cid not in row["channel_ids"] or type(tag) is not int
                    or old.get("id") != f"{cid}/output/outputBus/{tag}"):
                return
            menu = read_routing(session, project, cid, "output", prepare_choices=True, checkpoint=checkpoint)
            seen = menu.get("current") or {}
            if (menu.get("route_id") != c.get("route_id") or menu.get("menu_prepared") is not True
                    or menu.get("menu") != "complete" or seen.get("id") != old["id"]
                    or seen.get("native_id") != tag or not seen.get("name")):
                row["routing_note"] = "The original output changed or its menu is still unverified. No route assigned."
                return
            c.update(output=seen, output_name_source="prepared_menu", output_name_status="checked_menu_id")
            prepared[cid] = menu
        if prepared:
            row["issues"], row["internal_destinations"] = compare(
                preview, row["channels"], inv.channels.values(), row["tracks"], previous)
    if not row.get("issues") or any(not i.endswith((":internal_output_unverified", ":ambiguous_bus_identity"))
                                   for i in row["issues"]):
        return
    linked = {c["preset_index"]: c for c in row["channels"] if "preset_index" in c}
    specs = {e["index"]: e for e in preview["tracks"]}
    owners = {}
    targets = {}
    plan = []
    bound = {}
    for i, src in linked.items():
        dest = specs[i].get("output") or {}
        if dest.get("scope") != "internal":
            continue
        idx = dest.get("track_index")
        group = linked.get(idx)
        if (not group or group["role"] not in ("GroupChannel", "FxChannel") or
                not group.get("name") or group["id"] == src["id"] or not src.get("output")):
            return
        namesakes = [c for c in inv.channels.values() if c["role"] in ("GroupChannel", "FxChannel", "OutputChannel")
                     and _text(c["name"]) == _text(group["name"])]
        if (hasattr(type(session), "bound_project16") and
                not any(c["id"] == group["id"] and c["role"] == group["role"] for c in namesakes)):
            row["routing_note"] = "The loaded bus changed identity or label. No route assigned."
            return
        n = len(namesakes)
        if any(c["role"] in ("GroupChannel", "FxChannel", "OutputChannel")
               and _text(c["name"]) != _text(group["name"])
               and (_label(c["name"], group["name"]) or _label(group["name"], c["name"]))
               for c in inv.channels.values()):
            return
        if n == 1 and _label(src["output"]["name"], group["name"]):
            continue
        if not create and not _label(src["output"]["name"], group["name"]):
            return
        if n > 1 and not create and inspect_menus is not None:
            if idx not in targets:
                sources = [c for k, c in linked.items() if (specs[k].get("output") or {}).get("scope") == "internal"
                           and specs[k]["output"].get("track_index") == idx]
                token = _inspect_bus(group, sources, n, inspect_menus, row,
                    peer=_group_peer(group, namesakes),
                    observe_peer=lambda cid: read_routing(session, project, cid, "output", checkpoint=checkpoint))
                if not token or token in previous or bound.setdefault(token, group["id"]) != group["id"]:
                    return
                targets[idx] = token
            continue
        if n > 1 and idx not in owners:
            owners[idx] = prepared.get(group["id"]) or read_routing(
                session, project, group["id"], "output", prepare_choices=create, checkpoint=checkpoint)
            if owners[idx]["current"] != group.get("output"):
                row["routing_note"] = "Group routing changed while resolving its destination."
                return
        menu = prepared.get(src["id"]) or read_routing(
            session, project, src["id"], "output", prepare_choices=create, checkpoint=checkpoint)
        if menu["current"] != src["output"]:
            row["routing_note"] = "Source changed before preset routing. No route assigned."
            return
        token = identify(menu, owners.get(idx), group, n)
        if (not token or token in previous or targets.setdefault(idx, token) != token or
                bound.setdefault(token, group["id"]) != group["id"]):
            row["routing_note"] = "No unique new bus in complete source and group menus."
            return
        if create and recent_peers is not None and n == 2 and idx not in recent_peers:
            peer = _group_peer(group, namesakes)
            other = _opposite_bus(owners.get(idx) or {}, group, group["name"])
            if (peer and other and other != token and peer["id"] not in row["channel_ids"]
                    and menu.get("menu_prepared") is True and owners[idx].get("menu_prepared") is True):
                recent_peers[idx] = (peer, token)
        target_id = f"{menu['route_id']}/outputBus/{token}"
        if src["output"]["id"] == target_id:
            continue
        # D91 live: Cubase connects every layer to the physical output of the
        # group on import. Never overwrite an unrelated group, send or changed source.
        current = src["output"]
        fallback_channels = [c for c in inv.channels.values() if
                             c["role"] in ("GroupChannel", "FxChannel", "OutputChannel")
                             and _text(current["name"]) == _text(c["name"])]
        same_name = [x for x in menu["choices"] if _text(current["name"]) == _text(x["name"])]
        fallback = (len(fallback_channels) == 1 and fallback_channels[0]["role"] == "OutputChannel"
                    and len(same_name) == 1 and same_name[0]["destination_id"] == current["id"]
                    and not same_name[0].get("groups"))
        if prepared and fallback and current.get("native_id") != (group.get("output") or {}).get("native_id"):
            row["routing_note"] = "The physical fallback differs from the new bus output. No route assigned."
            return
        if not create or not (fallback or current["id"].endswith("/outputBus/0")):
            return
        picks = [x for x in menu["choices"] if x["destination_id"] == target_id]
        if len(picks) != 1 or src["id"] not in row["channel_ids"] or group["id"] not in row["channel_ids"]:
            return
        check = _bus_check(group, namesakes) if hasattr(type(session), "bound_project16") else None
        plan.append((src, group, menu, picks[0], check))
    if not bound:
        return
    if plan:
        moves = row["restored_internal_outputs"] = []
        for src, group, menu, choice, check in plan:
            prior = src["output"]
            scope = {}
            if hasattr(type(session), "bound_project16"):
                from ..core.host16_mixer import _route_source

                def owner(c):
                    track = inv.tracks.get(c.get("track_id"), {})
                    if track.get("channel_join") != "native":
                        # Older builds only report the per-track JOIN in describe().
                        # Its resolved local copy must not be lost when the menu opens.
                        if c.get("track_binding") == "native" and track.get("ref"):
                            return c["id"], (track["ref"], "")
                        return None
                    return track["channel_id"], _route_source(session, track["ref"], track)

                scope["native_owners"] = owner(src), owner(group)
                scope["preset_bus_check"] = check
            result = set_routing_destination(session, project, menu["route_id"], prior["id"],
                                             choice["id"], checkpoint=checkpoint, **scope)
            if hasattr(type(session), "bound_project16"):
                receipt = dict(result, source=src["id"], group=group["id"])
                current = result.get("current") or {}
                # Do not promote an attempted or failed assignment to a restored link.
                # Keep all earlier successes and the original, possibly contradictory, reply.
                changed_owner = any(result.get(k) is not None and result[k] != ch.get("track_id")
                                    for k,ch in (("source_track_id",src),("bus_owner_track_id",group)))
                if (result.get("result_unknown") or result["status"] not in ("applied", "no_change")
                        or current.get("id") != choice["destination_id"] or changed_owner
                        or current.get("native_id") != choice.get("native_id")
                        or result.get("route_id", menu["route_id"]) != menu["route_id"]):
                    row["unconfirmed_internal_output"] = receipt
                    row["routing_note"] = "Output restoration stopped. Keep the created tracks. Do not repeat the load."
                    if result.get("request_id") is not None:
                        row["request_id"] = result["request_id"]
                    if result.get("result_unknown") or result["status"] != "not_submitted":
                        row.update(outcome="unknown", result_unknown=True, automatic_retry_allowed=False)
                    return
                if result["status"] == "applied":
                    moves.append(receipt)
            else:
                moves.append(dict(source=src["id"], group=group["id"], **result))
            if (result["status"] not in ("applied", "no_change") or
                    (result.get("current") or {}).get("id") != choice["destination_id"]):
                row["routing_note"] = "Routing stopped. Check individual receipts before further editing."
                if result["status"] == "unknown":
                    row["outcome"] = "unknown"
                return
            src["output"] = result["current"]
            src.pop("output_name_status", None)
            src.pop("output_name_source", None)
            if result.get("current_name_source"):
                src["output_name_source"] = result["current_name_source"]
    row["issues"], row["internal_destinations"] = compare(preview, row["channels"], inv.channels.values(),
                                                           row["tracks"], previous, bound, **({"inspect_association": inspect_association}
                                                           if inspect_association is not None else {}))
    for pair in row.get("group_menu_pairs", ()):
        for channel in row["channels"]:
            link = channel.get("output_binding") or {}
            if link.get("channel_id") == pair["group_channel_id"]:
                link["basis"] = pair["basis"]
