"""Cubase 16 copy path for the common D156+ Music model, including 16 inline insert flags.
The caller owns creation and settlement. Only differing explicit controller shapes can need a second command.
"""
from __future__ import annotations

from dataclasses import dataclass, field, replace
from collections import Counter, defaultdict
from math import isfinite
from struct import pack
from types import SimpleNamespace
import re

from . import batch_scope, host16_reads as R, host16_writes as W
from .mailbox import BridgeError
from .part_duplicate import Music
from .recovery import exact_tick


@dataclass
class _Music16(Music):
    # One field per source event within each typed list. Keep the shared
    # note_meta (15 post-insert mute path) empty: 16 inserts flags atomically,
    # then checks them with the native result, including coincident notes.
    insert_flags: dict = field(default_factory=lambda: {"notes": [], "controls": [], "lanes": []})
    # Local to a single read. Source and destination IDs are never interchangeable.
    event_ids: set = field(default_factory=set)
    stored_rows305: int = 0
    curve_ids: dict = field(default_factory=dict)

    def validate_wire(self):
        # 15's _lane_input knows four typed lanes. A SysEx is a byte string
        # with no channel and is validated by read() and the native s+ parser.
        Music.validate_wire(
            replace(self, lanes=[r for r in self.lanes if r[0][0] != "sysex"]))


def _explicit(row):
    """The native curve owner emits float32 xyw with nine significant digits."""
    shape = row.get("curve")
    if not isinstance(shape, dict) or shape.get("reason"):
        return None
    kind = shape.get("shape")
    if kind in ("linear", "hold"):
        return row["kind"], kind, None
    if kind == "bezier":
        xyw = tuple(shape.get(k) for k in "xyw")
        if all(type(x) in (int, float) and isfinite(x) for x in xyw):
            try:
                pack("3f", *xyw)
            except OverflowError:
                return None
            return row["kind"], kind, xyw
    return None


def _shape_key(curve):
    return (curve[1], pack("3f", *curve[2]) if curve[2] else None) if curve else None


def _read_curve(music, slot, row):
    from .part_duplicate import _clear_shape_gap
    music.curve_ids[slot] = row["event_id"]
    if curve := _explicit(row):
        music.curves[slot] = curve
        _clear_shape_gap(music, row["kind"])


def _linear16(entry):
    # host16_midi_clock16.inc emitTimeBase observes the owner. The Part's
    # content must independently be in seconds (host16_midi_read.inc).
    return ((entry.get("time_base") or {}).get("domain_type") == 1
            and entry.get("time_source") == "stored_seconds_through_the_tempo_map")


def read(session, part, include_controls, *, verify_seconds=False):
    from .part_duplicate import _edges, _lane
    from .host16_part_fill import _record_score304
    def frame(seconds):
        reply = R.read_parts(session.real, [part.ref], session.only, f":seconds={int(seconds)}:details=1")
        return R._part_entry(reply, part.ref, session.only)[:2]
    entry, rows = frame(verify_seconds)
    # An ordinary musical source keeps one seconds-free read. A linear source
    # follows the same two reads as 15. Its destination can be on either clock.
    if not verify_seconds and _linear16(entry):
        token = entry.get("expected_part")
        entry, rows = frame(True)
        if not _linear16(entry) or (token and entry.get("expected_part") != token):
            raise BridgeError("The linear MIDI Part changed during copy planning. No Part created.",
                              outcome="not_submitted")
        verify_seconds = True
    bounds = R._bounds(entry)
    if bounds is None or entry.get("event_count") != len(rows):
        raise BridgeError("Cubase did not return the full Part and its bounds.", outcome="not_submitted")
    out = _Music16(bounds["project_start_tick"], bounds["project_end_tick"], [], [])
    _record_score304(out, entry)
    out.stored_rows305 = len(rows)
    if verify_seconds:
        requested = rows if include_controls else [r for r in rows if r["kind"] == "note"]
        out.linear_edges = _edges({"bounds":entry["bounds"], "rows":requested}, include_sysex=True)
    extended = set((session.only.status["read_chain"]["midi_features"].get("extended_rows") or ()))
    for r in rows:
        kind, tick = r["kind"], r["tick"]
        if kind != "note" and not include_controls:
            continue
        out.event_ids.add(r["event_id"])
        muted = r["muted"]
        if muted and "insert_mute" not in extended:
            out.missing[kind + "_mute"] += 1
            muted = False
        if kind == "note":
            release = r.get("release_byte")
            if type(release) is not int or not 0 <= release <= 127 or "note_rel" not in extended:
                out.unverified["release_velocity"] += 1
                release = None
            if r.get("note_expression"):
                out.missing["note_expression"] += 1
            out.notes.append((r["data1"], r["data2"], r["channel"] + 1, tick, r["length_tick"]))
            out.insert_flags["notes"].append((muted, release))
        elif kind == "cc":
            out.controls.append((r["data1"], r["data2"], r["channel"] + 1, tick))
            out.insert_flags["controls"].append((muted, None))
            out.unverified["cc_curve_shape"] += 1
            _read_curve(out, ("cc", len(out.controls)-1), r)
        elif kind == "sysex":
            data = r.get("sysex_hex")
            if ("s_insert" not in extended or r.get("payload_error") or not isinstance(data, str)
                    or len(data) > 2 * 65536 or not re.fullmatch("f0(?:[0-9a-f]{2})*f7", data.lower())
                    or r.get("sysex_length", r["data1"]) != len(data) // 2):
                out.missing["sysex"] += 1
                continue
            out.lanes.append((("sysex", -1), data.lower(), 0, tick))
            out.insert_flags["lanes"].append((muted, None))
        elif "f_insert" in extended:
            prior = len(out.lanes)
            _lane(out, kind, r["data1"], r["data2_normalized"], r["channel"], tick)
            if len(out.lanes) > prior:
                out.insert_flags["lanes"].append((muted, None))
                if kind != "program":
                    _read_curve(out, ("lane", prior), r)
        else:
            out.missing[kind] += 1
    if len(out.notes) + len(out.controls) + len(out.lanes) > W.MAX_ROWS:
        raise BridgeError(f"One Cubase 16 edit takes {W.MAX_ROWS} events.", outcome="not_submitted")
    return out


def _commands(edit, music):
    rows = []
    for group in ("notes", "controls", "lanes"):
        for item, (muted, release) in zip(getattr(music, group), music.insert_flags[group], strict=True):
            key, value, channel, tick, *length = item
            local = W._wire_tick(edit.local(tick, group))
            if group == "notes":
                line = f"n+,{local},{W._wire_tick(W._exact(length[0]))},{key},{value},{channel-1}"
                if release is not None:
                    line += f",rel={release}"
            elif group == "controls":
                line = f"c+,{local},{key},{value},{channel-1}"
            elif key[0] == "sysex":
                line = f"s+,{local},{value}"
            else:
                line = f"f+,{key[0]},{local},{value},{channel-1}"
                if key[0] == "poly_pressure":
                    line += f",{key[1]}"
            if muted:
                line += ",mute=1"
            rows.append(line)
    return rows


def _observed(edit, music, ids, bindings=None):
    """Compare native flags with actual new rows, preserving multiplicity.
    Use their stored coordinates to carry fractional CC and lane rounding into
    the normal independent readback of part_duplicate.populate.
    """
    by_id = {r["event_id"]: r for r in edit.after}
    requested, observed = defaultdict(list), defaultdict(list)
    for group in ("notes", "controls", "lanes"):
        for index, (item, flags) in enumerate(zip(getattr(music, group), music.insert_flags[group], strict=True)):
            key, value, channel, t, *length = item
            if group == "notes":
                kind = "note"
            elif group == "controls":
                kind = "cc"
            else:
                kind, key = key
            slot = ("cc" if group == "controls" else "lane", index)
            requested[(kind, key, value, channel, *flags)].append(((t, *length), slot))
    for ident in ids:
        r = by_id.get(ident)
        if not r:
            return None
        kind = r["kind"]
        key = r["data1"] if kind in ("note", "cc", "poly_pressure") else -1
        value = r["data1"] if kind == "program" else r.get("sysex_hex") if kind == "sysex" else r["data2"]
        ch = 0 if kind == "sysex" else r["channel"] + 1
        release = r.get("release_byte") if kind == "note" and "note_rel" in edit.extended else None
        observed[(kind, key, value, ch, r.get("muted"), release)].append(
            ((edit.origin + r["tick"], r["length_tick"]) if kind == "note" else (edit.origin + r["tick"],), ident))
    if requested.keys() != observed.keys() or len(set(ids)) != len(ids):
        return None
    mapped = {}
    for key, wanted in requested.items():
        actual = observed[key]
        if len(wanted) != len(actual):
            return None
        for (expected, slot), (stored, eid) in zip(sorted(wanted), sorted(actual)):
            if bindings is not None and key[0] in ("cc", "pitch_bend", "pressure", "poly_pressure"):
                bindings[(*key, stored[0])].append((slot, eid))
            if key[0] == "note" and not exact_tick(stored[1], expected[1]):
                return None
            if not exact_tick(stored[0], expected[0]):
                if (key[0] == "note" or abs(stored[0] - expected[0]) > 0.00050000001
                        or not exact_tick(mapped.setdefault(expected[0], stored[0]), stored[0])):
                    return None
    return mapped


def bind_copy(edit, target, music, proof):
    """Check only the scope needed by this copy, without an additional project traversal."""
    created, receipt = proof
    def stop(why):
        raise BridgeError("A Part may already exist. "+why+" No events were submitted. Do not repeat the copy.",
                          outcome="not_submitted")
    if (created.get("status")!="applied" or any(created.get(k) for k in
            ("result_unknown","session_changed","do_not_replay","state_unknown","receipt_pending"))):
        stop("The creation result is not settled.")
    part=created.get("part_id") or (created.get("part") or {}).get("id")
    if (not isinstance(part,str) or part!=target.id or receipt.get("source_part_id")==part
            or edit.part_id!=part or edit.ref!=target.ref or target.project.id!=edit.project.id
            or created.get("project_id",edit.project.id)!=edit.project.id):
        stop("Project or Part identity changed.")
    track_id=receipt["target_track_id"]
    node=edit.node if edit.node is not None else target.node
    if (created.get("track_id",track_id)!=track_id or not isinstance(node,dict)
            or node.get("event_ref",target.ref)!=target.ref
            or f"{edit.project.id}.{node.get('parent_event_ref')}"!=track_id):
        stop("The new Part moved to another track.")
    bounds=R._bounds(edit.entry)
    if not bounds or not all(exact_tick(bounds[key], expected) for key,expected in
            [("project_start_tick",music.start),("project_end_tick",music.end)]):
        stop("The new Part was moved or resized.")
    binding=created.get("creation_binding")
    required=edit.features.get("creation_binding_v1") is True
    data444=None
    if edit.guarded:
        if edit.cohort is not None:
            if edit.cohort[1]!=frozenset([edit.ref]):
                stop("The new Part shares its event list with another Part.")
            data444=edit.cohort[0]
        else:
            # read_parts and the plan retain the actual partial group status.
            # Read-only tree holes outside the destination don't invalidate
            # the factory's exact empty list, placement or history receipt.
            data444=edit.entry.get("empty_sole_visible_data_token")
            if (not required or not isinstance(binding,dict) or binding.get("factory_data_matches") is not True
                    or not isinstance(data444,str) or not re.fullmatch(r"[1-9a-f][0-9a-f]{0,15}",data444)):
                stop("Cubase did not confirm a separate destination event list.")
    if required or "creation_binding" in created:
        if not isinstance(binding,dict) or not edit.guarded or not data444:
            stop("The creation binding is missing.")
        if (binding.get("data_token")!=data444
                or not W._part_token(binding.get("content_token"))
                or binding["content_token"]!=edit.entry.get("empty_content_token")
                or not W._part_token(binding.get("history_token"))
                or not W._part_token(edit.expected_part)):
            stop("The creation history or the empty Part no longer matches.")
        # The plan compares this against a fresh history, then the conditional native
        # submission rechecks the history, the owner path, siblings and content.
        edit.creation_history=binding["history_token"]

def compare_destination(result, planned, observed, mixed):
    """Check the independent read against actual identities and explicit curve data."""
    if not mixed or not isinstance(observed, _Music16):
        return None
    inserted = set(mixed.get("new_event_ids") or ())
    if not inserted.issubset(observed.event_ids):
        return "The independent Part read no longer contains all event IDs of this insertion."
    result["event_ids_verified"] = len(inserted)
    omitted = result.get("events_not_copied")
    if omitted:
        from .host16_part_fill import _score_only305
        if _score_only305(omitted):
            from .aci_errors import receipt
            risk = receipt(mixed)
            if risk.hold or risk.partial:
                result.update(risk.flags())
                return "The MIDI insertion has an unresolved receipt. Do not repeat the copy."
            # Even identical source and destination score counts cannot cancel
            # out. This writer submitted MIDI only into an empty destination.
            if observed.missing:
                result["unexpected_destination_content"] = dict(observed.missing)
                return "The destination Part gained unsupported content or flags. Do not repeat the copy."
            expected = len(planned.notes) + len(planned.controls) + len(planned.lanes)
            if not expected or len(inserted) != expected or observed.stored_rows305 != expected:
                return "The independent Part count differs from the requested MIDI. Do not repeat the copy."
            # Separate the score from the MIDI coverage failure check. The
            # normal flag, value, curve, tick and bounds checks still run.
            result["_score_omissions305"] = result.pop("events_not_copied")
    if not planned.curves:
        return None
    groups = mixed.get("_curve_groups16")
    if not groups:
        result.setdefault("events_unverified", {})["controller_curve_identity"] = len(planned.curves)
        return None
    slots = {eid: slot for slot, eid in observed.curve_ids.items()}
    current = mixed.get("_new_curve_ids16", {})
    verified, disputed = Counter(), []
    for signature, pairs in groups:
        kind, number, value, channel, mute, _, tick = signature
        expected = Counter(_shape_key(planned.curves.get(slot)) for slot, _ in pairs)
        expected.pop(None, None)
        if not expected:
            continue
        ids = [current.get(eid, eid) for _, eid in pairs]
        actual = Counter()
        for eid in ids:
            if eid not in slots:
                return "A copied controller identity is no longer attached to the same lane."
            group, i = slot = slots[eid]
            family = "controls" if group == "cc" else "lanes"
            key, val, ch, t = getattr(observed, family)[i]
            record = ("cc", key) if group == "cc" else key
            if (record != (kind, number) or (value, channel) != (val, ch) or
                    observed.insert_flags[family][i][0] != mute or not exact_tick(tick, t)):
                return "The identity of a copied MIDI point now refers to different event data."
            actual[_shape_key(observed.curves.get(slot))] += 1
        unknown = actual.pop(None, 0)
        matched = sum((expected & actual).values())
        verified[kind] += matched
        lost = sum(expected.values()) - matched
        if not lost:
            continue
        unknown = min(unknown, lost)
        for label, count in (("events_unverified", unknown), ("events_not_copied", lost - unknown)):
            if count:
                table = result.setdefault(label, {})
                table[kind+"_curve_shape"] = table.get(kind+"_curve_shape", 0) + count
        def describe(curve):
            return (({"shape": curve[1], "bezier_xyw": list(curve[2])} if curve[2] else {"shape": curve[1]})
                    if curve else {"shape": None})
        disputed.append({"kind": kind, "project_tick": tick, "event_ids": ids,
                         "requested": [describe(planned.curves.get(slot)) for slot, _ in pairs],
                         "observed": [{"event_id": eid, **describe(observed.curves.get(slots[eid]))} for eid in ids],
                         "unverified": unknown, "different": lost - unknown})
        if lost > unknown:
            result["do_not_replay"] = True
    result["curves_verified"] = sum(verified.values())
    result["curves_by_kind"] = dict(verified)
    if disputed:
        result["curve_differences"] = disputed
    return None


def copied_flags_match(planned, observed, mapped):
    """Combine each value and its own flags *before* sorting identical-time notes."""
    if not isinstance(observed,_Music16):
        return False
    def rows(music,group,predicted):
        out=[]
        if len(getattr(music,group))!=len(music.insert_flags[group]):
            return None
        for row,flags in zip(getattr(music,group),music.insert_flags[group]):
            key,value,channel,t,*length=row
            if predicted and group!="notes":
                t=mapped.get(t,t)
            mute,release=flags
            out.append(((key,value,channel,mute,-1 if release is None else release),t,*length))
        return sorted(out)
    for group in ("notes","controls","lanes"):
        a,b=rows(planned,group,True),rows(observed,group,False)
        if a is None or b is None or len(a)!=len(b):
            return False
        if any(x[0]!=y[0] or len(x)!=len(y) or not all(exact_tick(v,w) for v,w in zip(x[1:],y[1:])) for x,y in zip(a,b)):
            return False
    return True


def _copy_curves(edit, music, result, reply, bindings, checkpoint):
    """Use the already verified insertion image. Only write verified IDs that differ."""
    from . import host16_midi_program as program
    current = edit._inserted()
    deferred = Counter()
    plan, ids = [], []
    for signature, pairs in bindings.items():
        kind, number, value, channel, mute, _, tick = signature
        wanted = [music.curves.get(slot) for slot, _ in pairs]
        known = sum(bool(curve) for curve in wanted)
        if not known:
            continue
        # A host may reorder points, or round two ticks into the same instant.
        # Mixed shapes in such a group require an independent multiset comparison,
        # never ordinal event pairing.
        if len({_shape_key(curve) for curve in wanted}) != 1:
            deferred["coincident_points"] += known
            continue
        _, shape, xyw = wanted[0]
        point = SimpleNamespace(curve=shape, bezier_xyw=xyw)
        for _, eid in pairs:
            now = current.get(eid)
            if not now or not _explicit(now):
                deferred["no_explicit_destination_curve"] += 1
            elif program._same_shape(point, now):
                continue
            elif ("curve" not in edit.extended or kind != "cc" and "curve_"+kind not in edit.extended):
                deferred["shape_edit_not_advertised"] += 1
            elif (not edit.expected_part or not edit.guarded or edit.features.get("edit_context_v1") is not True):
                deferred["no_bound_curve_pass"] += 1
            else:
                # finish_curves uses the two data fields only for its collision check.
                plan.append((point, kind, tick, channel, (number, mute), value))
                ids.append({"id": eid})
    if deferred:
        result["curve_readback_only"] = dict(deferred)
    result["_curve_groups16"] = list(bindings.items())
    if not plan:
        return
    out = program._shape(result, "added", ids)
    out["batches"] = list(out["batches"])
    program.finish_curves(edit, out, reply, plan, checkpoint)
    if "curve_edit" in out:
        result["curve_edit"] = out["curve_edit"]
    if out["status"] != "applied":
        result.update(status="incomplete", do_not_replay=True, automatic_retry_allowed=False,
                      failed_stage="controller_curves", error=out.get("error") or "Curve edit not confirmed.")
        for name in ("failed_batch_outcome","result_unknown","pending_receipt","curve_request_not_submitted",
                     "curve_request_id","modal_windows"):
            if name in out:
                result[name] = out[name]
        return
    # An authorized shared split can regenerate IDs. Only use the explicit
    # remap preserved by finish_curves, never the order of the target event list.
    if "new_event_ids_at_insert" in out:
        old, new = out["new_event_ids_at_insert"], out["new_event_ids"]
        if len(old) != len(new) or len(set(new)) != len(new):
            result.update(status="incomplete", do_not_replay=True, failed_stage="controller_curves",
                          error="The current Part no longer identifies every inserted event.")
            return
        result["_new_curve_ids16"] = dict(zip(old, new, strict=True))
        result["new_event_ids"] = new


def write_copy(session, target, music, checkpoint, *, proof=None):
    if not (music.notes or music.controls or music.lanes):
        return None
    with batch_scope.fresh_reads():
        edit = W._Edit(session.real, session.only, target.id, "part_duplicate")
        if edit.rows:
            raise BridgeError("The new Part is no longer empty. No events were inserted.", outcome="not_submitted")
        if proof is not None:
            bind_copy(edit, target, music, proof)
        rows = _commands(edit, music)
        reply = edit.apply(rows, checkpoint)
        result = edit.result(reply, rows)
        if result["status"] != "applied":
            return result
        bindings = defaultdict(list) if music.curves else None
        mapped = _observed(edit, music, result["new_event_ids"], bindings)
        if mapped is None:
            return {**result, "status": "incomplete", "failed_batch_outcome": "applied", "do_not_replay": True,
                    "error": "Copied MIDI data, mute, release, or event identity differs in the native readback."}
        if bindings:
            _copy_curves(edit, music, result, reply, bindings, checkpoint)
        return {**result, "cc_roundtrips": mapped, "cc_mapping_source": "read_midi_parts.stored_tick"}

