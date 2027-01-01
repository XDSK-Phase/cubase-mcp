"""synth_patch on a loaded instrument, on Cubase 16.

The jobs are 15's own (cubase_mcp/synth_patch.py and its modules, unchanged). `Live` is the studio they are given: the public tools
are the 16 ones, and the few places where those modules open a session themselves get one that addresses the instrument as 16 does."""
from __future__ import annotations

from contextlib import contextmanager

from . import host16_instrument_state as state
from .host16_session import Mailbox16, Session16, Turn
from .mailbox import BridgeError

STATE_OP = "instrument_preset_state"


def on_track(name, args, kwargs):
    """A synth_patch call with a job on a track: the host must be known before the first job, because offline jobs may come first."""
    if name != "synth_patch":
        return True
    jobs = args[0] if args else kwargs.get("jobs")
    return any(isinstance(j, dict) and "track" in j for j in ([jobs] if isinstance(jobs, dict) else jobs or ()))


def available(only, name, args, kwargs):
    flags = ((getattr(only, "status", None) or {}).get("read_chain") or {}).get("plugin_features")
    return name == "synth_patch" and isinstance(flags, dict) and flags.get(state.FLAG) is True


class LiveSession(Session16):
    _snapshot_instance = None

    _ask_selection312 = False

    def _selected_synth_rows312(self, command):
        from .host import checked
        previous, self._ask_selection312 = self._ask_selection312, True
        try:
            return checked(self, command)
        finally:
            self._ask_selection312 = previous

    def tree(self):
        # 15's synth_patch.project_targets and kontakt_rack._resolve_target_tracks
        # get both identities and current selection from a single track_rows call.
        # A plain 16 TREE lacks the selected set even if its nodes are complete.
        from . import host16_reads as R, host16_project as P
        enabled = getattr(self.only, "enabled", ())
        if self.turn.tool == "synth_patch" and not self._ask_selection312 and R.TREE in enabled:
            # Explicit ID / name / list, or snapshot of a resolved track.
            # Same native tree, without emitRowScope. Never infer a selection.
            from .host16_context import _bound, _missing
            project = self.project
            reply = self.real.call(f"{R.TREE}:{project.wire}", defer=False)
            tree = R.checked_tree(reply, project, self.only)
            if not _bound(project, tree):
                _missing(self, tree)
            return tree
        if self.turn.tool in ("synth_patch", "kontakt_rack"):
            if R.TREE in enabled and P.features(self.only).get("project_row_frame_v1") is True:
                from .host16_context import _selection
                project = self.project
                reply = self.real.call(f"{R.TREE}:{project.wire}:with_selection=1", defer=False)
                tree = R.checked_tree(reply, project, self.only)
                _selection(self, project, tree)
                return tree
            if R.SELECTION in enabled:
                from .host16_track_view import _native_selection
                packet = _native_selection(self)
                if packet is not None:
                    return {**packet, "nodes": packet["tree"]}
                # Old protocols with only a selection list cannot bind that list to
                # another frame. Use the old tree for explicitly named tracks only.
        return super().tree()

    def _capture_to_new_snapshot(self, project, track_ref, archive, path, *, checkpoint=None):
        from .host16_presets import _publish_snapshot
        return _publish_snapshot(self, project, track_ref, archive, path, checkpoint, generated=True)

    def _scope_rack_capture(self, plugin_id):
        self._snapshot_instance = plugin_id

    def _capture_scope(self, native):
        if self._snapshot_instance is None:
            return ""
        owner, error = state.owner_for(self, f"{self.project.id}.{native}", native, self._snapshot_instance)
        if error:
            raise BridgeError(error.get("error") or "The instrument changed before capture.", outcome="not_submitted")
        return owner

    def call(self, command, *, writes=False, checkpoint=None, **more):
        head, mark, tail = command.partition(":track_ref=")
        if not mark or command.partition(":")[0] != STATE_OP:
            return super().call(command, writes=writes, checkpoint=checkpoint, **more)
        ref, _, rest = tail.partition(":")
        native = self.channel_of(ref)
        owner = self._capture_scope(native) if head.startswith(STATE_OP + ":action=capture:") else ""
        return self.native(f"{head}:track_id={native}:{owner}{rest}", writes=writes, checkpoint=checkpoint)

    def channel_of(self, ref):
        from .host16_mixer import Mixer
        known = self.__dict__.setdefault("_channels_of_tracks", {})
        if ref not in known:
            mixer = Mixer(self)
            known[ref] = mixer.native(mixer.resolve(f"{self.project.id}.{ref}"))
        return known[ref]


class EmptySlotSession(LiveSession):
    def native(self, command, *, writes=False, checkpoint=None):
        if writes and ":replace=1" in command:      # 15: require_empty (synth_wire_apply._load); the user's effect is never replaced
            raise BridgeError("The insert slot was filled in the meantime. Nothing was loaded.", outcome="not_submitted")
        return super().native(command, writes=writes, checkpoint=checkpoint)


class LiveMailbox(Mailbox16):
    kind = LiveSession
    _snapshot_instance = None

    @contextmanager
    def session(self):
        with super().session() as s:
            s.__class__ = self.kind
            s._snapshot_instance = self._snapshot_instance
            yield s


class EmptySlotMailbox(LiveMailbox):
    kind = EmptySlotSession


class Live:
    _snapshot_instance = None

    def _synth_page317(self, pid, job, items, receipt):
        """Only the C16 scoped reader understands id:. No title guessing."""
        from .host16_instrument_values import enabled
        if (not items or self._snapshot_instance != pid or not enabled(self._only)
                or any(k in job for k in ("query", "offset", "limit", "include_hidden", "options"))
                or receipt.get("status") not in ("applied", "no_change")
                or receipt.get("plugin_id", pid) != pid):
            return
        rows = receipt.get("parameters") or receipt.get("changes") or []
        from ..facade import _parameter_ref
        resolved = {r["name"]: r.get("parameter_id") for r in receipt.get("parameter_names_resolved") or ()
                    if isinstance(r, dict) and isinstance(r.get("name"), str)}
        ids = []
        for index, item in enumerate(items):
            key = _parameter_ref(item.parameter_id)
            if isinstance(key, str):
                # A normalized batch can collapse several aliases of one ID.
                # Use the actual writer resolution, never a shorter page by index.
                if key in resolved:
                    key = resolved[key]
                elif len(rows) == len(items) and isinstance(rows[index], dict):
                    key = rows[index].get("parameter_id")
                else:
                    return
            if type(key) is not int or not 0 <= key <= 0xffffffff:
                return
            ids.append(key)
        ordered = list(dict.fromkeys(ids))
        return dict(query="id:" + ",".join(map(str, ordered)), include_hidden=True,
                    limit=min(200, len(ordered)))

    def _scope_synth_job(self, plugin_id):
        bound = Live(self._studio, self._only)
        bound._snapshot_instance = plugin_id
        return bound

    def __init__(self, studio, only):
        self._studio, self._only = studio, only

    def __getattr__(self, name):
        if name in ("_studio", "_only", "_plugin_automation_rw"):      # without the last one the synth modules read lanes through automation_read
            raise AttributeError(name)
        return getattr(self._studio, name)

    @property
    def mailbox(self):
        box = LiveMailbox(self._studio.mailbox, self._only, Turn("synth_patch"))
        box._snapshot_instance = self._snapshot_instance
        return box

    def _on_session(self, call, kind=LiveMailbox):
        turn = Turn("synth_patch")
        with kind(self._studio.mailbox, self._only, turn).session() as s:
            return turn.finish(call(s))

    # ---- the sound itself
    def instrument_preset_load(self, track=None, preset_path=None, *, action="load", name=None, checkpoint=None, **more):
        if action == "save_snapshot" and preset_path is None:
            return save_snapshot(self, track, name, checkpoint)
        return self._studio.instrument_preset_load(track, preset_path, action=action, name=name, checkpoint=checkpoint, **more)

    def _instrument_preset_file_load(self, track, preset_path, *, checkpoint=None, expected_state=None, **_):
        target = self._snapshot_instance or (expected_state or {}).get("kontakt_plugin_id")
        # Like the direct file loader, do not reuse a search after a state change.
        from .host16_plugin_editor import retire_for_state313
        retire_for_state313(self._studio)
        return self._on_session(lambda s: state.run(s, track, preset_path, checkpoint, expected_state=expected_state,
                                                    expected_instance=target, _rack_studio=self._studio))

    # ---- automation of the instrument (reads)
    def automation_read(self, target, *, plugin_id=None, parameter_id=None, **more):
        from .mailbox import ModalDialogUp
        try:
            return self._studio.automation_read(target, plugin_id=plugin_id, parameter_id=parameter_id, **more)
        except ModalDialogUp:
            raise
        except BridgeError as exc:
            if target != "plugin_parameter":
                raise
            from .host16_return_lanes import _read_error
            _read_error(exc)
            if parameter_id is None:      # "not listable" is an answer for the comparison (lane_inventory_incomplete), not a reason to refuse the sound
                return dict(plugin_id=plugin_id, automated_parameters=[], lanes_not_checkable=1, automation_read_write=None, note=str(exc))
            rows, _ = self._stored_lanes16(plugin_id, [parameter_id])      # a parameter Serum has just unassigned: the stored curve still counts
            row = rows.get(parameter_id)
            if row is None:
                raise
            return dict(plugin_id=plugin_id, parameter_id=parameter_id, owner_frame=row)

    def _synth_inventory312(self, pid, cp, exposed_ids, public_ids):
        """D202 uses the original stored frame, not an SDK lookup per point.

        One fresh scope per side of the edit. The instrument and controller
        are pinned by the inventory, then by the owner of each actual lane.
        Empty lanes and inactive controls cost no point request. No cached
        inventory, transport command, formatter trial or property setter.
        """
        from ..facade import _PLUGIN_ID_RE
        from .. import synth_verify
        from . import batch_scope, host16_instrument_lane as lanes, host16_return_lanes as ret
        from .host16_session import FIRST_PLUGIN_KEY
        parsed = _PLUGIN_ID_RE.fullmatch(pid or "")
        if (not parsed or parsed["kind"] != "instrument" or public_ids
                or not lanes.enabled(self._only, lane=True) or lanes.R.LANE not in self._only.enabled
                or not (lanes.enabled(self._only) or
                        (self._only.status["read_chain"]["plugin_features"].get("instrument") is True))):
            return NotImplemented  # older lane-only modes retain their original public form

        def inventory(session):
            if cp:
                cp()
            try:
                head = ret._read(session, pid, None)
            except BridgeError as exc:
                # A known inventory limitation stays an advisory. Never reissue
                # an interrupted/ambiguous call or switch to another instrument.
                return dict(automated_parameters=[], lanes_not_checkable=1, automation_read_write=None,
                            note=ret._read_error(exc))
            s = ret._Reader(session, pid)
            ref = head["track_ref"]
            head["automation_read_write"] = (lanes._switches(s, head, ret._read_error) if ref else
                {**lanes.R.automation_ids(None, parsed["ch"]), "read": None, "write": None,
                 "note": "No lane, so no track was looked up. mixer_read shows Read/Write of the channel."})
            refs = {entry["parameter_id"]: entry.pop("lane_ref") for entry in head["automated_parameters"]}

            last_request = int(head["request_ids"][-1])

            def points(key):
                nonlocal last_request
                try:
                    raw, present = lanes._lookup(s, parsed, FIRST_PLUGIN_KEY + key)
                except BridgeError as exc:
                    raise ValueError(ret._read_error(exc)) from exc
                if raw["id"] <= last_request:
                    raise ValueError("The point frame predates the current inventory or point request.")
                last_request = raw["id"]
                if (not present or raw.get("track_ref") != ref or raw.get("lane_ref") != refs[key]
                        or not lanes._curve(raw.get("native_parameter_evidence") or {})
                        or not lanes._matches(raw["native_parameter_evidence"], native_key=FIRST_PLUGIN_KEY + key,
                                              owner_field_is_device=True, raw_only=True)
                        or not lanes._token(raw.get("frame")) or raw.get("points_complete") is not True
                        or raw.get("points_error") or raw.get("points_incomplete_reason") or raw.get("reply_truncated")
                        or not isinstance(raw.get("points"), list)):
                    raise ValueError("The stored automation curve changed or is incomplete.")
                points = raw["points"]
                seen = set()
                for p in points:
                    if (not isinstance(p, dict) or not lanes._token(p.get("point_id")) or p["point_id"] in seen
                            or not lanes.R._num(p.get("context_scalar_time"))
                            or not lanes.R._num(p.get("native_raw_value"))):
                        raise ValueError("No complete stored automation point frame for this parameter.")
                    shape = p.get("shape_xyw")
                    if (not isinstance(shape, list) or len(shape) != 3 or not all(map(lanes.R._num, shape))):
                        raise ValueError("Incomplete native point geometry.")
                    # The native emitter verifies property contents only for a null store.
                    # Two identical opaque tokens cannot witness the data behind them.
                    if (p.get("generic_property_store_token") != "0"
                            or p.get("generic_property_contents_verified") is not True):
                        raise ValueError("The stored point properties cannot be compared.")
                    seen.add(p["point_id"])
                # Use the same native witness as _stored_lanes16, never a
                # normalized value estimate. Hidden-slot reconciliation uses it too.
                proof = dict(status="written" if points else "empty", point_count=len(points),
                             owner_lane=raw["lane_ref"], owner_frame_sha256=synth_verify.digest([raw["lane_ref"], points]))
                native = raw["native_parameter_evidence"]
                proof["point_sha256"] = synth_verify.digest(points)
                proof["native_binding"] = dict(track_ref=ref, **{k: native[k] for k in lanes._SAME})
                return dict(plugin_id=pid, parameter_id=key, owner_frame=proof)

            return synth_verify._inventory(head, pid, cp, points, exposed_ids=exposed_ids)
        with batch_scope.fresh_reads():
            return self._on_session(inventory)

    def _synth_priority312(self, pid, targets, checkpoint):
        """An advisory only, no point frame, editor, R/W or SDK writes."""
        from ..facade import _PLUGIN_ID_RE
        from . import host16_instrument_lane as lanes, host16_return_lanes as ret
        from .host16_session import FIRST_PLUGIN_KEY
        parsed = _PLUGIN_ID_RE.fullmatch(pid or "")
        if (not parsed or parsed["kind"] != "instrument" or not lanes.enabled(self._only, lane=True)
                or lanes.R.LANE not in self._only.enabled):
            return NotImplemented
        with self.mailbox.session() as s:
            if checkpoint:
                checkpoint()
            if not parsed["ch"].startswith(s.project.id + "."):
                raise RuntimeError("The active project changed before reading the instrument automation.")
            try:
                reply, present = lanes._lookup(s, parsed, "all")
            except BridgeError as exc:
                ret._read_error(exc)
                return {}, None  # no evidence, like the existing "unknown" per-ID answer
            rows = reply.get("lanes")
            if not present or not isinstance(rows, list) or reply.get("reply_truncated"):
                return {}, None
            # ownerListing reports a count only for a finished point chain.
            # Never infer a missing assignment or request a create=true lookup.
            found, invalid = {}, set()
            for q in rows:
                key = q.get("parameter_id") if isinstance(q, dict) else None
                if not lanes._uint(key) or key not in targets:
                    continue
                if (key in found or q.get("native_key") != FIRST_PLUGIN_KEY + key
                        or not lanes._token(q.get("lane_ref")) or q.get("points_error")
                        or not lanes._uint(q.get("point_count"))):
                    invalid.add(key)
                    continue
                found[key] = {"point_count": q["point_count"]}
            positive = {k: v for k, v in found.items() if k not in invalid and v["point_count"]}
            if not positive:
                return {}, None
            if checkpoint:
                checkpoint()
            return positive, lanes._switches(s, reply, ret._read_error)

    def _stored_lanes16(self, plugin_id, keys, checkpoint=None, need_rw=False):
        """15's synth_owner.read: what is stored on these parameters of this instance, also on hidden ones. (rows, Read/Write)"""
        from .. import facade as F
        from ..synth_verify import digest
        from .host16_return_lanes import _read_error
        from . import host16_instrument_lane as lanes
        from .host16_instrument_values import enabled
        from .host16_session import FIRST_PLUGIN_KEY
        parsed = F._PLUGIN_ID_RE.fullmatch(plugin_id or "")
        if parsed is None or not keys or not enabled(self._only, lane=True):
            return {}, None

        def read(s):
            rows, switches = {}, None
            for key in sorted(set(keys)):
                if checkpoint:
                    checkpoint()
                row = dict(parameter_id=key, status="unknown", point_count=None)
                try:
                    reply, present = lanes._lookup(s, parsed, FIRST_PLUGIN_KEY + key)
                except BridgeError as exc:
                    rows[key] = dict(row, reason=_read_error(exc))      # as 15's owner_unverified row
                    continue
                row["request_id"] = str(reply["id"])
                points = reply.get("points")
                if not present:
                    row.update(status="absent", point_count=0)
                elif reply.get("points_complete") is True and isinstance(points, list):
                    row.update(status="written" if points else "empty", point_count=len(points), lane_canonical=reply.get("lane_ref"),
                               owner_frame_sha256=digest([reply.get("lane_ref"), points]))
                else:
                    row.update(status="existing_unknown", reason="point_frame_unavailable")
                rows[key] = row
                if need_rw and present and switches is None:
                    switches = lanes._switches(s, reply, _read_error)
                    if switches.get("read") is False:
                        return {}, switches
            return rows, switches
        turn = Turn("synth_patch")
        with LiveMailbox(self._studio.mailbox, self._only, turn).session() as s:
            return read(s)

    # ---- Snap Heap as an insert (synth_wire_apply._load, ._submit)
    def _insert_load16(self, identity, index, report, class_id, checkpoint):
        from .host16_plugin_load import load
        channel = identity["channel_id"]

        def run(s):
            same_project(s, identity)
            voice = state_binding(s, channel, "Instrument", 0)
            if not identity["plugin_id"].endswith(voice):
                raise ValueError("Instrument changed before insert load")
            report["attempted"] = True
            return load(s, "effect", channel, class_id, index, checkpoint)      # lane load: SetFx with the window kept closed, 15's default
        out = self._on_session(run, EmptySlotMailbox)
        if out.get("outcome") == "not_submitted":
            report["attempted"] = False
        out["receipt_released"] = out.get("status") == "applied"
        out["host_auto_open_suppressed"] = out.get("editor_window_suppressed") is True      # as the bridge read it back
        return out

    def _insert_preset16(self, identity, path, file_sha, index, plugin_id, checkpoint):
        from . import host16_insert_apply as apply
        from ..synth_wire_sdk import HEAP
        channel = identity["channel_id"]

        def run(s):
            same_project(s, identity)
            return apply.run(s, channel, index, preset_path=str(path), checkpoint=checkpoint,
                             expected_insert=(plugin_id, HEAP, file_sha))
        out = self._on_session(run)
        done = out.get("verified_target") is True and out.get("status") in ("applied", "unchanged")
        comp = (out.get("after") or {}).get("Comp")
        out.update(receipt_released=done, file_sha256=(out.get("preset_file") or {}).get("file_sha256"),
                   verification=out.get("comparison"), final=dict(component_sha256=comp[1]) if comp else None)
        if done:
            out["status"] = "applied"      # outcome keeps "unchanged" when the effect already had this state
        return out


def same_project(s, identity):
    if s.project.id != identity["project_id"]:
        raise ValueError("Active project changed before the insert edit")


def state_binding(s, channel, section, index):
    from .host16_plugin_reports import binding
    row = binding(s, channel, section, index)["slot_observation"]
    return f".{row.get('node_identity_token')}.{row.get('controller_identity_token')}"


def save_snapshot(view, track, name, checkpoint=None):
    """15's _save_sound_snapshot (facade.py) on the 16 session: also for plug-ins whose state differs on every read."""
    from ..facade import CubaseStudio
    if not track:
        raise ValueError("save_snapshot needs the Instrument track whose sound to save.")
    return CubaseStudio._save_sound_snapshot(view, track, name, checkpoint=checkpoint)


def route(name, studio, only, args, kwargs):
    from ..synth_patch import run
    return run(Live(studio, only), *args, **kwargs)
