"""track_preset on Cubase 16 (15: adapters/track_preset_ops.py, track_preset_inventory.py, preset_outputs.py).

The code of 15 decides and words the answer. This module only supplies its reads: tracks, channels, insert slots, the instrument,
the output route. `either(fn)` keeps 15's function for a 15 session and takes the one below for a Session16.
action='search' reads files only and never comes here. action='load' runs 15's code; `served` and `wired` give it the 16 session.
"""
from __future__ import annotations

from dataclasses import replace
from functools import wraps
from importlib import import_module
from time import monotonic, sleep

from .mailbox import BridgeError

JOB = "inspect_track_preset_job"
SELECT, INTERACTION, NATIVE = "set_media_browser_result_selection", "inspect_media_browser_interaction", "track_preset_native"
FEATURE = "media_browser_write_v1"
BY_HAND = ("Create the tracks from the preset in MediaBay by hand; then track_preset(action='inspect', preset=..., track_ids=..., "
           "channel_ids=...) checks them. action='search' works without Cubase.")


class _Plain:
    """No method of the studio is answered differently here."""


def _action(args, kwargs):
    return args[0] if args else kwargs.get("action", "search")


def available(only, name, args, kwargs):
    action = _action(args, kwargs)
    if action == "restore_outputs":
        from .host16_mixer import routing_flags
        return routing_flags(only)["assign"]
    return action == "inspect" or (action in ("job", "load") and JOB in only.enabled)


def route(name, studio, only, args, kwargs):
    F16 = import_module("..facade16", __package__)
    if _action(args, kwargs) == "restore_outputs":
        return F16._with_session(studio, only, name, lambda s: _restore_outputs317(s, *args, **kwargs))
    from ..adapters.track_preset_ops import exchange
    if _action(args, kwargs) == "load" and not writes(only):   # the build ships this switch closed until live item O9
        raise F16._refusal(studio, only, "track_preset(action='load')", "media_browser_write_not_observed_on_16", extra=BY_HAND)

    def call(view):
        try:
            return exchange(view, *args, **kwargs)
        finally:                                 # exchange() notes the ticket on the view; action='job' asks the studio
            if (ticket := getattr(view, "_last_track_preset_job", None)) is not None:
                studio._last_track_preset_job = ticket
    return F16._run(studio, only, name, call, overrides=_Plain)


def writes(only):
    from .host16_plugin_lane import features
    return features(only).get(FEATURE) is True


def served(active_project):
    """15's active_project, with the job operation in the capabilities when this bridge build runs it."""
    @wraps(active_project)
    def call(session, *args, **kwargs):
        project = active_project(session, *args, **kwargs)
        if readers(session) is None or project.supports(NATIVE) or not writes(session.only):
            return project
        session._project = replace(project, capabilities=project.capabilities | {NATIVE, JOB})
        session.capabilities = session._project.capabilities
        return session._project
    return call


def wired(function):
    """15's MediaBay code with a session that takes its operations as they are."""
    @wraps(function)
    def call(session, *args, **kwargs):
        return function(session if readers(session) is None else _Wire(session), *args, **kwargs)
    return call


class _Wire:
    def __init__(self, s):
        self._s = s
        self._recipient = None
        self._view_suffix = ""

    def media_recipient16(self, project, browser, active):
        from .host16_plugin_lane import features
        if features(self._s.only).get("media_browser_project_recipient_v1") is not True:
            return False
        # This is only a candidate. The native checks identify the project
        # owning this HWND before either setter and on the exact selected path.
        # A new _Wire is scoped to one select_preset, never the whole batch.
        if not active or (self._recipient and self._recipient != (browser, active)):
            raise BridgeError("Cubase changed windows during preset selection. No preset submitted.",
                              outcome="not_submitted")
        self._recipient = (browser, active)
        if active != browser:
            self._view_suffix = f":project_view={active}:expected_root={project.root}"
        return True

    def __getattr__(self, name):
        return getattr(self._s, name)

    def call(self, command, *, writes=False, checkpoint=None, defer=None):
        op = command.partition(":")[0]
        if op == JOB:        # never the project: Cubase may be inside a dialog of the command (15 track_preset_native.py:32-33)
            return self._s.real.call(command, defer=False)
        if self._view_suffix and op in ("set_media_browser_search", SELECT, "inspect_media_browser_selected_path"):
            command += self._view_suffix
        reply = self._s.native(command, writes=writes, checkpoint=checkpoint)
        if op == NATIVE and ":action=create:" in command and reply.get("ok") is True:
            self._s.turn.mutated = True          # from here on a refusal must not hide the job
        if (op == SELECT and reply.get("write_attempted") is True and reply.get("independent_readback_confirmed") is not True
                and reply.get("result_unknown") is not True
                and reply.get("error") in (None, "write_attempted_readback_pending_or_unconfirmed_do_not_repeat")):
            # Only the known deferred idle copy (or legacy reply) can be settled.
            # A stopped clear/select sequence must not claim someone else's row.
            return self._settled(command, reply)
        return reply

    def _settled(self, command, reply):
        """Cubase copies a new row selection into MediaBay from its own idle. Observe only; nothing is sent again."""
        fields = dict(x.partition("=")[::2] for x in command.split(":")[1:])
        deadline = monotonic() + 2.
        while monotonic() < deadline:
            sleep(.05)
            now = self._s.native(f"{INTERACTION}:expected_pid={fields['expected_pid']}:hwnd={fields['hwnd']}")
            if now.get("ok") is True and now.get("browser_owner") == reply.get("browser_owner") and \
                    now.get("selected_Medium_session_refs") == [fields["expected_medium"]]:
                return {**reply, **now, "id": reply.get("id"), "action": "select", "read_only": False, "write_attempted": True,
                        "independent_readback_confirmed": True, "readback_request_id": now.get("id")}
        return reply


def readers(session):
    """The 16 readers of this session, or None on a 15 session."""
    if not hasattr(type(session), "bound_project16"):
        return None
    found = session.__dict__.get("_preset_readers16")
    if found is None:
        found = session._preset_readers16 = Readers(session)
    return found


def either(function):
    @wraps(function)
    def call(session, *args, **kwargs):
        here = readers(session)
        return function(session, *args, **kwargs) if here is None else getattr(here, function.__name__)(*args, **kwargs)
    return call


def _bus(state):
    """15 names a destination '<route>/outputBus/<native id>'; 16 replies carry the same native id."""
    def name(value):
        return f"{state['route_id']}/outputBus/{value}"
    current = state["current"]
    if current is not None:
        current = {**current, "id": name(current["id"].rsplit("/", 1)[-1])}
    return {**state, "current": current, "choices": [{**c, "destination_id": name(c["destination_id"])} for c in state["choices"]]}


class Readers:
    """Reads only. One mixer frame per snapshot, as on 15."""

    def __init__(self, s):
        self.s, self.mixer = s, None

    def _mixer(self, fresh=False):
        from .host16_mixer import Mixer
        if fresh or self.mixer is None:
            self.mixer = Mixer(self.s)
        return self.mixer

    def selected_snapshot320(self):
        from . import host16_reads as R, host16_project as P
        from .host16_track_view import _native_selection
        session = self.s
        project, only = session.project, session.only
        # Same native packet as project_overview, keeping only its track inventory and selection.
        # The alternative is an older complete track-row reply, never a second tree.
        if R.SELECTION not in only.enabled:
            raise ValueError("Track selection is unavailable. Pass the instance track_ids or channel_ids.")
        if R.TREE in only.enabled and P.features(only).get("project_row_frame_v1") is True:
            tree = R.checked_tree(session.real.call(f"{R.TREE}:{project.wire}:with_selection=1"), project, only)
            from .host16_ladder import _check_scope
            from . import host16_outcomes as O
            _check_scope(project, tree, project=True)
            stable = (R._ok_reply(tree, project) and not O.uncertain(tree) and tree.get("busy") is not True
                      and tree.get("active_project_unchanged") is not False
                      and tree.get("track_selection_from_snapshot") is True
                      and tree.get("formal_track_traversal_complete") is True
                      and tree.get("unknown_selection_track_refs") == [])
        else:
            tree = _native_selection(session)
            stable = tree is not None
            if stable:
                tree = dict(tree, nodes=tree["tree"])
        refs = tree.get("selected_track_refs") if stable else None
        if (not isinstance(refs, list) or tree.get("selected_set_complete") is not True
                or not all(isinstance(k, str) and k for k in refs) or len(refs) != len(set(refs))
                or not set(refs) <= R._tracks(tree).keys()):
            raise BridgeError("No complete project track selection. Pass track_ids or channel_ids.",
                              outcome="not_submitted")
        if not refs:
            raise ValueError("No project tracks selected. Select the preset instance or pass its IDs.")
        chosen = set(refs)
        inv = self.snapshot(tree=tree)
        tracks = [k for k,t in inv.tracks.items() if t["ref"] in chosen]
        if len(tracks) != len(chosen):
            raise BridgeError("Selected tracks not in the same inventory.", outcome="not_submitted")
        return inv, tracks

    def snapshot(self, *, tree=None):
        from . import host16_reads as R
        from ..adapters.track_preset_inventory import Inventory
        project = self.s.project
        if tree is None:
            tree = self.s.tree()
        # Like project_overview, accept only proven tempo/signature non-list gaps.
        # Retain the existing behavior of older trees without a completeness field.
        if tree.get("formal_track_children_traversal_complete") is False and R.tree_issues(tree):
            raise BridgeError("Track list incomplete. Unable to establish the track-preset inventory.")
        tracks = {}
        nodes = R._tracks(tree)
        if len(nodes) != sum(isinstance(n, dict) and n.get("formal_track_compatible") is True
                             for n in tree["nodes"]) or "" in nodes:
            raise BridgeError("Missing or ambiguous project track identity.")
        for ref, node in nodes.items():
            key = f"{project.id}.{ref}"
            tracks[key] = dict(id=key, ref=ref, kind=node.get("native_class_family"), name=R._name(node), channel_id=None)
        mixer = self._mixer(fresh=True)
        if not mixer.state["complete"]:
            raise BridgeError("Mixer list incomplete. Unable to establish the track-preset inventory.")
        channels = {row["id"]: row for row in mixer.channels}
        if len(channels) != len(mixer.channels):
            raise BridgeError("Ambiguous mixer channel identity.")
        # One complete native owner map, including Group/FX and nested tracks.
        # Old bridges retain the per-track path in track_preset_inventory.
        owners = R._join_map(self.s.real, project, self.s.only, nodes)
        if owners is not None:
            conflicts = {b["conflict_id"] for b in owners.values() if b["conflict_id"]}
            for native in conflicts:
                channel = f"{project.id}.{native}"
                if channel in channels:
                    channels[channel] = {**channels[channel], "track_binding_conflict": True}
            for row in tracks.values():
                binding = owners[row["ref"]]
                native = binding["channel_track_id"]
                channel = f"{project.id}.{native}"
                if binding["unavailable"]:
                    row["channel_join"] = binding["unavailable"]
                elif native in conflicts:
                    row["channel_join"] = "conflicting_track_channel"
                elif channel not in channels:
                    row["channel_join"] = "channel_no_longer_in_mixer"
                elif channels[channel].get("role") not in (None, binding["kind"]):
                    row["channel_join"] = "channel_role_changed"
                    channels[channel] = {**channels[channel], "track_binding_conflict": True}
                else:
                    row.update(channel_id=channel, channel_join="native")
                    if "track_mix_path" in binding:
                        row["track_mix_path"] = binding["track_mix_path"]
        return Inventory(tracks, channels, mixer.state)

    def resolve_track_mixer_channel_id(self, project, ref):
        from . import host16_reads as R
        joined = R._join(self.s.real, project, ref)
        return f"{project.id}.{joined['channel_track_id']}" if joined else None

    def read_insert_slots(self, project, channel_id, *, initial_mixer=None):
        from .host16_mixer import read_slots
        return read_slots(self.s, channel_id, mixer=self._mixer())

    def read_instrument_slots(self, project, channel_id):
        from . import host16_plugin_reports as reports
        from .host16_mixer import instrument_slots
        from .host16_plugin_load import Target
        if reports.flags(self.s.only).get("instrument_audit") is True:
            # Like plugins_read_slots, keep the slot, controller and class from
            # one validated pair. Use this snapshot's mixer, not a new census.
            return reports.instruments(self.s, channel_id, mixer=self._mixer())
        out = instrument_slots(self.s, channel_id)
        for slot in out["slots"]:
            if slot["state"] == "loaded" and not slot.get("class_id"):
                target = Target(self.s, channel_id, self._mixer().native(channel_id), "instrument", None)
                try:
                    _, current = target.read()
                except BridgeError as exc:      # legacy bridge: retain name-only evidence
                    slot["class_id_error"] = str(exc)
                else:
                    if current["empty"] or target.plugin_id(current) != slot.get("plugin_id"):
                        raise BridgeError("The instrument changed during track preset inspection.")
                    slot["class_id"] = current["class_id"]
        return out

    def read_routing(self, project, channel_id, route, send_number=None, prepare_choices=False, checkpoint=None, *, inspect_only=False):
        from .host16_mixer import _prepared_routing, _routing_readout, routing_flags
        prepare = prepare_choices and routing_flags(self.s.only)["prepare"]
        state = _prepared_routing(self.s, self._mixer(), channel_id, route, send_number, prepare, checkpoint,
                                  assigning=not inspect_only)
        current = state.get("current") or {}
        if route == "output" and current.get("name") is None and state.get("source") == "memory_cached_menu":
            _routing_readout(self.s.only, state)
            # Current ID and the only selectable label from THIS observation.
            # An old menu checkmark can lag assignment. Never promote this menu
            # to complete or use a label remembered from an earlier request.
            if (state.get("current_name_status") == "menu_checkmark_out_of_sync"
                    and state.get("current_name_candidate_source") == "unique_selectable_menu_id"
                    and state.get("current_name_candidate")):
                state = {**state, "current": {**current, "name": state["current_name_candidate"]},
                         "current_name_source": "observed_menu_id"}
        return _bus(state)

    def set_routing_destination(self, project, route_id, expected_destination_id, choice_id, checkpoint=None, *,
                                native_owners=None, preset_bus_check=None):
        """15 core/routing.py:186. The menu is read again and the choice must still be in it."""
        from .host16_mixer import routing_set
        channel, _, route = route_id.rpartition("/")
        out = dict(status="not_submitted", route_id=route_id, before=None, current=None, request_id=None, error=None)
        try:
            # Carry the caller's original expectation to the same menu
            # used for the native CAS, instead of reading then rebasing it.
            def same(offered, wanted):
                if not any(c["id"] == wanted for c in offered):
                    raise ValueError("The chosen destination is absent from the current menu. Read or prepare its choices again.")
                return wanted
            checks = {"preset_bus_check": preset_bus_check} if preset_bus_check is not None else {}
            done = routing_set(self.s, channel, route, choice_id, None, same, prepare=False, checkpoint=checkpoint,
                               native_owners=native_owners, expected_bus_id=expected_destination_id, **checks)
        except (BridgeError, ValueError) as exc:
            out["error"] = str(exc)
            if getattr(exc, "outcome", None) == "unknown":
                out.update(status="unknown", current=None, request_id=str(exc.request_id) if exc.request_id is not None else None)
            return out
        for key in ("before", "current"):
            if done.get(key):
                value = done[key]["id"].rsplit("/", 1)[-1]
                done[key] = {**done[key], "id": f"{route_id}/outputBus/{value}", "native_id": int(value)}
        return done


def _restore_outputs317(session, action="restore_outputs", *, preset=None, roots=None, query="", preview=False,
                        offset=0, limit=20, track_ids=None, channel_ids=None, job_id=None, timeout=15., checkpoint=None):
    """Explicit assignment on an existing instance, without executing a creation job or applying plug-in state."""
    from ..adapters.track_preset_ops import _stamp
    from .track_preset_catalog import preview_track_preset, resolve_track_presets

    if action != "restore_outputs" or job_id is not None or query or preview or offset:
        raise ValueError("Use search for previews, job for creation progress, or restore_outputs to assign outputs.")
    paths = resolve_track_presets(preset, roots=roots) if preset else []
    if len(paths) != 1 or not (track_ids or channel_ids):
        raise ValueError("Use one preset and its instance's track_ids or channel_ids. Batch separate instances.")
    project = session.project
    for ids in (None if track_ids == ["@selected"] else track_ids, channel_ids):
        if ids and any(not i.startswith(project.id + ".") for i in ids):
            raise ValueError("Use IDs from the current project.")
    path = paths[0]
    stamp = _stamp(path)
    saved = preview_track_preset(path)
    if saved.get("status") != "available":
        raise ValueError(saved.get("reason") or "No saved track list.")
    if stamp != _stamp(path):
        raise ValueError("Preset changed while reading its output links. No routing submitted.")
    if (track_ids is not None and not track_ids) or (channel_ids is not None and not channel_ids):
        return dict(project_id=project.id, action="restore_outputs", path=path, track_ids=track_ids,
                    channel_ids=channel_ids, status="no_change", outcome="empty_explicit_scope",
                    results=[], restored_internal_outputs=[], unresolved_saved_outputs=[], changed_count=0,
                    automatic_retry_allowed=False)
    result = _connect317(readers(session), project, path, saved, track_ids or [], channel_ids or [], checkpoint)
    # The pre-existing list fields use [] for an omitted side. Provide an exact reusable
    # scope which never aliases a new selection, including when an input was omitted.
    if track_ids != ["@selected"] or (not channel_ids and result.get("track_id_source") == "project_selection"):
        result["instance_ids"] = {name: result[name] for name, value in
                                  (("track_ids",track_ids), ("channel_ids",channel_ids)) if value is not None}
    return result


def _instance317(inv, track_ids, channel_ids):
    from ..adapters.track_preset_inventory import _visible_owners, _text
    # Separate contenders from eligible endpoints: filtering an unavailable exact
    # match first would silently let a different track with a suffix take its place.
    owners = _visible_owners(inv)
    tids, cids = set(track_ids), set(channel_ids)
    loose = {}
    for tid in tids:
        t = inv.tracks.get(tid) or {}
        if t.get("channel_join") == "native" and t.get("channel_id") in inv.channels:
            continue
        name, kind = _text(t.get("name")), t.get("kind") or ""
        if not name:
            continue
        # A track label without a JOIN is only negative evidence. A device
        # track alone cannot distinguish a Group from an FX channel.
        if kind.startswith("native_instrument_track_event"):
            roles = ("Synth",)
        elif kind.startswith("native_sampler_track_event"):
            roles = ("SamplerChannel",)
        elif kind.startswith("native_device_track_event"):
            roles = ("GroupChannel", "FxChannel")
        elif kind.startswith("native_audio_track_event"):
            roles = ("AudioChannel", "GroupChannel", "FxChannel")
        else:
            continue
        loose[tid] = (name, roles)

    result = []
    for cid in cids or owners:
        tracks = owners.get(cid, set())
        channel = inv.channels.get(cid)
        if not channel:
            continue
        if tids and not (tracks & tids):
            # Both lists mean intersection. An unowned channel can only
            # contest a visible unbound track here, never qualify for a write.
            if (tracks or not cids or not any(_text(channel.get("name")) == name and channel["role"] in roles
                                               for name, roles in loose.values())):
                continue
        if len(tracks) == 1 and not channel.get("track_binding_conflict"):
            result.append(dict(channel, track_id=next(iter(tracks)), track_binding="native"))
        else:
            result.append(dict(channel, track_id=None, track_binding="unverified"))
    if not cids:
        result.extend(dict(id=("track", tid), name=name, track_binding="unverified", possible_roles=roles)
                      for tid,(name,roles) in loose.items())
    return result


def _assign317(expected, observed):
    """Keep unresolved stronger contenders for *both* ends out of weaker matches."""
    from collections import Counter
    from ..adapters.track_preset_inventory import _association_rank, _ROLES
    def score(e, c):
        if "possible_roles" in c:
            role = _ROLES.get(e["kind"])
            if role not in c["possible_roles"]:
                return 0
            return _association_rank(e, {"role":role, "name":c["name"]})
        return _association_rank(e, c)

    linked, reserved, used = {}, set(), set()
    for rank in (3, 2, 1):
        pairs = [(e["index"], c) for e in expected if e["index"] not in reserved
                 for c in observed if c["id"] not in used and score(e, c) == rank]
        seen_i = Counter(i for i, _ in pairs)
        seen_c = Counter(c["id"] for _, c in pairs)
        for i, c in pairs:
            if seen_i[i] == seen_c[c["id"]] == 1 and c.get("track_binding") == "native":
                linked[i] = c
        # A tie between two exact Bus matches cannot be resolved by choosing Bus (2).
        # A live channel claimed by two exact rows cannot become another row's suffix either.
        reserved.update(seen_i)
        used.update(seen_c)
    return linked


def _connect317(reader, project, path, saved, track_ids, channel_ids, checkpoint):
    from collections import defaultdict
    from .host16_mixer import _route_source
    from ..adapters.track_preset_inventory import _label, _text
    from ..adapters.preset_outputs import _bus_check, _compatible305, _ids, _role305, identify
    from ..adapters.track_preset_ops import _error
    from .mailbox import ModalDialogUp

    rows, unresolved = [], []
    out = dict(project_id=project.id, action="restore_outputs", path=path, track_ids=track_ids, channel_ids=channel_ids,
               results=rows, restored_internal_outputs=[], unresolved_saved_outputs=unresolved,
               automatic_retry_allowed=False, scope="Internal outputs only. Each changed output is a separate native assignment.")
    for t in saved["tracks"]:
        edge = t.get("output") or {}
        if edge.get("scope") == "internal":
            rows.append(dict(index=t["index"], target_index=edge["track_index"], status="not_run"))
        elif edge.get("scope") == "unresolved":
            unresolved.append(t["index"])
    if not rows:
        return dict(out, status="not_submitted" if unresolved else "no_change", changed_count=0,
                    outcome="no_resolved_internal_outputs")
    if track_ids == ["@selected"]:
        inv, track_ids = reader.selected_snapshot320()
        out.update(track_ids=track_ids, track_id_source="project_selection")
    else:
        inv = reader.snapshot()
    contenders = _instance317(inv, track_ids, channel_ids)
    linked = _assign317(saved["tracks"], contenders)
    if out.get("track_id_source") == "project_selection" and channel_ids:
        # Explicit inspect reads every supplied channel. Freeze only this intersection
        # in the reusable pair, keeping the original scope and all evidence above.
        if any(c["track_binding"] != "native" for c in contenders):
            # Dropping an unresolved exact match can promote a different suffixed bus.
            out["instance_ids_unavailable"] = "unverified_track_channel_binding"
        else:
            tids = {c["track_id"] for c in contenders}
            cids = {c["id"] for c in contenders}
            # No intersection: [] explicitly excludes every channel. Keep the selected
            # tracks so the pair is still a valid inspect request and cannot widen.
            out["instance_ids"] = dict(track_ids=[t for t in track_ids if t in tids] or track_ids,
                                       channel_ids=[c for c in dict.fromkeys(channel_ids) if c in cids])
    buses = [c for c in inv.channels.values() if c["role"] in ("GroupChannel", "FxChannel", "OutputChannel")]
    menus, plan = {}, []
    by_group, by_id = defaultdict(set), defaultdict(set)

    def observe(c):
        cid = c["id"]
        if cid not in menus:
            if checkpoint:
                checkpoint()
            menus[cid] = reader.read_routing(project, cid, "output", prepare_choices=True, checkpoint=checkpoint)
        m = menus[cid]
        now = m.get("current") or {}
        route = cid + "/output"
        if (m.get("channel_id") != cid or m.get("route_id") != route or m.get("route") != "output"
                or m.get("menu") != "complete" or not _role305(m) or type(now.get("native_id")) is not int
                or now.get("id") != f"{route}/outputBus/{now['native_id']}"):
            raise ValueError("Cubase did not identify this output or its choices.")
        return m

    def owner(c):
        track = inv.tracks[c["track_id"]]
        return c["id"], _route_source(reader.s, track["ref"], track)

    def skip(item, message):
        item.update(status="not_submitted", error=message)

    def failure(item, exc):
        _error(out, exc)
        _error(item, exc)
        if out.get("result_unknown"):
            item.update(status="unknown", do_not_replay=True)
            out["do_not_replay"] = True
        else:
            item["status"] = "not_submitted"
        return finish()

    def finish():
        out["changed_count"] = changed = sum(row["status"] == "applied" for row in rows)
        if unresolved or any(row["status"] not in ("no_change", "applied") for row in rows):
            out.update(status="incomplete" if changed or out.get("result_unknown") else "not_submitted",
                       error=out.get("error") or next((row["error"] for row in rows if row.get("error")),
                                                       "Some saved outputs could not be resolved."))
        else:
            out["status"] = "applied" if changed else "no_change"
        return out

    # One live menu per participating source, and one per ambiguous group. No inspection of
    # effects, envelopes, faders, transport or external destinations. Never use saved Bus UIDs.
    for item in rows:
        src, group = linked.get(item["index"]), linked.get(item["target_index"])
        if not src or not group or src is group or group["role"] not in ("GroupChannel", "FxChannel"):
            skip(item, "Identify both ends of this saved link in one instance by track_ids or channel_ids.")
            continue
        name = group["name"]
        peers = [c for c in buses if _label(c["name"], name) or _label(name, c["name"])]
        sid, gid = src["id"], group["id"]
        item.update(source=sid, group=gid)
        if not name or not peers or any(_text(c["name"]) != _text(name) for c in peers):
            skip(item, "Overlapping bus labels. Use routing_read and an explicit routing_set choice.")
            continue
        try:
            menu = observe(src)
            other = observe(group) if len(peers) > 1 else None
            token = identify(menu, other, group, len(peers))
            choice = [x for x in menu["choices"] if str(x.get("native_id")) == token]
            if not token or len(choice) != 1:
                skip(item, "The source and group menus did not identify a unique internal destination.")
                continue
            item.update(before=menu["current"], requested_native_id=int(token))
            by_group[gid].add(token)
            by_id[token].add(gid)
            plan.append((item, menu, choice[0], token, name, _bus_check(group, peers), (owner(src), owner(group))))
        except (BridgeError, ModalDialogUp, ValueError) as exc:
            return failure(item, exc)

    for item, menu, choice, token, name, check, owners in plan:
        if (len(by_group[item["group"]]) != 1 or len(by_id[token]) != 1
                or not _compatible305(menus.values(), _ids(menu, name), name)):
            skip(item, "The observed menus disagree on the bus identity.")
            continue
        if item["before"]["id"] == choice["destination_id"]:
            item.update(status="no_change", current=item["before"])
            continue
        if checkpoint:
            checkpoint()
        try:
            # Same scoped setter as load. Rechecks current ID, track-owner pair and menu choice.
            result = reader.set_routing_destination(project, menu["route_id"], item["before"]["id"], choice["id"],
                                                     checkpoint=checkpoint, native_owners=owners, preset_bus_check=check)
        except (BridgeError, ModalDialogUp, ValueError) as exc:
            return failure(item, exc)
        status = result["status"]
        observed = result.get("current") or {}
        item.update(status=status, current=result.get("current"), request_id=result.get("request_id"))
        if result.get("error"):
            item["error"] = result["error"]
        matches = (observed.get("id") == choice["destination_id"]
                   and observed.get("native_id") == choice["native_id"]
                   and result.get("route_id", menu["route_id"]) == menu["route_id"]
                   and all(result.get(k, project.id + "." + owner[1][0]) == project.id + "." + owner[1][0]
                           for k, owner in zip(("source_track_id", "bus_owner_track_id"), owners)))
        if result.get("result_unknown") or status not in ("applied", "no_change", "not_submitted") or (
                status in ("applied", "no_change") and not matches):
            item.update(status="unknown", assignment_receipt=result, result_unknown=True, do_not_replay=True)
            item.setdefault("error", "Assignment or ownership could not be confirmed. Do not replay.")
            out.update(result_unknown=True, do_not_replay=True)
        elif status == "not_submitted":
            item.update(assignment_receipt=result)
            item.setdefault("error", "Output assignment not submitted.")
        else:
            if status == "applied":
                out["restored_internal_outputs"].append(dict(result, source=item["source"], group=item["group"]))
            continue
        if result.get("request_id") is not None:
            out.update(request_id=result["request_id"])
        return finish()
    return finish()
