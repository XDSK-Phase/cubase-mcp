"""Opt-in Synth replacement backup and explicit guarded return, separate from native Undo."""
from __future__ import annotations

import json
import os
import re
import uuid
from hashlib import sha256
from pathlib import Path

from ..core import batch_scope
from ..core.instruments import read_instrument_slots
from ..core.mailbox import ModalDialogUp
from ..core.plugins import _parameter_address
from ..core.sound_library import STATE_APPLY_UNSUPPORTED, snapshot_dir
from ..core.state_snapshot import parse_vstpreset
from .sound_ops import capture_instrument_snapshot
from . import synth_return_lanes as lanes


def _root():
    return (snapshot_dir() / "Replacements").resolve()


def _read(path, expected):
    data = path.read_bytes()
    if sha256(data).hexdigest() != expected:
        raise ValueError("The instrument snapshot changed.")
    cid, component, controller = parse_vstpreset(data)
    if not component or cid in STATE_APPLY_UNSUPPORTED:
        raise ValueError("No usable saved instrument state.")
    return cid, sha256(component).hexdigest(), sha256(controller).hexdigest() if controller else None


def _live(studio, session, project, channel, mix):
    result = read_instrument_slots(session, project, channel, initial_mixer=mix, mixer_reader=studio._slot_channel_state)
    slots = result.get("slots") or []
    if result.get("complete") is not True or len(slots) != 1 or slots[0].get("state") != "loaded":
        raise ValueError("No confirmed occupied instrument slot to replace.")
    slot = slots[0]
    plugin_id = slot.get("plugin_id")
    if not plugin_id:
        raise ValueError("No confirmed instrument instance. Nothing changed.")
    native, section, _, node, _ = _parameter_address(project, plugin_id)
    cid = str(slot.get("class_id") or "").upper()
    if (section != "Instrument" or slot.get("channel_id") != channel or f"{project.id}.{native}" != channel
            or not re.fullmatch("[0-9A-F]{32}", cid)):
        raise ValueError("The instrument slot identity could not be verified.")
    return dict(plugin_id=plugin_id, class_id=cid, device=node)


def verify_instance(session, project, plugin_id):
    """Check both tokens inside the preset load's acquired receipt."""
    from ..core.plugins import _parameter_page
    native, section, index, node, controller = _parameter_address(project, plugin_id)
    if section != "Instrument":
        raise ValueError("The saved destination was not an instrument.")
    with batch_scope.fresh_reads():
        _, live = _parameter_page(session, project, native, index, 0, 1, section=section)
    if live.get("node_identity_token") != node or live.get("controller_identity_token") != controller:
        raise ValueError("Instrument instance changed. No preset was applied.")


def _same(frame, target):
    return (isinstance(frame, dict) and frame.get("empty") is False and frame.get("class_id") == target["class_id"]
            and (frame.get("instance") or frame.get("device")) == target["device"])


def _problem(exc, started):
    if not started:
        # Preserve routed16's initial host dispatch on cold/embedded clients.
        from ..core.host16_reads import ReadChainOnly
        if isinstance(exc, ReadChainOnly):
            raise exc
    uncertain = bool(started or getattr(exc, "outcome", None) == "unknown")
    out = dict(status="incomplete" if uncertain else "refused", error=str(exc), automatic_retry_allowed=False,
               outcome="unknown" if uncertain else "not_submitted", result_unknown=uncertain)
    if getattr(exc, "request_id", None):
        out["request_id"] = str(exc.request_id)
    if isinstance(exc, ModalDialogUp):
        out.update(busy=True, reason="modal_dialog_open", dialog=exc.dialogs)
    return out


class _Swap:
    """The callback runs after resolving the track, immediately before the normal SetFx path."""
    def __init__(self, path=None, binding=None):
        self.path = path
        self.binding = binding
        self.before_slot = self.saved = None
        self.started = False
        self.track = self.channel = None

    def before(self, studio, session, project, ref, channel, mix, checkpoint):
        self.track, self.channel = f"{project.id}.{ref}", channel
        if self.binding and (self.track != self.binding["track"] or channel != self.binding["channel"]):
            raise ValueError("The original project, track or instrument channel changed.")
        slot = self.before_slot = _live(studio, session, project, channel, mix)
        if self.binding:
            if slot != self.binding["replacement"]:
                raise ValueError("That track no longer holds this replacement. No instrument was changed.")
        else:
            if slot["class_id"] in STATE_APPLY_UNSUPPORTED:
                raise ValueError("This instrument cannot reload its VST3 snapshot.")
            archive = Path(os.environ.get("LOCALAPPDATA") or Path.home()) / "Cubase MCP" / "preset-archives"
            self.automation = lanes.capture(session, project, slot["plugin_id"], checkpoint)
            self.capture(session, project, ref, archive, checkpoint)
            if slot != _live(studio, session, project, channel, None):
                raise ValueError("The captured state or instrument changed before replacement.")
        self.started = True

    def capture(self, session, project, ref, archive, checkpoint):
        folder = _root() / uuid.uuid4().hex
        folder.mkdir(parents=True, exist_ok=False)
        self.path = folder / "previous.vstpreset"
        self.saved = capture_instrument_snapshot(session, project, ref, archive, self.path, checkpoint=checkpoint)
        if self.saved.get("status") != "saved":
            raise ValueError(self.saved.get("error") or "No verified instrument snapshot. Replacement cancelled.")
        snap = self.saved["snapshot"]
        cid, component, controller = _read(self.path, snap["file_sha256"])
        if (cid != self.before_slot["class_id"] or component != snap["component_sha256"]
                or (controller and controller != snap.get("controller_sha256"))):
            raise ValueError("The captured state or instrument changed before replacement.")

    def settled(self, result):
        return result.get("receipt_released") is True

    def load(self, studio, channel, plugin, checkpoint):
        with batch_scope.fresh_reads():
            return studio._plugin_load("instrument", channel, plugin, synth_guard=self, checkpoint=checkpoint)

    def confirmed(self, result):
        if (result.get("status") != "applied" or not self.settled(result)
                or not str(result.get("request_id") or "").isdecimal()
                or result.get("result_unknown") or result.get("busy") or result.get("error")
                or result.get("channel_id") != self.channel or (result.get("track") or {}).get("track_id") != self.track
                or not _same(result.get("replaced"), self.before_slot)):
            return None
        pid = result.get("plugin_id") or ""
        if not re.fullmatch(re.escape(self.channel) + r"\.instrument\.0\.[a-f0-9]+\.[a-f0-9]+", pid):
            return None
        slot = dict(plugin_id=pid, class_id=result.get("class_id"), device=pid.rsplit(".", 2)[-2])
        return slot if _same(result.get("after"), slot) else None


def preserve(studio, channel, plugin, checkpoint, *, swap_type=None):
    swap = (swap_type or _Swap)()
    try:
        out = swap.load(studio, channel, plugin, checkpoint)
    except (RuntimeError, ValueError, OSError) as exc:
        out = _problem(exc, swap.started)
    if swap.saved is not None:
        out["previous_snapshot"] = swap.saved
    target = swap.confirmed(out) if swap.started else None
    if not target:
        if swap.saved and swap.saved.get("receipt_id"):
            out.update(status="incomplete", receipt_pending=True, automatic_retry_allowed=False)
        if swap.saved and swap.started:
            out.update(automatic_retry_allowed=False,
                       restore_unavailable="Could not bind this snapshot to a confirmed replacement instance.")
        return out
    # A sibling manifest binds this private snapshot to the exact observed return target.
    path = swap.path
    bind = dict(version=1, track=swap.track, channel=swap.channel, replacement=target,
                request_id=out.get("request_id"), original=swap.before_slot["class_id"],
                sha256=swap.saved["snapshot"]["file_sha256"], automation=swap.automation)
    try:
        with path.with_name("return.json").open("x", encoding="utf8") as stream:
            json.dump(bind, stream)
    except OSError as exc:
        out["restore_unavailable"] = str(exc)
        return out
    out["restore_previous"] = dict(tool="instrument_preset_load",
        args=dict(action="restore_snapshot", track=swap.track, preset_path=str(path)),
        separate_edit=True, external_files_included=False, automation_restored=False,
        automation_captured=lanes.summary(swap.automation))
    return out


def restore(studio, track, preset_path, checkpoint, *, swap_type=None, lane_api=None):
    swap = None
    out = dict(route="instrument_snapshot_return", track_id=track, preset_path=preset_path,
               automatic_retry_allowed=False, native_undo=False, automation_restore_verified=False,
               external_dependencies_verified=False, audible_equivalence_verified=False)
    try:
        path = Path(preset_path).resolve(strict=True)
        meta = path.with_name("return.json")
        if path.name == "previous.vstpreset" and path.parent.parent != _root():
            raise ValueError("This replacement snapshot is outside the current storage profile. Use the same profile as the original plugin_load, or load a saved preset explicitly.")
        if (path.parent.parent != _root() or path.name != "previous.vstpreset"
                or not re.fullmatch("[0-9a-f]{32}", path.parent.name)
                or meta.resolve(strict=True).parent != path.parent):
            raise ValueError("Use the snapshot path from plugin_load(keep_previous=True).")
        bind = json.loads(meta.read_text("utf8"))
        if (not isinstance(bind, dict) or bind.get("version") != 1 or track != bind.get("track")
                or not isinstance(bind.get("replacement"), dict)):
            raise ValueError("Wrong instrument return snapshot or track.")
        cid, component, controller = _read(path, bind["sha256"])
        if cid != bind["original"]:
            raise ValueError("The saved class does not match the original instrument.")
        if "automation" in bind:
            lanes.validate(bind["automation"])
        swap = (swap_type or _Swap)(path, bind)
        out["replacement_request_id"] = bind.get("request_id")
        loaded = out["class_load"] = swap.load(studio, track, cid, checkpoint)
        target = swap.confirmed(loaded)
        if not target or target["class_id"] != cid:
            out.update({key: loaded[key] for key in ("request_id", "receipt_id", "receipt_released",
                       "retain_request_id", "retain_outcome", "outcome", "plugin_loaded") if key in loaded})
            return dict(out, status="incomplete", failed_stage="class_load",
                        receipt_pending=bool(loaded.get("receipt_pending") or loaded.get("receipt_released") is False),
                        error=loaded.get("error") or "Instrument replacement unconfirmed. No preset was submitted.",
                        result_unknown=bool(loaded.get("result_unknown")), busy=bool(loaded.get("busy")))
        # This is a new instance. Never retarget an earlier ID or retry a lost write.
        from ..facade import _forget_slot_plugins, _remember_plugin
        _forget_slot_plugins(swap.channel, "instrument", 0, keep=target["plugin_id"])
        _remember_plugin(target["plugin_id"], class_id=cid)
        out.update(plugin_id=target["plugin_id"], class_id=cid, class_restored=True)
        applied = out["preset_load"] = studio._instrument_preset_file_load(
            track, str(path), checkpoint=checkpoint,
            expected_state=dict(class_id=cid, return_plugin_id=target["plugin_id"], return_sha256=bind["sha256"]))
        proof = applied.get("verification") or {}
        observed = proof.get("independent_readback_matches") is True
        exact = observed and component == proof.get("observed_component_sha256") and (
            not controller or controller == proof.get("observed_controller_sha256"))
        out.update(state_bytes_restored=exact, verification=proof,
                   receipt_pending=applied.get("receipt_pending"), receipt_id=applied.get("receipt_id"))
        if (applied.get("status") != "applied" or applied.get("receipt_pending") is not False
                or applied.get("result_unknown") or not observed):
            return dict(out, status="incomplete", failed_stage="preset_load", result_unknown=bool(applied.get("result_unknown")),
                        busy=bool(applied.get("busy")), error=applied.get("error") or "Unconfirmed instrument state.")
        if not exact:
            out["note"] = "Preset accepted. The serialized state was not verified byte-for-byte against the snapshot."
        out.update(status="applied", request_id=applied.get("request_id"))
        if "automation" in bind:
            (lane_api or lanes).restore(studio, target["plugin_id"], bind["automation"], checkpoint, out)
        return out
    except (RuntimeError, ValueError, OSError, KeyError, TypeError) as exc:
        out.update(_problem(exc, bool(swap and swap.started)))
        return out
