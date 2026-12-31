"""Compare two complete 16 MIDI Part reads for an edit that has NOT been sent.

Only the caller decides whether a fresh plan is allowed. No mailbox, history,
implicit selection, cache or retry here. Never match an old peer by sound.
"""
from __future__ import annotations

from collections import defaultdict
import math
import re

from .host16_midi_details import event_id
from .host16_midi_guard import cohort
from .mailbox import BridgeError

_TOKEN = re.compile(r"[0-9a-fA-F]{16}")
_ID = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_CURVES = {"cc", "pitch_bend", "pressure", "poly_pressure"}


class MatchError(BridgeError):
    def __init__(self, reason: str, event: str | None = None):
        self.reason = reason
        self.event_id = event
        suffix = f" ({event})" if event else ""
        super().__init__(f"Cannot follow this MIDI Part's Shared Copies: {reason}{suffix}. "
                         "Refresh the target Part. No edit was submitted.", outcome="not_submitted")


def _need(ok, reason="frame_incomplete", event=None):
    if not ok:
        raise MatchError(reason, event)


def _number(value):
    return type(value) in (int, float) and math.isfinite(value)


def _token(obj, key):
    if key not in obj:
        return None  # Older protocols have no separate content witness.
    value = obj[key]
    _need(isinstance(value, str) and _TOKEN.fullmatch(value) and int(value, 16),
          "content_unconfirmed")
    return value.lower()


def _geometry(snapshot):
    e, ref, full = snapshot.entry, snapshot.ref, snapshot.part_id
    _need(isinstance(ref, str) and _ID.fullmatch(ref) and isinstance(full, str)
          and full.endswith("." + ref) and e.get("part_id") == ref, "part_changed")
    project = getattr(snapshot, "project", None)
    if project is not None:
        _need(full == f"{project.id}.{ref}", "part_changed")
    try:
        scope = cohort(e, ref)
    except BridgeError as exc:
        raise MatchError("cohort_unconfirmed") from exc
    _need(scope and not e["shared_copy"].get("error")
          and scope == getattr(snapshot, "cohort", scope), "cohort_unconfirmed")
    token = e.get("expected_part")
    _need(e.get("ok") is True and not e.get("selection_scope") and not e.get("expected_part_reason")
          and isinstance(token, str) and _TOKEN.fullmatch(token)
          and token == getattr(snapshot, "expected_part", token))
    ppq, origin, bounds, base = snapshot.ppq, e["origin"]["tick"], e["bounds"], e["time_base"]
    ticks = (origin, bounds["start"]["tick"], bounds["end"]["tick"], bounds["length"]["tick"])
    _need(type(ppq) is int and ppq > 0 and all(map(_number, ticks)) and snapshot.origin == origin
          and type(base["domain_type"]) is int and not base.get("error") and not e.get("sysex_payload_unavailable"))
    node = getattr(snapshot, "node", None) or {}
    _need(node.get("event_ref", ref) == ref, "part_changed")
    return (full, ref, node.get("parent_event_ref"), ppq, ticks, base.get("value"), base["domain_type"],
            base.get("container_vtable_rva"), e.get("time_source"))


def _expression(entry, rows, signed):
    """Group raw child nodes by parent note. Global census indexes are not stable IDs."""
    notes = {r["event_id"]: r for r in rows if r.get("note_expression") is True}
    _need(entry.get("note_expression_notes", len(notes)) == len(notes), "expression_unconfirmed")
    groups = defaultdict(list)
    if not notes and not entry.get("expression_points"):
        return groups
    _need(not entry.get("expression_limit") and not entry.get("expression_points_error")
          and entry.get("expression_notes_verified", len(notes)) == len(notes)
          and entry.get("includes_expression_points", True) is True, "expression_unconfirmed")
    if "expression_points_complete" not in entry and "expression_points" not in entry:
        # A per-event witness covers hidden children. Equal point counts alone do not.
        for row in notes.values():
            snap = row.get("expression_snapshot") or {}
            _need(signed and _token(row, "shared_event_token") and snap.get("complete") is True
                  and not snap.get("why"), "expression_unconfirmed")
        return groups
    _need(entry.get("expression_points_complete") is True and not entry.get("expression_points_error")
          and isinstance(entry.get("expression_points"), list), "expression_unconfirmed")
    parents = {}
    seen = set()
    for x in entry["expression_points"]:
        note, idx, parent, child = x["note_id"], x["index"], x["parent_point_index"], x["event_id"]
        _need(note in notes and type(idx) is int and idx == len(parents) and type(parent) is int
              and (parent == -1 or parent in parents and parents[parent][0] == note)
              and child not in seen and x.get("complete") is True and not x.get("error"),
              "expression_unconfirmed")
        seen.add(child)
        parents[idx] = (note, len(groups[note]))
        local_parent = -1 if parent == -1 else parents[parent][1]
        container = x["node_kind"] == "container"
        _need(container or x["node_kind"] == "value_event" and _number(x["stored_native_position"])
              and _number(x["normalized_value"]), "expression_unconfirmed")
        xyw = x.get("curve_xyw")
        if x.get("curve_shape") == "bezier":
            _need(x.get("curve_xyw_known") is True and isinstance(xyw, list) and len(xyw) == 3
                  and all(map(_number, xyw)), "expression_unconfirmed")
        groups[note].append((container, local_parent, x["class"], x["native_flags_u32"],
                             x["stored_native_position"], x["normalized_value"], x.get("native_controller_word"),
                             x.get("native_note_expression_parameter_u32"), x.get("native_note_change_word_u16"),
                             x.get("curve_shape"), tuple(xyw or ())))
    for note, row in notes.items():
        snap = row["expression_snapshot"]
        _need(snap.get("complete") is True and not snap.get("why") and snap["nodes_seen"] == len(groups[note])
              and snap["points_seen"] == sum(not x[0] for x in groups[note]), "expression_unconfirmed")
    return groups


def _key(row, children, signed, payloads):
    kind, value = row["kind"], row["data2_normalized"]
    _need(type(row["channel"]) is int and type(row["data1"]) is int and type(row["data2"]) is int
          and _number(row["tick"]) and _number(value) and type(row["muted"]) is bool
          and not row.get("attribute_warning"))
    witness = _token(row, "shared_event_token")
    _need(signed == (witness is not None), "content_unconfirmed")
    extra = ()
    if kind == "note":
        _need(_number(row["length_tick"]) and type(row["release_byte"]) is int
              and _number(row["release_normalized"]) and type(row["note_expression"]) is bool)
        extra = (row["release_byte"], row["release_normalized"], row["note_expression"], tuple(children))
    elif kind in _CURVES:
        curve = row["curve"]
        shape = curve["shape"]
        _need(shape in ("hold", "linear", "implicit", "bezier") and not curve.get("reason"))
        extra = (shape,)
        if shape == "bezier":
            xyw = tuple(curve[k] for k in "xyw")
            _need(all(map(_number, xyw)))
            extra += xyw
    elif kind == "sysex":
        payload, count = row.get("sysex_hex"), row.get("sysex_length")
        _need(type(count) is int and 0 <= count <= 65536 and row["data1"] == min(count, 65535),
              "payload_unconfirmed")
        # A wire budget can omit known bytes. Only an independent native
        # per-event content witness can bridge that gap. Check visible bytes too.
        if row.get("payload_error"):
            _need(witness and payload is None and row["payload_error"] ==
                  "sysex_details_budget_exceeded_request_a_narrower_range", "payload_unconfirmed")
        else:
            _need(isinstance(payload, str) and len(payload) == 2 * count
                  and re.fullmatch(r"[0-9a-fA-F]*", payload), "payload_unconfirmed")
            payload = payload.lower()
            if witness:
                _need(payloads.setdefault(witness, payload) == payload, "content_changed")
        extra = (count, None if witness else payload)
    else:
        _need(kind == "program")
    # The full normalized value (including a 14-bit bend) and native tick
    # matter, even when the rounded display or 7-bit value did not change.
    return (kind, row["tick"], row.get("length_tick"), row["channel"], row["data1"], row["data2"],
            value, row["muted"], extra, witness)


def _events(snapshot, signed, payloads):
    rows, e = snapshot.rows, snapshot.entry
    count = e["event_count"]
    _need(type(count) is int and type(e["returned"]) is int and isinstance(e.get("event_details"), list)
          and count == len(rows) == e["returned"] == len(e["event_details"]) == len(e["rows"]))
    children = _expression(e, rows, signed)
    result = {}
    for row, details, compact in zip(rows, e["event_details"], e["rows"]):
        short = row["event_id"]
        # _part_entry already checked the compact rows against event_details.
        # Recheck the association with this snapshot, never between snapshots.
        _need(isinstance(short, str) and _ID.fullmatch(short) and short not in result
              and compact[0] == short == details["event_id"])
        _need(row.get("shared_event_token") == details.get("shared_event_token"), "content_unconfirmed")
        result[short] = _key(row, children.get(short, ()), signed, payloads)
    return result


def owner298(entry):
    """Portable owner and storage witnesses accompany complete detailed reads only."""
    if entry.get("selection_scope") or type(entry.get("shared_owner_multiple")) is not bool:
        return None
    owner, stream = entry.get("shared_owner_token"), entry.get("shared_stream_token")
    if all(isinstance(x, str) and _TOKEN.fullmatch(x) and int(x,16) for x in (owner,stream)):
        return owner.lower(), stream.lower(), entry["shared_owner_multiple"]
    return None


def map298(old, new, *, renewed):
    """Map signed event identities. Never use a nearest pitch, grid, ordinal or another old ID."""
    matched = {key:key for key,sign in old.items() if key in new and sign == new[key]}
    if not renewed:
        return matched
    # Count all IDs on both sides, even if only one duplicate was returned to
    # the model. Never use the disappearance of another duplicate as a tie-breaker.
    def unique(rows):
        index = {}
        for key,sign in rows.items():
            index[sign] = key if sign not in index else None
        return index
    source, dest = unique(old), unique(new)
    for sign,key in source.items():
        other = dest.get(sign)
        if key and key not in new and other and other not in old:
            matched[key] = other
    return matched


def _current298(before, after, old, new):
    # _geometry already verified both cohorts against the actual entries. This
    # extension never grants a second attempt for ordinary content-only drift.
    a, b = owner298(before.entry), owner298(after.entry)
    x, y = before.cohort, after.cohort
    _need(a and b and a[0] == b[0] and (a[2] or b[2]) and x != y
          and a[2] == (len(x[1]) > 1) and b[2] == (len(y[1]) > 1)
          and (a[1] != b[1]) == (x[0] != y[0]), "content_changed")
    left = {k:v[-1] for k,v in old.items()}
    right = {k:v[-1] for k,v in new.items()}
    _need(tuple(left.values()) != tuple(right.values()), "content_changed")
    # Exact decoded values, curves, release and expression children also agree.
    return {k:v for k,v in map298(left,right,renewed=a[1]!=b[1]).items() if old[k]==new[v]}


def match(before, after, *, event_ids=()) -> dict[str, str]:
    """Map unambiguous short IDs. Pass all existing targets, or () for inserts only.

    Accepts _Edit snapshots of one explicitly resolved Part. The caller must
    have independently established non-submission and retained project scope.
    No remapping by ordinal, no choice of a different Part from the old cohort.
    """
    try:
        _need(_geometry(before) == _geometry(after), "part_changed")
        left = _token(before.entry, "shared_content_token")
        right = _token(after.entry, "shared_content_token")
        _need((left is None) == (right is None), "content_unconfirmed")
        changed = left != right
        if changed:
            _need(owner298(before.entry) and owner298(after.entry), "content_changed")
        payloads = {}
        old = _events(before, left is not None, payloads)
        new = _events(after, right is not None, payloads)
        if changed:
            mapping = _current298(before, after, old, new)
        else:
            mapping = {}
            removed, added = defaultdict(list), defaultdict(list)
            for key, signature in old.items():
                if key in new:
                    _need(signature == new[key], "content_changed", key)
                    mapping[key] = key
                else:
                    removed[signature].append(key)
            for key, signature in new.items():
                if key not in old:
                    added[signature].append(key)
            _need(removed.keys() == added.keys(), "content_changed")
            for signature, keys in removed.items():
                _need(len(keys) == len(added[signature]), "content_changed")
                if len(keys) == 1:
                    mapping[keys[0]] = added[signature][0]
        for value in ([event_ids] if isinstance(event_ids, str) else event_ids):
            try:
                key = event_id(value, before.part_id)
            except BridgeError as exc:
                raise MatchError("target_missing", str(value)) from exc
            _need(key in old, "target_missing", key)
            if changed and key not in mapping:
                _need(key not in new and old[key][-1] in {v[-1] for v in new.values()}, "target_changed", key)
            _need(key in mapping, "ambiguous_event", key)
        return mapping
    except (AttributeError, KeyError, TypeError, IndexError, OverflowError) as exc:
        raise MatchError("frame_incomplete") from exc
