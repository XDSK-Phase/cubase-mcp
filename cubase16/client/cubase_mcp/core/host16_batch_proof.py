"""Check the original host16_batch packet before a level retry or item projection.

bridge-transaction.inc:605-645,1296-1404. A response to apply_to_set
has one child per target. It does not contain the original template.
"""
from __future__ import annotations

from collections import Counter
import math
import struct

from . import host16_contract as C, host16_outcomes as O, transaction as txn


def expanded(command, wires):
    if not command.startswith("apply_to_set:"):
        return wires
    targets = command.partition(":targets=")[2].partition(":")[0].split(",")
    if len(wires) != 1 or not all(targets) or "${target}" not in wires[0]:
        return []
    return [wires[0].replace("${target}", t).replace("${index}", str(k))
            for k, t in enumerate(targets, 1)]


def unchanged(row):
    return (row.get("ok") is True and row.get("no_op") is True and row.get("mutation_submitted") is False
            and row.get("submitted") is not True and row.get("native_history_owned") is not True
            and type(row.get("receipt")) is int and row["receipt"] == 0 and not row.get("receipt_kept")
            and not row.get("retained") and not row.get("pending_receipt") and not O.uncertain(row))


def unknown(r):
    return (O.uncertain(r) or ("executed" in r and r["executed"] in (None, "unknown")) or r.get("session_changed") is True
            or r.get("host_fault") is not None or bool(r.get("take_effect_unknown"))
            or bool(r.get("effect_unknown_no_receipt")) or r.get("transaction_outcome_unknown") is True)


def rollback_remains(reply):
    if (reply.get("project_history_rolled_back", True) is not True
            or reply.get("rolled_back") is not True or reply.get("state") != "rolled_back"
            or reply.get("ambient_edits_left_applied_without_entry", False) is not False
            or type(reply.get("rollback_remaining_entries", 0)) is not int
            or any(reply.get(key) for key in (
                "rollback_error", "rollback_remaining_entries", "outside_history_items_not_undone_receipts_kept",
                "items_not_individually_rollbackable", "outside_receipts_parked", "seal_no_entry", "history_drift",
                "items_left_applied_while_recording", "items_effect_unknown_while_recording", "pending_receipt",
                "receipt_kept", "order_hazard_at_item", "undo_available"))):
        return True
    steps = reply.get("outside_undo_steps", [])
    if not isinstance(steps, list) or any(not isinstance(s, dict) or s.get("undone") is not True
                                          or s.get("attempted") is False or s.get("undo_error") for s in steps):
        return True
    receipts = reply.get("receipts", {})
    if not isinstance(receipts, dict):
        return True
    return (receipts.get("invariant_held", True) is not True or receipts.get("before") != receipts.get("after")
            or bool(receipts.get("kept_pending_not_provably_covered")) or bool(receipts.get("still_pending")))


def _same(want, got):
    # An item may refer to a field returned by an earlier item. The native
    # transaction resolves it, not Python. Never compare the literal placeholder.
    return (want is None or "${" in str(want)
            or (type(got) in (int, str) and str(want).casefold() == str(got).casefold()))


def _identities(row, expected):
    return all(k not in row or _same(v, row[k]) for k, v in expected.items())


def _curve_triplet(values):
    # host16_automation_write_core.hpp parseCurve/matchesShape and the
    # nine-digit native reply describe three binary32 values, not Python doubles.
    if not isinstance(values, (list, tuple)) or len(values) != 3:
        return None
    try:
        if all(type(v) in (int, float) and math.isfinite(v) for v in values):
            # parseCurve canonicalises -0 to +0 before native storage.
            return struct.pack("=3f", *(0.0 if v == 0 else v for v in values))
    except (OverflowError, ValueError, struct.error):
        pass
    return None


def curve_matches(fields, row):
    """Compare only the resolved parts of a successful native curve receipt.
    Native aliases are canonicalised in the reply. A no-op has a readback too."""
    pid, kind = fields.get("point_id"), fields.get("shape_kind")
    if not _identities(row, {"point_id": pid}):
        return False
    if row.get("ok") is not True:
        return True
    # A completed Cubase 16 curve operation has its own independent before
    # and after evidence. A transaction envelope cannot replace either.
    if (row.get("independent_readback") is not True or row.get("effect_verified") is not True
            or not isinstance(row.get("parameter_key"), str) or not row["parameter_key"]
            or not isinstance(row.get("point_id"), str) or not row["point_id"]
            or row.get("shape_kind") not in ("linear", "step", "bezier")
            or type(row.get("no_op")) is not bool
            or row.get("mutation_submitted") is not (not row["no_op"])
            or not isinstance(row.get("before"), dict) or not isinstance(row.get("after"), dict)
            or not isinstance(row["after"].get("points"), list)):
        return False
    if not pid or "$" in pid:
        pid = row["point_id"]   # the native transaction resolved a preceding reference
    if not kind or "$" in kind:
        kind = row["shape_kind"]
    kind = {"ramp": "linear", "hold": "step"}.get(kind, kind)
    if not _identities(row, {"shape_kind": kind}):
        return False
    point = None
    after = row.get("after")
    if isinstance(after, dict) and isinstance(after.get("points"), list) and pid and "$" not in pid:
        matches = [p for p in after["points"] if isinstance(p, dict) and _same(pid, p.get("point_id"))]
        if len(matches) != 1:
            return False
        point = matches[0]
        if type(point.get("shape_kind")) is not int or point["shape_kind"] != (2 if kind == "bezier" else 1):
            return False
        if kind in ("step", "linear"):
            # Both simple types use shape_kind=1. A recognised interpolator
            # may contradict the envelope even if the integer is right.
            from .automation import observed_channel_shapes
            observed, = observed_channel_shapes([point])
            if observed is not None and observed != kind:
                return False
    text = fields.get("shape_xyw")
    if kind != "bezier":
        return True
    if not text or "$" in text:
        value = _curve_triplet(row.get("shape_xyw"))
        return value is not None and point is not None and _curve_triplet(point.get("shape_xyw")) == value
    try:
        wanted = _curve_triplet([float(v) for v in text.split(",")])
    except (ValueError, OverflowError):
        return False
    return (wanted is not None and _curve_triplet(row.get("shape_xyw")) == wanted
            and (point is None or _curve_triplet(point.get("shape_xyw")) == wanted))


def _inline_points_match(fields, reply):
    """Transaction items, including a shape-only no-op, need their own measured point frame."""
    text = fields.get("edits", "")
    if reply.get("ok") is not True or not ("~" in text or text.startswith("6,") or "|6," in text):
        return True
    from . import host16_automation_rows as rows
    try:
        specs = rows._parse_rows(text)
        if (type(reply.get("no_op")) is not bool
                or reply.get("mutation_submitted") is not (not reply["no_op"])
                or reply.get("independent_readback") is not True or reply.get("effect_verified") is not True
                or not isinstance(reply.get("parameter_key"), str) or not reply["parameter_key"]
                or reply.get("parameter_key") != fields.get("parameter_key")
                or reply.get("stored_value_unit") != "native_float_value"
                or type(reply.get("queued_edits")) is not int or reply["queued_edits"] != len(specs)):
            return False
        before, after = reply["before"], reply["after"]
        if (before["frame"] == after["frame"]) != reply["no_op"]:
            return False
        unit = rows._unit(reply["parameter_key"])
        if any(r["value"] is not None for r in specs) and (
                fields.get("value_unit") != unit or reply.get("value_unit", unit) != unit):
            return False
        rows._rows_effect(before, after, specs, unit, rows._steps(reply),
                          linear=reply.get("time_domain") == "stored_project_seconds",
                          canonical=reply.get("time_unit") == "project_canonical_seconds")
        return True
    except (AttributeError, TypeError, KeyError, ValueError, ArithmeticError):
        return False


def _matches(wire, row, envelope, project, target=None):
    name, *params = wire.split(":")
    f = dict(field.partition("=")[::2] for field in params if "=" in field)
    pid = f.get("expected_pid", getattr(project, "pid", None))
    root = f.get("expected_root", getattr(project, "root", None))
    common = {"pid": pid, "expected_pid": pid, "active_root": root, "expected_root": root, "project_root": root,
              "thread": getattr(project, "thread", None)}
    if not _identities(envelope, common) or not _identities(row, common):
        return False
    if not _identities(row, {k: envelope.get(k) for k in ("pid", "thread", "protocol", "active_root")}):
        return False
    if project and (not _same(project.pid, pid) or not _same(project.root, root)):
        return False
    if any(k in row and row[k] != name for k in ("op", "operation")):
        return False
    identities = {k: f.get(k) for k in (
        "parameter_key", "owner_controller", "owner_node", "target", "part", "channel_ref", "target_id")}
    if target is not None:
        identities["target"] = f.get("target", target)
        identities["target_id"] = f.get("target_id", target)
    track = f.get("track_ref", f.get("track_id"))
    if track is not None:
        identities.update(track_ref=track, track_id=track)
    if not _identities(row, identities):
        return False
    scope = row.get("scope")
    if isinstance(scope, dict) and (not _identities(scope, common) or not _identities(scope, identities)):
        return False
    if name in ("edit_channel_automation_points", "edit_channel_automation_curve"):
        if name == "edit_channel_automation_points" and not _inline_points_match(f, row):
            return False
        if name == "edit_channel_automation_curve":
            if not curve_matches(f, row):
                return False
            if row.get("ok") is True:
                from .host16_automation_rows import _curve_delta
                try:
                    _curve_delta(row["before"], row["after"], row["point_id"], not row["no_op"],
                                 linear=row.get("time_domain") == "stored_project_seconds")
                except (TypeError, KeyError, ValueError, ArithmeticError):
                    return False
        for key in ("before", "after"):
            frame = row.get(key)
            if isinstance(frame, dict) and not _identities(frame, {
                    "owner": f.get("expected_owner"), "lane": f.get("expected_lane"),
                    "frame": f.get("expected_frame") if key == "before" else None}):
                return False
        if row.get("ok") is True and row.get("mutation_submitted") is True and any(
                k in f and "${" not in f[k] and not _same(f[k], row.get(k))
                for k in ("owner_controller", "owner_node")):
            return False
    return True


def contradiction(op, commands, reply, project, history, disputed, command=""):
    """Return a diagnostic for any mismatch. Read-only rows may omit operation-specific echoes."""
    if reply.get(op) is not True or type(reply.get("ok")) is not bool or not commands:
        return "transaction envelope missing"
    if (any(k in reply and reply[k] != op for k in ("op", "operation"))
            or any(reply.get(k) is True for k in ("apply_to_set", "transaction", "read_batch") if k != op)):
        return "transaction kind disagrees"
    targets = command.partition(":targets=")[2].partition(":")[0].split(",") if op == "apply_to_set" else None
    if targets is not None and (not all(targets) or len(targets) != len(commands)):
        return "target count disagrees"
    rows = reply.get("items")
    state = reply.get("state")
    if (not isinstance(rows, list) or not rows or not isinstance(state, str)
            or type(reply.get("rolled_back")) is not bool or (state == "rolled_back") != reply["rolled_back"]
            or any(type(reply.get(k)) is not int for k in ("count", "run", "ok_count"))
            or reply["count"] != len(commands) or reply["run"] != len(rows) or len(rows) > len(commands)
            or any(not isinstance(r, dict) or type(r.get("ok")) is not bool for r in rows)
            or sum(r["ok"] for r in rows) != reply["ok_count"]):
        return "transaction counts or state disagree"
    failed = next((k for k, row in enumerate(rows, 1) if not row["ok"]), None)
    at = reply.get("failed_at")
    if (failed != at or at is not None and type(at) is not int
            or not failed and len(rows) != len(commands)
            or bool(failed) == reply["ok"] or state == "rolled_back" and not failed):
        return "transaction failure position disagrees"
    if unknown(reply) or reply.get("items_effect_unknown_while_recording"):
        return "transaction outcome is uncertain"
    if state == "rolled_back" and rollback_remains(reply):
        return "rollback has unverified or outstanding effects"
    from .host16_receipts import conflicting_edit
    ids = set()
    for k, (wire, row) in enumerate(zip(commands, rows), 1):
        name = wire.partition(":")[0]
        ident = row.get("id")
        if "id" in row:
            if type(ident) is not int or ident <= 0 or ident in ids:
                return f"transaction item {k} identity is missing or repeated"
            ids.add(ident)
            if conflicting_edit(name, row):
                return (f"transaction item {k} ({name}, request {ident}) named another edit "
                        f"{row.get('mutation_request_id')}")
        if unknown(row) or not _matches(wire, row, reply, project, targets[k - 1] if targets else None):
            return f"transaction item {k} differs from the submitted operation or scope"
        if (disputed(name, row) or row.get("no_op") is True and row.get("mutation_submitted") is True
                or row.get("ok") is True and row.get("effect_verified") is False and C.executed(row)
                or name in history and row.get("read_only") is True):
            return f"transaction item {k} effect or owner disagrees"
        if state == "rolled_back" and (row.get("pending_receipt") or row.get("take_effect_unknown")
                                       or txn.take_reply(row) or row.get("receipt_kept") is True):
            return f"transaction item {k} conflicts with rollback"
    if state == "rolled_back":
        # A prior write is different from an item rejected before any write.
        # bridge-transaction.inc:1308-1313 emits these fields even on a failed
        # rollback. Missing proof must not grant a retry of an actual mutation.
        changed = [row for wire, row in zip(commands, rows) if row.get("ok") is True
                   and row.get("no_op") is not True and row.get("read_only") is not True
                   and (wire.partition(":")[0] in history or C.executed(row))]
        if changed:
            undone = reply.get("rollback_undone_entries")
            if (reply.get("project_history_rolled_back") is not True
                    or reply.get("ambient_edits_left_applied_without_entry") is not False
                    or reply.get("rollback_remaining_entries") != 0
                    or type(undone) is not int or undone < 0
                    or (undone == 0 and any(r.get("native_history_owned") is True or
                                            r.get("history_entry_is_ours") is True for r in changed))):
                return "rollback does not account for an earlier write"
        if len(rows) != at and C.need_of(rows[at - 1]):
            return "transaction continued past a missing level"
        if any(row.get("ok") is not True and C.executed(row) and C.NEED.search(str(row.get("error") or ""))
               for row in rows):
            return "level refusal also reports execution"
    receipts = reply.get("receipts", {})
    if not isinstance(receipts, dict):
        return "invalid transaction receipt inventory"
    for field in ("retired", "retired_between_items", "kept_pending_not_provably_covered", "still_pending"):
        group = receipts.get(field, [])
        if not isinstance(group, list) or not all(isinstance(kind, str) for kind in group):
            return "invalid transaction receipt kinds"
    if receipts and (receipts.get("invariant_held") is not True
                     or type(receipts.get("before")) is not int or type(receipts.get("after")) is not int
                     or receipts["before"] != receipts["after"] or receipts["before"] < 0):
        return "transaction receipt inventory changed"
    if receipts.get("still_pending") or receipts.get("kept_pending_not_provably_covered"):
        return "transaction has unresolved receipts"
    retired = Counter(receipts.get("retired", []) + receipts.get("retired_between_items", []))
    # item_receipts_left names kinds seen *between* items. It is not the
    # final inventory (bridge-edit-ambient.hpp:340). Check it against the latter.
    seen = reply.get("item_receipts_left", [])
    if (state == "rolled_back" and (not isinstance(seen, list)
            or any(not isinstance(kind, str) or kind not in retired for kind in seen))):
        return "rollback did not resolve an intervening receipt"
    needed = Counter(history[w.partition(":")[0]] for w, r in zip(commands, rows)
                     if w.partition(":")[0] in history and r.get("receipt") and r.get("ok") is True)
    if (retired and needed - retired or (state == "rolled_back" and needed and not retired)):
        return "transaction receipt does not cover each submitted edit"
    if state == "committed_no_project_history":
        if (reply.get("history_entry") or reply.get("undo_entries") or any(
                row.get("native_history_owned") is True or row.get("history_entry_is_ours") is True
                for row in rows)):
            return "history ownership contradicts a no-history transaction"
    return None
