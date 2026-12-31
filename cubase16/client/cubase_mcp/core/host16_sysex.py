"""Readback for in-place s= rows of apply_16_midi_edit. No setters or retries here."""
from __future__ import annotations

from math import floor, isfinite
import re

from .mailbox import BridgeError, ModalDialogUp

_BUDGET = "sysex_details_budget_exceeded_request_a_narrower_range"


def message(row):
    """A complete byte span. Compact data1 saturates at 65535 on a 65536-byte message."""
    value = row.get("sysex_hex")
    count = row.get("sysex_length", row.get("data1"))
    if (row.get("payload_error") or type(count) is not int or not 0 < count <= 65536
            or not isinstance(value, str) or len(value) != 2 * count
            or not re.fullmatch("[0-9a-fA-F]+", value)):
        return None
    return value.lower()


def recover_budget(edit, events, requested, *, after):
    """One narrow, token-bound read only if unrelated bytes exhausted the optional detail buffer.

    A read frame uses project ticks. The applied frame uses Part-local ticks.
    Never replace an actual mismatch, rebase a write or accept a changed Part.
    """
    from . import batch_scope, host16_reads as R
    targets = {k: events[k] for k in requested if k in events and events[k].get("kind") == "sysex"
               and events[k].get("payload_error") == _BUDGET and events[k].get("sysex_hex") is None}
    if not targets or not getattr(edit, "expected_part", None):
        return
    offset = edit.origin if after else 0
    if not all(R._num(r.get("tick")) for r in targets.values()):
        raise BridgeError("Cannot locate the SysEx details in this Part.", outcome="unknown" if after else "not_submitted")
    ticks = {key: row["tick"] + offset for key, row in targets.items()}
    # midi-tick-core.hpp Filter.accept snaps positions very close to an integer.
    first, last = floor(min(ticks.values())), floor(max(ticks.values()) + 1e-6) + 1
    extra = f":seconds=0:cohort=1:details=1:kinds=sysex:from=t:{first}:to=t:{last}"
    with batch_scope.fresh_reads():
        reply = R.read_parts(edit.session, [edit.ref], edit.only, extra)
    entry, rows, origin = R._part_entry(reply, edit.ref, edit.only)
    found = {r["event_id"]: r for r in rows}
    if (origin != edit.origin or entry.get("expected_part") != edit.expected_part
            or len(found) != len(rows) or entry.get("event_count") != len(events)
            or any(k not in found or found[k].get("kind") != "sysex"
                   or found[k].get("channel") != r.get("channel")
                   or found[k].get("data1") != r.get("data1")
                   or found[k].get("muted") is not r.get("muted")
                   or not R._num(found[k].get("tick")) or abs(found[k]["tick"] - ticks[k]) > 1e-6
                   or found[k].get("sysex_length") != r.get("sysex_length")
                   for k, r in targets.items())):
        raise BridgeError("The MIDI Part or SysEx target changed during detail readback.",
                          outcome="unknown" if after else "not_submitted", request_id=reply.get("id"))
    for key, row in targets.items():
        # Same-tick bursts can exceed the buffer even on a narrow read. Keep
        # the native reason in that case. Never substitute the requested bytes.
        payload = message(found[key])
        if payload is not None:
            row.update(sysex_hex=payload, payload_error=None)


def confirm(item, old, wire, origin):
    """Compare the actual ID-bound result to this row's byte and position intents."""
    fields = dict(field.split("=", 1) for field in wire.split(",")[2:])
    requested = fields.get("hex")
    expected = requested if requested is not None else message(old)
    target = origin + float(fields["tick"]) if "tick" in fields else old["tick"]
    actual = item.get("message_hex")
    item["message_verified"] = bool(expected and actual and expected == actual.lower())
    item["position_verified"] = abs(item["project_tick"] - target) <= .001
    item["message_byte_count_before"] = old.get("sysex_length", old.get("data1"))
    if not item["message_verified"]:
        return item.get("payload_error") or "sysex_bytes_different_or_unavailable"
    if not item["position_verified"]:
        return "sysex_position_differs"
    if type(item["muted"]) is not bool or item["muted"] is not old.get("muted"):
        return "sysex_event_mute_changed"
    return None


def check_batch(edit, before, wires, result, lane):
    """Inspect all requested IDs even after a missing/ambiguous item. No second write."""
    rows, duplicated = {}, set()
    malformed = False
    for row in edit.after:
        key = row.get("event_id") if isinstance(row, dict) else None
        if not isinstance(key, str):
            malformed = True
            continue
        if key in rows:
            duplicated.add(key)
        rows[key] = row
    same = not (malformed or duplicated or result.get("new_event_ids")) and rows.keys() == before.keys()
    detail_error = None
    if same:
        try:
            recover_budget(edit, rows, wires, after=True)
        except ModalDialogUp:
            detail_error = "sysex_detail_read_blocked_by_modal"
        except (BridgeError, OSError, KeyError, TypeError, ValueError, ArithmeticError):
            # This is a failed *read* after native submission. Its transport
            # outcome must never be reported as the outcome of the write.
            detail_error = "sysex_detail_read_failed_or_part_changed"
    checked, unconfirmed = [], {}
    for short, wire in wires.items():
        old, row = before[short], rows.get(short)
        if short in duplicated or row is None or row.get("kind") != old.get("kind"):
            unconfirmed[short] = "event_identity_missing_or_ambiguous"
            continue
        try:
            if type(row.get("tick")) not in (float, int) or not isfinite(row["tick"]):
                raise ValueError("missing position")
            item = lane(dict(row, tick=row["tick"] + edit.origin), edit.origin, edit.grid, edit.tempo)
            if row["kind"] == "sysex":
                reason = confirm(item, old, wire, edit.origin)
                if row.get("channel") != old.get("channel"):
                    reason = "sysex_event_identity_differs"
                if reason == _BUDGET and detail_error:
                    reason = detail_error
                item["in_place"] = same and row.get("channel") == old.get("channel")
                if reason:
                    unconfirmed[short] = reason
            if not same:
                unconfirmed.setdefault(short, "event_set_changed_during_in_place_edit")
            checked.append(item)
        except (KeyError, TypeError, ValueError, ArithmeticError):
            unconfirmed[short] = "invalid_lane_event_readback"
    if unconfirmed:
        first = next(iter(unconfirmed))
        result.update(status="incomplete", failed_batch_outcome="applied", do_not_replay=True,
                      error=f"Applied lane edit with unconfirmed results, including {first} ({unconfirmed[first]}). "
                            "Read the Part again. Do not resubmit this batch.")
    return checked, unconfirmed
