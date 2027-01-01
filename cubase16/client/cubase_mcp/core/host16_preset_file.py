"""Local VST3 v1 inspection and explicit new-file snapshots. No mailbox, scan or plug-in loader."""
from __future__ import annotations

import base64
import hashlib
import os
from pathlib import Path
import re
import stat
import struct
import tempfile

MAX_CONTAINER = 64 * 1024 * 1024
MAX_CHUNK = 16 * 1024 * 1024
HEADER = struct.Struct("<4sI32sQ")
ENTRY = struct.Struct("<4sQQ")
CID = re.compile("[A-Fa-f0-9]{32}")
HASH = re.compile("[a-f0-9]{64}")
SNAPSHOT = "inspect_plugin_state_snapshot"
_STATE = ("Comp", "Cont")
_E_NOTIMPL = -2147467263
_E_NOINTERFACE = -2147467262


def _require(ok, why):
    if not ok:
        raise ValueError(why)


def _cid(value):
    _require(isinstance(value, str) and CID.fullmatch(value) and value != "0" * 32,
             "processor_FUID_ASCII_required")
    return value.upper()


def _hex(data):
    return hashlib.sha256(data).hexdigest()


def inspect_container(data: bytes) -> dict:
    """Match the 15 instrument-preset-container.hpp v1 reader. Never interpret vendor data."""
    _require(isinstance(data, bytes) and HEADER.size <= len(data) <= MAX_CONTAINER,
             "bounded_version1_VST3_header_required")
    magic, version, raw, table = HEADER.unpack_from(data)
    _require(magic == b"VST3" and version == 1, "bounded_version1_VST3_header_required")
    cid = _cid(raw.decode("ascii", "replace"))
    _require(HEADER.size <= table <= len(data) - 8 and data[table:table+4] == b"List", "bounded_List_required")
    count = struct.unpack_from("<I", data, table+4)[0]
    _require(1 <= count <= 128 and count <= (len(data)-table-8)//ENTRY.size, "complete_bounded_chunk_table_required")
    spans = {}
    for i in range(count):
        code, start, size = ENTRY.unpack_from(data, table+8+ENTRY.size*i)
        _require(all(32 <= x <= 126 for x in code), "ASCII_chunk_ID_required")
        key = code.decode("ascii")
        _require(key not in spans, "duplicate_chunk_ID")
        _require(HEADER.size <= start <= table and size <= table-start, "chunk_outside_data_area")
        _require(key not in _STATE or size <= MAX_CHUNK, "state_limit16MiB")
        spans[key] = (start, size)
    end = HEADER.size
    for start, size in sorted(spans.values()):
        if size:
            _require(start >= end, "overlapping_chunks")
            end = start+size
    _require("Comp" in spans, "component_chunk_required")
    view = memoryview(data)
    chunks = {k: {"offset": p, "size": n, "sha256": _hex(view[p:p+n])} for k,(p,n) in spans.items()}
    return {"format": "VST3", "version": 1, "class_id": cid, "file_size": len(data), "file_sha256": _hex(data),
            "chunks": chunks, "metadata_chunks": [k for k in spans if k not in _STATE],
            "component_sha256": chunks["Comp"]["sha256"], "controller_sha256": chunks.get("Cont", {}).get("sha256"),
            "trailing_bytes": len(data) - (table + 8 + count*ENTRY.size),
            "controller_present": "Cont" in spans, "component_nonempty": spans["Comp"][1] != 0,
            "plugin_loaded": False, "restorable_verified": False, "audio_verified": False}


def _path(path):
    out = Path(path)
    _require(out.is_absolute() and out.suffix.casefold() == ".vstpreset", "Use an absolute local .vstpreset path.")
    if os.name == "nt":
        _require(re.fullmatch("[a-zA-Z]:", out.drive) and ":" not in str(out)[2:],
                 "Local drive path required, without a device or alternate stream.")
    return out


def inspect_file(path) -> dict:
    p = _path(path)
    with p.open("rb") as f:
        a = os.fstat(f.fileno())
        _require(stat.S_ISREG(a.st_mode) and HEADER.size <= a.st_size <= MAX_CONTAINER,
                 "bounded_version1_VST3_header_required")
        data = f.read(a.st_size+1)
        b = os.fstat(f.fileno())
        _require(a.st_size == b.st_size == len(data) and a.st_mtime_ns == b.st_mtime_ns,
                 "preset_file_changed_during_read")
    return {"path": str(p), **inspect_container(data)}


def _verify_chunks(chunks, *, shared, include_bytes):
    _require(isinstance(chunks, dict) and set(chunks) == set(_STATE), "incomplete_state_chunks")
    raw = {}
    for key, item in chunks.items():
        attempted = key == "Cont" or shared
        _require(isinstance(item, dict) and item.get("attempted") is attempted
                 and all(k in item for k in ("available", "result", "size", "sha256", "unsupported_clean")),
                 "malformed_state_attempt")
        rc = item["result"]
        _require((type(rc) is int and rc in (0, _E_NOTIMPL)) if attempted else rc is None,
                 "invalid_state_result")
        have = attempted and rc == 0
        _require(item["available"] is have and item["unsupported_clean"] is (rc == _E_NOTIMPL)
                 and ("base64" in item) == (include_bytes and have), "inconsistent_state_coverage")
        n, sha = item["size"], item["sha256"]
        if not have:
            _require(n is None and sha is None, "unavailable_state_has_data")
            continue
        _require(type(n) is int and 0 <= n <= MAX_CHUNK and type(sha) is str and HASH.fullmatch(sha),
                 "invalid_state_size_or_digest")
        if not n:
            _require(sha == _hex(b""), "invalid_empty_digest")
        if include_bytes:
            encoded = item["base64"]
            _require(isinstance(encoded, str) and len(encoded) == ((n+2)//3)*4,
                     "invalid_state_payload_length")
            payload = base64.b64decode(encoded, validate=True)
            _require(len(payload) == n and _hex(payload) == sha, "state_payload_checksum_mismatch")
            raw[key] = payload
    return raw


def validate_snapshot(r: dict, *, requested: bool | None = None, display_copy=False) -> dict[str, bytes]:
    """Check SDK scope and repeat evidence. Host identity is checked separately at the live request boundary."""
    _require(isinstance(r,dict) and r.get("ok") is True and r.get("operation") == SNAPSHOT
             and r.get("read_only") is True and r.get("same_instance_verified") is True
             and r.get("references") == {"acquired": True, "released": True}
             and all(r.get(k) is False for k in ("write_attempted", "setter_called", "writes_performed",
                      "project_touched", "project_saved", "file_created", "restorable_verified", "audio_verified"))
             and r.get("value_source") == "VST3_getState", "unverified_state_read")
    _cid(r.get("class_id"))
    code = r.get("IComponent_query_result")
    _require(type(code) is int and code in (0, 1, _E_NOINTERFACE, _E_NOTIMPL), "invalid_component_query")
    shared = code == 0
    source = r.get("component_source")
    split = not shared and source == "slot_component"      # a plug-in with a separate controller
    _require(r.get("shared_funknown") is shared and (split or source ==
             ("IEditController.queryInterface(IComponent)" if shared else None)), "invalid_component_identity")
    raw, ask = r.get("raw_included"), r.get("raw_requested")
    _require(type(raw) is bool and type(ask) is bool and (requested is None or ask is requested),
             "unexpected_state_payload")
    chunks = r.get("state_chunks")
    payload = _verify_chunks(chunks, shared=shared or split, include_bytes=raw)
    comp, cont = chunks["Comp"]["available"], chunks["Cont"]["available"]
    scope = { (True, True): "component_and_controller", (True, False): "component_only",
              (False, True): "controller_only", (False, False): "no_serialized_state" }[comp,cont]
    _require(r.get("state_scope") == scope, "inconsistent_state_scope")
    if display_copy:
        _require(r.get("display_copy") is True and r.get("plugin_kind")=="instrument" and
                 not ask and raw and comp and payload.get("Comp") and r.get("preset_exportable") is False
                 and r.get("repeat_checked") is False and "byte_stable" in r and r["byte_stable"] is None
                 and "second_read" in r and r["second_read"] is None, "expected_one_private_display_read")
        return payload
    _require("display_copy" not in r, "a display sample cannot be used as a preset")
    repeated = ask and (comp or cont)
    _require(r.get("repeat_checked") is repeated and "byte_stable" in r and "second_read" in r,
             "missing_repeat_evidence")
    stable = None
    if repeated:
        other = r["second_read"]
        _verify_chunks(other, shared=shared or split, include_bytes=False)
        stable = all(chunks[key][k] == other[key][k]
                     for key in _STATE for k in ("available", "attempted", "size", "sha256", "result"))
    else:
        _require(r["second_read"] is None, "unexpected_repeat_evidence")
    _require(r["byte_stable"] is stable and raw is (stable is True), "inconsistent_repeat_evidence")
    exportable = bool(raw and comp and chunks["Comp"]["size"])
    _require(r.get("preset_exportable") is exportable, "invalid_export_claim")
    return payload


def compare(snapshot: dict, preset: dict) -> dict:
    """Exact serialized chunk identity only. Timestamps and undeclared state remain significant."""
    validate_snapshot(snapshot)
    same_class = _cid(snapshot["class_id"]) == _cid(preset["class_id"])
    states = snapshot["state_chunks"]
    results = {}
    for k in _STATE:
        state = states[k]
        target = preset["chunks"].get(k)
        if not same_class:
            status = "class_mismatch"
        elif target is None:
            status = "file_omits_chunk"
        elif not state["available"]:
            status = "state_unavailable"
        elif target["size"] == state["size"] and target["sha256"] == state["sha256"]:
            status = "exact_bytes"
        else:
            status = "different_bytes"
        results[k] = status
    present = [v for v in results.values() if v != "file_omits_chunk"]
    verdict = ("different_class" if not same_class else
               "unstable_snapshot" if snapshot["byte_stable"] is False else
               "differs" if "different_bytes" in present else
               "not_comparable" if not preset["component_nonempty"] or "state_unavailable" in present else
               "exact_file_state_bytes")
    return {"comparison": verdict, "same_class": same_class, "chunks": results,
            "file_sha256": preset["file_sha256"], "compares": "present_Comp_and_Cont_bytes_only",
            "audio_verified": False, "container_identity_verified": False, "restorable_verified": False}


def pack(snapshot: dict) -> bytes:
    """Build a minimal v1 file for a stable instance. No metadata from a reference file is copied."""
    payload = validate_snapshot(snapshot, requested=True)
    _require(snapshot["preset_exportable"], "stable_nonempty_processor_state_required")
    position = HEADER.size
    table = bytearray(b"List" + struct.pack("<I", len(payload)))
    chunks = []
    for key in _STATE:
        if key in payload:
            data = payload[key]
            table.extend(ENTRY.pack(key.encode("ascii"), position, len(data)))
            chunks.append(data)
            position += len(data)
    packed = b"".join([HEADER.pack(b"VST3", 1, _cid(snapshot["class_id"]).encode("ascii"), position),
                       *chunks, table])
    parsed = inspect_container(packed)
    _require(compare(snapshot, parsed)["comparison"] == "exact_file_state_bytes"
             and set(parsed["chunks"]) == set(payload), "preset_pack_verification_failed")
    return packed


def export_new(snapshot: dict, path) -> dict:
    """Publish a fully written new file only. Never replace an existing file or modify a plug-in."""
    p = _path(path)
    data = pack(snapshot)
    tmp = None
    try:
        with tempfile.NamedTemporaryFile(dir=p.parent, delete=False, prefix=".snapshot-", suffix=".tmp") as f:
            tmp = Path(f.name)
            _require(f.write(data) == len(data), "short_snapshot_write")
            f.flush()
            f.seek(0)
            _require(f.read() == data, "snapshot_write_mismatch")
        if os.name == "nt":
            os.rename(tmp, p)  # Windows rename is no-replace
            tmp = None
        else:
            os.link(tmp, p)
    finally:
        if tmp:
            tmp.unlink(missing_ok=True)
    return {"path": str(p), "created": True, "source": "stable_serialized_state", **inspect_container(data)}

# Sampler Control, Cubase 16.0.5. Only the component slot encodes the active reference.
# The controller's project store can contain other references. Never search it for a filename.
SAMPLER_CLASS = "D1B42E80F1124DFEAFEDE2480EFB4298"


def _sample_field(component, *, trim=False):
    """Return the 3E8 field span from the named document's params, including its terminating NUL."""
    import zlib
    _require(component[:12] == bytes.fromhex("00004028 03000020 0000007f") and
             len(component) >= 18 and len(component) - 16 == int.from_bytes(component[12:16], "little"),
             "unknown_sampler_container")
    stream = zlib.decompressobj()
    doc = stream.decompress(component[16:], MAX_CHUNK + 1)
    _require(stream.eof and not stream.unused_data and len(doc) <= MAX_CHUNK, "unexpected_sampler_stream")
    head = (b"\x01\0\0\0\x10\0\0\0SamplerTrackDoc\0\x02\0\x06\0\x02\0\0\0"
            b"\x07\0\0\0params\0\x02\0\x06\0")
    _require(doc.startswith(head), "unknown_sampler_document")
    i = len(head)
    count, = struct.unpack_from("<I", doc, i)
    i += 4
    _require(count <= (len(doc) - i)//11, "invalid_parameter_count")
    field = ends = None
    for _ in range(count):
        n, = struct.unpack_from("<I", doc, i)
        i += 4
        _require(0 < n <= len(doc)-i and doc[i+n-1] == 0, "invalid_parameter_name")
        source = (n == 4 and doc[i:i+n] == b"3E8\0")
        endpoint = trim and n == 3 and doc[i:i+n] == b"16\0"
        i += n
        if doc[i:i+2] == b"\x08\0":
            binary = False
            i += 2
        else:
            _require(doc[i:i+4] == b"\x02\0\x07\0", "unknown_parameter_type")
            binary = True
            i += 4
        size, = struct.unpack_from("<I", doc, i)
        i += 4
        _require(size <= len(doc) - i, "incomplete_parameter")
        if source:
            _require(field is None and binary and size >= 2 and size%2 == 0 and
                     doc[i+size-2:i+size] == b"\0\0", "invalid_sample_reference")
            field = i, i+size
        if endpoint:
            _require(ends is None and not binary, "unknown_end_point")
            ends = i, i+size
        i += size
    _require(field is not None and doc[i:i+16] == b"\x0c\0\0\0octaveRange\0" and
             len(doc) >= i+26, "unknown_sampler_tail")
    return (doc, field, ends) if trim else (doc, field)


def sampler_reference(class_id, payload):
    """Report a stored reference only. No file access, import, or claim of available audio."""
    import zlib
    result = dict(component_state="loaded", sample_loaded=None, sample_assigned=None, source_path=None,
                  sample_status="unobserved", audio_verified=False)
    if class_id != SAMPLER_CLASS or not payload or not payload.get("Comp"):
        return result
    try:
        doc, (lo, hi) = _sample_field(payload["Comp"])
        path = doc[lo:hi-2].decode("utf-16-le")
        _require("\0" not in path, "malformed_reference")
    except (ValueError, struct.error, zlib.error):
        return dict(result, sample_status="unknown_format")
    return dict(result, sample_status="assigned" if path else "empty_reference",
                sample_assigned=bool(path), source_path=path or None, source="SamplerTrackDoc.params.3E8")

def _sampler_retarget(component, filename):
    """Replace the string value only. Keep the other parameters and the format itself intact."""
    import zlib
    try:
        doc, (lo, hi), ends = _sample_field(component, trim=True)
        previous = doc[lo:hi-2].decode("utf-16-le")
        _require("\0" not in previous and filename and "\0" not in filename, "invalid_sampler_path")
        if filename == previous:
            return None, previous
        value = (filename + "\0").encode("utf-16-le")
        # An unassigned sampler has an empty start/end range. Only initialize
        # its factory end point, never change an assigned sample's trims.
        new = doc[:lo-4] + struct.pack("<I", len(value)) + value + doc[hi:]
        if not previous:
            if ends is not None:
                a, b = ends
                if 0 <= a < b < lo-4 and doc[a:b] == b"0\0":
                    new = new[:a-4]+struct.pack("<I", 4)+b"100\0"+new[b:]
        _require(len(new) <= MAX_CHUNK, "sample_document_too_large")
        stream = zlib.compress(new, 5)
        return component[:12] + struct.pack("<I", len(stream)) + stream, previous
    except (struct.error, zlib.error) as exc:
        raise ValueError("Unrecognized Sampler Control document. No sample submitted.") from exc
