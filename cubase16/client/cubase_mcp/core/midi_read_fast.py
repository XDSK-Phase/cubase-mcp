"""Build-51 fast MIDI read: ONE `read_midi_parts` request per Part replaces `inspect_midi_family_context_snapshot`
(12.7 s per call on the d50 Parts) for whole-Part note / CC reads. Capability-gated (midi_part_events.available);
returns None when it does not apply (old bridge, editor-selection scope) so the legacy read runs unchanged.

Native reply (midi-part-tick.inc): parts[i] = {part_id, ok, origin:{tick,bbt,seconds}, rows:[[event_id, kind, channel,
data1, data2_normalized, tick, length_tick, bbt, seconds, length_seconds, release_byte, note_expression, muted]],
event_count, returned}. `tick` is the PROJECT tick (linear events project each absolute endpoint separately); data2 is the host's 7-bit
normalized value (encode7 in midi-tick-core.hpp), decoded here back to 0..127.
Results keep the legacy shapes (start_tick part-local, project_start_tick / project_end_tick / project_tick) and add
`native_path: "read_midi_parts"` and per-row `bbt` / `seconds` from the bridge."""

from __future__ import annotations

import math
from typing import TYPE_CHECKING

from . import midi_caps, midi_part_events as mpe
from .mailbox import BridgeError, MailboxSession
from .tick_inputs import TICK_READ_OP, bbt3_to_cubase, read_midi_parts_wire

if TYPE_CHECKING:
    from .host import Part

COLUMNS = ["event_id", "kind", "channel", "data1", "data2_normalized", "tick", "length_tick", "bbt", "seconds",
           "length_seconds", "release_byte", "note_expression", "muted"]
# R1-C2: Cubase 16 lets the user rename controller messages. A bridge may append columns after COLUMNS (e.g.
# "controller_name") or send a {number: displayed name} map; both are optional and never replace the number.
_NAME_COLUMNS = ("controller_name", "display_name", "name")
_NAME_MAPS = ("controller_names", "cc_names", "controller_display_names")


def _columns_ok(columns: object) -> bool:
    return (isinstance(columns, list) and columns[:len(COLUMNS)] == COLUMNS
            and all(isinstance(c, str) for c in columns))


def host_controller_names(*sources: object) -> dict[int, str]:
    """{controller number: displayed name} from any reply / Part entry that carries one (tolerant)."""
    names: dict[int, str] = {}
    for source in sources:
        if not isinstance(source, dict):
            continue
        for key in _NAME_MAPS:
            table = source.get(key)
            items = table.items() if isinstance(table, dict) else (
                ((r.get("controller", r.get("number")), r.get("name")) for r in table if isinstance(r, dict))
                if isinstance(table, list) else ())
            for number, name in items:
                try:
                    n = int(number)
                except (TypeError, ValueError):
                    continue
                if 0 <= n <= 127 and isinstance(name, str) and name.strip():
                    names.setdefault(n, name.strip())
    return names


def row_controller_name(row: dict, names: dict[int, str]) -> str | None:
    for key in _NAME_COLUMNS:
        value = row.get(key)
        if isinstance(value, str) and value.strip():
            return value.strip()
    number = row.get("data1")
    return names.get(number) if type(number) is int else None


def decode7(norm: float) -> int:
    """Inverse of the bridge's encode7: v <= 64 -> v/128, else (v-64)/126 + 0.5."""
    if not isinstance(norm, (int, float)) or not math.isfinite(norm):
        raise BridgeError("Cubase returned a non-finite MIDI value.")
    v = norm * 128.0 if norm <= 0.5 else (norm - 0.5) * 126.0 + 64.0
    return max(0, min(127, int(round(v))))


def _tick(value) -> int | float:
    return int(value) if isinstance(value, (int, float)) and float(value).is_integer() else value


def read_part(session: MailboxSession, part: "Part", kinds: list[str] | None, controllers: list[int] | None = None,
              *, cohort: bool = False, seconds: bool = True) -> dict | None:
    """One read_midi_parts request. Build 52 adds `bounds` and `shared_copy` (cohort=True: one track-tree walk);
    on build 52 the cohort walk is skipped unless asked for. Build 51 never gets the cohort key.
    kinds=None requests a complete census, including SysEx on bridges without an explicit SysEx filter."""
    if not mpe.available(part.project):
        return None
    if cohort and not midi_caps.engine52(part.project):
        return None  # shared-copy facts need build 52
    key = cohort if midi_caps.engine52(part.project) else None
    reply = session.call(read_midi_parts_wire([part.ref], kinds=kinds, controllers=controllers, seconds=seconds, cohort=key))
    census = kinds is None and controllers is None
    # A rejected read grammar can use the family snapshot. Never turn a transport exception,
    # project switch, bad Part ID or ambiguous outcome into another attempt.
    if census:
        if (reply.get("read_only") is False or reply.get("project_touched") is True
                or reply.get("submitted") is True or reply.get("result_unknown") or reply.get("outcome") == "unknown"):
            raise BridgeError("Cubase did not confirm a read-only MIDI census.", request_id=reply.get("id"))
        if (reply.get("ok") is False and reply.get("error") == "unknown_kind"
                and reply.get("project_touched") is False):
            return None
    parts = reply.get("parts")
    columns = reply.get("columns")
    if (reply.get("ok") is not True or not _columns_ok(columns)
            or not isinstance(parts, list) or len(parts) != 1 or not isinstance(parts[0], dict)):
        raise BridgeError(f"Cubase could not read the MIDI Part: {reply.get('error') or 'incomplete read_midi_parts reply'}",
                          request_id=reply.get("id"))
    entry = parts[0]
    # These errors are positive evidence of an incompatible timeline. A legacy
    # read that assumes event ticks cannot safely reinterpret this Part.
    if (entry.get("part_id")==part.ref and entry.get("ok") is False
            and (entry.get("child_time_kind")==1 or str(entry.get("error")).startswith("linear_")
                 or entry.get("error") in ("unsupported_midi_part_time_descriptor", "midi_context_origin_descriptor_mismatch",
                "midi_part_tempo_mapper_profile_mismatch"))):
        raise BridgeError(f"Cubase could not resolve this Part's time base: {entry.get('error') or 'linear_frame_missing'}.",
                          request_id=reply.get("id"))
    if (entry.get("ok") is False and entry.get("part_id") == part.ref and isinstance(entry.get("error"), str)
            and (not census or (entry["error"] in ("event_block_unreadable", "unknown_kind")
                                and reply.get("project_touched") is False))):
        # Live d52 (build 52.1): a Part with 2,000 notes + 2,000 CC answered event_block_unreadable (nothing read,
        # project untouched). The caller then reads / edits that Part the legacy way.
        return None
    rows = entry.get("rows")
    if (entry.get("ok") is not True or entry.get("part_id") != part.ref or not isinstance(rows, list)
            or entry.get("returned") != len(rows) or (census and entry.get("event_count") != len(rows))
            or any(not isinstance(r, list) or len(r) != len(columns) for r in rows)):
        raise BridgeError(f"Cubase could not read the MIDI Part: {entry.get('error') or 'incomplete rows'}",
                          request_id=reply.get("id"))
    origin = (entry.get("origin") or {}).get("tick")
    if not isinstance(origin, (int, float)):
        raise BridgeError("Cubase did not return the Part's tick origin.", request_id=reply.get("id"))
    if entry.get("child_time_kind") == 1:
        def number(value):
            return type(value) in (float, int) and math.isfinite(value)
        if (entry.get("time_source") != "native_seconds_projected_by_endpoints" or not number(origin)
                or (seconds and (entry.get("seconds_source") != "stored_seconds_witnessed_against_host_getters"
                                 or not number(entry["origin"].get("seconds"))))
                or any(not number(r[5]) or (seconds and not number(r[8])) or (r[1] == "note" and
                     (not number(r[6]) or r[6] < 0 or (seconds and (not number(r[9]) or r[9] < 0)))) for r in rows)):
            raise BridgeError("Cubase did not verify this linear Part's event endpoints.", request_id=reply.get("id"))
    shapes = {}
    for c in entry.get("curves") or ():
        if not isinstance(c, list) or len(c) not in (2, 5) or not isinstance(c[0], str):
            raise BridgeError("Incomplete MIDI curve metadata.")
        name = {0: "linear", 1: "bezier", 2: "hold"}.get(c[1])
        if name and ((len(c) == 5) == (name == "bezier")):
            shapes[c[0]] = {"curve": name, **({"bezier_xyw": c[2:]} if name == "bezier" else {})}
        else:
            shapes[c[0]] = {"curve_status": "no_explicit_store" if c[1] == -1 else "unknown"}
    out = {"origin": origin, "rows": [dict(zip(columns, r)) | shapes.get(r[0], {}) for r in rows], "request_id": reply.get("id"),
            "lane_revision": entry.get("lane_revision"), "time_base": entry.get("time_base"),
            "origin_seconds": entry["origin"].get("seconds"),
            **{k:entry[k] for k in ("parent_time_kind","child_time_kind","time_source","seconds_source") if k in entry},
            "bounds": entry.get("bounds"), "shared_copy": entry.get("shared_copy")}
    names = host_controller_names(reply, entry)
    if names:
        out["controller_names"] = names
    return out


def unshared_rows(session: MailboxSession, part: "Part", kinds: list[str], *, allow_shared=False) -> dict | None:
    """Build 52 pre-edit read: rows + Part bounds + shared-copy cohort in ONE request (replaces the legacy
    inspect_midi_part_linked_cohort / family snapshot reads). Callers opt into edits on the common event list."""
    read = read_part(session, part, kinds, cohort=True)
    if read is None:
        return None
    shared = read.get("shared_copy") or {}
    if shared.get("scanned") is not True or type(shared.get("is_shared")) is not bool or (not allow_shared and shared["is_shared"]) or part.ref not in (shared.get("cohort_part_ids") or []):
        raise BridgeError("This operation needs an unshared Part or a bridge with the mixed MIDI event editor." if shared.get("is_shared") else "Cubase could not read the Part's shared-copy facts.",
                          request_id=read.get("request_id"))
    read["by_id"] = {r["event_id"]: r for r in read["rows"]}
    return read


def affected(part, read):
    shared = read.get("shared_copy") or {}
    if not shared.get("is_shared"):
        return {}
    return {"shared_copy":shared,"affected_part_ids":[part.project.id+"."+p for p in shared.get("cohort_part_ids",())]}


def snapshot(session: MailboxSession, part: "Part", kinds: tuple[str, ...]) -> dict | None:
    """Legacy `inspect_midi_family_context_snapshot` shape for Notes / CC planning reads (ids, values, stored local
    ticks) from ONE read_midi_parts request. Only callers that read Notes / CC alone use it (opt-in `fast_kinds`)."""
    if any(k not in ("note", "cc") for k in kinds):
        return None
    read = read_part(session, part, list(kinds))
    if read is None:
        return None
    events, notes, ccs = [], 0, 0
    for r in read["rows"]:
        # This private shape is the tick-planning adapter, also consumed by
        # cooperation.verify_notes and planned_note_ticks. Keep the historical
        # *_native keys in ticks so they can be added to content_origin_tick.
        local = _tick(r["tick"] - read["origin"])
        if r["kind"] == "note":
            notes += 1
            events.append({"event_id": r["event_id"], "kind": 1, "note_pitch": r["data1"],
                           "release_velocity": r.get("release_byte"),
                           "note_velocity_projection": decode7(r["data2_normalized"]), "channel_zero_based": r["channel"],
                           "stored_start_native": local, "stored_length_native": _tick(r["length_tick"] or 0)})
        elif r["kind"] == "cc":
            ccs += 1
            events.append({"event_id": r["event_id"], "kind": 2, "CC_number": r["data1"],
                           "CC_value_integer_projection": decode7(r["data2_normalized"]), "channel_zero_based": r["channel"],
                           "stored_start_native": local})
    return {"id": read["request_id"], "ok": True, "native_path": TICK_READ_OP, "content_origin_tick": _tick(read["origin"]),
            **({"native_time_unit":"seconds", "timing_unit":"part_local_projected_tick",
                "content_origin_seconds":read["origin_seconds"]}
               if read.get("child_time_kind")==1 else {}),
            "payload": {"events": events, "complete": True, "event_count": len(events)},
            "note_count": notes if "note" in kinds else None, "cc_count": ccs if "cc" in kinds else None}


def _base(part: "Part", read: dict) -> dict:
    out = {"part_id": part.id, "part_name": part.node.get("name"), "complete": True, "timing_unit": "part_local_native_tick",
           "content_origin_tick": _tick(read["origin"]), "native_path": TICK_READ_OP}
    if parent := part.node.get("parent_event_ref"):
        out["track_id"] = f"{part.project.id}.{parent}"
    # d58py (d11): part_duplicate needs the legacy `part_bounds`; build 52's read_midi_parts reply carries the stored
    # Part start/end ticks itself (bounds.source = stored_Part_primary_start_length_pinned_getters).
    bounds = read.get("bounds") if isinstance(read.get("bounds"), dict) else {}
    start, end = ((bounds.get(k) or {}).get("tick") if isinstance(bounds.get(k), dict) else None for k in ("start", "end"))
    if type(start) in (int, float) and type(end) in (int, float) and math.isfinite(start) and math.isfinite(end) and end >= start:
        out["part_bounds"] = {"project_start_tick": _tick(start), "project_end_tick": _tick(end),
                              "content_origin_tick": _tick(read["origin"])}
    if read.get("time_base") is not None:
        out["time_base"] = read["time_base"]
    if read.get("child_time_kind") == 1 or read.get("parent_time_kind") == 1:
        out.update({k: read[k] for k in ("parent_time_kind","child_time_kind","time_source","seconds_source") if k in read})
        if read.get("child_time_kind") == 1:
            out.update(timing_unit="part_local_projected_tick", native_time_unit="seconds")
        if read.get("origin_seconds") is not None:
            out["content_origin_seconds"] = read["origin_seconds"]
        if "part_bounds" in out:
            for key in ("start","end"):
                if (s := bounds[key].get("seconds")) is not None:
                    out["part_bounds"][f"project_{key}_seconds"] = s
    if read.get("lane_revision") is not None:
        out["lane_revision"] = read["lane_revision"]
    return out


def notes(session: MailboxSession, part: "Part", *, include_mute: bool = False) -> dict | None:
    read = read_part(session, part, ["note"])
    if read is None:
        return None
    out = []
    for r in read["rows"]:
        if r["kind"] != "note":
            continue
        start, length = r["tick"], r["length_tick"] or 0
        # This is the note flag in the same native snapshot, never the Part/track state.
        out.append({**({"muted": r["muted"]} if include_mute and type(r.get("muted")) is bool else {}),
                    **({"release_velocity": r["release_byte"]} if type(r.get("release_byte")) is int else {}),
                    "id": r["event_id"], "pitch": r["data1"], "velocity": decode7(r["data2_normalized"]),
                    "channel": r["channel"] + 1, "start_tick": _tick(start - read["origin"]), "duration_ticks": _tick(length),
                    "project_start_tick": _tick(start), "project_end_tick": _tick(start + length),
                    **({"duration_seconds":r["length_seconds"], "end_seconds":r["seconds"]+r["length_seconds"]}
                       if read.get("child_time_kind")==1 else {}),
                    "bbt": bbt3_to_cubase(r["bbt"]), "seconds": r["seconds"]})
    return _base(part, read) | {"notes": out, "note_count": len(out)}


def controls(session: MailboxSession, part: "Part", controller: int | None = None) -> dict | None:
    read = read_part(session, part, ["cc"], [controller] if controller is not None else None)
    if read is None:
        return None
    out = []
    names = read.get("controller_names") or {}
    for r in read["rows"]:
        if r["kind"] != "cc" or (controller is not None and r["data1"] != controller):
            continue   # keyed by controller NUMBER: a user-renamed controller (Cubase 16) still matches
        point = {**{k: r[k] for k in ("curve", "bezier_xyw", "curve_status") if k in r},
                 "id": r["event_id"], "controller": r["data1"], "value": decode7(r["data2_normalized"]),
                 "channel": r["channel"] + 1, "start_tick": _tick(r["tick"] - read["origin"]),
                 "project_tick": _tick(r["tick"]), "bbt": bbt3_to_cubase(r["bbt"]), "seconds": r["seconds"]}
        if host_name := row_controller_name(r, names):
            point["controller_name"] = host_name
            point["controller_name_source"] = "host"
        out.append(point)
    return _base(part, read) | {"controls": out, "control_count": len(out)}
