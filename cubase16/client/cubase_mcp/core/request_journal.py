"""Durable evidence for individual writes issued by this MCP server."""

from contextlib import closing
from dataclasses import dataclass
import json
from pathlib import Path
import re
import sqlite3
from typing import Annotated, Literal

from pydantic import BaseModel, ConfigDict, Field, TypeAdapter, ValidationError

from .recovery import EDIT, EDIT_CHANNELS, INSERT, RETAIN_CHANNELS, RETAIN_EDIT, RETAIN_INSERT, OriginalRequest, Outcome


_HANDLE = r"^[1-9a-f][0-9a-f]{0,15}$"
_DECIMAL = r"^[1-9][0-9]{0,19}$"
_KINDS = {INSERT: {"note_insert"}, EDIT: {"note_values", "control_values"},
          EDIT_CHANNELS: {"midi_event_channels"},
          RETAIN_INSERT: {"retention"}, RETAIN_EDIT: {"retention"}, RETAIN_CHANNELS: {"retention"}}

_MidiValue = Annotated[int, Field(ge=0, le=127)]
_NotePair = Annotated[list[_MidiValue], Field(min_length=2, max_length=2)]
_Handle = Annotated[str, Field(pattern=_HANDLE)]


class _PlanFields(BaseModel):
    model_config = ConfigDict(strict=True, extra="forbid", allow_inf_nan=False)


class _InsertEvent(_PlanFields):
    pitch: _MidiValue
    velocity: _MidiValue
    channel: Annotated[int, Field(ge=0, le=15)]
    start_tick: int | float
    duration_ticks: Annotated[int | float, Field(gt=0)]


class _NoteInsert(_PlanFields):
    kind: Literal["note_insert"]
    events: list[_InsertEvent] = Field(min_length=1)


class _NoteChange(_PlanFields):
    id: _Handle
    before: _NotePair
    after: _NotePair


class _ControlChange(_PlanFields):
    id: _Handle
    controller: _MidiValue
    channel: Annotated[int, Field(ge=0, le=15)]
    before: _MidiValue
    after: _MidiValue


class _NoteValues(_PlanFields):
    kind: Literal["note_values"]
    part_path: list[Annotated[int, Field(ge=0)]] = Field(min_length=1)
    changes: list[_NoteChange] = Field(min_length=1)


class _ControlValues(_PlanFields):
    kind: Literal["control_values"]
    changes: list[_ControlChange] = Field(min_length=1)


class _EventChannelChange(_PlanFields):
    id: _Handle
    kind: Literal[1, 2]
    before: Annotated[int, Field(ge=0, le=15)]
    after: Annotated[int, Field(ge=0, le=15)]


class _MidiEventChannels(_PlanFields):
    kind: Literal["midi_event_channels"]
    part_path: list[Annotated[int, Field(ge=0)]] = Field(min_length=1)
    backing_token: _Handle
    changes: list[_EventChannelChange] = Field(min_length=1)


class _Retention(_PlanFields):
    kind: Literal["retention"]
    mutation_request_id: Annotated[str, Field(pattern=_DECIMAL)]


_Plan = TypeAdapter(Annotated[_NoteInsert | _NoteValues | _ControlValues | _MidiEventChannels | _Retention,
                              Field(discriminator="kind")])
_SCHEMA = """CREATE TABLE IF NOT EXISTS requests (
    request_id TEXT PRIMARY KEY, pid INTEGER NOT NULL, thread INTEGER NOT NULL,
    operation TEXT NOT NULL, project_root TEXT NOT NULL, part_id TEXT NOT NULL,
    publication TEXT NOT NULL, archive_path TEXT NOT NULL, expected TEXT, outcome TEXT
)"""


_ITEMS_SCHEMA = """CREATE TABLE IF NOT EXISTS transaction_items (
    request_id TEXT PRIMARY KEY, item_index INTEGER NOT NULL, retain_index INTEGER
)"""


# R1-C1: which Cubase build the write was addressed to (a side table, so existing journals stay readable and the
# `requests` row layout is unchanged).
_HOSTS_SCHEMA = """CREATE TABLE IF NOT EXISTS request_hosts (
    request_id TEXT PRIMARY KEY, host_version TEXT, host_profile TEXT, host_exe TEXT
)"""


# A companion table preserves the positional INSERT used by clients with older journals.
_SIZES_SCHEMA = """CREATE TABLE IF NOT EXISTS transaction_sizes (
    request_id TEXT PRIMARY KEY, expected_count INTEGER NOT NULL
)"""


_HISTORY_SCHEMA = """CREATE TABLE IF NOT EXISTS history_entries (
    request_id TEXT PRIMARY KEY, project_id TEXT NOT NULL, entry TEXT NOT NULL, label TEXT,
    retain_id TEXT UNIQUE, fold_id TEXT, fold_size INTEGER NOT NULL
)"""


@dataclass(frozen=True)
class HistoryEntry:
    """Only tokens returned by Cubase. project_id includes the host PID, UI thread and project root."""
    request_id: str
    project_id: str
    entry: str
    label: str | None = None
    retain_id: str | None = None
    fold_id: str | None = None
    fold_size: int = 1


@dataclass(frozen=True)
class JournalEntry:
    request: OriginalRequest
    archive_path: Path
    expected: dict | None
    outcome: Outcome | None
    # Pass 4: a recorded write that travelled inside a `transaction:` exchange is keyed by the TRANSACTION's request
    # id (its archive is the transaction reply); item_index (1-based) names its item, retain_index its retain item.
    item_index: int | None = None
    retain_index: int | None = None
    host: dict | None = None  # R1-C1: {"version", "profile", "exe"} of the host the write was addressed to
    expected_count: int | None = None


def _decimal(value: int | str) -> str:
    if type(value) not in (int, str) or not re.fullmatch(_DECIMAL, str(value)) or int(value) >= 2**64:
        raise ValueError("Expected the exact positive decimal native request ID.")
    return str(value)


def _archive(request: OriginalRequest, path: Path) -> Path:
    name = f"p{request.pid}-t{request.thread}-r{request.request_id}.json"
    if not path.is_absolute() or path.name != name or path.parent.name != "bridge-results" or ".." in path.parts:
        raise ValueError("Archive path does not match the recorded native request identity.")
    return path


def _encode_plan(operation: str, expected: dict | None) -> str | None:
    if operation not in _KINDS:
        raise ValueError("This operation does not have a recoverable write contract.")
    if expected is None:
        return None
    try:
        plan = _Plan.validate_python(expected)
    except ValidationError:
        raise ValueError("Invalid musical expectation for this request.") from None
    if plan.kind not in _KINDS[operation]:
        raise ValueError("Musical expectation and native operation disagree.")
    if isinstance(plan, _Retention):
        _decimal(plan.mutation_request_id)
    return plan.model_dump_json()


class RequestJournal:
    def __init__(self, directory: Path | None = None) -> None:
        if directory is None:
            from .release16 import state
            directory = state()
        self.path = (Path(directory) / "requests.sqlite3").absolute()

    def record_history(self, rows: list[HistoryEntry]) -> None:
        """All aliases of a folded step must change together. Never rebind a request to a different project."""
        self.path.parent.mkdir(parents=True, exist_ok=True)
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            db.execute(_HISTORY_SCHEMA)
            db.execute("CREATE INDEX IF NOT EXISTS by_history_top ON history_entries(project_id,entry)")
            for row in rows:
                cursor = db.execute("""INSERT INTO history_entries VALUES(?,?,?,?,?,?,?)
                    ON CONFLICT(request_id) DO UPDATE SET entry=excluded.entry, label=excluded.label,
                        retain_id=excluded.retain_id, fold_id=excluded.fold_id, fold_size=excluded.fold_size
                    WHERE history_entries.project_id=excluded.project_id""",
                    (_decimal(row.request_id), row.project_id, row.entry, row.label, row.retain_id,
                     row.fold_id, row.fold_size))
                if cursor.rowcount != 1:
                    raise ValueError("History request belongs to another project.")

    def history_for(self, request_id: str) -> HistoryEntry | None:
        exact = _decimal(request_id)
        return self._history_row("request_id=? OR retain_id=?", (exact, exact))

    def history_fold(self, request_id: str) -> HistoryEntry | None:
        return self._history_row("fold_id=?", (_decimal(request_id),))

    def history_top(self, project_id: str, entry: str) -> HistoryEntry | None:
        return self._history_row("project_id=? AND entry=?", (project_id, entry))

    def _history_row(self, where: str, args: tuple) -> HistoryEntry | None:
        if not self.path.is_file():
            return None
        with closing(sqlite3.connect(self.path.as_uri() + "?mode=ro", uri=True)) as db:
            if not db.execute("SELECT 1 FROM sqlite_schema WHERE type='table' AND name='history_entries'").fetchone():
                return None
            row = db.execute(f"SELECT * FROM history_entries WHERE {where} ORDER BY rowid DESC LIMIT 1", args).fetchone()
        return HistoryEntry(*row) if row else None

    def prepare(self, request: OriginalRequest, *, archive_path: Path, expected: dict | None = None,
                item_index: int | None = None, retain_index: int | None = None,
                host: dict | None = None, expected_count: int | None = None) -> None:
        """Commit original identity before publication; an interrupted intent is uncertain.
        item_index: the write is item N of the transaction whose request id this is (keyed by the transaction)."""
        request_id = _decimal(request.request_id)
        for index in (item_index, retain_index):
            if index is not None and (type(index) is not int or not 1 <= index <= 256):
                raise ValueError("Invalid transaction item index.")
        if expected_count is not None and (item_index is None or type(expected_count) is not int
                                           or expected_count < max(item_index, retain_index or 0)):
            raise ValueError("Transaction size does not cover the recorded write.")
        if retain_index is not None and item_index is None:
            raise ValueError("A retain item needs its write item.")
        if (any(type(value) is not int or value <= 0 for value in (request.pid, request.thread))
                or not re.fullmatch(_HANDLE, request.project_root) or not re.fullmatch(_HANDLE, request.part_id)):
            raise ValueError("Invalid native write target identity.")
        archive_path = _archive(request, archive_path)
        encoded = _encode_plan(request.operation, expected)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            db.execute(_SCHEMA)
            try:
                db.execute("INSERT INTO requests VALUES (?, ?, ?, ?, ?, ?, 'uncertain', ?, ?, NULL)",
                           (request_id, request.pid, request.thread, request.operation, request.project_root,
                            request.part_id, str(archive_path), encoded))
                if item_index is not None:
                    db.execute(_ITEMS_SCHEMA)
                    db.execute("INSERT INTO transaction_items VALUES (?, ?, ?)", (request_id, item_index, retain_index))
                    if expected_count is not None:
                        db.execute(_SIZES_SCHEMA)
                        db.execute("INSERT INTO transaction_sizes VALUES (?, ?)", (request_id, expected_count))
                if isinstance(host, dict) and any(host.values()):
                    db.execute(_HOSTS_SCHEMA)
                    db.execute("INSERT INTO request_hosts VALUES (?, ?, ?, ?)",
                               (request_id, *(str(host[k]) if host.get(k) is not None else None
                                              for k in ("version", "profile", "exe"))))
            except sqlite3.IntegrityError:
                raise ValueError("This native request ID already has a journal record.") from None

    def lookup(self, request_id: int | str) -> JournalEntry | None:
        exact = _decimal(request_id)
        if not self.path.is_file():
            return None
        with closing(sqlite3.connect(self.path.as_uri() + "?mode=ro", uri=True)) as db:
            db.row_factory = sqlite3.Row
            if not db.execute("SELECT 1 FROM sqlite_schema WHERE type='table' AND name='requests'").fetchone():
                return None
            row = db.execute("SELECT * FROM requests WHERE request_id=?", (exact,)).fetchone()
            item = size = None
            if row is not None and db.execute(
                    "SELECT 1 FROM sqlite_schema WHERE type='table' AND name='transaction_items'").fetchone():
                item = db.execute("SELECT item_index, retain_index FROM transaction_items WHERE request_id=?",
                                  (exact,)).fetchone()
                if item and db.execute(
                        "SELECT 1 FROM sqlite_schema WHERE type='table' AND name='transaction_sizes'").fetchone():
                    size = db.execute("SELECT expected_count FROM transaction_sizes WHERE request_id=?",
                                      (exact,)).fetchone()
            host = None
            if row is not None and db.execute(
                    "SELECT 1 FROM sqlite_schema WHERE type='table' AND name='request_hosts'").fetchone():
                found = db.execute("SELECT host_version, host_profile, host_exe FROM request_hosts WHERE request_id=?",
                                   (exact,)).fetchone()
                if found is not None:
                    host = {"version": found[0], "profile": found[1], "exe": found[2]}
        if row is None:
            return None
        request = OriginalRequest(int(exact), row["pid"], row["thread"], row["operation"], row["project_root"],
                                  row["part_id"], row["publication"])
        return JournalEntry(request, _archive(request, Path(row["archive_path"])),
                            json.loads(row["expected"]) if row["expected"] is not None else None, row["outcome"],
                            item["item_index"] if item else None, item["retain_index"] if item else None, host, size[0] if size else None)

    def retain_for(self, mutation_request_id: int | str) -> str | None:
        """Deploy 33 (blind d2-b31): the finalizing (retain) request of a MIDI write, found by the write's own request
        id - models hold the request_id of the edit, not the retain_request_id."""
        exact = _decimal(mutation_request_id)
        if not self.path.is_file():
            return None
        with closing(sqlite3.connect(self.path.as_uri() + "?mode=ro", uri=True)) as db:
            if not db.execute("SELECT 1 FROM sqlite_schema WHERE type='table' AND name='requests'").fetchone():
                return None
            rows = db.execute("SELECT request_id, expected FROM requests WHERE expected LIKE ? ORDER BY request_id DESC",
                              (f"%{exact}%",)).fetchall()
        for request_id, expected in rows:
            try:
                plan = json.loads(expected) if expected else {}
            except ValueError:
                continue
            if isinstance(plan, dict) and str(plan.get("mutation_request_id")) == str(exact):
                return str(request_id)
        return None

    def mark_published(self, request_id: int | str) -> None:
        self._advance(request_id, publication="published")

    def mark_not_published(self, request_id: int | str) -> None:
        self._advance(request_id, publication="not_published", outcome="not_published")

    def record_result(self, request_id: int | str, outcome: Outcome) -> None:
        if outcome not in ("not_published", "unknown", "refused", "applied", "finalized"):
            raise ValueError("Unknown native request outcome.")
        publication = {"not_published": "not_published", "refused": "published",
                       "applied": "published", "finalized": "published"}.get(outcome)
        self._advance(request_id, publication=publication, outcome=outcome)

    def _advance(self, request_id: int | str, *, publication: str | None = None, outcome: str | None = None) -> None:
        exact = _decimal(request_id)
        with closing(sqlite3.connect(self.path.as_uri() + "?mode=rw", uri=True)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            previous = db.execute("SELECT publication, outcome FROM requests WHERE request_id=?", (exact,)).fetchone()
            if previous is None:
                raise KeyError(exact)
            old_publication, old_outcome = previous
            if publication and old_publication not in ("uncertain", publication):
                raise ValueError("Publication was already established differently.")
            if outcome and old_outcome not in (None, "unknown", outcome):
                raise ValueError("A definitive request outcome is already recorded.")
            db.execute("UPDATE requests SET publication=?, outcome=? WHERE request_id=?",
                       (publication or old_publication, outcome or old_outcome, exact))
