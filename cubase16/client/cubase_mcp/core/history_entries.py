"""Attribution of native project History entries. This index never performs an Undo."""
from __future__ import annotations

from dataclasses import replace
import re
import sqlite3

from .request_journal import HistoryEntry, RequestJournal


def token(value) -> str | None:
    if isinstance(value, str) and re.fullmatch(r"[0-9a-fA-F]{1,16}", value) and int(value, 16):
        return value.lower()
    return None


def describe_top(session, reply: dict, side: str) -> dict:
    key, label = token(reply.get(side + "_entry")), reply.get(side + "_label")
    if type(reply.get(side + "_registered")) is bool:
        # The upgraded bridge distinguishes a live pin or label from an address reused by Cubase.
        owner = reply.get(side + "_owner_request_id")
        registered = bool(key and reply[side + "_registered"] and owner)
        return {"entry": key, "step_label": label, "registered": registered,
                "is_ours": True if registered else None,
                "owner_request_id": str(owner) if registered else None}
    project = getattr(session, "history_project_id", None)
    index = getattr(session, "history_index", None)
    if index and project and reply.get("root") == project.split(".")[-1]:
        return index.describe(project, key, label)
    return {"entry": key, "step_label": label, "is_ours": None, "registered": False}


def entry_from_reply(project_id: str, reply: dict, *, expected_count: int | None = None) -> HistoryEntry | None:
    rid = reply.get("id")
    if type(rid) is not int or not 0 < rid < 2**64:
        return None
    pid, thread, root = project_id.split(".")
    if (any(type(reply.get(k)) is not int for k in ("pid", "thread"))
            or (reply.get("pid"), reply.get("thread")) != (int(pid), int(thread))
            or any(reply.get(k) not in (None, root) for k in ("project_root_token", "expected_root", "active_root"))
            or reply.get("host_fault") or reply.get("rolled_back") is True):
        return None
    if (expected_count is not None or reply.get("transaction") is True or reply.get("apply_to_set") is True
            or "history_entry" in reply and reply.get("state") is not None):
        from .transaction import transaction_envelope_issue
        if reply.get("host_fault") is not None or transaction_envelope_issue(reply, expected_count):
            return None
        if reply.get("state") != "committed" or type(reply.get("undo_entries")) is not int or reply["undo_entries"] != 1:
            return None
        entry, label = token(reply.get("history_entry")), reply.get("history_label")
    elif reply.get("ok") is True and reply.get("fold_entry_registered") is True:
        entry, label = token(reply.get("fold_entry")), reply.get("fold_label")
    else:
        return None
    if entry:
        return HistoryEntry(str(rid), project_id, entry, label if isinstance(label, str) else None)
    return None


class HistoryIndex:
    """One mailbox's in-process index, with durable aliases when the caller supplied a journal."""

    def __init__(self, journal: RequestJournal | None):
        self.journal = journal
        self._entries: dict[str, HistoryEntry] = {}
        self._tops: dict[tuple[str, str], HistoryEntry] = {}

    def _remember(self, rows: list[HistoryEntry], scope) -> None:
        for row in rows:
            old = self._entries.get(row.request_id)
            if old and self._tops.get((old.project_id, old.entry)) == old:
                self._tops.pop((old.project_id, old.entry), None)
            self._entries[row.request_id] = row
            if row.retain_id:
                self._entries[row.retain_id] = row
            self._tops[row.project_id, row.entry] = row
        if rows and self.journal is not None:
            try:
                self.journal.record_history(rows)
            except (OSError, ValueError, sqlite3.Error, MemoryError) as exc:
                # The native edit already took effect. Never turn a storage fault into an invitation to replay it.
                if scope is not None:
                    scope.history_warning = (f"History index not saved ({type(exc).__name__}). Keep the edit. "
                                             "Undo by ID may be unavailable after restarting this client.")

    def observe(self, project_id: str, reply: dict, scope, *, expected_count: int | None = None) -> None:
        if row := entry_from_reply(project_id, reply, expected_count=expected_count):
            self._remember([row], scope)

    def _local_owner(self, row: HistoryEntry) -> bool:
        # No extra journal reads on the hot path. All aliases of a still-live fold
        # share its owner. A later registration supersedes the old owner as a unit.
        top = self._tops.get((row.project_id,row.entry))
        return top is not None and (row.fold_id or row.request_id) == (top.fold_id or top.request_id)

    def retain(self, edit_id: str, kept: dict, scope) -> None:
        """Only called for a confirmed matching retain from the same MIDI adapter."""
        row = self._entries.get(edit_id)
        rid = kept.get("id")
        if (row and self._local_owner(row) and kept.get("ok") is True
                and type(rid) is int and 0 < rid < 2**64
                and row.project_id.startswith(f"{kept.get('pid')}.{kept.get('thread')}.")):
            self._remember([replace(row, retain_id=str(rid))], scope)

    def fold(self, request_ids: list[str], reply: dict, scope) -> None:
        label = reply.get("label")
        entry = token(reply.get("resulting_entry"))
        if entry is None or type(reply.get("id")) is not int:
            return
        rows = []
        for request_id in request_ids:
            row = self._entries.get(request_id)
            if (row and self._local_owner(row) and row.project_id.startswith(f"{reply.get('pid')}.{reply.get('thread')}.")
                    and row.entry in scope.entries):
                rows.append(replace(row, entry=entry, label=label if isinstance(label, str) else None,
                                    fold_id=str(reply["id"]), fold_size=len(scope.entries)))
        self._remember(rows, scope)

    def local_fold_project(self, aliases, entry, owner, size):
        """Project of one still-registered fold in this client, or None."""
        project = None
        for key in aliases:
            row = self._entries.get(key)
            if (not row or row.request_id != key or row.entry != entry or row.fold_id != owner
                    or row.fold_size != size or not self._local_owner(row)
                    or project is not None and row.project_id != project):
                return None
            project = row.project_id
        return project

    def lookup(self, request_id: str) -> HistoryEntry | None:
        row = self._entries.get(request_id)
        if row is None and self.journal:
            row = self.journal.history_for(request_id)
        return row

    def request_info(self, request_id: str, attached: str | None) -> dict | None:
        """Return history evidence even for the native MIDI editor, which uses no legacy requests row."""
        row = self.lookup(request_id)
        if row is None:
            row = next((r for r in self._tops.values() if r.fold_id == request_id), None)
            if row is None and self.journal:
                row = self.journal.history_fold(request_id)
        if not row or attached and attached != row.project_id or not token(row.entry):
            return None
        out = {"entry": row.entry, "project_id": row.project_id, "owner_request_id": row.fold_id or row.request_id}
        if row.fold_id:
            out.update(fold_request_id=row.fold_id, folded_entries=row.fold_size)
        if row.fold_id != request_id:
            out["mutation_request_id"] = row.request_id
            if row.retain_id:
                out["retain_request_id"] = row.retain_id
        return out

    def latest(self, project_id: str, key: str) -> HistoryEntry | None:
        """Another stdio client may have registered a newer edit with this address in the meantime."""
        local = self._tops.get((project_id, key))
        stored = self.journal.history_top(project_id, key) if self.journal else None
        if not stored or not local:
            return stored or local
        return max((stored, local), key=lambda row: int(row.fold_id or row.request_id))

    def superseded(self, row: HistoryEntry) -> bool:
        latest = self.latest(row.project_id, row.entry)
        if latest is None:
            return False  # An older archive still needs independent live native proof.
        if row.fold_id or latest.fold_id:
            return row.fold_id != latest.fold_id
        return row.request_id != latest.request_id

    def describe(self, project_id: str, entry, label=None) -> dict:
        """A missing attribution is unknown. An unregistered edit could also be an older MCP write."""
        key = token(entry)
        try:
            row = self.latest(project_id, key) if key else None
        except (OSError, ValueError, sqlite3.Error):
            row = None
        ours = (row.label == label if row.label and label else True) if row else None
        return {"entry": key, "step_label": label or (row.label if row else None), "is_ours": ours,
                "registered": row is not None, "edit_request_id": row.request_id if ours else None}

def step_project_history(session, project, action, checkpoint=None, *, expected=None, owner=None) -> dict:
    """One native command, one observation of the actual step. Never queue an Edit menu command on failure."""
    if action not in ("undo", "redo") or expected is not None and not token(expected):
        raise ValueError("A valid history action and expected entry are required.")
    if owner is not None and (not expected or not re.fullmatch("[1-9][0-9]{0,19}", str(owner))):
        raise ValueError("Invalid owner of the expected history entry.")
    command = (f"step_project_history:{project.wire}:action={action}:expected_entry={expected or '0'}"
               f":owner_request_id={owner or '0'}")
    reply = session.call(command, writes=True, checkpoint=checkpoint, defer=False)
    def snapshot(key):
        raw = reply.get(key)
        if not isinstance(raw, dict) or raw.get("root") != project.root:
            return {}
        undo, redo = describe_top(session, raw, "undo"), describe_top(session, raw, "redo")
        return {"undo_available": bool(undo["entry"]), "redo_available": bool(redo["entry"]),
                "inhibited_or_active_group": bool(raw.get("inhibited_or_active_group")),
                "undo_top": undo, "redo_top": redo}
    before, after = snapshot("before"), snapshot("after")
    step = before.get(action + "_top", {})
    out = {"action": action, "via": "step_project_history", "before": before, "after": after,
           "request_id": str(reply.get("id", "")), "step_entry": step.get("entry"),
           "step_label": step.get("step_label"), "step_was_ours": step.get("is_ours"),
           "owner_request_id": step.get("owner_request_id"), "step_called": reply.get("step_called")}
    if reply.get("ok") is False and reply.get("step_called") is False:
        return {**out, "status": "refused", "after": before, "written": False,
                "error": reply.get("error") or "History command not submitted."}
    other = "redo_top" if action == "undo" else "undo_top"
    if (reply.get("ok") is True and reply.get("action") == action and reply.get("step_called") is True
            and reply.get("step_result") is True and step.get("entry") and after
            and (expected is None or step["entry"] == expected)
            and (owner is None or step.get("owner_request_id") == str(owner))
            and before[other]["entry"] != step["entry"] == after[other]["entry"]
            and step["entry"] != after[action + "_top"]["entry"]):
        return {**out, "status": "applied"}
    return {**out, "status": "unconfirmed", "result_unknown": True, "automatic_retry_allowed": False,
            "error": reply.get("error") or "Could not verify the exact native history transition."}


def current_position(history: dict, tops: dict | None) -> dict:
    """Only a live owner and entry match can identify the current Undo or Redo, not a cached label."""
    out = {"position": "unavailable", "state_summary": "insufficient_live_evidence",
           "undoable_now": None, "redoable_now": None,
           "note": "This edit was recorded in history, but current live Undo/Redo stack tops could not be verified. Do not replay."}
    if not tops or tops.get("ok") is not True or not all(tops.get(k) for k in ("pid", "thread", "root")):
        return out
    if history["project_id"] != f"{tops['pid']}.{tops['thread']}.{tops['root']}":
        return dict(position="different_project_session", state_summary="recorded_on_other_project",
                    undoable_now=False, redoable_now=False,
                    note="This recorded entry belongs to a different project or Cubase session.")
    if not all(side + "_entry" in tops for side in ("undo", "redo")):
        return out
    matches = []
    for side in ("undo", "redo"):
        if token(tops.get(side + "_entry")) == history["entry"]:
            if (tops.get(side + "_registered") is True
                    and str(tops.get(side + "_owner_request_id")) == history["owner_request_id"]):
                matches.append(side)
            elif type(tops.get(side + "_registered")) is not bool:
                return dict(position="unverified_owner", state_summary="recorded_owner_unverified",
                            undoable_now=None, redoable_now=None,
                            note="The recorded entry address matches the current stack top, but live bridge ownership "
                                 "was not verified (insufficient evidence). Check project state; do not replay.")
    if len(matches) > 1:
        return out
    side = matches[0] if matches else None
    free = tops.get("inhibited_or_active_group") is False
    details = {}
    usage = tops.get(side + "_registration") if side else None
    if side == "undo":
        details["state_summary"] = "undoable_now" if free else "at_undo_top_blocked"
    elif side == "redo":
        details["state_summary"] = "undone_redoable_now" if free else "undone_at_redo_top_blocked"
        details["note"] = "This edit has already been undone and sits at the top of the Redo stack."
    else:
        details["state_summary"] = "recorded_not_at_top"
        details["note"] = "This edit was recorded earlier, but a newer entry now sits at the Undo/Redo top."
    if usage in ("consumed", "dedicated", "registered"):
        details["registration"] = usage
        if usage == "consumed":
            details["request_undo_available"] = False
            details["note"] = ("This request was already used. The position describes Cubase history only. "
                               "Use project_undo or project_redo only if you intend to change its current top.")
        elif usage == "dedicated" and side == "undo":
            details["note"] = "Use the undo scope returned by the original operation."
    return dict(**details, position=side or "not_at_top", undoable_now=free and side == "undo",
                redoable_now=free and side == "redo", inhibited_or_active_group=tops.get("inhibited_or_active_group"))


def observe_request_position(mailbox, status: dict) -> None:
    """One optional read on explicit project_history(id). Preserve offline evidence while the host is busy."""
    from time import monotonic
    from .mailbox import BridgeError
    history = status.get("history")
    if not history:
        return
    tops = None
    try:
        with mailbox.session(blocking=False) as session:
            session.probe_deadline = monotonic() + min(1.5, session.timeout)
            tops = session.call("inspect_project_history_tops", defer=False)
    except (BridgeError, OSError, MemoryError):
        pass
    history.update(current_position(history, tops))
