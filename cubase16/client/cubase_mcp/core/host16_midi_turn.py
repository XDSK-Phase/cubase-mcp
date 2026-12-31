"""Cubase 16 projections for the existing Cubase 15 handoff checks.

All state belongs to the current cooperative turn. An explicit read replaces
the observation. No cross-batch cache, extra project walk, or I/O.
"""
from __future__ import annotations

from math import isfinite
from typing import NamedTuple
from . import cooperation as coop, host16_midi_details as details
from .midi_read_fast import decode7
from . import host16_shared_content as identity298
from .mailbox import BridgeError


class _Seen(NamedTuple):
    observed: dict
    signature: str | None
    frame: str | None
    event: dict
    muted: dict
    aliases: dict
    releases: dict
    points: dict | None = None
    source298: list | None = None


def _source298(entry, rows, scope):
    # Turn-local negative evidence only. Store neither MIDI values nor payloads.
    # Public selected/page IDs still come exclusively from _Seen.event.
    proof = identity298.owner298(entry)
    if proof and scope == "part" and entry.get("_checked_witnesses310"):
        return [proof, entry["_checked_witnesses310"], False]
    if (proof and scope != "editor_selection" and type(entry.get("event_count")) is int
            and len(rows) == entry["event_count"] == entry.get("returned")):
        return [proof, {}, False]
    return None


def _same_part_marks300(previous, entry, scope, ids, visible):
    # expected_part and shared_content_token both describe the whole Part,
    # including hidden rows, even when Cubase returned an empty marked subset.
    # Reuse only the preceding full read. Never extend its set of public IDs.
    return (scope == "part_selection" and entry.get("selection_scope") == scope
            and entry.get("selection_complete") is True and previous is not None
            and bool(previous.source298) and not previous.source298[2] and not previous.aliases
            and bool(previous.frame) and previous.frame == entry.get("expected_part")
            and bool(previous.signature) and previous.signature == entry.get("shared_content_token")
            and all(previous.event[k] == visible.get(k) for k in ids if k in previous.event))


def remember(raw, entry, rows, *,scope="part"):
    turn = coop.current()
    if not turn:
        return
    part = raw["part_id"]
    previous = getattr(turn, "_note_keys16", {}).get(part)
    if previous and previous.observed is not turn.observations.get(part):
        previous = None
    coop.remember_notes(raw)
    sig = entry.get("shared_content_token")
    if not hasattr(turn, "_note_keys16"):
        turn._note_keys16 = {}
    snapshot = turn.observations.get(part)
    mirrored = getattr(turn, "_mirrored_notes16", {}).get(part)
    if mirrored:
        for key in snapshot or ():
            mirrored.pop(key, None)
    if snapshot or previous:
        # The opaque signatures cover hidden expression and release attributes.
        source = _source298(entry, rows, scope)
        event, mute, releases = {}, {}, {}
        for row in rows:
            key = row["event_id"]
            if source:
                source[1][key] = row.get("shared_event_token")
            if key not in snapshot:
                continue
            if row.get("shared_event_token"):
                event[key] = row["shared_event_token"]
            if type(row.get("muted")) is bool:
                mute[key] = row["muted"]
            if type(row.get("release_byte")) is int:
                releases[key] = row["release_byte"]
        frame = entry.get("expected_part")
        if _same_part_marks300(previous, entry, scope, snapshot, event):
            # The ordinary merge below refreshes only these previously shown keys.
            source = previous.source298
            event = {k: previous.event[k] for k in snapshot if k in previous.event}
        elif scope=="editor_selection" or entry.get("selection_scope"):
            # A limited selection can witness a change to a returned note,
            # never the identity of a different note after an ID change.
            event, sig, frame = {}, None, None
        if previous:
            # Compare explicit reads one note at a time. Only displayed notes
            # may replace the old observed values or extend the relocation map.
            old = previous.observed
            for key, actual in previous.aliases.items():
                for mapping in (old,previous.muted,previous.releases):
                    if key in mapping:
                        mapping[actual] = mapping.pop(key)
            for key in snapshot:
                previous.muted.pop(key,None)
                previous.releases.pop(key,None)
            previous.muted.update(mute)
            previous.releases.update(releases)
            mute, releases = previous.muted, previous.releases
            if frame and sig and previous.frame == frame and previous.signature == sig and not previous.aliases:
                for key in snapshot:
                    previous.event.pop(key,None)
                previous.event.update(event)
                event = previous.event
            old.update(snapshot)
            turn.observations[part] = snapshot = old
        turn._note_keys16[part] = _Seen(snapshot, sig, frame, event, mute, {}, releases, source298=source)
    else:
        turn._note_keys16.pop(part, None)


class _CC(NamedTuple):
    channel: int
    number: int | tuple
    value: float | tuple
    tick: float | tuple
    curve: str | tuple
    muted: bool
    pending: _CC | None = None


_CURVES330 = ("cc", "pitch_bend", "pressure", "poly_pressure")


def _cc_point(row, origin):
    """Use raw normalized values, never collapse two values to the same 7-bit display."""
    kind = row.get("kind")
    if kind not in _CURVES330 or type(origin) not in (float, int):
        return None
    curve = row.get("curve")
    if not isinstance(curve, dict) or curve.get("reason"):
        return None
    shape = curve.get("shape")
    if shape == "bezier":
        shape = tuple(curve.get(k) for k in "xyw")
        if not all(type(i) in (int,float) and isfinite(i) for i in shape):
            return None
    elif shape not in ("linear", "hold", "implicit"):
        return None
    channel, number, mute = row.get("channel"), row.get("data1"), row.get("muted")
    tick, value = row.get("tick"), row.get("data2_normalized")
    if (type(channel) is not int or type(number) is not int or type(mute) is not bool
            or row.get("attribute_warning") or type(tick) not in (int,float) or not isfinite(tick)
            or type(value) not in (int,float) or not isfinite(value)):
        return None
    if kind != "cc":
        # The integer projection is used by _family_fields. Preserve the
        # exact controller value as well. Never cross a channel, family or key.
        raw = row.get("data2")
        if type(raw) is not int or not 0 <= raw <= (16383 if kind == "pitch_bend" else 127):
            return None
        number = (kind, number)
        value = (value, raw)
    return _CC(channel,number,value,tick-origin,shape,mute)


def _cc_delta(old, now, origin, absolute):
    changed = {k for k in ("value","curve","muted") if getattr(old,k) != getattr(now,k)}
    if type(old.tick) is not tuple and old.tick != now.tick and old.tick + origin != absolute:
        changed.add("tick")
    return changed


def _cc_conflict(turn, edit, wires, keys):
    """Do not overwrite the user's field. Only a disjoint field on the same lane may continue."""
    from .host16_follow import _valid, _targets
    first = next(k for k in _targets(wires) if k in keys)
    tool = getattr(edit,"tool",None)
    if not turn or tool not in ("midi_edit_controls", "midi_set_event_channels", "midi_edit_lane_points"):
        return first
    family = "lane" if tool == "midi_edit_lane_points" else "cc"
    verb = "f=" if family == "lane" else "c="
    families = getattr(turn,"_lane_keys16",{}).get(edit.part_id,{})
    seen = families.get(family)
    if not seen or not seen.points:
        return first
    mirrored = getattr(turn,"_mirrored_notes16",{}).get(edit.part_id,{})
    disputed = getattr(edit,"_reused_keys",())
    # A changed token alone is not an explanation. Require the same address in
    # this Part, same lane, and a concrete field difference in the fresh row.
    live = {r["event_id"]:r for r in edit.rows if r["event_id"] in keys}
    for wire in wires:
        op, _, body = wire.partition(",")
        key, _, args = body.partition(",")
        if key not in keys or op.endswith("+"):
            continue
        if (op != verb or key in disputed or key in mirrored
                or any(key in v.observed for k,v in families.items() if k != family)):
            return key
        old, row = seen.points.get(key), live.get(key)
        if not old or not row or not _valid(row.get("shared_event_token")):
            return key
        now = _cc_point(row,edit.origin)
        if not now or now.channel != old.channel or now.number != old.number:
            return key
        fields = {x.partition("=")[0] for x in args.split(",")}
        if tool == "midi_set_event_channels":
            writable = {"ch"}
        else:
            writable = {"value", "tick", "curve"}
            if family == "lane":
                writable.add("ch")
                if row["kind"] == "poly_pressure":
                    writable.add("key")
        if not fields <= writable | {"x","y","w"} or not fields.intersection(writable):
            return key
        if fields.intersection(("x","y","w")):
            fields.add("curve")
        changed = _cc_delta(old, now, edit.origin, row["tick"])
        if type(old.tick) is tuple:
            # A verified edit through a sibling cannot tell us this Part's
            # projection. A later curve/value receipt is no evidence of time.
            if "tick" in fields and old.tick != ("local16", row["shared_event_token"]):
                return key
        if not changed.isdisjoint(fields):
            return key
        if seen.observed.get(key) != row["shared_event_token"]:
            # Compare a new digest with the last actual receipt as well as
            # the caller's read. A user may have restored a field meanwhile.
            visible = _cc_delta(old.pending, now, edit.origin, row["tick"]) if old.pending else changed
            if not visible:
                return key
    return None


def _advance_cc(old, before_token, observed_token, after, fields, owner):
    """A confirmed edit certifies its own fields only. Never borrow a sibling's projected time."""
    now = _cc_point(after,0)
    if not now:
        # A token alone cannot turn an intervening user change into our own
        # write. If the receipt omits the curve, keep the earlier comparison.
        if old.pending or before_token != observed_token:
            return old._replace(pending=old.pending or old)
        return None
    if "ch" in fields:
        old = old._replace(channel=now.channel)
    if ("key" in fields and isinstance(old.number, tuple)
            and old.number[0] == after.get("kind") == "poly_pressure"):
        old = old._replace(number=now.number)
    if now.channel != old.channel or now.number != old.number:
        return None
    tick = old.tick
    if "tick" in fields or (before_token and tick == ("local16", before_token)):
        # Like the note handoff, advance the private time witness only when
        # this write owns time or the prior storage still exactly matched.
        tick = now.tick if owner else ("local16", after["shared_event_token"])
    if not old.pending and before_token == observed_token:
        return now if owner else now._replace(tick=tick)
    actual = now if owner else now._replace(tick=("local16", after["shared_event_token"]))
    return old._replace(value=now.value if "value" in fields else old.value,
                        curve=now.curve if "curve" in fields else old.curve,
                        tick=tick, pending=actual)


def remember_lanes(part, entry, rows, events, scope, family):
    """Never broaden a selected-event read to a whole-Part identity map."""
    turn = coop.current()
    if not turn:
        return
    if not hasattr(turn, "_lane_keys16"):
        turn._lane_keys16 = {}
    cache = turn._lane_keys16.setdefault(part, {})
    previous = cache.get(family)
    from .host16_follow import _valid
    sig = entry.get("shared_content_token")
    frame = entry.get("expected_part")
    # Same-ID protection belongs to each *returned* event, including selection
    # reads. A page of B must never accept an intervening manual edit of A.
    observed = previous.observed if previous else {}
    ids = {e["id"] for e in events}
    points = ((previous.points if previous else None) or {}) if family in ("cc", "lane") else None
    stamps = {}
    origin = (entry.get("origin") or {}).get("tick")
    source = _source298(entry, rows, scope)
    for r in rows:
        key = r["event_id"]
        if source:
            source[1][key] = r.get("shared_event_token")
        if key not in ids:
            continue
        if _valid(r.get("shared_event_token")):
            stamps[key] = r["shared_event_token"]
        if points is not None:
            point = _cc_point(r,origin) if key in stamps else None
            if point:
                points[key] = point
            else:
                points.pop(key,None)
    # A page of unrelated CCs cannot retire a known old address.
    # This retains a negative guard only. A positive remap still requires
    # an independent match against the full event frame in _bind_family.
    aliases = {}
    if family == "cc" and previous and previous.aliases:
        aliases = {k:v for k,v in previous.aliases.items() if k not in stamps}
    observed.update(stamps)
    # Relocating a now-missing ID requires a matching complete Part identity.
    # An editor selection does not confer this authority. Page overlap within
    # one unchanged Part can accumulate without recopying the whole cache.
    if _same_part_marks300(previous, entry, scope, ids, stamps):
        source, stamps = previous.source298, previous.event
    elif (scope == "editor_selection" or entry.get("selection_scope")
            or not _valid(sig) or not _valid(frame)):
        sig, frame, stamps = None, None, {}
    elif previous and previous.frame == frame and previous.signature == sig:
        previous.event.update(stamps)
        stamps = previous.event
    if observed:
        cache[family] = _Seen(observed, sig, frame, stamps, {}, aliases, {}, points, source)


def bind(edit):
    """Cubase can replace event IDs while converting to real copies between tools."""
    turn = coop.current()
    if not turn:
        return
    seen = getattr(turn, "_note_keys16", {}).get(edit.part_id)
    families = getattr(turn, "_lane_keys16", {}).get(edit.part_id, {})
    from .host16_follow import token
    mirrored = getattr(turn, "_mirrored_notes16", {}).get(edit.part_id)
    if not (seen or families or mirrored) or not token(edit):
        return
    edit._reused_keys = set()
    if seen and seen.observed is turn.observations.get(edit.part_id):
        _bind_family(edit, seen, ("note",))
    if families or mirrored:
        # Compare only targets actually submitted below. A new event outside
        # this page or another changed CC should not invalidate the batch.
        live = {r["event_id"]:r.get("shared_event_token") for r in edit.rows}
        edit._changed_lanes = {k for k, sig in (mirrored or {}).items() if k in live and live[k] != sig}
        for stamps in families.values():
            for key, sig in stamps.observed.items():
                point = stamps.points.get(key) if stamps.points else None
                if key in live and (live[key] != sig or point and point.pending):
                    edit._changed_lanes.add(key)
    for family, stamps in families.items():
        _bind_family(edit, stamps, ("cc",) if family == "cc" else details.KINDS)


def _bind_changed298(edit, seen, kinds):
    from .host16_follow import _valid
    if not seen.source298 or not seen.event or not _valid(seen.frame):
        return
    previous, old, _ = seen.source298
    if not old:
        return
    fresh = identity298.owner298(edit.entry)
    if (not fresh or previous[0] != fresh[0] or previous[1] == fresh[1]
            or not (previous[2] or fresh[2]) or not _valid(edit.entry.get("shared_content_token"))
            or fresh[2] != (len(edit.cohort[1]) > 1)
            or len(edit.rows) != edit.entry.get("event_count") or len(edit.rows) != edit.entry.get("returned")):
        return
    current = {r["event_id"]:r.get("shared_event_token") for r in edit.rows}
    if (len(current) != len(edit.rows) or not all(map(_valid,current.values()))
            or not all(map(_valid,old.values()))):
        return
    edit._follow_seen = True
    live = {r["event_id"] for r in edit.rows if r["kind"] in kinds}
    mapping = identity298.map298(old,current,renewed=True)
    edit._handoff_keys = getattr(edit, "_handoff_keys", {})
    for key,witness in seen.event.items():
        dest = mapping.get(key)
        if key in current:
            if key not in live or current[key] != witness:
                edit._reused_keys.add(key)
        elif (dest in live and old.get(key) == witness and key not in seen.aliases
              and dest not in seen.observed and key not in edit._handoff_keys):
            edit._handoff_keys[key] = dest


def _bind_family(edit, seen, kinds):
    from .host16_follow import _valid
    old = seen.event
    if seen.aliases:
        # Reuse an already confirmed relocation in the same tool batch only.
        # The next request may refer to either key. Do not recover a recycled
        # key or silently bind an alias to an event whose fingerprint changed.
        live = {row["event_id"]:row.get("shared_event_token") for row in edit.rows}
        edit._handoff_keys = getattr(edit, "_handoff_keys", {})
        for key, moved in seen.aliases.items():
            if key in live:
                if (old.get(key) != live[key]
                        or kinds == ("cc",) and seen.points is not None and (moved in live or not _valid(old.get(key)))):
                    edit._reused_keys.add(key)
            elif _valid(old.get(key)) and live.get(moved) == old[key]:
                edit._handoff_keys[key] = moved
    if not _valid(seen.signature) or seen.frame == edit.expected_part:
        return
    # A confirmed intermediate edit can make two previously distinct
    # events identical. Its whole-frame readback supersedes the old signature,
    # even if a later Part happens to sound identical to the original one.
    if (seen.signature != edit.entry.get("shared_content_token")
            or seen.source298 and seen.source298[2]):
        _bind_changed298(edit, seen, kinds)
        return
    edit._follow_seen = True
    if not old:
        return
    new = {}
    present = set()
    # Equal content does not make another old address free for relocation.
    # An unchanged sibling also counts when a proposed match is a duplicate.
    # Negative evidence can include hidden IDs. Only old contains public grants.
    original = seen.source298[1] if seen.source298 else old
    for row in edit.rows:
        key = row["event_id"]
        present.add(key)
        sig = row.get("shared_event_token")
        if key in old and (sig != old[key] or row.get("kind") not in kinds):
            edit._reused_keys.add(key)
        if row.get("kind") in kinds and _valid(sig):
            fresh = key not in original and key not in old and key not in seen.observed
            new[sig] = key if fresh and sig not in new else None
    missing = {}
    for key,sig in original.items():
        eligible = key not in present and key in old and old[key] == sig
        missing[sig] = key if eligible and sig not in missing else None
    edit._handoff_keys = getattr(edit, "_handoff_keys", {})
    edit._handoff_keys.update({key:new[sig] for sig,key in missing.items() if key and new.get(sig)})


def resolve(edit, value):
    key = details.event_id(value, edit.part_id)
    if key in getattr(edit, "_reused_keys", ()):
        raise BridgeError(f"Event ID {key} now identifies another event. Read that event again.",
                          outcome="not_submitted")
    return getattr(edit, "_handoff_keys", {}).get(key, key)


def verify(edit, rows):
    """Compare only event IDs the edit actually addresses; siblings may change."""
    turn = coop.current()
    if getattr(edit, "_changed_lanes", None):
        from .host16_follow import _targets
        hit = edit._changed_lanes.intersection(_targets(rows))
        key = _cc_conflict(turn, edit, rows, hit) if hit else None
        if key is not None:
            raise BridgeError(f"MIDI event {key} changed during handoff. Read that event again.",
                              outcome="not_submitted")
    if not turn or not turn.observations.get(edit.part_id):
        return
    from .host16_follow import _targets
    aliases = getattr(edit, "_handoff_keys", {})
    back = {v:k for k,v in aliases.items()}
    # A changed target must not be located through a stale alias. But a caller
    # using its confirmed *new* ID still gets the previous value comparison.
    # Keep this reverse index local to verification; it grants no write target.
    proof = getattr(turn, "_note_keys16", {}).get(edit.part_id)
    if proof and proof.observed is turn.observations.get(edit.part_id):
        for old, actual in proof.aliases.items():
            if old in proof.observed and actual not in proof.observed:
                back.setdefault(actual, old)
    wanted = {back.get(k,k) for k in _targets(rows)}
    wanted.intersection_update(turn.observations[edit.part_id])
    if not wanted:
        return
    seen = getattr(turn, "_note_keys16", {}).get(edit.part_id)
    mute = seen.muted if seen and seen.observed is turn.observations[edit.part_id] else {}
    releases = seen.releases if seen and seen.observed is turn.observations.get(edit.part_id) else {}
    needs_mute, needs_release = set(), set()
    if mute or releases:
        for wire in rows:
            action, _, payload = wire.partition(",")
            event, _, args = payload.partition(",")
            if action == "x" or action == "n=" and ",mute=" in ","+args:
                needs_mute.add(back.get(event, event))
            if action == "x" or action == "n=" and ",rel=" in ","+args:
                needs_release.add(back.get(event, event))
    current = {}
    for row in edit.rows:
        key = back.get(row["event_id"], row["event_id"])
        if key in wanted and row["kind"] == "note":
            if key in needs_mute and key in mute and type(row.get("muted")) is bool and row["muted"] != mute[key]:
                raise BridgeError(f"Note {key} mute changed during handoff. Read that note again.",
                                  outcome="not_submitted")
            if key in needs_release and key in releases and (type(row.get("release_byte")) is not int
                                                          or row["release_byte"] != releases[key]):
                raise BridgeError(f"Note {key} release velocity changed during handoff. Read that note again.",
                                  outcome="not_submitted")
            current[key] = dict(note_pitch=row["data1"],note_velocity_projection=decode7(row["data2_normalized"]),
                                channel_zero_based=row["channel"],stored_start_native=row["tick"]-edit.origin,
                                stored_length_native=row["length_tick"] or 0,
                                event_token=row.get("shared_event_token"))
    # A UI handoff and a second control surface have the same data semantics.
    # Compare only the requested fields, even after a rekey of a linked copy.
    # Explicit same-batch reads are evidence even without a UI handoff flag,
    # e.g. a second control surface. Compare only fields about to be replaced.
    # No additional calls, retries, group locks or checks on unrelated events.
    order = ("pitch", "vel", "ch", "tick", "len")
    for wire in rows:
        op, _, payload = wire.partition(",")
        if op not in ("n=", "x"):
            continue
        key, _, args = payload.partition(",")
        key = back.get(key, key)
        if key not in wanted:
            continue
        now = current.get(key)
        if now is None:
            if turn.refreshes:
                raise ValueError(f"Note {key} changed during handoff. Read that note again before editing it.")
            raise BridgeError(f"Note {key} changed identity since this batch read it. Read that event again.",
                              outcome="not_submitted")
        before = turn.observations[edit.part_id][key]
        fresh = (now["note_pitch"], now["note_velocity_projection"], now["channel_zero_based"]+1,
                 now["stored_start_native"], now["stored_length_native"])
        # Shared seconds need not be the same tick count at the sibling's
        # tempo. Resolve its private time from this Part's existing read only
        # when the stored event (including raw local and length) still matches.
        if (type(before[3]) is tuple or type(before[4]) is tuple) and now.get("event_token"):
            expected = ("local16", now["event_token"])
            before = tuple(new if old == expected else old for new, old in zip(fresh, before))
            turn.observations[edit.part_id][key] = before
        fields = {x.partition("=")[0] for x in args.split(",")}
        for i, field in enumerate(order):
            if op != "x" and field not in fields:
                continue
            if before[i] == fresh[i]:
                continue
            if i >= 3 and type(before[i]) in (int, float) and abs(before[i]-fresh[i]) <= 1e-6:
                continue
            if turn.refreshes:
                raise ValueError(f"Note {key} changed during handoff ({field}). Read that note again before editing it.")
            raise BridgeError(f"Note {key} {field} changed since this batch read it. Read that note again.",
                              outcome="not_submitted")


def _frames298(turn, member):
    notes = getattr(turn, "_note_keys16", {}).get(member)
    if notes and notes.source298 and notes.observed is turn.observations.get(member):
        yield notes.source298
    for family in getattr(turn, "_lane_keys16", {}).get(member, {}).values():
        if family.source298:
            yield family.source298


def applied(edit, out, rows):
    """Don't mistake a prior edit through another shared occurrence for user input."""
    turn = coop.current()
    if not turn or out.get("status") != "applied" or not (
            turn.observations or getattr(turn, "_lane_keys16", None) or getattr(turn, "_mirrored_notes16", None)):
        return
    from .host16_follow import _targets
    info = out.get("shared_copy_before_submit") or {}
    ids = set(_targets(rows))
    fresh = getattr(edit, "_new_keys", {})
    first = getattr(edit, "_handoff_keys", {})
    before = {v:k for k,v in fresh.items()}
    original = {v:k for k,v in first.items()}
    observed = {original.get(before.get(k,k), before.get(k,k)): k for k in ids}
    members = {edit.part_id}
    if info.get("is_shared"):
        members.update(info.get("part_ids") or ())
    after_group = out.get("shared_copy_after") or {}
    # A shared event fingerprint contains the native *local* tick, no Part
    # address or project position. Reuse only that value for a sibling that
    # remained attached on both sides of this particular host write.
    confirmed = {edit.part_id}
    if (info.get("scanned") is True and after_group.get("scanned") is True and info.get("data_token")
            and info["data_token"] == after_group.get("data_token") and after_group.get("is_shared") is True
            and edit.part_id in (after_group.get("part_ids") or ())):
        confirmed.update(after_group["part_ids"])
    # Only carry a compact index for already observed members. Shared rows
    # use Part-local fingerprints. Neither a hidden row nor a new note acquires
    # a public ID grant here. This includes insert-only writes and filtered pages.
    frames298 = [(member,frame) for member in members for frame in _frames298(turn, member)]
    if not ids and not (fresh or first or frames298):
        return
    all298 = {} if frames298 else None
    tokens = {r["event_id"]:r["shared_event_token"] for r in getattr(edit, "after", ())
              if r.get("event_id") in ids and r.get("shared_event_token")}
    if not hasattr(turn, "_mirrored_notes16"):
        turn._mirrored_notes16 = {}
    # A confirmed edit owns only the fields that it actually submitted.
    # Another control surface may have changed a different field on the same
    # note before that write. Don't bless those values as a public read.
    written = {}
    for wire in rows:
        if wire.startswith(("n=,", "c=,", "f=,")):
            _, target, args = wire.split(",", 2)
            written.setdefault(target, set()).update(x.partition("=")[0] for x in args.split(","))
    deleted = {r.split(",",2)[1] for r in rows if r.startswith("x,")}
    if deleted:
        deleted.difference_update(r.get("event_id") for r in getattr(edit,"after",()))
    # Extend the note pass in place. Do not scan the Part again for every changed CC.
    note_before, note_after, cc_before, cc_after = {}, {}, {}, {}
    for row in getattr(edit,"rows",()):
        key = row.get("event_id")
        if key in ids:
            if row.get("kind") == "note":
                note_before[key] = row.get("shared_event_token")
            elif row.get("kind") in _CURVES330:
                cc_before[key] = row.get("shared_event_token")
    for row in getattr(edit,"after",()):
        key = row.get("event_id")
        if all298 is not None:
            all298[key] = row.get("shared_event_token")
        if key in ids:
            if row.get("kind") == "note":
                note_after[key] = row
            elif row.get("kind") in _CURVES330 and key in tokens:
                cc_after[key] = row
    if frames298:
        proof = identity298.owner298(getattr(edit,"entry",{}))
        complete = bool(all298 and None not in all298 and len(all298)==len(getattr(edit,"after",())))
        for member, frame in frames298:
            # Keep ambiguous or unreadable current evidence out of relocation.
            # Same-ID field edits and confirmed aliases keep their prior rules.
            frame[2] = True
            frame[1] = {}
            if complete and member in confirmed:
                if member == edit.part_id:
                    if not proof or proof[0] != frame[0][0]:
                        continue
                    frame[0] = proof
                frame[1] = all298
        if not ids and not (fresh or first):
            return
    for member in members:
        owner = member == edit.part_id
        # A verified delete retires the submitted IDs from the group in
        # effect at submission. It does not require a later group projection.
        if deleted and not owner:
            held = getattr(turn, "_note_keys16", {}).get(member)
            for key in deleted:
                turn._mirrored_notes16.get(member, {}).pop(key, None)
                turn.observations.get(member, {}).pop(key, None)
            records = list(getattr(turn, "_lane_keys16", {}).get(member, {}).values())
            if held:
                records.append(held)
            for index in records:
                retired = {k for k, actual in index.aliases.items() if actual in deleted}
                for key in retired | deleted:
                    _forget(index, key)
        if member not in confirmed:
            continue
        mirror = turn._mirrored_notes16.get(member, {})
        for key in ids.intersection(mirror):
            if key in tokens:
                mirror[key] = tokens[key]
            elif owner:
                mirror.pop(key, None)
        for stamps in getattr(turn, "_lane_keys16", {}).get(member, {}).values():
            if not owner:
                for key in ids.intersection(stamps.observed):
                    if key in tokens:
                        if stamps.points and key in stamps.points:
                            old = stamps.points.pop(key)
                            if key in cc_after:
                                point = _advance_cc(old,cc_before.get(key),stamps.observed[key],cc_after[key],written.get(key,()),False)
                                if point:
                                    stamps.points[key] = point
                        stamps.observed[key] = tokens[key]
                        if key in stamps.event:
                            stamps.event[key] = tokens[key]
                for prior, actual in stamps.aliases.items():
                    if actual in tokens and prior in stamps.event:
                        stamps.event[prior] = tokens[actual]
                continue
            # An old alias remains usable only with a fresh native event witness.
            # Never copy the values requested by this command into the next turn.
            after = tokens
            # Keep same-ID observations indexed by their *current* native ID.
            # Apply renames simultaneously. No requested values become facts.
            carried, points = {}, {}
            for key in tuple(stamps.observed):
                moved = first.get(key, key)
                actual = fresh.get(moved, moved)
                if key != actual or actual in ids:
                    last = stamps.observed.pop(key)
                    if stamps.points and key in stamps.points:
                        point = stamps.points.pop(key)
                        if actual in ids:
                            point = (_advance_cc(point,cc_before.get(actual),last,cc_after[actual],
                                                 written.get(actual,()),True) if actual in cc_after else None)
                        if point:
                            points[actual] = point
                    if actual not in ids:
                        carried[actual] = last
                    elif after.get(actual):
                        carried[actual] = after[actual]
            stamps.observed.update(carried)
            if points:
                stamps.points.update(points)
            for key in tuple(stamps.event):
                moved = first.get(key, stamps.aliases.get(key, key))
                actual = fresh.get(moved, moved)
                if actual in ids:
                    if not after.get(actual):
                        _forget(stamps, key)
                        continue
                    stamps.event[key] = after[actual]
                if actual != key and member == edit.part_id:
                    stamps.aliases[key] = actual
        seen = turn.observations.get(member)
        if not seen:
            continue
        info16 = getattr(turn, "_note_keys16", {}).get(member)
        if not info16 or info16.observed is not seen:
            for key in ids:
                seen.pop(key, None)
            continue
        if owner and (first or fresh):
            for key in seen:
                moved = first.get(key, info16.aliases.get(key, key))
                actual = fresh.get(moved, moved)
                if actual != key:
                    info16.aliases[key] = actual
        # A sibling is here only when its data token and membership remained
        # confirmed on both sides. Never borrow its project start or selection.
        # The per-note fields, including Part-local time, are shared.
        if owner:
            changed = dict(observed)
        else:
            changed = {k:k for k in ids.intersection(seen) if k in tokens}
        changed.update({old: actual for old, actual in info16.aliases.items()
                        if old in seen and actual in tokens and actual not in seen})
        for key, current in changed.items():
            if key not in seen:
                continue
            row = note_after.get(current)
            if not row or any(type(row.get(f)) not in (int, float) for f in (
                    "data1", "data2_normalized", "channel", "tick", "length_tick")):
                if not owner:
                    turn._mirrored_notes16.setdefault(member, {})[current] = tokens[current]
                _forget(info16, key)
                continue
            mirror.pop(current, None)
            fields = written.get(current, ())
            native = (row["data1"], decode7(row["data2_normalized"]), row["channel"]+1,
                      row["tick"], row["length_tick"])
            # Both sides report the same storage. Never store A's projected
            # tick or duration in B. Keep a field-local witness until B's own
            # clock is available, without any extra host request.
            if not owner:
                pending = ("local16", tokens[current])
                native = native[:3] + (pending, pending)
            values = []
            for name, new, old in zip(("pitch", "vel", "ch", "tick", "len"), native, seen[key]):
                if name in fields:
                    values.append(new)
                elif (type(old) is tuple and current in tokens and note_before.get(current)
                      and old == ("local16", note_before[current])):
                    values.append(("local16", tokens[current]))
                else:
                    values.append(old)
            seen[key] = tuple(values)
            info16.event[key] = row.get("shared_event_token")
            if "rel" in fields and type(row.get("release_byte")) is int:
                info16.releases[key] = row["release_byte"]
            if "mute" in fields and type(row.get("muted")) is bool:
                info16.muted[key] = row["muted"]


def _forget(info, key):
    info.observed.pop(key, None)
    info.event.pop(key, None)
    info.muted.pop(key, None)
    info.releases.pop(key, None)
    if info.points:
        info.points.pop(key,None)
    info.aliases.pop(key, None)
