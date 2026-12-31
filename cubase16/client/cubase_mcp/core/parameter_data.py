"""Plug-in parameters whose value cell holds a pointer to a block of data (curves, patterns, ...), not a number.

Steinberg's plug-in library hands the raw cell out as "normalized", and its number setter writes over the pointer without a test
(static map modulation-r3, S9). The numerical fallback detects only plausible x64 data cells and never follows them. An empty
pointer reads as 0.0, so this mark can miss one. Written for every plug-in and usable for 15 as it is."""
from __future__ import annotations

import struct

ERROR = "parameter_is_data_not_a_number"
WHY = ("The plug-in reports a data parameter or a value that cannot safely be treated as numeric. "
       "Set it in the plug-in's own window or with a preset.")

CHECKED: set = set()      # (plugin_id, parameter_id) that has shown a number here. 0.0 does not count: an empty pointer reads the same
BLOCKS: dict = {}         # those of them that are data


def _asked(turn) -> set:
    """What this one tool call has looked at, whatever came of it: it is not asked twice."""
    known = getattr(turn, "data_asked", None)
    if known is None:
        known = turn.data_asked = set()
    return known


def forget(match=None) -> None:
    """The plug-in was loaded, removed, listed again or given another preset: what it showed before says nothing now."""
    for key in [k for k in (*CHECKED, *BLOCKS) if match is None or match(k[0])]:
        CHECKED.discard(key)
        BLOCKS.pop(key, None)


def unsure(s, plugin_id, parameter_id) -> bool:
    """16, a bridge without the native guard: is this parameter data? All parameters of one call are asked in one read, and only until
    they have shown a number. A read that fails decides nothing; the write goes to the bridge as before."""
    from . import host16_values, param_display
    from .mailbox import BridgeError
    features = ((getattr(s.only, "status", None) or {}).get("read_chain") or {}).get("plugin_features") or {}
    asked = _asked(s.turn)
    if (features.get("data_parameter_guard_v1") is True or (plugin_id, parameter_id) in CHECKED or (plugin_id, parameter_id) in asked
            or not host16_values.enabled(s.only)):
        return noted(plugin_id, parameter_id) is not None
    together = [pid for pid in dict.fromkeys(getattr(s.turn, "write_ids", None) or ()) if not {(plugin_id, pid)} & (CHECKED | asked)][:256]
    for ids in dict.fromkeys((tuple(together) if parameter_id in together else (parameter_id,), (parameter_id,))):
        try:
            host16_values.read(s, f"{param_display._head(s.project, plugin_id)}:ids={','.join(map(str, ids))}")
            asked.update((plugin_id, pid) for pid in ids)
            break
        except (BridgeError, ValueError):       # one unreadable row spoils a common read: then each for itself
            pass
    asked.add((plugin_id, parameter_id))
    return noted(plugin_id, parameter_id) is not None


def is_data(value) -> bool:
    """A plausible data cell, by bits only. An unusually small number alone is not conclusive."""
    if type(value) is not float:
        return False
    bits = struct.unpack(">Q", struct.pack(">d", value))[0]
    return 0x10000 <= bits < (1 << 48)


def note(turn, plugin_id, row, why=WHY) -> None:
    """Named in the reply of this tool call, and not written until a read shows a number or the plug-in is replaced or listed again."""
    CHECKED.discard((plugin_id, row["id"]))
    known = getattr(turn, "data_parameters", None)
    if known is None:
        known = turn.data_parameters = {}
    BLOCKS[plugin_id, row["id"]] = known[plugin_id, row["id"]] = {"parameter_id": row["id"], "title": row.get("title"), "normalized": None, "data": True, "value_why": why}


def numeric(turn, plugin_id, parameter_id, value=None) -> None:
    """Prefer a fresh numerical read to the process cache of that slot. 0.0 decides nothing: an empty pointer reads 0.0 too."""
    key = (plugin_id, parameter_id)
    _asked(turn).add(key)
    if value is not None and value == 0:
        return
    CHECKED.add(key)
    BLOCKS.pop(key, None)
    known = getattr(turn, "data_parameters", None)
    if known is not None:
        known.pop(key, None)


def noted(plugin_id, parameter_id):
    return BLOCKS.get((plugin_id, parameter_id))


def refusal(parameter_id, why=WHY) -> dict:
    """The answer of a bridge that does not write such a parameter, given before anything is sent."""
    return {"id": 0, "ok": False, "error": ERROR, "param_id": parameter_id, "submitted": False, "write_attempted": False,
            "setter_called": False, "result_unknown": False, "why": why}


def refuse_noted(plugin_id, parameter_ids) -> None:
    """For a lane or a modulation connection: a parameter already seen to be data cannot follow one."""
    from .mailbox import BridgeError
    for pid in parameter_ids:
        if block := noted(plugin_id, pid):
            raise BridgeError(f"Parameter {pid}: {block['value_why']} Nothing was sent.", outcome="not_submitted")


def mark_rows(turn, plugin_id, rows) -> list:
    """The rows of a Channel Strip module, read without the common reader: the same mark, and no number for a pointer."""
    for q in rows:
        if q.get("value_why") == ERROR or is_data(q.get("normalized")):
            q.update(normalized=None, display=None, data=True, value_why=ERROR)
            note(turn, plugin_id, q, WHY)
        elif type(q.get("normalized")) in (int, float):
            numeric(turn, plugin_id, q["id"], q["normalized"])
    return rows
