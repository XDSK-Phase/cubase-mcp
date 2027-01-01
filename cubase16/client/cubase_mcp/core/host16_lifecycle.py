"""P8 isolated 16 lifecycle. The published facade remains the public interface.

Native documents bind the named path per operation. Earlier sandbox builds
still require a configured folder. Both reuse the same process, document,
revision and dialog ownership checks. No helper process launches a second Cubase.
"""
from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
import hashlib
import os
import re
import stat
import time


OBSERVE = "inspect_project_windows"
OPEN_BUILDS: frozenset[str] = frozenset()
CLOSE_BUILDS: frozenset[str] = frozenset()
_CLOSE_REASON = "native_project_close_pending_live_observation"
_OPEN_REASON = "hub_file_transfer_pending_independent_review"
_HEX = re.compile(r"[0-9a-fA-F]{1,16}")


class Refusal(Exception):
    def __init__(self, why: str, *, user: bool = False):
        self.why, self.user = why, user
        super().__init__(why)


class NotSent(Refusal):
    """The bridge refused before it posted anything."""
    outcome = "not_submitted"
    reply: dict = {}


def _need(ok, why, *, user=False):
    if not ok:
        raise Refusal(why, user=user)


def _hex(value) -> str:
    _need(isinstance(value, str) and _HEX.fullmatch(value) and int(value, 16),
          "project_or_window_identity_unverified")
    return f"{int(value, 16):x}"


@dataclass(frozen=True)
class Binding:
    pid: int
    thread: int
    build: str
    process_birth: int
    exe: str
    trial: bool = True  # historical bindings came from sandbox-only builds

    def handle(self, root):
        return f"{self.pid}.{self.thread}.{root}"


_TRIAL_REQUEST = object()


@dataclass(frozen=True)
class _Trial:
    binding: Binding
    sandbox: str | None
    opening: bool
    scope: tuple | None = None
    close_evidence: dict | None = None
    close_snapshot_v1: bool | None = None
    window_features: frozenset[str] = frozenset()
    sampler_create: bool = False
    drum_create: bool = False
    arranger_create: bool = False
    chord_create: bool = False

    @property
    def sandbox_only(self):
        # The operator's explicit folder applies to stamped and unstamped
        # builds alike. A directory inferred later for one document is not it.
        return self.sandbox is not None or (self.binding.trial and "native_documents_v1" not in self.window_features)


def _host_input(raw):
    # A button held elsewhere on the desktop says nothing about the Cubase document.
    return raw.get("busy_reason") in (
        "host_text_edit_caret_active", "host_in_menu_mode", "host_in_popup_menu",
        "host_in_system_menu", "host_in_move_size_loop", "host_mouse_capture",
        "phrase_or_render_pending") or raw.get("recording") is True


@dataclass(frozen=True)
class _CloseOwner:
    """The same document revision for one decision only. No cached approvals."""
    history: str | None
    modified: bool | None
    epoch: int

    @classmethod
    def read(cls, raw, *, require_history):
        _need(not _host_input(raw), "user_took_over_project", user=True)
        history = raw.get("history_token")
        _need(not require_history or history is not None, "close_history_unverified")
        _need("modified" in raw and (type(raw["modified"]) is bool or raw["modified"] is None)
              and type(raw.get("scope_epoch")) is int and raw["scope_epoch"] >= 0,
              "close_snapshot_unverified")
        return cls(_hex(history) if history is not None else None, raw["modified"], raw["scope_epoch"])

    def matches(self, raw, *, light=False):
        other = type(self).read(raw, require_history=self.history is not None)
        # Ordinary reads omit the device-tree walk. Only this *explicit* partial
        # answer may defer to a prior full sample and the native final check.
        _need(self.history == other.history and self.epoch == other.epoch and
              (self.modified is other.modified or
               light and other.modified is None and _nothing_seen(raw)),
              "close_snapshot_changed", user=True)

    def wire(self):
        _need(self.history, "close_history_unverified")
        dirty = "unknown" if self.modified is None else str(int(self.modified))
        return f":expected_history={self.history}:expected_epoch={self.epoch}:expected_modified={dirty}"


def _scope(snapshot):
    return (snapshot.roots, snapshot.active, snapshot.node, snapshot.epoch, snapshot.path)


def _check_scope(port, snapshot):
    ticket = getattr(port, "reviewed", None)
    if isinstance(ticket, _Trial) and ticket.scope is not None:
        _need(ticket.binding == port.binding and _scope(snapshot) == ticket.scope,
              "active_project_changed_before_dispatch")


def _target(binding, value):
    _need(isinstance(value, str) and value, "explicit_project_handle_required")
    parts = value.split(".")
    if len(parts) == 3:
        _need(parts[:2] == [str(binding.pid), str(binding.thread)], "project_pid_or_thread_changed")
        value = parts[2]
    elif len(parts) == 1 and value[:2].lower() == "0x":
        # cubase_status.open_projects[].root is a prefixed token on 16.
        # Only the standalone root may have this prefix, exactly once.
        value = value[2:]
    return _hex(value)


def _local_name(p: Path):
    # Limit P8 to a literal, canonical sandbox copy. No device, UNC, ADS,
    # trailing-dot aliases, reserved names, shell expansion or parent components.
    s = str(p)
    _need(p.is_absolute() and ".." not in p.parts and not s.startswith(("//", "\\\\")) and
          not any(ord(c) < 32 for c in s), "local_absolute_sandbox_path_required")
    if os.name == "nt":
        _need(re.fullmatch(r"[a-zA-Z]:", p.drive), "local_drive_required")
    for part in p.parts[1:]:
        _need(not re.search(r'[:<>"/\\|?*]', part) and part[-1:] not in {".", " "}, "invalid_path_component")
        _need(not re.fullmatch(r"(con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\..*)?", part, re.I),
              "device_name_refused")


def _plain(p: Path):
    _local_name(p)
    for node in (*reversed(p.parents), p):
        s = node.lstat()
        _need(not stat.S_ISLNK(s.st_mode) and not (getattr(s, "st_file_attributes", 0) & 0x400),
              "reparse_or_link_not_a_sandbox_copy")
    _need(p.resolve(strict=True) == p, "noncanonical_sandbox_copy")
    return s


def _stamp(s):
    _need(stat.S_ISREG(s.st_mode) and s.st_nlink == 1 and s.st_ino, "unique_regular_cpr_copy_required")
    # CPython 3.14 on Windows reports different st_ctime_ns semantics
    # for stat(path) and fstat(handle). Compare the actual file id and common fields.
    return s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns, getattr(s, "st_birthtime_ns", 0)


def _container(head, size):
    # Same two measured RIF2 / classic RIFF CPR variants as p0_project_lifecycle_wire.hpp.
    return ((size >= 16 and len(head) >= 16 and head[:8] == b"RIF2\0\0\0\0" and head[12:16] == b"NUND"
             and int.from_bytes(head[8:12], "big") == size - 16) or
            (size >= 12 and len(head) >= 12 and head[:4] == b"RIFF" and head[8:12] == b"NUND"
             and int.from_bytes(head[4:8], "big") == size - 12))


@dataclass(frozen=True)
class Copy:
    parent: Path
    path: Path
    stamp: tuple
    digest: str

    @classmethod
    def checked(cls, sandbox, source):
        _need(isinstance(sandbox, (str, Path)) and sandbox, "CUBASE_MCP_16_SANDBOX_required")
        _need(isinstance(source, (str, Path)) and source, "explicit_cpr_copy_required")
        parent, path = Path(sandbox), Path(source)
        _local_name(parent)
        _local_name(path)
        _need(path.suffix.lower() == ".cpr" and parent in path.parents and bool(parent.name),
              "explicit_cpr_in_sandbox_required")
        _need(stat.S_ISDIR(_plain(parent).st_mode), "sandbox_directory_required")
        before = _stamp(_plain(path))
        h = hashlib.sha256()
        with path.open("rb") as f:
            _need(_stamp(os.fstat(f.fileno())) == before, "sandbox_copy_replaced")
            head = f.read(16)
            _need(_container(head, before[2]), "invalid_cpr_container")
            h.update(head)
            while chunk := f.read(1024 * 1024):
                h.update(chunk)
            _need(_stamp(os.fstat(f.fileno())) == before, "sandbox_copy_changed")
        _need(_stamp(_plain(path)) == before, "sandbox_copy_replaced")
        return cls(parent, path, before, h.hexdigest())

    def unchanged(self, *, digest=False):
        _need(_stamp(_plain(self.path)) == self.stamp, "sandbox_copy_changed")
        if digest:
            _need(Copy.checked(self.parent, self.path) == self, "sandbox_copy_content_changed")


def _nothing_seen(raw):
    """No term says modified, or only a device or window term could not be read: that stops nothing."""
    return raw.get("modified") is False or raw.get("modified") is None and raw.get("modified_reason") == "device_or_window_term_not_read"


def _marked_by(raw):
    if raw.get("modified_source") != "device_nodes":
        return ""
    names, more = raw.get("modified_devices") or [], raw.get("modified_devices_more") or 0
    return (f" Changed: {', '.join(names)}{f' and {more} more' if more else ''}. " + (raw.get("modified_note") or "")).rstrip()


@dataclass(frozen=True)
class Snapshot:
    roots: tuple[str, ...]
    active: str | None
    node: str | None
    epoch: int
    path: str | None
    raw: dict

    @classmethod
    def checked(cls, binding, reply):
        snapshot = cls.registry(binding.pid, binding.thread, reply)
        _need(reply.get("ui_idle") is True and reply.get("busy_reason") is None and
              reply.get("disabled_windows") == 0 and type(reply.get("visible_windows")) is int and
              reply["visible_windows"] > 0, "user_or_dialog_has_control", user=True)
        return snapshot

    @classmethod
    def registry(cls, pid, thread, reply):
        """A read-only registry snapshot, even when user input prevents any UI operation."""
        _need(type(pid) is int and pid > 0 and type(thread) is int and thread > 0 and
              isinstance(reply, dict) and reply.get("ok") is True and
              all(type(reply.get(k)) is int and reply[k] == value for k,value in (
                  ("pid",pid), ("expected_pid",pid), ("thread",thread), ("thread_id",thread),
                  ("host_writes",0), ("host_calls_this_request",0))), "host_or_thread_changed")
        _need(reply.get("read_only") is True and reply.get("memory_only") is True and
              reply.get("project_touched") is False and reply.get("registry_verified") is True,
              "registry_memory_read_unverified")
        count, roots = reply.get("project_count"), reply.get("open_roots")
        _need(type(count) is int and isinstance(roots, list) and len(roots) == count and
              "active_node" in reply and "active_root" in reply, "project_registry_incomplete")
        roots = tuple(_hex(root) for root in roots)
        active = _hex(reply["active_root"]) if reply["active_root"] is not None else None
        node = _hex(reply["active_node"]) if reply["active_node"] is not None else None
        epoch = reply.get("scope_epoch")
        _need(len(set(roots)) == count and (not active or active in roots) and (bool(active) == bool(node))
              and type(epoch) is int and epoch >= 0, "project_registry_inconsistent")
        return cls(roots, active, node, epoch, reply.get("path"), reply)

    def empty(self):
        _need(not self.roots and self.active is None and self.node is None and self.path is None and
              self.raw.get("path_state") == "no_active_project", "empty_hub_required")
        _need(self.raw.get("window_snapshot_verified") is True and not self.raw.get("window_issue") and
              self.raw.get("project_windows") == [], "hub_window_snapshot_unverified")

    def named(self, root):
        _need(self.active == root and self.raw.get("native_path_verified") is True and
              self.raw.get("path_state") == "saved" and isinstance(self.path, str) and self.path,
              "active_saved_project_path_unverified")
        return self.node, self.epoch, self.path

    def close_key(self, root, unsaved="refuse"):
        """What must not change between the decision and the close. The window itself is found and checked again by the
        bridge, on the host thread, in the same tick as the message: no window handle leaves this client."""
        doc = self.named(root)
        r = self.raw
        # known changes: 15's answer without its question. Otherwise sent, and the question is answered, as on 15.
        _need(r.get("modified") is not True or unsaved == "discard", "project_has_unsaved_changes", user=True)
        return doc, self.roots


# 15 closes a project while the user holds a mouse button or has a text caret somewhere (no check in facade.py:14370-14480)
_NOT_IN_THE_WAY = ("user_mouse_button_down", "host_text_edit_caret_active")



# These are plain registry/window race errors during a passive close read. None
# proves the project closed. Class, guard, fault and latch failures are not here.
_CLOSE_REGISTRY_RACE = (
    "project_manager_not_published", "open_project_list_empty_mismatch",
    "open_project_nodes_changed", "active_project_membership_mismatch", "project_manager_changed",
    "registry_changed_during_window_read", "probe_requires_serving_thread_to_own_a_visible_host_window",
)


def _passive_close_read(raw):
    return (not _host_input(raw) and not any(raw.get(k) for k in (
        "submitted", "executed", "result_unknown", "interim", "final_reply_follows_under_this_id",
        "native_called", "latched", "latched_for_good", "stopped_at", "stop_reason", "host_fault", "modal_windows")))


def _close_probe_issue(binding, reply):
    """Split the combined registry refusal. Never echo native text, paths or window titles."""
    info = {"issue": "close_observation_invalid"}
    if not isinstance(reply, dict):
        return info
    if type(reply.get("id")) is int and reply["id"] > 0:
        info["request_id"] = str(reply["id"])
    for key, value in (("pid", binding.pid), ("thread", binding.thread),
                       ("expected_pid", binding.pid), ("thread_id", binding.thread)):
        if reply.get("ok") is False and key in ("expected_pid", "thread_id") and key not in reply:
            continue  # projectError has only the common PID and thread header
        if type(reply.get(key)) is not int or reply[key] != value:
            why = "host_or_thread_changed" if type(reply.get(key)) is int else "close_observation_identity_missing"
            return dict(info, issue=why, field=key)
    mode = getattr(binding, "trial", None)
    if type(mode) is not bool or reply.get("trial", False) is not mode:
        return dict(info, issue="document_observation_mode_changed")
    for key in ("host_calls_this_request", "host_writes"):
        if key == "host_writes" and reply.get("ok") is False and key not in reply:
            continue
        if type(reply.get(key)) is not int or reply[key] != 0:
            return dict(info, issue="close_observation_read_unverified", field=key)
    if reply.get("ok") is False:
        code = reply.get("error")
        known = _CLOSE_REGISTRY_RACE + (
            "registry_unavailable", "registry_fields_unreadable", "open_project_node_unreadable",
            "read_chain_guarded_read_fault", "probe_requires_the_initialize_thread",
            "probe_latched_for_process_after_cpp_exception", "probe_latched_after_mismatch",
            "probe_disabled_after_host_fault", "read_chain_self_check_failed",
        )
        info.update(issue="close_observation_refused", native_error=code if code in known else "other_refusal")
        if (code in _CLOSE_REGISTRY_RACE and "request_id" in info and _passive_close_read(reply)
                and not _close_read_conflict(binding, reply)
                and all(reply.get(k) is False for k in ("submitted", "executed", "project_touched"))):
            info["issue"] = "close_registry_read_refused"
    return info


def _close_read_conflict(binding, raw):
    # projectError does not normally include a busy, execution or session marker.
    # Explicit conflicts are not silence, even on the first refused read.
    if (_host_input(raw) or raw.get("busy") or raw.get("disabled_windows") or raw.get("modal_windows")
            or raw.get("ui_idle") is False or raw.get("busy_reason")):
        return "user_or_dialog_has_control"
    if (raw.get("build_id", binding.build) != binding.build or raw.get("session_changed")
            or raw.get("operation", OBSERVE) != OBSERVE or raw.get("active_project_changed")):
        return "binding_unconfirmed"
    if (raw.get("read_only") is False or raw.get("memory_only") is False or any(raw.get(k) for k in (
            "mutation_submitted", "writes_performed", "state_unknown", "execution_unknown",
            "submitted_result_unknown"))):
        return "read_unverified"
    return None


def _settled_discard319(port, answer, prompts):
    """Closed refers to the original dialog only, never evidence of document closure."""
    if (len(prompts) != 1 or answer.get("native_save") is not False
            or answer.get("requested_unsaved") != "discard" or answer.get("effective_unsaved") != "discard"
            or answer.get("dialogs_posted") != 1 or not getattr(port, "drawn_close_id_v1", False)
            or "drawn_close_id_v1" in getattr(port, "lost_window_features", ())):
        return False
    prompt = prompts[0]
    return (prompt.get("rule") == "save_changes" and prompt.get("answer") == "dont_save"
            and bool(prompt.get("dialog")) and prompt.get("posted") is True
            and prompt.get("status") == "posted" and prompt.get("dialog_closed") is True
            and prompt.get("answer_consumed") is True and prompt.get("do_not_replay") is True
            and type(prompt.get("messages_posted")) is int and prompt["messages_posted"] == 3
            and not any(prompt.get(k) for k in ("error", "failed_message", "result_unknown")))


def _closed_hub_read(port, binding, rid, probe, until, clock, delay, *, recovery_session=None):
    """Only the last project was closing. Never resume prompt handling or submit another action."""
    seen = {str(rid), probe["request_id"]}
    while True:
        _need(port.binding == binding and port.close_request == rid, "close_recheck_binding_changed")
        if recovery_session is None:
            raw = port.observe(None)
        else:
            # One synchronous read. Do not keep this cap across sleeps, dialog
            # handling, a different operation or an exception in the read.
            previous = recovery_session.probe_deadline
            try:
                recovery_session.probe_deadline = until
                raw = port.observe(None)
            except Exception:
                if clock() >= until:
                    probe["recheck"] = "registry_wait_expired"
                raise
            finally:
                recovery_session.probe_deadline = previous
        note = _close_probe_issue(binding, raw)
        current = note.get("request_id")
        if current:
            probe["recheck_request_id"] = current
        _need(port.binding == binding and port.close_request == rid and current and current not in seen,
              "close_recheck_mismatch")
        seen.add(current)
        if note.get("native_error"):
            probe["last_refusal"] = note["native_error"]
        if conflict := _close_read_conflict(binding, raw):
            probe["recheck"] = conflict
            raise Refusal("close_recheck_mismatch")
        if raw.get("ok") is True:
            return raw  # caller still requires a complete, newer, idle and empty Hub
        if note["issue"] != "close_registry_read_refused":
            probe["recheck"] = note["issue"]
            raise Refusal("close_recheck_unverified")
        probe["registry_refusals"] = probe.get("registry_refusals", 1) + 1
        left = until - clock()
        probe["recheck"] = "registry_wait_expired"
        _need(left > 0, "close_observation_timeout")
        delay(min(left, 0.2))
        _need(clock() < until, "close_observation_timeout")
        probe["recheck"] = "read_unavailable"


def _closing_sample(port, root=None, *, settling=False, for_return=False):
    """_sample for a close. What the ordinary read leaves out in those moments, and while a history group is open, the bridge's
    prompt list still gives: modified. Unknown there too: None, and the close is sent, as on 15."""
    reply = port.observe(root)
    if (root and isinstance(reply, dict) and reply.get("ok") is False
            and reply.get("error") == "window_active_project_changed"
            and reply.get("pid") == port.binding.pid and reply.get("thread") == port.binding.thread):
        raise Refusal("window_active_project_changed")
    # A closing window can disappear one tick before the Hub becomes visible.
    # This is not an identity verdict. Retry only the observation on an exact,
    # already submitted close, never a close request or an answer.
    # Even with a disabled window, a menu, drag or recording is real input.
    # Do not let a later empty registry erase that observation.
    if (settling and _trial_port(port) and isinstance(reply, dict)
            and reply.get("pid") == port.binding.pid and reply.get("thread") == port.binding.thread):
        _need(not _host_input(reply), "user_took_over_project", user=True)
    if (settling and isinstance(reply,dict) and reply.get("ok") is False
            and reply.get("pid")==port.binding.pid and reply.get("thread")==port.binding.thread
            and reply.get("error") in ("host_busy","registry_changed_during_window_read",
                                       "probe_requires_serving_thread_to_own_a_visible_host_window")
            and not any(reply.get(k) for k in ("host_writes","host_calls_this_request","project_touched","submitted",
                                              "executed","result_unknown","latched","latched_for_good"))
            and all(reply.get(k,v)==v for k,v in (("expected_pid",port.binding.pid),("thread_id",port.binding.thread)))):
        return None
    if isinstance(reply, dict) and reply.get("ok") is True and reply.get("disabled_windows") == 0:
        if for_return or _trial_port(port):
            _need(not _host_input(reply), "user_took_over_project", user=True)
        if reply.get("busy_reason") in _NOT_IN_THE_WAY:
            reply = {**reply, "ui_idle": True, "busy_reason": None}
        if not for_return and root and reply.get("ui_idle") is True and reply.get("modified") is None and not _nothing_seen(reply):
            seen = port.census() or {}
            if seen.get("active_root") == reply.get("active_root") and seen.get("scope_epoch") == reply.get("scope_epoch"):
                if _trial_port(port):
                    _need(not _host_input(seen), "user_took_over_project", user=True)
                    if reply.get("history_token") is None:
                        reply = {**reply, "history_token": seen.get("history_token")}
                    else:
                        _need(_hex(reply["history_token"]) == _hex(seen.get("history_token")),
                              "close_snapshot_changed", user=True)
                reply = {**reply, "modified": seen.get("modified"), "modified_reason": seen.get("modified_reason"),
                         **{k: seen.get(k) for k in ("modified_source", "modified_devices", "modified_devices_more", "modified_note")}}
    try:
        return Snapshot.checked(port.binding, reply)
    except Refusal as exc:
        if settling and exc.why == "host_or_thread_changed":
            exc.close_probe = _close_probe_issue(port.binding, reply)
        raise


def _sample(port, root=None):
    reply = port.observe(root)
    return Snapshot.checked(port.binding, reply)


def _when_free(read, port, clock, delay, seconds=12.0):
    """A menu, a drag or a passing window is waited for, as 15 does (its close is sent again for 12 s, facade.py _project_close);
    an open question is not."""
    until = clock() + seconds
    while True:
        try:
            return read()
        except Refusal as e:
            if e.why != "user_or_dialog_has_control" or clock() >= until or _question(port.census()):
                raise
            delay(0.2)


_HUB = ("Cubase Pro Hub", "Cubase Hub")   # empty_project.py _hub; the same title on 16 (live w2)


def _when_started(port, census, clock, delay, seconds):
    """A starting Cubase shows its own windows first (live w2c b-01: a plug-in that did not answer the scan). With no project open
    this waits for the Hub without a question, as empty_project.py _hub asks for it; a Cubase set to show no Hub is ready after 12 s
    without a question. A question that stands for a minute is named; a start without one is given `seconds`."""
    until, calm, asked = clock() + seconds, None, None
    while clock() < until and not (census or {}).get("project_count"):
        free = census is not None and not _question(census)
        calm = (clock() if calm is None else calm) if free else None
        asked = (clock() if asked is None else asked) if _question(census) else None
        if asked is not None and clock() - asked >= 60.0:
            break
        if free and (clock() - calm >= 12.0 or any(w.get("title") in _HUB and w.get("enabled") for w in census.get("windows") or [])):
            break
        delay(0.5)
        census = port.census()
    return _when_free(lambda: _sample(port), port, clock, delay)


def _same_copy(now, copy):
    _need(now.active, "opened_project_not_active")
    now.named(now.active)
    _need(Path(now.path) == copy.path, "different_project_opened")
    # Windows can enable case sensitivity on a per-directory basis.
    _need(_stamp(_plain(Path(now.path)))[:2] == copy.stamp[:2], "opened_file_identity_mismatch")


def _sandbox_project(sandbox, path, *, existing=False):
    _need(sandbox and path, "explicit_cpr_in_sandbox_required")
    parent, file = Path(sandbox), Path(path)
    _local_name(parent)
    _local_name(file)
    _need(parent.name and parent in file.parents and file.suffix.lower() == ".cpr", "explicit_cpr_in_sandbox_required")
    if existing:
        return _stamp(_plain(file))
    # 15 can close a project even if the backing file was removed.
    return None


def _close_stamp(port, sandbox, path, allow_missing):
    # Native close binds the open document, not a new file on disk. Keep the
    # identity check for files that were present and require the same absence
    # for files removed before a refuse-on-dirty close.
    try:
        return _sandbox_project(sandbox, path, existing=True)
    except FileNotFoundError:
        if not (allow_missing and _ordinary(port) and not getattr(port, "configured_root", None)):
            raise
        parent = _plain(Path(path).parent)
        _need(stat.S_ISDIR(parent.st_mode), "project_directory_unavailable")
        return None


def _ordinary(port):
    # A missing binding on a legacy port never enables document or quit support.
    binding = getattr(port, "binding", None)
    reviewed = getattr(port, "reviewed", None)
    if isinstance(reviewed, _Trial):
        return reviewed.binding == binding and not reviewed.sandbox_only
    return getattr(binding, "trial", None) is False


def _trial_port(port):
    return getattr(port, "sandbox_trial", False) is True


def _guard_census(port, current, *, allow_open=False, terms=False):
    """No implicit interaction with a dialog, a second caller or a different active document."""
    census = port.census(terms=True) if terms else port.census()
    _need(census and census.get("complete") is True and isinstance(census.get("windows"), list)
          and not _question(census) and census.get("disabled_windows") == 0,
          "user_or_dialog_has_control", user=True)
    active = census.get("active_root")
    _need((_hex(active) if active is not None else None) == current.active
          and census.get("scope_epoch") == current.epoch and census.get("project_count") == len(current.roots),
          "active_project_changed_before_dispatch")
    _need((census.get("close") or {}).get("pending") is False and
          (allow_open or (census.get("open") or {}).get("pending") is False),
          "lifecycle_request_already_pending", user=True)
    return census


def _trial_owner(port, before, unsaved):
    """Only a save or discard decision may need a full device read before closing."""
    current = _CloseOwner.read(before.raw, require_history=getattr(port, "close_snapshot_v1", False))
    first = getattr(getattr(port, "reviewed", None), "close_evidence", None)
    if first is not None:
        _CloseOwner.read(first, require_history=current.history is not None).matches(before.raw)
    complete = unsaved == "discard" or (unsaved == "save" and _nothing_seen(before.raw))
    return _trial_revision(port, before, current, complete=complete)


def _trial_revision(port, before, current, *, complete):
    """Pair each scoped observation with its modal census. Never complete a different revision."""
    full = complete and current.modified is None
    seen = _guard_census(port, before, terms=full)
    if full:
        # The light read explicitly omitted device terms. The existing census
        # can include them; a missing or mismatched history is never filled in.
        detailed = _CloseOwner.read(seen, require_history=current.history is not None)
        detailed.matches(before.raw, light=True)
        return detailed
    current.matches(seen)
    return current


def _pending_matches(port, census):
    owner = getattr(port, "close_owner", None)
    state = census.get("close") or {}
    request = getattr(port, "close_request", None)
    if not (owner and type(request) is int and request > 0 and
            type(state.get("close_request_id")) is int and state["close_request_id"] == request
            and state.get("close_snapshot_current") is True):
        return False
    try:
        owner.matches(census, light=True)
    except Refusal:
        return False
    return True


def _trial_open_guard(port, snapshot, sandbox, *, recheck=False):
    """The PID-only registry deliberately omits history, transport and dirty state."""
    lost = getattr(port, "lost_window_features", ())
    _need("open_compare_v1" not in lost, "open_compare_capability_changed")
    if not snapshot.roots:
        current = _sample(port) if recheck else snapshot
        _need(_scope(current) == _scope(snapshot), "active_project_changed_before_dispatch")
        current.empty()
        _need(not _host_input(_guard_census(port, current)), "user_took_over_project", user=True)
        return (None, current.epoch, None), None

    # Observe history only for the one named project already inside this sandbox.
    _need("open_origin_v1" not in lost, "open_origin_capability_changed")
    daily = _ordinary(port) and not getattr(port, "configured_root", None)
    _need((daily or len(snapshot.roots) == 1) and snapshot.active, "sandbox_project_or_empty_hub_required")
    snapshot.named(snapshot.active)
    stamp = _sandbox_project(str(Path(snapshot.path).parent) if daily else sandbox, snapshot.path, existing=True)
    scoped = _sample(port, snapshot.active)
    _need(_scope(scoped) == _scope(snapshot), "active_project_changed_before_dispatch")
    scoped.named(snapshot.active)
    _need(not _host_input(scoped.raw), "user_took_over_project", user=True)
    if not daily:
        _need(_nothing_seen(scoped.raw), "other_project_has_unsaved_or_unverified_changes", user=True)
    _need(not getattr(port, "open_compare_v1", False) or scoped.raw.get("history_token") is not None,
          "open_history_unverified")
    origin = ()
    if getattr(port, "open_origin_v1", False):
        # The same scoped read already holds the active node, document, name and light
        # edit terms. Reject a lost or malformed identity before requesting device terms.
        value = scoped.raw.get("open_origin")
        _need(getattr(port, "open_compare_v1", False) and isinstance(value, str)
              and _HEX.fullmatch(value) and int(value, 16), "open_origin_unverified")
        origin = (_hex(value),)
    try:
        light = _CloseOwner.read(scoped.raw, require_history=False)
        verified = _trial_revision(port, scoped, light, complete=True)
    except Refusal as exc:
        if exc.why in ("close_snapshot_changed", "close_history_unverified", "close_snapshot_unverified"):
            raise Refusal("open_" + exc.why[6:], user=exc.user) from exc
        raise
    if not daily:
        _need(verified.modified is False, "other_project_has_unsaved_or_unverified_changes", user=True)
    return (scoped.active, scoped.epoch, verified.history) + origin, stamp


def _own_prompt(port, census, before, root, w):
    state = census.get("close") or {}
    target = getattr(port, "close_window", None)
    # 15 ui_ops._stock_prompt accepts a missing GW_OWNER, never a different explicit owner.
    # The census marks only windows of the current document. Match the original WM_CLOSE
    # window, not the number of disabled windows (a modal can disable the whole desktop).
    owner = w.get("owner")
    marked = [x for x in census.get("windows") or [] if x.get("project_title") in ("recorded", "rule_of_15")]
    disabled = any(x.get("handle") == target and x.get("enabled") is False for x in marked)
    linked = bool(owner) and owner == target
    if not owner and state.get("drawn_question") == w.get("handle"):
        count = census.get("project_count")
        roots = getattr(before, "roots", ())
        linked = type(count) is int and count == 1 and (not roots or len(roots) == 1)
        if type(count) is int and count > 1:
            # The scoped press rechecks pending.dialog, request, root, epoch, file, edit and
            # button pixels on the host thread before consuming the single answer.
            linked = (getattr(port, "drawn_close_id_v1", False) is True
                      and getattr(port, "close_snapshot_v1", False) is True
                      and "drawn_close_id_v1" not in getattr(port, "lost_window_features", ())
                      and count == len(roots) and root in roots and before.active == root
                      and len(marked) == 1 and marked[0].get("host_thread") is True
                      and w.get("owner", False) is None and not w.get("prompt") and w.get("buttons") == [])
    try:
        same = _hex(census.get("active_root")) == root and _hex(state.get("root")) == root
    except Refusal:
        return False
    return (same and target and disabled and linked and _pending_matches(port, census)
            and census.get("complete") is True and len(_questions(census)) == 1 and
            census.get("scope_epoch") == before.epoch and state.get("pending") is True and
            state.get("prompt_answered") is False and not state.get("mismatch_while_changing") and
            w.get("enabled") is True and w.get("host_thread") is True and
            w.get("buttons_complete") is True and bool(w.get("handle")))


def _opened(before, now, copy):
    """What became active is this very file, beside what was open before."""
    _need(set(before.roots) <= set(now.roots), "previous_project_missing_after_open_inspect_only")
    _need(now.active not in before.roots, "opened_project_not_active")
    _need(len(now.roots) == len(before.roots) + 1, "another_project_opened")
    _same_copy(now, copy)
    _need(now.epoch != before.epoch, "open_scope_not_advanced")


def _quiet_hub_frame311(frame):
    """Only passive, question-free observations, never a user handoff."""
    return (not any(frame.get(k) for k in (
                "error", "state_unknown", "receipt_pending", "recovered_from_archive",
                "execution_unknown", "writes_performed", "messages_sent",
                "active_project_changed", "session_changed", "mutation_submitted"))
            and frame.get("busy_reason") in (None, "host_modal_state_disabled_window", "serving_inside_a_sent_message")
            and type(frame.get("disabled_windows")) is int and frame["disabled_windows"] >= 0
            and ("windows" not in frame or isinstance(frame["windows"], list) and
                 all(isinstance(w, dict) and w.get("question") is False and not w.get("prompt")
                     for w in frame["windows"])))


def _after_moved(port, before, copy, census, answer, until, clock, *, direct_hub=False):
    """Open can finish before the window settles, even without a posted folder answer. No UI or open retry."""
    raw = port.observe(None)
    try:
        return Snapshot.checked(port.binding, raw)
    except Refusal as exc:
        if exc.why != "user_or_dialog_has_control":
            raise
        busy = raw.get("busy_reason")
        if direct_hub:
            # Keep the actual reason, without titles. A successful open alone
            # cannot prove the editor is ready for the next operation.
            answer["open_window_observation"] = {k: raw.get(k) for k in (
                "busy_reason", "ui_idle", "visible_windows", "disabled_windows")}
            if (not _quiet_hub_frame311(raw) or not _quiet_hub_frame311(census)
                    or type(raw.get("visible_windows")) is not int or raw["visible_windows"] < 0):
                raise
        if (busy not in (None, "host_modal_state_disabled_window", "serving_inside_a_sent_message") or
                busy is None and not (raw.get("visible_windows") == 0 or raw.get("disabled_windows")) or
                not _passive_close_read(raw) or not _passive_close_read(census) or clock() >= until):
            raise
        observed = Snapshot.registry(port.binding.pid, port.binding.thread, raw)
        _opened(before, observed, copy)
        # Only the same open, same active document, no question or user control.
        def current(c):
            return (c and c.get("complete") is True and isinstance(c.get("windows"), list)
                    and not _question(c) and c.get("active_root") == observed.active
                    and c.get("scope_epoch") == observed.epoch and c.get("project_count") == len(observed.roots)
                    and (c.get("close") or {}).get("pending") is False and c.get("open") == census["open"])
        if not current(census):
            raise
        answer["open_observation_rechecked"] = True
        fresh = port.census()
        if (not current(fresh) or (direct_hub and not _quiet_hub_frame311(fresh))
                or fresh.get("disabled_windows") != 0 or fresh.get("ui_idle") is not True
                or fresh.get("busy_reason") is not None or not _passive_close_read(fresh) or clock() >= until):
            raise
        final = _sample(port)
        if not _passive_close_read(final.raw):
            raise
        _need(_scope(final) == _scope(observed), "active_project_changed_after_open")
        if direct_hub:
            windows = final.raw.get("project_windows")
            if (not _quiet_hub_frame311(final.raw) or final.raw.get("window_snapshot_verified") is not True
                    or final.raw.get("window_issue") or not isinstance(windows, list)
                    or not any(isinstance(w, dict) and w.get("root") == final.active for w in windows)
                    or clock() >= until):
                raise
        return final


def _answers(state):
    """The answered questions as 15 names them (facade.py dialogs_answered)."""
    return [{"rule": a.get("question"), "answer": a.get("answer"),
             "status": ("posted" if a.get("posted") is True else "unconfirmed") if "posted" in a else "applied"}
            for a in state.get("answered") or []]


def _summary(w):
    """A window as 15 names it in stopped_on (ui_ops.py:505-506 _window_summary)."""
    return {"handle": w.get("handle"), "class": w.get("class"), "title": w.get("title"), "rule": w.get("prompt")}


def _questions(census):
    return [w for w in (census or {}).get("windows") or [] if isinstance(w, dict) and w.get("question") is True]


def _question(census):
    """The open question of an inspect_project_prompts reply, a recognised one first."""
    rows = _questions(census)
    return next((w for w in rows if w.get("prompt")), rows[0] if rows else None)


def _listed(binding, now, *, include_next_hint: bool = False):
    """The open projects and the active one, in the form of cubase_status on 15 (facade.py:2321-2332, :14907-14914)."""
    remaining_ids = [binding.handle(r) for r in now.roots]
    active_id = binding.handle(now.active) if now.active else None
    out = {"open_projects_after": [{"root": r, "active": r == now.active, "project_id": binding.handle(r)} for r in now.roots],
           "active_project_after": {"id": active_id, "path": now.path} if now.active else None,
           "scope_epoch_after": now.epoch, "remaining_open_project_count": len(remaining_ids),
           "remaining_project_ids": remaining_ids,
           "active_project_id": active_id,
           "verified_by": "independent inspect_project_windows open-project list"}
    if include_next_hint and remaining_ids and not now.active:
        out["next_hint"] = ("Remaining open project(s) are currently inactive. "
                            "Call project_switch(target_root=<project_id>) with one of remaining_project_ids before editing.")
    return out


def _unloading_mixer(rows, w, window):
    # The unload progress window is counted as a possible question when a
    # different window is disabled. Its title alone never establishes closure.
    return (w and w.get("title") == "卸载 MixConsole" and w.get("handle") and
            (w.get("class") or "").startswith("SteinbergWindowClass") and
            "owner" in w and w["owner"] is None and w.get("enabled") is True and
            not w.get("prompt") and w.get("buttons_complete") is True and w.get("buttons") == [] and
            w["handle"] != window and len(_questions(rows)) == 1 and
            not any(x.get("project_title") for x in rows["windows"]))



def _unknown_return453(result):
    """Retain the observed close and any preflight sample, never promote either to final."""
    result.update(active_project_id=None, active_project_after=None, open_projects_after=None,
                  remaining_project_ids=None, remaining_open_project_count=None, verified_by=None,
                  final_project_state="unknown", do_not_replay=True, automatic_retry_allowed=False,
                  final_project_hint="Check cubase_status before editing. The final active project is unknown.")
    for key in ("scope_epoch_after", "next_hint", "switch_back", "switch_remaining"):
        result.pop(key, None)


def _finish_close453(studio, port, result, ticket, requested, checkpoint):
    """The close decision is final. An explicit return is a separate, one-shot activation."""
    from dataclasses import replace
    from types import SimpleNamespace
    from . import cooperation, host16_project as doc
    binding = port.binding
    roots, previous = ticket.scope[:2]
    prior = binding.handle(previous) if previous else None
    if not isinstance(result, dict) or not result:
        result = dict(status="incomplete", outcome="unknown", result_unknown=True,
                      reason="missing_close_receipt", project_closed=None, close_submitted=None,
                      error="The close receipt is missing. Check cubase_status before editing.")
        _unknown_return453(result)
    result["active_project_id_before"] = prior
    target = result.get("requested_project_id")
    after = result.get("active_project_id")
    ids = result.get("remaining_project_ids") or []
    closed = (result.get("status") == "applied" and result.get("outcome") == "closed_verified"
              and result.get("project_closed") is True and result.get("close_submitted") is True)
    refused = (result.get("reason") == "project_has_unsaved_changes" and result.get("project_closed") is False
               and ((result.get("outcome") == "activated_close_not_submitted" and result.get("close_submitted") is False)
                    or (result.get("close_outcome") == "not_applied" and result.get("close_submitted") is True)))
    moved = (prior and target and target != prior and result.get("activation_submitted") is True
             and (result.get("activation") or {}).get("status") == "applied"
             and (result.get("activation") or {}).get("project_id") == target)
    if requested and moved:
        result["observed_after_close"] = {k: result.get(k) for k in (
            "active_project_id", "open_projects_after", "scope_epoch_after", "verified_by")}
    if not (closed or refused) or any(result.get(k) for k in (
            "result_unknown", "observe_only", "busy", "handed_back", "stopped_on", "close_transition",
            "deferred_by_user_activity", "recovered_from_archive")) or any(
                prompt.get("dialog_closed") is not True for prompt in result.get("prompts") or []):
        if requested:
            result["return_to_previous"] = {"status": "not_run", "reason": "close_not_settled_or_user_control"}
            if moved:
                _unknown_return453(result)
            if closed and moved:
                result.update(status="incomplete", outcome="return_not_run", do_not_replay=True,
                              error="The target closed. Return skipped while Cubase or the user still has control.")
        return result
    if not moved:
        # In a later, independent close do not infer a prior project from a previous call.
        if closed and not after and len(ids) == 1:
            result["switch_remaining"] = {"tool": "project_switch", "args": {"target_root": ids[0]}}
        if requested:
            result["return_to_previous"] = {"status": "not_applicable", "reason": "no_temporary_activation"}
        return result
    if prior == after:
        result["return_to_previous"] = {"status": "already_active", "project_id": prior}
        return result
    expected = {binding.handle(root) for root in roots}
    if closed:
        expected.discard(target)
    if not requested:
        if after == (None if closed else target) and set(ids) == expected and prior in ids:
            result["switch_back"] = {"tool": "project_switch", "args": {"target_root": prior}}
        return result
    guard = SimpleNamespace(activation_started=False)
    result.pop("next_hint", None)
    try:
        guard.session = port.session
        _need(after == (None if closed else target) and prior in ids and set(ids) == expected,
              "active_project_or_list_changed")
        turn = cooperation.current()
        _need(not turn or not (turn.busy or turn.takeover), "user_or_pending_operation")
        current = _closing_sample(port, port.reviewed.scope[1] if refused else None, for_return=True)
        result["observed_before_return"] = dict(_listed(binding, current),
            observation_point="before_return_census_and_activation_guard")
        _need(current.epoch == result.get("scope_epoch_after") and
              (not refused or _scope(current) == port.reviewed.scope) and
              {binding.handle(root) for root in current.roots} == expected and
              (binding.handle(current.active) if current.active else None) == after,
              "active_project_or_list_changed")
        census = _guard_census(port, current)
        for raw in (current.raw, census):
            _need(not _host_input(raw) and not any(raw.get(k) for k in (
                "recovered_from_archive", "result_unknown", "playing", "recording")),
                "user_or_pending_operation")
        guard.reviewed = replace(ticket, scope=_scope(current), close_evidence=None)
        only = doc.R.read_chain_only(port.initial_status)
        # switch_existing checks the expected active root and full open set again.
        # The native request carries that expected root, including 'none'.
        back = doc.switch_existing(studio, only, prior, checkpoint, _close_port=guard)
    except Exception as exc:
        back = {"status": "incomplete" if guard.activation_started else "not_run",
                "outcome": "unknown" if guard.activation_started else "not_submitted",
                "reason": getattr(exc, "why", None) or type(exc).__name__,
                "request_id": getattr(exc, "request_id", None)}
    if not isinstance(back, dict) or not back.get("status"):
        back = dict(status="incomplete" if guard.activation_started else "not_run",
                    outcome="unknown" if guard.activation_started else "not_submitted",
                    reason="missing_return_receipt",
                    request_id=back.get("request_id") if isinstance(back, dict) else None)
    result["return_to_previous"] = back
    if guard.activation_started:
        result["requests_sent"] = result["requests_sent"] + 1 if back.get("request_id") else None
    proof = back.get("activation") if isinstance(back.get("activation"), dict) else {}
    if (guard.activation_started and not back.get("result_unknown") and back.get("outcome") != "unknown"
            and back.get("status") == "applied" and back.get("project_id") == prior and back.get("changed") is True
            and proof.get("identity_effect_verified") is True and proof.get("open_project_set_preserved") is True
            and proof.get("final_registry_checked") is True and proof.get("transition_pending") is False):
        result.update(active_project_id=prior, active_project_after={"id": prior, "path": back.get("path")},
                      open_projects_after=[dict(row, active=row["project_id"] == prior)
                                           for row in result["open_projects_after"]],
                      verified_by="inspect_project_windows then activate_native_project final registry")
        result.pop("scope_epoch_after", None)
    else:
        # Keep the close evidence separate. No second activation or close, including on lost replies.
        _unknown_return453(result)
        result.update(status="incomplete",
                      outcome="return_unconfirmed" if guard.activation_started else "return_not_run",
                      error=(result.get("error") or "The requested project closed.") +
                            " Return was not confirmed. Check cubase_status before editing.")
        if guard.activation_started and back.get("outcome") != "not_submitted":
            result["result_unknown"] = True
            if back.get("status") == "applied":
                back.update(status="incomplete", outcome="unknown", reason="return_registry_not_verified")
    return result


def _close_document(studio, port, answer, *, target_root, attachment, checkpoint, **options):
    """Close this target only. The first review names the documents before any activation."""
    from dataclasses import replace
    from . import host16_project as doc
    ticket, b = port.reviewed, port.binding
    roots, active = ticket.scope[:2]

    def close(target):
        return _close(port, answer, target_root=target, attachment=attachment, checkpoint=checkpoint, **options)

    if target_root is None and (active or not roots):
        return close(None)
    if target_root is not None:
        try:
            wanted = _target(b, target_root)
        except Refusal:
            return close(target_root)
        if wanted == active:
            return close(target_root)
    activation = None
    try:
        if target_root is None:
            _need(len(roots) == 1, "multiple_inactive_projects_specify_target_root")
            wanted = roots[0]
        _need(wanted in roots, "requested_project_is_not_open")
        target = b.handle(wanted)
        _need(attachment is None or attachment == target, "attached_project_changed")
        answer["requested_project_id"] = target
        only = doc.R.read_chain_only(port.initial_status)
        _need(only and doc.available(only, "activate_native_project", "activate_native_project"),
              "native_project_activation_unavailable")
        current = _closing_sample(port)
        _check_scope(port, current)
        _need(not _host_input(_guard_census(port, current)), "user_took_over_project", user=True)
        if ticket.close_evidence is not None:
            _need(not _host_input(ticket.close_evidence), "user_took_over_project", user=True)
        activation = doc.switch_existing(studio, only, target, checkpoint, _close_port=port)
        _need(activation.get("status") == "applied" and activation.get("changed") is True
              and activation.get("project_id") == target, "activation_not_confirmed")
        # The old epoch/history belongs to the other project. Bind the new revision
        # before the existing one-shot save/close and its final native comparison.
        seen = _closing_sample(port, wanted)
        _need(seen.active == wanted and set(seen.roots) == set(roots), "project_changed_after_activation")
        if seen.raw.get("native_path_verified") is True and seen.path:
            activation["path"] = seen.path
        port.reviewed = replace(ticket, scope=_scope(seen), close_evidence=seen.raw)
    except Exception as exc:
        reason = getattr(exc, "why", None) or type(exc).__name__
        if activation is None and getattr(port, "activation_started", False):
            activation = dict(status="incomplete", outcome=getattr(exc, "outcome", None) or "unknown",
                              request_id=getattr(exc, "request_id", None), error=str(exc))
        answer.update(status="busy" if getattr(exc, "user", False) else "refused",
                      close_submitted=False, project_closed=None, reason=reason, outcome="not_submitted",
                      error=f"No close was sent: {reason}.", retryable=False, automatic_retry_allowed=False)
        if activation is None:
            return answer
        result = answer
    else:
        try:
            result = close(target)
        except Exception as exc:
            if answer["submitted"]:
                raise
            result = dict(answer, status="incomplete", reason="close_interrupted_after_activation",
                          error=str(exc), outcome="not_submitted", close_submitted=False)
    # A successful activation followed by a refused or interrupted close is partial.
    # Preserve the original close and activation evidence, including unknown outcomes.
    known = activation.get("status") == "applied"
    sent = True if known else (False if activation.get("outcome") == "not_submitted" else None)
    result.update(activation=activation, activation_submitted=sent, close_outcome=result["outcome"],
                  activation_request_id=activation.get("request_id"), automatic_retry_allowed=False)
    if sent is not False:
        result["submitted"] = sent
        result["requests_sent"] = result["requests_sent"] + 1 if sent else None
        result["do_not_replay"] = True
        if result["outcome"] == "not_submitted":
            if result["status"] == "refused":
                result["status"] = "incomplete"
            result["outcome"] = "activated_close_not_submitted" if known else "activation_result_unknown"
    return result


def _close(port, answer, *, sandbox, target_root, attachment, checkpoint, unsaved, wait_seconds, clock, delay, before_quit=False, quit_origin460=None):
    """project_close. One message, then observation only. The reply has the members of 15 (facade.py:14907-14924).

    No record outlives the call: the bridge knows its own unresolved close and ends it by itself (host16_project_close.inc
    watch), and the next request starts from the state it finds, as on 15 (facade.py:14857-14859)."""
    b = port.binding
    out = {"status": "refused", "closed_project": None, "project": None, "closed_root": None, "prompts": [],
           "open_projects_after": None, "active_project_after": None, "verified_by": None}
    answer["close_submitted"] = False
    sent, census, root, seen = False, None, None, {}
    unloading = None
    trial = _trial_port(port)
    word = "dont_save" if unsaved == "discard" else "cancel"   # ui_ops.py _UNSAVED_TO_ANSWER
    if trial:
        answer.update(project_closed=None, dialogs_posted=0, requested_unsaved=unsaved)

    def verified(now):
        return {**answer, **out, **_listed(b, now, include_next_hint=True), "status": "applied", "outcome": "closed_verified",
                "closed_project": before.path, "closed_root": root, "quit_cubase": False}

    def stop(status, reason, error, outcome, *, observed=None, probe=None, **more):
        try:   # also while a question is up: this read needs no idle host
            if probe:
                out["close_observation"] = probe
                probe["recheck"] = "binding_unconfirmed"
                _need(port.binding == b and reason not in ("host_or_thread_changed",
                      "document_observation_mode_changed", "close_observation_identity_missing"), "host_changed")
                probe["recheck"] = "read_unavailable"
            rid = getattr(port, "close_request", None)
            # Do not go back into the prompt loop. Only the already consumed,
            # gone, request-bound discard can join the existing passive wait.
            discarded319 = (probe and trial and unsaved == "discard"
                            and _settled_discard319(port, answer, out["prompts"]))
            # Only the original single document already checked by _quit.
            # No ordinary close or caller with just before_quit=True gains authority.
            final460 = (probe and before_quit and trial and _ordinary(port) and before.roots == (root,)
                        and quit_origin460 == _scope(before) and answer.get("target_pid") == b.pid)
            one = (probe and not unloading and reason == "close_registry_read_refused"
                   and (not before_quit or final460)
                   and (not out["prompts"] or discarded319) and answer.get("close_snapshot_matched") is True
                   and answer["close_submitted"] is True and type(rid) is int and rid > 0
                   and str(rid) == answer.get("close_request_id") and str(rid) != probe["request_id"]
                   and root in before.roots)
            single_open = before.roots == (root,)
            bounded460 = one and (discarded319 or final460)
            if bounded460:
                # WindowsPort uses the operation's MailboxSession. Session16
                # forwards reads via .real, but does not forward assignments.
                session319 = getattr(port, "session", None)
                session319 = getattr(session319, "real", session319)
                if not hasattr(session319, "probe_deadline"):
                    session319 = None
                earlier319 = getattr(session319, "probe_deadline", None)
                end319 = until if earlier319 is None else min(until, earlier319)
            if observed is None:
                if bounded460:
                    if not clock() < end319:
                        probe["recheck"] = "registry_wait_expired"
                        raise Refusal("close_observation_timeout")
                    raw = _closed_hub_read(port, b, rid, probe, end319, clock, delay, recovery_session=session319)
                else:
                    raw = _closed_hub_read(port, b, rid, probe, until, clock, delay) if one else port.observe(None)
                if probe and isinstance(raw, dict) and type(raw.get("id")) is int and raw["id"] > 0:
                    probe["recheck_request_id"] = str(raw["id"])
                observed = Snapshot.registry(b.pid, b.thread, raw)
                if probe:
                    probe["recheck"] = "read_unverified"
                    mode = getattr(b, "trial", None)
                    _need(port.binding == b and type(mode) is bool and raw.get("trial", False) is mode
                          and not raw.get("error")
                          and _passive_close_read(raw) and "recheck_request_id" in probe
                          and probe["recheck_request_id"] not in (probe.get("request_id"), answer.get("close_request_id")),
                          "close_recheck_mismatch")
            out.update(_listed(b, observed))
            if not unloading and not probe and trial and root and out["project"]:
                out["project_closed"] = root not in observed.roots
                # The independent registry, not the dialog or its caption,
                # establishes closure. Yield to the UI, never continue to Quit.
                binding = out.get("close_prompt_check") or {}
                if (out["project_closed"] and reason == "modal_dialog_open" and not before_quit
                        and outcome == "submitted_result_unknown" and not out["prompts"]
                        and answer["close_submitted"] is True and answer.get("close_snapshot_matched") is True
                        and port.binding == b and type(rid) is int and rid > 0 and port.close_request == rid
                        and str(rid) == answer.get("close_request_id")
                        and binding.get("request_matches") and binding.get("close_snapshot_current") is True
                        and not observed.raw.get("error") and _passive_close_read(observed.raw)
                        and type(observed.raw.get("id")) is int and observed.raw["id"] > 0 and observed.raw["id"] != rid):
                    progress = _unloading_mixer(census, _question(census), getattr(port, "close_window", None))
                    return {**verified(observed), **more, "reason":reason,
                            "close_transition":"mixconsole_unloading" if progress else "window_observed",
                            "do_not_replay":True, "automatic_retry":False, "observe_only":True,
                            "warning":"The target project is closed. A window was still visible. "
                                      "Leave it untouched. Do not repeat the close."}
            if probe:
                # Only passive project-list observations. Never go back to the loop,
                # a dialog answer or File|Quit on the strength of this read alone.
                probe.update(recheck="registry_only", target_listed=root in observed.roots)
                expected_after = set(before.roots) - {root}
                if one and observed.roots and set(observed.roots) not in (set(before.roots), expected_after):
                    probe["recheck"] = "open_projects_changed"
                if bounded460 and clock() > end319:
                    # A blocking observation can finish after the budget. Keep
                    # its actual project listing, but do not upgrade this result.
                    probe["recheck"] = "registry_wait_expired"
                elif one and single_open and observed.epoch > before.epoch:
                    Snapshot.checked(b, observed.raw).empty()
                    probe["recheck"] = "empty_hub_verified"
                    answer.update(project_closed=True, do_not_replay=True)
                    return verified(observed)
                elif (one and not single_open and observed.epoch > before.epoch
                        and root not in observed.roots and set(observed.roots) == expected_after):
                    Snapshot.checked(b, observed.raw)
                    probe["recheck"] = "target_closed_verified"
                    answer.update(project_closed=True, do_not_replay=True)
                    return verified(observed)
        except Exception:
            pass   # the members stay null: a failed look at the list never hides what became of the close
        return {**answer, **out, "status": status, "reason": reason, "error": error, "outcome": outcome,
                "do_not_replay": outcome in ("submitted_result_unknown", "saved_close_not_submitted"),
                "automatic_retry_allowed": False,
                "stopped_on": None, "automatic_retry": False, "observe_only": outcome == "submitted_result_unknown", **more}

    def blocked(status, outcome, stage=None):
        w = _question(census)
        if trial and w and stage:
            # not_answered_because is the native button-lane reason. For a drawn window
            # it says to use the window lane, not where that lane actually stopped.
            state = census.get("close") or {}
            rid = state.get("close_request_id")
            marked = [x for x in census.get("windows") or [] if x.get("project_title") in ("recorded", "rule_of_15")]
            out["close_prompt_check"] = {
                "stage": stage, "project_count": census.get("project_count"),
                "target_window": getattr(port, "close_window", None), "owner": w.get("owner"),
                "owner_reported": "owner" in w, "project_window_matches": len(marked),
                "target_disabled": any(x.get("handle") == getattr(port, "close_window", None) and
                                       x.get("enabled") is False for x in marked),
                "request_matches": type(rid) is int and rid == getattr(port, "close_request", None),
                "close_snapshot_current": state.get("close_snapshot_current"),
                "drawn_question_matches": bool(w.get("handle")) and state.get("drawn_question") == w["handle"],
                "drawn_close_id_v1": getattr(port, "drawn_close_id_v1", False),
                "answer_supported": port.can_answer}
        return stop(status, "modal_dialog_open" if w else "user_or_dialog_has_control",
                    "Cubase has an open dialog. Leave it to the user. Check the project state after it closes." if w else
                    "Cubase is busy or the user has control. Check the project state, then ask again.",
                    outcome, busy=True, stopped_on=_summary(w) if w else None,
                    not_answered_because=((census or {}).get("close") or {}).get("not_answerable_because"))

    def dialog_visible(rows, prompt):
        if not rows or rows.get("complete") is not True or not isinstance(rows.get("windows"), list):
            return None
        return any(w.get("handle") == prompt["dialog"] for w in rows["windows"])
    try:
        if target_root is None:   # the default call closes the active project (facade.py:14518)
            root = _when_free(lambda: _closing_sample(port), port, clock, delay).active
            _need(root, "no_active_project_to_close")
        else:
            root = _target(b, target_root)
        _need(attachment is None or attachment == b.handle(root), "attached_project_changed")
        before = _when_free(lambda: _closing_sample(port, root), port, clock, delay)
        out["project"] = answer["path"] = before.path
        seen = before.raw
        before.named(root)
        if _ordinary(port) and not sandbox:
            # A close names the current file, not the previous or next document.
            port.sandbox = sandbox = str(Path(before.path).parent)
        allow_missing = unsaved == "refuse"
        if trial:
            stamp = _close_stamp(port, sandbox, before.path, allow_missing)
        else:
            stamp = _sandbox_project(sandbox, before.path, existing=unsaved == "save")
        out["requested_project_id"] = b.handle(root)
        if trial:
            _check_scope(port, before)
            owner = _trial_owner(port, before, unsaved)
            if unsaved == "discard":
                if owner.modified is True:
                    _need(getattr(port, "close_snapshot_v1", False), "discard_requires_close_snapshot_v1")
                else:
                    # A clean sandbox does not confer permission to discard edits
                    # someone makes between this observation and WM_CLOSE.
                    unsaved, word = "refuse", "cancel"
        if checkpoint:
            checkpoint()
        if unsaved == "save":
            # Never close first to find out whether to save. A late "refuse" or an unknown
            # close result is not permission to save a newly active project.
            unsaved = "refuse"
            need_save = owner.modified is not False if trial else not _nothing_seen(before.raw)
            if need_save:
                if (owner.modified if trial else seen.get("modified")) is not True:
                    return stop("needs_user", "modified_state_unknown", "Cubase did not confirm the save state. "
                                "Leave the document open.", "not_submitted")
                key = before.named(root), before.roots
                def same_owner(*, saved=False, publishing=False):
                    _need(port.binding == b, "host_binding_changed")
                    now = _closing_sample(port, root)
                    _need((now.named(root), now.roots) == key, "project_changed_during_save")
                    revision = None
                    if trial:
                        if not saved:
                            owner.matches(now.raw, light=True)
                        if publishing or saved:
                            # Recheck at the W16 boundary and on independent readback.
                            current = _CloseOwner.read(now.raw, require_history=owner.history is not None)
                            revision = _trial_revision(port, now, current, complete=True)
                            if saved:
                                _need(revision.modified is not None, "modified_state_unknown", user=True)
                                _need(not revision.modified, "project_modified_after_save", user=True)
                            else:
                                _need(revision == owner, "project_changed_before_save")
                        else:
                            # Before ladder preparation the light checks suffice.
                            owner.matches(_guard_census(port, now), light=True)
                    actual = _sandbox_project(sandbox, now.path, existing=True)
                    if not saved:
                        _need(actual == stamp and (trial or now.raw.get("modified") is True), "project_changed_before_save")
                    return now, actual, revision
                same_owner()
                def publish():
                    nonlocal sent
                    same_owner(publishing=True)
                    sent = True
                    answer.update(submitted=True, requests_sent=1, native_save=True, close_submitted=False)
                try:
                    saved = port.save_once(before, publish)
                except Exception as exc:
                    if not sent:
                        raise
                    request = getattr(exc, "request_id", None)
                    waiting = hasattr(exc, "dialogs")
                    return stop("needs_user" if waiting else "incomplete", "save_waiting_for_user" if waiting else
                                "save_before_close_unconfirmed", str(exc), "submitted_result_unknown",
                                request_id=str(request) if request else None, dialogs=getattr(exc, "dialogs", []))
                out["save"] = saved
                if not (sent and isinstance(saved, dict) and saved.get("status") == "saved" and
                        saved.get("project_id") == b.handle(root) and saved.get("path") and
                        Path(saved["path"]) == Path(before.path) and saved.get("binding_stable") is True and
                        saved.get("write_observed") is True and not saved.get("error") and
                        not saved.get("cubase_message") and not saved.get("dialog_path_used")):
                    return stop("incomplete", "save_before_close_not_confirmed",
                                "Save or its owner was not confirmed. No close was sent.", "submitted_result_unknown")
                answer["save_verified"] = True
                before, stamp, owner = same_owner(saved=True)
                seen = before.raw
                _need(_nothing_seen(seen), "project_modified_after_save", user=True)
        key = before.close_key(root, unsaved)
        _need(_nothing_seen(before.raw) or port.can_answer, "discard_of_unsaved_changes_needs_the_save_prompt_answer")
        if trial:
            port.close_before, port.close_owner = before, owner
            answer.update(effective_unsaved=unsaved, close_snapshot_v1=getattr(port, "close_snapshot_v1", False))
        port.preflight("close")
        until = clock() + 15.0   # an earlier close of ours is over after 3 s of served ticks on an idle host
        if not trial:
            while ((port.census() or {}).get("close") or {}).get("pending") is True and clock() < until:
                delay(0.2)
        current = _when_free(lambda: _closing_sample(port, root), port, clock, delay)
        seen = current.raw
        _need(key == current.close_key(root, unsaved), "project_or_window_changed_before_dispatch")
        if trial or answer["native_save"]:
            _need(port.binding == b and _close_stamp(port, sandbox, current.path, allow_missing) == stamp,
                  "project_or_window_changed_before_dispatch")
        if trial:
            owner.matches(current.raw, light=True)
            owner.matches(_guard_census(port, current), light=True)
            _need(unsaved != "discard" or owner.modified is True and port.can_answer,
                  "discard_of_unsaved_changes_needs_the_save_prompt_answer")
        _need(_nothing_seen(current.raw) or port.can_answer, "discard_of_unsaved_changes_needs_the_save_prompt_answer")
        port.ready("close", root)
        port.mark_write("close")
        sent = True
        answer.update(submitted=True, close_submitted=True, requests_sent=1 + int(answer["native_save"]))
        try:
            posted = port.close_once(root, before.path, unsaved)
            if trial:
                answer["close_request_id"] = getattr(port, "last_request", None)
                if answer["close_snapshot_v1"]:
                    _need(isinstance(posted, dict) and posted.get("close_snapshot_matched") is True,
                          "close_snapshot_receipt_unverified")
                    answer["close_snapshot_matched"] = posted["close_snapshot_matched"]
        except Exception as exc:
            if isinstance(exc, NotSent) or (not trial and getattr(exc, "outcome", None) == "not_submitted"):
                sent = answer["native_save"]
                answer.update(submitted=sent, close_submitted=False, requests_sent=int(sent))
            elif trial:
                answer["close_request_id"] = getattr(port, "last_request", None)
                if getattr(port, "submission_confirmed", None) is False:
                    answer["close_submitted"] = None
                    answer["submitted"] = True if answer["native_save"] else None
            raise
        until = clock() + wait_seconds
        while True:
            try:
                now = _closing_sample(port,settling=trial and answer.get("close_submitted") is True)
                if now is None:
                    left=until-clock()
                    _need(left>0,"close_observation_timeout")
                    delay(min(0.10,left))
                    continue
            except Exception as exc:
                if trial and isinstance(exc, Refusal) and getattr(exc, "close_probe", None):
                    probe = exc.close_probe
                    return stop("incomplete", probe["issue"],
                                "The close was submitted. Its window read was inconclusive. "
                                "Check cubase_status for open projects. Do not repeat the close.",
                                "submitted_result_unknown", probe=probe)
                if trial and isinstance(exc, Refusal) and exc.why == "user_took_over_project":
                    return stop("needs_user", exc.why, "The user has control. No further answer was sent.",
                                "submitted_result_unknown")
                if not (exc.user if isinstance(exc, Refusal) else port.still_waiting(exc)):
                    raise
                now = None
            if not unloading and now and root not in now.roots:
                if trial:
                    answer["project_closed"] = True
                    # The project list proves the result, not which click or
                    # person caused it. A vanished window is separate evidence.
                    if out["prompts"]:
                        try:
                            rows = port.census()
                            if before_quit and _host_input(rows or {}):
                                answer["handed_back"] = "user_took_over_project"
                            visible = dialog_visible(rows, out["prompts"][0])
                            if visible is not None:
                                out["prompts"][0]["dialog_closed"] = not visible
                        except Exception:
                            pass
                else:
                    for p in out["prompts"]:
                        p.update(status="applied", dialog_closed=True)
                        p.pop("error", None)
                return verified(now)
            if not trial and now and out["prompts"] and word == "cancel":
                out["prompts"][0].update(status="applied", dialog_closed=True)
                out["prompts"][0].pop("error", None)
                return stop("refused", "project_has_unsaved_changes",   # facade.py:14903-14906, :14922
                            "Close was cancelled at the save prompt (unsaved='refuse'); the project stays open.", "not_applied")
            census = port.census()
            state, w = (census or {}).get("close") or {}, _question(census)
            if trial and out["prompts"]:
                prior = out["prompts"][0]
                visible = dialog_visible(census, prior)
                if visible is not None:
                    prior["dialog_closed"] = not visible
            # This sample can see input that started after the window read.
            if trial and _host_input(census or {}):
                return stop("needs_user", "user_took_over_project",
                            "Close was submitted. The user has control. No further answer was sent. "
                            "Check the open projects without repeating the close.",
                            "submitted_result_unknown", busy=True, stopped_on=_summary(w) if w else None)
            # Only observe the already submitted single-document close. Once
            # unloading starts no subsequent window may receive any answer.
            if unloading or (trial and w and not before_quit and not out["prompts"]
                    and not answer["native_save"] and unsaved == "refuse" and before.roots == (root,)
                    and answer.get("close_snapshot_matched") is True and answer["close_submitted"] is True
                    and state.get("not_answerable_because") == "no_save_prompt_over_the_closing_project"
                    and _unloading_mixer(census, w, getattr(port, "close_window", None))):
                rid = getattr(port, "close_request", None)
                rows = census or {}
                clean = (port.binding == b and type(rid) is int and str(rid) == answer.get("close_request_id")
                         and not rows.get("error") and rows.get("complete") is True and isinstance(rows.get("windows"), list)
                         and (rows.get("open") or {}).get("pending") is False and _passive_close_read(rows)
                         and state.get("prompt_answered") is False and not state.get("answer_consumed")
                         and not state.get("answerable") and not state.get("drawn_question")
                         and rows.get("trial", False) is b.trial)
                pending = (clean and state.get("pending") is True and state.get("root") == root
                           and rows.get("active_root") == root and rows.get("project_count") == 1
                           and _pending_matches(port, rows))
                closed = (clean and unloading and state.get("pending") is False and state.get("last_outcome") == "closed"
                          and state.get("root") is None and state.get("close_request_id") is None
                          and rows.get("active_root") is None and rows.get("project_count") == 0
                          and type(rows.get("scope_epoch")) is int and rows["scope_epoch"] > before.epoch)
                if w:
                    if not ((pending or closed) and _unloading_mixer(rows, w, getattr(port, "close_window", None))
                            and (not unloading or unloading == w["handle"])):
                        return blocked("needs_user", "submitted_result_unknown", "prompt_binding")
                    unloading = w["handle"]
                    out["close_transition"] = "mixconsole_unloading"
                elif closed and now and not now.roots:
                    # watch() clears the id on settlement. Pair its outcome with
                    # a fresh independent registry AND empty project window list.
                    now.empty()
                    ids = (rid, now.raw.get("id"), rows.get("id"))
                    _need(all(type(i) is int and i > 0 for i in ids) and len(set(ids)) == len(ids)
                          and _passive_close_read(now.raw) and not now.raw.get("error") and now.raw.get("trial", False) is b.trial
                          and rows.get("ui_idle") is True and rows.get("busy_reason") is None and rows["windows"]
                          and now.epoch == rows["scope_epoch"] and rows.get("disabled_windows") == 0
                          and not any(x.get("project_title") or x.get("handle") == unloading for x in rows["windows"]),
                          "close_unload_unverified")
                    answer.update(project_closed=True, do_not_replay=True)
                    out["close_transition"] = "mixconsole_unloaded_closed_empty_hub"
                    return verified(now)
                _need((pending or closed) and (not now or _scope(now) == _scope(before)
                      or closed and not now.roots), "close_unload_unverified")
                left = until - clock()
                _need(left > 0, "close_observation_timeout")
                delay(min(left, 0.2))
                continue
            if trial and out["prompts"]:
                if (now and word == "cancel" and visible is False and not w
                        and state.get("pending") is False and census.get("disabled_windows") == 0
                        and _scope(now) == _scope(before) and census.get("scope_epoch") == before.epoch
                        and census.get("active_root") == root):
                    return stop("refused", "project_has_unsaved_changes",
                                "The save question is gone. The same project remains open.", "not_applied",
                                observed=now)
                if w and (not visible or w.get("handle") != prior["dialog"]
                          or state.get("pending") is not True
                          or state.get("close_request_id") != getattr(port, "close_request", None)):
                    return blocked("needs_user", "submitted_result_unknown")
                # The same button can remain visible after PostMessage. Only poll.
                if w:
                    left = until - clock()
                    if left <= 0:
                        return blocked("needs_user", "submitted_result_unknown")
                    delay(min(left, 0.2))
                    continue
            if trial and w:
                if not _own_prompt(port, census, before, root, w) or out["prompts"] or not port.can_answer:
                    return blocked("needs_user", "submitted_result_unknown", "prompt_binding")
                real = (w.get("prompt") == "save_changes" and state.get("answerable") == w["handle"]
                        and state.get(word) and any(btn.get("handle") == state[word] for btn in w.get("buttons") or []))
                drawn = (not w.get("prompt") and not w.get("buttons") and state.get("drawn_question") == w["handle"])
                if not (real or drawn):
                    return blocked("needs_user", "submitted_result_unknown", "question_kind")
            if now:
                if trial and state.get("pending") is False and state.get("last_outcome") == "project_list_changed_outcome_unknown":
                    return stop("incomplete", state["last_outcome"], "The project list changed during the close. "
                                "Observe the current document.", "submitted_result_unknown")
                if (not (trial and out["prompts"] and word == "cancel")
                        and state.get("pending") is False and state.get("last_outcome") in ("still_open_host_idle", "project_list_changed_outcome_unknown")):
                    return stop("incomplete", state["last_outcome"], "The project is still open. Nothing is pending; "
                                "project_close may be asked again.", "not_applied")
            elif w and w.get("prompt") and not out["prompts"]:
                if not (port.can_answer and state.get("answerable") and state.get(word)):
                    return blocked("incomplete", "submitted_result_unknown")
                button = next((x for x in w.get("buttons") or [] if x.get("handle") == state[word]), {})
                # recorded before the press: an unclear press is never repeated (15: ui_ops.py:241-253, answer_dialog)
                out["prompts"].append({"rule": "save_changes", "rule_verified_live": False, "answer": word,
                                       "dialog": state["answerable"], "title": w.get("title"), "pressed_button": button.get("text"),
                                       "pressed": False, "dialog_closed": False, "status": "incomplete",
                                       "error": "the button was posted but the dialog is still open"})
                prompt = out["prompts"][0]
                if trial:
                    prompt.update(pressed=None, posted=None, status="unconfirmed", dialog_closed=None)
                    prompt.pop("error", None)
                port.answer_once(root, _hex(state["answerable"]), _hex(state[word]), word)
                if trial:
                    prompt.update(posted=True, status="posted", request_id=getattr(port, "last_request", None))
                    answer["dialogs_posted"] = 1
                else:
                    prompt["pressed"] = True
                    answer["dialogs_answered"] = 1
            elif (w and (w.get("prompt") == "keep_or_delete_new_files" or not w.get("prompt") and not w.get("buttons")) and port.can_answer
                  and state.get("pending") is True and census.get("complete") is True and len(_questions(census)) == 1
                  and len(out["prompts"]) < (2 if unsaved == "discard" else 1)):   # 16 draws its buttons (live w2b c-01)
                known = {"save_changes": word}
                if unsaved == "discard" and not trial:
                    known["keep_or_delete_new_files"] = "keep"   # ui_ops.py settle_prompts
                told = port.answer_drawn(known, w.get("handle"))
                if told:
                    out["prompts"].append(told)
                    if trial:
                        told.setdefault("dialog", w.get("handle"))
                        if told.get("posted") is not True:
                            return blocked("needs_user", "submitted_result_unknown", "drawn_press")
                        answer["dialogs_posted"] = 1
                    else:
                        answer["dialogs_answered"] = sum(p.get("pressed") is True for p in out["prompts"])
                elif trial or w.get("prompt"):
                    return blocked("needs_user" if trial else "incomplete", "submitted_result_unknown", "drawn_recognition")
            elif w and w.get("prompt") and w["prompt"] != "save_changes":
                return blocked("incomplete", "submitted_result_unknown")   # a further question is the user's
            left = until - clock()
            if left <= 0:
                return blocked("incomplete", "submitted_result_unknown") if not now else stop(
                    "incomplete", "handoff_wait_expired", "The project is still open.", "submitted_result_unknown")
            delay(min(left, 0.2))
    except Exception as exc:
        if hasattr(exc, "dialogs"):
            return stop("needs_user", "modal_dialog_open", str(exc),
                        "submitted_result_unknown" if sent else "not_submitted", dialogs=exc.dialogs,
                        request_id=str(exc.request_id) if getattr(exc, "request_id", None) else None)
        if isinstance(exc, Refusal):
            reason, user = exc.why, exc.user
        else:
            reason, user = getattr(exc, "reason", None) or type(exc).__name__, False
            if not sent and not isinstance(exc, (OSError, ValueError)):
                raise   # cancellation, host-pin and mailbox errors before anything was sent
        if sent:
            if answer.get("close_submitted") is False and answer.get("save_verified"):
                return stop("incomplete", reason, "Cubase confirmed the save. No close was submitted. "
                            "Check the current document before proceeding.", "saved_close_not_submitted")
            if answer.get("close_submitted") is False:
                return stop("incomplete", reason, "The save request was sent. No close was submitted. "
                            "Check the current document before proceeding.", "submitted_result_unknown")
            if out["prompts"] and isinstance(exc, NotSent):
                out["prompts"][0]["error"] = reason
                if trial:
                    out["prompts"][0].update(status="not_submitted", posted=False)
            return stop("incomplete", reason, f"The close was sent; its result is not confirmed ({reason}).", "submitted_result_unknown")
        if reason == "project_has_unsaved_changes":
            return stop("refused", reason, "No close was sent (unsaved='refuse'). Cubase reported unsaved changes."
                        + _marked_by(getattr(exc, "reply", None) or seen), "not_submitted")
        if trial and reason in ("close_snapshot_changed", "user_took_over_project"):
            return stop("busy", reason, "The user or document changed. No close was sent.",
                        "not_submitted", busy=True)
        if user:
            census = port.census()
            return blocked("busy", "not_submitted")
        return stop("refused", reason, f"Nothing was closed: {reason}.", "not_submitted")


def _quit(port, answer, *, sandbox, checkpoint, unsaved, wait_seconds, clock, delay, attachment=None):
    """Send File|Quit once. Only the end of this exact process confirms exit.
    A project-scoped trial may quit at the empty Hub. The scoped native command
    verifies the document epoch and full root list again when it runs."""
    b = port.binding
    answer = {**answer, "action": "quit", "quit_cubase": True, "cubase_exited": False, "target_pid": b.pid, "prompts": []}
    sent, queued, policy = False, None, unsaved

    def stop(status, reason, error, outcome, **more):
        if answer.get("project_closed") and outcome in ("not_submitted", "not_applied"):
            status, outcome = "incomplete", ("closed_quit_not_submitted" if outcome == "not_submitted" else "closed_quit_not_applied")
        return {**answer, "status": status, "reason": reason, "error": error, "outcome": outcome, "stopped_on": None,
                "automatic_retry": False, "observe_only": outcome == "submitted_result_unknown", **more}
    try:
        if checkpoint:
            checkpoint()
        scoped = _ordinary(port) or _trial_port(port)
        port.preflight("quit" if scoped else "close")
        until = clock() + 15.0   # as in _close
        while ((port.census() or {}).get("close") or {}).get("pending") is True and clock() < until:
            delay(0.2)
        if port.trial and not scoped:
            now = _when_free(lambda: _closing_sample(port), port, clock, delay)
            if now.active:
                now = _when_free(lambda: _closing_sample(port, now.active), port, clock, delay)
                now.named(now.active)
                answer["path"] = now.path
                _need(sandbox and Path(sandbox) in Path(now.path).parents, "explicit_cpr_in_sandbox_required")
            if len(now.roots) > 1 or now.roots and not now.active:   # the file of an inactive project cannot be read
                _need(unsaved != "discard" or now.active and _nothing_seen(now.raw),
                      "discard_with_other_projects_open_close_this_one_first")
                policy = "refuse"
        busy, deferred = port.quit_state()
        if busy:
            return stop("busy", busy["reason"], busy["error"], "not_submitted", busy=True, stopped_on=busy["stopped_on"])
        if deferred.get("state") in ("queued", "running") and (deferred.get("category"), deferred.get("command")) == ("File", "Quit"):
            return stop("busy", "quit_in_progress", "Another quit is in progress. Leave it to the user.", "not_submitted", busy=True)
        if scoped:
            now = _when_free(lambda: _sample(port), port, clock, delay)
            _check_scope(port, now)
            if not _ordinary(port):
                now.empty()
                answer.update(save_prompt_policy="observe_only", quit_scope="empty_hub")
            _need(not _host_input(now.raw), "user_took_over_project", user=True)
            _guard_census(port, now)
            _need(attachment is None or now.active and b.handle(now.active) == attachment, "attached_project_changed")
            configured = getattr(port, "configured_root", None)
            if configured and now.roots:
                # Explicitly running inside a local test directory cannot authorize
                # a Quit that would include another, uninspected project.
                _need(len(now.roots) == 1 and now.active and now.path and Path(configured) in Path(now.path).parents,
                      "quit_outside_configured_project_directory")
            if now.active:
                current = _closing_sample(port, now.active)
                _need(_scope(current) == _scope(now), "active_project_changed_before_dispatch")
                owner = _trial_owner(port, current, "refuse")
                if unsaved == "refuse" and owner.modified is True:
                    return stop("refused", "project_has_unsaved_changes",
                                "The current project has unsaved changes. No quit was sent.", "not_submitted")
                # File|Quit has no ownership token for a subsequent document question.
                # Only close_project has one. For a single document, apply an explicit
                # policy there, then quit only the empty Hub. With multiple projects,
                # leave any questions in Cubase to the user.
                if len(now.roots) == 1 and current.path and unsaved in ("save", "discard"):
                    closed = _close(port, dict(answer, action="close", quit_cubase=False), sandbox=sandbox,
                                    target_root=b.handle(now.active), attachment=attachment, checkpoint=None,
                                    unsaved=unsaved, wait_seconds=wait_seconds, clock=clock, delay=delay, before_quit=True,
                                    quit_origin460=_scope(current))
                    if closed.get("outcome") != "closed_verified":
                        return {**closed, "action": "quit", "quit_cubase": True, "quit_submitted": False,
                                "cubase_exited": False, "close_result": dict(closed)}
                    answer.update(close_result=closed, close_submitted=True, submitted=True, quit_submitted=False,
                                  prompts=closed.get("prompts") or [], dialogs_answered=closed.get("dialogs_answered", 0),
                                  requests_sent=closed.get("requests_sent", 1), project_closed=True, do_not_replay=True)
                    if port.gone():
                        return {**answer, "status": "applied", "outcome": "process_ended_verified", "cubase_exited": True}
                    _need(not closed.get("handed_back"), "user_took_over_project", user=True)
                    port.preflight("quit")
                    now = _sample(port)
                    now.empty()
                    recheck460 = closed.get("close_observation") or {}
                    if recheck460.get("recheck") == "empty_hub_verified":
                        # A new document could have opened and closed since the
                        # recovered observation. Stay on this same empty epoch.
                        _need(port.binding == b and _trial_port(port) and _ordinary(port)
                              and now.epoch == closed.get("scope_epoch_after")
                              and now.raw.get("trial",False) is b.trial
                              and str(getattr(port, "close_request", None)) == closed.get("close_request_id")
                              and _passive_close_read(now.raw) and not _close_read_conflict(b, now.raw)
                              and type(now.raw.get("id")) is int and now.raw["id"] > 0
                              and str(now.raw["id"]) not in (closed.get("close_request_id"),
                                  recheck460.get("request_id"), recheck460.get("recheck_request_id")),
                              "close_recheck_mismatch")
                    _need(not _host_input(now.raw), "user_took_over_project", user=True)
                    _need(not _host_input(_guard_census(port, now)), "user_took_over_project", user=True)
            port.quit_scope = now
        port.mark_write("close")
        sent = True
        before_quit = answer.get("requests_sent", 0)
        answer.update(submitted=True, requests_sent=before_quit+1, quit_submitted=True)
        try:
            queued = port.quit_once()
        except Exception as exc:   # no answer: Cubase may have it all the same, so it is watched and never sent again
            if getattr(exc, "outcome", None) == "not_submitted" or not port.still_waiting(exc):
                raise
            queued = {"ok": True, "ack_missing": True, "id": getattr(exc, "request_id", None)}
        if queued.get("ok") is not True:
            sent = False
            answer.update(submitted=bool(before_quit), requests_sent=before_quit, quit_submitted=False)
            why = str(queued.get("error") or "bridge_refused")
            busy, _ = port.quit_state()
            if busy:
                return stop("busy", busy["reason"], busy["error"], "not_submitted", busy=True, stopped_on=busy["stopped_on"])
            if why in ("main_lane_busy_retry_after_it_answers", "a_deferred_command_is_still_running"):
                return stop("busy", why, "Cubase is still working on an earlier request. Ask again in a moment.", "not_submitted", busy=True)
            return stop("refused", why, why, "not_submitted")
        if scoped:
            # Neither an acknowledgement nor a caption proves the owner of a modal
            # after Quit. Poll the bound process and this request by id, read-only.
            request = queued.get("id")
            answer.update(quit_request_id=request, quit_ack_missing=bool(queued.get("ack_missing")),
                          quit_dialog_policy="observe_only", automatic_retry_allowed=False)
            until = clock() + wait_seconds
            while True:
                if port.gone():
                    return {**answer, "status": "applied", "outcome": "process_ended_verified", "cubase_exited": True}
                if clock() >= until:
                    break
                try:
                    note = port.quit_progress()
                    same = (type(request) is int and request > 0 and note.get("request") == request and
                            note.get("category", "File") == "File" and note.get("command", "Quit") == "Quit")
                    if same:
                        answer["quit_observed"] = note
                        if (note.get("dispatch_attempted") is False and
                                (note.get("state") == "refused" or
                                 note.get("state") == "returned" and note.get("outcome") == "not_submitted")):
                            return stop("refused", note.get("error") or "quit_not_dispatched",
                                        "The queued Quit was refused before dispatch. No dialog was answered.", "not_applied")
                    question = port.quit_question()
                    if question:
                        return stop("incomplete", question["reason"], question["error"], "submitted_result_unknown",
                                    busy=True, stopped_on=question.get("stopped_on"), do_not_replay=True)
                    if note and note.get("request") and not same:
                        break
                except Exception as exc:
                    if not port.still_waiting(exc):
                        raise
                delay(0.16)
            if port.gone():
                return {**answer, "status": "applied", "outcome": "process_ended_verified", "cubase_exited": True}
            return stop("incomplete", "quit_not_confirmed", "The bound process remains. No dialog was answered.",
                        "submitted_result_unknown", do_not_replay=True)
        settled = port.settle_quit(policy, wait_seconds)
        answer["prompts"] = settled.get("answered") or []
        answer["dialogs_answered"] = sum(p.get("status") == "applied" for p in answer["prompts"])
        if port.gone():
            return {**answer, "status": "applied", "outcome": "process_ended_verified", "cubase_exited": True}
        if settled.get("busy"):
            return stop("incomplete", settled.get("reason") or "modal_dialog_open", settled.get("error"), "submitted_result_unknown",
                        busy=True, stopped_on=settled.get("stopped_on"))
        if policy == "refuse" and any(p.get("answer") == "cancel" and p.get("status") == "applied" for p in answer["prompts"]):
            return stop("refused", "quit_cancelled_at_the_save_prompt", "Quit was cancelled at a save prompt (unsaved='refuse')."
                        if unsaved == "refuse" else "Quit was cancelled at a save prompt: a trial build answers no other way while several projects are open.",
                        "not_applied", stopped_on=settled.get("stopped_on"))
        return stop("incomplete", "cubase_still_running", settled.get("error") or "Cubase is still running.", "submitted_result_unknown",
                    stopped_on=settled.get("stopped_on"))
    except Exception as exc:
        if isinstance(exc, Refusal):
            reason, user = exc.why, exc.user
        else:
            reason, user = getattr(exc, "reason", None) or type(exc).__name__, False
        if sent:
            if queued is None and getattr(exc, "outcome", None) == "not_submitted":   # the window lane had no answer to its check before the send
                answer.update(submitted=bool(before_quit), requests_sent=before_quit, quit_submitted=False)
                return stop("refused", reason, str(exc), "not_submitted")
            if port.gone():
                return {**answer, "status": "applied", "outcome": "process_ended_verified", "cubase_exited": True}
            return stop("incomplete", reason, f"Quit was sent; its result is not confirmed ({exc}).", "submitted_result_unknown")
        if answer.get("project_closed") is True:
            # A second preflight can lose the host pin. The already verified close
            # must survive even when there is no safe connection left for a census.
            return stop("incomplete", reason, f"Closed the requested project. No Quit was sent ({exc}).",
                        "not_submitted", quit_submitted=False)
        if not isinstance(exc, (Refusal, OSError, ValueError)) and not port.still_waiting(exc):
            raise
        if user:
            w = _question(port.census())
            return stop("busy", "modal_dialog_open" if w else "user_or_dialog_has_control",
                        "Cubase has an open dialog. Leave it to the user." if w else "Cubase is busy or the user has control. Ask again.",
                        "not_submitted", busy=True, stopped_on=_summary(w) if w else None)
        return stop("refused", reason, f"Cubase was not quit: {exc}.", "not_submitted")


def run(port, *, sandbox, path=None, target_root=None, attachment=None, checkpoint=None, unsaved="refuse",
        wait_seconds=90.0, quit_cubase=False, clock=time.monotonic, delay=time.sleep, _studio=None, return_to_previous=False):
    """Synchronous single publication followed by fresh observations only.

    This is an internal adapter. The factory below owns host/build authorization.
    Tests inject a synthetic port. A timeout, exception, or dialog never retries,
    closes another window, saves or attempts to undo the request.
    """
    b = port.binding
    answer = {"action": "close" if path is None else "open", "pid": b.pid, "thread": b.thread, "bridge_build": b.build,
              "submitted": False, "native_save": False, "dialogs_answered": 0, "requests_sent": 0}
    trial = _trial_port(port)
    if trial:
        answer.update(scope="native_document" if _ordinary(port) else "sandbox_trial",
                      host_verified_on_build=False, native_open=port.start == "native",
                      save_prompt_policy="requested_close_only" if path is None else "observe_only", automatic_retry_allowed=False)
    if type(quit_cubase) is not bool or unsaved not in ("save", "refuse", "discard") or (
            quit_cubase and (target_root is not None or path is not None)) or (path is not None and unsaved != "refuse"):
        return {**answer, "status": "refused", "reason": "invalid_or_unauthorized_lifecycle_action",
                "outcome": "not_submitted", "automatic_retry": False}
    if quit_cubase:
        return _quit(port, answer, sandbox=sandbox, checkpoint=checkpoint, unsaved=unsaved, attachment=attachment,
                     wait_seconds=wait_seconds, clock=clock, delay=delay)
    if path is None:
        if (_studio is not None and trial and _ordinary(port) and not sandbox
                and isinstance(port.reviewed, _Trial) and port.reviewed.scope is not None):
            ticket = port.reviewed
            result = _close_document(_studio, port, answer, sandbox=sandbox, target_root=target_root,
                                     attachment=attachment, checkpoint=checkpoint, unsaved=unsaved,
                                     wait_seconds=wait_seconds, clock=clock, delay=delay)
            return _finish_close453(_studio, port, result, ticket, return_to_previous is True, checkpoint)
        return _close(port, answer, sandbox=sandbox, target_root=target_root, attachment=attachment, checkpoint=checkpoint,
                      unsaved=unsaved, wait_seconds=wait_seconds, clock=clock, delay=delay)
    sent = earlier = False
    try:
        _need(target_root is None, "choose_one_open_path_or_project_handle")
        if _ordinary(port) and not sandbox:
            port.sandbox = sandbox = str(Path(path).parent)
        copy = Copy.checked(sandbox, path)
        census = port.census()
        state = (census or {}).get("open") or {}
        earlier = state.get("pending") is True and Path(state.get("path") or "") == copy.path   # asked before, the bridge is still at it
        if trial:
            _need(port.start == "native", "sandbox_native_open_required")
            _need(earlier or state.get("pending") is False, "other_or_unknown_open_pending", user=True)
        before = Snapshot.registry(b.pid, b.thread, port.observe(None)) if earlier else _when_started(port, census, clock, delay, wait_seconds)
        _need(attachment is None or before.active and attachment == b.handle(before.active), "attached_project_changed")   # mailbox.py:757
        if trial and not earlier:
            _check_scope(port, before)
        if not earlier and before.active and Path(before.path or "") == copy.path:
            _same_copy(before, copy)
            if trial:
                _guard_census(port, before)
            return {**answer, "status": "applied", "outcome": "already_active_verified", "active_root": before.active,
                    "project_id": b.handle(before.active), "path": str(copy.path), "native_path_verified": True}
        answer.update(path=str(copy.path), source_sha256=copy.digest)
        if earlier:
            answer["reconciled"] = True
        else:
            if not before.roots or port.start != "native":   # only the native open works beside another project
                before.empty()
            if trial:
                prior = _trial_open_guard(port, before, sandbox)
            if checkpoint:
                checkpoint()
            port.preflight("open")
            if trial:
                last = _trial_open_guard(port, before, sandbox, recheck=True)
                _need(last == prior, "active_project_changed_before_dispatch")
                port.open_scope_snapshot = last[0]
            copy.unchanged()
            port.ready("open", None)
            port.mark_write("open")
            sent = True
            answer.update(submitted=True, requests_sent=1)
            try:
                port.open_once(copy.path)
                if trial:
                    answer["open_request_id"] = getattr(port, "last_request", None)
            except NotSent:
                sent = False
                answer.update(submitted=False, requests_sent=0)
                raise
        drawn = []
        # Below this point only the answer to a drawn question is sent. The bridge says when it is over; a host that loads does not answer meanwhile.
        until = clock() + wait_seconds
        scoped = trial and sent and not earlier and getattr(port,"drawn_open_id_v1",False) is True
        if scoped:
            port.during_open(answer,until,clock,delay)
        while True:
            current_census = port.census()
            state = (current_census or {}).get("open") or {}
            if scoped and current_census is not None:
                _need(state.get("request")==answer.get("open_request_id"),"open_observation_does_not_match")
            if trial and current_census is not None:
                _need(Path(state.get("path") or "") == copy.path and type(state.get("pending")) is bool,
                      "open_observation_does_not_match")
                if _question(current_census) and not state.get("left_to_the_user"):
                    answer["stopped_on"] = _summary(_question(current_census))
                    raise Refusal("modal_dialog_open", user=True)
            if not trial and (not state or (state.get("left_to_the_user") == "this_question_has_no_automatic_answer" and state.get("pending") is True)):
                # no reply: the host loads, or the question is inside its own open call. The bridge goes on with the next one itself.
                told = port.answer_drawn({"project_moved": "use_new_location"})
                if told:
                    drawn.append(told)
                    if told["status"] == "applied":
                        delay(0.2)
                        continue
            if drawn or state.get("answered"):
                answer["dialogs_answered"] = drawn + _answers(state)
            if state.get("left_to_the_user") and state.get("pending") is True:
                answer["stopped_on"] = {"title": state.get("question_title"), "why": state["left_to_the_user"]}
                if state.get("question_picture"):   # Cubase draws the text itself: the bridge left it as a picture
                    answer["stopped_on"]["picture"] = state["question_picture"]
                raise Refusal("modal_dialog_open", user=True)
            if state.get("pending") is False:
                if state.get("last_outcome") == "not_called":   # start=native: the host changed between the reply and the call
                    answer["refused_by_the_bridge"] = (state.get("native") or {}).get("refused")
                _need(state.get("last_outcome") == "opened", state.get("last_outcome") or "open_outcome_unknown")
                if trial:
                    native = state.get("native") or {}
                    answer["native_open_result"] = {k: native.get(k) for k in (
                        "native_returned", "recent_file_tracking_restored", "source_cpr_unchanged", "refused")}
                    _need(all(native.get(k) is True for k in ("native_returned", "recent_file_tracking_restored",
                                                              "source_cpr_unchanged")) and not native.get("refused"),
                          "native_open_unconfirmed")
                if (scoped and getattr(port, "submission_confirmed", False) is True
                        and answer.get("open_request_id") and not state.get("left_to_the_user")
                        and _answers(state) == [{"rule": "project_moved", "answer": "use_new_location", "status": "posted"}]):
                    final = _after_moved(port, before, copy, current_census, answer, until, clock)
                elif (scoped and not before.roots and _ordinary(port)
                      and getattr(port, "submission_confirmed", False) is True
                      and answer.get("open_request_id") and not answer.get("dialogs_answered")
                      and not answer.get("stopped_on") and state.get("answered") == []
                      and not state.get("left_to_the_user") and not state.get("helper_running")
                      and not state.get("question_title") and not state.get("question_picture")):
                    # Empty Hub, one acknowledged ordinary open, no answers.
                    # Same scope and file checks as P263. The idle case still
                    # performs exactly one final document read.
                    final = _after_moved(port, before, copy, current_census, answer, until, clock, direct_hub=True)
                else:
                    final = _sample(port)
                if not earlier:
                    _opened(before, final, copy)
                else:
                    _same_copy(final, copy)
                return {**answer, "status": "applied", "outcome": "active_file_verified", "native_path_verified": True,
                        "active_root": final.active, "project_id": b.handle(final.active), "open_project_count": len(final.roots)}
            left = until - clock()
            _need(left > 0, "handoff_wait_expired")
            delay(min(left, 0.2))
    except Exception as exc:
        if isinstance(exc, Refusal):
            reason, user = exc.why, exc.user
        else:
            reason, user = getattr(exc, "reason", None) or type(exc).__name__, False
            if hasattr(exc, "dialogs"):
                answer.update(dialogs=exc.dialogs, request_id=str(exc.request_id) if getattr(exc, "request_id", None) else None)
                reason, user = "modal_dialog_open", True
            elif not sent and not earlier and not isinstance(exc, (OSError, ValueError)):
                raise   # cancellation, host-pin and mailbox exceptions before any publication
        if trial and sent and getattr(port, "submission_confirmed", None) is False:
            answer.update(submitted=None, open_request_id=getattr(port, "last_request", None))
        if user and not (sent or earlier) and not hasattr(exc, "dialogs") and (w := _question(port.census())):
            reason, answer["stopped_on"] = "modal_dialog_open", _summary(w)
        unknown = (sent or earlier) and reason not in ("nothing_opened_host_idle", "not_called", "cubase_did_not_open_it")
        return {**answer, "status": "needs_user" if user else "incomplete", "reason": str(reason),
                "outcome": "submitted_result_unknown" if unknown else "not_applied" if sent or earlier else "not_submitted",
                "automatic_retry": False, "observe_only": unknown, "automatic_retry_allowed": False,
                "do_not_replay": unknown, "recovery": (
                    "Leave the prompt to the user. Do not resend. Check the active file and open-project list after it closes."
                    if unknown else "Nothing is pending. Check the selected host, project and file copy.")}


def _qualified(studio, *, opening):
    """No hidden fall-through to 15, even if a 16 host disappears during a call."""
    from .host16_project import _refusal
    reviewed = OPEN_BUILDS if opening else CLOSE_BUILDS
    if reviewed:
        return reviewed
    from .host16_contract import sandbox_path
    from .host16_lifecycle_windows import WindowsPort
    from .host_identity import no_adopt
    from .batch_scope import fresh_reads
    sandbox = sandbox_path()
    if not studio or not getattr(studio, "mailbox", None) or not callable(getattr(studio, "_host_pin", None)):
        raise _refusal("not_available_on_build: this operation needs the matching 16 bridge with document support")
    try:
        if sandbox:
            parent = Path(sandbox)
            _need(parent.name and stat.S_ISDIR(_plain(parent).st_mode), "sandbox_directory_required")
        with no_adopt(), studio.mailbox.session() as session, fresh_reads():
            port = WindowsPort(session, studio._host_pin(), _TRIAL_REQUEST, opening=opening)
            current = Snapshot.registry(port.binding.pid, port.binding.thread, port.observe(None))
            evidence = None
            if not opening and current.active:
                # The unscoped window registry does not read history. Bind the
                # initial revision before letting another session proceed.
                scoped = Snapshot.registry(port.binding.pid, port.binding.thread, port.observe(current.active))
                _need(_scope(current) == _scope(scoped), "initial_close_scope_changed")
                evidence = scoped.raw
                if evidence.get("busy_reason") == "user_mouse_button_down" and evidence.get("history_token") is None:
                    evidence = port.census()
                    _need(evidence and _hex(evidence.get("active_root")) == current.active
                          and evidence.get("scope_epoch") == current.epoch, "initial_close_scope_changed")
                evidence = {k: evidence.get(k) for k in ("history_token", "modified", "modified_reason",
                                                         "scope_epoch", "busy_reason", "recording") if k in evidence}
                if _host_input(current.raw):
                    evidence.update(busy_reason=current.raw.get("busy_reason"), recording=current.raw.get("recording"))
            features = ((getattr(port, "initial_status", None) or {}).get("read_chain", {}).get("project_features") or {})
            return _Trial(port.binding, sandbox, opening, _scope(current), evidence, port.close_snapshot_v1,
                          getattr(port, "window_features", frozenset()),
                          sampler_create=features.get("track_create_sampler_v1") is True,
                          drum_create=features.get("track_create_drum_v1") is True,
                          arranger_create=features.get("track_create_arranger_v1") is True,
                          chord_create=features.get("track_create_chord_v1") is True)
    except (Refusal, OSError) as exc:
        raise _refusal("not_available_on_build: " + getattr(exc, "why", "sandbox_directory_unavailable")) from exc


def perform(studio, *, path=None, target_root=None, unsaved="refuse", quit_cubase=False, checkpoint=None, _trial=None, return_to_previous=False):
    from .host16_project import _refusal
    from .host16_contract import sandbox_path
    from .host_identity import no_adopt
    from .batch_scope import fresh_reads
    if type(quit_cubase) is not bool or unsaved not in ("refuse", "discard", "save"):
        raise _refusal("invalid_lifecycle_action")
    if quit_cubase and (path is not None or target_root is not None):
        raise _refusal("quit_cubase cannot be combined with an open path or target_root")
    if path is not None and (target_root is not None or unsaved != "refuse"):
        raise _refusal("choose_one_open_path_or_project_handle")
    reviewed = _trial if isinstance(_trial, _Trial) else _qualified(studio, opening=path is not None)
    from .host16_lifecycle_windows import WindowsPort
    closing = path is None
    if quit_cubase and isinstance(reviewed, _Trial) and reviewed.sandbox_only:
        if not reviewed.scope or reviewed.scope[0] != ():
            raise _refusal("This mode can quit Cubase only from an empty Hub. Close the project separately.")
    settled = None
    if closing and not isinstance(reviewed, _Trial):
        # The 16 identity service has no 15 receipt gate. Never settle another document or close its browsers.
        studio._close_cached_browsers()
        settled = None if quit_cubase else studio._settle_own_receipts("closing a project")
    with no_adopt(), studio.mailbox.session() as session, fresh_reads():
        try:
            port = WindowsPort(session, studio._host_pin(), reviewed, opening=path is not None)
            answer = run(port, path=path, target_root=target_root, checkpoint=checkpoint, unsaved=unsaved, _studio=studio, return_to_previous=return_to_previous,
                         wait_seconds=300.0 if path is not None else 90.0,   # 15: mailbox.py:251 and :569; facade.py:14446-14456 (12 + 12 + 45 s)
                         quit_cubase=quit_cubase, sandbox=sandbox_path(), attachment=getattr(studio.mailbox, "expected_project_id", None))
        except Refusal as e:
            raise _refusal(e.why) from e
    if answer.get("submitted") or answer.get("reconciled") or answer.get("observe_only"):
        studio._forget_project()
    if closing and (answer.get("status") == "applied" or answer.get("project_closed") is True):   # facade.py:14772-14780
        from ..facade import _forget_project_root, _reset_all_host_state
        if quit_cubase and answer.get("cubase_exited"):
            _reset_all_host_state()
        else:
            _forget_project_root((answer.get("close_result") or answer).get("closed_root"))
    return {**answer, "receipts_settled": settled["fact"]} if settled else answer


def create(studio, *, checkpoint=None, bpm=None, tracks=None, allow_hub=True, save_after_setup=True, list_templates=False,
           path=None, name=None, directory=None, template=None, template_path=None):
    """project_create on 16: a new file in the sandbox, copied from a verified .cpr or a template, opened by the same open.
    Tempo, tracks and the first save are 15's own step (facade.py _setup_new_project) with the tools of 16."""
    from .host16_project import _refusal
    from .host16_contract import sandbox_path
    from ..adapters.project_templates import (EmptyTemplateUnavailable, discard_staged, resolve_new_project_path,
                                              resolve_template, stage_new_project_file)
    if tracks and not list_templates and any(
            (item.get("kind") if isinstance(item, dict) else getattr(item, "kind", None)) == "instrument_stack"
            for item in tracks):
        from .mailbox import BridgeError
        raise BridgeError("Cubase 16 makes a Stack from existing instrument tracks. "
                          "Create the instrument tracks, then use track_organize(action='move_to_new_stack', tracks=[...]) "
                          "when supported. No project file created.", outcome="not_submitted")
    reviewed = _qualified(studio, opening=True)
    sandbox = sandbox_path()
    explicit = isinstance(reviewed, _Trial) and reviewed.sandbox_only
    if tracks and not list_templates:
        from .track_create import has_sampler, has_drum
        from .track_create import _has_kind
        roles392 = [t.get("kind") if isinstance(t, dict) else getattr(t, "kind", None) for t in tracks]
        for role392 in ("chord", "arranger"):
            if roles392.count(role392) > 1:
                raise _refusal(f"Only one {role392} track can belong to a project. Nothing was created.")
            if _has_kind(tracks, role392) and not getattr(reviewed, role392 + "_create", False):
                raise _refusal(f"This bridge cannot create a {role392} track. Nothing was created.")
        if has_drum(tracks) and not getattr(reviewed, "drum_create", False):
            raise _refusal('Drum Track creation needs the Cubase 16 bridge with track_create_drum_v1. Nothing was created.')
        if has_sampler(tracks) and not getattr(reviewed,"sampler_create",False):
            raise _refusal('Sampler Track creation needs the Cubase 16 bridge with track_create_sampler_v1. Nothing was created.')
    if not sandbox and (not isinstance(reviewed, _Trial) or explicit):
        raise _refusal("This mode requires a designated project folder. Use the matching 16 bridge for normal project creation.")
    target = resolve_new_project_path(path=path, name=name, directory=directory or (sandbox if path is None else None))
    try:
        _local_name(target)
        if sandbox:
            _need(Path(sandbox) in target.parents, "explicit_cpr_in_sandbox_required")
            _plain(Path(sandbox))
        if isinstance(reviewed, _Trial):
            _need(reviewed.sandbox == sandbox, "sandbox_or_host_changed")
            if explicit:
                seed = Copy.checked(sandbox, template_path)
            for parent in target.parents:
                if parent.exists() or parent.is_symlink():
                    _plain(parent)
                    break
    except (Refusal, OSError) as e:
        raise _refusal(getattr(e, "why", None) or "the specified project folder is not readable") from e
    try:
        source, label = resolve_template(template=template, template_path=template_path, allow_folder_dialog=True)
    except EmptyTemplateUnavailable as e:
        from ..adapters.project_templates import EMPTY16_HELP
        raise _refusal("no blank project file is available. " + EMPTY16_HELP) from e
    if explicit:
        if source != seed.path:
            raise _refusal("sandbox_template_changed")
        try:
            seed.unchanged()
        except (OSError, Refusal) as exc:
            raise _refusal("sandbox_template_changed") from exc
    staged = stage_new_project_file(target, source, create_audio_folder=True)
    try:
        if isinstance(reviewed, _Trial):
            if explicit and Copy.checked(sandbox, target).digest != seed.digest:
                raise _refusal("sandbox_template_changed")
            opened = perform(studio, path=str(target), checkpoint=checkpoint, _trial=reviewed)
        else:
            opened = perform(studio, path=str(target), checkpoint=checkpoint)
    except Exception as exc:
        if getattr(exc, "outcome", None) == "not_submitted":
            discard_staged(target, staged)
        raise
    if opened.get("status") != "applied":
        if opened.get("outcome") == "not_submitted":
            discard_staged(target, staged)
        return {**opened, "action": "create", "path": str(target), "cleaned_up_staged_file": not target.exists()}
    result = {"status": "created", "path": str(target), "project_dir": staged["project_dir"], "audio_dir": staged["audio_dir"],
            "template_used": label, "template_path": str(source), "project_id": opened["project_id"],
            "project_root_token": opened["active_root"], "active": True, "native_path_verified": True,
            **({"dialogs_answered": opened["dialogs_answered"]} if opened.get("dialogs_answered") else {}),
            **({"warning": "The template references media that is not installed (Cubase's missing-files dialog was closed): those "
                           "events are offline in the new project."}
               if any(a.get("rule") == "missing_files" for a in opened.get("dialogs_answered") or []) else {})}
    if isinstance(reviewed, _Trial):
        result.update(scope="sandbox_trial" if explicit else "native_document", host_verified_on_build=False,
                      open_request_id=opened.get("open_request_id"))
    from ..facade import cpr_is_project_template
    templated = cpr_is_project_template(str(target))
    if bpm is None and not tracks and not templated:
        return result
    return studio._setup_new_project(result, bpm, tracks, save_after_setup, checkpoint, from_template_dialog=templated)
