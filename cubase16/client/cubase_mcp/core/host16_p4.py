"""Read-only Cubase 16 P4 adapters. The optional existing Loudness Meter uses read-only controller calls."""
from __future__ import annotations

from hashlib import sha256
from math import isfinite
import re
import time

from .mailbox import BridgeError


def _bad(reply: dict, why: str):
    kind = "meter" if "meter" in why.lower() or "loudness" in why.lower() else "routing"
    raise BridgeError(f"Cubase 16 {kind} observation unavailable ({why}). Nothing was written.",
                      outcome="not_submitted", request_id=reply.get("id"))


def _checked(s, reply: dict, operation: str, channel: str | None = None) -> dict:
    p = s.project
    if not isinstance(reply, dict):
        _bad({}, "missing reply")
    if reply.get("ok") is not True:
        _bad(reply, reply.get("error") or operation)
    if (reply.get("operation") != operation or reply.get("read_only") is not True
            or reply.get("expected_pid") != p.pid or reply.get("active_root") != p.root
            or reply.get("pid", p.pid) != p.pid or reply.get("thread", p.thread) != p.thread
            or reply.get("build_id", p.build_id) != p.build_id or reply.get("same_project_verified") is not True
            or reply.get("observation_only") is not True or reply.get("host_calls_this_request") != 0
            or reply.get("writes_performed") != 0 or reply.get("project_touched") is not False
            or channel is not None and reply.get("track_id") != channel):
        _bad(reply, "source, channel or active project changed")
    return reply


def _send_state(frame: dict, route_id: str, destination) -> dict:
    cells = frame.get("send_controls")
    if not isinstance(cells, dict) or type(cells.get("two_samples_equal")) is not bool:
        _bad(frame, "send binding unavailable")
    issues = {}

    def number(key):
        cell = cells.get(key)
        if not isinstance(cell, dict):
            _bad(frame, "missing send cell")
        raw = cell.get("raw")
        if raw is None:
            issues[key] = cell.get("reason") or "unavailable"
        elif (type(raw) not in (float, int) or not 0 <= raw <= 1 or cell.get("reason") is not None
              or key != "level" and raw not in (0, 1)):
            _bad(frame, "invalid send value")
        return raw

    enabled, level, pre = number("on"), number("level"), number("pre")
    db = cells["level"].get("volume_db_text")
    why = cells["level"].get("volume_db_why")
    if db is None:
        issues["level_db"] = why or "unconfirmed"
    elif why is not None or level is None:
        _bad(frame, "unverified send gain")
    elif db == "-oo":
        db = "negative_infinity"
    elif isinstance(db, str) and re.fullmatch(r"[+-]?\d+(?:\.\d+)?", db) and isfinite(float(db)):
        db = float(db)
    else:
        _bad(frame, "unrecognized native gain display")
    return {"route_id": route_id, "destination": destination,
            "controls": {"enabled": bool(enabled) if enabled is not None else None, "level_db": db,
                         "level_normalized": level, "level_db_text": cells["level"].get("volume_db_text"),
                         "pre_fader": None if pre is None else bool(pre),
                         "pre_post_display": None if pre is None else "Pre" if pre else "Post"},
            "two_samples_equal": cells["two_samples_equal"], "control_issues": issues,
            "source": "same scoped menu request, last observed controls"}


def _guarded_send(reply, channel: str, slot: int) -> bool:
    """Only an observed empty send may speak for menu refresh safety, never for a target choice."""
    def unknown():
        raise BridgeError("Cubase did not confirm the occupied send or its menu witness. Inspect before retrying.",
                          outcome="unknown", request_id=reply.get("id"))
    rows = reply.get("send_witness_checks")
    current = reply.get("current_id")
    deferred = reply.get("refresh_deferred")
    called = reply.get("menu_preparation_called")
    count = reply.get("host_calls_this_request")
    if (reply.get("guarded_send_menu_v1") is not True or reply.get("result_unknown")
            or reply.get("operation") != "prepare_mixer_routing_destinations"
            or reply.get("track_id") != channel or reply.get("route") != "send"
            or not isinstance(reply.get("parameters"), list) or type(current) is not int
            or type(reply.get("current_id_before")) is not int or reply["current_id_before"] != current
            or not isinstance(rows, list) or len(rows)>2 or type(called) is not bool
            or type(count) is not int or count != int(called) + len(rows)
            or reply.get("send_witness_called") is not bool(rows)
            or reply.get("send_witness_stable") is not bool(rows)
            or reply.get("ui_cache_preparation_attempted") is not called or reply.get("menu_may_be_stale") is called
            or called and deferred is not None or not called and not deferred):
        unknown()
    seen = set()
    for i, w in enumerate(rows):
        if not isinstance(w, dict):
            unknown()
        cid, idx, hits = w.get("channel_id"), w.get("slot"), w.get("original_id_hits")
        same = cid == channel
        if (not isinstance(cid, str) or cid in seen or cid.split("-")[0] != channel.split("-")[0]
                or not re.fullmatch(r"[0-9a-f]+-[1-9][0-9]*", cid) or type(idx) is not int or idx < 0
                or same and (idx == slot or len(rows) > 1 or type(reply.get("live_send_count")) is not int
                              or idx >= reply["live_send_count"])
                or w.get("same_channel") is not same or w.get("stable") is not True
                or type(hits) is not int or hits < -1 or w.get("complete") is not (hits >= 0)
                or i + 1 < len(rows) and hits != 0):
            unknown()
        seen.add(cid)
    if not current:
        if not called or rows:
            unknown()
    elif not rows:
        if called or deferred != "no_free_send_for_safe_refresh":
            unknown()
    else:
        last = rows[-1]
        hits = last["original_id_hits"]
        expected = ("free_send_menu_incomplete" if hits < 0 else "original_destination_ambiguous" if hits > 1
                    else None if hits == 1 else
                    "original_destination_not_offered" if last["same_channel"] else "unconfirmed_on_peer_send")
        if expected != deferred:
            unknown()
    ids = reply.get("witness_selectable_ids")
    if deferred == "original_destination_not_offered":
        if (not isinstance(ids, list) or any(type(n) is not int or not -2**31 <= n < 2**31 for n in ids)
                or ids.count(0) != 1 or current in ids):
            unknown()
    elif ids is not None:
        unknown()
    return bool(deferred)


def _route_choice_keys(state, reply):
    """Name a choice by its route and menu contents, independently of the freshly allocated native tree.

    The native tree token is still mandatory at submission. Cubase 16 can
    replace it on every Prepare without changing anything the caller saw.
    Keep the actual source destination. A lagging check mark is presentation.
    """
    import json
    options = state["native_menu"]
    binding = reply.get("binding")
    send_count = reply.get("live_send_count")
    no_bus = reply.get("no_bus_flag")
    def owner_key(value):
        return isinstance(value, str) and re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", value) is not None
    # 16 publishes the in-channel binding for every route. If an older
    # bridge has less evidence, leave its original per-snapshot ID intact.
    if (not owner_key(binding) or type(send_count) is not int or send_count < 0
            or "no_bus_flag" not in reply or (no_bus is not None and type(no_bus) is not bool)):
        return
    holder = None
    if state["route"] == "send":
        holder = reply.get("send_slot_identity_token")
        if not owner_key(holder) or type(reply.get("send_binding_owner_is_slot")) is not bool:
            return
        holder = (holder, reply["send_binding_owner_is_slot"])
    if (state["truncated"] or not state["id_mode"] or not state["role_matches_class"]
            or any(x.get("display_name") is None and x["kind"] != "separator" for x in options)):
        return
    menu = [(x["path"], x["kind"], x.get("native_id"), x.get("display_name"),
             x["raw_flags"] & ~2, x["selectable"]) for x in options]
    # A different group, order, source, slot, enabled bit, bus, or current
    # assignment makes the old ID ineligible. No cross-call cache or rebase.
    identity = ("route16-v3", state["route_id"], state["role"], state["current"]["native_id"],
                binding, holder, send_count, no_bus, menu)
    view = sha256(json.dumps(identity, separators=(",", ":"), ensure_ascii=True).encode("ascii"))
    for choice in state["choices"]:
        key = view.copy()
        key.update(f"/{choice['native_id']}/{choice['option_path']}".encode("ascii"))
        choice["id"] = key.hexdigest()


def menu(s, mixer, ch: str, route: str, number: int | None, reply: dict, *, prepared=False) -> dict:
    """Use verified cached flags and paths. A menu snapshot never certifies current assignability."""
    slot = number - 1 if route == "send" else 0
    native = mixer.native(ch)
    deferred = prepared and route == "send" and reply.get("guarded_send_menu_v1") is True and _guarded_send(reply, native, slot)
    if prepared:
        # After a successful Prepare the native bridge already took the same
        # two snapshots. Validate their distinct envelope without pretending
        # that this was a read or issuing a third menu request.
        p = s.project
        current = reply.get("current_id_before", reply.get("current_id"))
        if (reply.get("operation") != "prepare_mixer_routing_destinations"
                or reply.get("same_route_owner_verified", reply.get("same_project_and_history_verified")) is not True
                or reply.get("ok") is not True or reply.get("read_only") is not False
                or reply.get("expected_pid") != p.pid or reply.get("active_root") != p.root
                or reply.get("pid", p.pid) != p.pid or reply.get("thread", p.thread) != p.thread
                or reply.get("build_id", p.build_id) != p.build_id or reply.get("track_id") != native
                or type(current) is not int or current != reply.get("current_id")
                or reply.get("controlled_project_state_unchanged") is not True
                or type(reply.get("host_calls_this_request")) is not int or reply["host_calls_this_request"] < (0 if deferred else 1)
                or reply.get("project_writes") != 0 or reply.get("preparation_error")
                or reply.get("prepared_parameter_key") != (f"Sends[{slot}]:outputBus" if route == "send" else route + "Bus")):
            _bad(reply, "the prepared menu belongs to a changed context")
    else:
        _checked(s, reply, "inspect_mixer_routing_destinations", native)
    params = reply.get("parameters")
    token = reply.get("expected_tree")
    current = reply.get("current_id")
    send = route == "send"
    if (reply.get("source") != "memory_cached_menu" or reply.get("two_menu_snapshots_equal") is not True
            or reply.get("owner_matches_channel_or_send") is not True or reply.get("vt_ok") is not True
            or reply.get("route") != route or type(reply.get("slot")) is not int or reply["slot"] != slot
            or reply.get("menu_may_be_stale") is not (not prepared or deferred) or reply.get("destination_assignment_available") is not False
            or reply.get("UI_cache_preparation_requested") is not prepared
            or reply.get("menu_preparation_called") is not (prepared and not deferred) or reply.get("routing_setter_called") is not False
            or send and (reply.get("send_number") != number or type(reply.get("live_send_count")) is not int
                         or not 0 <= slot < reply["live_send_count"])
            or type(current) is not int or not -2**31 <= current < 2**31
            or type(reply.get("role")) is not int or type(reply.get("expected_role")) is not int
            or type(reply.get("id_mode")) is not bool or type(reply.get("truncated")) is not bool
            or reply.get("role_matches_class") is not (reply["role"] == reply["expected_role"] != 0)
            or not isinstance(token, str) or not re.fullmatch(r"[0-9a-f]{16}", token)
            or not isinstance(params, list) or len(params) != 1 or not isinstance(params[0], dict)):
        _bad(reply, "unverified routing identity or slot")
    row = params[0]
    options = row.get("options")
    if (row.get("native_current_id") != current or row.get("option_tree_token") != token
            or row.get("binding_and_cache_stable") is not True or not isinstance(options, list)
            or len(options) != reply.get("cached_menu_items")
            or row.get("key") != (f"Sends[{slot}]:outputBus" if send else route + "Bus")
            or row.get("native_ID_mode") != reply.get("id_mode")
            or row.get("slot_role_filter_diagnostic") != reply["role"]
            or row.get("typed_binding_role_verified") is not reply["role_matches_class"]
            or row.get("cache_truncated") != reply.get("truncated")):
        _bad(reply, "routing tree changed")
    route_id = f"{ch}/{route}" + (f"/{number}" if send else "")
    by_path, choices, matches, checked = {}, [], [], []
    labels = True
    for it in options:
        path = it.get("path") if isinstance(it, dict) else None
        if (not isinstance(path, list) or not 1 <= len(path) <= 64
                or any(type(i) is not int or not 0 <= i < 65536 for i in path) or tuple(path) in by_path):
            _bad(reply, "invalid menu path")
        kind, tag, name = it.get("kind"), it.get("native_id"), it.get("display_name")
        flags = it.get("raw_flags")
        if (kind not in ("separator", "item", "label", "submenu")
                or (kind == "item" and (type(tag) is not int or not -2**31 <= tag < 2**31))
                or (kind != "item" and tag is not None)
                or name is not None and not isinstance(name, str)
                or type(flags) is not int or not 0 <= flags < 2**32
                or it.get("enabled") is not bool(flags & 1) or it.get("checked") is not bool(flags & 2)
                or it.get("separator") is not (kind == "separator") or it.get("has_submenu") is not (kind == "submenu")
                or it.get("assignment_available") is not False or it.get("native_menu_predicates_verified") is not False
                or it.get("selectability_source") != "cached_kind_and_enabled_path" or it.get("submenu_known") is not True
                or kind != "item" and it.get("selectable") is not False):
            _bad(reply, "invalid menu item")
        parents = [by_path.get(tuple(path[:i])) for i in range(1, len(path))]
        if any(not item or item.get("kind") != "submenu" for item in parents):
            _bad(reply, "missing parent menu")
        by_path[tuple(path)] = it
        labels &= name is not None
        if kind != "item":
            continue
        if tag == current:
            matches.append(it)
        if it["checked"]:
            checked.append(it)
        enabled = (it["enabled"] and not flags & 0x200 and reply.get("id_mode") is True
                   and all(x["enabled"] and not x["raw_flags"] & 0x200 and x["display_name"] != "~-~" for x in parents))
        if it.get("selectable") is not enabled:
            _bad(reply, "menu flags or parent state changed")
        if enabled:
            native_path = ".".join(map(str, path))
            choice = sha256(f"{route_id}/{tag}/{token}/{native_path}".encode()).hexdigest()
            choices.append({"id": choice, "destination_id": tag, "native_id": tag, "option_path": native_path,
                            "name": name, "groups": [x["display_name"] for x in parents]})
    matched = (len(matches) == len(checked) == 1 and checked[0] is matches[0]
               and reply.get("truncated") is False and reply.get("id_mode") is True)
    title = matches[0]["display_name"] if matched else None
    if (reply.get("checked_count") != len(checked) or reply.get("current_tag_hits") != len(matches)
            or reply.get("current_in_cache") is not matched or row.get("current_display") != title
            or row.get("current_matched_in_cache") is not matched):
        _bad(reply, "current menu identity is inconsistent")
    complete = bool(matched and labels and reply.get("role_matches_class") is True and reply.get("enumeration_complete") is True)
    if reply.get("enumeration_complete") is not bool(matched and labels and reply["role_matches_class"]):
        _bad(reply, "cache completeness or role changed")
    state = {"channel_id": ch, "route_id": route_id, "route": route, "send_number": number,
             "current": {"id": f"{route_id}/{current}", "native_id": current, "name": title},
             "menu": "complete" if complete else "unprepared" if not options else "incomplete",
             "menu_prepared": False, "menu_may_be_stale": True,
             "menu_note": "The last menu Cubase cached for this exact channel and slot. No refresh or assignment was made.",
             "choices": choices, "option_tree_token": token, "current_in_cache": matched,
             "source": "memory_cached_menu", "assignment_available": False, "host": s.only.label,
             "role": reply.get("role"), "role_matches_class": reply.get("role_matches_class"), "slot": slot,
             "native_menu": options, "truncated": reply.get("truncated")}
    state.update(cache_available=reply.get("cached_options_available"), id_mode=reply["id_mode"], expected_role=reply["expected_role"],
                 no_bus_flag=reply.get("no_bus_flag"), current_display_source=row.get("current_display_source"),
                 checked_count=len(checked), current_tag_hits=len(matches), enumeration_complete=complete,
                 current_destination_verified_by_host=False)
    if prepared and type(reply.get("owner_history_unchanged")) is bool:
        state["owner_history_unchanged"] = reply["owner_history_unchanged"]
    if reply.get("id") is not None:
        state["menu_request_id"] = str(reply["id"])
    if send:
        state["send_state"] = _send_state(reply, route_id, state["current"])
        state["live_send_count"] = reply["live_send_count"]
        if prepared and reply.get("guarded_send_menu_v1") is True:
            rows = reply["send_witness_checks"]
            state.update(guarded_send_menu_v1=True, send_witness_checks=rows)
            if rows:
                state.update(witness_send_number=rows[-1]["slot"] + 1,
                             witness_channel_id=ch.rsplit("-", 1)[0] + "-" + rows[-1]["channel_id"].rsplit("-", 1)[1])
            if deferred:
                state["refresh_deferred"] = reply["refresh_deferred"]
                live = reply.get("witness_selectable_ids")
                if live:
                    # 15: the sibling may prune stale choices. Never filter by a peer or mint a choice.
                    state["cached_original_selectable"] = sum(c["native_id"] == current for c in choices) == 1
                    keep = set(live)
                    state["choices"] = [c for c in choices if c["native_id"] in keep]
    _route_choice_keys(state, reply)
    return state


def _port(reply, key):
    p = reply.get(key)
    peers = p.get("connections") if isinstance(p, dict) else None
    if (not isinstance(peers, list) or p.get("complete") is not True or type(p.get("connection_count")) is not int
            or p["connection_count"] != len(peers) or not isinstance(p.get("port"), dict)):
        _bad(reply, f"invalid {key}")
    _ports(reply, [p["port"]])
    _ports(reply, peers)
    return p


def _output(reply, key):
    p = reply.get(key)
    if isinstance(p, dict) and p.get("complete") is False:   # Cubase's current output was not readable; the rest of the reply is
        if (not isinstance(p.get("error"), str) or not p["error"] or not isinstance(p.get("stopped_at"), dict)
                or any(p.get(k, 0) is not None for k in ("connection_count", "port", "connections"))):
            _bad(reply, f"invalid {key}")
        return p
    return _port(reply, key)


def _ports(reply, peers):
    if not isinstance(peers, list):
        _bad(reply, "invalid MIDI port list")
    seen = set()
    for p in peers:
        key = p.get("port_ref") if isinstance(p, dict) else None
        if not isinstance(key, str) or not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", key) or key in seen:
            _bad(reply, "missing or duplicate MIDI port identity")
        seen.add(key)
    return peers


def _midi_features(s):
    status = getattr(getattr(s, "only", None), "status", None) or {}
    flags = (status.get("read_chain") or {}).get("project_features")
    return flags if isinstance(flags, dict) else {}


def _insert_ports314(reply, result, project, bound):
    """Link effect labels to this exact channel/slot/node, without borrowing names across requests."""
    effects = [r for r in result["available_destinations"]
               if r.get("destination_kind") in ("insert_effect_midi_input","modulator_midi_input")]
    def section(r):
        return "modulator" if r["destination_kind"] == "modulator_midi_input" else "insert"
    from .host16_session import SLOT_COUNT
    def token(key):
        return isinstance(key, str) and bool(re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", key))
    counts, slots, owners, channels, refs = {}, {}, {}, {}, {}
    for row in effects:
        kind = section(row)
        link = row.get(kind+"_label_v1")
        if not bound or not isinstance(link, dict):
            _bad(reply, "inconsistent MIDI insert binding")
        node, ch, index = (row.get(k) for k in ("plugin_instance_ref", "channel_device_ref", kind+"_slot_index"))
        channel, slot, ctrl = (link.get(k) for k in ("channel", "slot", "controller"))
        name, track, title = (link.get(k) for k in ("name", "track_ref", "track_name"))
        if (not token(node) or not token(ch) or not token(slot) or (ctrl is not None and not token(ctrl))
                or (track is not None and not token(track)) or (title is not None and not track)
                or any(v is not None and (not isinstance(v, str) or "\0" in v) for v in (name, title))
                or not isinstance(channel, str) or not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}-[1-9][0-9]*", channel)
                or row.get("mixer_channel_id") != ch + "-" + channel.split("-")[1]
                or type(index) is not int or index < 0
                or (kind == "modulator" and (index >= 16 or not token(ctrl)))
                or any(type(row.get(k)) is not int or row[k] != row["port"].get(k) or row[k] < 0
                       for k in ("native_input_bus_index", "native_input_channel_count"))):
            _bad(reply, "MIDI insert label does not identify its channel, slot or port")
        at = (channel, kind, index, slot, ctrl, name)
        if (channels.setdefault(channel, (ch, track, title)) != (ch, track, title)
                or slots.setdefault((channel, kind, index), (node, slot)) != (node, slot)
                or owners.setdefault(node, at) != at):
            _bad(reply, "conflicting MIDI insert channels, slots or instances")
        counts[node] = counts.get(node, 0) + 1
        refs[row["port_ref"]] = row
    # Preserve device names and use the same local, source-marked class lookup as mixer_read.
    # The catalog is consulted at most once. No additional host requests or slot resolution.
    labels482 = {}
    for row in effects:
        if section(row) != "modulator":
            continue
        link = row.get("modulator_label_v1") or {}
        cid = link.get("class_id")
        name = link.get("name")
        if (isinstance(cid, str) and re.fullmatch(r"[0-9A-Fa-f]{32}", cid) and cid != "0"*32
                and not (isinstance(name, str) and name.strip())):
            labels482[cid.upper()] = {"class_id": cid.upper(), "plugin_name": None}
    if labels482:
        from .host16_features import _label_modulators
        _label_modulators([{"modulators": {"slots": list(labels482.values())}}], True)
    for row in effects:
        kind = section(row)
        link = row.pop(kind+"_label_v1")
        node, index = row["plugin_instance_ref"], row[kind+"_slot_index"]
        channel = f"{project.id}.{link['channel']}"
        title, name, ctrl = link.get("track_name"), link.get("name"), link.get("controller")
        if kind == "modulator":
            cid = link.get("class_id")
            if isinstance(cid, str) and re.fullmatch(r"[0-9A-Fa-f]{32}", cid) and cid != "0"*32:
                row["class_id"] = cid.upper()
                if name and name.strip():
                    row["plugin_name_source"] = "cubase_device"
                elif (extra := labels482.get(cid.upper())) and extra.get("plugin_name"):
                    name = extra["plugin_name"]
                    row["plugin_name_source"] = extra["plugin_name_source"]
        name = name.strip() or None if name else None
        title = title if title and title.strip() else None
        row.update(channel_id=channel, track_name=title, plugin_name=name,
                   plugin_id=f"{channel}.{kind}.{index}.{node}.{ctrl}" if ctrl and index < SLOT_COUNT else None)
        if link.get("track_ref"):
            row["track_id"] = f"{project.id}.{link['track_ref']}"
        if name or kind == "modulator":
            label = (row["port"].get("native_stored_name") or {}).get("label")
            bus = "MIDI Input" if counts[node] == 1 else label or f"MIDI Input {row['native_input_bus_index'] + 1}"
            owner = title or row.get("mixer_node_name") or channel
            if kind == "modulator":
                row["display_name"] = f"{owner}: Mod. {index + 1}{' ' + name if name else ''} - {bus}"
            else:
                row["display_name"] = f"{owner}: Ins. {index + 1}. {name} - {bus}"
    for current in result["current_destinations"] or ():
        row = refs.get(current["port_ref"])
        if row and all(current.get(k) == row["port"].get(k)
                       for k in ("source_proven_class", "owner_ref", "native_input_bus_index", "native_input_channel_count")):
            current.update({k: row[k] for k in ("channel_id", "track_id", "track_name", "plugin_id", "plugin_name",
                                               "display_name", "insert_slot_index", "modulator_slot_index", "plugin_instance_ref") if k in row})
            if section(row) == "modulator":
                current.update({k: row[k] for k in ("plugin_name_source", "class_id") if k in row})
            if section(row) == "modulator":
                current["destination_kind"] = row["destination_kind"]


def _bound_ports(reply, result, project, bound):
    """Validate this exact catalog. Never join different reads by role or by their order."""
    seen = joined = 0
    owners, channels, serials = {}, {}, {}
    refs = {}
    for row in result["available_destinations"]:
        if row.get("destination_kind") != "instrument_slot_midi_input":
            continue
        seen += 1
        linked = row.get("instrument_track_join_verified")
        ref, name = row.get("instrument_track_ref"), row.get("instrument_track_name")
        if linked is False and ref is None and name is None:
            continue
        ch, serial, device = (row.get(k) for k in ("instrument_channel_ref", "instrument_channel_id", "loaded_device_ref"))
        if (not bound or linked is not True or row.get("mixer_node_name") != "Synth"
                or any(not isinstance(v, str) or not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", v) for v in (ch, device, ref))
                or not isinstance(serial, str) or not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}-[1-9][0-9]*", serial)
                or name is not None and (not isinstance(name, str) or not name or "\0" in name)
                or owners.setdefault(ref, (ch, serial, device, name)) != (ch, serial, device, name)
                or channels.setdefault(ch, ref) != ref or serials.setdefault(serial, ref) != ref):
            _bad(reply, "conflicting instrument track, channel or device")
        joined += 1
        row["instrument_track_id"] = f"{project.id}.{ref}"
        port = (row["port"].get("native_stored_name") or {}).get("label")
        if name:
            row["display_name"] = f"{name} - {port}" if port else name
        refs[row["port_ref"]] = row
    if not bound:
        return
    if (reply.get("instrument_binding_source") != "registered_channel_and_slot_v1"
            or type(reply.get("instrument_ports_seen")) is not int or reply["instrument_ports_seen"] != seen
            or type(reply.get("instrument_ports_joined")) is not int or reply["instrument_ports_joined"] != joined):
        _bad(reply, "inconsistent instrument track join scope")
    result.update(instrument_binding_source=reply["instrument_binding_source"],
                  instrument_ports_seen=seen, instrument_ports_joined=joined)
    # A route can be connected outside this catalog. Never lend its port a name
    # without the same-class device and bus evidence in the connection itself.
    for current in result["current_destinations"] or ():
        row = refs.get(current["port_ref"])
        if row and all(current.get(k) == row["port"].get(k)
                       for k in ("source_proven_class", "owner_ref", "native_input_bus_index", "native_input_channel_count")):
            current.update({k: row[k] for k in ("instrument_track_id", "instrument_track_ref",
                                                "instrument_track_name", "instrument_track_join_verified")})


def midi(s, ref: str, mode: str | None = None, *, track_bindings: bool = True) -> dict:
    p = s.project
    ops = {None: "inspect_midi_track_io", "vst_instrument": "vst_instrument_output_routing", "mme": "midi_output_routing"}
    if mode not in ops or not isinstance(ref, str) or not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", ref):
        raise ValueError("Choose a MIDI track from this project and use mode='vst_instrument' or 'mme'.")
    op = ops[mode]
    flags = _midi_features(s)
    bound = track_bindings and mode == "vst_instrument" and flags.get("midi_instrument_bindings_v1") is True
    suffix = ":track_bindings=1" if bound else ""
    for_setter = (bool(mode) and flags.get("midi_output_scope_v1") is True
                  and getattr(getattr(s, "turn", None), "tool", None) == "midi_routing_set")
    if for_setter:
        suffix += ":output_scope=1"
    r = _checked(s, s.native(f"{op}:{p.wire}:track_ref={ref}{suffix}"), op)
    channel = r.get("output_channel")
    if (r.get("track_ref") != ref or r.get("two_full_snapshots_equal") is not True
            or r.get("assignment_available") is not False
            or r.get("snapshot_is_write_authorization") is not False
            or r.get("active_root_unchanged") is not True or r.get("two_current_routing_snapshots_equal") is not True
            or r.get("port_connect_disconnect_calls") != 0 or r.get("MIDI_event_setter_calls") != 0
            or type(r.get("input_catalog_complete")) is not bool
            or channel != "any" and (type(channel) is not int or not 1 <= channel <= 16)):
        _bad(r, "MIDI routing identity or channel changed")
    result = {"track_id": f"{p.id}.{ref}", "midi_input": _port(r, "MIDI_input_routing"),
              "midi_output": _output(r, "MIDI_output_routing"), "output_channel": channel,
              "available_input_ports": _ports(r, r.get("available_input_ports")),
              "input_catalog_complete": r.get("input_catalog_complete"), "input_catalog_issue": r.get("input_catalog_issue"),
              "assignment_available": False, "request_id": str(r["id"]) if r.get("id") is not None else None}
    # The observed snapshot cannot authorize writes. The actual setter is a
    # separate tool with its own checked project, graph and per-write snapshot.
    io = flags.get("midi_track_io_set_v1") is True
    route = flags.get("midi_output_routing_set_v1") is True
    result.update(track_io_assignment_available=io, output_assignment_available=route,
                  assignment_available=route if mode else io, snapshot_is_write_authorization=False)
    if result["midi_output"]["complete"] is not r["current_route_graphs_complete"]:
        _bad(r, "MIDI output completeness is inconsistent")
    if not result["midi_output"]["complete"]:
        result["midi_output_note"] = "The current MIDI output is unknown, not empty. The input, the channel and the port lists were read."
    if mode:
        if (r.get("current_output_routing") != result["midi_output"] or r.get("snapshot_retained") is not False
                or not isinstance(r.get("snapshot_token"), str) or not re.fullmatch("[0-9a-f]{16}", r["snapshot_token"])
                or r.get("snapshot_kind") != "read_only_observation_digest"):
            _bad(r, "inconsistent MIDI catalog observation")
        result.update(mode=mode, current_destinations=result["midi_output"]["connections"],
                      available_destinations=_ports(r, r.get("destinations")))
        mme = mode == "mme"
        source = "MME_device_destination_inputs" if mme else "instrument_mixer_slots_memory_audit_F2"
        if (r.get("catalog_source") != source or type(r.get("directory_walk_complete")) is not bool
                or r.get("catalog_complete") is not (mme and r["directory_walk_complete"])
                or not mme and (r.get("F2_live_confirmed") is not False or type(r.get("insert_effect_catalog_qualified")) is not bool)):
            _bad(r, "incorrect routing catalog source")
        for dest in result["available_destinations"]:
            if mme:
                if dest.get("source_proven_class") != "PMmeMidiOutSocket":
                    _bad(r, "MME catalog port unverified")
                continue
            port = dest.get("port")
            if dest.get("destination_kind") in ("insert_effect_midi_input","modulator_midi_input"):
                mod = dest["destination_kind"] == "modulator_midi_input"
                index = dest.get("modulator_slot_index" if mod else "insert_slot_index")
                if mod and (type(index) is not int or not 0 <= index < 16 or (bound and not dest.get("modulator_label_v1"))
                            or not dest.get("plugin_instance_ref") or "insert_slot_index" in dest or "insert_label_v1" in dest
                            or not isinstance(port,dict) or any(type(dest.get(k)) is not int or dest[k] < 0 or dest[k]!=port.get(k)
                              for k in ("native_input_bus_index","native_input_channel_count"))):
                    _bad(r, "invalid modulator MIDI slot or controller")
                if (not isinstance(port, dict) or port.get("port_ref") != dest["port_ref"] or port.get("source_proven_class") != "VstMidiInput"
                        or dest.get("plugin_instance_ref") != port.get("owner_ref") or type(index) is not int):
                    _bad(r, "insert effect catalog port or device mismatch")
                continue
            if (not isinstance(port, dict) or port.get("port_ref") != dest["port_ref"]
                    or port.get("source_proven_class") != "VstMidiInput"
                    or dest.get("destination_kind") != "instrument_slot_midi_input"
                    or dest.get("loaded_device_ref") != port.get("owner_ref")
                    or any(type(dest.get(k)) is not int or dest[k] < 0 or dest[k] != port.get(k)
                           for k in ("native_input_bus_index", "native_input_channel_count"))):
                _bad(r, "instrument catalog port, device or bus mismatch")
        if not mme:
            _bound_ports(r, result, p, bound)
            if bound and any("insert_label_v1" in row or "modulator_label_v1" in row for row in result["available_destinations"]):
                _insert_ports314(r, result, p, bound)
        if for_setter:
            if "input_before_v1" in r:
                prior = r["input_before_v1"]
                if not isinstance(prior, str) or not re.fullmatch(r"(?:0|[1-9a-f][0-9a-f]{0,15})", prior):
                    _bad(r, "invalid MIDI input identity")
                result["_input_before314"] = prior
            result["_output_scope314"] = (r.get("output_source_v1"), r.get("output_before_v1"),
                                           r.get("destination_scopes_v1"))
        for k in ("catalog_complete", "catalog_issue", "catalog_source", "snapshot_kind", "snapshot_token",
                  "snapshot_retained", "directory_walk_complete", "MME_owner_source", "non_MME_current_output_count",
                  "insert_effect_catalog_qualified", "modulator_inputs_v1", "instrument_channels", "F2_live_confirmed", "empty_slots", "unverified_slots"):
            if k in r:
                result[k] = r[k]
    return result


def resolve_sidechain_plugin_id(s, plugin_id: str, *, mixer=None) -> tuple[str, dict | None]:
    """Accept full insert/modulator plugin_id or unambiguous 'Channel/Plugin' (or 'Channel/Slot') shorthand."""
    from .plugins import _sidechain_address
    try:
        _sidechain_address(s.project, plugin_id)
        return plugin_id, None
    except ValueError as orig_exc:
        if not isinstance(plugin_id, str) or "/" not in plugin_id:
            raise
        ch_spec, plug_spec = (part.strip() for part in plugin_id.rsplit("/", 1))
        if not ch_spec or not plug_spec:
            raise orig_exc
        from . import host16_mixer as M
        mx = mixer or M.Mixer(s)
        ch_id = mx.resolve(ch_spec)
        slots_res = M.read_slots(s, ch_id, mixer=mx)
        channels = slots_res.get("channels") or []
        incomplete = bool(slots_res.get("complete") is False) or any(
            isinstance(ch, dict) and ch.get("complete") is False for ch in channels
        )
        # Keep ALL occupied slots (including those with plugin_id=None) so ambiguity is never masked.
        occupied = [
            row for ch in channels for row in (ch.get("slots") or ())
            if isinstance(row, dict) and row.get("state") == "occupied"
        ]
        slot_match = re.fullmatch(r"(?:slot\s*|insert\s*)?(\d+)", plug_spec, re.IGNORECASE)
        if slot_match is not None:
            want_idx = int(slot_match.group(1))
            hits = [row for row in occupied if row.get("slot_index") == want_idx]
            if not hits:
                available = ", ".join(
                    f"slot {r.get('slot_index')} {r.get('name')!r} (plugin_id={r.get('plugin_id')})" for r in occupied
                ) or "none"
                raise ValueError(
                    f"No occupied insert at slot {want_idx} on channel {ch_spec!r} ({ch_id}). "
                    f"Occupied inserts: {available}. Pass a current insert plugin_id from plugins_read_slots."
                ) from None
        else:
            folded = plug_spec.casefold()
            hits = [row for row in occupied if isinstance(row.get("name"), str) and row["name"].strip().casefold() == folded]
            if not hits:
                hits = [row for row in occupied if isinstance(row.get("name"), str) and folded in row["name"].casefold()]
            if len(hits) == 1 and (incomplete or any(r.get("name") is None for r in occupied if r is not hits[0])):
                raise ValueError(
                    f"Insert slot inventory on channel {ch_spec!r} ({ch_id}) is incomplete; cannot safely resolve "
                    f"{plugin_id!r} by name. Run plugins_read_slots(channel={ch_id!r}) and pass the exact plugin_id."
                ) from None
        if len(hits) == 1:
            hit = hits[0]
            if not hit.get("plugin_id"):
                raise ValueError(
                    f"Insert slot {hit.get('slot_index')} ({hit.get('name')!r}) on {ch_spec!r} ({ch_id}) "
                    f"has no verified plugin_id ({hit.get('plugin_id_why') or 'unavailable'}). "
                    f"Run plugins_read_slots(channel={ch_id!r})."
                ) from None
            return hit["plugin_id"], {
                "requested": plugin_id,
                "used": hit["plugin_id"],
                "channel_id": ch_id,
                "slot_index": hit.get("slot_index"),
                "plugin_name": hit.get("name"),
            }
        if len(hits) > 1:
            choices = ", ".join(
                f"slot {r.get('slot_index')} {r.get('name')!r} (plugin_id={r.get('plugin_id')})" for r in hits
            )
            raise ValueError(
                f"Ambiguous sidechain plugin shorthand {plugin_id!r}. Pass an exact plugin_id: {choices}"
            ) from None
        available = ", ".join(
            f"slot {r.get('slot_index')} {r.get('name')!r} (plugin_id={r.get('plugin_id')})" for r in occupied
        ) or "none"
        raise ValueError(
            f"No insert matching {plug_spec!r} found on channel {ch_spec!r} ({ch_id}). "
            f"Occupied inserts: {available}. Pass a current insert plugin_id from plugins_read_slots."
        ) from None


def side(s, plugin_id: str) -> dict:
    from .plugins import MODULATOR_SLOT, _sidechain_address
    plugin_id, resolved_meta = resolve_sidechain_plugin_id(s, plugin_id)
    native, index, instance, controller = _sidechain_address(s.project, plugin_id)
    kind, shown = ("modulator", index - MODULATOR_SLOT) if index >= MODULATOR_SLOT else ("insert", index)
    op = "inspect_plugin_sidechain_endpoints"
    r = _checked(s, s.native(f"{op}:{s.project.wire}:track_id={native}:slot={index}:expected_instance={instance}"
                             f":expected_controller={controller}"), op, native)
    count, on, processing = r.get("sidechain_count"), r.get("enabled"), r.get("processing_enabled_flag")
    if (r.get("insert_slot") != index or r.get("plugin_instance") != instance or r.get("controller_identity") != controller
            or r.get("two_snapshots_equal") is not True or r.get("formal_boolean_interface_verified") is not True
            or type(r.get("assignment_available")) is not bool or type(count) is not int or not 0 <= count <= 32
            or type(on) is not bool or type(processing) is not bool or r.get("activation_matches_processing") is not (on == processing)
            or type(r.get("live_insert_slots")) is not int or not 0 <= shown < r["live_insert_slots"]
            or (r.get("endpoints") is None) is (r.get("endpoints_complete") is True) or r.get("menu_match") is not None
            or r.get("activation_changed") is not False or r.get("send_level_changed") is not False
            or r.get("SDK_bus_index_join_verified") is not False or r.get("audible_route_verified") is not False
            or r.get("snapshot") is not None or r.get("snapshot_retains_instance_and_controller") is not False
            or r["endpoints"] is not None and [e.get("host_sidechain_ordinal") for e in r["endpoints"]] != list(range(count))):
        _bad(r, "side-chain owner, activation or endpoint count changed")
    return {**({"note": "This modulator has no audio side-chain input."} if kind == "modulator" and not count else {}),
            **({"plugin_id_resolved": resolved_meta} if resolved_meta else {}),
            "plugin_id": plugin_id, "input_numbers": None if r["endpoints"] is None else [e["host_sidechain_ordinal"] + 1 for e in r["endpoints"] if e["native_destination_id"]],
            "sidechain_count": count,
            f"{kind}_slot": shown, "enabled": on, "processing_enabled": processing, "activation_matches_processing": on == processing,
            "endpoints_complete": r["endpoints_complete"], "endpoint_issue": r.get("endpoint_issue"),
            "activation_source": r.get("source"), f"live_{kind}_slots": r["live_insert_slots"],
            "audible_route_verified": False, "assignment_available": r["assignment_available"], "menu_match": None}


def _channels(s, reply, native, offset, limit, names):
    """Use the existing 15 display conversion. A cold or expired sample is never a steady one."""
    from ..adapters.meter_ops import parse_channel_meters
    r = _checked(s, reply, "inspect_mixer_channel_meters", native)
    total, rows = r.get("channel_count"), r.get("channels")
    if (r.get("owner_scope_verified") is not True or r.get("source") != "memory_local_channel_delegates"
            or type(total) is not int or total < 0 or not isinstance(rows, list)
            or r.get("offset") != (0 if native else offset)
            or len(rows) != (1 if native else min(total - offset, limit))):
        _bad(r, "meter page changed")
    seen, safe = set(), []
    for pos, row in enumerate(rows):
        key = row.get("track_id") if isinstance(row, dict) else None
        if (not isinstance(key, str) or not re.fullmatch(r"[1-9a-f][0-9a-f]*-[1-9][0-9]*", key)
                or key != row.get("channel") or key in seen or native is not None and key != native
                or type(row.get("index")) is not int or not 0 <= row["index"] < total
                or native is None and row["index"] != offset + pos):
            _bad(r, "meter identity or page changed")
        seen.add(key)
        live = row.get("availability") == "live"
        steady = row.get("recent_two_sample_steady")
        cells = row.get("native_meter_cache")
        if (type(steady) is not bool or row.get("availability") not in ("live", "stale", "unavailable")
                or not isinstance(cells, list) or len(cells) != 4
                or [c.get("name") for c in cells if isinstance(c, dict)] !=
                ["VUMeterValue", "VUMeterMaxValue", "VUMeterClipValue", "VUMeterPeakValue"]):
            _bad(r, "meter schema changed")
        for i, cell in enumerate(cells):
            v = cell.get("value")
            if (cell.get("available") is not (v is not None)
                    or (live or steady) and v is None or v is not None and
                    (type(v) is not bool if i == 2 else type(v) not in (float, int) or not isfinite(v) or v < 0)):
                _bad(r, "invalid cached meter cell")
        if live or steady:
            if (row.get("qualified_audio_owner") is not True
                    or not (row.get("transport_playing") is True or row.get("transport_recording") is True)
                    or live and (steady or row.get("peak") != cells[3]["value"] or row.get("max_hold") != cells[1]["value"]
                                 or row.get("clip") is not cells[2]["value"] or row.get("availability_reason") is not None)
                    or steady and (row["availability"] != "stale" or
                                   row.get("availability_reason") != "recent_native_meter_change_unverified")):
                _bad(r, "unqualified live meter")
        if not live and any(row.get(k) is not None for k in ("peak", "max_hold", "clip")):
            _bad(r, "unqualified level or clip")
        out = {**row, "channel_id": f"{s.project.id}.{key}"}
        if names.get(key) is not None:
            out["name"] = names[key]
        if not steady and out.get("availability_reason") == "recent_native_meter_change_unverified":
            out.update(native_reason=out["availability_reason"], availability_reason="no_recent_matching_sample")
        safe.append(out)
    parsed = parse_channel_meters({**r, "channels": safe})
    for row in parsed["channels"]:
        row["level_status"] = _level_status264(row)
        if row["level_status"] != "live_zero":
            row.pop("silent_now", None)
    return {**parsed, "offset": r["offset"], "project_id": s.project.id, "audio_thread_time_verified": False}


def _level_status264(row):
    """The current meter, not the peak latch, clip light or an offline measurement."""
    value = row.get("level")
    if type(value) in (int, float) and isfinite(value) and value >= 0:
        if row.get("availability") == "live":
            return "live_zero" if value == 0 else "live_signal"
        if row.get("measurement") == "meter_cache_steady" and row.get("recent_two_sample_steady") is True:
            return "steady_cache_zero" if value == 0 else "steady_cache_signal"
    why = row.get("availability_reason")
    if why == "unqualified_audio_channel_owner":
        return "unsupported_channel_on_build"
    if why == "no_qualified_stock_local_delegate":
        return "no_local_meter_source"
    return "not_observed"


def _compact_levels264(compact, channels):
    """Keep the final native sample's meaning, including a real zero whose dB is null."""
    for row, raw in zip(compact.get("channels", ()), channels.get("channels", ())):
        if row.get("channel_id") != raw.get("channel_id"):
            continue
        row["level_status"] = raw["level_status"]
        if raw["level_status"] == "live_zero":
            row["silent_now"] = True


def _main_range_hint(start=None, seconds=None):
    # A channel in scope=both selects the channel row only. Main must stay Main.
    return dict(tool="mixer_meters_read", scope="range_loudness", offline_render=True,
                **(dict(play_from=start, play_seconds=seconds) if start is not None and seconds is not None
                   else dict(requires=["play_from", "play_seconds"])))


def _main_reference217(reply, project, out):
    """Report Main as a separate mixer channel. Its meter is never a loudness source."""
    ref = reply.get("main_output_reference")
    if not isinstance(ref, dict):
        return
    diag = out["native_diagnostics"]
    for key in ("output_count", "binding_count"):
        if type(ref.get(key)) is int and ref[key] >= 0:
            diag[key] = ref[key]
    for key in ("vu_bus_distinct", "meter_chain_stable", "internal_effect_class", "controller_chain_present"):
        if type(ref.get(key)) is bool:
            diag[key] = ref[key]
    key = ref.get("channel")
    if (ref.get("same_output_verified") is not True or ref.get("meter_source_verified") is not False or
            ref.get("selected_channel_verified") is not False or ref.get("reason") is not None or
            not isinstance(key, str) or not re.fullmatch(r"[1-9a-f][0-9a-f]*-[1-9][0-9]*", key)
            or not diag.get("output_count")):
        diag["main_output_issue"] = ref.get("reason") if isinstance(ref.get("reason"), str) else "main_output_not_verified"
        return
    channel = f"{project.id}.{key}"
    out["main_output"] = dict(channel_id=channel, source="mixer_main_bus",
                              meter_source_verified=False, selected_channel_verified=False,
                              read_level=dict(tool="mixer_meters_read", scope="channels", channel=channel))


def _join_main217(master, channels):
    """A channel page or filter is independent. Only join an exact row already present."""
    main = (master or {}).get("main_output")
    if not main:
        return
    matches = [p for p in channels.get("channels", ()) if p.get("channel_id") == main["channel_id"]]
    if len(matches) != 1:
        return
    row = matches[0]
    level = {k: row[k] for k in ("availability", "availability_reason", "measurement", "level_status", "silent_now", "level", "level_db",
             "peak_db", "max_hold_db", "clip", "meter_tap", "sample_timestamp_ms") if k in row}
    level["basis"] = "channel_meter_not_loudness"
    main["channel_meter"] = level
    main.pop("read_level", None)


def _master_audit(r, project):
    from ..adapters.meter_ops import parse_master_loudness
    if (r.get("audit_only") is not True or r.get("meter_created") is not False or
            type(r.get("controller_calls")) is not int or r["controller_calls"] != 0 or
            r.get("owner_scope_verified", False) is not False or r.get("availability") != "unavailable" or
            r.get("loudness") is not None or not isinstance(r.get("availability_reason"), str) or
            not r["availability_reason"].strip()):
        _bad(r, "unverified master meter source")
    flags = ("vu_present", "big_meter_present", "effect_present")
    if (any(k in r and type(r[k]) is not bool for k in flags) or
            r.get("effect_present") and r.get("big_meter_present") is not True or
            r.get("big_meter_present") and r.get("vu_present") is not True):
        _bad(r, "inconsistent master meter ownership")
    # Reuse the 15 shape without promoting any unsolicited value in an audit frame to LUFS.
    out = parse_master_loudness({k: r.get(k) for k in ("id", "ok", "read_only", "availability", "availability_reason")})
    if r.get("id") is None:
        out["request_id"] = None
    out.update(project_id=project.id, measurement_kind="live_master_loudness_meter",
               meter_initialized=False, silent=None,
               audit_only=True, live_lufs_supported=False, **{k: r.get(k) for k in flags},
               note=("Cubase's native Master Loudness meter is not initialized (not a silence reading). "
                     "For offline BS.1770 LUFS/True Peak over a range, use mixer_meters_read("
                     "scope='range_loudness', play_from=..., play_seconds=...)."),
               native_diagnostics={k: r.get(k) for k in ("meter_created", "controller_calls", "owner_scope_verified")},
               explicit_measurement=_main_range_hint())
    _main_reference217(r, project, out)
    return out


def meters(s, scope="both", *, channel=None, offset=0, limit=32, samples=1, sample_interval_ms=250,
           target_profile=None, compact=False, play_from=None, play_seconds=None, checkpoint=None,
           offline_fallback=True, _passive=True, _previous_meter=None):
    """Passive snapshots only. The explicit playback pass handles offline_fallback after Stop."""
    from .host16_mixer import Mixer
    if play_from is not None or play_seconds is not None or scope == "range_loudness":
        _bad({}, "passive meters only here. Use mixer_meters_read(scope='range_loudness',play_from=...,play_seconds=...) to measure offline")
    if scope not in ("both", "master_loudness", "channels"):
        raise ValueError("Use channels, master_loudness or both.")
    if type(samples) is not int or not 1 <= samples <= 3 or type(sample_interval_ms) is not int or not 50 <= sample_interval_ms <= 1000:
        raise ValueError("Use 1..3 samples, 50..1000 ms apart.")
    project = s.project
    out = {"project_id": project.id, "read_only": True}
    if scope != "master_loudness":
        op = "inspect_mixer_channel_meters"
        native, names = None, {}
        if channel is not None:
            mixer = Mixer(s)
            wanted = mixer.resolve(channel)
            native = mixer.native(wanted)
            source = next(row for row in mixer.channels if row["id"] == wanted)
            names = {native: source.get("name")}
            fields = f"track_id={native}"
        else:
            if type(offset) is not int or not 0 <= offset <= 65535 or type(limit) is not int or not 1 <= limit <= 64:
                raise ValueError("Use offset=0..65535 and limit=1..64.")
            fields = f"offset={offset}:limit={limit}"
        command = f"{op}:{project.wire}:{fields}"
        observed = []
        identity = None
        for idx in range(samples):
            if idx:
                if checkpoint is not None:
                    checkpoint()
                time.sleep(sample_interval_ms / 1000)
            frame = _channels(s, s.native(command), native, offset, limit, names)
            keys = [(row["index"], row["track_id"]) for row in frame["channels"]]
            if identity is not None and keys != identity:
                _bad({}, "meter channels changed between samples")
            identity = keys
            if any(row.get("availability_reason") == "no_recent_matching_sample" for row in frame["channels"]):
                if checkpoint is not None:
                    checkpoint()
                frame = _channels(s, s.native(command), native, offset, limit, names)
                if [(row["index"], row["track_id"]) for row in frame["channels"]] != identity:
                    _bad({}, "meter channel changed while priming")
                frame["primed"] = True
            if native and source.get("role"):
                frame["channels"][0]["role"] = source["role"]
            observed.append(frame)
        out["channel_meters"] = channels = {**observed[-1], "samples_observed": len(observed)}
        if samples > 1:
            channels["observations"] = [
                {**obs, "channels": [{k: v for k, v in ch.items() if k != "native_meter_cache"}
                                     for ch in (obs.get("channels") or ())]}
                for obs in observed
            ]
    if scope != "channels":
        from .host16_loudness import observe
        if _passive and scope == "both" and out["channel_meters"].get("channels"):
            out["master_loudness"] = observe(s, passive=True, with_channels=True, previous_meter=_previous_meter)
        else:
            out["master_loudness"] = observe(s, passive=_passive, previous_meter=_previous_meter)
    return _summary(out,scope,channel,offset,limit,samples,sample_interval_ms,target_profile,compact)


def read_series(studio, only, scope, *, channel=None, offset=0, limit=32, samples=1,
                sample_interval_ms=250, target_profile=None, compact=False, checkpoint=None, **kw):
    """Do not hold the mailbox during the wait between two observations."""
    from ..facade16 import _with_session
    if type(samples) is not int or not 1<=samples<=3:
        raise ValueError("samples must be 1..3.")
    from .host16_loudness import supported, finish
    series = scope in ("both","master_loudness") and supported(only)
    single = samples==1 or scope not in ("channels","both") and not series
    loud=[]
    def read(s, kind, count=1):
        return meters(s,kind,channel=channel,offset=offset,limit=limit,samples=count,
                      sample_interval_ms=sample_interval_ms,target_profile=target_profile if single else None,
                      compact=compact if single else False,checkpoint=checkpoint,_previous_meter=loud[-1] if loud else None,**kw)
    if single:
        return _with_session(studio,only,"mixer_meters_read",lambda s:read(s,scope,samples))
    observed=[]
    project=None
    def capture(s):
        if project is not None and s.project.id!=project:
            raise BridgeError("The project changed during meter sampling.")
        return read(s,scope if series or len(observed)==samples-1 else "channels")
    for i in range(samples):
        if i:
            if checkpoint: checkpoint()
            time.sleep(sample_interval_ms/1000)
            if checkpoint: checkpoint()
        snap=_with_session(studio,only,"mixer_meters_read",capture)
        if series:
            loud.append(snap.get("master_loudness",snap))
            if scope=="master_loudness":
                project=snap["project_id"]
                if snap["availability"] == "unavailable":
                    break
                continue
        frame=snap.get("channel_meters",snap)
        ids=[(row["index"],row["track_id"]) for row in frame["channels"]]
        if i and keys!=ids:
            _bad({},"meter channels changed between samples")
        project=frame["project_id"]
        keys=ids
        observed.append(frame)
    out={"project_id":project,"read_only":True}
    if observed:
        slim_obs = [
            {**obs, "channels": [{k: v for k, v in ch.items() if k != "native_meter_cache"}
                                 for ch in (obs.get("channels") or ())]}
            for obs in observed
        ]
        out["channel_meters"] = {**frame, "observations": slim_obs, "samples_observed": samples}
    if scope!="channels":
        out["master_loudness"]=snap.get("master_loudness",snap)
    if loud:
        finish(out,loud,sample_interval_ms)
    return _summary(out,scope,channel,offset,limit,samples,sample_interval_ms,target_profile,compact)


def _summary(out,scope,channel,offset,limit,samples,sample_interval_ms,target_profile,compact):
    channels=out.get("channel_meters") or {}
    observed=channels.get("observations") or ()
    from ..facade import compact_meters, _meter_coverage, _merge_meter_samples, diagnose_mix_meters
    if samples>1 and scope!="master_loudness":
        # Preserve raw observations and only merge measurements from the same live rows.
        series=[({**snap,"channels":[row for row in snap["channels"] if row.get("availability")=="live"]},)
                for snap in observed]
        merged={**channels,"channels":[row for row in channels["channels"] if row.get("availability")=="live"]}
        moved=_merge_meter_samples(series,series[0][0],merged)
        live={row["track_id"]:row for row in merged["channels"]}
        channels["channels"]=[live.get(row["track_id"],dict(row)) for row in channels["channels"]]
        w=out.setdefault("witness",dict(sample_count=samples,sample_interval_ms=sample_interval_ms,
                                        master_loudness_moved=None,momentary_lufs_delta=None))
        w.update(live_movement_confirmed=moved or w["master_loudness_moved"] is True,channel_meter_moved=moved)
    if target_profile is not None:
        from ..adapters.mix_coach import canonical_profile
        profile=canonical_profile(target_profile)
        ml=out.get("master_loudness")
        selected = (ml or {}).get("source") == "cubase_big_meter"
        out["mix_diagnosis"]=diagnose_mix_meters(target_profile=profile,channel_meters=out.get("channel_meters"),
                                                master_loudness=None if selected else ml)
        if selected:
            out["mix_diagnosis"]["master"] = dict(evaluated=False, reason="meter_input_not_verified_as_main",
                                                  availability=ml["availability"],hint=ml["source_note"])
        elif ml and ml.get("hint"):
            out["mix_diagnosis"]["master"]["hint"] = ml["hint"]
        if target_profile!=profile:
            out["target_profile_used"]=profile
    if compact:
        answer = compact_meters(out)
        _compact_levels264(answer, channels)
        if "master_loudness" in out:
            from .host16_loudness import compact as compact_loudness
            compact_loudness(answer, out["master_loudness"])
    else:
        answer = out if scope == "both" else out["channel_meters" if scope == "channels" else "master_loudness"]
    if answer is not out:
        for key in ("mix_diagnosis","target_profile_used","witness"):
            if key in out:
                answer[key]=out[key]
    from ..facade import name_meter_rows
    names={row["track_id"]:row["name"] for row in channels.get("channels",[]) if row.get("name")}
    name_meter_rows(answer,names,out["project_id"]+".")
    if scope == "both":
        _join_main217(out.get("master_loudness"), channels)
    _meter_coverage(answer, channel, offset, limit)
    return answer
