"""Read the effect of one native track-preset load. No setters or track-name selection."""
from dataclasses import dataclass
import re

from ..core.instruments import read_instrument_slots
from ..core.mailbox import BridgeError
from ..core.mixer import read_mixer_state
from ..core.plugins import read_insert_slots
from ..core.routing import read_routing
from .track_ops import resolve_track_mixer_channel_id
from ..core.host16_track_preset import either, readers

read_insert_slots, read_instrument_slots = either(read_insert_slots), either(read_instrument_slots)
read_routing, resolve_track_mixer_channel_id = either(read_routing), either(resolve_track_mixer_channel_id)

_ROLES = {"instrument": "Synth", "audio": "AudioChannel", "group": "GroupChannel",
          "fx": "FxChannel", "sampler": "SamplerChannel"}


@dataclass
class Inventory:
    tracks: dict
    channels: dict
    mixer: dict

    def delta(self, earlier):
        lost = (earlier.tracks.keys() - self.tracks.keys()) | (earlier.channels.keys() - self.channels.keys())
        return {"track_ids": [i for i in self.tracks if i not in earlier.tracks],
                "channel_ids": [i for i in self.channels if i not in earlier.channels],
                "missing_prior_ids": sorted(lost)}


def snapshot(studio, session, project):
    if (here := readers(session)) is not None:
        return here.snapshot()
    rows = studio._overview_track_rows(session, project, True)
    links = rows.get("overview_mixer_links") or {}
    if not isinstance(rows.get("tree"), list) or rows.get("tree_truncated") or rows.get("tree_complete") is False:
        raise BridgeError("Track list incomplete. Unable to establish the track-preset inventory.")
    tracks = {}
    for node in rows["tree"]:
        if not node.get("formal_track_compatible"):
            continue
        ref = node.get("event_ref")
        key = f"{project.id}.{ref}"
        if not ref or key in tracks:
            raise BridgeError("Missing or ambiguous project track identity.")
        tracks[key] = dict(id=key, ref=ref, kind=node.get("native_class_family"), name=node.get("name"),
                           channel_id=f"{project.id}.{links[ref]}" if links.get(ref) else None)
    mixer = read_mixer_state(session, project)
    if not mixer["complete"]:
        raise BridgeError("Mixer list incomplete. Unable to establish the track-preset inventory.")
    return Inventory(tracks, {row["id"]: row for row in mixer["channels"]}, mixer)


def _text(name):
    return (name or "").strip().casefold()


def _label(name, target):
    # Match the complete destination label, including a possible localized bus prefix.
    name, target = _text(name), _text(target)
    prefix, sep, suffix = name.partition(" - ")
    return bool(target and (name == target or (sep and suffix == target and prefix in
                {"编组", "组", "效果", "输出", "group", "groups", "fx", "fx channels", "outputs"})))


def _association_rank(expected, channel):
    if channel["role"] != _ROLES.get(expected["kind"]):
        return 0
    name, observed = _text(expected.get("name")), _text(channel.get("name"))
    if name and observed == name:
        return 3
    if name and re.fullmatch(re.escape(name) + r"\s+\(\d+\)", observed):
        return 2
    cid = expected.get("instrument_class_id")
    actual = (channel.get("instrument") or {}).get("class_id")
    # Match a renamed instrument only by a unique class and insert signature.
    if (cid and _text(cid) == _text(actual) and channel.get("inserts_complete") and
            [(x["slot"], _text(x.get("name"))) for x in expected.get("inserts", [])] ==
            [(x["slot"], _text(x.get("name"))) for x in channel["inserts"]]):
        return 1
    return 0


def _associate(expected, observed):
    # One-to-one within the new IDs. Never consume an ambiguous same-class pair in list order.
    linked = {}
    used = set()
    for rank in (3, 2, 1):
        edges = [(e["index"], c["id"]) for e in expected if e["index"] not in linked for c in observed
                 if c["id"] not in used and _association_rank(e, c) == rank]
        for index, cid in edges:
            if sum(a == index or b == cid for a, b in edges) == 1:
                linked[index] = next(c for c in observed if c["id"] == cid)
                used.add(cid)
    return linked


def compare(preview, channels, all_channels, tracks, previous_targets=(), native_bindings=None, *, inspect_association=None):
    """Return structural evidence separately from opaque DSP data and global bus identity."""
    issues, observed_targets = [], {}
    expected = preview.get("tracks", [])
    if not expected:
        return ["preset_structure_unavailable"], {}
    linked = _associate(expected, channels) if inspect_association is None else inspect_association
    unlinked = [e for e in expected if e["kind"] not in _ROLES]
    parts = [t for t in tracks if "folder" not in (t["kind"] or "").casefold()]
    if len(parts) != len(expected):
        issues.append("track_count_mismatch")
    if len(channels) != len(expected) - len(unlinked):
        issues.append("channel_count_mismatch")
    for exp in expected:
        i = exp["index"]
        row = linked.get(i)
        if not row:
            issues.append(f"{i}:channel_unverified")
            continue
        row["preset_index"] = i
        if not row.get("track_id"):
            issues.append(f"{i}:track_link_unverified")
        if exp.get("instrument") or exp.get("instrument_class_id"):
            actual = row.get("instrument") or {}
            cid = exp.get("instrument_class_id")
            matches = (_text(actual.get("class_id")) == _text(cid) if cid and actual.get("class_id")
                       else bool(exp.get("instrument")) and _text(actual.get("name")) == _text(exp["instrument"]))
            if actual.get("state") != "loaded" or not matches:
                issues.append(f"{i}:instrument_mismatch")
        slots = {s["slot"]: _text(s.get("name")) for s in row["inserts"]}
        wanted = {s["slot"]: _text(s.get("name")) for s in exp.get("inserts", [])}
        if not row["inserts_complete"] or slots != wanted or not all(slots.values()):
            issues.append(f"{i}:insert_chain_unverified")
        dest = exp.get("output")
        if not dest:
            continue
        current = row.get("output") or {}
        target = dest.get("track_index")
        target_row = linked.get(target)
        name = current.get("name")
        if dest["scope"] == "external":
            if name is None and row.get("output_name_status"):
                issues.append(f"{i}:external_output_unverified")
            elif not _label(name, dest.get("name")):
                issues.append(f"{i}:external_output_mismatch")
            elif sum(1 for c in all_channels if c["role"] in ("GroupChannel", "FxChannel", "OutputChannel")
                     and (_label(name, c["name"]) or _text(c["name"]) == _text(dest.get("name")))) > 1:
                issues.append(f"{i}:external_output_ambiguous")
            continue
        if not target_row or not _label(name, target_row["name"]):
            issues.append(f"{i}:internal_output_unverified")
            continue
        matches = [c for c in all_channels if c["role"] in ("GroupChannel", "FxChannel", "OutputChannel")
                   and _label(name, c["name"])]
        # Destination IDs are source-scoped. Compare the native outputBus value across sources
        # in this project only. Never equate that value to a mixer serial or preset-file UID.
        token = re.search(r"/outputBus/([1-9][0-9]*)$", current.get("id") or "")
        if not token:
            issues.append(f"{i}:destination_id_missing")
            continue
        key = token[1]
        if key in previous_targets or key in observed_targets and observed_targets[key] != target_row["id"]:
            issues.append(f"{i}:destination_reused_by_another_group")
            continue
        if key not in observed_targets and target_row["id"] in observed_targets.values():
            issues.append(f"{i}:split_group_destination")
            continue
        observed_targets[key] = target_row["id"]
        if ((native_bindings or {}).get(key) == target_row["id"]
                and any(c["id"] == target_row["id"] and c["role"] == target_row["role"] for c in matches)):
            row["output_binding"] = dict(channel_id=target_row["id"], native_destination=key,
                                         basis="complete_source_and_group_menus" if len(matches) > 1
                                         else "unique_new_bus_and_native_destination")
        elif len(matches) == 1 and matches[0]["id"] == target_row["id"]:
            row["output_binding"] = dict(channel_id=target_row["id"], basis="unique_mixer_label_and_route_readback")
        else:
            row["output_binding"] = dict(channel_id=None, basis="duplicate_bus_label", native_destination=key)
            issues.append(f"{i}:ambiguous_bus_identity")
    return issues, observed_targets


def _visible_owners(inv):
    # Only the 16 full identity map reports channel_join. A visible owner
    # outside the requested subset is evidence too, even for a namesake.
    result = {}
    for tid, t in inv.tracks.items():
        if t.get("channel_join") == "native" and t.get("channel_id"):
            result.setdefault(t["channel_id"], set()).add(tid)
    return result


def _complete_inspect_ids318(inv, delta):
    """No name joins, preset order, saved UID or second census. Used only by 16 inspect."""
    owners = _visible_owners(inv)
    source, target = ("track_ids", "channel_ids") if delta["track_ids"] else ("channel_ids", "track_ids")
    found, unresolved = [], []
    for key in delta[source]:
        cid = (inv.tracks.get(key) or {}).get("channel_id") if source == "track_ids" else key
        ids = owners.get(cid, ())
        channel = inv.channels.get(cid)
        if (len(ids) != 1 or not channel or channel.get("track_binding_conflict")
                or source == "track_ids" and key not in ids):
            unresolved.append(key)
            continue
        found.append(cid if target == "channel_ids" else next(iter(ids)))
    return {**delta, target: found, "derived_ids": dict(field=target, basis="native_track_channel_join",
                                                      unresolved_source_ids=unresolved)}


def _inspect_association318(inv, delta, preview, channels):
    """Consider all explicitly scoped contenders. Only an actual JOIN can match."""
    from ..core.host16_track_preset import _instance317, _assign317
    if "selected_track_ids" in delta:
        # Retain non-readable exact names as ambiguity evidence, never as endpoints.
        # Checking only eligible rows would let e.g. Bus (2) replace a conflicting Bus.
        requested = delta["requested_channel_ids"]
        contenders = _instance317(inv, delta["selected_track_ids"], requested) if requested else []
    elif "derived_ids" not in delta:
        # Preserve the exact caller-supplied scope. Rows without a unique native join
        # can contest an exact match, but must never win one or trigger a slot lookup.
        contender_rows = [dict(c) for c in channels]
        for item in contender_rows:
            if not item.get("track_id") or item.get("track_binding_conflict"):
                item["track_binding"] = "unverified"
        chosen = _assign317(preview.get("tracks", ()), contender_rows)
        live = {c["id"]: c for c in channels}
        return {index: live[item["id"]] for index, item in chosen.items()}
    else:
        supplied_tracks = delta["derived_ids"]["field"] == "channel_ids"
        contenders = _instance317(inv, delta["track_ids"] if supplied_tracks else [],
                                  [] if supplied_tracks else delta["channel_ids"])
    live = {c["id"]: c for c in channels}
    for item in contenders:
        row = live.get(item["id"])
        if row:
            # Carry the normal inspect evidence for unique renamed instruments.
            for key in ("instrument", "inserts", "inserts_complete"):
                if key in row:
                    item[key] = row[key]
        if (not row or row.get("track_binding") != "native" or not row.get("track_id")
                or row["track_id"] != item.get("track_id")):
            item["track_binding"] = "unverified"
    links = _assign317(preview.get("tracks", ()), contenders)
    return {index: live[item["id"]] for index, item in links.items()}


def binding_changes(first, last, delta, *, claimed_outputs=()):
    """Compare supplied native links in both directions, only on the
    requested tracks and channels. This costs no extra host request.
    """
    if not any("channel_join" in t for t in first.tracks.values()) and not any(
            "channel_join" in t for t in last.tracks.values()):
        if not claimed_outputs:
            return []
    owners0, owners1 = _visible_owners(first), _visible_owners(last)
    changed = []
    for tid in delta["track_ids"]:
        a, b = first.tracks.get(tid, {}), last.tracks.get(tid, {})
        if any(a.get(k) != b.get(k) for k in ("channel_id", "channel_join", "kind")):
            changed.append(tid)
    for cid in delta["channel_ids"]:
        a, b = first.channels.get(cid, {}), last.channels.get(cid, {})
        if (cid in claimed_outputs and _text(a.get("name")) != _text(b.get("name"))
                or owners0.get(cid) != owners1.get(cid) or
                any(a.get(k) != b.get(k) for k in ("role", "track_binding_conflict"))):
            changed.append(cid)
    return changed


def describe(session, project, inv, delta, preview, checkpoint, previous_targets=(), *, inspect_menus=None, inspect_association=None):
    tracks = [dict(inv.tracks[i]) for i in delta["track_ids"] if i in inv.tracks]
    ids = delta["channel_ids"]
    channels = [dict(inv.channels[i]) for i in ids if i in inv.channels]
    issues = []
    if len(channels) != len(ids) or len(tracks) != len(delta["track_ids"]):
        issues.append("observed_ids_no_longer_present")
    owners = _visible_owners(inv)
    # One pass only. Ask for a fresh native output menu on the endpoints of
    # stored group routes during 16 inspect, never for 15 or while loading.
    evidence413 = []
    if inspect_menus is not None:
        specs = preview.get("tracks") or []
        groups = {e["index"] for e in specs if e.get("kind") == "group"}
        edges = {e["index"]: e["output"]["track_index"] for e in specs
                 if (e.get("output") or {}).get("scope") == "internal"
                 and e["output"].get("track_index") in groups}
        endpoints = set(edges) | set(edges.values())
        evidence413 = [e for e in specs if e["index"] in endpoints]
    for t in tracks:
        ref = t.pop("ref")
        if (not t["channel_id"] and "channel_join" not in t
                and (t["kind"] or "").startswith(("native_instrument", "native_audio"))):
            t["channel_id"] = resolve_track_mixer_channel_id(session, project, ref)
    for c in channels:
        if checkpoint:
            checkpoint()
        cid = c["id"]
        bound = [t for t in tracks if t["channel_id"] == cid]
        if c.get("track_binding_conflict"):
            c.update(track_id=None, track_binding="native_conflict")
        elif cid in owners and (len(owners[cid]) != 1 or len(bound) != 1 or bound[0]["id"] not in owners[cid]):
            c.update(track_id=None, track_binding="native_owner_outside_selection_or_ambiguous")
        elif len(bound) == 1:
            c.update(track_id=bound[0]["id"], track_binding="native")
        elif c["role"] in ("GroupChannel", "FxChannel") and not any("channel_join" in t for t in bound):
            # Some Cubase builds expose only an audio-family tree node for a group.
            candidates = [t for t in tracks if not t["channel_id"] and _text(t["name"]) == _text(c["name"])
                          and t.get("channel_join") in (None, "no_supported_owner") and "folder" not in (t["kind"] or "")]
            if (len(candidates) == 1 and c["name"] and
                    sum(_text(x["name"]) == _text(c["name"]) for x in channels) == 1):
                c.update(track_id=candidates[0]["id"], track_binding="unique_new_bus_label")
        c.update(inserts=[], inserts_complete=False, output=None)
        try:
            slots = read_insert_slots(session, project, cid, initial_mixer=inv.mixer)
            cells = slots["channels"][0]["slots"]
            c["inserts"] = [dict(slot=s["slot_index"] + 1, **s) for s in cells if s["state"] != "empty"]
            c["inserts_complete"] = slots["complete"] and all(s["state"] != "unknown" for s in cells)
        except BridgeError as exc:
            c["insert_error"] = str(exc)
        if c["role"] == "Synth":
            try:
                c["instrument"] = read_instrument_slots(session, project, cid)["slots"][0]
            except BridgeError as exc:
                c["instrument_error"] = str(exc)
        try:
            if (evidence413 and c.get("track_binding") == "native" and c.get("track_id")
                    and any(_association_rank(spec, c) for spec in evidence413)):
                route = read_routing(session, project, cid, "output", prepare_choices=True,
                                     checkpoint=checkpoint, inspect_only=True)
            else:
                route = read_routing(session, project, cid, "output")
            c.update(output=route["current"], route_id=route["route_id"])
            if inspect_menus is not None:
                inspect_menus[cid] = route
            if route.get("current_name_status"):
                c["output_name_status"] = route["current_name_status"]
            if route.get("current_name_source"):
                c["output_name_source"] = route["current_name_source"]
        except BridgeError as exc:
            c["route_error"] = str(exc)
    if inspect_association is not None:
        inspect_association.update(_inspect_association318(inv, delta, preview, channels))
    findings, targets = compare(preview, channels, inv.channels.values(), tracks, previous_targets,
                                inspect_association=inspect_association)
    return dict(tracks=tracks, channels=channels, issues=issues + findings, internal_destinations=targets,
                verification_scope="Visible tracks, primary instruments, insert positions and output routing. "
                                   "Opaque plug-in state and audible output are not verified.")
