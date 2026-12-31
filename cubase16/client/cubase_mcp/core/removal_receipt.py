"""Correlate a deletion receipt after a client reconnect. Cubase still owns Undo.

Store only the edit IDs, previous top, removed positions and a structural digest.
Resolve all IDs against the existing history journal at use, so a later mixed
fold can never be mistaken for a deletion-only command. No project names,
track names, plug-in state or undo commands are written to this table.
"""
from __future__ import annotations

from contextlib import closing
import hashlib
import json
import re
import sqlite3

from .history_entries import token
from .request_journal import _decimal


_SCHEMA = """CREATE TABLE IF NOT EXISTS removal_receipts (
    request_id TEXT PRIMARY KEY, project_id TEXT NOT NULL, prior_entry TEXT NOT NULL,
    owners TEXT NOT NULL, positions TEXT NOT NULL, layout_digest TEXT NOT NULL
)"""


def digest(tracks, channels):
    data = json.dumps([tracks, channels], separators=(",", ":"), ensure_ascii=True)
    return hashlib.sha256(data.encode("ascii")).hexdigest()


def remember(journal, request_id, record, positions):
    """Best effort, after a verified edit. A disk fault must never invite a second delete."""
    if journal is None:
        return False
    try:
        owners = [_decimal(rid) for rid in record["undo_owners"]]
        if (not positions or len(positions) != len(record["removed"])
                or _decimal(request_id) not in owners or len(set(owners)) != len(owners)
                or not journal.path.is_file()):
            return False
        values = (str(request_id), record["project_id"], record["undo_before"], json.dumps(owners),
                  json.dumps(positions), digest(record["signature"], record["channels"]))
        with closing(sqlite3.connect(journal.path.as_uri() + "?mode=rw", uri=True, timeout=0.05)) as db, db:
            db.execute(_SCHEMA)
            db.execute("INSERT INTO removal_receipts VALUES(?,?,?,?,?,?)", values)
        return True
    except (sqlite3.Error, OSError, ValueError, KeyError, AttributeError, TypeError, MemoryError):
        return False


def recall(journal, request_id):
    """Use just one read transaction, including post-command grouping evidence."""
    if journal is None:
        return None
    try:
        request_id = _decimal(request_id)
        if not journal.path.is_file():
            return None
        with closing(sqlite3.connect(journal.path.as_uri() + "?mode=ro", uri=True, timeout=0.3)) as db:
            db.execute("BEGIN")
            row = db.execute("SELECT project_id,prior_entry,owners,positions,layout_digest "
                             "FROM removal_receipts WHERE request_id=?", (request_id,)).fetchone()
            if not row:
                return None
            project, prior, encoded, pos, layout = row
            members, positions = json.loads(encoded), json.loads(pos)
            if (not isinstance(members, list) or request_id not in members
                    or len(set(members)) != len(members) or not isinstance(positions, list)
                    or not positions or not all(type(i) is int and i >= 0 for i in positions)
                    or len(set(positions)) != len(positions) or not re.fullmatch("[0-9a-f]{64}", layout)
                    or not (prior == "0" or token(prior))):
                return None
            tops, owners = [], []
            i = 0
            while i < len(members):
                rid = _decimal(members[i])
                entry, fold, size = db.execute(
                    "SELECT entry,fold_id,fold_size FROM history_entries WHERE request_id=? AND project_id=?",
                    (rid, project)).fetchone()
                if not token(entry) or entry in tops or type(size) is not int or not 1 <= size <= len(members) - i:
                    return None
                if fold:
                    # Include other members, even if another operation folded with this one.
                    rows = db.execute("SELECT request_id,entry,fold_size FROM history_entries "
                                      "WHERE project_id=? AND fold_id=?", (project, _decimal(fold))).fetchall()
                    if (len(rows) != size or {r[0] for r in rows} != set(members[i:i+size])
                            or any(r[1:] != (entry, size) for r in rows)):
                        return None
                elif size != 1:
                    return None
                tops.append(entry)
                owners.append(fold or rid)
                i += size
            return dict(project_id=project, steps=len(tops), undo_before=prior, undo_after=tops[0],
                        undo_tops=tops, undo_owners=owners, redo_after_full_undo=tops[-1],
                        layout_digest=layout, restored_positions=set(positions))
    except (sqlite3.Error, OSError, ValueError, KeyError, AttributeError, TypeError, MemoryError, RecursionError):
        return None
