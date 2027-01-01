"""Read ordinary-instrument controllers by ParamID or a declared, scoped table (Cubase 16, plug-in level 1 or higher).

The slot inventory supplies an address, never an SDK confirmation. Only the guarded
SDK call can confirm controller values. It grants no edit, restore or automation rights.
"""
from __future__ import annotations

import re

from .host16_insert_identity import _matches, _token, _uint
from .mailbox import BridgeError


def enabled(only, *, lane=False):
    """lane: the lane route, whether or not plug-in writing is open. Otherwise the scoped reader of explicit IDs, which only a
    build without the regular instrument reader needs."""
    flags = (only.status.get("read_chain") or {}).get("plugin_features")
    return (type(flags) is dict and flags.get("sdk_values_v1") is True
            and (flags.get("instrument_lane_evidence_v1") is True and flags.get("lane_identity") is True
                 if lane else flags.get("instrument") is False and flags.get("instrument_sdk_ids_v1") is True))


def can_offer(s, row):
    """An F2 address is exposed only after the normal inventory and slot validation."""
    return enabled(s.only) and slot_instance(row)


def slot_instance(row):
    """A verified ordinary VstInstrumentChannel node/controller pair. No SDK or write grant."""
    return _bound325(row, "instrument", "Synth")


def sampler_enabled(only):
    flags = (only.status.get("read_chain") or {}).get("plugin_features")
    return type(flags) is dict and flags.get("sampler_instrument_read_v1") is True


def sampler_static329(only, cid):
    from .host16_preset_file import SAMPLER_CLASS
    if cid != SAMPLER_CLASS or not sampler_enabled(only) or not tables(only, write=True):
        return False
    flags = only.status["read_chain"]["plugin_features"]
    return flags.get("sampler_instrument_static_v1") is True and flags.get("instrument_static_v1") is True


def sampler_hint329(answer, can_edit):
    if can_edit:
        answer.update(static_parameter_edit=True, static_parameter_edit_trial=False,
                      parameter_scope="table_static",
                      parameter_read_hint="Use plugin_parameters_read for the current values and units. "
                                          "Use plugin_parameters_set with writable IDs for static values. "
                                          "WAV assignment uses instrument_preset_load with preset_path.")


def sampler_lane332(only, cid):
    from .host16_preset_file import SAMPLER_CLASS
    return (cid == SAMPLER_CLASS and sampler_enabled(only) and enabled(only, lane=True)
            and only.status["read_chain"]["plugin_features"].get("sampler_instrument_lane_v1") is True)


def sampler_instance(only, row):
    return (sampler_enabled(only) and _bound325(row, "sampler", "SamplerChannel")
            and type(row.get("class_id")) is str and row["class_id"] == row.get("current_uid")
            and re.fullmatch("[0-9A-F]{32}", row["class_id"]) is not None and row["class_id"] != "0"*32)


def _bound325(row, channel, kind):
    return (_matches(row, channel_class=channel, plugin_kind="instrument",
            kind=kind, slot_index=None, slot_member_present=True, slot_binding_verified=True,
            slot_is_empty=False, enabled_in_build=False, same_instance_verified=True, why=None,
            device_child_agreement=True, controller_bound=True, slot_audit=True, lookup_only=True)
            and _token(row.get("node_identity_token")) and _token(row.get("controller_identity_token"))
            and _uint(row.get("serial"), low=1) and _uint(row.get("channel_serial"), low=1)
            and row["node_identity_token"] != row["controller_identity_token"]
            # F2 includes the role, attachment and exact controller pair. The physical slot token
            # is emitted by F3 and the new PP1 read, never required from a normal older inventory.
            and ("slot_identity_token" not in row or (_token(row["slot_identity_token"])
                 and row["slot_identity_token"] not in (row["node_identity_token"], row["controller_identity_token"]))))


# plugin_id -> what the last inventory, then the reads, reported about that instance. As in Cubase 15, the instance is the
# (node, controller) pair, and another class at the same pair is another plug-in (core/instance_identity.py same_tokens_other_class).
# The other objects of the instance are observations: a change is reported once in the answer and refuses nothing.
_SEEN = {}
_SEEN_MAX = 2048
OTHER_CLASS = "same_tokens_other_class"


def listed(plugin_id, row):
    """A fresh inventory hands the ID out again: whatever an earlier instance at these addresses reported is dropped."""
    from .parameter_data import forget
    forget(lambda pid: pid == plugin_id)
    _SEEN.pop(plugin_id, None)
    if len(_SEEN) >= _SEEN_MAX:
        _SEEN.pop(next(iter(_SEEN)))
    cid = row.get("class_id")
    _SEEN[plugin_id] = {"class_id": cid} if type(cid) is str else {}
    if row.get("channel_class") in ("instrument", "sampler"):
        _SEEN[plugin_id]["channel_class"] = row["channel_class"]


def _same_instance(plugin_id, now, reply):
    """None, or a note for the answer when an object of this instance is not the one of the previous read."""
    if plugin_id not in _SEEN:
        listed(plugin_id, {})
    seen = _SEEN[plugin_id]
    changed = [k for k, v in now.items() if v is not None and seen.get(k) not in (None, v)]
    if "class_id" in changed:
        raise _fail(f"{OTHER_CLASS}: this address now holds another plug-in. Refresh plugins_read_slots.", reply)
    seen.update((k, v) for k, v in now.items() if v is not None)
    return (f"Since the last read of this plugin_id Cubase replaced: {', '.join(changed)}. The values are current. If the plug-in "
            "was removed and loaded again, refresh plugins_read_slots.") if changed else None


def _fail(why, reply=None):
    return BridgeError("Cubase 16 instrument read could not be verified. " + why,
                       request_id=reply.get("id") if isinstance(reply, dict) else None, outcome="not_submitted")


def route(s, plugin_id, *, lane=False, table=False):
    """No fallback or silent relocation. Regular instrument builds keep their existing reader."""
    from ..facade import _PLUGIN_ID_RE
    parsed = _PLUGIN_ID_RE.fullmatch(plugin_id or "")
    if not parsed or parsed["kind"] != "instrument" or not enabled(s.only, lane=lane):
        return False
    p = s.project
    channel = parsed["ch"]
    address = channel.removeprefix(p.id + ".")
    _, _, serial = address.partition("-")
    if table and (lane or not tables(s.only, write=s.turn.tool == "plugin_parameters_set")):
        return False
    allowed = (s.turn.tool in ("plugin_parameters_read", "plugin_parameters_set") if table else
               s.turn.tool == "automation_read" or lane and s.turn.tool == "automation_edit"
               or not lane and s.turn.tool == "plugin_parameters_read")
    if (not allowed or
            not channel.startswith(p.id + ".") or
            not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}-[1-9][0-9]{0,9}", address) or
            int(serial) > 0xffffffff or parsed["slot"] != "0" or
            not _token(parsed["node"]) or not _token(parsed["ctrl"]) or parsed["node"] == parsed["ctrl"] or
            not _uint(p.pid, low=1) or not _uint(p.thread, low=1) or not _token(p.root) or
            p.wire != f"expected_pid={p.pid}:expected_root={p.root}"):
        raise _fail("Expected a current project, ordinary instrument and explicit instance ID.")
    return True


def check(s, reply, parsed, *, lane=False, table=False, page=None):
    from .host16_param_selection import check_read
    check_read(reply)
    instance = reply.get("instrument_read")
    whole, scanned = table_scope(reply, page) if table else (True, reply["parameter_count"])
    if not table and isinstance(instance, dict) and "table_read" in instance:
        raise _fail("Expected the explicit instrument ID form.", reply)
    cid = instance.get("class_id") if type(instance) is dict else None
    p = s.project
    if (not _matches(reply, ok=True, protocol=1, pid=p.pid, thread=p.thread, active_root=p.root,
                     plugin_kind="instrument", section="Instrument", slot_index=None, error=None,
                     controller_source="memory_access_getter_0x2068d20_reproduced",
                     controller_wrapper="VstEditController", controller_is_plugin_code=True,
                     hosting="in_process", plugin_fault=None,
                     same_instance_verified=True, table_complete=whole, requested_rows_complete=True,
                     value_source="IEditController", metadata_rows_scanned=scanned)
            or not _uint(reply.get("id"), 2**63-1, 1)
            or not _matches(reply.get("references"), exact=True, acquired=True, released=True)
            or not _matches(instance, slot_member=True, binding_unchanged=True, assignment_verified=False,
                            curve_normalization_verified=False, writes_enabled=False, observation_only=False)
            or type(cid) is not str or not re.fullmatch("[0-9A-F]{32}", cid) or cid == "0"*32
            or not _token(instance.get("slot_identity_token"))
            or instance["slot_identity_token"] in (parsed["node"], parsed["ctrl"])
            or ("parameter" in instance) != lane or "synth_binding_observation" in reply
            or any(k in reply and reply[k] is not False and not _uint(reply[k], 0)
                   for k in ("latched","faulted","submitted","mutation_submitted","executed",
                             "host_writes","selection_changed","result_unknown","setter_calls"))):
        raise _fail("SDK slot, class, instance, or read-only scope changed.", reply)
    role325 = _SEEN.get(s.turn.plugin_id, {}).get("channel_class")
    sampler325 = instance.get("channel_class") == "sampler"
    if sampler325 or role325 == "sampler":
        tool = getattr(s.turn, "tool", None)
        automation332 = (not table and (tool == "automation_read" or (lane and tool == "automation_edit"))
                         and sampler_lane332(s.only,cid))
        values325 = (not lane and (tool == "plugin_parameters_read" or
                     (table and tool == "plugin_parameters_set" and sampler_static329(s.only,cid))))
        if (not sampler325 or role325 == "instrument" or not sampler_enabled(s.only)
                or not (automation332 or values325) or reply.get("class_id", cid) != cid):
            raise _fail("Sampler Control requires a matching read-only sampler identity.", reply)
    tokens = instance.get("instance_tokens")
    if (type(tokens) is not dict or set(tokens) != {"controller_wrapper", "component_wrapper", "component"}
            or not _token(tokens["controller_wrapper"])
            or any(tokens[k] is not None and not _token(tokens[k]) for k in ("component_wrapper", "component"))):
        raise _fail("The instance identity is incomplete.", reply)
    note = _same_instance(s.turn.plugin_id, {"class_id": cid, "slot": instance["slot_identity_token"], **tokens}, reply)
    if note:
        reply["instance_note"] = note
    if table:
        proof = (s.turn.plugin_id, cid, reply["parameter_count"])
        if getattr(s.turn, "instrument_pp", proof) != proof:
            raise _fail("The controller class or parameter count changed mid-call.", reply)
        s.turn.instrument_pp = proof
        if note:
            s.turn.instrument_note = note
    if sampler325:
        _SEEN[s.turn.plugin_id]["channel_class"] = "sampler"
        s.turn.sampler_read325 = (cid, reply["parameter_count"])
        s.turn.sampler_write329 = sampler_static329(s.only, cid)
    if getattr(s.turn, "tool", None) == "plugin_parameters_set":
        from .host16_kpanel import check_before
        check_before(s, parsed[0], cid, reply)
    return cid, instance["slot_identity_token"]


def _static(flags):
    if type(flags) is not dict:
        return False
    if "instrument_static_v1" in flags:
        return (flags["instrument_static_v1"] is True and flags.get("instrument_static_priority_v1") is True
                and flags.get("instrument_lane_evidence_v1") is True)
    return flags.get("instrument_static_trial_v1") is True


def tables(only, *, write=False):
    """Scoped ordinary instrument tables, never a grant for sampler, slot power or automation."""
    flags = ((getattr(only, "status", None) or {}).get("read_chain") or {}).get("plugin_features") or {}
    return (type(flags) is dict and flags.get("instrument_sdk_table_v1") is True and enabled(only)
            and (not write or (_static(flags)
                               and flags.get("expected_before_f64") is True)))


def hint(only, answer):
    if not tables(only):
        return
    write = tables(only, write=True)
    flags = only.status["read_chain"]["plugin_features"]
    ordinary = write and flags.get("instrument_static_v1") is True
    answer.update(parameter_scope="table_static" if ordinary else "table_static_trial" if write else "table_read_only",
                  parameter_read_hint="plugin_parameters_read supports a name, an empty query with offset/limit, "
                                      "or exact IDs such as query='id:1,2'. The controller is checked on each read.",
                  static_parameter_edit=write, static_parameter_edit_trial=write and not ordinary)


def table_scope(reply, page):
    """Validate the scan extent, not just the number of rows that happened to answer."""
    count = reply["parameter_count"]
    first, end = (0, count) if page is None else (min(page[0], count), min(sum(page), count))
    proof = reply.get("instrument_read")
    if type(proof) is not dict or proof.get("table_read") is not True:
        raise _fail("No scoped instrument table proof.", reply)
    if page is not None:
        gaps = reply.get("skipped_rows", [])
        declared = reply.get("skipped_rows_count", 0)
        if (type(gaps) is not list or type(declared) is not int or declared != len(gaps)
                or any(type(row) is not dict or type(row.get("index")) is not int
                       or not first <= row["index"] < end
                       or row.get("skipped") not in {"info_result_nonzero", "duplicate_parameter_id",
                                                     "invalid_parameter_info_utf16"} for row in gaps)
                or len({row["index"] for row in gaps}) != len(gaps)
                or any(row.get("known") is not True or type(row.get("index")) is not int
                       or not _uint(row["id"]) for row in reply["parameters"])):
            raise _fail("Incomplete controller page or invalid skipped rows.", reply)
    return (first == 0 and end == count), end-first


def _declared_twice310(packet, rows):
    """Attach only the duplicate's own declaration. A VST value is keyed by ID."""
    declared = packet.get("duplicate_parameter_metadata", ())
    skipped = packet.get("skipped_rows", [])
    if not declared:
        return skipped
    if not isinstance(declared, list):
        raise _fail("Invalid duplicate SDK metadata.", packet)
    gaps = {g["index"] for g in skipped if g.get("skipped") == "duplicate_parameter_id"}
    by_id = {item["parameter_id"]:item for item in rows}
    expanded = {}
    for info in declared:
        if not isinstance(info, dict):
            raise _fail("Invalid duplicate SDK metadata.", packet)
        pid, idx, first = info.get("parameter_id"), info.get("index"), info.get("first_index")
        primary = by_id.get(pid) if type(pid) is int else None
        if (not primary or type(idx) is not int or idx not in gaps or idx in expanded
                or type(first) is not int or first != primary.get("index") or first >= idx):
            raise _fail("Duplicate SDK metadata disagrees with this page.", packet)
        # Source values are keyed by ID. Never use this declaration as a
        # second observed value, an edit witness or the primary's label.
        source = {"normalized_source":"shared_controller_id","normalized_source_index":first}
        primary.update(source)
        if primary.get("data") is True:
            expanded[idx] = {"id":pid, "parameter_id":pid, "index":idx, "title":info.get("title"),
                             "data":True, "value_why":primary.get("value_why"), "normalized":None}
            continue
        flags = info.get("flags")
        if (type(flags) is not int or type(info.get("unit_id")) is not int or
                type(info.get("step_count")) is not int or info["step_count"] < 0 or
                not isinstance(info.get("title"), str) or not isinstance(info.get("units"), str)):
            raise _fail("Invalid duplicate SDK metadata.", packet)
        expanded[idx] = {"id":pid,"parameter_id":pid,"index":idx, "title":info["title"],"units":info["units"],
                         "unit_id":info["unit_id"],"step_count":info["step_count"],
                         "default_normalized":info.get("default_normalized"),"normalized":primary["normalized"],
                         "can_automate":bool(flags & 1),"read_only":bool(flags & 2),"hidden":bool(flags & 16),**source}
    return [expanded.get(g["index"],g) for g in skipped]


def metadata(s, native, offset, limit):
    """Translate a checked page to Session16._bindings. Retain every unreadable SDK index."""
    from . import host16_values as values
    from .host16_param_selection import _row
    from .host16_parameter_before import remember
    if offset < 0 or not 1 <= limit <= 256:
        raise _fail("Invalid SDK page.")
    packet = values.read(s, f"{native}:section=Instrument:slot=0:child=0:ids=all:offset={offset}:limit={limit}",
                         instrument="table", metadata_only=True)
    count = packet["parameter_count"]
    rows = []
    from .parameter_data import ERROR
    for p in packet["parameters"]:
        if (p.get("known") is True and p.get("data") is True and p.get("value_why") == ERROR
                and p.get("normalized") is None and type(p.get("id")) is int
                and type(p.get("index")) is int and 0 <= p["index"] < count):
            rows.append({**p, "parameter_id": p["id"]})
            continue
        row = _row(p, count, False)
        row["id"] = row["parameter_id"]
        rows.append(row)
    rows.extend(_declared_twice310(packet, rows))
    rows.sort(key=lambda row: row["index"])
    if s.turn.tool == "plugin_parameters_set":
        remember(s, packet)
    return {**packet, "controller": {"parameter_count": count, "parameters": rows}}


def static_preflight(s, parsed, wanted):
    """One scoped ID read per 256 missing pre-values, only for a numeric intent with no PP1 plan yet."""
    from .host16_parameter_before import source
    from .param_display import parameter_values
    from .parameter_data import noted
    if (not tables(s.only, write=True) or s.turn.plugin_id != parsed[0]
            or not route(s, parsed[0], table=True)):
        raise _fail("This bridge can read ordinary instrument parameters but cannot make a static edit.")
    missing = list(dict.fromkeys(pid for pid in wanted if source(s, pid) is None))
    if missing:
        parameter_values(s, s.project, parsed[0], missing, steps=False)
    if not getattr(s.turn, "instrument_pp", None) or any(source(s, pid) is None and not noted(parsed[0], pid) for pid in wanted):      # data: named and skipped by the write
        raise _fail("No readable pre-value for every requested instrument parameter ID. Nothing was submitted.")
    from .host16_kpanel import verify_preflight
    verify_preflight(s,parsed[0],wanted)


def priority(s, parsed, wanted, titles, *, covered=None):
    """Read on: one existing owner inventory, no automatic lane creation or guessed key."""
    from .host16_instrument_lane import _lookup
    from .host16_session import FIRST_PLUGIN_KEY
    # 15 facade._plugin_lane_conflicts: an unreadable inventory is no conflict. The setter still checks the exact instance.
    if not enabled(s.only, lane=True):
        return []
    from .batch_scope import fresh_reads
    wanted = list(dict.fromkeys(wanted))
    reply, lanes, why, again = {}, [], None, False      # again: the list itself failed, so ask for the single lane
    first = covered is None
    try:
        with fresh_reads():
            reply, found = _lookup(s, parsed, "all")
        lanes = reply.get("lanes")
        if not isinstance(lanes, list) or found != bool(lanes):
            lanes, why, again = [], "incomplete lane list", True
    except BridgeError as exc:
        if getattr(exc, "host_exited", False):
            raise
        from .host16_reads import gap_reason
        why, was = gap_reason(exc), getattr(exc, "native_reply", None) or {}
        # A good reply that did not reach every track: the look at one lane cannot answer either.
        again = not (was.get("ok") is True and isinstance(was.get("owner_lookup"), dict) and was["owner_lookup"].get("complete") is False)
    # As on 15, check each requested ID on its own merits. An unrelated malformed
    # row cannot clear a real conflict. Only a complete clean read can seed reuse.
    clean = why is None and reply["owner_lookup"].get("complete") is True
    if not clean and why is None:       # the list is there, but not whole
        why = "incomplete lane list"
    current, bad = {}, set()
    for row in lanes:
        if (not isinstance(row, dict) or not _uint(row.get("native_key"), 0xffffffff, FIRST_PLUGIN_KEY)
                or not _uint(row.get("parameter_id")) or row["parameter_id"] != row["native_key"]-FIRST_PLUGIN_KEY
                or not _token(row.get("lane_ref")) or not _uint(row.get("point_count"))):
            clean, pid = False, row.get("parameter_id") if isinstance(row, dict) else None
            if _uint(pid) and row.get("native_key") == pid + FIRST_PLUGIN_KEY:
                bad.add(pid)
            else:
                why = why or "invalid row in the lane list"
            continue
        pid = row["parameter_id"]
        if row.get("points_error") or pid in current:
            clean = False
        if pid not in current or not current[pid]["point_count"]:
            current[pid] = row
    open_, unchecked = [pid for pid in wanted if (why or pid in bad) and (pid not in current or pid in bad and not current[pid]["point_count"])], {}
    earlier = getattr(s.turn, "curve_unchecked", None) or {}
    for pid in open_:       # not answered by the list: one look at exactly this lane, for a few parameters
        reason = why or "invalid row in the lane list"
        if not first and pid not in (covered or ()):        # a refresh is for the next write only. The others keep what is known of them
            if pid in earlier:
                unchecked[pid] = earlier[pid]
            continue
        try:
            if not again or not getattr(s.turn, "single_lanes", False):
                raise BridgeError(why)
            with fresh_reads():
                lane, present = _lookup(s, parsed, pid + FIRST_PLUGIN_KEY)
            points = lane.get("points") if isinstance(lane.get("points"), list) else []
            n = lane.get("stored_point_count") or lane.get("points_in_chain") or len(points)
            if present and (lane.get("lane_present") is not True or not _uint(n) or not n and lane.get("points_complete") is False):
                raise BridgeError(why)
            if present:
                current[pid] = {"native_key": pid + FIRST_PLUGIN_KEY, "point_count": n}
        except BridgeError as exc:
            if getattr(exc, "host_exited", False):
                raise
            unchecked[pid] = reason
    s.turn.curve_unchecked = {**{k: v for k, v in earlier.items() if k not in wanted}, **unchecked}
    conflicts = []
    for pid in wanted:
        q = current.get(pid)
        if q is None or not _uint(q.get("point_count")):
            continue        # 15: (row.get("point_count") or 0) > 0, only a lane seen with points is a conflict
        if q["point_count"]:
            conflicts.append({"channel": parsed["ch"], "parameter_key": f"native_{q['native_key']}",
                              "parameter_id": pid, "title": titles.get(pid),
                              "value_at_cursor": None, "point_count": q["point_count"]})
    if clean and covered is not None:
        covered.update(wanted)
    ctx = getattr(s.turn, "pp_priority", None)
    if ctx and ctx.get("owner_anchor_pending"):
        # _lookup already checked the live root, thread, owner pair, complete
        # double walk and request. Link this token only to this inventory.
        ctx["owner_anchor_pending"] = False
        token = reply.get("owner_history_before")
        if clean and _token(token):
            ctx["checked"] = set(wanted) - {row["parameter_id"] for row in conflicts}
            ctx["history"] = token
    return conflicts


_REFRESH = "instrument_priority_refresh_required"
_INSERT_REFRESH = "insert_priority_refresh_required"


def begin_priority(s, wanted, titles, read, *, insert=False):
    # Decided once per call, from the number asked for (15: up to 8). A refresh keeps it: no new answer half way through the writes.
    s.turn.single_lanes = len(dict.fromkeys(wanted)) <= 8
    chain = (s.only.status.get("read_chain") or {}).get("plugin_features") or {}
    key = "insert_static_priority_v1" if insert else "instrument_static_priority_v1"
    if chain.get(key) is not True:
        return
    # Per call and exact instance only. No lane cache across commands or user edits.
    owner_anchor = chain.get("instrument_priority_owner_history_v1") is True
    s.turn.pp_priority = {"remaining": dict.fromkeys(wanted), "checked": set(),
                          "insert_id": s.turn.plugin_id if insert else None,
                          "titles": titles, "history": None, "owner_anchor_capable": owner_anchor,
                          "owner_anchor_pending": bool(read and owner_anchor)}


def _priority_refusal(s, r, pid, witness, checked, token, *, target=None):
    """Only verified zero submission permits one recheck, always of the original slot."""
    from .host16_values import _normal
    from ..facade import _PLUGIN_ID_RE
    p = s.project
    insert = target is not None
    if insert:
        plugin_id = s.turn.pp_priority["insert_id"]
        cid = None
    else:
        plugin_id, cid, _ = s.turn.instrument_pp
    parsed = _PLUGIN_ID_RE.fullmatch(plugin_id or "")
    scope = r.get("insert_priority" if insert else "instrument_priority")
    rid = r.get("id")
    reason = _INSERT_REFRESH if insert else _REFRESH
    # A direct numeric Insert has no PP1 plan. Only its freshly read, bound
    # PP2 value may be used for a CAS on the continuation. No upfront listing.
    source_ok = (_normal(r.get("before_normalized")) and
                 (insert and all(k not in r for k in ("expected_before_checked","expected_before_matched",
                                                       "expected_before_normalized")) if witness is None else
                  _matches(r, expected_before_checked=True, expected_before_matched=True)
                  and _normal(r.get("expected_before_normalized"))
                  and r["before_normalized"] == r["expected_before_normalized"] == witness[1]))
    page = getattr(s.turn, "_checked_parameter_order454", ())
    def previous(q):
        return (q["id"] < rid or (q["id"] == rid and page and page[-1] is r
                and any(earlier is q for earlier in page[:-1])))
    prior_receipts = list(s.turn.parameter_receipts)
    prior_receipts.extend(e["unsubmitted_receipt"] for e in getattr(s.turn, "priority_refresh", ()))
    from .host16_contract import executed
    if (executed(r) or r.get("retry_automatically") is True
            or not parsed or plugin_id != s.turn.plugin_id or not _uint(rid,2**63-1,1)
            or (witness is not None and rid <= witness[0]) or not source_ok
            or (insert and (parsed["kind"] != "insert" or "instrument_class_id" in r or "instrument_priority" in r
                            or not _matches(r, channel_epoch=parsed["ch"].rpartition(".")[2].partition("-")[0],
                                            requested_bits=target)))
            or (not insert and (not _matches(r, instrument_class_id=cid) or "insert_priority" in r))
            or any(type(q.get("id")) is int and not previous(q) for q in prior_receipts)
            or not _matches(r, ok=False, operation="set_plugin_parameter", error=reason,
                            outcome="not_submitted", result_unknown=False, automatic_retry_allowed=False,
                            priority_continuation_after_lookup=True, journal_committed=True,
                            pid=p.pid, thread=p.thread, active_root=p.root, plugin_kind=parsed["kind"],
                            slot_index=int(parsed["slot"]) if insert else None,
                            channel_serial=int(parsed["ch"].rpartition("-")[2]), param_id=pid,
                            node_identity_token=parsed["node"], controller_identity_token=parsed["ctrl"],
                            same_instance_verified=True, setter_called=False, host_notification_attempted=False,
                            write_attempted=False, project_touched=False, host_calls_this_request=0)
            or not _matches(r.get("references"), controller_released=True)
            or not _matches(scope,checked_on=checked,prior_history=token,read_at_gate=True,
                            owner_refresh_required=True,history_after=None)
            # The gate explicitly sends JSON null if guardedHistory failed.
            # Missing fields, malformed tokens and same-token refusals are not evidence.
            or "history_before" not in scope
            or scope["history_before"] is not None and not _token(scope["history_before"])
            or checked and (not _token(token) or token == scope["history_before"])
            or any(r.get(k) is not None for k in ("handler_results","controller_set_result","after_controller",
                                                      "accepted_controller_normalized"))
            or any(r.get(k) for k in ("plugin_fault","faulted","latched","submitted","changed","executed",
                                     "host_writes","mutation_submitted","writes_performed","pending_receipt",
                                     "receipt_pending","setter_calls","deferred_pending","project_saved","edit_closed"))):
        s.turn.hold("set_plugin_parameter" if insert else "set_instrument_parameter", r)
        raise BridgeError("Conflicting " + ("insert" if insert else "instrument") +
                          " priority refusal. No continuation. Do not replay.",
                          outcome="unknown", request_id=rid)
    return scope.get("history_before")


def guarded_static(s, parsed, pid, witness, wire, checkpoint):
    """Only a verified, unsubmitted first phase can continue after an owner refresh."""
    ctx = s.turn.pp_priority
    insert = parsed["kind"] == "insert"
    if insert:
        if ctx.get("insert_id") != parsed[0] or pid not in ctx["remaining"]:
            raise BridgeError("Insert priority belongs to another request.", outcome="not_submitted")
        main, tail = wire, ":insert_priority=1"
    else:
        token329 = ":sampler_static=" if ":sampler_static=" in wire else ":instrument_static="
        main, cid = wire.rsplit(token329,1)
        tail = token329 + cid
    reason = _INSERT_REFRESH if insert else _REFRESH
    for phase in (0,1):
        checked = pid in ctx["checked"]
        token = ctx["history"] if checked else None
        guard = f":expected_read={int(checked)}" + (f":read_history={token}" if token else "")
        request = main + guard + tail
        try:
            reply = s.native(request, writes=True, checkpoint=checkpoint)
        except ValueError as exc:
            reply = getattr(exc, "reply", None)
            if not isinstance(reply, dict) or reply.get("error") not in (_REFRESH, _INSERT_REFRESH):
                raise
        if reply.get("error") not in (_REFRESH, _INSERT_REFRESH):
            # Continuation information only. The common PP2 validator still checks the result
            # and stops further operations on an uncertain gesture, wrong instance or prior value.
            if reply.get("ok") is True:
                ctx["remaining"].pop(pid, None)
                hint = reply.get("insert_priority" if insert else "instrument_priority")
                if (type(hint) is dict
                        and _matches(hint, checked_on=checked, prior_history=token, owner_refresh_required=False)):
                    start, end = hint.get("history_before"), hint.get("history_after")
                    # A no-op has no gesture gate or end sample. Its existing h0 can still
                    # establish or contradict the previous anchor for the next target.
                    moved = (_token(start) and ((token is not None and start != token)
                                                or (_token(end) and end != start)))
                    # An unchanged value never enters the gesture gate. If
                    # its h0 was explicitly lost, ask only at the NEXT real
                    # setter, and only when Read is on. No retry of this item.
                    noop_lost = (checked and token is not None and "history_before" in hint
                                 and start is None and reply.get("write_attempted") is False)
                    if moved or noop_lost or (reply.get("write_attempted") is True and hint.get("read_at_gate") is not True):
                        # Invalidate the prior inventory, including when h0 -> h1 moved inside
                        # this gesture. The next native gate requests a lookup only if R is on.
                        ctx["checked"].clear()
                        ctx["history"] = None
                    elif checked and _token(start):
                        ctx["history"] = start
                    # No h0: retain any older checked anchor. Never bless h1 in isolation.
            return reply
        now = _priority_refusal(s, reply, pid, witness, checked, token,
                                target=wire.split(":",5)[4] if insert else None)
        s.turn.check_write()
        events = getattr(s.turn,"priority_refresh",None)
        if events is None:
            events = s.turn.priority_refresh = []
        event = {"parameter_id": pid, "unsubmitted_receipt": reply, "continued": False}
        events.append(event)
        if phase:
            return {**reply, "error": reason.removesuffix("refresh_required")+"changed_again_no_continuation"}
        # Observe the exact owner once for the rest of the batch. A sibling with an active
        # curve does not veto this value. Recheck that sibling only if it is later requested.
        remaining = tuple(ctx["remaining"])
        # Keep a valid gate h0. If unavailable, drop the stale anchor
        # and sample once on this same owner lookup. priority() accepts
        # only a validated stamp. Old bridges and a second null keep v1.
        ctx["history"] = now
        ctx["owner_anchor_pending"] = now is None and ctx.get("owner_anchor_capable") is True
        # Unreadable is not a veto on this control. It is not evidence of
        # an empty curve on the next control. Keep the single submitted writer.
        covered = {pid}
        conflicts = priority(s, parsed, remaining, ctx["titles"], covered=covered)
        ctx["checked"] = covered - {row["parameter_id"] for row in conflicts}
        active = [q for q in conflicts if q["parameter_id"] == pid]
        if active:
            from ..facade16 import session_mixer
            from .batch_scope import fresh_reads
            with fresh_reads():
                still_on = session_mixer(s).raw(parsed["ch"],"readEnable")
            if still_on:
                event["active_curve"] = active[0]
                return {**reply, "error":"automation_curve_has_priority", "active_curve":active[0]}
            ctx["checked"].clear()
        if insert and witness is None:
            from .host16_parameter_before import suffix
            witness = (reply["id"], float(reply["before_normalized"]))
            main += suffix(witness)
            ctx["continuation_before"] = witness
        event["continued"] = True
    raise AssertionError("At most one continuation")


