"""PP1 reads for an existing, explicitly identified instance. Never load or switch a preset."""
from __future__ import annotations

import re

from . import host16_preset_file as files
from .mailbox import BridgeError

PROGRAMS = "inspect_plugin_program_lists"
SNAPSHOT = files.SNAPSHOT
_FLAGS = {PROGRAMS: "sdk_programs_v1", SNAPSHOT: "sdk_snapshot_v1"}


def enabled(only, op):
    flags = (only.status.get("read_chain") or {}).get("plugin_features")
    return op in _FLAGS and isinstance(flags, dict) and flags.get(_FLAGS[op]) is True


def _bad(reason, request_id=None):
    return BridgeError(f"Cubase 16 SDK read: {reason}. No preset or parameter change was sent.",
                       outcome="not_submitted", request_id=request_id)


def _ordinary(s, section, row):
    """Scoped PP1 only after the same instrument binding used to address the state read."""
    if section != "Instrument" or getattr(getattr(s, "turn", None), "tool", "") != "plugin_slot_control":
        return False
    from .host16_plugin_lane import features
    from .host16_instrument_values import slot_instance, tables
    return (features(s.only).get("instrument_preset_read_v1") is True and tables(s.only)
            and slot_instance(row) and bool(row.get("slot_identity_token")))


def _sampler325(s, section, row, payload):
    from .host16_instrument_values import sampler_instance
    tool = "instrument_preset_load" if payload else "plugin_slot_control"
    return (section == "Instrument" and getattr(getattr(s, "turn", None), "tool", "") == tool
            and enabled(s.only, SNAPSHOT) and sampler_instance(s.only, row)
            and bool(row.get("slot_identity_token")))


def _target(s, plugin_id, *, instrument_row=None, sampler325=False, display_copy=False):
    from ..facade import _PLUGIN_ID_RE
    p = s.project
    fixed = getattr(s.turn, "plugin_id", "")
    m = _PLUGIN_ID_RE.fullmatch(plugin_id or "")
    if (fixed and fixed != plugin_id or not m or m["kind"] not in ("insert", "instrument", "strip", "modulator")
            or not m["ch"].startswith(p.id+".")
            or not all(re.fullmatch("[1-9a-f][0-9a-f]{0,15}", m[k]) for k in ("node", "ctrl"))):
        raise _bad("use the current plugin_id from plugins_read_slots")
    native = m["ch"][len(p.id)+1:]
    if not re.fullmatch("[1-9a-f][0-9a-f]{0,15}-[1-9][0-9]{0,9}", native):
        raise _bad("invalid channel epoch and serial")
    kind, slot = m["kind"], int(m["slot"])
    section = {"instrument": "Instrument", "strip": "Strips", "modulator": "Modulators"}.get(kind, "Inserts")
    if display_copy:
        from .host16_plugin_lane import features
        if (kind!="instrument" or slot!=0 or sampler325 or instrument_row is not None or
                features(s.only).get("instrument_display_copy_v1") is not True):
            raise _bad("no owner-scoped instrument display reader")
    elif instrument_row is not None:
        if (kind != "instrument" or slot != 0 or not (sampler325 or _ordinary(s, section, instrument_row))
                or instrument_row.get("track_id") != native or instrument_row.get("active_root") != p.root
                or instrument_row["node_identity_token"] != m["node"]
                or instrument_row["controller_identity_token"] != m["ctrl"]):
            raise _bad("the bound primary instrument changed")
    elif kind != "strip":
        s._plugin_slot(section, slot)
    elif slot > 5:
        raise _bad("a channel strip has slots 0..5")
    return native, section, slot, kind, m["node"], m["ctrl"]


def _read(s, op, plugin_id, options="", *, payload=False, instrument_row=None, sample_ref=False):
    if not enabled(s.only, op):
        raise _bad("this bridge does not advertise "+op)
    sampler325 = (op == SNAPSHOT and instrument_row is not None
                  and _sampler325(s, "Instrument", instrument_row, payload))
    if sample_ref and (not sampler325 or payload):
        raise _bad("sample reference needs a bound Sampler Control inspection")
    if instrument_row is not None and payload and not sampler325:
        raise _bad("a scoped instrument inspection cannot return state bytes")
    target = _target(s, plugin_id, instrument_row=instrument_row, sampler325=sampler325)
    reply = _bound_read(s, op, *target, options=options, payload=payload or sample_ref)
    if instrument_row is not None:
        from .host16_insert_identity import _matches
        if sampler325 and not _matches(reply.get("instrument_read"), channel_class="sampler"):
            raise _bad("Sampler Control read returned another channel class", reply.get("id"))
        if not _matches(reply.get("instrument_read"), slot_member=True, binding_unchanged=True,
                        class_id=instrument_row["class_id"], slot_identity_token=instrument_row["slot_identity_token"],
                        writes_enabled=False, observation_only=False):
            raise _bad("the instrument class, slot or read-only binding changed", reply.get("id"))
    return reply


def _display_copy(s, plugin_id):
    """Bound primary instrument read, no archive, receipt, editor or export."""
    target = _target(s,plugin_id,display_copy=True)
    r = _bound_read(s,SNAPSHOT,*target,display_copy=True)
    from .host16_instrument_values import _SEEN, _token
    b = r.get("instrument_read") or {}
    cid=r.get("class_id")
    seen=_SEEN.get(plugin_id,{})
    proof=getattr(s.turn,"instrument_pp",None)
    if (not isinstance(b,dict) or b.get("binding_unchanged") is not True or b.get("slot_member") is not True
            or b.get("observation_only") is not False or b.get("writes_enabled") is not False
            or not _token(b.get("slot_identity_token")) or b["slot_identity_token"] in target[-2:]
            or type(cid) is not str or not re.fullmatch("[0-9A-F]{32}",cid) or cid=="0"*32
            or b.get("class_id")!=cid or proof and proof[:2]!=(plugin_id,cid)
            or seen.get("channel_class")=="sampler"
            or b.get("channel_class") not in (None,"instrument") or r.get("display_copy") is not True):
        raise _bad("The instrument binding changed before the display read.", r.get("id"))
    tokens=b.get("instance_tokens")
    if (type(tokens) is not dict or set(tokens)!={"controller_wrapper","component_wrapper","component"}
            or not _token(tokens.get("controller_wrapper"))
            or any(x is not None and not _token(x) for x in tokens.values())):
        raise _bad("The display reader could not establish the instrument identity.",r.get("id"))
    now=dict(class_id=cid,slot=b["slot_identity_token"],**tokens)
    if any(seen.get(k) not in (None,v) for k,v in now.items()):
        raise _bad("The instrument changed while resolving a display value.",r.get("id"))
    return r


def _bound_read(s, op, native, section, slot, kind, node, ctrl, *, options="", payload=False, display_copy=False):
    p = s.project
    table = s.ladder.table().raw
    rows = [row for row in table.get("operation_levels") or () if isinstance(row,dict) and row.get("operation") == op]
    if (len(rows) != 1 or rows[0].get("refused") or type(rows[0].get("level")) is not int
            or rows[0]["level"] != 1 or rows[0].get("switch") != "set_plugin_parameter_level"
            or table.get("pid", p.pid) != p.pid or table.get("thread", p.thread) != p.thread):
        raise _bad("no scoped PP1 read declaration for "+op)
    head = f"{op}:{native}:section={section}:slot={slot}:child=0"
    guard = f":{p.wire}:node={node}:controller={ctrl}"
    if display_copy and (op!=SNAPSHOT or options or payload or kind!="instrument" or slot!=0):
        raise _bad("Expected one bound instrument formatter read.")
    suffix = ":display_copy=1" if display_copy else ":payload=1" if payload else ""
    r = s.native(head+options+guard+suffix)
    if not isinstance(r, dict):
        raise _bad("invalid reply")
    if r.get("ok") is not True:
        raise _bad(str(r.get("error") or "native read declined"), r.get("id"))
    if (r.get("operation") != op or r.get("same_instance_verified") is not True or r.get("read_only") is not True
            or r.get("active_root") != p.root or r.get("pid") != p.pid or r.get("thread") != p.thread
            or r.get("channel_serial") != int(native.partition("-")[2]) or r.get("channel_epoch") != native.partition("-")[0]
            or r.get("section") != section or r.get("plugin_kind") != kind
            or "slot_index" not in r or r["slot_index"] != (None if kind == "instrument" else slot)
            or r.get("node_identity_token") != node or r.get("controller_identity_token") != ctrl
            or r.get("controller_wrapper") != "VstEditController" or r.get("hosting") != "in_process"
            or (kind not in ("strip", "modulator") and r.get("controller_is_plugin_code") is not True) or r.get("plugin_fault") is not None
            or r.get("references") != {"acquired": True, "released": True}
            or r.get("host_calls_this_request") != 0
            or any(r.get(k) is not False for k in ("write_attempted", "setter_called", "probed",
                                                    "writes_performed", "project_touched", "project_saved"))):
        raise _bad("identity, scope or read evidence changed", r.get("id"))
    return r


def snapshot(s, plugin_id, *, payload=False, expected_class=None, instrument_row=None, reference=None):
    """Default single read returns sizes and digests. Bytes require two equal reads in one native request."""
    if type(payload) is not bool:
        raise ValueError("payload must be a boolean")
    lookup = reference is not None and not payload
    reply = _read(s, SNAPSHOT, plugin_id, payload=payload, instrument_row=instrument_row, sample_ref=lookup)
    try:
        chunks = files.validate_snapshot(reply, requested=payload or lookup)
    except ValueError as exc:
        raise _bad(str(exc), reply.get("id")) from exc
    if expected_class is not None and reply["class_id"] != expected_class.upper():
        raise _bad("processor class differs from the bound slot", reply.get("id"))
    if reference is not None:
        reference.update(files.sampler_reference(reply["class_id"], chunks))
    return reply


def programs(s, plugin_id, *, list_id=None, offset=0, limit=64, instrument_row=None):
    """Catalog or a page of one native ProgramListID. Indices and MIDI channels are zero-based."""
    if (type(offset) is not int or not 0 <= offset <= 1_000_000 or type(limit) is not int or not 1 <= limit <= 512
            or list_id is not None and (type(list_id) is not int or not -2**31 <= list_id < 2**31)
            or list_id is None and (offset != 0 or limit != 64)):
        raise ValueError("Use a signed native list ID with offset 0..1000000 and limit 1..512, or omit all three.")
    opts = "" if list_id is None else f":list={list_id}:offset={offset}:limit={limit}"
    r = _read(s, PROGRAMS, plugin_id, opts, instrument_row=instrument_row)
    def check(ok):
        if not ok:
            raise _bad("inconsistent program-list evidence", r.get("id"))
    check(r.get("program_changed") is False and r.get("selected_unit_is_program") is False
          and r.get("value_source") == "VST3_program_metadata" and type(r.get("rows_complete")) is bool
          and type(r.get("IUnitInfo_query_result")) is int and type(r.get("IMidiMapping_query_result")) is int
          and type(r.get("parameter_count")) is int and 0 <= r["parameter_count"] <= 65536
          and isinstance(r.get("program_change_parameters"), list)
          and len(r["program_change_parameters"]) <= r["parameter_count"])
    units, midi = r["IUnitInfo_query_result"] == 0, r["IMidiMapping_query_result"] == 0
    check(r.get("program_list_available") is units and r.get("midi_mapping_available") is midi
          and "unit_info" in r and isinstance(r.get("midi_bus_zero_channel_results"), list)
          and len(r["midi_bus_zero_channel_results"]) == (16 if midi else 0)
          and isinstance(r.get("midi_program_change_assignment"), list))
    channels = set()
    for x in r["midi_program_change_assignment"]:
        check(midi and isinstance(x,dict) and x.get("bus") == 0 and type(x.get("channel")) is int
              and 0 <= x["channel"] <= 15 and x["channel"] not in channels
              and type(x.get("parameter_id")) is int and 0 <= x["parameter_id"] < 2**32)
        channels.add(x["channel"])
    check({i for i,rc in enumerate(r["midi_bus_zero_channel_results"]) if rc == 0} == channels)
    ui = r["unit_info"]
    if not units:
        check(ui is None)
        return r
    check(isinstance(ui, dict))
    for key, n in (("units", "unit_count"), ("program_lists", "program_list_count")):
        check(isinstance(ui.get(key),list) and len(ui[key]) == ui.get(n))
        seen = set()
        for i, row in enumerate(ui[key]):
            check(isinstance(row,dict) and row.get("index") == i and type(row.get("result")) is int)
            if row["result"] == 0:
                check(type(row.get("id")) is int and row["id"] not in seen and isinstance(row.get("name"), str))
                seen.add(row["id"])
            else:
                check(not r["rows_complete"])
    if list_id is None:
        check("names" not in ui)
    else:
        page = ui.get("names")
        actual = next((x for x in ui["program_lists"] if x["result"] == 0 and x["id"] == list_id), None)
        check(isinstance(page,dict) and page.get("list_id") == list_id and page.get("offset") == offset
              and page.get("known") is (actual is not None) and isinstance(page.get("programs"), list))
        check(not actual or type(actual.get("program_count")) is int and actual["program_count"] >= 0)
        count = 0 if not actual else min(limit, max(0, actual["program_count"] - offset))
        check(len(page["programs"]) == count)
        for i, name in enumerate(page["programs"], offset):
            check(isinstance(name,dict) and name.get("index") == i and type(name.get("result")) is int
                  and (isinstance(name.get("name"),str) if name["result"] == 0 else
                       name.get("name") is None and not r["rows_complete"]))
    return r


def read_programs(s, channel, section, index, uri):
    """Explicit VST3 metadata URI in inspect_preset. Normal parameter text searches never enter here."""
    from .host16_plugin_reports import binding
    m = re.fullmatch(r"vst3:programs(?::(-?(?:0|[1-9][0-9]{0,9}))(?::([0-9]{1,7}):([0-9]{1,3}))?)?"
                     r"(?:@([0-9a-z.-]{1,192}))?", uri)
    if not m:
        raise ValueError("Use preset_path='vst3:programs' or 'vst3:programs:<list_id>:<offset>:<limit>'.")
    if not enabled(s.only, PROGRAMS):
        raise _bad("this bridge does not advertise "+PROGRAMS)
    observed = binding(s, channel, section, index)
    if observed["observed_state"] != "loaded":
        raise _bad("slot empty or not verified")
    row = observed["slot_observation"]
    plugin_id = f"{observed['channel_id']}.{row['plugin_kind']}.{index}.{row['node_identity_token']}.{row['controller_identity_token']}"
    if m[4] and m[4] != plugin_id:
        raise _bad("the program-list instance changed since the previous page")
    list_id = int(m[1]) if m[1] is not None else None
    offset, limit = int(m[2] or 0), int(m[3] or 64)
    primary = {"instrument_row": row} if _ordinary(s, section, row) else {}
    data = programs(s, plugin_id, list_id=list_id, offset=offset, limit=limit, **primary)
    unit = data.get("unit_info") or {}
    page = unit.get("names") or {}
    more = None
    if page.get("known"):
        total = next(row["program_count"] for row in unit["program_lists"]
                     if row["result"] == 0 and row["id"] == page["list_id"])
        if offset + len(page["programs"]) < total:
            more = offset + len(page["programs"])
    return {"status":"read", "project_id":s.project.id, "plugin_id":plugin_id,
            "channel_id":observed["channel_id"], "section":section, "slot_index":index, "action":"inspect_preset",
            "preset_path":uri, "read_only":True, "program_changed":False, "preset_verified":False,
            "next_path":f"vst3:programs:{list_id}:{more}:{limit}@{plugin_id}" if more is not None else None,
            "list_paths":{str(r["id"]):f"vst3:programs:{r['id']}@{plugin_id}"
                          for r in unit.get("program_lists", []) if r["result"] == 0},
            "available":data["program_list_available"], "complete":data["rows_complete"],
            "next_offset":more, "unit_info":data["unit_info"],
            "program_change_parameters":data["program_change_parameters"],
            "midi_program_change_assignment":data["midi_program_change_assignment"],
            "midi_mapping_available":data["midi_mapping_available"],
            "midi_bus_zero_channel_results":data["midi_bus_zero_channel_results"],
            "request_id":str(data["id"]) if data.get("id") is not None else None,
            "source":data["value_source"], "selected_unit_is_program":False,
            "note":"Unit and ProgramListID metadata only. No program was selected or auditioned."}


def scoped_capture(only):
    from . import host16_instrument_state as state
    from .host16_plugin_lane import features
    return state._state_available(only) and features(only).get("instrument_preset_owner_v1") is True


def save_instrument(s, track=None, preset_path=None, *, action="save_snapshot", name=None,
                    sound_id=None, position="1:1", foreground="auto", keep_browser_open=False, checkpoint=None):
    """Publish only new local files from an independently bound, repeat-checked instrument snapshot."""
    from . import host16_plugin_reports as reports
    from .host16_plugin_lane import features
    if (action != "save_snapshot" or not isinstance(track, str) or not track.strip() or not preset_path
            or name is not None or sound_id is not None or keep_browser_open
            or foreground not in ("auto", "allow", "refuse")):
        raise ValueError("On 16 use action='save_snapshot', track and a new absolute .vstpreset preset_path.")
    from .host16_instrument_values import sampler_enabled
    scoped = scoped_capture(s.only)
    ordinary_capture = scoped or (enabled(s.only, SNAPSHOT) and features(s.only).get("instrument") is True)
    if (reports.flags(s.only).get("state_binding_audit") is not True or not ordinary_capture and
            not (enabled(s.only, SNAPSHOT) and sampler_enabled(s.only))):
        raise _bad("instrument state capture and owner binding are unavailable on this build")
    path = files._path(preset_path)
    if path.exists():
        raise FileExistsError(f"Choose a new snapshot path. The file already exists: {path}")
    if checkpoint:
        checkpoint()
    bound = reports.binding(s, track, "Instrument", 0)
    if bound["observed_state"] != "loaded":
        raise _bad("instrument slot empty or not verified")
    row = bound["slot_observation"]
    plugin_id = f"{bound['channel_id']}.instrument.0.{row['node_identity_token']}.{row['controller_identity_token']}"
    sample = None
    if row.get("channel_class") == "sampler" and sampler_enabled(s.only):
        if not _sampler325(s, "Instrument", row, True):
            raise _bad("Sampler Control state binding is unavailable or incomplete")
        sample = {}
        state = snapshot(s, plugin_id, payload=True, expected_class=row["class_id"], instrument_row=row,
                         reference=sample)
    elif not ordinary_capture:
        raise _bad("instrument state capture and owner binding are unavailable on this build")
    elif scoped:
        return _save_bound(s, bound["channel_id"], plugin_id, row["class_id"], path, checkpoint)
    else:
        state = snapshot(s, plugin_id, payload=True, expected_class=row["class_id"])
    if not state["preset_exportable"] or not state["byte_stable"]:
        raise _bad("stable component state was not returned", state.get("id"))
    if checkpoint:
        checkpoint()
    info = files.export_new(state, path)
    return {"status":"saved", "action":action, "project_id":s.project.id, "channel_id":bound["channel_id"],
            **({"sampler_control":sample} if sample is not None else {}),
            "plugin_id":plugin_id, "snapshot":info, "sdk_snapshot_verified":True, "byte_stable":True,
            "state_scope":state["state_scope"], "project_touched":False, "program_changed":False,
            "preset_applied":False, "restorable_verified":False, "audio_verified":False,
            "request_id":str(state["id"]) if state.get("id") is not None else None}


def _save_bound(s, ch, plugin_id, class_id, path, checkpoint):
    """Use the native instrument state path. Stage privately so the 15 snapshot helper cannot replace a namesake."""
    import os
    from pathlib import Path
    from . import host16_instrument_state as state
    native = ch.removeprefix(s.project.id + ".")
    if not ch.startswith(s.project.id + ".") or not re.fullmatch(r"[0-9a-f]+-[0-9]+", native):
        raise _bad("the resolved instrument belongs to another channel")
    owner, error = state.owner_for(s, ch, native, plugin_id)
    if error or not owner:
        return error or state._moved("No active bound instrument owner. No file was saved.")
    archive = Path(os.environ.get("LOCALAPPDATA") or Path.home()) / "Cubase MCP" / "preset-archives"
    result = _publish_snapshot(state.Wire(s, native, owner), s.project, state._REF, archive, path,
                               checkpoint, expected_class=class_id)
    result.pop("track_ref", None)  # the adapter placeholder is not an actual project event
    result.update(project_id=s.project.id, channel_id=ch, plugin_id=plugin_id, action="save_snapshot")
    return result


def _publish_snapshot(session, project, ref, archive, path, checkpoint, *, generated=False, expected_class=None):
    import os
    import tempfile
    import uuid
    from pathlib import Path
    from ..adapters.sound_ops import capture_instrument_snapshot
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=path.parent, prefix=".snapshot-") as tmp:
        staged = Path(tmp) / "captured.vstpreset"
        result = capture_instrument_snapshot(session, project, ref, archive, staged, checkpoint=checkpoint)
        if result.get("status") != "saved":
            return result
        info = result["snapshot"]
        if expected_class is not None and any(str(cid).upper() != expected_class.upper()
                                              for cid in (result.get("plugin_class_id"), info.get("class_id"))):
            return dict(status="incomplete", written=False, capture_request_id=result.get("capture_request_id"),
                        error="The instrument class changed. No snapshot was published.")
        if checkpoint:
            checkpoint()
        # Both primitives are fail-if-exists. Even a racing user file is left untouched.
        def publish(target):
            if os.name == "nt":
                os.rename(staged, target)
            else:
                os.link(staged, target)
        try:
            publish(path)
        except FileExistsError:
            if not generated:
                raise
            # Keep both snapshots even if the model saved the same label twice within a second.
            path = path.with_name(f"{path.stem} {uuid.uuid4().hex[:12]}{path.suffix}")
            publish(path)
        info.update(path=str(path), created=True, source="captured_instrument_state")
        result.update(project_touched=False, preset_applied=False, program_changed=False,
                      request_id=result.get("capture_request_id"), audio_verified=False,
                      restorable_verified=False)
        return result


def inspect_modulator(s, channel, index, file_info=None):
    return _modulator_state(s, channel, index, file_info)


def save_modulator(s, channel, index, preset_path, checkpoint=None):
    """One file only. Capture the current instance without opening its editor or loading a preset."""
    if not preset_path:
        raise ValueError("save_snapshot needs an absolute path to a new .vstpreset file.")
    path = files._path(preset_path)
    if path.exists():
        raise FileExistsError(f"Choose a new snapshot path. The file already exists: {path}")
    if checkpoint:
        checkpoint()
    result = _modulator_state(s, channel, index, export_to=path, checkpoint=checkpoint)
    if result["status"] != "saved":
        result.update(status="incomplete", file_created=False, no_rerun=True,
                      error=result.get("unavailable_reason") or result["observed_state"])
    return result


def _modulator_state(s, channel, index, file_info=None, *, export_to=None, checkpoint=None, binding_only=False):
    """The state digest of a track modulator, and whether a file holds the same state. Its slot comes from the modulator list, read by the same rules as
    in mixer_read: empty, no such slot and not known are three answers. Nothing is applied."""
    from ..facade16 import session_mixer
    from . import host16_features as G
    if type(index) is not int or not 0 <= index <= 15:
        raise ValueError("A modulator slot is 0..15, from mixer_read(fields=['modulators']).")
    mixer = session_mixer(s)
    ch = mixer.resolve(channel)
    native = mixer.native(ch)
    r = s.native(f"inspect_track_modulators:serial={native.rpartition('-')[2]}")
    rows = [c for c in (r or {}).get("channels") or () if c.get("track_id") == native] if isinstance(r, dict) and r.get("ok") is True else []
    found = rows[0].get("modulators") if len(rows) == 1 else None
    if not isinstance(found, dict):
        r = r if isinstance(r, dict) else {}
        raise _bad("the modulator slots of this channel could not be read" + (f" ({r['error']})" if r.get("error") else ""), r.get("id"))
    out = {"project_id": s.project.id, "action": "inspect_preset", "section": "Modulators", "slot_index": index, "channel_id": ch, "read_only": True}
    if export_to is not None:
        out.pop("read_only")
        out.update(action="save_snapshot", host_read_only=True, project_touched=False, preset_applied=False,
                   program_changed=False, restorable_verified=False, audio_verified=False)
    if file_info is not None:
        out["preset_file"] = file_info
    if found.get("error") == G.NO_MODULATORS:
        return {**out, "status": "observed", "observed_state": "no_modulator_slots", "slot_count": 0, "note": G.NO_MODULATORS_NOTE}
    rows_read, gap = G.modulator_list_gap(found)
    slots = [x for x in found["slots"] if isinstance(x, dict) and x.get("slot") == index] if rows_read else []
    count = found.get("slot_count")
    if not slots and rows_read and not gap and type(count) is int and index >= count:
        return {**out, "status": "observed", "observed_state": "no_such_slot", "slot_count": count,
                "note": f"Slot {index} does not exist: this channel has {count} modulator slots, 0..{count - 1}." if count else "This channel has 0 modulator slots."}
    why = (G.modulator_slot_unknown(slots[0], r) if len(slots) == 1 else "slot listed more than once" if slots else
           str(found.get("unavailable_reason") or gap or "slot not listed"))
    if why:
        return {**out, "status": "unknown", "observed_state": "unknown", "unavailable_reason": why,
                "note": "Whether a modulator is in this slot could not be read. That is not the same as empty."}
    if slots[0]["occupied"] is False:
        return {**out, "status": "observed", "observed_state": "empty"}
    plugin_id = G.plugin_id_of({**slots[0], "section": "modulator", "track_id": native}, s.project.id)
    if plugin_id is None:
        raise _bad("the modulator in this slot is not identified")
    if binding_only:
        return dict(out, observed_state="loaded", plugin_id=plugin_id, class_id=G._class_of_modulator(slots[0], r))
    if export_to is not None and checkpoint:
        checkpoint()
    state = snapshot(s, plugin_id, payload=export_to is not None, expected_class=G._class_of_modulator(slots[0], r))
    if export_to is not None:
        # The PP1 payload is private to this operation. Never put the SDK chunks in a public reply.
        out.update(plugin_id=plugin_id, observed_state="loaded", class_id=state["class_id"],
                   state_scope=state["state_scope"], byte_stable=state["byte_stable"],
                   repeat_checked=state["repeat_checked"], preset_exportable=state["preset_exportable"],
                   request_id=str(state["id"]) if state.get("id") is not None else None)
        if not state["preset_exportable"]:
            reason = ("state_changed_between_reads" if state["byte_stable"] is False else
                      "nonempty_component_state_unavailable")
            return dict(out, status="incomplete", unavailable_reason=reason)
        if checkpoint:
            checkpoint()
        info = files.export_new(state, export_to)
        return dict(out, status="saved", file_created=True, snapshot=info, sdk_snapshot_verified=True,
                    component_sha256=info["component_sha256"], controller_sha256=info["controller_sha256"],
                    note=("Component only. " if state["state_scope"] == "component_only" else "") +
                         "Saved serialized state. Connections and automation are not verified by this snapshot.")
    out.update(status="read", plugin_id=plugin_id, sdk_snapshot=state, sdk_state_read=True, state_scope=state["state_scope"],
               component_sha256=state["state_chunks"]["Comp"]["sha256"], controller_sha256=state["state_chunks"]["Cont"]["sha256"],
               note="Digests of the modulator's state. Use save_snapshot with a new absolute .vstpreset preset_path to save stable state. Use apply_preset when cubase_status.modulators.apply_preset is open. "
                    "Verify modulation connections separately with mixer_read. To change them use mixer_edit where connect is open.")
    if file_info is not None:
        out["note"] += " Bytes only: equal = same state; different bytes do not prove different settings and do not say which one."
        out["file_comparison"] = files.compare(state, file_info)
    return out


def inspect_slot(s, channel, section, index, file_info=None):
    """Preserve the level-zero binding report and add one PP1 digest read only for qualified occupied slots."""
    from .host16_plugin_reports import binding
    observed = binding(s, channel, section, index, inspect_digest=enabled(s.only, SNAPSHOT))
    digest_only = observed["observed_state"] == "insert_observation_only"
    if file_info is not None:
        observed["preset_file"] = file_info
    if observed["observed_state"] != "loaded" and not digest_only:
        return observed
    from .host16_plugin_lane import features
    candidate = observed["slot_observation"]
    primary = {"instrument_row": candidate} if (_ordinary(s, section, candidate)
            or _sampler325(s, section, candidate, False)) else {}
    if section == "Instrument" and features(s.only).get("instrument") is not True and not primary:
        observed["sdk_unavailable"] = "instrument_slot_observation_pending_for_channel_class"
        return observed
    row = observed["slot_observation"]
    kind = "insert" if digest_only else row["plugin_kind"]
    plugin_id = f"{observed['channel_id']}.{kind}.{index}.{row['node_identity_token']}.{row['controller_identity_token']}"
    sample = {} if (primary and candidate.get("channel_class") == "sampler"
                    and row["class_id"] == files.SAMPLER_CLASS) else None
    state = snapshot(s, plugin_id, expected_class=row["class_id"], reference=sample, **primary)
    if digest_only:
        from .host16_insert_digest import check
        check(observed, state)
    out = {**observed, "status": "read", "plugin_id": plugin_id, "sdk_snapshot": state,
           "sdk_state_read": True, "state_scope": state["state_scope"],
           "component_sha256": state["state_chunks"]["Comp"]["sha256"],
           "controller_sha256": state["state_chunks"]["Cont"]["sha256"],
           "note": "F2 slot observation and separate PP1 SDK read. A digest does not prove reload or audio equivalence."}
    if primary:
        out.update(slot_index=index, sdk_read_request_id=state.get("id"))
    if digest_only:
        out.update(sdk_class_id=state["class_id"], sdk_read_request_id=state["id"],
                   note="The SDK read this insert directly. The slot preset binding remains unverified. "
                        "File comparison covers the available state bytes only.")
    if file_info is not None:
        out["file_comparison"] = files.compare(state, file_info)
    if sample is not None:
        # State bytes are confined to this call. Carry native repeat evidence without the blobs.
        safe = {k:{a:b for a,b in chunk.items() if a != "base64"}
                for k, chunk in state["state_chunks"].items()}
        out.update(sampler_control=sample, sdk_snapshot={**state, "state_chunks":safe,
                   "native_raw_included":state["raw_included"], "raw_included":False,
                   "payload_redacted":True, "payload_returned":False},
                   note="Sampler source reference only. Native exportability applies to the original state. "
                        "No file or audio test. Use save_snapshot to export.")
    return out
