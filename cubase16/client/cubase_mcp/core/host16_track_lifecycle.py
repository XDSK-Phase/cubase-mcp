"""Adding, deleting and colouring tracks on Cubase 16: the 16 answers of tracks_create, tracks_delete, undo_edit for the two,
and track_organize(read_palette / set_color).

The bridge serves the 15 wire (create_tracks, undo_created_tracks, preview_remove_tracks_any, remove_tracks_any), so the 15
core code runs on it unchanged where it can (core/track_create.py, core/track_delete.py). What differs on 16:
  * one call is one request and one Cubase undo step. 15 joins several creation batches in one transaction; 16 has none, so the
    whole call (any number of tracks, Marker tracks, a speaker choice per track) goes in one request.
  * a deletion does not use the selection or the Project window; a folder level needs no request of its own.
  * what Cubase maintains itself (other tracks, notes, mixer, routing, tempo) is not compared after an edit. Read back is what the
    answer reports.
Reached through int's lane routes only while the bridge says it serves the operation (project_features track_*_v1).
"""
from __future__ import annotations

from dataclasses import replace
import re

from . import host16_contract as C, host16_outcomes as O, track_delete as tdel
from . import sound_outcome
from .host import TRACK_ROWS
from .mailbox import BridgeError
from .track_create import _REF

_OPS = frozenset({"create_tracks", "undo_created_tracks", "preview_remove_tracks_any", "remove_tracks_any",
                  "inspect_track_creation_palette", "set_project_track_color", "retain_track_color_edit",
                  "undo_track_color_edit", "preview_project_track_selection", "set_project_track_selection",
                  "select_project_tracks_current", "create_selected_tracks_new_folder", "track_view_visibility",
                  "inspect_project_track_channel_settings", "set_project_track_channel_settings"})
_TOKEN = re.compile(r"[0-9a-f]{16}")
# generic class of tracks 15 names by class too (native host16_tracks_profile.hpp kTrackClasses vt32)
_CLASS_KIND = {"447c8a0": "channel", "4299fd0": "marker"}
_VALUE_LISTS = (".?AVMTempoTrackNode@Steinberg@@", ".?AVMSignatureTrackNode@Steinberg@@")
_CONFLICT = "removal_preview_conflict_repreview_required"
_KEEP = 256
_TOO_LONG = "operation_too_long_or_extra_token"
CATALOG = "inspect_track_creation_configurations"
_REMOVED: dict[str, dict] = {}          # tracks_delete request_id -> what its undo must find
_CREATED: dict[int, dict] = {}          # create request id -> its reply: 15 reads it from the bridge's archive, 16 writes none


def _remember(store, key, value):
    store[key] = value
    while len(store) > _KEEP:
        store.pop(next(iter(store)))


def _features(only) -> dict:
    found = (only.status.get("read_chain") or {}).get("project_features")
    return found if isinstance(found, dict) else {}


def available(only, name, args, kwargs) -> bool:
    has = _features(only)
    if name == "tracks_delete":
        return has.get("track_remove_v1") is True
    if name == "tracks_create":
        kinds = [getattr(t, "kind", None) for t in (args[0] if args else kwargs.get("tracks")) or ()]
        return has.get("track_create_v1") is True and "instrument_stack" not in kinds
    if name == "track_organize":        # the other actions keep the route they have
        action = args[0] if args else kwargs.get("action")
        return has.get({"read_palette": "track_palette_v1", "set_color": "track_color_v1"}.get(action)) is True
    if name == "undo_edit":
        scope, rid = args[0] if args else kwargs.get("scope"), str(kwargs.get("request_id"))
        if scope == "track_removal":
            return rid in _REMOVED or has.get("track_remove_v1") is True
        if scope == "track_creation":       # the Chord track of cubase_command keeps its own receipt route
            from .. import facade16
            from .host16_receipts import CONSUMED
            return has.get("track_create_v1") is True and rid not in facade16._TRACK_RECEIPTS and rid not in CONSUMED
    return False


def route(name, studio, only, args, kwargs):
    return {"tracks_create": _create, "tracks_delete": _delete, "undo_edit": _undo, "track_organize": _colour}[name](studio, only, *args, **kwargs)


class _Lane:
    """The session the 15 core code sees: the four operations go to the bridge, the track rows carry 15's flag name."""

    def __init__(self, session, witness=False):
        self.session, self.witness, self.last, self.undone = session, witness, {}, False

    def __getattr__(self, name):
        return getattr(self.session, name)

    def archived_result(self, request_id):
        return _CREATED.get(request_id, {})     # the caller compares pid, thread, operation and outcome

    def call(self, command, *, writes=False, checkpoint=None, **_):
        op = command.partition(":")[0]
        if op == "undo_track_color_edit":       # the undo of the very edit whose receipt is open: the only write that may follow it
            turn = self.session.turn
            receipt, turn.pending_receipt = turn.pending_receipt, None
            try:
                reply = self.session.native(command, writes=writes, checkpoint=checkpoint)
                self.undone = reply.get("ok") is True and reply.get("receipt_released") is True
                return reply
            finally:
                if not self.undone:
                    turn.pending_receipt = receipt
        if op in _OPS:
            try:
                reply = self.session.native(command, writes=writes, checkpoint=checkpoint)
            except ValueError as exc:
                if _TOO_LONG not in str(exc):
                    raise
                reply = {"error": _TOO_LONG}
            if reply.get("error") == _TOO_LONG:         # the bridge read nothing: see README, open point "request length"
                raise BridgeError(f"This request is longer than the Cubase 16 bridge can read ({len(command)} characters). "
                                  "Nothing was changed. Use fewer tracks per call; each call is its own undo step.",
                                  outcome="not_submitted")
            self.last = reply
            return reply
        witness = self.witness and op == TRACK_ROWS
        before = self._history_token() if witness else None
        reply = self.session.call(command, writes=writes, checkpoint=checkpoint)
        if op == TRACK_ROWS:
            reply = {**reply, "formal_track_traversal_complete": _complete(reply)}
        if witness:
            # The 16 tree read leaves history_unchanged null (it does not look). 15's create requires it, so it is observed
            # here: the same history token on both sides of the read. Unknown stays None and fails 15's check.
            after = self._history_token()
            reply["history_unchanged"] = None if before is None or after is None else before == after
        return reply

    def _history_token(self):
        try:
            token = self.session.ladder.read_history().get("history_token")
        except BridgeError:
            return None
        return token if isinstance(token, str) and token else None


def _complete(tree) -> bool:
    """Test the directory independently of tempo, meter, transpose or chord values."""
    missing = [row for row in tree.get("children_unavailable") or [] if not isinstance(row, dict)
               or row.get("container_class") not in _VALUE_LISTS]
    if not missing:  # preserve old rows including the legacy tempo/meter-only case
        return tree.get("formal_track_children_traversal_complete") is True or bool(tree.get("children_unavailable"))
    from .host16_reads import tree_issues
    return not tree_issues(tree, tracks_only=True)


def _session(studio, only, tool, call, witness=False):
    from ..facade16 import _with_session
    return _with_session(studio, only, tool, lambda s: call(s, _Lane(s, witness)))


def _project(s, project_id=None):
    if project_id is not None and s.project.id != project_id:
        raise BridgeError("The active project changed. Refresh project_overview before creating tracks.")
    # The bridge serves kind=mixed (one aggregate); this name is what 15's batching asks for it by.
    return replace(s.project, capabilities=s.project.capabilities | {"inspect_mixconsole_history"})


# ---- create
def _create(studio, only, tracks, *, project_id=None, palette_index=None, checkpoint=None):
    if not tracks:
        raise ValueError("Provide at least one track to create.")

    def run(s, lane):
        out = _create_all(s, lane, _project(s, project_id), tracks, checkpoint, palette_index=palette_index)
        buses = [t for t in out["tracks"] if t["requested_kind"] in ("group", "fx")]
        if buses:       # 15 facade.py tracks_create: preparation is local to one sender and one menu
            refresh = _bus_menus(studio, s, buses, checkpoint)
            out.update(routing_refresh=refresh, routing_menus_refreshed=refresh["status"] == "visible")
            if not out["routing_menus_refreshed"]:
                out["routing_note"] = ("The channel creation result is independent of menu availability. "
                                       "routing_set refreshes its own source and slot in the current project.")
        return out
    out = _session(studio, only, "tracks_create", run)
    # The native aggregate has its own receipt, even if the host also registered
    # a fold entry.  It is not a MIDI receipt. No unguarded Edit/Undo fallback.
    if (out.get("status") == "applied" or out.get("creation_status") == "applied") and "undo" not in out:
        batches = out.get("batches") or []
        batch = batches[0] if len(batches) == 1 else {}
        rid = str(batch.get("request_id") or "")
        if (batch.get("can_undo") is True and rid.isascii() and rid.isdecimal()
                and not any(out.get(k) for k in ("result_unknown", "receipt_pending", "error", "applied_pending"))
                and int(rid) in _CREATED):
            out.update(undo={"tool": "undo_edit", "scope": "track_creation", "request_id": rid},
                       undo_steps=1)
        else:
            out["undo"] = {"reason": "no_verified_inverse"}
    if any(t.kind == "midi" for t in tracks) and out.get("tracks"):
        port = _features(only).get("midi_output_routing_set_v1") is True
        out["midi_output_note"] = ("The new MIDI tracks use Cubase's default routing. The creation did not assign an instrument. "
                                   + ("Use midi_routing_read to see the output and midi_routing_set to assign it." if port else
                                      "Use the track's Inspector to check or set the output."))
    return out


def _bus_menus(studio, s, buses, checkpoint) -> dict:
    """15's _prepare_created_bus_menus (facade.py) on the 16 menu route (core/host16_mixer.py): same source, menus and answer."""
    from collections import Counter
    from .host16_mixer import Mixer, _prepared_routing, routing_flags
    result = {"status": "on_demand", "scope": "source_and_slot", "menus": []}
    if not routing_flags(s.only)["prepare"]:        # 16 only: the menu switch of the mixer lane is a switch of its own
        result["reason"] = "menu_preparation_not_open_on_this_bridge"
        return result
    try:
        mixer = Mixer(s)
        source = next((c for c in mixer.channels if c.get("role") in ("AudioChannel", "Synth")), None)
        if not source:
            result["reason"] = "no_audio_or_instrument_source"
            return result
        result["channel_id"] = source["id"]
        # One old menu item cannot establish visibility of a second namesake.
        requested = Counter(b["name"].strip().casefold() for b in buses)
        actual = Counter(str(c.get("name") or "").strip().casefold() for c in mixer.channels
                         if c.get("role") in ("GroupChannel", "FxChannel"))
        fx = [b for b in buses if b["requested_kind"] == "fx"]
        for kind, number, targets in [("output", None, buses)] + ([("send", 1, fx)] if fx else []):
            state = _prepared_routing(s, mixer, source["id"], kind, number, True, checkpoint)
            if state.get("preparation_error"):
                raise BridgeError(state["preparation_error"])
            row = {"route": kind, "send_number": number, "menu": state["menu"], "request_id": state.get("menu_request_id"),
                   "visible": [], "unresolved": []}
            result["menus"].append(row)
            offered = [{**c, "name": c["name"] or "", "groups": [g or "" for g in c["groups"]]} for c in state["choices"]]
            for bus in targets:
                name = bus["name"]
                if (bus.get("name_verified") is False or requested[name.strip().casefold()] > 1
                        or actual[name.strip().casefold()] > 1):
                    row["unresolved"].append(name)
                    continue
                try:
                    row["visible"].append({"name": name, "choice_id": studio._match_routing_choice(offered, name)})
                except ValueError:
                    row["unresolved"].append(name)
        result["status"] = "visible" if all(not m["unresolved"] and m["menu"] == "complete" for m in result["menus"]) else "partial"
    except (BridgeError, ValueError, KeyError, TypeError, AttributeError, IndexError) as exc:
        # A menu or name lookup cannot undo confirmed creation or invite a duplicate.
        result.update(status="unconfirmed", reason=str(exc))
        if getattr(exc, "request_id", None) is not None:
            result["request_id"] = str(exc.request_id)
    return result


def _created_rows458(observed, refs):
    """Rows observed after Submit, used only for native_kind on this request."""
    if (not isinstance(observed, dict) or observed.get("verified") is not True
            or observed.get("complete") is not True or observed.get("names_not_readable_here") != 0):
        return None
    items = observed.get("new_target_placements")
    if not isinstance(items, list) or len(items) != len(refs):
        return None
    by_id = {}
    for item in items:
        if (not isinstance(item, dict) or not isinstance(item.get("ref"), str)
                or not isinstance(item.get("native_class_family"), str)):
            return None
        by_id[item["ref"]] = item
    return by_id if by_id.keys() == set(refs) else None


def _create_all(s, lane, project, tracks, checkpoint, *, created_frame=None, palette_index=None) -> dict:
    """15's create_tracks (core/track_create.py) for one request: same choice of layouts, same checks of the reply, same result."""
    from .track_create import BUS_KINDS, _REF, _speaker_choice, _undo_label, _wire
    names, kinds = [t.name for t in tracks], [t.kind for t in tracks]
    result = {"status": "incomplete", "project_id": project.id, "requested_count": len(tracks), "tracks": [], "batches": []}
    for role392 in ("chord", "arranger"):
        if role392 in kinds and _features(s.only).get(f"track_create_{role392}_v1") is not True:
            return {**result, "outcome": "not_submitted", "submitted": False,
                    "error": f"This connected bridge cannot create a {role392} track. Nothing was created."}
    if "sampler" in kinds and _features(s.only).get("track_create_sampler_v1") is not True:
        return {**result, "outcome": "not_submitted", "submitted": False, "error": 'Sampler Track creation needs the Cubase 16 bridge with track_create_sampler_v1. Nothing was created.'}
    if "drum" in kinds and _features(s.only).get("track_create_drum_v1") is not True:
        return {**result, "outcome": "not_submitted", "submitted": False, "error": 'Drum Track creation needs the Cubase 16 bridge with track_create_drum_v1. Nothing was created.'}
    layouts = [t.channel_configuration or ("stereo" if t.kind in BUS_KINDS else None) for t in tracks]
    if palette_index is not None:
        features = _features(s.only)
        # A palette or attached-track setter alone cannot authorize C3.
        # Older P196 trial bridges have no dedicated key. Their parser and
        # native factory still decide whether they can serve this operation.
        served = features.get("track_create_color_v1", s.only.status.get("trial"))
        if served is not True or features.get("track_palette_v1") is not True:
            return {**result, "outcome": "not_submitted",
                    "error": "This bridge does not offer palette_index at creation. No tracks were created."}
        if "marker" in kinds:
            return {**result, "outcome": "not_submitted", "error": "Marker creation only accepts native defaults."}
        if len(set(zip(kinds, layouts))) != 1:
            return {**result, "outcome": "not_submitted",
                    "error": "Native creation color needs one kind and layout per request. Nothing was created."}
    speakers, suffixes, catalogs = [], set(), {}
    try:
        for kind, layout in zip(kinds, layouts):
            speaker = None
            if layout:
                if kind not in catalogs:
                    catalogs[kind] = s.real.call(f"{CATALOG}:{project.wire}:kind={kind}")
                suffix, speaker = _speaker_choice(catalogs[kind], kind, layout)
                suffixes.add(suffix)
            speakers.append(speaker)
        tokens = {c["configuration_token"] for c in catalogs.values()}
        if len(tokens) > 1:
            raise BridgeError("The registered channel layouts changed while they were read. Nothing was created.")
        if len(set(zip(kinds, speakers))) == 1:
            kind, sent, settings = kinds[0], None, "".join(suffixes)
        else:
            kind, sent = "mixed", kinds
            settings = "" if not tokens else (":item_speakers=" + ",".join("x" if n is None else str(n) for n in speakers)
                                              + f":speaker_token={tokens.pop()}")
        if palette_index is not None:
            from .track_create import _creation_palette
            try:
                settings = _creation_palette(lane, project, palette_index) + settings
            except BridgeError as exc:
                return {**result, "outcome": "not_submitted", "error": str(exc)}
        reply = lane.call(_wire(project, kind, names, settings, sent), writes=True, checkpoint=checkpoint)
    except BridgeError as exc:
        result.update(outcome="unknown" if exc.outcome == "unknown" else "not_submitted", error=str(exc))
        if exc.request_id is not None:
            result["failed_request_id"] = str(exc.request_id)
        return result
    request_id, refs = str(reply.get("id")), reply.get("created_track_refs")
    if (reply.get("ok") is not True or reply.get("submitted") is not True or O.uncertain(reply)
            or reply.get("operation") != "create_tracks"
            or ({"drum", "arranger", "chord"}.intersection(kinds) and (reply.get("independent_type_role_verified") is not True
                or (sent and (reply.get("per_item_kinds_verified") is not True
                    or reply.get("per_item_kinds") != [{"index": i, "requested_kind": k, "observed_kind": k}
                                                        for i, k in enumerate(sent)]))))
            or reply.get("kind") != kind or (sent and reply.get("kinds") != sent) or reply.get("created") is not True
            or reply.get("observed_created_count_complete") is not True or reply.get("observed_created_count") != len(names)
            or reply.get("created_track_names") != names or not isinstance(refs, list) or len(refs) != len(names)
            or not all(isinstance(ref, str) and _REF.fullmatch(ref) for ref in refs) or len(set(refs)) != len(refs)):
        declined = reply.get("submitted") is False and not C.executed(reply) and not O.uncertain(reply)
        result.update(failed_request_id=request_id, outcome="not_submitted" if declined else "unknown",
                      error=reply.get("error") or "Cubase did not verify all requested tracks.")
        if not declined:
            result.update(result_unknown=True, do_not_replay=True)
        return result
    if type(reply.get("id")) is int:
        _remember(_CREATED, reply["id"], reply)   # cache only the creation that matched the request
    created = [{"id": f"{project.id}.{ref}", "name": name, "requested_kind": k} for ref, name, k in zip(refs, names, kinds)]
    # The bridge can echo requested names even when it explicitly reports
    # an unreadable one. Do not use that echo as a previous name in cleanup.
    observed = reply.get("recursive_tree_observation") or {}
    # The counter is aggregate, so identify each readable name by its own ref.
    check_names = isinstance(observed, dict) and (
        observed.get("names_not_readable_here") or observed.get("verified") is False
        or observed.get("complete") is False)
    settings = reply.get("requested_channel_settings")
    detached = settings.get("detached_results") if isinstance(settings, dict) else None
    seen = {}
    for row in detached if isinstance(detached, list) else ():
        if isinstance(row, dict) and type(row.get("index")) is int:
            index = row["index"]
            seen[index] = row if index not in seen else None  # two receipts for an index cannot prove its layout
    unread = []
    for i, (track, layout, speaker) in enumerate(zip(created, layouts, speakers)):
        if speaker is not None:
            row = seen.get(i) or {}
            read = (row.get("ref") == refs[i] and row.get("ok") is True and row.get("observed_after_Submit") is True
                    and type(row.get("speaker_arrangement_id")) is int and row["speaker_arrangement_id"] == speaker)
            track["requested_channel_configuration"] = layout
            track["channel_configuration_source"] = "explicit" if tracks[i].channel_configuration else "group_fx_default"
            track["channel_configuration"] = layout.title() if read else "unverified"
            track["channel_configuration_confirmed"] = read
            if not read:
                unread.append((layout, track["requested_kind"]))
        elif track["requested_kind"] == "audio":
            track["channel_configuration_source"] = "host_default"
    for layout, kind_ in dict.fromkeys(unread):
        detail = f"Cubase did not confirm {layout.title()} on every new {kind_} track."
        if kind_ in BUS_KINDS:
            detail += " A Group/FX bus without channels passes no audio."
        result["warning"] = (result.get("warning", "") + " " + detail).strip()
    result["tracks"], result["status"] = created, "applied"
    result["batches"] = [{"request_id": request_id, "track_ids": [t["id"] for t in created],
                          "can_undo": _undo_label(reply, project.pid) is not None}]
    if palette_index is not None:
        from .track_create import _color_at_creation, _finish_creation_color
        _color_at_creation(result, result["batches"][0], created, palette_index, reply)
        _finish_creation_color(result)
    if kind == "mixed":
        result["created_as"] = "one mixed-kind request (one Cubase History entry)"
    # Some compound operations request the full frame. Never hand them placements.
    rows = None if check_names or created_frame is not None else _created_rows458(observed, refs)
    if rows is None:
        try:                                        # as 15: Cubase's own class name per new track; absent when unreadable
            frame, nodes = _rows(lane, project)
            if created_frame is not None:
                created_frame.update(frame)   # midi_compose qualifies the returned ref before colouring it
            if check_names:
                # Same scoped directory checks as set_color. No second read or scan.
                rows = {}
                if (_colour_source(project, frame) and frame.get("two_track_snapshots_stable", True) is True
                        and frame.get("project_id", project.id) == project.id):
                    for node in nodes:
                        key = node.get("event_ref")
                        rows[key] = node if key not in rows else {}
            else:
                rows = {n.get("event_ref"): n for n in nodes}
        except (BridgeError, KeyError, ValueError, TypeError, AttributeError):
            rows = {}
    for track, ref in zip(created, refs):
        node = rows.get(ref) or {}
        if family := node.get("native_class_family"):
            track["native_kind"] = family
        elif track["requested_kind"] in ("chord", "arranger") and reply.get("independent_type_role_verified") is True:
            # W12 validates the actual class for this row and compares it with its specific request.
            track["observed_kind"] = track["requested_kind"]
        if check_names:
            name = node.get("name")
            if (node.get("formal_track_compatible") is True and node.get("name_complete") is True
                    and not node.get("name_truncated") and isinstance(name, str) and name):
                if name != track["name"]:
                    track["requested_name"] = track["name"]
                track.update(name=name, name_verified=True, name_source="project_track_rows")
            else:
                track.update(name_verified=False, name_source="request")
    return result


# ---- colour
def _colour(studio, only, action, *, track=None, tracks=None, scope=None, palette_index=None, checkpoint=None, **_):
    """15's track_organize branch (facade.py), on the same adapter code."""
    from ..adapters.track_ops import read_track_color_palette

    def run(s, lane):
        if action == "read_palette":
            return read_track_color_palette(lane, s.project)
        from .host16_track_view import _native_selection, _refs
        from .host16_reads import SELECTION
        if type(palette_index) is not int or not 0 <= palette_index <= 511:
            raise ValueError("action='set_color' requires palette_index (0..511).")
        if scope == "selection":
            if track is not None or tracks is not None:
                raise ValueError("Use scope='selection' without track or tracks.")
            rows = _native_selection(s) if SELECTION in only.enabled else None
            if not rows or rows.get("selected_set_complete") is not True or not _colour_source(s.project, rows):
                raise BridgeError("Cubase could not identify the current selection. Pass track or tracks.")
            refs = rows["selected_track_refs"]
            if not refs:
                raise ValueError("No selected tracks to colour.")
        else:
            if scope not in (None, "tracks") or (tracks is not None and not isinstance(tracks, (list, tuple))):
                raise ValueError("Use track, tracks or scope='selection' for set_color.")
            names = ([track] if track is not None else []) + list(tracks or ())
            if not names or any(not isinstance(n, str) or not n for n in names):
                raise ValueError("action='set_color' needs track, tracks or scope='selection' and palette_index.")
            rows, _ = _rows(lane, s.project, "coloured")
            if tracks is None:
                ref = studio._resolve_track_id(s.project, rows, track).removeprefix(f"{s.project.id}.")
                return _colour_ref(s, lane, ref, palette_index, checkpoint)
            if not _colour_source(s.project, rows):
                raise BridgeError("Track directory changed before set_color. Nothing was submitted.")
            refs = _refs(studio, s.project, rows, names)
        return _colour_many(s, refs, scope or "tracks", palette_index, checkpoint)
    return _session(studio, only, f"track_organize({action})", run)


def _colour_source(project, reply):
    from .host16_context import _same_source
    from .host16_ladder import _check_scope
    _check_scope(project, reply, project=True)
    return (_same_source(project, reply) and not O.uncertain(reply)
            and not any(reply.get(k) is True for k in ("busy", "active_project_changed", "session_changed"))
            and reply.get("active_project_unchanged", True) is True)


class _ColourItem(_Lane):
    """Per-item evidence. Keep the mutation separate from its native receipt release."""
    mutation = None
    failed_before = False

    def call(self, command, **options):
        setting = command.startswith("set_project_track_color:")
        try:
            result = super().call(command, **options)
        except BridgeError as exc:
            self.failed_before = setting and exc.outcome == "not_submitted"
            raise
        if not options.get("writes"):
            return result
        if setting:
            self.mutation = result
        try:
            same = _colour_source(self.project, result)
        except BridgeError:
            same = False
        mid = result.get("mutation_request_id")
        op = command.partition(":")[0]
        invalid_release = (op == "retain_track_color_edit" and result.get("ok") is True
                           and (result.get("effect_verified") is False or result.get("history_command_called") is True
                                or result.get("unknown_effect_acknowledged") is True))
        if (not same or invalid_release or result.get("operation", op) != op
                or mid is not None and str(mid) != str((self.mutation or {}).get("id"))):
            self.turn.hold(op, result)
            raise BridgeError("Track colour receipt or project changed. Inspect before continuing.",
                              outcome="unknown", request_id=result.get("id"))
        return result


def _colour_many(s, refs, scope, index, checkpoint):
    from .cooperation import current
    from .mailbox import ModalDialogUp
    from .prewrite_refusals import PreWriteRefusal
    project = s.project
    ids = [f"{project.id}.{ref}" for ref in refs]
    results = []
    out = dict(project_id=project.id, scope=scope, palette_index=index, requested_count=len(refs),
               results=results, applied_count=0, no_change_count=0)
    for i, ref in enumerate(refs):
        lane = _ColourItem(s)
        co = current()
        try:
            if s.project.id != project.id or co and (co.project_id and co.project_id != project.id
                    or co.takeover and not co.transport_taken or co.unknown or co.receipt_pending or co.modal_open):
                raise BridgeError("The user, project or earlier operation took precedence. This track was not submitted.")
            row = _colour_ref(s, lane, ref, index, checkpoint)
        except (PreWriteRefusal, ModalDialogUp, BridgeError, OSError, ValueError, KeyError, TypeError) as exc:
            row = dict(status="incomplete", error=str(exc))
            if getattr(exc, "request_id", None) is not None:
                row["request_id"] = str(exc.request_id)
            lane.failed_before = lane.mutation is None and (isinstance(exc, PreWriteRefusal)
                                                          or getattr(exc, "outcome", None) == "not_submitted")
        row.update(project_id=project.id, track_id=ids[i], palette_index=index)
        results.append(row)
        edit = lane.mutation or {}
        if "children_colored" in edit:
            row["children_colored"] = edit["children_colored"]
        # W12 returns this frame for a change, a recording take and an unchanged value.
        # A successful release alone never proves the track or its index.
        after, before = row.get("after"), edit.get("before")
        applied = row.get("status") == "applied"
        if (row.get("status") in ("applied", "no_change") and s.turn.uncertain_write is None
                and edit.get("submit_count", int(applied)) == int(applied)
                and edit.get("project_touched", applied) is applied
                and not (applied and (edit.get("executed") is False or edit.get("writes_performed") == 0))
                and not (not applied and edit.get("writes_performed"))
                and s.turn.pending_receipt is None and isinstance(after, dict)
                and after.get("track_ref") == ref and after.get("index_available") is True
                and type(after.get("palette_index")) is int and after["palette_index"] == index
                and (before is None or isinstance(before, dict) and before.get("track_ref", ref) == ref)):
            out[row["status"] + "_count"] += 1
            continue
        row.update(status="incomplete")
        reason = row.setdefault("error", "Track colour readback did not confirm the requested target or index.")
        if lane.failed_before:
            row["outcome"] = "not_submitted"
        elif row.get("unverified_edit_undone"):
            row["outcome"] = "undone"
        elif row.get("outcome") != "not_applied" and (not edit or C.executed(edit) or O.uncertain(edit)
                                                   or s.turn.uncertain_write is not None):
            row.update(result_unknown=True, do_not_replay=True)
            out.update(result_unknown=True, do_not_replay=True)
        if out["applied_count"]:
            out.update(do_not_replay=True, automatic_retry_allowed=False)
        out.update(status="incomplete", failed_index=i, failed_track_id=ids[i],
                   not_attempted_track_ids=ids[i+1:], error=f"Track {ids[i]}: {reason}")
        return out
    return dict(out, status="applied" if out["applied_count"] else "no_change")


def _colour_ref(s, lane, ref, palette_index, checkpoint, *, palette_hint=True):
    """The callers resolve a current track in the same bound session before entering here."""
    from ..adapters.track_ops import read_track_color_palette, set_track_color
    from . import transaction as txn
    from .host16_receipts import unsettled
    from .prewrite_refusals import PreWriteRefusal

    try:
        out = set_track_color(lane, s.project, ref, palette_index, checkpoint)
        if lane.last.get("undo_bracket") and lane.last.get("receipt_kept") is False:    # a take runs: there is no receipt to settle
            s.turn.pending_receipt = None
            if txn.take_applied(lane.last):
                out = {k: v for k, v in out.items() if k != "error"} | {"status": "applied", "recording": True, "note": txn.TAKE_NOTE}
            return out
        # Unverified: 15's code has just undone it (_Lane.call). A receipt that is still open is named.
        receipt = s.turn.pending_receipt
        if receipt is None and lane.undone:
            out["unverified_edit_undone"] = True
        return out if receipt is None else unsettled(receipt, out)
    except PreWriteRefusal as exc:
        if not palette_hint or exc.code != "track_color_palette_index_out_of_range":
            raise
        try:
            count = read_track_color_palette(lane, s.project)["choice_count"]
        except (BridgeError, KeyError, TypeError, AttributeError):
            count = 0
        if count and palette_index >= count:
            raise PreWriteRefusal(exc.operation, exc.code, f"This project has {count} colours. Use palette_index 0..{count-1}.",
                                  exc.request_id, exc.reply) from exc
        raise


# ---- delete
def _rows(lane, project, done="deleted"):
    rows = lane.call(f"{TRACK_ROWS}:{project.wire}")
    if rows.get("ok") is not True or rows["formal_track_traversal_complete"] is not True:
        raise BridgeError(f"Cubase could not verify the project's current track tree. Nothing was {done}.", outcome="not_submitted")
    return rows, [n for n in rows["tree"] if isinstance(n, dict)]


def _kinds(tree) -> dict[str, str]:
    return {ref: tdel.FAMILY_KIND.get(n.get("native_class_family") or "")
            or _CLASS_KIND.get(str(n.get("native_class_rva") or ""), "other") for ref, n in tdel.track_nodes(tree).items()}


def _listed_kinds16(nodes, kinds, *, removal=None):
    """Public labels, never a planner or a deletion permission. Do not overrule the host."""
    from .host16_reads import _SPECIAL_TRACKS16, _LAYER_MIDI16
    labels = dict(kinds)
    actual = {}
    for row in removal or ():
        ref = row.get("event_ref") if isinstance(row, dict) else None
        if isinstance(ref, str):
            actual[ref] = row.get("class_rva") if ref not in actual and row.get("formal_track_compatible") is True else None
    for ref, node in nodes.items():
        if kinds.get(ref) != "other":
            continue
        rva = str(node.get("native_class_rva") or "")
        if rva not in _SPECIAL_TRACKS16 or removal is not None and actual.get(ref) != rva:
            continue
        name, kind = _SPECIAL_TRACKS16[rva]
        family = node.get("native_class_family")
        if family and (not isinstance(family,str) or _LAYER_MIDI16.get(family) != (name,kind)
                       or node.get("native_concrete_class") != name):
            continue
        if node.get("native_concrete_class") in (None, "", name):
            labels[ref] = kind
    return labels


def _contents(studio, project_id, refs, kinds, *, cleanup=None, observations=None):
    """What 15 counts as content beyond the track tree, for the tracks that have a mixer channel. The last value lists the
    tracks whose content could not be read."""
    inserts, instruments, automation, unread = {}, {}, {}, []
    for ref in refs:
        kind, track = kinds[ref], f"{project_id}.{ref}"
        # Keep measured points even if a later key cannot be observed. No
        # second inventory, no retry and no assumption about a missing lane.
        measured = {} if kind == "channel" else dict.fromkeys(("volume", "pan", "mute"))
        evidence = {"track_id": track, "channel_id": None, "inserts_complete": None,
                    "automation_points_by_key": measured}
        if observations is not None:
            observations[track] = evidence
        try:
            owner = sound_outcome.cleanup_owner16()
            # Read by the exact track we may remove, even if the new track was
            # renamed or a different channel now has its original display name.
            channel = track
            if owner and kind == "instrument":
                # The Kontakt Live view may delegate tracks_delete to Studio.
                # Keep the same independently verified slot-only interpretation
                # for that path too. kind="both" never probes a second source.
                from .host16_instrument_state import preset_slots
                slots = preset_slots(studio, None, channel=channel, kind="both")
            else:
                slots = studio.plugins_read_slots(channel=channel, kind="both" if kind == "instrument" else "inserts")
            rows = [r for r in slots["inserts"]["channels"]]
            if len(rows) != 1:
                raise ValueError("channel")
            resolved = rows[0].get("channel_id")
            evidence["channel_id"] = resolved
            if owner and (owner.track_id != track or rows[0].get("complete") is not True
                          or slots["inserts"].get("complete") is not True or not resolved
                          or slots["inserts"].get("project_id") != project_id
                          or owner.channel_id and resolved != owner.channel_id):
                raise ValueError("unconfirmed Insert inventory for the temporary track")
            if kind in ("drum", "sampler"):
                rack = rows[0]
                inserts[track] = [x for x in rack["slots"] if x.get("state") == "occupied"]
                if (any(x.get("state") not in ("empty", "occupied") for x in rack["slots"])
                        or rack.get("complete") is False and not (rack.get("rack_status") == "occupancy_only"
                                                                   and rack["slots"])):
                    unread.append(track)
            else:
                inserts[track] = [x for x in rows[0]["slots"] if x.get("state") != "empty"]
            evidence["inserts_complete"] = track not in unread
            if kind == "instrument":
                found = [x for r in slots["instruments"]["channels"] for x in r["slots"]] if "channels" in slots.get(
                    "instruments", {}) else slots["instruments"]["slots"]
                if owner and (len(found) != 1 or slots["instruments"].get("complete") is not True
                              or slots["instruments"].get("project_id") != project_id
                              or found[0].get("channel_id") != resolved or found[0].get("state") not in ("empty", "loaded")):
                    raise ValueError("ambiguous instrument slot")
                if owner and cleanup is not None:
                    cleanup["channel"] = resolved
                    cleanup["slot"] = found[0]
                loaded = [x for x in found if x.get("state") != "empty"]
                if loaded:
                    instruments[track] = loaded[0]
            points = 0
            if kind != "channel":       # 16 also resolves the two layer types by track ID
                for key in measured:
                    lane = studio.automation_read(target="channel_lane", channel=channel, parameter_key=key)
                    if lane.get("lane_present") is False:
                        measured[key] = 0
                        continue
                    if lane.get("lane_present") is not True or lane.get("points_complete") is not True:
                        raise ValueError("points")      # an unread lane is not an empty one
                    measured[key] = len(lane["points"])
                    points += measured[key]
                    automation[track] = points
            automation[track] = points if kind != "channel" else "not_readable"
        except (BridgeError, ValueError, KeyError, TypeError, IndexError):
            if track not in unread:
                unread.append(track)
        except AttributeError:
            if not owner:
                raise
            unread.append(track)
    return inserts, instruments, automation, unread


def _routing(studio, skip, only_ids=None):
    """15's _delete_routing: output and sends of the channels that stay. A send that is switched off is not looked up."""
    out = {}
    for ch in studio.mixer_read(fields=["role", "sends"])["channels"]:
        if (ch["id"] in skip or only_ids is not None and ch["id"] not in only_ids
                or ch.get("role") not in ("AudioChannel", "Synth", "SamplerChannel", "GroupChannel", "FxChannel")):
            continue

        def name(route, **kw):
            return (studio.routing_read(ch["id"], route, prepare_choices=False, **kw).get("current") or {}).get("name")
        sends = [{"slot": s["send_number"] - 1, "destination": name("send", send_number=s["send_number"]), "enabled": True}
                 for s in (ch.get("sends") or {}).get("slots") or [] if s.get("enabled") is True]
        out[ch["id"]] = {"name": ch.get("name"), "output": name("output"), "sends": sends}
    return out


def _rerouted(studio, pid, gone, names, before=None):
    """What goes to a deleted Group/FX channel. before=None: the channels that use one; else 15's routing_changes rows.
    None: not readable, which does not stop the deletion."""
    try:
        if before is None:
            found = _routing(studio, {f"{pid}.{r}" for r in gone})
            return {k: v for k, v in found.items() if v["output"] in names or any(s["destination"] in names for s in v["sends"])}
        now = _routing(studio, set(), before) if before else {}
        return [{"channel_id": k, "name": v["name"], "output_before": v["output"], "output_after": now.get(k, {}).get("output"),
                 "sends_before": v["sends"], "sends_after": now.get(k, {}).get("sends")} for k, v in before.items()]
    except (BridgeError, ValueError, KeyError, TypeError, AttributeError):
        return None


def _cleanup_identity(project_id, owner, proof):
    """Only a failed sound's own temporary Instrument track names an expected channel and slot."""
    channel, slot = proof.get("channel"), proof.get("slot") or {}
    if not isinstance(channel, str) or not channel.startswith(project_id + ".") or slot.get("channel_id") != channel:
        return None
    native = channel[len(project_id) + 1:]
    if (not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}-[1-9][0-9]{0,9}", native)
            or int(native.partition("-")[2]) > 0xffffffff or owner.channel_id and owner.channel_id != channel):
        return None
    observation = slot.get("slot_observation")
    state = "empty" if owner.plugin_id is None else "loaded"
    if slot.get("observed_state", state) != state:
        return None
    if observation is not None:
        if (not isinstance(observation, dict) or observation.get("slot_binding_verified") is not True
                or observation.get("plugin_kind") != "instrument"
                or observation.get("slot_is_empty") is not (owner.plugin_id is None)):
            return None
        if owner.plugin_id is None:
            if (observation.get("same_instance_verified") is not False
                    or observation.get("controller_bound") is not False
                    or any(observation.get(key) is not None for key in
                           ("class_id", "current_uid", "node_identity_token", "controller_identity_token"))):
                return None
        else:
            # An independently repeated token must not contradict plugin_id,
            # which sound_outcome.instance would otherwise prefer.
            confirmed = sound_outcome.instance({"channel_id": channel, "slot_observation": observation})
            if (confirmed != owner.plugin_id or observation.get("class_id") != slot.get("class_id")):
                return None
    if owner.plugin_id is None:
        if slot.get("state") != "empty" or sound_outcome.instance(slot) or slot.get("class_id"):
            return None
        return native + ".0.0.0"
    expected = owner.plugin_id
    prefix = channel + ".instrument.0."
    if (slot.get("state") != "loaded" or sound_outcome.instance(slot) != expected
            or not isinstance(expected, str) or not expected.startswith(prefix)):
        return None
    pair = expected[len(prefix):]
    cid = slot.get("class_id")
    if (not re.fullmatch(r"[0-9a-fA-F]{1,16}\.[0-9a-fA-F]{1,16}", pair)
            or not isinstance(cid, str) or not re.fullmatch("[0-9a-fA-F]{32}", cid) or not int(cid, 16)
            or owner.class_id and str(owner.class_id).upper() != cid.upper()):
        return None
    node, controller = (int(x, 16) for x in pair.split("."))
    if not node or not controller:
        return None
    return f"{native}.{node:x}.{controller:x}.{cid.upper()}"


def _rename_conflict(expected, node, request, stage):
    """Only a positive conflict on our own temporary track changes the deletion decision."""
    actual = node.get("name")
    if (not expected or not isinstance(actual, str) or node.get("name_complete", True) is False
            or node.get("name_truncated") is True or expected == actual):
        return None
    return {"status": "refused", "submitted": False, "outcome": "not_submitted",
            "preflight": "temporary_track_renamed", "stage": stage, "request_id": str(request),
            "created_name": expected, "current_name": actual, "do_not_replay": True,
            "automatic_retry_allowed": False,
            "error": "The temporary instrument track was renamed. The track and instrument were kept."}


def _delete(studio, only, tracks, *, content_policy="refuse_contents", checkpoint=None):
    if not tracks:
        raise ValueError("Provide at least one track ID/name to delete.")

    def first(s, lane):
        rows, tree = _rows(lane, s.project)
        return s.project.id, rows, tree, list(dict.fromkeys(studio._removal_refs(s.project, rows, tracks)))
    pid, rows, tree, targets = _session(studio, only, "tracks_delete", first)
    kinds, scope = _kinds(tree), tdel.scope_refs(tree, targets)
    inserts, instruments, automation, unread = ({}, {}, {}, [])
    owner = sound_outcome.cleanup_owner16()
    cleanup = {} if owner else None
    created_name = getattr(owner, "created_name", None)
    if (created_name and content_policy == "refuse_contents" and len(targets) == 1
            and owner.track_id == f"{pid}.{targets[0]}"):
        node = tdel.track_nodes(tree).get(targets[0], {})
        if conflict := _rename_conflict(created_name, node, rows.get("id"), "initial_tree"):
            return {"project_id": pid, "content_policy": content_policy, **conflict}
    directory = tdel.track_nodes(tree)
    labels = _listed_kinds16(directory, kinds)
    # _rows already checked the one-to-one class and path evidence. Use that
    # same snapshot; neither the name nor the absence of children proves empty.
    value_paths = {tuple(g["event_path"]): g["container_class"]
                   for g in rows.get("children_unavailable") or [] if isinstance(g, dict)
                   and g.get("container_class") in (".?AVMTransposeTrackNode@Steinberg@@",
                                                    ".?AVMChordTrackNode@Steinberg@@")}
    missing_values = []
    markers, untyped, observations = {}, {}, {}
    if content_policy == "refuse_contents":        # only this answer depends on them
        opaque_paths = None
        for node in tree:
            ref, child = node.get("parent_event_ref"), node.get("event_ref")
            if ref not in scope or node.get("formal_track_compatible") is not False or not isinstance(child, str):
                continue
            if labels.get(ref) == "marker":
                markers[ref] = markers.get(ref, 0) + 1
            elif labels.get(ref) in ("drum", "sampler", "arranger", "transpose", "chord", "video") and not tdel._content_kind(node):
                untyped.setdefault(ref, []).append(child)
            elif labels.get(ref) in ("midi", "audio", "instrument") and not tdel._content_kind(node):
                # Direct element-list rows only. A missing payload, unwalked
                # parent or an opaque track slot does not witness an event.
                parent = directory[ref]
                path, up = node.get("event_path"), parent.get("event_path")
                if (parent.get("iterator_observed") is not True or not isinstance(up, list) or not up
                        or not isinstance(path, list) or path[:-1] != up or not all(type(i) is int and i >= 0 for i in path)):
                    continue
                if opaque_paths is None:
                    opaque_paths = {tuple(p) for c in rows.get("native_classes") or [] if isinstance(c, dict)
                                    and c.get("opaque") is True and isinstance((p := c.get("event_path")), list)
                                    and all(type(i) is int and i >= 0 for i in p)}
                if tuple(path) in opaque_paths:
                    untyped.setdefault(ref, []).append(child)
        channels = [r for r in kinds if r in scope and labels[r] in ("audio", "instrument", "channel", "drum", "sampler")]
        inserts, instruments, automation, unread = _contents(studio, pid, channels, labels, cleanup=cleanup,
                                                             observations=observations)
    shown = {r: "other" if k == "channel" else k for r, k in kinds.items()}    # the bridge decides which channels may go
    p = tdel.plan(tree, shown, targets, channel_of={r: {"id": f"{pid}.{r}"} for r in scope}, inserts=inserts,
                  instruments=instruments, automation=automation, markers=markers)
    if p["refusals"]:
        raise ValueError("Nothing was deleted or selected. " + "; ".join(p["refusals"]) + ".")
    for report in p["reports"]:
        for row in (report, *report["child_tracks"]):
            ref = row["track_id"]
            if value_paths and (container := value_paths.get(tuple(directory[ref].get("event_path") or []))):
                row.update(value_container=container, value_event_count=None, value_contents="not_read")
                if content_policy == "refuse_contents":
                    missing_values.append(f"{pid}.{ref}")
                    if not report["has_content"]:
                        report["has_content"] = None
            if content_policy == "refuse_contents" and labels.get(ref) in ("arranger", "transpose", "video", "chord"):
                # No mixer automation observation on these special tracks.
                report["automation_points_complete"] = False
                if not report["automation_points"]:
                    report["automation_points"] = None
            if ref in untyped:
                row["untyped_event_refs"] = untyped[ref]
                report["has_content"] = True
            if kinds.get(ref) == "other" and labels.get(ref) != "other":
                row["kind"] = labels[ref]
                if row is report:
                    row["kind_label"] = tdel.LABEL.get(labels[ref], labels[ref].capitalize() + " track")
        report["track_id"] = f"{pid}.{report['track_id']}"
        for child in report["child_tracks"]:
            child["track_id"], child["parent_track_id"] = f"{pid}.{child['track_id']}", f"{pid}.{child['parent_track_id']}"
        if content_policy != "refuse_contents":     # not read for this policy: say so instead of "none"
            for key in ("insert_plugins", "instruments", "automation_points", "markers", "has_content"):
                report.pop(key, None)
            report["channel_contents"] = "not_read"
    base = {"project_id": pid, "content_policy": content_policy, "will_delete": p["reports"]}
    if unread:
        incomplete = {tid: observations[tid] for tid in unread}
        base["incomplete_track_ids"] = unread
        base["incomplete_channel_ids"] = [obs["channel_id"] for obs in incomplete.values() if obs["channel_id"]]
        for report in p["reports"]:
            gaps = [incomplete[t["track_id"]] for t in (report, *report["child_tracks"])
                    if t["track_id"] in incomplete]
            if not gaps:
                continue
            report["incomplete_observations"] = gaps
            if any(None in obs["automation_points_by_key"].values() for obs in gaps):
                report["automation_points_complete"] = False
                if not report["automation_points"]:
                    report["automation_points"] = None
            if any(obs["inserts_complete"] is not True for obs in gaps):
                report["insert_plugins_complete"] = False
                if not report["insert_plugins"]:
                    report["insert_plugins"] = None
            if not report["has_content"]:
                report["has_content"] = None
    if missing_values:
        base["incomplete_track_ids"] = [*unread, *missing_values]
    if p["covered_by_ancestor"]:
        base["included_with_parent_folder"] = {f"{pid}.{k}": f"{pid}.{v}" for k, v in p["covered_by_ancestor"].items()}
    # A failed sound load may retire only the one instance that it just
    # installed on its own new track. Keep the full report, and apply the same
    # native refuse_contents policy to everything else. Never clear the instrument.
    policy_view = p
    if owner and content_policy == "refuse_contents":
        track, expected = owner.track_id, owner.plugin_id
        if (len(targets) != 1 or scope != {targets[0]} or track != f"{pid}.{targets[0]}"
                or kinds.get(targets[0]) != "instrument"):
            raise BridgeError("The temporary sound track changed. No track was removed.")
        if expected and not unread:
            current = instruments.get(track) or {}
            if (sound_outcome.instance(current) != expected or
                    owner.class_id and str(current.get("class_id")).casefold() != str(owner.class_id).casefold()):
                raise BridgeError("The temporary instrument changed. No track was removed.")
            base["owned_plugin_id"] = expected
            policy_view = tdel.plan(tree, shown, targets, channel_of={targets[0]: {"id": track}},
                                    inserts=inserts, instruments={}, automation=automation, markers={})
    if untyped:
        include = "include_folder_contents" if p["folder_with_tracks"] else "include_contents"
        return {**base, "status": "refused", "submitted": False, "preflight": "nonempty_target",
                "request_id": str(rows.get("id")), "error": (
                    "The listed track contains event rows whose type could not be decoded. Nothing was deleted. "
                    f"Use content_policy='{include}' to remove a track with those events.")}
    why = tdel.policy_refusal(policy_view, content_policy)
    if why:
        return {**base, "status": "refused", "submitted": False, "preflight": "nonempty_target",
                "request_id": str(rows.get("id")), "error": why}
    if missing_values:
        return {**base, "status": "incomplete", "submitted": False, "preflight": "contents_not_readable",
                "request_id": str(rows.get("id")),
                "error": "The track list is available, but this read does not count transpose or chord values. "
                         "Nothing was selected or deleted. Use content_policy='include_contents' to remove the tracks "
                         "with their contents."}
    if unread:
        return {**base, "status": "incomplete", "submitted": False, "preflight": "contents_not_readable",
                "request_id": str(rows.get("id")),
                "error": "Cubase could not establish that the listed targets are empty. Nothing was selected or deleted. "
                         "Refresh project_overview or use content_policy='include_contents' if the tracks and their "
                         "contents should go."}

    private = {}
    if owner:
        guard = _cleanup_identity(pid, owner, cleanup)
        if not guard or content_policy != "refuse_contents":
            return {**base, "status": "refused", "submitted": False, "preflight": "temporary_owner_unavailable",
                    "error": "The temporary channel or instrument is not fully identified. The track was kept."}
        private = {"temporary": guard}
        if created_name:
            private["created_name"] = created_name

    names = {n.get("name") for r, n in tdel.track_nodes(tree).items() if r in scope and kinds.get(r) == "channel"}
    routed = _rerouted(studio, pid, scope, names) if names else {}

    def remove(s, lane):
        project = s.project
        current, now = _rows(lane, project)
        before = tdel.track_nodes(now)
        if project.id != pid or tdel.scope_refs(now, targets) != scope or not scope <= set(before):   # only what goes; the rest of the project is the user's
            raise BridgeError("The tracks changed while the deletion was prepared. Nothing was deleted. Refresh "
                              "project_overview.", outcome="not_submitted")
        if created_name:
            if conflict := _rename_conflict(created_name, before[targets[0]], current.get("id"), "pre_preview_tree"):
                return {**base, **conflict}
        out = {**base, **_native_remove(lane, project, p["targets"], content_policy, checkpoint, track_scope=scope, **private)}
        native = out.get("native") or {}
        if not out["submitted"]:
            return out
        gone = native.get("removed_refs")
        if out["status"] != "applied":      # removed_refs enumerates what was staged, even when the snapshot was lost
            out.update(removed=None, undo=None, do_not_replay=True)
            return out
        removed_labels = _listed_kinds16(before, kinds, removal=native.get("removal_scope") or [])
        out.update(removed=[{"track_id": f"{pid}.{r}", "name": before[r].get("name"), "kind": removed_labels.get(r, "other")}
                            for r in gone if r in before],
                   verification={"native_effect_verified": native.get("effect_verified") is True, "tree_reread": None,
                                 "history_entries_added": 1 if native.get("one_new_history_top_state1") is True else None,
                                 "mixer_channels": None,
                                 "one_new_history_entry_per_level": native.get("one_new_history_top_state1") is True,
                                 "tempo_map_unchanged": None},
                   routing_changes=None,
                   undo=None)
        if (native.get("one_new_history_top_state1") is True
                and native.get("undo_label") == f"Codex16 remove tracks {project.pid} {out['request_id']}"):
            rid = out["request_id"]
            # Keep only matching namesakes, not the project. Native Undo may assign new track IDs.
            names = {r["name"] for r in out["removed"]}
            survivors = [f"{pid}.{r}" for r, node in before.items() if r not in scope and node.get("name") in names]
            record = {"project_id": pid, "label": native["undo_label"], "removed": [dict(r) for r in out["removed"]],
                      "surviving_namesakes": survivors}
            studio._track_removals[rid] = record       # 15's undo_edit looks here before it reads anything
            _remember(_REMOVED, rid, record)
            out["undo"] = {"tool": "undo_edit", "scope": "track_removal", "request_id": rid,
                           "note": "Undoes exactly this delete through Cubase's history (1 step) and lists the restored tracks; "
                                   "restored tracks may get new IDs."}
        return out
    out = _session(studio, only, "tracks_delete", remove)
    if out.get("submitted") is True and "routing_changes" in out:
        out["routing_changes"] = None if routed is None else _rerouted(studio, pid, scope, names, routed)
        if out["routing_changes"] is None:
            out["routing_note"] = "The routing of the channels that used a deleted Group/FX channel could not be read. routing_read shows it."
    return out


def _going(preview):
    """A project tree contains tracks AND child events; only formal track refs are comparable to track_delete.scope_refs."""
    rows = preview.get("removal_scope")
    if not isinstance(rows, list) or not rows or any(not isinstance(r, dict) or not isinstance(r.get("event_ref"), str)
                                                     or not _REF.fullmatch(r["event_ref"]) for r in rows):
        return None
    refs = sorted(r["event_ref"] for r in rows)
    if len(refs) != len(set(refs)):
        return None
    return refs


def _same_tracks(preview, targets, track_scope):
    ids, rows = preview.get("target_refs"), preview["removal_scope"]
    if (not isinstance(ids, list) or len(ids) != len(targets) or not all(isinstance(r, str) for r in ids)
            or set(ids) != set(targets)):
        return False
    if any("formal_track_compatible" in r for r in rows):
        # Same distinction as inspect_project_track_rows, including opaque descendants.
        return (all(type(r.get("formal_track_compatible")) is bool for r in rows)
                and {r["event_ref"] for r in rows if r["formal_track_compatible"]} == track_scope)
    # Legacy previews do not distinguish opaque descendants from formal tracks. The echoed targets
    # and the native token still bind this request. Never infer a verified formal set from that.
    return None


def _declined(reply):
    return (reply.get("ok") is False and reply.get("submitted") is False and not C.executed(reply)
            and not O.uncertain(reply))


def _retire_import16(studio, only, created, creation_id, checkpoint):
    """After a proved pre-attach refusal, operate only on this call's observed empty Audio track."""
    from .host16_mixer import Mixer

    def leave(reason):
        return {"status": "refused", "submitted": False, "outcome": "not_submitted",
                "preflight": "import_cleanup_unconfirmed", "error": reason + " The new track was kept."}

    if _features(only).get("track_cleanup_audio_v1") is not True:
        return {**leave("This bridge cannot recheck the empty Audio track at commit."), "cleanup_unavailable": True}
    if not creation_id or not creation_id.isdecimal():
        return leave("No creation receipt for this track.")
    # The existing creation ledger is filled only after a matching native create.
    # Do not invent the parent from the requested placement, the UI, or a name.
    native = _CREATED.get(int(creation_id)) or {}
    observed = native.get("recursive_tree_observation") or {}
    rows = observed.get("new_target_placements") if isinstance(observed, dict) else None
    row = rows[0] if isinstance(rows, list) and len(rows) == 1 and isinstance(rows[0], dict) else {}
    pid, _, ref = created["id"].rpartition(".")
    parent = row.get("parent_ref")
    if (not isinstance(parent, str) or not _REF.fullmatch(parent) or row.get("ref") != ref
            or observed.get("complete") is not True or observed.get("verified") is not True
            or observed.get("names_not_readable_here") != 0 or native.get("kind") != "audio"
            or native.get("created_track_refs") != [ref] or native.get("created_track_names") != [created["name"]]):
        return leave("The new track's identity, name or parent was not confirmed at creation.")

    def remove(s, lane):
        if s.project.id != pid:
            return leave("The active project changed.")
        mixer = Mixer(s)
        owner = mixer.native(mixer.resolve(created["id"]))
        if not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}-[1-9][0-9]{0,9}", owner) or int(owner.partition("-")[2]) > 0xffffffff:
            return leave("The new track's mixer channel is not confirmed.")
        # The bridge inspects the actual owner, descendants, all insert slots and
        # every automation lane again before Submit. No second slot/lane survey.
        # Only this creation receipt can identify the original values. Never compare to
        # a stock preset, dB text, or a global MixConsole history entry. No extra RPC.
        if "cleanup_audio_mix" in native:
            from .host16_mixer import _f32
            from .host16_mixer_cells import channel_cell
            mix = native["cleanup_audio_mix"]
            if (not isinstance(mix, dict) or mix.get("request_id") != creation_id
                    or mix.get("track_ref") != ref or not re.fullmatch(r"[1-9][0-9]{0,19}", creation_id)
                    or int(creation_id) > 0xffffffffffffffff):
                return leave("The mix observation does not identify this Audio track creation.")
            rows = [r for r in mixer.frame["channels"] if r.get("track_id") == owner]
            if len(rows) != 1:
                return leave("The Audio track's mixer channel is no longer unique.")
            for key, field in (("volume_raw", "volume_db"), ("pan_raw", "pan_normalized")):
                if key not in mix:
                    continue
                before = mix[key]
                if type(before) not in (int, float) or not 0 <= before <= 1:
                    return leave("The original Audio channel value is invalid.")
                now = channel_cell(rows[0], field).raw
                # A missing cell is not evidence of a change. The native guard checks
                # each originally measured value on preview and again before Submit.
                if now is not None and abs(_f32(_f32(now) - _f32(before))) > _f32(1e-6):
                    return {**leave("The new Audio track's " + key + " changed after creation."),
                            "preflight": "import_mix_changed"}
            owner += "@" + creation_id
        return _native_remove(lane, s.project, [ref], "refuse_contents", checkpoint,
                              track_scope={ref}, temporary=owner, created_name=created["name"], audio_parent=parent)
    return _session(studio, only, "tracks_delete", remove)


def _native_remove(lane, project, targets, policy, checkpoint, *, track_scope=None, temporary=None, created_name=None,
                   audio_parent=None) -> dict:
    """Preview and one removal request (adapters/track_ops.remove_tracks_any without the window and the selection). 15 sends as
    many requests as it needs, so there is no number of tracks to refuse here."""
    wire = f"{project.wire}:hwnd=0:selected={','.join(targets)}"
    tail = f":side_effect_policy=keep_native_behavior:content_policy={policy}"
    out = {"status": "refused", "submitted": False}
    audio = audio_parent is not None
    guard = "cleanup_audio" if audio else "cleanup_instrument"
    feature = "track_cleanup_audio_v1" if audio else "track_cleanup_owner_v1"
    if audio and (not temporary or not created_name):
        return {**out, "preflight": "temporary_owner_unavailable", "error": "The Audio owner is not confirmed."}
    if temporary is not None:
        only = getattr(getattr(lane, "session", None), "only", None)
        if (not temporary or not getattr(only, "status", None)
                or _features(only).get(feature) is not True
                or len(targets) != 1 or track_scope != set(targets) or policy != "refuse_contents"):
            return {**out, "preflight": "temporary_commit_check_unavailable",
                    "error": ("This bridge cannot check the new Audio track at removal. The track was kept." if audio else
                              "This bridge cannot check the temporary instrument at removal. The track was kept.")}
        tail = f":{guard}={temporary}" + tail
    reply: dict = {}
    shown = None
    for attempt in range(1 if temporary is not None else 2):
        prev = lane.call(f"preview_remove_tracks_any:{wire}{tail}")
        out["request_id"] = out["preview_request_id"] = str(prev.get("id"))
        token = prev.get("plan_token")
        if prev.get("ok") is not True or not isinstance(token, str) or not _TOKEN.fullmatch(token):
            error = prev.get("error") or "Cubase refused the removal preview."
            if "removal_reaches_another_Folder_forward_target" in str(error):       # the rule of 15; only its meaning is added
                error = (f"{error}. The target is the group track of a folder or Stack, or a Stack's MIDI track. It goes only together with "
                         "that folder. Nothing was deleted. By hand, Disable Group Channel removes a Stack's group track and also "
                         "deletes its MIDI track with the Parts and layer filters.")
            return {**out, "error": error}
        current = _going(prev)
        if current is None or O.uncertain(prev):
            return {**out, "error": "The removal preview did not identify its scope. Nothing was deleted."}
        if track_scope is not None:
            out["formal_scope_verified"] = _same_tracks(prev, targets, track_scope)
        if temporary is not None and (out.get("formal_scope_verified") is not True or current != list(targets)
                                      or prev.get(guard) != temporary
                                      or prev.get("cleanup_owner_verified") is not True
                                      or prev.get("vanishable_container_refs") != []):
            return {**out, "preflight": "temporary_preview_unconfirmed",
                    "error": ("The preview could not confirm only the new Audio track. It was kept." if audio else
                              "The removal preview did not confirm just the temporary instrument. The track was kept.")}
        if audio:
            item = prev["removal_scope"][0]
            if (item.get("parent_ref") != audio_parent or item.get("name") != created_name
                    or item.get("name_complete") is False or item.get("name_truncated") is True
                    or item.get("track") is not True or item.get("formal_track_compatible") is not True):
                return {**out, "preflight": "import_track_changed",
                        "error": "The new Audio track changed or its name or parent could not be confirmed. It was kept."}
        elif temporary is not None and created_name:
            # The existing preview token binds the name through the final native tree check.
            if conflict := _rename_conflict(created_name, prev["removal_scope"][0], prev.get("id"), "native_preview"):
                return {**out, **conflict}
        if (attempt and current != shown or out.get("formal_scope_verified") is False
                or out.get("formal_scope_verified") is True and prev.get("content_policy") != policy):
            return {**out, "error": "The tracks changed while the deletion was prepared. Nothing was deleted. Refresh project_overview."}
        shown = current
        reply = lane.call(f"remove_tracks_any:{wire}:expected_plan={token}{tail}", writes=True, checkpoint=checkpoint)
        out["request_id"] = str(reply.get("id"))
        if attempt or reply.get("error") != _CONFLICT or not _declined(reply):
            break
    out["native"] = {k: v for k, v in reply.items() if k not in ("id", "pid", "thread", "protocol")}
    if _declined(reply):
        return {**out, "error": reply.get("error") or "Cubase refused the removal."}
    gone = reply.get("removed_refs")
    ok = (reply.get("ok") is True and reply.get("submitted") is True and reply.get("effect_verified") is True
          and reply.get("structural_removal_verified") is not False and not O.uncertain(reply)
          and isinstance(gone, list) and all(isinstance(r, str) and _REF.fullmatch(r) for r in gone)
          and len(set(gone)) == len(gone) and set(track_scope or targets).issubset(gone)
          and (temporary is None or reply.get(guard) == temporary
               and reply.get("cleanup_owner_verified") is True and reply.get("cleanup_commit_checked") is True
               and reply.get("structural_removal_verified") is True and reply.get("linked_copies_checked") is True
               and reply.get("vanished_container_refs") == [] and reply.get("linked_copies_removed_refs") == [])
          and (out.get("formal_scope_verified") is not True or
               (sorted(gone) == shown and reply.get("content_policy") == policy)))
    out.update(submitted=True if reply.get("submitted") is True else None, status="applied" if ok else "unverified")
    if not ok:
        out.update(error=reply.get("error") or "Cubase did not verify which tracks were removed.",
                   do_not_replay=True, outcome="unknown", result_unknown=True)
    return out


# ---- undo
def _undo(studio, only, scope, *, request_id=None, checkpoint=None):
    rid = str(request_id)
    if scope == "track_creation":
        from .track_create import undo_track_creation
        return dict(_session(studio, only, "undo_edit(track_creation)",
                             lambda s, lane: undo_track_creation(lane, s.project, rid, checkpoint), witness=True))
    O.refuse_unknown_id(rid)
    if rid in O.CONSUMED:
        raise BridgeError("That track-removal receipt was already used. Nothing sent.", outcome="not_submitted")
    record = _REMOVED.get(rid)
    if record is None:
        raise ValueError("No tracks_delete with this request_id in this server session. Nothing was undone.")

    def run(s, lane):
        from .host16_writes import _history_state, _undo_result
        if s.project.id != record["project_id"]:
            raise BridgeError("The active project is not the one the tracks were deleted from; switch back first.",
                              outcome="not_submitted")
        s.ladder.stand_ready("execute_16_command", ("Edit", "Undo"))
        history = s.ladder.read_history()
        if (history.get("top") or {}).get("label") != record["label"]:
            raise ValueError("Nothing was undone: Cubase's history moved on after this delete (later edits sit on top). Undo "
                             "those first, or use undo_edit(scope='project_undo') step by step.")
        with O.claim(_REMOVED, rid, record):
            step = _undo_result(s.ladder, "undo", _history_state(history),
                                s.ladder.history_step("Undo", history, checkpoint=checkpoint))
            if step.get("status") != "applied":
                O.retire(_REMOVED, rid, uncertain=step.get("status") == "incomplete")
                return {**step, "scope": "track_removal"}
            O.retire(_REMOVED, rid)
        studio._track_removals.pop(rid, None)
        try:                                    # for the answer: restored tracks may have new IDs
            _, tree = _rows(lane, s.project)
        except BridgeError as exc:
            return {"status": "applied", "scope": "track_removal", "undo_request_id": step.get("request_id"),
                    "restored_tracks": None, "structure_identical": None, "warning": f"The tracks were not listed: {exc}"}
        nodes = tdel.track_nodes(tree)
        kinds, names = _listed_kinds16(nodes, _kinds(tree)), {r["name"] for r in record["removed"]}
        back = [{"track_id": f"{s.project.id}.{ref}", "name": n.get("name"), "kind": kinds.get(ref, "other")}
                for ref, n in nodes.items() if n.get("name") in names]
        # Keep the legacy namesake inventory, mark the existing tracks and give the exact subset separately.
        surviving = set(record.get("surviving_namesakes") or ())
        originals = {r["track_id"]: r for r in record["removed"]}
        confirmed = []
        for row in back:
            candidate = row["track_id"]
            old = originals.get(candidate)
            if candidate in surviving:
                row["restoration_match"] = "already_present"
            elif old and old["name"] == row["name"] and old["kind"] == row["kind"]:
                row["restoration_match"] = "original_id"
                confirmed.append(candidate)
            else:
                row["restoration_match"] = "possible_new_id"
        return {"status": "applied", "scope": "track_removal", "undo_request_id": step.get("request_id"),
                "restored_tracks": back, "restored_track_ids": confirmed, "restored_ids_complete": len(confirmed) == len(originals),
                "restored_tracks_scope": "name_matches_including_survivors", "structure_identical": None}
    return _session(studio, only, "undo_edit(track_removal)", run)
