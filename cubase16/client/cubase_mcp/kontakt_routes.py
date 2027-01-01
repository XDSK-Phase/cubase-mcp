"""Kontakt per-program MIDI input and output routing through VST3 state.

Apply against the same state capture held by the native preset transaction.
No panel clicks, global output creation, or replay after a load. Instrument
numbers are native IDs, not visible row numbers or temporary ledger entries.
"""
from __future__ import annotations

import os
from pathlib import Path
import tempfile

from .kontakt_codec import KONTAKT_CLASS_ID, inspect_kontakt_bytes, route_programs
from .core.state_snapshot import build_vstpreset, first_archive_file, parse_state_archive


def normalize_routes(rows):
    if not isinstance(rows, list) or not rows:
        raise ValueError("Supply a non-empty list of Kontakt routes.")
    result = []
    for i, source in enumerate(rows):
        if not isinstance(source,dict) or set(source)-{"slot","midi_channel","output"}:
            raise ValueError(f"routes[{i}] takes slot and midi_channel and/or output.")
        target = source.get("slot")
        if isinstance(target,str):
            target = target.strip()
            if target.isdecimal():
                target = int(target)
        if not ((type(target) is int and target >= 1) or (isinstance(target,str) and target)):
            raise ValueError(f"routes[{i}].slot needs an instrument ID or exact name.")
        row = {"slot": target}
        if source.get("midi_channel") is not None:
            value = str(source["midi_channel"]).strip().casefold()
            if value == "omni":
                row["midi_channel"] = "omni"
            elif value.isdecimal() and 1 <= int(value) <= 16:
                row["midi_channel"] = int(value)
            else:
                raise ValueError(f"routes[{i}].midi_channel needs 1..16 or omni.")
        if source.get("output") is not None:
            if not isinstance(source["output"],str) or not source["output"].strip():
                raise ValueError(f"routes[{i}].output needs a Kontakt output name.")
            row["output"] = source["output"].strip()
        if len(row) == 1:
            raise ValueError(f"routes[{i}] needs midi_channel or output.")
        result.append(row)
    return result


def _original365(cap,directory,receipt):
    arc = parse_state_archive(first_archive_file(directory,receipt).read_bytes())
    frame = arc.original
    if (arc.phase != 0 or arc.receipt != receipt or cap.get("receipt_id") != receipt
            or cap.get("processor_FUID_ASCII") != KONTAKT_CLASS_ID
            or frame.processor_fuid != KONTAKT_CLASS_ID
            or cap.get("original_component_sha256") != frame.component_sha256
            or (frame.controller and cap.get("original_controller_sha256") != frame.controller_sha256)):
        raise RuntimeError("This capture does not match the selected Kontakt 8 rack.")
    return frame


def prepare_routes(cap, directory, receipt, specs, *, _live460=None):
    frame=_original365(cap,directory,receipt)
    if _live460 is None:
        updated, changes = route_programs(frame.component, specs)
    else:
        updated, changes = route_programs(frame.component, specs, _live460=_live460)
    if updated == frame.component:
        return None, changes
    return build_vstpreset(frame.processor_fuid, updated, frame.controller), changes


def _owned_component(directory, receipt, digest):
    if not digest:
        return
    files = directory.glob(f"state-{receipt}-*.bin")
    for path in sorted(files, key=lambda p:int(p.stem.rsplit("-",1)[1]), reverse=True):
        arc = parse_state_archive(path.read_bytes())
        if (arc.receipt == receipt and arc.phase == 2 and arc.expected.processor_fuid == KONTAKT_CLASS_ID
                and arc.expected.component_sha256 == digest):
            return arc.expected.component
        if arc.receipt == receipt and arc.phase == 2:
            return


def _side_routes460(before, rows, changes):
    """Only compare named, observable settings of the current rack, by physical slot."""
    requested = {(x["slot"],k) for x in changes for k in x["requested"]}
    old = {x.slot_index+1:x for x in before}
    changed, lost = [], []
    for slot in sorted(old.keys() | rows.keys()):
        a,b = old.get(slot),rows.get(slot)
        if not a or not b or a.instrument_name != b.instrument_name:
            changed.append(dict(slot=slot,field="instrument_name",
                                before=a.instrument_name if a else None,actual=b.instrument_name if b else None))
            continue
        for field in ("midi_channel","output","low_key","high_key"):
            if (slot,field) in requested:
                continue
            x,y = getattr(a,field,None),getattr(b,field,None)
            if x is None or x == y:
                continue
            if y is None:
                lost.append(dict(slot=slot,field=field))
            else:
                changed.append(dict(slot=slot,field=field,before=x,actual=y))
    return changed,lost


def observe(changes, component, *, _live460=None):
    info = inspect_kontakt_bytes(component, ext="", decompress_payload=True)
    if not info.slot_list_complete or info.encrypted is not False:
        raise ValueError("The current routing table is not readable.")
    rows = {item.slot_index+1: item for item in info.rack_slots}
    for item in changes:
        target = rows.get(item["slot"])
        match = target is not None and target.instrument_name == item["title"]
        actual = {k:getattr(target,k,None) for k in item["requested"]} if match else None
        item.update(actual=actual, confirmed=actual == item["requested"])
        if not match:
            item["observed_title"] = target.instrument_name if target else None
    if _live460 is not None and "rows" in _live460:
        _live460["changed"],_live460["lost"] = _side_routes460(_live460["rows"], rows, changes)
    return all(item["confirmed"] for item in changes)
def require_instance(session, project, plugin_id):
    """One targeted, current identity page. Never retarget by class or name."""
    from .core import batch_scope
    from .core.plugins import _parameter_address, _parameter_page
    native, section, slot, node, ctl = _parameter_address(project, plugin_id)
    if section != "Instrument":
        raise RuntimeError("Expected the selected Kontakt instrument.")
    with batch_scope.fresh_reads():
        _, context = _parameter_page(session, project, native, slot, 0, 1, section=section)
    if context.get("node_identity_token") != node or context.get("controller_identity_token") != ctl:
        raise RuntimeError("The Kontakt instrument changed. No new target was selected.")



def apply_routes(studio, project_id, tinfo, specs, checkpoint=None, *, saved=None):
    rack16=hasattr(type(studio),"_rack_read16")
    from .adapters.midi_routing_ops import load_instrument_preset
    from .core.host import active_project

    track_ref = tinfo["track_ref"]
    base = dict(track=tinfo["track_name"], track_id=tinfo["track_id"], route="kontakt_program_state",
                routes_requested=specs, slot_routing_applied=False, written=False)
    instance = tinfo.get("_instance") or {}
    plugin_id = instance.get("plugin_id")
    if not instance.get("is_kontakt") or not plugin_id or ".instrument." not in plugin_id:
        return dict(base, status="incomplete", outcome="not_submitted",
                    error="Current Kontakt instance unavailable. No routing submitted.")
    context = {}
    live460 = {} if rack16 and saved is None else None

    def transform(cap, directory, receipt):
        if saved is None:
            if live460 is None:
                data, changes = prepare_routes(cap, directory, receipt, specs)
            else:
                data, changes = prepare_routes(cap, directory, receipt, specs, _live460=live460)
        else:
            original=_original365(cap,directory,receipt)
            if saved["only_empty"]:
                # An earlier rack read can become obsolete before we own PP2.
                # A missing/unreadable list cannot prove the rack was empty.
                live=inspect_kontakt_bytes(original.component,ext="",decompress_payload=True)
                count=(len(live.rack_slots) if original.complete and live.slot_list_complete
                       and live.encrypted is False else None)
                if count!=0:
                    context["occupied_slots"]=count
                    raise RuntimeError("Use mode='replace_multi' to replace the entire Kontakt rack including all its outputs.")
            component,controller,changes=saved["component"],saved["controller"],saved["changes"]
            data=(None if (original.component,original.controller)==(component,controller)
                  else saved["source"] or build_vstpreset(KONTAKT_CLASS_ID,component,controller))
            if data is None and changes:
                context["already_current"]=observe(changes,original.component)
        if tinfo.get("_expected_program"):
            from .kontakt_panel import _key
            address = (tinfo["_expected_slot"], _key(tinfo["_expected_program"]))
            if not any((c["slot"], _key(c["title"])) == address for c in changes):
                raise RuntimeError("The target program changed after loading. No routing submitted.")
        context.update(directory=directory, receipt=receipt, changes=changes)
        return data

    if saved is not None:
        # Same scoped 16 preset adapter as Live._instrument_preset_file_load.
        # Derive the file during its one PP2 transaction, including cache invalidation.
        from .core import host16_instrument_state as state
        from .core.host16_plugin_editor import retire_for_state313
        retire_for_state313(studio._studio)
        with tempfile.TemporaryDirectory(prefix="kontakt-rack-") as tmp:
            raw = studio._on_session(lambda s: state.load(
                s, tinfo["track_id"], Path(tmp)/"rack.vstpreset", checkpoint, expected_instance=plugin_id,
                expected_state=dict(class_id=KONTAKT_CLASS_ID,kontakt_plugin_id=plugin_id),
                from_capture=transform, _rack_studio=studio._studio))
        if "occupied_slots" in context:
            if raw.get("receipt_pending") is False and raw.get("outcome")=="not_submitted" and not raw.get("result_unknown"):
                return dict(raw,status="mode_required",mode=None,occupied_slots=context["occupied_slots"])
            return raw
        if not specs:
            return raw
    else:
        archive_root = Path(os.environ.get("LOCALAPPDATA") or Path.home()) / "Cubase MCP" / "preset-archives"
        with tempfile.TemporaryDirectory(prefix="kontakt-route-") as tmp, studio.mailbox.session() as session:
            project = active_project(session)
            if project.id != project_id or tinfo["track_id"] != f"{project.id}.{track_ref}":
                return dict(base, status="incomplete", outcome="not_submitted", error="Active track or project changed.")
            if select := getattr(type(session), "_scope_rack_capture", None):
                select(session, plugin_id)
            raw = load_instrument_preset(session, project, track_ref, Path(tmp)/"route.vstpreset", archive_root,
                                         expected_state={"class_id":KONTAKT_CLASS_ID, "kontakt_plugin_id":plugin_id},
                                         from_capture=transform, checkpoint=checkpoint)
    changes = context.get("changes", [])
    out = dict(base, routes=changes)
    out.update(raw)
    if live460 and "conflict" in live460:
        out["route_conflict"] = live460["conflict"]
        if (raw["status"] == "unavailable" and raw.get("outcome") == "not_submitted"
                and raw.get("receipt_pending") is False and not raw.get("result_unknown")):
            return dict(out,status="incomplete",reason="conflicting_slot_routes",
                        route_write_submitted=False,written=False)
    if raw["status"] == "unavailable":
        out.update(status="ui_required", ui_continuation={
            "action":"set_slot_routing", "track":base["track"], "routes":specs, "why_ui_only":raw["error"]})
    if raw["status"] == "no_change":
        if saved is not None:
            # "before" is the source preset. The owned live capture supplied actual.
            out["slot_routing_applied"]=context["already_current"]
            if not out["slot_routing_applied"]:
                out.update(status="incomplete",error="The current rack did not confirm the requested routes.")
        else:
            for item in changes:
                item.update(actual=dict(item["before"]),confirmed=True)
            out["slot_routing_applied"]=True
        out.update(readback="already_current")
        if rack16:
            out.update(written=False, route_write_submitted=False)
        return out
    if raw["status"] != "applied" or raw.get("receipt_pending"):
        if raw.get("result_unknown") or raw.get("outcome") != "not_submitted" or raw.get("receipt_pending"):
            if raw.get("outcome") != "not_submitted":
                out.update(written=None, slot_routing_applied=None)
            out["automatic_retry_allowed"] = False
        return out

    out.update(written=True, slot_routing_applied=None)
    if rack16:
        out["route_write_submitted"]=True
    try:
        digest = (raw.get("verification") or {}).get("observed_component_sha256")
        component = _owned_component(context["directory"], context["receipt"], digest)
        if component is None:
            # Kontakt can serialize volatile fields. Only then take one fresh
            # targeted capture. Never restore an older state over a user edit.
            from .kontakt_rack import _capture_live_state_bytes
            component, meta = _capture_live_state_bytes(studio, track_ref, checkpoint=checkpoint,
                                                         project_id=project_id, expected_plugin_id=plugin_id,
                                                         **({"_inspect16":True} if rack16 else {}))
            if rack16 and meta:
                out["route_capture"] = meta
            if component is None:
                if rack16:
                    out["post_read"] = dict(meta or {},status="incomplete",written=False,automatic_retry_allowed=False)
                raise RuntimeError(meta.get("error") or "Live routing readback unavailable.")
            out["readback"] = "fresh_slot_table"
        else:
            out["readback"] = "native_inspect_matching_frame"
        if live460 is None:
            out["slot_routing_applied"] = observe(changes, component)
        else:
            out["slot_routing_applied"] = observe(changes, component, _live460=live460)
        if live460 and live460.get("lost"):
            out["unobserved_route_fields"] = live460["lost"]
        if live460 and live460.get("changed"):
            out.update(status="incomplete", automatic_retry_allowed=False, unexpected_routes=live460["changed"],
                       error="Additional Kontakt slot settings differ from the captured rack. See unexpected_routes. Do not replay.")
        if not out["slot_routing_applied"]:
            out.update(status="incomplete", automatic_retry_allowed=False,
                       error="At least one Kontakt route differs from the request. See routes[].actual. Do not replay.")
    except Exception as exc:
        if rack16:
            from .kontakt_rack import _interrupted
            issue=_interrupted(exc)
            if issue:
                out["post_read"]=issue
        out.update(status="incomplete", automatic_retry_allowed=False,
                   error=f"The state was applied but routing readback failed: {exc}")
    return out
