"""Keep 15's preset workflows from treating an unresolved child edit as a clean refusal."""
from __future__ import annotations

from contextvars import ContextVar
from typing import NamedTuple

from . import batch_scope
from .mailbox import BridgeError, ModalDialogUp


# The legacy facade calls the ordinary plugin_load method. Carry just its expected
# preimage to 16's existing slot read, scoped to this call and never to a later job.
_replacing = ContextVar("sound_replacing_instrument", default=None)


class _CreatedTrack(NamedTuple):
    track_id: str
    plugin_id: str | None
    channel_id: str | None
    class_id: str | None
    created_name: str | None = None


_created_track = ContextVar("sound_owned_track16", default=None)


def cleanup_owner16():
    return _created_track.get()


def remove_created16(studio, track_id, loaded, *, created_name=None):
    """Bind one failed sound's track and exact installed instrument for this call only."""
    expected = instance(loaded) if loaded.get("status") == "applied" else None
    if loaded.get("status") == "applied" and not expected:
        raise BridgeError("The temporary instrument identity is unavailable. The track was kept.")
    observed_track = (loaded.get("track") or {}).get("track_id")
    if observed_track and observed_track != track_id:
        raise BridgeError("The installation belongs to another track. The temporary track was kept.")
    channel = loaded.get("channel_id") or loaded.get("source_channel_id")
    known_name = created_name if isinstance(created_name, str) and created_name else None
    owner = _CreatedTrack(track_id, expected, channel, loaded.get("class_id"), known_name)
    token = _created_track.set(owner)
    try:
        return studio.tracks_delete([track_id], content_policy="refuse_contents")
    finally:
        _created_track.reset(token)


def instance(slot):
    if slot.get("plugin_id"):
        return slot["plugin_id"]
    # 16 can prove an instance without having a parameter page for it.
    row = slot.get("slot_observation") or {}
    if (slot.get("channel_id") and row.get("same_instance_verified") is True
            and row.get("slot_binding_verified") is True and row.get("plugin_kind") == "instrument"
            and row.get("node_identity_token") and row.get("controller_identity_token")):
        return f"{slot['channel_id']}.instrument.0.{row['node_identity_token']}.{row['controller_identity_token']}"


def replace(studio, track, cid, slot, checkpoint):
    token = _replacing.set((track, str(cid).casefold(), slot))
    try:
        child = studio.plugin_load("instrument", track, cid, checkpoint=checkpoint)
        if child.get("status") != "applied" and slot.get("channel_id") and not child.get("channel_id"):
            child = {**child, "source_channel_id": slot["channel_id"]}
        return child
    except (BridgeError, ValueError, OSError) as exc:
        # A load exception is not a failed *preset* following a successful replacement.
        # In particular, it never invites a second load of the previous class.
        child = failed_child(exc)
        if slot.get("channel_id"):
            child["source_channel_id"] = slot["channel_id"]
        if not isinstance(exc, BridgeError):
            child.update(result_unknown=True, outcome="unknown")
        return child
    finally:
        _replacing.reset(token)


def check_before_replace(track, cid, target, before):
    expected = _replacing.get()
    if expected is None:
        return
    if expected[:2] != (track, str(cid).casefold()):
        raise BridgeError("The requested track or instrument changed before loading. Nothing was sent.",
                          outcome="not_submitted")
    slot = expected[2]
    ch, pid, old = slot.get("channel_id"), instance(slot), slot.get("class_id")
    matches = (before["empty"] if slot.get("state") == "empty" else
               slot.get("state") == "loaded" and not before["empty"]
               and (not old or str(old).casefold() == str(before.get("class_id")).casefold())
               and pid and pid == target.plugin_id(before))
    if not matches or ch and ch != target.id:
        raise BridgeError("The instrument changed before the load. The current slot was left alone.",
                          outcome="not_submitted")


def browser_target(slot, expected_plugin_id):
    if expected_plugin_id and instance(slot) != expected_plugin_id:
        return {"status": "incomplete", "outcome": "changed_or_unavailable", "written": False,
                "file_submitted": False, "do_not_replay": True, "automatic_retry_allowed": False,
                "error": "The instrument changed before browser input. No preset was submitted."}


def recover(studio, out, track, previous, checkpoint):
    # cleanup_target matched the installed instance. 16 checks this again inside
    # its ordinary slot read so an intervening replacement cannot be overwritten.
    loaded = out["plugin_load"]
    expected = {**loaded, "state": "loaded"}
    back = replace(studio, track, previous["class_id"], expected, checkpoint)
    if pause(out, back, track, "recovery_load"):
        return
    out["previous_instrument_reloaded"] = back.get("status") == "applied"
    if out["previous_instrument_reloaded"]:
        out["note"] = "The previous instrument was reloaded with its default sound (its earlier settings were not kept)."
    else:
        out["recovery_load"] = back


def failed_child(exc):
    row = {"status": "failed", "error": str(exc)}
    if isinstance(exc, BridgeError):
        row["outcome"] = exc.outcome
        if exc.request_id is not None:
            row["request_id"] = str(exc.request_id)
        if exc.outcome == "unknown":
            row["result_unknown"] = True
    return row


def pause(out, child, track, stage):
    """Stop the outer sound load before fallback, track deletion or replacement.

    A verified restore + release is still a clean failure. Do not inspect historical
    subframes (e.g. a capture has a pending receipt even after a successful settle).
    """
    outcome = child.get("outcome")
    unknown = (child.get("result_unknown") is True or child.get("state_unknown") is True
               or outcome in ("unknown", "result_unknown", "unconfirmed_after_apply", "unconfirmed_after_refresh")
               or outcome in ("submitted_result_unknown", "result_unconfirmed", "submitted_unknown")
               or child.get("status") in ("unknown", "unconfirmed", "result_unknown")
               or not outcome and child.get("submitted") is True and child.get("status") in ("failed", "incomplete")
               and child.get("receipt_released") is not True and child.get("original_restored") is not True)
    changed = (outcome == "changed_after_load" or child.get("session_changed") is True
               or child.get("instrument_left_changed") is True and child.get("status") != "applied")
    loader = stage in ("plugin_load", "recovery_load")
    partial = (loader and child.get("status") != "applied" and
               (child.get("effect_verified") is True or outcome in ("applied", "not_loaded")
                or child.get("changed") is True or child.get("slot_power_on") is False and child.get("plugin_id")))
    changed = bool(changed or partial or child.get("state_changed") is True
                   and child.get("status") in ("not_loaded", "incomplete", "failed", "not_applied"))
    pending = (child.get("receipt_pending") is True or bool(child.get("pending_receipt")) or child.get("receipt_released") is False
               or child.get("editor_closed") is False and not child.get("browser_kept_open")
               or child.get("do_not_replay") is True or outcome in ("applied_pending", "receipt_pending", "pending")
               or child.get("status") in ("busy", "needs_user", "queued", "pending", "applied_pending")
               or child.get("busy") is True or bool(child.get("needs_user")))
    if not (unknown or changed or pending):
        return False
    out[stage] = child
    out.update(track=track, status="incomplete", do_not_replay=True, automatic_retry_allowed=False,
               cleanup_skipped="The instrument changed or the request is unresolved. No further load or removal was sent.",
               result_unknown=unknown, outcome="unknown" if unknown else outcome or ("changed_after_load" if changed else "pending"),
               error=child.get("error") or "Inspect the current instrument before continuing.")
    for key in ("request_id", "load_request_id", "receipt_pending", "busy", "needs_user", "pending_receipt",
                "dialog", "receipt_id", "editor_closed", "receipt_released", "uncertain_operation"):
        if key in child:
            out[key] = child[key]
    if stage == "plugin_load":
        out["file_submitted"] = False
    if partial and not unknown:
        out.update(outcome="plugin_changed_preset_incomplete", written=True)
        for key in ("plugin_id", "channel_id", "slot_power_on", "effect_verified"):
            if key in child:
                out[key] = child[key]
    return True


def cleanup_target(studio, out, track, *, existing=None):
    """Only on a clean failure. The instance installed for this sound may have been replaced."""
    loaded = out.get("plugin_load")
    expected = instance(loaded or existing or {})
    if not expected or loaded is not None and loaded.get("status") != "applied":
        out.update(status="incomplete", outcome="changed_or_unavailable",
                   cleanup_skipped="No verified instance for this recovery. No further load or removal was sent.",
                   do_not_replay=True, automatic_retry_allowed=False)
        return False
    try:
        with batch_scope.fresh_reads():
            held_channel = (loaded or existing or {}).get("channel_id")
            slots = studio.plugins_read_slots(channel=held_channel or track, kind="instruments")
        rows = (slots.get("instruments") or {}).get("slots") or []
        current = rows[0] if len(rows) == 1 else {}
        cid = (loaded or existing or {}).get("class_id")
        if (current.get("state") == "loaded" and instance(current) == expected
                and (not cid or str(current.get("class_id")).casefold() == str(cid).casefold())):
            return True
        why = "The current instance differs from the one loaded for this sound."
    except (BridgeError, ModalDialogUp, ValueError, OSError) as exc:
        why = str(exc)
    out.update(status="incomplete", outcome="changed_or_unavailable", cleanup_skipped=why,
               do_not_replay=True, automatic_retry_allowed=False)
    return False


def yield_new_track(out, slot):
    """tracks_create creates an empty instrument track. The caller did not select an existing instrument."""
    if slot.get("state") == "empty" and not slot.get("class_id") and not instance(slot):
        return False
    detail = ("An instrument already occupies the new track." if slot.get("state") == "loaded"
              else "The host did not identify the new instrument slot as empty.")
    out.update(status="incomplete", outcome="new_track_retained", stage="before_instrument_load",
               created_track_removed=False, track_created=True, instrument_submitted=False,
               preset_submitted=False, written=False, automatic_retry_allowed=False, do_not_replay=True,
               error=detail + " Kept the track and its contents. To edit it, address the existing track ID.")
    return True
