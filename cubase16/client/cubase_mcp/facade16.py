"""R18-E: the Cubase 16 write routes of the EXISTING facade methods (no new tool, no new entry point).

`routed16(name)` decorates a facade method: the method runs unchanged; only when its census meets a Cubase 16
read-chain bridge (ReadChainOnly) whose status carries a compiled write ladder, the same call continues here with the
same arguments (core/host16_writes.py) and answers in the method's 15 result shape. A bridge without the write ladder
re-raises the unchanged R16-C5 refusal. On Cubase 15 ReadChainOnly is never raised, so nothing changes there.
"""
from __future__ import annotations

from functools import wraps
import re

from .core import host16_versions as _versions399
from .core import host16_contract as _C, host16_outcomes as _O
from .core.host16_reads import ReadChainOnly
from .core.mailbox import BridgeError, ModalDialogUp


def _census16(studio):
    """ReadChainOnly of the bridge that answers now, or None (any other host, or no answer)."""
    from .core.host import active_project
    from .core import batch_scope
    try:
        with studio.mailbox.session() as session, batch_scope.fresh_reads():
            active_project(session)
    except ReadChainOnly as only:
        return only
    except BridgeError:
        return None
    return None


def is16(studio) -> bool:
    """The bridge that answers now is a Cubase 16 one (asked only for a word that exists on 16 alone)."""
    return _census16(studio) is not None


def live_transport(only):
    """The playhead / locator read of a bridge with levels, or None (then the read chain's own answer stands)."""
    from .core.host16_writes import has_writes
    if not has_writes(only):
        return None

    def read(session, project):
        from .core.host16_ladder import Ladder
        return Ladder(session, only, project).read_transport()
    return read


def mixer_read(session, only, channel, keys, *, observer=None):
    """keys: {name in the answer: channel field} of the fields asked for, or None for the whole row."""
    from .core import host16_reads
    state = host16_reads.mixer_read(session, only, channel, None if keys is None else set(keys.values()),
                                    **({"observer": observer} if observer is not None else {}))
    if keys is not None and "modulators" in keys:
        _modulators(session, only, state)
    if keys is not None:
        state["channels"] = [{**{k: row.get(source) for k, source in keys.items()},
                              **{k: row[k] for k in ("volume_normalized", "volume_db_text", "volume_db_why",
                                                     "volume_db_settled_by", "control_issues", "control_details") if k in row}}
                             for row in state["channels"]]
        if "pan" in keys:
            for info in [state.get("control_display_notes"), *(row.get("control_details") for row in state["channels"])]:
                if info and "pan_normalized" in info:
                    info["pan"] = info["pan_normalized"]
                    if "pan_normalized" not in keys:
                        info.pop("pan_normalized")
    return state


def _modulators(session, only, state):
    """Modulator plugin_ids are handed out like slot ids, and plug-in targets get their parameter's title."""
    from . import facade as F
    from .core import host16_features as X, host16_param_selection as selection
    from .core.host16_session import Session16, Turn
    from .core.parameter_data import forget
    slots = [slot for row in state["channels"] for slot in (row.get("modulators") or {}).get("slots") or ()]
    if handed_out := {slot.get("plugin_id") for slot in slots} - {None}:
        forget(handed_out.__contains__)
    for row in state["channels"]:
        for slot in (row.get("modulators") or {}).get("slots") or ():
            F._remember_plugin(slot.get("plugin_id"), name=slot.get("plugin_name"))
            for link in slot.get("routings") or ():
                F._remember_plugin(link["target"].get("plugin_id"), name=link["target"].get("plugin_name"))
    X.name_targets(state, lambda plugin_id, ids: selection.by_id(
        Session16(session, only, Turn("plugin_parameters_read")), plugin_id, ids, limit=200, include_hidden=True, display=False)["parameters"])


def routed16(name: str, *, first: bool = False):
    """`first`: the method talks to the bridge without a census of its own, so on a session known to be on Cubase 16
    the census comes first, and before the session is bound its named refusal leads here."""
    def deco(fn):
        @wraps(fn)
        def method(self, *args, **kwargs):
            from .core import host16_synth_live
            if name in ("routing_read","routing_set"):
                param, alias = ("target","channel") if name == "routing_read" else ("channel","target")
                if alias in kwargs:
                    other = kwargs.pop(alias)
                    given = args[0] if args else kwargs.get(param)
                    if other and given and other != given:
                        raise ValueError("Supply one source channel in channel or target.")
                    if not args and not given:
                        kwargs[param] = other
            if name == "midi_routing_read" and "detail" in kwargs:
                detail = kwargs.pop("detail")
                if detail not in ("summary", "full"):
                    raise ValueError("Use detail='summary' or 'full'.")
                result = method(self, *args, **kwargs)
                return _compact_midi_routes(result) if detail == "summary" else result
            only = None
            native_receipt = False
            if name == "plugin_slot_control" and (args[0] if args else kwargs.get("action")) in ("inspect_curve", "set_curve", "inspect_script", "set_script"):
                only = _census16(self)
                if only is None:
                    raise BridgeError("Shaper and ModScripter require Cubase 16.", outcome="not_submitted")
                kwargs.setdefault("section", "Modulators")
            if name == "plugin_parameters_set" and "step_values" in kwargs:
                if kwargs["step_values"] is None:
                    kwargs.pop("step_values")
                else:
                    only = _census16(self)
                    if only is None:
                        raise BridgeError("Step Modulator step_values needs Cubase 16.", outcome="not_submitted")
            if name=="midi_transform_notes":
                op=args[0] if args else kwargs.get("action")
                t_prefs={k:kwargs.pop(k) for k in ("use_range","use_scale_correction","top_note","bottom_note","key_note","old_ref_key_note","old_scale_number") if k in kwargs}
                l_prefs={k:kwargs.pop(k) for k in ("legato_mode",) if k in kwargs}
                s_prefs={k:kwargs.pop(k) for k in ("root_key","show_scale_guides","snap_pitch_editing","snap_live_input","use_chord_track","chord_track_mode") if k in kwargs}
                scale_num=kwargs.pop("scale_number",None)
                if op=="native_transpose_settings":
                    if len(args)>1 or (args and "action" in kwargs):
                        raise TypeError("Pass one action, then named settings.")
                    if any(v is not None for k,v in kwargs.items() if k not in ("action","part","semitones","checkpoint")) or any(v is not None for v in (*l_prefs.values(),*s_prefs.values())):
                        raise ValueError("Use only part and transpose preference fields with native_transpose_settings.")
                    from .core import host16_transpose_settings
                    return host16_transpose_settings.run(self,_census16(self),part=kwargs.get("part"),
                            semitones=kwargs.get("semitones"),scale_number=scale_num,
                            checkpoint=kwargs.get("checkpoint"),**t_prefs)
                if any(v is not None for v in t_prefs.values()):
                    raise ValueError("Transpose settings require native_transpose_settings.")
                if op=="native_length_settings":
                    if len(args)>1 or (args and "action" in kwargs):
                        raise TypeError("Pass one action, then named settings.")
                    if scale_num is not None or any(v is not None for k,v in kwargs.items() if k not in ("action","part","checkpoint")) or any(v is not None for v in s_prefs.values()):
                        raise ValueError("Use only part and legato_mode with native_length_settings.")
                    from .core import host16_length_settings
                    return host16_length_settings.run(self,_census16(self),part=kwargs.get("part"),
                            checkpoint=kwargs.get("checkpoint"),**l_prefs)
                if any(v is not None for v in l_prefs.values()):
                    raise ValueError("Length settings require native_length_settings.")
                if op=="native_scale_settings":
                    if len(args)>1 or (args and "action" in kwargs):
                        raise TypeError("Pass one action, then named settings.")
                    if any(v is not None for k,v in kwargs.items() if k not in ("action","part","checkpoint")):
                        raise ValueError("Use only part and Scale Assistant fields with native_scale_settings.")
                    from .core import host16_scale_settings
                    return host16_scale_settings.run(self,_census16(self),part=kwargs.get("part"),
                            scale_number=scale_num,checkpoint=kwargs.get("checkpoint"),**s_prefs)
                if any(v is not None for v in s_prefs.values()):
                    raise ValueError("Scale Assistant settings require native_scale_settings.")
                if scale_num is not None:
                    raise ValueError("Use scale_number with native_transpose_settings or native_scale_settings.")
                for field in ("end_strength","end_slope"):
                    if kwargs.get(field) is None:
                        kwargs.pop(field,None)
                if "end_strength" in kwargs or "end_slope" in kwargs:
                    if op!="strum" or "end_strength" not in kwargs:
                        raise ValueError("Use end_strength and optional end_slope with action='strum'.")
                    if only is None:
                        only=_census16(self)
                    if only is None:
                        raise BridgeError("Two-edge timing needs Cubase 16.",outcome="not_submitted")
                if kwargs.get("pitch_range") is not None:
                    if op!="transpose":
                        raise ValueError("Use pitch_range with transpose.")
                    only=_census16(self)
                    if only is None:
                        raise BridgeError("pitch_range requires Cubase 16.",outcome="not_submitted")
                else:
                    kwargs.pop("pitch_range",None)
                if op in ('delete_identical_notes', 'trim_overlaps_same_pitch', 'trim_overlaps_by_onset', 'nudge', 'nudge_start', 'nudge_end', 'reverse_onsets', 'trim_start', 'trim_end', 'quantize_lengths'):
                    only=_census16(self)
                    if only is None:
                        raise BridgeError("This timing or note cleanup operation requires Cubase 16.",outcome="not_submitted")
                elif "cut_line" in kwargs:
                    raise ValueError("Use cut_line with trim_start or trim_end.")
                elif "shift_ticks" in kwargs:
                    raise ValueError("Use shift_ticks with a nudge action.")
            if name == "midi_transform_notes" and "preview" in kwargs:
                preview = kwargs.pop("preview")
                if type(preview) is not bool:
                    raise ValueError("preview must be true or false.")
                if preview:
                    if (args[0] if args else kwargs.get("action")) not in ('strum', 'delete_identical_notes', 'trim_overlaps_same_pitch', 'trim_overlaps_by_onset', 'nudge', 'nudge_start', 'nudge_end', 'reverse_onsets', 'trim_start', 'trim_end', 'quantize_lengths'):
                        raise ValueError("Use preview only with action='strum'. No edit sent.")
                    only = only if only is not None else _census16(self)
                    if only is None:
                        raise BridgeError("Cannot identify the Cubase 16 project. No edit sent.", outcome="not_submitted")
                    kwargs["preview"] = True
            if name == "midi_transform_notes":
                action = args[0] if args else kwargs.get("action")
                begin = kwargs.pop("start_strength_pct", None)
                tail = kwargs.pop("end_strength_pct", None)
                contour = {k:kwargs.pop(k) for k in ("strum_fields", "max_spread", "keep_end", "start_enabled", "end_enabled", 'start_slope_pct', 'end_slope_pct', 'target_position_pct') if k in kwargs}
                if action != "native_strum_settings" and any(v is not None for v in contour.values()):
                    raise ValueError("Strum panel fields require native_strum_settings.")
                if action == "native_strum_settings":
                    if len(args) > 1 or (args and "action" in kwargs):
                        raise TypeError("Pass one action, then named settings.")
                    unused = [k for k, v in kwargs.items() if k not in ("action", "part", "event_ids", "checkpoint") and v is not None]
                    if unused:
                        raise ValueError(f"native_strum_settings does not take {', '.join(unused)}. No edit sent.")
                    for key, value in (("start_strength_pct", begin), ("end_strength_pct", tail)):
                        if value is not None and (type(value) not in (int, float) or not -100 <= value <= 100):
                            raise ValueError(f"Use {key} as a number from -100 to 100 percent.")
                    only = _census16(self)
                    chain = only.status.get("read_chain") if only is not None else None
                    midi = chain.get("midi_features") if isinstance(chain, dict) else None
                    if not isinstance(midi, dict) or midi.get("native_strum_settings_v1") is not True:
                        raise BridgeError("This bridge has not reported native Strum panel settings. "
                                          "No edit sent.", outcome="not_submitted")
                    from .core.host16_strum_settings import run
                    return run(self, only, part=kwargs.get("part"), event_ids=kwargs.get("event_ids"),
                               start_strength_pct=begin, end_strength_pct=tail, checkpoint=kwargs.get("checkpoint"), **contour)
                if begin is not None or tail is not None:
                    raise ValueError("Strength percentages require action='native_strum_settings'. No edit sent.")
            if name == "markers_edit" and kwargs.get("marker_type")=="arranger_chain":
                only=_census16(self)
                if not only:
                    raise BridgeError("Arranger chains require Cubase 16.",outcome="not_submitted")
                from .core import host16_existing426
                return _with_session(self,only,name,lambda s: host16_existing426.handle(s,*args,**kwargs))
            if name == "markers_edit" and kwargs.get("marker_type")=="arranger":
                only=_census16(self)
                if not only:
                    raise BridgeError("Arranger section edits require Cubase 16.", outcome="not_submitted")
                from .core import host16_arranger
                return _with_session(self,only,name,lambda s: host16_arranger.handle(s,*args,**kwargs))
            if name == "note_expression_read" and ("scope" in kwargs or "note_ids" in kwargs or "detail" in kwargs):
                scope = kwargs.pop("scope", "part")
                detail = kwargs.pop("detail", False)
                if type(detail) is not bool:
                    raise ValueError("Note Expression detail must be true or false.")
                if kwargs.get("note_ids") is None:
                    kwargs.pop("note_ids", None)
                if scope not in ("part", "editor_selection", "part_selection"):
                    raise ValueError("Use scope='part', 'editor_selection' or 'part_selection'.")
                if detail or scope != "part" or "note_ids" in kwargs:
                    # The 15 method has no selection, note_ids or detail argument.
                    only = _census16(self)
                    if only is None:
                        if detail:
                            raise BridgeError("Note Expression detail requires Cubase 16. "
                                              "Use part= without detail for a complete Part.", outcome="not_submitted")
                        raise BridgeError("Per-selection Note Expression requires Cubase 16. "
                                          "Use part= for a complete Part.", outcome="not_submitted")
                    kwargs["scope"] = scope
                    if detail:
                        kwargs["detail"] = True
            if name in ("midi_compose", "midi_add_notes") and "controls" in kwargs:
                # A Studio caller may explicitly request a single mixed gesture on 16.
                # Never fall through to the note-only 15 method for such a request.
                from . import facade as F
                controls = kwargs.pop("controls")
                if controls is not None and not isinstance(controls, (list, tuple)):
                    raise ValueError("controls must be a list of CC points.")
                if controls:
                    controls = [F.AgentControlInput.model_validate(c) for c in controls]
                    if name == "midi_compose" and kwargs.get("dry_run"):
                        result = fn(self, *args, **kwargs)
                        return {**result, "control_count": len(controls),
                                "preview_controls": [c.model_dump(mode="json") for c in controls],
                                "control_positions": "explicit project positions, unresolved in dry_run"}
                    only = _census16(self)
                    if only is None:
                        raise BridgeError("A mixed note and CC gesture needs a verified Cubase 16 session. "
                                          "No notes or controls were sent.", outcome="not_submitted")
                    kwargs["controls"] = controls
            if name == "project_select":
                if any(kwargs.get(k) is not None for k in ("part", "note_ids", "note_action", "project_id")):
                    if args:
                        raise ValueError("Pass note selection arguments by keyword.")
                    from .core.host16_note_selection import run
                    return run(self, **kwargs)
                for k in ("part", "note_ids", "note_action", "project_id"):
                    kwargs.pop(k, None)
            if name == "project_select" and "range_action" in kwargs:
                if kwargs["range_action"] is None:
                    kwargs.pop("range_action")
                else:
                    from .core.host16_range import validate_action409
                    validate_action409(kwargs["range_action"],kwargs.get("time_range"))
            if name == "project_select" and "time_range" in kwargs:
                if kwargs["time_range"] is None:
                    kwargs.pop("time_range")
                else:
                    only = _census16(self)
                    if only is None:
                        raise BridgeError("Time selection requires Cubase 16. No selection or locator change was sent.")
            if name == "track_organize" and (args[0] if args else kwargs.get("action")) in _versions399.ACTIONS:
                only = _census16(self)
                if only is None:
                    raise BridgeError("Track versions and Duplicate Tracks require Cubase 16. No track command sent.")
            if name == "part_edit" and (args[1] if len(args) > 1 else kwargs.get("action")) in (
                    "duplicate_shared", "to_real_copy"):
                # The normal 15 geometry resolver parses position before its first project read.
                # Do not ask it to parse a Shared Copy gesture, even for a cold auto binding.
                only = _census16(self)
                if only is None:
                    raise BridgeError("Shared MIDI Part actions require Cubase 16. No selection or edit was sent.",
                                      outcome="not_submitted")
            if (name == "kontakt_rack" and (args[0] if args else kwargs.get("action")) == "load_multi"
                    and kwargs.get("routes") is not None
                    and str(kwargs.get("preset_path") or "").lower().endswith(".vstpreset")):
                # The 15 path rejects this pairing before its normal first read. Let 16
                # bind it before validation. No writes are repeated on a negative census.
                pin = getattr(getattr(self, "mailbox", None), "host_pin", None)
                known = pin.session_caps() if pin is not None else None
                if getattr(known, "major", None) != 15:
                    from .core.host import active_project
                    from .core import batch_scope
                    try:
                        with self.mailbox.session() as session, batch_scope.fresh_reads():
                            active_project(session)
                    except ReadChainOnly as exc:
                        only = exc
            if name == "track_preset" and (args[0] if args else kwargs.get("action")) in ("restore_outputs", "save"):
                act_tp = args[0] if args else kwargs.get("action")
                only = _census16(self)
                if only is None:
                    raise BridgeError(f"{act_tp} requires an active Cubase 16 project. Nothing was sent.",
                                      outcome="not_submitted")
            if name == "undo_edit" and kwargs.get("request_id") is not None:
                from .core.host16_receipts import CONSUMED
                rid = str(kwargs["request_id"])
                scope = args[0] if args else kwargs.get("scope")
                native_receipt = (scope in ("midi_batch", "track_creation", "project_undo", "project_redo")
                                  and (rid in CONSUMED or rid in _TRACK_RECEIPTS or _w().known_receipt(rid)))
            if native_receipt or (name == "cubase_command" and str(kwargs.get("category", "")).strip().casefold() == "mcp receipt"):
                # Reserved for 16 ledger acknowledgment. Never pass it to command
                # enumeration or dispatch on another host, even on malformed input.
                only = _census16(self)
                if only is None:
                    raise BridgeError("This receipt is specific to Cubase 16. Nothing was released.",
                                      outcome="not_submitted")
            elif first and host16_synth_live.on_track(name, args, kwargs) and (name != "plugin_slot_control" or
                            (args[0] if args else kwargs.get("action")) in ("inspect_preset", "apply_preset")):
                pin = getattr(getattr(self, "mailbox", None), "host_pin", None)
                caps = pin.session_caps() if pin is not None else None
                from .core.host16_project import expected_16
                if (caps is not None and caps.major == 16 or
                        pin is not None and caps is None and expected_16(self)):
                    only = _census16(self)
                    if only is None:
                        if caps is None and getattr(pin.session_caps(), "major", None) == 15:
                            # A cold automatic pin is now definitively a 15 host.
                            return fn(self, *args, **kwargs)
                        raise BridgeError("Could not verify the bound Cubase 16 host. Nothing was sent.",
                                          outcome="not_submitted")
            # Channel-change previews on 15 belong to restoration. A 16 modulation
            # request must reach the modulation route before that validation runs.
            if (name == "mixer_edit" and only is None and kwargs.get("preview")
                    and kwargs.get("restore_token") is None and not getattr(self, "_view_of_16", False)):
                rows = args[0] if args else kwargs.get("edits")
                if any(getattr(item, "modulation", None) is not None for item in rows or ()):
                    only = _census16(self)
                    if only is None:
                        raise ValueError("Track modulation preview requires Cubase 16.")
            if name == "mixer_edit" and only is None and kwargs.get("restore_token") is not None and not getattr(self, "_view_of_16", False):
                # 15 handles a failed initial census itself. Decide 16 first so a
                # 16 ticket never reaches 15's own restore command on that refusal.
                pin = getattr(getattr(self, "mailbox", None), "host_pin", None)
                from .core.host16_project import expected_16
                if pin is not None and expected_16(self):
                    caps = pin.session_caps()
                    only = _census16(self)
                    if only is None:
                        if caps is None and getattr(pin.session_caps(), "major", None) == 15:
                            # A cold automatic pin is now definitively a 15 host.
                            return fn(self, *args, **kwargs)
                        raise BridgeError("Could not verify the bound Cubase 16 host. Nothing was sent; the restore token is still valid.",
                                          outcome="not_submitted")
            if name=="midi_edit_notes" and only is None:
                rows439 = args[0] if args else kwargs.get("edits")
                if any(hasattr(item439, "lyric_id") or isinstance(item439,dict) and "lyric_id" in item439
                       for item439 in (rows439 or ())):
                    only=_census16(self)
                    if only is None:
                        raise BridgeError("Direct lyric editing needs Cubase 16.", outcome="not_submitted")
            if name == "project_copy_paste":
                only = _census16(self)
                if only is None:
                    raise BridgeError("project_copy_paste requires Cubase 16. Nothing was sent.",
                                      outcome="not_submitted")
            if (name == "part_duplicate" and only is None and kwargs.get("repeat") is None
                    and (args[1] if len(args) > 1 else kwargs.get("start")) is None):
                only = _census16(self)
                if only is None:
                    raise ValueError("part_duplicate needs start (or repeat).")
            if (name == "audio_event_edit" and only is None and kwargs.get("target_track") is not None):
                only = _census16(self)
                if only is None:
                    raise BridgeError("Cross-track audio event duplication requires Cubase 16. Nothing was sent.",
                                      outcome="not_submitted")
            if name=="audio_event_edit":
                replacing_clip = (args[1] if len(args)>1 else kwargs.get("action")) == "replace_clip"
                if not replacing_clip and (kwargs.get("source_path") is not None or kwargs.get("scope") is not None):
                    raise ValueError("Use source_path and scope with action='replace_clip'.")
                if replacing_clip and only is None:
                    only = _census16(self)
                    if only is None:
                        raise BridgeError("Replacing audio clips requires Cubase 16. Nothing was sent.",
                                          outcome="not_submitted")
            if (name=="audio_event_edit" and only is None and
                    (args[1] if len(args)>1 else kwargs.get("action")) in ("transpose_up","transpose_down", "close_gaps","time_pitch")):
                only=_census16(self)
                if only is None:
                    raise BridgeError("Event transpose needs the Cubase 16 session. Nothing was sent.",
                                      outcome="not_submitted")
            if (name == "mixer_send_edit" and only is None and kwargs.get("destination") is not None):
                # Decide 16 before facade.mixer_send_edit could invoke self.routing_set on a 16 host.
                from .core.host import active_project
                try:
                    with self.mailbox.session() as session:
                        active_project(session)
                except ReadChainOnly as exc:
                    only = exc
            if (name == "mixer_meters_read" and only is None and
                    (kwargs.get("play_from") is not None or kwargs.get("play_seconds") is not None or
                     kwargs.get("scope", args[0] if args else None) == "range_loudness")):
                # The 15 audition path can start transport before its own meter census. Decide first,
                # even on a new session. A failed census must not fall through to that audition path.
                from .core.host import active_project
                try:
                    with self.mailbox.session() as session:
                        active_project(session)
                except ReadChainOnly as exc:
                    only = exc
            if only is None:
                try:
                    return fn(self, *args, **kwargs)
                except ReadChainOnly as exc:
                    only = exc
                    refusal = exc
                except BridgeError as exc:
                    if not first or exc.outcome != "not_submitted" or "not_available_on_build" not in str(exc):
                        raise
                    refusal, only = exc, _census16(self)
            else:
                refusal = only
            from .core.host16_writes import has_writes
            if only is None:
                raise refusal
            from .core import host16_insert_move
            args, kwargs = host16_insert_move.follow(name, args, kwargs)
            if name == "plugin_slot_control" and (args[0] if args else kwargs.get("action")) not in host16_insert_move.MOVES:
                # server.py passes both optional rack snapshots even when omitted.
                # They belong to the 15 move protocol, not to power, bypass or preset calls.
                for field in ("expected_instances", "original_instances"):
                    if kwargs.pop(field, None) is not None:
                        raise ValueError(f"{field} checks Insert order on move, move_to_empty, reorder or restore_order only. "
                                         "Nothing was submitted.")
            if name.startswith("midi_") and ("track" in kwargs or "part_at" in kwargs):
                from .core import host16_midi_scope
                kwargs = host16_midi_scope.route(name, args, kwargs)
            if name == "note_expression_read":
                from .core import host16_midi_details, host16_part_tools
                if host16_midi_details.available(only):
                    return host16_part_tools.note_expression_read(self, only, *args, **kwargs)
            if not has_writes(only):
                from .core import host16_project as doc
                if name != "project_history" or not doc.available(only, "history_tops", doc.TOPS):
                    raise refusal
            if name == "project_select" and kwargs.get("time_range") is not None:
                from .core.host16_range import select
                return select(self, only, *args, **kwargs)
            from .core import host16_lane_routes
            lane = host16_lane_routes.find(name, only, args, kwargs)
            if lane is not None:
                return lane(name, self, only, args, kwargs)
            return ROUTES[name](self, only, *args, **kwargs)
        if name == "plugin_slot_control":
            from inspect import Parameter, signature
            sig = signature(fn)
            params = [Parameter(k, Parameter.KEYWORD_ONLY, default=None)
                      for k in ("curve", "script") if k not in sig.parameters]
            method.__signature__ = sig.replace(parameters=[*sig.parameters.values(), *params])
        if name == "audio_event_edit":
            from inspect import Parameter, signature
            sig = signature(fn)
            if not any(p.kind == Parameter.VAR_KEYWORD for p in sig.parameters.values()):
                params = [Parameter(k, Parameter.KEYWORD_ONLY, default=None)
                          for k in ("total_cents","transpose","fine_tune","duration_seconds","stretch_factor","source_path","scope") if k not in sig.parameters]
                method.__signature__ = sig.replace(parameters=[*sig.parameters.values(), *params])
        if name == "plugin_parameters_set":
            from inspect import Parameter, signature
            sig = signature(fn)
            params = [p.replace(default=None) if p.name == "parameters" else p for p in sig.parameters.values()]
            values = Parameter("step_values", Parameter.KEYWORD_ONLY, default=None, annotation=list[float | None] | None)
            method.__signature__ = sig.replace(parameters=[*params, values])
        if name == "project_select":
            from inspect import Parameter, signature
            sig = signature(fn)
            params = [Parameter(k, Parameter.KEYWORD_ONLY, default=None, annotation=kind)
                      for k, kind in (("part", str | None), ("note_ids", list[str] | str | None),
                                      ("note_action", str | None), ("project_id", str | None))
                      if k not in sig.parameters]
            method.__signature__ = sig.replace(parameters=[*sig.parameters.values(), *params])
        if name == "midi_transform_notes":
            # preview475: named_positions binds this wrapper before 16 dispatch.
            # Keep the keyword intact even when a marker rewrites start/end.
            from inspect import Parameter, signature
            sig = signature(fn)
            if "preview" not in sig.parameters and all(p.kind != Parameter.VAR_KEYWORD for p in sig.parameters.values()):
                flag = Parameter("preview", Parameter.KEYWORD_ONLY, default=False, annotation=bool)
                strengths = [Parameter(k, Parameter.KEYWORD_ONLY, default=None, annotation=float | None)
                             for k in ("start_strength_pct", "end_strength_pct", 'start_slope_pct', 'end_slope_pct', 'target_position_pct')]
                strengths.append(Parameter("strum_fields",Parameter.KEYWORD_ONLY,default=None,annotation=list[str] | None))
                strengths.extend(Parameter(k,Parameter.KEYWORD_ONLY,default=None,annotation=float | None) for k in ("end_strength","end_slope"))
                strengths.append(Parameter("max_spread",Parameter.KEYWORD_ONLY,default=None,annotation=str | None))
                strengths.extend(Parameter(k,Parameter.KEYWORD_ONLY,default=None,annotation=bool | None) for k in ("start_enabled", "end_enabled"))
                strengths.append(Parameter("keep_end",Parameter.KEYWORD_ONLY,default=None,annotation=bool | None))
                strengths.extend(Parameter(k,Parameter.KEYWORD_ONLY,default=None,annotation=bool | None)
                                 for k in ("use_range","use_scale_correction","legato_mode","show_scale_guides","snap_pitch_editing","snap_live_input","use_chord_track"))
                strengths.extend(Parameter(k,Parameter.KEYWORD_ONLY,default=None,annotation=int | None)
                                 for k in ("top_note","bottom_note","scale_number","old_scale_number","chord_track_mode"))
                strengths.extend(Parameter(k,Parameter.KEYWORD_ONLY,default=None,annotation=int | str | None)
                                 for k in ("key_note","old_ref_key_note","root_key"))
                delta=Parameter("shift_ticks",Parameter.KEYWORD_ONLY,default=None,annotation=float | None)
                method.__signature__ = sig.replace(parameters=[*sig.parameters.values(), flag, delta,
                    Parameter("pitch_range",Parameter.KEYWORD_ONLY,default=None,annotation=list[int] | None),
                    Parameter("cut_line", Parameter.KEYWORD_ONLY,default=None,annotation=list[dict] | None), *strengths])
        if name == "midi_add_notes":
            # @wraps would present 15's unextended, note-only signature to
            # named_positions even though this wrapper handles controls.
            from inspect import Parameter, signature
            sig = signature(fn)
            if "controls" not in sig.parameters and all(p.kind != Parameter.VAR_KEYWORD for p in sig.parameters.values()):
                cc = Parameter("controls", Parameter.KEYWORD_ONLY, default=None)
                method.__signature__ = sig.replace(parameters=[*sig.parameters.values(), cc])
        return method
    return deco


# W11 Glue. Keep the entire selection compare/exchange and stage inside a single
# native operation. No select-on-failure fallback, no unscoped retain or undo.
def _glue16(view, parts, *, checkpoint=None):
    from .core.host import active_project, checked, track_rows_wire, midi_parts, clip_edit_selection449
    from .core.host16_context import _bound
    from .core.batch_scope import fresh_reads
    from .adapters.track_ops import resolve_audio_events
    if not isinstance(parts, (list, tuple)) or len(parts) < 2:
        raise ValueError("Provide at least 2 same-track MIDI parts to glue.")
    with view.mailbox.session() as session:
        with fresh_reads():
            project = active_project(session)
            rows = checked(session, track_rows_wire(project, "all"))
            if not _bound(project, rows):
                raise ValueError("Current project changed before Glue.")
            available = midi_parts(rows, project)
            targets = [view._resolve_part(session, project, available, part) for part in parts]
            if len(set(p.ref for p in targets)) != len(parts):
                raise ValueError("Each MIDI part may appear at most once in a glue request.")
            events, _ = resolve_audio_events(project, rows, [], [])
            audio = {node["native_primary_ref"]: key for key, node in events.items()}
            midi = {p.id: p for p in available}
            if len(audio) != len(events) or len(midi) != len(available):
                raise ValueError("Ambiguous project clip IDs.")
            old, other, suffix449 = clip_edit_selection449(
                session, available, audio, project, keep=False, glue=True, checkpoint=checkpoint)
            if old is None or other is None:
                raise ValueError('Glue was not submitted. The current selection includes an unrecognized object outside track-level MIDI/audio clips, markers, cycle markers, and arranger sections. Do not repeat the batch. If replacing the current selection is intended, choose Object Selection (arrow) in the Project window, click empty space in the event area to deselect objects, then select only the intended clips. Refresh their IDs with arrangement_read before continuing.')
        containers = {k for k,v in events.items() if v["typed_content_identity"]["kind"] == "audio_part"}
        def items(seq):
            return ";".join(seq) or "none"
        def a(kind):
            return items(".".join(map(str, events[k]["event_path"])) + "," + events[k]["event_ref"]
                         for k in other if (k in containers) == kind)
        wire = (f"glue_midi_parts:clips=1:{project.wire}:hwnd=0:expected_selected="
                + items(midi[k].path + "," + midi[k].ref for k in old)
                + ":expected_audio=" + a(False)
                + ":parts=" + items(p.path + "," + p.ref for p in targets)
                + ":audio_events=none:expected_audio_parts=" + a(True) + ":audio_parts=none" + suffix449)
        reply = session.native(wire, writes=True, checkpoint=checkpoint)
        return _glue_result16(project, targets, reply, _bound(project, reply))


def _glue_result16(project, targets, reply, bound):
    row = dict(reply)
    rid = str(reply.get("id") or "")
    row.update(project_id=project.id, source_part_ids=[p.id for p in targets],
               request_id=rid or None, status="incomplete", merged_part_id=None)
    if (reply.get("error") == "current_selection_contains_objects_outside_requested_clip_scope"
            and reply.get("submitted") is False and reply.get("submit_count") == 0
            and reply.get("project_touched") is False and not reply.get("result_unknown")):
        row.update(native_error=reply["error"], automatic_retry_allowed=False,
                   error='Glue was not submitted. A selected object is unrecognized (outside track-level MIDI/audio clips, markers, cycle markers, and arranger sections). Do not repeat the batch. If replacing the current selection is intended, choose Object Selection (arrow) in the Project window, click empty space in the event area to deselect objects, then select only the intended clips. Refresh their IDs with arrangement_read before continuing.')
    merged = reply.get("merged_Part_id")
    expected = [p.ref for p in targets]
    def valid(ref):
        return (isinstance(ref, str) and 0 < len(ref) <= 16
                and all(c in "0123456789abcdef" for c in ref) and int(ref, 16) != 0)
    def partition():
        if not any(k in reply for k in ("stage_sources_verified", "merged_Part_ids", "glue_groups")):
            return ([merged], None) if valid(merged) else None  # P186–P188 single-output reply
        # The grouped protocol emits these for the one native submission. Old replies
        # above predate the grouped protocol. An incomplete packet is not replayable.
        if (type(reply.get("submit_count")) is not int or reply["submit_count"] != 1
                or not all(reply.get(k) is True for k in ("host_commit_returned", "native_cleanup_complete", "undo_available"))):
            return None
        results, rows = reply.get("merged_Part_ids"), reply.get("glue_groups")
        if (reply.get("stage_sources_verified") is not True or not isinstance(results, list) or not results
                or not all(valid(r) for r in results) or len({int(r,16) for r in results}) != len(results)
                or not isinstance(rows, list) or len(rows) != len(results)
                or merged != (results[0] if len(results) == 1 else None)):
            return None
        seen, groups, count = set(), [], 0
        for result, group in zip(results, rows):
            if not isinstance(group, dict) or group.get("merged_Part_id") != result:
                return None
            refs = group.get("source_Part_ids")
            stored = group.get("preserved_stored_event_count")
            if (not isinstance(refs, list) or len(refs) < 2 or not all(valid(ref) for ref in refs)
                    or len(set(refs)) != len(refs) or not seen.isdisjoint(refs)
                    or any(int(ref,16) == int(result,16) and ref not in refs for ref in expected)
                    or type(stored) is not int or stored < 0):
                return None
            seen.update(refs)
            count += stored
            groups.append(dict(group, merged_part_id=project.id+"."+result,
                               source_part_ids=[project.id+"."+ref for ref in refs]))
        if (len(seen) != len(expected) or seen != set(expected)
                or type(reply.get("preserved_stored_event_count")) is not int
                or reply["preserved_stored_event_count"] != count):
            return None
        return results, groups
    joined = partition()
    if (bound and reply.get("expected_root") == project.root and reply.get("expected_pid") == project.pid
            and rid.isdecimal() and int(rid) > 0 and str(reply.get("mutation_request_id")) == rid
            and reply.get("source_Part_ids") == expected
            and type(reply.get("submit_count", 1)) is int
            # P312 reports both playhead observations, including manual movement.
            # It separately proves ownership, event groups, history and cleanup.
            # A legacy packet did not separate cursor ownership from position.
            and (not reply.get("cursor_changed_after_submit") or
                 (reply["cursor_changed_after_submit"] is True and
                  type(reply.get("cursor_changed_before_submit")) is bool and
                  reply.get("stage_sources_verified") is True and
                  all(reply.get(k) is True for k in
                      ("host_commit_returned", "native_cleanup_complete", "undo_available"))))
            and reply.get("submit_count", 1) == 1
            and not any(reply.get(k) is False for k in ("host_commit_returned", "native_cleanup_complete", "undo_available"))
            and not (reply.get("position_cleanup_pending") or reply.get("preparer_cleanup_pending"))
            and all(reply.get(k) is True for k in ("ok","submitted","effect_verified","native_history_owned","receipt_released"))
            and not any(reply.get(k) for k in ("error","result_unknown","state_unknown","receipt_preserved","unowned_submission","do_not_replay","session_changed","unconfirmed","submitted_result_unknown","execution_unknown"))
            and joined is not None):
        results, groups = joined
        resolved = [project.id+"."+ref for ref in results]
        row.update(status="applied", merged_part_id=resolved[0] if len(resolved)==1 else None,
                   merged_part_ids=resolved, undo_steps=1, native_exchanges=1)
        if groups is not None:
            row["glue_groups"] = groups
    else:
        row["error"] = row.get("error") or "Glue result or ownership could not be verified."
        if reply.get("submitted") is not False or reply.get("state_unknown") or reply.get("selection_mutation_calls"):
            row.update(do_not_replay=True)
    return row


def name_refusals(studio_class) -> None:
    """The tools without a 16 route say which bridge operation is missing, why, and what does the job on 16."""
    def handler(name):
        def refuse(studio, only, *args, **kwargs):
            # These tools have an optional typed MIDI route on newer bridges.
            # Without its capability declaration the original refusal still applies.
            if name in ("midi_read_lanes", "midi_edit_lane_points", "midi_set_event_channels"):
                from .core import host16_midi_details as D
                feat = (only.status.get("read_chain") or {}).get("midi_features") or {}
                if D.available(only) and (name == "midi_read_lanes" or feat.get("expected_part") is True):
                    return D.route(name, studio, only, args, kwargs)
            if name == "midi_file_io" and (args[0] if args else kwargs.get("action")) in ("export_part", "export_tracks"):
                features = (only.status.get("read_chain") or {}).get("midi_part_features") or {}
                if features.get("smf_export") is True:
                    return _run(studio, only, "midi_file_io", lambda v: v.midi_file_io(*args, **kwargs))
                if features:
                    raise _refusal(studio, only, "midi_file_io(export_part)", "smf_export_time_domain_unconfirmed",
                                   extra="Read this Part with midi_read_notes, midi_read_controls or midi_read_lanes. "
                                         "smf_file_exchange works on existing files without a project.")
            if name == "parts_glue":
                flags = ((only.status.get("read_chain") or {}).get("project_features") or {})
                if all(flags.get(k) is True for k in ("part_glue_v1","part_select","clip_select_v1")):
                    return _run(studio, only, name, lambda v: _glue16(v, *args, **kwargs))
            if name == "part_duplicate":
                from .core import host16_midi_guard as guard
                if guard.modern(only):
                    from .core import host16_part_copy
                    return host16_part_copy.unavailable(studio, only, *args, **kwargs)
            if name == "instrument_preset_load" and kwargs.get("action") == "save_snapshot":
                from .core import host16_presets as presets
                if presets.enabled(only, presets.SNAPSHOT) or presets.scoped_capture(only):
                    return _with_session(studio, only, name, lambda s: presets.save_instrument(s, *args, **kwargs))
            reason, instead = _C.reason_of(only, name)
            raise _refusal(studio, only, name, reason, extra=instead)
        if name == "note_expression_edit":
            refuse.no_note_writer = True
        return refuse
    studio_class.cubase_command = routed16("cubase_command", first=True)(studio_class.cubase_command)
    for name in ("sidechain_read", "mixer_meters_read", "midi_routing_read", "tempo_edit", "time_signature_edit"):
        setattr(studio_class, name, routed16(name)(getattr(studio_class, name)))
    from .core.host16_lane_routes import _ROUTES as lane_routes
    for name in dict.fromkeys((*_C.NO_ROUTE, *lane_routes)):
        if name in ROUTES:
            continue                # a route of its own in this file
        ROUTES[name] = handler(name)
        # Some 15 direct file routes prepare a copy or a track before their first census.
        setattr(studio_class, name, routed16(name, first=name in ("project_view_range", "audio_import", "plugin_load", "plugin_remove", "instrument_preset_load", "synth_patch"))(
            getattr(studio_class, name)))
    from .facade16_audio import AUDIO_ROUTES
    ROUTES.update(AUDIO_ROUTES)
    from .core import host16_named
    host16_named.install(studio_class)


def tempo_edit(studio, only, action, *, project_id=None, bpm=None, position=None, curve_type=None, checkpoint=None, mode=None):
    if action == "set_mode" or mode is not None:
        raise BridgeError("This bridge has no scoped tempo mode control.", outcome="not_submitted")
    if action=="set":
        raise _refusal(studio, only, "tempo_edit", "pins_not_verified_for_this_build",
                       extra="Read tempo with transport_read. Use action='set_tempo' for a target observation on 16.")
    from .core import host16_p7_time as time
    return _with_session(studio, only, "tempo_edit", lambda s: time.tempo(
        s, action, project_id=project_id, bpm=bpm, position=position, curve_type=curve_type, checkpoint=checkpoint))


def time_signature_edit(studio, only, action, bar, *, numerator=None, denominator=None, checkpoint=None):
    from .core import host16_p7_time as time
    return _with_session(studio, only, "time_signature_edit", lambda s: time.signature(
        s, action, bar, numerator=numerator, denominator=denominator, checkpoint=checkpoint))

def _w():
    from .core import host16_writes
    return host16_writes


def project_history(studio, only, request_id=None):
    # Keep 15's explicit journal request. Do not silently answer it with the
    # current project top (which can belong to a completely different request).
    if request_id is not None:
        from .core.history_entries import observe_request_position
        st = studio.mailbox.request_status(request_id)
        observe_request_position(studio.mailbox, st)
        out = {"request_status": st}
        if isinstance(st, dict) and st.get("status") == "unknown":
            rec = (getattr(studio, "_native_request_log452", None) or {}).get(str(request_id))
            live_hist = None
            try:
                live = _w().project_history(studio.mailbox, only)
                if isinstance(live, dict):
                    live_hist = {
                        k: live[k] for k in (
                            "project_id", "undo_available", "redo_available",
                            "inhibited_or_active_group", "undo_top", "redo_top",
                            "step_label", "step_was_ours",
                        ) if k in live
                    }
            except (BridgeError, ModalDialogUp, OSError, ValueError):
                live_hist = None
            st2 = dict(st)
            if rec is not None:
                st2.update(
                    status="native_request_completed_in_session",
                    recorded_tool=rec.get("tool"),
                    recorded_action=rec.get("action"),
                    recorded_status=rec.get("status"),
                    project_id=rec.get("project_id"),
                    native_history_ownership=False,
                    note="Executed natively on Cubase 16 without a registered client-side inverse or native history-owner tag. Inspect live_project_history.undo_top separately before calling undo_edit(scope='project_undo').",
                )
                if live_hist and rec.get("project_id") and live_hist.get("project_id") and rec["project_id"] != live_hist["project_id"]:
                    st2["project_mismatch"] = True
                    st2["note"] += " Warning: this request was recorded on a different project than the currently active project."
            else:
                st2["note"] = (
                    "Not registered in the client-side MIDI/history journal. Native Cubase 16 edits without a "
                    "registered history owner appear only on Cubase's live Undo stack (shown separately under "
                    "live_project_history when available)."
                )
            out = dict(out, request_status=st2)
            if live_hist is not None:
                out["live_project_history"] = live_hist
        return out
    return _w().project_history(studio.mailbox, only)


def undo_edit(studio, only, scope, *, request_id=None, checkpoint=None):
    if scope in ("mixer_undo", "mixer_redo"):
        from .core import host16_mixer as M, mixer_history
        if request_id is not None:
            _O.refuse_unknown_id(request_id)
            # A receipt needs a same-entry + instance guard, not a naked top step.
            why = ("This bridge cannot target that MixConsole receipt by ID. No step was sent."
                   if scope == "mixer_undo" else "Mixer redo acts on the current redo step and takes no request_id.")
            return dict(mixer_history.refused(why), history="mixconsole", action=scope[6:])
        return _with_session(studio, only, "undo_edit", lambda s: M.history_step(s, scope[6:], checkpoint))
    if scope == "midi_batch":
        _O.refuse_unknown_id(request_id)
        matched = _w().undo_registered_step(studio.mailbox,only,request_id,checkpoint)
        if matched is not None:
            return matched
        if _w().known_receipt(request_id):
            return _w().undo_midi_batch(studio.mailbox, only, str(request_id), checkpoint)
        _O.refuse_unknown_id(request_id)
        raise BridgeError(f"No active Cubase 16 MIDI receipt for {request_id!r}. Nothing was undone. "
                          "Do not substitute project_undo for this receipt.",
                          outcome="not_submitted")
    if scope in ("project_undo", "project_redo"):
        if request_id is not None:
            _O.refuse_unknown_id(request_id)
            raise BridgeError("A project history step cannot target a receipt. Use the matching receipt scope, "
                              "or omit request_id for an explicitly intended current history step.")
        return _w().project_undo_redo(studio.mailbox, only, "undo" if scope == "project_undo" else "redo", checkpoint)
    if scope == "track_creation":
        return _undo_track(studio, only, request_id, checkpoint)
    if scope != "track_removal":
        raise ValueError("Specify a known undo_edit scope. No Undo or Redo was sent.")
    raise _refusal(studio, only, "undo_edit(scope='track_removal')", "no deletion of this server "
                   "session is recorded, so there is none to undo")


_VIEW_TRANSPORT = ("status", "play", "stop", "set_position", "set_locators")


def transport_control(studio, only, action, *, marker_slot=None, position=None, left=None, right=None, seconds=None,
                      left_seconds=None, right_seconds=None, checkpoint=None):
    if action == "toggle_cycle":
        from .core import host16_p7 as P7
        return _with_session(studio, only, "transport_control(toggle_cycle)", lambda s: P7.cycle(s, checkpoint))
    if action in _VIEW_TRANSPORT:
        return _transport_view(studio, only, action, position=position, left=left, right=right, seconds=seconds,
                               left_seconds=left_seconds, right_seconds=right_seconds, checkpoint=checkpoint)
    out, grid, tempo = _w().transport_command(studio.mailbox, only, action, checkpoint)
    if type(out.get("position_seconds")) in (int, float) and not out.get("readback_unavailable"):
        studio._annotate_seconds(out, float(out["position_seconds"]), grid, tempo)
    return out


def midi_add_notes(studio, only, notes, *, part=None, track=None, default_channel=1, default_velocity=100,
                   repeat=None, checkpoint=None, controls=None):
    from . import facade as F
    if controls:
        if not notes or not 1 <= default_channel <= 16 or not 1 <= default_velocity <= 127:
            raise ValueError("Mixed insert requires notes, a default channel in 1..16 and velocity in 1..127.")
        notes = [F.AgentNoteInput.model_validate(n) for n in notes]
    if isinstance(repeat, dict):
        repeat = F.Repeat.model_validate(repeat)

    made = {}

    def core_notes(grid, tempo):
        if repeat is not None and grid is None:
            raise ValueError(f"{only.label}: the meter map is not readable on this host now, so repeat= cannot place "
                             "the groups; add the repeated notes with explicit tick:<n> positions instead.")
        cn = studio._core_notes(notes, grid, default_channel, default_velocity, tempo)
        if repeat is None:
            made["notes"] = cn
            return cn, None
        cn, groups = studio._repeat_notes(cn, grid, repeat, notes, tempo)
        made["notes"] = cn
        return cn, groups

    res, grid, groups, ppq = _w().add_notes(studio.mailbox, only, notes, part=part, default_channel=default_channel,
                                            default_velocity=default_velocity, core_notes_fn=core_notes,
                                            track=track if part is None else None, controls=controls,
                                            repeat_until=getattr(repeat, "until", None), checkpoint=checkpoint)
    if grid is not None:
        out = studio._enrich_added(res, grid)
    else:
        out = {**res, "added": [{**row, "note_name": F.midi_to_note_name(row["pitch"]),
                                 "duration_beats": F.ticks_to_beats(row["duration_ticks"], ppq)}
                                for row in res.get("added") or []], "middle_c_convention": "C3 = MIDI 60 (Cubase)"}
    if groups is not None:   # the 15 summary, same keys and arithmetic (facade.midi_add_notes)
        core = made["notes"]
        out["repeat"] = {"groups": len(groups), "notes_per_group": len(core) // len(groups),
                         "notes_requested": len(core), "notes_added": len(res.get("added") or []),
                         "first_group": F.format_tick_position(grid, groups[0])["formatted"],
                         "last_group": F.format_tick_position(grid, groups[-1])["formatted"]}
    return out


def _single_part(part, ids):
    """Only infer from fully qualified IDs belonging to one Part. Keep all explicit targeting."""
    if part is not None or not ids:
        return part
    import re
    target=None
    for key in ids:
        if not isinstance(key,str):
            return part
        owner,_,short=key.lower().rpartition('.')
        if (not re.fullmatch(r'[1-9][0-9]*\.[1-9][0-9]*\.[0-9a-f]+\.[0-9a-f]+',owner)
                or not re.fullmatch(r'[1-9a-f][0-9a-f]{0,15}',short)
                or target is not None and owner!=target):
            return part
        target=owner
    return target


def _note_args(name, args):
    """Carry an explicit note owner to cooperation as well as the normal resolver."""
    if not isinstance(args,dict) or any(args.get(k) is not None for k in ("track","part_at","part")):
        return args
    if name=="midi_edit_notes":
        items=args.get("edits")
        if not isinstance(items,(list,tuple)):
            return args
        ids=[e.get("id") if isinstance(e,dict) else getattr(e,"id",None) for e in items]
    elif name=="midi_transform_notes" and not str(args.get("action")).startswith("native_strum_"):
        ids=args.get("event_ids")
        if not isinstance(ids,(list,tuple)):
            return args
    else:
        return args
    part=_single_part(None,ids)
    return dict(args,part=part) if part else args


def midi_edit_notes(studio, only, edits, *, part=None, checkpoint=None):
    from .core import host16_lyrics
    lyric_rows = host16_lyrics.lyric_rows(edits) if edits else None
    if lyric_rows is not None:
        _w()._require_writes(only)
        return _with_session(studio, only, "midi_edit_notes",
            lambda session: host16_lyrics.write(session, only, part, lyric_rows, checkpoint))

    from . import facade as F
    if not edits:
        raise ValueError("Provide at least one note edit.")

    def duration_ticks(e, start, grid, tempo):
        if e.duration_ticks is not None and e.duration is None and e.duration_beats is None:
            return e.duration_ticks
        if grid is None:
            raise ValueError(f"{only.label}: the meter map is not readable on this host now, so give the new length as "
                             "duration_ticks (or end as 'tick:<n>').")
        if e.duration is not None:
            return F._note_duration_ticks(e.duration, start, F.TimeAxis(grid, tempo))
        return F.duration_beats_to_ticks(e.duration_beats, grid)

    if part is None and isinstance(edits,(list,tuple)):
        part=_single_part(part,[e.get("id") if isinstance(e,dict) else getattr(e,"id",None) for e in edits])
    out = _w().edit_notes(studio.mailbox, only, edits, part=part, parse_pitch=F.parse_pitch,
                          duration_ticks_fn=duration_ticks, checkpoint=checkpoint)
    for row in (out.get("planned_edit") or {}).get("changed") or []:
        if type(row.get("pitch")) is int:
            row["note_name"] = F.midi_to_note_name(row["pitch"])
    return out


def midi_transform_notes(studio, only, action, *, part=None, event_ids=None, start=None, end=None, anchor=None,
                         checkpoint=None, preview=False, **params):
    if type(preview) is not bool or preview and action not in ('strum', 'delete_identical_notes', 'trim_overlaps_same_pitch', 'trim_overlaps_by_onset', 'nudge', 'nudge_start', 'nudge_end', 'reverse_onsets', 'trim_start', 'trim_end', 'quantize_lengths'):
        raise ValueError("Use preview only with action='strum'. No edit sent.")
    from types import SimpleNamespace
    if action in ("native_strum_reset", "native_strum_apply"):
        from .core.host16_strum_trial import run
        return run(studio, only, action, part, event_ids, start, end, anchor, checkpoint, params)
    if part is None and isinstance(event_ids,(list,tuple)):
        part=_single_part(part,event_ids)
    from .adapters.midi_transform import NoteTransformParams, transform_midi_notes
    from .core import batch_scope
    _w()._require_writes(only)
    with studio.mailbox.session() as session, batch_scope.fresh_reads():
        if action in ('delete_identical_notes', 'trim_overlaps_same_pitch', 'trim_overlaps_by_onset', 'nudge', 'nudge_start', 'nudge_end', 'reverse_onsets', 'trim_start', 'trim_end', 'quantize_lengths'):
            from .core import host16_selected_notes as selected
            engine=_w().TransformEngine(session,only,part,"midi_transform_notes",
                                        event_fields_only=False)
            return selected.execute(engine,action,event_ids=event_ids,start=start,end=end,
                                    anchor=anchor,cut_line=params.get("cut_line"),
                                    grid_division=params.get("grid_division","1/16"),strength=params.get("strength",1),
                                    gap_ticks=params.get("gap_ticks") or 0,shift_ticks=params.get("shift_ticks"),
                                    preview=preview,checkpoint=checkpoint)
        # These plans use only the verified pitches, velocities and existing
        # project ticks. In particular, a velocity ramp uses relative onsets.
        fields_only = (action in ("transpose", "velocity_scale", "velocity_ramp")
                       and start is None and end is None and anchor is None
                       and params.get("duration_beats") is None and not params.get("include_controllers"))
        engine = _w().TransformEngine(session, only, part, "midi_transform_notes", event_fields_only=fields_only)
        edit = engine.edit
        if edit.grid is None and not (fields_only and edit.event_fields_only):
            raise edit.ladder.refuse("midi_transform_notes", f"the meter map is not readable now ({edit.why.get('bbt')})",
                                     extra="midi_edit_notes takes explicit tick:<n> positions and duration_ticks.")

        def tick(value, name):
            return None if value is None else edit.tick(value, name)
        if isinstance(anchor, str) and anchor.strip().lower() in ("start", "end"):
            anchor = anchor.strip().lower()
        elif anchor is not None:
            anchor = float(tick(anchor, "anchor"))
        from .core.host16_midi_turn import resolve
        wanted = None if event_ids is None else [resolve(edit, i) for i in event_ids]
        out = dict(transform_midi_notes(
            SimpleNamespace(transform_engine=engine), SimpleNamespace(id=edit.part_id, project=edit.project), edit.grid,
            NoteTransformParams(action=action, anchor=anchor, **params), event_ids=wanted,
            start_tick=tick(start, "start"), end_tick=tick(end, "end"), checkpoint=checkpoint,
            **({"preview_strum":True} if preview else {})))
    if preview:
        return out
    # The shared transform planner only projects 15 fields. The per-call engine retains the actual 16 receipt.
    receipt = getattr(engine, "readback", {})
    out.update({k: receipt[k] for k in ("pending_receipt", "stored_ticks_exact", "part_verification",
                "native_score_changes", "lyric_event_changes",
                "one_host_undo_step", "history_ownership", "submitted", "session_changed", "state_unknown",
                "effect_verified", "history_entry_is_ours", "undo_bracket", "verified_by", "receipt_kept", "note")
                if k in receipt})
    _w()._hold(out, receipt or out)
    changed = out.get("changed") or []
    if getattr(edit, "_new_keys", None):
        for item in changed:
            if "id" in item:
                item["id"] = _w().S.current_id(edit, item["id"])
    if len(changed) > 12:
        out.update(changed=changed[:12], changed_truncated=True)
    if action == "strum":
        out["strum_method"] = "note_timing"   # never a write of native Strum offset attributes
    _w().transform_timing445(engine, out)
    return out


def midi_delete_events(studio, only, event_ids=None, *, part=None, checkpoint=None, start=None, end=None,
                       channel=None, controller=None):
    if event_ids is None:
        from .core import host16_midi_program as lanes
        return lanes.range_edit(studio.mailbox,only,part,checkpoint,controller=controller,channel=channel,
                                start=start,end=end,delete=True)
    if not event_ids or any(x is not None for x in (start,end,channel,controller)):
        raise ValueError("Use exact event_ids or a CC range, not both.")
    return _w().delete_events(studio.mailbox, only, event_ids, part=part, checkpoint=checkpoint)


def midi_add_controls(studio, only, controls, *, part=None, default_channel=1, checkpoint=None,
                      repeat=None, replace=None):
    from .core import host16_midi_program as lanes
    if lanes.needs_plan(controls,repeat,replace):
        return lanes.add(studio.mailbox,only,part,controls,checkpoint,default_channel,repeat,replace,cc=True)
    return _w().add_controls(studio.mailbox, only, controls, part=part, default_channel=default_channel,
                             checkpoint=checkpoint)


def midi_edit_controls(studio, only, edits=None, *, part=None, checkpoint=None, start=None, end=None,
                       channel=None, controller=None, scale=None, delta=None, thin=None):
    if any(x is not None for x in (start,end,channel,controller,scale,delta,thin)):
        if edits is not None:
            raise ValueError("Choose CC range transforms or edits by ID.")
        from .core import host16_midi_program as lanes
        return lanes.range_edit(studio.mailbox,only,part,checkpoint,controller=controller,channel=channel,
                                start=start,end=end,scale=scale,delta=delta,thin=thin)
    from .core import host16_midi_details as D
    defaults = D.edit_defaults315(edits)
    result = _w().edit_controls(studio.mailbox, only, edits, part=part, checkpoint=checkpoint)
    if defaults:
        result["bezier_default_indices"] = defaults
    return result



# ------------------------------------------------------------------------------------------------ R20-C
# The tool code of Cubase 15 on the 16 bridge (core/host16_session.py): the methods below run it on a view of the same
# studio whose sessions speak to the 16 bridge. A view method overrides only what 16 answers from another read.
_UNSETTLED = ("incomplete", "refused", "unconfirmed", "failed")


class _View:
    @staticmethod
    def _resolve_track_id(project, rows, target, *, allowed_families=None, occurrence_index=None):
        binding336 = rows.get("_part_target336")
        if isinstance(binding336,tuple) and len(binding336) == 2 and target == binding336[0]:
            target = binding336[1]
        # Preserve all existing resolution, including the explicit occurrence
        # index. Only explain a failed MIDI target using this same 16 snapshot.
        from .facade import CubaseStudio
        if allowed_families and "native_midi_track_event" in allowed_families and "native_instrument_track_event" in allowed_families:
            from .core.host16_reads import _LAYER_MIDI16
            allowed_families = (*allowed_families, *_LAYER_MIDI16)
        try:
            return CubaseStudio._resolve_track_id(project, rows, target,
                allowed_families=allowed_families, occurrence_index=occurrence_index)
        except BridgeError as exc:
            if not allowed_families or "native_midi_track_event" not in allowed_families:
                raise
            stacks = rows.get("instrument_stacks")
            if not isinstance(stacks, list) or not stacks:
                raise
            prefix = project.id + "."
            nodes = [n for n in rows.get("tree") or [] if isinstance(n, dict)
                     and n.get("formal_track_compatible") is True and isinstance(n.get("event_ref"), str)]
            folders = [n["event_ref"] for n in nodes if str(n.get("native_class_family")).startswith(
                ("native_folder_track", "native_instrument_stack_track")) and (
                prefix + n["event_ref"] == target or (not target.startswith(prefix) and
                n.get("name_complete") is not False and isinstance(n.get("name"), str) and
                n["name"].casefold() == target.casefold()))]
            if len(folders) != 1:
                raise
            links = [s.get("stack_midi_track") for s in stacks if isinstance(s, dict) and
                     isinstance(s.get("folder"), dict) and s["folder"].get("event_ref") == folders[0]]
            if len(links) != 1 or not isinstance(links[0], dict):
                raise
            ref = links[0].get("event_ref")
            inside = [n for n in nodes if n["event_ref"] == ref]
            if (len(inside) != 1 or inside[0].get("parent_event_ref") != folders[0] or
                    inside[0].get("native_class_family") != "native_midi_track_event" or
                    not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}", ref)):
                raise
            # A hint is not a retarget or a second attempt. Keep the original
            # exception type, outcome, pending batch and request identity.
            exc.args = (f"{exc} This Stack's registered MIDI track is midi_track_id={prefix}{ref}.",)
            raise

    _mode = "track"          # what a channel argument resolves to: the 16 track ref ("track") or a mixer channel

    @staticmethod
    def _resolve_part(session, project, parts, target):
        # Only the 16 view can carry a fresh inline selection. IDs, names, handoff
        # protection and the independent read on older bridges all stay with 15.
        from .facade import CubaseStudio
        consume = getattr(type(session), "consume_part_selection", None)
        if consume is not None:
            target = consume(session, project, parts, target)
        return CubaseStudio._resolve_part(session, project, parts, target)

    @staticmethod
    def _resolve_channel_id(session, project, target, *, mixer=None, automation=False):
        return _track_channel(session, project, target)

    @staticmethod
    def _refuse_sampler_lane_creation(session, project, ch_id, parameter_key):
        return None          # the bridge decides which tracks get a lane

    def _channel_automation_rw(self, session, project, channel_id, *, enable_read=False, checkpoint=None):
        from .core import host16_mixer as M
        ref = channel_id[len(project.id) + 1:].partition("-")[0]
        guard = session.turn.volume_gesture
        if guard is not None:
            if (guard.failed or guard.open or getattr(guard, "lane_receipt", None) is not None
                    or session.turn.uncertain_write is not None):
                return {"read": None, "write": None, "read_enabled_by_this_call": False,
                        "note": "The volume gesture stopped. Read/Write was left untouched."}
            # Closed cleanly: as on 15, an applied edit switches Read on, or Cubase would not play the curve.
            info = M.automation_switches(session, ref, enable_read=enable_read, checkpoint=checkpoint)
            info.setdefault("read_enabled_by_this_call", False)
            return info
        return M.automation_switches(session, ref, enable_read=enable_read, checkpoint=checkpoint)

    def automation_read(self, target, *, channel=None, parameter_key=None, plugin_id=None, parameter_id=None, **_):
        from .core import host16_reads as R
        with self.mailbox.session() as session:
            alias = session.turn.plugin_lane
            native = f"native_{alias[1]}" if alias is not None and parameter_key == alias[0] else parameter_key
            out = R.automation_read(session.real, session.only, "channel_lane", channel=channel,
                                    parameter_key=native or "volume", binding=session.turn.lane_binding)
            qualified = R.automation_seconds_available(out)
            tempo = session.time_base()[1] if R.missing_automation_seconds(out, out) else None
            for p in out.get("points") or []:
                session._point_time(p, tempo)
                p["project_seconds"] = p.get("context_scalar_time") if qualified else None
            return out

    def _follow_anchors(self, follow, tempo, lo, hi, exact_seconds=None):
        """Direct event starts or notes, using one current track tree and the existing 15 time axis."""
        from .core import host16_audio, host16_reads as R
        from .core.batch_scope import fresh_reads
        from . import facade as F
        with self.mailbox.session() as session, fresh_reads():
            project, tree = session.project, session.tree()
            ref = self._resolve_track_id(project, {"tree": tree["nodes"]}, follow.track)[len(project.id) + 1:]
            tracks, parts = R._midi_parts(tree, project)
            mine = [p["event_ref"] for p in parts if p.get("parent_event_ref") == ref]
            if follow.notes and not mine:
                raise ValueError(f"Nothing was written: track {follow.track!r} has no MIDI parts, so it has no notes to follow.")
            audio = {} if follow.notes else host16_audio.follow_starts(
                session.real, project, session.only, tree, tracks, ref, tempo)
            starts = list(audio)
            pitch = F.parse_pitch(follow.pitch) if follow.pitch is not None else None
            for n in range(0, len(mine), R.REQUEST_PARTS):
                refs = mine[n:n + R.REQUEST_PARTS]
                reply = R.read_parts(session.real, refs, session.only)
                for one in refs:
                    entry, rows, _origin = R._part_entry(reply, one, session.only)
                    if follow.notes:
                        starts += [r["tick"] for r in rows if r["kind"] == "note" and (pitch is None or r["data1"] == pitch)]
                    else:
                        bounds = R._bounds(entry)
                        if bounds is not None:
                            starts.append(bounds["project_start_tick"])
        # Match v200's half-open range, including its tolerance at a tick boundary.
        starts = sorted({t for t in starts if (lo is None or t >= lo - 1e-6) and (hi is None or t < hi - 1e-6)})
        if exact_seconds is not None:
            exact_seconds.update((t, audio[t]) for t in starts if t in audio)
        kinds = (["audio_event"] if audio else []) + (["notes" if follow.notes else "midi_part"] if mine else [])
        return starts, {"track": follow.track, "track_id": f"{project.id}.{ref}",
                        "kinds": kinds, "starts": len(starts), "anchors": len(starts)}


class _MixerView(_View):
    _mode = "mixer"

    @staticmethod
    def _copy_displays(session, plugin_id, info, tasks):
        from .core.host16_display_copy import resolve_parameters
        return resolve_parameters(session, plugin_id, info, tasks)

    @staticmethod
    def _intent_probe(session, project, plugin_id, pid, it, target, res, units=None):
        # 15 reaches this fallback only after the ordinary SDK read/parse, read-only
        # formatting and the already-shown case. Its final fallback temporarily sets
        # values. project16 deliberately excludes that capability. Repeating PP1
        # cannot yield a restored probe, nor two trustworthy adjacent labels.
        from .core import param_intent as PI
        from .core.host16_parameter_before import source
        res.update(display_target_verified=False, probe_used=False, write_attempted=False,
                   readback={"tool": "plugin_parameters_read", "plugin_id": plugin_id,
                             "query": f"id:{pid}", "include_hidden": True})
        if session.turn.plugin_id == plugin_id:
            seen = source(session, pid)
            if seen is not None:
                res["before_normalized"] = seen[1]
        return PI.Refusal(
            "formatter_current_only: no verified target text. This Cubase 16 bridge does not "
            "move the control to test labels. Use a known normalized value (0..1) for this "
            f"parameter, then read query='id:{pid}' for its actual display. Percent scales can differ.",
            accepted_forms=f"parameters=[{{'parameter_id': {pid}, 'normalized': value}}] "
                           "with a known value in 0..1, or to='min'|'max'|'default'")

    @staticmethod
    def _resolve_channel_id(session, project, target, *, mixer=None, automation=False):
        return session_mixer(session).resolve(target)

    def _current_plugin_id(self, session, project, plugin_id):
        from . import facade as F
        parsed = F._PLUGIN_ID_RE.fullmatch(plugin_id or "")
        if parsed is None:
            raise ValueError(f"{plugin_id!r} is not a plugin_id. Read them with plugins_read_slots(channel=...).")
        if not parsed["ch"].startswith(project.id + "."):
            raise BridgeError("The plug-in ID belongs to another project. Refresh plugins_read_slots.")
        return plugin_id, None

    def _same_instance_plugin_id(self, session, project, plugin_id):
        return None, None

    def _follow_stale_plugin_id(self, session, project, plugin_id, direct):
        return None, None, None

    def _plugin_automation_conflicts(self, session, project, plugin_id, wanted, listing):
        """15's rule: a parameter whose curve plays (Read on, lane with points) is not written statically."""
        from . import facade as F
        from .core.host16_plugin_lane import resolve_many
        parsed = F._PLUGIN_ID_RE.fullmatch(plugin_id or "")
        if parsed is None:
            raise BridgeError("No plug-in ID to verify for automation. Refresh plugins_read_slots.")
        ch = parsed["ch"]
        from .core import host16_instrument_values as iv
        scoped = (parsed["kind"] == "instrument" and session.turn.tool == "plugin_parameters_set"
                  and iv.tables(session.only))
        insert = (parsed["kind"] == "insert" and session.turn.tool == "plugin_parameters_set"
                  and iv.enabled(session.only, lane=True))
        if insert:
            from .core.host16_instrument_lane import _served
            if (session.turn.plugin_id != parsed[0] or str(int(parsed["slot"])) != parsed["slot"]
                    or not _served(session, parsed, parsed[0])):
                raise BridgeError("Refresh the current insert instance with plugins_read_slots.", outcome="not_submitted")
        if scoped:
            iv.static_preflight(session, parsed, wanted)
        from .core.host16_reads import gap_reason
        mixer = session_mixer(session)
        read_on = bool(mixer.raw(ch, "readEnable"))
        titles = {p["parameter_id"]: p.get("title") for p in (listing or {}).values()} if isinstance(listing, dict) else {}
        if scoped or insert:
            iv.begin_priority(session, wanted, titles, read_on, insert=insert)
        if not read_on:
            return []
        if scoped or insert or parsed["kind"] == "modulator" and iv.enabled(session.only, lane=True):
            # Reuse per-parameter completeness. No extra poll on a modulator without single-lane support.
            return iv.priority(session, parsed, wanted, titles)
        rows = []
        try:
            bindings = resolve_many(session, parsed, wanted)
        except BridgeError as exc:      # as on 15: a lane that cannot be read does not stop the write
            session.turn.curve_unchecked = dict.fromkeys(wanted, gap_reason(exc))
            return []
        session.turn.curve_unchecked = {}
        for pid, binding in bindings.items():
            try:
                hit = mixer.curve(ch, f"native_{binding.key}", ch, binding=binding)
            except BridgeError as exc:
                session.turn.curve_unchecked[pid] = gap_reason(exc)
                continue
            if hit is not None:
                rows.append({**hit, "parameter_id": pid, "title": titles.get(pid)})
        return rows


def session_mixer(session):
    from .core.host16_mixer import Mixer
    if getattr(session, "_mixer16", None) is None:
        session._mixer16 = Mixer(session)
    return session._mixer16


class _TrackChannel(str):
    """Only a Track ID adapted for a 15 channel call. A real mixer ID can have exactly the same text."""
    __slots__ = ("mixer_id", "keep_track")


def _track_channel(session, project, target: str) -> str:
    """automation is addressed by track on 16: a track ID or name, or the channel ID of a joined track. The answer is
    '<track id>-1', the channel form the 15 tool code expects; core/host16_session.py takes the track back out."""
    from .core import host16_reads as R
    prefix = f"{project.id}."
    scoped = R.scoped_id(target)
    if scoped and not target.lower().startswith(prefix):
        raise ValueError("The track or channel ID belongs to another project. Refresh the ID.")
    if (scoped and getattr(getattr(session, "turn", None), "tool", None) == "automation_edit"
            and getattr(session.turn, "volume_gesture", None) is not None
            and R._has_map(project, session.only) and R._HEX.fullmatch(target[len(prefix):].lower())):
        # A scoped track ref already addresses the native lane. capture and capLane
        # locate it in this project's current tracks (including folders) and validate
        # its class/owner before an edit. A mixer ID always has an extra -serial,
        # including the possible -1 alias, and still needs the real reverse join.
        return _TrackChannel(target.lower() + "-1")
    mapping = R._join_map(session.real, project, session.only) if R._has_map(project, session.only) else None
    tracks = mapping if mapping is not None else R._tracks(session.tree())
    refs, former = R._channel_tracks312(project, tracks, target, True, prefer_exact=True)
    mixer_id = None
    unique_reverse = False
    if scoped and not refs:
        native = target[len(prefix):].lower()
        if R._CHANNEL.fullmatch(native):
            alias = native.removesuffix("-1") if native.endswith("-1") else None
            if mapping is not None:
                linked = R._mapped_ref(mapping, native)
                unique_reverse = linked is not None  # already checked every owner and conflict
                if not linked and alias in tracks:
                    # No internal alias may shadow a live mixer channel, even
                    # one whose project track is not exposed by this bridge.
                    current = session_mixer(session)
                    if not any(x["id"] == prefix + native for x in current.channels):
                        linked = alias
            elif alias in tracks:
                linked = alias
            else:
                linked = session_mixer(session).track_ref(prefix + native)
                if linked:
                    mixer_id = prefix + native
            refs = [linked] if linked in tracks else []
    if len(refs) == 1:
        address = _TrackChannel(f"{prefix}{refs[0]}-1")
        if mapping is not None:
            joined = mapping[refs[0]].get("channel_track_id")
            if joined:
                mixer_id = prefix + joined
                # Shared channel: the reverse lookup cannot select a lane. Keep
                # the typed track usable for old channel_id references as well.
                address.keep_track = not unique_reverse and any(other != refs[0] and joined in (
                    row.get("channel_track_id"), row.get("conflict_id")) for other, row in mapping.items())
        address.mixer_id = mixer_id
        R._resolved_former312(target, former, tracks[refs[0]])
        return address
    shown = ", ".join(f"{n.get('name')!r} ({prefix}{r})" for r, n in list(tracks.items())[:12])
    raise ValueError(f"{session.only.label}: automation is addressed by track here, and {target!r} matches {len(refs)} "
                     f"tracks. Pass a track ID or an exact name: {shown}")


def _run(studio, only, tool, call, overrides=_View, **turn_fields):
    """Run `call(view)` and give one answer: its result, or the bridge's named refusal when the write it was about
    is not served and nothing was changed."""
    from .core.host16_session import Turn, studio_view
    turn = Turn(tool, **turn_fields)
    try:
        out = call(studio_view(studio, only, turn, overrides))
    except (BridgeError, ValueError) as exc:
        if turn.uncertain_write is not None:
            return turn.finish({"error": str(exc)})
        if turn.volume_gesture is not None and turn.volume_gesture.reports:
            return turn.finish({"status": "incomplete", "error": str(exc), "do_not_replay": True})
        if turn.pending_receipt is not None:
            from .core.host16_receipts import unsettled
            return unsettled(turn.pending_receipt, {"error": str(exc)})
        if turn.refusal is not None and not turn.mutated:
            raise turn.refusal from None
        raise
    if (turn.refusal is not None and not turn.mutated
            and (not isinstance(out, dict) or out.get("status") in (*_UNSETTLED, None))):
        raise turn.refusal
    if tool == "automation_edit" and overrides is _View:
        out = _track_ids(out)
    out = turn.finish(out)
    if turn.pending_receipt is not None:
        from .core.host16_receipts import unsettled
        return unsettled(turn.pending_receipt, out)
    return out


def _track_ids(value):
    """Undo only the local channel adapter. Never interpret plain names, paths or native evidence."""
    if isinstance(value, _TrackChannel):
        return value[:-2]
    if isinstance(value, dict):
        out = {k: _track_ids(v) for k, v in value.items()}
        # core.automation._Lane.lane_id formats the channel into a string.
        # Its companion typed channel proves ownership without a mixer scan.
        channel = value.get("channel_id")
        if isinstance(channel, _TrackChannel):
            from .core.host16_reads import automation_ids
            track = channel[:-2]
            mixer = getattr(channel, "mixer_id", None)
            switches = out.get("automation_read_write")
            if isinstance(switches, dict):
                # Only propagate the matching track's R/W observation. A changed
                # join keeps the lane track-addressed and the new observation separate.
                seen = switches.get("mixer_channel_id") if switches.get("track_id") == track else None
                mixer = seen if not mixer or seen == mixer else None
            out.update(automation_ids(track, mixer))
            # A scoped track fast path or a legacy bridge has no full reverse map.
            # The single-track R/W result identifies a mixer, not its only owner.
            if getattr(channel, "keep_track", True):
                out.update(channel_id=track, channel_id_kind="track")
            lane = value.get("lane_id")
            if isinstance(lane, str) and lane.startswith(channel + ".volume."):
                out["lane_id"] = track + lane[len(channel):]
        return out
    if isinstance(value, list):
        return [_track_ids(v) for v in value]
    return value


class _Core16:
    """`studio.core` of the compose view: its one note write goes through the 16 edit."""

    def __init__(self, studio, only, controls=None, channel=1) -> None:
        self._studio, self._only = studio, only
        self._controls, self._channel = controls, channel
        self.mixed_notes = None
        self.shared_facts = {}

    def __getattr__(self, name):
        return getattr(self._studio.core, name)

    def add_midi_notes(self, notes, part_id, checkpoint=None):
        result = _w().add_notes(self._studio.mailbox, self._only, notes, part=part_id, default_channel=self._channel,
                                default_velocity=100, core_notes_fn=lambda grid, tempo: (notes, None),
                                checkpoint=checkpoint, controls=self._controls)[0]
        _w().S.carry(self.shared_facts, result)
        if self._controls and result["status"] == "applied":
            self.mixed_notes = result["added"]
        return result


def midi_compose(studio, only, chords, *, part=None, controls=None, **kw):
    if part is None:
        raise _refusal(studio, only, "midi_compose without part", "tracks and MIDI parts are not created on 16",
                       extra="Pass part=<part ID or exact part name from arrangement_read>; the chords are written "
                             "into it.")

    class ComposeView(_View):
        def _part_target_track(self, *a, **k):
            return None          # part= has to be a part: a new part on a track is not made on 16

    def write(view):
        view.core = _Core16(studio, only, controls, kw.get("channel", 1))
        result = _plain(view._midi_compose_inner)(view, chords, part=part, **kw)
        _w().S.carry(result, view.core.shared_facts)
        if view.core.mixed_notes is not None:
            # The ordinary compose preview keeps twelve rows. A joint gesture must expose
            # the IDs for every note as well as every control to downstream steps.
            from .facade import midi_to_note_name
            result["added"] = [{**n, "note_name": midi_to_note_name(n["pitch"])} for n in view.core.mixed_notes]
            result["added_truncated"] = False
        return result
    return _run(studio, only, "midi_compose", write, ComposeView)


def _plain(method):
    """The 15 tool code of a routed method (the view runs it on the 16 session)."""
    fn = getattr(method, "__func__", method)
    return getattr(fn, "__wrapped__", fn)


def _refusal(studio, only, what, cause, *, resolver=None, extra=""):
    from .core.host16_reads import observe_project
    from .core.host16_ladder import Ladder
    with studio.mailbox.session() as session:
        return Ladder(session, only, observe_project(session, only)).refuse(what, cause, resolver=resolver, extra=extra)


def _with_session(studio, only, tool, call):
    """One Session16 for a core of its own (mixer, commands)."""
    from .core.host16_session import Mailbox16, Turn
    turn = Turn(tool)
    with Mailbox16(studio.mailbox, only, turn).session() as session:
        try:
            return turn.finish(call(session))
        except (BridgeError, ValueError) as exc:
            if turn.uncertain_write is None:
                raise
            return turn.finish({"error": str(exc)})


# ---- automation, tracks, markers, parts
def automation_edit(studio, only, target="channel_lane", action=None, **kw):
    if target == "plugin_parameter":
        return _plugin_lane(studio, only, action, kw)
    if target == "channel_volume":
        if kw.get("parameter_key") not in (None, "volume"):
            raise ValueError("Use channel_lane with parameter_key for non-volume points.")
        target, kw["parameter_key"] = "channel_lane", "volume"
    from .core.host16_point_gesture import applicable
    return _run(studio, only, "automation_edit", lambda v: v.automation_edit(target, action, **kw),
                volume_values=applicable(target, action, kw), adds_points=action == "add_points")


def _plugin_lane(studio, only, action, kw):
    """Resolve the instance and verify its parameter identity before the first lane edit."""
    from . import facade as F
    from .core.host16_plugin_lane import features, resolve
    plugin_id, parameter_id = kw.pop("plugin_id", None), kw.pop("parameter_id", None)
    parsed = F._PLUGIN_ID_RE.fullmatch(plugin_id or "")
    if parsed is None or type(parameter_id) is not int or parameter_id < 0:
        raise ValueError("target='plugin_parameter' requires plugin_id (plugins_read_slots) and parameter_id "
                         "(plugin_parameters_read).")
    if action == "ensure_lane" and features(only).get("lane_identity") is not True:
        raise _refusal(studio, only, "creating a plug-in automation lane",
                       "plugin_lane_create_relative_identifier_unresolved_on_16")

    from .core.host16_plugin_curve import prepare, receipt

    options = {}
    def owner(s):
        s.turn.lane_action = action
        return prepare(s, resolve(s, parsed, parameter_id), plugin_id, action, kw, options)

    binding = _with_session(studio, only, "automation_edit", owner)
    track = f"{binding.project_id}.{binding.track}"
    kw.pop("channel", None)
    kw.pop("parameter_key", None)
    out = _run(studio, only, "automation_edit", lambda v: v.automation_edit(
        "channel_lane", action, channel=track, parameter_key="pan", **kw),
        plugin_lane=("pan", binding.key), lane_binding=binding, project_id=binding.project_id,
        adds_points=action == "add_points")
    return receipt(out, plugin_id, binding, options)


def track_rename(studio, only, track, new_name, **kw):
    return _run(studio, only, "track_rename", lambda v: v.track_rename(track, new_name, **kw))


def markers_edit(studio, only, action, **kw):
    return _run(studio, only, "markers_edit", lambda v: v.markers_edit(action, **kw))


def part_edit(studio, only, part, action, position, **kw):
    if action != "move":
        from .core import host16_part_geometry as part_geometry
        raise _refusal(studio, only, f"part_edit(action={action!r})",
                       _C.CLOSED if action in part_geometry._EDITS else "this client has no Cubase 16 route for it yet",
                       extra="part_edit works here with: " + ", ".join(["move"] + [
                           a for a in part_geometry._EDITS if part_geometry.available(only, "part_edit", (None, a), {})]) + ".")
    return _run(studio, only, "part_edit", lambda v: v.part_edit(part, action, position, **kw))


def parts_batch_move(studio, only, parts, mode="move", **kw):
    if mode != "move":
        raise _refusal(studio, only, f"parts_batch_move(mode={mode!r})", _C.CLOSED)
    return _run(studio, only, "parts_batch_move", lambda v: v.parts_batch_move(parts, mode, **kw))


def parts_delete(studio, only, parts, **kw):
    return _run(studio, only, "parts_delete", lambda v: v.parts_delete(parts, **kw))


def track_organize(studio, only, action, **kw):
    if action in _versions399.ACTIONS:
        return _versions399.organize(studio,only,action,**kw)
    if action in ("read_channel_configuration","read_color","expand_folder","collapse_folder"):
        from .core import host16_tracks as tracks
        return _with_session(studio, only, f"track_organize({action})",lambda s: tracks.run(s,action,**kw))
    if action == "move_to_new_stack":
        if not kw.get("tracks"):
            raise ValueError("action='move_to_new_stack' requires tracks (they become the layers, in track order).")
        return _with_session(studio, only, "track_organize(move_to_new_stack)",
                             lambda s: _new_stack(studio, s, kw["tracks"], kw.get("checkpoint")))
    if action not in ("reorder", "move_to_folder"):
        layout = action == "set_channel_configuration"
        raise _refusal(studio, only, f"track_organize(action={action!r})",
                       NOT_OPENED,
                       extra="Choose the layout when the track is made: tracks_create(tracks=[{..., 'channel_configuration': "
                             "'mono' or 'stereo'}])." if layout else "")
    return _run(studio, only, f"track_organize({action})", lambda v: v.track_organize(action, **kw))


NOT_OPENED = "the running bridge does not report this function as open"


def tracks_group_to_folder(studio, only, tracks, *, folder_name=None, checkpoint=None):
    if not tracks:
        raise ValueError("Provide at least one root track ID/name to group into a Folder.")
    raise _refusal(studio, only, "tracks_group_to_folder (a new Folder track)",
                   NOT_OPENED,
                   extra="In two undo steps: tracks_create(tracks=[{'kind': 'folder', 'name': ...}]) if no folder fits, then "
                         "track_organize(action='move_to_folder', tracks=[...], target_folder=<folder>).")


# ---- commands: chord track, Instrument Stack, cubase_command
_TRACK_RECEIPTS: dict[str, tuple] = {}
STACK_COMMAND = ("Project", "Folding: Move Tracks To New Instrument Stack")


def _stack_command(ladder):
    """Check before changing selection. A generic execute_16_command rung says nothing about this command."""
    table = ladder.table()
    row = table.raw.get("instrument_stack_command")
    if "instrument_stack_command" not in table.raw:
        # Earlier command tables may list the exact stack command directly.
        row = next((c for c in table.raw.get("command_whitelist") or [] if isinstance(c, dict)
                    and (c.get("category"), c.get("name")) == STACK_COMMAND), None)
        if row is not None:
            row = {"reachable": True, **row}
    if (not isinstance(row, dict) or row.get("reachable") is not True or row.get("refused") or row.get("refusal")
            or (row.get("category", STACK_COMMAND[0]), row.get("name", STACK_COMMAND[1])) != STACK_COMMAND):
        reason = (row.get("refusal") or row.get("refused")) if isinstance(row, dict) else None
        raise ladder.refuse("track_organize(action='move_to_new_stack')",
                            str(reason or ("not reachable" if row is not None else "stack command not advertised")),
                            extra=("Cubase's own Move Selected Tracks > To New Instrument Stack is available by hand. It moves the top "
                                   "track's MIDI Parts to the Stack's MIDI track (new IDs, played by all layers), the other tracks keep theirs: "
                                   "tell the user first. Name the new folder there too, renaming it from here may not be enabled. Afterwards "
                                   "use project_overview.instrument_stacks[].midi_track_id when reported. A parent ID alone does not identify that track."))
    level = row.get("write_level")
    if type(level) is int and level > 0 and table.refused(level):
        raise ladder.refuse("track_organize(action='move_to_new_stack')", table.refused(level))
    return row


def _track_refs(s, targets, *, tree=None):
    from .facade import CubaseStudio
    rows = {"tree": (tree if tree is not None else s.tree())["nodes"]}
    return [CubaseStudio._resolve_track_id(s.project, rows, t)[len(s.project.id) + 1:] for t in targets]


def _command_result(s, reply, what):
    phase = _O.phase(reply)
    if phase == "not_submitted":
        if _C.cause_of(reply) is not None:
            raise s.ladder.refuse_reply(what, reply)
        raise BridgeError(f"{what}: {reply.get('error') or reply.get('effect_why') or 'not executed'}. "
                          f"No command was submitted to {s.only.label}.", outcome="not_submitted",
                          request_id=reply.get("id"))
    if phase in ("executed_unconfirmed", "submission_unknown"):
        if (reply.get("rolled_back") is True and reply.get("rollback_restored") is True
                and not _O.uncertain(reply)):
            return {"status": "incomplete", "outcome": "restored", "rolled_back": True,
                    "request_id": str(reply.get("id")), "native_reply": reply, "automatic_retry_allowed": False,
                    "error": reply.get("effect_why") or "The bridge reported restoring this edit."}
        return _O.unknown(reply, phase)
    return {"status": phase, "request_id": str(reply.get("id"))}


def tracks_create(studio, only, tracks, *, project_id=None, checkpoint=None):
    from .core.instrument_stack import STACK_KIND
    kinds = [t.kind for t in tracks]
    stack = STACK_KIND in kinds
    extra = ("Create its instrument tracks first, then track_organize(action='move_to_new_stack', tracks=[...])." if stack else
             "A Chord track can be added: cubase_command(action='run', category='AddTrack', command='Chord').")
    raise _refusal(studio, only, "tracks_create of " + (", ".join(dict.fromkeys(map(str, kinds))) or "no track"),
                   "Cubase makes an Instrument Stack from existing tracks" if stack else NOT_OPENED, extra=extra)


def _chord_track(studio, only, checkpoint):
    def create(s):
        project = s.project
        ladder = s.ladder
        ladder.stand_ready("execute_16_command", ("AddTrack", "Chord"))
        history = ladder.read_history()
        reply = ladder.execute("AddTrack", "Chord", f":expected_history={history['history_token']}", checkpoint=checkpoint)
        out = {**_command_result(s, reply, "cubase_command AddTrack|Chord"), "project_id": project.id, "tracks": []}
        track = reply.get("track") if isinstance(reply.get("track"), dict) else {}
        ref = track.get("track_ref") or track.get("event_ref")
        if out["status"] == "applied":
            serial = (reply.get("receipt") or {}).get("serial") if isinstance(reply.get("receipt"), dict) else None
            if type(serial) is int:
                from .core.host16_session import binding_key
                _TRACK_RECEIPTS[out["request_id"]] = (binding_key(s.real, project), serial)
                out["undo"] = {"tool":"undo_edit","scope":"track_creation","request_id":str(out["request_id"])}
            out["tracks"] = [{"track_id": f"{project.id}.{ref}" if ref else None, "name": track.get("name"),
                              "kind": "chord"}]
        return out
    return _with_session(studio, only, "cubase_command AddTrack|Chord", create)


def _undo_track(studio, only, request_id, checkpoint):
    old = _TRACK_RECEIPTS.get(str(request_id))
    if old is None:
        _O.refuse_unknown_id(request_id)
        raise ValueError(f"Nothing was undone: {request_id!r} is not a track creation this server recorded (cubase_command "
                         "AddTrack|Chord returns the request_id). Do not substitute project_undo for this receipt.")

    def undo(s):
        from .core.host16_session import binding_key
        scope, serial = old
        if scope != binding_key(s.real, s.project):
            raise BridgeError("This track creation belongs to another Cubase 16 project or session.",
                              outcome="not_submitted")
        key = str(request_id)
        if type(serial) is not int or not 0 < serial < 2**63:
            raise BridgeError("Invalid native track undo receipt. Nothing was undone.")
        with _O.claim(_TRACK_RECEIPTS, key, old):
            reply = s.native(f"undo_16_track_command:receipt={serial}:expected_root={s.project.root}", writes=True,
                             checkpoint=checkpoint)
            phase = _O.receipt_outcome(_TRACK_RECEIPTS, key, reply)
            if phase == "not_submitted":
                raise BridgeError(f"undo_edit(scope='track_creation'): {reply.get('error') or reply.get('why') or 'not undone'}. "
                                  "No native Undo was submitted.", outcome="not_submitted", request_id=reply.get("id"))
            if phase != "applied":
                return _O.unknown(reply, phase, creation_request_id=key, restoration_verified=False)
            return {"status": "undone", "creation_request_id": key, "request_id": str(reply.get("id"))}
    return _with_session(studio, only, "undo_edit(track_creation)", undo)


def _new_stack(studio, s, tracks, checkpoint, *, bound=None):
    from .core.host16_track_view import _refs
    from .core.host16_track_lifecycle import _Lane, _rows
    from .core.track_create import _REF
    ladder = s.ladder
    row = _stack_command(ladder)
    if bound is None:
        rows, _ = _rows(_Lane(s), s.project, "moved")
        refs = _refs(studio, s.project, rows, tracks)
        selected = rows.get("selected_track_refs") if rows.get("selected_set_complete") is True else None
    else:
        refs, selected = bound
    # Only the caller that selected the tracks itself knows why another one is still selected.
    beside = [r for r in selected if r not in refs] if bound is not None and isinstance(selected, list) else []
    if not isinstance(selected, list) or not refs or set(selected) - set(beside) != set(refs):
        raise ladder.refuse("track_organize(action='move_to_new_stack')", "Cubase's command works on the selected tracks, "
                            "and the selection now is not exactly the tracks you named", extra=(
                            "Ask the user to select exactly those tracks, then repeat the call." if bound is None else
                            "The selection changed meanwhile, no stack was made. Use the current selection if you still intend to create a stack."))
    if row.get("write_level") == 2 and not ladder.table().held(2):
        ladder.ensure(2)
    else:
        ladder.stand_ready("execute_16_command", STACK_COMMAND)
    history = ladder.read_history()
    reply = ladder.execute(*STACK_COMMAND, f":expected_history={history['history_token']}:expected_tracks={','.join(refs)}"
                           + (f":also_selected={','.join(beside)}" if beside else ""),
                           checkpoint=checkpoint)
    out = _command_result(s, reply, "track_organize(action='move_to_new_stack')")
    pid = s.project.id
    if out["status"] == "applied" and "new_stack" in reply:
        made = reply["new_stack"] if isinstance(reply["new_stack"], dict) else {}
        folder, layers = made.get("folder_event_ref"), made.get("layer_event_refs")
        if (not isinstance(folder, str) or not _REF.fullmatch(folder) or folder in refs
                or not isinstance(layers, list) or not all(isinstance(r, str) for r in layers)
                or len(layers) != len(refs) or set(layers) != set(refs)
                or "layer_count" in made and (type(made["layer_count"]) is not int or made["layer_count"] != len(layers))
                or "undo_steps_added" in reply and (type(reply["undo_steps_added"]) is not int or reply["undo_steps_added"] != 1)
                or "stacks_before" in reply and (type(reply["stacks_before"]) is not int
                                                 or reply.get("stacks_after") != reply["stacks_before"] + 1)):
            out = _O.unknown(reply)
            out["error"] = "Stack membership or undo history conflicts with the receipt. " + out["error"]
        else:
            out.update(stack={"track_id": f"{pid}.{folder}", "layer_count": len(layers)}, stack_track_id=f"{pid}.{folder}",
                       stack_layer_ids=[f"{pid}.{r}" for r in layers],     # child order: the bridge read it back
                       midi_from={"track_id": f"{pid}.{layers[0]}", "note": "Cubase moves the MIDI Parts of this top track, and of no "
                                  "other, to the stack's MIDI track. They get new IDs and may be named after the stack."
                                  + (" Some of these tracks were layers of another stack. MIDI that lies on that stack's MIDI track "
                                     "is not known to come along." if "stack_layer_numbers_changed" in reply else "")},
                       undo_note="One Cubase undo step. Use undo if it names a request_id, otherwise "
                                 "undo_edit(scope='project_undo') while this is the latest edit.")
            # Direct links in the command's own scene. Older replies only identify the folder.
            for key in ("midi", "group"):
                ref = made.get(key + "_event_ref")
                if isinstance(ref, str) and _REF.fullmatch(ref) and ref not in refs and ref != folder:
                    out["stack"][key + "_track_id"] = pid + "." + ref
            if isinstance(made.get("observed_parts"), list):
                actual = []
                for part in made["observed_parts"]:
                    if not isinstance(part, dict) or not all(
                            isinstance(part.get(k), str) and _REF.fullmatch(part[k]) for k in ("part", "track", "folder")):
                        continue
                    role = part.get("role")
                    dest = pid + "." + part["track"]
                    layer = part.get("layer")
                    if role == "shared":
                        if part["folder"] != folder or dest != out["stack"].get("midi_track_id"): continue
                    elif role == "layer":
                        if part["folder"] != folder or type(layer) is not int or not 1 <= layer <= len(layers) or layers[layer-1] != part["track"]: continue
                    elif role == "previous_shared":
                        if (part["folder"] == folder or part["track"] in layers
                                or dest in out["stack"].values()): continue
                    else: continue
                    actual.append(dict(part_id=pid+"."+part["part"], track_id=dest, stack_track_id=pid+"."+part["folder"],
                                       role=role, **({"stack_layer_number":layer} if role=="layer" else {})))
                from collections import Counter
                counts = Counter(p["part_id"] for p in actual)
                if len(counts) != len(actual):
                    out["ambiguous_part_ids"] = [key for key, n in counts.items() if n != 1]
                    actual = [p for p in actual if counts[p["part_id"]] == 1]
                out["midi_parts_observed"] = actual
                out["midi_from"].update(
                    meaning="top_layer_rule", observed_shared_count=sum(p["role"]=="shared" for p in actual),
                    note="The first layer is the input of the shared MIDI rule. See midi_parts_observed for "
                         "actual destinations after the command. No previous Part identity is inferred.")
                if any(p["role"]=="previous_shared" for p in actual):
                    out["midi_from"]["note"] = ("The previous stack still owns its shared Parts. "
                        "Use midi_parts_observed for current Part and track IDs. New shared notes use stack.midi_track_id.")
    elif out["status"] == "applied" and reply.get("stack"):
        out["stack"] = reply["stack"]  # legacy reply
    if out["status"] == "applied" and reply.get("stack_layer_numbers_changed") is True:
        from .adapters.track_ops import STACK_NOTE
        out["stack_note"] = STACK_NOTE
    after = reply.get("selected_track_refs_after")
    if bound is not None and isinstance(after, list) and all(isinstance(r, str) and _REF.fullmatch(r) for r in after):
        out["selected_after"] = after       # for the caller, which gives the selection back
    return {**out, "action": "move_to_new_stack", "tracks": [f"{pid}.{r}" for r in refs],
            **{k: reply[k] for k in ("stacks_before", "stacks_after", "undo_steps_added") if k in reply}}


_MIXCONSOLE = {("MixConsole History", "Undo MixConsole Step"): "undo", ("MixConsole History", "Redo MixConsole Step"): "redo"}


def cubase_command(studio, only, action, *, category=None, command=None, allow_unverified=False, answer=None, window=None,
                   checkpoint=None):
    """The commands the bridge serves on 16, by the same category + name; the ones another tool verifies go there."""
    if str(category or "").strip().casefold() == "mcp receipt":
        if action == "list":
            if (category != "MCP Receipt" or command is not None or allow_unverified is not False
                    or answer is not None or window is not None):
                raise ValueError("Use cubase_command(action='list', category='MCP Receipt') without other arguments.")
            from .core.host16_audio_recovery import inspect
            return _with_session(studio, only, "cubase_command(receipt)", inspect)
        from .core.host16_receipts import parse, release
        request = parse(action, category, command, allow_unverified, answer, window)
        return _with_session(studio, only, "cubase_command(receipt)", lambda s: release(s, request, checkpoint))
    from .core import host16_p7 as P7
    if action == "run" and (category, command) == P7.CYCLE:
        answer = transport_control(studio, only, "toggle_cycle", checkpoint=checkpoint)
        return {**answer, "category": category, "command": command}
    def table(s):
        t = s.ladder.table()
        rows = list(t.whitelist)
        chain = only.status.get("read_chain") or {}
        if (chain.get("mixer_write") or {}).get("compiled") is True:
            rows += list(_MIXCONSOLE)
        try:
            item = P7.observe(s, t, rows, action, category, command, checkpoint)
        except BridgeError as exc:
            if action != "list" or exc.outcome != "not_submitted":
                raise
            return rows, None, str(exc)
        return rows, item, None
    served, observation, registration_error = _with_session(studio, only, "cubase_command", table)
    if observation is not None:
        return observation
    if action == "list":
        names = {}
        for c, n in served:
            names.setdefault(c, []).append(n)
        if registration_error:
            return {"status": "incomplete", "registration_error": registration_error, "host": only.label,
                    "total_commands": sum(len(ns) for c, ns in names.items() if category in (None, c)),
                    "categories": [{"name": c, "count": len(ns), "commands": [
                        {"name": n, "registered": None, "policy": "route_only"} for n in ns]}
                        for c, ns in names.items() if category in (None, c)],
                    "policy": "Bridge routes only. Registration could not be observed."}
        return {"total_commands": len(served), "category_count": len(names), "categories": [
            {"name": c, "count": len(ns), "commands": [{"name": n, "policy": "verified_safe"} for n in ns]}
            for c, ns in names.items() if category in (None, c)], "host": only.label,
            "policy": "Only these commands run on this host; each is read back."}
    if action not in ("run", "state"):
        raise _refusal(studio, only, f"cubase_command(action={action!r})", _C.CLOSED)
    if not category or not command:
        raise ValueError("state/run need category and command (see action='list').")
    if (category, command) not in served:
        raise _refusal(studio, only, f"cubase_command {category}|{command}", "this bridge build runs only a few "
                       "commands", extra="Served: " + ", ".join(f"{c}|{n}" for c, n in served) + ".")
    if action == "state":
        return {"category": category, "command": command, "served": True, "enabled": None,
                "note": "Cubase's enabled state is checked when the command runs."}
    key = (category, command)
    if key in _MIXCONSOLE:
        from .core import host16_mixer as M
        out = _with_session(studio, only, f"cubase_command {command}",
                            lambda s: M.history_step(s, _MIXCONSOLE[key], checkpoint))
    elif key in (("Edit", "Undo"), ("Edit", "Redo")):
        out = _w().project_undo_redo(studio.mailbox, only, command.lower(), checkpoint)
    elif category == "Transport":
        name = next((a for a, c in _w().TRANSPORT_COMMANDS.items() if c == key), None)
        if name is None:
            raise _refusal(studio, only, f"cubase_command {category}|{command}", "no readback is known for it")
        out = transport_control(studio, only, name, checkpoint=checkpoint)
    elif key == ("AddTrack", "Chord"):
        out = _chord_track(studio, only, checkpoint)
    else:
        raise _refusal(studio, only, f"cubase_command {category}|{command}", "no readback is known for it")
    return {**out, "category": category, "command": command}


# ---- mixer and plug-ins
def mixer_edit(studio, only, edits=None, *, action=None, temporary=False, restore_token=None, preview=False,
               checkpoint=None):
    from . import facade as F
    from .core import host16_mixer as M
    from .core import host16_mix
    if any(getattr(item, "modulation", None) is not None for item in edits or []):
        from .core import host16_modulation as modulation
        if temporary or restore_token is not None or action is not None:
            raise ValueError("Send modulation without temporary, restore_token or action.")
        if preview:
            return _with_session(studio, only, "mixer_edit", lambda s: modulation.preview461(s, edits, checkpoint))
        return _with_session(studio, only, "mixer_edit", lambda s: host16_mix.watched(
            studio, s, lambda mixer: modulation.edit(s, edits, F._automation_priority_answer, checkpoint, mixer)))
    if temporary or restore_token is not None or preview or action is not None:
        return host16_mix.edit(studio, only, edits, action=action, temporary=temporary, restore_token=restore_token,
                               preview=preview, checkpoint=checkpoint)
    result = _with_session(studio, only, "mixer_edit", lambda s: host16_mix.watched(
        studio, s, lambda mixer: M.mixer_edit(s, edits or [], F._automation_priority_answer, checkpoint,
                                               **({"mixer": mixer} if mixer is not None else {}))))
    return M.channel_undo(result)


def mixer_send_read(studio, only, channel, send_number):
    from .core import host16_mixer as M
    return _with_session(studio, only, "mixer_send_read", lambda s: M.send_read(s, channel, send_number))


def mixer_send_edit(studio, only, channel, send_number, *, destination=None, enabled=None, level_db=None,
                    pre_fader=None, pan=None, checkpoint=None):
    from . import facade as F
    from .core import host16_mixer as M
    from .core.lenient import clamp_level
    from .core.mixer_text import pan_input, send_position
    pan, pre_fader = pan_input(pan), send_position(pre_fader)
    if destination is None and enabled is None and level_db is None and pre_fader is None and pan is None:
        raise ValueError("Specify at least one of destination, enabled, level_db, pre_fader, or pan.")
    clamp = None
    if level_db is not None:
        level_db, clamp = clamp_level(level_db, "send_level_db")
    routing_res = None
    channel_for_send = channel
    if destination is not None:
        routing_res = studio.routing_set(channel, "send", destination, send_number=send_number, checkpoint=checkpoint)
        if (not isinstance(routing_res, dict) or routing_res.get("status") not in ("applied", "no_change")
                or routing_res.get("result_unknown") or routing_res.get("error")):
            return routing_res if isinstance(routing_res, dict) else {"status": "incomplete", "routing": routing_res}
        # Preserve the original track binding too when a track owns the send.
        channel_for_send = routing_res.get("source_track_id") or routing_res.get("channel_id") or channel
        if enabled is None and level_db is None and pre_fader is None and pan is None:
            return {"status": routing_res["status"], "send_number": send_number, "routing": routing_res,
                    **({"project_id": routing_res["project_id"]} if routing_res.get("project_id") else {}),
                    **({"channel_id": routing_res["channel_id"]} if routing_res.get("channel_id") else {}),
                    **({"request_id": routing_res["request_id"]} if routing_res.get("request_id") else {})}
    try:
        out = _with_session(studio, only, "mixer_send_edit", lambda s: M.send_edit(
            s, channel_for_send, send_number, enabled=enabled, level_db=level_db, pre_fader=pre_fader, pan=pan,
            priority_answer=F._automation_priority_answer, checkpoint=checkpoint,
            **({"routing": routing_res} if routing_res else {})))
    except (BridgeError, ValueError) as exc:
        if routing_res is not None:
            is_unk = isinstance(exc, BridgeError) and exc.outcome == "unknown"
            routing_applied = routing_res.get("status") == "applied"
            outcome = ("unknown" if is_unk else "partial" if routing_applied
                       else "not_submitted" if (isinstance(exc, ValueError) or exc.outcome == "not_submitted") else "partial")
            return {"status": "incomplete", "outcome": outcome,
                    "send_number": send_number, "routing": routing_res,
                    "routing_already_applied": routing_applied,
                    "error": str(exc), "do_not_replay": bool(routing_applied or is_unk),
                    "automatic_retry_allowed": False,
                    **({"written": True} if routing_applied else {}),
                    **({"result_unknown": True} if is_unk else {})}
        raise
    out = M.send_undo(out)
    if clamp:
        out = {**out, "clamped": clamp}
    if routing_res is not None:
        out = {**out, "routing": routing_res}
        if routing_res.get("status") == "applied":
            if out.get("status") not in ("applied", "no_change"):
                is_unk = bool(out.get("result_unknown") or out.get("outcome") == "unknown"
                              or out.get("failed_outcome") == "unknown")
                if is_unk:
                    out["result_unknown"] = True
                out["send_controls_status"] = out.get("status")
                if isinstance(out.get("message"), str):
                    out["send_controls_message"] = out["message"]
                    out["message"] = "Routing was applied. Send controls did not complete. See send_controls_message and the control readbacks."
                out.update(status="incomplete", written=True, routing_already_applied=True,
                           outcome="unknown" if is_unk else "partial",
                           do_not_replay=True, automatic_retry_allowed=False)
            else:
                if out.get("status") == "no_change":
                    out["status"] = "applied"
                if isinstance(out.get("undo"), dict) and out["undo"].get("tool") == "mixer_send_edit":
                    out["undo"] = {
                        "reason": "no_verified_inverse",
                        "send_controls_undo": out["undo"],
                        "note": "Send destination routing was also changed; restore destination separately via routing_set.",
                    }
                    out["undo_note"] = (
                        "Send destination routing and send controls were changed separately; restore send destination "
                        "via routing_set and send controls via undo.send_controls_undo."
                    )
    return out


_MIDI_PORT_NOISE = frozenset((
    "native_vtable_rva", "flags_hex", "native_string_flags_hex", "raw_code_units_hex",
    "counter_is_current_WinMM_ordinal_or_persistent_identity",
))


def _trim_midi_noise(obj):
    if isinstance(obj, list):
        return [_trim_midi_noise(x) for x in obj]
    if isinstance(obj, dict):
        return {k: _trim_midi_noise(v) for k, v in obj.items() if k not in _MIDI_PORT_NOISE}
    return obj


def _summarize_midi_track_row(row):
    if not isinstance(row, dict) or "track_id" not in row:
        return row
    def port_brief(p):
        if not isinstance(p, dict):
            return p
        out = {}
        for k in ("display_name", "name", "destination_kind", "instrument_track_id",
                  "instrument_track_name", "plugin_id", "port_ref", "modulator_slot_index", "insert_slot_index"):
            if p.get(k) is not None:
                out[k] = p[k]
        if type(p.get("modulator_slot_index")) is int:
            out["slot_index"] = p["modulator_slot_index"]
            if p.get("plugin_name"):
                out["plugin_name"] = p["plugin_name"]
        inner = p.get("port")
        nsn = p.get("native_stored_name")
        if "name" not in out and isinstance(nsn, dict) and isinstance(nsn.get("label"), str) and nsn["label"]:
            out["name"] = nsn["label"]
        elif "name" not in out and isinstance(inner, dict):
            ins = inner.get("native_stored_name")
            if inner.get("name"):
                out["name"] = inner["name"]
            elif isinstance(ins, dict) and isinstance(ins.get("label"), str) and ins["label"]:
                out["name"] = ins["label"]
        return out
    mi = row.get("midi_input")
    in_conns = (mi.get("connections") or []) if isinstance(mi, dict) else []
    cur_dests = row.get("current_destinations")
    if cur_dests is None and isinstance(row.get("midi_output"), dict):
        cur_dests = row["midi_output"].get("connections") or []
    summary = {
        "track_id": row.get("track_id"),
        "output_channel": row.get("output_channel"),
        "current_input": [port_brief(c) for c in in_conns],
        "current_destinations": [port_brief(c) for c in (cur_dests or ())],
        "available_inputs": [port_brief(c) for c in (row.get("available_input_ports") or ())],
    }
    output = row.get("midi_output")
    if isinstance(output, dict) and output.get("complete") is False:
        summary.update(current_destinations=None, current_destinations_complete=False,
                       output_issue={k: output.get(k) for k in ("error", "stopped_at")})
    if "available_destinations" in row:
        summary["available_destinations"] = [port_brief(c) for c in (row.get("available_destinations") or ())]
    cleaned = _trim_midi_noise(row)
    return {"summary": summary, **cleaned}


def _compact_midi_routes(value):
    """Trim only raw routing lists, never a refusal or a diagnostic."""
    if not isinstance(value, dict):
        return value
    for field in ("tracks", "results"):
        if isinstance(value.get(field), list):
            return {**value, field: [_compact_midi_routes(item) for item in value[field]]}
    if "summary" not in value and "midi_input" in value and "track_id" in value:
        value = _summarize_midi_track_row(value)
    if not isinstance(value.get("summary"), dict):
        return value
    keys = {"summary", "mode", "status", "track", "track_id", "track_name", "output_channel", "request_id",
            "snapshot_token", "snapshot_retained", "snapshot_is_write_authorization", "midi_output_note", "retryable", "automatic_retry_allowed", "result_unknown"}
    diagnostics = ("error", "warn", "issue", "unverified", "incomplete", "available", "complete", "missing", "partial", "refused")
    return {k: v for k, v in value.items() if k in keys or not isinstance(v, (list,dict)) or
            (k not in ("available_input_ports", "available_destinations") and any(t in k for t in diagnostics))}


def _polish_midi_routes(res):
    if not isinstance(res, dict):
        return res
    if isinstance(res.get("tracks"), list):
        return {**res, "tracks": [_summarize_midi_track_row(r) for r in res["tracks"]]}
    return _summarize_midi_track_row(res)


def _polish_route_item(item):
    if not isinstance(item, dict):
        return item
    out = {}
    for k in ("channel_id", "route_id", "route", "send_number", "current", "send_state", "live_send_count", "menu"):
        if k in item:
            out[k] = item[k]
    for k, v in item.items():
        if k == "native_menu" or k in out:
            continue
        out[k] = v
    return out


def _polish_routing_read(res):
    if not isinstance(res, dict):
        return res
    if isinstance(res.get("sends"), list):
        return {**res, "sends": [_polish_route_item(s) for s in res["sends"]]}
    if isinstance(res.get("channels"), list):
        return {**res, "channels": [_polish_routing_read(c) for c in res["channels"]]}
    return _polish_route_item(res)


def _read_midi_routes(studio, only, track, mode):
    from .core import host16_p4 as P
    # Resolve all IDs or unique track names once, use one independently scoped graph per track.
    res = _with_session(studio, only, "midi_routing_read" if mode else "routing_read",
                        lambda s: studio._midi_routing_targets(s, s.project, track, lambda ref: P.midi(s, ref, mode)))
    return _polish_midi_routes(res)


def midi_routing_read(studio, only, track, *, mode="vst_instrument"):
    if mode not in ("vst_instrument", "mme"):
        raise ValueError("Use mode='vst_instrument' or 'mme'.")
    return _read_midi_routes(studio, only, track, mode)


def sidechain_read(studio, only, plugin_id):
    from .core import host16_p4 as P
    return _with_session(studio, only, "sidechain_read", lambda s: P.side(s, plugin_id))


def mixer_meters_read(studio, only, scope="both", **kw):
    from .core import host16_p4 as P
    if scope=="range_loudness":
        # Scope the temporary render before the public export, outside the mailbox lock.
        # The public mixdown rechecks project and directory before submitting.
        from .core.host16_export import _directory_scope
        start,seconds=kw.get("play_from"),kw.get("play_seconds")
        if start is None or seconds is None:
            raise ValueError("Give play_from and play_seconds together (e.g. play_from='9:1', play_seconds=4).")
        project,root=_with_session(studio,only,"mixer_meters_read",
            lambda s:(s.project.id,_directory_scope(s,"Mixdown",True)[0]))
        return studio._range_loudness(start,float(seconds),kw.get("channel"),kw.get("checkpoint"),
                                     _bound16=(project,root))
    if kw.get("play_from") is not None or kw.get("play_seconds") is not None:
        from .core.host16_meter_pass import audition,finish_group
        candidate=[]
        out=_run(studio,only,"mixer_meters_read",
                 lambda view: audition(view,scope,_group_range=candidate,**kw),_MixerView)
        return finish_group(studio,only,out,candidate,kw.get("checkpoint"))
    return P.read_series(studio,only,scope,**kw)


def routing_read(studio, only, target, route, *, send_number=None, prepare_choices=True, checkpoint=None):
    from .core import host16_mixer as M
    if send_number is not None and route != "send":
        raise ValueError("send_number applies only to route='send'.")
    if route == "midi_track":
        return _read_midi_routes(studio, only, target, None)
    if route not in ("input", "output", "send"):
        raise ValueError("Use input, output, send or midi_track.")
    return _polish_routing_read(_with_session(studio, only, "routing_read", lambda s: M.routing_read(s, target, route, send_number)))


def routing_set(studio, only, channel, route, destination, *, send_number=None, checkpoint=None):
    raise _refusal(studio, only, "routing_set", "routing_set_needs_the_live_role_observation",
                   resolver="one live observation of a routing menu's role and tags at a Cubase 16 window",
                   extra="routing_read shows the current destination and the choices.")


def registry_query(studio, kind, query, offset, limit):
    """Cache searches stay offline. An explicit registry read never falls through to a scan-cache match."""
    from .core import host16_plugin_reports as P
    request = P.registry_request(query)
    if request is None:
        return None
    only = _census16(studio)
    if only is None or P.flags(only).get("registry_audit") is not True:
        if query.strip().lower().startswith("registry"):
            raise BridgeError("No matching Cubase 16 registry report. Use a name for a local catalog search.",
                              outcome="not_submitted")
        return None  # previous bridge, preserve exact CID cache search
    return _with_session(studio, only, "plugins_search",
                         lambda s: P.registry(s, kind, request, offset, limit))


def plugins_read_slots(studio, only, *, channel=None, kind="both"):
    from .core import host16_mixer as M
    from .core.host16_plugin_lane import features
    instrument = features(only).get("instrument") is True
    from .core import host16_plugin_reports as P
    observation = P.flags(only).get("instrument_audit") is True

    def read(s):
        out = {"project_id": s.project.id}
        if features(only).get("sdk_values_v1") is True:
            out["parameter_read_hint"] = ("plugin_parameters_read(plugin_id=..., query='id:2,15') for exact "
                                          "parameter IDs on this instance. A text query still searches by name.")
        mixer = M.Mixer(s) if observation else None
        if kind in ("inserts", "both"):
            from .core import host16_insert_move
            out["inserts"] = host16_insert_move.seen(M.read_slots(s, channel, mixer=mixer))
            if kind == "both" and observation and channel is not None:
                # Like 15, use the role from the same mixer census, not a display
                # name. Never turn unknown roles, Sampler, Drum or Rack into absence.
                rows = out["inserts"]["channels"]
                if len(rows) == 1:
                    roles = [ch.get("role") for ch in mixer.channels if ch["id"] == rows[0]["channel_id"]]
                    if len(roles) == 1 and roles[0] in ("AudioChannel", "GroupChannel", "FxChannel",
                                                        "InputChannel", "OutputChannel", "VCAChannel"):
                        out["instruments"] = dict(project_id=s.project.id, complete=True, slots=[],
                                                  read_only=True, source="mixer_channel_role",
                                                  not_applicable=True, channel_role=roles[0])
                        out["instruments_note"] = f"{roles[0]} has no primary instrument slot."
                        return out
        if kind in ("both", "instruments") and observation:
            out["instruments"] = P.instruments(s, channel, mixer=mixer)
            from .core import host16_reads as R
            slots336 = out["instruments"].get("slots") or []
            if slots336 and R._has_map(s.project, only):
                out["instruments"]["part_track_hint"] = (
                    "part_create(track=channel_id) resolves a unique MIDI-capable project track. "
                    "For shared channels, use its track ID from project_overview.")
                # An explicit track selector may already have required a native join
                # in this call. Never spend another round trip or infer by name.
                owners336 = getattr(mixer, "_owners", None)
                if channel is not None and len(slots336) == 1 and owners336:
                    slot336 = slots336[0]
                    try:
                        ref336 = R._mapped_ref(owners336, mixer.native(slot336["channel_id"]))
                    except BridgeError:
                        ref336 = None
                    if ref336:
                        slot336["track_id"] = s.project.id + "." + ref336
            if any(row.get("parameter_scope") == "slot_only" for row in out["instruments"]["slots"]):
                if kind == "instruments":
                    out.pop("parameter_read_hint", None)
                elif "parameter_read_hint" in out:
                    out["parameter_read_hint"] = "For inserts only. " + out["parameter_read_hint"]
        elif kind in ("both", "instruments") and instrument:
            out["instruments"] = M.instrument_slots(s, channel)
        elif kind == "both":
            out["instruments_note"] = f"{only.label}: instrument slots are not read by this bridge."
        return out
    if kind == "instruments" and not (instrument or observation):
        raise _refusal(studio, only, "plugins_read_slots(kind='instruments')", "instrument_slot_node_not_mapped")
    return _with_session(studio, only, "plugins_read_slots", read)


# Same-version 16.0.5.174 controller IDs, also seen in mod252a and mod252b.
# A class match nominates the ID. The bound controller must report a binary Bypass.
_MOD_BYPASS461 = {
    "10A2D66DDD605245A821F29A91CF3B71": ("LFO", 50),
    "FA926116218E9D4EB7A6521FD796780B": ("Shaper", 50),
    "F3E819643B00034B8EBE4D7A6EA2253D": ("Step Modulator", 298),
    "55162173B5B74EB98C6B42CF7E03B6F5": ("Macro Knob", 3),
    "99E97C464B60431E8CD41256A4BE9956": ("Envelope Follower", 5),
}


# Catalog identities in field251a/026 and check445b/010. No assumed parameter ID.
_MOD_SCRIPT461 = {
    "CF4F4D5649064C91B238A34F0A49E6B6": "Attack Decay",
    "7D4A55F8DFF34EC7AD76CE978CF226B8": "Crossfader",
    "419414D4DA3E5BD98F699EDA551B7DEE": "ModScripter",
    "20DD60F1B2854733AA28D0EBDEB0D486": "Morph LFO",
    "6C7882ADC3344CB3983E96A8B9E8E797": "Random",
    "B754A2D90E87429582EA5F13A9A99BA1": "Sample & Hold",
    "BA4FCC8442AF498F98995F8C68833519": "Wavefold LFO",
}


def _script_bypass461(s, plugin):
    # One existing SDK page, no search across calls or speculative setter.
    from .core import host16_param_selection as selection, host16_values as values, param_display
    s.turn.plugin_id = plugin
    packet = values.read(s, param_display._head(s.project, plugin) + ":ids=all:offset=0:limit=256")
    selection.check_read(packet)
    rows = packet["parameters"]
    n = packet["parameter_count"]
    if (packet.get("table_complete") is not True or packet.get("metadata_rows_scanned") != n or len(rows) != n
            or packet.get("skipped_rows") or packet.get("unreadable_parameter_rows")
            or any(r.get("known") is not True or not isinstance(r.get("title"), str)
                   or type(r.get("flags")) is not int for r in rows)):
        return None, "Incomplete SDK parameter table. A unique Bypass cannot be identified."
    titled = [r for r in rows if r["title"].strip().casefold() == "bypass"]
    flagged = [r for r in rows if r["flags"] & (1 << 16)]
    if len(titled) != 1 or len(flagged) != 1 or titled[0] is not flagged[0]:
        return None, "Expected exactly one Bypass title and the SDK bypass flag on that same control."
    raw = titled[0]
    if raw.get("data") or not 0 <= raw["id"] <= 0xffffffff:
        return None, "The controller did not expose a numeric Bypass parameter."
    return selection._row(raw, n, True), None


def _mod_power461(s, channel, slot_index):
    from .core import host16_plugin_load as load, host16_mixer as mixer_io
    from .core.host16_plugin_lane import features
    from .core.host16_outcomes import uncertain
    if type(slot_index) is not int or not 0<=slot_index<=15:
        raise ValueError("Modulator slot_index is 0..15.")
    if not features(s.only).get("modulator_slots_v1"):
        raise ValueError("This bridge does not expose Modulators slots.")
    m=mixer_io.Mixer(s)
    ch=m.resolve(channel)
    t=load.Target(s,ch,m.native(ch),"modulator",slot_index)
    r,slot=t.read()
    if (uncertain(r) or r.get("verdict")!="modulator_slot_binding_only"
            or r.get("memory_only") is not True or r.get("read_only") is not True
            or r.get("switches_anything_on") is not False or r.get("project_touched") is not False
            or slot.get("mode")!=2 or slot.get("category")!=10):
        raise BridgeError("This reply does not identify the requested Modulators slot.",outcome="not_submitted",request_id=r.get("id"))
    is_empty=slot["empty"]
    value=slot.get("slot_power_on")
    power=value if type(value) is bool and not is_empty else None
    out={"project_id":s.project.id,"channel_id":ch,"slot_index":slot_index,"section":t.section,
         "action":"inspect_power","observed_state":"empty" if is_empty else "loaded",
         "status":"read" if power is not None or is_empty else "unknown","read_only":True,
         "read_request_id":str(r["id"]) if r.get("id") is not None else None,
         "slot_power_on":power,"host_on":power,"power":power,"processing_active":None,
         "activation_verified":False,"plugin_id":None if is_empty else t.plugin_id(slot),"class_id":slot.get("class_id")}
    if power is None:
        out["power_why"]="empty_slot" if is_empty else "no_power_readback"
    return out


def _mod_controls461(s, channel, index):
    from .core import host16_param_selection as selection, host16_presets as presets
    from .core.host16_plugin_lane import features
    # Resolve the occupied slot once, without reading preset bytes or enumerating routes.
    bound = presets._modulator_state(s, channel, index, binding_only=True)
    out = dict(bound, action="inspect_controls", bypassed=None, power=None,
               power_why="Use inspect_power for slot On. Bypass affects the module. "
                         "To disable one connection use mixer_edit with modulation.op='set', active=false.")
    if bound["observed_state"] != "loaded":
        return out
    out.update(status="read", bypass_writable=False)
    profile = _MOD_BYPASS461.get(bound.get("class_id"))
    script = _MOD_SCRIPT461.get(bound.get("class_id"))
    if not profile and not script:
        return dict(out, bypass_why="No confirmed Bypass ID for this modulator class. "
                                    "Use plugin_parameters_read with the current plugin_id to inspect its controls.")
    out.update(plugin_name=script or profile[0])
    flags = features(s.only)
    writable = flags.get("modulator_parameters_v1") is True
    if not writable and flags.get("modulator_parameters_read_v1") is not True:
        return dict(out, bypass_why="This bridge cannot read modulator parameters.")
    if script:
        row, why = _script_bypass461(s, bound["plugin_id"])
        if row is None:
            return dict(out, status="unknown", bypass_why=why)
        pid = row["parameter_id"]
        out.update(bypass_id_source="current_controller_title_and_flag")
    else:
        pid = profile[1]
        page = selection.by_id(s, bound["plugin_id"], [pid], include_hidden=True, limit=1, display=True)
        rows = page.get("parameters") or []
        row = rows[0] if len(rows) == 1 and page.get("plugin_id") == bound["plugin_id"] else {}
    out.update(bypass_parameter_id=pid)
    value = row.get("normalized")
    if (row.get("parameter_id") != pid
            or type(row.get("flags")) is not int or not (row["flags"] & (1 << 16))
            or row.get("step_count") != 1 or type(value) not in (int, float) or value not in (0, 1)):
        return dict(out, status="unknown", bypass_why="The bound controller did not confirm the expected binary Bypass.")
    out.update(bypassed=bool(value))
    if row.get("read_only") is not False or row.get("hidden") is not False:
        return dict(out, bypass_why="Bypass is hidden or read-only on this controller.")
    if not writable:
        return dict(out, bypass_why="This bridge serves modulator parameter reads only.")
    return dict(out, bypass_writable=True)


def _mod_switch461(studio, only, action, channel, slot_index, *, bypassed=None, checkpoint=None, **kw):
    from .facade import AgentPluginParamInput
    write = action == "set_bypass"
    if any(v is not None for v in kw.values()) or (not write and bypassed is not None):
        raise ValueError("For Modulators use inspect_controls without edit fields, or set_bypass with bypassed only.")
    if write and type(bypassed) is not bool:
        raise ValueError("set_bypass requires a boolean bypassed.")
    before = _with_session(studio, only, "plugin_parameters_read",
                           lambda s: _mod_controls461(s, channel, slot_index))
    if not write:
        return before
    if not before.get("bypass_writable"):
        why = before.get("bypass_why") or before.get("unavailable_reason") or before.get("note") or before["observed_state"]
        raise BridgeError(f"Modulator slot {slot_index}: {why} No bypass submitted.", outcome="not_submitted")
    pid = before["bypass_parameter_id"]
    base = {k: before[k] for k in ("project_id", "channel_id", "section", "slot_index", "class_id",
                                    "plugin_id", "plugin_name", "bypass_parameter_id")}
    base.update(action=action, before=before, requested_bypassed=bypassed)
    if before["bypassed"] is bypassed:
        return dict(base, status="no_change", submitted=False, setter_calls=0, bypassed=bypassed, after=before)
    # This path checks automation, the active project, slot, node and controller.
    # Preserve every native failure, uncertain outcome and receipt. Never retry.
    change = AgentPluginParamInput(parameter_id=pid, normalized=float(bypassed))
    answer = plugin_parameters_set(studio, only, before["plugin_id"], [change], checkpoint=checkpoint)
    result = {**base, **answer}
    if (answer.get("status") not in ("applied", "no_change") or any(answer.get(k) for k in
            ("error", "result_unknown", "pending_batch", "receipt_pending", "do_not_replay"))):
        return result
    rows = answer.get("parameters") or []
    row = rows[0] if len(rows) == 1 and isinstance(rows[0], dict) else {}
    if (answer.get("plugin_id") != before["plugin_id"] or row.get("parameter_id") != pid
            or row.get("confirmed") is not True or type(row.get("normalized")) not in (int, float)
            or row["normalized"] != float(bypassed)):
        return dict(result, status="incomplete", do_not_replay=True,
                    error="Bypass was not confirmed on this instance. Read inspect_controls before deciding what to do.")
    actual = bool(row["normalized"])
    return dict(result, bypassed=actual, after={"plugin_id": before["plugin_id"], "bypassed": actual,
                 "bypass_parameter_id": pid}, verification_scope="controller_readback", audio_verified=False)


def plugin_slot_control(studio, only, action, channel, slot_index, *, section="Inserts", **kw):
    from .core import host16_slot_control as switches
    if action in ("inspect_curve", "set_curve", "inspect_script", "set_script"):
        if section != "Modulators":
            raise ValueError("Use section='Modulators' for a curve or music script.")
        from .core import host16_shape
        return _with_session(studio, only, "plugin_slot_control",
                             lambda s: host16_shape.run(s, channel, slot_index, action, **kw))
    if "script" in kw or "curve" in kw:
        raise ValueError("Use set_curve with curve or set_script with script.")
    scoped = (section == "Inserts" and action in ("inspect_power", "inspect_controls", "set_bypass", "set_power")
              or section == "Instrument" and action in ("inspect_power", "set_power"))
    if scoped and switches.available(only):
        return _with_session(studio, only, "plugin_slot_control",
                             lambda s: switches.run(s, action, channel, slot_index, section=section, **kw))
    if section == "Modulators":
        from .core import host16_presets as presets
        if action=="set_power":
            if not switches.mod_power461(only):
                raise ValueError("This bridge reads slot power only. For module bypass use set_bypass.")
            if any(v is not None for k,v in kw.items() if k not in ("power","checkpoint")):
                raise ValueError("set_power takes channel, section, slot_index and power.")
            return _with_session(studio,only,"plugin_slot_control",
                lambda s:switches.run(s,action,channel,slot_index,section=section,power=kw.get("power"),checkpoint=kw.get("checkpoint")))
        if action=="inspect_power":
            if any(v is not None for k,v in kw.items() if k!="checkpoint"):
                raise ValueError("inspect_power takes channel, section and slot_index only.")
            return _with_session(studio,only,"plugin_slot_control",lambda s:_mod_power461(s,channel,slot_index))
        if action in ("inspect_controls", "set_bypass"):
            return _mod_switch461(studio, only, action, channel, slot_index, **kw)
        if action == "apply_preset":
            from .core import host16_insert_apply as insert_apply
            if not insert_apply.modulator_enabled(only):
                raise _refusal(studio, only, "plugin_slot_control(action='apply_preset', section='Modulators')",
                               "this bridge does not offer modulator preset application. Use inspect_preset to compare the state")
            return _with_session(studio, only, "plugin_slot_control",
                                 lambda s: insert_apply.run(s, channel, slot_index, section=section, **kw))
        if action not in ("inspect_preset", "save_snapshot"):
            raise ValueError("section='Modulators' takes inspect_controls, set_bypass (bypassed=true/false for "
                             "verified controls, including ModScripter-family instances with one SDK Bypass), inspect_preset, save_snapshot "
                             "or apply_preset. Use inspect_power for slot power, set_power where supported. Use mixer_edit for individual connections. Nothing was sent.")
        path = kw.get("preset_path")
        if any(v is not None for k, v in kw.items() if k not in ("preset_path", "checkpoint")):
            raise ValueError(f"{action} is read-only in Cubase. Omit edit fields.")
        if not presets.enabled(only, presets.SNAPSHOT):
            raise _refusal(studio, only, f"plugin_slot_control(action={action!r}, section='Modulators')", "this bridge does not read plug-in states")
        if action == "save_snapshot":
            return _with_session(studio, only, "plugin_slot_control",
                                 lambda s: presets.save_modulator(s, channel, slot_index, path, kw.get("checkpoint")))
        reference = presets.files.inspect_file(path) if path is not None else None
        return _with_session(studio, only, "plugin_slot_control", lambda s: presets.inspect_modulator(s, channel, slot_index, reference))
    if section == "Instrument" and action == "inspect_controls":
        if slot_index != 0:
            raise ValueError("Use section='Instrument' with slot_index=0.")
        inventory = plugins_read_slots(studio, only, channel=channel, kind="instruments")["instruments"]
        return {"status":"read", "action":action, "section":section, "channel":channel,
                "instrument": (inventory.get("slots") or [None])[0], "routed_to":"plugins_read_slots"}
    if action == "apply_preset" and section == "Inserts":
        from .core import host16_insert_apply as insert_apply
        if insert_apply.enabled(only):
            return _with_session(studio, only, "plugin_slot_control",
                                 lambda s: insert_apply.run(s, channel, slot_index, **kw))
    if action == "inspect_preset" and section in ("Instrument", "Inserts"):
        from .core import host16_plugin_reports as P
        if P.flags(only).get("state_binding_audit") is True:
            from .core import host16_presets as presets
            path = kw.get("preset_path")
            if any(kw.get(k) is not None for k in ("target_slot_index", "bypassed", "power")):
                raise ValueError("inspect_preset is read-only. Omit edit fields.")
            if isinstance(path, str) and (path == "vst3:programs" or path.startswith("vst3:programs:")):
                return _with_session(studio, only, "plugin_slot_control",
                                     lambda s: presets.read_programs(s, channel, section, slot_index, path))
            if presets.enabled(only, presets.SNAPSHOT):
                reference = presets.files.inspect_file(path) if path is not None else None
                return _with_session(studio, only, "plugin_slot_control",
                                     lambda s: presets.inspect_slot(s, channel, section, slot_index, reference))
            if any(kw.get(k) is not None for k in ("target_slot_index", "bypassed", "power", "preset_path")):
                raise ValueError("inspect_preset on this build only reads the binding. Omit preset_path and edit fields.")
            return _with_session(studio, only, "plugin_slot_control",
                                 lambda s: P.binding(s, channel, section, slot_index))
    served = ("inspect_controls", "set_bypass", "inspect_power", "set_power")
    if section != "Inserts" or action not in served:
        why = ("strip_section_not_served_on_16" if section == "Strips" else "instrument_slot_node_not_mapped"
               if section == "Instrument" else "plug-ins are not moved and presets are not applied by this bridge on 16")
        raise _refusal(studio, only, f"plugin_slot_control(action={action!r}, section={section!r})", why,
                       extra="Served on this host: section='Inserts' with " + ", ".join(served) + ".")
    out = _run(studio, only, "plugin_slot_control", lambda v: v.plugin_slot_control(
        action, channel, slot_index, section=section, **kw), _MixerView)
    for frame in (out, out.get("after") if isinstance(out.get("after"), dict) else {}):
        if set(str(frame.get("plugin_class_id") or "")) == {"0"}:
            frame.pop("plugin_class_id")       # not read on 16; the instance token is the identity
    return out


def plugin_parameters_read(studio, only, plugin_id, **kw):
    from .core import host16_param_selection as selection
    ids = selection.parse(kw.get("query"))
    if ids is not None:
        return _with_session(studio, only, "plugin_parameters_read",
                             lambda s: selection.by_id(s, plugin_id, ids, **kw))
    out = _run(studio, only, "plugin_parameters_read", lambda v: v.plugin_parameters_read(plugin_id, **kw), _MixerView,
               plugin_id=plugin_id)
    # The shared adapter describes 15's stopped-transport probe. PP1 on 16
    # never temporarily writes a parameter to obtain a display string.
    if isinstance(out, dict) and out.get("formatter_note") and any(
            p.get("formatter") == "current_only" for p in out.get("parameters") or () if isinstance(p, dict)):
        out["formatter_note"] = "This formatter shows only the current value. Request display with units or an automation option. When available a temporary VST3 copy resolves it without probing the live control. Use normalized (0..1) to skip conversion."
    return out


def plugin_parameters_set(studio, only, plugin_id, parameters=None, *, checkpoint=None, step_values=None):
    if step_values is not None:
        from .facade import _step_values482
        parameters = _step_values482(plugin_id, parameters, step_values)
    from .core.host16_session import NO_TEXTS
    from .facade import _PLUGIN_ID_RE
    parsed = _PLUGIN_ID_RE.fullmatch(plugin_id or "")
    if parsed and parsed["kind"] == "strip":
        # Same writer split as adapters/plugin_ops.set_plugin_parameters.
        raise ValueError("Nothing was written. Use the Channel Strip module's current channel and slot with "
                         f"channel_strip_edit(channel=..., slot_index={parsed['slot']}, action='set_parameters', "
                         "parameters=[{parameter_id, value, mode}]).")

    def named(value):     # a unit change needs the plug-in's text of the value now, which is not read on 16
        if isinstance(value, dict):
            return {k: named(v) for k, v in value.items()}
        if isinstance(value, list):
            return [named(v) for v in value]
        return _NO_TEXT_NOW.sub(NO_TEXTS, value) if isinstance(value, str) else value
    skipped = []
    if ".modulator." in str(plugin_id):
        from .core.host16_modulator_data import split
        parameters, skipped = _with_session(studio, only, "plugin_parameters_read", lambda s: split(s, plugin_id, parameters))
    out = named(_run(studio, only, "plugin_parameters_set",
                lambda v: v.plugin_parameters_set(plugin_id, parameters, checkpoint=checkpoint), _MixerView,
                plugin_id=plugin_id, parameter_values=any(getattr(p, "normalized", None) is None for p in parameters)))
    if skipped and isinstance(out, dict):
        return {**out, "data_skipped": [*skipped, *(out.get("data_skipped") or [])]}
    return out


_NO_TEXT_NOW = re.compile(r"the current value None is not a number with a unit, so a relative \w+ cannot be computed from it")


# ---- transport, save, export
def _transport_view(studio, only, action, **kw):
    if action == "status":
        def status(s):
            from .core.host16_timecmd import read_transport
            state = read_transport(s)
            grid, tempo, _ = s.time_base()
            out = {"action": action, "status": "observed", **state}
            if type(state.get("position_seconds")) in (int, float):
                studio._annotate_seconds(out, float(state["position_seconds"]), grid, tempo)
            return out
        return _with_session(studio, only, "transport_control(status)", status)
    try:
        return _run(studio, only, f"transport_control({action})", lambda v: v.transport_control(action, **kw))
    except BridgeError as exc:
        if not str(exc).startswith("not_available_on_build"):
            raise
        served = _with_session(studio, only, "transport_control", lambda s: [
            a for a, c in _w().TRANSPORT_COMMANDS.items() if s.ladder.table().serves_command(*c)])
        raise BridgeError(f"{exc} transport_control actions served on this host: {', '.join(served) or 'none'}.",
                          outcome="not_submitted", request_id=exc.request_id) from None


class _SaveView(_MixerView):
    """One copy request. The base class determines allowed places and default names."""
    def _create_copy_dirs16(self, target, missing):
        from .core.host16_lifecycle import _plain, Refusal
        from pathlib import Path
        directory = _C.sandbox_path()
        if directory:
            # Only explicit operator scope affects this path. Do not even create
            # a temporary subfolder outside it while waiting for the W15 grant.
            try:
                root = Path(directory)
                _plain(root)
                if not target.resolve().is_relative_to(root.resolve()):
                    raise ValueError("The requested copy is outside the configured project directory.")
            except (OSError, Refusal) as exc:
                raise ValueError("The configured project directory is unavailable.") from exc
        for folder in reversed(missing):
            try:
                folder.mkdir()
            except FileExistsError:
                if not folder.is_dir():
                    raise
                continue  # someone else created it after the first read
            try:
                st = _plain(folder)
            except (OSError, Refusal):
                continue
            if st.st_ino:
                self._created16[folder] = (st.st_dev,st.st_ino,getattr(st,"st_birthtime_ns",None))
        return str(target) if target in self._created16 else None

    def _remove_created(self, created):
        # The shared name helper also gets here on a name validation error.
        # Never remove a pre-existing directory, a replacement or any contents.
        from .core.host16_lifecycle import _plain, Refusal
        for folder, identity in reversed(self._created16.items()):
            try:
                st = _plain(folder)
                if identity == (st.st_dev,st.st_ino,getattr(st,"st_birthtime_ns",None)):
                    folder.rmdir()
            except (OSError, Refusal):
                pass
        self._created16.clear()

    def _save_named_copy16(self, session, project, name, target_path, checkpoint):
        from pathlib import Path
        from .adapters.project_lifecycle_ops import save_project_copy_native, _validate_literal_cpr_path
        self._created16 = {}
        adjusted = None
        try:
            if target_path:
                destination = _validate_literal_cpr_path(target_path)
                created = self._ensure_export_directory(session,project,str(Path(target_path).parent),what="save")
            else:
                if not name:
                    raise ValueError("Saving a copy requires a name or target_path.")
                destination, adjusted, created = self._save_copy_destination(session,project,name)
        except BaseException:
            self._remove_created(None)
            raise
        if hasattr(session,"timeout"):
            session.timeout=max(float(session.timeout),30.0)
        def publishing():
            try:
                checkpoint()
            except BaseException:
                # This callback is invoked by MailboxSession before os.replace.
                # It can raise asyncio.CancelledError (not an Exception).
                self._remove_created(None)
                raise
        try:
            out = save_project_copy_native(session,project,str(destination),publishing if checkpoint is not None else None)
        except BridgeError as exc:
            if exc.outcome == "not_submitted":
                self._remove_created(None)
            raise
        if created and out.get("status") == "saved_copy":
            out["created_directory"]=created
        if adjusted:
            out["name_adjusted"]=adjusted
        return out


def project_save(studio, only, mode, name=None, *, target_path=None, project_id=None, after_utc=None,
                 allow_foreground_ui=True, checkpoint=None):
    """save / headless_save / headless_save_copy as on 15; save_copy (15: Cubase's dialog) uses the dialog-free copy."""
    copied = mode == "save_copy"
    if copied:
        mode = "headless_save_copy"
    out = _run(studio, only, f"project_save({mode})", lambda v: v.project_save(
        mode, name, target_path=target_path, project_id=project_id, after_utc=after_utc,
        allow_foreground_ui=allow_foreground_ui, checkpoint=checkpoint), _SaveView if mode=="headless_save_copy" else _MixerView)
    return {**out, "via": "headless_save_copy"} if copied and isinstance(out, dict) else out


def audio_export_render(studio, only, action, **kw):
    from .core import host16_export as X
    out = _run(studio, only, f"audio_export_render({action})", lambda v: X.run(v, action, **kw), _MixerView)
    return X.print_track(studio, out, **kw) if isinstance(out, X.PrintSource) else out


ROUTES = {f.__name__: f for f in (
    tempo_edit, time_signature_edit,
    project_history, undo_edit, transport_control, midi_add_notes, midi_edit_notes, midi_transform_notes, midi_compose, midi_delete_events,
    midi_add_controls, midi_edit_controls, automation_edit, track_rename, markers_edit, part_edit, parts_batch_move,
    parts_delete, track_organize, tracks_group_to_folder, tracks_create, cubase_command, mixer_edit, mixer_send_read,
    mixer_meters_read, midi_routing_read, sidechain_read,
    mixer_send_edit, routing_read, routing_set, plugins_read_slots, plugin_slot_control, plugin_parameters_read,
    plugin_parameters_set, project_save, audio_export_render)}
