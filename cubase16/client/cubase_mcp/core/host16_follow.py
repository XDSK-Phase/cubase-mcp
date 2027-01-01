"""Follow the *current* native Shared Copies membership of the chosen MIDI Part.

A group is not a list of writes. Submit to that Part once, let Cubase propagate
the edit, and report the membership seen at submission. Never duplicate or
unlink a Part. Normal path: no new requests. Older hosts keep their protocol.
"""
from __future__ import annotations

from . import host16_contract as contract, host16_midi_guard as guard, host16_outcomes as outcomes
from . import host16_shared_content as content
from .host16_midi_details import shared_copy
from . import host16_midi_turn as turns
from .mailbox import BridgeError

_STALE = ("part_changed_since_read_stale_token", "history_changed_since_read_stale_token")
_EXISTING = frozenset(("n=", "c=", "f=", "s=", "x"))
_ADD = frozenset(("n+", "c+", "f+", "s+"))


def token(edit):
    if (not getattr(edit, "guarded", False) or edit.features.get("shared_follow_v1") is not True
            or edit.features.get("edit_context_v1") is not True or not edit.tool.startswith("midi_")
            or hasattr(edit, "creation_history") or edit.cohort is None):
        return None
    t = edit.entry.get("expected_target")
    if not t or not _valid(t) or edit.entry.get("expected_part") != edit.expected_part:
        return None
    return t


def _valid(t):
    return isinstance(t, str) and bool(guard._TOKEN.fullmatch(t)) and int(t, 16) != 0


class Stale(BridgeError):
    def __init__(self, reply):
        self.reply = reply
        super().__init__("The Part or Undo history changed. No MIDI was submitted.",
                         request_id=reply.get("id"), outcome="not_submitted")


def refused_before_staging(reply, project):
    """A timeout, context/meter change, or a partial edit is never a refresh cue."""
    return (isinstance(reply, dict) and reply.get("ok") is False
            and not reply.get("host_calls_this_request") and not reply.get("aggregate_created") and not reply.get("rows_staged") and reply.get("error") in _STALE
            and reply.get("outcome") == "not_submitted" and reply.get("submitted") is False
            and reply.get("executed") is False and reply.get("project_touched") is False
            and reply.get("session_changed") is not True and reply.get("automatic_retry_allowed") is not False
            and not reply.get("receipt_pending") and not reply.get("pending") and not reply.get("rollback_submitted")
            and not contract.executed(reply) and not outcomes.uncertain(reply) and guard._host(reply, project))


def plan_scope(edit, plan):
    """Only a matching target token allows a different group in this read-only plan."""
    target = getattr(edit, "_follow_target", None)
    scope = guard.cohort(plan, edit.ref)
    if not target:
        return scope == edit.cohort
    if (plan.get("expected_target") != target or not _valid(plan.get("expected_part"))
            or scope is None or scope[0] != edit.cohort[0]):
        return False
    # A gain or loss of siblings changes the full token, not the target token.
    edit._plan_scope = scope
    if plan.get("shared_binding_changed") is True:
        edit._follow_seen = True
    return True


def _targets(rows):
    for row in rows:
        op, _, rest = row.partition(",")
        if op in _EXISTING:
            yield rest.partition(",")[0]
        elif op not in _ADD:
            raise BridgeError("Unknown MIDI event row on a changed Part.", outcome="not_submitted")


def _rekey(wire, mapping):
    verb, sep, rest = wire.partition(",")
    if verb not in _EXISTING:
        return wire
    key, comma, args = rest.partition(",")
    return verb + sep + mapping[key] + comma + args


def current_id(edit, event):
    mapping = getattr(edit, "_new_keys", None)
    first = getattr(edit, "_handoff_keys", None)
    if not (mapping or first):
        return event
    prefix, dot, short = str(event).rpartition(".")
    initial = short.lower()
    live = (first or {}).get(initial, initial)
    key = (mapping or {}).get(live, live)
    return prefix + dot + key if key != initial else event


def unchanged(edit, result, events):
    """Do not publish a dead ID for a no-op row when a real copy renewed IDs."""
    lost = getattr(edit, "_unmapped", ())
    kept, uncertain = [], []
    for event in events:
        if lost and turns.resolve(edit, event) in lost:
            uncertain.append(event)
        else:
            kept.append(current_id(edit, event))
    result["unchanged_ids"] = kept
    if uncertain:
        result["requested_unchanged_ids"] = uncertain
        result["unchanged_id_readback"] = "ambiguous"
    return result


def supplemental(edit, after, entry, rows, out):
    """The native after snapshot is capped. A peer may change before the remaining read."""
    target = after.get("expected_target")
    if (not getattr(edit, "_follow_target", None) or not _valid(target)
            or target != entry.get("expected_target") or entry.get("part_id") != edit.ref
            or not _valid(entry.get("expected_part")) or entry.get("event_count") != len(rows)
            or after.get("events") != len(rows) or entry.get("returned") != len(rows)):
        return False
    group = shared_copy(entry, edit.project, edit.ref, requested=True)
    if not group.get("part_ids") or group.get("data_token") != edit.cohort[0]:
        return False
    out.update(shared_copy_at_readback=group, shared_binding_changed=True)
    return True


def _refresh(edit, rows, stale):
    """Real Copy can renew event IDs. Rebind only *this* Part and unchanged content."""
    from . import batch_scope
    with batch_scope.fresh_reads():
        fresh = type(edit)(edit.session, edit.only, edit._original_part, edit.tool)
    # Only a proven pre-dispatch refusal can reach this point. The
    # event-only plan used no meter or tempo. Recheck its actual operation
    # rows, then keep content.match's owner, PPQ, geometry and event checks
    # and the new plan's native edit_context. Never relax timed requests.
    fields_only = getattr(edit, "event_fields_only", False)
    if fields_only:
        allowed = {"midi_edit_notes": ({"n="}, {"pitch", "vel", "mute", "rel"}),
                   "midi_transform_notes": ({"n="}, {"pitch", "vel"}),
                   "midi_edit_controls": ({"c="}, {"value"}),
                   "midi_set_event_channels": ({"n=", "c="}, {"ch"}),
                   "midi_delete_events": ({"x"}, set())}
        verbs, fields = allowed.get(edit.tool, ((), ()))
        for wire in rows:
            verb, key, *attrs = wire.split(",")
            if not key or verb not in verbs or bool(attrs) != bool(fields):
                raise stale
            if any("=" not in a or a.partition("=")[0] not in fields for a in attrs):
                raise stale
    if (fresh.part_id != edit.part_id or not token(fresh)
            or any(getattr(edit.project, name) != getattr(fresh.project, name)
                   for name in ("root", "pid", "thread", "build_id"))
            or (not fields_only and (fresh.grid != edit.grid or fresh.tempo != edit.tempo))
            or fresh.cohort == edit._plan_scope):
        raise stale
    targets = tuple(_targets(rows))
    mapping = content.match(edit, fresh, event_ids=targets)
    rebound = {a: b for a, b in mapping.items() if a != b}
    edit._unmapped = {r["event_id"] for r in edit.rows if r["event_id"] not in mapping}
    if rebound:
        rows[:] = [_rekey(row, mapping) for row in rows]
    old_scope = edit.cohort
    reacquire = edit.stage is not None
    # Keep the call's ladder/grant, including any changes seen since its plan.
    for key in ("entry", "node", "origin", "rows", "ppq", "expected_part", "cohort"):
        setattr(edit, key, getattr(fresh, key))
    edit._new_keys = rebound
    edit._follow_refresh = dict(request_id=stale.reply.get("id"), outcome="not_submitted",
                                event_ids={k: rebound[k] for k in targets if k in rebound})
    edit._follow_target = token(edit)
    edit._check_existing_grant = reacquire
    edit._plan_scope = fresh.cohort
    edit._previous_scope = old_scope


def run(edit, rows, checkpoint):
    if getattr(edit, "tool", "").startswith("midi_") and not hasattr(edit, "creation_history"):
        turns.verify(edit, rows)
    edit._follow_target = token(edit)
    if not edit._follow_target:
        return edit._apply_once(rows, checkpoint)
    edit._plan_scope = edit._previous_scope = edit.cohort
    if getattr(edit, "_handoff_keys", None):
        old = set(_targets(rows))
        used = {k:v for k,v in edit._handoff_keys.items() if v in old}
        if used:
            edit._handoff_binding = used
    try:
        result = edit._apply_once(rows, checkpoint)
        if not refused_before_staging(result, edit.project):
            return result
        stale = Stale(result)
    except Stale as exc:
        stale = exc
    # A stale *pre-dispatch* refusal may have been caused by a new Part data
    # object or the Undo step that added/removed a sibling. Resolve it once.
    _refresh(edit, rows, stale)
    return edit._apply_once(rows, checkpoint)


_FACTS = ("native_score_changes", "lyric_event_changes", "shared_copy", "shared_copy_before_submit", "shared_copy_after", "shared_binding_changed",
          "shared_rebind", "shared_copies_after_edit", "shared_copy_at_readback", "handoff_event_ids")


def carry(parent, child):
    for name in _FACTS:
        if name in child:
            parent[name] = child[name]
    return parent


def report(edit, reply, out):
    if not getattr(edit, "_follow_target", None):
        return
    # Never claim the current membership based on the request. Use the
    # bridge's observed snapshots, and retain which stage supplied each.
    if hasattr(edit, "_follow_refresh"):
        out["shared_rebind"] = edit._follow_refresh
    if hasattr(edit, "_handoff_binding"):
        out["handoff_event_ids"] = {k:current_id(edit,k) for k in edit._handoff_binding}
    scopes = [edit._previous_scope, edit._plan_scope]
    for key in ("shared_copy", "shared_copy_before_submit", "shared_copy_after"):
        row = reply.get(key)
        if not isinstance(row, dict):
            continue
        obj = {"shared_copy": row}
        public = shared_copy(obj, edit.project, edit.ref, requested=True)
        out[key] = public
        if public.get("part_ids"):
            scope = guard.cohort(obj, edit.ref)
            scopes.append(scope)
            if key == "shared_copy_before_submit" or key == "shared_copy":
                edit.cohort = scope
    if (reply.get("shared_binding_changed") is True or getattr(edit, "_follow_seen", False)
            or len(set(scopes)) > 1 or hasattr(edit, "_follow_refresh")):
        out["shared_binding_changed"] = True
