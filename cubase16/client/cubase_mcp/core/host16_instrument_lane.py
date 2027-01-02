"""Automation lanes of one plug-in instance: ordinary instrument or insert effect, on any track (Cubase 16, read only).

A lane is found by its owner (device and controller), then the same instance is read through its SDK controller.
Both replies must name the same project, instance and native key; an instrument also the same parameter object.
The answers have the shape of the Cubase 15 client (core/automation.py read_plugin_automation_points / _lanes).
"""
from __future__ import annotations

from types import SimpleNamespace

from . import host16_reads as R
from .host16_insert_identity import _matches, _token, _uint
from .host16_instrument_values import _fail, enabled, route
from .mailbox import BridgeError

NO_LANE = "no_lane_for_current_plugin_instance_and_parameter"
RAW_VALUES = ("native_raw_value is the number Cubase stores in the lane, within native_value_range. It is not a 0..1 value: "
              "do not pass it to automation_edit.")
_SAME = ("parameter_identity_token", "native_min", "native_max", "value_mode")
_CHANGED = {"plugin_lane_owner_controller_differs", "plugin_lane_owner_device_unread",
            "channel_automation_scope_changed_during_points_read"}
_PROGRAM_CHANGE = 1 << 15             # 15: plugin-automation-section-core.hpp:83


def _served(s, parsed, plugin_id):
    if parsed["kind"] == "instrument":
        return route(s, plugin_id, lane=True)
    if parsed["kind"] not in ("insert", "modulator", "strip") or not enabled(s.only, lane=True):
        return False
    from .host16_values import _SECTIONS
    s._plugin_slot(_SECTIONS[parsed["kind"]], int(parsed["slot"]))
    if not parsed["ch"].startswith(s.project.id + ".") or not _token(parsed["node"]) or not _token(parsed["ctrl"]):
        raise _fail("Expected a current project and an explicit instance ID.")
    return True


def _forms(s, instrument):
    """How the controller of an instrument may be read on this build: (explicit IDs, the one-parameter lane form).
    None = the ordinary reader, as for an insert effect: once plug-in writing is open it serves instruments too."""
    from .host16_plugin_lane import features
    if not instrument or features(s.only).get("instrument") is True:
        return None, None
    return ("read" if enabled(s.only) else "lane"), "lane"


def _controller(s, request, form):
    from . import host16_values as values
    from .host16_param_selection import check_read
    if form:
        return values.read(s, request, instrument=form)
    got = values.read(s, request)
    check_read(got)
    return got


def _unseen(lookup):
    n = lookup.get("tracks_of_unconfirmed_kind")
    return (f" All {lookup.get('tracks_checked')} tracks were searched; {n} are of a kind whose lane list has not yet been "
            "compared with Cubase 15.") if n else ""


def _curve(p):
    """The lane side alone is complete: one native parameter with this key under the lane's own device."""
    return (_token(p.get("parameter_identity_token")) and _uint(p.get("value_mode")) and R._num(p.get("native_min"))
            and R._num(p.get("native_max")) and p["native_min"] < p["native_max"])


def _lookup(s, parsed, key):
    """One owner lookup. key: a native key or "all". A lane that was found is right even when a track kind the bridge cannot
    look into exists (complete=false); "no lane" is only an answer when every track was looked into."""
    p, every = s.project, key == "all"
    name = key if every else f"native_{key}"
    R._require(s.only, R.LANE)
    priority = getattr(getattr(s, "turn", None), "pp_priority", None)
    history = ":priority_history=1" if every and priority and priority.get("owner_anchor_pending") else ""
    reply = s.real.call(f"{R.LANE}:{p.wire}:track_id=owner:parameter_key={name}"
                        f":owner_node={parsed['node']}:owner_controller={parsed['ctrl']}{history}")
    error = reply.get("error") if isinstance(reply, dict) else None
    if error in _CHANGED:
        refresh = "channel_strip_read" if parsed["kind"]=="strip" else "plugins_read_slots"
        raise BridgeError(f"The plug-in instance or its automation changed ({error}). Refresh {refresh}.",
                          request_id=reply.get("id"), outcome="not_submitted")
    ok = every or error != NO_LANE
    found = reply.get("owner_lookup") if isinstance(reply, dict) else None
    present = isinstance(found, dict) and found.get("matches") == 1
    if (not isinstance(reply, dict) or not _matches(reply, ok=ok, pid=p.pid, thread=p.thread, active_root=p.root,
                                                   observed_pid=p.pid, observed_walks_equal=True, parameter_key=name,
                                                   owner_node=parsed["node"], owner_controller=parsed["ctrl"],
                                                   mutation_submitted=False, memory_only=True, host_writes=0,
                                                   host_calls_this_request=0)
            or not _uint(reply.get("id"), 2**63-1, 1)
            or not _matches(found, scope="all_tracks", matches=int(present), observation_only=False)
            or found.get("complete") is not True and not (present and found.get("complete") is False)
            or not every and present != ok
            or present and not _token(reply.get("track_ref"))
            or not every and present and (not _matches(reply, lane_present=True, requested_plugin_owner_matched=True)
                                          or not R._automation_reply_matches(reply, p))):
        raise R._refused(R.LANE, reply if isinstance(reply, dict) else {}, s.only,
                         "Use automation_read(target='channel_keys', channel=...) to inspect this track's native lanes.")
    return reply, present


def _switches(s, reply, read_error=None):
    """15's automation_read_write: Read / Write of the track that carries the lane. It never spoils the lane itself."""
    from .host16_mixer import automation_switches
    if read_error is not None:
        return automation_switches(s, reply["track_ref"], read_error=read_error)
    try:
        return automation_switches(s, reply["track_ref"])
    except (BridgeError, ValueError) as exc:
        return {**R.automation_ids(f"{s.project.id}.{reply['track_ref']}"), "read": None, "write": None, "error": str(exc)}


def _point(p, grid, tempo):
    """15's point (core/automation.py _public_plugin_point, facade.py _annotate_automation_time), plus the stored number."""
    from ..facade import CubaseStudio
    from ..musical_notation import format_tick_position, tick_literal
    row = {"id": p.get("point_id"), "project_seconds": p.get("project_seconds")}
    if "normalized" in p:
        row["normalized"] = p["normalized"]
    row.update(shape_kind=p.get("shape_kind"), shape_parameters=p.get("shape_xyw"), native_raw_value=p.get("native_raw_value"))
    if R._num(p.get("project_tick")):
        row["project_tick"] = p["project_tick"]
    if p.get("curve_shape") is not None:
        row["curve_shape"] = p["curve_shape"]
    if row["project_seconds"] is not None:
        CubaseStudio._annotate_automation_time(row, row["project_seconds"], grid, tempo)
    elif row.get("project_tick", -1) >= 0:            # same members, without the seconds this track kind does not have yet
        tick = row["project_tick"]
        row["at"] = at = {"tick": tick, "tick_position": tick_literal(tick)}
        row["exact_position"] = at["tick_position"]
        if grid is not None:
            q = format_tick_position(grid, tick)
            at["bbt"] = q["formatted"]
            row.update(position=q["formatted"], bar=q["bar"], beat=q["beat"], tick=q["tick"])
        if tempo is not None:
            row["bpm"] = tempo.bpm_at_tick(tick)
    return row


def _displays(s, instrument, plugin_id, parameter_id, points):
    from . import host16_values as values, param_display
    form = {"instrument": "lane"} if instrument else {}
    view = SimpleNamespace(call=lambda op: values.read(s, op.removeprefix(values.OP + ":"), **form))
    project = SimpleNamespace(id=s.project.id, wire=s.project.wire, supports=lambda _: True)
    return param_display.automation_displays(view, project, plugin_id, parameter_id, points)


def _step(points, info):
    """15: step_index and option on the points of a stepped lane."""
    for row in points:
        if row.get("normalized") is not None:
            row["step_index"] = round(row["normalized"] * info["step_count"])
            row["option"] = row.get("display")


def _all(s, parsed, plugin_id, *, for_return=False):
    """15's inventory: which parameters of this instance already carry a lane."""
    from .host16_param_selection import _row
    from .host16_session import FIRST_PLUGIN_KEY
    from . import param_display
    reply, present = _lookup(s, parsed, "all")
    strip = parsed["kind"] == "strip"
    if strip and not R._automation_reply_matches(reply, s.project):
        raise _fail("Channel Strip automation ownership changed during the read.", reply)
    if (for_return or strip) and reply.get("reply_truncated"):
        raise _fail("Incomplete owner inventory (reply_truncated).", reply)
    lanes = reply.get("lanes")
    if (not isinstance(lanes, list) or present != bool(lanes)
            or any(not isinstance(q, dict) or not _uint(q.get("native_key"), 0xFFFFFFFF, FIRST_PLUGIN_KEY)
                   or q.get("parameter_id") != q["native_key"] - FIRST_PLUGIN_KEY or not _token(q.get("lane_ref"))
                   or q.get("point_count") is not None and not _uint(q["point_count"]) for q in lanes)
            or len({q["native_key"] for q in lanes}) != len(lanes)):
        raise _fail("The lane list of this plug-in is not valid.", reply)
    head, instrument = param_display._head(s.project, plugin_id), parsed["kind"] == "instrument"
    ids, last, count, rows, requests = [q["parameter_id"] for q in lanes], reply["id"], None, {}, [str(reply["id"])]
    form, _ = _forms(s, instrument)
    one, note = form == "lane", None                  # only the one-parameter form is open for instruments
    if one and not ids:
        raise _fail("No lane was found, but this build cannot confirm that the instrument is still the one plugin_id names. "
                    "Refresh plugins_read_slots, or ask for one parameter with parameter_id.", reply)
    size = 1 if one else 256
    for i in range(0, len(ids) or 1, size):
        part = ids[i:i+size]
        got = _controller(s, f"{head}:ids=" + (",".join(map(str, part or [0])) if part or form else "all:offset=0:limit=1"), form)
        note = got.get("instance_note") or note
        if not _uint(got.get("id"), 2**63-1, 1) or got["id"] <= last or count not in (None, got["parameter_count"]):
            raise _fail("The controller changed or was not read after the lanes.", got)
        last, count = got["id"], got["parameter_count"]
        requests.append(str(got["id"]))
        rows.update({p["id"]: p for p in got["parameters"] if p.get("known") is True})
    found = []
    for q in lanes:
        p = rows.get(q["parameter_id"])
        meta = _row(p, count, False) if p else {}
        found.append({"parameter_id": q["parameter_id"], "title": meta.get("title"), "point_count": q.get("point_count"),
                      "writer_eligible": bool(meta) and meta["can_automate"] and not (
                          meta["read_only"] or meta["hidden"] or p["flags"] & _PROGRAM_CHANGE), "_at": meta.get("index", count)})
    found.sort(key=lambda q: q.pop("_at"))            # 15 lists them in the plug-in's own order
    out = {"plugin_id": plugin_id, "section": {"instrument":"Instrument", "modulator":"Modulators", "strip":"Strips"}.get(parsed["kind"],"Inserts"), "parameter_count": count,
           "automated_parameters": found, "lanes_not_checkable": 0, "request_ids": requests, "read_only": True,
           "read_only_scope": "this_call"}
    if for_return:
        # Keep the SDK page and the owner inventory. No second track or Read/Write walk.
        by_key = {q["parameter_id"]: q["lane_ref"] for q in lanes}
        for item in found:
            item["lane_ref"] = by_key[item["parameter_id"]]
        out["track_ref"] = reply.get("track_ref")
        if reply["owner_lookup"]["complete"] is False:
            out["lanes_not_checkable"] = 1  # one inventory gap, not an inferred count of lanes
            out["uncovered_tracks"] = reply["owner_lookup"].get("tracks_not_covered")
        return out
    if strip:
        # This walk identifies the owner first. A coverage gap does not tell
        # how many additional parameters there are or whether they have points.
        out["owner_inventory_complete"] = reply["owner_lookup"]["complete"]
        if not out["owner_inventory_complete"]:
            out["lanes_not_checkable"] = 1  # one inventory gap, as in for_return
            out["uncovered_tracks"] = reply["owner_lookup"].get("tracks_not_covered")
        missing = [pid for pid in ids if pid not in rows]
        if missing:
            out["unresolved_parameter_ids"] = missing
    said = _unseen(reply["owner_lookup"]).strip()
    if reply["owner_lookup"]["complete"] is not True:
        said = ("A track of a kind this bridge cannot look into exists. The lanes above are on the track that carries this plug-in's "
                "automation. " + said).strip()
    if said:
        out["note"] = said
    if note:
        out["instance_note"] = note
    out["automation_read_write"] = (_switches(s, reply) if present else
                                    {**R.automation_ids(None, parsed["ch"]), "read": None, "write": None,
                                     "note": "No lane, so no track was looked up. mixer_read shows Read/Write of the channel."})
    return out


def read(s, parsed, parameter_id, *, for_return=False):
    """None: not this route. Otherwise the lane, the list of lanes (parameter_id None), or 15's lane_exists=False answer
    after the instance is confirmed."""
    from .host16_session import FIRST_PLUGIN_KEY
    from . import param_display
    if not enabled(s.only, lane=True):
        return None                   # switched off: the caller's own refusal is unchanged
    plugin_id = s.turn.plugin_id
    if not _served(s, parsed, plugin_id):
        return None
    if parameter_id is None:
        return _all(s, parsed, plugin_id, for_return=for_return)
    from .host16_modulator_data import refuse
    refuse(s, plugin_id, [parameter_id])
    if type(parameter_id) is not int or not 0 <= parameter_id <= 0xFFFFFFFF - FIRST_PLUGIN_KEY:
        raise ValueError("Use the parameter ID from plugin_parameters_read.")
    key = FIRST_PLUGIN_KEY + parameter_id
    lane, present = _lookup(s, parsed, key)
    # The SDK read comes second: an instance replaced after the lane walk no longer answers for this address.
    query = f"{param_display._head(s.project, plugin_id)}:ids={parameter_id}"
    instrument = parsed["kind"] == "instrument"
    ids, exact = _forms(s, instrument)
    form = exact if present else ids              # without a lane there is no native parameter to compare, only the instance to confirm
    sdk = _controller(s, query, form)
    return _confirmed(s, plugin_id, parameter_id, key, lane, present, sdk, form, for_return=for_return)


def _confirmed(s, plugin_id, parameter_id, key, lane, present, sdk, form, *, for_return):
    """One matched owner walk and one later row of the controller page, after SDK verification."""
    from .host16_param_selection import _row
    from .host16_plugin_lane import features
    native = sdk["instrument_read"]["parameter"] if form == "lane" else None
    if not _uint(sdk.get("id"), 2**63-1, 1) or sdk["id"] <= lane["id"]:
        raise _fail("The controller was not read after the lane.", sdk)
    if native is not None and (not _matches(native, sdk_id=parameter_id, native_key=key, owner_field_is_device=True,
                                                page_key_matched=True)
            or not _token(native.get("parameter_identity_token")) or not _uint(native.get("value_mode"))
            or not R._num(native.get("native_min")) or not R._num(native.get("native_max"))
            or native["native_min"] >= native["native_max"]):
        raise _fail("The controller parameter and its automation key disagree.", sdk)
    row = _row(sdk["parameters"][0], sdk["parameter_count"], False)
    from .host16_named import verify
    verify(plugin_id,parameter_id,row["title"],sdk)
    blocked = [reason for reason, hit in (
        ("not_automatable", not row["can_automate"]), ("read_only", row["read_only"]),
        ("hidden", row["hidden"])) if hit]
    if for_return and (row["parameter_id"] != parameter_id or
                       (not present and sdk["parameters"][0]["flags"] & _PROGRAM_CHANGE)):
        raise _fail("The SDK parameter is different or cannot receive automation.", sdk)
    if blocked and not present:
        raise _fail("This parameter cannot be automated.", sdk)
    again = {"instance_note": sdk["instance_note"]} if sdk.get("instance_note") else {}
    current = {k: row[k] for k in ("title", "units", "step_count", "normalized")}
    from .host16_plugin_lane import keyed_lane_writer
    if not present:
        if keyed_lane_writer(s.only) and not sdk["parameters"][0]["flags"] & _PROGRAM_CHANGE:
            again.update(edit_route="scoped_controller_id", writer_eligible=True, edit_scope="controller_only",
                         edit_note="Use automation_edit(add_points) directly. The owner and track are resolved at edit time.")
        note = "This parameter has no automation lane yet, so it has no points." + _unseen(lane["owner_lookup"])
        return {"plugin_id": plugin_id, "parameter_id": parameter_id, "lane_exists": False, "points": [], "note": note,
                "current_controller_value": current, "read_only": True, "read_only_scope": "this_call", **again}
    curve = lane.get("native_parameter_evidence")
    if not _matches(curve, native_key=key, owner_field_is_device=True, raw_only=True) or (
            any(curve.get(k) != native[k] for k in _SAME) if native is not None else not _curve(curve)):
        why = lane.get("native_parameter_evidence_why") or "a different native parameter"
        raise _fail(f"The lane and the controller parameter are not proven to be the same ({why}).", sdk)
    # A pre-existing lane can outlive the controller's write flags. Expose the
    # observation only after the same owner, parameter, frame and point checks.
    # Keep the write policy in host16_plugin_lane.resolve_many unchanged.
    if blocked and (not _token(lane.get("lane_ref")) or row["parameter_id"] != parameter_id):
        raise _fail("The existing automation lane or SDK parameter was not identified.", lane)
    # _point uses the tempo for BPM as well as the meter for labels. An
    # existing empty lane needs neither. Its owner and R/W are still read.
    grid = tempo = None
    if not for_return and lane.get("points"):
        grid, tempo, _why = R.time_base(s.real, s.project, s.only)
    base = R.lane_result(lane, s.project, lane["track_ref"], None, f"native_{key}", s.only, grid)
    if base["points"] is None or not base["points_complete"] or not _token(lane.get("frame")):
        raise _fail(f"The points of this lane are not complete ({lane.get('points_error') or 'no reason given'}).", lane)
    if blocked:
        ids = [p.get("point_id") for p in base["points"]]
        if (lane.get("points_error") or lane.get("points_incomplete_reason")
                or any(not _token(i) for i in ids) or len(set(ids)) != len(ids)):
            raise _fail("The existing automation point list is incomplete or ambiguous.", lane)
    if for_return:
        # Owner, native key, current controller and complete lane proved above.
        # Keep property evidence and the native clock, skip presentation-only reads.
        from .host16_return_lanes import _frame
        eligible = not blocked and not sdk["parameters"][0]["flags"] & _PROGRAM_CHANGE
        return _frame(lane, base, row, parameter_id, eligible)
    points = [_point(p, grid, tempo) for p in base["points"]]
    played = bool(points) and all("normalized" in p for p in points)
    legacy = [p for p in points if p["native_raw_value"] > 1] if played and not row["step_count"] else []
    for p in legacy:
        p["stored_value_out_of_range"] = p["native_raw_value"]
    shown = _displays(s, form == "lane", plugin_id, parameter_id, points) if played else {}
    if shown.get("point_display_status") == "current_only":
        current["unit_id"] = row["unit_id"]
        text = sdk["parameters"][0].get("display")
        if isinstance(text,str) and text.strip():
            current["display"] = text
    unedited = all(p.get("generic_property_store_token") == "0" for p in base["points"])
    by_id = keyed_lane_writer(s.only) and (played or not points)
    writable = (not blocked and not sdk["parameters"][0]["flags"] & _PROGRAM_CHANGE
                and (features(s.only).get("parameter_route_confirmed") is True or by_id))
    out = {"plugin_id": plugin_id, "parameter_id": parameter_id,
           "lane_id": f"{plugin_id}.parameter.{parameter_id}.{lane['lane_ref']}", "revision": lane["frame"],
           "frame": lane["frame"], "read_only_scope": "this_call", "editable_scope": "automation_lane",
           "editable": unedited and writable, "time_unit": "project_seconds" if base["seconds_qualified"] else base["time_unit"],
           "value_unit": "SDK_normalized" if played or not points else base["value_unit"], "points": points}
    if blocked:
        out.update(writer_eligible=False, edit_unavailable_why="controller_parameter_" + blocked[0],
                   controller_write_restrictions=blocked)
    elif not writable:
        out["edit_unavailable_why"] = ("program_change_parameter" if sdk["parameters"][0]["flags"] & _PROGRAM_CHANGE
                                      else "plugin_parameter_route_unconfirmed_on_build")
    elif by_id and unedited:
        out.update(edit_route="scoped_controller_id", writer_eligible=True, edit_scope="controller_only")
        if base.get("track_nested"):
            out.update(editable=None, edit_note="The parameter accepts automation. This nested track still needs the native edit preview.")
    elif not unedited:
        out["edit_unavailable_why"] = "unresolved_point_properties"
    if row["step_count"]:
        out["steps"] = row["step_count"] + 1
        _step(points, row)
    if legacy:
        out["repair_hint"] = f"{len(legacy)} point(s) {[p['id'] for p in legacy[:8]]} hold a value above 1 and play as 1.0."
    out.update(shown)
    out.setdefault("parameter_info", {k: row[k] for k in ("title", "step_count", "units")})
    if not played and points:
        out["normalized_unavailable_why"] = (lane.get("value_codec") or {}).get("why") or "not served"
        out["value_convention"] = RAW_VALUES
    for k in ("seconds_unavailable_why", "settled_by", "track_nested"):
        if base.get(k):
            out[k] = base[k]
    out.update(lane_exists=True, points_complete=True, seconds_qualified=base["seconds_qualified"], read_only=True,
               track_ref=lane["track_ref"], owner_lookup=lane["owner_lookup"],
               native_value_range={"min": curve["native_min"], "max": curve["native_max"], "mode": curve["value_mode"]},
               current_controller_value=current, automation_read_write=_switches(s, lane), **again)
    return out
