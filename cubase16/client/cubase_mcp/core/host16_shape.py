"""Cubase Shaper envelope. Modify only the native C8 record in current SDK state."""
from __future__ import annotations

import math
import struct
import zlib

SHAPER = "FA926116218E9D4EB7A6521FD796780B"
_PREFIX = bytes.fromhex("00004028030000200000007f")
_NODE = struct.Struct("<fffI")
_MAX = 16 * 1024 * 1024


def _check(ok, reason):
    if not ok:
        raise ValueError(reason)


def _document(component):
    _check(len(component) > 16 and component[:12] == _PREFIX and
           int.from_bytes(component[12:16], "little") == len(component) - 16, "Unknown Shaper state.")
    decoder = zlib.decompressobj()
    try:
        raw = decoder.decompress(component[16:], _MAX + 1)
    except zlib.error as exc:
        raise ValueError("Incomplete Shaper state.") from exc
    _check(len(raw) <= _MAX and decoder.eof and not decoder.unused_data
           and not decoder.unconsumed_tail, "Invalid Shaper data size.")
    pos = 0

    def take(n):
        nonlocal pos
        _check(0 <= n <= len(raw) - pos, "Incomplete Shaper record.")
        pos += n
        return raw[pos-n:pos]

    def size():
        return int.from_bytes(take(4), "little")

    def key():
        n = size()
        _check(2 <= n <= 128, "Invalid parameter name.")
        b = take(n)
        _check(b[-1] == 0, "Incomplete parameter name.")
        return b[:-1]

    for name in (b"ModFXDoc", b"params"):
        _check(size() == 1 and key() == name and take(4) == b"\x02\x00\x06\x00",
               "Unsupported Shaper document.")
    count = size()
    _check(0 < count <= 512, "Invalid Shaper parameter table.")
    curve, seen = None, set()
    for _ in range(count):
        name = key()
        _check(name not in seen, "Duplicate Shaper parameter.")
        seen.add(name)
        tag = take(2)
        if tag == b"\x08\x00":
            take(size())
        elif tag == b"\x02\x00" and take(2) == b"\x07\x00":
            start = pos
            record = take(size())
            if name == b"C8":
                curve = (raw[:start], record, raw[pos:])
        else:
            raise ValueError("Unsupported Shaper record type.")
    _check(pos == len(raw) and curve and curve[1][:4] == b"\x02\x00\x00\x00",
           "Cannot identify a Shaper v2 envelope.")
    return curve


def _scalar(x, lo, text):
    _check(type(x) in (int, float) and lo <= x <= 1, text)
    return float(x)


def normalize(points):
    """One complete drawing. A node stores the curvature of its outgoing segment."""
    _check(isinstance(points, list) and len(points) >= 2, "Provide a curve from x=0 to x=1.")
    out = []
    for i, item in enumerate(points):
        if isinstance(item, (tuple, list)) and len(item) in (2, 3):
            item = dict(zip(("x", "y", "bend"), item))
        _check(isinstance(item, dict) and item.keys() <= {"x", "y", "bend"},
               f"curve[{i}] takes x, y and optional bend, or [x, y, bend].")
        x = _scalar(item.get("x"), 0, f"curve[{i}].x must be in 0..1.")
        y = _scalar(item.get("y"), -1, f"curve[{i}].y must be in -1..1.")
        bend = _scalar(item.get("bend", 0), -1, f"curve[{i}].bend must be in -1..1.")
        _check(not out or out[-1]["x"] <= x, "List the points in time order.")
        out.append(dict(x=x, y=y, bend=bend))
    _check(out[0]["x"] == 0 and out[-1]["x"] == 1, "The two outer points must be at 0 and 1.")
    _check(out[-1]["bend"] == 0, "Set the bend on the left point of a segment.")
    return out


def read_points(component):
    _, record, _ = _document(component)
    _check(len(record) >= 4 + 2 * _NODE.size and (len(record) - 4) % _NODE.size == 0,
           "Incomplete Shaper envelope.")
    out, x = [], 0.0
    for duration, y, bend, flag in _NODE.iter_unpack(record[4:]):
        _check(0 <= duration <= 1 and -1 <= y <= 1 and -1 <= bend <= 1
               and flag == 0, "Unsupported Shaper node type or range.")
        out.append(dict(x=min(x, 1.0), y=y, bend=bend))
        x += duration
    _check(duration == 0 and math.isclose(x, 1.0, abs_tol=2e-6), "Incomplete Shaper timeline.")
    out[-1]["x"] = 1.0
    return out


def same(a, b):
    return len(a) == len(b) and all(abs(l[k] - r[k]) <= 2e-7 for l, r in zip(a,b)
                                   for k in ("x", "y", "bend"))


def replace_points(component, points):
    norm = normalize(points)
    previous = read_points(component)
    left, old, right = _document(component)
    nodes = bytearray(old[:4])
    for i, node in enumerate(norm):
        width = norm[i+1]["x"] - node["x"] if i+1 < len(norm) else 0.
        if (len(norm) == len(previous) and node["x"] == previous[i]["x"]
                and (i+1 == len(norm) or norm[i+1]["x"] == previous[i+1]["x"])):
            width = _NODE.unpack_from(old, 4 + i * _NODE.size)[0]
        _check(width == 0 or _NODE.unpack(_NODE.pack(width,0,0,0))[0] > 0, "Two points are closer than Shaper resolution.")
        nodes += _NODE.pack(width, node["y"], node["bend"], 0)
    if nodes == old:
        return component
    body = left + struct.pack("<I", len(nodes)) + nodes + right
    _check(len(body) <= _MAX, "Shaper state exceeds the SDK transfer limit.")
    payload = zlib.compress(body, 3)
    return _PREFIX + struct.pack("<I", len(payload)) + payload


def edit_container(raw, points, *, script=None):
    """One unambiguous component of a fresh Comp/Cont snapshot, in existing order."""
    from . import host16_preset_file as files
    info = files.inspect_container(raw)
    _check(info["class_id"] == (SHAPER if script is None else MODSCRIPTER), "The module type changed.")
    magic, version, cid, end = files.HEADER.unpack_from(raw)
    chunks, table = [], bytearray(raw[end:end+8])
    pos = files.HEADER.size
    count = struct.unpack_from("<I", raw, end + 4)[0]
    limit = end + 8 + count * files.ENTRY.size
    _check(len(raw) == limit and count in (1, 2), "Expected a fresh SDK snapshot.")
    for tag, at, size in files.ENTRY.iter_unpack(raw[end+8:limit]):
        _check(at == pos if tag == b"Comp" else tag == b"Cont", "Unexpected state order.")
        data = raw[at:at+size]
        if tag == b"Comp":
            data = replace_points(data, points) if script is None else replace_script(data, script)
        chunks.append(data)
        table.extend(files.ENTRY.pack(tag, pos, len(data)))
        pos += len(data)
    return b"".join([files.HEADER.pack(magic, version, cid, pos), *chunks, table])

MODSCRIPTER = "419414D4DA3E5BD98F699EDA551B7DEE"


def _script_range(component):
    _check(component[:12] == b"tssm\x01\0\0\0\x11\0\0\0" and len(component) >= 168,
           "Unknown ModScripter document.")
    start = 16 + 17 * 8
    size = struct.unpack_from("<Q", component, start)[0]
    end = start + 8 + size
    _check(end + 8 <= len(component), "Incomplete ModScripter document.")
    return start, end


def text_of(component):
    start, end = _script_range(component)
    return component[start+8:end].decode("utf-8")


def script_source(script):
    _check(isinstance(script, str) and script.strip() and "\0" not in script,
           "Supply the music script text for Cubase ModScripter.")
    raw = script.encode("utf-8")
    _check(len(raw) <= _MAX, "Script exceeds the native SDK transfer size.")
    return raw


def replace_script(component, script):
    start, end = _script_range(component)
    raw = script_source(script)
    _check(len(component) - (end-start-8) + len(raw) <= _MAX, "ModScripter state exceeds the SDK transfer size.")
    return component[:start] + struct.pack("<Q", len(raw)) + raw + component[end:]


def _component(snapshot):
    from . import host16_preset_file as files
    comp = files.validate_snapshot(snapshot, requested=True).get("Comp")
    _check(comp, "The SDK did not return a stable modulator state.")
    return comp


class Change:
    """Use the exact PP1 state captured by the guarded PP2 edit, including its controller."""

    def __init__(self, path, action, curve, script):
        self.path, self.action = path, action
        self.curve, self.script = curve, script
        self.cid = SHAPER if curve is not None else MODSCRIPTER
        self.after = self.before = None

    def prepare(self, snapshot):
        from . import host16_preset_file as files
        self.before = _component(snapshot)
        raw = edit_container(files.pack(snapshot), self.curve, script=self.script)
        with self.path.open("xb") as f:
            f.write(raw)
        return files.inspect_file(self.path)

    def observe(self, snapshot):
        self.after = _component(snapshot)

    def finish(self, state):
        out = {k: v for k, v in state.items() if k not in {
            "native_reply", "preset_file", "comparison", "before", "after", "prepare_request_id",
            "independent_read_request_id", "preset_applied", "before_archive", "archive_sha256",
            "independent_matches_native", "matches_file"
        }}
        out["action"] = self.action
        if state.get("status") not in ("applied", "unchanged"):
            if "before_archive" in state:
                out["before_archive"] = state["before_archive"]
            return out
        current = self.after if self.after is not None else self.before if state.get("already_at_target") else None
        try:
            _check(current is not None, "Missing final component state.")
            if self.curve is not None:
                points = read_points(current)
                out.update(curve=points, point_count=len(points), curve_verified=same(points, self.curve))
                left, _, right = _document(self.before)
                new_left, _, new_right = _document(current)
                out["other_component_fields_unchanged"] = left == new_left and right == new_right
                ok = out["curve_verified"]
            else:
                actual = text_of(current)
                ok = actual == self.script
                out.update(script_verified=ok, script_utf8_bytes=len(actual.encode("utf8")),
                           effect_scope="saved_script_text", processing_verified=False)
            if not ok:
                raise ValueError("The module accepted its state but returned a different value.")
        except (ValueError, struct.error) as exc:
            out.update(status="incomplete", outcome="changed_unverified", verified_target=False,
                       reason=str(exc), automatic_retry_allowed=False)
        return out


def run(s, channel, index, action, *, curve=None, script=None, checkpoint=None, **other):
    from pathlib import Path
    from tempfile import TemporaryDirectory
    from . import host16_presets as sdk, host16_insert_apply as apply, host16_preset_file as files
    if any(val is not None for val in other.values()):
        raise ValueError("Use the modulator slot and only the data for this action.")
    if (curve is not None) != (action == "set_curve") or (script is not None) != (action == "set_script"):
        raise ValueError("set_curve takes curve. set_script takes script text. Omit both when reading.")
    target = SHAPER if action.endswith("_curve") else MODSCRIPTER
    if action in ("inspect_curve", "inspect_script"):
        bound = sdk._modulator_state(s, channel, index, binding_only=True)
        if bound.get("observed_state") != "loaded":
            return dict(bound, action=action)
        state = sdk.snapshot(s, bound["plugin_id"], payload=True, expected_class=target)
        comp = _component(state)
        out = dict(bound, action=action, status="observed", request_id=str(state.get("id")), class_id=target)
        if target == SHAPER:
            points = read_points(comp)
            out.update(curve=points, point_count=len(points), x_unit="cycle", y_range=[-1,1],
                       bend="Outgoing segment, -1..1. Zero is linear.")
        else:
            out.update(script=text_of(comp), script_utf8_bytes=len(text_of(comp).encode("utf8")))
        return out
    if target == SHAPER:
        curve = normalize(curve)
    else:
        script_source(script)
    root = apply._root(s)
    root.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix="mod-", dir=root, ignore_cleanup_errors=True) as work:
        change = Change(Path(work) / "mod.vstpreset", action, curve, script)
        answer = apply.run(s, channel, index, section="Modulators", checkpoint=checkpoint, _module_edit=change)
        return change.finish(answer)
