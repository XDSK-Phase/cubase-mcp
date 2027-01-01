"""kontakt_rack, Kontakt files and the file drop on Cubase 16 (inventory rows 245 finish_load and 247 to 254).

Every step is 15's own: kontakt_rack.py, kontakt_loader.py, kontakt_panel.py, kontakt_routes.py, adapters/plugin_file_drop.py,
adapters/drop_recovery.py and the helpers of facade.CubaseStudio, all unchanged. `Kontakt` is the studio they are given: its public
tools are the 16 ones, and the sessions they open themselves address an instrument by its mixer channel, as the 16 bridge does."""
from __future__ import annotations

from contextvars import ContextVar

from . import host16_plugin_editor as editor
from .host16_instrument_state import SoundTracks
from .host16_session import Turn
from .host16_synth_live import STATE_OP, Live, LiveMailbox, LiveSession
from .mailbox import BridgeError

FLAG = "plugin_file_drop_v1"
# Only a drop operation, never a later finish_load or another batch job, owns the freshly selected instance.
_drop_owner = ContextVar("host16_kontakt_drop_owner", default=None)
_GATE = "inspect_native_project_activation_gate"
_PENDING = "inspect_pending_plugin_file_drop"
_OPEN_CLOSE = ("open_plugin_editor", "close_plugin_editor")
_DROP = ("drop_file_on_plugin_editor", "observe_plugin_file_drop")
_LOOK = ("inspect_plugin_editor", "inspect_plugin_windows", "drive_plugin_editor", "inspect_plugin_editor_input")
_DROP_ROUTES = ("plugin_file_drop", "kontakt_rack_multi", "kontakt_rack_snapshot")


def _flags(only) -> dict:
    flags = ((getattr(only, "status", None) or {}).get("read_chain") or {}).get("plugin_features")
    return flags if isinstance(flags, dict) else {}


def drops(only) -> bool:
    """The bridge opens editors and takes the file drop. The state receipt is optional, as on 15 (receipt=0:state=none)."""
    return _flags(only).get(FLAG) is True and editor.served(only)


class KontaktSession(LiveSession):
    """15's adapters read a refusal from the reply, so these requests answer as on 15 (host16_plugin_editor.Wire)."""

    def call(self, command, *, writes=False, checkpoint=None, **more):
        op = command.partition(":")[0]
        # The next operation invalidates any unused rack proof. This is local to
        # this session, not to the editor, sound ledger or a later drop.
        self.__dict__.pop("_rack_capture", None)
        if op == _GATE:
            return self._gate()
        if op not in _OPEN_CLOSE + _DROP + _LOOK and op != STATE_OP:
            return super().call(command, writes=writes, checkpoint=checkpoint, **more)
        head, mark, tail = command.partition(":track_ref=")
        if not mark:
            return editor.Wire(self, None)._send(command, writes, checkpoint)
        ref, _, rest = tail.partition(":")
        native = self.channel_of(ref)
        if op == "open_plugin_editor":
            self._drop_wire = editor.Wire(self, native, _drop_owner.get())
        wire = getattr(self, "_drop_wire", None)
        if wire is None:
            wire = editor.Wire(self, native)
        elif wire._native != native:
            return editor.changed_target(command, "The instrument channel changed after editor selection.")
        if op in _OPEN_CLOSE:      # track_id is the channel already. Leave other editor owners alone.
            return wire.call(f"{head}:track_ref={editor._REF}:{rest}", writes=writes, checkpoint=checkpoint)
        owner = ""
        # Only a rack-specific selection in THIS session can supply a capture
        # hint. In particular do not inherit a similarly named mailbox attribute.
        intention = vars(self).get("_snapshot_instance")
        if (op == STATE_OP and head.startswith(STATE_OP + ":action=capture:")
                and intention is not None):
            # A dialog/drop operation already carries its own Wire owner.
            if wire._expected and wire._expected != intention:
                return editor.changed_target(command, "The editor and the rack no longer identify the same instrument.")
            if not wire._expected:
                owner = self._capture_scope(native)
        reply = wire._send(f"{head}:track_id={native}:{owner}{rest}", writes, checkpoint)
        if owner and writes and reply.get("ok") is True and not reply.get("result_unknown"):
            from .host16_context import _same_source
            rid = reply.get("receipt_id")
            if type(rid) is int and rid > 0 and _same_source(self.project, reply):
                # _capture_scope used owner_for on this exact instrument id
                # (project, channel, node, controller) to build the native command.
                self._rack_capture = (self.project.id, intention, rid)
        return reply

    def _require_preset_capture(self, project, plugin_id, receipt_id):
        """Same instance proof as the 16 preset loader; no parameter page on a scoped capture."""
        proof = vars(self).pop("_rack_capture", None)
        if proof is None:
            if (vars(self).get("_snapshot_instance") is not None
                    and _flags(self.only).get("instrument_preset_owner_v1") is True
                    and not getattr(vars(self).get("_drop_wire"), "_expected", None)):
                raise RuntimeError("No matching owner-scoped Kontakt capture. No routing was sent.")
            from ..kontakt_routes import require_instance
            return require_instance(self, project, plugin_id)
        if (type(receipt_id) is not int or proof != (project.id, plugin_id, receipt_id)
                or self.project.id != project.id or vars(self).get("_snapshot_instance") != plugin_id):
            raise RuntimeError("The selected Kontakt instance changed. No routing was sent.")

    def _inspect_rack_capture16(self, adapter, project, ref, archive, path, checkpoint):
        """Read the selected instrument. Never retry a native capture with an uncertain outcome."""
        from types import SimpleNamespace
        from .mailbox import ModalDialogUp
        from .cooperation import current
        from . import host16_presets as presets
        from ..kontakt_loader import KONTAKT_CLASS_ID
        features = _flags(self.only)
        if (features.get("instrument_preset_state_v1") is False and features.get("instrument") is True
                and presets.enabled(self.only, presets.SNAPSHOT)):
            # Same opt-in, read-only SDK path as save_instrument. The selected
            # channel and both instance tokens remain mandatory in the SDK call.
            if checkpoint:
                checkpoint()
            plugin_id = self._snapshot_instance
            if not plugin_id or not plugin_id.startswith(f"{project.id}.{self.channel_of(ref)}.instrument.0."):
                raise BridgeError("Instrument changed before the Kontakt state read.")
            data = presets.snapshot(self, plugin_id, payload=True, expected_class=KONTAKT_CLASS_ID)
            info = dict(capture_request_id=str(data["id"]), capture_source=presets.SNAPSHOT)
            if not data["byte_stable"] or not data["preset_exportable"]:
                return dict(info, status="incomplete", error="No stable instrument component in the SDK snapshot.")
            presets.files.export_new(data, path)
            return dict(info, status="saved")

        info = dict(capture_source=STATE_OP)
        def observe(command, **kwargs):
            settle = command.startswith(STATE_OP + ":action=settle:")
            key = "settle_request_id" if settle else "capture_request_id"
            try:
                result = self.call(command, **kwargs)
            except ModalDialogUp as exc:
                turn = current()
                if turn is not None:
                    turn.modal_handoff()
                info.update(busy=True, modal_dialog_open=True, reason="modal_dialog_open",
                            request_id=str(exc.request_id), automatic_retry_allowed=False, do_not_replay=True)
                result = dict(ok=False, id=exc.request_id, error=str(exc))
            if result.get("id") is not None:
                info[key] = str(result["id"])
            return result
        result = adapter(SimpleNamespace(call=observe), project, ref, archive, path, checkpoint=checkpoint)
        return {**result, **info}

    def _gate(self):
        """What adapters/drop_recovery.py asks of 15's gate, from the 16 bridge's own record of its receipt."""
        reply = editor.Wire(self, None)._send(_PENDING, False, None)
        root, receipt = reply.get("active_project_root"), reply.get("state_receipt_id")
        stable = reply.get("ok") is True
        mine = [dict(kind="Instrument_preset_state_owned_or_unknown", receipt_id=receipt)] if receipt else []
        return {**reply, "registry": dict(available=stable, active_project_root=root, busy=False, blocked=False), "registry_stable": stable,
                "broker_matches_active_root": stable, "broker_project_root": root, "pending_inventory_overflow": False,
                "pending_receipts": mine, "pending_receipt_count": len(mine)}


class KontaktMailbox(LiveMailbox):
    kind = KontaktSession


def _of15(name):
    """A private helper of 15's facade, run on this view."""
    def method(self, *args, **kwargs):
        from ..facade import CubaseStudio
        return getattr(CubaseStudio, name)(self, *args, **kwargs)
    method.__name__ = name
    return method


def _rack_destination16(project_id, source, graph):
    """Only current peers already joined by host16_p4._bound_ports. Never choose the first menu entry."""
    ports = graph.get("current_destinations")
    trace = dict(track_id=source["track_id"], track_name=source["track_name"], output_channel=graph.get("output_channel"),
                 request_id=graph.get("request_id"), destinations=[])
    if graph.get("track_id") != source["track_id"] or (graph.get("midi_output") or {}).get("complete") is not True:
        return None, trace, "MIDI output changed or could not be read."
    if not ports:
        return None, trace, "The MIDI track has no connected instrument. Choose the Instrument track directly."
    catalog = {d["port_ref"]:d for d in graph.get("available_destinations", ())
               if d.get("destination_kind") == "instrument_slot_midi_input"}
    owners = set()
    for port in ports:
        candidate = catalog.get(port.get("port_ref"), {})
        ref = port.get("instrument_track_ref")
        channel, device = candidate.get("instrument_channel_id"), candidate.get("loaded_device_ref")
        target = port.get("instrument_track_id")
        joined = (port.get("instrument_track_join_verified") is True and ref and target == f"{project_id}.{ref}"
                  and target == candidate.get("instrument_track_id") and candidate.get("instrument_track_join_verified") is True
                  and device and device == port.get("owner_ref") and channel)
        link = dict(port_ref=port["port_ref"], input_bus_index=port.get("native_input_bus_index"), verified=bool(joined))
        if joined:
            owners.add((target, ref, channel, device))
            link.update(track_id=target, track_name=port.get("instrument_track_name"), channel_id=f"{project_id}.{channel}")
        trace["destinations"].append(link)
    if len(owners) != 1 or not all(p["verified"] for p in trace["destinations"]):
        return None, trace, "The current MIDI outputs do not identify a single instrument. Pass the Instrument track ID."
    target, ref, channel, device = owners.pop()
    return dict(track_id=target, track_ref=ref, track_name=ports[0].get("instrument_track_name") or ref,
                family="native_instrument_track_event", _midi_owner=(f"{project_id}.{channel}", device)), trace, None


class Kontakt(SoundTracks, Live):
    def __init__(self, studio, only):
        object.__setattr__(self, "_studio", studio)
        object.__setattr__(self, "_only", only)

    def __setattr__(self, name, value):      # the rack record and the pending drops belong to the server's studio
        setattr(self._studio, name, value)

    @property
    def mailbox(self):
        return KontaktMailbox(self._studio.mailbox, self._only, Turn("kontakt_rack"))

    def plugins_read_slots(self, *args, **kwargs):
        from .host16_instrument_state import preset_slots
        return preset_slots(self._studio, self._only, *args, **kwargs)

    def _rack_read16(self, project_id, target, read_item):
        """Background lookup only. All edit actions keep the original explicit target."""
        from ..kontakt_rack import _read_kontakt_instance
        from .host16_plugin_load import _PLUGIN_ID
        route = {}
        def incomplete(reason):
            return dict(status="incomplete", written=False, error=reason, track_id=target["track_id"],
                        track=target["track_name"], **route)
        if target["family"].startswith("native_midi_track_event"):
            from .. import facade16
            from .host16_p4 import midi
            def read(s):
                if s.project.id != project_id:
                    raise BridgeError("The active project changed before the MIDI route read.")
                return midi(s, target["track_ref"], "vst_instrument")
            graph = facade16._with_session(self._studio, self._only, "midi_routing_read", read)
            instrument, trace, reason = _rack_destination16(project_id, target, graph)
            route["source_midi_track"] = trace
            if reason:
                return incomplete(reason)
            target = instrument
        observed = _read_kontakt_instance(self, target["track_id"])
        if observed["loaded"]:
            if not observed["class_id"]:
                return incomplete("Instrument class not confirmed. Refresh plugins_read_slots for this track.")
            match = _PLUGIN_ID.fullmatch(observed.get("plugin_id") or "")
            channel = observed.get("channel_id")
            if (not match or not channel or not channel.startswith(project_id + ".")
                    or match["channel"] != channel or match["section"] != "instrument" or match["slot"] != "0"
                    or not int(match["node"], 16) or not int(match["controller"], 16)):
                return incomplete("The instrument instance is not bound to this project and channel.")
            if route and target["_midi_owner"] != (channel, match["node"]):
                return incomplete("The routed instrument changed before the slot read. Refresh midi_routing_read.")
        elif route or observed["raw_slot"].get("state") != "empty":
            return incomplete("The instrument slot changed or was not confirmed.")
        return {**read_item(dict(target, _instance=observed, _rack_read16=True)), **route}

    def _drop_target(self, track, *, slot=None):
        from ..facade import CubaseStudio
        from .sound_outcome import instance
        if slot is None:
            slot = ((self.plugins_read_slots(channel=track, kind="instruments").get("instruments") or {}).get("slots") or [{}])[0]
        target = CubaseStudio._drop_target(self, track, slot=slot)
        if (scope := vars(self).get("_finishing_multi458")) is not None:
            # The ordinary finish call already determined this slot's identity.
            scope["target"] = (target, instance(slot))

        if _drop_owner.get() is not None:
            _drop_owner.set(instance(slot) or "")
        return target

    _track_names = _of15("_track_names")
    _new_track_for = _of15("_new_track_for")

    def _finish_sound_drop(self, track, *, checkpoint=None):
        from ..facade import CubaseStudio
        from .host16_krefresh import finished_multi
        # A Kontakt view belongs to this one dispatch. Don't confer drop
        # ownership on a finish operation or use a user-facing track name.
        scope = {}
        object.__setattr__(self, "_finishing_multi458", scope)
        try:
            out = CubaseStudio._finish_sound_drop(self, track, checkpoint=checkpoint)
        finally:
            vars(self).pop("_finishing_multi458", None)
        finished_multi(self._studio, scope.get("target"), out)
        return out

    def _cache_pending_drop(self, pend):
        self._studio._cache_pending_drop(pend)
        owner = _drop_owner.get()
        if (owner and (pend.queued or pend.submission_unconfirmed)
                and str(pend.file).casefold().endswith(".nkm")
                and not getattr(pend, "_notified_multi458", False)):
            from .host16_krefresh import queued_multi
            queued_multi(self._studio, pend, owner)
            pend._notified_multi458 = True

    _load_sound = _of15("_load_sound")
    _kontakt_apply_routes = _of15("_kontakt_apply_routes")

    def _load_sound_by_drop(self, sound, public, track, checkpoint):
        if not drops(self._only):      # before a track or a plug-in is created for the file
            raise BridgeError("Cubase 16: this bridge does not drop files on a plug-in's editor yet "
                              "(plugin_file_drop_not_observed_on_16). Nothing was sent.", outcome="not_submitted")
        self._studio._close_cached_browsers()      # the bridge holds one editor; 15 does this before a preset file (facade.py:10901)
        from ..facade import CubaseStudio
        token = _drop_owner.set("")
        try:
            return CubaseStudio._load_sound_by_drop(self, sound, public, track, checkpoint)
        finally:
            _drop_owner.reset(token)


def by_drop(studio, sound_id) -> bool:
    sound = studio.sounds.get(sound_id.strip()) if isinstance(sound_id, str) else None
    return (sound or {}).get("_route") in _DROP_ROUTES


def _path(args, kwargs):
    return args[1] if len(args) > 1 else kwargs.get("preset_path")


def available(only, name, args, kwargs) -> bool:
    if name == "kontakt_rack":
        return True
    if name != "instrument_preset_load":
        return False
    action = kwargs.get("action", "load")
    if action == "finish_load":
        return drops(only)
    from ..kontakt_loader import is_kontakt_path
    # D156 facade.py:10321-10334 treats a file given as name like preset_path.
    # Skip the redundant slot census. The drop rechecks its target before delivery.
    path = _path(args, kwargs) or kwargs.get("name")
    return action == "load" and kwargs.get("sound_id") is None and isinstance(path, str) and is_kontakt_path(path)


def route(name, studio, only, args, kwargs):
    view = Kontakt(studio, only)
    if name == "kontakt_rack":
        from ..kontakt_rack import run_kontakt_rack
        return run_kontakt_rack(view, *(args or (kwargs.pop("action", "inspect"),)), **kwargs)
    track, checkpoint = (args[0] if args else kwargs.get("track")), kwargs.get("checkpoint")
    if kwargs.get("action", "load") == "finish_load":      # 15 facade.py:10700-10703
        if not track:
            raise ValueError("finish_load needs the track named in the needs_user result.")
        return view._finish_sound_drop(track, checkpoint=checkpoint)
    if kwargs.get("sound_id") is not None:
        return view._load_sound(kwargs["sound_id"], track, kwargs.get("position", "1:1"), checkpoint=checkpoint,
                                foreground=kwargs.get("foreground", "auto"))
    from ..kontakt_loader import load_kontakt_file_unified
    path = _path(args, kwargs)
    if not track:      # 15 facade.py:10732-10735
        raise ValueError("Pass sound_id (from media_search), track + preset_path (.vstpreset/.vital/.SerumPreset/.nki/.nksn/.nkm), "
                         "or track + name (searched in the instrument's own preset browser / Kontakt index).")
    if path:
        return load_kontakt_file_unified(view, track=track, preset_path=path, checkpoint=checkpoint)
    return load_kontakt_file_unified(view, track=track, name=kwargs.get("name"), checkpoint=checkpoint)


__all__ = ["FLAG", "Kontakt", "available", "by_drop", "drops", "route"]


class _DropControls454:
    """Read PP1 on this exact open session. No second mailbox and no new editor."""
    def __init__(self, s, pid):
        self.turn = Turn("plugin_parameters_read", plugin_id=pid)
        self.project, self.ladder, self.only, self._session = s.project, s.ladder, s.only, s

    def native(self, command):
        from .host16_values import OP
        if (not command.startswith(OP+":") or ":ids=" not in command
                or not command.endswith((":instrument_table=1", ":instrument_read=1"))):
            raise BridgeError("Expected a read of published instrument parameters.")
        vars(self._session).pop("_rack_capture", None)  # same lifetime as KontaktSession.call
        packet = self._session.native(command)
        if isinstance(packet,dict) and isinstance(packet.get("parameters"),list):
            for q in packet["parameters"]:
                if isinstance(q,dict) and q.get("display") and (
                        "display_result" in q and (type(q["display_result"]) is not int or q["display_result"] != 0)
                        or q.get("display_available") is False):
                    raise BridgeError("Contradictory controller display in the snapshot observation.")
        return packet


def _published454(view, plugin_id, ids, *, project=None, preparing=False):
    """None means legacy caller. An inconclusive exact read never falls back to page numbers."""
    from . import batch_scope, host16_instrument_values as iv, host16_param_selection as select
    from ..kontakt_loader import KONTAKT_CLASS_ID
    from ..kontakt_rack import _requires_pause
    during = project is not None
    if during:
        if not isinstance(view, KontaktSession) or not iv.enabled(view.only):
            return None
        guard = vars(view).get("_drop_wire")
        if (not guard or guard._expected != plugin_id
                or not plugin_id.startswith(f"{project.id}.{guard._native}.instrument.0.")
                or any(getattr(view.project,k) != getattr(project,k) for k in ("id","pid","thread","root"))
                or view.turn.uncertain_write):
            return []
        reader = _DropControls454(view, plugin_id)
    elif not isinstance(view, Kontakt) or not iv.enabled(view._only):
        return None
    unique = sorted({n for n in ids if type(n) is int and 0 <= n <= 0xffffffff})
    out = []
    count = None
    with batch_scope.fresh_reads():
        for start in range(0,len(unique),200):
            requested = unique[start:start+200]
            if during:
                page = select.by_id(reader, plugin_id, requested, limit=len(requested))
            else:
                page = view.plugin_parameters_read(plugin_id=plugin_id,
                      query="id:"+",".join(map(str,requested)), offset=0, limit=len(requested), display=True)
            if isinstance(page,dict):
                if page.get("modal_dialog_open") or page.get("blocked_by_dialog") or page.get("reason") == "modal_dialog_open":
                    from .mailbox import ModalDialogUp
                    raise ModalDialogUp(page.get("request_id") or 0, page)
                if page.get("busy") or page.get("status") in ("busy","needs_user"):
                    raise BridgeError("Cubase is busy during the Kontakt parameter read.",
                                      outcome="busy", request_id=page.get("request_id"))
                if page.get("do_not_replay") or _requires_pause({k:v for k,v in page.items() if k!="parameters"}):
                    raise BridgeError("The Kontakt parameter read was interrupted.",
                                      outcome="unknown", request_id=page.get("request_id"))
                if preparing and (page.get("plugin_id",plugin_id) != plugin_id
                        or page.get("class_id", KONTAKT_CLASS_ID) != KONTAKT_CLASS_ID
                        or page.get("reason") in ("instrument_changed","same_tokens_other_class")
                        or page.get("instance_note") and start > 0):
                    changed = BridgeError("The Kontakt instance changed before the snapshot was sent.",
                                          request_id=page.get("request_id"))
                    changed.instrument_identity_conflict = True
                    raise changed
            if (not isinstance(page,dict) or page.get("plugin_id") != plugin_id
                    or page.get("class_id") != KONTAKT_CLASS_ID
                    or page.get("query_match") != "exact_parameter_ids_in_request_order"
                    or page.get("ok") is False or page.get("status") in ("failed","incomplete","refused","not_submitted")
                    or type(page.get("offset")) is not int or page["offset"] != 0 or page.get("next_offset") is not None
                    or page.get("read_only") is not True or page.get("instance_note")
                    or page.get("error")
                    or type(page.get("total_plugin_parameters")) is not int
                    or count is not None and count!=page["total_plugin_parameters"]):
                return []
            count = page["total_plugin_parameters"]
            rows = page.get("parameters")
            if not isinstance(rows, list) or any(not isinstance(r,dict) for r in rows):
                return []
            echoed = [r.get("parameter_id") for r in rows]
            if not all(type(k) is int for k in echoed):
                return []
            found = set(echoed)
            if len(found) != len(echoed) or echoed != [k for k in requested if k in found]:
                return []
            out.extend(r for r in rows if not r.get("hidden") and not r.get("data")
                       and r.get("can_automate") is True and r.get("title") != "NIKT0008"
                       and type(r.get("normalized")) in (int,float) and 0 <= r["normalized"] <= 1)
    return out
