"""Fresh, compact geometry for Parts from one current project. No content reads."""

from itertools import batched
import math

from .mailbox import BridgeError

OP = "inspect_midi_part_batch_bounds"
# A page of bounded UI work, not a caller limit. Each page is a complete
# synchronous native read. No retained object references cross these calls.
PAGE = 64


def _finite(x):
    return type(x) in (float, int) and math.isfinite(x)


def bounds_pages(session, project, pairs):
    """Yield ID/path-bound seconds with native ticks or projected ticks for linear tracks."""
    for page in batched(pairs, PAGE):
        wire = ";".join(f"{ref}@{path}" for ref, path in page)
        reply = session.call(f"{OP}:{project.wire}:targets={wire}", defer=False)
        items = reply.get("parts")
        if not (reply.get("ok") is True and reply.get("read_only") is True
                and reply.get("active_root") == project.root
                and reply.get("thread") == project.thread and reply.get("pid") == project.pid
                and reply.get("event_payload_observed") is False
                and isinstance(items, list) and len(items) == len(page)):
            why = reply.get("error") or "wrong project or incomplete Part list"
            raise BridgeError(f"Could not read Parts in {project.id}: {why}.", request_id=reply.get("id"))
        for (ref, path), row in zip(page, items):
            if not isinstance(row, dict) or row.get("id") != ref or row.get("path") != path:
                raise BridgeError(f"The current MIDI Part does not match {project.id}.{ref} at {path}.")
            if not all(_finite(row.get(key)) for key in ("start", "end", "origin")) or row["end"] < row["start"]:
                yield None
            else:
                yield row


def complete_bounds(session, project, parts):
    rows = []
    for part, row in zip(parts, bounds_pages(session, project, ((p.ref, p.path) for p in parts)), strict=True):
        if row is None:
            raise BridgeError(f"Cubase could not determine the current MIDI Part bounds for {part.id}.")
        rows.append(row)
    return rows
