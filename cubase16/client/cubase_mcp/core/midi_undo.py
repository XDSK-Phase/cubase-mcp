"""Undo one finalized MIDI batch whose exact entry still tops Cubase history."""

from collections.abc import Callable
import re
import sqlite3
from typing import TYPE_CHECKING, Literal, TypedDict

from .mailbox import BridgeError, MailboxSession, NativeMailbox
from .history_entries import HistoryEntry, entry_from_reply, token
from .midi_values import read_event_payload
from .recovery import EDIT_CHANNELS, RETAIN_CHANNELS, RETAIN_EDIT, RETAIN_INSERT, classify_archived_result, classify_recorded_response

if TYPE_CHECKING:
    from .host import Project


class MidiUndoResult(TypedDict):
    status: Literal["applied", "unconfirmed"]
    request_id: str
    mutation_request_id: str
    restoration_verified: bool


_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_PATH = re.compile(r"[0-9]+(?:\.[0-9]+)*")


def _resolve(mailbox: NativeMailbox, request_id: str) -> tuple[HistoryEntry | None, str | None]:
    """Resolve a single native target or the old retained-batch contract. Never infer ownership from the top."""
    if not re.fullmatch(r"[1-9][0-9]{0,19}", request_id) or int(request_id) >= 2**64:
        return None, None
    index = getattr(mailbox, "history_index", None)
    row = index.lookup(request_id) if index else None
    if row is not None:
        return row, None
    # Older databases have the original request metadata and archive but no history_entries table.
    original, reply = mailbox.request_evidence(request_id)
    if original is None:
        return None, None
    req = original.request
    if req.publication == "not_published" or original.outcome in ("not_published", "refused"):
        return None, None
    if req.operation in (RETAIN_INSERT, RETAIN_EDIT, RETAIN_CHANNELS):
        # A companion retain can also be one of the aliases of a folded edit.
        edit_id = (original.expected or {}).get("mutation_request_id")
        row = index.lookup(edit_id) if edit_id and index else None
        if row and row.fold_id and row.project_id == f"{req.pid}.{req.thread}.{req.project_root}":
            return row, None
        return None, request_id
    if reply and reply.get("id") == req.request_id:
        row = entry_from_reply(f"{req.pid}.{req.thread}.{req.project_root}", reply,
                               expected_count=getattr(original, "expected_count", None))
        if row is not None:
            return row, None
    journal = getattr(mailbox, "journal", None)
    return None, journal.retain_for(request_id) if journal else None


def undo_registered(mailbox: NativeMailbox, session: MailboxSession, project: "Project",
                    request_id: str, checkpoint=None) -> dict:
    """D156 UI-thread compare-and-Undo. Never post Edit|Undo in response to a request ID."""
    from .history_entries import describe_top

    def refused(reason: str, error: str, current=None) -> dict:
        if current is None:
            current = session.call("inspect_project_history_tops")
        top = describe_top(session, current, "undo") if current.get("ok") is True else {}
        return {"status": "refused", "action": "undo", "scope": "midi_batch", "request_id": request_id,
                "reason": reason, "error": "Nothing was undone. " + error, "undo_called": False,
                "undo_entry": top.get("entry"), "step_label": top.get("step_label"), "step_was_ours": top.get("is_ours"),
                "current_top": top, "next_step": "Only to undo Cubase's current last step, use undo_edit(scope='project_undo')."}

    try:
        row, legacy = _resolve(mailbox, request_id)
    except (BridgeError, OSError, ValueError, sqlite3.Error):
        return refused("history_record_unavailable", "The original history record could not be read.")
    if legacy:
        # The original per-Part ownership code already sends a guarded Undo with an exact native label.
        result = dict(undo_midi_batch(mailbox, session, project, legacy, checkpoint))
        if legacy != request_id:
            result["request_id_mapped"] = {"given": request_id, "retain_request_id": legacy}
        return result
    if row is None or not token(row.entry):
        return refused("unknown_history_request", "No registered Cubase History entry for this request ID.")
    if row.project_id != project.id:
        return refused("different_project_session", "This edit belongs to a different Cubase process, thread or project.")
    if project.supports("step_project_history"):
        from .history_entries import step_project_history
        # The original edit and all retained aliases point at the same fold request.
        # Only the native registry can attest that a matching address still has that owner.
        result = step_project_history(session, project, "undo", checkpoint, expected=row.entry,
                                      owner=row.fold_id or row.request_id)
        result.update(scope="midi_batch", undo_request_id=result.pop("request_id"),
                      request_id=request_id, mutation_request_id=row.request_id,
                      undo_called=result.get("step_called"))
        if row.fold_id:
            result.update(fold_request_id=row.fold_id, folded_entries=row.fold_size)
        if result["status"] == "applied":
            result.update(undid_history_entry=row.entry, undo_steps=1)
        elif result["status"] == "refused":
            result.update(reason="native_guard_refused", current_top=result["before"].get("undo_top"),
                          next_step="Only to undo the current step instead, use undo_edit(scope='project_undo').")
        return result
    tops = session.call("inspect_project_history_tops")
    if (tops.get("ok") is not True or tops.get("root") != project.root
            or token(tops.get("undo_entry")) != row.entry or tops.get("inhibited_or_active_group") is True
            or (row.label and tops.get("undo_label") and row.label != tops["undo_label"])):
        return refused("not_current_undo_entry", "The matching entry is not the available Undo top.", tops)
    if not all(project.supports(op) for op in ("inspect_project_repeat_parts", "undo_observed_project_part_history")):
        return refused("guarded_undo_unavailable", "The bridge does not offer guarded project Undo.", tops)
    index = getattr(mailbox, "history_index", None)
    try:
        if index and index.superseded(row):
            return refused("history_address_reused", "A newer step owns that history address.", tops)
    except (OSError, ValueError, sqlite3.Error):
        return refused("history_record_unavailable", "The latest ownership record could not be checked.", tops)
    if not row.label:
        # D156 bridge-transaction.inc:1766-1803. A single hex entry (never a list) probes the live pin/label.
        # The native one-entry branch exits BEFORE finish(): it cannot issue a history command or fold anything.
        if not project.supports("fold_history_entries"):
            return refused("native_owner_unavailable", "No live native owner check for this entry.", tops)
        probe = session.call(f"fold_history_entries:entries={row.entry}", writes=False, defer=False)
        if not (probe.get("ok") is True and probe.get("folded") is False
                and probe.get("history_command_called") is False and token(probe.get("resulting_entry")) == row.entry
                and type(probe.get("entries_before")) is int and probe["entries_before"] > 0
                and probe.get("entries_after") == probe["entries_before"]):
            return refused("native_owner_unavailable", "Cubase did not confirm the registered History owner.")
    before = session.call(f"inspect_project_repeat_parts:{project.wire}")
    frame = before.get("frame") if isinstance(before.get("frame"), dict) else {}
    count = frame.get("part_count")
    if (any(before.get(flag) is not True for flag in ("ok", "read_only", "history_known", "history_snapshot_unchanged",
            "active_root_unchanged", "complete_native_Part_payload_snapshot_unchanged"))
            or before.get("history_inhibited_or_active_group") is True
            or token(before.get("undo_entry_token")) != row.entry or not token(before.get("history_token"))
            or not token(before.get("Part_frame_fingerprint")) or frame.get("complete") is not True):
        return refused("history_or_project_changed", "The native history or Part snapshot is no longer stable.")
    # D156 project-repeat-qualified-history.inc:5,13-17. Never truncate or silently switch to a focus-based command.
    if type(count) is not int or not 1 <= count <= 64:
        return refused("guarded_undo_unavailable", "This bridge's guarded Undo accepts 1–64 MIDI Parts.", tops)
    wire = (f"undo_observed_project_part_history:{project.wire}:expected_history={before['history_token']}"
            f":expected_entry={row.entry}:expected_frame={before['Part_frame_fingerprint']}:expected_part_count={count}")
    if row.label:
        if not re.fullmatch(r"[ -~]{1,191}", row.label):
            return refused("guarded_label_unavailable", "This bridge cannot compare the recorded label.", tops)
        wire += f":expected_label_hex={row.label.encode('ascii').hex()}"
    reply = session.call(wire, writes=True, checkpoint=checkpoint)
    if (reply.get("Undo_called") is not True and reply.get("ok") is False
            and (reply.get("Undo_called") is False or str(reply.get("error")).endswith("_no_Undo"))):
        return refused("native_guard_refused", str(reply["error"]))
    result = {"scope": "midi_batch", "action": "undo", "request_id": request_id,
              "undo_request_id": str(reply["id"]), "mutation_request_id": row.request_id,
              "step_label": row.label, "step_was_ours": True, "via": "undo_observed_project_part_history"}
    if row.retain_id and row.retain_id != request_id:
        result["request_id_mapped"] = {"given": request_id, "retain_request_id": row.retain_id}
    if row.fold_id:
        result.update(fold_request_id=row.fold_id, folded_entries=row.fold_size)
    if (all(reply.get(flag) is True for flag in ("ok", "Undo_called", "native_Undo_result", "observed_entry_state2",
             "active_root_unchanged", "native_redo_is_observed_entry"))
            and (not row.label or reply.get("undo_label_verified") is True)):
        return {**result, "status": "applied", "undid_history_entry": row.entry, "undo_steps": 1}
    return {**result, "status": "unconfirmed", "error": reply.get("error") or "Undo transition unconfirmed.",
            "result_unknown": True, "automatic_retry_allowed": False}


def _expected_restoration(expected: dict, original: dict) -> dict:
    if expected["kind"] == "note_insert":
        return {note["event_id"]: None for note in original["musical_observation"]["events"]}
    if expected["kind"] == "note_values":
        return {row["id"]: {"kind": 1, "note_pitch": row["before"][0],
                            "note_velocity_projection": row["before"][1]} for row in expected["changes"]}
    if expected["kind"] == "midi_event_channels":
        return {row["id"]: {"kind": row["kind"], "channel_zero_based": row["before"]}
                for row in expected["changes"]}
    return {row["id"]: {"kind": 2, "CC_number": row["controller"],
                        "channel_zero_based": row["channel"], "CC_value_integer_projection": row["before"]}
            for row in expected["changes"]}


def _owners_match(owner: dict, root: str, prefix: str, pid: int, request_id: str) -> bool:
    label = owner.get("label")
    return (owner.get("project_root") == root
            and all(isinstance(owner.get(field), str) and _HANDLE.fullmatch(owner[field])
                    for field in ("history", "entry"))
            and isinstance(label, str)
            and re.fullmatch(rf"{re.escape(prefix)} {pid} {request_id} [1-9][0-9]*", label) is not None)


def undo_midi_batch(mailbox: NativeMailbox, session: MailboxSession, project: "Project",
                   retain_request_id: str, checkpoint: Callable[[], None] | None = None) -> MidiUndoResult:
    from .host import Part

    finalized, retained = mailbox.request_evidence(retain_request_id)
    if finalized is not None and finalized.item_index is not None:
        # Pass 4: the write and its retain ran in ONE transaction (one History entry, no per-batch owner label).
        raise BridgeError(f"This MIDI batch ran inside transaction {retain_request_id} as one Cubase History entry; "
                          "undo it with undo_edit (Cubase's own Undo of that entry).")
    if finalized is None or finalized.request.operation not in (RETAIN_INSERT, RETAIN_EDIT, RETAIN_CHANNELS) or retained is None:
        raise BridgeError("Provide the retain_request_id of a finalized MIDI batch with a native ownership record.")
    if (classify_archived_result(finalized.request, retained) != "finalized"
            or (finalized.request.pid, finalized.request.thread, finalized.request.project_root)
            != (project.pid, project.thread, project.root)):
        raise BridgeError("This MIDI batch was not finalized in the current project session.")
    mutation_id = (finalized.expected or {}).get("mutation_request_id")
    owner = retained.get("undo_owner")
    prefix = ("Codex existing Part insert" if finalized.request.operation == RETAIN_INSERT
              else "Codex native-planned Note batch")
    if (not isinstance(mutation_id, str) or not isinstance(owner, dict)
            or not _owners_match(owner, project.root, prefix, project.pid, mutation_id)):
        raise BridgeError("Cubase did not provide an exact native history owner for this MIDI batch.")

    original, response = mailbox.request_evidence(mutation_id)
    if (original is None or response is None or original.expected is None
            or (finalized.request.operation == RETAIN_CHANNELS) != (original.request.operation == EDIT_CHANNELS)
            or (original.request.pid, original.request.thread, original.request.project_root, original.request.part_id)
            != (project.pid, project.thread, project.root, finalized.request.part_id)
            or classify_recorded_response(original.request, original.expected, response) != "applied"):
        raise BridgeError("The original MIDI change has no verified effect record to restore.")
    expected = _expected_restoration(original.expected, response)

    history = session.call(f"inspect_project_repeat_parts:{project.wire}")
    frame = history.get("frame")
    if (any(history.get(flag) is not True for flag in (
            "ok", "read_only", "history_known", "history_snapshot_unchanged", "active_root_unchanged",
            "complete_native_Part_payload_snapshot_unchanged"))
            or history.get("history_token") != owner["history"] or history.get("undo_entry_token") != owner["entry"]
            or not isinstance(frame, dict) or frame.get("complete") is not True):
        raise BridgeError("This MIDI batch is no longer the current verified Undo entry. Cubase history was left intact.")
    parts, fingerprint = frame.get("parts"), history.get("Part_frame_fingerprint")
    if (not isinstance(parts, list) or len(parts) != frame.get("part_count") or not parts
            or not isinstance(fingerprint, str) or not re.fullmatch(r"[0-9a-f]{1,16}", fingerprint)):
        raise BridgeError("Cubase could not verify the current MIDI frame for Undo.")
    target = next((row for row in parts if isinstance(row, dict)
                   and row.get("part_id") == original.request.part_id), None)
    path = target.get("part_path") if target else None
    if not isinstance(path, str) or not _PATH.fullmatch(path):
        raise BridgeError("The original MIDI part no longer has a verified identity.")

    wire = (f"undo_observed_project_part_history:{project.wire}:expected_history={owner['history']}"
            f":expected_entry={owner['entry']}:expected_frame={fingerprint}:expected_part_count={len(parts)}"
            f":expected_label_hex={owner['label'].encode('ascii').hex()}")
    reply = session.call(wire, writes=True, checkpoint=checkpoint)
    if reply.get("Undo_called") is not True:
        raise BridgeError(reply.get("error") or "Cubase did not execute this Undo.", request_id=reply.get("id"))
    result: MidiUndoResult = {"status": "unconfirmed", "request_id": str(reply["id"]),
                              "mutation_request_id": mutation_id, "restoration_verified": False}
    if any(reply.get(flag) is not True for flag in (
            "ok", "undo_label_verified", "native_Undo_result", "observed_entry_state2",
            "active_root_unchanged", "native_redo_is_observed_entry")):
        return result
    part = Part({"event_ref": original.request.part_id, "event_path": [int(i) for i in path.split(".")]}, project)
    try:
        observed = read_event_payload(session, part)["payload"]["events"]
    except BridgeError:
        return result
    by_id = {row.get("event_id"): row for row in observed}
    if len(by_id) == len(observed) and all(
        key not in by_id if fields is None else key in by_id and
        all(type(by_id[key].get(field)) is int and by_id[key][field] == value for field, value in fields.items())
        for key, fields in expected.items()
    ):
        result.update(status="applied", restoration_verified=True)
    return result
