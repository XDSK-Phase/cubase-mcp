"""Qualified PP2 insert preset application. One ticket, one write, fresh SDK readback."""
from __future__ import annotations

import json
import os
import re
import uuid
from pathlib import Path

from . import host16_plugin_reports as reports, host16_presets as sdk, host16_preset_file as files
from .mailbox import BridgeError
from . import host16_contract as C, host16_outcomes as O

PREPARE = "inspect_insert_preset_targets"
APPLY = "apply_insert_preset"


def enabled(only):
    feat = (only.status.get("read_chain") or {}).get("plugin_features")
    return (isinstance(feat, dict) and feat.get("sdk_insert_apply_v1") is True
            and reports.flags(only).get("state_binding_audit") is True and sdk.enabled(only, sdk.SNAPSHOT))


def modulator_enabled(only):
    feat = (only.status.get("read_chain") or {}).get("plugin_features")
    return (enabled(only) and feat.get("sdk_modulator_apply_v1") is True
            and feat.get("modulator_parameters_v1") is True)


def refuse(why, rid=None):
    raise BridgeError(f"Cubase 16 insert preset declined. {why}. Nothing was submitted.",
                      outcome="not_submitted", request_id=rid)


def _declarations(s):
    if not enabled(s.only):
        refuse("This bridge has no qualified insert preset writer")
    p = s.project
    table = s.ladder.table().raw
    if table.get("pid", p.pid) != p.pid or table.get("thread", p.thread) != p.thread:
        refuse("The plug-in operation table belongs to a different host")
    for op in (PREPARE, APPLY):
        rows = [item for item in table.get("operation_levels") or ()
                if isinstance(item, dict) and item.get("operation") == op]
        if (len(rows) != 1 or rows[0].get("refused") or type(rows[0].get("level")) is not int
                or rows[0]["level"] != 2 or rows[0].get("switch") != "set_plugin_parameter_level"):
            refuse(f"Missing exact PP2 declaration for {op}")


def _signature(chunks):
    if not isinstance(chunks, dict) or set(chunks) != {"Comp", "Cont"}:
        return None
    out = {}
    for key, item in chunks.items():
        if not isinstance(item, dict) or item.get("attempted") is not True:
            return None
        size, sha = item.get("size"), item.get("sha256")
        if item.get("available") is True:
            if (type(item.get("result")) is not int or item["result"] != 0 or item.get("unsupported_clean") is not False
                    or type(size) is not int or size < int(key == "Comp") or size > 16*1024*1024
                    or not isinstance(sha, str) or not re.fullmatch("[0-9a-f]{64}", sha)):
                return None
            out[key] = [size, sha]
        elif (key == "Cont" and item.get("available") is False and item.get("result") == -2147467263
              and item.get("unsupported_clean") is True and size is None and sha is None):
            out[key] = None
        else:
            return None
    return out


def _write_receipt(path, record, mode="x"):
    with path.open(mode, encoding="utf-8") as f:
        json.dump(record, f, ensure_ascii=False, allow_nan=False, sort_keys=True)
        f.flush()
        os.fsync(f.fileno())


def _root(s):
    # Same local bridge directory as per-request result archives. Never the
    # source preset folder, user project or an implicit preset library.
    root = Path(s.archives).parent / "insert-preset-16"
    if not root.is_absolute():
        refuse("An absolute local request archive is required")
    return root


def _before(s, source, snapshot, plugin_id, fingerprint):
    root = _root(s)
    restore = Path(source["path"])
    restore_slot = None
    if root == restore.parent and re.fullmatch(r"before-[a-f0-9]{32}\.vstpreset", restore.name):
        # Explicitly applying the returned rollback file is a compare-and-set
        # against its recorded instrument, slot and state after the first call.
        try:
            receipt = json.loads(restore.with_suffix(".observed.json").read_text(encoding="utf-8"))
        except (OSError, ValueError) as exc:
            refuse(f"Prior outcome unavailable. Inspect the slot and the archived preset first ({exc})")
        if (not isinstance(receipt, dict) or receipt.get("archive_sha256") != source["file_sha256"]
                or receipt.get("plugin_id") != plugin_id or receipt.get("project_id") != s.project.id
                or receipt.get("pid") != s.project.pid or receipt.get("thread") != s.project.thread
                or receipt.get("class_id") != source["class_id"] or receipt.get("observed") != fingerprint):
            refuse("The saved rollback file no longer belongs to this unchanged instance and state")
        restore_slot = receipt.get("insert_slot_token")
        if not isinstance(restore_slot, str) or not re.fullmatch("[1-9a-f][0-9a-f]{0,15}", restore_slot):
            refuse("The rollback receipt does not identify its previous slot")
    root.mkdir(exist_ok=True)
    backup = root / f"before-{uuid.uuid4().hex}.vstpreset"
    archive = files.export_new(snapshot, backup)
    with backup.open("r+b") as f:
        os.fsync(f.fileno())
    inspected = files.inspect_file(backup)
    if (archive["file_sha256"] != inspected["file_sha256"] or
            files.compare(snapshot, inspected)["comparison"] != "exact_file_state_bytes"):
        refuse("The archived before state could not be verified")
    owner = dict(pid=s.project.pid, thread=s.project.thread, project_id=s.project.id, plugin_id=plugin_id,
                 class_id=source["class_id"], archive_sha256=archive["file_sha256"], original=fingerprint,
                 source_sha256=source["file_sha256"])
    _write_receipt(backup.with_suffix(".before.json"), owner)
    return archive, owner, restore_slot


def _permitted(s, op, reply, owner, slot_token=None):
    native, section, slot, kind, node, controller = sdk._target(s, owner["plugin_id"])
    epoch, serial = native.split("-")
    return (isinstance(reply, dict) and reply.get("operation") == op and reply.get("same_instance_verified") is True
            and reply.get("read_only") is (op == PREPARE)
            and reply.get("pid") == s.project.pid and reply.get("thread") == s.project.thread
            and reply.get("active_root") == s.project.root and reply.get("channel_epoch") == epoch
            and reply.get("channel_serial") == int(serial) and reply.get("section") == section
            and reply.get("plugin_kind") == kind and type(reply.get("slot_index")) is int
            and reply["slot_index"] == slot and reply.get("node_identity_token") == node
            and reply.get("controller_identity_token") == controller
            and reply.get("controller_wrapper") == "VstEditController" and reply.get("hosting") == "in_process"
            and (kind in ("strip", "modulator") or reply.get("controller_is_plugin_code") is True)
            and isinstance(reply.get("insert_slot_token"), str)
            and re.fullmatch("[1-9a-f][0-9a-f]{0,15}", reply["insert_slot_token"]) is not None
            and (slot_token is None or slot_token == reply["insert_slot_token"])
            and reply.get("class_id") == owner["class_id"] and reply.get("file_sha256") == owner["source_sha256"]
            and reply.get("archive_sha256") == owner["archive_sha256"] and reply.get("plugin_parameter_level") == 2)


def _successful(r, snapshot, source, original):
    """The setter, dirty notice, immediate state, post-notify and later PP1 must agree."""
    if (r.get("ok") is not True or r.get("error") or r.get("result_unknown") is not False
            or r.get("references_released") is not True or r.get("plugin_fault") is not None
            or r.get("verified_target") is not True or r.get("before_stable") is not True
            or r.get("state_pair_stable") is not True
            or r.get("matches_file") is not (files.compare(snapshot, source)["comparison"] == "exact_file_state_bytes")
            or r.get("project_saved") is not False or r.get("retry_automatically") is not False
            or r.get("native_undo_step_claimed") is not False or not isinstance(r.get("steps"), dict)):
        return False
    observed = _signature(snapshot["state_chunks"])
    if observed is None or observed != _signature(r.get("after")):
        return False
    def call(name, expected):
        item = r["steps"].get(name)
        ran = expected is not None
        return (isinstance(item, dict) and item.get("invoked") is ran and item.get("returned") is ran
                and "result" in item and (not ran or type(item["result"]) is int) and item["result"] == expected)
    if r.get("already_at_target") is True:
        return (all(r.get(k) is False for k in ("mutation_submitted", "write_attempted", "setter_called",
                                                         "project_touched", "writes_performed"))
                and r.get("outcome") == "unchanged" and r.get("host_calls_this_request") == 0 and observed == original
                and all(call(k, None) for k in ("component", "controller_component", "controller", "set_dirty")))
    only = original["Cont"] is None
    skipped = r.get("component_sync_not_implemented_accepted") is True
    return (r.get("component_only") is only and r.get("already_at_target") is False and (not skipped or only)
            and all(r.get(k) is True for k in ("mutation_submitted", "write_attempted", "setter_called",
                     "project_touched", "writes_performed", "stable_through_notification", "journal_final"))
            and r.get("outcome") == "submitted_pending_independent_read" and r.get("host_calls_this_request") == 1
            and call("component", 0) and call("controller_component", -2147467263 if skipped else 0)
            and call("controller", 0 if "Cont" in source["chunks"] else None) and call("set_dirty", 0)
            and _signature(r.get("immediate")) == observed)


def _incomplete(s, out, receipt, why, *, unknown):
    # Missing or contradictory evidence never turns a setter into a pre-dispatch refusal.
    submitted = C.executed(receipt)
    flags = ("mutation_submitted", "write_attempted", "setter_called", "writes_performed", "project_touched")
    if (O.uncertain(receipt) or submitted and (
            receipt.get("outcome") in (None, "not_submitted", "unchanged")
            or not all(receipt.get(k) is True for k in flags))):
        unknown = True
    out.update(status="incomplete", preset_applied=False, error=why, result_unknown=unknown,
               outcome="unknown" if unknown else ("submitted_incomplete" if submitted else "not_submitted"),
               do_not_replay=unknown or submitted, automatic_retry_allowed=False)
    if unknown:
        s.turn.hold(APPLY, {**receipt, "result_unknown": True, "error": why})
    return out


def _restore_once(s, out, receipt, record, again):
    """15 slot_preset_receipt.py:113-117: one restore after a known failure, never a second one."""
    step = {"step": "restore_once"}
    out["settlement"] = [step]
    before = out["before"]
    try:
        back = again()
    except (BridgeError, ValueError, OSError, MemoryError) as exc:
        step["error"] = str(exc)
        if getattr(exc, "outcome", None) == "unknown":
            out.update(result_unknown=True, outcome="unknown")
        else:
            out["outcome"] = "partial_state"
        return out
    final = back.get("after")
    step.update(request_id=back.get("request_id"), error=back.get("error"), status=back["status"])
    if back.get("result_unknown") is True or not final:
        out.update(result_unknown=True, outcome="unknown")
        return out
    # PP2 may legitimately re-encode settings, but equal sizes alone cannot prove
    # recovery. Use both independently observed chunk digests. Keep the existing
    # manual restore and refresh its compare-and-set witness on a different read.
    step.update({key: back[key] for key in ("setter_accepted", "matches_file") if key in back})
    out.update(final=final, original_restored=final == before,
               restore_verdict="byte_identical" if final == before else "not_confirmed_different_state_bytes",
               outcome="original_confirmed" if final == before else "partial_state")
    if final == before:
        out.pop("restore", None)
    elif final != record["observed"]:
        try:
            _write_receipt(receipt, {**record, "observed": final, "request_id": back.get("request_id")}, "w")
        except OSError as exc:
            step["receipt_error"] = str(exc)
    return out


def run(s, channel, slot_index, *, preset_path=None, power=None, bypassed=None, target_slot_index=None,
        checkpoint=None, section="Inserts", _restoring=False, expected_insert=None, _strip_recovery=None, _module_edit=None, _copy_target=None, _compare_shaper=None):
    """Public plugin_slot_control(action='apply_preset', section='Inserts', 'Strips' or 'Modulators') implementation."""
    if _module_edit is not None and (section != "Modulators" or preset_path or _restoring or expected_insert or _strip_recovery):
        raise ValueError("Module edits require the current modulator slot.")
    if (_module_edit is None and not preset_path) or any(x is not None for x in (power, bypassed, target_slot_index)):
        raise ValueError("apply_preset takes an absolute .vstpreset path. Omit power, bypass and move fields.")
    last = 5 if section == "Strips" else 15
    if type(slot_index) is not int or not 0 <= slot_index <= last:
        raise ValueError(f"Use an existing {section} slot_index from 0 through {last}.")
    if section == "Modulators" and not modulator_enabled(s.only):
        refuse("This bridge does not offer modulator preset application")
    s.turn.check_write()
    _declarations(s)
    source = files.inspect_file(preset_path) if _module_edit is None else {"class_id": _module_edit.cid}
    if _module_edit is None and not source["component_nonempty"]:
        refuse("Cannot apply an empty processor state")
    if section == "Modulators":
        observed = sdk._modulator_state(s, channel, slot_index, binding_only=True)
        if observed["observed_state"] != "loaded":
            detail = observed.get("unavailable_reason") or observed.get("note") or observed["observed_state"]
            refuse(f"Modulator slot {slot_index} ({observed['observed_state']}): {detail}")
        channel_id, plugin_id = observed["channel_id"], observed["plugin_id"]
        # Treat the file CID only as a requirement. PP1 independently reads the live
        # CID below, even if the modulator list does not identify the class.
        cid = source["class_id"]
        if observed.get("class_id") and observed["class_id"].upper() != cid:
            refuse(("Select a Shaper slot" if _module_edit.curve is not None else "Select a ModScripter slot")
                   if _module_edit is not None else "The file does not describe this modulator class")
    else:
        observed = reports.binding(s, channel, section, slot_index)
        if observed["observed_state"] != "loaded":
            refuse("Load the effect in Cubase first")
        row = observed["slot_observation"]
        cid = row["class_id"].upper()
        if cid != source["class_id"] or row.get("plugin_kind") != ("strip" if section == "Strips" else "insert"):
            refuse("The file does not describe this insert effect")
        channel_id = observed["channel_id"]
        plugin_id = f"{channel_id}.{row['plugin_kind']}.{slot_index}.{row['node_identity_token']}.{row['controller_identity_token']}"
    if _copy_target is not None and (section!="Modulators" or _copy_target!=(plugin_id,cid,source["file_sha256"])):
        refuse("The destination module changed before applying settings")
    if expected_insert is not None:
        # As on 15, compare the file and instance at the observation actually
        # used for capture, prepare and commit, not at a prior detached probe.
        # 16's plugin ID also binds the exact controller, project and channel.
        if (section != "Inserts" or expected_insert != (plugin_id, cid, source["file_sha256"])):
            raise ValueError("The insert or source preset changed. No preset submitted.")
    native, bound, slot, _, node, ctrl = sdk._target(s, plugin_id)
    if bound != section or slot != slot_index:
        refuse("The selected slot identity changed")
    initial = sdk.snapshot(s, plugin_id, payload=True, expected_class=cid)
    before = _signature(initial["state_chunks"])
    if not before or not initial["preset_exportable"] or initial["byte_stable"] is not True:
        refuse("The plug-in did not return a complete state that reads the same twice")
    if _module_edit is not None:
        source = _module_edit.prepare(initial)
    if _strip_recovery is not None:
        # The old module was re-created and therefore has new node/controller tokens.
        # Bind the existing PP2 compare-and-set to what that exact SetFx call left there.
        from .host16_strip import _state_word
        if (not _restoring or section != "Strips" or
                _strip_recovery != (plugin_id, source["file_sha256"], _state_word(cid, before))):
            refuse("Channel Strip recovery target, file or newly loaded state changed")
    if "Cont" in source["chunks"] and before["Cont"] is None:
        refuse("The file contains controller state which this instance cannot capture")
    out = dict(action="apply_preset", section=section, channel_id=channel_id, slot_index=slot,
               plugin_id=plugin_id, project_id=s.project.id, preset_file=source, before=before, audio_verified=False,
               automatic_retry_allowed=False, native_undo_step_claimed=False, project_saved=False)
    if section == "Modulators":
        out.update(connections_verified=False, automation_verified=False)
    if files.compare(initial, source)["comparison"] == "exact_file_state_bytes":
        if _strip_recovery is not None:
            out["final_strip_switches"] = initial.get("strip_switches")
        return {**out, "status": "unchanged", "outcome": "unchanged", "already_at_target": True,
                "preset_applied": False, "mutation_submitted": False, "after": before,
                "request_id": str(initial.get("id")), "verified_target": True,
                "matches_file": True, "setter_called": False, "setter_accepted": None}
    if section == "Strips":
        # The PP1 read and an already-matching file are independent of the PP2
        # strip gate. Do not create a rollback file for a known refusal.
        features = (s.only.status.get("read_chain") or {}).get("plugin_features") or {}
        if features.get("channel_strip_preset_v1") is False:
            refuse("Strip preset application is disabled on this bridge. Use inspect_preset to compare the file")
    archive, owner, restore_slot = _before(s, source, initial, plugin_id, before)
    del initial
    out.update(before_archive=archive["path"], archive_sha256=archive["file_sha256"])
    def encoded(path):
        return path.encode("utf-16le").hex()
    body = (f"{native}:section={section}:slot={slot}:child=0:{s.project.wire}:node={node}:controller={ctrl}:cid={cid}"
            f":path_hex={encoded(source['path'])}:file_sha256={source['file_sha256']}"
            f":archive_hex={encoded(archive['path'])}:archive_sha256={archive['file_sha256']}")
    prepare = s.native(PREPARE+":"+body)
    if (not _permitted(s, PREPARE, prepare, owner, restore_slot) or prepare.get("ok") is not True
            or prepare.get("dirty_handler_pinned") is not True or prepare.get("host_calls_this_request") != 0
            or prepare.get("write_attempted") is not False or prepare.get("setter_called") is not False
            or prepare.get("project_touched") is not False or prepare.get("single_use") is not True
            or prepare.get("id") is None or not isinstance(prepare.get("ticket"), str)
            or not re.fullmatch("[1-9a-f][0-9a-f]{15}", prepare["ticket"])):
        refuse(str(prepare.get("error") or "The exact notification target could not be verified")
               if isinstance(prepare, dict) else "No qualified preset ticket")
    out["prepare_request_id"] = str(prepare.get("id"))
    try:
        result = s.native(APPLY+":"+body+":ticket="+prepare["ticket"], writes=True, checkpoint=checkpoint)
    except (BridgeError, ValueError, OSError, MemoryError) as exc:
        if getattr(exc, "outcome", None) == "not_submitted":
            raise
        receipt = {"id": getattr(exc, "request_id", None)}
        return _incomplete(s, out, receipt, str(exc) or "Missing preset receipt", unknown=True)
    finally:
        # Both accepted and interrupted setState can republish controls and units.
        # Discard just this slot's metadata; the instance and other slots are unchanged.
        from ..facade import _forget_slot_parameter_caches
        _forget_slot_parameter_caches(channel_id, section, slot)
    if not isinstance(result, dict):
        return _incomplete(s, out, {}, "Missing preset reply", unknown=True)
    out.update(native_reply=result, request_id=str(result.get("id")), mutation_submitted=result.get("mutation_submitted"))
    if (result.get("ok") is False and not C.executed(result) and not O.uncertain(result)
            and result.get("write_attempted") is False and result.get("setter_called") is False
            and result.get("project_touched") is False and result.get("host_calls_this_request") == 0
            and not any(result.get(k) for k in ("mutation_submitted", "result_unknown", "writes_performed",
                                                 "submitted", "executed", "session_changed"))):
        return _incomplete(s, out, result, result.get("error") or "No state submitted", unknown=False)
    if (not _permitted(s, APPLY, result, owner, prepare["insert_slot_token"])
            or str(result.get("id")) == out["prepare_request_id"]
            or O.uncertain(result) or result.get("session_changed") is True or result.get("result_unknown") is not False
            or result.get("references_released") is not True or result.get("plugin_fault") is not None):
        return _incomplete(s, out, result, result.get("error") or "Preset reply not bound to this instance", unknown=True)
    # A controller may reject after a successful processor write, or a plug-in
    # may revert after the immediate read. Never replay, even on a matching SHA.
    try:
        if _module_edit is not None:
            final = sdk.snapshot(s, plugin_id, payload=True, expected_class=cid)
            _module_edit.observe(final)
        elif _compare_shaper is not None:
            final = sdk.snapshot(s, plugin_id, payload=True, expected_class=cid)
            try:
                out["shaper_document_equal"] = _compare_shaper(final)
            except (KeyError, ValueError, TypeError):
                out["shaper_document_equal"] = None
        else:
            final = sdk.snapshot(s, plugin_id, expected_class=cid)
        actual = _signature(final["state_chunks"])
        if actual is None:
            raise ValueError("Incomplete processor or controller state")
        matches = files.compare(final, source)
        out.update(after=actual, independent_read_request_id=str(final.get("id")),
                   comparison=matches, original_restored=actual == before,
                   independent_matches_native=actual == _signature(result.get("after")))
        if final.get("id") is None or result.get("id") is None or str(final["id"]) == str(result["id"]):
            raise ValueError("An independent request identity is missing")
    except (BridgeError, ValueError, OSError, MemoryError) as exc:
        detail = str(exc).removesuffix(". No preset or parameter change was sent.")
        return _incomplete(s, out, result, "Post-write independent read failed. "+detail, unknown=True)
    if not out["independent_matches_native"] or result.get("state_pair_stable") is not True:
        return _incomplete(s, out, result, "The independent read differs from the same-call evidence", unknown=True)
    receipt_file = Path(archive["path"]).with_suffix(".observed.json")
    record = {**owner, "observed": actual, "request_id": out["request_id"],
              "insert_slot_token": prepare["insert_slot_token"]}
    if actual != before:
        try:
            _write_receipt(receipt_file, record)
            out["restore"] = dict(action="apply_preset", channel=channel_id, section=section,
                                  slot_index=slot, preset_path=archive["path"])
        except OSError as exc:
            return _incomplete(s, out, result, "Preset observed but rollback receipt failed. "+str(exc), unknown=False)
    if not _successful(result, final, source, before):
        if result.get("ok") is True:
            # An inconsistent positive receipt cannot certify the notification.
            return _incomplete(s, out, result, "The claimed success conflicts with the SDK or dirty results",
                               unknown=True)
        out = _incomplete(s, out, result, result.get("error") or "Preset application was not fully verified",
                          unknown=False)
        if _restoring or out["result_unknown"] or "restore" not in out:
            return out
        return _restore_once(s, out, receipt_file, record, lambda: run(
            s, channel, slot_index, preset_path=archive["path"], section=section, _restoring=True))
    if _strip_recovery is not None:
        out["final_strip_switches"] = final.get("strip_switches")
    changed = result["mutation_submitted"]
    matches_file = matches["comparison"] == "exact_file_state_bytes"
    outcome = "applied" if changed else "unchanged"
    return {**out, "status": "applied" if changed else "unchanged", "outcome": outcome,
            "preset_applied": changed, "matches_file": matches_file,
            "setter_called": changed, "setter_accepted": True if changed else None,
            "verified_target": True, "result_unknown": False,
            "already_at_target": not changed, "effect_scope": "serialized_state_and_dirty_notification"}

