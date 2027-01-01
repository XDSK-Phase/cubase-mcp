"""Cubase 16: parameters of a track modulator whose value is a block of data, not a number (sealed map modulation-r3, S9).

The Shaper's "Curve" (200) keeps a pointer to its points where other parameters keep a number, and the plug-in's number setter
writes over it without a test. A number written there would very likely crash Cubase; the number read there means nothing."""
from __future__ import annotations

from .mailbox import BridgeError

SHAPER, FOLLOWER = "FA926116218E9D4EB7A6521FD796780B", "99E97C464B60431E8CD41256A4BE9956"
DATA = {SHAPER: {200: "Curve"}, FOLLOWER: {30: "Live View Data"}}
TITLES = {pid: title for rows in DATA.values() for pid, title in rows.items()}
WHY = {200: "For Shaper use plugin_slot_control(action='inspect_curve' or 'set_curve', section='Modulators', "
            "channel=..., slot_index=...). Pass curve=[[0,-1],[0.25,1,-0.5],[1,-1]] to set_curve.",
       30: "The Envelope Follower's Live View Data is data for its display, not a number."}
NAMES = {200: "Shaper", 30: "Envelope Follower"}


def _wanted(ref):
    if isinstance(ref, str) and not ref.strip().isdecimal():
        name = " ".join(ref.split()).casefold()
        return next((pid for pid, title in TITLES.items() if title.casefold() == name), None)
    return int(ref) if isinstance(ref, (int, str)) and int(ref) in TITLES else None


def _instance_class(r, parsed):
    """Resolve one occupied slot by the same evidence as mixer_read. No extra request."""
    from .host16_features import _class_of_modulator, plugin_id_of
    project, _, native = parsed["ch"].rpartition(".")
    pid, _, rest = project.partition(".")
    thread, _, root = rest.partition(".")
    if (not root or not isinstance(r, dict) or r.get("ok") is not True or r.get("audit", False) is not False
            or r.get("active_root_unchanged", True) is not True
            or str(r.get("active_root") or "").lower().removeprefix("0x") != root
            or str(r.get("pid", pid)) != pid or str(r.get("thread", thread)) != thread):
        return None
    channels = r.get("channels")
    selected = [ch for ch in channels if isinstance(ch, dict) and ch.get("track_id") == native] if isinstance(channels, list) else []
    mod = selected[0].get("modulators") if len(selected) == 1 else None
    slots = mod.get("slots") if isinstance(mod, dict) else None
    if not isinstance(slots, list):
        return None
    found = [row for row in slots if isinstance(row, dict) and type(row.get("slot")) is int and row["slot"] == int(parsed["slot"])]
    if len(found) != 1 or found[0].get("occupied") is not True:
        return None
    row = found[0]
    if plugin_id_of({**row, "section": "modulator", "track_id": native}, project) != parsed[0]:
        return None
    return _class_of_modulator(row, r)


def data_ids(s, plugin_id) -> dict | None:
    """{parameter_id: title} of the data parameters of this modulator; None when its class could not be read. Only a slot of the
    Modulators section is asked: any other plug-in has none here, whatever it answers."""
    from ..facade import _PLUGIN_ID_RE
    parsed = _PLUGIN_ID_RE.fullmatch(plugin_id or "")
    if not parsed or parsed["kind"] != "modulator":
        return {}
    known = getattr(s.turn, "modulator_data", None) or {}
    if plugin_id not in known:
        native, cid = parsed["ch"].rpartition(".")[2], None
        try:
            r = s.native(f"inspect_track_modulators:serial={native.rpartition('-')[2]}")
            cid = _instance_class(r, parsed)
        except BridgeError as exc:
            if getattr(exc, "host_exited", False):
                raise
        known = {**known, plugin_id: DATA.get(cid, {}) if cid is not None else None}
        s.turn.modulator_data = known
    return known[plugin_id]


def hit(s, plugin_id, refs) -> list[int]:
    """Which of these parameter IDs or names are data on this instance. Asks Cubase only when one could be."""
    maybe = [_wanted(ref) for ref in refs] if ".modulator." in str(plugin_id) else []
    if not any(pid is not None for pid in maybe):
        return []
    data = data_ids(s, plugin_id)
    return [pid for pid in dict.fromkeys(maybe) if pid in (TITLES if data is None else data)]


def why(s, plugin_id, pid) -> str:
    if data_ids(s, plugin_id) is None:
        return (f"The class of the modulator in this slot could not be read. Parameter {pid} is data on a {NAMES[pid]} and an ordinary number "
                "elsewhere, so it is not written until the class is known. Read mixer_read(fields=['modulators']) and try again.")
    return WHY[pid]


def refuse(s, plugin_id, refs) -> None:
    for pid in hit(s, plugin_id, refs):
        raise BridgeError(f"{why(s, plugin_id, pid)} Nothing was sent.", outcome="not_submitted")


def mark(s, plugin_id, rows) -> list:
    """The rows of a page or of values by ID, with the data parameters of this modulator marked. An empty curve reads 0.0, which
    the general mark (parameter_data) does not see."""
    from .parameter_data import ERROR
    found = hit(s, plugin_id, [r.get("id") for r in rows if isinstance(r, dict) and type(r.get("id")) is int])
    for r in rows if found and data_ids(s, plugin_id) is not None else ():      # an unread class: only the general mark decides on a read
        if isinstance(r, dict) and r.get("id") in found:
            r.update(value_why=ERROR, data_why=WHY[r["id"]], normalized=None)
    return rows


def split(s, plugin_id, parameters):
    """(the parameters that can be set, what to report about the others). All of them data: refused, nothing sent."""
    found = set(hit(s, plugin_id, [p.parameter_id for p in parameters]))
    rest = [p for p in parameters if _wanted(p.parameter_id) not in found or not found]
    if found and not rest:
        raise BridgeError(f"{why(s, plugin_id, min(found))} Nothing was sent.", outcome="not_submitted")
    return rest, [{"parameter_id": pid, "reason": why(s, plugin_id, pid)} for pid in sorted(found)]
