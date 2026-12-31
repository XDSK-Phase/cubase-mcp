"""Use 16's read-only plugin observations. No registry scans, plugin activation, state capture or setters."""
from __future__ import annotations

import re
from contextvars import ContextVar
from functools import lru_cache

from .mailbox import BridgeError
from .host16_session import instrument_page

REGISTRY = "inspect_plugin_registry"
INVENTORY = "inspect_instrument_load"
BINDING = "inspect_plugin_state_binding"
_CID = re.compile("[0-9A-Fa-f]{32}")
_TOKEN = re.compile("[1-9a-fA-F][0-9A-Fa-f]{0,15}")
_CHANNEL = re.compile(r"[1-9a-f][0-9a-f]{0,15}-[1-9]\d*")
_REGISTRY_QUERY = re.compile(r"registry(?::([0-9a-f]{32}))?(?:@([0-9a-f]{16}))?", re.I)


def _name_stamps(folder):
    def stamp(path):
        try:
            st = path.stat()
        except FileNotFoundError:
            return None
        return st.st_mtime_ns, st.st_size, st.st_ino
    try:
        modules = stamp(folder.parent / "Cubase Pro Module Cache.xml")
    except OSError:
        modules = None
    return (stamp(folder / "vst3plugins.xml"), stamp(folder / "vst3blocklist.xml"),
            stamp(folder.parent / "VstPlugInfoV4.xml"), modules)


@lru_cache(maxsize=2)
def _name_index(folder, stamps):
    # Reuse the catalog reader, not the discovery/eligibility path. A class
    # label never establishes availability, an instance or processing state.
    from . import plugins
    names = {}
    if stamps[0] is not None:
        _, classes, _, _, _ = plugins._catalog_index(folder)
        for cid, modules in classes.items():
            variants = next(iter(modules.values())) if len(modules) == 1 else ()
            if len(variants) == 1:
                _, label, _, kind = next(iter(variants))
                if label and kind in ("effect", "instrument"):
                    names[cid] = (kind, label, "cubase_vst3_scan_cache")
                    continue
            names[cid] = None
    if stamps[2] is not None and stamps[2][1] <= plugins._MAX_CACHE_BYTES:
        for label, cid in plugins._builtin_effects(folder.parent / "VstPlugInfoV4.xml"):
            item = ("effect", label, "cubase_builtin_catalog")
            # One matching effect may be listed by both catalogs. A difference
            # in metadata provenance alone does not make its label ambiguous.
            if cid not in names:
                names[cid] = item
            elif not names[cid] or names[cid][:2] != item[:2]:
                names[cid] = None
    return names if _name_stamps(folder) == stamps else {}


def fill_names(rows, kind, field="name"):
    # Keep the live string wherever available. Only label a row already
    # qualified by the caller. No cross-profile fallback and no registry scan.
    pending = [(row, row.get("class_id") or row.get("plugin_class_id")) for row in rows
               if not str(row.get(field) or "").strip()]
    if not pending:
        return
    try:
        from .host_caps import active
        caps = active()
        if caps.major != 16 or not caps.known or not caps.prefs_dir:
            return
        from .plugins import _catalog_roaming
        root = _catalog_roaming()
        folder = root / "Steinberg" / caps.prefs_dir / "Cubase Pro VST3 Cache"
        stamps = _name_stamps(folder)
        labels = _name_index(folder, stamps)
    except Exception:  # optional cache metadata must not obscure a valid read/write result
        for row, _ in pending:
            row[field + "_why"] = "plugin_catalog_unavailable"
        return
    for row, cid in pending:
        key = cid.upper() if isinstance(cid, str) else None
        label = labels.get(key)
        if label and label[0] == kind:
            row[field], row[field + "_source"] = label[1], label[2]
        elif key in labels:
            row[field + "_why"] = "ambiguous_or_incompatible_class_label"
        elif kind == "effect" and stamps[2] is None:
            row[field + "_why"] = "class_label_not_found_builtin_catalog_missing"
        else:
            row[field + "_why"] = "class_label_not_found"


# Carry a label through the existing two-argument resolver for this call only.
# It never authorizes the load. No eligibility record survives the lookup.
_RESOLUTION = ContextVar("cubase16_resolution_label", default=None)


def resolve_for_load(resolver, plugin, kind):
    result = []
    token = _RESOLUTION.set(result)
    try:
        cid = resolver(plugin, kind)
    finally:
        _RESOLUTION.reset(token)
    if not result:
        return cid, None
    names = {r["name"] for r in result if r["class_id"] == cid and r.get("load_candidate")}
    return cid, next(iter(names)) if len(names) == 1 else None


def catalog_key(text):
    # Preserve CJK, accents and non-Latin names through punctuation/spacing fallback.
    return "".join(c for c in text.casefold() if c.isalnum())


def load_catalog(text, kind):
    """One snapshot for exact, punctuation, near-name and short-ID resolution."""
    from . import plugins
    if not text.strip():
        raise ValueError("Provide a plug-in name or class ID.")
    if len(text) > 128:
        raise ValueError("Use a search string of up to 128 characters.")
    capture = _RESOLUTION.get()
    deferred = {} if capture is not None else None
    entries, _ = plugins._scan_cache(None, kind=kind, deferred_paths=deferred)
    q = text.casefold()
    matches = [r for r in entries if q in f"{r['name']} {r['vendor']} {r['class_id']}".casefold()]
    exact = [r for r in matches if r["name"].casefold() == q]
    if not exact:
        # Match the common resolver's name spelling fallback. A blocked
        # 'Room Works' must not turn into the one available 'RoomWorks SE'.
        key = catalog_key(q)
        if not key:
            raise ValueError(f"No plug-in is named {text!r}. Pass a name or class ID.")
        exact = [r for r in entries if key in (catalog_key(r["name"]), catalog_key(f"{r['vendor']} {r['name']}"))]
    if deferred is not None:
        # An exact match either resolves here, names an ambiguity or reports that
        # the named class is unavailable. Never look for a substitute in that case.
        # Keep the whole snapshot for prefix, short-ID and nearest-name fallback.
        from pathlib import Path
        if exact:
            entries = exact
        for row in entries:
            if paths := deferred.get(row["class_id"]):
                row["load_candidate"] = any(Path(path).exists() for path in paths)
    if exact and not any(r["load_candidate"] for r in exact):
        raise ValueError(f"No loadable exact {kind} match for {text!r}. No other plug-in was substituted. "
                         f"Use plugins_search(kind={kind!r}, query={text!r}) to see load_candidate, "
                         "or name a different loadable class ID explicitly.")
    if capture is not None:
        capture.extend(entries)
    return entries, exact or matches


def flags(only):
    chain = only.status.get("read_chain") or {}
    report = chain.get("plugin_lifecycle")
    return report if isinstance(report, dict) and report.get("report_only") is True else {}


def _bad(reason, reply=None):
    return BridgeError(f"Cubase 16 plugin observation: {reason}. Refresh the active project or slot. "
                       "No plugin action was submitted.", outcome="not_submitted", request_id=(reply or {}).get("id"))


def _report(s, op, suffix, flag):
    return _checked_report(s, op, _request_report(s, op, suffix, flag))


def _request_report(s, op, suffix, flag):
    if flags(s.only).get(flag) is not True:
        raise _bad(f"{op} is not available in this build")
    p = s.project
    table = s.ladder.table().raw
    ops = [row for row in table.get("operation_levels") or () if isinstance(row, dict) and row.get("operation") == op]
    if (len(ops) != 1 or ops[0].get("level") != 0 or ops[0].get("switch") is not None
            or ops[0].get("refused") or ops[0].get("available_now") is not True
            or table.get("pid", p.pid) != p.pid or table.get("thread", p.thread) != p.thread):
        raise _bad(f"{op} is not declared as an available read")
    # Only the exact level-zero operation. Never raise a level to inspect an observation.
    return s.real.call(op + suffix)


def _checked_report(s, op, r):
    p = s.project
    if not isinstance(r, dict) or r.get("ok") is not True:
        if isinstance(r, dict) and r.get("error") == "host_busy":
            from .host16_ladder import busy
            raise busy(r, s.only)
        raise _bad(r.get("error") if isinstance(r, dict) else "missing report", r if isinstance(r, dict) else {})
    if (r.get("operation") != op or not _same_root(r, p)
            or r.get("pid", p.pid) != p.pid or r.get("thread", p.thread) != p.thread
            or not all(r.get(k) is True for k in ("read_only", "report_only", "two_reads_match"))
            or not all(r.get(k) is False for k in ("commands_executed", "load_enabled", "project_touched"))
            or r.get("plugin_calls") != 0 or r.get("host_calls_this_request") != 0
            or (op != REGISTRY and (r.get("writes_performed") != 0 or r.get("selection_service_called") is not False
                                    or r.get("clear_enabled") is not False or r.get("state_capture_enabled") is not False
                                    or r.get("slot_source") != "validated_mixer_members"))):
        raise _bad(f"{op} returned inconsistent host, root or read evidence", r)
    return r


def _same_root(row, project):
    return str(row.get("active_root") or "").lower().removeprefix("0x") == project.root


def _matches(expr, value):
    return isinstance(value, str) and expr.fullmatch(value) is not None


def registry_request(query):
    """A normal name query remains a local catalog read, including when no project is open."""
    text = query.strip() if isinstance(query, str) else ""
    if _matches(_CID, text):
        return text.upper(), None
    if match := _REGISTRY_QUERY.fullmatch(text):
        return (match[1] or "").upper() or None, (match[2] or "").lower() or None
    return None


def registry(s, kind, request, offset, limit):
    """One registry page window, native offsets across both categories. Never walk the entire registry by default."""
    if (type(offset) is not int or offset < 0 or type(limit) is not int or not 1 <= limit <= 200
            or kind not in ("effect", "instrument")):
        raise ValueError("Use kind='effect' or 'instrument', a nonnegative offset and limit 1..200.")
    cid, expected = request
    pos, remaining, page_id = offset, limit, None
    rows = []
    while remaining:
        n = min(128, remaining)
        suffix = f":offset={pos}:limit={n}" + (f":class_id={cid}" if cid else "")
        r = _report(s, REGISTRY, suffix, "registry_audit")
        token, items = r.get("registry_observation"), r.get("items")
        total, nxt = r.get("total_matches"), r.get("next_offset")
        facts = (token, total, r.get("descriptors"), r.get("nodes"), r.get("registry_layout_verified_on_host"))
        if (r.get("source") != "in_memory_component_registry" or r.get("scan_started") is not False
                or r.get("complete_walk") is not True or r.get("class_id_filter") != cid
                or not _matches(re.compile("[0-9a-f]{16}"), token) or not isinstance(items, list)
                or r.get("limit") != n or r.get("offset") != pos or r.get("returned") != len(items)
                or type(total) is not int or total < 0 or len(items) != min(n, max(total-pos, 0))
                or nxt != (pos+len(items) if pos+len(items) < total else None)
                or any(not isinstance(row, dict) or (cid is not None and row.get("class_id") != cid)
                       or row.get("class_id") is not None and not _matches(_CID, row["class_id"]) for row in items)):
            raise _bad("incomplete or misdirected component registry page", r)
        if (expected and token != expected) or (page_id and facts != page_id):
            raise _bad("component registry changed between pages, restart at offset=0", r)
        page_id = facts
        rows.extend(items)
        remaining -= len(items)
        if nxt is None:
            break
        pos = nxt
    field = "instruments" if kind == "instrument" else "effects"
    def selected(item):
        if kind == "instrument":
            return item.get("has_instrument_category") is True
        return item.get("has_fx_category") is True and item.get("has_instrument_category") is False
    picks = [dict(row, load_candidate=False) for row in rows if selected(row)]
    out = dict(project_id=s.project.id, source=r["source"], read_only=True, registry_observation=token,
               registry_layout_verified_on_host=r.get("registry_layout_verified_on_host") is True,
               load_enabled=False, offset=offset, next_offset=nxt, registry_total=total, registry_rows=len(rows),
               total_matches=len(picks) if offset == 0 and nxt is None else None,
               note="Offsets count native descriptors across both kinds. Named searches use the scan cache. "
                    "Registry presence does not establish loadability.")
    out[field] = picks
    if cid:
        out.update(class_id_filter=cid, class_lookup=r.get("class_lookup"))
    others = [row for row in rows if not selected(row)]
    if others:
        out["other_descriptors"] = others
    if nxt is not None:
        out["next_query"] = "registry" + (f":{cid}" if cid else "") + f"@{token}"
    return out


def _channel(s, row, native, index):
    if (not isinstance(row, dict) or not _matches(_CHANNEL, native) or row.get("track_id") != native
            or not _same_root(row, s.project) or row.get("serial") != int(native.rpartition("-")[2])
            or row.get("channel_serial") != row["serial"] or row.get("slot_index") != index
            or row.get("slot_audit") is not True or row.get("lookup_only") is not True):
        raise _bad("slot is not owned by the requested channel")
    if row.get("slot_binding_verified") is not True:
        return "unknown"
    if (row.get("why") or row.get("device_child_agreement") is not True
            or row.get("plugin_kind") != ("instrument" if index is None else "insert")
            or (index is None and (row.get("slot_member_present") is not True
                                    or row.get("channel_class") not in ("instrument", "sampler", "drum")))):
        raise _bad("slot role or device binding mismatch")
    if row.get("slot_is_empty") is True:
        if (row.get("same_instance_verified") is not False or row.get("controller_bound") is not False
                or any(row.get(k) is not None for k in ("class_id", "current_uid", "node_identity_token",
                                                       "controller_identity_token"))):
            raise _bad("conflicting empty-slot and instance observations")
        return "empty"
    if (row.get("slot_is_empty") is not False or row.get("controller_bound") is not True
            or row.get("same_instance_verified") is not True or row.get("class_id") != row.get("current_uid")
            or not _matches(_CID, row.get("class_id")) or row["class_id"] == "0"*32
            or not all(_matches(_TOKEN, row.get(k)) for k in ("node_identity_token", "controller_identity_token"))
            or row.get("controller_wrapper") != "VstEditController"
            or row.get("controller_source") != "memory_access_getter_0x2068d20_reproduced"):
        raise _bad("slot instance, class or controller could not be verified")
    return "loaded"


def instruments(s, channel, mixer=None):
    """One inventory, including a targeted serial when available. No controller call on a closed class."""
    from .host16_mixer import Mixer
    from .host16_instrument_values import can_offer, listed, slot_instance, sampler_instance, enabled as ids325, tables as tables325
    mixer = mixer or Mixer(s)
    explicit = mixer.native(mixer.resolve(channel)) if channel is not None else None
    names = {mixer.native(c["id"]):c.get("name") for c in mixer.channels}
    r = _report(s, INVENTORY, ":"+explicit.rpartition("-")[2] if explicit else "", "instrument_audit")
    inventory = r.get("channels")
    if (not isinstance(inventory,list) or len(inventory) != r.get("channels_reported")
            or (explicit and len(inventory) != 1) or not explicit and len(inventory) != r.get("channels_total")):
        raise _bad("instrument inventory is incomplete", r)
    seen, slots = set(), []
    complete = bool(mixer.state.get("complete")) or explicit is not None
    features = (s.only.status.get("read_chain") or {}).get("plugin_features") or {}
    lifecycle = flags(s.only)
    direct = (lifecycle.get("setfx_observation_v1") is True
              and lifecycle.get("selection_service_observation_v1") is True)
    loads = direct and lifecycle.get("load") is True
    clears = direct and lifecycle.get("clear") is True
    captures = features.get("instrument_preset_state_v1") is True
    # Inventory twice read the slot and matched the pair. A parameter page
    # is neither needed for removal nor a substitute for the slot identity.
    named_slots = loads or clears or captures and features.get("instrument_preset_owner_v1") is True
    for row in inventory:
        native = row.get("track_id") if isinstance(row, dict) else None
        if (not isinstance(native,str) or native in seen or native not in names or explicit and native != explicit):
            raise _bad("channel identity changed during inventory", r)
        seen.add(native)
        state = _channel(s, row, native, None)
        if row.get("plugin_kind") != "instrument" and not explicit:
            continue
        ch = f"{s.project.id}.{native}"
        qualified = row.get("enabled_in_build") is True and features.get(row.get("channel_class")) is True
        item = dict(channel_id=ch, channel_name=names[native], slot_id=f"{ch}.instrument", plugin_id=None,
                    state="unknown", observed_state=state, class_id=row.get("class_id") if state=="loaded" else None,
                    name=row.get("current_display") if state=="loaded" else None,
                    parameter_read_verified=False, slot_observation=row)
        if state == "unknown":
            complete = False
            item["unavailable_reason"] = row.get("why") or "instrument_slot_unverified"
        elif qualified and state == "empty":
            item["state"] = "empty"
        elif qualified and state == "loaded" and features.get("instrument") is True:
            page, _ = s._parameter_page(native, "instrument", 0, 1)
            if (page.get("ok") is not True or not instrument_page(page) or not _same_root(page, s.project)
                    or page.get("pid", s.project.pid) != s.project.pid or page.get("thread", s.project.thread) != s.project.thread
                    or any(row.get(k) != page.get(k) for k in ("node_identity_token","controller_identity_token","channel_serial"))
                    or page.get("class_id", row["class_id"]) != row["class_id"]):
                raise _bad("instrument changed between slot and parameter observations", page)
            item.update(state="loaded", parameter_read_verified=True, same_instance_verified=True,
                        plugin_id=f"{ch}.instrument.0.{row['node_identity_token']}.{row['controller_identity_token']}")
        elif state == "loaded" and sampler_instance(s.only, row) and ids325(s.only):
            item.update(state="loaded", identity_source=INVENTORY, same_instance_verified=True,
                        plugin_id=f"{ch}.instrument.0.{row['node_identity_token']}.{row['controller_identity_token']}",
                        read_only=True, static_parameter_edit=False, static_parameter_edit_trial=False,
                        parameter_scope="table_read_only" if tables325(s.only) else "exact_id_read_only",
                        parameter_read_hint=("Use plugin_parameters_read with an empty query, name or exact IDs. "
                                             if tables325(s.only) else "Use plugin_parameters_read(query='id:…'). ")
                                            + "Only that read confirms available parameters. Sample status is unknown.")
            from .host16_instrument_values import sampler_hint329, sampler_static329
            sampler_hint329(item, sampler_static329(s.only, row["class_id"]))
            from .host16_instrument_values import sampler_lane332
            if sampler_lane332(s.only, row["class_id"]):
                from .host16_plugin_lane import keyed_lane_writer
                item["automation_read"] = dict(target="plugin_parameter", plugin_id=item["plugin_id"])
                if keyed_lane_writer(s.only):
                    item["parameter_read_hint"] += (
                        " Automatable controls: use automation_edit(target='plugin_parameter', "
                        "action='add_points', plugin_id=..., parameter_id=..., points=[...]).")
            listed(item["plugin_id"], row)
        elif state == "loaded" and can_offer(s, row):
            item.update(plugin_id=f"{ch}.instrument.0.{row['node_identity_token']}.{row['controller_identity_token']}",
                        read_only=True, parameter_scope="exact_id_read_only",
                        parameter_read_hint="Use plugin_parameters_read(query='id:…') with explicit parameter IDs. "
                                            "The controller is checked on that read.")
            from .host16_instrument_values import hint
            hint(s.only, item)
            listed(item["plugin_id"], row)
        else:
            item["unavailable_reason"] = "instrument_slot_observation_only"
        if (named_slots and state != "unknown" and item["state"] == "unknown"
                and row.get("channel_class") == "instrument" and row.get("kind") == "Synth"
                and row.get("enabled_in_build") is False and (state == "empty" or slot_instance(row))):
            item.pop("unavailable_reason", None)
            item.update(state=state, identity_source=INVENTORY)
            if state == "loaded":
                item.update(same_instance_verified=True,
                            plugin_id=f"{ch}.instrument.0.{row['node_identity_token']}.{row['controller_identity_token']}")
                if "parameter_scope" not in item:
                    item.update(parameter_scope="slot_only",
                                parameter_read_hint="Slot identity only. Instrument parameter access is unavailable on this bridge.")
        if state == "loaded" and row.get("channel_class") == "instrument" and "slot_power_on" in row:
            power = row["slot_power_on"]
            item["slot_power_on"] = power if type(power) is bool else None
        if row.get("channel_class") == "sampler" and row.get("kind") == "SamplerChannel":
            item["sampler_control"] = {
                "component_state": state, "sample_loaded": None, "source_path": None,
                "sample_status": "unobserved",
                "note": "This slot reports the sampler component only. Check the source in Sampler Control. "
                        "audio_import places an event on an Audio track.",
            }
            if item.get("plugin_id") and sampler_instance(s.only, row):
                item["sampler_control"]["inspect"] = dict(action="inspect_preset", channel=ch,
                                                            section="Instrument", slot_index=0)
                item["sampler_control"]["note"] = (
                    "Pass sampler_control.inspect as the arguments of plugin_slot_control "
                    "(action='inspect_preset') to read the assigned path.")
        slots.append(item)
    fill_names((item for item in slots if item.get("same_instance_verified") is True
                and item.get("state") == "loaded"), "instrument")
    off = [row["channel_name"] or row["channel_id"] for row in slots if row.get("slot_power_on") is False]
    note = {}
    if off:
        note["power_note"] = (
            f"Switched-off instrument slot(s) {off} render silence. Switch one on with "
            "plugin_slot_control(action='set_power', section='Instrument', channel=..., slot_index=0, power=true)."
        )
    return dict(project_id=s.project.id, complete=complete, slots=slots, read_only=True, source=INVENTORY, **note,
                observation_only=True, load_enabled=loads, clear_enabled=clears, state_capture_enabled=captures,
                selection_service_called=False,
                note=("The slot identifies the current instrument. Parameter access and processor activity are separate."
                      if any(i.get("identity_source") == INVENTORY for i in slots)
                      else "Read-only instrument addresses require the scoped SDK read to confirm actual parameter values."
                      if any(i.get("parameter_scope") == "exact_id_read_only" for i in slots)
                      else "observed_state is the memory observation. Only a qualified controller page produces a plugin_id."))


def binding(s, channel, section, slot_index, *, inspect_digest=False):
    """Read the binding only. This operation cannot produce preset bytes."""
    if section == "Strips":
        from .host16_strip import preset_binding
        return preset_binding(s, channel, slot_index)
    from .host16_mixer import Mixer
    if (section not in ("Instrument","Inserts") or type(slot_index) is not int or not 0 <= slot_index < 16
            or section == "Instrument" and slot_index):
        raise ValueError("Use section='Instrument', slot_index=0 or section='Inserts', slot_index=0..15.")
    mixer = Mixer(s)
    ch = mixer.resolve(channel)
    native = mixer.native(ch)
    index = slot_index if section=="Inserts" else None
    suffix = f":expected_pid={s.project.pid}:expected_root={s.project.root}:track_id={native}:section={section}"
    if index is not None:
        suffix += f":slot={index}"
    if inspect_digest and section == "Inserts":
        packet = _request_report(s, BINDING, suffix, "state_binding_audit")
        if isinstance(packet, dict) and packet.get("ok") is False:
            from .host16_insert_digest import observation
            alternate = observation(s, getattr(mixer, "frame", None), ch, native, index, packet)
            if alternate is not None:
                return alternate  # never "loaded", no preset or edit permission
        r = _checked_report(s, BINDING, packet)
    else:
        r = _report(s, BINDING, suffix, "state_binding_audit")
    row = r.get("slot")
    state = _channel(s, row, native, index)
    b = row.get("state_binding")
    if (r.get("slot_index") != index or not isinstance(b, dict) or
            any(b.get(k) is not False for k in ("sdk_state_read", "setter_called", "host_dirty_notification_called", "write_enabled"))):
        raise _bad("incomplete or invalid state-binding evidence", r)
    return dict(status="observed", project_id=s.project.id, action="inspect_preset", section=section, slot_index=index,
                channel_id=ch, read_only=True, observed_state=state, slot_observation=row, preset_verified=False,
                state_capture_enabled=False, note="Slot identity only. No preset, plugin state or audio was captured.")
