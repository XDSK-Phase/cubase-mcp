"""R18-E: the Cubase 16 session / ladder manager behind the EXISTING write tools.

The R15+ 16 bridge serves writes only through two ladders it keeps itself (CodexMultiBridge16, R16-W1 / R17):
  read ladder   probe 0..3   set_read_chain_probe_level:<n>:pid=<pid>:nonce=<16hex>
  write ladder  W0..W4       set_write_level:<n>:pid=<pid>:nonce=<16hex>   (W1 undo history read, W2 command channel,
                                                                            W3 one MIDI note row + its undo, W4 CC rows
                                                                            and batches)
A raise is ONE rung up, bound to this Cubase process (pid) and a single-use nonce (120 s) from the bridge's own reply,
after a report-only pass (inspect_read_chain_call_targets / inspect_write_call_targets) that approves only the next rung
(60 s), and only with the bridge's proof of the rung below (read: steps 1-4 / broker / census; write: a passed transport
read at level 3 / a passed inspect_undo_history / the proof named by the current stage table). Lowering is free. The bridge drops the write ladder to W0 on its own: read level below 3, any read
drop, latch or fault, 60 s without a write op, 15 min after the first raise.

Who authorises a rung (decided here, R18-E): the model's tool call. On Cubase 15 the tool call is all a write needs; on
16 the same call makes this manager run the bridge's own sequence for exactly the rung that call needs (never higher):
report-only pass -> approval -> proof -> raise. Every bridge-side gate stays where it is: the client never forges a
nonce, an approval or a proof -- it only asks the bridge, and the bridge refuses whatever it does not see proven.
Only the bridge's read-only proofs run transparently. A missing proof that requires a command or edit
is reported to the caller. Never move the playhead or create an undo step to qualify another operation.

What the bridge serves is taken from the bridge, never from a client-side build list: `status.read_chain.write_ladder`
(compiled or not), `inspect_write_ladder` (stages, command_whitelist, edit_rungs_reachable / edit_rungs_refusal or
acquisition_confirmed_by_data), and each reply's own error. A rung the build does not reach is refused before anything
is sent, with the bridge's reason, what does work on this host, and the alternatives (Cubase 15, by hand).

R20-C: the climb is table-driven (core/host16_contract.py). Which level an operation needs is the bridge's own refusal
(`send` raises exactly that level and repeats the request once per level); what a level needs is the bridge's table
(base_level, proof, proof_held, refused) or the refused raise's own words. Levels above W4 of the merged bridge are
grants of their own; the mixer and plug-in parameter ladders are climbed the same way (`ensure_side`).
"""
from __future__ import annotations

from dataclasses import dataclass, field
import os
import re
from time import monotonic, sleep
from typing import Callable
from urllib.parse import quote

from . import host16_contract as C
from .mailbox import BridgeError, MailboxSession

@dataclass(frozen=True)
class MixerPreflight:
    """An old bridge needs a fresh track join after preparation, before staging the command."""
    checkpoint: Callable[[], None] | None
    join: Callable[[], None]

    def __call__(self):
        if self.checkpoint is not None:
            self.checkpoint()
        self.join()


LADDER = "inspect_write_ladder"
WRITE_REPORT = "inspect_write_call_targets"
SET_WRITE = "set_write_level"
READ_REPORT = "inspect_read_chain_call_targets"
SET_READ = "set_read_chain_probe_level"
DIAGNOSTIC = "inspect_read_chain_diagnostic"
ACTIVATION = "inspect_native_project_activation"
CENSUS = "inspect_root_track_names"
TRANSPORT = "inspect_native_transport_positions"
HISTORY = "inspect_undo_history"
COMMAND = "execute_16_command"
PLAN = "plan_16_midi_edit"
APPLY = "apply_16_midi_edit"
UNDO = "undo_16_midi_edit"
READ_TOP = 3
# W2e c-02, single-form MW1 commands. The operation table still decides what this bridge serves.
_MIXER_VALUES = frozenset({"set_mixer_field_raw", "set_mixer_volume_db", "set_mixer_solo_transition",
                           "set_insert_slot_bypass", "set_insert_slot_power"})
# Exact read-only declarations in the sealed W2 p7 and W2e r22 ladders, before the structured flag.
_MIXER_QUERY = "inspect_mixer_write_ladder"
_MIXER_INDEPENDENT = ("read level 3, write level >= 1 with inspect_undo_history passed, "
                      "inspect_mixer_write_targets all rows matching")
_MIXER_FOLLOWING = ("write level 1; level 2 for the MixConsole History commands. "
                    "The level follows the write level and asks for nothing else")
# The bridge's proof of the rung below each read level (host16_read_chain.inc opProbeLevel): the request that makes it.
READ_PROOF = {1: DIAGNOSTIC, 2: ACTIVATION, 3: CENSUS}
_HEX16 = re.compile(r"[0-9a-f]{16}")


def write_member(status: dict) -> dict | None:
    """status.read_chain.write_ladder when the bridge compiled the write ladder, else None."""
    chain = status.get("read_chain") if isinstance(status.get("read_chain"), dict) else {}
    member = chain.get("write_ladder")
    return member if isinstance(member, dict) and member.get("compiled") is True else None


def busy(reply: dict, only) -> BridgeError:
    if C.executed(reply):
        return BridgeError(f"{only.label} was busy after a possible submission. Inspect the result. Do not replay.",
                           outcome="unknown", request_id=reply.get("id"))
    exc = BridgeError(f"Cubase is busy ({reply.get('busy_reason') or 'host busy'}): {only.label} yielded to the user "
                      "and nothing was changed. Retry in a moment.", outcome="not_submitted",
                      request_id=reply.get("id"))
    exc.host_busy = True
    return exc


@dataclass
class WriteTable:
    """The bridge's write table (inspect_write_ladder), said in the terms the model sees."""
    level: int = 0
    read_level: int = 0
    stages: dict = field(default_factory=dict)
    whitelist: list = field(default_factory=list)
    edit_reachable: bool = False
    edit_refusal: str | None = None
    edit_resolver: str | None = None
    raw: dict = field(default_factory=dict)

    @classmethod
    def from_reply(cls, reply: dict) -> "WriteTable":
        stages = {s["write_level"]: s for s in reply.get("stages") or []
                  if isinstance(s, dict) and type(s.get("write_level")) is int}
        whitelist = [(c.get("category"), c.get("name")) for c in reply.get("command_whitelist") or []
                     if isinstance(c, dict) and isinstance(c.get("category"), str) and isinstance(c.get("name"), str)]
        # R17-I: edit_rungs_reachable / edit_rungs_refusal; R17-W2: acquisition_confirmed_by_data. Either one false
        # keeps the MIDI edit levels unreachable; a table that names neither does not serve edits (never assumed).
        reach, data = reply.get("edit_rungs_reachable"), reply.get("acquisition_confirmed_by_data")
        edits = any("apply_16_midi_edit" in str(s.get("operations") or "") for s in stages.values())
        reachable = (reach is True or data is True) and reach is not False and data is not False and edits
        refusal = reply.get("edit_rungs_refusal") if isinstance(reply.get("edit_rungs_refusal"), str) else None
        if not reachable and refusal is None:
            refusal = ("edit_object_acquisition_unconfirmed" if data is False or reach is False
                       else "the bridge's write table names no MIDI edit stage")
        level = reply.get("write_level")
        read_level = reply.get("read_probe_level")
        return cls(level=level if type(level) is int else 0, read_level=read_level if type(read_level) is int else 0,
                   stages=stages, whitelist=whitelist, edit_reachable=reachable,
                   edit_refusal=None if reachable else refusal, raw=reply)

    # ---- one level, from its own row (a level the table does not list is one step above the level below it)
    def row(self, n: int) -> dict:
        return self.stages.get(n) or {}

    def merged(self, n: int) -> bool:
        return "granted" in self.row(n)

    def held(self, n: int) -> bool:
        return self.row(n)["granted"] is True if self.merged(n) else self.level >= n

    def base(self, n: int) -> int:
        base = self.row(n).get("base_level")
        return base if type(base) is int else n - 1

    def proof(self, n: int) -> str | None:
        name = self.row(n).get("proof")
        return name if isinstance(name, str) else C.LEGACY_PROOFS.get(n)

    def refused(self, n: int) -> str | None:
        row = self.row(n)
        if isinstance(row.get("refused"), str) and row["refused"]:
            return row["refused"]
        if "apply_16_midi_edit" in str(row.get("operations") or "") and not self.edit_reachable:
            return self.edit_refusal
        return None

    def name(self, n: int) -> str:
        name = self.row(n).get("name")
        return f"write rung W{n}" + (f" ({name})" if isinstance(name, str) and name else "")

    def level_for(self, operation: str, command: tuple[str, str] | None = None) -> int | None:
        """The level the bridge's table names for an operation (0 = none needed); None = the table does not say, and
        the operation's own refusal will."""
        if command is not None:
            row = next((c for c in self.raw.get("command_whitelist") or []
                        if isinstance(c, dict) and (c.get("category"), c.get("name")) == command), {})
            if type(row.get("write_level")) is int:
                return row["write_level"]
        # R19-I: the operation table is authoritative. Stage descriptions also
        # contain names of *other* operations ("undo..." vs "start...").
        # For multi-form entries take the lowest applicable rung; the native
        # plan or a pre-submit level refusal identifies a more demanding form.
        exact = [row for row in self.raw.get("operation_levels") or ()
                 if isinstance(row, dict) and row.get("operation") == operation]
        if exact:
            levels = [r["level"] for r in exact if r.get("switch") in (None, SET_WRITE)
                      and type(r.get("level")) is int and r["level"] >= 0]
            return min(levels) if levels else None
        found = [n for n, s in self.stages.items() if operation in str(s.get("operations") or "")]
        return min(found) if found else None

    def merged_build(self) -> bool:
        return any("granted" in s for s in self.stages.values())

    def serves_command(self, category: str, name: str) -> bool:
        return (category, name) in self.whitelist

    def works(self, status: dict | None = None) -> str:
        """The write tools this table serves, for refusal texts."""
        out: list[str] = []
        for n in sorted(self.stages):
            if self.refused(n):
                continue
            ops = str(self.stages[n].get("operations") or "")
            tools = next((tools for part, tools in C.STAGE_TOOLS if part in ops), ())
            out += [t for t in tools if t not in out]
        chain = status.get("read_chain") if isinstance((status or {}).get("read_chain"), dict) else {}
        for side, spec in C.SIDES.items():
            member = chain.get(spec["status"])
            if isinstance(member, dict) and member.get("compiled") is True:
                out += [t for t in C.SIDE_TOOLS[side] if t not in out]
        return ", ".join(out) if out else "no write"


def _check_scope(scope, reply, *, sent=False, project=False):
    """Check explicit reply identity before using it as authority. Legacy replies can omit fields."""
    if not isinstance(reply, dict):
        return
    for field in ("pid", "thread"):
        expected = getattr(scope, field, None)
        if (field in reply and expected is not None
                and (type(reply[field]) is not int or reply[field] != expected)):
            break
    else:
        root = getattr(scope, "root", None)
        if (not project or not root or all(
                k not in reply or str(reply[k]).lower().removeprefix("0x") == root
                for k in ("active_root", "active_project_root", "project_root", "expected_root"))):
            return
    why = ("The write outcome is unknown. Do not replay or undo automatically." if sent
           else "Nothing was submitted. Refresh cubase_status and the current project.")
    raise BridgeError("Cubase host or project identity changed during the request. " + why,
                      outcome="unknown" if sent else "not_submitted", request_id=reply.get("id"))


class Ladder:
    """One tool call's view of the bridge's ladders on one session. Climbs only to the level the call needs; a level
    that dropped between calls (idle, lifetime, read drop) is raised again inside the next call that needs it."""

    def __init__(self, session: MailboxSession, only, project, *, clip_time_targets=False) -> None:
        self._clip_time_targets = clip_time_targets
        self.session, self.only, self.project = session, only, project
        if hasattr(session,"history_project_id") and getattr(project,"id",None):
            session.history_project_id = project.id
        self._table: WriteTable | None = None
        self._save_current = False
        self._copy_new = False
        self.part_review = None  # a legacy bridge's static move declaration, never store a nonce or grant
        self.history: dict | None = None      # the last inspect_undo_history reply (tokens)
        self.transport: dict | None = None    # the last transport read `after` (no-op command choice)
        self.raised: list[str] = []           # levels raised by this call (diagnostics for tests and the note)
        self.proofs: dict[str, Callable[[], None]] = {"command_verified": self._command_proof}

    # ------------------------------------------------------------------------------------------- the table
    def table(self, *, fresh: bool = False) -> WriteTable:
        if self._table is None or fresh:
            reply = self.session.call(LADDER)
            if not isinstance(reply, dict) or reply.get("ok") is not True:
                raise self.refuse("the write ladder", f"{LADDER}: {(reply or {}).get('error') or 'no reply'}")
            _check_scope(self.project, reply, project=True)
            self._table = WriteTable.from_reply(reply)
        return self._table

    def refuse(self, what: str, cause: str, *, resolver: str | None = None, extra: str = "") -> BridgeError:
        if self._table is None and cause and not cause.startswith(LADDER):
            try:   # the refusal names what does work: read the table once (a read; never a raise)
                self.table()
            except BridgeError:
                pass
        extra = extra or C.hint_of(cause)
        works = "" if extra or self._table is None else self._table.works(self.only.status)
        # A Stack has no Cubase 15 equivalent. The command and generic
        # creation refusal must give the same guidance.
        only16 = any(token in f"{what} {cause}".lower() for token in (
            "move_to_new_stack", "instrument_stack", "not_yet_opened_on_this_build", "folder_rename_unconfirmed",
            "needs_the_host_delete_command"))
        modulation = "modulation_routing" in what or "modulator" in what
        if modulation and not extra:
            from .host16_reads import modulator_by_hand
            extra = modulator_by_hand(self.only, what)
        alternative = "" if modulation else (
            "" if "by hand" in extra else f" Use the native Stack controls in {self.only.label}.") if only16 else (
            f" Alternatives: do this step in Cubase 15 using its separate MCP client if the project is compatible, or by hand in {self.only.label}.")
        text = (f"not_available_on_build: {self.only.label} (bridge {self.only.build}): {what} is not served on this "
                f"host now: {C.brief(cause)}"
                + (f" (what resolves it on the bridge side: {C.brief(resolver)})" if resolver else "")
                + ". Nothing was changed in Cubase."
                + (f" {extra}" if extra else f" Writes served on this host: {works or 'no write'}; reads work as before.")
                + alternative)
        return BridgeError(text, outcome="not_submitted")

    def refuse_reply(self, what: str, reply: dict, *, extra: str = "") -> BridgeError:
        """The bridge's named refusal of one operation, with its own reason and resolver."""
        from .prewrite_refusals import is_prewrite_refusal
        if (reply.get("error") == "plugin_selection_service_not_observed_on_16"
                and what in ("plugin_load (insert_plugin)", "plugin_load (load_instrument)")
                and is_prewrite_refusal(what.partition("(")[2].removesuffix(")"), reply)):
            return BridgeError("This Cubase 16 build cannot load a plug-in with its editor requested. "
                               "To load without opening the editor, use plugin_load(suppress_editor_window=True).",
                               outcome="not_submitted", request_id=reply.get("id"))
        exc = self.refuse(what, C.cause_of(reply) or str(reply.get("error") or "refused by the bridge"),
                          resolver=C.resolver_of(reply), extra=extra)
        exc.request_id = reply.get("id")
        return exc

    def require_edits(self, tool: str) -> None:
        table = self.table()
        if not table.edit_reachable:
            raise self.refuse(f"{tool} (write rung W3/W4, w3_midi_note_write / w4_cc_and_batch)", table.edit_refusal,
                              resolver=_edit_resolver(table))

    # ------------------------------------------------------------------------------------------- climbing
    def _token(self, reply: dict) -> tuple[int, str]:
        token = reply.get("probe_raise_token") if isinstance(reply, dict) else None
        if (not isinstance(token, dict) or type(token.get("pid")) is not int or not isinstance(token.get("nonce"), str)
                or not _HEX16.fullmatch(token["nonce"])):
            raise self.refuse("raising the bridge's ladder", "the bridge issued no raise token (pid + nonce) in its "
                              "report-only pass")
        if token["pid"] != self.project.pid:
            raise BridgeError(f"{self.only.label} changed process during the call (raise token for pid {token['pid']}, "
                              f"project in pid {self.project.pid}). Nothing was changed; call cubase_status and retry.",
                              outcome="not_submitted")
        return token["pid"], token["nonce"]

    def _check_raise(self, reply, n: int, *, write=False, report=False) -> None:
        """Reject contradictory approval/ack fields without requiring fields absent on older bridges."""
        _check_scope(self.project, reply, project=True)
        level = "write_level" if write else "level"
        target = ("approves_only_" if report else "requested_") + level
        actual = "write_level" if write else "probe_level"
        if (not isinstance(reply, dict) or reply.get("ok", True) is not True
                or target in reply and (type(reply[target]) is not int or reply[target] != n)
                or report and reply.get("report_only", True) is not True
                or not report and (reply.get("bridge_local_state_only", True) is not True
                                   or reply.get("host_state_changed", False) is not False
                                   or actual in reply and (type(reply[actual]) is not int or
                                       (reply[actual] < n if write else reply[actual] != n)))):
            raise self.refuse(f"{level} {n}", "the bridge returned a conflicting approval or level")

    def _target_report(self, table: WriteTable, n: int, *, read=False, history_mask=0) -> dict:
        """Ask about the requested stage. Never reuse a stamp or reinterpret a refused report."""
        flag = "next_only_v1" if read else "focused_targets_v1"
        scoped = (table.raw.get(flag) is True and (read or table.merged(n))
                  and bool(getattr(self.project, "root", None)))
        if read:
            op = READ_REPORT + (":next_only=1" if scoped else "")
        else:
            op = WRITE_REPORT + (f":rung={n}" if table.merged(n) else "")
            if history_mask:
                op += ":history_chain=1"
            if scoped:
                op += ":focus=1"
                if (self._clip_time_targets and n in (1, 2) and not history_mask
                        and table.raw.get("clip_time_targets_v1") is True):
                    op += ":clip_time=1"
        report = self.session.call(op)
        if not scoped:
            return report
        if isinstance(report, dict) and report.get("error") == "host_busy":
            raise busy(report, self.only)
        self._check_raise(report, n, write=not read, report=True)
        mask = history_mask or (1 << n)
        flags = report.get("level_targets_match" if read else "stage_targets_match")
        expected = {str(k) for k in range(1, mask.bit_length()) if mask & (1 << k)}
        if (report.get("ok") is not True or report.get(flag) is not True
                or report.get("report_only") is not True or report.get("read_only") is not True
                or not report.get("active_root")
                or report.get("approves_only_level" if read else "approves_only_write_level") != n
                or not isinstance(flags, dict) or flags.keys() != expected
                or not all(val is True for val in flags.values())
                or not read and (type(report.get("requested_mask")) is not int
                                 or report["requested_mask"] != mask or report.get("read_level_3") is not True)):
            raise self.refuse(f"read level {n}" if read else table.name(n),
                              f"{op} did not confirm the requested targets in this project")
        return report

    def _raise_read(self) -> None:
        level = self.table().read_level
        while level < READ_TOP:
            nxt = level + 1
            proof = self.session.call(READ_PROOF[nxt])
            if isinstance(proof, dict) and proof.get("error") == "host_busy":
                raise busy(proof, self.only)
            _check_scope(self.project, proof, project=True)
            if not isinstance(proof, dict) or proof.get("ok") is not True:
                raise self.refuse(f"read level {nxt}", f"{READ_PROOF[nxt]} did not pass")
            report = self._target_report(self.table(), nxt, read=True)
            if not isinstance(report, dict) or report.get("next_level_approved") is not True:
                raise self.refuse(f"read level {nxt} (needed below every write rung)",
                                  f"{READ_REPORT} did not approve level {nxt} "
                                  f"({(report or {}).get('error') or (report or {}).get('level_targets_match')})")
            self._check_raise(report, nxt, report=True)
            pid, nonce = self._token(report)
            reply = self.session.call(f"{SET_READ}:{nxt}:pid={pid}:nonce={nonce}")
            if not isinstance(reply, dict) or reply.get("ok") is not True:
                raise self.refuse(f"read level {nxt} (needed below every write rung)",
                                  f"{SET_READ}: {(reply or {}).get('error') or 'refused'}")
            self._check_raise(reply, nxt)
            self.raised.append(f"read{nxt}")
            level = nxt
        self._table = None   # the write table reads the read level too

    def _transport_proof(self) -> dict:
        reply = self.session.call(f"{TRANSPORT}:{self.project.wire}")
        if isinstance(reply, dict) and reply.get("error") == "host_busy":
            raise busy(reply, self.only)
        if not isinstance(reply, dict) or reply.get("ok") is not True or not isinstance(reply.get("after"), dict):
            raise self.refuse("write rung W1", f"{TRANSPORT} (the bridge's W1 proof): "
                              f"{(reply or {}).get('error') or 'no reply'}")
        _check_scope(self.project, reply, project=True)
        self.range_epoch412 = reply.get("transport_scope_epoch")
        self.cycle_sample_v1 = reply.get("cycle_sample_v1") is True
        if "transport_tick_ms" in reply:
            from .host16_reads import remember_transport_sample
            remember_transport_sample(self.project, reply)
        self.transport = dict(reply["after"])
        return self.transport

    def read_transport(self) -> dict:
        """The transport state now. The read is served at the top read level; it is raised only when needed."""
        if self.table().read_level < READ_TOP:
            self._raise_read()
        return self._transport_proof()

    def read_history(self, *, allow_raise=True) -> dict:
        reply = self.run(HISTORY) if allow_raise else self.send(HISTORY, allow_raise=False)
        if isinstance(reply, dict) and reply.get("error") == "host_busy":
            raise busy(reply, self.only)
        history = reply.get("history") if isinstance(reply, dict) else None
        if not isinstance(reply, dict) or reply.get("ok") is not True or not isinstance(history, dict):
            raise self.refuse("Cubase's undo history", f"{HISTORY}: {(reply or {}).get('error') or 'no reply'}")
        _check_scope(self.project, reply, project=True)
        self.history = history
        return history

    # ---- proofs: the ones that change nothing are run here; every other one is the model's own step, named
    def _command_proof(self) -> None:
        """Only a prior, explicit Cubase command can supply this proof."""
        table = self.table()
        if not table.raw.get("operation_levels") and (table.raw.get("steps") or {}).get("command_verified") is True:
            return
        # A stopped position can change after any read. Even the old bridge's
        # "no-op" locate would then undo the user's manual cursor movement.
        raise self.refuse("this edit", "command_verified is missing",
                          extra="This bridge requires an earlier whitelisted transport action. If a locate is "
                                "already intended, use transport_control(action='return_to_zero') or an intended "
                                "locator action first. No playback or position command was sent for proof.")

    def _document_save(self, table: WriteTable, n: int, *, matched_root: str | None = None) -> bool:
        details = table.raw.get("project_rungs")
        if not (n == 16 and table.level_for("save_native_project") == n and
                isinstance(details, dict) and details.get("current_document_save_v1") is True):
            return False
        configured = C.sandbox_path()
        if configured is None:
            return True
        # Only a fresh grant can use the explicit directory match returned by _file_scope.
        # Never adopt an interrupted current-document grant or discard a verified W15 copy.
        # The bridge binds the CPR at W16 and checks it again at Save.
        return (matched_root == configured and table.row(5).get("granted") is True
                and table.row(n).get("granted") is False and table.row(n).get("proof_held") is False
                and details.get("current_document_save_held") is False)

    def _new_copy(self, table: WriteTable, n: int) -> bool:
        details = table.raw.get("project_rungs")
        return (n == 15 and table.level_for("save_project_copy") == n and
                isinstance(details,dict) and details.get("new_copy_directory_v1") is True and
                "sandbox_root" in details and C.sandbox_path() is None and
                (details["sandbox_root"] is None or C.close_parent_only(details, self.only)))

    def _prepare_save_directory(self, table: WriteTable, directory: str) -> WriteTable:
        # A CPR opened at launch may have an active transport but no file directory.
        # Use the existing exact W5 binding only for a fresh current-file save.
        # Never borrow an interrupted W16, convert a copy proof or replace a root.
        def fresh(t):
            d = t.raw.get("project_rungs")
            return (isinstance(d, dict) and d.get("current_document_save_v1") is True
                    and d.get("current_document_save_held") is False and d.get("save_in_place_enabled", True) is True
                    and t.level_for("save_native_project") == 16 and t.base(16) == 5
                    and not t.refused(16) and t.row(16).get("granted") is False
                    and t.row(16).get("proof_held") is False)

        if C.sandbox_path() != directory:
            raise self.refuse("save", "the configured document folder changed. Nothing was submitted")
        if not fresh(table) or table.raw["project_rungs"].get("sandbox_root", False) is not None:
            return table
        self.ensure(5, _just_read=table, bind_w5=directory)
        bound = self.table(fresh=True)
        if (C.sandbox_path() != directory or not fresh(bound) or bound.row(5).get("granted") is not True
                or not bound.raw["project_rungs"].get("sandbox_root")):
            raise self.refuse("save", "the document folder binding changed or was not confirmed. Nothing was submitted")
        # _file_scope still checks the returned path and directory identity.
        # At W16 the host binds the actual CPR under that root and rechecks it at Save.
        return bound

    def _file_scope(self, table: WriteTable, rung: int) -> str | None:
        directory = C.sandbox_path()
        if not directory or rung not in (15,16):
            return
        details = table.raw.get("project_rungs")
        if not isinstance(details, dict) or "sandbox_root" not in details:
            return  # legacy contract
        if details["sandbox_root"] is None and rung == 15 and not table.held(15):
            return  # the actual raise will bind the directory
        if details["sandbox_root"] is None and rung == 16:
            raise self.refuse("save", "the configured document folder is not bound in this session. Nothing was submitted")
        from .host16_lifecycle_windows import _sandbox_bound, Refusal
        try:
            if _sandbox_bound(table.raw, directory):
                return directory
        except (Refusal, OSError, ValueError):
            pass
        raise self.refuse("save", "Cubase has a different document folder in this session. Nothing was submitted")

    def _held_save(self, table: WriteTable) -> None:
        details = table.raw.get("project_rungs")
        if not isinstance(details, dict):
            self._save_current = False
            return
        current = details.get("current_document_save_held", False)
        if type(current) is not bool or current and not self._document_save(table, 16):
            raise self.refuse("save", "an existing Save belongs to a different client scope, nothing submitted")
        self._save_current = current

    def save_wire(self, command: str) -> str:
        return (command.replace("save_native_project:", "save_native_project:current_document=1:", 1)
                if self._save_current else command)

    def _run_proof(self, table: WriteTable, n: int, *, document_save: bool = False) -> None:
        name = table.proof(n)
        if table.row(n).get("proof_held") is True:
            return
        if name == "transport_read":
            self._transport_proof()
        elif name == "history_read":
            # The immediately preceding grant table already says whether W1 is held.
            # If it drops now, a conditional proof must not climb again behind the user.
            self.read_history(allow_raise=not table.held(table.level_for(HISTORY) or 1))
        elif name == "transport_position_verified_since_the_last_project_raise":
            self._position_proof()
        elif name == "save_project_copy_verified":
            if document_save:
                return
            raise self.refuse(table.name(n), "save_project_copy_verified is missing for this project",
                              extra=C.SAVE_COPY_FIRST)
        elif name in self.proofs:
            self.proofs[name]()
        elif name is not None:
            step = C.PROOF_STEPS.get(name, name.replace("_", " "))
            raise self.refuse("this edit", f"the bridge raises {table.name(n)} only after {step} in this project, and "
                              "that has not happened yet (this client does not make such an edit on its own)",
                              extra="You may make that edit if you want it, then repeat this call."
                              if name in C.EARNED_BY_TOOLS else "That step is part of the bridge's own live trial; no "
                              "tool call of this server makes it.")

    @staticmethod
    def _history_path(table: WriteTable, rung: int) -> list[int]:
        """Find only ancestors with the identical side-effect-free prerequisite."""
        if table.raw.get("history_chain_v1") is not True:
            return []
        path = []
        while rung > 1 and not table.held(rung):
            row = table.row(rung)
            if (rung not in (2, 3, 4, 8, 9, 10, 11, 12) or row.get("granted") is not False
                    or row.get("proof") != "history_read" or table.refused(rung)):
                return []
            parent = row.get("base_level")
            if type(parent) is not int or not 1 <= parent < rung:
                return []
            path.append(rung)
            rung = parent
        if rung < 1 or (rung != 1 and not table.held(rung)):
            return []
        return path[::-1]

    def _history_raise(self, table: WriteTable, rung: int) -> bool:
        path = self._history_path(table, rung)
        if len(path) < 2 or not getattr(self.project, "root", None):
            return False
        if not table.held(1):
            self.ensure(1, _just_read=table)
            table = self.table(fresh=True)
            if table.held(rung):
                return True
            if not table.held(1) or self._history_path(table, rung) != path:
                raise self.refuse(table.name(rung), "the project or write prerequisites changed while reading history")
        self._run_proof(table, rung)
        expected = sum(1 << n for n in path)
        report = self._target_report(table, rung, history_mask=expected)
        self._check_raise(report, rung, write=True, report=True)
        if (report.get("ok") is not True or report.get("report_only") is not True
                or report.get("read_only") is not True or report.get("read_level_3") is not True
                or report.get("approves_only_write_level") != rung
                or report.get("next_write_level_approved") is not True
                or type(report.get("history_chain_mask")) is not int or report["history_chain_mask"] != expected
                or not report.get("active_root")):
            raise self.refuse(table.name(rung), "the requested write targets were not confirmed in this project")
        pid, nonce = self._token(report)
        ack = self.session.call(f"{SET_WRITE}:{rung}:pid={pid}:nonce={nonce}:history_chain=1")
        self._check_raise(ack, rung, write=True)
        if (ack.get("ok") is not True or ack.get("requested_write_level") != rung
                or type(ack.get("write_level")) is not int or ack.get("read_probe_level") != READ_TOP
                or ack.get("bridge_local_state_only") is not True or ack.get("host_state_changed") is not False
                or type(ack.get("history_chain_mask")) is not int
                or ack["history_chain_mask"] != expected or not ack.get("active_root")):
            raise self.refuse(table.name(rung), "the bridge did not confirm this project's write preparation")
        if "part_setStart_review" in report:
            self.part_review = {"part_setStart_review": report["part_setStart_review"]}
        self.raised.extend(f"W{n}" for n in path)
        self._table = None
        return True

    def ensure(self, rung: int, proofs: dict | None = None, *, _just_read: WriteTable | None = None,
               bind_w5: str | None = None) -> None:
        """Hold write level `rung` (never higher than it and its base levels), by the bridge's own sequence."""
        if proofs:
            self.proofs.update(proofs)
        # Only coalesce adjacent reads in this call. No time-based or cross-request grants.
        # A read-level change or a newer observation invalidates the handed-down table.
        table = _just_read if _just_read is not None and _just_read is self._table else self.table(fresh=True)
        why = table.refused(rung)
        if why:
            raise self.refuse(table.name(rung), why, resolver=_edit_resolver(table))
        if bind_w5 is not None:
            self._check_w5_binding(rung, table, bind_w5)
        elif table.held(rung):
            self._file_scope(table,rung)
            if rung == 15 and table.level_for("save_project_copy") == rung:
                details = table.raw.get("project_rungs") or {}
                current = details.get("new_copy_held",False)
                if type(current) is not bool or current and not self._new_copy(table, rung):
                    raise self.refuse("save copy", "another copy has a different scope, nothing submitted")
                self._copy_new = current
            if rung == 16 and table.level_for("save_native_project") == rung:
                self._held_save(table)
            return
        if table.read_level < READ_TOP:
            self._raise_read()
        base = table.base(rung)
        if base < 0 or base >= rung or (table.raw.get("operation_levels") and rung not in table.stages):
            raise self.refuse(table.name(rung), "the bridge did not supply a valid base for the requested level")
        if base > 0 and not table.held(base) and self._history_raise(table, rung):
            return
        if base > 0 and not table.held(base):
            self.ensure(base, _just_read=table)
            table = self.table(fresh=True)
        if bind_w5 is None:
            self._raise_write(rung, table)
        else:
            self._raise_write(rung, table, bind_w5=bind_w5)

    def _check_w5_binding(self, rung, table, root) -> bool:
        project = table.raw.get("project_rungs")
        features = (self.only.status.get("read_chain") or {}).get("project_features") or {}
        configured = C.sandbox_path()
        stamped = self.only.status.get("trial", False)
        daily = (configured is None and features.get("native_documents_v1") is True
                 and (stamped is False or stamped is True and C.native_documents(features)
                      and isinstance(project, dict) and project.get("w5_document_parent_v1") is True))
        if (rung != 5 or not root or (not daily and root != configured) or not isinstance(project, dict)
                or "sandbox_root" not in project or project["sandbox_root"] is not None
                or table.held(5) and features.get("sandbox_bind_held_w5_v1") is not True):
            raise self.refuse("sandbox binding", "the W5 sandbox or grant changed")
        return daily and project.get("w5_document_parent_v1") is True

    @staticmethod
    def _export_scope(n: int, table: WriteTable, *, only=None) -> str:
        # A W5 document parent governs Close alone. Explicit sandbox roots still win.
        project = table.raw.get("project_rungs")
        if (not isinstance(project,dict) or "sandbox_root" not in project or n <= 0
                or project["sandbox_root"] is not None and not C.close_parent_only(project, only)):
            return ""
        if n == table.level_for("start_headless_audio_export"):
            details, key = project.get("export"), "new_wav"
        elif n == table.level_for("start_render_in_place"):
            details, key = project.get("render_in_place"), "new_render"
        else:
            return ""
        if not isinstance(details,dict) or details.get(key + "_directory_v1") is not True:
            return ""
        root = C.sandbox_path()
        return f":sandbox_hex={root.encode('utf-8').hex()}" if root else f":{key}=1"

    def _raise_write(self, n: int, table: WriteTable, *, bind_w5: str | None = None) -> None:
        matched_root = self._file_scope(table,n)
        direct = self._document_save(table, n, matched_root=matched_root)
        self._run_proof(table, n, document_save=direct)
        if bind_w5 is not None:
            # Explicitly bound close only. Never lower a held grant or retry
            # without the configured root. W5 uses the usual fresh approval.
            parent_only = self._check_w5_binding(n, table, bind_w5)
            suffix = f":sandbox_hex={bind_w5.encode('utf-8').hex()}"
            if parent_only:
                suffix += ":document_parent=1"
        else:
            suffix = (":save_current=1" if direct else
                      ":new_copy=1" if self._new_copy(table,n) else self._export_scope(n,table,only=self.only))
        tried = set()
        for _ in range(4):
            report = self._target_report(table, n)
            if not isinstance(report, dict) or report.get("next_write_level_approved") is not True:
                raise self.refuse(table.name(n), f"{WRITE_REPORT} did not approve it "
                                  f"({(report or {}).get('error') or (report or {}).get('stage_targets_match')})")
            self._check_raise(report, n, write=True, report=True)
            pid, nonce = self._token(report)
            reply = self.session.call(f"{SET_WRITE}:{n}:pid={pid}:nonce={nonce}{suffix}")
            if isinstance(reply, dict) and reply.get("ok") is True:
                self._check_raise(reply, n, write=True)
                if "part_setStart_review" in report:
                    self.part_review = {"part_setStart_review": report["part_setStart_review"]}
                if n == 15:
                    self._copy_new = suffix == ":new_copy=1"
                if n == 16:
                    self._save_current = suffix == ":save_current=1"
                self.raised.append(f"W{n}")
                self._table = None
                return
            error = str((reply or {}).get("error") or "refused")
            step = self._lacking(error)
            if bind_w5 is not None or suffix in (":save_current=1",":new_copy=1") or step is None or step in tried:
                raise self.refuse(table.name(n), f"{SET_WRITE}: {error}", extra=C.SAVE_COPY_FIRST
                                  if C.NEED_SAVE_COPY.search(error) else "")
            tried.add(step)
            if step == "position":
                self._position_proof()
            elif step == "sandbox":
                suffix = f":sandbox_hex={self._sandbox(error).encode('utf-8').hex()}"

    @staticmethod
    def _lacking(error: str) -> str | None:
        if C.NEED_SANDBOX.search(error):
            return "sandbox"
        if C.NEED_POSITION.search(error):
            return "position"
        return "again" if C.STALE_APPROVAL.search(error) else None

    def _position_proof(self) -> None:
        """Use the dedicated native read-only check only when the bridge explicitly advertises it."""
        table = self.table()
        project = table.raw.get("project_rungs") or {}
        # Never reposition a cursor to earn a grant. R19-I has no guarded
        # verify-only request; a read followed by a stale set can seek during
        # playback or undo a manual locate. A real user-requested set earns it.
        verify_only = project.get("verify_position_only") is True
        if not verify_only:
            raise self.refuse("this call", "a set_transport_position verified since the last project raise is required",
                              extra="Use transport_control(action='set_position', position=...) for the intended "
                                    "locate, then repeat this call. The client will not move the playhead for proof.")
        state = self._transport_proof()
        if state.get("playing") is True or state.get("recording") is True:
            raise self.refuse("this call", "a position proof cannot be collected while playing or recording")
        pos = state.get("position_seconds")
        if type(pos) not in (int, float):
            raise self.refuse("this call", "the bridge needs a verified playhead position first, and the playhead is "
                              "not readable now")
        reply = self.send(f"set_transport_position:{self.project.wire}:seconds={pos!r}:verify_only=1", writes=True)
        if C.executed(reply) and (reply.get("submitted") is not False or reply.get("changed") is True):
            raise BridgeError("The transport changed during position verification. Check the playhead; "
                              "the requested file operation was not sent.", outcome="unknown",
                              request_id=reply.get("id"))
        if reply.get("ok") is True:
            if (reply.get("read_only") is not True or reply.get("submitted") is not False
                    or reply.get("verified") is not True or reply.get("readback_observed") is not True
                    or reply.get("changed") is not False or reply.get("host_calls_this_request") != 0
                    or reply.get("project_touched") is not False
                    or any((reply.get(frame) or {}).get("position_seconds") != pos for frame in ("before", "after"))):
                raise BridgeError("Unverified transport readback. The requested file operation was not sent.",
                                  outcome="unknown", request_id=reply.get("id"))
        if reply.get("ok") is not True:
            raise self.refuse("this call", f"set_transport_position (the bridge's proof): {reply.get('error')}")

    def _sandbox(self, error: str) -> str:
        """The folder file operations are allowed in on this host. Only the operator of this server declares it (an
        environment variable); a tool call never widens it."""
        root = os.environ.get(C.SANDBOX_ENV, "").strip()
        if not root:
            raise self.refuse("writing files from this host", f"{error}: this bridge writes files only inside one "
                              "folder the operator allows, and none is configured",
                              extra=f"The operator can allow one folder with the environment variable {C.SANDBOX_ENV} "
                                    "of this MCP server.")
        return root

    # ------------------------------------------------------------------------------------------- side ladders
    def _prepare(self, text: str) -> bool:
        """Meet what the bridge says a level stands on (`requires` / `how` / a refused raise): read level 3, a write
        level, a passed history read. True when anything was named."""
        named = False
        if C.NEED_READ.search(text):
            named = True
            if self.table().read_level < READ_TOP:
                self._raise_read()
        levels = [int(m) for m in C.NEED_WRITE.findall(text)]
        if levels:
            named = True
            self.ensure(max(levels))
        if C.NEED_HISTORY in text:
            named = True
            self.read_history()
        return named

    def _mixer_request_follows(self, level: int, how: str) -> bool:
        """A linked MW switch is a user ceiling, never a prerequisite to set.

        Covers the refusal path, including composite transactions, channel
        writes, inserts, editor and media commands. Only the old independent
        ladder can ever reach set_mixer_write_level automatically.
        """
        if type(level) is not int or level not in (1,2):
            raise BridgeError("Unknown mixer write requirement. No mixer limit changed.", outcome="not_submitted")
        cached, table = self._table, None
        tagged = lambda raw: "mixer_follows_write_v1" in raw or "mixer_write_limit" in raw
        message = ("The active mixer write limit was left in place. "
                   "No additional mixer request was sent.")
        def stop():
            limit = table.raw.get("mixer_write_limit") if table is not None else None
            low = type(limit) is int and limit < level
            raise BridgeError(message + (f" A caller of the bridge limited mixer changes to level {limit}, this one needs {level}. The limit stays until a "
                                         f"caller lifts it (set_mixer_write_level:{level}) or Cubase is restarted. This server does not lift it." if low else "")
                              + (f" The bridge says: {how}." if isinstance(how, str) and how else ""), outcome="not_submitted")
        table = self.table(fresh=cached is not None)
        rows = table.raw.get("operation_levels") or []
        if not isinstance(rows, list):
            stop()
        if cached is not None and tagged(cached.raw) and not tagged(table.raw):
            stop()
        direct = [r for r in rows if isinstance(r, dict) and r.get("operation") in _MIXER_VALUES]
        with_parent = [r for r in direct if "also_needs" in r]
        if tagged(table.raw):
            limit = table.raw.get("mixer_write_limit")
            if (table.raw.get("mixer_follows_write_v1") is not True
                    or type(limit) is not int or limit not in (0,1,2) or level > limit):
                stop()
        elif with_parent:
            # Both the independent and the following legacy builds named a
            # parent. Only the sealed protocol response distinguishes them.
            if len(with_parent) != len(direct):
                stop()
            if self._legacy_mixer_requirement(with_parent[0]["operation"], rows, below=level) == _MIXER_INDEPENDENT:
                return False
        elif ("mixer level follows" in how or "caller lowered" in how
              or cached is not None and any(isinstance(r, dict) and r.get("operation") in _MIXER_VALUES
                   and "also_needs" in r for r in (cached.raw.get("operation_levels") or []))):
            stop()
        else:
            # An earlier, independent side ladder did not declare a parent.
            return False

        if table.held(level):
            # The parent was already open. A tighter limit, an intervening
            # user edit or a bridged handoff may have caused the refusal.
            stop()
        self.ensure(level, _just_read=table)
        after = self.table(fresh=True)
        if not after.held(level):
            stop()
        if tagged(table.raw):
            limit = after.raw.get("mixer_write_limit")
            if (after.raw.get("mixer_follows_write_v1") is not True or type(limit) is not int
                    or limit not in (1,2) or limit < level):
                stop()
        else:
            state = self.session.call(_MIXER_QUERY)
            _check_scope(self.project, state, project=True)
            if (not isinstance(state, dict) or state.get("ok") is not True or state.get("read_only") is not True
                    or state.get("requires") != _MIXER_FOLLOWING
                    or type(state.get("mixer_write_level")) is not int
                    or not level <= state["mixer_write_level"] <= 2):
                stop()
        return True

    def ensure_side(self, side: str, level: int, how: str = "", now: int | None = None) -> None:
        if side == "mixer_write_level" and self._mixer_request_follows(level, how):
            return
        self._independent_side(side, level, how, now)

    def _independent_side(self, side: str, level: int, how: str = "", now: int | None = None) -> None:
        """`now` = the level held, as the refusal that asks for more reports it (saves the ladder read)."""
        spec = C.SIDES[side]
        if now is None:
            state = self.session.call(spec["ladder"])
            now = state.get(side) if isinstance(state, dict) and type(state.get(side)) is int else 0
            how = " ".join(t for t in (how, (state or {}).get("requires")) if isinstance(t, str))
        if now >= level:
            return
        self._prepare(how)
        tries = 0
        while now < level:
            nxt = now + 1
            report = self.session.call(spec["report"])
            if not isinstance(report, dict) or report.get("ok") is not True or report.get("all_targets_match") is False:
                raise self.refuse(f"{spec['what']} {nxt}", f"{spec['report']} did not match "
                                  f"({(report or {}).get('error') or 'a call target differs'})")
            pid, nonce = self._token(report)
            reply = self.session.call(f"{spec['raise']}:{nxt}:pid={pid}:nonce={nonce}")
            if isinstance(reply, dict) and reply.get("ok") is True:
                self.raised.append(f"{side}{nxt}")
                now, tries = nxt, 0
                continue
            error = str((reply or {}).get("error") or "refused")
            tries += 1
            if tries > 2 or not (self._prepare(error) or C.STALE_APPROVAL.search(error)):
                raise self.refuse(f"{spec['what']} {nxt}", f"{spec['raise']}: {error}")

    # ------------------------------------------------------------------------------------------- sending
    def send(self, command: str, *, writes: bool = False, checkpoint=None, allow_raise=True) -> dict:
        """Send one operation; when the bridge answers only 'level n required', raise exactly that level and send the
        same request again. Every other answer is the caller's."""
        from .prewrite_refusals import PreWriteRefusal
        seen: dict = {}
        save = writes and command.startswith("save_native_project:")
        copy = writes and command.startswith("save_project_copy:")
        # A regular checkpoint runs after MailboxSession has staged a request.
        # A track join is itself a request and must run *before* that stage.
        # Repeat it even for a provably unsubmitted old-level retry.
        preflight = checkpoint if isinstance(checkpoint, MixerPreflight) else None
        if preflight is not None:
            checkpoint = None
        while True:
            if preflight is not None:
                preflight()
            try:
                if writes and command.startswith("start_headless_audio_export:"):
                    from ..adapters.export_ops import _submit_mixdown
                    reply = _submit_mixdown(self.session, command, checkpoint)
                else:
                    wire = self.save_wire(command) if save else command
                    if copy and self._copy_new:
                        wire = command.replace("save_project_copy:", "save_project_copy:new_copy=1:", 1)
                    reply = self.session.call(wire, writes=writes, checkpoint=checkpoint)
            except PreWriteRefusal as exc:
                reply = getattr(exc, "reply", None)
                _check_scope(getattr(self, "project", None), reply, sent=writes, project=save or copy)
                if writes and isinstance(reply, dict) and C.executed(reply):
                    return reply  # Native evidence outranks an older pre-write refusal registry.
                if C.need_of(reply) is None:
                    raise
            _check_scope(getattr(self, "project", None), reply, sent=writes, project=save or copy)
            if copy and isinstance(reply,dict) and reply.get("ok") is True:
                from pathlib import PureWindowsPath
                requested = bytes.fromhex(command.partition(":target_path_hex=")[2].partition(":")[0]).decode("utf-8")
                expected = "new_destination" if self._copy_new else "sandbox"
                if (reply.get("native_returned", True) is not True
                        or reply.get("dirty_preserved",True) is not True
                        or reply.get("modified_preserved",True) is not True
                        or "target_path" in reply and (not isinstance(reply["target_path"],str)
                            or PureWindowsPath(reply["target_path"]) != PureWindowsPath(requested))
                        or reply.get("copy_scope",expected) != expected):
                    raise BridgeError("Cubase returned inconsistent copy details. Check the target without repeating the save: "
                                      + requested, outcome="unknown", request_id=reply.get("id"))
            if save and isinstance(reply, dict) and reply.get("ok") is True:
                expected = "current_document" if self._save_current else "verified_copy"
                if (reply.get("native_returned", True) is not True
                        or "path" in reply and not (isinstance(reply["path"],str) and reply["path"].strip())
                        or reply.get("save_scope", expected) != expected):
                    raise BridgeError("Cubase returned inconsistent save details. Do not replay this save.",
                                      outcome="unknown", request_id=reply.get("id"))
            # PP2 insert tickets are single use. Even an apparent rung refusal may
            # arrive after dispatch. Report it once without re-sending the ticket.
            # The batch owns item-level retry decisions. A top-level level hint
            # is not evidence that none of its items started.
            # An in-place save is for this binding only. If it expired, the same
            # project may already point at another file. Never prepare it again.
            # An Add continuation belongs to a particular still-open step.
            # Dispatch consumes its ID, including on a refusal.
            if command.startswith("set_modulation_routing:") and ":finish_add=" in command:
                return reply
            if save or copy or not allow_raise or command.startswith("apply_insert_preset:") or (
                    writes and command.startswith(("transaction:", "apply_to_set:"))
                    and any(key in reply for key in ("items", "state", "run", "failed_at", "receipts"))):
                return reply
            need = C.need_of(reply)
            if need is None or seen.get(need, 0) >= 2 or len(seen) > 6:
                return reply
            seen[need] = seen.get(need, 0) + 1
            if need[0] == "write_level":
                self.ensure(need[1])
            else:
                now = reply.get(need[0])
                self.ensure_side(need[0], need[1], str(reply.get("how") or ""), now if type(now) is int else None)

    def _legacy_mixer_requirement(self, operation: str, rows: list, *, below: int = 1) -> str:
        # Both old protocols advertised also_needs=W1. Only the sealed declarations
        # distinguish "set the ceiling" from "enable the independent side ladder".
        info = [r for r in rows if isinstance(r, dict) and r.get("operation") == _MIXER_QUERY]
        if (len(info) == 1 and info[0].get("switch", "") is None and info[0].get("available_now") is True
                and info[0].get("refused", "") is None and info[0].get("form", "") is None
                and type(info[0].get("level")) is int and info[0]["level"] == 0):
            reply = self.session.call(_MIXER_QUERY)
            _check_scope(self.project, reply, project=True)
            if (isinstance(reply, dict) and reply.get("ok") is True and reply.get("read_only") is True
                    and reply.get("operation", _MIXER_QUERY) == _MIXER_QUERY
                    and type(reply.get("host_calls_this_request")) is int and reply["host_calls_this_request"] == 0
                    and type(reply.get("mixer_write_level")) is int and 0 <= reply["mixer_write_level"] < below
                    and isinstance(reply.get("wired_operations"), list) and operation in reply["wired_operations"]
                    and reply.get("requires") in (_MIXER_INDEPENDENT, _MIXER_FOLLOWING)):
                return reply["requires"]
        raise BridgeError("The bridge didn't identify a consistent mixer switch. No mixer write or limit change was sent.",
                          outcome="not_submitted")

    @staticmethod
    def _mixer_state(operation: str, table: WriteTable, *, legacy_ok: bool = False) -> tuple[bool, int | None, list] | None:
        """Return the actual availability, a declared ceiling (None before v1), and the operation rows."""
        tagged = "mixer_follows_write_v1" in table.raw or "mixer_write_limit" in table.raw
        entries = table.raw.get("operation_levels")
        rows = entries if isinstance(entries, list) else []
        values = [r for r in rows if isinstance(r, dict) and r.get("operation") == operation]
        if legacy_ok and not tagged and not any("also_needs" in r for r in values):
            return None  # Pre-table bridges keep their established protocol.
        row = values[0] if len(values) == 1 else {}
        parent, w1 = row.get("also_needs"), table.row(1)
        limit = table.raw.get("mixer_write_limit")
        available = row.get("available_now")
        if (table.raw.get("read_only", True) is not True or table.raw.get("operation", LADDER) != LADDER
                or row.get("switch") != C.SIDES["mixer_write_level"]["raise"] or row.get("form", "") is not None
                or type(row.get("level")) is not int or row["level"] != 1 or row.get("refused", "") is not None
                or not isinstance(parent, dict) or parent.get("switch") != SET_WRITE
                or type(parent.get("level")) is not int or parent["level"] != 1
                or w1.get("proof") != "transport_read" or type(w1.get("granted")) is not bool
                or type(w1.get("base_level")) is not int or w1["base_level"] != 0 or w1.get("refused") is not None
                or type(available) is not bool or (available and not w1["granted"])
                or (tagged and (table.raw.get("mixer_follows_write_v1") is not True
                                or type(limit) is not int or limit not in (0, 1, 2)
                                or available != (w1["granted"] and limit >= 1)))):
            raise BridgeError(f"{operation}: {row.get('refused') or table.refused(1) or 'inconsistent mixer prerequisites'}. "
                              "No mixer write was submitted.", outcome="not_submitted")
        return available, limit, rows

    def _prepare_mixer_value(self, operation: str) -> bool:
        """Prepare only W1 on a following mixer. Never lift or lower a caller's limit."""
        cached = self._table is not None
        table = self.table()
        state = self._mixer_state(operation, table, legacy_ok=True)
        if state is None:
            return False
        available, limit, rows = state
        if not available and cached:
            table = self.table(fresh=True)
            available, fresh_limit, rows = self._mixer_state(operation, table)
            if limit is not None and fresh_limit is None:
                raise BridgeError("The bridge's mixer contract changed. No mixer write was submitted.",
                                  outcome="not_submitted")
            limit = fresh_limit
        if available:
            return True
        if limit is None and self._legacy_mixer_requirement(operation, rows) == _MIXER_INDEPENDENT:
            self._independent_side("mixer_write_level", 1, _MIXER_INDEPENDENT, now=0)
            return True
        if limit == 0 or table.held(1):
            raise BridgeError("Mixer writes are explicitly switched off. The mixer limit was left unchanged.",
                              outcome="not_submitted")
        self.ensure(1, _just_read=table)
        if limit is None and not self._mixer_state(operation, self.table(fresh=True))[0]:
            # W2e did not expose its ceiling. Observe MW1 after W1, never set it.
            raise BridgeError("The mixer is still closed after W1. No mixer write was submitted or limit changed.",
                              outcome="not_submitted")
        return True

    def run(self, command: str, *, whitelisted: tuple[str, str] | None = None, writes: bool = False,
            checkpoint=None) -> dict:
        """`send`, raising first the level the bridge's own table names for this operation (saves the refused try)."""
        op = command.partition(":")[0]
        if writes and whitelisted is None and op in _MIXER_VALUES:
            if self._prepare_mixer_value(op):
                # A later refusal may reflect handoff, a new limit or a grant drop. Do not replay.
                return self.send(command, writes=True, checkpoint=checkpoint, allow_raise=False)
        if (writes and op == "save_native_project" and whitelisted is None and (directory := C.sandbox_path())
                and command == f"save_native_project:{self.project.wire}"):
            self.stand_ready(op, whitelisted, save_directory=directory)
        else:
            self.stand_ready(op, whitelisted)
        if writes and op in ("duplicate_shared_midi_part", "make_midi_part_independent", "audio_event_transpose_up", "audio_event_transpose_down", "audio_event_close_gaps", "replace_audio_clip"):
            return self.send(command, writes=True, checkpoint=checkpoint, allow_raise=False)
        if writes and op in ("dispatch_command","set_transport_locators") and ":expected_epoch=" in command:
            return self.send(command,writes=True,checkpoint=checkpoint,allow_raise=False)
        if op in ("set_midi_note_selection", "edit_strum_strength", "inspect_strum_strength",
                  "inspect_transpose_settings", "edit_transpose_settings",
                  "inspect_length_settings", "edit_length_settings",
                  "inspect_scale_settings", "edit_scale_settings"):
            return self.send(command, writes=writes, checkpoint=checkpoint, allow_raise=False)
        if writes and command.startswith("dispatch_command:MIDI|") and (
                ":strum_editor=" in command or ":strum_trial=" in command):
            return self.send(command, writes=True, checkpoint=checkpoint, allow_raise=False)
        return self.send(command, writes=writes, checkpoint=checkpoint)

    def stand_ready(self, operation: str, whitelisted: tuple[str, str] | None = None, *,
                    save_directory: str | None = None) -> None:
        new = self._table is None
        table = self.table()
        level = table.level_for(operation, whitelisted)
        if operation in ("set_midi_note_selection", "inspect_strum_strength", "edit_strum_strength",
                         "inspect_transpose_settings", "edit_transpose_settings",
                         "inspect_length_settings", "edit_length_settings",
                         "inspect_scale_settings", "edit_scale_settings"):
            level = max(5, level or 0)
        if level:
            if save_directory and level == 16 and operation == "save_native_project":
                table = self._prepare_save_directory(table if new else self.table(fresh=True), save_directory)
                new = True
            # The clip tool reaches this as its only operation right
            # after checking the same session's audio operation directory.
            self.ensure(level, _just_read=table if new or operation == "replace_audio_clip" else None)

    def execute(self, category: str, name: str, extra: str = "", *, checkpoint=None) -> dict:
        table = self.table()
        # W0 (three locate commands) still needs read level 3 on R19-I.
        if (table.raw.get("operation_levels") and table.level_for(COMMAND, (category, name)) == 0
                and table.read_level < READ_TOP):
            self._raise_read()
        if (table.raw.get("project_rungs") or {}).get("scoped_transport_commands") is True:
            extra += f":expected_pid={self.project.pid}"
        reply = self.run(f"{COMMAND}:category={quote(category, safe='')}:name={quote(name, safe='')}"
                         f":expected_root={self.project.root}{extra}", whitelisted=(category, name), writes=True,
                         checkpoint=checkpoint)
        if reply.get("error") == "host_busy" and not C.executed(reply):
            raise busy(reply, self.only)
        return reply

    def history_step(self, name: str, history: dict, *, checkpoint=None, registered=None) -> dict:
        """Edit|Undo / Edit|Redo of exactly the step just read: bound to the history token and, where the bridge
        takes it, to that step's label (then a step made by hand is undone too, never a different one)."""
        token = history.get("history_token")
        if not isinstance(token, str) or not re.fullmatch(r"[0-9a-fA-F]{1,16}", token):
            raise BridgeError("No current Cubase history token. No command was sent.", outcome="not_submitted")
        extra = f":expected_history={token}"
        if registered is not None:
            if name != "Undo" or not isinstance(registered, tuple) or len(registered) != 2 or not all(
                    type(n) is int and 0 < n < 1 << 64 for n in registered):
                raise BridgeError("Invalid native step owner. Nothing sent.", outcome="not_submitted")
            extra += f":registered_entry={registered[0]:x}:registered_owner={registered[1]:x}"
        top = history.get("top" if name == "Undo" else "redo_top")
        label = top.get("label") if isinstance(top, dict) else None
        if isinstance(label, str) and label and self.table().merged_build():
            extra += f":expected_top_label={quote(label, safe='')}"
        reply = self.execute("Edit", name, extra, checkpoint=checkpoint)
        # A later step-count delta does not identify the action that moved. Only
        # the synchronous native entry transition can confirm this owner.
        if registered is not None:
            if reply.get("executed") is True and reply.get("effect_observed") is not True:
                return {**reply,"result_unknown":True,"automatic_retry_allowed":False}
            return reply
        return self._settled_step(name, history, reply)

    def _settled_step(self, name: str, before: dict, reply: dict) -> dict:
        """Cubase may run Undo or Redo after it has answered. As on 15 the history is read again for up to 2 s; nothing is
        sent again. Only the one step that was asked for counts: one entry has moved between the undo and the redo side."""
        from .host16_outcomes import uncertain
        if reply.get("executed") is not True or reply.get("effect_observed") is True or uncertain(reply):
            return reply
        step, counts = 1 if name == "Undo" else -1, ("undo_count", "redo_count")
        if any(type(before.get(k)) is not int for k in counts):
            return reply
        start = monotonic()
        while monotonic() - start < 2.0:
            sleep(0.06)
            try:
                now = self.send(HISTORY, allow_raise=False)
            except (BridgeError, ValueError):
                return reply
            history = now.get("history") if isinstance(now, dict) and now.get("ok") is True else None
            if not isinstance(history, dict) or history.get("history_token") == before.get("history_token") or history.get("busy") is True:
                continue
            if (history.get("undo_count"), history.get("redo_count")) != (before["undo_count"] - step, before["redo_count"] + step):
                return reply            # something else moved: the result stays unknown
            after = {**(reply.get("after") if isinstance(reply.get("after"), dict) else {}), "history": history}
            return {**reply, "ok": True, "effect_observed": True, "effect_why": None, "after": after,
                    "observed_after_the_reply": True}
        return reply

    def call(self, rung: int, command: str, proofs: dict | None = None, *, writes: bool = False,
             checkpoint=None) -> dict:
        """`send`, after making sure `rung` is held (the level of a plan the bridge already named)."""
        self.ensure(rung, proofs)
        return self.send(command, writes=writes, checkpoint=checkpoint)


def _edit_resolver(table: WriteTable) -> str | None:
    if table.edit_refusal == "edit_object_acquisition_unconfirmed":
        return "live observations of the edit-object acquisition at a Cubase 16 window, then a bridge build with them"
    return None


def observed_transport16(s, project, error=None):
    """One native scoped state frame. Does not authorize a write or acquire playback."""
    import math
    if error is None:
        def error(reason):
            return BridgeError(reason, outcome="not_submitted")
    if s.project.id != project.id or s.project.build_id != project.build_id:
        raise error("transport_project_changed")
    if s.ladder.table().read_level < READ_TOP:
        s.ladder._raise_read()
    # 16 labels this observation verification_only. Qualify the original
    # scoped getter reply rather than claiming the write was verified.
    reply = s.real.call(f"{TRANSPORT}:{project.wire}")
    _check_scope(project, reply, project=True)
    if (not isinstance(reply,dict) or reply.get("ok") is not True
            or (reply.get("pid"),reply.get("thread")) != (project.pid,project.thread)
            or reply.get("build_id") not in (None,project.build_id)
            or reply.get("read_only") is not True or reply.get("submitted") is not False
            or reply.get("readback_observed") is not True or reply.get("recovered_from_archive")
            or reply.get("receipt_pending") or reply.get("error") or reply.get("result_unknown")
            or type(reply.get("id")) is not int or reply["id"] <= 0
            or not (reply.get("verified") is True or reply.get("verification_only") is True)):
        raise error("transport_observation_unavailable")
    state = reply.get("after")
    if (not isinstance(state,dict) or not all(type(state.get(k)) is bool for k in
            ("playing","recording","cycle_enabled"))
            or not all(type(state.get(k)) in (int,float) and math.isfinite(state[k]) for k in
                       ("position_seconds","left_seconds","right_seconds"))):
        raise error("transport_observation_incomplete")
    return state
