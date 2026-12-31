"""P8 OS boundary. No OS calls at import. Bound to either a reviewed build or a scoped sandbox trial.

An open and a close are carried out by the bridge itself. open_project lets the running program open the file (its own open call,
or in a build without it a second start of the program that hands the file over) and answers the known questions; a close is posted by the bridge itself (close_project): it finds the project window on the host thread and checks
root, history, file and window in the same tick. This client starts no program. It presses one thing only: the known answer
to a question of our own request whose buttons Cubase 16 draws, through the window lane (answer_drawn).
"""
from __future__ import annotations

from pathlib import Path, PureWindowsPath
import ctypes
from ctypes import wintypes as wt
import os
import re

from .host16_contract import native_documents
from .host16_lifecycle import (Binding, NotSent, OBSERVE, Refusal, _need, _ordinary, _own_prompt, _plain, _question,
                               _Trial, _TRIAL_REQUEST)

_EXE = PureWindowsPath(r"C:\Program Files\Steinberg\Cubase 16\Cubase 16.exe")
_PROFILE = "c16_0_5_174"
_VERSION = "16.0.5.174"
_SHA16 = "3efae856c8565c11"
_WINDOW_FEATURES = ("native_documents_v1", "open_compare_v1", "open_origin_v1", "drawn_close_id_v1", "drawn_open_id_v1")


def _denied(chain, name):
    return any(isinstance(row, dict) and row.get("operation") == name and row.get("enabled") is not True
               for row in chain.get("operations") or ())


def _stamp_matches(raw, binding):
    # A trial adds a boolean flag to every envelope. An ordinary bridge omits it.
    # Infer the mode only from the pinned status, never from a subsequent receipt.
    return (raw.get("trial", False) is getattr(binding, "trial", True))


def _allows(raw, binding, name, level, *, ready=False):
    """Lifecycle writes live in operation_levels, not the read availability list."""
    if (not isinstance(raw, dict) or raw.get("ok") is not True or not _stamp_matches(raw, binding)
            or raw.get("read_only") is not True or type(raw.get("pid")) is not int or raw["pid"] != binding.pid
            or type(raw.get("thread")) is not int or raw["thread"] != binding.thread
            or raw.get("error") or any(raw.get(k) for k in ("result_unknown", "interim", "final_reply_follows_under_this_id"))
            or not isinstance(raw.get("operation_levels"), list)
            or not isinstance(raw.get("refused_operations"), list)
            or any(not isinstance(row, dict) or row.get("operation") == name for row in raw["refused_operations"])):
        return False
    rows = [r for r in raw["operation_levels"] if isinstance(r, dict) and r.get("operation") == name]
    if len(rows) != 1:
        return False
    row = rows[0]
    if (row.get("form") is not None or row.get("also_needs") is not None
            or row.get("switch") != ("set_write_level" if level else None)
            or type(row.get("level")) is not int or row["level"] != level or row.get("refused", True) is not None):
        return False
    if not level:
        return row.get("available_now") is True
    stages = [r for r in raw.get("stages") or () if isinstance(r, dict) and r.get("write_level") == level]
    return (len(stages) == 1 and type(stages[0].get("granted")) is bool
            and stages[0].get("refused") is None and row.get("available_now") is stages[0]["granted"]
            and (not ready or stages[0]["granted"]))


def _sandbox_bound(raw, sandbox):
    project = raw.get("project_rungs")
    _need(isinstance(project, dict) and "sandbox_root" in project, "project_sandbox_binding_unknown")
    bound = project["sandbox_root"]
    if bound is None:
        return False
    if project.get("smf_file_scope") == "document_parent":
        from .host16_contract import sandbox_path
        _need(sandbox_path() is None, "document_parent_is_not_a_configured_sandbox")
    _need(isinstance(bound, str) and bound and Path(bound) == Path(sandbox),
          "another_sandbox_already_bound")
    # Path equality alone is case-insensitive on Windows, even for a case-sensitive directory.
    a, b = _plain(Path(bound)), _plain(Path(sandbox))
    _need(a.st_ino and (a.st_dev, a.st_ino) == (b.st_dev, b.st_ino), "another_sandbox_already_bound")
    return True


def _status(reply, bound, reviewed, opening):
    from .host16_reads import enabled_operations
    _need(isinstance(reply, dict) and reply.get("ok") is True and
          type(reply.get("pid")) is int and reply["pid"] > 0 and
          type(reply.get("thread")) is int and reply["thread"] > 0, "host_status_unverified")
    host, chain = reply.get("host"), reply.get("read_chain")
    _need(isinstance(host, dict) and host.get("known") is True and host.get("product") == "Cubase" and
          host.get("profile") == _PROFILE and host.get("file_version") == _VERSION and
          host.get("exe") == _EXE.name and host.get("sha256_16") == _SHA16,
          "selected_host_identity_unverified")
    build = reply.get("build_id")
    trial = reviewed is _TRIAL_REQUEST or isinstance(reviewed, _Trial)
    _need(isinstance(build, str) and bool(build) and reply.get("source_fingerprint") == build
          and (trial or build in reviewed), "lifecycle_build_not_reviewed")
    if trial:
        # Both daily use and the older experiment use the fully scoped route.
        # Require the released binary's explicit capability, not a missing trial stamp alone.
        features = (chain.get("project_features") if isinstance(chain, dict) else None) or {}
        normal = reply.get("trial", False) is False and native_documents(features)
        if isinstance(reviewed, _Trial) and not reviewed.sandbox_only:
            _need(native_documents(features), "native_document_scope_changed")
        _need((normal or reply.get("trial") is True) and reply.get("bridge_mode") == "identity_service" and
              reply.get("bridge_variant") == "multi_candidate_v1" and re.fullmatch(r"[a-fA-F0-9]{16}", build),
              "sandbox_lifecycle_trial_required")
        if isinstance(reviewed, _Trial):
            _need(reviewed.opening is opening and build == reviewed.binding.build
                  and _stamp_matches(reply, reviewed.binding), "host_binding_changed")
    _need(bound and bound.known is True and bound.pid == reply["pid"] and bound.profile == _PROFILE and
          bound.version == _VERSION and bound.exe_name == _EXE.name and
          PureWindowsPath(bound.exe_path or "") == _EXE and bound.bridge_build_id == build,
          "host_binding_changed")
    _need(isinstance(chain, dict) and all(chain.get(k) is True for k in
          ("compiled", "started", "exact_identity", "self_check_passed")) and
          all(chain.get(k) is False for k in ("probe_latched", "probe_latched_for_process")) and
          not chain.get("cpp_exception") and OBSERVE in enabled_operations(reply), "window_read_not_qualified")
    features = chain.get("project_features")
    _need(isinstance(features, dict) and features.get("project_windows") is True and
          ((opening and features.get("open_project") is True) or (not opening and features.get("close_project") is True and features.get("prompt_census") is True)), "qualified_window_evidence_unavailable")
    if trial:
        _need(not _denied(chain, "open_project" if opening else "close_project")
              and chain.get("cpp_exception") is False and features.get("save_prompt_observe_v1") is True and
              features.get("prompt_census") is True and "inspect_project_prompts" in enabled_operations(reply)
              and (not opening or features.get("native_open") is True),
              "sandbox_lifecycle_evidence_missing")
        if not opening and isinstance(reviewed, _Trial) and reviewed.close_snapshot_v1 is not None:
            _need((features.get("close_snapshot_v1") is True) is reviewed.close_snapshot_v1,
                  "close_snapshot_capability_changed")
    return reply["pid"], reply["thread"], build


def _unique_host(rows, pid, helper_pid=None):
    # The one short-lived forwarding process may appear in a *post* census.
    # Never take it as the target or adopt a replacement host.
    hosts = [h for h in rows if h.pid != helper_pid and
             ((h.exe_name or "").lower().replace(" ", "") == "cubase16.exe" or
              str(h.file_version).startswith("16."))]
    _need(len(hosts) == 1 and hosts[0].pid == pid and hosts[0].file_version == _VERSION and
          hosts[0].exe_name == _EXE.name and PureWindowsPath(hosts[0].exe_path or "") == _EXE,
          "unique_running_cubase_16_required")


def _declare(dll, name, restype, *argtypes):
    fn = getattr(dll, name)
    fn.restype, fn.argtypes = restype, argtypes
    return fn


def _birth(pid):
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    open_process = _declare(k, "OpenProcess", wt.HANDLE, wt.DWORD, wt.BOOL, wt.DWORD)
    get_times = _declare(k, "GetProcessTimes", wt.BOOL, wt.HANDLE, *([ctypes.POINTER(wt.FILETIME)] * 4))
    close = _declare(k, "CloseHandle", wt.BOOL, wt.HANDLE)
    handle = open_process(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        # With a pinned positive PID, ERROR_INVALID_PARAMETER here means no such process.
        raise Refusal("bound_process_no_longer_running" if ctypes.get_last_error() == 87
                      else "process_creation_time_unavailable")
    try:
        created, exited, kernel, user = [wt.FILETIME() for _ in range(4)]
        _need(get_times(handle, created, exited, kernel, user), "process_creation_time_unavailable")
        _need(not (exited.dwHighDateTime or exited.dwLowDateTime), "bound_process_no_longer_running")
        return (created.dwHighDateTime << 32) | created.dwLowDateTime
    finally:
        close(handle)


class WindowsPort:
    def __init__(self, session, pin, reviewed, *, opening):
        from .host16_lifecycle import OPEN_BUILDS, CLOSE_BUILDS
        from .host16_contract import sandbox_path
        # sandbox_trial selects scoped receipts. Binding.trial is the original
        # wire stamp even when the bridge also supports native document scope.
        self.sandbox_trial = reviewed is _TRIAL_REQUEST or isinstance(reviewed, _Trial)
        self.configured_root = self.sandbox = sandbox_path()
        _need(self.sandbox_trial or
              (reviewed and reviewed == (OPEN_BUILDS if opening else CLOSE_BUILDS)), "build_review_required")
        _need(os.name == "nt" and pin is not None and session.host_pin is pin, "pinned_windows_host_required")
        _need(not getattr(getattr(session, "_queue", None), "pending", False), "pending_client_queue")
        self.session, self.pin = session, pin
        self.reviewed, self.opening = reviewed, opening
        self.helper = None
        self.ready_for = None
        self.can_answer = False
        self.trial = False
        self.drawn = set()
        reply = session.call("status", defer=False)
        pid, thread, build = _status(reply, pin.bound, reviewed, opening)
        self.initial_status = reply
        self.binding = Binding(pid, thread, build, _birth(pid), str(_EXE),
                               trial=reply.get("trial") is True or not self.sandbox_trial)
        _need(not self.sandbox_trial or not self.binding.trial or self.configured_root or
              native_documents(reply["read_chain"]["project_features"]),
              "CUBASE_MCP_16_SANDBOX_required")
        self.close_snapshot_v1 = self.sandbox_trial and reply["read_chain"]["project_features"].get("close_snapshot_v1") is True
        self.window_features = getattr(reviewed, "window_features", frozenset())
        self.lost_window_features = frozenset()
        self._window_protocol(reply)
        self.close_request = None
        if isinstance(reviewed, _Trial):
            _need(reviewed.binding == self.binding and reviewed.sandbox == self.sandbox, "sandbox_or_host_changed")
        if reviewed is _TRIAL_REQUEST:
            self.reviewed = _Trial(self.binding, self.sandbox, opening, close_snapshot_v1=self.close_snapshot_v1,
                                   window_features=self.window_features)
        self.can_answer = (reply["read_chain"]["project_features"].get("answer_save_prompt") is True and
                           not _denied(reply["read_chain"], "answer_project_prompt"))
        self.trial = reply.get("trial") is True
        self.start = "native" if reply["read_chain"]["project_features"].get("native_open") is True else "handoff"
        self._alive()

    def _window_protocol(self, reply):
        """Remember any lost binding for this operation only, using the already required status pages."""
        features = reply["read_chain"]["project_features"]
        current = frozenset(k for k in _WINDOW_FEATURES if self.sandbox_trial and features.get(k) is True)
        self.lost_window_features |= self.window_features - current
        self.window_features = current
        self.drawn_close_id_v1 = "drawn_close_id_v1" in current
        self.open_compare_v1 = "open_compare_v1" in current
        self.open_origin_v1 = "open_origin_v1" in current
        self.drawn_open_id_v1 = "drawn_open_id_v1" in current and self.open_compare_v1

    def _alive(self):
        from .host_identity import enumerate_hosts
        b = self.binding
        if getattr(self, "sandbox_trial", False):
            from .host16_contract import sandbox_path
            _need(sandbox_path() == getattr(self, "configured_root", self.sandbox) and self.session.host_pin is self.pin and
                  self.pin.bound.bridge_build_id == b.build, "sandbox_or_host_changed")
        _unique_host(enumerate_hosts(), b.pid, self.helper)
        _need(_birth(b.pid) == b.process_birth and self.pin.bound.pid == b.pid, "bound_process_restarted")

    @staticmethod
    def still_waiting(exc):
        """A read that the busy host has not answered yet. A changed or restarted host is not that."""
        from .host_identity import HostPinMismatch
        from .mailbox import BridgeError
        return isinstance(exc, BridgeError) and not isinstance(exc, HostPinMismatch) and not hasattr(exc, "dialogs")

    def census(self, *, terms=False):
        """The inspect_project_prompts reply, or None while the host does not answer."""
        try:
            reply = self.session.call(f"inspect_project_prompts:expected_pid={self.binding.pid}"
                                      + (":terms=1" if terms else ""), defer=False)
        except Exception as exc:
            if self.still_waiting(exc):
                return None
            raise
        if not isinstance(reply, dict) or reply.get("ok") is not True:
            return None
        if getattr(self, "sandbox_trial", False):
            self._alive()
            b = self.binding
            _need(_stamp_matches(reply, b) and reply.get("read_only") is True and
                  reply.get("project_touched") is False and all(type(reply.get(k)) is int and reply[k] == v for k, v in (
                      ("pid", b.pid), ("expected_pid", b.pid), ("thread", b.thread), ("thread_id", b.thread),
                      ("messages_sent", 0), ("host_writes", 0), ("host_calls_this_request", 0))),
                  "prompt_census_identity_changed")
        return reply

    def answer_once(self, root, prompt, button, word):
        suffix = ""
        if getattr(self, "sandbox_trial", False):
            self._alive()
            _need(self.close_snapshot_v1 and self.close_request and self.can_answer
                  and (word == "cancel" or self.close_owner.modified is True), "no_bound_close_prompt")
            suffix = f":expected_close_request={self.close_request}"
        reply = self._send(f"answer_project_prompt:expected_pid={self.binding.pid}:expected_root={root}"
                           f":prompt={prompt}:button={button}:answer={word}{suffix}")
        if suffix:
            _need(reply.get("answer") == word and reply.get("outcome") == "pending",
                  "answer_receipt_does_not_match")
        return reply

    def answer_drawn(self, answers, handle=None):
        """A question whose buttons Cubase 16 draws, by its rule and only once: the flow of 15 (ui_ops.answer_dialog) over the
        window lane, whose client reads the buttons from a picture (host16_ui_lane.py). None: no such question, or no such lane."""
        if getattr(self, "sandbox_trial", False):
            _need(handle and set(answers) == {"save_changes"}, "no_bound_close_prompt")
            if "save_changes" in self.drawn:
                return None
            self._alive()
        from ..adapters import ui_ops
        from .ui_lane import UiLane
        lane = UiLane(self.session.request.parent, 1.5, pin=self.pin)
        if getattr(self, "sandbox_trial", False):
            if "drawn_close_id_v1" in getattr(self, "lost_window_features", ()):
                return {"status": "incomplete", "dialog": handle, "posted": False,
                        "error": "drawn_close_capability_changed"}
            # This private lane records the exact OCR selection, even when the
            # peer uses the original label wire. A bN ordinal alone is not an identity.
            lane._close_label = (handle, answers["save_changes"])
        told = None
        try:
            for row in ui_ops.windows(lane):
                rule = ui_ops.classify(row)[0] if row.get("enabled") and handle in (None, row.get("handle")) else None
                if rule in answers and rule not in self.drawn:
                    self.drawn.add(rule)   # before the press: an unclear press is never repeated
                    told = {"rule": rule, "answer": answers[rule], "dialog": row.get("handle"), "title": row.get("title"),
                            "pressed": None, "dialog_closed": False, "status": "incomplete"}
                    if getattr(self, "sandbox_trial", False):
                        # 15's classifier, 16's pixel-bound one-shot press. The general interactive path can
                        # activate a dialog, click again or fall back to Escape, none of which is a trial close.
                        from .host16_ui_lane import press
                        ordered = ui_ops.classify(row)[1]
                        which = ui_ops.DIALOG_RULES[rule]["answers"].get(answers[rule])
                        if type(which) is not int or not ordered or not 0 <= which < len(ordered):
                            return None
                        button = ordered[which]
                        ref = str(button.get("handle") or "")
                        if not re.fullmatch(re.escape(str(handle)) + r"\.b[0-9]+", ref):
                            return None
                        # OCR may take seconds. Reacquire the native request *after* recognition.
                        census = self.census()
                        question = _question(census)
                        if not (self.can_answer and question and question.get("handle") == handle
                                and not question.get("buttons") and not question.get("prompt")
                                and (census.get("close") or {}).get("drawn_question") == handle
                                and (answers[rule] == "cancel" or self.close_owner.modified is True)
                                and _own_prompt(self, census, self.close_before, self.close_before.active, question)):
                            return {**told, "posted": False, "error": "close_question_changed"}
                        scope = {}
                        if getattr(self, "drawn_close_id_v1", False):
                            scope["close_answer"] = (self.close_request, answers[rule])
                        pressed = press(lane, f"ui_press:{handle}:{ref}", background_pid=self.binding.pid, **scope)
                        for key in ("messages_posted", "failed_message", "answer_consumed",
                                    "result_unknown", "do_not_replay"):
                            if key in pressed:
                                told[key] = pressed[key]
                        count = pressed.get("messages_posted")
                        # Only the scoped protocol knows that a single drawn answer
                        # was consumed. A missing field must not authorize another click.
                        missing = ("close_answer" in scope and
                                   (pressed.get("posted") is not True or pressed.get("answer_consumed") is not True
                                    or type(count) is not int or count != 3))
                        if (missing or pressed.get("ok") is not True or pressed.get("error") or pressed.get("result_unknown") or
                                pressed.get("posted", True) is not True or
                                "messages_posted" in pressed and (type(count) is not int or count != 3)):
                            # A partial or contradictory receipt is not evidence that no message was sent.
                            if (pressed.get("posted") is False and not pressed.get("result_unknown")
                                    and not count and pressed.get("ok") is not True):
                                told["posted"] = False
                            else:
                                told.update(posted=None, result_unknown=True, do_not_replay=True)
                            return {**told,
                                    "error": pressed.get("error") or "drawn_answer_not_confirmed"}
                        told.update(posted=True, pressed_button=button.get("text"))
                        gone = ui_ops._wait_gone(lane, handle, seconds=2.0)
                        return {**told, "dialog_closed": gone, "status": "posted" if gone else "unconfirmed"}
                    return {**told, **ui_ops.answer_dialog(lane, answers[rule], rule=rule, handle=row["handle"])}
        except Exception as exc:
            if not self.still_waiting(exc):
                raise
            if told:
                told["error"] = str(exc)
        return told

    def _lane(self, seconds=5.0):
        from .ui_lane import UiLane
        return UiLane(self.session.request.parent, seconds, pin=self.pin)

    def quit_state(self):
        """(an open question in the words of 15 or None, the command that the window lane still runs)"""
        from ..adapters import ui_ops
        lane = self._lane()
        return ui_ops.lifecycle_busy(ui_ops.windows(lane)), lane.call("ui_status").get("deferred_command") or {}

    def quit_once(self):
        if getattr(self, "sandbox_trial", False):
            scope = getattr(self, "quit_scope", None)
            _need(scope is not None, "quit_project_scope_unverified")
            if not _ordinary(self):
                scope.empty()
            self._alive()
            signature = ",".join([format(scope.epoch, "x"), scope.active or "0", *scope.roots])
            return self._lane().call("ui_command:File|Quit:expected_quit=" + signature)
        _need(not getattr(self, "trial", False), "quit_not_authorized_by_project_trial")
        return self._lane().call("ui_command:File|Quit")

    def quit_progress(self):
        return self._lane(seconds=0.32).call("ui_status").get("deferred_command") or {}

    def quit_question(self):
        from ..adapters import ui_ops
        return ui_ops.lifecycle_busy(ui_ops.windows(self._lane(seconds=0.32)))

    def settle_quit(self, unsaved, seconds):
        from ..adapters import ui_ops
        return ui_ops.settle_prompts(self._lane(), unsaved, done=self.gone, seconds=seconds)

    def gone(self):
        """The bound process has ended: no such id, an exit time, or the id belongs to a later process."""
        try:
            return _birth(self.binding.pid) != self.binding.process_birth
        except Refusal as e:
            return e.why == "bound_process_no_longer_running"

    def _send(self, command):
        from . import host16_contract as C
        self.last_request, self.submission_confirmed = None, False
        reply = self.session.call(command, writes=True, defer=False)
        _need(isinstance(reply, dict), "bridge_reply_unverified")
        if getattr(self, "sandbox_trial", False):
            b = self.binding
            _need(_stamp_matches(reply, b) and reply.get("pid") == b.pid and reply.get("thread") == b.thread
                  and type(reply.get("id")) is int and reply["id"] > 0, "lifecycle_receipt_identity_unverified")
        self.last_request = str(reply["id"]) if reply.get("id") else None
        self.submission_confirmed = reply.get("submitted") is True
        # A missing submitted field, an interim reply and contradictory evidence must never authorize replay or cleanup.
        _need(not any(reply.get(k) is True for k in ("result_unknown", "interim", "final_reply_follows_under_this_id"))
              and reply.get("outcome") not in ("unknown", "submitted_result_unknown"), "bridge_result_unconfirmed")
        if reply.get("ok") is False and reply.get("submitted") is False and not C.executed(reply):
            why = str(reply.get("busy_reason") or reply.get("error") or "bridge_refused")
            refused = NotSent(why, user=reply.get("error") in ("host_busy", "project_has_unsaved_changes"))
            refused.reply = reply
            raise refused
        _need(reply.get("ok") is True and reply.get("submitted") is True and not reply.get("error"),
              str(reply.get("error") or "bridge_submission_unconfirmed"))
        return reply

    def observe(self, root):
        self._alive()
        req = f"{OBSERVE}:expected_pid={self.binding.pid}"
        if root:
            req += ":expected_root=" + root
        observation = self.session.call(req, defer=False)
        if getattr(self, "sandbox_trial", False) and isinstance(observation, dict) and observation.get("ok") is True:
            _need(_stamp_matches(observation, self.binding), "document_observation_mode_changed")
        return observation

    def preflight(self, action):
        b = self.binding
        self.pin.before_write(self.session, f"project_{action}:expected_pid={b.pid}")
        reply = self.session.call("status", defer=False)
        _need(_status(reply, self.pin.bound, self.reviewed, self.opening) == (b.pid, b.thread, b.build),
              "host_binding_changed")
        if self.sandbox_trial:
            self._window_protocol(reply)
            self.can_answer = (self.can_answer and reply["read_chain"]["project_features"].get("answer_save_prompt") is True
                               and not _denied(reply["read_chain"], "answer_project_prompt"))
        if action == "quit" and not self.opening and (self.sandbox_trial or not self.binding.trial):
            self.pin.check_ui_target(b.pid, reply)
            self._alive()
            return
        if self.opening:
            self.pin.check_ui_target(b.pid, reply)
            if self.sandbox_trial:
                _need(_allows(self.session.call("inspect_write_ladder", defer=False), b, "open_project", 0),
                      "native_open_permission_unverified")
        else:
            # The bridge posts the close at its transport level, with the sandbox fixed there: the usual ladder.
            from .host16_ladder import Ladder
            from .host16_reads import read_chain_only
            from .host16_session import project16
            only = read_chain_only(reply)
            _need(only is not None, "host_status_unverified")
            project = project16(self.session, only)
            ladder = Ladder(self.session, only, project)
            if not self.sandbox_trial:
                ladder.ensure(5)
            else:
                _need(project.id == b.handle(self.close_before.active), "close_owner_changed")
                table = ladder.table(fresh=True)
                _need(_allows(table.raw, b, "close_project", 5), "native_close_permission_unverified")
                bound = _sandbox_bound(table.raw, self.sandbox)
                _need(bound or not table.held(5) or
                      reply["read_chain"]["project_features"].get("sandbox_bind_held_w5_v1") is True,
                      "held_w5_has_no_sandbox_binding")
                self.can_answer = (self.can_answer and self.close_snapshot_v1 and
                                   _allows(table.raw, b, "answer_project_prompt", 5))
                ladder.ensure(5, _just_read=table, bind_w5=None if bound else self.sandbox)
                actual = ladder.table(fresh=True).raw
                _need(_allows(actual, b, "close_project", 5, ready=True), "native_close_permission_not_held")
                _need(_sandbox_bound(actual, self.sandbox), "project_sandbox_binding_not_confirmed")
                self.can_answer = self.can_answer and _allows(actual, b, "answer_project_prompt", 5, ready=True)
        self._alive()

    def save_once(self, before, publish):
        """Use the existing W16 grant, project identity and 15 receipt adapter on this very mailbox.
        No new copy or implicit project switch here. W16's verified-copy and disk binding checks remain native.
        """
        from ..adapters.project_lifecycle_ops import save_project_inplace_native
        from .host16_ladder import Ladder
        from .host16_reads import read_chain_only
        from .host16_session import project16
        b = self.binding
        _need(not self.opening and before.active, "save_requires_close_owner")
        self._alive()
        wire = f"save_native_project:expected_pid={b.pid}:expected_root={before.active}"
        self.pin.before_write(self.session, wire)
        reply = self.session.call("status", defer=False)
        _need(_status(reply, self.pin.bound, self.reviewed, False) == (b.pid, b.thread, b.build),
              "host_binding_changed")
        _need(not _denied(reply["read_chain"], "save_native_project") and
              reply["read_chain"]["project_features"].get("save_prompt_observe_v1") is True,
              "save_prompt_policy_unverified")
        only = read_chain_only(reply)
        _need(only is not None, "host_status_unverified")
        project = project16(self.session, only)
        _need(project.id == b.handle(before.active), "save_owner_changed")
        ladder = Ladder(self.session, only, project)
        table = ladder.table()
        _need(table.level_for("save_native_project") == 16, "native_save_rung_unverified")
        if self.sandbox_trial:
            self._window_protocol(reply)
            _need(_allows(table.raw, b, "save_native_project", 16) and
                  _allows(table.raw, b, "close_project", 5), "native_save_close_permission_unverified")
            # Bind W5 to the window only when the close is actually prepared.
            # A successful Save followed by manual takeover must not leave an
            # artificial output-directory limit on a subsequent copy or export.
            _sandbox_bound(table.raw, self.sandbox)
        ladder.stand_ready("save_native_project")
        if self.sandbox_trial:
            actual = ladder.table(fresh=True).raw
            bound = _sandbox_bound(actual, self.sandbox)
            _need(_allows(actual, b, "save_native_project", 16, ready=True)
                  and (bound or actual.get("project_rungs",{}).get("current_document_save_held") is True
                       and ladder._document_save(table,16)), "native_save_permission_not_held")
        self._alive()
        # Bypass level-refusal retries for this compound operation. The host itself has the final W16 gate.
        class Once:
            sent = False

            def call(one, command, *, writes, checkpoint):
                _need(not one.sent and writes is True and command == wire, "single_owner_save_required")
                one.sent = True
                publish()
                saved = self.session.call(ladder.save_wire(command), writes=True, defer=False)
                _need(isinstance(saved, dict) and saved.get("pid") == b.pid and saved.get("thread") == b.thread
                      and type(saved.get("id")) is int and saved["id"] > 0 and
                      (not self.sandbox_trial or _stamp_matches(saved, b)) and
                      not any(saved.get(k) for k in ("interim", "result_unknown", "execution_unknown", "state_unknown")),
                      "save_receipt_identity_unverified")
                if saved.get("ok") is True:
                    scope = "current_document" if ":current_document=1:" in ladder.save_wire(command) else "verified_copy"
                    _need(saved.get("save_scope",scope) == scope and
                          saved.get("project_root") == before.active and saved.get("native_returned") is True
                          and saved.get("bound_file_inside_sandbox") is True
                          and Path(saved.get("sandbox_root") or "") == Path(self.sandbox) and
                          saved.get("dialog_path_used") is False, "save_receipt_project_mismatch")
                return saved

        return save_project_inplace_native(Once(), project)

    def ready(self, action, handle):
        self._alive()
        self.ready_for = (action, handle)

    def mark_write(self, action):
        from . import batch_scope
        from .prewrite_refusals import current_tool_writes
        op = "project_switch" if action == "open" else "project_close"
        batch_scope.note_write(op)
        work = current_tool_writes()
        if work is not None:
            work.append(f"{op} (scoped project handoff, pid {self.binding.pid})")

    def during_open(self, answer, until, clock, delay):
        """The modal open call serves UI requests but cannot answer a main-lane census."""
        from .host16_ui_lane import press_open_folder
        b = self.binding
        request = self.last_request
        _need(self.opening and self.start=="native" and self.submission_confirmed and self.sandbox_trial
              and isinstance(request,str) and re.fullmatch("[1-9][0-9]*",request)
              and answer.get("open_request_id")==request and self.drawn_open_id_v1
              and "drawn_open_id_v1" not in self.lost_window_features, "unbound_open_question")
        lane = self._lane(seconds=1.6)
        while clock() < until:
            try:
                signal = lane.call("ui_status")
            except Exception as exc:
                if not self.still_waiting(exc):
                    raise
                continue  # a long plug-in load can suspend both lanes. Only re-observe.
            state = signal.get("project_open") or {}
            _need(signal.get("ok") is True and signal.get("pid")==b.pid and signal.get("thread")==b.thread and state.get("request")==request
                  and type(state.get("pending")) is bool, "open_ui_request_changed")
            if not state["pending"]:
                return
            why = state.get("left_to_the_user")
            if why:
                key, handle = "project_moved", state.get("drawn")
                answer["stopped_on"]={"reason":why, "dialog":handle}
                _need(why=="this_question_has_no_automatic_answer" and state.get("consumed") is False
                      and handle and key not in self.drawn, "modal_dialog_open", user=True)
                self._alive()
                # Use raw rows to avoid an OCR pass for every other window.
                listing = lane._send("ui_windows")
                rows=[w for w in listing.get("windows") or [] if w.get("handle")==handle
                      and w.get("thread")==b.thread and w.get("visible") and w.get("enabled")
                      and w.get("likely_modal") and w.get("ui_thread") and not w.get("buttons")]
                _need(listing.get("ok") is True and listing.get("pid")==b.pid and listing.get("thread")==b.thread and listing.get("truncated") is False
                      and len(rows)==1, "open_question_changed", user=True)
                self.drawn.add(key)  # one attempt for this request, even on timeout or partial post
                item={"rule":key,"answer":"use_new_location","status":"unconfirmed","dialog":handle}
                answer["dialogs_answered"]=[item]
                outcome = press_open_folder(lane,rows[0],int(request),b.pid,b.thread)
                item.update({k:outcome[k] for k in ("error","answer_consumed","messages_posted","result_unknown",
                                                   "posted","do_not_replay") if k in outcome})
                _need(outcome.get("ok") is True and outcome.get("pid")==b.pid and outcome.get("thread")==b.thread and not outcome.get("error") and not outcome.get("result_unknown")
                      and outcome.get("posted") is True and outcome.get("answer_consumed") is True and
                      type(outcome.get("messages_posted")) is int and outcome.get("messages_posted")==3,
                      "modal_dialog_open",user=True)
                item["status"]="posted"
                answer.pop("stopped_on",None)
            delay(min(0.16, max(0,until-clock())))
        raise Refusal("handoff_wait_expired")

    def open_once(self, path):
        """The bridge lets its own running program open the file and answers the questions 15 answers (host16_project_open.inc)."""
        from .host16_contract import sandbox_path
        _need(self.opening and self.ready_for == ("open", None), "open_not_prepared")
        self.ready_for = None
        if getattr(self, "sandbox_trial", False):
            self._alive()
            _need(self.start == "native", "sandbox_native_open_required")
        root = getattr(self, "sandbox", None) or sandbox_path()
        expectation = ""
        if getattr(self, "open_compare_v1", False):
            scope = getattr(self, "open_scope_snapshot", None)
            _need(scope is not None, "open_context_changed_before_dispatch")
            previous, epoch, history = scope[:3]
            expectation = f":from_root={previous or 'hub'}:from_epoch={epoch}:from_history={history or 'none'}"
            if previous and getattr(self, "open_origin_v1", False):
                if not (len(scope) == 4 and isinstance(scope[3], str)
                        and re.fullmatch(r"[0-9a-f]{1,16}", scope[3]) and int(scope[3], 16)):
                    raise NotSent("open_origin_unverified")
                expectation += f":from_origin={scope[3]}"
        reply = self._send(f"open_project:expected_pid={self.binding.pid}{expectation}:sandbox_hex={str(root).encode('utf-8').hex()}"
                           f":path_hex={str(path).encode('utf-8').hex()}:folder=new:start={self.start}")
        if getattr(self, "sandbox_trial", False):
            _need(reply.get("start") == "native" and reply.get("processes_started") == 0 and
                  not reply.get("helper_pid") and Path(reply.get("path") or "") == Path(path),
                  "open_receipt_does_not_match")
        self.helper = reply.get("helper_pid") or None

    def close_once(self, root, path, unsaved):
        _need(not self.opening and self.ready_for == ("close", root), "close_not_prepared")
        self.ready_for = None
        protected = getattr(self, "close_snapshot_v1", False)
        suffix = self.close_owner.wire() if protected else ""
        reply = self._send(f"close_project:expected_pid={self.binding.pid}:expected_root={root}"
                           f":expected_path_hex={str(path).encode('utf-8').hex()}:unsaved={unsaved}{suffix}")
        if getattr(self, "sandbox_trial", False):
            _need(reply.get("message") == "WM_CLOSE" and Path(reply.get("path") or "") == Path(path)
                  and reply.get("unsaved") == unsaved and reply.get("window"), "close_receipt_does_not_match")
            if protected:
                _need(reply.get("close_snapshot_matched") is True and reply.get("outcome") == "pending"
                      and (unsaved != "discard" or reply.get("modified") is True),
                      "close_snapshot_receipt_unverified")
            self.close_window, self.close_request = reply["window"], reply["id"]
        return reply
