"""Cubase 16 Instrument Stacks: key range, velocity range and transpose of each layer, and whether it gets MIDI.

project_overview and arrangement_read get `filter` in every layer of instrument_stacks; track_organize(action='set_layer_filters')
writes them. A filter belongs to the layer's position in the stack, not to its track: after a reorder or a move the reply lists
the call that gives every track its earlier filter back. Cubase limits the low and high end by each other; the bridge writes them
in the order that lets a range move, and what Cubase kept is what the reply shows.
"""
from __future__ import annotations

from collections import OrderedDict

from ..musical_notation import midi_to_note_name, parse_pitch
from . import host16_outcomes as O
from . import host16_reads as R
from .mailbox import BridgeError

READ, SET = "inspect_stack_layer_filters", "set_stack_layer_filters"
READ_V1, SET_V1 = "stack_layer_filters_v1", "stack_layer_filters_set_v1"
ACTION = "set_layer_filters"
FIELDS = {"key_low": "kl", "key_high": "kh", "velocity_low": "vl", "velocity_high": "vh", "transpose": "tr"}   # can be set
SHOWN = (*FIELDS, "on")      # Cubase writes `on` again from the layer order, mute and solo: read only
SLOTS = 8                    # Cubase has eight filter slots in a stack
RANGES = {1: ("key", "key_low", "key_high"), 2: ("velocity", "velocity_low", "velocity_high")}
_MOVES = ("reorder", "move_to_folder", "move_to_new_stack")
CONVENTION = "C3 = MIDI 60 (Cubase)"
ON_NOTE = ("on = false: Cubase is not sending the stack's MIDI to this layer now. It is a state, not a mute switch: it was seen on layers "
           "without an instrument, and by code reading the layer order, mute and solo decide it too. It cannot be set here: look at the "
           "layer's instrument and at the mute and solo of the tracks.")
NO_SLOT = f"Cubase has filters for the first {SLOTS} layers of a stack only; this layer has none."
CLOSED = ("track_organize(action='set_layer_filters'): the running bridge does not report this function as open. Nothing was sent. By hand: "
          "select the stack in Cubase and set the layer's range in its Inspector. Or give the layer's own track only the notes it is to play.")
LEFT = ("These tracks left the stack. Their previous key range, velocity range and transpose are listed here. A filter belongs to "
        "the position in the stack, so it no longer applies to them. The layer report did not edit any notes.")
LEFT_OR_PAST = (f"These tracks are no longer among the first {SLOTS} layers: they left the stack or are further down, where Cubase has no "
                "filter. Their previous key range, velocity range and transpose are listed here.")
BY_HAND = "By hand: select the stack in Cubase and set the range in the stack panel of its Inspector."
CLOSED_BY = {       # what the bridge says about the MIDI channel of a stack whose filters it reads and does not set
    "filter_set_not_open_for_this_channel_class": "the stack plays through an instrument channel, and setting the filters there is not opened yet, because no such set has been seen on a live Cubase"}
BYPASSED = ("sends_bypassed: the sends of this stack's MIDI channel are bypassed in Cubase. Filter values can still be read and set, but have no "
            "audible effect until the bypass is off.")
# Reported only: owner and parent of the channel never refuse anything. filter_panel_verified stays false until Cubase's panel was compared.
CHANNEL = ("playback_channel", "filter_access", "filter_panel_verified", "channel_marks", "sends_bypassed", "automation_object")
MEANING = ("The ranges stop notes only. CC, pitch bend and pressure pass to each active layer. "
           "Transpose reports the stored semitones. Playback can still use an earlier pitch. "
           "The order of the key test and audible transposition has not been verified.")
TRANSPOSE_NOTE = ("stored_semitones is the layer's stored control value. transpose_in_use.after is the live note-filter "
                  "value when readable. Neither measures audio. To check the sound, compare the same shared note on an active layer.")
AUTOMATED = ("automation_object present for a layer means its MIDI Modifiers have an automation object. Curves, points, Read/Write and playback are unknown from this flag. A lane may override a value that is "
             "set here. The numbers read back are what the filter value now holds; they do not prove that the layer's filter took them over: play a "
             "note to hear it. A set on this layer may write into, or create, an automation lane, also with Write off; "
             "the undo call brings the stored numbers back but does not remove such points or the lane. Lane creation and playback effects remain unverified.")
AUTOMATION_UNREAD = ("automation_object unreadable for a layer: it is not known whether this layer has an automation object, so an automation lane "
                     "is possible.")
IN_USE = "transpose_in_use reports the current semitone offset in the layer's note filter. This read does not measure audio."
IN_USE_DIFFERS = " It differs from the stored value for {}."
IN_USE_LATER = " Check the current stack and automation before another edit. Never replay an uncertain write."
IN_USE_HAND = (" A requested transpose can resync an eligible note filter even when the stored value already matches. "
               "Check the layer, the shared MIDI track and automation before deciding to edit.")
RECORDED = ("This transpose uses the Cubase edit path. If Write is on for the stack's MIDI track, Cubase can record it as automation. "
            "Read and Write of that track were not read.")
AGAIN = " The transpose was stored already and was sent once more for: {}."
STORED_ONLY = " For transpose, compare transpose_in_use.after with the stored value in the edit receipt."
NEUTRAL = {"key_low": 0, "key_high": 127, "velocity_low": 1, "velocity_high": 127, "transpose": 0}
WRITE_BACK = " To write the earlier values back, send undo as a new track_organize call."
TAKEN = ("These tracks had no filter position before and now have the filter that was already at their place in the stack.",
         " clear_filters is the track_organize call that removes it.")
LOST = " The earlier values under unreadable could not be read."
OUTSIDE = ("The layers of a stack changed since this session last read their filters, and not through track_organize: by hand, or by an undo. "
           "Nothing was refused or written. If the user wants the filters as they are now, leave them.")
UNSURE = (" No earlier values are offered: since an earlier move a layer has had the filter of another position, so it is not known which filter "
          "belongs to which layer. Compare them with what the user wants.")
UNSAVED = ("project_modified_after is false: Cubase does not count this edit as a change of the project, so it may not ask to save. "
           "Save the project to keep the filters.")
NOT_COMPARED = ("These values could not be read before or after this change, so it is not known whether these tracks have another filter "
                "now. Check them with project_overview.")
STAYED = ("Cubase keeps a layer filter with the position in the stack, so these tracks now have another filter. "
          "restore_filters is the track_organize call that gives each track its earlier one back.")


def _served(only, name) -> bool:
    found = (only.status.get("read_chain") or {}).get("project_features")
    return isinstance(found, dict) and found.get(name) is True


def _value(field, value):
    ok = type(value) is bool if field == "on" else type(value) is int
    return value if ok else None


def _shown(row) -> dict:
    """One layer's values as a reply shows them. A value that was not read is null, with its reason."""
    row = row if isinstance(row, dict) else {}
    out = {k: _value(k, row.get(k)) for k in SHOWN}
    # The native switch and activity bit can differ. Both are observations only.
    if type(row.get("on_active")) is bool:
        out["on_active"] = row["on_active"]
    if "transpose_in_use" in row:       # reported beside the stored number. Never compared, set or offered back
        out["transpose_in_use"] = _value("transpose", row["transpose_in_use"])
    for key in ("key_low", "key_high"):
        if out[key] is not None and 0 <= out[key] <= 127:
            out[key + "_note"] = midi_to_note_name(out[key])
    why = row.get("unavailable")
    missing = {k: str((why or {}).get(k) or "not reported") for k in SHOWN if out[k] is None}
    other = [r for r in row.get("other_ranges") or [] if r.get("range") in RANGES]
    for r in other:             # numbers of something else are never shown as a key or a velocity
        what, *keys = RANGES[r["range"]]
        for key in keys:
            out[key] = None
            missing[key] = f"range {r['range']} does not act on the {what} here, but on entry {r.get('target')} of Cubase's target list"
    if other:
        out["other_ranges"] = other
    # Only a MIDI 1 note-on estimate for this build. Preserve the two parameter
    # values for exact edits, automation and restoring previous settings.
    lo, hi = out["velocity_low"], out["velocity_high"]
    if type(lo) is int and type(hi) is int and 1 <= lo <= hi <= 127:
        start = min(lo+1, 127)
        out["midi1_velocity_range_estimate"] = [start, hi] if start <= hi else []
    if missing:
        out["unavailable"] = missing
        if isinstance(row.get("seen"), dict):     # what the bridge found where it expected another class
            missing["seen"] = row["seen"]
    return out


def _automated(marks, slots=None, word="present") -> bool:
    """marks = automation_object of a stack. slots = only these layers. The channel's own word is background: the layer's effect decides."""
    layers = (marks.get("layers") if isinstance(marks, dict) else None) or []
    return any(v == word for n, v in enumerate(layers) if slots is None or n in slots)


def _automation_note(out, marks, slots=None) -> None:
    for word, text in (("present", AUTOMATED), ("unreadable", AUTOMATION_UNREAD)):
        if _automated(marks, slots, word) and text not in out.get("automation_note", ""):
            out["automation_note"] = " ".join(filter(None, (out.get("automation_note"), text)))


def _in_use_note(tracks, after_set=False) -> str:
    return IN_USE + (IN_USE_DIFFERS.format(", ".join(tracks)) + (IN_USE_LATER if after_set else IN_USE_HAND) if tracks else "")


def _lagging(row) -> bool:
    """The layer's note filter was read after the set and does not hold the stored transpose."""
    held = row.get("transpose_in_use")
    held = held.get("after") if isinstance(held, dict) else None
    return type(held) is int and type(row["after"].get("transpose")) is int and held != row["after"]["transpose"]


def _marks(row) -> dict:
    """What the bridge says about the channel of a stack. A bypass switch it could not read is a word, as for the other marks."""
    out = {k: row[k] for k in (CHANNEL if row.get("playback_channel") else ("filter_panel_verified", "sends_bypassed", "automation_object")) if k in row}
    if "sends_bypassed" in out and out["sends_bypassed"] is None:
        out["sends_bypassed"] = "unreadable"
    return {k: v for k, v in out.items() if v is not None}


def _closed(why) -> str:
    known = CLOSED_BY.get(why)
    return (f"The bridge can read the filters of this stack but not set them: {known}. {BY_HAND}" if known else
            f"The filters of this stack could not be read ({why}), so they are not set. {BY_HAND}")


def _bound(reply, project) -> bool:
    return (R._ok_reply(reply, project) and str(reply.get("active_root") or "").lower().removeprefix("0x") == project.root
            and reply.get("active_root_unchanged") is True and isinstance(reply.get("stacks"), list))


def read(call, project) -> dict:
    """{folder ref: {"order": [track refs], "layers": {track ref: values}}}. A stack that was not read has "why"."""
    reply = call(f"{READ}:{project.wire}")
    if not _bound(reply, project) or O.uncertain(reply):
        raise BridgeError(f"{READ}: {(reply or {}).get('error') or 'another project answered'}")
    out, seen = {}, set()
    for stack in reply["stacks"]:
        folder = stack.get("folder_ref") if isinstance(stack,dict) else None
        rows = stack.get("layers") if isinstance(stack,dict) else None
        if (not isinstance(folder,str) or not folder or folder in out or not isinstance(rows,list)
                or len(rows) > SLOTS or "layer_count" in stack and (
                    type(stack["layer_count"]) is not int or min(stack["layer_count"],SLOTS) != len(rows))):
            raise BridgeError(f"{READ}: ambiguous stack identity or slots.")
        order = []
        for n, row in enumerate(rows):
            ref = row.get("track_ref") if isinstance(row,dict) else None
            if (not isinstance(ref,str) or not ref or ref in seen
                    or type(row.get("slot")) is not int or row["slot"] != n):
                raise BridgeError(f"{READ}: missing or ambiguous layer identity.")
            seen.add(ref)
            order.append(ref)
        out[folder] = {"why": stack.get("why"), "order": order,
                       "seen": stack.get("seen"), "count": stack.get("layer_count"), "complete": reply.get("complete") is not False,
                       "layers": {r["track_ref"]: _shown(r) for r in rows}}
        out[folder]["channel"] = _marks(stack)
        if stack.get("filter_set_closed_by"):
            out[folder]["channel"]["filter_set_closed"] = _closed(stack["filter_set_closed_by"])
        if stack.get("playback_channel") == "VstInstrumentMidiChannel" and stack.get("filter_access") == "read_only":
            for row in rows:
                shown = out[folder]["layers"][row["track_ref"]]
                shown.update(playback_channel=stack["playback_channel"], filter_access="read_only",
                             filter_panel_verified=stack.get("filter_panel_verified") is True)
    return out


# ---- what this session last read, per project
# last: the last complete picture, or None. orders: every order of layers this session has seen in a folder, () = none there.
# owed: the filter a layer had before a move and has not got back since.
_SEEN: OrderedDict[str, dict] = OrderedDict()


def _order(found, folder) -> tuple:
    return tuple((found.get(folder) or {"layers": ()})["layers"])


def _moved_folders(last, found) -> list:
    return [folder for folder in {**last, **found} if _order(last, folder) != _order(found, folder)]


def _remember(project_id, found) -> None:
    if not all(stack["complete"] for stack in found.values()):
        return
    mine = _SEEN.setdefault(project_id, {"last": None, "orders": {}, "owed": {}})
    last, owed, orders = mine["last"], mine["owed"], mine["orders"]
    now = {ref: row for stack in found.values() for ref, row in stack["layers"].items()}
    if last is not None:
        was = {ref: row for stack in last.values() for ref, row in stack["layers"].items()}
        for folder in _moved_folders(last, found):
            orders.setdefault(folder, {_order(last, folder)})
            for ref in _order(found, folder):       # a new layer comes without a filter of its own
                owed.setdefault(ref, {k: was[ref].get(k) if ref in was else NEUTRAL[k] for k in FIELDS})
    for folder in {**orders, **found}:
        orders.setdefault(folder, set()).add(_order(found, folder))
    mine["owed"] = {ref: want for ref, want in owed.items() if ref not in now or any(now[ref].get(k) != v for k, v in want.items())}
    mine["last"] = found
    _SEEN.move_to_end(project_id)
    while len(_SEEN) > 8:
        _SEEN.popitem(last=False)


def _written(project_id, folder, order, rows, asked) -> None:
    """A set of this session is part of the last picture. rows, asked = {track ref: values}. If the layers were moved by hand in between,
    only the values that were asked for belong to the track; the others are those of its new position."""
    found = (_SEEN.get(project_id) or {}).get("last") or {}
    last = found.get(folder)
    if last:
        same = list(last["layers"]) == order
        _remember(project_id, {**found, folder: {**last, "layers": {ref: {**row, **{k: v for k, v in rows.get(ref, {}).items() if same or k in asked[ref]}}
                                                                  for ref, row in last["layers"].items()}}})


def _outside(project_id, found, only) -> dict:
    """What to say when the layers of a known stack are others, or in another order, than this session last saw. {} = nothing.
    Values are offered only where the last picture had every filter on its own layer. An order seen before is most likely an undo,
    and that brought the layers back to their filters: silent."""
    mine = _SEEN.get(project_id) or {"last": None}
    last = mine["last"]
    if last is None:
        _remember(project_id, found)
        return {}
    moved, layers = _moved_folders(last, found), {ref for stack in last.values() for ref in stack["layers"]}
    back = any(_order(found, folder) in mine["orders"].get(folder, ()) for folder in moved)
    unsure = bool(mine["owed"].keys() & layers)
    _remember(project_id, found)
    now = {folder: stack for folder, stack in found.items() if folder in last or layers & stack["layers"].keys()}
    if back or not any(folder in last for folder in moved) or any(not stack["complete"] for stack in now.values()):
        return {}
    if unsure:
        return {"layer_filters": {"observation": OUTSIDE + UNSURE}}
    said = _compare(project_id, last, now, only, moved_only=True)
    if said:
        said.setdefault("layer_filters", {})["observation"] = OUTSIDE
    return said


def annotate(call, project, only, tree, out) -> None:
    """Adds `filter` to every layer of out["instrument_stacks"]."""
    stacks = [s for s in out.get("instrument_stacks") or [] if s.get("layers")]
    if not stacks:
        return
    found, why = {}, None
    if _served(only, READ_V1):
        try:
            found = read(call, project)
        except BridgeError as exc:
            if exc.outcome == "unknown":
                raise
            why = str(exc)
    else:
        why = str(tree.get("instrument_stack_layer_values_unavailable") or "this bridge does not read them")
    reasons = {why} if why else set()
    for stack in stacks:
        mine = found.get(stack["track_id"].rpartition(".")[2]) or {}
        expected = [str(x["track_id"]).rpartition(".")[2] for x in stack["layers"][:SLOTS]]
        if mine and (mine["order"] != expected or mine["count"] not in (None, len(stack["layers"]))
                     or any(layer.get("number") != n for n,layer in enumerate(stack["layers"][:SLOTS],1))):
            mine = {}  # A slot follows its position. Never annotate an older tree after a reorder.
        stack.update(mine.get("channel") or {})
        if isinstance(mine.get("seen"), dict):
            stack["layer_filters_seen"] = mine["seen"]
        for layer in stack["layers"]:
            layer["filter"] = mine.get("layers", {}).get(str(layer["track_id"]).rpartition(".")[2])
            if layer["filter"] is None and (layer.get("number") or 0) > SLOTS:
                layer["filter_note"] = NO_SLOT
            elif layer["filter"] is None and why is None:
                reasons.add(str(mine.get("why") or "the stack changed between two reads"))
    if reasons:
        out["layer_filters_unavailable"] = "; ".join(sorted(reasons)) + ". null = not known, not 'no filter'."
    if found:
        out.pop("layer_filters_note", None)     # the stack text for a bridge that does not read them
        out["layer_filter_notes"] = CONVENTION
        out["layer_filter_meaning"] = MEANING
        held = {layer["track_id"]: layer["filter"] for s in stacks for layer in s["layers"] if type((layer["filter"] or {}).get("transpose_in_use")) is int}
        if held:
            out["transpose_in_use_note"] = _in_use_note([track for track, row in held.items() if row["transpose"] not in (None, row["transpose_in_use"])])
        out.update(_outside(project.id, found, only))
        if any((x["filter"] or {}).get("on") is False for s in stacks for x in s["layers"]):
            out["layer_on_note"] = ON_NOTE
        if any(stack.get("sends_bypassed") is True for stack in stacks):
            out["sends_bypassed_note"] = BYPASSED
        for stack in stacks:
            _automation_note(out, stack.get("automation_object"))


# ---- the edit
def available(only, name, args, kwargs) -> bool:
    if name == "track_organize":
        action = args[0] if args else kwargs.get("action")
        return action == ACTION or action in _MOVES and _served(only, READ_V1)
    return name in ("tracks_group_to_folder", "tracks_delete") and _served(only, READ_V1)


def route(name, studio, only, args, kwargs):
    if name == "track_organize" and (args[0] if args else kwargs.get("action")) == ACTION:
        if not _served(only, SET_V1):
            raise BridgeError(CLOSED, outcome="not_submitted")
        layers, checkpoint = kwargs.get("layers"), kwargs.get("checkpoint")
        from ..facade16 import _with_session
        return _with_session(studio, only, f"track_organize({ACTION})", lambda s: _set(studio, s, layers, checkpoint))
    return _moved(name, studio, only, args, kwargs)


def _wanted(row) -> tuple[str, dict]:
    row = row if isinstance(row, dict) else row.model_dump(exclude_none=True)
    fields = {k: row[k] for k in FIELDS if row.get(k) is not None}
    if not fields:
        raise ValueError(f"Layer {row.get('track')!r}: give at least one of {', '.join(FIELDS)}.")
    for key in ("key_low", "key_high"):
        if isinstance(fields.get(key), str):
            fields[key] = parse_pitch(fields[key])
    return row["track"], fields


def arguments(layers):
    if not layers:
        raise ValueError(f"action='{ACTION}' requires layers=[{{track, key_low, key_high, velocity_low, velocity_high, transpose}}].")
    wanted = [_wanted(row) for row in layers]
    exact = set()
    for track, _ in wanted:
        if isinstance(track, str):
            if track in exact:
                raise ValueError(f"{track!r} is listed twice. Give one entry per layer. Nothing was sent.")
            exact.add(track)
    return wanted


def _refusal(reply) -> dict:
    """A refusal with its reason and what can be done instead."""
    if O.phase(reply) != "not_submitted":
        return reply
    if reply.get("error") == "the_filters_of_this_stack_cannot_be_set":
        return {**reply, "error": _closed(reply.get("why")).removesuffix(".")}
    if reply.get("error") == "a_layer_filter_value_is_unavailable":
        return {**reply, "error": f"{reply['error']} ({reply.get('field')}: {reply.get('why')})"}
    return {**reply, "error": f"{reply.get('error')} ({reply['why']})"} if reply.get("why") else reply


def _set(studio, s, layers, checkpoint) -> dict:
    from .batch_scope import fresh_reads
    from .host16_features import stack_table
    wanted = arguments(layers)
    project = s.project
    with fresh_reads():
        tree = s.tree()
    owner, orders = {}, {}
    table = stack_table(tree, project.id)
    unread = (str(tree.get("instrument_stacks_unavailable") or "this bridge does not report the stacks") if table is None else
              "some folders could not be read" if tree.get("instrument_stacks_complete") is False
              or tree.get("instrument_stacks_unread_folders") else None)
    for stack in table or []:
        folder = stack["track_id"].rpartition(".")[2]
        refs = [str(x["track_id"]).rpartition(".")[2] for x in stack["layers"]]
        orders[folder] = refs[:SLOTS]
        for ref in refs:
            owner[ref] = None if ref in owner else folder
    edits: dict[str, dict] = {}
    for track, fields in wanted:
        ref = studio._resolve_track_id(project, {"tree": tree["nodes"]}, track).removeprefix(f"{project.id}.")
        if ref in owner and owner[ref] is None:
            raise BridgeError(f"{track!r} has more than one layer position. Nothing was sent.",
                              outcome="not_submitted")
        if ref not in owner and unread:
            raise BridgeError(f"The Instrument Stacks were not read completely ({unread}), so it is not known whether {track!r} is a "
                              "layer. Nothing was sent.", outcome="not_submitted")
        if ref not in owner:
            raise BridgeError(f"{track!r} is not a layer of an Instrument Stack. project_overview lists the layers under "
                              "instrument_stacks. Nothing was sent.", outcome="not_submitted")
        if ref not in orders[owner[ref]]:
            raise BridgeError(f"{track!r}: {NO_SLOT} Nothing was sent.", outcome="not_submitted")
        if ref in edits.setdefault(owner[ref], {}):
            raise ValueError(f"{track!r} is listed twice. Give one entry per layer. Nothing was sent.")
        edits[owner[ref]][ref] = fields
    out = {"project_id": project.id, "action": ACTION, "status": "no_change", "layers": [], "middle_c_convention": CONVENTION}
    back, steps, waiting = [], [], list(edits)
    for folder, rows in edits.items():
        waiting.remove(folder)
        order = orders[folder]
        wire = ",".join(f"{order.index(ref)}.{FIELDS[k]}.{int(v)}" for ref, fields in rows.items() for k, v in fields.items())
        try:
            reply = s.native(f"{SET}:{project.wire}:folder={folder}:layers={','.join(order)}:edits={wire}",
                             writes=True, checkpoint=checkpoint)
        except BridgeError as exc:
            if not out["layers"] and (exc.outcome != "unknown" or exc.pending_batch or type(exc) is not BridgeError):
                raise
            reply = {"id": exc.request_id, "error": str(exc)}
            if exc.outcome == "not_submitted":
                reply.update(ok=False, submitted=False)
        reply = _refusal(reply)
        if reply.get("sends_bypassed") is True:
            out["sends_bypassed_note"] = BYPASSED
        _automation_note(out, reply.get("automation_object"), {order.index(ref) for ref in rows})
        if not _take(project, reply, folder, rows, out, back, steps, order):
            break
    if waiting:
        out.setdefault("not_changed_tracks", []).extend(f"{project.id}.{ref}" for folder in waiting for ref in edits[folder])
        out["not_sent"] = {"stack_track_ids": [f"{project.id}.{folder}" for folder in waiting],
                           "note": "These stacks came after the one that stopped the edit. Nothing was sent for them."}
    if out.get("result_unknown") is True:
        (_SEEN.get(project.id) or {})["last"] = None
    again = [x["track_id"] for x in out["layers"] if x.get("transpose_sent_again")]
    if again:
        out["transpose_in_use_note"] = out.get("transpose_in_use_note", IN_USE) + AGAIN.format(", ".join(again))
    if out["status"] == "applied" and out.get("effect_not_confirmed_tracks"):
        out["status"] = "stored"        # not "applied": see automation_note
    if back:
        out["undo"] = {"tool": "track_organize", "action": ACTION, "layers": back}
        out["undo_note"] = _undo_note(steps, out.get("result_unknown") is True)
        _batch_event("filters", out["undo"], out.get("result_unknown") is not True and bool(steps) and set(steps) == {(True, True)})
    if any(row.get("submitted") is True and row.get("project_modified_after") is False for row in out.get("stack_receipts") or ()):
        out["save_note"] = UNSAVED
    return out


# ---- a batch: which layer steps ran, in order, also when a step shows only some fields of its result
def _batch_event(kind, undo=None, no_step=False) -> None:       # no_step: both histories were reported unchanged
    from .batch_scope import current
    if (scope := current()) is not None:
        vars(scope).setdefault("_layer_events", []).append((kind, undo, no_step))


def batch_undo(out, scope, writes=lambda tool: True) -> dict:
    """Filter edits are listed in no undo of a batch: their own calls, the last one first, and how they go with moves of layers."""
    events = vars(scope).get("_layer_events") or []
    edits = [n for n, (kind, *_) in enumerate(events) if kind == "filters"]
    if not edits or not isinstance(out, dict):
        return out
    open_ = [(step.get("step"), (item.get("result") or {}).get("undo")) for step in out.get("steps") or () if isinstance(step, dict)
             for item in step.get("items") or (step,) if isinstance(item, dict) and isinstance(item.get("result"), dict)]
    rows = []
    for n in edits:
        at = next((x for x in open_ if x[1] == events[n][1]), None)
        if at:
            open_.remove(at)
        rows.insert(0, {**({"step": at[0]} if at else {}), **events[n][1]})
    moves = [n for n, (kind, *_) in enumerate(events) if kind == "moved"]
    after = any(m > edits[0] for m in moves)
    both = any(any(m < e for m in moves) and any(m > e for m in moves) for e in edits)
    undo, out = out.get("undo"), dict(out)
    whole = isinstance(undo, dict) and undo.get("tool") == "undo_edit"
    if undo == {"reason": "no_verified_inverse"} or isinstance(undo, dict) and isinstance(undo.get("steps"), list):
        rest = [row for row in undo.get("steps") or [] if not (isinstance(row, dict) and row.get("action") == ACTION)]     # each filter call once
        merged = rows + rest if any("step" not in row for row in rows + rest) else sorted(rows + rest, key=lambda row: -row["step"])
        out["undo"], where = {"steps": merged}, "undo.steps"
    else:
        out["layer_filters_undo"], where = {"steps": rows}, "layer_filters_undo.steps"
    said = ("Cubase's Undo does not cover the layer filters: neither history changed with them." if all(events[n][2] for n in edits) else
            "The batch undo does not list the layer filters.")
    said += f" To restore the layer filters, call track_organize with action and layers from each set_layer_filters row in {where}, in this order."
    if where == "undo.steps":       # that list looks complete, so it says what is missing
        said += _unlisted(out, {row.get("step") for row in out["undo"]["steps"]}, sum("step" not in row for row in rows), writes)
    if both and whole and (out.get("history_fold") or {}).get("folded"):
        said += (" Layers were moved before and after a filter step inside one undo step, so no order puts everything back exactly: use undo, "
                 "then read project_overview and set the filters you want.")
    elif after:
        said += " A filter belongs to the position and layers were moved after a filter step: go back in reverse order, so undo that move first."
    elif moves:
        said += " Send them before you undo the earlier move of the layers."
    out["undo_note"] = " ".join(filter(None, (out.get("undo_note"), said)))
    return out


def _unlisted(out, listed, hidden, writes) -> str:
    """The other steps of a batch that may have written. hidden = filter steps that do not show their undo, so their number is not known."""
    def changed(step):
        results = [item.get("result") for item in step.get("items") or (step,) if isinstance(item, dict)]
        return any(not isinstance(result, dict) or result.get("status") != "no_change" and result.get("action") != ACTION for result in results)
    rest = [step for step in out.get("steps") or () if isinstance(step, dict) and step.get("status") not in ("skipped", "deferred")
            and step.get("step") not in listed and writes(step.get("tool")) and changed(step)]
    doubtful = [step for step in rest if step.get("tool") == "track_organize" and "action" not in (step.get("result") or {})]
    if len(doubtful) <= hidden:     # these are the filter steps themselves
        rest = [step for step in rest if step not in doubtful]
    names = ", ".join(f"step {step.get('step')} ({step.get('tool')})" for step in rest)
    return f" Not in this list: {names}. What such a step changed has its own receipt." if names else ""


def _undo_note(steps, unsure) -> str:
    """What this edit's own replies show about Cubase's two histories. steps = (project, MixConsole) unchanged, per stack written."""
    project, mixer = ({row[n] for row in steps} for n in (0, 1))
    if unsure:
        return ("Whether Cubase made an Undo step is not known, because the result of one stack is not known. "
                + "".join(f"The {name} history changed with a stack that was written.{look} " for seen, name, look in (
                    (project, "project", " Look at project_history before you use Undo."), (mixer, "MixConsole", "")) if False in seen)
                + "undo covers only the layers it lists, not unknown_tracks." + WRITE_BACK)
    if project == mixer == {True}:
        return ("Neither the project history nor the MixConsole history changed during this edit, so Cubase's Undo does not cover it."
                + WRITE_BACK)
    said = []
    for seen, name, look in ((project, "project", " Look at project_history before you use Undo."), (mixer, "MixConsole", "")):
        said.append(f"The {name} history changed during this edit, so its Undo may hold a step for it.{look}" if False in seen else
                    f"The {name} history did not change during this edit." if seen == {True} else
                    f"Whether the {name} history changed is not known.")
    return " ".join(said) + WRITE_BACK


def _take(project, reply, folder, rows, out, back, steps, order) -> bool:
    """One stack's answer into the reply. False = stop before the next stack."""
    # A receipt may include genuine "before" rows even if every "after" is null.
    # Preserve the original response as evidence. It does not describe a change.
    def unresolved(reason):
        out.update(O.unknown(reply))
        out["unknown_tracks"] = [f"{project.id}.{r}" for r in rows]
        out["readback_issue"] = f"Stack {project.id}.{folder}: {reason}"
        return False

    if O.uncertain(reply):
        return unresolved("The native outcome is unknown.")
    if O.phase(reply) == "not_submitted":
        why = str(reply.get("error") or "refused")
        if not out["layers"]:
            raise BridgeError(f"The layer filters were not changed: {why}." + (
                " The layers of the stack changed since they were read. Repeat the call." if reply.get("stale") is True else ""),
                outcome="not_submitted", request_id=reply.get("id"))
        out.update(status="incomplete", error=f"The stack {project.id}.{folder} was not changed: {why}.",
                   not_changed_tracks=[f"{project.id}.{r}" for r in rows])
        return False
    # The bridge can stop between two calls and still read everything back. Then before and after are exact for every layer.
    part_way = reply.get("ok") is False and reply.get("submitted") is True and reply.get("result_unknown") is False
    packet = reply.get("layers")
    if packet is None and "active_root" not in reply:
        return unresolved(f"No readback arrived ({reply.get('error') or 'no reason given'}).")
    if (not R._ok_reply({**reply, "ok": True} if part_way else reply, project)
            or reply.get("operation", SET) != SET or reply.get("folder_ref", folder) != folder
            or reply.get("operation") == SET and "folder_ref" not in reply
            or str(reply.get("active_root") or "").lower().removeprefix("0x") != project.root
            or reply.get("active_root_unchanged") is not True
            or not isinstance(packet,list) or len(packet) != len(rows)):
        return unresolved("The readback does not identify the expected project, stack and layers.")
    seen, met = set(), True
    for row in packet:
        ref = row.get("track_ref") if isinstance(row,dict) else None
        if (not isinstance(ref,str) or ref not in rows or ref in seen or type(row.get("slot")) is not int
                or not 0 <= row["slot"] < len(order) or order[row["slot"]] != ref
                or not isinstance(row.get("before"),dict) or not isinstance(row.get("after"),dict)):
            return unresolved("The readback is incomplete or names different layers.")
        seen.add(ref)
        actual = _shown(row["after"])
        untouched = part_way and row["before"] == row["after"]      # a value that has no reading, and had none before
        if not untouched and any(actual[field] is None for field in rows[ref]):
            return unresolved("A requested value could not be read back.")
        met = met and all(actual[k] == value for k,value in rows[ref].items())
    if reply.get("effect_verified") is True if part_way else "effect_verified" in reply and reply["effect_verified"] is not met:
        return unresolved("The native verification flag and observed values disagree.")
    if reply.get("submitted") is False and any(row["before"] != row["after"] for row in packet):
        return unresolved("The host reported no submission but the observed values differ.")
    out["request_id"] = str(reply.get("id"))
    out.setdefault("stack_receipts", []).append({"stack_track_id": f"{project.id}.{folder}",
        "request_id": out["request_id"], **{k: reply[k] for k in (
            "submitted","effect_verified","history_unchanged","mixer_history_unchanged",
            "project_modified_before","project_modified_after","journal_complete","error","gate",
            "edit_closed","host_calls_this_request","stopped_at") if k in reply},
        **_marks(reply)})
    slots = {ref: n for n, ref in enumerate(order)}
    lagging = {row["track_ref"] for row in packet if _lagging(row)}
    unproven = lagging | {ref for ref in rows if _automated(reply.get("automation_object"), {slots[ref]})}      # a value that matches is no proof there
    if unproven and out["stack_receipts"][-1].get("effect_verified") is True:
        out["stack_receipts"][-1]["effect_verified"] = None
    if reply.get("submitted") is True:
        steps.append(tuple(reply[k] if type(reply.get(k)) is bool else None for k in ("history_unchanged", "mixer_history_unchanged")))
    if part_way:
        out.update(status="incomplete", error=f"The bridge stopped part way in the stack {project.id}.{folder}: {reply.get('error')}. All "
                   "its layers were read back: layers lists what changed, not_changed_tracks the rest.")
    for row in reply.get("layers") or []:
        ref = row.get("track_ref")
        if ref not in rows:
            continue
        track, before, after = f"{project.id}.{ref}", _shown(row.get("before")), _shown(row.get("after"))
        if part_way and row["before"] == row["after"] and any(after[k] != v for k, v in rows[ref].items()):
            out.setdefault("not_changed_tracks", []).append(track)
            continue
        entry = {"track_id": track, "filter": after}
        if "transpose" in rows[ref]:
            entry["transpose_readback"] = {"requested_semitones": rows[ref]["transpose"], "stored_semitones": after["transpose"],
                                           "note_filter_matches_stored": None,
                                           "playback_semitones": None, "playback_verified": False}
            out["transpose_note"] = TRANSPOSE_NOTE
        if isinstance(held := row.get("transpose_in_use"), dict):
            entry["transpose_in_use"] = {k: _value("transpose", held.get(k)) for k in ("before", "after")}
            live = entry["transpose_in_use"]["after"]
            if "transpose_readback" in entry and type(live) is int and type(after["transpose"]) is int:
                entry["transpose_readback"]["note_filter_matches_stored"] = live == after["transpose"]
            if any(type(v) is int for v in entry["transpose_in_use"].values()):
                out["transpose_in_use_note"] = _in_use_note([*(x["track_id"] for x in out["layers"] if x.get("transpose_in_use", {}).get("after") not in (
                    None, x["filter"]["transpose"])), *([track] if ref in lagging else [])], after_set=True)
        if isinstance(edited := row.get("transpose_edit"), dict):
            stop = reply.get("stopped_at")
            if (part_way and edited.get("sent_again") is True and isinstance(stop, dict)
                    and stop.get("slot") == row["slot"] and stop.get("field") == "transpose"
                    and reply.get("error") in ("the_value_changed_while_the_edit_began",
                                              "this_layer_filter_is_being_edited_in_cubase")):
                edited = dict(edited, sent_again=False, stopped_before_set=True)
            entry["transpose_edit"] = dict(edited)
        if isinstance(edited, dict) and edited.get("way") == "used" and "transpose_in_use" in entry:
            out["automation_recording_note"] = RECORDED
            if edited.get("sent_again") is True:        # a call was made though the stored number is the same: never no_change
                entry["transpose_sent_again"] = True
                out["status"] = "applied" if out["status"] == "no_change" else out["status"]
        # An end that was not asked for can still move, because Cubase limits the two ends by each other.
        changed = {k: before[k] for k in FIELDS if before[k] is not None and after[k] is not None
                   and before[k] != after[k]}
        stop = reply.get("stopped_at")
        if isinstance(stop, dict) and stop.get("slot") == row["slot"] and stop.get("field") in changed:      # not sent by this call: somebody else changed it
            entry["changed_by_someone_else"] = {stop["field"]: {"before": changed.pop(stop["field"]), "now": after[stop["field"]]}}
        if changed:
            back.append({"track": track, **changed})
            entry["before"] = changed
            if out["status"] == "no_change":
                out["status"] = "applied"
        kept = {k: {"asked": v, "kept": after[k]} for k, v in rows[ref].items() if after[k] != v}
        if kept and part_way:       # not sent, or not kept: the reply does not tell which
            entry["not_as_asked"] = kept
        elif kept:
            entry["not_as_asked"] = kept
            out.update(status="incomplete", note="Cubase kept other values than asked. See not_as_asked." + (
                " An automation lane can have written its own value back: see automation_note." if _automated(
                    reply.get("automation_object"), {row["slot"]}) else ""))
        if row.get("targets_before") is not None:
            out["status"] = "applied" if out["status"] == "no_change" else out["status"]
            entry["range_targets"] = {"before": row["targets_before"], "note": "The ranges of this layer did not act on key and velocity. "
                                      "They were set to key and velocity. undo does not set this back.",
                                      **({"ranges_before": row["before"]["other_ranges"]} if (row.get("before") or {}).get("other_ranges") else {})}
        if ref in lagging or ref in unproven and row["before"] != row["after"]:
            out.setdefault("effect_not_confirmed_tracks", []).append(track)
        out["layers"].append(entry)
    _written(project.id, folder, order, {row["track_ref"]: _shown(row["after"]) for row in packet}, rows)
    return out.get("result_unknown") is not True and "error" not in out


# ---- a move: the filters stay with the positions
def _next(name, studio, only, args, kwargs):
    from importlib import import_module
    from .. import facade16
    from .host16_lane_routes import _ROUTES
    for path, test, handler in _ROUTES.get(name, ()):
        module = import_module("." + path, __package__.rsplit(".", 1)[0])
        if module.__name__ != __name__ and getattr(module, test)(only, name, args, kwargs):
            return getattr(module, handler)(name, studio, only, args, kwargs)
    return facade16.ROUTES[name](studio, only, *args, **kwargs)


def _look(studio, only):
    """(project id, the filters now), or None. A read that fails never stops or changes the move."""
    from ..facade16 import _with_session
    from .batch_scope import fresh_reads
    try:
        with fresh_reads():
            found = _with_session(studio, only, "layer filters", lambda s: (s.project.id, read(s.real.call, s.project)))
        return found if isinstance(found, tuple) else None
    except (BridgeError, ValueError):
        pass
    try:                        # a project without any stack has no filter to miss
        with fresh_reads():
            project_id, tree = _with_session(studio, only, "layer filters", lambda s: (s.project.id, s.tree()))
        if (tree.get("instrument_stacks") == [] and tree.get("instrument_stacks_complete") is True
                and not tree.get("instrument_stacks_unread_folders")):
            return project_id, {}
    except (BridgeError, ValueError, TypeError, AttributeError):
        pass
    return None


def _moved(name, studio, only, args, kwargs):
    before = _look(studio, only)
    out = _next(name, studio, only, args, kwargs)
    if before and not before[1] or not isinstance(out, dict) or out.get("status") == "no_change" or out.get("result_unknown"):
        return out
    after = _look(studio, only) if before else None
    if (after is None or after[0] != before[0]
            or any(not row["complete"] for snap in (before, after) for row in snap[1].values())):
        when = "after" if before else "before"
        out["layer_filters"] = {f"read_{when}": False, "note": f"The layer filters could not be read {when} this change. A filter stays "
                                "with the position in the stack: if Instrument Stack layers moved, check them with project_overview."}
        _batch_event("moved")
        return out
    earlier = _outside(*before, only)       # moved by hand since the last read, before this call
    _remember(*after)
    if any(list(stack["layers"]) != list((after[1].get(folder) or {"layers": ()})["layers"]) for folder, stack in before[1].items()):
        _batch_event("moved")
    out.update(_compare(before[0], before[1], after[1], only, left=name != "tracks_delete"))
    if earlier:
        out["layer_filters_before_this_call"] = earlier
    return out


def _compare(project_id, before, after, only, *, left=True, moved_only=False) -> dict:
    """What the layers of two pictures of the stacks got, lost and can get back. left = name the layers that are gone.
    moved_only: a filter that changed in place was set on purpose and is not listed."""
    out = {}
    was = {ref: row for stack in before.values() for ref, row in stack["layers"].items()}
    place, then = ({ref: (folder, n) for folder, stack in snap.items() for n, ref in enumerate(stack["layers"])}
                   for snap in (before, after))
    restore, read_only, taken, unknown, shut = [], [], [], [], set()

    def compare(ref, *sides):
        """Lists the values of a moved track that one of the two reads does not have. sides = (stack, row)."""
        gaps = {k: str((row.get("unavailable") or {}).get(k) or stack.get("why") or "not reported")
                for stack, row in sides for k in FIELDS if row.get(k) is None}
        if gaps:
            unknown.append({"track": f"{project_id}.{ref}", "unavailable": gaps})
    for folder, stack in after.items():
        for ref, now in stack["layers"].items():
            old = was.get(ref) or {}
            if not old:
                compare(ref, (stack, now))
                found = {k: now[k] for k in FIELDS if now[k] not in (None, NEUTRAL[k])}
                if found:
                    taken.append({"track": f"{project_id}.{ref}", **found})
                    if now.get("filter_access") == "read_only":
                        shut.add(f"{project_id}.{ref}")
                continue
            if place[ref] != then[ref]:
                compare(ref, (before[place[ref][0]], old), (stack, now))
            elif moved_only:
                continue
            diff = {k: old[k] for k in FIELDS if old.get(k) is not None and now[k] is not None
                    and old[k] != now[k]}
            # A layer belongs to its current slot. Never offer an unqualified
            # playback value as an automatic restore recipe on another layer.
            if old.get("filter_access") == "read_only" or now.get("filter_access") == "read_only":
                changes = {k: old[k] for k in (*SHOWN, "on_active") if old.get(k) is not None
                           and now.get(k) is not None and old[k] != now[k]}
                if changes:
                    read_only.append({"track": f"{project_id}.{ref}", "before": changes,
                                      "after": {k: now[k] for k in changes},
                                      "playback_before": old.get("playback_channel"),
                                      "playback_after": now.get("playback_channel")})
            elif diff:
                restore.append({"track": f"{project_id}.{ref}", **diff})
    here = {ref for stack in after.values() for ref in stack["layers"]}
    gone = [{"track": f"{project_id}.{ref}", **{k: row[k] for k in FIELDS if row[k] not in (None, NEUTRAL[k])}} for ref, row in was.items()
            if left and ref not in here and any(row[k] not in (None, NEUTRAL[k]) for k in FIELDS)]
    lost = [{"track": f"{project_id}.{ref}", "unavailable": gaps} for ref, row in was.items() if left and ref not in here and (
        gaps := {k: str((row.get("unavailable") or {}).get(k) or before[place[ref][0]].get("why") or "not reported")
                 for k in FIELDS if row.get(k) is None})]
    if gone or lost:
        past = any((stack.get("count") or 0) > SLOTS for stack in after.values())
        out["filters_left_behind"] = {"layers": gone, **({"unreadable": lost} if lost else {}),
                                      "note": (LEFT_OR_PAST if past else LEFT) + (LOST if lost else "")}
    closed = "" if _served(only, SET_V1) else " This bridge cannot send it yet."
    report = {}
    if restore:
        report.update(note=STAYED + (STORED_ONLY if any("transpose" in row for row in restore) else "") + closed, restore_filters={"tool": "track_organize", "action": ACTION, "layers": restore})
    if taken:
        report["taken_over"] = {"layers": taken, "note": TAKEN[0]}
        clear = [{"track": row["track"], **{k: NEUTRAL[k] for k in row if k in NEUTRAL}} for row in taken if row["track"] not in shut]
        if clear:
            report["taken_over"]["note"] += TAKEN[1] + (STORED_ONLY if any("transpose" in row for row in clear) else "") + closed
            report["taken_over"]["clear_filters"] = {"tool": "track_organize", "action": ACTION, "layers": clear}
        if shut:
            report["taken_over"].update(read_only_tracks=sorted(shut))
            report["taken_over"]["note"] += (" The bridge cannot set the filters of read_only_tracks: clear them by hand in the stack "
                                             "panel of Cubase's Inspector.")
    if unknown:
        report["not_compared"] = {"layers": sorted(unknown, key=lambda row: row["track"]),
                                  "note": NOT_COMPARED + (" restore_filters does not contain them." if restore else "")}
    if report:
        out["layer_filters"] = report
    if read_only:
        report = out.setdefault("layer_filters", {})
        report["read_only_changes"] = read_only
        report["note"] = ("A playback layer was read only. Compare its before/after values in the stack Inspector. "
                          "No filters were written by this report.")
        if restore:
            report["note"] += " restore_filters covers only the other listed layers."
            if not _served(only, SET_V1):
                report["note"] += " This bridge cannot send it yet."
    return out
