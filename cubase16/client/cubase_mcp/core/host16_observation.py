"""Cubase 16 stopped interaction evidence. No transport actions or edit operations here.

A witness names one owner and window. Capture once, before dispatching any
gesture. Verify with the native held-observation suffix on every later write.
Re-observing would abandon the original user's interaction boundary.
"""
from __future__ import annotations

from dataclasses import dataclass
import re

OBSERVE = "inspect_midi_edit_observations"  # No argument. The memory-only form.
HISTORY = "inspect_undo_history"
_FIELDS = ("O1.registry_entries", "O2.registry_singleton", "O3.root", "O4.pool",
           "O5.merge_setting", "O6.ui_thread")
_LIMIT = (1 << 63) - 1


def need(ok, why):
    if not ok:
        raise ValueError(why)


def exact(data, **fields):
    need(isinstance(data, dict), "missing native evidence")
    for key, value in fields.items():
        need(key in data and type(data[key]) is type(value) and data[key] == value, f"unexpected {key}")


def integer(value, lo=0, hi=_LIMIT):
    return type(value) is int and lo <= value <= hi


def _root(value):
    return value.removeprefix("0x") if isinstance(value, str) else None


def envelope(reply, project, *, readonly=False):
    exact(reply, protocol=1, pid=project.pid, thread=project.thread)
    need(integer(reply.get("id"), 1), "missing native request ID")
    for k in ("expected_root", "active_root", "active_project_root", "project_root"):
        need(k not in reply or _root(reply[k]) == project.root, "project changed")
    if readonly:
        exact(reply, ok=True, read_only=True, memory_only=True, host_calls_this_request=0, project_touched=False)
        need(not any(reply.get(k) for k in ("host_writes", "plugin_calls", "mutation_submitted", "submitted",
                                            "writes_performed", "error", "session_changed", "result_unknown")),
             "inconsistent native observation")
    return reply


def idle_history(h):
    exact(h, ok=True, counts_complete=True, busy=False, busy_count=0, group_open=False)
    need(integer(h.get("pool_modified_bit"), 0, 1) and type(h.get("modified")) is bool
         and type(h.get("saved_top_is_top")) is bool, "missing native save boundary")
    token = h.get("history_token")
    need(type(token) is str and re.fullmatch(r"[0-9a-f]{16}", token) and int(token, 16), "invalid history token")
    for count, top in (("undo_count", "top"), ("redo_count", "redo_top")):
        need(integer(h.get(count)) and top in h and
             (isinstance(h[top], dict) if h[count] else h[top] is None), "inconsistent native history")
    return h


@dataclass(frozen=True)
class Observation:
    project_id: str
    generation: int
    request_id: int
    hwnd: int

    def suffix(self, project, history):
        need(project.id == self.project_id, "the active Cubase project changed")
        h = idle_history(history)
        return (f":expected_history={h['history_token']}:expected_project_hwnd={self.hwnd:x}"
                f":expected_observation={self.request_id}")


def verify_observation(data, project):
    """Check a report already obtained by the caller. Pure, also usable for offline replay."""
    envelope(data, project, readonly=True)
    exact(data, acquisition_confirmed_in_this_build=True, matching=6)
    rows = data.get("observations")
    need(type(rows) is list and len(rows) == len(_FIELDS), "incomplete native observations")
    for key, row in zip(_FIELDS, rows):
        exact(row, id=key, status="matches_expectation", recorded_seen_in_build=True, why=None)
    w = data.get("ui_witness")
    exact(w, criterion_version=2, source="win32_window_owner", pid=project.pid, window_pid=project.pid,
          window_thread=project.thread, current_thread=project.thread, initialize_thread=project.thread,
          dispatch_thread=project.thread, tick_thread=project.thread, timer_matched=True, active_frame=True,
          one_project=True, controller=True, stable=True, request_id=data["id"])
    need(_root(w.get("root")) == project.root and integer(w.get("hwnd"), 1) and integer(w.get("generation"), 1),
         "invalid UI window, generation or project")
    return Observation(project.id, w["generation"], w["request_id"], w["hwnd"])


def verify_history(data, project):
    """History is never a substitute for the UI observation."""
    envelope(data, project, readonly=True)
    need(_root(data.get("active_root")) == project.root, "missing history project")
    return idle_history(data.get("history"))


def available_form(table, operation, level, form=None):
    entries = [r for r in table.raw.get("operation_levels") or ()
               if isinstance(r, dict) and r.get("operation") == operation and r.get("form") == form]
    need(len(entries) == 1, f"missing or ambiguous {operation} form")
    exact(entries[0], switch="set_write_level", level=level, available_now=True, refused=None)
    need(table.held(level) and table.refused(level) is None, f"W{level} is unavailable")


def read_history(session):
    """No retries, implicit proof, transport command, or claim replacement."""
    reply = session.ladder.send(HISTORY, allow_raise=False)
    return verify_history(reply, session.project)


def capture(session, table):
    """The caller checks pending receipts and ensures W1 before calling this once."""
    available_form(table, OBSERVE, 1, "memory only")
    available_form(table, HISTORY, 1)
    previous = read_history(session)
    packet = session.ladder.send(OBSERVE, allow_raise=False)
    return verify_observation(packet, session.project), previous

