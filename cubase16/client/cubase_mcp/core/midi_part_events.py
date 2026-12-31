"""Build 51 fast MIDI path: ONE `edit_midi_part_events` request for any mix of rows on one Part (capability-gated).

Native grammar (midi-tick-core.hpp):
    edit_midi_part_events:part_id=<hex>[:part_path=a.b.c]:rows=<row>|<row>...
    ins,note,<start>,<length>,<pitch>,<velocity>[,<channel0>[,<release>]]   ins,cc,<start>,<controller>,<value>[,<channel0>]
    del,<id>  move,<id>,<start>  len,<id>,<length>  vel,<id>,<v>  val,<id>,<v>  num,<id>,<n>  ch,<id>,<0..15>  rel,<id>,<v>
Positions use the shared convention (t:<tick>, b:<bar.beat.tick>, s:<seconds>); lengths are ticks (t:<n>) or seconds.
One request = 2 whole-Part walks + one stage call per row, ONE History entry; an unverified result the bridge owns is
undone by the bridge at once. The receipt is released with `retain_midi_part_events` (undo: `undo_midi_part_events`).

Rows per request: the live-proven size only (coordinator rule after the d50 crash). Until build 51 is measured live the
request carries at most ROWS_PER_REQUEST rows; raise it from live evidence (midi_caps.PROVEN_ITEMS).
"""

from __future__ import annotations

from collections.abc import Callable, Sequence
from dataclasses import dataclass
import math
import re
from typing import TYPE_CHECKING, Literal

from . import midi_caps
from .mailbox import BridgeError, MailboxSession
from .tick_inputs import TICK_EDIT_OP, TICK_READ_OP, tick_domain

if TYPE_CHECKING:
    from .host import Part

EDIT_OP, RETAIN_OP, UNDO_OP = TICK_EDIT_OP, "retain_midi_part_events", "undo_midi_part_events"
ROWS_PER_REQUEST = 64          # raised only from live evidence (PROVEN_ITEMS["edit_midi_part_events"])
_ID = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_POS = re.compile(r"(?:t:\d+|b:\d+\.\d+(?:\.\d+)?|s:\d+(?:\.\d+)?(?:e[-+]?\d+)?)")
_LEN = re.compile(r"(?:t:[1-9]\d*|s:\d+(?:\.\d+)?(?:e[-+]?\d+)?)")
Kind = Literal["ins_note", "ins_cc", "ins_program", "ins_pressure", "ins_pitch_bend", "ins_poly_pressure",
               "del", "move", "len", "vel", "val", "num", "ch", "rel", "curve"]
# build 53 (A4): family inserts on the engine. ins,program|pressure,<pos>,<0..127>[,ch]; ins,pitch_bend,<pos>,
# <0..16383>[,ch]; ins,poly_pressure,<pos>,<key>,<0..127>[,ch]
FAMILY_INSERTS = {"ins_program": ("program", 127), "ins_pressure": ("pressure", 127),
                  "ins_pitch_bend": ("pitch_bend", 16383), "ins_poly_pressure": ("poly_pressure", 127)}
INSERT_KINDS = frozenset({"ins_note", "ins_cc", *FAMILY_INSERTS})


def available(project: object) -> bool:
    """The fast path is used only when the bridge advertises the edit, its receipt ops and the tick read."""
    supports = getattr(project, "supports", None)
    return (tick_domain(project, TICK_EDIT_OP) and tick_domain(project, TICK_READ_OP)
            and callable(supports) and supports(RETAIN_OP) is True and supports(UNDO_OP) is True)


@dataclass(frozen=True)
class Row:
    kind: Kind
    event_id: str | None = None
    position: str | None = None     # position wire (tick_inputs.position_wire)
    length: str | None = None       # t:<ticks> or s:<seconds>
    a: int | None = None            # pitch / controller / velocity / value / number / channel0 / release
    b: int | None = None            # insert: velocity (note) or value (cc)
    channel0: int | None = None     # insert: 0..15
    release: int | None = None      # insert note: 0..127

    family: str | None = None
    curve: str | None = None
    xyw: tuple[float, float, float] | None = None

    def wire(self) -> str:
        def small(v, lo, hi, name):
            if type(v) is not int or not lo <= v <= hi:
                raise ValueError(f"{name} must be {lo}..{hi}.")
            return str(v)

        def pos(v):
            if not isinstance(v, str) or not _POS.fullmatch(v):
                raise ValueError(f"Invalid position value {v!r} (t:<tick>, b:<bar.beat.tick> or s:<seconds>).")
            return v

        def length(v):
            if not isinstance(v, str) or not _LEN.fullmatch(v):
                raise ValueError(f"Invalid length value {v!r} (t:<ticks> or s:<seconds>).")
            return v
        if self.kind == "ins_note":
            out = ["ins", "note", pos(self.position), length(self.length), small(self.a, 0, 127, "pitch"),
                   small(self.b, 1, 127, "velocity")]
            if self.channel0 is not None or self.release is not None:
                out.append(small(self.channel0 if self.channel0 is not None else 0, 0, 15, "channel"))
            if self.release is not None:
                out.append(small(self.release, 0, 127, "release velocity"))
            return ",".join(out)
        if self.kind == "ins_cc":
            out = ["ins", "cc", pos(self.position), small(self.a, 0, 127, "controller"), small(self.b, 0, 127, "value")]
            if self.channel0 is not None:
                out.append(small(self.channel0, 0, 15, "channel"))
            return ",".join(out)
        if self.kind in FAMILY_INSERTS:
            word, top = FAMILY_INSERTS[self.kind]
            out = ["ins", word, pos(self.position)]
            if self.kind == "ins_poly_pressure":
                out.append(small(self.a, 0, 127, "note number"))
                out.append(small(self.b, 0, 127, "pressure"))
            else:
                out.append(small(self.a, 0, top, word))
            if self.channel0 is not None:
                out.append(small(self.channel0, 0, 15, "channel"))
            return ",".join(out)
        if not isinstance(self.event_id, str) or not _ID.fullmatch(self.event_id):
            raise ValueError(f"Invalid MIDI event id {self.event_id!r}.")
        if self.kind == "curve":
            if self.family not in ("cc", "pitch_bend", "pressure", "poly_pressure"):
                raise ValueError("Only CC, pitch bend and pressure points carry curves.")
            text = f"curve,{self.event_id},{self.family},{self.curve}"
            if self.curve == "bezier" and self.xyw is not None and len(self.xyw) == 3 and all(
                    math.isfinite(x) and abs(x) <= 3.4028234663852886e38 for x in self.xyw):
                return text + "," + ",".join(format(x,".9g") for x in self.xyw)
            if self.curve in ("linear", "hold") and self.xyw is None:
                return text
            raise ValueError("Use linear, hold, or bezier with finite native (x,y,w).")
        if self.kind == "del":
            return f"del,{self.event_id}"
        if self.kind == "move":
            return f"move,{self.event_id},{pos(self.position)}"
        if self.kind == "len":
            return f"len,{self.event_id},{length(self.length)}"
        bounds = {"vel": (1, 127, "velocity"), "val": (0, 16383, "value"), "num": (0, 127, "pitch/controller"),
                  "ch": (0, 15, "channel"), "rel": (0, 127, "release velocity")}
        lo, hi, name = bounds[self.kind]  # val: 0..127, Pitch Bend 0..16383 (build 52; the bridge checks the kind)
        return f"{self.kind},{self.event_id},{small(self.a, lo, hi, name)}"


def request_wire(part: "Part", rows: Sequence[Row], *, lane_revision=None) -> str:
    if not rows:
        raise ValueError("At least one row is required.")
    path = str(getattr(part, "path", "") or "")
    section = f":part_path={path}" if re.fullmatch(r"\d+(?:\.\d+)*", path) else ""
    if lane_revision is not None:
        if not isinstance(lane_revision,str) or not _ID.fullmatch(lane_revision):
            raise ValueError("Invalid lane revision.")
        section += ":lane_rev=" + lane_revision
    return f"{EDIT_OP}:part_id={part.ref}{section}:rows={'|'.join(r.wire() for r in rows)}"


def _verified(reply: dict, rows: Sequence[Row]) -> bool:
    if reply.get("ok") is not True or reply.get("submitted") is not True or reply.get("effect_verified") is not True:
        return False
    # A recording take or an ambient transaction owns its history. No private receipt.
    from .transaction import take_applied
    if reply.get("recording_take") is True and (not take_applied(reply) or reply.get("history_ownership") is True):
        return False
    grouped = reply.get("recording_take") is True or reply.get("joined_transaction") is True
    if reply.get("history_entries") not in ((None, 0) if grouped else (None, 1)):
        return False
    inserts = sum(1 for r in rows if r.kind in INSERT_KINDS)
    new_ids = reply.get("new_event_ids")
    return not inserts or (isinstance(new_ids, list) and len(new_ids) == inserts)


def edit_part_events(session: MailboxSession, part: "Part", rows: Sequence[Row],
                     checkpoint: Callable[[], None] | None = None, *, lane_revision=None, chain_inserts=False) -> dict:
    """Apply `rows` in requests of the proven size; each request is verified, then its receipt is released.
    A failed request stops the call; requests before it stay applied and are reported."""
    # Build 52: ONE request for the whole edit (contract-tested to 10,000 rows; no per-row fallback). Build 51: 64.
    size = midi_caps.ENGINE_ROWS if midi_caps.engine52(part.project) else midi_caps.batch_cap(part.project, ROWS_PER_REQUEST, EDIT_OP)
    result: dict = {"part_id": part.id, "status": "applied", "requests": [], "new_event_ids": [], "rows": len(rows),
                    "native_path": EDIT_OP}
    # A linear copy may span several existing engine batches. Continue only
    # from the revision that the previous verified insert actually returned.
    chain = chain_inserts and lane_revision is not None and all(r.kind in INSERT_KINDS for r in rows)
    if lane_revision is not None and len(rows) > size and not chain:
        raise ValueError("This lane edit requires a single native request. Reduce the range or split explicitly.")
    for start in range(0, len(rows), size):
        chunk = list(rows[start:start + size])
        if checkpoint is not None:
            checkpoint()
        reply = session.call(request_wire(part, chunk, lane_revision=lane_revision), writes=True, checkpoint=checkpoint)
        rid = str(reply.get("id")) if reply.get("id") is not None else None
        take = reply.get("recording_take") is True
        if reply.get("child_time_kind") == 1:
            result.update(child_time_kind=1, native_time_unit="seconds")
            if reply.get("verification_domain"):
                result["verification_domain"] = reply["verification_domain"]
            if reply.get("projected_ticks_exact") is False:
                result.update(projected_ticks_exact=False, tick_tolerance=1e-6)
        if not _verified(reply, chunk):
            outcome = "not_submitted" if reply.get("submitted") is False else (
                "restored" if reply.get("restored_before_state") is True else "unknown")
            result.update(status="incomplete" if result["requests"] or outcome == "unknown" else "refused", request_id=rid,
                          failed_batch_outcome=outcome, error=reply.get("error") or reply.get("verification_error")
                          or "Cubase did not verify the MIDI edit.")
            # R10-C3 (CODEX P1-4): which rows never took effect (this request onward); unknown -> None
            result["rows_not_applied_from"] = start if outcome in ("not_submitted", "restored") else None
            if isinstance(reply.get("first_difference"), dict):
                result["first_difference"] = dict(reply["first_difference"])
            for key in ("rolled_back", "restored_before_state"):
                if key in reply:
                    result[key] = reply[key]
            if outcome == "unknown":
                result.update(result_unknown=True, automatic_retry_allowed=False)
            elif result["requests"]:
                result["automatic_retry_allowed"] = False
            return result
        inserted = reply.get("new_event_ids") or []
        ordered = reply.get("input_order_event_ids")
        if inserted and isinstance(ordered, list) and len(ordered) == len(inserted) == len(set(inserted)) and set(ordered) == set(inserted):
            inserted = ordered
            result.setdefault("input_order_event_ids", []).extend(ordered)
        result["new_event_ids"] += [str(x) for x in inserted]
        if reply.get("lane_revision"):
            result["lane_revision"] = reply["lane_revision"]
        if reply.get("stored_ticks_exact") is False:
            # Native verify accepted <= kTickNoise. Preserve the qualification and never replay.
            result["stored_ticks_exact"] = False
            result["tick_tolerance"] = 1e-6
        entry = {"edit_request_id": rid, "rows": len(chunk), "row_range": [start, start + len(chunk)]}
        if take or reply.get("joined_transaction") is True:
            entry["recording_take" if take else "joined_transaction"] = True
            result.setdefault("undo_steps", 0)
            if take:
                from .transaction import TAKE_NOTE
                result["recording_note"] = TAKE_NOTE
        else:
            result["undo_steps"] = result.get("undo_steps", 0) + 1
            try:
                kept = session.call(RETAIN_OP, writes=True)
            except BridgeError as exc:
                # The edit itself already succeeded. Losing the retain reply must not
                # make a caller retry these rows or start a second edit.
                entry.update(retain_request_id=str(exc.request_id) if exc.request_id else None)
                result.update(status="incomplete", request_id=rid, failed_batch_outcome="applied_pending",
                              automatic_retry_allowed=False,
                              result_unknown=exc.outcome == "unknown", error=str(exc),
                              rows_not_applied_from=start + len(chunk))
                result["requests"].append(entry)
                return result
            entry["retain_request_id"] = str(kept.get("id")) if kept.get("id") is not None else None
            if rid and kept.get("retained") is True and getattr(session, "history_index", None):
                from .transaction import current
                session.history_index.retain(rid, kept, current())
            if kept.get("ok") is not True:
                result.update(status="incomplete", request_id=rid, failed_batch_outcome="applied_pending",
                              automatic_retry_allowed=False,
                              rows_not_applied_from=start + len(chunk), error=kept.get("error")
                              or "The MIDI edit was verified, but its receipt was not released.")
                result["requests"].append(entry)
                return result
        result["requests"].append(entry)
        if chain and start + len(chunk) < len(rows):
            next_revision = reply.get("lane_revision")
            if not isinstance(next_revision, str) or not _ID.fullmatch(next_revision):
                result.update(status="incomplete", request_id=rid, failed_batch_outcome="not_submitted",
                              error="The previous batch was applied but its lane revision was unavailable. "
                                    "No following batch was sent.", automatic_retry_allowed=False)
                return result
            lane_revision = next_revision
    return result


def _finite_tick(value: float) -> int:
    if not math.isfinite(value) or value < 0 or not float(value).is_integer():
        raise ValueError("Tick lengths are whole, non-negative ticks.")
    return int(value)


def tick_length(ticks: float) -> str:
    n = _finite_tick(float(ticks))
    if n <= 0:
        raise ValueError("A length must be at least one tick.")
    return f"t:{n}"
