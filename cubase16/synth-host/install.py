"""Verify a locally built synth-host release and optionally install it for the current user.

This command never starts a helper or edits a client, host, registry or environment.
Use only binaries you built from trusted source. A digest checks consistency, not origin.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import sys
import uuid

PROGRAMS = ("PatchDesk.exe", "Wire.exe", "NexusGraph.exe")
NOTICE = "VST3-SDK-LICENSE.txt"
MANIFEST = "host.json"


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def unique(pairs):
    result = {}
    for k, v in pairs:
        require(k not in result, "Duplicate manifest field")
        result[k] = v
    return result


def expected(raw):
    doc = json.loads(raw.decode("utf-8-sig"), object_pairs_hook=unique)
    require(isinstance(doc, dict) and type(doc.get("schema")) is int and doc["schema"] == 1,
            "Expected a schema 1 synth-host manifest")
    checks = doc.get("sha256")
    require(isinstance(checks, dict) and set(checks) == set(PROGRAMS), "Expected all three worker digests")
    require(all(isinstance(v, str) and re.fullmatch("[a-f0-9]{64}", v) for v in checks.values()),
            "Invalid SHA-256 in the worker manifest")
    return checks


def local(path, *, folder=False, create=False):
    require(path.is_absolute() and re.fullmatch(r"[a-zA-Z]:", path.drive)
            and ":" not in str(path)[2:] and ".." not in path.parts, "Use a local absolute path")
    for item in (*reversed(path.parents), path):
        if create and item == path:
            item.mkdir(exist_ok=True)
        info = item.lstat()
        require(not stat.S_ISLNK(info.st_mode) and not getattr(info, "st_file_attributes", 0) & 0x400,
                "Linked and redirected locations are not supported")
    require(stat.S_ISDIR(info.st_mode) if folder else stat.S_ISREG(info.st_mode), "Unexpected path type")
    require(path.resolve(strict=True) == path, "Unexpected path redirection")
    return path


def read_release(manifest):
    require(manifest.name == MANIFEST, "Pass the host.json produced by the SynthHost target")
    body = {MANIFEST: local(manifest).read_bytes()}
    checks = expected(body[MANIFEST])
    for name in PROGRAMS:
        raw = local(manifest.parent / name).read_bytes()
        require(raw and digest(raw) == checks[name], "Stale or invalid local build of " + name)
        body[name] = raw
    body[NOTICE] = local(manifest.parent / NOTICE).read_bytes()
    require(body[NOTICE].strip(), "Missing SDK license text")
    return body


def same_release(folder, parts):
    local(folder, folder=True)
    require({p.name for p in folder.iterdir()} == set(parts), "Unexpected contents in the release folder")
    for name, raw in parts.items():
        require(local(folder / name).read_bytes() == raw, "Installed file differs: " + name)


def install(parts):
    # Keep the original manifest and notice verbatim. Different builds can coexist.
    raw_root = os.environ.get("LOCALAPPDATA")
    require(raw_root, "Set LOCALAPPDATA to the current user's local application data folder")
    parent = local(Path(raw_root), folder=True)
    for segment in ("Cubase MCP", "PatchDesk16", "workers"):
        parent = local(parent / segment, folder=True, create=True)
    key = digest(parts[MANIFEST] + b"\0" + parts[NOTICE])
    final = parent / key
    if not final.exists():
        pending = parent / ("pending-" + uuid.uuid4().hex)
        pending.mkdir()
        local(pending, folder=True)
        for name in (*PROGRAMS, NOTICE, MANIFEST):
            with (pending / name).open("xb") as stream:
                stream.write(parts[name])
        same_release(pending, parts)
        # Windows rename refuses to overwrite an existing destination.
        pending.rename(final)
    same_release(final, parts)
    return final / MANIFEST


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path, help="Path to build-synth/host/Release/host.json")
    parser.add_argument("--install", action="store_true", help="Copy this version to a per-user folder")
    args = parser.parse_args()
    require(os.name == "nt" and sys.maxsize > 2**32, "Use 64-bit Python on Windows")
    require(".." not in args.manifest.parts and not (args.manifest.drive and not args.manifest.is_absolute()),
            "Use a simple local path")
    source = args.manifest.absolute()
    parts = read_release(source)
    print(install(parts) if args.install else source)


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError) as error:
        raise SystemExit(f"Synth host setup failed. {error}") from None
