"""instrument_preset_load(track, preset_path=...) and plugin_slot_control(section="Instrument", action="apply_preset") on Cubase 16.

The steps, the comparisons, the recovery and the answer are 15's own (adapters/midi_routing_ops.load_instrument_preset).
The bridge names an instrument by its mixer channel on 16, so only that part of each request is written differently here."""
from __future__ import annotations

import shutil
import uuid
from pathlib import Path

FLAG = "instrument_preset_state_v1"
_REF = "1"      # what 15's adapter carries as the track; never sent


def _browser(only, *, require_input=True):
    """Lane ui's plug-in browser route (15: facade._load_by_browser), or None while this bridge or this client does not have it."""
    try:
        from . import host16_plugin_editor as editor
    except ImportError:
        return None
    ready = editor.input_served(only) if require_input else editor.served(only)
    return editor if ready else None


def _by_browser(path):
    from ..adapters.plugin_browser import profile_for_ext
    return Path(path).suffix.lower() not in (".vstpreset", ".vital") and profile_for_ext(Path(path).suffix) is not None


def _wanted(only, name, args, kwargs):
    if name == "plugin_slot_control":
        return kwargs.get("section") == "Instrument" and (args[0] if args else kwargs.get("action")) == "apply_preset"
    if name == "instrument_preset_load" and kwargs.get("action") == "save_snapshot":
        # MCP/stdio supplies (track, None); the direct facade also accepts (track,) and keywords.
        # Any explicit file path stays with host16_presets.save_instrument.
        return (len(args) < 2 or len(args) == 2 and args[1] is None) and kwargs.get("preset_path") is None
    if name == "instrument_preset_load" and kwargs.get("action") == "restore_snapshot":
        return True
    if name != "instrument_preset_load" or kwargs.get("action", "load") != "load":
        return False
    if kwargs.get("sound_id") is not None:
        return True
    path = args[1] if len(args) > 1 else kwargs.get("preset_path")
    if isinstance(path, str) and Path(path).suffix.lower() == ".wav":
        flags = ((getattr(only, "status", None) or {}).get("read_chain") or {}).get("plugin_features") or {}
        return (bool(args[0] if args else kwargs.get("track")) and flags.get("sampler_instrument_state_v1") is True
                and not kwargs.get("name") and not path.strip().casefold().startswith("vstsound:"))
    return (bool(args[0] if args else kwargs.get("track")) and isinstance(path, str)
            and not path.strip().casefold().startswith("vstsound:")
            and (Path(path).suffix.lower() in (".vstpreset", ".vital") or _by_browser(path) and _browser(only, require_input=False) is not None))


def _state_available(only):
    flags = ((getattr(only, "status", None) or {}).get("read_chain") or {}).get("plugin_features")
    return isinstance(flags, dict) and flags.get(FLAG) is True


def available(only, name, args, kwargs):
    if not _wanted(only, name, args, kwargs):
        return False
    if name == "plugin_slot_control":
        # D156 facade.py:8511-8516. This is an alias, not a VST3 state setter.
        # The instrument loader owns format dispatch and checks the actual capability.
        return True
    if _state_available(only):
        return True
    # A Kontakt file can be dropped without a state receipt on both hosts.
    # The sound index lives on the studio, resolved at dispatch, not here.
    from . import host16_kontakt
    return kwargs.get("sound_id") is not None and host16_kontakt.drops(only)


class Wire:
    """The session as 15's adapter uses it, for one instrument channel."""

    def __init__(self, s, native, owner=""):
        self._s, self._native, self._owner = s, native, owner
        self._attested = None

    def _require_preset_capture(self, project, plugin_id, receipt_id):
        """The new native bridge already checked both owner fields before acquiring this receipt."""
        if project.id != self._s.project.id or not isinstance(plugin_id, str):
            raise RuntimeError("The instrument project changed before the state edit.")
        prefix = f"{project.id}.{self._native}.instrument.0."
        if not plugin_id.startswith(prefix):
            raise RuntimeError("The selected instrument channel changed before the state edit.")
        if not self._owner:
            # Earlier versions prove this with one read-only page on the real
            # Session16. This instrument Wire accepts only preset commands.
            from ..kontakt_routes import require_instance
            return require_instance(self._s, project, plugin_id)
        node, dot, controller = plugin_id[len(prefix):].partition(".")
        if (not dot or not self._attested or self._attested != receipt_id
                or f"owner_node={node}:owner_controller={controller}:" != self._owner):
            raise RuntimeError("The instrument changed. No new target was selected.")

    def call(self, command, *, writes=False, checkpoint=None):
        head, mark, tail = command.partition(f":track_ref={_REF}:")
        if not mark:
            raise ValueError("Only requests about this instrument can be sent here.")
        owner = self._owner if head.startswith("instrument_preset_state:action=capture:") else ""
        self._attested = None
        result = self._s.native(f"{head}:track_id={self._native}:{owner}{tail}", writes=writes, checkpoint=checkpoint)
        if owner and writes and result.get("ok") is True and type(result.get("receipt_id")) is int:
            self._attested = result["receipt_id"]
        return result


def archives(s):
    return Path(s.archives).parent / "instrument-preset-16"      # beside the insert preset archives


def _moved(reason, request=None):
    out = dict(status="incomplete", outcome="changed_or_unavailable", do_not_replay=True, changed=False,
               automatic_retry_allowed=False, written=False, file_submitted=False, failed_stage="capture", error=reason)
    if request is not None:
        out["request_id"] = str(request)
    return out


def owner_for(s, ch, native, expected):
    """Pin the slot read that chose the instrument. Plain direct loads begin at capture, as before."""
    from .host16_plugin_load import Target
    import re
    if expected is None:
        return "", None
    if not isinstance(expected, str) or not expected.startswith(ch + ".instrument.0."):
        return "", _moved("The selected instrument channel changed before capture. No preset was sent.")
    pair = expected[len(ch + ".instrument.0."):]
    if not re.fullmatch(r"[0-9a-fA-F]{1,16}\.[0-9a-fA-F]{1,16}", pair) or not all(int(i,16) for i in pair.split(".")):
        return "", _moved("The selected instrument is no longer identified. No preset was sent.")
    features = (((getattr(s.only,"status",None) or {}).get("read_chain") or {}).get("plugin_features") or {})
    if features.get("instrument_preset_owner_v1") is True:
        a,b = pair.split(".")
        return f"owner_node={a}:owner_controller={b}:", None
    # Old bridges can compare a fresh slot only before capture. Do not send new syntax there.
    target = Target(s, ch, native, "instrument", None)
    reply, seen = target.read()
    if seen["empty"] or target.plugin_id(seen) != expected:
        return "", _moved("The selected instrument changed before capture. No preset was sent.",reply.get("id"))
    return "", None


def load(s, channel, path, checkpoint=None, *, expected_instance=None, _rack_studio=None, **extra):
    """One .vstpreset onto the instrument of one channel."""
    from .. import facade as F
    from ..adapters.midi_routing_ops import load_instrument_preset
    from .host16_mixer import Mixer
    mixer = Mixer(s)
    ch = mixer.resolve(channel)
    try:
        native = mixer.native(ch)
        owner, refusal = owner_for(s, ch, native, expected_instance)
        if refusal:
            return refusal
        if _rack_studio is not None and getattr(_rack_studio, "_kontakt_rack_ledger", None):
            from .host16_krefresh import whole_state
            observer = whole_state(_rack_studio, s.project.id, ch, expected_instance, extra.get("expected_state"))
            if observer is not None:
                extra["_on_whole_state"] = observer
        out = dict(load_instrument_preset(Wire(s, native, owner), s.project, _REF, path, archives(s),
                                          checkpoint=checkpoint, **extra))
    finally:
        # Even a failed setState can change the published parameter layout. Page
        # hints are local to the affected instance, so no extra host read is needed.
        F._forget_slot_parameter_caches(ch, "instrument", 0)
    out.update(track_id=ch, channel_id=ch)
    return out


def run(s, channel, preset_path, checkpoint=None, *, expected_state=None, expected_instance=None, _rack_studio=None):
    """The .vstpreset and .vital branches of 15's _instrument_preset_file_load (baseline-D156 facade.py:10891-10949)."""
    from .sound_library import STATE_APPLY_UNSUPPORTED, vstpreset_class
    source, extra = Path(preset_path), {} if expected_state is None else {"expected_state": expected_state}
    if expected_instance is not None:
        extra["expected_instance"] = expected_instance
    if source.suffix.lower() != ".vital":
        blocked = STATE_APPLY_UNSUPPORTED.get(vstpreset_class(preset_path) or "")
        if blocked:
            raise ValueError(f"Nothing was written: {blocked} cannot take a .vstpreset through the VST3 state interface.")
        return load(s, channel, source, checkpoint, _rack_studio=_rack_studio, **extra)
    if not source.is_file():
        raise ValueError(f"Preset path must be an existing .vital file: {source}")
    from .state_snapshot import vital_file_to_vstpreset
    folder = (archives(s) / f"vital-wrap-{uuid.uuid4().hex[:12]}").resolve()
    wrapped = folder / f"{source.stem}.vstpreset"
    try:
        vital_file_to_vstpreset(source, wrapped)
        out = load(s, channel, wrapped, checkpoint, **extra)
    finally:
        shutil.rmtree(folder, ignore_errors=True)
    return {**out, "route": "vital_direct_state", "source_vital_path": str(source.resolve()), "preset_name": source.stem}


def _resolve_unknown(studio, only, channel, slot):
    """Never assume an unreadable slot is empty. Reuse SetFx's read-only target lookup."""
    from .. import facade16
    from .host16_mixer import Mixer
    from .host16_plugin_load import Target
    from .mailbox import BridgeError

    def read(s):
        mixer = Mixer(s)
        ch = mixer.resolve(slot.get("channel_id") or channel)
        target = Target(s, ch, mixer.native(ch), "instrument", None)
        _, observed = target.read()  # memory-only; never dispatch SetFx or create an editor
        pid = None if observed["empty"] else target.plugin_id(observed)
        cid = observed.get("class_id")
        if (slot.get("plugin_id") and slot["plugin_id"] != pid
                or slot.get("class_id") and slot["class_id"] != cid):
            raise BridgeError("The instrument changed before the preset load. No sound was submitted.",
                              outcome="not_submitted")
        return {**slot, "state":"empty" if observed["empty"] else "loaded", "channel_id":ch,
                "class_id":cid, "plugin_id":pid, "parameter_read_verified":False}
    return facade16._with_session(studio, only, "instrument_preset_load", read)


def preset_slots(studio, only, *args, **kwargs):
    """Use the 16 inventory's independently confirmed slot, even without a parameter page.

    host16_plugin_reports.instruments leaves state=unknown when full parameter
    reading is off. Its observed_state is the slot read from _channel(). A loaded
    slot must not be treated as an empty one just because the page is unavailable.
    Only the private preset view consumes this result. No SDK capability is implied.
    """
    inventory = studio.plugins_read_slots(*args, **kwargs)
    instruments = inventory.get("instruments")
    one = kwargs.get("channel") if kwargs.get("kind") == "instruments" else None
    if not isinstance(instruments, dict) or not instruments.get("slots"):
        if one is None:
            return inventory
        instruments = {"slots":[{}]}
    slots = []
    for slot in instruments["slots"]:
        observed = slot.get("observed_state")
        row = slot.get("slot_observation") or {}
        if (slot.get("state") == "unknown" and observed in ("loaded", "empty")
                and row.get("slot_binding_verified") is True and row.get("plugin_kind") == "instrument"
                and row.get("slot_is_empty") is (observed == "empty")
                and (observed == "empty" or row.get("same_instance_verified") is True
                     and slot.get("class_id") and row.get("class_id") == slot["class_id"])):
            slot = {**slot, "state": observed}
        elif one is not None and slot.get("state") not in ("loaded", "empty"):
            slot = _resolve_unknown(studio, only, one, slot)
        slots.append(slot)
    return {**inventory, "instruments": {**instruments, "slots": slots}}


class SoundTracks:
    """Cleanup for the temporary instrument track made by a sound load on 16."""
    _sound_by_track_id = True

    def _drop_created_track(self, created, out):
        if not created:
            return
        from . import batch_scope, sound_outcome
        from .mailbox import BridgeError, ModalDialogUp
        out["created_track_removed"] = False
        loaded = out.get("plugin_load") or {}
        try:
            if loaded.get("status") != "applied":
                # No instrument was installed. Only the still-empty track is ours.
                with batch_scope.fresh_reads():
                    got = self.plugins_read_slots(channel=created["id"], kind="instruments")
                slots = (got.get("instruments") or {}).get("slots") or []
                if len(slots) != 1 or slots[0].get("state") != "empty":
                    out["cleanup_skipped"] = "The new track is no longer known to have an empty instrument slot."
                    return
            # For a failed preset after a verified installation the caller just
            # checked this exact instance. Reuse native content checks at commit.
            created_name = created.get("name") if created.get("name_verified") is not False else None
            gone = sound_outcome.remove_created16(self, created["id"], loaded, created_name=created_name)
        except (BridgeError, ValueError, OSError, ModalDialogUp) as exc:
            gone = sound_outcome.failed_child(exc)
            if isinstance(exc, ModalDialogUp):
                gone.update(busy=True, dialog=exc.dialogs)
        out["created_track_removed"] = gone.get("status") == "applied"
        if not out["created_track_removed"]:
            out["cleanup"] = gone
            out["cleanup_error"] = gone.get("error") or "The temporary track could not be removed safely."
            sound_outcome.pause(out, gone, created["id"], "cleanup")


def _here(studio, only):
    """The same studio for 15's sound loader: its public tools are the 16 ones already, only its own track reads are replaced."""
    from .. import facade as F, facade16 as F16
    from . import host16_reads as reads
    from .mailbox import BridgeError

    def read(call):
        return F16._with_session(studio, only, "instrument_preset_load", call)

    class Here(SoundTracks, F.CubaseStudio):
        def plugins_read_slots(self, *args, **kwargs):
            return preset_slots(studio, only, *args, **kwargs)

        def _track_names(self):
            return read(lambda s: {str(n["name"]) for n in s.tree()["nodes"] if n.get("name")})

        def _track_name_and_family(self, track):
            def find(s):
                nodes = reads._tracks(s.tree())
                found = reads.match_tracks(s.project, nodes, track)
                return nodes[found[0]] if len(found) == 1 else None
            try:
                node = read(find)
            except (BridgeError, ValueError):
                return None
            return (node["name"], node.get("native_class_family")) if node and node.get("name") else None

        def _instrument_preset_file_load(self, track, preset_path, *, checkpoint=None, **more):
            if _by_browser(preset_path):      # .SerumPreset / .fxp: 15's own branch, which ends in _load_by_browser
                return super()._instrument_preset_file_load(track, preset_path, checkpoint=checkpoint, **more)
            from .host16_plugin_editor import prepare_file313
            prepare_file313(studio)
            return read(lambda s: run(s, track, preset_path, checkpoint, expected_state=more.get("expected_state"),
                                      expected_instance=more.get("expected_instance"), _rack_studio=studio))

        def _load_by_browser(self, *args, **kwargs):
            editor = _browser(only)
            if editor is not None:
                return editor.load_by_browser(studio, only, *args, **kwargs)
            raise BridgeError("The plug-in's own preset browser is not served on Cubase 16 yet. Nothing was sent.",
                              outcome="not_submitted")
    here = Here.__new__(Here)
    here.__dict__ = studio.__dict__
    return here


def _editor_only(studio, sound_id, only):
    """Sounds that load only through the plug-in's own editor or a file drop on it: those routes are not part of this module."""
    sound = studio.sounds.get(sound_id.strip()) if isinstance(sound_id, str) else None
    way = (sound or {}).get("_route")
    return (way in ("plugin_file_drop", "kontakt_rack_multi", "kontakt_rack_snapshot")
            or way == "plugin_browser" and _browser(only) is None and not (sound.get("format") == "vital" and sound.get("plugin") == "Vital"))


def _keep(kwargs):
    """15 facade.instrument_preset_load: the browser stays open only inside a bounded batch."""
    from . import batch_scope
    batch = batch_scope.current()
    return bool(kwargs.get("keep_browser_open")) and batch is not None and not batch.per_call


def route(name, studio, only, args, kwargs):
    from .. import facade16 as F16

    if name == "instrument_preset_load" and kwargs.get("action") == "restore_snapshot":
        from .host16_swap import restore
        return restore(studio, only, *args, **kwargs)
    if name == "instrument_preset_load" and kwargs.get("action") == "save_snapshot":
        from .host16_synth_live import Live, save_snapshot
        track = args[0] if args else kwargs.get("track")
        if not track:   # 15 validates the required target before releasing its own cached browser lease.
            raise ValueError("save_snapshot needs the Instrument track whose sound to save.")
        studio._close_cached_browsers()
        return save_snapshot(Live(studio, only), track, kwargs.get("name"), kwargs.get("checkpoint"))
    if name == "instrument_preset_load" and kwargs.get("sound_id") is not None:
        from . import host16_kontakt as kontakt
        if kontakt.by_drop(studio, kwargs["sound_id"]):
            return kontakt.route(name, studio, only, args, kwargs)
        if not _state_available(only) or _editor_only(studio, kwargs["sound_id"], only):
            sid = kwargs["sound_id"]
            rec = studio.sounds.get(sid.strip()) if isinstance(sid, str) else None
            if (rec or {}).get("_route") == "plugin_browser" and _browser(only, require_input=False) and not _browser(only):
                return {"status": "not_loadable", "submitted": False, "written": False, "sound_id": sid,
                        "route": "plugin_browser", "reason": "plugin_editor_input_not_observed_on_16",
                        "why_not": "This sound requires the instrument's own browser (U16). No track was created."}
            return F16.ROUTES[name](studio, only, *args, **kwargs)
        return _here(studio, only)._load_sound(kwargs["sound_id"], args[0] if args else kwargs.get("track"), kwargs.get("position", "1:1"),
                                               checkpoint=kwargs.get("checkpoint"), foreground=kwargs.get("foreground", "auto"),
                                               keep_browser_open=_keep(kwargs))

    def file_load(track, preset_path, *, checkpoint=None, foreground="auto", **_):
        if Path(preset_path).suffix.lower() == ".wav":
            return F16._with_session(studio, only, name, lambda s: _wave326(s, track, preset_path, checkpoint))
        if _by_browser(preset_path) and _browser(only) is None:
            return {"status": "not_loadable", "written": False, "submitted": False,
                    "route": "plugin_browser", "track": track, "reason": "plugin_editor_input_not_observed_on_16",
                    "why_not": "This format requires the instrument's own browser (U16). Use a .vstpreset if available."}
        return _here(studio, only)._instrument_preset_file_load(track, preset_path, checkpoint=checkpoint, foreground=foreground,
                                                                keep_browser_open=_keep(kwargs))

    def slot(action, channel, slot_index, *, section, preset_path=None, checkpoint=None, **_):
        # A Cubase Instrument slot always resolves to .instrument.0 in the inventory.
        if type(slot_index) is not int or slot_index != 0:
            raise ValueError("Instrument has a single slot, slot_index=0. No preset was sent.")
        if not preset_path:
            raise ValueError("action='apply_preset' requires preset_path (an instrument preset file).")
        result = studio.instrument_preset_load(channel, preset_path=preset_path, checkpoint=checkpoint)
        return {**result, "routed_to": "instrument_preset_load"}
    return (slot if name == "plugin_slot_control" else file_load)(*args, **kwargs)


# plugin_slot_control has one entry per lane: slot moves (host16_insert_move) and the instrument preset share it.
def slot_available(only, name, args, kwargs):
    from . import host16_insert_move as move
    return move.available(only, name, args, kwargs) or available(only, name, args, kwargs)


def slot_route(name, studio, only, args, kwargs):
    from . import host16_insert_move as move
    return (move.route if move.available(only, name, args, kwargs) else route)(name, studio, only, args, kwargs)

def _sampler_result327(result):
    # Only the WAV transform goes here. Its source_reference_matches is derived
    # from the owned phase-2 component with the independent inspect digest.
    check = result.get("verification") or {}
    after = check.get("applied_component_sha256")
    current = check.get("observed_component_sha256")
    if (result.get("route") == "sampler_component_reference"
            and result.get("status") == "incomplete" and result.get("outcome") == "changed_after_load"
            and not any(result.get(k) for k in ("result_unknown", "busy", "settlement_error", "failed_stage"))
            and result.get("receipt_pending") is False and result.get("receipt_released")
            and result.get("instrument_left_changed") is True
            and check.get("sdk_setters_ok") is True
            and check.get("independent_readback_attempted") is True
            and check.get("independent_readback_matches") is False
            and check.get("component_changed_from_original") is True
            and isinstance(after, str) and len(after) == 64 and after == current
            and result.get("source_reference_matches") is True):
        result.update(status="applied", outcome="sample_reference_confirmed",
                      match_basis="retained_sampler_component_and_source",
                      retryable=False, automatic_retry_allowed=False,
                      notice="WAV reference confirmed. The component matched. The full plug-in state differed after refresh.")
        result.pop("error", None)
        check["independent_sample_reference_match"] = True
    return result


def _wave326(s, channel, source, checkpoint=None):
    """Bind once and derive the requested path edit from that same instance's captured component."""
    from .host16_plugin_reports import binding
    from .host16_preset_file import SAMPLER_CLASS, _sampler_retarget, sampler_reference
    from .state_snapshot import build_vstpreset, first_archive_file, parse_state_archive
    import tempfile
    source = Path(source).resolve(strict=True)
    if not source.is_file():
        raise ValueError("Select a WAV file for the sampler.")
    bound = binding(s, channel, "Instrument", 0)
    row = bound.get("slot_observation") or {}
    if (bound.get("observed_state") != "loaded" or row.get("channel_class") != "sampler"
            or row.get("class_id") != SAMPLER_CLASS or not row.get("slot_identity_token")):
        raise ValueError("WAV needs a Sampler Track. Use audio_import for an audio event.")
    ch = bound["channel_id"]
    instance = f"{ch}.instrument.0.{row['node_identity_token']}.{row['controller_identity_token']}"
    local = {}
    def prepare(cap, directory, receipt):
        arc = parse_state_archive(first_archive_file(directory, receipt).read_bytes())
        base = arc.original
        if (arc.receipt != receipt or cap.get("receipt_id") != receipt or arc.phase != 0
                or cap.get("processor_FUID_ASCII") != SAMPLER_CLASS or base.processor_fuid != SAMPLER_CLASS
                or not base.complete or base.component_sha256 != cap.get("original_component_sha256")):
            raise ValueError("The captured Sampler Control component did not match. No WAV submitted.")
        changed, previous = _sampler_retarget(base.component, str(source))
        local.update(directory=directory, receipt=receipt, before=previous or None, same=changed is None)
        # Send component plus setComponentState using the native loader. Do not replay
        # the previous controller's project store or path over the new reference.
        if changed is not None:
            return build_vstpreset(SAMPLER_CLASS, changed)
    with tempfile.TemporaryDirectory(prefix="sampler-track-", ignore_cleanup_errors=True) as tmp:
        result = load(s, ch, Path(tmp)/"reference.vstpreset", checkpoint,
                      expected_instance=instance, from_capture=prepare)
    result.pop("preset_path", None)
    result.update(route="sampler_component_reference", state_application_status=result.get("status"),
                  requested_source_path=str(source), plugin_id=instance,
                  audio_verified=False, embedded=False)
    if "before" in local:
        result["previous_source_path"] = local["before"]
    if local.get("same") and result.get("status") in ("unchanged", "no_change"):
        result["source_path"] = local["before"]
        result["source_reference_matches"] = True
    # Do not issue another setter, nor infer the loaded path from the request.
    sha = (result.get("verification") or {}).get("observed_component_sha256")
    if sha and local.get("receipt"):
        rid = local["receipt"]
        try:
            for file in sorted(local["directory"].glob(f"state-{rid}-*.bin"),
                               key=lambda f: int(f.stem.rsplit("-", 1)[1]), reverse=True):
                arc = parse_state_archive(file.read_bytes())
                if arc.receipt != rid or arc.phase != 2:
                    continue
                after = arc.expected
                if after.complete and after.processor_fuid == SAMPLER_CLASS and after.component_sha256 == sha:
                    info = sampler_reference(after.processor_fuid, {"Comp": after.component})
                    result["sampler_control"] = info
                    if info["sample_assigned"] is not None:
                        actual = info["source_path"]
                        result["source_path"] = actual
                        result["source_reference_matches"] = bool(actual and Path(actual) == source)
                        if not result["source_reference_matches"] and result.get("status") == "applied":
                            result.update(status="incomplete", outcome="different_sampler_reference",
                                          automatic_retry_allowed=False)
                break
        except (OSError, ValueError, RuntimeError) as exc:
            result["reference_read_note"] = str(exc)
    if "source_reference_matches" not in result:
        result.update(source_reference_matches=None,
                      reference_note="No confirmed WAV reference after this request. Inspect the slot to see the current file.",
                      inspect_sample=dict(action="inspect_preset",channel=ch,section="Instrument",slot_index=0))
    return _sampler_result327(result)
