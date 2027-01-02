"""Cubase 16: the audio event operations of the 15 tool code (geometry, gain / mute, fades, crossfade, duplicate, split,
delete, WAV import) and their receipts.

`AudioLane` hangs on the Session16 of ONE audio tool call and stands between the 15 adapters and the 16 bridge:
  * reads: the project tree and the event rows are read once per call. Later reads of the same call are answered from
    those rows, which every verified edit updates with the bridge's own `after`;
  * writes: exactly one request per edit; a list of events goes in the bridge's own list form, as one edit. The reply is
    judged once: applied, no change, refused before writing, or unknown. An unknown result is never repeated, undone or built upon: it is raised as such and the call stops;
  * receipts: a verified edit is retained as on 15. A receipt that stays open is reported with the exact existing
    command that settles it, for the operator to choose (cubase_command, category "MCP Receipt").
What the bridge does not serve is refused with the bridge's own reason, before the project is read.

Units: event geometry and positions are project seconds, musical positions are ticks of the meter grid, and the
`native_*_raw` members and sample counts stay what they are; nothing here converts one into another.
"""
from __future__ import annotations

from dataclasses import dataclass
import re

from . import host16_contract as C, host16_outcomes as O, transaction as txn
from .mailbox import BridgeError, ModalDialogUp

TOOLS = frozenset({"audio_event_read", "audio_event_edit", "audio_events_delete", "audio_import"})
TREE = "inspect_project_track_tree"
GEOMETRY = "inspect_audio_event_geometry"
SOURCES = "inspect_audio_event_source_files"
PROPERTIES = "inspect_audio_event_properties"
FADES = "inspect_audio_event_fades"
IMPORT = "import_wav_to_track_headless"
READS = frozenset({GEOMETRY, SOURCES, PROPERTIES, FADES})
FEATURE_TOKENS = frozenset({"audio_duplicate_batch_v2", "audio_import_track_ref"})
MUTE_SCOPE = "audio_event_only"
_HANDLE = re.compile(r"[1-9a-f][0-9a-f]{0,15}")
_TOKEN64 = re.compile(r"[0-9a-f]{64}")
_BOUNDS_PAGE = 128
MAX_ITEMS, MAX_BYTES = 128, 8192 - 1            # one list request: events, and bytes of the command line
CURVE_OWNER_REFUSALS = ('source_audio_duplicate_volume_curve_owner_unverified', 'source_audio_split_volume_curve_owner_unverified')
MODEL_REFUSALS = ("source_audio_duplicate_requires_exact_owned_empty_volume_curve_model",
                  "source_audio_split_requires_exact_owned_empty_volume_curve_model")
# The whole request was refused because an event changed since it was read; such a reply names no event reliably.
STALE = re.compile(r"token_changed|^stale_or_unqualified|precommit_guard_failed|changed_before|changed_or_busy")
# The bridge read the effect back and keeps no receipt, but the new history entry is not provably its own.
_APPLIED_UNOWNED = ("applied_history_entry_not_shown_as_bridge_entry", "merged_into_previous_bridge_entry")


@dataclass(frozen=True)
class Edit:
    """One edit operation of the 15 grammar with its receipt operations."""
    label: str                 # what audio_event_edit / audio_events_delete / audio_import call it
    request_field: str         # the reply member that names the edit
    retain: str
    undo: str
    acknowledge: str | None = None


EDITS = {
    "edit_audio_event_geometry": Edit("move / trim", "geometry_request_id", "retain_audio_event_geometry_owned",
                                      "undo_audio_event_geometry",
                                      "acknowledge_unverified_audio_event_geometry"),    # 16 only; offered when listed
    "edit_audio_event_properties": Edit("set_properties", "audio_properties_request_id", "retain_audio_event_properties",
                                        "undo_audio_event_properties", "acknowledge_unverified_audio_event_properties"),
    "edit_audio_event_fades": Edit("set_fades", "audio_fades_request_id", "retain_audio_event_fades",
                                   "undo_audio_event_fades", "acknowledge_unverified_audio_event_fades"),
    "create_crossfade": Edit("crossfade", "audio_crossfade_request_id", "retain_crossfade", "undo_crossfade",
                             "acknowledge_unverified_crossfade"),
    "duplicate_audio_event": Edit("duplicate", "audio_duplicate_request_id", "retain_duplicate_audio_event",
                                  "undo_duplicate_audio_event", "acknowledge_unverified_audio_event_duplicate"),
    "split_audio_event": Edit("split", "audio_split_request_id", "retain_split_audio_event", "undo_split_audio_event",
                              "acknowledge_unverified_audio_event_split"),
    "delete_audio_events": Edit("delete", "audio_delete_request_id", "retain_deleted_audio_events",
                                "undo_deleted_audio_events", "acknowledge_unverified_audio_event_delete"),
    IMPORT: Edit("import", "receipt_id", "retain_wav_import", "undo_wav_import", "reconcile_wav_import"),
}
INSPECTIONS = {
    "edit_audio_event_geometry": "inspect_audio_event_geometry_receipt",
    "edit_audio_event_properties": "inspect_audio_event_properties_receipt",
    "delete_audio_events": "inspect_deleted_audio_events_receipt",
    "duplicate_audio_event": "inspect_duplicate_audio_event_receipt",
    "split_audio_event": "inspect_split_audio_event_receipt",
    "edit_audio_event_fades": "inspect_audio_event_fades_receipt",
    "create_crossfade": "inspect_crossfade_receipt",
}
RETAINS = {e.retain: op for op, e in EDITS.items()} | {"retain_audio_event_geometry": "edit_audio_event_geometry"}
UNDOS = {e.undo: op for op, e in EDITS.items()}
ACKS = {e.acknowledge: op for op, e in EDITS.items() if e.acknowledge}
UNFADE = "remove_crossfade"
SAMPLER296 = "create_sampler_track_from_audio_event"
REPLACE_CLIP = "replace_audio_clip"
OPS = READS | set(EDITS) | set(RETAINS) | set(UNDOS) | set(ACKS) | {UNFADE, SAMPLER296, REPLACE_CLIP}
# A reply that speaks about the project or the bridge, not about one event: the other events would get the same answer.
_CALL_WIDE = re.compile(r"(?i)active_(root|project)|expected_(pid|root)|matching_PID|receipts?_required|pending|history")
READABLE = "arrangement_read and audio_event_read do work on 16."


# ------------------------------------------------------------------------------------------------ availability
def features(only) -> dict:
    chain = only.status.get("read_chain")
    out = chain.get("audio_event_features") if isinstance(chain, dict) else None
    return out if isinstance(out, dict) else {}


def refusal_of(table: dict, only, op: str) -> tuple[str, str | None] | None:
    """(reason, what resolves it) when the bridge's own table refuses `op`; None when it serves it."""
    rows = [r for r in table.get("operation_levels") or () if isinstance(r, dict) and r.get("operation") == op]
    named = next((r for r in table.get("refused_operations") or ()
                  if isinstance(r, dict) and r.get("operation") == op), None)
    if op in (UNFADE, SAMPLER296, REPLACE_CLIP):
        # Never rely on a name-only 15 capability, mixed protocol rows or a
        # refusal shadowed by a row. available_now may still be false before W11.
        if named is not None:
            return str(named.get("reason") or "refused by the bridge"), C.resolver_of(named)
        if (len(rows) != 1 or rows[0].get("form") is not None or rows[0].get("switch") != "set_write_level"
                or type(rows[0].get("level")) is not int or rows[0]["level"] != 11):
            return f"{op} requires its dedicated W11 operation on this Cubase 16 bridge", None
    if any(not r.get("refused") for r in rows):
        return None
    if named is not None or rows:
        reason = (named or {}).get("reason") or next((r["refused"] for r in rows if isinstance(r.get("refused"), str)), None)
        return str(reason or "refused by the bridge"), C.resolver_of(named or {}) or C.resolver_of(rows[0] if rows else {})
    if op in only.enabled:
        return None
    for tool in ("audio_event_edit", "audio_events_delete", "audio_import"):
        need, reason, _ = C.NO_ROUTE[tool]
        if need == op:
            return f"{op}: {reason}", None
    return f"{op} is not listed by this bridge build", None


def serves(session, op: str) -> bool:
    return refusal_of(session.ladder.table().raw, session.only, op) is None


def works_now(session) -> str:
    """What the operator can still do, from the same table."""
    served = [e.label for op, e in EDITS.items() if op != IMPORT and serves(session, op)]
    if serves(session, UNFADE):
        served.append(UNFADE)
    if serves(session, SAMPLER296):
        served.append("create_sampler_track")
    if serves(session, REPLACE_CLIP):
        served.append("replace_clip")
    return READABLE + (f" Audio edits this bridge serves now: {', '.join(served)}." if served else
                       " This edit is done by hand there.")


def require(session, what: str, *ops: str) -> None:
    """Before anything is read or written: the bridge's own reason for the first operation it does not serve."""
    for op in ops:
        hit = refusal_of(session.ladder.table().raw, session.only, op)
        if hit is not None:
            raise session.refused(op, session.ladder.refuse(what, hit[0], resolver=hit[1], extra=works_now(session)), True)


def capabilities(session) -> set[str]:
    """What the 15 adapters may ask for (project.supports) in an audio tool call."""
    listed = session.only.status.get("capabilities")
    listed = {c for c in listed if isinstance(c, str)} if isinstance(listed, list) else set()
    served = {op for op in OPS if serves(session, op)}
    caps = served | (FEATURE_TOKENS & (listed | set(session.only.enabled)))
    if IMPORT in served and session.only.status.get("wav_import_wide_v1") is True:
        caps.add("wav_import_wide_v1")
    if IMPORT in served and session.only.status.get("audio_import_track_ref") is True:
        caps.add("audio_import_track_ref")
    return caps


# ------------------------------------------------------------------------------------------------ one tool call
class AudioLane:
    def __init__(self, session) -> None:
        self.s = session
        self.rows: dict[str, dict] = {}      # event ref -> the newest row of it this call has seen
        self._tree: dict | None = None
        self._complete = False               # the bridge gave the rows of every audio event itself
        self._unserved: dict[str, BridgeError] = {}
        self._settled: set[str] = set()      # request ids whose receipt the bridge released by itself
        self.notes: dict[str, dict] = {}     # request id -> history facts the 15 result has no member for
        self.part_sibling_changes: dict[str, bool | None] = {}
        self.direct_properties310 = 0      # one audio session, active only after all direct pages are ready
        self.applied = 0                     # verified edits of this call
        self.halt: str | None = None         # why no further item of a list can work
        self._last_id = 0
        self._moved = False                  # events may have changed places: paths are read again before the next use
        self._ready: set[str] = set()        # operations whose level this call has already raised
        self.from_rows = True                # False: properties are asked from the bridge (audio_event_read)

    # ---- sending
    def send(self, command: str, *, writes=False, checkpoint=None) -> dict:
        s, op = self.s, command.partition(":")[0]
        if writes:
            s.turn.check_write()
        try:
            # The level is asked for once per operation and call. If the bridge drops it meanwhile, it refuses the request
            # before it runs, and Ladder.send raises that level then.
            if writes and op in (IMPORT, EDITS[IMPORT].retain, EDITS[IMPORT].acknowledge, UNFADE, SAMPLER296):
                if op not in self._ready:
                    s.ladder.stand_ready(op)
                reply = s.ladder.send(command, writes=True, checkpoint=checkpoint, allow_raise=False)
            else:
                run = s.ladder.send if op in self._ready else s.ladder.run
                reply = run(command, writes=writes, checkpoint=checkpoint)
        except BridgeError as exc:
            if exc.outcome == "not_submitted":
                s.refused(op, exc, writes)
            if writes:
                self.halt = str(exc)
            raise
        except ModalDialogUp as exc:
            self.halt = str(exc)
            raise
        except ValueError as exc:            # PreWriteRefusal: the mailbox words a refused first write itself
            reply = getattr(exc, "reply", None)
            if not isinstance(reply, dict):
                raise
            if not C.executed(reply) and reply.get("error") != "host_busy" and C.cause_of(reply) is None:
                if writes and op in EDITS:
                    self._earlier(reply)
                raise
        self._last_id = reply.get("id") or self._last_id
        self._ready.add(op)
        if writes and op in EDITS:
            self._earlier(reply)
        if reply.get("error") == "host_busy" and not C.executed(reply):
            from .host16_ladder import busy
            exc = s.refused(op, busy(reply, s.only), writes)
            self.halt = str(exc) if writes else self.halt
            raise exc
        if writes and _about_one_event(reply):
            exc = s.refused(op, BridgeError(event_refusal(s, op, reply, _targets(op, command)), outcome="not_submitted",
                                            request_id=reply.get("id")), writes)
            exc.reply = reply
            raise exc
        if C.cause_of(reply) is not None and not _names_itself_by_token(reply):
            exc = s.refused(op, s.ladder.refuse_reply(f"{s.turn.tool} ({op})", reply, extra=works_now(s)), writes)
            self.halt = str(exc) if writes else self.halt
            raise exc
        return reply

    def _earlier(self, reply: dict) -> None:
        """Discover a prior audio edit on explicit pre-submit refusal. Never settle it here."""
        if (self.applied or self.s.turn.pending_receipt is not None or C.executed(reply)
                or O.uncertain(reply) or reply.get("receipt_id") is not None
                or reply.get("error") not in ("previous_Audio_geometry_receipt_pending",
                                              "settle_existing_WAV_import_receipt_first")
                or reply.get("ok") is not False or reply.get("submitted") is not False):
            return
        from . import host16_audio_recovery as recovery
        self.halt = "the receipt of an earlier edit is still open"
        try:
            evidence = recovery.inspect(self.s)
        except (BridgeError, ValueError):
            return  # unavailable or contradictory evidence confers no handle
        if (reply["error"] == "settle_existing_WAV_import_receipt_first"
                and evidence.get("scope") != "wav_import"):
            return
        if evidence["status"] == "another_project":
            pending = {"receipt_project_root": evidence["receipt_project_root"],
                       "note": "An earlier edit belongs to another open project. No action was sent."}
        elif evidence["status"] == "receipt_open" and evidence["pending_receipt"]["blocks_new_edits"]:
            pending = dict(evidence["pending_receipt"])
            pending["earlier_edit_outcome"] = pending.pop("edit_outcome")
            pending["note"] = "This call did not submit an edit. " + pending["note"]
        else:
            return
        self.s.turn.pending_receipt = {**pending, "earlier_edit": True}

    def call(self, op: str, command: str, writes: bool, checkpoint) -> dict:
        if op == TREE:
            return self.tree()
        if op == REPLACE_CLIP:
            if not writes:
                raise BridgeError(f"{op} requires a write call.", outcome="not_submitted")
            # A single immediate host command carries its own history entry.
            return self.s.native(command, writes=True, checkpoint=checkpoint)
        if op in (UNFADE, SAMPLER296):
            # Immediate native history command, not a create/retain pair.
            # No recovery write, receipt, fallback, implicit selection or retry.
            if not writes:
                raise BridgeError(f"{op} requires a write call.", outcome="not_submitted")
            try:
                answer = self.send(command, writes=True, checkpoint=checkpoint)
            except BridgeError as exc:
                if exc.outcome != "not_submitted":
                    self.s.turn.hold(op, {"id": exc.request_id, "error": str(exc), "result_unknown": True})
                raise
            attempted = C.executed(answer)
            if (O.uncertain(answer) or attempted and (answer.get("submitted") is not True or
                    answer.get("write_attempted") is not True or type(answer.get("submit_count")) is not int or
                    answer.get("submit_count") != 1)):
                self.s.turn.hold(op, answer)
                answer = dict(answer, result_unknown=True, effect_verified=False)
            elif attempted:
                self.s.turn.mutated = True
            return answer
        if op in EDITS:
            return self.edit(op, command, checkpoint)
        if op in RETAINS:
            return self.retain(op, command)
        if op in UNDOS or op in ACKS and op != "reconcile_wav_import":
            # The 15 adapters undo or acknowledge an unverified edit on their own. Here that is the operator's choice.
            raise BridgeError(f"{op} is not sent automatically on Cubase 16.", outcome="not_submitted")
        if op == "reconcile_wav_import":
            return self.reconcile(command)
        return self.read(op, command)

    # ---- reads
    def tree(self) -> dict:
        if self._tree is None or self._moved:
            self._moved = False
            reply = self.s.tree()
            self._tree = {**reply, "nodes": [dict(n) for n in reply.get("nodes") or [] if isinstance(n, dict)]}
        return self._tree

    def nodes(self) -> list[dict]:
        return [n for n in self.tree()["nodes"] if (n.get("typed_content_identity") or {}).get("kind") == "audio_event"
                and isinstance(n.get("event_ref"), str) and isinstance(n.get("event_path"), list)]

    def repath(self) -> None:
        """Events of a track changed places: read the tree again for the paths. The rows keep their tokens, which name
        an event's own content; the bridge checks each one before it writes."""
        self._tree = None
        for node in self.nodes():
            row = self.rows.get(node["event_ref"])
            if row is not None:
                row["event_path"] = list(node["event_path"])

    def path(self, ref: str) -> list[int]:
        if self._moved:
            self.repath()
        return list(self.rows[ref]["event_path"])

    def _part_properties(self) -> None:
        if not getattr(self.s,"only",None) or features(self.s.only).get("part_child_properties") is not True:
            raise BridgeError("Audio Part children are read-only on this Cubase 16 bridge. "
                              "Use audio_event_read with the full child ID.", outcome="not_submitted")

    def _property_page(self, command, refs, *, page, checkpoint=None, direct=False):
        from ..adapters.audio_event_ops import _property_identity
        if not direct:
            self._part_properties()
        self._read_level()
        reply = self.send(command, checkpoint=checkpoint)
        rows = reply.get("items") if page else [reply.get("properties")]
        if (reply.get("ok") is not True or reply.get("read_only") is not True
                or reply.get("two_complete_snapshots_stable") is not True or reply.get("history_unchanged") is not True
                or reply.get("active_root") != self.s.project.root
                or not isinstance(rows, list) or len(rows) != len(refs)
                or not all(_property_identity(ref, row) and row.get("event_id") == ref
                           and isinstance(row.get("state_token"), str) and _TOKEN64.fullmatch(row["state_token"])
                           and (not direct or
                                row.get("write_eligible") is True and row.get("complete_known_payload") is True
                                and type(row.get("gain_native_linear")) in (float, int)
                                and all(isinstance(row.get(k), str) and _HANDLE.fullmatch(row[k])
                                        for k in ("parent_event_ref", "source_clip")))
                           and type(row.get("muted")) is bool for ref, row in zip(refs, rows))):
            if direct:
                reason = reply.get("error") or "event identity or current values unavailable"
                raise BridgeError(f"Nothing was written. Cubase could not confirm the audio properties ({reason}). "
                                  "Use current event IDs from arrangement_read.", outcome="not_submitted",
                                  request_id=reply.get("id"))
            reason = reply.get("error") or "the Audio Part identity or state changed"
            raise BridgeError(f"Nothing was written. Cubase could not confirm the audio properties ({reason}). "
                              "Use the full child ID from arrangement_read.", outcome="not_submitted",
                              request_id=reply.get("id"))
        self.rows.update((ref, dict(row)) for ref, row in zip(refs, rows))
        return reply

    def prime_properties(self, refs, checkpoint=None, *, direct_limit=0):
        """One typed property read per page. Read every target before the first edit."""
        size = direct_limit or MAX_ITEMS
        selector = "compact=1:items=" if direct_limit else "items="
        for start in range(0, len(refs), size):
            page = refs[start:start + size]
            if checkpoint is not None:
                checkpoint()
            command = f"{PROPERTIES}:{self.s.project.wire}:{selector}" + ",".join(page)
            self._property_page(command, page, page=True, direct=bool(direct_limit))
        self.direct_properties310 = direct_limit

    def _property_evidence(self, command, refs, reply):
        from ..adapters.audio_event_ops import _property_identity
        from ..adapters.audio_plan import _event_gain_matches
        items = _field(command, "items")
        rows = reply.get("items") if items else [reply.get("after")]
        if (reply.get("effect_verified") is not True or not isinstance(rows, list) or len(rows) != len(refs)):
            return False
        if items:
            asked = [item.split("@")[1:3] for item in items.split(",")]
        else:
            asked = [(_field(command, "gain_db"), _field(command, "muted"))]
        for ref, row, (gain, mute) in zip(refs, rows, asked):
            before = self.rows.get(ref, {})
            if isinstance(gain,str) and gain.startswith("s"):
                import math
                from .host16_audio import stretch_fields435
                number, sep, pitch = gain[1:].partition("p")
                if not isinstance(row,dict):
                    return False
                measured = stretch_fields435(row).get("stretch_factor")
                length = row.get("formal_length_seconds")
                if (not measured or not math.isclose(measured,float(number),rel_tol=1e-10,abs_tol=16*math.ulp(1.0))
                        or type(length) not in (float,int) or not math.isfinite(length) or length<=0):
                    return False
                gain = "p"+pitch if sep else "keep"
            if isinstance(gain,str) and gain.startswith("p"):
                import math
                measured=row.get("pitch_factor") if isinstance(row,dict) else None
                if type(measured) not in (float,int) or not math.isfinite(measured) or measured<=0:
                    return False
                wanted=float(gain[1:])
                if (row.get("pitch_source") not in ("event", "event_default") or
                    (row.get("pitch_source")=="event_default" and measured!=1) or
                    abs(1200*(math.log2(measured)-math.log2(wanted)))>1.0):
                    return False
                gain="keep"
            if (not _property_identity(ref, row) or row.get("event_id") != ref
                    or not isinstance(row.get("state_token"), str) or not _TOKEN64.fullmatch(row["state_token"])
                    or row.get("verified_part_children") != before.get("verified_part_children")
                    or row.get("source_clip") != before.get("source_clip")
                    or (self.direct_properties310 and row.get("parent_event_ref") != before.get("parent_event_ref"))
                    or type(row.get("muted")) is not bool or row["muted"] is not (
                        before.get("muted") if mute == "keep" else mute == "1")
                    or (gain == "keep" and row.get("gain_native_linear") != before.get("gain_native_linear"))
                    or (gain != "keep" and not _event_gain_matches(row, float(gain)))):
                return False
        return True

    def read(self, op: str, command: str) -> dict:
        if op == PROPERTIES and ":part_id=" in command:
            ref = f"{_field(command, 'part_id')}.{_field(command, 'event_id')}"
            return self._property_page(command, [ref], page=False)
        if op == PROPERTIES and any("." in (_field(command,k) or "") for k in ("event_id","peers")):
            raise BridgeError("Use the full audio_part_events child ID with set_properties.", outcome="not_submitted")
        if op == GEOMETRY and ":event_id=" in command and ":event_path=" in command:
            ref = _field(command, "event_id")
            if not self.has(ref):
                self.prime([ref])
            return self._frame(ref)
        if op == PROPERTIES and self.from_rows and self.has(ref := _field(command, "event_id")):
            return self._token_row(ref)
        if op in self._unserved:
            raise self._unserved[op]
        try:
            return self.send(command)
        except BridgeError as exc:
            if exc.outcome == "not_submitted" and "not_available_on_build" in str(exc):
                self._unserved[op] = exc     # one named answer per call is enough
                if op == PROPERTIES and self.from_rows:
                    ref = _field(command, "event_id")
                    self.prime([ref])        # the edit itself only needs the event's token
                    return self._token_row(ref)
            raise

    def _token_row(self, ref: str) -> dict:
        row = self.rows[ref]
        return {"id": self._last_id, "ok": True, "read_only": True, "properties": {
            "event_ref": ref, "state_token": row["state_token"],
            **({"muted": row["muted"]} if type(row.get("muted")) is bool else {})}}

    def has(self, ref) -> bool:
        token = (self.rows.get(ref) or {}).get("state_token")
        return isinstance(token, str) and _TOKEN64.fullmatch(token) is not None

    def _frame(self, ref: str) -> dict:
        """The 15 geometry reply from this call's rows. `all_Audio_events` holds every event of the tracks in question;
        one whose times were not read has none, and the 15 code then checks it for a crossfade itself."""
        rows = list(self.rows.values())
        return {"id": self._last_id, "ok": True, "read_only": True, "two_complete_snapshots_stable": True,
                "event": self.rows[ref], "all_Audio_events": rows, "observed_Audio_events": len(rows)}

    def prime(self, refs, *, peers=True, checkpoint=None) -> None:
        """The rows (with edit tokens) of these events: one read when the bridge returns every audio event with it, else
        pages on a scoped token bridge, else one read per event. `peers`: also the times of the other events on their tracks, in pages."""
        nodes = {n["event_ref"]: n for n in self.nodes()}
        refs = list(dict.fromkeys(refs))
        for r in refs:
            if not self.has(r) and r not in nodes:
                raise BridgeError(f"Audio event {r!r} is not in the project any more. Refresh arrangement_read.",
                                  outcome="not_submitted")
        missing = [nodes[r] for r in refs if not self.has(r)]
        caps = features(self.s.only)
        if len(missing) > 1 and caps.get("bounds_write_token") is True and caps.get("write_token") is True:
            wanted = {n["event_ref"] for n in missing}
            if peers and not self._complete:
                tracks = {tuple(nodes[r]["event_path"][:-1]) for r in refs if r in nodes}
                missing = [n for r, n in nodes.items() if r in wanted or (
                    tuple(n["event_path"][:-1]) in tracks and r not in self.rows)]
            self._token_pages(missing, checkpoint, wanted)
        else:
            for n in missing:
                if not self.has(n["event_ref"]):
                    if checkpoint is not None:
                        checkpoint()
                    self._single(n)
        if peers and not self._complete:
            tracks = {tuple(nodes[r]["event_path"][:-1]) for r in refs if r in nodes}
            self._pages([n for n in nodes.values() if tuple(n["event_path"][:-1]) in tracks
                         and "project_start_seconds" not in self.rows.get(n["event_ref"], {})], checkpoint)

    def _read_level(self) -> None:
        """Seconds and edit tokens are read through getters that the bridge calls from this level on."""
        level = features(self.s.only).get("formal_read_level")
        if type(level) is int and level > 0 and GEOMETRY not in self._ready and features(self.s.only).get("write_token"):
            self.s.ladder.ensure(level)

    def _single(self, node: dict) -> None:
        ref, path = node["event_ref"], node["event_path"]
        op = GEOMETRY
        self._read_level()
        reply = self.send(f"{op}:{self.s.project.wire}:event_path={'.'.join(map(str, path))}:event_id={ref}")
        row = reply.get("event")
        stable = reply.get("two_complete_snapshots_stable") is True or reply.get("two_scoped_snapshots_stable") is True
        if (reply.get("ok") is not True or not stable or not isinstance(row, dict) or row.get("event_id") != ref
                or row.get("event_path", path) != path):
            raise BridgeError(f"Cubase could not verify audio event {ref!r} ({reply.get('error') or 'unstable read'}). "
                              "Nothing was written. Refresh arrangement_read.", outcome="not_submitted",
                              request_id=reply.get("id"))
        if self.s.turn.tool == "audio_event_read" and (
                reply.get("active_root") != self.s.project.root or reply.get("read_only") is not True
                or reply.get("target_path_relocated_by_identity") is not False
                or reply.get("native_mutation_calls") != 0 or reply.get("serialization_called") is not False
                or reply.get("history_unchanged") is not True
                or row.get("event_ref") != ref or row.get("parent_event_ref") != node.get("parent_event_ref")
                or row.get("clip_identity_verified") is False):
            raise BridgeError("Audio geometry, track ownership or history changed. No source path was read.",
                              outcome="not_submitted", request_id=reply.get("id"))
        token = row.get("state_token")
        if not isinstance(token, str) or not _TOKEN64.fullmatch(token):
            why = (row.get("state_token_unavailable") or reply.get("state_token_unavailable")
                   or reply.get("write_token_unavailable") or C.NO_ROUTE["audio_event_edit"][1])
            raise self.s.refused(op, self.s.ladder.refuse(f"{self.s.turn.tool} (edit token of the event)", str(why),
                                                          resolver=C.resolver_of(reply), extra=READABLE), True)
        everything = reply.get("all_Audio_events")
        if isinstance(everything, list) and all(isinstance(r, dict) and isinstance(r.get("event_id"), str)
                                                for r in everything):
            self._complete = True
            for r in everything:
                self.rows[r["event_id"]] = dict(r)
        self.rows[ref] = {"event_path": list(path), **row}

    def fill_display_names(self, target, nodes, checkpoint=None):
        """Complete all missing peers before resolving a name, never a project ID."""
        if (not isinstance(target, str) or not target or target == "@selected"
                or target.startswith(self.s.project.id + ".")):
            return
        from .host16_reads import _PART_ID, is_audio_child_id
        if _PART_ID.fullmatch(target) or is_audio_child_id(target):
            return
        missing = [n for n in nodes if not (isinstance(n.get("name"), str) and n["name"])
                   and not n.get("_display_read459")]
        if not missing:
            return
        caps = features(self.s.only)
        if caps.get("clip_frame_v1") is not True:
            return
        self._token_pages(missing, checkpoint, (), display=True)

    def _token_pages(self, nodes: list[dict], checkpoint, wanted, *, display=False) -> None:
        """Only when the build includes CAS tokens in bounds. Never infer write access from a read.
        Do not mix a partial page with single reads, or reuse rows after a stopped read.
        Each eventual mutation still carries the matching per-event state token.
        """
        import math
        if display:
            # Reuse this session's observed read level and the same formal
            # clip-frame projection as arrangement_read. No write tokens.
            level = features(self.s.only).get("formal_read_level")
            if type(level) is int and level > 0:
                ladder = self.s.ladder
                ladder.ensure(level, _just_read=ladder.table())
                if (ladder.table().level_for(GEOMETRY) or 0) <= level:
                    self._ready.add(GEOMETRY)
        else:
            self._read_level()
        suffix = ":clip_frame=1" if display else ""
        anchor = None
        base = f"{GEOMETRY}:{self.s.project.wire}:bounds="
        pending = {}
        at = 0
        while at < len(nodes):
            keys = []
            expected = {}
            size = len(base) + len(suffix)
            while at < len(nodes) and len(keys) < _BOUNDS_PAGE:
                n = nodes[at]
                ref, path, parent = n["event_ref"], n["event_path"], n.get("parent_event_ref")
                if (not isinstance(parent, str) or not parent or not path
                        or any(type(p) is not int or p < 0 for p in path)
                        or not re.fullmatch(r"[0-9a-fA-F]+", ref)
                        or not re.fullmatch(r"[0-9a-fA-F]+", parent)):
                    raise BridgeError("Incomplete audio event identity. Refresh arrangement_read.", outcome="not_submitted")
                key = f"{'.'.join(map(str, path))}@{parent}@{ref}"
                size += len(key) + bool(keys)
                if size + 23 >= 8191:  # request id, delimiter and line ending
                    break
                expected[ref] = (path, parent)
                keys.append(key)
                at += 1
            if not keys:
                raise BridgeError("The audio event identity does not fit in the host request.", outcome="not_submitted")
            if checkpoint is not None:
                checkpoint()
            reply = self.send(base + ",".join(keys) + suffix)
            def stale(why):
                raise BridgeError(f"Cubase could not verify the selected audio events ({why}). "
                                  "Refresh arrangement_read.", outcome="not_submitted", request_id=reply.get("id"))
            rows = reply.get("requested_events")
            if (reply.get("ok") is not True or reply.get("read_only") is not True
                    or reply.get("two_scoped_snapshots_stable") is not True
                    or reply.get("history_unchanged") is not True
                    or reply.get("active_root") != self.s.project.root or reply.get("projection") != "bounds"
                    or type(reply.get("native_mutation_calls")) is not int or reply["native_mutation_calls"] != 0
                    or type(reply.get("observed_Audio_events")) is not int or reply.get("error")
                    or not isinstance(rows, list) or len(rows) != len(keys)
                    or reply.get("observed_Audio_events") != len(keys)):
                stale(reply.get("error") or "incomplete bounds or different project")
            if display:
                from .host16_reads import _ok_reply
                stamp = reply.get("clip_frame_history"), reply.get("clip_frame_tree")
                if (not _ok_reply(reply, self.s.project) or reply.get("serialization_called") is not False
                        or reply.get("references_balanced") is not True
                        or any(not isinstance(k, str) or not re.fullmatch("[0-9a-f]{1,16}", k) for k in stamp)
                        or anchor is not None and stamp != anchor):
                    stale("audio display names changed during lookup")
                anchor = stamp
            for row in rows:
                ref = row.get("event_id") if type(row) is dict else None
                if type(ref) is not str or ref not in expected or row.get("event_ref") != ref:
                    stale("unknown or duplicate event")
                path, parent = expected.pop(ref)
                if (row.get("parent_event_ref") != parent or row.get("event_path") != path
                        or any(type(n) is not int for n in row["event_path"])):
                    stale("event moved")
                if display:
                    if (ref in pending or row.get("clip_frame_verified") is not True
                            or row.get("state_token_unavailable")):
                        stale("incomplete clip display identity, use the exact event ID")
                    pending[ref] = row.get("name")
                    continue
                if ref in wanted and (row.get("complete_known_payload") is not True or row.get("write_eligible") is not True
                        or row.get("geometry_read_eligible", True) is not True or row.get("state_token_unavailable")
                        or not isinstance(row.get("state_token"), str)
                        or not _TOKEN64.fullmatch(row["state_token"])):
                    stale(row.get("state_token_unavailable") or "event not editable")
                start, end = row.get("project_start_seconds"), row.get("project_end_seconds")
                if (type(start) not in (int, float) or type(end) not in (int, float)
                        or not math.isfinite(start) or not math.isfinite(end) or start > end):
                    stale("event time")
                # A peer supplies overlap bounds only. Its CAS token must never grant a write.
                pending[ref] = (dict(row) if ref in wanted else {
                    "event_id": ref, "event_path": path, "project_start_seconds": start, "project_end_seconds": end})
            if expected:
                stale("missing event")
        if display:
            # Only publish after every page agreed. Never let this read
            # authorize a write or bypass the normal target-token read.
            for node in nodes:
                name = pending[node["event_ref"]]
                node["_display_read459"] = True
                if isinstance(name, str) and name:
                    node.update(name=name, name_source="native_event_display")
            return
        self.rows.update(pending)

    def _pages(self, nodes: list[dict], checkpoint=None) -> None:
        """Read neighboring or newly created times without adopting any write token."""
        for n in nodes:
            self.rows.setdefault(n["event_ref"], {"event_id": n["event_ref"], "event_path": list(n["event_path"])})
        base = f"{GEOMETRY}:{self.s.project.wire}:bounds="
        at = 0
        while at < len(nodes):
            keys, asked, size = [], {}, len(base)
            while at < len(nodes) and len(keys) < _BOUNDS_PAGE:
                n = nodes[at]
                key = f"{'.'.join(map(str, n['event_path']))}@{n.get('parent_event_ref')}@{n['event_ref']}"
                size += len(key) + bool(keys)
                if size + 23 >= 8191:        # match the CAS page bound, including the request envelope
                    break
                asked[n["event_ref"]] = n["event_path"]
                keys.append(key)
                at += 1
            if not keys:
                return
            if checkpoint is not None:
                checkpoint()
            try:
                reply = self.send(base + ",".join(keys))
            except (BridgeError, ValueError):
                return
            got = reply.get("requested_events")
            if (reply.get("ok") is not True or reply.get("two_scoped_snapshots_stable") is not True
                    or reply.get("active_root", self.s.project.root) != self.s.project.root
                    or reply.get("projection", "bounds") != "bounds"
                    or reply.get("history_unchanged", True) is not True or reply.get("read_only", True) is not True
                    or not isinstance(got, list)):
                return
            for row in got:
                ref = row.get("event_id") if isinstance(row, dict) else None
                if type(ref) is str and ref in asked and asked.pop(ref) == row.get("event_path"):
                    self.rows[ref].update({k: row[k] for k in (
                        "project_start_seconds", "project_end_seconds") if k in row})

    def starts(self, refs) -> dict[str, float]:
        """An independent look at events this call made: their starts now, in project seconds."""
        self._tree = None
        wanted = set(refs)
        nodes = [n for n in self.nodes() if n["event_ref"] in wanted]
        for n in nodes:
            self.rows.pop(n["event_ref"], None)
        self._pages(nodes)
        return {r: float(self.rows[r]["project_start_seconds"]) for r in (n["event_ref"] for n in nodes)
                if type(self.rows[r].get("project_start_seconds")) in (int, float)}

    # ---- edits
    def edit(self, op: str, command: str, checkpoint) -> dict:
        e, turn = EDITS[op], self.s.turn
        refs = _targets(op, command)
        child_page = op == "edit_audio_event_properties" and any("." in (r or "") for r in refs)
        if child_page:
            self._part_properties()
        try:
            reply = self.send(command, writes=True, checkpoint=checkpoint)
        except BridgeError as exc:
            if exc.outcome != "not_submitted":
                turn.mutated = True
                turn.pending_receipt = lost(self, op, exc)
            raise
        except ValueError as exc:
            if isinstance(getattr(exc, "reply", None), dict) and ":items=" in command:
                return exc.reply             # the caller of a list decides what a refused item means for the others
            if self.applied:                 # keep what the call did so far: a refusal of one item is a row, not a raise
                raise BridgeError(str(exc), outcome="not_submitted", request_id=getattr(exc, "request_id", None)) from exc
            raise
        copies = reply.get("copies")
        if op == "duplicate_audio_event" and "carried" not in reply and isinstance(copies, list):
            reply = {**reply, "carried": [c.get("carried") for c in copies if isinstance(c, dict)]}
        verdict = judge(op, reply)
        if child_page and "part_sibling_payload_changed" in reply and type(reply.get("id")) is int:
            observed = reply["part_sibling_payload_changed"]
            self.part_sibling_changes[str(reply["id"])] = observed if type(observed) is bool else None
        # A submitted zero-effect is not an assertion that the target already
        # had these values. All actual no-op claims still need the complete rows.
        no_effect = (verdict == "unchanged" and reply.get("submitted") is True
                     and reply.get("zero_effect") is True and reply.get("effect_verified") is False
                     and reply.get("receipt_preserved") is False)
        direct_page = self.direct_properties310 and op == "edit_audio_event_properties" and ":items=" in command
        if ((child_page or direct_page) and verdict in ("applied", "applied_unowned", "unchanged")
                and not no_effect and not self._property_evidence(command, refs, reply)):
            if reply.get("submitted") is False:
                target = "audio event" if direct_page else "Audio Part"
                raise BridgeError(f"Cubase did not confirm the {target} target or its current values.",
                                  outcome="not_submitted", request_id=reply.get("id"))
            verdict = "unknown"
            reply = {**reply, "error": "inconsistent_direct_audio_property_readback" if direct_page else
                     "inconsistent_audio_part_property_readback"}
        if (verdict in ("applied", "applied_unowned") and op in ("edit_audio_event_fades", "split_audio_event")
                and ":items=" in command and not self._batch_evidence(op, command, refs, reply)):
            verdict = "unknown"
            reply = {**reply, "error": "inconsistent_audio_batch_readback"}
        rid = str(reply.get("id"))
        if verdict == "unchanged":
            if reply.get("submitted") is True:
                self.notes[rid] = {"cubase_made_no_change": True}
            return {**reply, "submitted": False, "cubase_made_no_change": True} if reply.get("submitted") else reply
        if verdict == "refused":
            if _CALL_WIDE.search(str(reply.get("error") or "")):
                self.halt = str(reply["error"])
            return reply
        if verdict == "unknown":
            turn.mutated = True
            turn.pending_receipt = open_receipt(self, op, reply)
            self.halt = f"{op} is unconfirmed"
            raise BridgeError(f"Cubase received this edit, but its result is not confirmed "
                              f"({reply.get('error') or 'no verified effect'}). Nothing was repeated or undone.",
                              outcome="unknown", request_id=reply.get("id"))
        turn.mutated = True
        self.applied += 1
        self._follow(op, refs, reply, command)
        if verdict == "applied_unowned":
            self._settled.add(rid)
            note = {"history_note": "Cubase applied this edit and the bridge verified it by reading it back. It could not "
                                    "identify the edit's own entry in Cubase's Edit History, so check the top entry "
                                    "(project_history) before you undo it."}
            if reply.get("disposition") == "merged_into_previous_bridge_entry":
                note = {"history_note": "Cubase merged this edit into the previous undo step. Undoing that step takes back both."}
            if txn.take_applied(reply):
                note = {"history_note": txn.TAKE_NOTE}
            for key in ("undo_route", "undo_warning", "top_entry_label"):
                if reply.get(key):
                    note[key] = reply[key]
            self.notes[rid] = note
            reply = {**reply, "ok": True, "error": None, "native_history_owned": True, "owned_entry": "1", e.request_field: reply.get("id")}
        if reply.get("merged_into_previous_entry") is True:
            self.notes.setdefault(rid, {})["merged_into_previous_undo_step"] = True
        return reply

    def _batch_evidence(self, op: str, command: str, refs: list[str], reply: dict) -> bool:
        """Check each identity before adopting a refreshed token or scheduling any child edit."""
        items = reply.get("items")
        if (not isinstance(items, list) or len(items) != len(refs) or not all(isinstance(x, dict) for x in items)
                or reply.get("receipt_preserved") is False and reply.get("native_history_owned") is True):
            return False
        def token(row):
            value = row.get("state_token")
            return isinstance(value, str) and bool(_TOKEN64.fullmatch(value))
        if op == "edit_audio_event_fades":
            return all(item.get("event_ref") == ref and token(item)
                       and item.get("crossfade_linked") is False for ref, item in zip(refs, items))
        # R25c names the old event and echoes the requested cut, plus two independent after-rows.
        # A changed half can have a different path index; never bind it by position alone.
        known = set(self.rows)
        for ref, item, wire in zip(refs, items, _field(command, "items").split(",")):
            after, cut = item.get("after"), item.get("cut_seconds")
            if (item.get("source_event_ref") != ref or type(cut) not in (float, int)
                    or cut != float(wire.split("@")[1]) or not isinstance(after, dict)):
                return False
            parent = self.rows.get(ref, {}).get("parent_event_ref")
            for side in ("left", "right"):
                target, row = item.get(side + "_event_ref"), after.get(side)
                if (not isinstance(target, str) or not _HANDLE.fullmatch(target) or target in known
                        or not isinstance(row, dict) or row.get("event_id") != target
                        or row.get("event_ref") != target or not token(row)
                        or (parent is not None and row.get("parent_event_ref") != parent)
                        or row.get("write_eligible") is not True or row.get("complete_known_payload") is not True):
                    return False
                path = row.get("event_path")
                if not isinstance(path, list) or not path or any(type(v) is not int or v < 0 for v in path):
                    return False
                known.add(target)
        return True


    def _follow(self, op: str, refs: list[str], reply: dict, command: str) -> None:
        """Take the bridge's own after-state into this call's rows and tree."""
        after = reply.get("after") if isinstance(reply.get("after"), dict) else {}
        # A bridge that finds events by identity reports it in every reply; the path is then only a hint.
        by_identity = type(reply.get("target_path_relocated_by_identity")) is bool
        if op == IMPORT:
            self._tree = None
        elif op == "delete_audio_events":
            self._drop(refs)
        elif op == "split_audio_event":
            items = reply.get("items") if ":items=" in command else [reply]
            for ref, item in zip(refs, items if isinstance(items, list) else ()):
                self._halves(ref, item if isinstance(item, dict) else {})
            self._drop([r for r in refs if r in self.rows])
            if reply.get("other_events_changed") not in (0, None):
                self._tree = None            # accompanying group changes invalidate our tree
        elif ":items=" in command and op != "duplicate_audio_event":
            items = reply.get("items") if isinstance(reply.get("items"), list) else []
            by_ref = {(r.get("after") or r).get("event_ref"): r.get("after") or r for r in items if isinstance(r, dict)}
            if op == "edit_audio_event_properties" and any("." in r for r in refs):
                by_ref = {r["event_id"]: r for r in items}
            for ref in refs:
                self._update(ref, by_ref.get(ref) or {})
            if op == "edit_audio_event_properties" and isinstance(reply.get("linked_peer_rows"), list):
                from ..adapters.audio_event_ops import _property_identity
                for peer in reply["linked_peer_rows"]:
                    ref = peer.get("event_ref") if isinstance(peer, dict) else None
                    if (isinstance(ref, str) and ref in self.rows and ref not in by_ref
                            and _property_identity(ref, peer) and peer.get("event_id") == ref
                            and _TOKEN64.fullmatch(str(peer.get("state_token")))):
                        self._update(ref, peer)
            self._moved = self._moved or op == "edit_audio_event_geometry" and not by_identity
        elif op in ("duplicate_audio_event", "create_crossfade"):
            if op == "create_crossfade":
                for ref in refs:             # both events changed: their tokens are old
                    self.rows.pop(ref, None)
            self._tree = None
        elif refs[0] in self.rows:
            path = self.rows[refs[0]].get("event_path")
            self._update(refs[0], after)
            if op == "edit_audio_event_geometry" and after.get("event_path") != path and not by_identity:
                self._moved = True

    def _halves(self, ref: str, item: dict) -> None:
        after = item.get("after") if isinstance(item.get("after"), dict) else {}
        pair = (after.get("left"), after.get("right"))
        old = next((n for n in self._tree["nodes"] if n.get("event_ref") == ref), None) if self._tree is not None else None
        self._drop([ref])
        if not all(isinstance(r, dict) and _HANDLE.fullmatch(str(r.get("event_id")))
                   and isinstance(r.get("event_path"), list) for r in pair):
            self._tree = None
            return
        for row in pair:
            self.rows[row["event_id"]] = dict(row)
            if old is not None:
                self._tree["nodes"].append({**old, "event_ref": row["event_id"], "event_path": list(row["event_path"]),
                                            "name": row.get("name", old.get("name"))})

    def _update(self, ref: str, after: dict) -> None:
        row = self.rows.get(ref)
        if row is None:
            return
        row.pop("state_token", None)
        if after.get("event_id", after.get("event_ref", ref)) == ref:
            row.update({k: v for k, v in after.items() if k in row or k in ("state_token", "muted", "event_path")})

    def _drop(self, refs) -> None:
        for ref in refs:
            self.rows.pop(ref, None)
        if self._tree is not None:
            self._tree["nodes"] = [n for n in self._tree["nodes"] if n.get("event_ref") not in refs]

    # ---- receipts of this call
    def retain(self, op: str, command: str) -> dict:
        edit_op = RETAINS[op]
        rid = _field(command, "receipt_id") or _field(command, "expected_request_id") or str(self._last_id)
        if rid in self._settled:
            return {"id": self._last_id, "ok": True, "receipt_released": True, "settled_by_the_bridge": True}
        try:
            reply = self.send(command, writes=True)
        except ModalDialogUp as exc:
            if edit_op not in (IMPORT, "edit_audio_event_properties"):
                raise
            from .cooperation import current as user_turn
            if turn := user_turn():
                turn.modal_handoff()
            reply = {"id": exc.request_id, "ok": False, "error": str(exc), "modal_dialog_open": True}
            if edit_op != IMPORT:
                self._unsettled(edit_op, command, rid, str(exc), reply)
                raise
        except (BridgeError, ValueError) as exc:
            self._unsettled(edit_op, command, rid, str(exc))
            raise exc if isinstance(exc, BridgeError) else BridgeError(str(exc), outcome="not_submitted") from exc
        if reply.get("ok") is not True or reply.get("receipt_released") is not True:
            self._unsettled(edit_op, command, rid, str(reply.get("error") or "receipt not released"), reply)
        elif rid and reply.get("id") is not None and str(reply["id"]) != str(rid):
            # rid resolves the explicit original edit before send() rotates _last_id.
            # HistoryIndex.retain also requires a known edit and the same host/thread.
            index = getattr(getattr(self.s,"real",None), "history_index", None)
            if index is not None:
                from .transaction import current
                index.retain(str(rid),reply,current())
        return reply

    def _unsettled(self, op: str, command: str, rid: str, why: str, reply: dict | None = None) -> None:
        self.halt = f"the receipt of the applied edit {rid} is still open"
        self.s.turn.pending_receipt = describe(self, op, rid, _field(command, "expected_entry"), "applied",
                                               reply or {"error": why},
                                               "The edit was applied and verified. Only its receipt is still open, which "
                                               "blocks further edits. Do not repeat the edit.")

    def reconcile(self, command: str) -> dict:
        """After a refused import with a receipt: the bridge releases it only when nothing had changed."""
        rid = _field(command, "receipt_id")
        try:
            reply = self.send(command, writes=True)
        except ModalDialogUp as exc:
            from .cooperation import current as user_turn
            if turn := user_turn():
                turn.modal_handoff()
            reply = {"id": exc.request_id, "ok": False, "error": str(exc), "modal_dialog_open": True}
        except (BridgeError, ValueError) as exc:
            self._open_import(rid, {"error": str(exc)})
            raise exc if isinstance(exc, BridgeError) else BridgeError(str(exc), outcome="not_submitted") from exc
        if reply.get("ok") is not True or reply.get("receipt_released") is not True:
            self._open_import(rid, reply)
        return reply

    def _open_import(self, rid, reply) -> None:
        self.halt = "the receipt of the refused import is still open"
        self.s.turn.pending_receipt = describe(self, IMPORT, rid, None, "not_submitted", reply,
                                               "The import was refused before it changed the project. Its receipt is "
                                               "still open and blocks further edits.")


def _field(command: str, name: str) -> str | None:
    m = re.search(rf":{name}=([^:]*)", command)
    return m[1] if m else None


def _targets(op: str, command: str) -> list[str]:
    items = _field(command, "items")
    if items:                                # <id>@... ; geometry: <path>@<id>@...
        return [i.split("@")[1 if op == "edit_audio_event_geometry" else 0] for i in items.split(",")]
    if op == "edit_audio_event_properties" and (part := _field(command, "part_id")):
        return [f"{part}.{_field(command, 'event_id')}"]
    if op == "delete_audio_events":
        return [item.partition(",")[0] for item in (_field(command, "targets") or "").split("|")]
    if op in ("create_crossfade", UNFADE):
        return [_field(command, "left_event_id"), _field(command, "right_event_id")]
    return [_field(command, "event_id")] if op != IMPORT else []


def failed_item(reply: dict, count: int) -> int | None:
    """Which item of a refused list the bridge names; None when the refusal is about the whole request."""
    at = reply.get("failed_item")
    error = str(reply.get("error") or "")
    # With `event_resolution` the 15 error name means "this event cannot be used", not "it changed since it was read".
    stale = STALE.search(error) and not reply.get("event_resolution")
    good = type(at) is int and 0 <= at < count and not stale and not _CALL_WIDE.search(error)
    return at if good and not C.executed(reply) else None


def _about_one_event(reply: dict) -> bool:
    if reply.get("ok") is True or C.executed(reply):
        return False
    return reply.get("error") in (MODEL_REFUSALS + CURVE_OWNER_REFUSALS) or failed_item(reply, MAX_ITEMS) is not None and C.cause_of(reply) is not None


def event_refusal(session, op: str, reply: dict, refs: list[str]) -> str:
    """The bridge's named refusal of one event, although it serves the operation for others."""
    error, ref, resolver = str(reply.get("error")), reply.get("failed_event_ref"), C.resolver_of(reply)
    ref = ref or (refs[0] if len(refs) == 1 else None)
    text = (f"Nothing was changed: the bridge refuses to {EDITS[op].label} "
            f"{f'audio event {session.project.id}.{ref}' if ref else 'this audio event'}: {error}"
            + (f" (what resolves it on the bridge side: {resolver})" if resolver else "") + ".")
    if error in CURVE_OWNER_REFUSALS:
        return text + " Cubase could not confirm which event and clip own this volume curve. Inspect the current event with audio_event_read."
    if error in MODEL_REFUSALS:
        copy = error == MODEL_REFUSALS[0]
        text += (f" The event has a volume curve object that is not proven empty. {'Copy' if copy else 'Split'} this event in "
                 f"Cubase by hand; events without such an object can be {'duplicated' if copy else 'split'} here.")
    return text


def _names_itself_by_token(reply: dict) -> bool:
    """A stale token is about this event now, not about what the build serves."""
    return "token" in str(reply.get("error")) and re.search(r"changed|stale|mismatch", str(reply.get("error"))) is not None


def judge(op: str, reply: dict) -> str:
    """applied | applied_unowned | unchanged | refused | unknown, from this one reply."""
    rid, field = reply.get("id"), EDITS[op].request_field
    if op == IMPORT:
        if O.uncertain(reply):
            return "unknown"
        receipt = reply.get("receipt_id")
        if (reply.get("ok") is True and reply.get("submitted") is True and reply.get("effect_verified") is True
                and not reply.get("error") and not reply.get("timeline_event_undone") and not reply.get("receipt_released")
                and reply.get("native_history_owned") is True and type(receipt) is int and 0 < receipt < 1 << 64):
            return "applied"
        if (reply.get("submitted") is False and reply.get("pool_attachment_attempted") is not True
                and not reply.get("project_audio_copy_created") and not reply.get("timeline_event_undone")
                and reply.get("ok") is not True and reply.get("effect_verified") is not True
                and (not C.executed(reply))):
            return "refused"
        return "unknown"
    if O.uncertain(reply) or txn.outcome_unknown(reply):
        return "unknown"
    if txn.take_applied(reply):
        return "applied_unowned"
    if (reply.get("zero_effect") is True and reply.get("effect_verified") is not True
            and reply.get("receipt_preserved") is not True):
        return "unchanged"
    if (reply.get("disposition") in _APPLIED_UNOWNED and reply.get("submitted") is True
            and reply.get("effect_verified") is True and reply.get("receipt_preserved") is False):
        return "applied_unowned"
    if reply.get("submitted") is False and (reply.get("error") == "no_change_requested"
                                            or reply.get("ok") is True and reply.get("changed") is False):
        return "unchanged"
    if reply.get("ok") is True and reply.get("submitted") is True and reply.get("effect_verified") is True:
        entry = reply.get("owned_entry")
        if (reply.get("native_history_owned") is True and isinstance(entry, str) and _HANDLE.fullmatch(entry)
                and type(reply.get(field)) is int and reply[field] == rid):
            return "applied"
        if reply.get("receipt_released_by_settle") is True:
            return "applied_unowned"
        return "unknown"
    if reply.get("ok") is not True and not C.executed(reply) and reply.get("receipt_preserved") is not True:
        return "refused"
    return "unknown"


# ------------------------------------------------------------------------------------------------ open receipts
# (project, operation, id) -> the bridge's entry name. In this process only; used once.
_OPEN: dict[str, dict] = {}


def _key(project_id: str, op: str, rid: str) -> str:
    return f"{project_id} {op} {rid}"


def _compact(reply: dict) -> dict:
    return {k: (f"{len(v)} rows" if isinstance(v, list) and len(v) > 16 else v) for k, v in reply.items()}


def lost(lane: AudioLane, op: str, exc: BridgeError) -> dict:
    return describe(lane, op, str(exc.request_id) if exc.request_id is not None else None, None, "unknown",
                    {"id": exc.request_id, "error": str(exc)},
                    "The bridge's answer to this edit was lost, so Cubase may or may not hold it. Read the event "
                    "(arrangement_read, audio_event_read) before you decide. Do not repeat the edit.")


def open_receipt(lane: AudioLane, op: str, reply: dict) -> dict:
    rid = reply.get(EDITS[op].request_field)
    entry = reply.get("owned_entry")
    return describe(lane, op, str(rid) if type(rid) is int and rid > 0 else None,
                    entry if isinstance(entry, str) and _HANDLE.fullmatch(entry) else None, "unknown", reply,
                    "Cubase received this edit and its result is not confirmed. Read the event before you decide. "
                    "Do not repeat the edit.")


def describe(lane: AudioLane, op: str, rid, entry, outcome: str, reply: dict, note: str) -> dict:
    """The open receipt with the exact commands that settle it, limited to the ones the bridge serves."""
    e, project = EDITS[op], lane.s.project
    data = {"operation": op, "project_id": project.id, "edit_outcome": outcome, "note": note,
            "native_reply": _compact(reply)}
    if reply.get("receipt_preserved") is False and op != IMPORT:
        data["note"] += " The bridge kept no receipt for it."
        return data
    if ((op in INSPECTIONS and serves(lane.s, INSPECTIONS[op]))
            or op == IMPORT and serves(lane.s, INSPECTIONS["edit_audio_event_geometry"])):
        data["inspect_open_receipt"] = {"tool": "cubase_command", "action": "list", "category": "MCP Receipt"}
    if rid is None or not re.fullmatch(r"[1-9][0-9]{0,19}", str(rid)):
        if "inspect_open_receipt" in data:
            data["note"] += " Inspect the open receipt before deciding. Its identity needs independent confirmation."
            return data
        data["note"] += (" The bridge gave no ID for it, so it cannot be settled here. If the next edit is refused "
                         "because a receipt is pending, Cubase has to be restarted (the user saves the project first).")
        return data
    data["receipt_id" if op == IMPORT else "mutation_request_id"] = str(rid)
    if op == IMPORT and outcome == "unknown" and "receipt_id" not in reply:
        data.pop("receipt_id")               # a lost import reply names no receipt
        data["request_id"] = str(rid)
        return data
    key = _key(project.id, op, str(rid))
    if op == IMPORT:
        from . import host16_audio_recovery
        host16_audio_recovery.remember(lane.s, key, entry, False)
    else:
        from . import host16_audio_recovery
        host16_audio_recovery.remember(lane.s, key, entry, "inspect_open_receipt" in data)
    choices = []
    if op == IMPORT or entry is not None:
        choices += [("keep_the_edit", e.retain)] if outcome == "applied" else []
        if outcome != "not_submitted" and not (op == IMPORT and outcome == "unknown" and reply.get("submitted") is False):
            choices.append(("undo_only_this_edit", e.undo))
    if e.acknowledge and (outcome != "applied" or op == IMPORT):
        choices.append(("release_if_acknowledged", e.acknowledge))
    return {**data, **_commands(lane.s, project.id, rid, choices)}


def _commands(session, project_id: str, rid, choices) -> dict:
    return {name: {"tool": "cubase_command", "action": "run", "category": "MCP Receipt",
                   "command": f"{wire_op} {project_id} {rid}"}
            for name, wire_op in choices if serves(session, wire_op)}


ACTIONS = {op: "retain" for op in RETAINS if op != "retain_audio_event_geometry"} | {op: "undo" for op in UNDOS} | {
    op: "acknowledge" for op in ACKS}


# The import lane repeats the facts of the import (`submitted`, ...) in every receipt reply, so only the name says that an
# undo was refused before Cubase was asked. Anything else counts as attempted.
_IMPORT_UNDO_NOT_TRIED = re.compile(r"exact_WAV_receipt_|WAV_receipt_not_in_its_original_|owned_WAV_history_current_event_")


def release(session, request, checkpoint=None) -> dict:
    from . import host16_audio_recovery
    return host16_audio_recovery.control(session, request, checkpoint)


def _legacy_release(session, request, checkpoint=None) -> dict:
    """One explicit settlement of one open receipt: sent once, bound to the project and to the edit's own id.
    An undo is tried once. When its result is unclear, the receipt stays known here so that the operator can still have it
    checked or released; the other two never edit the project, and a refused one leaves the receipt open."""
    op, project_id, rid = request
    project = session.project
    kind = ACTIONS[op]
    edit_op = {"retain": RETAINS, "undo": UNDOS, "acknowledge": ACKS}[kind][op]
    e, wav = EDITS[edit_op], edit_op == IMPORT
    if project.id != project_id:
        raise BridgeError("The pending receipt belongs to a different Cubase project. Nothing was released.",
                          outcome="not_submitted")
    key = _key(project_id, edit_op, rid)
    held = _OPEN.get(key)
    if held is None:
        raise BridgeError("No session-local receipt for this ID. No control was sent. "
                          "Use cubase_command(action='list', category='MCP Receipt') to check the native ledger.",
                          outcome="not_submitted")
    if held.get("undo_tried") and kind != "acknowledge":
        raise BridgeError("The undo of this edit was already sent once and its result is unknown. It is not sent again. "
                          "Look at the event in Cubase first.", outcome="not_submitted")
    if not serves(session, op):
        raise BridgeError(f"This Cubase 16 bridge does not serve {op}. Nothing was sent.", outcome="not_submitted")
    if wav:
        wire = f"{op}:{project.wire}:receipt_id={rid}"
    elif kind == "acknowledge":
        wire = f"{op}:{project.wire}:expected_request_id={rid}"
    elif held["entry"] is None:
        raise BridgeError("The bridge did not name the history entry of this edit, so it cannot be undone or kept by its "
                          "receipt. Nothing was sent.", outcome="not_submitted")
    else:
        wire = f"{op}:{project.wire}:expected_entry={held['entry']}:expected_request_id={rid}"

    def send(command, cp=None):
        try:
            if wav:
                session.ladder.stand_ready(command.partition(":")[0])
                return session.ladder.send(command, writes=True, checkpoint=cp, allow_raise=False)
            return session.ladder.run(command, writes=True, checkpoint=cp)
        except BridgeError as exc:
            if exc.outcome != "unknown":
                raise
            return {"id": exc.request_id, "ok": False, "result_unknown": True, "error": str(exc)}
        except ValueError as exc:
            reply = getattr(exc, "reply", None)
            if not isinstance(reply, dict):
                raise
            return reply
    with O.claim(_OPEN, key, held):
        reply = send(wire, checkpoint)
    error, unclear = str(reply.get("error") or ""), O.uncertain(reply)
    good = reply.get("ok") is True and not unclear
    released = good and reply.get("receipt_released") is True
    out = {"operation": op, "project_id": project_id, "receipt_id" if wav else "mutation_request_id": rid,
           "native_reply": _compact(reply)}
    more = []
    if kind == "undo":
        good = good and reply.get("timeline_event_undone" if wav else "whole_frame_restored") is True
        tried = not good and (unclear or (wav and "receipt_id" in reply and not _IMPORT_UNDO_NOT_TRIED.match(error))
                              or not wav and (C.executed(reply) or reply.get("ok") is True))
        out["status"] = "undone" if good else "incomplete" if tried else "refused"
        if good and not wav and reply.get("receipt_preserved") is True:
            # The undone edit still holds its receipt, which blocks the next edit: hand it back (no edit, no undo).
            kept = send(f"{e.retain}:{project.wire}:expected_entry={held['entry']}:expected_request_id={rid}")
            out["receipt_released"] = kept.get("ok") is True and kept.get("receipt_released") is True
            if not out["receipt_released"]:
                out["receipt_error"] = str(kept.get("error") or "receipt not released")
        if good and wav:
            out["note"] = "The event is off the timeline. The Pool clip and the WAV file stay."
        if tried:
            held["undo_tried"] = True
            more = [("release_if_acknowledged", e.acknowledge)] if e.acknowledge else []
        released = good
    elif wav and kind == "acknowledge" and good and reply.get("effect_verified") is True and not released:
        # reconcile_wav_import looked again and found the imported event: the receipt stays for the operator's choice
        out.update(status="receipt_open", edit_outcome="applied", note="The bridge now sees the imported event at its "
                   "place. Its receipt is still open and blocks further edits. Do not import the file again.")
        held["undo_tried"] = False
        more = [("keep_the_edit", e.retain), ("undo_only_this_edit", e.undo)]
    else:
        out["status"] = "receipt_released" if released else "incomplete" if unclear else "refused"
        if kind == "acknowledge" and released:
            out["edit_outcome"] = "unknown"  # releasing a receipt proves nothing about the edit
            if wav and reply.get("timeline_event_undone") is True:
                out["edit_outcome"] = "undone"
            elif wav and reply.get("recovery_kind") == "no_timeline_event_preserved_observed_pool_state":
                out.update(edit_outcome="not_applied", note="The bridge read the project: the import put no event on the "
                           "timeline. A Pool clip or a copied file may remain (pool_clip_state, dest_audio_path).")
    if released:
        O.retire(_OPEN, key)
        return out
    out["receipt_still_open"] = "unknown" if unclear else True
    if out["status"] in ("incomplete", "refused"):
        out["error"] = error or "Cubase did not confirm this step."
    if out["status"] == "incomplete":
        out["result_unknown"] = True
        if kind == "undo":
            out["do_not_replay"] = True
    return {**out, **_commands(session, project_id, rid, more)}


# ------------------------------------------------------------------------------------------------ reading one event
def _time_pitch424(row):
    from math import isfinite,log2
    from .host16_audio import pitch_fields407
    fields = pitch_fields407(row)
    gaps = row.get("_reported_gaps") or {}
    if "pitch_factor" in gaps or "pitch_source" in gaps:
        fields = {}
    def known(k):
        return k not in gaps and type(row.get(k)) in (float,int) and isfinite(row[k])
    if fields.get("pitch_factor"):
        fields["total_cents"] = 1200.0*log2(fields["pitch_factor"])
    for k in ("project_start_seconds","project_end_seconds","offset_seconds",
              "fade_in_seconds","fade_out_seconds","stretch_factor"):
        if known(k):
            if k == "stretch_factor" and row[k] <= 0:
                continue
            if k.startswith("fade_") and row[k] < 0:
                continue
            fields[k] = row[k]
        elif k in row and k in ("offset_seconds","fade_in_seconds","fade_out_seconds"):
            fields[k] = None
    if known("formal_length_seconds") and row["formal_length_seconds"] > 0:
        fields["duration_seconds"] = row["formal_length_seconds"]
    if "project_start_seconds" in fields and "project_end_seconds" in fields:
        duration=fields["project_end_seconds"]-fields["project_start_seconds"]
        if duration>0 and isfinite(duration):
            if fields.setdefault("duration_seconds", duration) != duration:
                fields["project_span_seconds"] = duration
    from .host16_audio import stretch_fields435
    fields.update(stretch_fields435(row))
    return fields


def event_detail(session, only, event: str) -> dict | None:
    """audio_event_read in the 15 shape. None when this bridge does not give edit tokens and formal seconds: the
    caller then keeps its present, partial answer."""
    if features(only).get("write_token") is not True or features(only).get("formal_seconds") is not True:
        return None
    from ..adapters.audio_event_ops import read_audio_event, read_audio_event_properties, read_audio_event_fades
    from ..facade import CubaseStudio, compact_position, format_tick_position
    from .host16_source_files import attach, capture
    from .host import active_project
    from .host16_session import Session16, Turn
    s = Session16(session, only, Turn("audio_event_read"))
    project = active_project(s)
    try:
        s.audio._read_level()
    except BridgeError as exc:
        if exc.outcome != "not_submitted":
            raise
        return None                          # the bridge does not open that read now: the present, partial answer
    nodes = s.audio.nodes()
    s.audio.fill_display_names(event, nodes)
    path, ref = CubaseStudio._match_audio_event(project, event, nodes)
    s.audio.from_rows = False
    # An explicit detail read needs one event. Peers are only needed to plan edits.
    s.audio.prime([ref], peers=False)
    out = dict(read_audio_event(s, project, path, ref, details=False))
    if not out.get("name") and not event.startswith(project.id + "."):
        node = next((n for n in nodes if n["event_ref"] == ref), {})
        if node.get("name_source") == "native_event_display" and node.get("name"):
            out.update(name=node["name"], name_source="native_event_display")
    out.pop("state_token", None)
    target = s.audio.rows[ref]
    from .host16_audio import pitch_fields407, stretch_fields435
    out.update(pitch_fields407(target))
    out.update(stretch_fields435(target))
    if values424 := _time_pitch424(target):
        out["time_pitch"] = values424
    source = capture(s.real, only, project, ref, path, target.get("source_clip"), ladder=s.ladder)
    attach(out, source)
    if source["status"] == "incomplete":
        # A stale target, a native refusal or an unknown read result ends this observation.
        out["remaining_details_skipped"] = "source_file_observation_incomplete"
        return {**out, "host": only.label}
    for name, operation, reader in (("properties", PROPERTIES, read_audio_event_properties),
                                    ("fades", FADES, read_audio_event_fades)):
        if project.supports(operation):
            try:
                part = reader(s, project, ref)
                part.pop("state_token", None)
                out[name] = part
            except BridgeError:
                pass
    if isinstance(out.get("properties"), dict) and "muted" in out["properties"]:
        out["properties"] = {**out["properties"], "muted_scope": MUTE_SCOPE}
    grid, tempo, _ = s.time_base()
    if grid is not None and tempo is not None:
        for name, key in (("start_position", "project_start_seconds"), ("end_position", "project_end_seconds")):
            out[name] = format_tick_position(grid, tempo.seconds_to_tick(out[key]))["formatted"]
    at = compact_position(grid, tempo, seconds=out.get("project_start_seconds"))
    if at:
        out["at"] = at
    return {**out, "host": only.label}
