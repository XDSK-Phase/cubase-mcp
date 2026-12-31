"""One scoped Cubase 16 view gesture. Reuse the shared 15 timeline, notation and native locator adapter."""
from __future__ import annotations

from math import isfinite

from . import cooperation, host16_outcomes
from .host16_ladder import MixerPreflight
from .mailbox import BridgeError


def _pair(state):
    if isinstance(state, dict):
        left, right = state.get("left_seconds"), state.get("right_seconds")
        if all(type(v) in (float, int) and isfinite(v) for v in (left, right)):
            return left, right
    return None


def _drift(expected, observed):
    """Use the bridge's doubles. Never compare a formatted bar label or the wall clock."""
    if _pair(observed) is None or _pair(expected) and _pair(expected) != _pair(observed):
        return "locators_changed_or_unavailable"
    if observed.get("recording") is True:
        return "recording"
    keys = ["playing", "recording", "cycle_enabled", "punch_linked_to_cycle", "punch_in_seconds", "punch_out_seconds"]
    if expected.get("playing") is False:
        keys.append("position_seconds")
    for key in keys:
        if expected.get(key) is not None and observed.get(key) != expected[key]:
            return f"{key}_changed"


def _failure(exc):
    unknown = getattr(exc, "outcome", None) == "unknown"
    return {"status": "unconfirmed" if unknown else "refused", "error": str(exc),
            "outcome": "unknown" if unknown else "not_submitted",
            "request_id": str(exc.request_id) if getattr(exc, "request_id", None) is not None else None}


def set_view_locators(view, action, *, left=None, right=None, left_seconds=None, right_seconds=None, checkpoint=None):
    """Private method of the 16 view only. A zoom never invokes transport_control's Stop/Move/Play fallback."""
    from ..adapters.transport_ops import set_transport_seconds
    from .host import active_project
    owner = view._view_owner16
    session = owner.session
    project = active_project(session)
    if left is not None:
        left_seconds, right_seconds = view._positions_seconds(session, project, [left, right], None)
    owner.target = left_seconds, right_seconds
    return set_transport_seconds(session, project, action, left_seconds=left_seconds, right_seconds=right_seconds,
                                 checkpoint=owner.preflight(session, checkpoint))


class ViewOwner:
    def __init__(self, turn):
        self.turn = turn
        self.session = None
        self.window = None
        self.steps = {}
        self.issue = None
        self.handoff = None
        self.capture = False
        self.unknown = False
        self.changed = False
        self.target = None

    def bind(self, status, arrangement, transport):
        # The 16 observation-only status intentionally leaves project_id null. Compare its
        # PID/thread/unique active registry root, then bind the actual Session16 independently.
        project = arrangement.get("project_id")
        same = (isinstance(project, str) and bool(project) and project == transport.get("project_id")
                and self.turn.project_id in (None, project) and status.get("project_id") in (None, project))
        rows = status.get("open_projects")
        if status.get("project_id") is None or isinstance(rows, list):
            active = [r for r in rows if isinstance(r, dict) and r.get("active") is True] if isinstance(rows, list) else []
            pid, thread = status.get("cubase_pid"), status.get("bridge_thread")
            root = active[0].get("root") if len(active) == 1 else None
            same = (same and type(pid) is int and type(thread) is int and isinstance(root, str)
                    and f"{pid}.{thread}.{root.lower().removeprefix('0x')}" == project)
        if not same:
            raise BridgeError("The active project changed between status, arrangement and transport. No view change sent.")
        self.turn.project_id = project
        self.multiple_projects = isinstance(rows, list) and len(rows) > 1
        self.expected = dict(transport.get("locators_and_punch") or {})
        for name in ("playing", "recording", "position_seconds"):
            if name in transport:
                self.expected.setdefault(name, transport[name])
        for side in ("left", "right"):
            self.expected.setdefault(side + "_seconds", transport.get(side + "_locator_seconds"))

    def _yield(self, reason=None):
        turn = cooperation.current()
        reason = reason or (turn.takeover if turn else None)
        if reason:
            self.handoff = reason
            if turn is not None and not turn.takeover:
                turn.hand_back("project_view_range", reason)
            raise BridgeError(f"Control returned to the user ({reason}). No further view operation sent.")

    def project_window(self, rows, name):
        # Native status can identify the document without supplying a document-to-HWND
        # link. Never substitute the only visible *other* project for a hidden target.
        projects = [row for row in rows if isinstance(row, dict) and row.get("handle")
                    and str(row.get("class", "")).startswith("SteinbergWindowClass")
                    and str(row.get("title", "")).startswith("Cubase")
                    and not row.get("likely_modal")]
        if name:
            # Split only once. "Else - A" must not satisfy a request for "A".
            projects = [row for row in projects if row["title"].partition(" - ")[2] == name]
        elif self.multiple_projects:
            return None
        if len(projects) != 1:
            return None
        win = projects[0]
        return win if win.get("visible") and win.get("enabled") is not False else None

    def before_window(self, view):
        self._yield()
        with view.mailbox.session() as session:
            session.bound_project16()

    def activated(self, lane, handle, reply):
        if isinstance(reply, dict):
            if (reply.get("ok") is not True or reply.get("effect_verified") is False
                    or reply.get("active_after", handle) != handle):
                raise BridgeError("The project window did not become active. No locator or zoom command sent.")
            if "active_after" in reply:
                self.window = lane, handle

    def check_window(self):
        if self.window:
            lane, handle = self.window
            state = lane.call("ui_active_window")
            if state.get("ok") is not True or state.get("active_window") != handle:
                self._yield("active_window_changed")

    def preflight(self, session, checkpoint, *, zoom=False, full=False):
        # Ladder invokes this *after* preparing the command but before staging it. Do not open
        # a nested mailbox or re-read the grid, tempo map, arrangement or window inventory here.
        def check():
            self._yield()
            self.check_window()
            if full:
                from .host16_reads import observe_project
                if observe_project(session.real, session.only).id != self.turn.project_id:
                    self._yield("project_changed")
            else:
                current = session.ladder.read_transport()
                self._yield(_drift(self.expected, current))
                self.expected = current
        return MixerPreflight(checkpoint, check)

    def _locate(self, view, step, checkpoint, **args):
        self.target = self.original if step == "restore_locators" else None
        try:
            self._yield()
            reply = view.transport_control("set_locators", checkpoint=checkpoint, **args)
        except (BridgeError, ValueError) as exc:
            reply = _failure(exc)
        if not isinstance(reply, dict):
            reply = {"error": "Missing locator receipt.", "result_unknown": True}
        self.steps[step] = reply
        self.unknown = host16_outcomes.uncertain(reply) or self.turn.uncertain_write is not None
        status = reply.get("status")
        if reply.get("deferred_by_user_activity") is True:
            self.handoff = "user_activity"
        if self.unknown or self.handoff or status not in ("applied", "unchanged"):
            self.issue = step
            return False
        before, after = reply.get("before"), reply.get("after")
        if (reply.get("action") != "set_locators" or reply.get("project_id") != self.turn.project_id
                or reply.get("effect_verified") is not True or reply.get("error")
                or _pair(before) is None or _pair(after) is None
                or self.target is not None and _pair(after) != self.target
                or status == "unchanged" and _pair(before) != _pair(after)):
            self.unknown, self.issue = True, step
            return False
        if step == "set_locators":
            self.original = _pair(before)
            self.changed = self.original != _pair(after)
        if reason := _drift(self.expected, before):
            self.handoff, self.issue = reason, step
            return False
        steady = ("playing", "recording", "cycle_enabled", "punch_linked_to_cycle")
        if any(before.get(key) != after.get(key) for key in steady):
            self.handoff, self.issue = "transport_changed", step
            return False
        self.expected = after
        return True

    def zoom(self, view, requested, restore, checkpoint):
        # Keep the same bound project and ladder. Each native preflight observes the live project afresh.
        with view.mailbox.session() as session:
            session.bound_project16()
            self.session = session
            try:
                return self._zoom(view, requested, restore, checkpoint)
            finally:
                self.session = None

    def _zoom(self, view, requested, restore, checkpoint):
        restored = None
        if requested:
            if not self._locate(view, "set_locators", checkpoint, left=requested[0], right=requested[1]):
                return {}, False if restore and (self.unknown or self.changed) else None
        # The project window was already activated. Never activate it again after a locator edit.
        name = "to_locators" if requested else "full"
        try:
            self._yield()
            reply = self.session.call(f"zoom_view:{name}", writes=True,
                                      checkpoint=self.preflight(self.session, checkpoint, zoom=True, full=not requested))
        except (BridgeError, ValueError) as exc:
            reply = _failure(exc)
        if not isinstance(reply, dict):
            reply = {"error": "Missing zoom receipt.", "result_unknown": True}
        self.steps["zoom_view"] = reply
        self.unknown = (host16_outcomes.uncertain(reply) or self.turn.uncertain_write is not None
                        or reply.get("target", name) != name or reply.get("operation", "zoom_view") != "zoom_view")
        self.capture = (not self.unknown and not self.handoff and reply.get("ok") is True
                        and reply.get("dispatched") is True and reply.get("settled", True) is True)
        if not self.capture:
            self.issue = "zoom_view"
        if restore and self.changed:
            restored = False
            if self.capture or (reply.get("dispatched") is False and reply.get("project_untouched_by_this_request") is True
                                and not self.unknown and not self.handoff):
                restored = self._locate(view, "restore_locators", checkpoint,
                                        left_seconds=self.original[0], right_seconds=self.original[1])
                self.capture = self.capture and restored
        return reply, restored

    def result(self, timeline, window):
        body = {"status": "applied", "project_id": self.turn.project_id, "project_timeline": timeline,
                "window_view": window, "view_receipts": self.steps}
        if not self.issue:
            range_ok = window.get("visible_range_verified")
            if self.capture and self.steps.get("zoom_view", {}).get("verified") is not True:
                body.update(outcome="command_dispatched", zoom_effect_verified=False,
                            visible_range_verified=bool(range_ok) if range_ok is not None else False,
                            note="Cubase accepted the zoom command. Zoom history did not change. The view may already match.")
            elif range_ok is True:
                body.update(outcome="range_verified", visible_range_verified=True)
            elif range_ok is False:
                loc_clause = (" (original locators restored)" if window.get("locators_restored") is True else "")
                body.update(outcome="zoom_only_unverified_range", visible_range_verified=False,
                            note=f"Zoom command ran and changed zoom history{loc_clause}, "
                                 "but visible ruler bar numbers could not be read from the capture.")
            return body
        failed = self.steps[self.issue]
        partial = self.changed or window["zoom_dispatched"] or window["lower_zone_toggled"]
        body.update(status="incomplete" if partial or self.unknown else "refused", failed_step=self.issue,
                    error=failed.get("error") or self.handoff or f"{self.issue} could not be verified.",
                    automatic_retry_allowed=False)
        if self.handoff:
            body.update(deferred_by_user_activity=True, collaboration=failed.get("collaboration") or
                        {"tool": "project_view_range", "reasons": [self.handoff]})
            if not partial and not self.unknown:
                body.update(status="not_run", outcome="not_submitted")
        if self.unknown:
            body.update(result_unknown=True, outcome="unknown")
        if partial or self.unknown:
            body["do_not_replay"] = True
        return body
