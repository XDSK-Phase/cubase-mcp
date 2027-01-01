"""Retire prior session slot labels only for whole Kontakt instrument changes on C16.

A mixer address is not a track reference. Match the saved instance back to
the resolved channel in the same project. A bound operation is narrower still.
This module has no host calls, file access, global cache or fallback by name.
"""
from ..kontakt_loader import TrackRackLedger, is_kontakt_class


def watch(studio, project, channel, instance=None):
    store = getattr(studio, "_kontakt_rack_ledger", None)
    if not isinstance(store, dict) or not store or not channel.startswith(project + "."):
        return None
    prefix = channel + ".instrument.0."
    if instance is not None and (not isinstance(instance, str) or not instance.startswith(prefix)):
        return None
    entries = []
    for key, row in tuple(store.items()):
        if (not isinstance(row, TrackRackLedger) or row.project_id != project
                or key != (project, row.track_ref) or not isinstance(row.plugin_id, str)
                or not row.plugin_id.startswith(prefix)
                or (instance is not None and instance != row.plugin_id)):
            continue
        if row.slots or row.last_fingerprint or row.last_multi_path or row.single_from_load:
            entries.append((key, row, row.plugin_id))
    if not entries:
        return None

    def invalidate():
        cleared = 0
        for key, ledger, plugin in entries:
            # A newer studio ledger, instance or project must not inherit this notice.
            if (getattr(studio, "_kontakt_rack_ledger", None) is store
                    and store.get(key) is ledger and ledger.plugin_id == plugin):
                cleared += len(ledger.slots)
                ledger.slots.clear()
                ledger.last_fingerprint = ledger.last_multi_path = None
                ledger.single_from_load = False
        return cleared
    return invalidate


def whole_state(studio, project, channel, instance, expected):
    # Local per-program edits use a full state transport, too. Their own
    # readback records just the edited slot, preserving the rest of the rack.
    if studio is None or (expected or {}).get("kontakt_exact_component"):
        return None
    invalidate = watch(studio, project, channel, instance)
    if invalidate is None:
        return None

    def observe(cap, applied, result):
        # This is the baseline from the existing transaction. Never getState again.
        cid = cap.get("processor_FUID_ASCII")
        if isinstance(cid, str) and cid.strip() and not is_kontakt_class(cid):
            return
        # Missing or inconsistent evidence cannot prove that the old assignment
        # survived. The adapter already suppresses notices on a pre-write refusal.
        if (isinstance(applied, dict) and applied.get("ok") is False
                and applied.get("state_setter_called") is False and applied.get("mutation_submitted") is False
                and not any(applied.get(k) for k in (
                    "result_unknown", "submitted", "project_touched", "host_dirty_notification_unknown",
                    "component_setState_calls", "controller_setComponentState_calls", "controller_setState_calls"))
                and applied.get("outcome") != "unknown" and applied.get("read_only") is not False
                and ("component_setState_calls" in applied or applied.get("component_result") != 0)):
            return
        cleared = invalidate()
        if cleared:
            result["kontakt_slot_cache"] = dict(
                status="invalidated", previous_slots=cleared, reason="whole_state_apply_or_unconfirmed",
                note="Previous session NKS assignments are no longer used. Read current host titles or parameter IDs.")
    return observe


def queued_multi(studio, pend, instance):
    # The old NKS assignment is unsafe even if a queued .nkm still awaits
    # confirmation or the final receipt was lost. A verified load supplies a
    # fresh inventory later, via the existing record_loaded_kontakt path.
    if (instance and (pend.queued or pend.submission_unconfirmed)
            and str(pend.file).casefold().endswith(".nkm") and is_kontakt_class(pend.cid)):
        invalidate = watch(studio, pend.project_id, f"{pend.project_id}.{pend.native_track}", instance)
        if invalidate is not None:
            invalidate()


def finished_multi(studio, target, result):
    # A different connection may recover the queued file, or new session
    # mappings may have appeared while Kontakt was waiting for a decision.
    if (not target or not str(result.get("file") or "").casefold().endswith(".nkm")
            or result.get("outcome") == "not_submitted" or result.get("status") == "not_loaded"):
        return
    if (result.get("status") != "loaded" and not result.get("result_unknown")
            and not result.get("state_changed") and not result.get("recovered_drop_request_id")):
        return
    (project, native, _track, cid), instance = target
    if instance and is_kontakt_class(cid):
        invalidate = watch(studio, project.id, f"{project.id}.{native}", instance)
        if invalidate is not None:
            cleared = invalidate()
            if cleared:
                result["kontakt_slot_cache"] = dict(
                    status="invalidated", previous_slots=cleared, reason="whole_multi_finish_or_recovery")
