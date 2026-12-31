"""Resolve optional synth helpers without trusting paths in jobs or preset files."""

from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re


_HOST_ENV = "CUBASE_MCP_SYNTH_HOST"
_HOSTS = {"PatchDesk.exe", "NexusGraph.exe", "Wire.exe"}
_HINT = "See cubase16/README.md, Optional offline synth workers. Pure file operations are still available."


def _local_file(path):
    if (
        not path.is_absolute()
        or ".." in path.parts
        or (os.name == "nt" and (not re.fullmatch("[A-Za-z]:", path.drive) or ":" in str(path)[2:]))
    ):
        raise ValueError("An absolute local file path is required")
    if not path.is_file() or path.resolve(strict=True) != path:
        raise ValueError(f"{path.name} is missing or redirected")
    return path


def _checked_file(name):
    if name not in _HOSTS:
        raise ValueError("Unknown helper")
    manifest = os.getenv(_HOST_ENV)
    if not manifest:
        raise ValueError("Set CUBASE_MCP_SYNTH_HOST to your locally built host.json")
    source = _local_file(Path(manifest))
    info = json.loads(source.read_text(encoding="utf-8-sig"))
    if (
        not isinstance(info, dict)
        or type(info.get("schema")) is not int
        or info["schema"] != 1
        or not isinstance(info.get("sha256"), dict)
    ):
        raise ValueError("Expected host manifest schema 1 with sha256 entries")
    expected = info["sha256"].get(name)
    if not isinstance(expected, str) or not re.fullmatch(r"[a-f0-9]{64}", expected):
        raise ValueError(f"Missing or invalid SHA-256 for {name}")
    root = source.parent
    path = _local_file(root / name)
    with path.open("rb") as file:
        if hashlib.file_digest(file, "sha256").hexdigest() != expected:
            raise ValueError(f"SHA-256 mismatch for {name}")
    return path, expected


def helper(name):
    if os.name != "nt":
        raise ValueError(f"{name} requires Windows. {_HINT}")
    try:
        return _checked_file(name)
    except (OSError, ValueError, RuntimeError, RecursionError) as exc:
        raise ValueError(f"{name} unavailable ({exc}). Check {_HOST_ENV}. {_HINT}") from exc
