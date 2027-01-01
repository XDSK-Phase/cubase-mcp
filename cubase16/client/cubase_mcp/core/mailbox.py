"""Transport for the existing Windows bridge. Product tools use a typed host adapter."""

from collections.abc import Callable
from contextlib import contextmanager, suppress
from dataclasses import dataclass
from contextvars import ContextVar
from functools import cache
import errno
import json
import msvcrt
import os
from pathlib import Path
import re
import sqlite3
from tempfile import NamedTemporaryFile
from threading import Lock
from time import monotonic, sleep, time_ns

from . import batch_scope
from . import cooperation
from .reply_stream import read_object
from . import transaction as _txn
from . import receipt_trace as _receipt_trace
from typing import Iterator

from .prewrite_refusals import PreWriteRefusal, current_tool_writes, was_published, is_prewrite_refusal, refusal_for, note_refusal16
from .recovery import OriginalRequest, classify_recorded_response
from .request_journal import JournalEntry, RequestJournal
from .history_entries import HistoryIndex


class BridgeError(RuntimeError):
    def __init__(self, message: str, *, outcome: str = "not_submitted", request_id: int | None = None,
                 pending_batch: dict | None = None) -> None:
        super().__init__(message)
        self.outcome = outcome
        self.request_id = request_id
        self.pending_batch = pending_batch


MODAL_REFUSAL = "host_or_plugin_modal_dialog_up_write_refused"


class ModalDialogUp(RuntimeError):
    """A single native request was refused before dispatch. This says nothing about
    preceding requests or who opened the dialog. Never infer permission to answer it."""

    def __init__(self, request_id: int, reply: dict) -> None:
        raw = reply.get("modal_windows")
        self.dialogs = [w for w in raw if isinstance(w, dict)] if isinstance(raw, list) else []
        self.names = [str(w.get("title") or w.get("class") or "untitled") for w in self.dialogs]
        names = ", ".join(map(repr, self.names)) or "a dialog"
        super().__init__(f"Cubase busy (modal_dialog_open): {names}. Request {request_id} was not submitted. "
                         "Leave the dialog to the user. Wait for the user to finish before resuming.")
        self.outcome = "not_submitted"
        self.request_id = request_id
        self.pending_batch = None


@dataclass(frozen=True)
class HostIdentity:
    pid: int
    thread: int


@dataclass(frozen=True)
class RecordedWrite:
    project_root: str
    part_id: str
    expected: dict


@dataclass(frozen=True)
class TransactionRecord:
    """Pass 4: a recorded write sent as item `item_index` of a `transaction:` exchange. The journal keys it by the
    transaction's request id (its archive is the transaction reply); retain_index names its retain item, if any."""
    write: RecordedWrite
    operation: str
    item_index: int
    retain_index: int | None = None


# d55 Round 23 R99 / STOP 7: replies are parsed strictly. A duplicate key or a NaN/Infinity token is a bridge bug: the
# reply is still used (last key wins, as before) but the violation is recorded here once per reply, so a live run can
# stop at the first one. A reply that is not JSON at all is answered at once as a bridge bug (see _unparsable_reply).
REPLY_FAULTS: list[dict] = []
_FAULT_SEEN: set = set()


class _StrictViolation(ValueError):
    pass


def _unique_pairs(pairs: list) -> dict:
    unique = dict(pairs)
    if len(unique) == len(pairs):
        return unique
    seen: dict = {}
    for key, value in pairs:
        if key in seen:
            same = "same value" if seen[key] == value else "different values"
            raise _StrictViolation(f"duplicate key {key!r} ({same})")
        seen[key] = value
    return seen


_SCAN: list = []


def _keep_all_pairs(pairs: list) -> dict:
    """d55 decision 2: a reply that repeats a key with DIFFERENT values (live: the mixed-kind create_tracks reply repeats
    "track_name") is a bridge bug; read it without losing an occurrence: the key keeps its last value (as before) and
    "_duplicate_keys" lists every value in order, e.g. {"track_name": ["Au1", "Syn"]}."""
    out: dict = {}
    dups: dict = {}
    for key, value in pairs:
        if key in out:
            same = out[key] == value and key not in dups
            _SCAN.append(f"duplicate key {key!r} ({'same value' if same else 'different values'})")
            if not same:
                dups.setdefault(key, [out[key]]).append(value) if key not in dups else dups[key].append(value)
        out[key] = value
    if dups:
        out["_duplicate_keys"] = dups
    return out


def _no_constant(name: str):
    raise _StrictViolation(f"non-JSON token {name}")


def _note_fault(path: Path, request_id, reason: str, text: str) -> None:
    key = (path.name, request_id, reason)
    if key in _FAULT_SEEN:
        return
    _FAULT_SEEN.add(key)
    REPLY_FAULTS.append({"file": path.name, "id": request_id, "reason": reason, "raw": text[:4000]})


def strict_loads(text: str):
    """json.loads that rejects duplicate keys and NaN/Infinity (raises ValueError)."""
    return json.loads(text, object_pairs_hook=_unique_pairs, parse_constant=_no_constant)


def _file_key(stream) -> tuple | None:
    """An open file's identity, never a timestamp alone. Missing IDs disable the shortcut."""
    try:
        stat = os.fstat(stream.fileno())
    except (OSError, ValueError, AttributeError):
        return None
    if not stat.st_ino or not stat.st_dev:
        return None
    return stat.st_dev, stat.st_ino, stat.st_size, stat.st_mtime_ns, stat.st_ctime_ns


@dataclass
class _PreviousResponse:
    """Per exchange only. D83 publishes by atomic replacement, under a fresh request ID.

    Remember only a successfully decoded response from BEFORE submission. A changed file,
    an unfamiliar header or unavailable metadata always takes the normal parser.
    No response handle is held across polls (it would prevent replacement).
    """
    key: tuple | None = None
    prefix: bytes = b""
    short_hold: bool = False

    def remember(self, key: tuple, text: str, reply: dict) -> None:
        identity = _reply_identity(reply)
        previous = reply.get("id")
        if not identity or type(previous) is not int or not 0 < previous < 2**64:
            return
        prefix = (f'{{"id":{previous},"pid":{identity.pid},"thread":{identity.thread},"protocol":1,')
        if text.startswith(prefix):
            self.key = key
            self.prefix = prefix.encode("ascii")

    def poll(self, path: Path):
        # Only a pre-submission ID can be skipped. A prompt, another prompt and
        # a final response can share the current ID, size and timestamp.
        if self.short_hold:
            return _read_reply(path, previous=self)
        return None if self.unchanged(path) else _read_reply(path)

    def unchanged(self, path: Path) -> bool:
        if self.key is None:
            return False
        try:
            with path.open("rb", buffering=0) as stream:
                return self.key == _file_key(stream) and stream.read(len(self.prefix)) == self.prefix
        except (OSError, ValueError):
            return False


_STREAM_AT = 256 * 1024


def _decode_reply(stream, *, large: bool, identity_only: bool):
    """Retry only decoding, once, on the same open file. Never resubmit a command."""
    if not large:
        try:
            text = stream.read()
            return strict_loads(text), text
        except MemoryError:
            # Leave the exception handler (including the failed parser's traceback)
            # before allocating the incremental reader.
            text = None
        stream.seek(0)
    return read_object(stream, _unique_pairs, _no_constant, identity_only=identity_only)


@contextmanager
def _reply_input306(path, previous):
    if previous is None:
        with path.open(encoding="utf-8", buffering=8192) as stream:
            yield stream, _file_key(stream)
        return

    # MoveFileExW can fail with ERROR_ACCESS_DENIED while the destination
    # is open, even with FILE_SHARE_DELETE. Use one handle per poll, release
    # before parsing small replies, keep large ones on the incremental path.
    from io import BufferedReader, BytesIO, TextIOWrapper
    with path.open("rb", buffering=0) as raw:
        key = _file_key(raw)
        if key is not None and key == previous.key:
            if raw.read(len(previous.prefix)) == previous.prefix:
                yield None, key
                return
            raw.seek(0)
        data = None
        if key is not None and key[2] < _STREAM_AT:
            with suppress(MemoryError):
                data = raw.read(key[2] + 1)
            if data is None or len(data) != key[2]:
                data = None
                raw.seek(0)
        if data is None:
            with TextIOWrapper(BufferedReader(raw), encoding="utf-8") as stream:
                yield stream, key
            return
    with TextIOWrapper(BytesIO(data), encoding="utf-8") as stream:
        yield stream, key


def _read_reply(path: Path, *, remember: _PreviousResponse | None = None, identity_only=False,
                previous: _PreviousResponse | None = None) -> dict | None:
    try:
        with _reply_input306(path, previous) as (stream, key):
            if stream is None:
                return None
            try:
                value, header = _decode_reply(stream, large=key is not None and key[2] >= _STREAM_AT,
                                              identity_only=identity_only)
            except _StrictViolation as exc:
                # Preserve the existing complete duplicate-key and invalid constant
                # diagnostics, even when reading a previous response for its ID.
                stream.seek(0)
                text = stream.read()
                _SCAN.clear()
                value = json.loads(text, object_pairs_hook=_keep_all_pairs,
                                   parse_constant=lambda name: (_SCAN.append(f"non-JSON token {name}"), float(name))[1])
                rid = value.get("id") if isinstance(value, dict) else None
                for reason in dict.fromkeys(_SCAN or [str(exc)]):
                    _note_fault(path, rid, reason, text)
            else:
                if remember is not None and key is not None and (remember.short_hold or key[2] >= 65536) and isinstance(value, dict):
                    remember.remember(key, header, value)
    except (OSError, ValueError):
        return {}
    return value if isinstance(value, dict) else {}


_ID_HEAD = re.compile(r'"id"\s*:\s*(\d{1,20})')


def _unparsable_reply(path: Path, request_id: int) -> str | None:
    """The raw text when the response file is OUR reply (its "id" is request_id) but is not JSON; else None."""
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return None
    match = _ID_HEAD.search(text[:400])
    if match is None or int(match.group(1)) != request_id:
        return None
    try:
        json.loads(text)
    except ValueError:
        return text
    return None


def _reply_identity(reply: dict) -> HostIdentity | None:
    pid, thread = reply.get("pid"), reply.get("thread")
    if reply.get("protocol") == 1 and all(type(value) is int and value > 0 for value in (pid, thread)):
        return HostIdentity(pid, thread)
    return None


RUNNING_REQUEST_CAP_SECONDS = 300.0


class _EventPickup:
    """Build 30 opt-in event pickup: Local\\CodexMultiBridge.<pid>.Request (set by us after publishing a request) and
    .Response (set by the bridge after publishing a reply). The 50 ms timer stays the fallback on the bridge side; here the
    wait for the reply is a short wait on .Response followed by the same file check, so a missing or stale event only
    costs one bounded wait (never slower than polling, never a hang). Off with CUBASE_MCP_EVENT_PICKUP=0."""

    _SYNCHRONIZE, _MODIFY = 0x00100000, 0x0002

    def __init__(self) -> None:
        self._pairs: dict[int, tuple[int, int] | None] = {}
        self._lock = Lock()
        self._k32 = None
        if os.name == "nt":
            import ctypes
            from ctypes import wintypes
            k32 = ctypes.WinDLL("kernel32", use_last_error=True)
            k32.OpenEventW.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR]
            k32.OpenEventW.restype = wintypes.HANDLE
            k32.SetEvent.argtypes = [wintypes.HANDLE]
            k32.SetEvent.restype = wintypes.BOOL
            k32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
            k32.WaitForSingleObject.restype = wintypes.DWORD
            k32.CloseHandle.argtypes = [wintypes.HANDLE]
            k32.CloseHandle.restype = wintypes.BOOL
            self._k32 = k32

    @staticmethod
    def enabled() -> bool:
        return os.environ.get("CUBASE_MCP_EVENT_PICKUP", "1") != "0"

    def pair(self, pid: int | None) -> tuple[int, int] | None:
        if self._k32 is None or not pid or not self.enabled():
            return None
        with self._lock:
            if pid not in self._pairs:
                access = self._SYNCHRONIZE | self._MODIFY
                req = self._k32.OpenEventW(access, False, f"Local\\CodexMultiBridge.{pid}.Request")
                resp = self._k32.OpenEventW(access, False, f"Local\\CodexMultiBridge.{pid}.Response")
                # On failure (older bridge, kill switch file) this pid uses timer pickup.
                if not (req and resp):
                    for handle in (req,resp):
                        if handle:self._k32.CloseHandle(handle)
                self._pairs[pid] = (req, resp) if req and resp else None
            return self._pairs[pid]

    def close(self):
        with self._lock:
            for pair in self._pairs.values():
                if pair:
                    for handle in pair:self._k32.CloseHandle(handle)
            self._pairs.clear()

    def signal(self, pair: tuple[int, int]) -> None:
        self._k32.SetEvent(pair[0])

    def wait(self, pair: tuple[int, int], seconds: float) -> None:
        self._k32.WaitForSingleObject(pair[1], max(1, int(seconds * 1000)))


EVENTS = _EventPickup()


# Last transport state any reply reported (recording flag for results; server._recording_now reuses it within a call).
TRANSPORT_SEEN: dict = {"ns": 0, "recording": None}


def _note_transport(reply: dict) -> None:
    if turn := cooperation.current():
        turn.transport_seen(reply)
    value = reply.get("recording")
    if type(value) is not bool:
        after = reply.get("after") if isinstance(reply.get("after"), dict) else {}
        value = after.get("recording")
    if type(value) is bool:
        TRANSPORT_SEEN["ns"], TRANSPORT_SEEN["recording"] = time_ns(), value


class MailboxSession:
    history_index: HistoryIndex | None = None
    history_project_id: str | None = None
    # A recovery read must never start another full running-handler wait.
    probe_deadline: float | None = None
    _busy_sample: dict | None = None

    def __init__(self, root: Path, timeout: float, journal: RequestJournal | None = None,
                 expected_project_id: str | None = None) -> None:
        self.request = root / "bridge-request.txt"
        self.response = root / "bridge-response.json"
        self.archives = root / "bridge-results"
        self.journal = journal
        self.timeout = timeout
        self.expected_project_id = expected_project_id
        self.identity: HostIdentity | None = None
        self.last_id = 0

    # Optional absolute response deadline for one synchronous job in a multi-channel export.
    # When reached the request remains observable through its own archive and status token.
    export_deadline: float | None = None
    host_pin = None  # R1-C1: core/host_identity.HostPin of the NativeMailbox (None for bare/test sessions)
    capabilities: frozenset = frozenset()  # set by host.active_project from the status reply
    build52 = False  # host.active_project: midi_caps.engine52 (build-52-only deferrable writes, transaction.LIVE_WRITES_52)
    _queue = None

    def call(self, command: str, *, writes: bool = False, checkpoint: Callable[[], None] | None = None,
             record: RecordedWrite | None = None, defer: bool | None = None) -> dict:
        """One native op. Inside a deferral scope on a bridge with `transaction`, a deferrable op is queued and a
        LazyReply comes back (core/transaction.py); first use of any queued reply sends the queue as one exchange.
        defer=None (default): reads are queued, writes go at once (exceptions stay where adapters catch them);
        defer=True: a write is queued too (converted adapters); defer=False: immediate exchange."""
        if not command or not command.isascii() or any(char.isspace() for char in command):
            raise ValueError("Native commands must be single ASCII tokens.")
        queue = self._deferral_queue(command, writes, record, defer)
        if queue is not None:
            if checkpoint is not None:
                checkpoint()
            return queue.add(command, writes, record=record)
        if self._queue is not None and self._queue.pending:
            self._queue.flush()  # keep the order: everything queued runs before this op
        return self._exchange(command, writes=writes, checkpoint=checkpoint, record=record)

    def flush(self) -> None:
        if self._queue is not None and self._queue.pending:
            self._queue.flush()

    def discard(self, why: str) -> None:
        """Queued ops that were never sent answer `why` (nothing was written by them)."""
        if self._queue is not None:
            self._queue.discard(why)

    def _deferral_queue(self, command: str, writes: bool, record, defer: bool | None):
        if defer is False or (record is not None and defer is not True) or not _txn.enabled():
            return None  # a recorded write is queued only by converted adapters (journal keyed by transaction)
        if writes and defer is not True:
            return None  # writes are queued only by adapters that settle them after use (they force inside their try)
        scope = _txn.current()
        if scope is None or "transaction" not in self.capabilities or not _txn.deferrable(command):
            return None
        if not writes and (self._queue is None or not self._queue.pending_writes) and batch_scope.has_cached_read(command):
            return None  # served from the batch cache below, nothing queued before it can change it
        receipts = bool({"transaction_receipt", "retain_transaction"} & set(self.capabilities))
        if writes and not _txn.write_deferrable(command, receipts, getattr(self, "build52", False)):
            return None  # not (yet) verified live inside a shared transaction: one exchange, as before
        if self._queue is None:
            self._queue = _txn.TransactionQueue(
                lambda c, w, r=None: self._exchange(c, writes=w, record=r) if r is not None else self._exchange(c, writes=w),
                self._after_item, scope)
            self._queue.transaction_receipts = bool({"transaction_receipt", "retain_transaction"} & set(self.capabilities))
        self._queue.read_batch = "read_batch" in self.capabilities  # build 44: reads-only batches as read_batch
        # build 46 (the build that added inspect_mixconsole_history) takes :retain=1 on standalone writes
        self._queue.retain_on_write = "inspect_mixconsole_history" in self.capabilities
        return self._queue

    def _after_item(self, command: str, writes: bool, reply: dict) -> BaseException | None:
        """Bookkeeping for one op that ran inside a transaction (what call() does for a single exchange)."""
        operation = command.partition(":")[0]
        if "transport" in operation or "recording" in reply:
            _note_transport(reply)
        if reply.get("error") == MODAL_REFUSAL and reply.get("write_attempted") is False:
            return ModalDialogUp(reply.get("id") or 0, reply)
        if not writes:
            batch_scope.store_read(command, reply)
            return None
        if _txn.menu_only(command, reply):
            return None
        zero = is_prewrite_refusal(operation, reply) or reply.get("deferred_not_run") is True
        error = None
        tool_writes = current_tool_writes()
        if tool_writes is not None and not tool_writes:
            refusal = refusal_for(operation, reply)
            if refusal is not None:
                error = PreWriteRefusal(operation, refusal[0], refusal[1], reply.get("id") or 0, reply)
        if not zero:
            batch_scope.note_write(operation)
            if tool_writes is not None:
                tool_writes.append(f"{operation} (request {reply.get('id')}, in transaction)")
        return error

    def _exchange(self, command: str, *, writes: bool = False, checkpoint: Callable[[], None] | None = None,
                  record: "RecordedWrite | TransactionRecord | None" = None) -> dict:
        item = record if isinstance(record, TransactionRecord) else None
        if item is not None:
            record = item.write
        if writes and self.host_pin is not None:
            # R1-C1 + R10-C3 (CODEX P0-1): nothing is published on a known-shared mailbox, and with an explicit --host
            # nothing is published before the answering host is confirmed to be that build.
            self.host_pin.before_write(self, command)
        from . import host16_ui_lane
        host16_ui_lane.before(self)
        if not writes:
            cached = batch_scope.cached_read(command)
            if cached is not None:
                if self.identity is None:
                    self.identity = _reply_identity(cached)  # the same Cubase answered it earlier in this batch
                return cached
        # No host lookup, new request or assumption about the mailbox location.
        pin = self.host_pin
        version = getattr(getattr(pin, "bound", None), "version", None) or getattr(pin, "expected", None)
        previous_file = _PreviousResponse(short_hold=isinstance(version, str) and version.partition(".")[0] == "16")
        try:
            latest = _read_reply(self.response, remember=previous_file, identity_only=True)
        except MemoryError as exc:
            raise BridgeError("Insufficient memory reading the earlier reply. No new request was submitted.") from exc
        previous = latest.get("id")
        previous_host = _reply_identity(latest)
        del latest  # Never keep the previous reply tree alive during the next exchange.
        if type(previous) is not int or previous <= 0 or previous_host is None:
            previous = None
        try:
            # The previous request can contain a very large edit. Only its ID is needed here.
            with self.request.open("rb") as stream:
                head = stream.read(22)
                if head[:1].isspace():
                    # Legacy leading whitespace, outside the current writer's format.
                    head += stream.read()
                pending = head.split(maxsplit=1)
        except FileNotFoundError:
            pending = []
        except MemoryError as exc:
            raise BridgeError("Insufficient memory checking the request file. No new request was submitted.") from exc
        except OSError as exc:
            raise BridgeError("Could not read the Cubase request mailbox. No new request was submitted.") from exc
        if pending:
            pending_id = int(pending[0]) if len(pending[0]) <= 20 and pending[0].isdigit() else None
            if pending_id is None or (pending_id != previous and not self._archived_reply(pending_id)):
                detail = f" Request {pending_id}." if pending_id is not None else ""
                raise BridgeError("The bridge mailbox still has an unresolved earlier request." + detail)
        else:
            pending_id = None
        self.last_id = max(time_ns(), self.last_id + 1, (previous or 0) + 1, (pending_id or 0) + 1)
        request_id = self.last_id
        if writes and command.startswith("start_headless_audio_export:"):
            stop = getattr(self, "_stem_remainder", None)
            if stop is not None:
                stop.offer(request_id, command)
        payload = f"{request_id} {command}\n".encode("ascii")
        deadline = monotonic() + self.timeout
        if self.probe_deadline is not None and not writes:
            deadline = min(deadline, self.probe_deadline)
        export_deadline = self.export_deadline if command.startswith("start_headless_audio_export:") else None
        if export_deadline is not None:
            deadline = min(deadline, export_deadline)
        staged = None
        published = False
        zero_effect = False
        menu_prepared = False
        verified = exchange_outcome = None
        open_uncertain = False
        entry = None
        expected_count = _txn.command_item_count(command) if writes else None
        staged_ns = published_ns = 0
        host = self.identity or previous_host
        events = EVENTS.pair(host.pid if host else None)
        try:
            staged_ns = time_ns()
            with NamedTemporaryFile(dir=self.request.parent, prefix="mcp-request-", delete=False) as temporary:
                staged = Path(temporary.name)
                temporary.write(payload)
            if record is not None and self.journal is not None:
                if not writes or self.identity is None:
                    raise ValueError("A recorded write needs a verified Cubase session.")
                original = OriginalRequest(request_id, self.identity.pid, self.identity.thread,
                                           item.operation if item else command.partition(":")[0],
                                           record.project_root, record.part_id, "uncertain")
                archive = self.archives / f"p{original.pid}-t{original.thread}-r{request_id}.json"
                try:
                    self.journal.prepare(original, archive_path=archive, expected=record.expected,
                                         item_index=item.item_index if item else None,
                                         retain_index=item.retain_index if item else None,
                                         expected_count=expected_count if item else None,
                                         host=self.host_pin.journal_tag() if self.host_pin is not None else None)
                except (OSError, sqlite3.Error) as exc:
                    raise BridgeError("Could not record the edit for recovery. Cubase did not receive it.") from exc
                entry = original
            while True:
                if checkpoint is not None:
                    checkpoint()
                try:
                    os.replace(staged, self.request)
                    published = True
                    published_ns = time_ns()
                    if events is not None:
                        EVENTS.signal(events)
                    break
                except PermissionError as exc:
                    if monotonic() >= deadline:
                        raise BridgeError("Cubase's request file is busy. The request was not submitted.") from exc
                    sleep(0.025)
                except OSError as exc:
                    raise BridgeError("Could not publish the Cubase request. The request was not submitted.") from exc
            # Deploy 22: a handler that is provably still running THIS request (the bridge UI lane reports the main
            # lane busy with exactly this id) is waited for instead of being reported as "outcome unknown" after
            # the normal timeout. A transaction can outlive the ordinary command cap; only an exact
            # live job ID renews its wait. Dead hosts, modal windows and export deadlines still win.
            normal_cap = monotonic() + max(self.timeout, RUNNING_REQUEST_CAP_SECONDS)
            hard_deadline = float("inf") if command.startswith(("transaction:", "apply_to_set:")) else normal_cap
            if export_deadline is not None:
                hard_deadline = min(hard_deadline, export_deadline)
            if self.probe_deadline is not None and not writes:
                hard_deadline = deadline
            # Deploy 29 D4: most replies land within ~80 ms (DLL 50 ms timer + handler); poll finely for the first
            # 150 ms, then every 25 ms as before.
            fine_until = monotonic() + 0.15
            # Never test a PID taken only from the preceding mailbox file.
            # It can be a different Cubase session after a restart.
            watched_pid = self.identity.pid if self.identity is not None else None
            next_exit_check = fine_until + .45 if watched_pid else float("inf")
            host_exited = False
            reply = {}
            bad_text, bad_at = None, 0.0
            check_configuration_dialog = (monotonic() + .65 if writes and
                command.startswith("set_project_track_channel_settings:") else None)
            while True:
                # None means the known previous file is still published. Preserve
                # timeout, modal, malformed-reply and archive handling below.
                candidate = previous_file.poll(self.response)
                if candidate is not None and candidate.get("id") == request_id:
                    if candidate.get("interim") is not True:
                        reply = candidate
                        break
                    from . import host16_ui_lane
                    host16_ui_lane.interim(self, request_id, candidate, writes)
                    deadline = max(deadline, min(hard_deadline, monotonic() + 5.0))  # it runs: the bridge just said so
                missing = candidate is not None and not candidate
                del candidate
                now = monotonic()
                if now >= next_exit_check:
                    from .host_identity import confirmed_exit
                    next_exit_check = now + .50
                    if confirmed_exit(watched_pid):
                        # A completed receipt can arrive between poll and exit.
                        # Process the exact reply first, then the normal archive.
                        last = _read_reply(self.response)
                        if last and last.get("id") == request_id and last.get("interim") is not True:
                            reply = last
                        host_exited = True
                        break
                if check_configuration_dialog is not None and now >= check_configuration_dialog:
                    check_configuration_dialog = now + 1.0
                    if self._configuration_dialog(request_id):
                        # The setter could be inside Cubase's own confirmation loop. Only
                        # the host knows the outcome. Do not answer or send a second request.
                        if _read_reply(self.response).get("id") == request_id:
                            continue
                        _txn.note_history(command, True, {"write_attempted": True})
                        raise BridgeError("Cubase is awaiting a channel configuration decision. "
                                          "Resolve its dialog, then read the format. Do not repeat this edit.",
                                          outcome="unknown", request_id=request_id)
                if missing:
                    # d55: our reply is there but is not JSON (54.1 shipped two such ops). The same text twice, 100 ms
                    # apart, is a finished reply, not one being written: answer now instead of waiting the timeout.
                    text = _unparsable_reply(self.response, request_id)
                    if text is None or text != bad_text:
                        bad_text, bad_at = text, now
                    elif now - bad_at >= 0.1:
                        _note_fault(self.response, request_id, "not_json", text)
                        detail = "Write outcome unknown: do not repeat this edit. " if writes else ""
                        raise BridgeError(f"{detail}Cubase answered request {request_id} with a reply that is not "
                                          "valid JSON (a bridge bug; the raw reply is kept in mailbox.REPLY_FAULTS).",
                                          outcome="unknown" if writes else "not_submitted", request_id=request_id)
                if now >= deadline:
                    if (now < hard_deadline and self._main_lane_running(request_id, require_reply=now >= normal_cap)
                            and not (now >= normal_cap and str((self._busy_sample or {}).get("held_request")) == str(request_id))):
                        if command.startswith("open_native_project:") and self._busy_sample:
                            # Reuse a real UI answer. Dialog watches soon replace bridge-ui-response.json.
                            with suppress(MemoryError, OSError):
                                from .open_progress import remember
                                remember(self.request.parent, payload, published_ns, host, self._busy_sample)
                        deadline = min(hard_deadline, now + 1.0) if export_deadline is not None else now + 1.0
                    else:
                        break
                if events is not None:
                    EVENTS.wait(events, 0.025)  # woken when the bridge publishes; the file check above decides
                else:
                    sleep(0.005 if now < fine_until else 0.025)
            if not reply:
                reply = self._archived_reply(request_id)
                if reply and reply.get("interim") is True:
                    reply = {}
                if reply and getattr(self, "_take_archives403", None) is not None:
                    reply = dict(reply, recovered_from_archive=True)
            if reply:
                if getattr(self, "_take_archives403", None) is not None and reply.get("recovered_from_archive"):
                    self._take_archives403.append(request_id)
                batch_scope.record_timing(command.partition(":")[0], published_ns, time_ns(), staged_ns, reply)
                verified = self._check(reply, request_id, writes)
                if type(verified.get("modulation_step_wait_ms")) is int and hasattr(ledger := current_tool_writes(), "note_step_wait"):
                    ledger.note_step_wait(command, verified)
                # Capture successful, project-qualified raw reads used by
                # adapters outside host.checked, and any actual write attempt.
                if (writes or (verified.get("ok") is True and (verified.get("active_root")
                        or ":expected_root=" in command))) and (scope := batch_scope.current()):
                    scope.live_context = True
                cooperation.observed(verified, self.identity)
                # Both observers and the archive see the original frame. An exact
                # read refusal (unavailable channel, VCA etc.) compares its body.
                if not writes and verified.get("ok") is False and "timing" in verified:
                    verified = batch_scope.read_refusal_body(verified)
                if writes:
                    _txn.note_history(command, writes, verified, self.capabilities)  # build 42 fold bookkeeping
                    if self.history_index and self.history_project_id:
                        self.history_index.observe(self.history_project_id, verified, _txn.current(),
                                                   expected_count=expected_count)
                if "transport" in command.partition(":")[0] or "recording" in verified:
                    _note_transport(verified)  # build 37 write replies carry `recording`
                if not writes:
                    batch_scope.store_read(command, verified)
                if entry is not None:
                    outcome = classify_recorded_response(entry, record.expected, verified,
                                                         item_index=item.item_index if item else None,
                                                         retain_index=item.retain_index if item else None,
                                                         expected_count=expected_count)
                    if outcome != "unknown":
                        # An archive with the exact result still supports recovery if this write fails.
                        with suppress(OSError, sqlite3.Error):
                            self.journal.record_result(request_id, outcome)
                if verified.get("error") == MODAL_REFUSAL and verified.get("write_attempted") is False:
                    zero_effect = True
                    raise ModalDialogUp(request_id, verified)
                if writes:
                    menu_prepared = _txn.menu_only(command, verified)
                    # A recorded write has its own settlement and may still be pending.
                    refused = (note_refusal16(current_tool_writes(), self.host_pin, command, request_id, verified)
                               if record is None else None)
                    if refused is None:
                        zero_effect = menu_prepared or is_prewrite_refusal(command.partition(":")[0], verified)
                        self._raise_prewrite_refusal(command, request_id, verified)
                    else:
                        # Preserve the raw refusal for the adapter. The publication,
                        # trace, history observation and cache invalidation stay intact.
                        zero_effect = refused
                    if ":test_only=1" in command and verified.get("submitted") is False and verified.get("executed") is False:
                        zero_effect = True      # Cubase was asked whether it would take the change; nothing was made
                return verified
            from . import host16_ui_lane
            if host_exited:
                detail = ("Write outcome unknown. Do not repeat this edit." if writes
                          else "Read unavailable. Keep prior results. Do not repeat earlier writes.")
                fault = BridgeError(f"Cubase process {watched_pid} exited without a final reply. "
                                  f"Request {request_id}. {detail}",
                                  outcome="unknown" if writes else "not_submitted", request_id=request_id)
                fault.host_exited = True
                raise fault
            host16_ui_lane.not_taken(self, request_id, payload)
            message = "Write outcome unknown. Do not repeat this edit." if writes else "Cubase did not reply."
            raise BridgeError(f"{message} Request {request_id}.",
                              outcome="unknown" if writes else "not_submitted", request_id=request_id)
        except BridgeError as exc:
            exchange_outcome = getattr(exc, "outcome", None)
            if published and verified is None and command.startswith("prepare_master_loudness:"):
                exchange_outcome = "unknown"
                err = BridgeError("Meter startup reply was lost. Do not repeat the request.",
                                  outcome="unknown", request_id=request_id)
                err.no_rerun = True
                raise err from exc
            if writes and exchange_outcome == "unknown":
                open_uncertain = command.startswith("open_native_project:")
                cooperation.unresolved(getattr(exc, "request_id", None))
            raise
        except (OSError, MemoryError) as exc:
            why = "Insufficient memory. " if isinstance(exc, MemoryError) else ""
            if published and verified is None and command.startswith("prepare_master_loudness:"):
                exchange_outcome = "unknown"
                err = BridgeError("Meter startup reply was lost. Do not repeat the request.",
                                  outcome="unknown", request_id=request_id)
                err.no_rerun = True
                raise err from exc
            if published and writes:
                open_uncertain = command.startswith("open_native_project:")
                cooperation.unresolved(request_id)
                raise BridgeError(why + "Cubase request was published, but its write outcome is unknown. "
                                  f"Request {request_id}. Do not repeat this edit.",
                                  outcome="unknown", request_id=request_id) from exc
            if published and isinstance(exc, MemoryError):
                raise BridgeError(f"Insufficient memory reading request {request_id}. "
                                  "No read result is available. Avoid overlapping heavy loads and refresh this read.",
                                  request_id=request_id) from exc
            raise BridgeError(why + "Could not exchange the Cubase request.",
                              request_id=request_id if published else None) from exc
        finally:
            if writes and _receipt_trace.DIRECTORY:
                _receipt_trace.native(request_id, command, published, verified, exchange_outcome)
            if staged is not None:
                with suppress(OSError, MemoryError):
                    staged.unlink(missing_ok=True)
            if entry is not None and not published:
                # If storage fails here, the original entry remains uncertain.
                with suppress(OSError, sqlite3.Error, MemoryError):
                    self.journal.mark_not_published(request_id)
            if published:
                is_txn = command.startswith(("transaction:", "apply_to_set:"))
                if writes and not is_txn and not menu_prepared:
                    batch_scope.note_write(command.partition(":")[0])
                if open_uncertain:
                    with suppress(MemoryError, OSError):
                        from .open_progress import remember
                        remember(self.request.parent, payload, published_ns, host)
                self._remove_own_request(payload)
                tool_writes = current_tool_writes()
                if writes and not zero_effect and tool_writes is not None and not is_txn:
                    tool_writes.append(f"{command.partition(':')[0]} (request {request_id})")

    def _lane_pin(self) -> dict:
        # R10-C3 (P1-1): this session's own pin; a bare session keeps the registry lookup as before
        pin = getattr(self, "host_pin", None)
        return {"pin": pin} if pin is not None else {}

    def _configuration_dialog(self, request_id: int) -> bool:
        from .ui_lane import UiLane
        lane = UiLane(self.request.parent, .65, **self._lane_pin())
        try:
            state = lane.call("ui_status")
            if (state.get("main_lane_busy") is not True or
                    str(state.get("main_lane_last_request")) != str(request_id)):
                return False
            reply = lane.call("ui_windows")
            return reply.get("ok") is True and any(
                w.get("visible") and w.get("likely_modal") for w in reply.get("windows") or [] if isinstance(w, dict))
        except BridgeError:
            return False

    def _main_lane_running(self, request_id: int, *, require_reply: bool = False) -> bool:
        """True only when the bridge UI lane answers that its main lane is busy inside exactly this request."""
        self._busy_sample = None
        root = self.request.parent
        if ("ui_status" not in self.capabilities and not root.name.startswith("c16")
                and not (root / "bridge-ui-response.json").exists()):
            return False  # Old bridge with neither an advertised UI lane nor a previous UI reply.
        try:
            from .ui_lane import UiLane
            status = UiLane(root, 2.0, **MailboxSession._lane_pin(self)).call("ui_status")
        except BridgeError as exc:
            # The UI lane is served by the same UI thread: a handler that does not pump messages (measured: the Audio
            # edits) leaves it unanswered. That counts as "still running" only while the Cubase process that owns this
            # session is alive and nothing else could hold its UI thread for us (our request is the one published).
            # A live process with a stale request file is not proof of progress beyond the ordinary wait.
            if require_reply or "did not answer the UI lane" not in str(exc) or self.identity is None:
                return False
            try:
                from .host_identity import running_pids  # R1-C1: any Cubase image, not Cubase15.exe only
                return (self.identity.pid in running_pids()
                        and self.request.read_bytes().startswith(f"{request_id} ".encode("ascii")))
            except Exception:  # noqa: BLE001
                return False
        except Exception:  # noqa: BLE001 - any doubt ends the wait as before
            return False
        if status.get("main_lane_busy") is True and str(status.get("main_lane_last_request")) == str(request_id):
            self._busy_sample = status
            return True
        return False

    @staticmethod
    def _raise_prewrite_refusal(command: str, request_id: int, reply: dict) -> None:
        """Inside an MCP tool call, a first write that Cubase refused before changing anything becomes a tool error."""
        tool_writes = current_tool_writes()
        if tool_writes is None or tool_writes:
            return  # outside a tool call, or an earlier write of this call may have changed Cubase: adapter decides
        operation = command.partition(":")[0]
        refusal = refusal_for(operation, reply)
        if refusal is not None:
            raise PreWriteRefusal(operation, refusal[0], refusal[1], request_id, reply)

    def _remove_own_request(self, payload: bytes) -> None:
        deadline = monotonic() + 0.15
        while True:
            try:
                with self.request.open("rb") as stream:
                    view = memoryview(payload)
                    for offset in range(0, len(view), 16384):
                        expected = view[offset:offset + 16384]
                        if stream.read(len(expected)) != expected:
                            return
                    if stream.read(1):
                        return
                self.request.unlink()
                return
            except PermissionError:
                if monotonic() >= deadline:
                    return
                sleep(0.025)
            except (OSError, MemoryError):
                return

    def _archived_reply(self, request_id: int) -> dict:
        if self.identity:
            candidates = [self.archives / f"p{self.identity.pid}-t{self.identity.thread}-r{request_id}.json"]
        else:
            candidates = list(self.archives.glob(f"p*-t*-r{request_id}.json"))
        if len(candidates) == 1:
            reply = _read_reply(candidates[0])
            identity = _reply_identity(reply)
            if (identity and reply.get("id") == request_id
                    and candidates[0].name == f"p{identity.pid}-t{identity.thread}-r{request_id}.json"):
                return reply
        return {}

    def archived_result(self, request_id: int) -> dict:
        """Read the exact original response within an already identified session."""
        if self.identity is None or type(request_id) is not int or not 1 <= request_id < 10**20:
            return {}
        return self._archived_reply(request_id)

    def _check(self, reply: dict, request_id: int, writes: bool) -> dict:
        identity = _reply_identity(reply)
        if identity is None:
            raise BridgeError(f"Invalid native response. Request {request_id}.",
                              outcome="unknown" if writes else "not_submitted", request_id=request_id)
        if self.identity and identity != self.identity:
            detail = "Write outcome unknown. " if writes else ""
            raise BridgeError(f"{detail}Cubase restarted during request {request_id}.",
                              outcome="unknown" if writes else "not_submitted", request_id=request_id)
        if self.host_pin is not None:
            # R1-C1: a reply from a host other than the session's bound one is never adopted silently.
            self.host_pin.check_reply(identity.pid, reply, writes=writes, request_id=request_id)
        self.identity = identity
        if reply.get("error") == "bridge_handler_exception":
            detail = "Outcome unknown. Do not repeat the write." if writes else "Read interrupted."
            raise BridgeError(f"Cubase bridge interrupted {reply.get('operation_name') or 'operation'}. "
                              f"{detail} Request {request_id}.",
                              outcome="unknown" if writes else "not_submitted", request_id=request_id)
        return reply


@cache
def _file_queue314():
    """Bind only after contention. An unavailable API leaves legacy polling intact."""
    import ctypes as ct
    from ctypes import wintypes as w

    class Overlapped(ct.Structure):
        _fields_ = (("Internal", ct.c_size_t), ("InternalHigh", ct.c_size_t),
                    ("Offset", w.DWORD), ("OffsetHigh", w.DWORD), ("hEvent", w.HANDLE))

    try:
        k = ct.WinDLL("kernel32", use_last_error=True)
        def bind(name, result, *params):
            fn = getattr(k, name)
            fn.argtypes, fn.restype = params, result
            return fn

        h, d, b, p = w.HANDLE, w.DWORD, w.BOOL, ct.c_void_p
        try:
            precise = (bind("CreateWaitableTimerExW", h, p, p, d, d),
                       bind("SetWaitableTimer", b, h, p, w.LONG, p, p, b),
                       bind("WaitForMultipleObjects", d, d, p, b, d))
        except AttributeError:
            precise = None
        return (Overlapped,
                bind("ReOpenFile", h, h, d, d, d),
                bind("CloseHandle", b, h),
                bind("LockFileEx", b, h, d, d, d, d, p),
                bind("UnlockFileEx", b, h, d, d, d, p),
                bind("GetOverlappedResultEx", b, h, p, p, d, b),
                bind("CancelIoEx", b, h, p),
                bind("GetOverlappedResult", b, h, p, p, b), precise)
    except (AttributeError, OSError):
        return None


def _wait_for_grant314(api, handle, p, done, deadline):
    """Wake at unlock or our own deadline; do not change system timer resolution."""
    import ctypes as ct
    from math import ceil

    _, _, close, _, _, wait, _, finish, precise = api
    if precise is not None:
        create, arm, wait_any = precise
        # CREATE_WAITABLE_TIMER_HIGH_RESOLUTION. The timer belongs only to
        # this contention, not to normal acquisitions or to other processes.
        timer = create(None, None, 2, 0x100002)  # SYNCHRONIZE | TIMER_MODIFY_STATE
        if timer:
            try:
                ms = (deadline - monotonic()) * 1000
                if ms <= 0:
                    return False
                due = ct.c_int64(-ceil(ms * 10000))  # relative, in 100ns
                handles = (ct.c_void_p * 2)(handle, timer)
                if arm(timer, ct.byref(due), 0, None, None, False):
                    return (wait_any(2, handles, False, ceil(ms)) == 0
                            and finish(handle, p, done, False))
            finally:
                close(timer)
    ms = ceil(1000 * (deadline - monotonic()))
    return ms > 0 and wait(handle, p, done, ms, False)


def _wait_client_slot314(lock, deadline, *, checkpoint=None):
    """Queue for the very same byte. Never sleep or publish a command here.

    A separate overlapped handle to the original file lets Windows hand the
    byte directly to a waiter on unlock. No path lookup, waiter files or PID
    records. There is just one operation on this handle; it is its own event.
    """
    import ctypes as ct
    api = _file_queue314()
    if not api or monotonic() >= deadline:
        return None
    Overlapped, reopen, close, acquire, release, _, cancel, finish, _ = api
    op, done = Overlapped(), ct.c_uint32()
    p = ct.byref(op)
    # GENERIC_READ | GENERIC_WRITE, share read/write, FILE_FLAG_OVERLAPPED.
    handle = reopen(msvcrt.get_osfhandle(lock.fileno()), 0xc0000000, 3, 0x40000000)
    if handle in (None, ct.c_void_p(-1).value):
        return None

    def unlock():
        try:
            if not release(handle, 0, 1, 0, p):
                raise ct.WinError(ct.get_last_error())
        finally:
            close(handle)

    transferred = pending = held = False
    try:
        # LOCKFILE_EXCLUSIVE_LOCK; offset 0, length 1, as in LK_NBLCK.
        pending = True
        if not acquire(handle, 2, 0, 1, 0, p):
            if ct.get_last_error() != 997:  # ERROR_IO_PENDING
                pending = False
                return None
            # Keep one outstanding LockFileEx. Only a long MCP wait checks its
            # worker's cancellation between waits. The same pending op, handle
            # and final precise timer serve the entire turn, even at cancellation.
            while checkpoint is not None and deadline - monotonic() > .350:
                if api[5](handle, p, ct.byref(done), 350, False):  # GetOverlappedResultEx
                    break
                if ct.get_last_error() != 258:  # WAIT_TIMEOUT
                    return None
                checkpoint()
            else:
                if not _wait_for_grant314(api, handle, p, ct.byref(done), deadline):
                    return None
        pending, held = False, True
        if monotonic() >= deadline:
            return None
        transferred = True
        return unlock
    finally:
        if not transferred:
            # Cancellation can race the grant. Drain even when cancellation
            # reports "not found": the kernel still owns op until completion.
            # A late grant belongs to this private handle, not to a session.
            try:
                if pending:
                    cancel(handle, p)
                    held = finish(handle, p, ct.byref(done), True)
                if held:
                    release(handle, 0, 1, 0, p)
            finally:
                close(handle)


def _acquire_client_slot(lock, *, blocking, timeout, handoff=False, turn=None):
    """Absorb momentary client contention only before a session exists.

    The one-byte lease is never stolen. No mailbox file, journal entry or
    command has been published, so waiting cannot replay an operation.
    Nonblocking observers and long renders must return promptly.
    """
    deadline = None
    delay = .004
    while True:
        lock.seek(0)
        try:
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            return
        except OSError as exc:
            if (exc.errno not in (errno.EACCES, errno.EAGAIN, errno.EDEADLK)
                    and getattr(exc, "winerror", None) != 33):
                raise BridgeError("The Cubase client lock is unavailable.") from exc
            now = monotonic()
            if deadline is None:
                if blocking and handoff and turn is not None:
                    turn.contended = True
                    turn.checkpoint()
                    deadline = min(turn.until, now + max(0., timeout))
                else:
                    deadline = now + (min(.350, max(0., timeout)) if blocking else 0.)
                if handoff and now < deadline:
                    release = (_wait_client_slot314(lock, deadline, checkpoint=turn.checkpoint)
                               if turn is not None else _wait_client_slot314(lock, deadline))
                    if release is not None:
                        return release
                    now = monotonic()
            if now >= deadline:
                raise BridgeError("Another Cubase client is using the bridge. No command was sent for this session.") from exc
            sleep(min(delay, deadline - now))
            if turn is not None:
                turn.checkpoint()
                if monotonic() >= deadline:
                    raise BridgeError("Another Cubase client is using the bridge. No command was sent for this session.") from exc
            delay = min(.025, delay * 2)


# The existing interactive default also caps admission for long render/test clients.
_DEFAULT_TIMEOUT315 = 6.0


@dataclass
class _ReadTurn315:
    owner: object
    until: float
    checkpoint: Callable[[], None]
    held: bool = False
    contended: bool = False


_READ_TURN315 = ContextVar("cubase_read_turn315", default=None)


@contextmanager
def _read_turn315(owner, checkpoint):
    """One dispatch, including display resolution. Never renew on the next session."""
    turn = None
    if isinstance(owner, NativeMailbox) and owner.timeout > 0:
        turn = _ReadTurn315(owner, monotonic() + min(owner.timeout, _DEFAULT_TIMEOUT315), checkpoint)
    token = _READ_TURN315.set(turn)
    try:
        yield
    finally:
        _READ_TURN315.reset(token)


class NativeMailbox:
    def __init__(self, root: Path, timeout: float = _DEFAULT_TIMEOUT315, *, journal: RequestJournal | None = None,
                 expected_project_id: str | None = None, expected_host: str | None = None) -> None:
        from .host_identity import HostPin, register_pin
        from .release16 import mailbox_path, version
        expected_host = version(expected_host)
        self.root = mailbox_path(root)
        self.timeout = timeout
        self.journal = journal
        self.expected_project_id = expected_project_id
        self.host_pin = HostPin(expected=expected_host)  # R1-C1: one bound host per server session
        register_pin(self.root, self.host_pin)
        self._lock = Lock()
        self.history_index = HistoryIndex(journal)

    def request_evidence(self, request_id: str) -> tuple[JournalEntry | None, dict | None]:
        if self.journal is None:
            return None, None
        try:
            entry = self.journal.lookup(request_id)
        except (OSError, sqlite3.Error) as exc:
            raise BridgeError("The Cubase request record could not be read.") from exc
        if entry is None or entry.archive_path.parent != self.root / "bridge-results":
            return None, None
        request = entry.request
        if (self.expected_project_id is not None
                and self.expected_project_id != f"{request.pid}.{request.thread}.{request.project_root}"):
            return None, None
        reply = _read_reply(entry.archive_path) or _read_reply(self.root / "bridge-response.json")
        if type(reply.get("id")) is not int or reply["id"] != entry.request.request_id:
            reply = None
        return entry, reply

    def request_status(self, request_id: str) -> dict:
        result = {"request_id": request_id, "status": "unknown"}
        entry, reply = self.request_evidence(request_id)
        try:
            history = self.history_index.request_info(request_id, self.expected_project_id)
        except (OSError, ValueError, sqlite3.Error):
            history = None
        if history:
            result.update(history=history, automatic_retry_allowed=False)
        if entry is None:
            if history:
                # A retain alias exists only after a verified MIDI write and its own confirmed release.
                # An owned Undo entry alone does not prove every operation in a group succeeded.
                result["status"] = "finalized" if history.get("retain_request_id") else "history_recorded"
                result["evidence"] = "registered_edit_and_retain" if history.get("retain_request_id") else "registered_history"
            return result
        request = entry.request
        expected = entry.expected or {}
        if expected.get("kind") == "note_insert":
            result["operation"] = "add_midi_notes"
        elif expected.get("kind") == "note_values":
            result["operation"] = "edit_midi_notes"
        elif expected.get("kind") == "control_values":
            result["operation"] = "edit_midi_controls"
        elif expected.get("kind") == "midi_event_channels":
            result["operation"] = "midi_set_event_channels"
        elif expected.get("kind") == "retention":
            result["operation"] = "finalize_midi_edit"
            result["mutation_request_id"] = expected["mutation_request_id"]
        if entry.item_index is not None:
            result["transaction_item"] = entry.item_index  # keyed by the transaction's request id
        host = getattr(entry, "host", None)
        if host:
            result["host"] = host  # R1-C1: the Cubase build this write was addressed to
            bound = self.host_pin.bound
            if bound is not None and bound.version and host.get("version") not in (None, bound.version):
                result["host_note"] = (f"recorded on Cubase {host.get('version')}; this session is bound to "
                                       f"{bound.label}")
        result["status"] = (entry.outcome if reply is None and entry.outcome is not None
                            else classify_recorded_response(request, expected, reply, item_index=entry.item_index,
                                                            retain_index=entry.retain_index,
                                                            expected_count=getattr(entry, "expected_count", None)))
        return result

    @contextmanager
    def _client_lock(self, blocking: bool):
        if not self._lock.acquire(blocking=blocking):
            raise BridgeError("A local Cubase operation is in progress.")
        try:
            yield
        finally:
            self._lock.release()

    @contextmanager
    def session(self, *, blocking: bool = True) -> Iterator[MailboxSession]:
        if not self.root.is_dir():
            raise BridgeError("The configured Cubase bridge mailbox directory does not exist.")
        turn = _READ_TURN315.get() if blocking else None
        if turn is not None and turn.owner is not self:
            turn = None
        if turn is not None and turn.held:
            raise BridgeError("A local Cubase operation is in progress.")
        with self._client_lock(blocking), (self.root / "bridge-client.lock").open("a+b") as lock:
            if turn is not None:
                turn.contended = False
            # Never extend or introduce a queue cancellation point during
            # follow-up sessions after a write. Keep the lease through flush.
            admission = turn
            if turn is not None and was_published(current_tool_writes()):
                admission = None
            release = _acquire_client_slot(lock, blocking=blocking, timeout=self.timeout, handoff=True, turn=admission)
            try:
                if turn is not None:
                    turn.held = True
                    if turn.contended:
                        turn.checkpoint()
                        if monotonic() >= turn.until:
                            raise BridgeError("Another Cubase client is using the bridge. No command was sent for this session.")
                session = MailboxSession(self.root, self.timeout, self.journal, self.expected_project_id)
                session.host_pin = self.host_pin
                from .host_identity import session_scope
                session.history_index = self.history_index
                try:
                    with session_scope(self.host_pin):   # R10-C3 (P1-1): this session's host record and UI-lane pin
                        yield session
                except BaseException:
                    session.discard("not_sent_the_tool_call_failed_before_use")
                    raise
                session.flush()  # queued ops are sent while this client still holds the mailbox
            finally:
                if turn is not None:
                    turn.held = False
                if release is not None:
                    release()
                else:
                    lock.seek(0)
                    msvcrt.locking(lock.fileno(), msvcrt.LK_UNLCK, 1)
